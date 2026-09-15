# 5. Power modes

A tracker that flattens its battery in a week is useless. This note is about
the single decision that dominates battery life.

## Why Arduino never made you think about this

An Arduino Uno draws about 45 mA doing nothing, forever. Sleep modes exist on
AVR but almost nobody uses them, because the board is on USB or a 9 V battery
and nobody cares.

Here the whole device runs from a small LiPo and is expected to last months.
The radio bursts are unavoidable. **Everything else must be as close to zero
as possible.** Power is not an optimisation; it is the design.

## The four modes

The TLSR8232 datasheet (§2.4) lists four:

| Mode | CPU | Radio | 1.8 V core LDO | RAM | Wake time |
|---|---|---|---|---|---|
| **Active** | running | usable | on | kept | — |
| **Idle** | stalled | usable | on | kept | negligible |
| **Suspend** | clock stopped | powered down | **on** | **kept** | ~400 µs |
| **Deep Sleep** | powered down | powered down | **off** | **lost** | ~1 ms |

Active and Idle are managed for you inside `blt_sdk_main_loop()`. The real
choice is Suspend versus Deep Sleep, and the row that decides it is **RAM**.

- **Suspend** keeps the core powered. Variables survive, the BLE stack's state
  survives, and waking resumes mid-function as if nothing happened.
- **Deep Sleep** cuts power to the digital core. Everything in RAM is gone.
  Waking is not a resume — it is a **reboot**, running `cstartup_5316.S` and
  `main()` from the top, about as expensive as a power-on.

Only eleven bytes survive deep sleep: a handful of analog registers at
addresses `0x34`–`0x3e`, which live in the always-on power domain.

## What the code does by default

```c
blc_ll_initPowerManagement_module();
bls_pm_setSuspendMask(SUSPEND_ADV | SUSPEND_CONN);
```

"You may enter Suspend between advertising events, and during connection idle
time." The stack then handles it: transmit on three channels, suspend, wake
400 µs before the next event, repeat.

The alternative is `SUSPEND_DISABLE`, which keeps everything powered between
events. That was the bring-up setting — simpler, and it removes sleep from the
list of suspects when something does not work. It was switched on in commit
`d44b78f` once advertising was confirmed.

## The trap: "deep sleep" means two different things

If you read the 825x version of this firmware in
[`reference/tlsr825x_FindMy/main.c`](../reference/tlsr825x_FindMy/main.c) you
will see this, and wonder why our `main.c` lacks it:

```c
int deepRetWakeUp = pm_is_MCU_deepRetentionWakeup();
...
if (deepRetWakeUp) { user_init_deepRetn(); }
else               { user_init_normal();   }
```

That is **deep sleep with retention** — a fifth mode, on the bigger 825x
chips, that powers down nearly everything *but keeps a slice of SRAM alive*.
It gets deep-sleep current with a resume rather than a reboot. Best of both.

**The 8232 does not have it.** Not "we did not implement it" — the silicon
lacks it and the SDK has no API for it:

```bash
docker run --rm tlsr8232-sdk bash -c \
  'grep -rn "deepRetention\|DEEPSLEEP_RETENTION\|pm_is_MCU" /opt/ble_sdk_hawk'
# (no output)
```

`drivers/5316/pm.h` offers exactly two sleep modes:

```c
typedef enum {
    PM_SleepMode_Suspend = 0x00,   SUSPEND_MODE   = 0x00,
    PM_SLeepMode_Deep    = 0x01,   DEEPSLEEP_MODE = 0x01,
} SleepMode_TypeDef;
```

So on this chip, **Suspend is the floor** for anything that has to keep BLE
state alive across a sleep. That is why our `main.c` has one init path where
the reference has two, and why `gpio_init()` takes no argument here while the
825x version passes `!deepRetWakeUp`.

Do not let the naming confuse you: the 8232's "Deep Sleep" and the 825x's
"deep retention" are different things that share a word.

## The experimental path: deep-sleep cycling

Deep sleep is still *usable* here — just not as a resume.

The insight is that **FindMy is broadcast-only.** There is no connection, no
peer, no negotiated state. If the chip reboots between advertisements, nothing
of value is lost. So:

```
advertise 1 s  →  deep sleep 29 s  →  reboot  →  advertise 1 s  →  ...
```

Build it with:

```bash
make SDK=/opt/ble_sdk_hawk DEEPSLEEP_CYCLED_ADV=1
```

Default is `0`, which keeps the Suspend behaviour.

### The loop

