# TODO

Outstanding work, ordered by dependency. Most of the hardware-in-loop
items must be done on (with FitPro LT715 + SWire bridge attached)

## Bring-up (hardware required)

- [ ] **Flash MVP firmware** to FitPro LT715
  - Generate a `.keys` file with `biemster/FindMy/generate_keys.py`
  - `python3 tools/prep_fw.py path/to/mykey.keys` → `FindMy_mykey.bin`
  - Flash via SWire bridge (see FitPro-LT715-TLSR8232 README)
- [ ] **Confirm advertising in nRF Connect**
  - Look for manufacturer-specific payload starting `4C 00 12 19`
  - Verify BLE MAC byte 5 = `public_key[0] | 0xC0`
  - Verify adv interval ~2s
- [ ] **Confirm Apple network sees the device**
  - Run `biemster/FindMy/request_reports.py` after ~30 min in the wild
  - Expect at least one encrypted location report back

## Likely first-flash issues to debug

- [ ] **`ADV_TYPE_NONCONNECTABLE_UNDIRECTED` (0x03) acceptance**
  - The 8232 ble_adv example only exercises `CONNECTABLE_UNDIRECTED`
  - If `bls_ll_setAdvParam` returns non-zero status, fall back to
    `ADV_TYPE_SCANNABLE_UNDIRECTED` or `CONNECTABLE_UNDIRECTED` and
    leave SMP off
  - LED on PB4 stays HIGH on success, goes LOW on `bls_ll_setAdvParam`
    failure (see `app.c`)
- [ ] **MAC override vs `blc_app_loadCustomizedParameters`**
  - The latter reads frequency-offset + cap-tuning + MAC from flash
  - Our static MAC may be overwritten — verify by sniffing actual MAC
  - If overridden, either skip `blc_app_loadCustomizedParameters` or
    set MAC again after that call
- [ ] **`SUSPEND_DISABLE` keeps radio hot (battery drain)**
  - Acceptable for bring-up
  - Switch to `SUSPEND_ADV | SUSPEND_CONN` once confirmed advertising
- [ ] **2 s adv interval (`ADV_INTERVAL_2S` = 3200 raw units)**
  - Macro doesn't exist in 8232 SDK, we hardcoded the raw value
  - If LL rejects it, fall back to `ADV_INTERVAL_1S` (1600) from the SDK
- [ ] **Linker warnings about `blt_rxfifo_b`/`blt_txfifo_b` size**
  - `main.o` reports size 1, `app.o` reports actual size (512/640)
  - Caused by `ll.h` declaring `extern u8 blt_rxfifo_b[]` in main.c
    before the `MYFIFO_INIT` in app.c is seen
  - Harmless (linker picks the real size) but to silence: move
    `MYFIFO_INIT` into a header or stop including `ll.h` in main.c

## Phase 2: Key rotation from precomputed table

- [ ] Generate N=2880 keys (= ~30 days at 15-min epochs) via biemster's
      generator, dump as a C array
- [ ] Move the 28-byte sentinel into a `keys.h` table (N × 28 bytes)
  - ~80 KB at N=2880 — fits in 128K/512K flash variants
- [ ] Add a 15-minute soft-timer (`blt_soft_timer_*`) that
  - picks next key index
  - rebuilds adv data + MAC
  - re-arms advertising (may need `bls_ll_setAdvEnable(0)` then `(1)`)
- [ ] Update `prep_fw.py` to patch the full table, not just one key

## Phase 3: Power optimization

- [ ] Enable `SUSPEND_ADV` between adv events
- [ ] Investigate deep-retention sleep on 8232 (untested)
  - `pm_is_MCU_deepRetentionWakeup()` exists? grep SDK
  - If yes, restore the `user_init_deepRetn()` path from 825x version
- [ ] Lower RF power to `RF_POWER_m5dBm` or `m9P6dBm` (currently `0dBm`)
  - Trade-off: lower range vs longer battery

## Phase 4: Integration

- [ ] Plug into macless-haystack workflow
  - `.keys` file format compatible already (uses base64
    "Advertisement key:" line — same as biemster)
- [ ] Document watch-side power button / status indicator behavior
  - PB4 LED is currently used for "advParam OK" — consider repurposing
    or removing for production

## Nice-to-have

- [ ] CI workflow that builds the Docker image + `make` in GitHub Actions
- [ ] Strip unused SDK drivers (analog, adc, spi, timer) to shrink bin
  - SPI/ADC/timer not used by FindMy — drop from Makefile DRIVERS_SRC
- [ ] Add `make flash` target that calls the SWire flasher directly
