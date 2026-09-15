# FindMy-TLSR8232

Apple FindMy / Offline-Finding beacon firmware for the **Telink TLSR8232**
SoC (FitPro LT715 smartwatch and similar). Ported from
[biemster/tlsr825x_FindMy](https://github.com/biemster/tlsr825x_FindMy).

The accessory broadcasts a P-224 public key in Apple's manufacturer-specific
BLE advertisement format. Any nearby iDevice picks up the advertisement,
encrypts its current location with the key, and uploads the report to Apple's
servers. The owner queries reports with the matching private key.

> Reference repos kept locally (gitignored) in `reference/`:
> [biemster/FindMy](https://github.com/biemster/FindMy),
> [seemoo-lab/openhaystack](https://github.com/seemoo-lab/openhaystack),
> [dchristl/macless-haystack](https://github.com/dchristl/macless-haystack),
> [biemster/tlsr825x_FindMy](https://github.com/biemster/tlsr825x_FindMy),
> [FitPro-LT715-TLSR8232](https://github.com/e-labInnovations/FitPro-LT715-TLSR8232).

## Status

MVP — single static key, no rotation, no deep-sleep. Verifies adv format and
MAC override on TLSR8232. Key rotation from a precomputed table is a follow-up.

## Hardware

- Target: TLSR8232 (SoC ID `0x5316`), e.g. FitPro LT715
- Flash: SWire via STM32 USB-to-SWire bridge (see
  [FitPro-LT715-TLSR8232](https://github.com/e-labInnovations/FitPro-LT715-TLSR8232)
  for wiring)

## Build

```bash
# build SDK image once
cd sdk && docker build --platform linux/amd64 -t tlsr8232-sdk-amd64 . && cd ..

# build firmware
docker run --rm --platform linux/amd64 -v $(pwd):/app -w /app \
  tlsr8232-sdk-amd64 bash -c 'make SDK=/opt/ble_sdk_hawk'
# -> _build/FindMy.bin
```

## Inject your FindMy key

```bash
# one-time venv setup
cd tools
python3 -m venv .venv && source .venv/bin/activate
pip install -r requirements.txt

# generate a keypair
./generate_keys.py -n 1               # -> <hash>.keys

# patch the advertisement key into the firmware (from repo root)
cd ..
python3 tools/prep_fw.py tools/<hash>.keys
# -> FindMy_<hash>.bin
```

## Flash

```bash
# uses the SWire flasher from FitPro-LT715-TLSR8232/tools/
python tlsr82-debugger-client.py \
  --serial-port /dev/ttyACM0 \
  write_flash FindMy_<hash>.bin
```

## Query Apple's network

```bash
# anisette in background (provides Apple GSA spoofing tokens)
docker compose up -d

# one-time sqlite setup
cd tools
sqlite3 reports.db 'CREATE TABLE reports (
  id_short TEXT, timestamp INTEGER, datePublished INTEGER,
  payload TEXT, id TEXT, statusCode INTEGER,
  PRIMARY KEY(id_short,timestamp))'

# auth + fetch (requires Apple ID with FindMy enabled on a real device)
./request_reports.py -t
```

See [tools/README.md](tools/README.md) for the full host-side workflow.

## Learning the codebase

New to bare-metal BLE, or coming from Arduino? Start at
[docs/README.md](docs/README.md) — six notes covering the toolchain, the build
system, a line-by-line walkthrough of both source files, the FindMy protocol,
power modes, and a FAQ of the gotchas.

## Layout

```
src/
  main.c             chip init, irq, main loop
  app.c              FindMy adv: MAC override + payload + adv params
Makefile             build against TLSR8232 SDK (ble_sdk_hawk)
docs/                beginner learning notes (start at docs/README.md)
sdk/
  Dockerfile         Ubuntu 22.04 + tc32-gcc + ble_sdk_hawk
  README.md          build env docs
tools/
  prep_fw.py         patch .keys advertisement key into firmware bin
  generate_keys.py   P-224 keypair generator (vendored from biemster/FindMy)
  request_reports.py query Apple network + decrypt reports
  pypush_gsa_icloud.py  Apple GSA auth helper
  requirements.txt   python deps for all four scripts
  README.md          host-side workflow
docker-compose.yml   anisette-v3-server for Apple GSA token spoofing
TODO.md              punch list
```
