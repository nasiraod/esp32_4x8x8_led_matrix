# esp32_4x8x8_led_matrix

Firmware for a 32×8 LED matrix — four daisy-chained MAX7219 8×8 modules driven by
an ESP32. Displays scrolling text, a stopwatch, and a clock, controllable from a
phone browser, telnet, or USB serial.

## Hardware

| Panel | ESP32 | Notes |
|---|---|---|
| DIN | GPIO23 | VSPI MOSI |
| CLK | GPIO18 | VSPI SCK |
| CS  | GPIO5  | VSPI SS |
| VCC | 5V     | own supply recommended |
| GND | GND    | **must be common with the ESP32** |

Tested on an **ESP32-D0WDQ6** (classic, dual-core) with a level shifter on the
three data lines. The ESP32 is 3.3 V, but a MAX7219 running at VCC=5 V wants
V<sub>IH</sub> ≥ 3.5 V — driving it directly is out of spec and works right up
until it doesn't. A 74AHCT125 buffer (or MAX7221 modules) is the correct fix.

Four modules at full brightness can pull well over an amp, so power the panel
from its own supply rather than the ESP32's regulator.

### Brightness below the hardware minimum

The MAX7219's brightness register stops at 0, which is still 1/32 duty (about
3% of full) - nothing in the chip is dimmer. So **level 0 is dimmed in
software**: the chip is switched off and on 1000 times a second and lit for
only 20% of each cycle, roughly a fifth of what level 0 used to be. Levels
1-15 are plain hardware intensity, exactly as before, so the top end is
unchanged.

```
bright floor                -> bright floor 20% @1000Hz level0=pwm lit=20.1% toggles=84937
bright floor 10             -> dimmer still (5-100; 100 turns the software dimming off)
bright floor 20 500         -> and/or change the switching rate (200-4000 Hz)
bright floor stats          -> how late each edge was (add "reset" to start a new window)
```

Settings persist. The switching starts 15 s after boot, not at boot: it is a
saved setting running interrupt-and-task code, so were it ever to crash the
board it would otherwise crash it again on every boot, before WiFi is up. Held
off, the board still comes up and answers `bright floor 100`.

**Why it is built the way it is.** The first version drove the edges from
`esp_timer`, whose callbacks run on core 0 - the core WiFi runs on. Measured, a
15 s idle window had 362 edges at least 0.8 ms late (worst 3.2 ms), and a loaded
one 1531 (worst 6.3 ms). A late "off" edge leaves the panel lit several times
longer than intended and a late "on" edge leaves a dark gap: irregular flicker,
even though the *average* brightness was right. Now a hardware timer interrupt
wakes a high-priority task on the loop's core, and the SPI lock is held only for
the flush itself. Same loads, measured again:

| | before | now |
|---|---|---|
| idle, 15 s: edges >= 0.8 ms late | 362 | 0 |
| idle: worst edge | 3203 us | 73 us |
| WiFi + scrolling, 25 s: edges >= 0.8 ms late | 1531 | 0 |
| loaded: worst edge | 6267 us | 396 us |

The remaining ~1% of edges that are 0.2-0.4 ms late happen only while the panel
is being redrawn: the display flush holds the SPI bus for about that long.
Static content has none.

**What this does not fix, and cannot be measured from the board.** The MAX7219
halts its scan oscillator in shutdown, and its datasheet says it typically takes
under 250 us to come back out. At the default (20% of 1 ms) the lit phase is
200 us - shorter than that - so the chip may not light fully or evenly in each
pulse. That would show as flicker or uneven rows even with perfect timing. If it
does, lengthen the lit phase: lit time is `pct x (1000 / hz)` ms, so
`bright floor 20 500` is 400 us and `bright floor 20 250` is 800 us, at the
price of a slower switching rate. Only looking at the panel can settle it.

### Rotary encoder (optional)

A KY-040 style encoder with a push switch gives the panel a physical control.

| Encoder | ESP32 | Notes |
|---|---|---|
| CLK | GPIO32 | |
| DT  | GPIO33 | |
| SW  | GPIO25 | push switch, active low |
| +   | **3V3** | **not 5 V** — on a module board this feeds pull-ups on all three signals, and the ESP32's inputs are not 5 V tolerant |
| GND | GND    | |

These are plain digital pins: not strapping pins, not the flash, not input-only,
and clear of the panel's SPI. Internal pull-ups are enabled, so a bare encoder
works without resistors; with nothing connected the pins idle high and the
firmware sees no input at all. What the knob does is under *Rotary knob* below.

## Build and flash

