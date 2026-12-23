# LED Panel Control API

Reference for controlling the ESP32 LED matrix panel programmatically — written
for an AI agent or automated client to read once and act on, not as a tutorial.
For hardware/build/flash instructions see `README.md`; this document covers
**only** the runtime control surface: how to connect, what to send, and what
comes back.

Every example reply in this document was captured from a live device
(firmware built November–December 2026), not written from
memory — except the dates and times inside `screen off for/until` replies,
which are illustrative. If the device's `build` reply is later than that,
treat anything here that looks version-sensitive as a hint, not a guarantee —
cross-check with the live `help` and `info` commands first.

- Panel: 5 daisy-chained 8×8 MAX7219 modules, **40 columns** wide.
- One command parser (`src/commands.cpp`) is shared by **every** transport
  below — a command behaves identically regardless of which one you use, and
  this document's command reference applies to all of them without exception.

---

## 1. Transports

| Transport | Address | Framing | Notes |
|---|---|---|---|
| **HTTP** | `http://<ip>/api/cmd?c=<command>` (GET) | one command per request, URL-encoded | reply is the raw response as `text/plain`, HTTP 200 even for `ERR ...` replies |
| **TCP / Telnet** | `<ip>:23` | one command per line, `\n` or `\r` terminated; each reply is one line, CRLF-terminated | **one client at a time** — a new connection replaces the old one — and an idle client is closed after **5 minutes**. Telnet negotiation (IAC) is stripped and **never answered**. There is **no greeting**: the only bytes sent are replies. Plain `nc` works too. |
| **Serial (USB)** | 115200 8N1 | one command per line, `\n` or `\r` terminated | same framing as TCP |
| **BLE** | device name `LEDPanel`, Nordic UART Service | write to RX, subscribe to TX for the reply | see §1.1 |

Use `http://ledpanel-<mac>.local` instead of a raw IP once the panel has joined your
WiFi — it registers that mDNS name on connect. `<mac>` is the last three bytes of
the board's WiFi MAC in lower-case hex (for example `ledpanel-819b44`), so every
board names itself; `wifi status` over any channel ends with `host=<name>`. The IP is also shown on the
panel itself when it first associates, and in `status` / `/api/status`.

If the device cannot join any saved WiFi network, it falls back to a SoftAP
named `LEDPanel-XXXX` (open the captive portal at `192.168.4.1` to configure
credentials) while continuing to scan for the saved network in the
background. BLE and serial work in this state too, so those are the reliable
fallback transports if WiFi is not yet configured.

### 1.1 BLE details

```
Device name:        LEDPanel
Service UUID:       6E400001-B5A3-F393-E0A9-E50E24DCCA9E   (Nordic UART Service)
RX characteristic:  6E400002-B5A3-F393-E0A9-E50E24DCCA9E   (WRITE / WRITE_NO_RESPONSE — send commands here)
TX characteristic:  6E400003-B5A3-F393-E0A9-E50E24DCCA9E   (NOTIFY — replies arrive here)
```

- You must subscribe to notifications on the TX characteristic (write `0x0001`
  to its CCCD) to receive replies — most BLE terminal apps (nRF Connect,
  Serial Bluetooth Terminal) do this automatically on connect.
- A write is split on `\n` if it contains one; otherwise the whole write is
  treated as a single command. A trailing newline is optional either way.
- Only one command's reply is sent per command — there is no unsolicited
  push notification stream (the device does not proactively notify on state
  changes from other transports; poll `status` / `/api/status` for that).
- BLE may be entirely absent on a given build: if the firmware was compiled
  with `ENABLE_BLE=0`, the device will not advertise at all. Confirm with the
  `ble` command over another transport first if you are unsure.

### 1.2 Reply conventions (all transports)

- A command that **changes state** replies `OK <summary>` on success.
- A command that **fails validation** replies `ERR <usage or reason>`.
- A command that **only reports state** (a bare verb such as `mode`) replies with
  the bare value/line — no `OK`/`ERR` prefix. The exceptions are the commands
  `docs/REMOTE-CONTROL.md` defines — `status`, `screen`, `sleep` — which reply
  `OK ...` as the spec says.
- A command that **fails never changes state**: everything is parsed and checked
  before anything is touched.
