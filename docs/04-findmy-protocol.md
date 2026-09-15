# 4. How FindMy works

No cryptography background needed. If you know that "public key" and "private
key" are a pair where one locks and the other unlocks, that is enough.

## The trick

Apple sells a tracker with no GPS, no SIM, and a coin cell that lasts a year.
It works because **it borrows other people's iPhones.**

```
  Your watch                A stranger's iPhone              Apple
      |                             |                          |
      |-- BLE advert: "here is ---> |                          |
      |   my public key P"          |                          |
      |                             | knows its own GPS        |
      |                             | encrypts (lat,lon) with P|
      |                             |                          |
      |                             |--- upload {hash(P),  --> |  stores blob
      |                             |     encrypted blob}      |  (cannot read it)
      |                             |                          |
      |                                                        |
  You, later, on a laptop holding the private key d            |
      |------------ "any reports for hash(P)?" --------------> |
      |<----------- encrypted blobs --------------------------- |
      | decrypt with d -> latitude, longitude
```

Properties worth noticing:

- The watch **transmits only**. It never receives, never knows where it is,
  and never learns that it was seen. That is why it can run on almost no power
  and why the advertisement is non-connectable.
- The stranger's iPhone does this silently, with no app, as part of iOS.
- **Apple cannot read the locations.** It stores blobs indexed by a hash of
  the key. Only the private key holder can decrypt.
- Anyone who hears the advertisement learns a public key and nothing else.

