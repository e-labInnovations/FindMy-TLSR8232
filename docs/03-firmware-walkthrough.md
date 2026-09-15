# 3. Firmware walkthrough

Two files. [`src/main.c`](../src/main.c) brings the chip up.
[`src/app.c`](../src/app.c) is the product.

## Why two files at all?

This is the first thing people ask, so: it is a Telink SDK convention, and it
exists because of deep sleep.

On Telink's bigger chips (the 825x family) there are **two ways to arrive at
`main()`**: a real power-on, and a wake from deep sleep with RAM contents
preserved. The second path must skip most initialisation. So the SDK splits
the code:

- `main.c` — runs on *every* arrival. Decides which kind of arrival it was,
  brings up clocks and radio, then calls one of two init functions.
- `app.c` — your application, exposing `user_init_normal()` (cold boot) and,
  on chips that support it, `user_init_deepRetn()` (warm wake).

Look at the reference port we based this on,
[`reference/tlsr825x_FindMy/main.c`](../reference/tlsr825x_FindMy/main.c):

```c
int deepRetWakeUp = pm_is_MCU_deepRetentionWakeup();
...
if (deepRetWakeUp) { user_init_deepRetn(); }
else               { user_init_normal();   }
```

**The 8232 has no such mode**, so our `main.c` has only the one branch. The
two-file split is kept anyway — it matches every SDK example, which matters
when you are copying code from `vendor/5316_ble_sample/` at 2am.

## `src/main.c`, line by line

```c
_attribute_ram_code_ void irq_handler(void) {
    irq_blt_sdk_handler();
}
```

**Every interrupt on this chip lands here.** Not one handler per peripheral
like on ARM — a single entry point that must work out what happened. We hand
that entirely to the BLE stack, because the only interrupts we care about are
the radio's.

`_attribute_ram_code_` copies this function into RAM at startup instead of
running it from flash. Flash reads are slow and, more importantly, flash is
unavailable at certain moments (during a write, or just after a sleep wake).
An interrupt that fires then would crash if its code lived in flash. Radio
interrupts have microsecond deadlines, so this one goes in RAM.

You saw in [note 2](02-build-system.md) why the name is fixed:
`cstartup_5316.S` contains `.extern irq_handler` and jumps to it.

```c
blc_pm_select_internal_32k_crystal();
```

The chip needs a slow clock that keeps running while the fast one is off —
that is what wakes it from sleep. This picks the internal 32 kHz source. The
alternative, an external 32 kHz crystal, is more accurate but the LT715 does
not have one fitted.

```c
cpu_wakeup_init();
```

Power-management bring-up. Among other things it initialises the
`cpu_sleep_wakeup` function pointer that [note 5](05-power-modes.md) uses.
Must run early.

```c
rf_drv_init(RF_MODE_BLE_1M);
```

Configure the radio for Bluetooth Low Energy at 1 Mbit/s. The same radio
hardware can do proprietary 2.4 GHz protocols; this locks it to BLE.

```c
gpio_init();
```

Applies the pin configuration from the SDK's `gpio_default.h` — every pin's
direction, pull-up/pull-down, and whether it is digital or analog. Note the
signature difference from the 825x reference, which passes a flag
(`gpio_init(!deepRetWakeUp)`) to skip re-initialisation on a warm wake. The
8232's version takes no argument, because the 8232 has no warm wake.

```c
#if (CLOCK_SYS_CLOCK_HZ == 16000000)
    clock_init(SYS_CLK_16M_Crystal);
#elif (CLOCK_SYS_CLOCK_HZ == 24000000)
    clock_init(SYS_CLK_24M_Crystal);
#endif
```

Switch the CPU to the crystal oscillator at the configured speed. As covered
in [note 2](02-build-system.md), `CLOCK_SYS_CLOCK_HZ` is 16 MHz, and it comes
from the SDK example's `app_config.h`, not from this repo.

Separately: the *system tick* that `clock_time()` reads is always 16 MHz
regardless of CPU speed. Do not conflate them.

```c
blc_app_loadCustomizedParameters();
```

Reads factory calibration out of the last sector of flash: the crystal's
frequency offset, its load-capacitance trim, and the chip's assigned BLE MAC
address. Every chip is slightly different and Telink measures each one at the
factory.

**This one has a trap relevant to FindMy.** It can load a MAC address from
flash — but we want a MAC derived from our cryptographic key, not the factory
one. Our override happens *later*, in `user_init_normal()`, so it wins. The
ordering matters; swapping those two calls would silently break the beacon.
Verifying this on real hardware is still an open item in
[`TODO.md`](../TODO.md).

```c
user_init_normal();
irq_enable();

while (1) {
#if (MODULE_WATCHDOG_ENABLE)
    wd_clear();
#endif
    main_loop();
}
```

