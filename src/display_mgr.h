#pragma once
#include <Arduino.h>
#include <time.h>

enum DispMode : uint8_t { MODE_TEXT, MODE_STOPWATCH, MODE_CLOCK, MODE_TIMER };

// AUTO = scroll only when the message is wider than the panel.
// ON/OFF force it, and apply to MODE_TEXT only - stopwatch and clock always
// use AUTO, because their content changes constantly.
enum ScrollPref : uint8_t { SCROLL_AUTO, SCROLL_ON, SCROLL_OFF };

enum Justify : uint8_t { JUST_LEFT, JUST_CENTER, JUST_RIGHT };

// Text font.
//   normal = the library 5x7 font: full ASCII, lowercase, descenders
//   narrow = hand-drawn 3x8: caps full height, lowercase on a 5-row x-height,
//            plus digits. ~34% narrower than normal.
// A message containing anything outside the narrow set falls back to normal.
//
// There was a third option, "big" (5x8 digits), but it only differed from
// normal for all-digit messages and was indistinguishable otherwise, so it was
// removed. Tall digits still appear automatically in clock and stopwatch modes.
enum TextFont : uint8_t { FONT_NORMAL, FONT_NARROW };

// Digit font for the clock, independent of the layout.
//   stock = the library 5x7 font with its double-dot colon (rows 0-6)
//   big   = the 8-row digits, ~14% taller
// These are mutually exclusive with the hmbar seconds bar, which needs row 7:
// choosing "big" on hmbar gives taller digits and no bar.
enum ClockFont : uint8_t { CFONT_STOCK, CFONT_BIG };

// Clock layouts. They date from a 32-column panel, which could not hold six tall
// digits, so most trade something away; the 40-column panel can (CLK_HMS_BIG).
//
// CLK_HMS_BIG is appended after CLK_CUSTOM rather than inserted next to
// CLK_HMS, so a style value already saved in NVS keeps its meaning across
// this update - the loader in begin() bounds-checks against the last value.
enum ClockStyle : uint8_t {
  CLK_HM_BAR,     // HH:MM full font + bottom row fills over the minute
  CLK_HM_BLINK,   // HH:MM full font, colon blinks each second
  CLK_MS,         // MM:SS full font - seconds as digits, hours dropped
  CLK_HMS,        // HH:MM:SS in narrow 3x7 digits with real spacing
  CLK_CUSTOM,     // user strftime string, full font, scrolls if too wide
  CLK_HMS_BIG     // HH:MM:SS in the tall 8-row digits - needs >=39 columns,
                  // so a 4-module panel falls back to the narrow HMS layout
};

namespace Display {

void begin();
void tick();

void     setMode(DispMode m);
DispMode mode();
const char *modeName();

void   setMessage(const String &s);
String message();
bool   messageWasSet();

// Status text shown only while the user has not set their own message, so
// network state never clobbers what someone deliberately put on the panel.
void setStatusMessage(const String &s);

void       setScroll(ScrollPref p);
ScrollPref scroll();
const char *scrollName();
bool       scrollingNow();

void        setTextFont(TextFont f);
TextFont    textFont();
const char *textFontName();

void        setJustify(Justify j);
Justify     justify();
const char *justifyName();

void     setSpeed(uint16_t ms);
uint16_t speed();

void    setIntensity(uint8_t v);
uint8_t intensity();          // what the panel is at now (the dim override, if any)
uint8_t userIntensity();      // the level the user chose - the one that is saved

// The sleep window's dimming: changes the panel without touching the saved level.
// -1 clears it. Any setIntensity() clears it too, so a manual change stands.
void setDimOverride(int level);
int  dimOverride();           // -1 when none

// For an OTA, which borrows the display: while held, nothing is written to flash,
// so the borrowed state ("OTA 45%") can never become the saved one.
void holdSaves(bool hold);
void restoreMessage(const String &s, bool wasSet);   // put a message back exactly

// Level 0 is dimmed below the MAX7219's hardware minimum by switching the chip
// off and on quickly: lit for `pct` percent (5-100, where 100 disables it) of
// each cycle at `hz` (200-4000). Levels 1-15 are unaffected. Persisted. Returns
// false for values out of range, or ones that would make a phase too short to
// time reliably.
bool     setFloor(uint8_t pct, uint16_t hz);
uint8_t  floorPct();
uint16_t floorHz();
bool     dimActive();        // the switching is running right now
uint32_t dimToggles();       // diagnostics: switch events since boot
String   dimStats(bool reset);   // edge-lateness histogram, one line
float    dimLitPercent();    // MEASURED lit fraction since it started (-1 if not running)

void   setClockFormat(const String &f);   // also switches to CLK_CUSTOM
String clockFormat();

void        setClockFont(ClockFont f);    // persisted to NVS
ClockFont   clockFont();
const char *clockFontName();

void        setClockStyle(ClockStyle s);  // persisted to NVS
ClockStyle  clockStyle();
const char *clockStyleName();

// Countdown timer. Duration is set once; start/stop/reset behave like the
// stopwatch, and the display shows DONE (blinking briefly) when it reaches zero.
void     timerSet(uint32_t ms);
void     timerStart();
void     timerStop();
void     timerToggle();
void     timerReset();          // back to the full duration, stopped
bool     timerRunning();
bool     timerFinished();
uint32_t timerRemainingMs();
uint32_t timerDurationMs();

void     swStart();
void     swStop();
void     swToggle();
void     swReset();
bool     swRunning();
uint32_t swElapsedMs();

// Permanent flashing text: behaves exactly like setMode(MODE_TEXT) +
// setMessage(), with a render-time blank/show toggle layered on top.
// Persisted to NVS, same as the other text settings. 0 = off.
void     setFlash(uint16_t ms);
void     clearFlash();
bool     flashing();
uint16_t flashSpeed();

// Alert: show `msg` for `durationMs`, optionally flashing at `flashMs` (0 =
// steady), then revert automatically to whatever was on screen before -
// independent of g_mode and never persisted. Any command that changes what
// is displayed (setMode, setMessage, setFlash) cancels an active alert rather
// than letting it clobber that change when it times out.
void     showAlert(const String &msg, uint32_t durationMs, uint16_t flashMs = 0);
void     cancelAlert();
bool     alertActive();
uint32_t alertRemainingMs();

// Screen power. Uses the MAX7219's SHUTDOWN register rather than intensity 0,
// which still glows faintly. NOT persisted, deliberately: a reboot always lights
// the screen, so a display on a wall can never be stranded dark by a power cut
// (docs/REMOTE-CONTROL.md, rule 4). The sleep window, which is stored, re-applies.
void setScreen(bool on);
bool screen();

// Turn the screen off now and back on at `wake` (Unix time). The deadline lives
// on the device and is checked here, so the screen returns even if nothing is
// connected. One-shot and not persisted. Any other setScreen() cancels it.
void   screenOffUntil(time_t wake);
time_t wakeEpoch();           // 0 when no timer is pending

// 180-degree rotation, for mounting the panel upside down. Distinct from
// setMirror(), which compensates for this panel's chain wiring and is not a
// user-facing setting. Persisted to NVS.
void setFlip(bool on);
bool flip();

// Runtime panel tuning, so orientation can be corrected without a reflash.
void    setMirror(bool on);
bool    mirror();
void    setHwType(uint8_t idx);   // 0-7, indexes the DRxCRxRRx module types
uint8_t hwType();

uint16_t messageColumns();        // rendered width of the current content

}  // namespace Display