- **Serial-only commands.** Everything arriving over HTTP, TCP or BLE is
  unauthenticated, so `reboot`, `wifi set`, `wifi clear`, `wifi portal` and the
  `diag` subcommands other than `diag chip` are accepted only over the USB cable
  and reply `ERR <command> is serial-only` anywhere else.
- Empty input (blank line) produces no reply at all, on every transport.
- The command verb and any fixed keyword arguments (`on`/`off`/`auto`,
  `left`/`center`/`right`, clock style names, etc.) are **case-insensitive**.
  Free-form text is **case-preserved**: message text, WiFi SSID/password, and
  `clock custom` strftime formats.

---

## 2. Command reference

`<...>` = required argument, `[...]` = optional, `a|b` = choice. Arguments are
space-separated; a message/text argument is "the rest of the line" and may
itself contain spaces.

| Command | Syntax | Effect | Example → reply |
|---|---|---|---|
| Help | `help` / `?` | Lists every command, one line. | — |
| Build | `build` / `version` | Firmware build identity. | `build` → `build 2026-10-01 09:23:08 gecc7769+` |
| Status | `status` | The shared spec's one line: `OK screen=on\|off wake=<epoch\|0> sleep=<HH:MM-HH:MM\|off> time=<epoch> up=<s>s` (§3.0). `time=0` until the clock has synced. | `status` → `OK screen=on wake=0 sleep=off time=1794802402 up=201s` |
| Info | `info` | The full one-line state dump this device used to print as `status` (§3.1). | — |
| Reboot | `reboot` | Immediate software restart. **Serial-only** — refused over HTTP, TCP and BLE. | → `OK` |
| Icons | `icons` | Lists every `{name}` token usable inside message text; a trailing `*` marks ones with an animated frame (use `{name*}`). | → `icons: bell* check cloud ... {name} still, {name*} animated` |
| Text | `text <msg>` | Show `<msg>`, switch to text mode. Bare `text` (no message) errors. Clears any active permanent flash. | `text Hello World` → `OK text` |
| Mode | `mode [text\|stopwatch\|timer\|clock]` | Bare: **query** current mode. With an argument: switch mode (does not touch the content of that mode). | `mode` → `mode clock`; `mode timer` → `OK mode timer` |
| Alert | `alert <time> [flash <speed-ms>] <msg>` | Show `<msg>` for `<time>`, then **auto-revert** to whatever was showing before — without disturbing it (a clock keeps time, a stopwatch keeps counting, underneath). See §2.1 for `<time>` syntax and the flash-clause grammar. | `alert 10s Back soon` → `OK alert 10s` |
| Alert off | `alert off` | Cancel an active alert immediately, reverting now instead of waiting it out. Safe to call with none active. | → `OK alert off` |
| Alert status | `alert` / `alert status` | Query: time remaining, or `off`. | `alert` → `alert 4s left` or `alert off` |
| Flash (permanent) | `flash <speed-ms> <msg>` | Show `<msg>`, flashing (blank/show toggle) every `<speed-ms>`. Behaves like `text`, persists like `text` — not temporary. `<speed-ms>` range: **50–5000**. | `flash 300 SALE` → `OK flash 300ms` |
| Flash off | `flash off` | Stop flashing (message stays, stops blinking). Safe with none active. | → `OK flash off` |
| Flash status | `flash` / `flash status` | Query: current speed, or `off`. | `flash` → `flash 300ms` or `flash off` |
| Scroll | `scroll on\|off\|auto` | `auto` = scroll only if the message is wider than 40 columns. **No bare-query form** — `scroll` alone errors. | `scroll auto` → `OK scroll auto` |
| Align | `align left\|center\|right` | Text justification. **No bare-query form.** | `align left` → `OK align left` |
| Font | `font [normal\|narrow]` | `normal` = full 5×7 ASCII; `narrow` = 3×8 caps-only, ~34% narrower. Bare: query (format differs — see note below). | `font` → `font=normal (normal\|narrow; narrow is 3x8 uppercase)` |
| Speed | `speed <ms>` | Scroll step interval, range **5–1000**. ⚠️ **No real bare-query form** — see §6 gotcha. | `speed 40` → `OK speed 40` |
| Brightness | `bright [0-15\|up\|down]` / `brightness ...` | **Bare: query** (`bright 5`). With a number: set the panel intensity; `up` / `down` move one level (`up` wraps from 15 to 0; `down` stops at 0); anything else is an `ERR` and changes nothing. Levels 1-15 are hardware intensity; **level 0 is additionally dimmed in software** below the chip's minimum (see `bright floor`). | `bright` → `bright 5`; `bright 8` → `OK bright 8` |
| Brightness floor | `bright floor [<5-100> [<hz>]]` | How dim level 0 is: lit for `<5-100>`% of each cycle (default 20; **100 turns the software dimming off**) at `<hz>` (200-4000, default 1000). Persisted. Bare `bright floor` is a query. Rejects a combination that would make an on or off phase shorter than 60 µs. `bright floor stats` reports how late the switching edges were (add `reset` to start a new window). The switching starts 15 s after boot. | `bright floor` → `bright floor 20% @1000Hz level0=pwm lit=20.1% toggles=84937` |
| Screen | `screen [on\|off\|toggle\|off for <duration>\|off until <HH:MM>]` | MAX7219 hardware shutdown — the light and nothing else, so brightness is exactly what it was when it comes back. **Bare `screen` is the status line**, not a no-op. `on` cancels any timer; plain `off` clears one. `off for <duration>` / `off until <HH:MM>` turn it off and **the device turns it back on by itself** at the stored deadline (replies `OK screen off until 2026-11-16 06:00`, the local wake time); `until` means the *next* occurrence, so a time already passed today — or the current minute — is tomorrow. Timers need a synced clock (`ERR clock not synced yet`) and are **not saved**. **Never saved across a reboot**: it always comes up lit. | `screen off for 2:30` → `OK screen off until 2026-11-15 23:41` |
| Flip | `flip on\|off\|toggle` | 180° rotation, for upside-down mounting. Bare `flip` is a no-op that reports `OK flip on\|off`. | `flip on` → `OK flip on` |
| Mirror | `mirror on\|off` | Panel wiring compensation; not normally needed. **No bare-query form** (unlike `flip`). | `mirror off` → `OK mirror off` |
| HW type | `hw [0-7]` | MAX7219 module type index, for orientation bring-up. Bare: query. | `hw` → `hw=0 (0-7)` |
| Stopwatch | `sw start\|stop\|toggle\|reset` | Switches to stopwatch mode as a side effect. **No bare-query form** (bare `sw` errors — use `status`). | `sw toggle` → `OK sw running 1234ms` |
| Timer | `timer <dur>\|start\|stop\|toggle\|reset` | `<dur>` sets **and starts** a countdown (see §2.1 for syntax); switches to timer mode. Bare/`status`: query. | `timer 5m` → `OK timer 5m00s running` |
| Clock style | `clock hmbar\|hmblink\|ms\|hms\|hmsbig\|custom <strftime>` | Switches to clock mode. `hmsbig` needs ≥39 columns (this panel has 40) or silently falls back to `hms`'s narrow digits. `custom` takes a strftime format string as free text. Bare/`status`: query. | `clock hms` → `OK clock hms` |
| Clock font | `clock font <stock\|big>` | `stock` = 5×7 with room for the `hmbar` seconds bar; `big` = 8-row digits, no bar room. **No bare-query form** — `clock font` alone errors; the current value is only visible via `clock` (bare) or `status`. | `clock font big` → `OK clock font big` |
| Timezone | `tz [<posix-tz>]` | Bare: query. With an argument: set and apply immediately (affects clock mode and NTP-derived time). Saved. The default until one is saved is `PDT7` (UTC-7 all year; POSIX signs are reversed). | `tz America/Denver`→ wrong; use POSIX form, e.g. `tz MST7MDT,M3.2.0,M11.1.0` |
| BLE | `ble [on\|off]` | Bare: query name/address/UUID/connection state. `on`/`off` toggles **advertising only** (the stack stays initialised; an existing connection is not dropped by `off`). Errors if BLE was not compiled into this build. | `ble` → `ble advertising name=LEDPanel addr=AA:BB:CC:DD:EE:FF uuid=6E400001-...` |
| Switches | `btn [status\|role <switch> <role>\|slot <1-4> press\|long <command>\|none\|reset]` | Board 2's six symbol switches (`sun tree wheel mountains sailboat waves`, or `sw1`-`sw6`). Roles: `mode`, `enter`, `slot1`-`slot4`, `off`; a role is on at most one switch (assigning it takes it from the other). A slot's press / long-press command may chain several with `;` and runs with network permissions (so no `reboot` / `wifi`); it may not contain `btn`. Persisted. Bare: query, including per-switch press counts since boot. A build without `ENABLE_SWITCHES` replies `ERR this build has no switches`. | `btn` → `btn events=6 last=waves/press \| sun=slot1(1p/0l) tree=slot2(1p/0l) wheel=mode(1p/0l) ...`; `btn role wheel mode` → `OK wheel=mode` |
| Knob | `knob [cw\|ccw [n]\|click\|long\|steps 1\|2\|4\|reverse on\|off]` | The rotary-encoder interface — see §2.3. Bare: query state and wiring diagnostics. `cw`/`ccw`/`click`/`long` **act**: they inject exactly the events the physical knob produces. `steps`/`reverse` tune a real encoder (persisted). | `knob` → `knob state=idle steps=4 reverse=off detents=0 edges=0 sw=up pins=32/33/25`; `knob click` → `OK knob idle` |
| WiFi | `wifi status\|set <ssid> [pass]\|clear\|portal` | `status` is open. **`set`, `clear` and `portal` are serial-only.** `set` saves credentials and connects (SSID/password are case-preserved; an SSID containing a space cannot be passed this way — use the captive portal form instead). `clear` forgets credentials and opens the portal. `portal` forces the portal up without clearing anything. | `wifi status` → `wifi=connected ip=192.168.1.187 ssid=MyNet ap=` (`ap=` is only non-empty while the SoftAP portal is actually running) |
| Sleep window | `sleep [<HH:MM> <HH:MM> [dim 0-15] \| off]` | The spec's nightly window: off at the first time, on at the second; may wrap midnight; the two must differ. Times accept `6:00`, `06:00`, `600`, `0600`, each with an optional trailing `h`. Changing or disabling it **takes effect immediately**; `off` lights the screen if the window had darkened it. It acts only on entering/leaving the window, so a manual `screen on` mid-window stands. **Saved**, and re-applied after a reboot once the clock is set. The optional `dim` (0-15 instead of blanking) is temporary — the saved brightness is untouched, `bright` reports the dimmed level while the window is active, and a manual `bright` during the window stays after it ends. It is this device's own extension and is the only thing that adds ` dim=N` to a reply. Bare `sleep` reports. | `sleep 22:30 04:30` → `OK sleep 22:30-04:30`; `sleep` → `OK sleep off` |

