# 2. The build system

Arduino hides the build. Here it is one [`Makefile`](../Makefile), about 80
lines, and you can read all of it. This note walks through it.

## What a build actually is

Four steps, always, in every C project:

1. **Preprocess** — paste `#include`d files in, expand `#define`s.
2. **Compile** — turn each `.c` into a `.o` (machine code for one file, with
   holes where it calls things it cannot see yet).
3. **Link** — stitch all the `.o` files plus libraries into one program,
   filling in the holes, and place everything at real memory addresses.
4. **Objcopy** — strip the ELF debug wrapper down to the raw bytes that go
   into flash.

Arduino does all four when you press ▶. Here:

```
_build/app.o      <- compile src/app.c
_build/main.o     <- compile src/main.c
_build/drivers/*  <- compile the SDK driver .c files we use
_build/FindMy     <- link everything (this is an ELF file)
_build/FindMy.bin <- objcopy -O binary (this is what gets flashed)
```

## The three tools

```makefile
CC  = $(TC32_HOME)/bin/tc32-elf-gcc
LD  = $(TC32_HOME)/bin/tc32-elf-ld
CP  = $(TC32_HOME)/bin/tc32-elf-objcopy
```

Compiler, linker, and the ELF→binary converter. All three are TC32 builds.
`TC32_HOME` is set to `/opt/tc32` inside the Docker image.

## The compile flags

```makefile
CCFLAGS = -Wall -std=gnu99 \
          -DMCU_STARTUP_5316 -D__TL_LIB_5316__ -D__PROJECT_5316_BLE_SAMPLE__ \
          -DBLT_SOFTWARE_TIMER_ENABLE=1 \
          -DDEEPSLEEP_CYCLED_ADV=$(DEEPSLEEP_CYCLED_ADV) \
          -I $(SDK)/ -I $(SRC_DIR)/ \
          -ffunction-sections -fdata-sections
```

One at a time:

- **`-Wall`** — turn on warnings. Always.
- **`-std=gnu99`** — C99 plus GNU extensions. The SDK needs the extensions.
- **`-DMCU_STARTUP_5316`** — the SDK's startup assembly file supports several
  chips in one file, switched by `#if`. This picks the 8232 (internally called
  5316) variant. Without it you get a program with no reset vector.
- **`-D__TL_LIB_5316__`** — same idea for the SDK headers: select the 8232's
  register map and function prototypes.
- **`-D__PROJECT_5316_BLE_SAMPLE__`** — this one surprises people. The SDK has
  no default configuration. `vendor/common/user_config.h` is a chain of
  `#elif`s that picks an `app_config.h` based on which project macro you
  defined:

  ```c
  #elif(__PROJECT_5316_BLE_SAMPLE__)
      #include "vendor/5316_ble_sample/app_config.h"
  ```

  That file is where `CLOCK_SYS_CLOCK_HZ = 16000000` comes from, along with a
  hundred other settings. We are borrowing an example project's configuration
  rather than writing our own. It works, and it is one less file to maintain —
  but it does mean **some of our configuration lives inside the Docker image,
  not in this repo.** If a setting seems to come from nowhere, look there.
- **`-DBLT_SOFTWARE_TIMER_ENABLE=1`** — compiles in `blt_soft_timer_*`, which
  we use for the hourly battery refresh. Off by default in the SDK.
- **`-DDEEPSLEEP_CYCLED_ADV=...`** — ours. See [note 5](05-power-modes.md).
- **`-I $(SDK)/`** — where to find `#include "drivers/5316/pm.h"` and friends.
- **`-ffunction-sections -fdata-sections`** — put every function and every
  global in its own linker section. Useless alone; pairs with `--gc-sections`
  below.

## The link flags

```makefile
LDFLAGS = --gc-sections -T $(SDK)/boot.link
LIB     = $(SDK)/proj_lib/liblt_5316.a
```

- **`--gc-sections`** — garbage-collect sections nothing references. Combined
  with the two `-f*-sections` flags above, this is dead-code elimination: you
  can `#include` a driver you barely use and only pay for the functions you
  actually call. On a chip with tens of kilobytes of flash this matters.
- **`-T $(SDK)/boot.link`** — the **linker script**. Arduino has one too; you
  never see it. It is the document that says "flash starts at address 0x0",
  "the interrupt vector table goes first", "RAM starts here". Its first real
  line is:

  ```
  ENTRY(__start)
  SECTIONS { . = 0x0; .vectors : { *(.vectors) ...
  ```

  Reset jumps to address 0, address 0 must hold the vector table, and the
  vector table's first entry must reach `__start`. The linker script enforces
  that.