```bash
pio run                        # build
pio run -e esp32ota -t upload  # flash over WiFi (normal route)
pio run -t upload              # flash over USB (recovery route)
pio run -t erasenvs            # wipe saved WiFi credentials and settings
pio run -t eraseall            # full chip erase (needs a re-upload after)
```

**Updates normally go over the air** and need no cable, no buttons. The serial
route below is for recovery, or for changing the partition table.

**This board has no auto-reset circuit.** Before every upload:

1. Hold **BOOT** (IO0)
2. Tap **EN** (RESET)
3. Release **BOOT**

Then upload, and press **EN** afterwards to run the firmware. `platformio.ini`
sets `--before=no-reset --after=no-reset` for this reason.

On Windows, run PlatformIO with `PYTHONIOENCODING=utf-8`. Without it, esptool's
progress output can raise `UnicodeEncodeError` inside PlatformIO's output
thread, which kills the reader **and makes a failed upload report `[SUCCESS]`**.

## Control

Three surfaces, one shared parser (`commands.cpp`), so a command behaves
identically on all of them.

- **Web** — `http://ledpanel.local` or the device IP. Mobile-friendly page with
  live status polling; every button posts a plain command to `/api/cmd`.
- **TCP** — port **23**: `telnet <ip>` or `nc <ip> 23`. One client at a time (a new
  connection replaces the old one), closed after 5 minutes idle. Telnet IAC
  negotiation is stripped and never answered, and there is no greeting banner,
  so the first command works immediately and every line back is a reply.
- **Serial** — **115200 baud**.

### Commands

```
text <msg>                      show a message (switches to text mode)
mode text|stopwatch|timer|clock
scroll on|off|auto              auto = scroll only when wider than 32 columns
align left|center|right
font normal|narrow              normal = 5x7 full ASCII; narrow = 3x8
speed <ms>                      scroll step, 5-1000
bright <0-15>                  0 is software-dimmed below the chip's minimum
bright floor [<5-100> [hz]]    how dim level 0 is (default 20 1000); 100 = off
screen [on|off|toggle]          MAX7219 shutdown - genuinely dark. Bare = the status line
screen off for <duration>       off, and the DEVICE turns it back on (45, 2:30, 1h30m, 90s)
screen off until <HH:MM>        off until the next HH:MM (a time already passed = tomorrow)
sleep <HH:MM> <HH:MM> [dim]     blank (or dim to 0-15) between two times; applies at once
sleep off | sleep               disable the schedule | report it
flip on|off                     180-degree rotation for upside-down mounting
mirror on|off                   panel wiring compensation (rarely needed)
hw <0-7>                        MAX7219 module type, for orientation debugging
sw start|stop|toggle|reset      stopwatch
timer 5m|90s|1h30m|MM:SS        countdown; setting a duration starts it
timer start|stop|toggle|reset
clock hmbar|hmblink|ms|hms      clock layout
clock custom <strftime>
clock font stock|big            5x7 (leaves room for the bar) or 8-row digits
tz <posix>                      e.g. PST8PDT,M3.2.0,M11.1.0
wifi status|set <ssid> [pass]|clear|portal
icons                           list the icon names
build                           firmware timestamp + git revision
status                          the shared spec's one line (see docs/REMOTE-CONTROL.md)
info                            the full state dump (what `status` used to print)
help | reboot                   reboot is serial-only
```

**Nearly everything persists.** Mode, message, font, alignment, scrolling, speed,
brightness (and the level-0 floor), clock style and format, flip, timer duration,
the sleep window, timezone and WiFi credentials are all stored in NVS and come
back after a power cut.

**The screen being off does not.** A reboot always lights it, and `screen off for`
/ `until` deadlines are not stored either, so a display on a wall can never be
stranded dark by a power cut. The sleep window *is* stored and darkens it again
once the clock is set.

**Serial-only.** `reboot`, `wifi set|clear|portal` and `diag cpu|crash|ble` are
refused over HTTP, TCP and BLE (all unauthenticated) and work only over the USB
cable. `POST /save`, which changes the WiFi from a browser, asks for the device
password once the panel is on your network.

This device follows `docs/REMOTE-CONTROL.md`; `python tools/spec_check.py <ip>`
checks it.

Writes are debounced by two seconds rather than applied per change — OTA
progress alone calls `setMessage()` about a hundred times per update, and
coalescing keeps that to a single flash write.

### Rotary knob

Press and turn, no phone needed. It calls the same functions as the commands, so
it can never disagree with the web page.

**Turn** opens a menu on the panel — `CLOCK · WATCH · TIMER · TEXT · BRIGHT ·
STYLE · OFF` — starting from the current mode. **Click** selects. It closes on its
own after 5 s of nothing, with no change; **long-press** cancels at once.