### 2.1 Duration and speed syntax

**Two duration syntaxes exist, and they differ.** `screen off for` uses the shared
spec's: a bare number is **minutes** (`45`), `H:MM` (`2:30`), or parts with units
(`1h30m`, `90s`); `1h30` is an error; range 1 s to 24 h. `timer` and `alert` are
this device's own and use the older one below, where a bare number is **seconds**
and `MM:SS` is minutes:seconds. `timer 90` is 90 seconds; `screen off for 90` is
90 minutes.

Any `<time>`/`<dur>` argument to `alert` or `timer` accepts:

- A bare integer = **seconds**: `90`
- Unit-suffixed, combinable: `5m`, `1h30m`, `2m30s` (`h`/`m`/`s`)
- `MM:SS`: `05:30`

An invalid duration (`alert bogus hello`, `timer nonsense`) replies
`ERR ...` and changes nothing.

A `<speed-ms>` argument (`alert ... flash <speed-ms> ...`, `flash <speed-ms>`)
is always a **bare integer in milliseconds**, range **50–5000**. It is never
suffixed and is parsed completely differently from a duration — see the
grammar note below.

### 2.2 The `alert ... flash <speed-ms> ...` grammar, precisely

```
alert <time> <message>
alert <time> flash <speed-ms> <message>
```

