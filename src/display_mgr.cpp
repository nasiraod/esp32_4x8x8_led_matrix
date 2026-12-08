#include "display_mgr.h"
#include "config.h"
#include <MD_MAX72xx.h>
#include "icons.h"
#include <SPI.h>
#include <time.h>
#include <Preferences.h>
#include <esp_timer.h>
#include <driver/gptimer.h>

namespace Display {

// ---------------------------------------------------------------------------
// Why this drives MD_MAX72XX directly instead of MD_Parola
//
// This panel's DIN enters its LEFTMOST module while MD_MAX72XX assumes column 0
// is on the right, so DR0CR0RR0_HW renders a clean full-width mirror of the
// intended image. CR/RR only flip pixels WITHIN an 8x8 module (HW_ROW/HW_COL
// are mod-8), so no module type can undo a module-order reversal.
//
// MD_Parola's PA_FLIP_LR can supply that mirror for static text, but its own
// header says it does not work with the SCROLL_* effects - and it doesn't: a
// message that fits in 32 columns scrolls fine, while anything longer streams
// character-by-character through a path the flip does not cover, and comes out
// as noise.
//
// So we own the rendering: build the message into a column array and blit a
// 32-column window ourselves. "Left" then means physical column 0 by
// construction, and message length is irrelevant - scrolling is just an offset.
//
// Note the mirror defaults to OFF: writing MD_MAX72XX's column buffer directly
// lands column p where we want it with no inversion. The mirroring that
// PA_FLIP_LR was compensating for lived in Parola's text layer, not in this
// column mapping - measured on the panel, not assumed. `mirror on|off` retunes
// it at runtime if a differently-wired panel ever needs the other convention.
// ---------------------------------------------------------------------------

static const MD_MAX72XX::moduleType_t HW_TYPES[8] = {
  MD_MAX72XX::DR0CR0RR0_HW, MD_MAX72XX::DR0CR0RR1_HW,
  MD_MAX72XX::DR0CR1RR0_HW, MD_MAX72XX::DR0CR1RR1_HW,
  MD_MAX72XX::DR1CR0RR0_HW, MD_MAX72XX::DR1CR0RR1_HW,
  MD_MAX72XX::DR1CR1RR0_HW, MD_MAX72XX::DR1CR1RR1_HW
};
#define DEFAULT_HW_INDEX 0      // DR0CR0RR0_HW - verified for this panel

static MD_MAX72XX mx = MD_MAX72XX(HW_TYPES[DEFAULT_HW_INDEX], CS_PIN, MAX_DEVICES);

#define MAX_MSG_COLS 1024
static uint8_t  g_cols[MAX_MSG_COLS];
static uint16_t g_colCount = 0;

static String     g_message    = "READY";
static String     g_status     = "";
static bool       g_messageSet = false;
static DispMode   g_mode       = MODE_TEXT;
static ScrollPref g_scroll     = SCROLL_AUTO;
static Justify    g_just       = JUST_LEFT;
static uint16_t   g_speed      = 40;
static uint8_t    g_intensity  = 5;       // the level the USER chose; this is what is saved
static int8_t     g_dimOverride = -1;     // >=0: the sleep window is dimming to this. Never saved.
static bool       g_holdSaves  = false;   // true while an OTA borrows the display
static String     g_clockFmt   = DEFAULT_CLOCK_FORMAT;
static ClockStyle g_clockStyle = CLK_HM_BAR;
static TextFont   g_textFont   = FONT_NORMAL;
static ClockFont  g_clockFont  = CFONT_BIG;
static uint32_t   g_nextBar    = 0;
static Preferences g_prefs;
static bool       g_mirror     = false;   // measured: no inversion needed here
static bool       g_flip       = false;   // user 180-degree rotation
static bool       g_screen     = true;    // false = MAX7219 in shutdown. Never saved.
static time_t     g_wakeEpoch  = 0;       // 0 = no "screen off for/until" pending
static uint32_t   g_wakeCheckAt = 0;
static uint8_t    g_hwIndex    = DEFAULT_HW_INDEX;

static String   g_built      = "\x01";   // message the column array was built from
static bool     g_scrolling  = false;
static int32_t  g_offset     = 0;
static bool     g_dirty      = true;
static uint32_t g_nextStep   = 0;
static uint32_t g_nextEval   = 0;

// Countdown timer state.
static uint32_t g_tmDuration = 5 * 60 * 1000UL;   // default 5 minutes
static uint32_t g_tmRemain   = 5 * 60 * 1000UL;   // banked remaining when stopped
static uint32_t g_tmStart    = 0;                 // millis() at the last start
static bool     g_tmRunning  = false;
static uint32_t g_tmDoneAt   = 0;                 // when it hit zero, for blinking

// Flashing: a periodic blank/show toggle applied at render time in blit(), not
// to g_cols - so it works on whatever is already built (an alert's text, or a
// normal message) without a second code path. g_permFlash is the persisted
// "flash <speed> <msg>" setting; g_flashSpeed is what is actually in effect
// right now, which an alert below can override and later hand back.
static uint16_t g_permFlash    = 0;      // 0 = off, else ms between toggles
static uint16_t g_flashSpeed   = 0;
static bool     g_flashVisible = true;
static uint32_t g_flashNext    = 0;

// Alert: a transient message that overrides whatever is on screen for a fixed
// time, then reverts on its own. Deliberately independent of g_mode/g_message
// and never written to NVS - a clock keeps time and a stopwatch keeps counting
// underneath it (both are computed from millis()/wall-clock deltas, not from
// being the thing currently drawn), and if power is lost mid-alert nothing
// persisted was ever the alert text, so a reboot cannot get stuck on one.
static bool     g_alertActive = false;
static String   g_alertText;
static uint32_t g_alertUntil  = 0;

// Shared by the timeout in tick() and an explicit cancel - either way the
// permanent flash setting (if any) resumes, and nothing is left to restore
// for g_mode/g_message, since an alert never touched them. Defined this early
// (ahead of its own section further down) so tick() can call it directly.
static void endAlert() {
  g_alertActive  = false;
  g_flashSpeed   = g_permFlash;
  g_flashVisible = true;
  g_dirty = true;
}

// Settings are written to NVS on a short delay rather than on every change.
// OTA progress calls setMessage() about a hundred times per update, and the
// stopwatch/clock change content constantly - coalescing avoids that many flash
// writes while still surviving a power cut a couple of seconds later.
static bool     g_saveDirty  = false;
static uint32_t g_saveAt     = 0;
#define SAVE_DELAY_MS 2000UL

static void markSave() { g_saveDirty = true; g_saveAt = millis() + SAVE_DELAY_MS; }

// What the chip is actually set to.
static uint8_t effectiveIntensity() {
  return g_dimOverride >= 0 ? (uint8_t)g_dimOverride : g_intensity;
}

// ---------------------------------------------------------------------------
// Dimming below the hardware minimum.
//
// The MAX7219's intensity register bottoms out at 0, which is still 1/32 duty
// (about 3% of full). Nothing in the chip goes dimmer, so level 0 is dimmed in
// software: the chip is repeatedly put into and taken out of SHUTDOWN, and is
// lit for only g_floorPct percent of each g_floorHz cycle. Levels 1-15 are plain
// hardware intensity, exactly as before - this only changes what 0 means.
//
// The switching has to run on a timer, not in loop(): loop() stalls for
// milliseconds whenever a setting is written to flash or WiFi is busy, and a
// stall long enough would show as flicker. That puts a second task on the SPI
// bus, so EVERY mx call below takes g_hwMux - two writers interleaving on the
// bus would garble the display.
//
// The timer callback only ever TRIES the lock. If the display is mid-update it
// retries 100us later rather than waiting, so it can never hold up (or deadlock
// against) the main loop.
// ---------------------------------------------------------------------------
static SemaphoreHandle_t g_hwMux = nullptr;

struct HwLock {
  HwLock()  { if (g_hwMux) xSemaphoreTake(g_hwMux, portMAX_DELAY); }
  ~HwLock() { if (g_hwMux) xSemaphoreGive(g_hwMux); }
};

static uint8_t            g_floorPct   = 20;      // % of each cycle lit at level 0 (100 = off)
static uint16_t           g_floorHz    = 1000;
static volatile bool      g_pwmWanted  = false;   // level 0, screen on, floor enabled
static bool               g_pwmShown   = true;    // what the chip was last told; under g_hwMux
static volatile uint32_t  g_pwmToggles = 0;

// Where the edges come from. A hardware timer interrupt (so edge TIMING does not
// depend on any task being scheduled) wakes a high-priority task pinned to the
// loop's core, which does the SPI write.
//
// The first version used esp_timer, whose callbacks run in a task on core 0 -
// the core WiFi and BLE run on. Measured on the panel, a 15 s idle window had 362
// edges at least 0.8 ms late (worst 3.2 ms) and a loaded one 1531 (worst 6.3 ms).
// A late "off" edge leaves the panel lit for several times its 0.2 ms; a late "on"
// leaves a dark gap. That is the irregular flicker.
static gptimer_handle_t   g_gpt         = nullptr;
static TaskHandle_t       g_pwmTask     = nullptr;
static bool               g_gptRunning  = false;
static volatile uint32_t  s_onUs        = 200;     // read by the ISR
static volatile uint32_t  s_offUs       = 800;
static volatile bool      s_isrOn       = true;    // state the ISR last asked for
static volatile uint64_t  s_edgeDue     = 0;       // gptimer count at which the latest edge was due

// Measured, not assumed: how long the chip has really been lit since the
// switching started. Written under g_hwMux, read under it.
static int64_t            g_pwmStartedAt = 0;
static int64_t            g_pwmLitSince  = 0;     // when the current lit phase began
static uint64_t           g_pwmLitUs     = 0;     // completed lit phases, summed

// How late each edge actually was, against when it was due. The average lit
// fraction can look perfect while individual edges wander - and wandering is
// what the eye sees as flicker. Buckets: <50, <100, <200, <400, <800, >=800 us.
#define LATE_BUCKETS 6
static uint32_t           g_late[LATE_BUCKETS];
static uint32_t           g_lateMax = 0;

static inline void recordLate(int64_t us) {
  if (us < 0) us = 0;
  const uint32_t u = (uint32_t)us;
  const int b = u < 50 ? 0 : u < 100 ? 1 : u < 200 ? 2 : u < 400 ? 3 : u < 800 ? 4 : 5;
  g_late[b]++;
  if (u > g_lateMax) g_lateMax = u;
}

// Shortest on or off interval worth attempting.
//
// The MAX7219 halts its scan oscillator in shutdown and its datasheet gives
// "typically less than 250 us" to come back out of it, so a lit phase shorter
// than that may not light the display fully, or evenly. 60 us is the floor for
// the SPI write and interrupt latency; the real constraint is that one.
#define PWM_MIN_PHASE_US 60UL

static uint32_t pwmPeriodUs() { return 1000000UL / g_floorHz; }
static uint32_t pwmOnUs()     { return pwmPeriodUs() * g_floorPct / 100; }
static uint32_t pwmOffUs()    { return pwmPeriodUs() - pwmOnUs(); }

// Timer interrupt: one-shot alarms, each re-armed from the one before it so the
// period does not accumulate any latency. Does no SPI and takes no lock - it only
// says what the next state should be and wakes the task.
static bool IRAM_ATTR pwmAlarmIsr(gptimer_handle_t t, const gptimer_alarm_event_data_t *ev, void *) {
  const bool nowOn = !s_isrOn;
  s_isrOn   = nowOn;
  s_edgeDue = ev->alarm_value;

  const uint32_t phase = nowOn ? s_onUs : s_offUs;
  uint64_t next = ev->alarm_value + phase;
  if (next <= ev->count_value + 2)               // fell behind: resync, do not burst to catch up
    next = ev->count_value + phase;

  gptimer_alarm_config_t cfg = {};
  cfg.alarm_count = next;
  gptimer_set_alarm_action(t, &cfg);

  BaseType_t woken = pdFALSE;
  xTaskNotifyFromISR(g_pwmTask, nowOn ? 1u : 2u, eSetValueWithOverwrite, &woken);
  return woken == pdTRUE;
}

static void pwmRefresh();                        // defined below; the task calls it on startup

// The switching does not start until the board has been up this long.
//
// It is a persisted setting running interrupt-and-task code, so a bug in it
// that crashed the board would crash it again on every boot - before WiFi is
// even up, leaving only a cable. Held off, a crashing build still comes up,
// joins the network, and answers `bright floor 100` before it can re-trigger.
#define PWM_ARM_AFTER_MS 15000UL
static volatile bool g_pwmArmed = false;

// Does the SPI write for each edge. The notification carries the LATEST wanted
// state, so if edges pile up (the bus was busy) it jumps straight to where it
// should be instead of replaying them.
static void pwmTaskFn(void *) {
  // Created here, not in begin(), so the interrupt is allocated on THIS task's
  // core - the one that is not running WiFi.
  gptimer_config_t gc = {};
  gc.clk_src       = GPTIMER_CLK_SRC_DEFAULT;
  gc.direction     = GPTIMER_COUNT_UP;
  gc.resolution_hz = 1000000;                    // 1 tick = 1 us
  gptimer_new_timer(&gc, &g_gpt);
  gptimer_event_callbacks_t cbs = {};
  cbs.on_alarm = pwmAlarmIsr;
  gptimer_register_event_callbacks(g_gpt, &cbs, nullptr);
  gptimer_enable(g_gpt);
  pwmRefresh();                                  // the level may already be 0

  for (;;) {
    uint32_t v = 0;
    xTaskNotifyWait(0, 0xFFFFFFFFUL, &v, portMAX_DELAY);
    if (v != 1 && v != 2) continue;

    HwLock lock;                                  // priority inheritance keeps this short
    if (!g_pwmWanted || !g_screen) continue;      // stopped while we waited

    uint64_t tick = 0;
    gptimer_get_raw_count(g_gpt, &tick);
    recordLate((int64_t)(tick - s_edgeDue));

    const bool on = (v == 1);
    if (on == g_pwmShown) continue;               // already there (edges coalesced)
    const int64_t edgeAt = esp_timer_get_time();
    g_pwmShown = on;
    mx.control(MD_MAX72XX::SHUTDOWN, on ? MD_MAX72XX::OFF : MD_MAX72XX::ON);
    if (on) g_pwmLitSince = edgeAt;
    else    g_pwmLitUs   += (uint64_t)(edgeAt - g_pwmLitSince);
    g_pwmToggles = g_pwmToggles + 1;
  }
}

// Start or stop the switching to match the current level/screen/floor. Safe to
// call at any time and from any task; calling it when nothing changed is a no-op.
static void pwmRefresh() {
  if (!g_gpt) return;                             // the task has not finished starting
  const bool want = g_pwmArmed && effectiveIntensity() == 0 && g_screen && g_floorPct < 100;
  if (want) {
    s_onUs  = pwmOnUs();
    s_offUs = pwmOffUs();
    if (!g_gptRunning) {
      {
        HwLock lock;
        const int64_t t = esp_timer_get_time();
        g_pwmStartedAt = g_pwmLitSince = t;       // the chip is lit as it starts
        g_pwmLitUs     = 0;
        g_pwmShown     = true;
      }
      s_isrOn = true;
      g_pwmWanted = true;
      gptimer_set_raw_count(g_gpt, 0);
      gptimer_alarm_config_t ac = {};
      ac.alarm_count = s_onUs;                    // end of the first lit phase
      gptimer_set_alarm_action(g_gpt, &ac);
      gptimer_start(g_gpt);
      g_gptRunning = true;
    }
  } else if (g_gptRunning || g_pwmWanted) {
    g_pwmWanted = false;
    if (g_gptRunning) { gptimer_stop(g_gpt); g_gptRunning = false; }
    // Leave the panel in the state the rest of the code believes it is in,
    // not whichever half of a cycle it was caught in.
    HwLock lock;
    mx.control(MD_MAX72XX::SHUTDOWN, g_screen ? MD_MAX72XX::OFF : MD_MAX72XX::ON);
    g_pwmShown = true;
  }
}

// True while the rendered content contains a multi-frame icon, so tick() knows
// to keep redrawing it.
static bool     g_hasAnim   = false;
static uint32_t g_nextFrame = 0;

// If text[i] starts a "{name}" or "{name*}" token naming a known icon, return
// the columns to draw and set tokLen to the token length. Otherwise nullptr.
//
// The bare name is STILL - a single representative frame. A trailing '*' opts
// into the animation, matching how the `icons` command marks animated ones.
static const uint8_t *iconAt(const String &t, size_t i, size_t &tokLen, bool &animated) {
  if (t[i] != '{') return nullptr;
  const int close = t.indexOf('}', i + 1);
  if (close < 0 || close - (int)i > 16) return nullptr;

  String name = t.substring(i + 1, close);
  bool wantAnim = false;
  if (name.endsWith("*")) { wantAnim = true; name.remove(name.length() - 1); }

  for (size_t k = 0; k < ICON_COUNT; k++) {
    if (name != ICON_TABLE[k].name) continue;
    const IconDef &d = ICON_TABLE[k];
    const bool moving = wantAnim && d.frames > 1;
    const uint8_t frame = moving
        ? (uint8_t)((millis() / ICON_FRAME_MS) % d.frames)
        : d.still;
    tokLen   = (size_t)(close - (int)i + 1);
    animated = moving;
    return d.data[frame];
  }
  return nullptr;
}

// ---------------------------------------------------------------------------

static uint32_t timerRemainRaw() {
  if (!g_tmRunning) return g_tmRemain;
  const uint32_t gone = millis() - g_tmStart;
  return (gone >= g_tmRemain) ? 0 : (g_tmRemain - gone);
}

// M:SS above a minute, SS.h below it - tenths only matter near the end.
// At zero it blinks DONE for half a minute, then holds it steady.
static String formatTimer() {
  const uint32_t ms = timerRemainRaw();
  if (ms == 0) {
    if (g_tmDoneAt && (millis() - g_tmDoneAt) < 30000UL &&
        ((millis() / 500) & 1))
      return String("");                       // blink off
    return String("DONE");
  }
  char out[16];
  const uint32_t sec = ms / 1000;
  if (sec >= 60) snprintf(out, sizeof(out), "%lu:%02lu",
                          (unsigned long)(sec / 60), (unsigned long)(sec % 60));
  else           snprintf(out, sizeof(out), "%lu.%lu",
                          (unsigned long)sec, (unsigned long)((ms % 1000) / 100));
  return String(out);
}

static String formatStopwatch() {
  const uint32_t ms  = swElapsedMs();
  const uint32_t sec = ms / 1000;
  const unsigned long cs = (ms % 1000) / 10;
  char out[20];
  // Centiseconds stay on screen once minutes appear: "59.99" -> "1:00.00".
  //
  // The switch used to be at 100 s with the hundredths dropped, because the
  // 5-wide digits could not hold "1:00.00" in 32 columns (it needs 33). With the
  // fifth module there is room: M:SS.cc is 33 columns and MM:SS.cc is 39 of 40.
  // Past 99 minutes it no longer fits at that size, and buildBigDigits() falls
  // back to the narrow digits on its own - as it does on a 4-module panel.
  if (sec < 60) snprintf(out, sizeof(out), "%lu.%02lu", (unsigned long)sec, cs);
  else          snprintf(out, sizeof(out), "%lu:%02lu.%02lu", (unsigned long)(sec / 60),
                         (unsigned long)(sec % 60), cs);
  return String(out);
}

static String formatClock() {
  const time_t now = time(nullptr);
  if (now < 100000) return String("--:--");    // NTP has not landed yet
  struct tm tmv;
  localtime_r(&now, &tmv);
  char out[64];

  switch (g_clockStyle) {
    case CLK_HM_BLINK:
      // Colon blanks on odd seconds - the classic way to show a clock ticking
      // without spending columns on second digits.
      strftime(out, sizeof(out), (tmv.tm_sec & 1) ? "%H %M" : "%H:%M", &tmv);
      break;
    case CLK_MS:   strftime(out, sizeof(out), "%M:%S", &tmv);    break;
    case CLK_HMS:
    case CLK_HMS_BIG: strftime(out, sizeof(out), "%H:%M:%S", &tmv); break;
    case CLK_CUSTOM: strftime(out, sizeof(out), g_clockFmt.c_str(), &tmv); break;
    default:       strftime(out, sizeof(out), "%H:%M", &tmv);    break;  // HM_BAR
  }
  return String(out);
}

static String currentText() {
  // An alert overrides everything else, regardless of g_mode - the mode being
  // interrupted is left completely alone and resumes on its own once the
  // alert ends (see the g_alertActive comment by its declaration).
  if (g_alertActive) return g_alertText;
  switch (g_mode) {
    case MODE_TIMER:     return formatTimer();
    case MODE_STOPWATCH: return formatStopwatch();
    case MODE_CLOCK:     return formatClock();
    default:             return (g_messageSet || g_status.isEmpty()) ? g_message : g_status;
  }
}

// ---------------------------------------------------------------------------
// Compact 4x7 digits, so HH:MM:SS fits the panel without scrolling.
//
// The stock font's digits are 5 wide + a 1-column gap, which puts HH:MM:SS at
// 41 columns against a 32-column panel. These are 4 wide with the colon taking
// a single column and absorbing its neighbouring gaps, giving 29 columns.
//
// Bit 0 is the TOP row - same convention as the library font (its '0' is
// 0x3e,0x51,0x49,0x45,0x3e, where 0x3e is rows 1-5) and as setPoint(), which
// does bitSet(dig[column], row).
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// Full-height 8-row digit fonts for clock and stopwatch.
//
// The stock font is only 7 rows because row 7 is reserved for DESCENDERS -
// 'g','j','p','q','y' all set bit 7. Text therefore keeps the stock font.
// Digits have no descenders, so numeric displays can use the whole 8 rows and
// come out ~14% taller.
//
// Bit 0 = top row, bit 7 = bottom, matching the library font and setPoint().
// Stored flat with a stride, so one renderer serves both widths.
// ---------------------------------------------------------------------------

// 5 wide - for the 4-digit layouts (HH:MM, MM:SS) and the stopwatch.
static const uint8_t DIGIT5[10 * 5] = {
  0x7E,0x81,0x81,0x81,0x7E,   // 0
  0x00,0x82,0xFF,0x80,0x00,   // 1
  0xC2,0xA1,0x91,0x89,0x86,   // 2
  0x42,0x81,0x89,0x89,0x76,   // 3
  0x18,0x14,0x12,0xFF,0x10,   // 4
  0x4F,0x89,0x89,0x89,0x71,   // 5
  0x7C,0x8A,0x89,0x89,0x70,   // 6
  0x01,0xC1,0x31,0x0D,0x03,   // 7
  0x76,0x89,0x89,0x89,0x76,   // 8
  0x0E,0x91,0x91,0x91,0x7E,   // 9
};

// 3 wide - the only way six digits plus two colons fit 32 columns.
static const uint8_t DIGIT3[10 * 3] = {
  0xFF,0x81,0xFF,   // 0
  0x82,0xFF,0x80,   // 1
  0xF9,0x89,0x8F,   // 2
  0x89,0x89,0xFF,   // 3
  0x0F,0x08,0xFF,   // 4
  0x8F,0x89,0xF9,   // 5
  0xFF,0x89,0xF9,   // 6
  0x01,0x01,0xFF,   // 7
  0xFF,0x89,0xFF,   // 8
  0x8F,0x89,0xFF,   // 9
};

#define GLYPH_COLON 0x24      // dots on rows 2 and 5, balanced for 8 rows
#define GLYPH_DOT   0x80      // row 7

// 3x8 UPPERCASE alphabet, so "narrow" works on real text and not just digits.
// The library has exactly one complete ASCII font, so letters at any other size
// have to be drawn by hand. Uppercase only - at 3 columns there is no room for
// lowercase to be distinguishable, so narrow messages are upper-cased.
//
// Every glyph is 3 wide + 1 gap, so N characters span 4N-1 columns:
// "HELLO" = 19 columns against 29 in the stock font.
static const uint8_t LETTER3[26 * 3] = {
  0xFF,0x09,0xFF,   // A
  0xFF,0x89,0x76,   // B
  0xFF,0x81,0x81,   // C
  0xFF,0x81,0x7E,   // D
  0xFF,0x89,0x89,   // E
  0xFF,0x09,0x09,   // F
  0xFF,0x81,0xF9,   // G
  0xFF,0x08,0xFF,   // H
  0x81,0xFF,0x81,   // I
  0xC0,0x80,0xFF,   // J
  0xFF,0x08,0xF7,   // K
  0xFF,0x80,0x80,   // L
  0xFF,0x06,0xFF,   // M
  0xFF,0x0C,0xFF,   // N
  0xFF,0x81,0xFF,   // O
  0xFF,0x09,0x0F,   // P
  0xFF,0xC1,0xBF,   // Q
  0xFF,0x09,0xEF,   // R
  0x8F,0x89,0xF9,   // S
  0x01,0xFF,0x01,   // T
  0xFF,0x80,0xFF,   // U
  0x7F,0x80,0x7F,   // V
  0xFF,0x60,0xFF,   // W
  0xF7,0x08,0xF7,   // X
  0x07,0xF8,0x07,   // Y
  0xE1,0x99,0x87,   // Z
};

// Lowercase, 3 wide. Caps keep the full 8 rows; lowercase sits on a 5-row
// x-height (rows 3-7) so the two are clearly distinguishable, with ascenders on
// b d f h k l t reaching up to row 1.
//
// No descenders: row 7 is already the last row, so g j p q y sit on the
// baseline. Normal for a font this small, and it lets caps stay full height.
static const uint8_t LOWER3[26 * 3] = {
  0xE8,0xA8,0xF0,   // a
  0xFE,0x88,0x70,   // b
  0xF8,0x88,0x88,   // c
  0x70,0x88,0xFE,   // d
  0xF8,0xA8,0xB8,   // e
  0x08,0xFE,0x0A,   // f
  0x38,0xA8,0xF8,   // g
  0xFE,0x08,0xF0,   // h
  0x00,0xFA,0x00,   // i
  0x80,0x80,0xFA,   // j
  0xFE,0x30,0xC8,   // k
  0x82,0xFE,0x80,   // l
  0xF8,0x18,0xF8,   // m
  0xF8,0x08,0xF0,   // n
  0xF8,0x88,0xF8,   // o
  0xF8,0x28,0x10,   // p
  0x10,0x28,0xF8,   // q
  0xF8,0x08,0x10,   // r
  0xB8,0xA8,0xE8,   // s
  0x08,0xFE,0x88,   // t
  0xF8,0x80,0xF8,   // u
  0x78,0x80,0x78,   // v
  0xF8,0xC0,0xF8,   // w
  0xD8,0x20,0xD8,   // x
  0x38,0xA0,0xF8,   // y
  0xC8,0xA8,0x98,   // z
};

// Punctuation, 3 wide like everything else. Worth covering broadly: a single
// unsupported character makes the WHOLE message fall back to the stock font,
// which is 7 rows and so leaves the bottom row blank - a jarring change for
// something as ordinary as a "!".
static const char PUNCT_CHARS[] = ":.-!?,'\"()/\\+=*#@;_<>%&";
static const uint8_t PUNCT3[][3] = {
  {0x00,0x24,0x00},   // :
  {0x00,0x80,0x00},   // .
  {0x18,0x18,0x18},   // -
  {0x00,0xBF,0x00},   // !
  {0x03,0x59,0x0F},   // ?
  {0x80,0xC0,0x00},   // ,
  {0x00,0x03,0x00},   // '
  {0x03,0x00,0x03},   // "
  {0x00,0x7E,0x81},   // (
  {0x81,0x7E,0x00},   // )
  {0xE0,0x3C,0x07},   // /
  {0x07,0x3C,0xE0},   // backslash
  {0x10,0x7C,0x10},   // +
  {0x28,0x28,0x28},   // =
  {0x14,0x08,0x14},   // *
  {0x24,0x7E,0x24},   // #
  {0x7E,0x99,0xB9},   // @
  {0x00,0xC4,0x00},   // ;
  {0x80,0x80,0x80},   // _
  {0x18,0x24,0x42},   // <
  {0x42,0x24,0x18},   // >
  {0x23,0xDB,0xC4},   // %
  {0x76,0x89,0x60},   // &
};

// One lookup for every narrow glyph; nullptr means "not in this font".
static const uint8_t *narrowGlyph(char c) {
  if (c >= '0' && c <= '9') return DIGIT3  + (size_t)(c - '0') * 3;
  if (c >= 'A' && c <= 'Z') return LETTER3 + (size_t)(c - 'A') * 3;
  if (c >= 'a' && c <= 'z') return LOWER3  + (size_t)(c - 'a') * 3;
  for (uint8_t i = 0; PUNCT_CHARS[i]; i++)
    if (PUNCT_CHARS[i] == c) return PUNCT3[i];
  return nullptr;
}

static bool narrowRenderable(const String &s) {
  if (s.isEmpty()) return false;
  for (size_t i = 0; i < s.length(); i++) {
    const char c = s[i];
    if (c == ' ' || c == '{' || c == '}' || c == '*' || narrowGlyph(c)) continue;
    return false;                            // fall back to the stock font
  }
  return true;
}

static bool buildNarrowText(const String &s) {
  if (!narrowRenderable(s)) return false;
  if ((uint16_t)(s.length() * 9) > MAX_MSG_COLS) return false;   // icons are 8 wide

  g_colCount = 0;
  g_hasAnim  = false;
  for (size_t i = 0; i < s.length(); i++) {
    size_t tok = 0; bool anim = false;
    const uint8_t *ic = iconAt(s, i, tok, anim);
    if (ic) {                                   // icons stay 8 wide in any font
      for (uint8_t k = 0; k < 8; k++) g_cols[g_colCount++] = ic[k];
      if (anim) g_hasAnim = true;
      i += tok - 1;
      if (i + 1 < s.length()) g_cols[g_colCount++] = 0;
      continue;
    }
    const char c = s[i];
    const uint8_t *g = narrowGlyph(c);

    if (g) { for (uint8_t k = 0; k < 3; k++) g_cols[g_colCount++] = g[k]; }
    else   { g_cols[g_colCount++] = 0; g_cols[g_colCount++] = 0;          }  // space

    if (i + 1 < s.length()) g_cols[g_colCount++] = 0;   // 1-column gap
  }
  g_built = s;
  return true;
}

// Only digits and the separators can use these fonts; anything else falls back
// to the stock font.
static bool digitsRenderable(const String &s) {
  if (s.isEmpty()) return false;
  for (size_t i = 0; i < s.length(); i++) {
    const char c = s[i];
    if (!((c >= '0' && c <= '9') || c == ':' || c == '.' || c == ' ')) return false;
  }
  return true;
}

// Column cost, so the caller can pick the widest font that still fits.
static uint16_t digitsWidth(const String &s, uint8_t w) {
  uint16_t n = 0;
  for (size_t i = 0; i < s.length(); i++) {
    const char c = s[i];
    if (c == ':' || c == '.') { n += 3; continue; }   // blank | glyph | blank
    if (c == ' ')             { n += 2; continue; }
    n += w;
    const char nx = (i + 1 < s.length()) ? s[i + 1] : '\0';
    if (nx && nx != ':' && nx != '.') n += 1;         // separators bring spacing
  }
  return n;
}

static void buildDigits(const String &s, uint8_t w) {
  const uint8_t *tbl = (w == 3) ? DIGIT3 : DIGIT5;
  g_colCount = 0;

  for (size_t i = 0; i < s.length() && g_colCount + w + 2 < MAX_MSG_COLS; i++) {
    const char c = s[i];

    if (c == ':' || c == '.') {
      g_cols[g_colCount++] = 0;
      g_cols[g_colCount++] = (c == ':') ? GLYPH_COLON : GLYPH_DOT;
      g_cols[g_colCount++] = 0;
      continue;
    }
    if (c == ' ') { g_cols[g_colCount++] = 0; g_cols[g_colCount++] = 0; continue; }

    const uint8_t *g = tbl + (size_t)(c - '0') * w;
    for (uint8_t k = 0; k < w; k++) g_cols[g_colCount++] = g[k];

    const char nx = (i + 1 < s.length()) ? s[i + 1] : '\0';
    if (nx && nx != ':' && nx != '.') g_cols[g_colCount++] = 0;
  }
  g_built = s;
}

// Pick the widest digit font that fits; false if none do.
static bool buildBigDigits(const String &s, uint8_t preferred) {
  if (!digitsRenderable(s)) return false;
  if (digitsWidth(s, preferred) <= PANEL_COLUMNS) { buildDigits(s, preferred); return true; }
  if (preferred != 3 && digitsWidth(s, 3) <= PANEL_COLUMNS) { buildDigits(s, 3); return true; }
  return false;
}

// Rasterise the string into g_cols using the library font.
static void build(const String &s) {
  // HH:MM:SS has no stock option - six 5-wide digits need 41 columns - so it is
  // always the narrow set. Every other layout follows the clock font setting;
  // "stock" simply falls through to the library font below.
  if (g_mode == MODE_CLOCK && g_clockStyle != CLK_CUSTOM) {
    if (g_clockStyle == CLK_HMS) {
      if (buildBigDigits(s, 3)) return;
    } else if (g_clockStyle == CLK_HMS_BIG) {
      // Wants the tall 8-row digits specifically - that is the whole point of
      // this style - but buildBigDigits still falls back to the narrow 3-wide
      // set if the panel is too small (39 cols needed; 32 does not have it).
      // On a 4-module panel this ends up identical to plain CLK_HMS.
      if (buildBigDigits(s, 5)) return;
    } else if (g_clockFont == CFONT_BIG) {
      if (buildBigDigits(s, 5)) return;
    }
  }
  if (g_mode == MODE_STOPWATCH || g_mode == MODE_TIMER) {
    if (buildBigDigits(s, 5)) return;
  }
  // Text may opt into the tall digit fonts, but only a numeric message can use
  // them - letters exist solely in the stock font.
  if (g_mode == MODE_TEXT && g_textFont == FONT_NARROW) {
    if (buildNarrowText(s)) return;          // letters included
  }

  g_colCount = 0;
  g_hasAnim  = false;
  uint8_t cbuf[16];

  for (size_t i = 0; i < s.length() && g_colCount + 9 < MAX_MSG_COLS; i++) {
    size_t tok = 0; bool anim = false;
    const uint8_t *ic = iconAt(s, i, tok, anim);
    if (ic) {                                   // "{name}" -> 8-column icon
      for (uint8_t c = 0; c < 8; c++) g_cols[g_colCount++] = ic[c];
      g_cols[g_colCount++] = 0x00;              // gap after the icon
      if (anim) g_hasAnim = true;
      i += tok - 1;
      continue;
    }
    const uint8_t n = mx.getChar((uint8_t)s[i], sizeof(cbuf), cbuf);
    for (uint8_t c = 0; c < n && g_colCount < MAX_MSG_COLS; c++)
      g_cols[g_colCount++] = cbuf[c];
    if (g_colCount < MAX_MSG_COLS) g_cols[g_colCount++] = 0x00;   // 1-col gap
  }
  if (g_colCount) g_colCount--;    // drop the trailing gap

  g_built = s;
}

// Reverse the bits of a column = flip it vertically. Row 0 becomes row 7.
static inline uint8_t bitrev8(uint8_t v) {
  v = ((v >> 1) & 0x55) | ((v & 0x55) << 1);
  v = ((v >> 2) & 0x33) | ((v & 0x33) << 2);
  v = ((v >> 4) & 0x0F) | ((v & 0x0F) << 4);
  return v;
}

// Blit a PANEL_COLUMNS-wide window starting at `offset` into the panel.
static void blit(int32_t offset) {
  if (!g_screen) return;      // drivers are in shutdown; nothing to send

  uint8_t barCols = 0;
  // The bar lives on row 7, which the 8-row digits occupy - so it is drawn
  // only with the stock font.
  if (g_mode == MODE_CLOCK && g_clockStyle == CLK_HM_BAR && g_clockFont == CFONT_STOCK) {
    const time_t now = time(nullptr);
    if (now >= 100000) {
      struct tm tmv;
      localtime_r(&now, &tmv);
      barCols = (uint8_t)(((uint32_t)tmv.tm_sec * PANEL_COLUMNS) / 60);
    }
  }

  // Flashing blanks the whole frame on its off phase. Scoped to MODE_TEXT and
  // an active alert - never the clock/timer/stopwatch - so a stale permanent
  // flash setting left armed from a previous `flash` command cannot start the
  // clock blinking just because mode was switched back to it.
  const bool flashOff = !g_flashVisible && (g_alertActive || g_mode == MODE_TEXT);

  mx.control(MD_MAX72XX::UPDATE, MD_MAX72XX::OFF);   // batch, one flush at end
  for (int16_t p = 0; p < PANEL_COLUMNS; p++) {
    const int32_t src = offset + p;
    uint8_t v = (src >= 0 && src < (int32_t)g_colCount) ? g_cols[src] : 0x00;

    // Seconds bar: row 7 is free (every glyph here uses rows 0-6), so it can
    // be overlaid without disturbing the digits. Applied BEFORE the rotation so
    // it turns with everything else.
    if (barCols && p < barCols) v |= 0x80;
    if (flashOff) v = 0x00;

    // 180 rotation = reverse the column order AND flip each column vertically.
    // g_mirror is the panel's wiring fix and composes with it, so the two
    // horizontal reversals cancel when both are on.
    int16_t phys = g_flip ? (PANEL_COLUMNS - 1 - p) : p;
    if (g_mirror) phys = PANEL_COLUMNS - 1 - phys;

    mx.setColumn(phys, g_flip ? bitrev8(v) : v);
  }
  // Only this part uses the SPI bus: the column writes above go to RAM because
  // updates are disabled, and enabling them is what flushes. The lock is held
  // for just that, so the dimming edges are never kept waiting for long.
  {
    HwLock lock;
    mx.control(MD_MAX72XX::UPDATE, MD_MAX72XX::ON);
    mx.update();
  }
}

static int32_t staticOffset() {
  if (g_colCount >= PANEL_COLUMNS) return 0;          // too wide: pin to the left
  switch (g_just) {
    case JUST_CENTER: return -((PANEL_COLUMNS - (int32_t)g_colCount) / 2);
    case JUST_RIGHT:  return -(PANEL_COLUMNS - (int32_t)g_colCount);
    default:          return 0;                        // JUST_LEFT
  }
}

static bool decideScroll() {
  const bool tooLong = g_colCount > PANEL_COLUMNS;
  if (g_mode != MODE_TEXT) return tooLong;
  switch (g_scroll) {
    case SCROLL_ON:  return true;
    case SCROLL_OFF: return false;
    default:         return tooLong;
  }
}

// ---------------------------------------------------------------------------

static void saveSettings() {
  g_prefs.putUChar("mode",     (uint8_t)g_mode);
  g_prefs.putUChar("font",     (uint8_t)g_textFont);
  g_prefs.putUChar("just",     (uint8_t)g_just);
  g_prefs.putUChar("scroll",   (uint8_t)g_scroll);
  g_prefs.putUShort("speed",   g_speed);
  g_prefs.putUChar("bright",   g_intensity);
  g_prefs.putUChar("clkstyle", (uint8_t)g_clockStyle);
  g_prefs.putUChar("clkfont",  (uint8_t)g_clockFont);
  g_prefs.putUChar("flip",     g_flip ? 1 : 0);
  g_prefs.putULong("tmdur",    g_tmDuration);
  g_prefs.putString("clkfmt",  g_clockFmt);
  if (g_messageSet) g_prefs.putString("msg", g_message);
  g_prefs.putUChar("flrpct", g_floorPct);
  g_prefs.putUShort("flrhz", g_floorHz);
  g_prefs.putUShort("flashms", g_permFlash);   // the permanent setting only - an
                                                // active alert's own flash speed
                                                // is deliberately never persisted
  g_saveDirty = false;
}

void begin() {
  g_prefs.begin("display", false);
  uint8_t st = g_prefs.getUChar("clkstyle", (uint8_t)CLK_HM_BAR);
  if (st <= (uint8_t)CLK_HMS_BIG) g_clockStyle = (ClockStyle)st;
  g_clockFont = g_prefs.getUChar("clkfont", (uint8_t)CFONT_BIG) ? CFONT_BIG : CFONT_STOCK;
  g_flip      = g_prefs.getUChar("flip", 0) != 0;
  // Always on at boot. The screen used to be saved, so a power cut while it was
  // off brought it back dark with nothing to say why. The sleep window is the
  // thing that is stored; it darkens the screen again once the clock is set.
  g_screen    = true;
  g_prefs.remove("screen");   // drop the value an older build saved

  const uint8_t md = g_prefs.getUChar("mode", (uint8_t)MODE_TEXT);
  if (md <= (uint8_t)MODE_TIMER) g_mode = (DispMode)md;
  if (g_prefs.getUChar("font", 0) == (uint8_t)FONT_NARROW) g_textFont = FONT_NARROW;
  const uint8_t ju = g_prefs.getUChar("just", (uint8_t)JUST_LEFT);
  if (ju <= (uint8_t)JUST_RIGHT) g_just = (Justify)ju;
  const uint8_t sc = g_prefs.getUChar("scroll", (uint8_t)SCROLL_AUTO);
  if (sc <= (uint8_t)SCROLL_OFF) g_scroll = (ScrollPref)sc;
  g_speed      = g_prefs.getUShort("speed", g_speed);
  g_intensity  = g_prefs.getUChar("bright", g_intensity);
  if (g_intensity > 15) g_intensity = 15;
  g_clockFmt   = g_prefs.getString("clkfmt", g_clockFmt);
  g_tmDuration = g_prefs.getULong("tmdur", g_tmDuration);
  g_tmRemain   = g_tmDuration;
  const uint8_t  fp = g_prefs.getUChar("flrpct", 20);
  const uint16_t fh = g_prefs.getUShort("flrhz", 1000);
  if (fp >= 5 && fp <= 100 && fh >= 200 && fh <= 4000) { g_floorPct = fp; g_floorHz = fh; }
  g_permFlash  = g_prefs.getUShort("flashms", 0);
  g_flashSpeed = g_permFlash;   // no alert is active yet at boot

  const String saved = g_prefs.getString("msg", "");
  if (saved.length()) { g_message = saved; g_messageSet = true; }

  g_hwMux = xSemaphoreCreateMutex();
  mx.begin();
  mx.control(MD_MAX72XX::INTENSITY, g_intensity);
  mx.control(MD_MAX72XX::SHUTDOWN, g_screen ? MD_MAX72XX::OFF : MD_MAX72XX::ON);
  mx.clear();
  g_dirty = true;

  // On the core this runs on (the loop's), not the one WiFi uses. Priority is
  // above everything that shares that core, so an edge is never kept waiting.
  xTaskCreatePinnedToCore(pwmTaskFn, "dimpwm", 3072, nullptr, 22, &g_pwmTask,
                          xPortGetCoreID());
}

void tick() {
  const uint32_t now = millis();

  // Latch the moment the countdown reaches zero, so DONE can blink briefly.
  // Not gated on the current mode - a timer left running in the background
  // should still finish.
  if (g_tmRunning && timerRemainRaw() == 0) {
    g_tmRunning = false;
    g_tmRemain  = 0;
    g_tmDoneAt  = now;
    g_dirty     = true;
  }

  // An alert's own timeout - same "latch it, let the rebuild below pick up the
  // change" shape as the timer-done check above.
  if (g_alertActive && (int32_t)(now - g_alertUntil) >= 0) endAlert();

  // "screen off for/until": the device keeps the deadline and acts on it itself.
  if (g_wakeEpoch && (int32_t)(now - g_wakeCheckAt) >= 0) {
    g_wakeCheckAt = now + 250;
    const time_t t = time(nullptr);
    if (t >= 100000 && t >= g_wakeEpoch) setScreen(true);       // also clears the deadline
  }

  if (g_saveDirty && !g_holdSaves && (int32_t)(now - g_saveAt) >= 0) saveSettings();

  if (!g_pwmArmed && now > PWM_ARM_AFTER_MS) { g_pwmArmed = true; pwmRefresh(); }

  // Re-evaluate content at 20 Hz - ample for hundredths on the stopwatch.
  if ((int32_t)(now - g_nextEval) >= 0) {
    g_nextEval = now + 50;
    const String want = currentText();
    if (g_dirty || want != g_built) {
      build(want);
      g_dirty     = false;
      g_scrolling = decideScroll();
      g_offset    = g_scrolling ? -(int32_t)PANEL_COLUMNS : staticOffset();
      g_nextStep  = now;
      blit(g_offset);
    }
  }

  // Animated icons: rebuild so the next frame is rasterised, but KEEP the scroll
  // offset. Rebuilding through the normal path would reset it to off-screen
  // every 200ms and a scrolling message would never appear - the same trap that
  // made the OTA progress label invisible.
  if (g_hasAnim && (int32_t)(now - g_nextFrame) >= 0) {
    g_nextFrame = now + ICON_FRAME_MS;
    const int32_t keep = g_offset;
    build(currentText());
    g_offset = keep;
    blit(g_offset);
  }

  // The seconds bar advances continuously while the HH:MM string changes only
  // once a minute, so it needs its own redraw tick - without this it sat
  // frozen between minute boundaries.
  if (!g_scrolling && g_mode == MODE_CLOCK && g_clockStyle == CLK_HM_BAR &&
      g_clockFont == CFONT_STOCK) {
    if ((int32_t)(now - g_nextBar) >= 0) {
      g_nextBar = now + 200;
      blit(g_offset);
    }
  }

  // Flashing: same "independent periodic redraw" shape as the seconds bar
  // above. blit() itself decides whether the current mode is one that should
  // actually blank on the off phase (see the g_flashVisible check there).
  if (g_flashSpeed && (int32_t)(now - g_flashNext) >= 0) {
    g_flashNext    = now + g_flashSpeed;
    g_flashVisible = !g_flashVisible;
    blit(g_offset);
  }

  if (!g_scrolling) return;

  if ((int32_t)(now - g_nextStep) >= 0) {
    g_nextStep = now + g_speed;
    g_offset++;
    if (g_offset > (int32_t)g_colCount) g_offset = -(int32_t)PANEL_COLUMNS;  // wrap
    blit(g_offset);
  }
}

void setMode(DispMode m) { cancelAlert(); g_mode = m; g_dirty = true; markSave(); }
DispMode mode()          { return g_mode; }
const char *modeName() {
  switch (g_mode) {
    case MODE_STOPWATCH: return "stopwatch";
    case MODE_TIMER:     return "timer";
    case MODE_CLOCK:     return "clock";
    default:             return "text";
  }
}

void setMessage(const String &s) { cancelAlert(); g_message = s; g_messageSet = true; g_dirty = true; markSave(); }
String message()                 { return g_message; }
bool messageWasSet()             { return g_messageSet; }
void setStatusMessage(const String &s) { g_status = s; g_dirty = true; }

void setScroll(ScrollPref p) { g_scroll = p; g_dirty = true; markSave(); }
ScrollPref scroll()          { return g_scroll; }
const char *scrollName() {
  switch (g_scroll) {
    case SCROLL_ON:  return "on";
    case SCROLL_OFF: return "off";
    default:         return "auto";
  }
}
bool scrollingNow() { return g_scrolling; }

void setTextFont(TextFont f) { g_textFont = f; g_dirty = true; markSave(); }
TextFont textFont()          { return g_textFont; }
const char *textFontName() {
  return g_textFont == FONT_NARROW ? "narrow" : "normal";
}

void setJustify(Justify j) { g_just = j; g_dirty = true; markSave(); }
Justify justify()          { return g_just; }
const char *justifyName() {
  switch (g_just) {
    case JUST_CENTER: return "center";
    case JUST_RIGHT:  return "right";
    default:          return "left";
  }
}

void setSpeed(uint16_t ms) { g_speed = ms; markSave(); }
uint16_t speed()           { return g_speed; }

void setIntensity(uint8_t v) {
  g_intensity = v > 15 ? 15 : v;
  g_dimOverride = -1;         // a deliberate level wins over the sleep window's dimming
  markSave();
  {
    HwLock lock;
    mx.control(MD_MAX72XX::INTENSITY, g_intensity);
  }
  pwmRefresh();               // level 0 starts the software dimming, anything else stops it
}
uint8_t intensity()     { return effectiveIntensity(); }
uint8_t userIntensity() { return g_intensity; }
int     dimOverride()   { return g_dimOverride; }

// Temporary dimming that leaves the user's own level alone. It used to go through
// setIntensity(), which SAVES: a reboot inside a dimmed window then came back with
// the dim level as "the" brightness, and kept it after the window ended.
void setDimOverride(int level) {
  g_dimOverride = (int8_t)(level < 0 ? -1 : (level > 15 ? 15 : level));
  {
    HwLock lock;
    mx.control(MD_MAX72XX::INTENSITY, effectiveIntensity());
  }
  pwmRefresh();
}

void holdSaves(bool hold) {
  if (hold && g_saveDirty) saveSettings();      // do not lose a change made just before
  g_holdSaves = hold;
}

void restoreMessage(const String &s, bool wasSet) {
  g_message    = s;
  g_messageSet = wasSet;
  g_dirty      = true;
}

void setClockFormat(const String &f) {
  g_clockFmt   = f;
  g_clockStyle = CLK_CUSTOM;          // an explicit format implies custom
  g_dirty      = true;
  markSave();
}
String clockFormat() { return g_clockFmt; }

void setClockFont(ClockFont f) {
  g_clockFont = f;
  g_dirty = true; markSave();
}
ClockFont clockFont() { return g_clockFont; }
const char *clockFontName() { return g_clockFont == CFONT_BIG ? "big" : "stock"; }

void setClockStyle(ClockStyle st) {
  g_clockStyle = st;
  g_dirty = true; markSave();
}
ClockStyle clockStyle() { return g_clockStyle; }
const char *clockStyleName() {
  switch (g_clockStyle) {
    case CLK_HM_BLINK: return "hmblink";
    case CLK_MS:       return "ms";
    case CLK_HMS:      return "hms";
    case CLK_CUSTOM:   return "custom";
    case CLK_HMS_BIG:  return "hmsbig";
    default:           return "hmbar";
  }
}

void setScreen(bool on) {
  g_wakeEpoch = 0;            // any change of mind cancels a pending timer
  {
    HwLock lock;
    g_screen = on;
    markSave();
    mx.control(MD_MAX72XX::SHUTDOWN, on ? MD_MAX72XX::OFF : MD_MAX72XX::ON);
    g_pwmShown = true;        // the write above set the chip's state outright
  }
  g_dirty = true;             // repaint from scratch when it comes back
  pwmRefresh();
}
bool screen() { return g_screen; }

void screenOffUntil(time_t wake) {
  setScreen(false);                 // clears any earlier deadline...
  g_wakeEpoch = wake;               // ...then sets this one
}
time_t wakeEpoch() { return g_wakeEpoch; }

// ---- level-0 software dimming (see the block near markSave) ----------------
bool setFloor(uint8_t pct, uint16_t hz) {
  if (pct < 5 || pct > 100 || hz < 200 || hz > 4000) return false;
  if (pct < 100) {
    const uint32_t period = 1000000UL / hz;
    const uint32_t on     = period * pct / 100;
    if (on < PWM_MIN_PHASE_US || period - on < PWM_MIN_PHASE_US) return false;
  }
  {
    // A new setting starts a new measurement - otherwise the reported lit
    // fraction is an average over the old setting too, and means nothing.
    HwLock lock;
    g_floorPct     = pct;
    g_floorHz      = hz;
    g_pwmStartedAt = g_pwmLitSince = esp_timer_get_time();
    g_pwmLitUs     = 0;
    for (int i = 0; i < LATE_BUCKETS; i++) g_late[i] = 0;
    g_lateMax = 0;
  }
  markSave();
  pwmRefresh();               // starts, stops, or (already running) takes effect next phase
  return true;
}
uint8_t  floorPct()   { return g_floorPct; }
uint16_t floorHz()    { return g_floorHz; }
bool     dimActive()  { return g_pwmWanted; }
uint32_t dimToggles() { return g_pwmToggles; }

// Percent of time actually lit since the switching last started, or -1 if it is
// not running. Compare with floorPct(): the gap is the timer's jitter.
// Edge-lateness histogram as one line; optionally clears it so a measurement
// window can be started and read back.
String dimStats(bool reset) {
  HwLock lock;
  uint32_t total = 0;
  for (int i = 0; i < LATE_BUCKETS; i++) total += g_late[i];
  String s = String("edges=") + String(total) +
             " late<50us=" + String(g_late[0]) + " <100=" + String(g_late[1]) +
             " <200=" + String(g_late[2]) + " <400=" + String(g_late[3]) +
             " <800=" + String(g_late[4]) + " >=800=" + String(g_late[5]) +
             " max=" + String(g_lateMax) + "us";
  if (reset) { for (int i = 0; i < LATE_BUCKETS; i++) g_late[i] = 0; g_lateMax = 0; }
  return s;
}

float dimLitPercent() {
  if (!g_pwmWanted) return -1.0f;
  HwLock lock;
  const int64_t now = esp_timer_get_time();
  const int64_t span = now - g_pwmStartedAt;
  if (span < 200000) return -1.0f;               // too soon after starting to mean anything
  uint64_t lit = g_pwmLitUs;
  if (g_pwmShown) lit += (uint64_t)(now - g_pwmLitSince);
  return 100.0f * (float)lit / (float)span;
}

void setFlip(bool on) {
  g_flip  = on;
  g_dirty = true; markSave();
}
bool flip() { return g_flip; }

void setMirror(bool on) { g_mirror = on; g_dirty = true; }
bool mirror()           { return g_mirror; }

void setHwType(uint8_t idx) {
  if (idx > 7) return;
  g_hwIndex = idx;
  {
    HwLock lock;
    mx.setModuleType(HW_TYPES[idx]);
    mx.control(MD_MAX72XX::INTENSITY, effectiveIntensity());
    mx.clear();
  }
  g_dirty = true;
}
uint8_t hwType() { return g_hwIndex; }

uint16_t messageColumns() { return g_colCount; }

// Stopwatch ------------------------------------------------------------------
static bool     g_swRunning = false;
static uint32_t g_swAccum   = 0;
static uint32_t g_swStart   = 0;

// Countdown timer ------------------------------------------------------------
void timerSet(uint32_t ms) {
  g_tmDuration = ms;
  g_tmRemain   = ms;
  g_tmRunning  = false;
  g_tmDoneAt   = 0;
  g_dirty = true; markSave();
}
void timerStart() {
  if (g_tmRunning || timerRemainRaw() == 0) return;
  g_tmStart   = millis();
  g_tmRunning = true;
  g_dirty = true;
}
void timerStop() {
  if (!g_tmRunning) return;
  g_tmRemain  = timerRemainRaw();
  g_tmRunning = false;
  g_dirty = true;
}
void timerToggle() { g_tmRunning ? timerStop() : timerStart(); }
void timerReset() {
  g_tmRemain  = g_tmDuration;
  g_tmRunning = false;
  g_tmDoneAt  = 0;
  g_dirty = true;
}
bool timerRunning()  { return g_tmRunning; }
bool timerFinished() { return timerRemainRaw() == 0; }
uint32_t timerRemainingMs() { return timerRemainRaw(); }
uint32_t timerDurationMs()  { return g_tmDuration; }

void swStart() { if (!g_swRunning) { g_swStart = millis(); g_swRunning = true; } }
void swStop()  { if (g_swRunning) { g_swAccum += millis() - g_swStart; g_swRunning = false; } }
void swToggle(){ g_swRunning ? swStop() : swStart(); }
void swReset() { g_swRunning = false; g_swAccum = 0; }
bool swRunning() { return g_swRunning; }
uint32_t swElapsedMs() {
  return g_swRunning ? g_swAccum + (millis() - g_swStart) : g_swAccum;
}

// ---------------------------------------------------------------------------
// Flashing and alerts. See the g_permFlash/g_flashSpeed and g_alertActive
// comments by their declarations for the design; this is just the API.
// ---------------------------------------------------------------------------

void setFlash(uint16_t ms) {
  g_permFlash = ms;
  // An active alert owns g_flashSpeed for its own duration - changing the
  // permanent setting underneath it takes effect once the alert ends, not
  // immediately, so the alert's own flash speed is not swapped out mid-blink.
  if (!g_alertActive) {
    g_flashSpeed   = ms;
    g_flashVisible = true;
    g_flashNext    = millis() + (ms ? ms : 1);
  }
  g_dirty = true;
  markSave();
}
void     clearFlash()  { setFlash(0); }
bool     flashing()    { return g_flashSpeed > 0; }
uint16_t flashSpeed()  { return g_flashSpeed; }   // live effective speed - an
                                                   // alert's own speed while one
                                                   // is active, else the permanent
                                                   // (persisted) setting

void showAlert(const String &msg, uint32_t durationMs, uint16_t flashMs) {
  g_alertText    = msg;
  g_alertActive  = true;
  g_alertUntil   = millis() + durationMs;
  g_flashSpeed   = flashMs;             // 0 = steady; overrides g_permFlash for now
  g_flashVisible = true;
  g_flashNext    = millis() + (flashMs ? flashMs : 1);
  g_dirty = true;
}

void cancelAlert() { if (g_alertActive) endAlert(); }

bool     alertActive() { return g_alertActive; }
uint32_t alertRemainingMs() {
  if (!g_alertActive) return 0;
  const int32_t left = (int32_t)(g_alertUntil - millis());
  return left > 0 ? (uint32_t)left : 0;
}

}  // namespace Display
