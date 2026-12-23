#pragma once
#include <Arduino.h>
#include <MD_MAX72xx.h>

// ---------------------------------------------------------------------------
// Panel hardware
//
// WIRING (VSPI, via level shifter): DIN=GPIO23 (MOSI), CLK=GPIO18 (SCK),
// CS=GPIO5, VCC=5V. MISO unused - the MAX7219 never talks back. One CS line
// drives the whole daisy chain; adding a module is DIN into the previous
// module's DOUT, plus VCC/GND/CLK/CS in parallel with the rest.
//
// ORIENTATION: this panel's DIN enters its LEFTMOST module. display_mgr.cpp
// drives MD_MAX72XX directly (not MD_Parola) and writes physical column p
// straight to buffer column p - no mirror needed on this path. See
// max7219-panel-config project notes for how that was worked out.
// ---------------------------------------------------------------------------
#define HARDWARE_TYPE   MD_MAX72XX::DR0CR0RR0_HW
// Per-board settings. The defaults are the panel on the wall; another board
// overrides them with build_flags in its platformio.ini env (see [env:board2]).
//   MAX_DEVICES      number of 8x8 modules in the chain
//   DEFAULT_HW_INDEX index into HW_TYPES[] in display_mgr.cpp: how the module
//                    PCBs wire digits/segments (0 = DR0CR0RR0, 5 = DR1CR0RR1)
#ifndef MAX_DEVICES
#define MAX_DEVICES     5    // 5th 8x8 module added 2026-09-30
#endif
#ifndef DEFAULT_HW_INDEX
#define DEFAULT_HW_INDEX 0   // DR0CR0RR0_HW - verified for the wall panel
#endif
#define CS_PIN          5
#define PANEL_COLUMNS   (8 * MAX_DEVICES)

// ---------------------------------------------------------------------------
// Rotary encoder with push switch (KY-040 style). What it does is in knobui.h.
//
// WIRING: CLK=GPIO32, DT=GPIO33, SW=GPIO25, "+" to 3V3 (NOT 5V - on a module
// board that pin feeds pull-ups on all three signals, and the ESP32 inputs are
// not 5V tolerant), GND to GND.
//
// These three are plain digital pins: not strapping pins (0/2/5/12/15), not the
// flash (6-11), not input-only (34-39, which have no internal pull-up), and not
// the panel's SPI (23/18/5). Internal pull-ups are enabled, so a bare encoder
// with no resistors works too; a module with its own 10k pull-ups just
// overrides them. With nothing connected the pins idle high and no events fire.
//
// Direction and detent size vary between encoders and are tuned at runtime with
// `knob reverse on|off` and `knob steps 1|2|4` rather than by editing this file.
// ---------------------------------------------------------------------------
#ifndef ENABLE_ENCODER
#define ENABLE_ENCODER  1
#endif
#define ENC_PIN_CLK     32
#define ENC_PIN_DT      33
#define ENC_PIN_SW      25

// ---------------------------------------------------------------------------
// The six front-panel switches on board 2 as the way to drive the panel (see
// switches.h). A build picks its input with these two flags, independently:
//   wall panel (default)  ENABLE_ENCODER 1  ENABLE_SWITCHES 0
//   board 2 (platformio.ini [env:board2])  -DENABLE_ENCODER=0 -DENABLE_SWITCHES=1
// Both on works too (the pins do not overlap). With the switches off, the wall
// panel never touches IO16/17/19/27/34/35, which are not wired there.
// SW1..SW6 = sun, tree, bicycle wheel, mountains, sailboat, waves (measured; see
// AGENTS.md). Idle high, pressed low, 10k pull-ups on the board.
// ---------------------------------------------------------------------------
#ifndef ENABLE_SWITCHES
#define ENABLE_SWITCHES 0
#endif
#define SW_PIN_LIST     16, 17, 19, 27, 34, 35

// ---------------------------------------------------------------------------
// Board 2 switch diagnostics (src/buttons.cpp): `diag buttons` identifies which
// GPIO each of the six symbol switches is on, and `diag buttons bounce` measures
// contact bounce. They were used once, to produce the table in AGENTS.md, and are
// compiled OUT by default: set to 1 (or pass -DENABLE_BUTTON_DIAG=1 in a build
// env) to put them back. Off, `diag buttons` just says so and no code or
// interrupts are built in.
// ---------------------------------------------------------------------------
#ifndef ENABLE_BUTTON_DIAG
#define ENABLE_BUTTON_DIAG 0
#endif

// ---------------------------------------------------------------------------
// Networking
// ---------------------------------------------------------------------------
#define TCP_PORT                23

#define AP_PASSWORD             "ledpanel123"   // >= 8 chars, WPA2 minimum
#define WIFI_CONNECT_TIMEOUT_MS 30000UL         // spec: 30s to associate
#define WIFI_DROP_GRACE_MS      30000UL         // let auto-reconnect try first
#define PORTAL_RESCAN_MS        20000UL         // portal keeps hunting saved SSID
#define PORTAL_LIST_REFRESH_MS  300000UL        // no saved SSID: refresh the list rarely

#define NVS_NAMESPACE           "ledpanel"

// ---------------------------------------------------------------------------
// BLE control surface (Nordic UART Service).
//
// BLE works on both of this project's boards. It used to hang the original
// ESP32-D0WDQ6 (silicon rev 0) within seconds; the cause was Bluetooth modem
// sleep, which blesrv.cpp now turns off on that revision. Set ENABLE_BLE to 0 to
// build it out entirely.
// ---------------------------------------------------------------------------
#ifndef ENABLE_BLE
#define ENABLE_BLE 1
#endif

// Start BLE from setup(). Set to 0 to bring it up on demand with
// "diag ble on" instead - useful when bisecting a stack that might wedge
// during boot, since a hang in setup() takes OTA down with it.
#ifndef BLE_AUTOSTART
#define BLE_AUTOSTART 1
#endif

#define BLE_DEVICE_NAME         "LEDPanel"
#define BLE_SERVICE_UUID        "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define BLE_CHAR_RX_UUID        "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"
#define BLE_CHAR_TX_UUID        "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"

// Over-the-air updates. Used for BOTH the ArduinoOTA push (pio run -t ota) and
// HTTP basic auth on the web /update form - keep them in step, and change this
// from the default before putting the panel on a network you do not control.
#define OTA_HOSTNAME            "ledpanel"   // prefix of the hostname: ledpanel-<mac>, see Net::hostname()
#define OTA_PASSWORD            "ledpanel-ota"

// How long a freshly-flashed image must run before it is trusted. Until then a
// marker sits in NVS; if the next boot still finds it, the image never got this
// far and we roll back to the previous slot.
#define OTA_TRUST_MS            30000UL

// Boot attempts a freshly OTA'd image gets before it is rolled back. Not 1:
// the rev-0 board hangs on roughly 24% of boots (4 of 17 measured) and comes
// back on the retry, so a single watchdog reset is not evidence of a bad
// image. Three attempts still bounds a genuinely broken image.
#define OTA_BOOT_TRIES 3


// Default POSIX timezone, used only until `tz <spec>` has saved one: British
// Columbia, UTC-7 all year (BC no longer changes its clocks). Note the POSIX sign
// is backwards - "PDT7" means seven hours BEHIND UTC. A rule that still fell back
// in November left the clock an hour slow in 2026.
#define DEFAULT_TZ              "PDT7"
// strftime format used by `clock custom` until another is given.
#define DEFAULT_CLOCK_FORMAT    "%H:%M:%S"
