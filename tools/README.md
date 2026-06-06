# tools/

Host-side Python utilities. All four scripts share one venv and one
`requirements.txt`.

| Script | Purpose | Origin |
|---|---|---|
| [`generate_keys.py`](generate_keys.py) | Generate a P-224 keypair → `.keys` file | biemster/FindMy |
| [`prep_fw.py`](prep_fw.py) | Patch advertisement key into `_build/FindMy.bin` | ours |
| [`request_reports.py`](request_reports.py) | Query Apple's network, decrypt reports | biemster/FindMy |
| [`pypush_gsa_icloud.py`](pypush_gsa_icloud.py) | Apple GSA auth helper (used by request_reports.py) | biemster/FindMy |

The three `biemster/FindMy` scripts are vendored verbatim with a one-line
attribution comment. Upstream has no LICENSE file. Full reference copy
lives at [`../reference/FindMy/`](../reference/FindMy/).

## Setup (once)

```bash
# from repo root
python3 -m venv .venv
source .venv/bin/activate
pip install -r tools/requirements.txt
```

## Workflow

### 1. Generate a key

```bash
cd tools
./generate_keys.py -n 1
# -> writes <hash>.keys in the current directory:
#    Private key:        <base64 28-byte d>
#    Advertisement key:  <base64 28-byte P.x>
#    Hashed adv key:     <base64 SHA256(P.x)>
```

The filename is the first 7 chars of the hashed adv key.

### 2. Bake the advertisement key into firmware

```bash
# from repo root, after `make`
python3 tools/prep_fw.py tools/<hash>.keys
# -> writes FindMy_<hash>.bin
```

### 3. Flash via SWire

See the top-level [README](../README.md).

### 4. Query Apple's network

Anisette must be running first:

```bash
# from repo root
docker compose up -d
```

Initialise the sqlite database (one-time):

```bash
cd tools
sqlite3 reports.db 'CREATE TABLE reports (
  id_short TEXT, timestamp INTEGER, datePublished INTEGER,
  payload TEXT, id TEXT, statusCode INTEGER,
  PRIMARY KEY(id_short,timestamp))'
```

Run the query:

```bash
./request_reports.py -t            # -t = trusted-device 2FA (recommended on Mac)
./request_reports.py -t -r         # -r = regenerate auth.json
./request_reports.py -t -H 48      # widen window to 48 hours
```

Decrypted reports are written to `reports.db` (sqlite). Query it
directly:

```bash
sqlite3 reports.db \
  'SELECT datetime(timestamp,"unixepoch"), id_short, payload FROM reports'
```

## Notes

- **Apple ID must have FindMy enabled** on at least one Apple device
  signed in with the same account, otherwise the GSA response misses
  the `searchPartyToken` and `request_reports.py` raises a `KeyError`.
- **The watch must be near an iPhone** for the network to actually
  produce reports. Macs scan but contribute far fewer reports than
  iPhones.
- `.keys` files and `reports.db` are sensitive (private key + your
  device's location). They are gitignored at the repo root.