- **`liblt_5316.a`** — **the Bluetooth stack, as a closed-source binary.**
  Telink ships the link layer, controller, and host as a precompiled archive.
  You get headers and no source. Every `bls_*`, `blc_*`, and `blt_*` function
  lives in here.

  Practical consequence: when something misbehaves inside the stack you cannot
  read the code to find out why. You are limited to what the headers document
  and what you can observe. This is normal for BLE chips and it is why
  [note 6](06-faq.md) leans so hard on "watch it with nRF Connect."

## The source lists

```makefile
DRIVERS_SRC = $(SDK)/drivers/5316/gpio.c analog.c clock.c bsp.c flash.c spi.c timer.c adc.c
COMMON_SRC  = $(SDK)/common/string.c utility.c
VENDORS_SRC = $(SDK)/vendor/common/blt_common.c blt_soft_timer.c
APP_SRC     = src/main.c src/app.c
```

Note what this implies: **you list SDK source files yourself.** There is no
"include the whole SDK" option. If you call a function from `i2c.c` and forget
to add `i2c.c` to `DRIVERS_SRC`, you get an "undefined reference" at link time.

That is the single most common build error a newcomer hits. The fix is always
the same: find which SDK `.c` defines the symbol, add it to the list.

```bash
docker run --rm tlsr8232-sdk bash -c \
  'grep -rln "void adc_base_init" /opt/ble_sdk_hawk/drivers/5316/'
```

## Two files you would never guess you need

```makefile
STARTUP_SRC = $(SDK)/boot/5316/cstartup_5316.S
DIVMOD_SRC  = $(SDK)/div_mod.S
```

**`cstartup_5316.S`** is the code that runs between power-on and `main()`.
It builds the interrupt vector table, sets up the stack pointer, copies
initialised globals from flash into RAM, zeroes the `.bss` section, and then:

```asm
tjl  main
```

It also contains `tjl irq_handler` in the interrupt path, with
`.extern irq_handler` at the top. That is *why* [`src/main.c`](../src/main.c)
must define a function with exactly that name — the assembly references it, so
the link fails without it. It is not a convention; it is a hard dependency.

**`div_mod.S`** is stranger. The TC32 CPU **has no divide instruction.** When
you write `a / b` in C, the compiler cannot emit a single opcode; it emits a
call to a helper named `__divsi3`. That helper has to come from somewhere.
On most platforms it comes from libgcc; here Telink ships hand-written TC32
versions:

```asm
.global __modsi3
.global __divsi3
.global __umodsi3
.global __udivsi3
```

Forget to link `div_mod.S` and any code containing `/` or `%` fails with
"undefined reference to `__divsi3`". [`src/app.c`](../src/app.c) divides in
`compute_status_byte()` and in the wake counter, so this file is required.

It is also a performance note: **division on this chip is a function call,
not an instruction.** Prefer shifts when the divisor is a power of two. That
is why the ADC conversion is written `(avg * 295) >> 8` rather than
`avg * 295 / 256`.

## Building

```bash
# once: build the toolchain image
cd sdk && docker build --platform linux/amd64 -t tlsr8232-sdk-amd64 . && cd ..

# every time
docker run --rm --platform linux/amd64 -v $(pwd):/app -w /app \
  tlsr8232-sdk-amd64 bash -c 'make SDK=/opt/ble_sdk_hawk'
```

`SDK=/opt/ble_sdk_hawk` must be passed explicitly — the Makefile has no
default for it, deliberately, so the build fails loudly rather than quietly
using the wrong SDK.

Optional variable:

```bash
make SDK=/opt/ble_sdk_hawk DEEPSLEEP_CYCLED_ADV=1
```

Output is `_build/FindMy.bin`. About 30 KB.

## Why the output is a `.bin` and not a `.hex`

An Intel `.hex` file is text: addresses plus data plus checksums. Arduino uses
it because `avrdude` speaks it.

The SWire flasher here takes raw bytes and a start address instead, so the
Makefile's last step throws the ELF wrapper away:

```makefile
$(CP) -O binary $< $@
```

The resulting file *is* the flash contents, byte for byte, starting at
address 0. That property is what makes [`tools/prep_fw.py`](../tools/prep_fw.py)
possible — see [note 4](04-findmy-protocol.md).

---

Next: [3. Firmware walkthrough](03-firmware-walkthrough.md)
