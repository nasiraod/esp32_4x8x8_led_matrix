# Remote control spec

One small command language for the screen on/off functions of my ESP32 devices
(the Hidaya prayer display and the LED matrix clock). Same commands, same
replies, same status JSON, so one client can drive both.

Status: **v1**. The prayer display implements all of it. The LED matrix
implements most; the gaps are listed at the end.

## Transports

All three feed the same parser, so a command behaves identically on each.

| Transport | How | Reply |
|---|---|---|
| HTTP | `GET /api/cmd?c=<url-encoded command>` | `200 text/plain`, one line. `400` only if `c` is missing. A failed command is still `200` with an `ERR` line, so check the prefix. |
| TCP | port **23**, one command per line (`nc <ip> 23`, telnet) | the reply line, `\r\n` terminated. Telnet IAC bytes are ignored, never answered. One client at a time, a new one replaces the old, closed after 5 min idle. |
| Serial | 115200 baud, one command per line | the reply line. |
| Status | `GET /api/status` | `200 application/json`, see below. |

There is **no authentication** (trusted LAN only; do not expose the ports).
Because of that, the language contains no destructive commands: reboot, forget
WiFi and factory reset stay serial-only or behind a device's own protected
route. Note that `GET` requests that change state can be triggered by any web
page open on a LAN machine; that is acceptable for screen control and is the
reason the command set stays small.

## Syntax

- Case-insensitive verbs and keywords, tokens separated by spaces.
- Reply is one line: `OK <detail>` or `ERR <reason>`. A failed command never
  changes state.
- **Time of day** `HH:MM`, also accepted as `HMM`/`HHMM` and with a trailing
  `h`: `6:00`, `06:00`, `0600`, `0600h`. 24-hour, device local time.
- **Duration**: `H:MM` (`2:30`), or parts with units (`1h30m`, `90s`, `45m`), or a
  bare number meaning **minutes** (`45`). `1h30` is an error. Range 1 s to 24 h.

## Commands

| Command | Effect |
|---|---|
| `screen` | report state (same line as `status`) |
| `screen on` | turn on; cancels any timer. Brightness is exactly what it was before. |
| `screen off` | turn off until told otherwise |
| `screen toggle` | |
| `screen off for <duration>` | turn off, turn on again after the duration |
| `screen off until <HH:MM>` | turn off, turn on at the next occurrence of that time (tomorrow if it has already passed today) |
| `sleep <HH:MM> <HH:MM>` | nightly window: off at the first time, on at the second. May wrap midnight. Start and end must differ. |
| `sleep off` | disable the window (turns the screen on if the window had turned it off) |
| `sleep` | report the window |
| `status` | `OK screen=on|off wake=<epoch|0> sleep=<HH:MM-HH:MM|off> time=<epoch> up=<s>s` |
| `help` | one-line summary |

Examples:

```
curl 'http://hidaya-basic.local/api/cmd?c=screen%20off'
curl 'http://hidaya-basic.local/api/cmd?c=screen%20off%20until%2006:00'
printf 'screen off for 2:30\n' | nc hidaya-basic.local 23
printf 'sleep 22:30 04:30\n'   | nc hidaya-basic.local 23
```

Replies: `OK screen off`, `OK screen off until 2026-11-16 06:00` (the local wake
time), `OK sleep 22:30-04:30`, `ERR bad duration (...)`, `ERR clock not synced yet`.

## Status JSON

```json
{"device":"hidaya","screen":"off","wake_epoch":1794812340,"sleep":"22:00-06:00",
 "time_epoch":1794799653,"uptime_s":983}
```

- `screen`: `"on"` or `"off"`. A touch-peek (below) still reports `"off"`.
- `wake_epoch`: Unix time the timer turns the screen on, or `null`.
- `sleep`: the nightly window as `"HH:MM-HH:MM"`, or `null`.
- A device may add fields (the prayer display's `/pf.json` is separate). Clients
  must ignore fields they do not know.

## Semantics

1. **"Off" means the light is off, nothing else.** The device keeps running and
   its display state is unchanged, so `screen on` returns to the same
   brightness. Brightness settings are never modified by on/off.
2. **Timers are one-shot.** `for`/`until` store a wake epoch. The device checks
   it itself, so the screen comes back even if WiFi or the controlling server
   is down. They need a synced clock: without one the command returns
   `ERR clock not synced yet` rather than guessing.
3. **The nightly window acts on transitions only.** Entering the window turns
   the screen off, leaving it turns it on. A manual `screen on` or `off` in the
   middle of a window stands until the window next begins or ends. Changing or
   disabling the window re-evaluates immediately.
4. **Boot.** The window is stored in flash and is re-applied after a reboot or
   power cut (a boot inside the window comes up dark once the clock is set). A
   manual off and any one-shot timer are **not** stored: a reboot turns the
   screen on. A display taped to a wall must never be stranded dark.
5. **Touch peek** (devices with a touchscreen). A touch while the screen is off
   lights it for 60 s and then it goes dark again. That touch, and the rest of
   the same press, is swallowed so it cannot press a control nobody could see.
   A timer that fires during a peek still turns the screen on.
6. **Firmware updates win.** Starting an OTA update turns the screen on, so the
   progress is visible.

## Per-device notes

- **Prayer display** (`src/screen_ctl.*`, `src/remote_cmd.*`): the backlight is a
  single GPIO on the Basic board (true off) and an I2C backlight MCU on the
  Advance board. Both are driven only from the main loop task. The Advance
  path builds but is untested on hardware.
- **LED matrix**: "off" is the MAX7219 shutdown register.

## Where the LED matrix repo differs

It now implements everything above; `tools/spec_check.py` in that repo checks a
live device against this document. What it adds or does differently, on purpose:

1. **Extra commands** (text, alert, flash, mode, knob, ...) outside the screen
   on/off language.
2. `sleep` takes an optional third argument, a dim level, and only then adds
   ` dim=N` to its reply. `timer` and `alert` keep an older duration syntax (a
   bare number is seconds); only `screen off for` uses the one defined here.
3. The old full status dump is now `info`; `status` is the line above.
4. `reboot`, `wifi set|clear|portal` and the destructive `diag` subcommands are
   refused over HTTP, TCP and BLE, as rule 5 asks, and `POST /save` (which
   changes the WiFi from a browser) needs the device password once connected.
5. BLE is a fourth transport and is treated as unauthenticated like the others.
6. Rule 4 (a manual off and timers are not stored) holds by construction: the
   `screen` value is no longer written to flash. It is the one rule a script
   cannot check, since nothing it can send reboots the device.
