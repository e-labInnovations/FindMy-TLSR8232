# 6. FAQ & gotchas

## Structure

### Why two `.c` files instead of one?

SDK convention, inherited from chips that wake from deep sleep with RAM intact
and need a second, shorter init path. `main.c` is chip bring-up; `app.c` is the
application. Full explanation at the top of
[note 3](03-firmware-walkthrough.md).

### Why is `app.c` the name? Is it special?

No. The Makefile lists it explicitly:

```makefile
APP_SRC = $(SRC_DIR)/main.c $(SRC_DIR)/app.c
```

Rename it and update that line and nothing breaks. The name matches every SDK
example, which is worth more than it sounds when you are cross-referencing
`vendor/5316_ble_sample/app.c` at 2am.

What *is* special is the pair of function names `user_init_normal()` and
`main_loop()`, because `main.c` calls them by name.

### Why must `irq_handler` exist even though it has one line?

`cstartup_5316.S` declares `.extern irq_handler` and jumps to it from the
interrupt vector. If you do not define it, the link fails. It is a hard
dependency of the startup assembly, not a style choice.

### Where is the SDK? I cannot find `bls_ll_setAdvParam` anywhere.

Inside the Docker image, not in this repo:

```bash
docker run --rm tlsr8232-sdk bash -c 'grep -rn "bls_ll_setAdvParam" /opt/ble_sdk_hawk'
docker run --rm tlsr8232-sdk bash -c 'ls /opt/ble_sdk_hawk/drivers/5316/'
```

And be aware the *implementation* of anything starting `bls_`, `blc_`, or
`blt_` is usually not there either — those live in the closed-source
`liblt_5316.a`. You get headers only.

## Build errors

### `undefined reference to 'some_sdk_function'`

You called an SDK function whose `.c` file is not in the Makefile's source
lists. Find it and add it to `DRIVERS_SRC`:

```bash
docker run --rm tlsr8232-sdk bash -c \
  'grep -rln "void i2c_write" /opt/ble_sdk_hawk/drivers/5316/'
```

### `undefined reference to '__divsi3'`

You divided, and `div_mod.S` is not linked. The TC32 CPU has no divide
instruction, so `/` and `%` become function calls. See
[note 2](02-build-system.md). It is already in the Makefile here; this bites
you when starting a fresh project from the SDK template.

### `warning: size of symbol 'blt_rxfifo_b' changed from 1 in main.o to 512 in app.o`

**Harmless. Ignore it.** `ll.h` declares `extern u8 blt_rxfifo_b[]` — an array
of unknown size. `main.c` includes that header and never sees the real
definition, so it records size 1. `app.c` has the `MYFIFO_INIT` macro and
records 512. The linker notices the mismatch, warns, and correctly uses the
real size.

To silence it you would move `MYFIFO_INIT` into a shared header or stop
including `ll.h` from `main.c`. Noted in [`TODO.md`](../TODO.md), not worth
doing yet.

### `warning: implicit declaration of function 'memcpy'` in SDK files

Comes from SDK sources, not ours. Telink's code is not warning-clean. Ignore
warnings whose file path starts `/opt/ble_sdk_hawk/`; pay full attention to
anything under `src/`.

### The build worked yesterday and today it cannot find the compiler

You probably dropped `--platform linux/amd64`. The toolchain is an x86 binary;
on Apple Silicon it needs emulation. See [note 1](01-arduino-to-telink.md).

## Runtime

### How do I print debug output?

You do not — there is no serial console wired up. Options, cheapest first:

1. **Toggle a GPIO** and watch it with an LED or a scope.
2. **Change the advertisement** and watch it in nRF Connect on your phone.
   Put a value into an unused payload byte and read it over the air. This is
   the most useful technique in this project by a wide margin.
3. **Measure current draw** to see which power state the chip reached.
4. **Hang on purpose** with `while (1);` at a suspect line, then check whether
   advertising stopped. Bisection with one bit of output.

### It does not advertise at all. Where do I start?

In order:

1. Did it flash? Re-read the flash and compare bytes.
2. Is `bls_ll_setAdvParam` failing? That path is `while (1);` — a device that
   is powered but silent is consistent with it. Temporarily blink a pin before
   that check to tell "hung there" apart from "never got there".
