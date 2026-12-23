#include "buttons.h"
#include "config.h"
#include "display_mgr.h"
#include <driver/gpio.h>

// From the board 2 schematic. Order = SW1..SW6.
//   IO34 / IO35 are input-only with no internal pull-up: they rely on the board's
//   external 10k pull-ups, as do the others.
//   IO19 is the default VSPI MISO. The display's SPI.begin() may have claimed it, so
//   it is read with gpio_get_level() and never reconfigured with pinMode() (which
//   would detach it from the SPI peripheral).
static const uint8_t NSW = 6;
static const uint8_t SW_PIN[NSW]  = {16, 17, 19, 27, 34, 35};
static const char   *SW_NAME[NSW] = {"SW1", "SW2", "SW3", "SW4", "SW5", "SW6"};

// The symbols printed on the panel, in the order the test asks for them. PROMPT is
// what the LED matrix shows (must fit 40 columns).
static const char *SYMBOL[NSW] = {"waves", "sailboat", "mountains", "wheel", "tree", "sun"};
static const char *PROMPT[NSW] = {"WAVES", "SAIL", "MOUNT", "WHEEL", "TREE", "SUN"};

#define STABLE_MS   25UL      // a level must hold this long to count
#define RELEASE_MS  400UL     // and the panel must be idle this long before the next step
#define STEP_TIMEOUT_MS 60000UL

static bool     g_run      = false;
static uint8_t  g_step     = 0;
static bool     g_waitRel  = false;      // pressed; waiting for release
static int8_t   g_map[NSW];              // symbol index -> switch index, -1 = none yet
static uint16_t g_edges[NSW];            // raw level changes seen during that symbol's press
static uint8_t  g_multi[NSW];            // mask of OTHER switches that moved with it
static uint8_t  g_idle     = 0;          // levels (bit i = SW i+1) when the test began
static uint8_t  g_raw      = 0;
static uint32_t g_rawAt    = 0;
static uint32_t g_stepAt   = 0;
static bool     g_everRan  = false;

static uint8_t readMask() {
  uint8_t m = 0;
  for (uint8_t i = 0; i < NSW; i++)
    if (gpio_get_level((gpio_num_t)SW_PIN[i])) m |= (1u << i);
  return m;
}

static String maskStr(uint8_t m) {
  String s;
  for (uint8_t i = 0; i < NSW; i++) s += (m & (1u << i)) ? '1' : '0';
  return s;
}

static void prompt() {
  Display::showAlert(PROMPT[g_step], STEP_TIMEOUT_MS + 5000UL);
  Serial.printf("[btn] press %s (%u/%u)\n", SYMBOL[g_step], g_step + 1, NSW);
}

static String mapStr() {
  String s;
  for (uint8_t i = 0; i < NSW; i++) {
    if (i) s += ' ';
    s += SYMBOL[i];
    s += '=';
    if (g_map[i] < 0) {
      s += '?';
    } else {
      s += SW_NAME[g_map[i]];
      s += "/GPIO";
      s += String(SW_PIN[g_map[i]]);
    }
  }
  return s;
}

static void finish(const char *why) {
  g_run = false;
  Display::cancelAlert();
  Display::showAlert("DONE", 3000);
  Serial.printf("[btn] test %s: %s\n", why, mapStr().c_str());
}

static void begin() {
  for (uint8_t i = 0; i < NSW; i++) {
    // Direction only: no pinMode(), so IO19 stays attached to SPI.
    gpio_set_direction((gpio_num_t)SW_PIN[i], GPIO_MODE_INPUT);
    g_map[i] = -1; g_edges[i] = 0; g_multi[i] = 0;
  }
  delay(5);
  g_idle  = readMask();
  g_raw   = g_idle;
  g_rawAt = millis();
  g_step  = 0;
  g_waitRel = false;
  g_stepAt  = millis();
  g_run     = true;
  g_everRan = true;
  Serial.printf("[btn] test start, idle levels SW1..SW6 = %s (expect 111111)\n",
                maskStr(g_idle).c_str());
  prompt();
}

namespace Buttons {

void tick() {
  if (!g_run) return;
  const uint32_t now = millis();
  const uint8_t  m   = readMask();

  if (m != g_raw) {
    if (g_step < NSW) g_edges[g_step] += __builtin_popcount(m ^ g_raw);
    g_raw   = m;
    g_rawAt = now;
  }
  const bool stable = (now - g_rawAt) >= STABLE_MS;

  if (!g_waitRel) {
    if (stable && g_raw != g_idle) {
      const uint8_t moved = g_raw ^ g_idle;
      const int8_t  sw    = __builtin_ctz(moved);
      g_map[g_step]   = sw;
      g_multi[g_step] = moved & ~(1u << sw);
      Serial.printf("[btn] %s -> %s (GPIO%u), levels now %s, %u edges%s\n",
                    SYMBOL[g_step], SW_NAME[sw], SW_PIN[sw], maskStr(g_raw).c_str(),
                    (unsigned)g_edges[g_step],
                    g_multi[g_step] ? ", MORE THAN ONE SWITCH MOVED" : "");
      g_waitRel = true;
      Display::showAlert("OK", 2000);
    } else if (now - g_stepAt > STEP_TIMEOUT_MS) {
      Serial.printf("[btn] %s: timed out, nothing pressed\n", SYMBOL[g_step]);
      g_step++;
      if (g_step >= NSW) { finish("finished"); return; }
      g_stepAt = now; prompt();
    }
  } else if (stable && g_raw == g_idle && (now - g_rawAt) >= RELEASE_MS) {
    g_waitRel = false;
    g_step++;
    if (g_step >= NSW) { finish("finished"); return; }
    g_stepAt = now;
    prompt();
  }
}

String diag(const String &arg) {
  if (arg == "start") {
    if (g_run) return "ERR buttons test already running";
    begin();
    return "OK buttons test started: press the symbol shown on the panel";
  }
  if (arg == "stop") {
    if (!g_run) return "OK buttons test not running";
    finish("stopped");
    return "OK buttons test stopped";
  }
  if (!arg.isEmpty() && arg != "status") return "ERR diag buttons [status|start|stop]";

  String s = g_run ? "buttons run=1" : "buttons run=0";
  if (g_run) {
    s += " step=" + String(g_step + 1) + "/" + String(NSW) + " want=" + SYMBOL[g_step] +
         " phase=" + (g_waitRel ? "release" : "press") + " idle=" + maskStr(g_idle) +
         " now=" + maskStr(readMask());
  } else if (!g_everRan) {
    return s + " (diag buttons start)";
  }
  return s + " map: " + mapStr();
}

}  // namespace Buttons
