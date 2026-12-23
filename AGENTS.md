# AGENTS.md

Context for AI coding agents working on this repository. Read this before changing
anything. It is deliberately long: most of it is knowledge that was expensive to
obtain and is not obvious from the code.

If something here disagrees with the code, **the code is right** — fix this file in
the same change.

---

## Contents

1. [What this project is](#1-what-this-project-is)
2. [How to work in this repo](#2-how-to-work-in-this-repo)
3. [Hardware](#3-hardware)
4. [Toolchain: build, flash, test](#4-toolchain-build-flash-test)
5. [Architecture](#5-architecture)
6. [Module by module](#6-module-by-module)
7. [The display pipeline](#7-the-display-pipeline)
8. [State and persistence](#8-state-and-persistence)
9. [The command layer](#9-the-command-layer)
10. [Networking, web UI and BLE](#10-networking-web-ui-and-ble)
11. [Traps and hard-won lessons](#11-traps-and-hard-won-lessons)
12. [Verification playbook](#12-verification-playbook)
13. [Recipes](#13-recipes)
14. [Open items](#14-open-items)

---

## 1. What this project is

Firmware for an **ESP32** driving a **40×8 LED matrix** (five daisy-chained
MAX7219 8×8 modules). Arduino framework, built with PlatformIO. It shows text,
timed alerts, flashing messages, a clock, a stopwatch and a countdown timer, and
is controlled by:

- a mobile web page (`http://ledpanel-<mac>.local/`; the wall panel is `ledpanel-819b44`),
- `GET /api/cmd?c=...` (the same page uses it),
- TCP port 23,
- Bluetooth LE (Nordic UART Service),
- USB serial at 115200,
- a rotary encoder with a push switch.

The device hangs on a wall and is updated **over WiFi**. A cable is a recovery
tool, not the normal route.

The repository is named `esp32_4x8x8_led_matrix` from when it had four modules.
It has five. Do not "correct" `MAX_DEVICES` to match the name.

The history started on an Arduino Uno saying "Hello"; everything since is in git.

### Documents

| File | Audience / purpose |
|---|---|
| `README.md` | humans: wiring, building, using |
| `API.md` | clients and agents that **drive** the device: every command, reply, JSON field |
| `AGENTS.md` | this: agents that **change** the code |
| `docs/REMOTE-CONTROL.md` | a screen on/off command language **shared with another of the owner's devices** (an ESP32 prayer-time display, "Hidaya", `hidaya-basic.local`, separate repository) |
| `tools/hosttest/README.md` | the PC-side tests |

When behaviour changes, update `README.md`, `API.md` and, if relevant, this file
in the same change. `docs/REMOTE-CONTROL.md` is a contract with another device:
**do not change its rules** without being asked. Only its closing "Where the LED
matrix repo differs" section belongs to this repository.

---

## 2. How to work in this repo

These come from how the owner has worked with agents on this project.

**Scope and permission**

- When the owner says *"without making any changes"* or asks *"is it possible /
  how easy"*, answer; do not edit.
- **Do not push** to GitHub unless asked. Committing finished, verified work has
  been welcome; pushing and merging are asked for explicitly.
- Work on a short-lived branch off `main`; the owner merges (or asks you to) and
  deletes the branch afterwards. The repository is normally just `main`.
- The owner experiments by reverting: keep changes revertable, and say how.
- Flashing the panel is acceptable when the task is about behaviour on the panel.
  Anything that takes the panel off the network, wipes settings, or needs the
  owner's hands (a power cycle, a button) must be announced first.
- If the owner tells you to leave the screen off (or on), do not run anything that
  would change it — including `tools/spec_check.py`, which toggles it repeatedly.
- The panel is in someone's home. A test run is visible: it blinks, scrolls and
  goes dark. Keep it short and **restore every setting you changed**.

**Verification**

- The owner can see the panel; you cannot. Never claim something *looks* right.
  Say what you measured and what only eyes can settle.
- Do not call an intermittent problem fixed after a short run. This was done three
  times on this project and was wrong each time. Soak for several multiples of the
  failure interval.
- An average can look perfect while individual events are bad (the dimming flicker
  did exactly this). Measure the thing the human perceives.
- State plainly what was **not** verified.

**Communication**

- Lead with the answer. Keep it readable; the owner often reads on a phone.
- Say when you made a judgement call the owner did not ask for, in one line.
- The repository is **public**. Do not commit credentials, home network names,
  e-mail addresses or other personal details. `config.h` holds default device
  passwords that are already public; do not add real ones.

---

## 3. Hardware

### The panel

| Signal | ESP32 pin | Notes |
|---|---|---|
| DIN | GPIO23 | VSPI MOSI |
| CLK | GPIO18 | VSPI SCK |
| CS | GPIO5 | one CS for the whole chain |
| VCC | 5 V | separate USB-PD/SMPS supply |
| GND | GND | common with the ESP32 |

Data lines go through a 3.3 V → 5 V level shifter. DIN enters the **leftmost**
module. Adding a module = DOUT of the last one into DIN of the new one, power and
CLK/CS in parallel, and bump `MAX_DEVICES` in `config.h`. Everything derives from
`PANEL_COLUMNS = 8 * MAX_DEVICES`.

### The rotary encoder (KY-040 style)

| Encoder | ESP32 |
|---|---|
| CLK | GPIO32 |
| DT | GPIO33 |
| SW | GPIO25 (active low) |
| + | **3V3, never 5 V** |
| GND | GND |

Internal pull-ups are on. Unconnected pins idle high and produce no events, so the
firmware is safe without an encoder.

**It has not been confirmed on real hardware.** All knob logic is tested on a PC
and driven with the `knob` command; `knob` reporting `edges=0` means nothing has
ever moved on those pins since boot.

### Pins to avoid

0, 2, 5, 12, 15 are strapping pins; 6–11 are the flash; 34–39 are input-only with
no pull-ups. (GPIO5 is already the panel's CS.)

### The two ESP32 boards

| | board in the panel | spare dev board |
|---|---|---|
| Chip | ESP32-D0WDQ6, **silicon rev 0** | ESP32-D0WD-V3, rev 3 |
| USB bridge | FT232R (was COM5; COM numbers move) | CP2102 (was COM3) |
| Auto-reset | **no** | yes |
| Quirks | ~24% of boots hang and are recovered by watchdog; BLE needs modem sleep off | none seen |

The same source serves both, but see the next section for the one board that
needs different build flags. The only runtime per-chip difference is in
`blesrv.cpp`, which calls `esp_bt_sleep_disable()` when
`ESP.getChipRevision() < 1`. `diag chip` tells you which one you are talking to.

### Board 2: the custom PCB (December 2026)

A third board, built for this project: ESP32-D0WDQ6 **rev 0** (like the wall
panel's), FT232R on COM7, MAC `24:0a:c4:81:dc:08`, 5 modules. Its module PCBs are
wired differently from the wall panel's, so it needs **different build flags**,
which is why it has its own envs (`board2`, `board2ota`):

| | wall panel (`esp32dev` / `esp32ota`) | board 2 (`board2` / `board2ota`) |
|---|---|---|
| `MAX_DEVICES` | 5 | 5 |
| `DEFAULT_HW_INDEX` | 0 = `DR0CR0RR0_HW` | 5 = `DR1CR0RR1_HW` (tiles come out rotated 90 degrees otherwise) |
| hostname | `ledpanel-819b44.local` | `ledpanel-81dc08.local` |
| `ENABLE_ENCODER` / `ENABLE_SWITCHES` | 1 / 0 (the knob) | 0 / 1 (the six switches) |

**An image built for one must not be OTA'd to the other**: the wrong
`DEFAULT_HW_INDEX` gives rotated tiles. Always upload with the env that matches the target. The defaults
in `config.h` are the wall panel's. The hostname is **not** a per-board setting:
every build derives `ledpanel-<last 3 MAC bytes>` from eFuse (`Net::hostname()`),
so a new board names itself and OTA to it uses `--upload-port ledpanel-<mac>.local`
(`wifi status` over serial or HTTP shows it). Making these runtime settings (NVS) is the way
to get one binary; it has not been done.

Pins on board 2: panel DIN 23, CLK 18, CS 5 (same as the wall panel); I2C SDA
IO21, SCL IO22; the encoder pins 32/33/25 are not connected. **I2C support does
not exist yet.**

**The six switches** (10k pull-up to 3V3 and 0.1 uF to GND each, so idle = high,
pressed = low). The panel prints a symbol on each; the mapping was **measured** with
`diag buttons start` in December 2026, one press at a time:

| Symbol | Switch | GPIO |
|---|---|---|
| Sun | SW1 | 16 |
| Tree | SW2 | 17 |
| Bicycle wheel | SW3 | 19 |
| Mountains | SW4 | 27 |
| Sailboat | SW5 | 34 |
| Waves | SW6 | 35 |

IO34/35 are input-only and have no internal pull-up (the board's external ones do
the job). IO19 is VSPI's default MISO; reading it worked while the display's SPI was
running, but it was read with `gpio_get_level()`, never `pinMode()`, which would
detach it from the SPI peripheral. What the buttons should *do* is not decided, and
only two diagnostics exist (`src/buttons.cpp`, which has a long comment at the top
explaining them). **They are compiled out by default**: set `ENABLE_BUTTON_DIAG` to
1 in `config.h` (or `-DENABLE_BUTTON_DIAG=1` in an env) to use them; off, `diag
buttons` just says so. When on: `diag buttons [start|stop]`
shows each symbol on the panel in turn (not visible if no panel is attached) and
reports which pin moved; plain `diag buttons` reports progress and the map.

**Bounce, measured** (`diag buttons bounce`, then `bounce stop`; every edge is
timestamped in a GPIO interrupt with the 240 MHz cycle counter; 5 firm presses per
switch, one person, December 2026): idle for 20 s showed **no edges** on any line.
**Presses are one clean edge** (the 10k + 0.1 uF filter smooths them). **Releases
chatter**: up to 11-42 edges per release, but all within **0.6 ms** (worst case
592 us on SW4). The release edge is the slow RC rise (about 1 ms time constant)
crossing the input threshold, so this is probably threshold chatter more than contact
bounce. Either way, **a debounce of 10-20 ms has more than 15x margin**; the
identification test uses 25 ms and behaved. Not measured: very light taps, worn
switches, or the long-term spread, so keep the debounce generous rather than tight.
A bring-up fault worth knowing: DIN once read 0 V even when driven high, a solder
bridge between module pins 37 (IO23) and 38 (GND). A probe sketch that drives the
three lines and reads each pad back finds this in seconds.

Manual download mode for the panel's board: hold **BOOT**, tap **EN**, release
**BOOT**; flash; tap **EN**. After a failed upload attempt it drops out of download
mode, so repeat the buttons.

---

## 4. Toolchain: build, flash, test

### Platform

`platformio.ini` pins the **pioarduino** fork
(`55.03.311`, Arduino core 3.3.11, ESP-IDF 5.5). The official
`platformio/espressif32` platform is stuck on core 2.0.x and will not build this.
Do **not** switch to the `stable` alias URL: it once half-installed a framework
package that then broke every later build until it was deleted by hand.

Libraries: `MD_MAX72XX` (3.5.x) and `NimBLE-Arduino` (2.x). **Not** MD_Parola.
`lib/WebServer/` is a **patched copy** of the core's WebServer (see
`lib/WebServer/PATCHED.md`); PlatformIO builds it instead of the bundled one.

Partitions: `min_spiffs.csv` (two 1.875 MB app slots, for OTA). Firmware is about
1.36 MB. NVS is at `0x9000`, size `0x5000`.

### Environments

| env | use |
|---|---|
| `esp32dev` | default; builds, and serial-uploads to the spare dev board |
| `esp32ota` | **normal deploy**: espota to `ledpanel-819b44.local` (the wall panel) |
| `esp32old` | serial upload to the panel's board (no auto-reset) |
| `board2` | serial upload to board 2 (COM7), 5 modules, `DR1CR0RR1`, switches instead of the encoder |
| `board2ota` | **normal deploy for board 2**: espota to `ledpanel-81dc08.local` |

### On the owner's Windows PC

- Run PlatformIO from **PowerShell**, not Git Bash: tool installation aborts under
  MSys (`MSys/Mingw is not supported`).
- `pio` is at `$env:USERPROFILE\.platformio\penv\Scripts\pio.exe`.
- **Always set `PYTHONIOENCODING=utf-8` and `PYTHONUTF8=1`.** Without them esptool's
  progress bar can kill PlatformIO's output thread and a **failed upload reports
  SUCCESS**.
- `~/.platformio/penv/Scripts/esptool.exe` is broken; use
  `~/.platformio/tools/tool-esptoolpy/esptool.py`.
- The toolchain installs asynchronously the first time; early failures such as
  "xtensa-esp32-elf-g++ is not recognized" just need a retry.
- There is no host C++ compiler. See [host tests](#host-tests).
- Line endings are pinned to LF by `.gitattributes`; leave that alone.

### Build

```powershell
$env:PYTHONIOENCODING='utf-8'; $env:PYTHONUTF8='1'
& "$env:USERPROFILE\.platformio\penv\Scripts\pio.exe" run -e esp32dev
```

The only expected compiler message is the library's
`#warning "INFO: ARDUINO SPI interface selected."`. Treat **any other** warning as
a bug: a hidden "unknown escape sequence" warning once shipped a font table
shifted by one glyph.

### Deploy over WiFi, and prove it landed

An upload that reports success may have been rolled back (boot hang) — **always
compare the running build id with the one just built**:

```powershell
$pio = "$env:USERPROFILE\.platformio\penv\Scripts\pio.exe"
function Ask($c) { try { (Invoke-WebRequest -UseBasicParsing -TimeoutSec 8 ("http://ledpanel-819b44.local/api/cmd?c=" + [uri]::EscapeDataString($c))).Content.Trim() } catch { "unreachable" } }
for ($try = 1; $try -le 3; $try++) {
  & $pio run -e esp32ota -t upload
  $want = (Select-String -Path src\build_id.h -Pattern '"([^"]+)"').Matches[0].Groups[1].Value
  Start-Sleep -Seconds 60
  if ((Ask "build") -like "*$want*") { "LANDED"; break }
}
```

A build id looks like `2026-12-08 08:45:38 g17f01b8+`; the `+` means the tree had
uncommitted or untracked files. `src/build_id.h` is generated each build by
`scripts/extra_targets.py` and is git-ignored.

If an OTA fails with `WinError 10013`, it is a Windows socket hiccup: retry.

### Serial

115200 baud. A 2-second heartbeat prints:

```
[hb] up=620s heap=93428 apb=80000000 wifi=connected ble=adv loops/s=979 worst=2039us
```

Only one program can hold the COM port; a background capture still holding it makes
the next one fail silently with "Access is denied" in its log.

### Host tests

```
python tools/hosttest/run.py
```

Compiles the **real** `knobui.cpp`, `encoder_decode.h` and `specparse.h` on the PC.
Any C++17 compiler works; without one:

```
pip install --target <temp-dir> ziglang      # then set PYTHONPATH=<temp-dir>
```

Install it into a temporary directory, never into the repo or PlatformIO's Python.
Temp cleanup tends to half-delete it; just reinstall.

### Live-device conformance

```
python tools/spec_check.py <host> --check-refusals      # about 2 minutes
python tools/spec_check.py <host> --slow                # adds the 5-minute TCP idle test
```

Works against any device implementing `docs/REMOTE-CONTROL.md`. Only pass
`--check-refusals` for firmware you know refuses `reboot`/`wifi ...`.

---

## 5. Architecture

### Cooperative loop

`main.cpp`'s `loop()` calls, in order, each tagged with a "stage" number so a hang
can be attributed:

1. `Net::tick()` — WiFi state machine, web server, captive DNS
2. `Tcp::tick()`
3. `Display::tick()` — content rebuild, scrolling, flashing, alert and wake timers
4. `Ota::tick()`
5. `Sleep::tick()`
6. `Ble::tick()`
7. serial line reader (inline)
8. `Encoder::tick(); KnobUi::tick(); Switches::tick();` (and the compiled-out `Buttons::tick()`)

Roughly 1,000 iterations per second with the panel attached. **Nothing may block.**
No `delay()` in a tick. The display scrolls on a 40 ms default step, so a long
iteration is visible as stutter.

### Tasks, interrupts, cores

| What | Core | Priority | Notes |
|---|---|---|---|
| Arduino `loop()` | 1 | 1 | everything above |
| `dimpwm` task | 1 (loop's) | 22 | software dimming; only runs while dimming |
| gptimer alarm ISR | 1 | ISR | wakes `dimpwm`; no SPI, no lock |
| encoder GPIO ISR | 1 | ISR | counts quadrature edges |
| `mon` task | 0 | 5 | reports if `loop()` stops advancing |
| WiFi, lwIP, esp_timer | 0 | high | why timing-critical work is **not** there |
| NimBLE host task | — | — | BLE writes only copy into a buffer |

The task watchdog is **10 s with panic**. The Arduino core already owns it, so
`esp_task_wdt_init()` fails and `esp_task_wdt_reconfigure()` is the call that
works. Check the return codes; an earlier version armed nothing and believed it had.

### Concurrency rules

- Only the loop task parses commands and mutates display state. BLE's write
  callback copies into a fixed buffer under a mutex; `Ble::tick()` runs the parser.
- The SPI bus has two writers (loop and `dimpwm`). **Every MD_MAX72XX call that can
  reach the bus must hold `HwLock`** (after `begin()` has created the mutex).
  `setColumn()` while updates are disabled is RAM-only and needs no lock;
  `control(UPDATE, ON)` flushes, so it does.
- ISRs must not read `const` tables in flash: flash is unavailable during NVS/OTA
  writes. `encoder_decode.h` decodes arithmetically for this reason.

---

## 6. Module by module

### `config.h`
Pins, panel size, encoder pins, ports, timeouts, BLE name and UUIDs, OTA hostname
and password, AP password, default timezone and clock format. `ENABLE_BLE`,
`BLE_AUTOSTART`, `ENABLE_ENCODER` compile features out.

### `main.cpp`
Boot banner, build id, clock and reset-reason report, watchdog, monitor task,
module `begin()` order, `loop()`, heartbeat. `RTC_NOINIT_ATTR` variables remember
the last stage across a reset (an RTC-watchdog reset still wipes them).

### `commands.cpp` / `.h`
The one parser. `String Cmd::handle(line, Source)` returns one reply line.
`splitRaw()` keeps case (messages, SSIDs, strftime); `split()` lower-cases only the
verb. `parseDuration()` is the **old** duration syntax used by `timer`/`alert`;
the spec's is in `specparse.h`.

### `display_mgr.cpp` / `.h`
The largest module: fonts, rasterising, scrolling, clock formats, stopwatch,
countdown timer, alerts, flashing, screen power and wake timer, brightness and
software dimming, orientation, and persisting all of those.

### `netmgr.cpp` / `.h`
States `connecting` → `connected`, or `portal`. Captive portal, scan cache, web
routes, JSON, mDNS (`Net::hostname()`: always `ledpanel-<mac>`), NTP, timezone, credentials.

### `tcpsrv.cpp`
One client, newcomer replaces it, 5-minute idle close, telnet IAC stripped and
never answered, no banner, CRLF replies.

### `blesrv.cpp`
NimBLE Nordic UART Service; advertises `LEDPanel`. `ble off` stops advertising
only — it deliberately does not de-initialise the stack.

### `switches.cpp`
Board 2's six switches as the input device (`ENABLE_SWITCHES`; the wall panel builds
it as stubs). Debounce and click/long come from `SwDebounce` in `encoder_decode.h`
(host-tested), so a switch behaves like the knob's push button. Roles `mode` and
`enter` call `KnobUi::rotate(+-1)` and `click()/longPress()`; `slot1-4` run stored
command lines through `Cmd::handle` at **network trust** (never serial), chained with
`;`. Roles and slots persist in NVS namespace `btn`, set with the `btn` command; one
switch per role. Pins are read with `gpio_get_level()` and set up with
`gpio_set_direction()`, never `pinMode()` (IO19 is the display's SPI MISO). The
`btn` status shows per-switch press counts, which is how to tell "no press seen"
from "press seen, nothing happened" when the board is not on USB. Verified on board 2
in December 2026: all six switches, press events and their effects (long presses
were seen working on Sun only). The role layout is a placeholder. The web page's
**Buttons** card (`btn` object in `/api/status`, `null` without switches; built by
`Switches::json()`) edits roles and slots by sending `btn` commands.

### `encoder.cpp`, `encoder_decode.h`, `knobui.cpp`
Pins and ISR; pure decode/debounce logic; and what the events mean. `knobui` has no
hardware dependency and is fully testable. The knob menu is drawn with the **alert**
mechanism, so while it is open `alert=` is active and `alert off` closes it.

### `sleepsched.cpp`
The nightly window. **Edge-triggered**: acts when the window is entered or left,
never continuously, so manual changes inside it stand. `set()` re-evaluates at once.
`g_applied` remembers what was actually done on entry so that is what gets undone.
Dimming uses `Display::setDimOverride()`, never `setIntensity()`.

### `otamgr.cpp`
ArduinoOTA (port 3232) and the shared hooks for `POST /update`. Holds NVS writes
and borrows the display for progress; restores it on failure. `uploadEnd()` ignores
calls when no upload actually started (wrong password). Rollback marker in NVS.

### `specparse.h`
Pure time-of-day and duration grammars from the spec, plus "seconds until HH:MM".

### `webui.h`
One PROGMEM HTML page. Buttons call `/api/cmd`; it polls `/api/status` every 2 s.

### `icons.h`
Generated frames for 18 animated 8×8 icons. `{name}` is still, `{name*}` animates.

---

## 7. The display pipeline

`MD_MAX72XX` is used as a dumb column buffer. The firmware renders text itself.

1. `currentText()` decides **what** to show: an active alert's text, else according
   to mode (message, or formatted clock / stopwatch / timer).
2. `build()` rasterises into `g_cols[]` (up to 1024 columns), choosing a font:
   - clock/stopwatch/timer: tall 8-row digits (`DIGIT5`, 5 wide) if they fit, else
     narrow 3-wide (`DIGIT3`), else the library font;
   - text in `narrow` font: hand-drawn 3×8 glyphs, falling back to the library font
     for the whole message if any character is missing;
   - otherwise the library 5×7 font, with `{icon}` tokens expanded.
3. `decideScroll()` / `staticOffset()` handle scrolling and justification.
4. `blit()` copies a `PANEL_COLUMNS` window to the chain, applying the seconds bar,
   flash blanking, flip and mirror.

`tick()` re-evaluates content at 20 Hz and redraws when the text changes; separate
timers drive scrolling, icon animation, the seconds bar and flashing. So a running
stopwatch's last digit advances in steps of about 5 centiseconds.

**Column convention:** bit 0 is the **top** row.

**Why not MD_Parola:** with this panel's wiring its text comes out mirrored, and
`PA_FLIP_LR`, which fixes that, **does not work with `SCROLL_*` effects** (its own
header says so). Short messages look fine and long ones are garbage. **Always test
scrolling with a message wider than the panel.**

**Orientation:** `DR0CR0RR0_HW`, mirror off. `CR`/`RR` flip pixels only *within* a
module, so no module type can reorder modules. With `DR0`, digit registers hold
columns, so the "column" flip bit is a vertical flip. Debug with a static `F`,
never scrolling text. `hw 0-7` and `mirror on|off` retune at runtime.

**Width budget** (40 columns): `HH:MM:SS` tall = 39; narrow = 27–29; `MM:SS.cc`
tall = 39; `M:SS.cc` = 33; `SS.cc` = 25. Knob menu labels were checked to fit.
Library-font glyphs are variable width: compute from the font table, not "6 per
character".

### Alerts and flashing

- `showAlert(msg, ms, flashMs)` overlays text; **`g_mode` and `g_message` are never
  touched** and nothing is saved. Stopwatch and timer keep counting underneath
  because they are computed from `millis()`.
- `setMode()` / `setMessage()` cancel an active alert.
- Flashing is a render-time blank in `blit()`, applied only in text mode or during
  an alert, so a leftover flash setting never blinks the clock.

### Screen power

`screen off` is the MAX7219 shutdown register. **Not persisted**: a reboot is
always lit (rule 4 of the spec). `screenOffUntil()` keeps a wake deadline in RAM;
any `setScreen()` clears it.

### Brightness and the level-0 software dimming

Levels 1–15 are hardware intensity. Level 0 is hardware minimum (1/32 duty), which
the owner found too bright, so it is **additionally** gated: the chip is switched in
and out of shutdown (`bright floor <pct> [hz]`, 100 = off).

- A gptimer ISR times the edges and wakes the high-priority `dimpwm` task, which
  does the SPI write. The first version used `esp_timer` (core 0) and flickered
  badly: hundreds of edges ≥0.8 ms late in 15 s.
- It is **armed 15 s after boot**, so a crash in it cannot boot-loop the board
  before WiFi is up. Keep that guard.
- The MAX7219 takes up to ~250 µs to leave shutdown, so very short lit phases may be
  uneven. This cannot be measured from the board.
- `bright floor stats` reports edge lateness.
- Whether the current version is flicker-free to the eye has not been reported.

---

## 8. State and persistence

NVS namespaces and keys:

| Namespace | Keys | Owner |
|---|---|---|
| `display` | `mode font just scroll speed bright clkstyle clkfont flip tmdur clkfmt msg flashms flrpct flrhz` | `display_mgr` |
| `ledpanel` | `ssid pass tz` | `netmgr` |
| `sleep` | `on start end dim` | `sleepsched` |
| `knob` | `spd rev` | `encoder` |
| `btn` | `roles p1-p4 l1-l4` | `switches` |
| `ota` | `pending tries pendlbl` | `otamgr` |

Rules:

- Display writes are **debounced 2 s** (`markSave()`); never write NVS per frame.
- `holdSaves(true)` suspends writing (used during OTA).
- **Never persist something that can stop the device accepting the command that
  undoes it.** This happened (a saved radio mode that hung at boot).
- Deliberately **not** persisted: screen on/off, wake timer, alerts, sleep dim
  override, mirror and hw type.
- Enum values are stored as numbers. **Append new enum values at the end** (see
  `CLK_HMS_BIG`) and widen the bounds check in `begin()`.
- `pio run -t erasenvs` wipes all of it (serial).

---

## 9. The command layer

### Conventions

- One line in, one line out.
- State change: `OK ...`. Bad input: `ERR ...`. A failed command **changes
  nothing** — parse and validate everything before touching state.
- A bare verb usually queries. Behaviour per command is tabulated in `API.md` §6.
- **Never feed `String::toInt()` unchecked into a setter**: it returns 0 for empty
  or non-numeric text. `bright` with no argument used to blank the panel this way.
  Use `isPlainInt()`.
- Verbs and keywords are case-insensitive; free text is not.

### Trust

`Source` is `SRC_NET` (default) or `SRC_SERIAL`. HTTP, TCP and BLE are
unauthenticated and pass `SRC_NET`; only `main.cpp`'s serial reader passes
`SRC_SERIAL`. Serial-only: `reboot`, `wifi set|clear|portal`, `diag cpu|crash|ble`.
**Any new destructive command must be serial-only.**

### The shared spec

`status`, bare `screen`, `screen ...`, `sleep ...`, `help` and the JSON fields
`device screen wake_epoch sleep time_epoch uptime_s` are defined by
`docs/REMOTE-CONTROL.md`. Their exact reply text is a contract with another client.
Do not append to the `status` line; put extra data in `info`.

Two duration syntaxes exist on purpose: spec (`screen off for`: bare = **minutes**,
`H:MM`) and legacy (`timer`, `alert`: bare = **seconds**, `MM:SS`).

### `diag`

A hardware probe. `diag cpu` can **permanently hang rev-0 silicon** (no watchdog
fires; needs the EN button) and refuses without `force`. `diag crash` hangs the
loop on purpose to exercise rollback.

---

## 10. Networking, web UI and BLE

### WiFi

- No saved network → portal (`LEDPanel-XXXX`, `192.168.4.1`, password in
  `config.h`).
- 30 s failing to associate, or 30 s of a dropped link → portal.
- In the portal it keeps scanning for the saved SSID, **but not while a client is
  attached**: scanning takes the single radio off-channel and drops the phone.
- Do **not** call `WiFi.begin()` on a timer; it stacks attempts and rebuilds the AP.
- Keep `WiFi.setSleep(false)`: modem sleep shifts clocks (it garbled serial, and on
  rev-0 clock switching is dangerous).
- Never call `server.begin()` before `WiFi.mode()` — it asserts inside lwIP.
- `server.handleClient()` must run in **every** state. It was skipped in portal mode
  from the first commit until December 2026, so the setup page never loaded. Fixed,
  and checked with a phone on board 2's AP (December 2026).
- **Never let the stock WebServer read a request line with its 5 s timeout.** A
  client that sends bytes but no CR (a browser trying HTTPS on port 80, a port scan)
  blocked `handleClient()` for 5 s + 5 s, which is the 10 s task watchdog: the board
  reset, and in portal mode the AP vanished and came back. `lib/WebServer` shortens
  the timeout to 400 ms while reading the request line and headers only; the timeout
  also sets the socket **write** timeout, so it is restored before body and
  response. A junk connection now costs about 1 s of loop time (measured).
- **The setup page's network list is filled before the AP exists.** Scans are
  paused while any phone is attached (they drop it), and a phone that has joined
  before re-joins within a second or two, so a later scan never ran and the list was
  empty. `startPortal()` does one blocking scan (about 3 s, nothing associated)
  when the cache is empty; with no saved network it then refreshes only every
  5 minutes (`PORTAL_LIST_REFRESH_MS`), with one it hunts every 20 s.
  `portalHunt()` must not return early when no network is saved.
- `startPortal()` disconnects from the router first. `wifi clear` / `wifi portal`
  used to arrive still associated: `tick()` saw `WL_CONNECTED` and dropped the
  portal straight back to "connected", and a scan then took 8 s.

### HTTP routes

| Route | Notes |
|---|---|
| `GET /` | setup form in portal mode, else control page |
| `GET /control`, `GET /wifi` | always those pages |
| `POST /save` | WiFi credentials; Basic Auth required unless in portal mode |
| `GET /api/cmd?c=` | the parser; 400 only if `c` is missing |
| `GET /api/status` | JSON |
| `GET /status` | tiny legacy JSON |
| `POST /update` | firmware, Basic Auth `admin` / OTA password |

### JSON and the page

The page only knows what `/api/status` sends. A past bug: six fields were read by
the page but never sent, so buttons never highlighted. **When adding UI, add the
JSON field and check both.** JSON is built by hand — escape anything free-form.
`sleep` in JSON is the spec's bare window or `null`; the human text is `sleepinfo`.

### BLE

Unauthenticated, in range of anyone nearby; treated as network. Writes are split on
newlines; the reply is one notification. The advertised name must be set explicitly
with `adv->setName()` (NimBLE 2.x does not copy it from `init()`), and the 31-byte
advertising budget is exactly full.

---

## 11. Traps and hard-won lessons

### The BLE saga (rev-0 board)

BLE hung the panel's board within seconds, with or without WiFi, and for days looked
like a defective radio. What was true:

- The chip supports BLE (eFuse says so; there is no Bluetooth erratum).
- Erratum **CPU-3.5** (rev 0 only): a direct CPU clock switch from 240 MHz can hang.
- Bluetooth **modem sleep** switches clocks constantly. Disabling it fixed it
  (82–109 s to failure before; 1000+ s after).
- WiFi-only had been stable because `WiFi.setSleep(false)` was already doing the
  same thing for the other radio.
- Theories that were wrong: heap, a 26 MHz crystal (it measures 40), power,
  deadlock, Bluedroid.

**Lesson:** after several failed firmware theories, change the hardware under test;
and having localised a fault to a board, still identify *which property* causes it.

### Boot hang

Roughly 24% of boots (4 of 17) on the rev-0 board produce no output and are reset by
the watchdog after about 9 s. Cause unknown. `otamgr` gives a new image three
attempts so this does not reject good firmware. Allow ~15 s after a reboot.

### OTA rollback

The Arduino core marks an image valid in `initArduino()`, but an image that hangs
*before* that is reverted by the bootloader. `otamgr` handles both, tracking the
partition label — "the other slot" is not necessarily the old image.

### Displaying changing text

Rebuilding resets scroll position. A label that changes faster than it scrolls
(OTA percentage, animated icon) never becomes visible. Keep the offset, or force
no-scroll.

### Editing source with scripts

Backslashes have been mangled by Python heredocs **repeatedly** (raw newlines in
string literals, a lost backslash in a font table, NUL bytes). Prefer the editor
tools; if scripting, write the script to a file, use raw strings, assert every
replacement matched exactly once, and compile with warnings visible.

### Telnet

Real telnet clients send IAC negotiation that used to be glued onto the first
command. Strip it.

### Time

`tz` takes a **POSIX** string with reversed signs: `PDT7` is UTC−7. The panel is in
British Columbia, which stopped changing clocks; a `PST8PDT,...` rule made the clock
an hour slow on 1 November 2026. The default is `PDT7`. Rules do not update
themselves.

---

## 12. Verification playbook

For any firmware change:

1. Build; zero warnings other than the known one.
2. `python tools/hosttest/run.py` if you touched the knob, spec grammars, or
   `display_mgr.h`.
3. Deploy by OTA and **confirm the build id**.
4. Exercise it over `/api/cmd` and read back with `info` / `status`.
5. If you touched screen, sleep, status, TCP or command handling:
   `tools/spec_check.py <host> --check-refusals`.
6. Restore brightness, mode, timer, sleep window, speed and whatever else you set.
7. Say what only a person can check.

Useful tricks:

- `knob cw|ccw|click|long` drives the whole knob UI without hardware.
- `status`/`info` report rendered width (`cols=39/40`) — a proxy for layout.
- A temporary message that is not saved: `alert 30s ...` (do not use `text`, which
  overwrites the saved message).
- The sleep window can be used to probe the device's local time.
- A reboot can be had by re-flashing (but OTA turns the screen on).
- To make sure a test can fail, break the code in a scratch copy and run it.
- A test fake must copy the real semantics, not an idea of them
  (`tools/hosttest/fake_display.cpp`).

---

## 13. Recipes

**Add a command**
1. Handle it in `commands.cpp` (validate first; `ERR` changes nothing).
2. Decide whether it is serial-only.
3. Add it to `helpText()`.
4. Update `API.md` (table, bare-query list) and `README.md`.

**Add a persisted display setting**
1. State variable; setter calls `markSave()` and sets `g_dirty`.
2. Write it in `saveSettings()`, read and bounds-check it in `begin()`.
3. Expose in `info`, and in `/api/status` + `webui.h` if the page needs it.

**Add a clock layout**
Append to `ClockStyle` (at the end), handle it in `formatClock()`, `build()`,
`clockStyleName()`, the bounds check in `begin()`, the `clock` command, the web
buttons, and `STYLES[]` in `knobui.cpp`.

**Add a knob menu item**
`Item` enum and `LABEL[]` (must fit 40 columns), `selectItem()`, tests in
`tools/hosttest/test_knob.cpp`, README table.

**Change the panel width**
`MAX_DEVICES`. Then check clock layouts and knob labels.

**Add an icon**
Design it as ASCII art, review it rendered, then generate `icons.h`.

---

## 14. Open items

Not verified on real hardware:

- The rotary encoder (wiring, direction, detent size, switch bounce).
- That the screen comes up lit after a real power cut while off.
- Whether level-0 dimming is flicker-free to the eye.

Known and not addressed:

- Cause of the rev-0 boot hang.
- The web UI, `/api/cmd`, TCP and BLE have no authentication.
- Default AP and OTA passwords are in the public repository.
- `wifi set` cannot express an SSID containing spaces (use the portal).
- `timer` still drops tenths above a minute; the display evaluates at 20 Hz.

Ideas the owner has heard about but not asked for: ambient light sensor, MQTT,
message rotation, weather.
