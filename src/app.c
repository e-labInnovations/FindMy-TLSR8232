/*
 * FindMy beacon for TLSR8232 (FitPro LT715)
 * Ported from biemster/tlsr825x_FindMy app.c
 *
 * Single static public key baked at compile time. The 28-byte sentinel
 * below is the patch target for tools/prep_fw.py — DO NOT change its
 * byte pattern without updating prep_fw.py.
 */

#include "tl_common.h"
#include "drivers/5316/bsp.h"
#include "drivers/5316/clock.h"
#include "drivers/5316/compiler.h"
#include "drivers/5316/gpio.h"
#include "drivers/5316/adc.h"
#include "drivers/5316/driver_5316.h"
#include "drivers/5316/random.h"
#include "drivers/5316/analog.h"
#include "drivers/5316/pm.h"
#include "stack/ble/ble_common.h"
#include "stack/ble/ll/ll.h"
#include "vendor/common/blt_common.h"
#include "vendor/common/blt_soft_timer.h"

MYFIFO_INIT(blt_rxfifo, 64, 8);
MYFIFO_INIT(blt_txfifo, 40, 16);

#define MY_RF_POWER     RF_POWER_0dBm

/* 8232 SDK only defines up to ADV_INTERVAL_1S (1600 * 0.625ms). FindMy
 * uses a 2s adv interval; raw units are 0.625ms. */
#ifndef ADV_INTERVAL_2S
#define ADV_INTERVAL_2S 3200
#endif

/* FindMy status byte (advData[6]) bit layout, per macless-haystack's
 * nrf5x battery.h. Bit 5 advertises "I report battery state"; bits
 * 7:6 carry the level. */
#define STATUS_BAT_UPDATES_SUPPORT  0x20
#define STATUS_BAT_FULL             0x00
#define STATUS_BAT_MEDIUM           0x40
#define STATUS_BAT_LOW              0x80
#define STATUS_BAT_CRITICAL         0xC0

/* LiPo voltage range (single-cell rechargeable). */
#define BAT_MV_EMPTY  3000
#define BAT_MV_FULL   4200

/* PB1 on the FitPro LT715 has a 1:4 resistor divider from VBAT to
 * GND. ADC is read at the pin then multiplied by the divider ratio
 * to recover the cell voltage. Matches the FitPro repo's
 * examples/battery_pct (post-divider-rework version). */
#define BATT_PIN      GPIO_PB1
#define BATT_SCALE    4

/* Refresh the battery byte once an hour. Sampling more often is
 * wasted current — the cell drains slowly. */
#define BATTERY_REFRESH_US (60ULL * 60 * 1000000)   /* 1 hour */

/* ---------------- Deep-sleep-cycled advertising (experimental) --------------
 *
 * Build with `make DEEPSLEEP_CYCLED_ADV=1` to enable.
 *
 * The 8232 has no 825x-style deep-sleep-with-retention, but FindMy is a
 * broadcast-only beacon with no connection state worth retaining, so we
 * don't need it: advertise a short burst, then DEEPSLEEP_MODE with a
 * timer wake. Deep sleep wake is a full reboot (~1 ms, SRAM gone), so
 * everything that must survive lives in the deep analog registers.
 *
 * Why bother, when Suspend already idles cheaply: the BLE adv interval is
 * capped at 10.24 s by spec. Deep-sleep cycling is the only way to get an
 * effective beacon period beyond that (30 s, 60 s, ...). It is NOT a win
 * at a 2 s period — the per-wake reboot costs more than the Suspend floor
 * it saves. Rough crossover:
 *
 *     (I_suspend - I_deepsleep) * T_cycle  >  E_reboot
 *     (~2 uA)                  * T_cycle  >  ~1 ms * ~5 mA
 *     => T_cycle > ~2.5 s
 *
 * and it only meaningfully wins once T_cycle >> that. Trade-off is Apple
 * network discovery rate: an AirTag advertises every 2 s; a 30 s cycle
 * means fewer chances for a passing iPhone to hear us.
 */
#ifndef DEEPSLEEP_CYCLED_ADV
#define DEEPSLEEP_CYCLED_ADV 0
#endif

#if (DEEPSLEEP_CYCLED_ADV)

/* Adv interval *within* a burst. Raw units of 0.625 ms; 320 = 200 ms.
 * Short, so the burst lands several adv events instead of one. */
#define DS_ADV_INTERVAL     320

/* Advertise this long, then deep sleep for the remainder of the cycle. */
#define DS_BURST_US         1000000U      /* 1 s  -> ~5 adv events */
#define DS_SLEEP_US         29000000U     /* 29 s -> 30 s cycle    */

