# Learning notes

These notes explain this codebase to someone who has written Arduino sketches
but has never touched a bare-metal BLE SoC before. They assume you know what a
variable, a function, and a `for` loop are, and nothing else.

Read them in order. Each one answers the questions the previous one raises.

| # | Note | What it answers |
|---|---|---|
| 1 | [Arduino → Telink](01-arduino-to-telink.md) | Where did `setup()` and `loop()` go? Why is there no IDE? Why Docker? |
| 2 | [The build system](02-build-system.md) | What is the SDK, what does the Makefile actually do, what are all those `-D` flags |
| 3 | [Firmware walkthrough](03-firmware-walkthrough.md) | Every line of `main.c` and `app.c`, explained |
| 4 | [How FindMy works](04-findmy-protocol.md) | Why a 28-byte key becomes a MAC address, what the 30 advertisement bytes mean |
| 5 | [Power modes](05-power-modes.md) | Active / Idle / Suspend / Deep Sleep, and why the code picks the one it picks |
| 6 | [FAQ & gotchas](06-faq.md) | "Why two .c files?", "How do I print debug output?", "Why does the linker warn?" |

## The 30-second version

This firmware turns a cheap fitness tracker into an Apple AirTag clone.

The watch shouts a 28-byte cryptographic public key over Bluetooth every two
seconds. Any iPhone that walks past hears the shout, notes its own GPS
location, encrypts that location *with the key it just heard*, and uploads the
encrypted blob to Apple. The iPhone's owner never knows this happened, and
Apple cannot read the blob.

You — holding the matching private key — later ask Apple's servers "any reports
for this key?", decrypt what comes back, and get a location. The watch itself
has no GPS, no WiFi, and no idea where it is. It only shouts.

That is the whole product. Everything in `src/` exists to shout correctly.
