# FindMy-TLSR8232

Apple FindMy / Offline-Finding beacon firmware for the **Telink TLSR8232**
SoC (FitPro LT715 smartwatch and similar). Ported from
[biemster/tlsr825x_FindMy](https://github.com/biemster/tlsr825x_FindMy).

The accessory broadcasts a P-224 public key in Apple's manufacturer-specific
BLE advertisement format. Any nearby iDevice picks up the advertisement,
encrypts its current location with the key, and uploads the report to Apple's
servers. The owner queries reports with the matching private key.

> See [biemster/FindMy](https://github.com/biemster/FindMy) /
> [seemoo-lab/openhaystack](https://github.com/seemoo-lab/openhaystack) /
> [dchristl/macless-haystack](https://github.com/dchristl/macless-haystack)
> for the host-side toolchain that generates keys and fetches reports.

## Status

MVP — single static key, no rotation, no deep-sleep. Verifies adv format and
MAC override on TLSR8232. Key rotation from a precomputed table is a follow-up.

## Hardware

- Target: TLSR8232 (SoC ID `0x5316`), e.g. FitPro LT715
- Flash: SWire via STM32 USB-to-SWire bridge (see
  [FitPro-LT715-TLSR8232](https://github.com/e-labInnovations/FitPro-LT715-TLSR8232)
  for wiring)

## Build

Uses the same Docker SDK environment as the FitPro repo.

```bash
# inside repo root, with $SDK=/opt/ble_sdk_hawk and tc32-elf-gcc on PATH
make
```

Or via Docker:

```bash
docker run --rm -v $(pwd):/app -it tlsr8232-sdk \
  bash -c 'make -C /app SDK=/opt/ble_sdk_hawk'
```

Output: `_build/FindMy.bin`.

## Inject your FindMy key

Generate a `.keys` file with `FindMy/generate_keys.py` (or openhaystack /
macless-haystack), then:

```bash
tools/prep_fw.py path/to/mykey.keys
```

Produces `FindMy_mykey.bin` with the advertisement key patched in.

## Flash

```bash
python tools/tlsr82-debugger-client.py \
  --serial-port /dev/ttyACM0 \
  write_flash FindMy_mykey.bin
```

(See FitPro-LT715-TLSR8232 repo for the flasher.)

## Layout

```
src/
  main.c        chip init, irq, main loop
  app.c         FindMy adv: MAC override + payload + adv params
  app_config.h  clock + feature flags
tools/
  prep_fw.py    patch .keys advertisement key into firmware bin
Makefile        build against TLSR8232 SDK (ble_sdk_hawk)
```