| Menu item | Click does |
|---|---|
| CLOCK / WATCH / TEXT | switch to that mode (WATCH only *shows* the stopwatch, it doesn't start it) |
| TIMER | adjust the duration, 1–90 min (steps widen as it grows); click keeps it, then click again to start |
| BRIGHT | turn to set 0–15; click keeps it, long-press undoes it |
| STYLE | turn to cycle the clock layouts, live on the clock itself; click keeps, long-press undoes |
| OFF | blank the panel. Any input wakes it, and does nothing else |

**With no menu open**, a click does the obvious thing for the current mode:

| Mode | Click | Long press |
|---|---|---|
| Clock | start the stopwatch immediately, from zero (one already running is just shown, never reset) | — |
| Stopwatch | start / stop | reset; if already at zero, back to the clock |
| Timer | start / stop (a finished timer restarts) | reset; if already full, back to the clock |
| Text | — | back to the clock |

If the knob turns the wrong way, `knob reverse on` — no rewiring. Encoders differ
in how many pin edges make one click: if it takes **two** clicks to register
one, try `knob steps 2` (or `1`); if **one** click registers twice, use
`knob steps 4`, the default. Both settings persist.

`knob` on its own reports whether the wiring is alive: `edges` and `detents` move
as you turn it, and `sw=down` while the switch is held. `knob cw`, `ccw`, `click`
and `long` drive the whole interface with no knob attached.

## Display modes

**Text** — auto-scrolls only when the message exceeds 32 columns.

**Stopwatch** — `SS.hh` under a minute, then `M:SS.hh` (up to `99:59.99` in the
tall digits on the 40-column panel; past that, or on a 4-module panel, the
narrow digits take over). Timing comes from `millis()` deltas, so display rate
never affects accuracy.

**Timer** — counts down and shows `DONE`, blinking for the first 30 s. `M:SS`
above a minute, `SS.h` below it. It keeps running in the background if you
switch modes, and finishes regardless.

**Clock** — NTP over WiFi. 32 columns cannot hold six readable digits (5.3
columns each including separators), so there are four layouts:

| Layout | Shows | Columns |
|---|---|---|
| `hmbar` | `HH:MM` + seconds bar on the bottom row | 24 |
| `hmblink` | `HH:MM`, colon blinks each second | 24 |
| `ms` | `MM:SS` | 26 |
| `hms` | `HH:MM:SS` in narrow 3×8 digits | 27 |

`clock font big` gives 8-row digits. It is mutually exclusive with `hmbar`'s
seconds bar, which needs row 7 — choosing one gives up the other.

## Icons

Written inline in message text, 8x8, using all 8 rows:

```
text {bell} Laundry done      still - a single representative frame
text {bell*} Laundry done     animated
icons                         list them
```

| | |
|---|---|
| Status | `wifi` `bell` `heart` `hourglass` `warn` `check` |
| Notification | `mail` `home` `phone` `alarm` |
| Weather | `sun` `cloud` `rain` `snow` `moon` |
| Ambient | `smile` `note` `star` |

All 18 animate: the mail flap opens, the phone shakes, rain and snow fall, the
star sparkles. Frames advance every 200 ms, and an animated icon inside a
scrolling message rebuilds **in place** - resetting the scroll offset on each
frame would leave a long message permanently off-screen.

At 8 columns an icon is a quarter of the panel, so they read best as a prefix to
short text. `{name}` is reserved syntax; an unknown name renders literally.

The art was designed as ASCII, rendered and reviewed, and only then generated
into `src/icons.h` - worth repeating for any future glyph work.

## Fonts

**normal** — the MD_MAX72XX 5×7 font: full ASCII, lowercase, descenders. Row 7
is left blank because `g j p q y` hang into it.

**narrow** — hand-drawn 3×8 in `display_mgr.cpp`: full-height caps, lowercase on
a 5-row x-height, digits, and punctuation. About 34% narrower — `HELLO` is 19
columns versus 29 — so noticeably more text fits before scrolling. Lowercase has
no descenders (row 7 is already the last row), which is what lets caps stay full
height. A character outside the set makes the whole message fall back to
`normal`; the giveaway is the bottom row going blank.

## WiFi

Starts an **AP config portal** when it has no saved network, and falls back to
one after 30 s failing to associate or 30 s of a dropped link.

- AP: `LEDPanel-XXXX`, password `ledpanel123`, config at `192.168.4.1`
- Captive DNS, so phones open the setup page automatically
- While the portal is up it keeps scanning for the saved SSID and rejoins on its
  own — but pauses scanning whenever a client is attached, because a scan takes
  the single radio off-channel and would drop whoever is configuring it

## Panel orientation

`DR0CR0RR0_HW` with `mirror off`, determined by measurement. Two traps make this
non-obvious:

- `CR`/`RR` flip pixels only **within** an 8×8 module (`HW_ROW`/`HW_COL` are
  mod-8), so no module type can reverse the order of modules along the chain.
- With `DR0` the digit registers hold **columns**, so the flip bits swap
  apparent roles: `_hwRevCols` bit-reverses a digit byte (a *vertical* flip) and
  `_hwRevRows` selects a different digit (a *horizontal* flip).

Diagnose orientation with a **static asymmetric glyph** such as `F`, never
scrolling text — under scrolling, "mirrored" and "upside down" are
indistinguishable. `hw 0-7` and `mirror on|off` retune it live, without a
reflash.

## Firmware updates (OTA)

Three ways, all landing in `otamgr.cpp`:

```bash
pio run -e esp32ota -t upload    # or: pio run -t ota
curl -u admin:<OTA_PASSWORD> -F "firmware=@.pio/build/esp32dev/firmware.bin"      http://ledpanel.local/update
```

or the **Firmware** card in the web UI — pick `firmware.bin` from your phone.

Credentials are in `src/config.h` (`OTA_HOSTNAME`, `OTA_PASSWORD`,
`OTA_TRUST_MS`); the same password guards ArduinoOTA and the HTTP form. **Change
it from the default** before putting this on a network you do not control.

Progress shows on the panel as `OTA nn%` in the narrow font, and the task
watchdog is fed during flash writes — without that, a large upload starves
`loop()` and the 10 s watchdog aborts it mid-write.

**Rollback** is trust-on-survival: a marker goes into NVS before rebooting into a
new image and clears after 30 s. If the next boot finds the marker set *and* the
reset reason indicates a crash, it switches back to the previous slot. The reset
reason is checked deliberately, so power-cycling soon after a good update does
not trigger a spurious rollback.

This only helps for an image that boots and *then* dies. Firmware that hangs
before `setup()` never reaches the rollback code, so **serial remains the
recovery path** — which is why `esp32dev` is still the default environment.

## Build identity

Every build regenerates `src/build_id.h` (gitignored) via
`scripts/extra_targets.py`:

```
build 2026-09-07 05:12:24 g956e2d1+      ('+' = uncommitted changes)
```

Reported at boot, by `build`, in `status`, and in the JSON API. Since updates go
over the air, "did that upload actually land?" comes up constantly - this makes
it checkable rather than a guess. A bare `__DATE__`/`__TIME__` would not do:
those only change when the file holding them is recompiled, so a stale stamp can
claim a build that never happened.

## Notes and limitations

**No BLE.** Removed deliberately. On this board the Bluetooth controller hangs
the system at startup and shifts the UART baud by exactly 26/40 — the ESP32
crystal ratio — with or without WiFi running. WiFi alone is rock solid. Verified
by testing WiFi-only, BLE-only, and both: BLE alone fails, so it is not a
coexistence problem. Retry on different hardware before spending time in
firmware.

**Partitions are `min_spiffs.csv`** — two 1.875 MB app slots so OTA can write to
the inactive one. Firmware is ~1.05 MB, about 56% of a slot. Note that `nvs`
sits at `0x9000` in both this and `huge_app.csv`, so the switch preserved saved
settings; check the offsets before assuming a partition change costs
re-provisioning.

**No authentication** on the web UI or TCP port. Fine on a trusted LAN; do not
expose it.

**Health instrumentation** stays compiled in: a 2 s heartbeat with heap, clocks
and loop timing, plus a monitor task pinned to the core `loop()` does *not* use,
which reports which subsystem a hang occurred in. Loop runs ~15,400 iterations/s
with a worst case around 400 µs, against a 40 ms scroll interval.

## Layout

```
platformio.ini          esp32dev, pioarduino core 3.3.11, custom targets
scripts/extra_targets.py    erasenvs / eraseall
src/
  main.cpp              setup/loop, watchdog, health instrumentation
  config.h              pins, orientation notes, network constants
  display_mgr.*         rendering, fonts, clock/stopwatch, orientation
  netmgr.*              WiFi state machine, AP portal, web routes, JSON API
  tcpsrv.*              TCP/telnet control: one client, 5 min idle, IAC stripped
  specparse.h           the spec's time-of-day and duration grammars (pure, tested)
  commands.*            the shared command parser
  icons.h               generated 8x8 icon frames
  buildinfo.*           build identity accessor
  otamgr.*              OTA updates, progress display, rollback
  sleepsched.*          scheduled screen off/dim
  webui.h              mobile control page (PROGMEM)
```
