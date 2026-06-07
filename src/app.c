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

/* LiPo voltage range (assumes single-cell rechargeable). */
#define BAT_MV_EMPTY  3000
#define BAT_MV_FULL   4200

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

static u8 compute_status_byte(void) {
    u32 mv  = adc_set_sample_and_get_result();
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

    /* Battery measurement: VBAT mode samples VCC through the internal
     * 1/8 prescaler — no external divider needed. The pin choice is
     * effectively a scratch GPIO; PB0 matches the FitPro example. */
    adc_init();
    adc_vbat_init(GPIO_PB0);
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