Apple calls this **Offline Finding (OF)**. The protocol was reverse-engineered
by the [OpenHaystack](https://github.com/seemoo-lab/openhaystack) researchers;
this firmware implements the beacon half.

## The 30 bytes

```c
static u8 tbl_advData[] = {
    0x1e,             /* [0]     length: 30 bytes follow            */
    0xff,             /* [1]     AD type: manufacturer specific     */
    0x4c, 0x00,       /* [2..3]  company ID 0x004C = Apple          */
    0x12, 0x19,       /* [4..5]  type 0x12 (OF), length 0x19 (25)   */
    0x00,             /* [6]     status byte (battery)              */
    0, ... 22 bytes,  /* [7..28] public key bytes 6..27             */
    0x00,             /* [29]    top 2 bits of public key byte 0    */
    0x00,             /* [30]    hint, 0 when not paired to an iPhone */
};
```

The first four bytes are plain Bluetooth framing, not Apple's invention. A BLE
advertisement is a list of records, each `[length][type][payload...]`. Type
`0xFF` means "manufacturer specific data", and the first two bytes of such a
record are always the manufacturer's registered ID. `0x004C` is Apple's.
Everything from byte 4 onward is Apple's own format.

## Why the key is split in two

The key is 28 bytes, but only 22 fit in the payload. The other six ride in the
**BLE MAC address**:

```c
mac_addr[5] = public_key[0] | 0xc0;
mac_addr[4] = public_key[1];
mac_addr[3] = public_key[2];
mac_addr[2] = public_key[3];
mac_addr[1] = public_key[4];
mac_addr[0] = public_key[5];
```

Every BLE packet carries a 6-byte source address in its header — it is free
real estate that is transmitted whether you use it or not. Apple puts key
bytes 0..5 there, which buys back six payload bytes.

Two details:

**Reversal.** `public_key[0]` lands in `mac_addr[5]` because BLE transmits
addresses least-significant byte first, while the key is written most-
significant first. Over the air, the order comes out right.

**`| 0xc0`.** BLE requires the top two bits of a "static random address" to be
`11`. Forcing them destroys whatever those two bits of the key were — so they
are re-sent in the payload:

```c
tbl_advData[29] = public_key[0] >> 6;
```

`>> 6` shifts bits 7:6 down to positions 1:0. A receiver reconstructs byte 0
by taking the MAC byte, clearing its top two bits, and OR-ing in byte 29
shifted back up. 6 + 22 = 28: the whole key arrives.

## The status byte

Byte 6 carries the battery level in two bits — see
[note 3](03-firmware-walkthrough.md). Bit 5 set means "this accessory reports
battery state"; bits 7:6 are the level (full / medium / low / critical). The
layout follows `macless-haystack`'s nRF5x implementation.

## How the key gets into the firmware

Here is the part that looks like a hack and is actually the neat bit.

The key in [`src/app.c`](../src/app.c) is a fixed dummy pattern:

```c
static u8 public_key[] = {
    0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
    0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xef, 0xfe, 0xdd,
    0xcc, 0xbb, 0xaa, 0x99, 0x88, 0x77, 0x66, 0x55,
    0x44, 0x33, 0x22, 0x11,
};
```

Those 28 bytes are a **sentinel**: a byte pattern chosen to be recognisable
and to never occur by accident. Because `_build/FindMy.bin` is raw flash
contents (see [note 2](02-build-system.md)), the array sits somewhere in that
file as those exact 28 bytes — and can be found and replaced with a text
editor's worth of effort. That is all
[`tools/prep_fw.py`](../tools/prep_fw.py) does:

```python
fw = bytearray(open(fw_path, 'rb').read())
key_start = fw.find(sentinel)
fw[key_start:key_start + 28] = adv
```

Find the pattern, overwrite it, write out `FindMy_<hash>.bin`.

**Why not just recompile with the real key?** Because then every device needs
its own compile, and the Docker toolchain has to be on the machine that
provisions devices. With the sentinel, you compile once and stamp out as many
uniquely-keyed binaries as you like with a 50-line Python script and no
compiler. Same reason factories flash serial numbers into a fixed offset
rather than rebuilding firmware per unit.

The cost is the comment at the top of `app.c`:

> DO NOT change its byte pattern without updating prep_fw.py

Two copies of the same constant in two languages. If they drift, `prep_fw.py`
prints `Sentinel key bytes not found` and refuses — a loud failure, not a
silent one. You can check by hand:

```bash
python3 -c "
d=open('_build/FindMy.bin','rb').read()
s=bytes([0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88,0x99,0xaa,0xbb,0xcc,0xdd,0xef,
         0xfe,0xdd,0xcc,0xbb,0xaa,0x99,0x88,0x77,0x66,0x55,0x44,0x33,0x22,0x11])
print(d.count(s), hex(d.find(s)))"
# -> 1 0x70e4
```

Exactly one occurrence is what you want.

## The host-side half

Four Python scripts in [`tools/`](../tools/), three of them vendored from
[biemster/FindMy](https://github.com/biemster/FindMy):

| Script | Does |
|---|---|
| `generate_keys.py` | Makes a P-224 keypair, writes a `.keys` file |
| `prep_fw.py` | Stamps the advertisement key into the binary |
| `request_reports.py` | Asks Apple for reports, decrypts them |
| `pypush_gsa_icloud.py` | Handles Apple ID login (used by the above) |

A `.keys` file is three base64 lines:

```
Private key:        <28 bytes — keep secret, this decrypts locations>
Advertisement key:  <28 bytes — this goes in the firmware>
Hashed adv key:     <SHA-256 of the advertisement key — the lookup index>
```

`prep_fw.py` reads only the middle line. The private key never touches the
device — which is the whole point, since the device is the thing you are
prepared to lose.

The `anisette` container in [`docker-compose.yml`](../docker-compose.yml)
exists because Apple's login servers demand tokens that normally only a real
Apple device can produce. It supplies them so a Linux or Mac script can
authenticate.

> `.keys` files and `reports.db` are your private key and your location
> history. Both are gitignored. Keep them that way.

## Why nothing shows up at first

Common reasons, in order of likelihood:

1. **No iPhone has walked past.** Macs scan far less aggressively than
   iPhones. Leave the watch near a phone for half an hour.
2. **The Apple ID has no FindMy device.** The login response omits the
   `searchPartyToken` and `request_reports.py` raises `KeyError`.
3. **Reports take time.** Minutes to an hour before anything is queryable.

Confirm the watch is advertising *first*, with nRF Connect — look for a
manufacturer payload starting `4C 00 12 19`. If that is on screen, the
firmware has done its entire job, and everything else is a host-side problem.

---

Next: [5. Power modes](05-power-modes.md)
