# esp32_4x8x8_led_matrix

Firmware for a 40×8 LED matrix — five daisy-chained MAX7219 8×8 modules driven by
an ESP32. It shows scrolling and flashing text, timed alerts, a clock, a
stopwatch and a countdown timer, and is controlled from a phone browser, TCP,
Bluetooth, USB serial or a rotary knob.

(The repository name says 4×8×8 because the panel started with four modules.)

| Document | What is in it |
|---|---|
| `README.md` | this: wiring, building, using |
| `API.md` | every command, transport and reply, for scripts and AI clients |
| `AGENTS.md` | how the code is put together and the traps, for AI coding agents |
| `docs/REMOTE-CONTROL.md` | the screen on/off language shared with another device |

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

Five modules at full brightness can pull well over an amp, so power the panel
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
pio run                          # build
pio run -e esp32ota -t upload    # flash over WiFi - the normal route
pio run -e esp32old -t upload    # flash over USB, the board in the panel (recovery)
pio run -t upload                # flash over USB, a spare dev board with auto-reset
pio run -t erasenvs              # wipe saved WiFi credentials and settings
pio run -t eraseall              # full chip erase (needs a re-upload after)
```

**Updates normally go over the air** and need no cable, no buttons. Serial is for
recovery, or for changing the partition table.

Three boards have run this firmware. The first two use the same build:

| Board | Silicon | USB | Reset | `pio` environment |
|---|---|---|---|---|
| in the panel | ESP32-D0WDQ6 **rev 0** | FT232R (was COM5) | **manual** | `esp32old` |
| spare dev board | ESP32-D0WD-V3 rev 3 | CP2102 (was COM3) | automatic | `esp32dev` |
| board 2 (custom PCB) | ESP32-D0WDQ6 **rev 0** | FT232R (COM7) | **manual** | `board2` / `board2ota` |

**Board 2 needs its own build**: its modules need `DR1CR0RR1_HW`. Never OTA one
board's image to the other. See AGENTS.md section 3. Every board names itself
from its MAC address: board 2 is `ledpanel-81dc08.local`, the wall panel
`ledpanel-819b44.local`.

**The panel's board has no auto-reset circuit.** Before a USB upload: hold
**BOOT** (IO0), tap **EN**, release **BOOT**; upload; then press **EN** to run.

On Windows, run PlatformIO with `PYTHONIOENCODING=utf-8`. Without it, esptool's
progress output can raise `UnicodeEncodeError` inside PlatformIO's output thread,
which kills the reader **and makes a failed upload report `[SUCCESS]`**. For the
same reason, after an OTA always check `build` over the network.

## Control

Four network and cable surfaces share one parser (`commands.cpp`), so a command
behaves the same on all of them — except that a few destructive ones work only
over the cable. The rotary knob is a fifth way in.

- **Web** — `http://ledpanel-<mac>.local` (last 3 bytes of the board's MAC, e.g. `ledpanel-819b44`; `wifi status` shows it) or the device IP. Mobile-friendly page with
  live status polling; every button posts a plain command to `/api/cmd`.
- **TCP** — port **23**: `telnet <ip>` or `nc <ip> 23`. One client at a time (a new
  connection replaces the old one), closed after 5 minutes idle. Telnet IAC
  negotiation is stripped and never answered, and there is no greeting banner,
  so the first command works immediately and every line back is a reply.
- **Serial** — **115200 baud**.
- **Bluetooth LE** — device `LEDPanel`, Nordic UART Service. Any BLE terminal app.

### Commands