Both `<time>` and `<speed-ms>` are bare integers, and `<message>` is free text
that may itself start with a digit (`alert 10s 42 is the answer`). A purely
positional "two numbers then the message" grammar cannot tell the two forms
apart, so the **literal word `flash`** is required to introduce the optional
speed clause — it is not optional punctuation, it is the disambiguator:

- `alert 10s Hello` → shows "Hello" for 10s, no flash.
- `alert 10s flash 300 Hello` → shows "Hello" for 10s, flashing every 300ms.
- `alert 10s flash sale now` → the token after `flash` ("sale") is not a
  number, so the flash clause is rejected and the **entire** remainder,
  including the literal word "flash", becomes the message: shows
  "flash sale now" for 10s, not flashing.
- `alert 10s flash 99999 hi` → `99999` **is** a number but out of the
  50–5000 range → this call **errors** (`ERR alert flash speed 50-5000 ms`)
  rather than falling back to treating it as a plain message. This is the one
  sharp edge in the grammar: a message that is itself meant to start with the
  literal words "flash `<number-in-range>`" will be misread as the flash
  clause. If you need to display such a message, there is no escape sequence
  for it — rephrase the message instead.

### 2.3 The `knob` command and the rotary knob

The panel can have a rotary encoder with a push switch (CLK=GPIO32, DT=GPIO33,
SW=GPIO25; see `README.md` for wiring). `knob cw|ccw|click|long` feed the same
four events into the same state machine, so an automated client can drive the
whole interface with no hardware attached — and **they act, they do not just
report**: `knob click` on the clock starts the stopwatch.

