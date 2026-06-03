# Host-side tooling

Laptop-side scripts for the FindMy workflow:

- **`FindMy/`** — submodule of [biemster/FindMy](https://github.com/biemster/FindMy)
  - `generate_keys.py` — creates `.keys` files (P-224 keypair + base64)
  - `request_reports.py` — queries Apple's network and decrypts reports
  - `pypush_gsa_icloud.py` — iCloud auth helper (used by `request_reports.py`)

The chip-side firmware lives in [../src/](../src/); these scripts run on
your laptop, not on the watch.

## First-time setup

```bash
# pull the submodule
git submodule update --init --recursive

# install python deps
pip install -r requirements.txt

# anisette server (needed by request_reports.py)
git clone https://github.com/Dadoum/anisette-v3-server
# follow its README to build/run
```

You'll also need an Apple ID with SMS 2FA enabled.

## Workflow

### 1. Generate a key

```bash
cd host/FindMy
./generate_keys.py -n 1
# -> writes <hash>.keys with 3 lines:
#    Private key:        <base64 28-byte d>
#    Advertisement key:  <base64 28-byte P.x>
#    Hashed adv key:     <base64 SHA256(P.x)>
```

### 2. Bake the advertisement key into firmware

```bash
cd ../../          # back to repo root
python3 tools/prep_fw.py host/FindMy/<hash>.keys
# -> writes FindMy_<hash>.bin
```

### 3. Flash via SWire (see top-level README)

### 4. Wait, then query reports

```bash
# in one shell
../anisette-v3-server/anisette-v3-server

# in another, from host/FindMy/
./request_reports.py
# -> writes reports.db (sqlite) with decrypted lat/lon
```

## Notes

- `request_reports.py` requires `sqlite3 reports.db 'CREATE TABLE reports
  (id_short TEXT, timestamp INTEGER, datePublished INTEGER, payload TEXT,
  id TEXT, statusCode INTEGER, PRIMARY KEY(id_short,timestamp))'` once
  before first run. See biemster/FindMy README.
- Alternative: macless-haystack
  ([dchristl/macless-haystack](https://github.com/dchristl/macless-haystack))
  has a nicer Docker compose + Flutter UI. The `.keys` file format is
  compatible.