Set the application up, *then* allow interrupts — you do not want a radio
interrupt arriving mid-initialisation. Then loop forever.

`wd_clear()` pets the **watchdog**: a hardware timer that resets the chip if
your code stops petting it — a deadlock escape hatch, so a hang reboots into a
working beacon instead of sitting dead in your pocket.

Worth knowing: **it is currently switched off.** The example config we inherit
sets `MODULE_WATCHDOG_ENABLE 0`, so that `#if` compiles the call away and there
is no watchdog protection at all. Turning it on is a reasonable hardening step
once the firmware is otherwise stable.

```bash
docker run --rm tlsr8232-sdk bash -c \
  'grep -n MODULE_WATCHDOG_ENABLE /opt/ble_sdk_hawk/vendor/5316_ble_sample/app_config.h'
# -> #define MODULE_WATCHDOG_ENABLE	0
```

## `src/app.c`

### The FIFOs

```c
MYFIFO_INIT(blt_rxfifo, 64, 8);
MYFIFO_INIT(blt_txfifo, 40, 16);
```

A macro that declares a ring buffer plus its bookkeeping. Receive: 8 slots of
64 bytes. Transmit: 16 slots of 40 bytes.

**The stack does not allocate these; you do.** `liblt_5316.a` declares them
`extern` and expects your application to provide them, which lets the same
stack binary serve a beacon that needs 512 bytes and a data-heavy device that
needs several kilobytes. There is no `malloc` here — all memory is decided at
compile time.

(This is also the source of the harmless linker warning about
`blt_rxfifo_b` — see [note 6](06-faq.md).)

### The advertisement payload

```c
static u8 tbl_advData[] = {
    0x1e,             /* length 30 */
    0xff,             /* manufacturer specific */
    0x4c, 0x00,       /* Apple company ID */
    0x12, 0x19,       /* Offline Finding type + length */
    0x00,             /* status */
    0,0, ... 22 zero bytes ...
    0x00,             /* top 2 bits of public_key[0] */
    0x00,             /* hint */
};
```

These 30 bytes are the entire product. [Note 4](04-findmy-protocol.md)
explains every one of them. For now: it is a fixed-layout structure that Apple
devices recognise, and the zeros get filled with key material at startup.

### Reading the battery

```c
static volatile signed short g_adc_buf[128];
```

`volatile` means "this memory can change without the compiler seeing an
assignment, so never cache it in a register, and never optimise the read
away." The ADC's audio-interface block writes into this buffer by itself,
in the background. Without `volatile`, `-O2` would look at

```c
while (!g_adc_buf[i] && !clock_time_exceed(t0, 20)) ;
```

conclude nothing inside the loop modifies `g_adc_buf[i]`, and turn it into an
infinite loop. This is the classic embedded C bug. Any variable shared with
hardware or with an interrupt handler needs `volatile`.

```c
for (i = 0; i < 8; i++) {
    while (!g_adc_buf[i] && !clock_time_exceed(t0, 20)) ;
    ...
}
```

Wait for each sample to land, with a 20 µs timeout so a dead ADC cannot hang
the firmware. Note the timeout is *per sample* — `t0` is reset each iteration.

```c
if (g_adc_buf[i] & (1 << 13))
    samples[i] = 0;
else
    samples[i] = g_adc_buf[i] & 0x1FFF;
```

The ADC is 13 bits wide inside a 16-bit word. Bit 13 is a sign bit; a negative
reading is nonsense for a battery, so clamp to zero. `& 0x1FFF` keeps the
low 13 bits (`0x1FFF` == `0b1111111111111`) and discards the flag bits above.

If bitmasks are new: `&` keeps bits that are 1 in both operands, so ANDing
with `0x1FFF` zeroes everything from bit 13 up. `(1 << 13)` is a single 1 bit
in position 13, so ANDing with it tests just that bit.

```c
unsigned int avg = (samples[2] + samples[3] + samples[4] + samples[5]) / 4;
unsigned int pin_mv = (avg * 295) >> 8;
return pin_mv * BATT_SCALE;
```

Take eight samples, throw away the first two and last two, average the middle
four. The first readings after powering up an ADC are garbage while the
sample-and-hold settles — discarding them is standard practice.

`(avg * 295) >> 8` is fixed-point arithmetic: multiply by 295/256 ≈ 1.152 to
convert raw counts to millivolts at the pin, given a 1.2 V reference, a 1/8
input divider, and 13-bit resolution. `>> 8` is a divide by 256 that costs one
instruction, whereas `/ 256` would call `__udivsi3` (see
[note 2](02-build-system.md)).

`BATT_SCALE` is 4 because the LT715 board has a 1:4 resistor divider between
the battery and PB1 — the pin only ever sees a quarter of the real voltage.

### Turning millivolts into two bits