| State string | Meaning |
|---|---|
| `idle` | no menu open |
| `menu:<ITEM>` | menu open on `CLOCK` `WATCH` `TIMER` `TEXT` `BRIGHT` `STYLE` `OFF` |
| `bright:<0-15>` | adjusting brightness |
| `style:<name>` | adjusting the clock layout (`hmbar` `hmblink` `ms` `hms` `hmsbig`) |
| `timer:<MM:SS>` | adjusting the timer duration |

Every `knob cw|ccw|click|long` reply is `OK knob <state>`; `cw`/`ccw` take an
optional count, 1–20. Behaviour of each event in each state is tabulated in
`README.md` under *Rotary knob*; the short version:

- **Idle:** `cw`/`ccw` open the menu. `click` on the clock starts the stopwatch
  from zero (a stopwatch already running is shown, never reset); on the stopwatch
  or timer it starts/stops. `long` resets the stopwatch/timer, and a second `long`
  at zero returns to the clock.
- **Menu:** `cw`/`ccw` move through the list (it wraps), `click` selects,
  `long` cancels. Idle for 5 s cancels.
- **Adjusters** (`bright`, `style`, `timer`): `cw`/`ccw` change the value,
  `click` or 5 s idle keeps it, `long` undoes it.
- **If the panel is blanked** (`screen off` or the sleep schedule), the first
  event of any kind only wakes it and does nothing else.
- **During an OTA update** every event is ignored.

Things that will surprise a client:

- **The menu is drawn with the alert mechanism.** While it (or the brightness or
  timer adjuster) is open, `status` shows `alert=Ns left` and `/api/status` shows
  `"alert":"5s"`. `alert off` closes it. The clock-style adjuster has no overlay
  — the clock itself is the preview.
- **`mode` does not change while a menu is open** — same rule as any alert.
  Selecting a menu item is what changes it.
- **A `knob` event can change persisted state.** Switching mode, brightness, or
  clock style from the knob is saved exactly as if done by command.
- `knob steps` takes `1`, `2` or `4` (edges per click; most encoders are `4`);
  `knob reverse on` flips the direction. Both are saved across reboots.
  `edges` in the bare reply counts every pin-change interrupt, noise included;
  `detents` counts clicks after steps/reverse, clockwise positive. If `edges`
  never moves when you turn the knob, it is a wiring problem, not a settings one.

---

## 3. Status and telemetry

Two different ways to read device state exist, and they are **not** the same
shape — pick whichever has the field you need, or poll both.

### 3.0 `status` command — the shared spec's line (text, any transport)

```
OK screen=on wake=0 sleep=off time=1794802402 up=201s
```

- `screen` — `on` or `off`.
- `wake` — Unix time the pending `screen off for/until` timer turns it on, or `0`.
- `sleep` — the nightly window `HH:MM-HH:MM`, or `off`.
- `time` — Unix time, or `0` until the clock has synced.
- `up` — seconds since boot.

A bare `screen` returns the same line. This is exactly the line
`docs/REMOTE-CONTROL.md` defines; nothing is appended to it.

### 3.1 `info` command — everything else (text, any transport)

One line, `key=value` pairs space-separated. Full field list, in order:

