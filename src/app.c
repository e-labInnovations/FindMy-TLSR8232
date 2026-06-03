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
#include "drivers/5316/random.h"
#include "stack/ble/ble_common.h"
#include "stack/ble/ll/ll.h"
#include "vendor/common/blt_common.h"

MYFIFO_INIT(blt_rxfifo, 64, 8);
MYFIFO_INIT(blt_txfifo, 40, 16);

#define PIN_LED         GPIO_PB4
#define MY_RF_POWER     RF_POWER_0dBm

/* 8232 SDK only defines up to ADV_INTERVAL_1S (1600 * 0.625ms). FindMy
 * uses a 2s adv interval; raw units are 0.625ms. */
#ifndef ADV_INTERVAL_2S
#define ADV_INTERVAL_2S 3200
#endif

static u8 public_key[] = {
    0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
    0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xef, 0xfe, 0xdd,
    0xcc, 0xbb, 0xaa, 0x99, 0x88, 0x77, 0x66, 0x55,
    0x44, 0x33, 0x22, 0x11,
};

static void led_init(void) {
    gpio_set_func(PIN_LED, AS_GPIO);
    gpio_set_output_en(PIN_LED, 1);
    gpio_set_input_en(PIN_LED, 0);
    gpio_write(PIN_LED, 1);
}

void user_init_normal(void) {
    random_generator_init();
    led_init();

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
    bls_pm_setSuspendMask(SUSPEND_DISABLE);

    u8 tbl_advData[] = {
        0x1e,             /* length 30 */
        0xff,             /* manufacturer specific */
        0x4c, 0x00,       /* Apple company ID */
        0x12, 0x19,       /* Offline Finding type + length */
        0x00,             /* status */
        0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,      /* 22 bytes of public_key[6..27] */
        0x00,             /* top 2 bits of public_key[0] */
        0x00,             /* hint */
    };

    memcpy(&tbl_advData[7], &public_key[6], 22);
    tbl_advData[29] = public_key[0] >> 6;

    bls_ll_setAdvData((u8 *)tbl_advData, sizeof(tbl_advData));

    u8 status = bls_ll_setAdvParam(
        ADV_INTERVAL_2S,
        ADV_INTERVAL_2S,
        ADV_TYPE_NONCONNECTABLE_UNDIRECTED,
        OWN_ADDRESS_PUBLIC,
        0, NULL,
        BLT_ENABLE_ADV_ALL,
        ADV_FP_NONE);

    if (status != BLE_SUCCESS) {
        gpio_write(PIN_LED, 0);
        while (1);
    }

    rf_set_power_level_index(MY_RF_POWER);
    bls_ll_setAdvEnable(1);
}

void main_loop(void) {
    blt_sdk_main_loop();
}
