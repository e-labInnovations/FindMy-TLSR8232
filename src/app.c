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

static int refresh_battery_status(void) {
    tbl_advData[6] = compute_status_byte();
    bls_ll_setAdvData(tbl_advData, sizeof(tbl_advData));
    return 0;   /* 0 -> reschedule with the same interval */
}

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
    tbl_advData[6] = compute_status_byte();

    bls_ll_setAdvData(tbl_advData, sizeof(tbl_advData));

    u8 status = bls_ll_setAdvParam(
        ADV_INTERVAL_2S,
        ADV_INTERVAL_2S,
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

    blt_soft_timer_init();
    blt_soft_timer_add(refresh_battery_status, BATTERY_REFRESH_US);
}

void main_loop(void) {
    blt_sdk_main_loop();
}
