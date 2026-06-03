#include "tl_common.h"
#include "drivers/5316/bsp.h"
#include "drivers/5316/clock.h"
#include "drivers/5316/compiler.h"
#include "drivers/5316/driver_5316.h"
#include "drivers/5316/gpio.h"
#include "stack/ble/ble_common.h"
#include "stack/ble/ll/ll.h"
#include "vendor/common/blt_common.h"

extern void user_init_normal(void);
extern void main_loop(void);

_attribute_ram_code_ void irq_handler(void) {
    irq_blt_sdk_handler();
}

int main(void) {
    blc_pm_select_internal_32k_crystal();
    cpu_wakeup_init();

    rf_drv_init(RF_MODE_BLE_1M);

    gpio_init();

#if (CLOCK_SYS_CLOCK_HZ == 16000000)
    clock_init(SYS_CLK_16M_Crystal);
#elif (CLOCK_SYS_CLOCK_HZ == 24000000)
    clock_init(SYS_CLK_24M_Crystal);
#endif

    blc_app_loadCustomizedParameters();

    user_init_normal();

    irq_enable();

    while (1) {
#if (MODULE_WATCHDOG_ENABLE)
        wd_clear();
#endif
        main_loop();
    }
}