/* Re-sample the battery every Nth wake. 120 * 30 s = 1 hour, matching
 * BATTERY_REFRESH_US in the Suspend build. */
#define DS_BATT_EVERY_N     120

/* Deep analog registers survive DEEPSLEEP_MODE. pm.h marks 0x3a-0x3d
 * (DEEP_ANA_REG0..3) as the stable set; REG5..10 can be lost on an ERR
 * wakeup. We use a 24-bit wake counter + the cached adv status byte.
 * 2^24 wakes * 30 s = ~15 years, so no wrap handling needed. */
#define DS_REG_CNT0         DEEP_ANA_REG0
#define DS_REG_CNT1         DEEP_ANA_REG1
#define DS_REG_CNT2         DEEP_ANA_REG2
#define DS_REG_STATUS       DEEP_ANA_REG3

static u32 ds_adv_start_tick;

static u32 ds_wake_count_read(void) {
    return  (u32)analog_read(DS_REG_CNT0)
         | ((u32)analog_read(DS_REG_CNT1) << 8)
         | ((u32)analog_read(DS_REG_CNT2) << 16);
}

static void ds_wake_count_write(u32 v) {
    analog_write(DS_REG_CNT0, (u8)(v));
    analog_write(DS_REG_CNT1, (u8)(v >> 8));
    analog_write(DS_REG_CNT2, (u8)(v >> 16));
}

/* On a cold power-up the analog regs hold garbage, so the cached status
 * byte needs a validity check rather than a separate magic register.
 * compute_status_byte() only ever emits 0x20 / 0x60 / 0xA0 / 0xE0 —
 * UPDATES_SUPPORT set, low five bits clear. Anything else is garbage. */
static int ds_status_is_valid(u8 v) {
    return (v & STATUS_BAT_UPDATES_SUPPORT) && ((v & 0x1F) == 0);
}
#endif  /* DEEPSLEEP_CYCLED_ADV */

static u8 public_key[] = {
    0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
    0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xef, 0xfe, 0xdd,
    0xcc, 0xbb, 0xaa, 0x99, 0x88, 0x77, 0x66, 0x55,
    0x44, 0x33, 0x22, 0x11,
};

static u8 tbl_advData[] = {
    0x1e,             /* length 30 */
    0xff,             /* manufacturer specific */
    0x4c, 0x00,       /* Apple company ID */
    0x12, 0x19,       /* Offline Finding type + length */
    0x00,             /* status — patched at runtime by refresh_battery */
    0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,      /* 22 bytes of public_key[6..27] */
    0x00,             /* top 2 bits of public_key[0] */
    0x00,             /* hint */
};

/* DMA-style ADC sample buffer. 128 entries × 2 bytes = 256 B SRAM.
 * Marked volatile because the AIF block writes to it asynchronously. */
static volatile signed short g_adc_buf[128];

/* Multi-sample read with discard-and-average. Drops the first two
 * and last two of 8 samples to dodge the ADC startup transient.
 * Returns VBAT in mV (already scaled for the 1:4 divider). */
static u32 batt_read_mv(void) {
    int i;
    unsigned short samples[8] = {0};

    adc_reset();
    aif_reset();
    adc_power_on(1);

    for (i = 0; i < 128; i++) g_adc_buf[i] = 0;
    sleep_us(25);

    adc_aif_set_misc_buf((unsigned short *)g_adc_buf, 128);
    adc_aif_set_m_chn_en(1);
    adc_aif_set_use_raw_data_en();

    unsigned int t0 = clock_time();
    for (i = 0; i < 8; i++) {
        while (!g_adc_buf[i] && !clock_time_exceed(t0, 20))
            ;
        t0 = clock_time();
        if (g_adc_buf[i] & (1 << 13))
            samples[i] = 0;
        else
            samples[i] = g_adc_buf[i] & 0x1FFF;
    }

    adc_power_on(0);
    adc_aif_set_m_chn_en(0);

    /* Average the middle four samples. (raw * 295) >> 8 gives
     * mV-at-pin given the 1.2 V Vref + 1/8 prescaler + 13-bit ADC. */
    unsigned int avg = (samples[2] + samples[3] + samples[4] + samples[5]) / 4;
    unsigned int pin_mv = (avg * 295) >> 8;
    return pin_mv * BATT_SCALE;
}