3. Is the MAC what you expect? nRF Connect shows it. Byte 5 must equal
   `public_key[0] | 0xC0`.
4. Is `blc_app_loadCustomizedParameters()` overwriting the MAC? It can load a
   factory MAC from flash. Ours is set afterwards so it should win, but this
   is still unverified on hardware — see [`TODO.md`](../TODO.md).

### The MAC address changes every boot. Is that a bug?

It should not change — it is derived deterministically from the key. If it
does, `blc_app_loadCustomizedParameters()` is winning, or you are looking at a
*different* nearby device. Filter nRF Connect by the manufacturer payload
`4C 00 12 19` rather than by name.

### Can I connect to it from my phone?

No, by design. It advertises as
`ADV_TYPE_NONCONNECTABLE_UNDIRECTED` — broadcast only. A scanner will see it
but the Connect button will do nothing. This is correct, and it saves power:
the radio never listens for connection requests.

### Why 2 seconds specifically?

It matches what real Apple accessories do, so it looks like normal traffic to
iOS, and it balances discovery rate against battery. It is not magic; see
[note 5](05-power-modes.md) for the trade.

### Why does the battery show the same value for hours?

It is sampled once an hour on purpose:

```c
#define BATTERY_REFRESH_US (60ULL * 60 * 1000000)   /* 1 hour */
```

A LiPo does not move fast, and the ADC read costs energy. Also note Apple's
format has only **two bits** of battery — full / medium / low / critical.
A change from 95% to 85% is invisible by design.

## C things that are new if you came from Arduino

### `static` on a global

```c
static u8 public_key[] = { ... };
```

"Visible only within this file." Nothing to do with `static` inside a function
(which means "keep this variable between calls"). Same keyword, two unrelated
meanings — a known wart of C. Use it on file-level globals by default; it lets
the linker garbage-collect them and prevents name collisions.

### `volatile`

```c
static volatile signed short g_adc_buf[128];
```

"This can change without the compiler seeing it happen." Required for anything
written by hardware or by an interrupt. Without it the optimiser will cache
the value in a register and your wait loop never exits. See
[note 3](03-firmware-walkthrough.md).

### `#if` versus `if`

```c
#if (DEEPSLEEP_CYCLED_ADV)
    ...
#endif
```

`#if` runs **at compile time**. Code in a false branch is not compiled at all
— it does not exist in the binary and does not need to reference things that
exist. That is how one source file produces two genuinely different firmwares
here, and why the deep-sleep build is 840 bytes smaller.

A plain `if` would compile both branches into flash and choose at runtime.
On a chip this small, that difference matters.

### `u8` instead of `uint8_t`

SDK typedefs from `common/types.h`. Identical types, older spelling. Match the
surrounding code.

### `|=` and `&` on bytes

```c
s |= STATUS_BAT_MEDIUM;      // set some bits, leave the rest alone
x = raw & 0x1FFF;            // keep the low 13 bits, clear the rest
if (v & (1 << 13)) { ... }   // test one bit
```

Protocol bytes pack several fields into eight bits, so this is everywhere.
`|` sets, `&` tests and masks, `<<`/`>>` move bits into position.

## Hardware

### Can I brick the watch?

Effectively no. SWire talks to the chip's debug interface, not to your
firmware, so bad firmware is always reflashable. Physical damage from
soldering to the test pads is the real risk.

### Why a 1:4 divider on the battery pin?

The ADC reference is 1.2 V; a LiPo is up to 4.2 V. Feeding it in directly
would exceed the input range and read a flat maximum. The divider scales it to
about 1.05 V, and `BATT_SCALE` multiplies back in software.

### Why PB1?

That is where the divider is on the LT715 board. Hardware decides; the
firmware follows.

## Where to read more

- [`TODO.md`](../TODO.md) — what is done, what is not, and what is still
  unverified on hardware. Read the notes under completed items; several
  record *why* an approach was rejected.
- [`tools/README.md`](../tools/README.md) — the host-side workflow.
- Git history — commits are small and message-first. `git log --oneline` is a
  decent changelog of the power work.
