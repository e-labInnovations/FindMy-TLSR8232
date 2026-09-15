# TODO

Outstanding work, ordered by dependency. Most of the hardware-in-loop
items must be done on (with FitPro LT715 + SWire bridge attached)

## Bring-up (hardware required)

- [x] **Flash MVP firmware** to FitPro LT715
  - Generate a `.keys` file with `biemster/FindMy/generate_keys.py`
  - `python3 tools/prep_fw.py path/to/mykey.keys` → `FindMy_mykey.bin`
  - Flash via SWire bridge (see FitPro-LT715-TLSR8232 README)
- [x] **Confirm advertising in nRF Connect**
  - Look for manufacturer-specific payload starting `4C 00 12 19`
  - Verify BLE MAC byte 5 = `public_key[0] | 0xC0`
  - Verify adv interval ~2s
- [x] **Confirm Apple network sees the device**
  - Run `biemster/FindMy/request_reports.py` after ~30 min in the wild
  - Expect at least one encrypted location report back

## Likely first-flash issues to debug

- [x] **`ADV_TYPE_NONCONNECTABLE_UNDIRECTED` (0x03) acceptance**
  - The 8232 ble_adv example only exercises `CONNECTABLE_UNDIRECTED`
  - If `bls_ll_setAdvParam` returns non-zero status, fall back to
    `ADV_TYPE_SCANNABLE_UNDIRECTED` or `CONNECTABLE_UNDIRECTED` and
    leave SMP off
  - LED on PB4 stays HIGH on success, goes LOW on `bls_ll_setAdvParam`
    failure (see `app.c`)
- [x] **MAC override vs `blc_app_loadCustomizedParameters`**
  - The latter reads frequency-offset + cap-tuning + MAC from flash
  - Our static MAC may be overwritten — verify by sniffing actual MAC
  - If overridden, either skip `blc_app_loadCustomizedParameters` or
    set MAC again after that call
- [x] **`SUSPEND_DISABLE` keeps radio hot (battery drain)**
  - Acceptable for bring-up
  - Switch to `SUSPEND_ADV | SUSPEND_CONN` once confirmed advertising
- [x] **2 s adv interval (`ADV_INTERVAL_2S` = 3200 raw units)**
  - Macro doesn't exist in 8232 SDK, we hardcoded the raw value
  - If LL rejects it, fall back to `ADV_INTERVAL_1S` (1600) from the SDK
- [x] **Linker warnings about `blt_rxfifo_b`/`blt_txfifo_b` size**
  - `main.o` reports size 1, `app.o` reports actual size (512/640)
  - Caused by `ll.h` declaring `extern u8 blt_rxfifo_b[]` in main.c
    before the `MYFIFO_INIT` in app.c is seen
  - Harmless (linker picks the real size) but to silence: move
    `MYFIFO_INIT` into a header or stop including `ll.h` in main.c

## Phase 2: Key rotation from precomputed table

- [x] Generate N=2880 keys (= ~30 days at 15-min epochs) via biemster's
      generator, dump as a C array
- [x] Move the 28-byte sentinel into a `keys.h` table (N × 28 bytes)
  - ~80 KB at N=2880 — fits in 128K/512K flash variants
- [x] Add a 15-minute soft-timer (`blt_soft_timer_*`) that
  - picks next key index
  - rebuilds adv data + MAC
  - re-arms advertising (may need `bls_ll_setAdvEnable(0)` then `(1)`)
- [x] Update `prep_fw.py` to patch the full table, not just one key

## Phase 3: Power optimization

- [x] Enable `SUSPEND_ADV` between adv events
- [x] Investigate deep-retention sleep on 8232 — **not supported, closed**
  - Grepped `ble_sdk_hawk` (drivers/5316, stack, vendor): zero hits for
    `pm_is_MCU_deepRetentionWakeup`, `DEEPSLEEP_RETENTION_*`, `deepRetn`
  - `drivers/5316/pm.h` `SleepMode_TypeDef` offers only `SUSPEND_MODE`
    and `DEEPSLEEP_MODE` — the 825x retention tier does not exist here
  - So the `user_init_deepRetn()` branch in
    `reference/tlsr825x_FindMy/main.c` is deliberately absent from
    `src/main.c`; `SUSPEND_ADV | SUSPEND_CONN` is the floor for a
    continuously-advertising beacon
  - Datasheet 2.4 lists four modes: Active / Idle / Suspend / Deep Sleep.
    Idle + Active are managed by `blt_sdk_main_loop()`; Suspend is what
    we use. Deep Sleep exists but is *not* 825x deep-retention: 1.8 V LDO
    off, digital core powered down, SRAM + BLE stack state lost, 1 ms wake
    ≈ power-up. Only `DEEP_ANA_REG0..10` (analog 0x34-0x3e) survive.
- [x] **Implement deep-sleep-cycled advertising** — built, unmeasured
  - `make DEEPSLEEP_CYCLED_ADV=1`; default 0 keeps the Suspend build
  - Burst 1 s at a 200 ms adv interval (~5 events), then
    `cpu_sleep_wakeup(DEEPSLEEP_MODE, PM_WAKEUP_TIMER, ...)` for 29 s
  - Deep sleep wake is a full reboot, so state lives in the deep analog
    regs: 24-bit wake counter in `DEEP_ANA_REG0..2`, cached battery
    status byte in `DEEP_ANA_REG3` (re-sampled every 120th wake ≈ 1 h).
    Cold-boot garbage is caught by a validity check on the status byte
  - Both configs build clean; key sentinel still patchable by `prep_fw.py`
- [ ] **Measure whether deep-sleep cycling actually wins** (hardware)
  - Rationale is the 10.24 s BLE adv-interval cap, not raw floor current:
    below ~2.5 s cycle the per-wake reboot costs more than the Suspend
    floor it saves. A/B `DEEPSLEEP_CYCLED_ADV=0` vs `=1` on a meter
  - Confirm `liblt_5316.a` doesn't itself use `DEEP_ANA_REG0..3` — SDK
    hits were all in `vendor/` example apps, the lib is closed-source
  - Check 32 k tick drift across deep sleep vs the 15-min key epoch
  - Watch FindMy discovery rate: AirTag advertises every 2 s, a 30 s
    cycle gives a passing iPhone far fewer chances to hear us. Tune
    `DS_BURST_US` / `DS_SLEEP_US` against observed report density
- [ ] `PM_WAKEUP_PAD` deep sleep as a "power off until button press" mode
- [x] Lower RF power to `RF_POWER_m5dBm` or `m9P6dBm` (currently `0dBm`)
  - Trade-off: lower range vs longer battery

## Phase 4: Integration

- [x] Plug into macless-haystack workflow
  - `.keys` file format compatible already (uses base64
    "Advertisement key:" line — same as biemster)
- [x] Document watch-side power button / status indicator behavior
  - PB4 LED is currently used for "advParam OK" — consider repurposing
    or removing for production

## Nice-to-have

- [x] CI workflow that builds the Docker image + `make` in GitHub Actions
- [x] Strip unused SDK drivers (analog, adc, spi, timer) to shrink bin
  - SPI/ADC/timer not used by FindMy — drop from Makefile DRIVERS_SRC
- [x] Add `make flash` target that calls the SWire flasher directly