static u8 compute_status_byte(void) {
    u32 mv  = batt_read_mv();
    u32 pct = (mv <= BAT_MV_EMPTY) ? 0
            : (mv >= BAT_MV_FULL)  ? 100
            : (mv - BAT_MV_EMPTY) * 100 / (BAT_MV_FULL - BAT_MV_EMPTY);

    u8 s = STATUS_BAT_UPDATES_SUPPORT;
    if      (pct > 80) s |= STATUS_BAT_FULL;
    else if (pct > 50) s |= STATUS_BAT_MEDIUM;
    else if (pct > 30) s |= STATUS_BAT_LOW;
    else               s |= STATUS_BAT_CRITICAL;
    return s;
}

#if !(DEEPSLEEP_CYCLED_ADV)
static int refresh_battery_status(void) {
    tbl_advData[6] = compute_status_byte();
    bls_ll_setAdvData(tbl_advData, sizeof(tbl_advData));
    return 0;   /* 0 -> reschedule with the same interval */
}
#endif

void user_init_normal(void) {
    random_generator_init();

    u8 mac_addr[6];
    mac_addr[5] = public_key[0] | 0xc0;
    mac_addr[4] = public_key[1];
    mac_addr[3] = public_key[2];
    mac_addr[2] = public_key[3];
    mac_addr[1] = public_key[4];
    mac_addr[0] = public_key[5];

    blc_ll_initBasicMCU(mac_addr);
    blc_ll_initAdvertising_module(mac_addr);
    blc_ll_initPowerManagement_module();
    /* Light suspend between adv bursts. 8232 SDK doesn't expose
     * DEEPSLEEP_RETENTION_* like 825x does, so this is as deep as
     * we can go without losing BLE state. Drops avg current from
     * ~2 mA (SUSPEND_DISABLE) to ~200-500 µA. */
    bls_pm_setSuspendMask(SUSPEND_ADV | SUSPEND_CONN);

    /* Build the key portion of the adv payload (static for one boot). */
    memcpy(&tbl_advData[7], &public_key[6], 22);
    tbl_advData[29] = public_key[0] >> 6;

    /* Battery measurement: PB1 is wired to a 1:4 divider from VBAT
     * on the LT715 board. adc_base_init configures the pin as a
     * high-Z analog input; the actual sampling happens in
     * batt_read_mv() via the AIF block. */
    adc_init();
    adc_base_init(BATT_PIN);

#if (DEEPSLEEP_CYCLED_ADV)
    /* Every wake is a cold boot, so the battery level has to be cached
     * across deep sleep — sampling the ADC on all of them would undo the
     * saving we came here for. */
    u32 wakes  = ds_wake_count_read();
    u8  cached = analog_read(DS_REG_STATUS);

    if (!ds_status_is_valid(cached) || (wakes % DS_BATT_EVERY_N) == 0) {
        cached = compute_status_byte();
        analog_write(DS_REG_STATUS, cached);
    }
    tbl_advData[6] = cached;
#else
    tbl_advData[6] = compute_status_byte();
#endif

    bls_ll_setAdvData(tbl_advData, sizeof(tbl_advData));

    u8 status = bls_ll_setAdvParam(
#if (DEEPSLEEP_CYCLED_ADV)
        DS_ADV_INTERVAL,
        DS_ADV_INTERVAL,
#else
        ADV_INTERVAL_2S,
        ADV_INTERVAL_2S,
#endif
        ADV_TYPE_NONCONNECTABLE_UNDIRECTED,
        OWN_ADDRESS_PUBLIC,
        0, NULL,
        BLT_ENABLE_ADV_ALL,
        ADV_FP_NONE);

    if (status != BLE_SUCCESS) {
        while (1);
    }

    rf_set_power_level_index(MY_RF_POWER);
    bls_ll_setAdvEnable(1);

#if (DEEPSLEEP_CYCLED_ADV)
    /* Count this wake, then let main_loop() run out the burst. */
    ds_wake_count_write(wakes + 1);
    ds_adv_start_tick = clock_time();
#else
    blt_soft_timer_init();
    blt_soft_timer_add(refresh_battery_status, BATTERY_REFRESH_US);
#endif
}

void main_loop(void) {
    blt_sdk_main_loop();

#if (DEEPSLEEP_CYCLED_ADV)
    if (clock_time_exceed(ds_adv_start_tick, DS_BURST_US)) {
        bls_ll_setAdvEnable(0);
        /* Does not return: deep sleep powers down the digital core, so
         * the timer wake comes back through cstartup as a fresh boot. */
        cpu_sleep_wakeup(DEEPSLEEP_MODE, PM_WAKEUP_TIMER,
                         clock_time() + DS_SLEEP_US * sys_tick_per_us);
    }
#endif
}