```
mode align scroll(live) cols/PANEL_COLUMNS speed bright font clock/clockfont
hw screen sleep flip mirror timer/run-or-stop sw/elapsed-ms wifi ip ssid
ble alert flash build
```

Live example:

```
mode=clock align=center scroll=auto(static) cols=39/40 speed=40 bright=0
font=normal clock=hmsbig/big hw=0 screen=on sleep=disabled flip=off
mirror=off timer=1m00s/stop sw=stop/0ms wifi=connected ip=192.168.1.187
ssid=MyNet ble=advertising alert=off flash=off build=2026-10-01 09:23:08 gecc7769+
```

Notes on fields that aren't self-explanatory:

- `scroll=auto(static)` — the first part is the **preference** (`on`/`off`/
  `auto`); the parenthesised part is whether it is **actually** scrolling
  right now.
- `cols=39/40` — rendered width of current content / panel width.
- `clock=hmsbig/big` — clock **style** / clock **digit font**, independent
  settings (see the `clock` and `clock font` commands).
- `timer=1m00s/stop` — remaining time / `run` or `stop`. Does **not**
  distinguish "stopped because it finished" from "never started" — use the
  `timer` command itself for that (`running`/`done`/`stopped`).
- `sw=stop/0ms` — running state / elapsed milliseconds.
- `alert=4s left` or `alert=off`.
- `flash=300ms` or `flash=off`.

This line has fields the JSON endpoint lacks entirely: **`hw`, `mirror`,
`sw`**, and the live scrolling sub-state. If you need any of those, use this,
not `/api/status`.

### 3.2 `GET /api/status` (HTTP only, JSON)

```json
{
  "mode": "clock",
  "align": "center",
  "scroll": "auto",
  "bright": 0,
  "speed": 40,
  "timer": "0 stop",
  "cols": 39,
  "wifi": "connected",
  "ip": "192.168.1.187",
  "ssid": "MyNet",
  "clock": "hmsbig",
  "clockfont": "big",
  "font": "normal",
  "flip": "off",
  "screen": "on",
  "sleep": "disabled",
  "ble": "advertising",
  "blename": "LEDPanel",
  "bleaddr": "24:0a:c4:81:9b:46",
  "alert": "off",
  "flash": 0,
  "build": "2026-10-01 09:23:08 gecc7769+"
}
```