```
text <msg>                      show a message (switches to text mode)
alert <time> [flash <ms>] <msg> show for a while, then revert; time: 10s, 5m, MM:SS
flash <ms> <msg> | flash off    flashing message that stays, 50-5000 ms
mode [text|stopwatch|timer|clock]
scroll on|off|auto              auto = scroll only when wider than 40 columns
align left|center|right
font normal|narrow              normal = 5x7 full ASCII; narrow = 3x8
speed <ms>                      scroll step, 5-1000
bright [0-15]                   bare = report. 0 is software-dimmed below the chip's minimum
bright floor [<5-100> [hz]]     how dim level 0 is (default 20 1000); 100 = off
screen [on|off|toggle]          MAX7219 shutdown - genuinely dark. Bare = the status line
screen off for <duration>       off, and the DEVICE turns it back on (45, 2:30, 1h30m, 90s)
screen off until <HH:MM>        off until the next HH:MM (a time already passed = tomorrow)
sleep <HH:MM> <HH:MM> [dim]     blank (or dim to 0-15) between two times; applies at once
sleep off | sleep               disable the window | report it
flip on|off                     180-degree rotation for upside-down mounting
mirror on|off                   panel wiring compensation (rarely needed)
hw <0-7>                        MAX7219 module type, for orientation debugging
sw start|stop|toggle|reset      stopwatch
timer 5m|90s|1h30m|MM:SS        countdown; setting a duration starts it
timer start|stop|toggle|reset
clock hmbar|hmblink|ms|hms|hmsbig
clock custom <strftime>
clock font stock|big            5x7 (leaves room for the bar) or 8-row digits
tz <posix>                      e.g. PDT7 (UTC-7 all year) or EST5EDT,M3.2.0,M11.1.0
wifi status|set <ssid> [pass]|clear|portal
ble [on|off]                    report, or start/stop advertising
knob [cw|ccw|click|long|steps|reverse]
btn [role <switch> <role>|slot <1-4> press|long <cmd>|reset]   board 2's six switches
bright up|down                  one step brighter (wraps 15 to 0) / dimmer (stops at 0)
icons                           list the icon names
build                           firmware timestamp + git revision
status                          the shared spec's one line (see docs/REMOTE-CONTROL.md)
info                            the full state dump
diag chip                       chip revision, clocks, heap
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

Writes are debounced by two seconds rather than applied per change, and nothing
at all is written while a firmware update is borrowing the display.

### Front-panel switches (board 2)

Board 2 has six switches with symbols (sun, tree, bicycle wheel, mountains,
sailboat, waves) instead of a knob. A build chooses its input: the wall panel keeps
the encoder (`ENABLE_ENCODER 1`, `ENABLE_SWITCHES 0`), and `[env:board2]` in
`platformio.ini` does the opposite. Each switch has a role: **mode** (press = next
menu item, long = previous; the same menu as the knob below), **enter** (press =
click, long = long press), **slot1-4** (press and long press each run a stored
command, chainable with `;`), or **off**. Set them with `btn`, for example
`btn role wheel mode` or `btn slot 1 press bright up`; they persist. Slot commands run
with network permissions, so `reboot` and `wifi ...` cannot be put on a switch.
The web page has a **Buttons** card (shown only on a build with switches) with a role
menu per switch and press / long-press fields for the four slots; it just sends `btn`.
Placeholder layout: wheel = mode, mountains = enter, sun = brightness up/down,
tree = clock / screen toggle, sailboat = stopwatch, waves = timer.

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

**Text** — auto-scrolls only when the message exceeds 40 columns.

**Stopwatch** — `SS.hh` under a minute, then `M:SS.hh` (up to `99:59.99` in the
tall digits; past that the narrow digits take over). Timing comes from
`millis()` deltas, so display rate never affects accuracy.

**Timer** — counts down and shows `DONE`, blinking for the first 30 s. `M:SS`
above a minute, `SS.h` below it. It keeps running in the background if you switch
modes, and finishes regardless.

**Clock** — NTP over WiFi, in the timezone set with `tz`.

| Layout | Shows | Columns of 40 |
|---|---|---|
| `hmbar` | `HH:MM` + seconds bar on the bottom row | about 25 |
| `hmblink` | `HH:MM`, colon blinks each second | about 25 |
| `ms` | `MM:SS` | about 25 |
| `hms` | `HH:MM:SS` in narrow 3×8 digits | 27 |
| `hmsbig` | `HH:MM:SS` in the tall 8-row digits | 39 |
| `custom` | any strftime string; scrolls if too wide | varies |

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
curl -u admin:<OTA_PASSWORD> -F "firmware=@.pio/build/esp32dev/firmware.bin"      http://ledpanel-<mac>.local/update
```