```c
u8 s = STATUS_BAT_UPDATES_SUPPORT;      // 0x20
if      (pct > 80) s |= STATUS_BAT_FULL;      // 0x00
else if (pct > 50) s |= STATUS_BAT_MEDIUM;    // 0x40
else if (pct > 30) s |= STATUS_BAT_LOW;       // 0x80
else               s |= STATUS_BAT_CRITICAL;  // 0xC0
```

Apple's format gives the battery exactly two bits. `|=` sets bits without
disturbing others. Bit 5 (`0x20`) tells Apple "I do report battery"; bits 7:6
carry the level. So the byte is only ever `0x20`, `0x60`, `0xA0`, or `0xE0` —
a property the deep-sleep code later exploits as a validity check.

### `user_init_normal()`

```c
random_generator_init();
```

Seed the hardware RNG. The BLE stack uses it for advertisement timing jitter,
which the spec requires so that two nearby beacons do not collide forever.

```c
u8 mac_addr[6];
mac_addr[5] = public_key[0] | 0xc0;
mac_addr[4] = public_key[1];
...
mac_addr[0] = public_key[5];
```

**The BLE MAC address is the first six bytes of the cryptographic key.** Note
the reversal: `public_key[0]` goes into `mac_addr[5]`, because BLE transmits
addresses little-endian while the key is written big-endian.

`| 0xc0` forces the top two bits of the most significant byte to `1`, which in
BLE marks the address as a *static random address*. Apple's protocol requires
it. Those two bits are overwritten in the MAC, so they are re-sent separately
inside the payload at `tbl_advData[29]` — nothing is lost.

```c
blc_ll_initBasicMCU(mac_addr);
blc_ll_initAdvertising_module(mac_addr);
blc_ll_initPowerManagement_module();
bls_pm_setSuspendMask(SUSPEND_ADV | SUSPEND_CONN);
```

Bring up the link layer, the advertising module, and power management, then
allow the stack to sleep between advertising events. See
[note 5](05-power-modes.md).

```c
memcpy(&tbl_advData[7], &public_key[6], 22);
tbl_advData[29] = public_key[0] >> 6;
```

Copy key bytes 6..27 into the payload, then stash the two bits that the MAC
address clobbered. 6 bytes in the MAC + 22 in the payload = 28. The whole key
is transmitted, just split across two places.

```c
u8 status = bls_ll_setAdvParam(
    ADV_INTERVAL_2S, ADV_INTERVAL_2S,
    ADV_TYPE_NONCONNECTABLE_UNDIRECTED,
    OWN_ADDRESS_PUBLIC,
    0, NULL,
    BLT_ENABLE_ADV_ALL,
    ADV_FP_NONE);
```

- **`ADV_INTERVAL_2S`** twice — minimum and maximum interval. The stack picks
  randomly between them; equal values mean a fixed 2 s. Units are 0.625 ms, so
  the value is 3200. The SDK only defines constants up to `ADV_INTERVAL_1S`,
  which is why `app.c` defines this one itself.
- **`ADV_TYPE_NONCONNECTABLE_UNDIRECTED`** — "I am broadcasting; do not try to
  connect to me." Correct for a beacon, and it saves power: the radio never
  has to listen for connection requests. This was flagged as a risk during
  bring-up because the SDK's own example only ever uses the connectable type.
- **`OWN_ADDRESS_PUBLIC`** — use the address we passed to
  `blc_ll_initAdvertising_module`. (Our `| 0xc0` makes it *look* like a static
  random address to scanners, which is what Apple wants.)
- **`BLT_ENABLE_ADV_ALL`** — advertise on all three channels (37, 38, 39).
  Three transmissions per event, three chances to be heard.

```c
if (status != BLE_SUCCESS) {
    while (1);
}
```

Deliberate hang. With no serial port, "device stops advertising" *is* the
error message — see the debugging section of [note 1](01-arduino-to-telink.md).
Because the watchdog is disabled in this configuration, this really does stop
forever rather than rebooting into a loop.

```c
rf_set_power_level_index(MY_RF_POWER);
bls_ll_setAdvEnable(1);
```

Set transmit power (currently 0 dBm, the maximum) and start advertising. From
here the stack drives everything; `main_loop()` just keeps servicing it.

```c
blt_soft_timer_init();
blt_soft_timer_add(refresh_battery_status, BATTERY_REFRESH_US);
```

Re-read the battery once an hour. The callback returns `0`, which tells the
soft-timer framework "reschedule me with the same interval."

### `main_loop()`

```c
void main_loop(void) {
    blt_sdk_main_loop();
}
```

In the default build, that is the entire loop. Everything visible — the
advertisement every two seconds, the hourly battery refresh, sleeping between
events — happens inside that one call.

The deep-sleep build adds a few lines here; [note 5](05-power-modes.md)
covers them.

---

Next: [4. How FindMy works](04-findmy-protocol.md)
