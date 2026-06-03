# Host-side tooling

Laptop-side scripts for the FindMy workflow. Two ecosystems are
vendored as submodules — pick whichever fits your taste; the `.keys`
file format is **identical** so either one can produce input for
[`../tools/prep_fw.py`](../tools/prep_fw.py).

| | `FindMy/` (biemster) | `macless-haystack/` (dchristl) |
|---|---|---|
| UX | Python CLI + sqlite | Docker compose + Flutter app |
| Anisette | Run separately | Bundled in compose stack |
| Key gen | `generate_keys.py` | `generate_keys.py` *and* in Flutter app |
| View reports | Query sqlite | Map view in Flutter |
| Hackability | High (~50 lines/script) | Lower (Docker + Dart) |
| LICENSE | None upstream | AGPL-3.0 |

The chip-side firmware lives in [../src/](../src/); these scripts run on
your laptop, not on the watch.

## First-time setup (common)

```bash
git submodule update --init --recursive
```

You'll also need an Apple ID with SMS 2FA enabled (both ecosystems
require this).

---

## Path A — biemster/FindMy (Python CLI)

### Deps

```bash
pip install -r requirements.txt

# anisette server (separate process)
git clone https://github.com/Dadoum/anisette-v3-server
# follow its README to build/run
```

### Workflow

```bash
# 1. generate a key
cd host/FindMy
./generate_keys.py -n 1
# writes <hash>.keys:
#   Private key:        <base64 28-byte d>
#   Advertisement key:  <base64 28-byte P.x>
#   Hashed adv key:     <base64 SHA256(P.x)>

# 2. bake into firmware (from repo root)
cd ../..
python3 tools/prep_fw.py host/FindMy/<hash>.keys
# -> FindMy_<hash>.bin

# 3. flash via SWire (see top-level README)

# 4. once flashed and seeded, fetch reports
sqlite3 reports.db 'CREATE TABLE reports (
  id_short TEXT, timestamp INTEGER, datePublished INTEGER,
  payload TEXT, id TEXT, statusCode INTEGER,
  PRIMARY KEY(id_short,timestamp))'
../anisette-v3-server/anisette-v3-server &
cd host/FindMy && ./request_reports.py
```

---

## Path B — macless-haystack (Docker + Flutter)

### Workflow

```bash
# 1. spin up the Docker stack (anisette + endpoint proxy)
cd host/macless-haystack
docker compose up -d

# 2. generate a key (either via Flutter app OR the script)
./generate_keys.py -n 1
# same .keys format as Path A

# 3. bake into firmware (from repo root)
cd ../..
python3 tools/prep_fw.py host/macless-haystack/<hash>.keys

# 4. flash via SWire

# 5. install the Flutter app on your phone, point it at the
#    endpoint server, import the .keys file, view reports on map
```

See [host/macless-haystack/README.md](macless-haystack/README.md) for
full Docker + Flutter setup details.

---

## Which to pick?

- **First time / non-developer**: macless-haystack. Map UI, no shell
  babysitting, one `docker compose up`.
- **Tinkering / understanding the protocol**: biemster/FindMy. The
  Python is short and readable — `request_reports.py` is ~140 lines
  and shows the full ECDH + AES-GCM decryption inline.
- **Production deployment**: macless-haystack. Stable endpoint, more
  active maintenance, easier to share with non-technical owners.
