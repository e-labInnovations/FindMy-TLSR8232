# 1. Coming from Arduino

## The short version of what changed

| Arduino | Here |
|---|---|
| Arduino IDE | A text editor and `make` |
| `setup()` | `user_init_normal()` in [`src/app.c`](../src/app.c) |
| `loop()` | `main_loop()` in [`src/app.c`](../src/app.c) |
| Arduino core library | Telink's `ble_sdk_hawk` SDK |
| `avr-gcc` / `arm-gcc` | `tc32-elf-gcc` (Telink's own CPU architecture) |
| Upload over USB serial | Flash over SWire with an external bridge |
| `Serial.println()` | Nothing. There is no serial console wired up. |
| `delay(1000)` | `sleep_ms(1000)` — but you almost never want it |
| `millis()` | `clock_time()` — but it counts differently (see below) |
| `uint8_t`, `uint32_t` | `u8`, `u32` (SDK's own typedefs) |
| One `.ino` file | `src/main.c` + `src/app.c` |

Nothing here is *harder* than Arduino. There is just less hidden from you.

## Why there's no Arduino core

Arduino works because someone wrote a support package for your chip: a
bootloader, a `Serial` class, `digitalWrite()`, a board definition, and an
uploader. That package is a large amount of work, and it only exists for chips
people care enough about.

The TLSR8232 is a $0.40 Chinese BLE chip that ships inside fitness trackers.
Nobody wrote an Arduino core for it. What exists instead is Telink's own SDK —
a zip file from a wiki — plus a compiler for Telink's in-house CPU
architecture called **TC32**.

TC32 is not ARM, not AVR, not RISC-V. It is its own instruction set. That is
why you cannot use `arm-none-eabi-gcc` and why there is no PlatformIO entry.
The only compiler that produces TC32 machine code is `tc32-elf-gcc`, which
Telink distributes as a tarball.

## Why Docker

The build needs two things that are annoying to install:

1. `tc32-elf-gcc` — a 2016-era Linux x86 binary. It is not in any package
   manager, and it will not run natively on an Apple Silicon Mac.
2. `ble_sdk_hawk` — the SDK, downloaded from a Chinese wiki as a zip.

[`sdk/Dockerfile`](../sdk/Dockerfile) does both in an Ubuntu image:

```dockerfile
RUN cd /opt && wget .../tc32_gcc_v2.0.tar.bz2 && tar jxvf ...
RUN cd /opt && wget .../8232_BLE_SDK.zip && unzip ...
```

So the toolchain lives in a container, your source lives on your machine, and
you bind-mount one into the other:

```bash
docker run --rm --platform linux/amd64 -v $(pwd):/app -w /app \
  tlsr8232-sdk-amd64 bash -c 'make SDK=/opt/ble_sdk_hawk'
```

`--platform linux/amd64` is there because the compiler is an x86 binary; on an
Apple Silicon Mac, Docker emulates x86 to run it. It is slow but it works.

The important consequence: **the SDK is not in this repo.** If you search the
repo for `bls_ll_setAdvParam` you will find only the call, never the
definition. The definition is inside the container at
`/opt/ble_sdk_hawk/`. To read SDK source:

```bash
docker run --rm tlsr8232-sdk bash -c 'cat /opt/ble_sdk_hawk/drivers/5316/pm.h'
docker run --rm tlsr8232-sdk bash -c 'grep -rn "setAdvParam" /opt/ble_sdk_hawk'
```

Get used to that command. You will use it constantly.

## Why flashing is weird

An Arduino has a **bootloader**: a small program that runs at reset, watches
the USB serial port, and writes incoming bytes to flash. That is why you can
upload with just a USB cable.

This chip has no bootloader. The flash chip is written directly through a
Telink debug protocol called **SWire** — a single-wire interface, electrically
a bit like SWD or 1-Wire. You need a hardware bridge (an STM32 running
Telink's debugger firmware) physically soldered to the watch's test pads.

That also means:

- **You cannot brick it in a way you cannot recover from.** SWire talks to the
  chip, not to your firmware. Bad firmware is always reflashable.
- **You also cannot upload without opening the watch.** Every code change is a
  screwdriver away.
- There is no `Serial.begin()` to receive your output, because there is no USB
  device at all. The chip has a UART, but on this board no pin is broken out
  to anything you can plug in.

## So how do I debug without Serial.print?

This is the single biggest adjustment. Your options, cheapest first:

1. **Blink a GPIO.** The traditional bare-metal `printf`. An earlier version of
   this firmware held PB4 high on success and dropped it low on failure —
   see the removed-LED note in git history (`5b91a79`).
2. **Look at the radio.** You have a BLE sniffer in your pocket. Install
   **nRF Connect** on a phone and watch the advertisement bytes change. If you
   want to signal a value, put it in an unused advertisement byte and read it
   on the phone. This is genuinely how most of this firmware was verified.
3. **Measure current.** A USB power meter or a multimeter in series tells you
   whether the chip reached sleep, whether the radio is stuck on, and whether
   your duty cycle is what you think it is.
4. **Hang deliberately.** `while (1);` at a known place, then check whether the
   device still advertises. Crude bisection, but it works. [`src/app.c`](../src/app.c)
   does exactly this if `bls_ll_setAdvParam` fails.

## `setup()` and `loop()`, renamed

Look at the bottom of [`src/app.c`](../src/app.c):

```c
void user_init_normal(void) { /* ... setup ... */ }

void main_loop(void) {
    blt_sdk_main_loop();
}
```

and at [`src/main.c`](../src/main.c):

```c
user_init_normal();          // <- setup()
while (1) {
    main_loop();             // <- loop()
}
```

Same shape as Arduino. One critical difference:

> **`main_loop()` must return quickly. Every time. No exceptions.**

`blt_sdk_main_loop()` is the BLE stack asking "is it time to transmit? did a
packet arrive? should I sleep now?" Bluetooth is a hard-real-time protocol —
advertisement packets must go out on a schedule measured in microseconds. If
you sit in a `delay(500)` inside `main_loop()`, the stack misses its slot and
the radio silently stops working.

This is called **cooperative multitasking**: nothing preempts your code, so
your code must voluntarily give the CPU back. In Arduino you could get away
with `delay()` because nothing else needed the CPU. Here, something does.

If you want something to happen every N seconds, do not block. Use a soft
timer, exactly as this firmware does for the battery reading:

```c
blt_soft_timer_init();
blt_soft_timer_add(refresh_battery_status, BATTERY_REFRESH_US);
```

`refresh_battery_status` gets called once an hour, from inside
`blt_sdk_main_loop()`, without anything blocking.

## `clock_time()` is not `millis()`

```c
static inline unsigned int clock_time(void) {
    return reg_system_tick;
}
```

It reads a hardware counter directly. Three differences from `millis()`:

1. **Units are ticks, not milliseconds.** The tick rate is a fixed 16 MHz, so
   `sys_tick_per_us == 16`. One millisecond is 16,000 ticks.
2. **It wraps fast.** 32 bits at 16 MHz overflows every ~268 seconds. `millis()`
   takes 49 days. So you must never write `if (clock_time() > deadline)`.
3. **The SDK gives you the wrap-safe comparison:**
   ```c
   clock_time_exceed(reference_tick, span_in_microseconds)
   ```
   Use it. [`src/app.c`](../src/app.c) uses it in both the ADC read loop and
   the deep-sleep burst timer. Subtraction of unsigned values wraps correctly,
   which is why this helper is safe and a naive `>` is not.

## `u8` instead of `uint8_t`

The SDK predates widespread `<stdint.h>` use in embedded code and defines its
own short names in `common/types.h`:

| SDK | Standard C | Meaning |
|---|---|---|
| `u8` | `uint8_t` | unsigned 8-bit, 0..255 |
| `u16` | `uint16_t` | unsigned 16-bit |
| `u32` | `uint32_t` | unsigned 32-bit |
| `s8`/`s16`/`s32` | `int8_t`/... | signed |

They are the same types. Use the SDK spelling in this codebase so it reads
consistently with SDK calls.

---

Next: [2. The build system](02-build-system.md)