```c
void main_loop(void) {
    blt_sdk_main_loop();

#if (DEEPSLEEP_CYCLED_ADV)
    if (clock_time_exceed(ds_adv_start_tick, DS_BURST_US)) {
        bls_ll_setAdvEnable(0);
        cpu_sleep_wakeup(DEEPSLEEP_MODE, PM_WAKEUP_TIMER,
                         clock_time() + DS_SLEEP_US * sys_tick_per_us);
    }
#endif
}
```

`cpu_sleep_wakeup()` **never returns.** Execution resumes at the reset vector,
not at the next line. That is unusual enough to be worth saying out loud.

Note `DS_ADV_INTERVAL` is 200 ms rather than 2 s in this mode: within a
one-second burst you want several advertisements, not half of one.

### Carrying state across a reboot

Two things must survive: the wake count, and the battery reading (re-measuring
the ADC on every wake would undo the saving).

They go in the analog registers that survive deep sleep:

```c
#define DS_REG_CNT0    DEEP_ANA_REG0   /* 0x3a */
#define DS_REG_CNT1    DEEP_ANA_REG1   /* 0x3b */
#define DS_REG_CNT2    DEEP_ANA_REG2   /* 0x3c */
#define DS_REG_STATUS  DEEP_ANA_REG3   /* 0x3d */
```

Three bytes give a 24-bit counter — 16.7 million wakes × 30 s ≈ 15 years, so
wrap handling is unnecessary.

On a genuine cold power-on those registers hold garbage. Rather than burn a
fourth register on a magic number, the code exploits a property established in
[note 3](03-firmware-walkthrough.md) — the status byte is only ever `0x20`,
`0x60`, `0xA0`, or `0xE0`:

```c
static int ds_status_is_valid(u8 v) {
    return (v & STATUS_BAT_UPDATES_SUPPORT) && ((v & 0x1F) == 0);
}
```

Anything else means "garbage, go measure the battery for real."

### Does it actually save power?

**Probably not at a 2 s period, and that is the point to understand.**

Deep sleep replaces *the idle current between advertisements* with *a lower
idle current plus a full reboot every cycle*. It wins only if the idle saving
over one cycle exceeds the reboot's energy:

```
(I_suspend − I_deepsleep) × T_cycle  >  E_reboot
(~2 µA)                   × T_cycle  >  ~1 ms × ~5 mA
                          T_cycle    >  ~2.5 s
```

At a 2 s cycle it is break-even at best. It only pulls ahead once the cycle is
much longer — and then it has to earn back the discovery rate it cost.

So why have it at all? **Because the BLE advertising interval is capped at
10.24 s by the specification.** Suspend cannot give you a 30-second or
60-second beacon period; nothing you pass to `bls_ll_setAdvParam` can. Deep
sleep cycling is the only way to reach those duty cycles. That, not raw
floor current, is the reason this path exists.

### The cost

An AirTag advertises every 2 seconds. Every advertisement is a chance for a
passing iPhone to hear you. A 30-second cycle with a 1-second burst is
roughly a 3% duty cycle — far fewer chances, so fewer location reports and a
staler position.

That is a real product trade, not a technicality. A tracker for a bike you
check weekly wants long cycles. A tracker for keys you are looking for right
now does not.

### What is still unverified

Both listed in [`TODO.md`](../TODO.md), both needing a meter and hardware:

- **The actual numbers.** Everything above is arithmetic from datasheet
  typicals. Measure `DEEPSLEEP_CYCLED_ADV=0` against `=1` on a real device.
- **Whether `liblt_5316.a` uses `DEEP_ANA_REG0..3` itself.** Every SDK usage
  found was in `vendor/` example applications, but the stack library is
  closed-source (see [note 2](02-build-system.md)), so it cannot be ruled out
  by reading. If the stack clobbers those registers, the wake counter and
  cached battery byte will misbehave.
- **32 kHz drift across deep sleep**, which will matter for the 15-minute key
  rotation in Phase 2.

## Other levers

Worth knowing, in rough order of effect:

1. **Advertising interval.** Linear: doubling it roughly halves the radio's
   share of the average current. Cheapest win available, costs discovery rate.
2. **Transmit power.** Currently `RF_POWER_0dBm`, the maximum.
   `RF_POWER_m5dBm` cuts range and current. For a beacon that only needs to
   reach a phone in the same room, this is often free.
3. **Do less on wake.** The ADC read in `batt_read_mv()` powers up an analog
   block and busy-waits for eight samples. Once an hour is fine; once per
   advertisement would not be. The deep-sleep path caches it for exactly this
   reason.

---

Next: [6. FAQ & gotchas](06-faq.md)
