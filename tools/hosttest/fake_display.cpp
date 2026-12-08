// A stand-in for display_mgr.cpp: the same observable behaviour for the handful
// of functions knobui.cpp calls, with the hardware (MAX7219, NVS) removed. The
// stopwatch and timer bodies are copied from the real file, not reinvented -
// the point of the test is KnobUi's logic against the real semantics, and a
// fake that quietly differs from the real thing would prove nothing.
#include "display_mgr.h"
#include "otamgr.h"

unsigned long g_fakeNow = 0;
unsigned long millis() { return g_fakeNow; }

namespace Ota { static bool g_busy = false; bool inProgress() { return g_busy; } void fakeSetBusy(bool b) { g_busy = b; } }

namespace Display {

static DispMode   g_mode       = MODE_CLOCK;
static bool       g_screen     = true;
static uint8_t    g_intensity  = 5;
static int        g_dimOverride = -1;
static ClockStyle g_clockStyle = CLK_HMS_BIG;

// alert - same shape as the real one: independent of g_mode, cancelled by setMode
static bool     g_alertActive = false;
static String   g_alertText;
static uint32_t g_alertUntil  = 0;

// stopwatch (copied from display_mgr.cpp)
static bool     g_swRunning = false;
static uint32_t g_swAccum   = 0;
static uint32_t g_swStart   = 0;

// timer (copied from display_mgr.cpp)
static uint32_t g_tmDuration = 5 * 60 * 1000UL;
static uint32_t g_tmRemain   = 5 * 60 * 1000UL;
static uint32_t g_tmStart    = 0;
static bool     g_tmRunning  = false;

static uint32_t timerRemainRaw() {
  if (!g_tmRunning) return g_tmRemain;
  const uint32_t gone = millis() - g_tmStart;
  return (gone >= g_tmRemain) ? 0 : (g_tmRemain - gone);
}

void cancelAlert() { g_alertActive = false; }
void setMode(DispMode m) { cancelAlert(); g_mode = m; }
DispMode mode() { return g_mode; }

void showAlert(const String &msg, uint32_t durationMs, uint16_t) {
  g_alertText = msg; g_alertActive = true; g_alertUntil = millis() + durationMs;
}
bool alertActive() { return g_alertActive; }

void setScreen(bool on) { g_screen = on; }
bool screen() { return g_screen; }

void setIntensity(uint8_t v) { g_intensity = v > 15 ? 15 : v; g_dimOverride = -1; }
uint8_t intensity() { return g_dimOverride >= 0 ? (uint8_t)g_dimOverride : g_intensity; }
uint8_t userIntensity() { return g_intensity; }
void setDimOverride(int l) { g_dimOverride = l < 0 ? -1 : (l > 15 ? 15 : l); }
int dimOverride() { return g_dimOverride; }

void setClockStyle(ClockStyle s) { g_clockStyle = s; }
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

void swStart() { if (!g_swRunning) { g_swStart = millis(); g_swRunning = true; } }
void swStop()  { if (g_swRunning) { g_swAccum += millis() - g_swStart; g_swRunning = false; } }
void swToggle(){ g_swRunning ? swStop() : swStart(); }
void swReset() { g_swRunning = false; g_swAccum = 0; }
bool swRunning() { return g_swRunning; }
uint32_t swElapsedMs() { return g_swRunning ? g_swAccum + (millis() - g_swStart) : g_swAccum; }

void timerSet(uint32_t ms) { g_tmDuration = ms; g_tmRemain = ms; g_tmRunning = false; }
void timerStart() { if (g_tmRunning || timerRemainRaw() == 0) return; g_tmStart = millis(); g_tmRunning = true; }
void timerStop()  { if (!g_tmRunning) return; g_tmRemain = timerRemainRaw(); g_tmRunning = false; }
void timerToggle(){ g_tmRunning ? timerStop() : timerStart(); }
void timerReset() { g_tmRemain = g_tmDuration; g_tmRunning = false; }
bool timerRunning()  { return g_tmRunning; }
bool timerFinished() { return timerRemainRaw() == 0; }
uint32_t timerRemainingMs() { return timerRemainRaw(); }
uint32_t timerDurationMs()  { return g_tmDuration; }

// The parts of the real Display::tick() that matter here: the timer's
// finish-latch, and the alert running out.
void fakeTick() {
  const uint32_t now = millis();
  if (g_tmRunning && timerRemainRaw() == 0) { g_tmRunning = false; g_tmRemain = 0; }
  if (g_alertActive && (int32_t)(now - g_alertUntil) >= 0) g_alertActive = false;
}

// Test access
String alertText() { return g_alertText; }
void fakeReset() {
  g_mode = MODE_CLOCK; g_screen = true; g_intensity = 5; g_clockStyle = CLK_HMS_BIG;
  g_alertActive = false; g_alertText = "";
  g_dimOverride = -1;
  g_swRunning = false; g_swAccum = 0; g_swStart = 0;
  g_tmDuration = g_tmRemain = 5 * 60 * 1000UL; g_tmRunning = false; g_tmStart = 0;
}

}  // namespace Display
