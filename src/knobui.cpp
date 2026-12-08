#include "knobui.h"
#include "display_mgr.h"
#include "otamgr.h"

// How long the menu / an adjuster waits for the next input before giving up.
#ifndef KNOB_TIMEOUT_MS
#define KNOB_TIMEOUT_MS 5000UL
#endif

namespace KnobUi {

enum State : uint8_t { S_IDLE, S_MENU, S_BRIGHT, S_STYLE, S_TIMER };

enum Item : uint8_t {
  I_CLOCK, I_WATCH, I_TIMER, I_TEXT, I_BRIGHT, I_STYLE, I_OFF, I_COUNT
};

// Each fits the 40-column panel in the stock font without scrolling (6 columns
// per character): the menu is drawn through the alert overlay, which does not
// get the narrow font outside text mode.
static const char *const LABEL[I_COUNT] = {
  "CLOCK", "WATCH", "TIMER", "TEXT", "BRIGHT", "STYLE", "OFF"
};

// CLK_CUSTOM is deliberately absent - it needs a format string, which a knob
// cannot supply. If it is the current style, the first turn lands on the list.
static const ClockStyle STYLES[] = {
  CLK_HM_BAR, CLK_HM_BLINK, CLK_MS, CLK_HMS, CLK_HMS_BIG
};
static const int N_STYLES = (int)(sizeof(STYLES) / sizeof(STYLES[0]));

// Timer durations, in minutes. Uneven on purpose: one detent per minute would
// mean 60 clicks to reach an hour, so the steps widen as the value grows and any
// of these is at most a dozen clicks from any other.
static const uint8_t TIMER_MIN[] = {
  1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 12, 15, 20, 25, 30, 40, 45, 50, 60, 75, 90
};
static const int N_TIMER = (int)(sizeof(TIMER_MIN) / sizeof(TIMER_MIN[0]));

static State    s_state = S_IDLE;
static uint8_t  s_item  = I_CLOCK;
static uint32_t s_last  = 0;                // millis() of the latest input

// What to put back if an adjuster is cancelled.
static uint8_t    s_origBright = 0;         // the user's level...
static int        s_origDim    = -1;        // ...and any sleep-window dimming over it
static ClockStyle s_origStyle  = CLK_HM_BAR;
static DispMode   s_origMode   = MODE_CLOCK;

// Timer adjuster. The duration on screen is the real one until the first turn,
// so opening the adjuster and clicking straight away changes nothing - even for
// a duration (say 90 s) that is not one of the steps above.
static int  s_timerIdx     = -1;            // step being shown
static int  s_timerBase    = -1;            // largest step <= the real duration
static bool s_timerExact   = false;         // ...and it equals it
static bool s_timerTouched = false;

// ---------------------------------------------------------------------------

static int wrap(int v, int n)               { v %= n; return v < 0 ? v + n : v; }
static int clampi(int v, int lo, int hi)    { return v < lo ? lo : (v > hi ? hi : v); }

static void touch() { s_last = millis(); }

// The overlay outlives the inactivity timeout slightly, so tick() always gets to
// decide when it ends rather than the alert expiring underneath it.
static void show(const String &s) { Display::showAlert(s, KNOB_TIMEOUT_MS + 1000UL); }

static bool usesOverlay(State s) { return s == S_MENU || s == S_BRIGHT || s == S_TIMER; }

// Back to idle, taking down our overlay if we put one up.
static void leave() {
  const bool had = usesOverlay(s_state);
  s_state = S_IDLE;
  if (had) Display::cancelAlert();
}

// A blanked panel swallows the first input: it wakes up and nothing else
// happens, so a bump in the dark cannot start or stop something unseen.
static bool wake() {
  if (Display::screen()) return false;
  Display::setScreen(true);
  return true;
}

static String fmtMs(uint32_t ms) {
  const uint32_t t = ms / 1000UL;
  char b[16];
  snprintf(b, sizeof(b), "%02lu:%02lu", (unsigned long)(t / 60), (unsigned long)(t % 60));
  return String(b);
}

static uint32_t timerShownMs() {
  return s_timerTouched ? (uint32_t)TIMER_MIN[s_timerIdx] * 60000UL
                        : Display::timerDurationMs();
}

static void showItem()   { show(LABEL[s_item]); }
static void showBright() { show(String("{sun}") + String((int)Display::intensity())); }
static void showTimer()  { show(String("{hourglass}") + fmtMs(timerShownMs())); }

static int styleIndex(ClockStyle s) {
  for (int i = 0; i < N_STYLES; i++) if (STYLES[i] == s) return i;
  return -1;
}

static uint8_t itemForMode() {
  switch (Display::mode()) {
    case MODE_STOPWATCH: return I_WATCH;
    case MODE_TIMER:     return I_TIMER;
    case MODE_TEXT:      return I_TEXT;
    default:             return I_CLOCK;
  }
}

// ---------------------------------------------------------------------------
// Entering and leaving the adjusters
// ---------------------------------------------------------------------------

static void enterBright() {
  s_origBright = Display::userIntensity();
  s_origDim    = Display::dimOverride();
  s_state = S_BRIGHT;
  showBright();
}

static void enterStyle() {
  s_origStyle = Display::clockStyle();
  s_origMode  = Display::mode();
  s_state = S_STYLE;
  // No overlay here: the clock itself is the preview, and each turn restyles it
  // live. Switching to it also takes down the menu's overlay.
  Display::setMode(MODE_CLOCK);
}

static void enterTimer() {
  const uint32_t dur = Display::timerDurationMs();
  s_timerBase = -1;
  for (int i = 0; i < N_TIMER; i++)
    if ((uint32_t)TIMER_MIN[i] * 60000UL <= dur) s_timerBase = i;
  s_timerExact   = s_timerBase >= 0 && (uint32_t)TIMER_MIN[s_timerBase] * 60000UL == dur;
  s_timerIdx     = s_timerBase;
  s_timerTouched = false;
  s_state = S_TIMER;
  showTimer();
}

// Sets the duration only if the knob actually moved it, and leaves the timer
// stopped on that value so the next click starts it.
static void confirmTimer() {
  if (s_timerTouched) Display::timerSet((uint32_t)TIMER_MIN[s_timerIdx] * 60000UL);
  Display::setMode(MODE_TIMER);
  leave();
}

static void selectItem() {
  switch (s_item) {
    case I_CLOCK:  Display::setMode(MODE_CLOCK);     leave(); break;
    case I_WATCH:  Display::setMode(MODE_STOPWATCH); leave(); break;
    case I_TEXT:   Display::setMode(MODE_TEXT);      leave(); break;
    case I_OFF:    leave(); Display::setScreen(false);       break;
    case I_TIMER:  enterTimer();  break;
    case I_BRIGHT: enterBright(); break;
    case I_STYLE:  enterStyle();  break;
    default:       leave();       break;
  }
}

// ---------------------------------------------------------------------------
// With nothing open: what a press means depends on what is showing.
// ---------------------------------------------------------------------------

static void idleClick() {
  switch (Display::mode()) {
    case MODE_CLOCK:
      // A stopwatch already running in the background is shown, not restarted -
      // glancing at the clock mid-timing must not be a way to lose the timing.
      if (!Display::swRunning()) { Display::swReset(); Display::swStart(); }
      Display::setMode(MODE_STOPWATCH);
      break;
    case MODE_STOPWATCH:
      Display::swToggle();
      break;
    case MODE_TIMER:
      // timerStart() refuses a timer sitting at zero, so a finished one has to
      // be wound back first.
      if (Display::timerFinished()) Display::timerReset();
      Display::timerToggle();
      break;
    default:
      break;
  }
}

static void idleLong() {
  switch (Display::mode()) {
    case MODE_STOPWATCH:
      if (Display::swRunning() || Display::swElapsedMs() > 0) Display::swReset();
      else                                                    Display::setMode(MODE_CLOCK);
      break;
    case MODE_TIMER:
      if (Display::timerRunning() || Display::timerRemainingMs() != Display::timerDurationMs())
        Display::timerReset();
      else
        Display::setMode(MODE_CLOCK);
      break;
    case MODE_TEXT:
      Display::setMode(MODE_CLOCK);
      break;
    default:
      break;
  }
}

// ---------------------------------------------------------------------------
// Public events
// ---------------------------------------------------------------------------

void begin() { s_state = S_IDLE; }

void rotate(int n) {
  if (n == 0 || Ota::inProgress() || wake()) return;
  touch();

  switch (s_state) {
    case S_IDLE:
      s_item  = itemForMode();            // start from where we are...
      s_state = S_MENU;
      [[fallthrough]];                    // ...and let this same turn move off it
    case S_MENU:
      s_item = (uint8_t)wrap((int)s_item + n, I_COUNT);
      showItem();
      break;

    case S_BRIGHT:
      Display::setIntensity((uint8_t)clampi((int)Display::intensity() + n, 0, 15));
      showBright();
      break;

    case S_STYLE:
      Display::setClockStyle(STYLES[wrap(styleIndex(Display::clockStyle()) + n, N_STYLES)]);
      break;

    case S_TIMER: {
      int step = n;
      // Off a step boundary the first click down lands on the step just below
      // the real value, rather than skipping past it.
      if (!s_timerTouched && !s_timerExact && step < 0) step += 1;
      s_timerIdx     = clampi(s_timerIdx + step, 0, N_TIMER - 1);
      s_timerTouched = true;
      showTimer();
      break;
    }
  }
}

void click() {
  if (Ota::inProgress() || wake()) return;
  touch();

  switch (s_state) {
    case S_IDLE:   idleClick();    break;
    case S_MENU:   selectItem();   break;
    case S_BRIGHT:                          // the value is already applied
    case S_STYLE:  leave();        break;
    case S_TIMER:  confirmTimer(); break;
  }
}

void longPress() {
  if (Ota::inProgress() || wake()) return;
  touch();

  switch (s_state) {
    case S_IDLE:   idleLong(); break;
    case S_MENU:
    case S_TIMER:  leave();    break;       // nothing applied yet
    case S_BRIGHT:
      Display::setIntensity(s_origBright);
      if (s_origDim >= 0) Display::setDimOverride(s_origDim);
      leave();
      break;
    case S_STYLE:
      Display::setClockStyle(s_origStyle);
      Display::setMode(s_origMode);
      leave();
      break;
  }
}

void tick() {
  if (s_state == S_IDLE) return;

  // Something else (a command, an OTA) took the display and cancelled our
  // overlay: the menu we thought was open is gone.
  if (usesOverlay(s_state) && !Display::alertActive()) { s_state = S_IDLE; return; }

  if ((uint32_t)(millis() - s_last) < KNOB_TIMEOUT_MS) return;

  // Browsing the menu cancels; an adjuster keeps what you dialled in.
  if (s_state == S_TIMER) confirmTimer();
  else                    leave();
}

const char *stateName() {
  switch (s_state) {
    case S_MENU:   return "menu";
    case S_BRIGHT: return "bright";
    case S_STYLE:  return "style";
    case S_TIMER:  return "timer";
    default:       return "idle";
  }
}

String describe() {
  switch (s_state) {
    case S_MENU:   return String("menu:")   + LABEL[s_item];
    case S_BRIGHT: return String("bright:") + String((int)Display::intensity());
    case S_STYLE:  return String("style:")  + Display::clockStyleName();
    case S_TIMER:  return String("timer:")  + fmtMs(timerShownMs());
    default:       return String("idle");
  }
}

}  // namespace KnobUi