or the **Firmware** card in the web UI — pick `firmware.bin` from your phone.

Credentials are in `src/config.h` (`OTA_HOSTNAME`, `OTA_PASSWORD`,
`OTA_TRUST_MS`); the same password guards ArduinoOTA and the HTTP form. **Change
it from the default** before putting this on a network you do not control.

Progress shows on the panel as `OTA nn%` in the narrow font, and the task
watchdog is fed during flash writes. A failed update puts the display back the way
it was and shows `OTA ERR` for five seconds; an upload with the wrong password
does not touch the display at all.

**Rollback** is trust-on-survival: a marker goes into NVS before rebooting into a
new image and clears after 30 s. A new image gets **three** boot attempts before
the previous slot is restored, because the panel's rev-0 board hangs on roughly
one boot in four for reasons that are not the firmware's fault.

This only helps for an image that boots and *then* dies. Firmware that hangs
before `setup()` every time never reaches the rollback code, so **serial remains
the recovery path**.

## Build identity

Every build regenerates `src/build_id.h` (gitignored) via
`scripts/extra_targets.py`:

```
build 2026-09-07 05:12:24 g956e2d1+      ('+' = uncommitted changes)
```

Reported at boot, by `build`, in `info`, and in the JSON API. Since updates go
over the air, "did that upload actually land?" comes up constantly - this makes
it checkable rather than a guess. A bare `__DATE__`/`__TIME__` would not do:
those only change when the file holding them is recompiled, so a stale stamp can
claim a build that never happened.

## Notes and limitations

**Bluetooth on rev-0 silicon needs modem sleep off.** BLE used to hang the panel's
board within seconds. The cause was Bluetooth modem sleep provoking a documented
rev-0 clock-switching erratum (CPU-3.5); `blesrv.cpp` disables it when the chip
revision is below 1. Nothing else differs between the two boards.

**Partitions are `min_spiffs.csv`** — two 1.875 MB app slots so OTA can write to
the inactive one. The firmware is about 1.36 MB, 69% of a slot. `nvs` sits at
`0x9000` in both this and `huge_app.csv`, so switching preserved saved settings.

**No authentication** on the web page, `/api/cmd`, TCP or BLE. Fine on a trusted
network; do not expose it. Destructive commands are serial-only for this reason,
and `/save` and `/update` ask for a password.

**Health instrumentation** stays compiled in: a 2 s heartbeat on serial with heap,
clocks and loop timing, plus a monitor task on the other core that reports which
subsystem a hang occurred in. The loop runs about a thousand times a second.

## Layout

```
platformio.ini            build and upload environments
scripts/extra_targets.py  build id; erasenvs / eraseall / ota targets
src/
  main.cpp                setup/loop, watchdog, health instrumentation
  config.h                pins, sizes, names, passwords, defaults
  commands.*              the shared command parser
  display_mgr.*           rendering, fonts, clock/stopwatch/timer, alerts, dimming
  netmgr.*                WiFi state machine, AP portal, web routes, JSON API
  tcpsrv.*                TCP/telnet control
  blesrv.*                Bluetooth LE (Nordic UART)
  encoder.*               the rotary encoder's pins and interrupts
  encoder_decode.h        quadrature and switch logic (pure, tested)
  knobui.*                what the knob does (tested)
  sleepsched.*            the nightly off/dim window
  specparse.h             time-of-day and duration grammars (pure, tested)
  otamgr.*                OTA updates, progress, rollback
  webui.h                 the mobile control page (PROGMEM)
  icons.h                 generated 8x8 icon frames
  buildinfo.*             build identity
tools/hosttest/           tests that run on a PC
tools/spec_check.py       checks a live device against the remote-control spec
```