| Field | Type | Values / notes |
|---|---|---|
| `mode` | string | `text` \| `stopwatch` \| `timer` \| `clock` |
| `align` | string | `left` \| `center` \| `right` |
| `scroll` | string | `on` \| `off` \| `auto` — **preference only**, no live scrolling flag in this endpoint |
| `bright` | number | 0–15 |
| `speed` | number | ms, 5–1000 |
| `timer` | string | `"<remaining-seconds> run\|done\|stop"`, e.g. `"45 run"` |
| `cols` | number | rendered width of current content, in columns |
| `wifi` | string | `connected` \| `connecting` \| `portal` |
| `ip` | string | dotted-quad |
| `ssid` | string | `(none)` if no network saved |
| `clock` | string | clock style name (`hmbar`\|`hmblink`\|`ms`\|`hms`\|`hmsbig`\|`custom`) |
| `clockfont` | string | `stock` \| `big` |
| `font` | string | `normal` \| `narrow` |
| `flip` | string | `on` \| `off` |
| `screen` | string | `on` \| `off` |
| `sleepinfo` | string | free-form schedule state for the GUI, e.g. `"23:00-07:00 [asleep] dim=2"` or `"disabled"` |
| `device` | string | `"ledpanel"` — the shared spec's device name |
| `wake_epoch` | number \| null | Unix time the `screen off for/until` timer fires, or `null` |
| `sleep` | string \| null | the spec's nightly window as `"HH:MM-HH:MM"`, or `null` |
| `time_epoch` | number | Unix time now, or `0` until the clock has synced |
| `uptime_s` | number | seconds since boot |
| `host` | string | mDNS name, `ledpanel-<mac>.local` |
| `btn` | object or null | switch setup on a build with switches (`sw`, `role` per switch; `press`, `long` per slot 1-4), else `null` |
| `ble` | string | `connected` \| `advertising` \| `idle` \| `off` |
| `blename` | string | advertised BLE name (constant, `"LEDPanel"`) |
| `bleaddr` | string | BLE MAC, or `"n/a"` if BLE is off/not built |
| `alert` | string | `"<N>s"` remaining, or `"off"` |
| `flash` | number | ms, or `0` if not flashing (this is the **live effective** speed — during an alert's own flash it reflects that, not any separately-configured permanent speed) |
| `build` | string | `"<date> <time> g<short-sha>[+]"` — trailing `+` means uncommitted changes were present at build time |

Fields present in `info` but **absent here**: `hw`, `mirror`, `sw`.

### 3.3 `GET /status` (HTTP only — do not confuse with `/api/status`)

A much smaller, legacy JSON object, used by the captive-portal page only:

```json
{"state":"connected","ssid":"MyNet","ip":"192.168.1.187"}
```

Prefer `/api/status` (§3.2) for anything new — `state` here is the same value
as `wifi` there.

---

## 4. Other HTTP endpoints

These exist for the browser-based control page and firmware updates, not for
general scripted control — but are documented for completeness.

| Method | Path | Purpose |
|---|---|---|
| GET | `/` | Control page (connected) or WiFi setup form (portal mode) |
| GET | `/control` | Control page, always, regardless of connection state |
| GET | `/wifi` | WiFi setup form, always reachable |
| POST | `/save` | Submits WiFi credentials from the setup form (`ssid`/`ssid_manual`, `pass`). While the config portal is up the AP password is the protection; **once connected it needs HTTP Basic Auth** (`admin` + the OTA password), the same as `/update`, since changing the network is as powerful as the serial-only `wifi set`. |
| GET | `/api/cmd?c=<command>` | **The programmatic command endpoint — see §1.** |
| GET | `/api/status` | **JSON telemetry — see §3.2.** |
| GET | `/status` | Legacy minimal JSON — see §3.3 |
| POST | `/update` | Firmware upload (multipart form, field name `firmware`), **HTTP Basic Auth required** — see §5 |

---

## 5. Firmware updates (OTA)

Two paths, both requiring the OTA password (`ledpanel-ota` by default, set in
firmware at build time — treat as a secret, not a public default):

- **ArduinoOTA** (network push, typically via `pio run -e esp32ota -t upload`
  or raw `espota.py`): hostname `ledpanel-<mac>.local` (see above), port `3232`, same password.
- **HTTP upload**: `POST /update` with HTTP Basic Auth (`admin` / the OTA
  password) and the `.bin` as multipart field `firmware`. Reply is `200` +
  `"OK - rebooting into the new firmware"` on success, `500` + an error
  string on failure (old firmware is kept and continues running).

A failed update restores whatever the panel was showing and flashes `OTA ERR`
for 5 s (it is an ordinary alert, so `alert=` reports it). A request with the
wrong password gets `401` and does not touch the display.

The device self-tests a freshly flashed image for 30 seconds before
committing to it, with up to 3 boot attempts, before automatically rolling
back to the previous working image if it never stabilizes. A command sent
mid-rollback may simply not be answered — treat a timeout here as "wait and
re-check `build`," not as a protocol error.

---

## 6. Known gotchas

- **Bare-query support is inconsistent across commands** — this is the
  existing behavior, not a simplification on this document's part:
  - Have a bare-query form: `bright`, `mode`, `font`, `hw`, `clock`, `tz`, `wifi`,
    `sleep`, `timer`, `alert`, `flash`, `ble`, `knob`, `diag`.
  - Bare `screen` and `status` return the spec's status line. Bare `flip` is a
    harmless no-op that replies `OK flip on|off`.
  - Bare input **errors**: `scroll`, `align`, `mirror`, `sw`, `text`,
    `clock font`, `speed`.

  When scripting against this device, always pass an explicit argument
  unless you have specifically confirmed the bare behavior of that command
  above.
- **`mode <x>` switches which mode is displayed; it does not touch that
  mode's own content.** Switching to `timer` does not start or change the
  timer — set it separately with `timer <dur>`. Same for `clock` (style is
  independent, set with `clock <style>`) and `stopwatch` (`sw start`, etc).
- **An `alert` never changes `mode`.** While one is active, `status`/
  `/api/status` still report the mode that was showing *before* the alert
  (a clock stays reported as `clock`) — the only signal that an alert is
  overlaying it is the separate `alert=` field. Don't infer "no alert
  active" from the `mode` field.
- **Hardware note, not a firmware bug:** at least one of this project's two
  ESP32 boards (an original-revision "rev-0" chip) hangs transiently on
  roughly 1 in 4 boots, recovering on its own via watchdog within ~10s. If an
  OTA update or `reboot` seems to produce no response for ~10–15s, that is
  normal recovery, not a stuck device — wait and retry `build`/`status`
  before concluding the panel is unreachable.

---

## 7. Diagnostic commands — not for routine use

`diag` is a hardware bring-up/debug family, not part of the stable control
surface. An automated client should not call it except to deliberately
reproduce or investigate a hardware issue. **Only `diag` / `diag chip` is
available over HTTP, TCP or BLE**; `cpu`, `crash` and `ble` are serial-only.

| Command | Effect | Risk |
|---|---|---|
| `diag` / `diag chip` | Chip revision, core count, live CPU/APB/XTAL frequency, free heap. | None — read-only. |
| `diag cpu <80\|160\|240> [force]` | Changes the CPU clock live. | **Can permanently hang certain hardware revisions**, requiring a physical power cycle to recover (no watchdog fires) — the firmware refuses this on known-affected silicon unless `force` is given. Do not pass `force` unless you specifically intend to test this. |
| `diag crash` | Deliberately hangs the main loop forever. | The device becomes fully unresponsive on every transport for ~10 seconds until the task watchdog panics and reboots it. Used only to test the OTA rollback/retry path. |
| `diag ble on\|nosleep` | Manually starts the BLE stack (only meaningful on a build with `BLE_AUTOSTART=0`, where BLE does not start on its own). | Low — but irrelevant on a normally-configured build, where BLE is already active by the time you can issue any command. |

---

## 8. Icons

Inline tokens inside any message text: `{name}` for a static icon, `{name*}`
for its animated version (if it has one). Example: `text {bell} Laundry done`.

The live, authoritative list is always available via the `icons` command —
**query it rather than hardcoding a list**, since icons are added over time.
Verified reply as of this build (all 18 currently have an animated form):

```
icons: wifi* bell* heart* hourglass* warn* check* mail* home* phone* alarm*
sun* cloud* rain* snow* moon* smile* note* star*  |  {name} still, {name*} animated
```

---

## 9. Worked example (HTTP)

```
GET /api/cmd?c=status
→ OK screen=on wake=0 sleep=off time=1794802402 up=201s

GET /api/cmd?c=screen%20off%20for%2090s
→ OK screen off until 2026-11-15 21:41     # and it comes back on its own

GET /api/cmd?c=info
→ mode=clock align=center ... build=2026-11-15 21:06:31 g7e36355

GET /api/cmd?c=alert%2010s%20flash%20300%20Delivery%20arriving
→ OK alert 10s flash 300ms

GET /api/status
→ {"mode":"clock", ..., "alert":"8s", "flash":300, ...}

# 10 seconds later, no further action needed:
GET /api/status
→ {"mode":"clock", ..., "alert":"off", "flash":0, ...}
```

---

## 10. Conformance with `docs/REMOTE-CONTROL.md`

This device implements the shared spec in full. `tools/spec_check.py` checks any
device against it using only what the spec defines:

```
python tools/spec_check.py 192.168.1.187 --check-refusals
```

Where this device goes beyond or around the spec, deliberately:

- **Extra commands** (`text`, `mode`, `alert`, `flash`, `knob`, `bright`, `clock`,
  `timer`, `sw`, `ble`, ...) are outside the screen on/off language. A spec-only
  client never sends them.
- **`timer` and `alert` use the older duration syntax** (§2.1); only
  `screen off for` uses the spec's.
- **`sleep` accepts an optional dim level**, and adds ` dim=N` to its reply only
  when it was given one.
- **The old `status` dump is now `info`.**
- **BLE** is a fourth transport. It is unauthenticated, so it is treated like HTTP
  and TCP: serial-only commands are refused there too.
- **Extra JSON fields** (`mode`, `bright`, `sleepinfo`, ...). The spec lets a
  device add fields and tells clients to ignore ones they do not know.
- **A rule not checked from a script: reboot.** The spec says a manual off and any
  timer are not stored, so a reboot lights the screen. Nothing the checker can
  send reboots this device over the network, so that rule is verified by reading
  the code (the `screen` value is no longer written to flash) and by a power
  cycle.
