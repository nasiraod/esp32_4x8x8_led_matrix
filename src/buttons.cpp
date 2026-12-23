// ===========================================================================
// Board 2 switch diagnostics.
//
// WHAT THIS IS
//   Board 2 has six front-panel switches (symbols: sun, tree, bicycle wheel,
//   mountains, sailboat, waves) on GPIO 16, 17, 19, 27, 34, 35. Which symbol was on
//   which pin was not known from the schematic, so two diagnostic tools live here.
//   Both were run once in December 2026 and their results are recorded in
//   AGENTS.md section 3 ("The six switches" and "Bounce, measured").
//
//   `diag buttons start`   Identification. Shows a symbol name on the LED matrix
//                          (and prints it on serial), waits for a press, reports
//                          which GPIO went low, then asks for the next symbol.
//                          `diag buttons` reports progress and the map so far;
//                          `diag buttons stop` abandons it.
//   `diag buttons bounce`  Bounce measurement. Every edge on the six lines is
//                          timestamped in a GPIO interrupt with the CPU cycle
//                          counter; bursts of edges are grouped per press/release
//                          and summarised (edge counts, duration). `bounce stop`
//                          ends it and returns the final report.
//
// WHY IT IS SWITCHED OFF
//   It is test scaffolding, not a feature: there are no button actions yet, and it
//   adds a GPIO interrupt service and ~250 lines to every build, including the wall
//   panel whose switch pins are not wired. Set ENABLE_BUTTON_DIAG to 1 in config.h
//   (or -DENABLE_BUTTON_DIAG=1 in an env's build_flags) to compile it back in, e.g.
//   to check a new board revision's wiring. The real button handling is meant to
//   replace this file's contents later; reuse readMask()/the pin table then.
//
// THINGS THAT WOULD BITE YOU
//   * IO19 is the default SPI MISO. Pins are read with gpio_get_level() and
//     configured with gpio_set_direction(); never pinMode()/attachInterrupt()
//     them, which go through the peripheral manager and could detach IO19 from the
//     display's SPI bus.
//   * IO34/IO35 are input-only with no internal pull-up; the board's external 10k
//     pull-ups provide idle-high. Pressed = low.
//   * The interrupt handler must be IRAM_ATTR and must not read const tables
//     (flash is unavailable during NVS/OTA writes); the pin number is passed as
//     its argument for that reason.
// ===========================================================================
#include "buttons.h"
#include "config.h"

#if !ENABLE_BUTTON_DIAG

namespace Buttons {
void tick() {}
String diag(const String &) {
  return "ERR diag buttons is compiled out (set ENABLE_BUTTON_DIAG 1 in config.h)";
}
}  // namespace Buttons

#else  // ENABLE_BUTTON_DIAG

#include "display_mgr.h"
#include <driver/gpio.h>
#include <hal/gpio_ll.h>
#include <soc/gpio_struct.h>
#include <esp_cpu.h>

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

// ---------------------------------------------------------------------------
// Bounce measurement. Every edge is timestamped in a GPIO interrupt with the CPU
// cycle counter (240 MHz, so sub-microsecond), because the main loop only runs
// ~500 times a second and would miss anything shorter than 2 ms.
//
// ISR rules (see AGENTS.md): IRAM_ATTR, no flash-resident const tables (the pin
// number arrives as the handler argument), no library calls. The interrupt is
// attached with the IDF gpio_* API, not attachInterrupt(): that path goes through
// the peripheral manager, which could detach IO19 from the display's SPI bus.
// ---------------------------------------------------------------------------
#define CYC_PER_US 240UL                       // CPU is fixed at 240 MHz
#define BURST_QUIET_US 50000UL                 // this long with no edge ends a burst
#define MAX_BURST_EDGES 16

struct Ev { uint32_t c; uint8_t sw; uint8_t level; };
static Ev               g_ev[256];             // DRAM, written only by the ISR
static volatile uint8_t g_evHead = 0;          // ISR advances
static volatile uint8_t g_evTail = 0;          // tick() advances
static volatile uint32_t g_evDropped = 0;

struct Burst {
  bool     open = false;
  uint8_t  edges = 0;
  uint8_t  lastLevel = 1;
  uint32_t t[MAX_BURST_EDGES];                 // cycle stamps of the first edges
  uint32_t lastC = 0;
};
struct Stat {
  uint16_t pressN = 0, relN = 0, glitchN = 0;
  uint8_t  pressEdgesMax = 0, relEdgesMax = 0;
  uint32_t pressSpanMaxUs = 0, relSpanMaxUs = 0;
};
static Burst   g_burst[NSW];
static Stat    g_stat[NSW];
static uint8_t g_stable[NSW];                  // last settled level per switch
static bool    g_bounceOn = false;

// arg = (switch index << 8) | GPIO number, so the ISR needs no table lookup.
static void IRAM_ATTR edgeIsr(void *arg) {
  const uint32_t a   = (uint32_t)(uintptr_t)arg;
  const uint8_t  sw  = (uint8_t)(a >> 8);
  const int      pin = (int)(a & 0xFF);
  const uint8_t head = g_evHead;
  const uint8_t next = head + 1;               // uint8_t wraps at 256 = ring size
  if (next == g_evTail) { g_evDropped = g_evDropped + 1; return; }
  g_ev[head].c = esp_cpu_get_cycle_count();
  g_ev[head].sw = sw;
  g_ev[head].level = (uint8_t)gpio_ll_get_level(&GPIO, pin);
  g_evHead = next;
}

static void bounceStart() {
  for (uint8_t i = 0; i < NSW; i++) { g_burst[i] = Burst(); g_stat[i] = Stat(); }
  g_evDropped = 0;
  const uint8_t m = readMask();
  for (uint8_t i = 0; i < NSW; i++) g_stable[i] = (m >> i) & 1;
  g_evTail = g_evHead;
  gpio_install_isr_service(0);                 // already installed by the core: harmless
  for (uint8_t i = 0; i < NSW; i++) {
    gpio_set_direction((gpio_num_t)SW_PIN[i], GPIO_MODE_INPUT);
    gpio_set_intr_type((gpio_num_t)SW_PIN[i], GPIO_INTR_ANYEDGE);
    gpio_isr_handler_add((gpio_num_t)SW_PIN[i], edgeIsr,
                         (void *)(uintptr_t)(((uint32_t)i << 8) | SW_PIN[i]));
    gpio_intr_enable((gpio_num_t)SW_PIN[i]);
  }
  g_bounceOn = true;
  Serial.printf("[btn] bounce: counting edges on SW1..SW6, idle %s\n", maskStr(m).c_str());
}

static void bounceStop() {
  for (uint8_t i = 0; i < NSW; i++) {
    gpio_intr_disable((gpio_num_t)SW_PIN[i]);
    gpio_isr_handler_remove((gpio_num_t)SW_PIN[i]);
    gpio_set_intr_type((gpio_num_t)SW_PIN[i], GPIO_INTR_DISABLE);
  }
  g_bounceOn = false;
}

static void closeBurst(uint8_t sw) {
  Burst &b = g_burst[sw];
  b.open = false;
  Stat &st = g_stat[sw];
  const uint8_t  n    = b.edges;
  const uint8_t  nst  = n < MAX_BURST_EDGES ? n : MAX_BURST_EDGES;
  // First edge to LAST edge, however many there were (only the first 16 stamps are
  // kept for the gap list, but lastC is updated on every edge).
  const uint32_t span = n > 1 ? (b.lastC - b.t[0]) / CYC_PER_US : 0;
  const bool press = (b.lastLevel == 0);
  String gaps;
  for (uint8_t i = 1; i < nst && i <= 8; i++) {
    gaps += ' ';
    gaps += String((b.t[i] - b.t[i - 1]) / CYC_PER_US);
  }
  if (b.lastLevel == g_stable[sw]) {           // ended where it began: noise, not a press
    st.glitchN++;
    Serial.printf("[btn] %s GLITCH: %u edges, back to the same level, span %lu us, gaps(us):%s\n",
                  SW_NAME[sw], (unsigned)n, (unsigned long)span, gaps.c_str());
    return;
  }
  g_stable[sw] = b.lastLevel;
  if (press) {
    st.pressN++;
    if (n > st.pressEdgesMax) st.pressEdgesMax = n;
    if (span > st.pressSpanMaxUs) st.pressSpanMaxUs = span;
  } else {
    st.relN++;
    if (n > st.relEdgesMax) st.relEdgesMax = n;
    if (span > st.relSpanMaxUs) st.relSpanMaxUs = span;
  }
  Serial.printf("[btn] %s %s: %u edge(s), span %lu us, gaps(us):%s\n", SW_NAME[sw],
                press ? "press  " : "release", (unsigned)n, (unsigned long)span, gaps.c_str());
}

static void bounceTick() {
  while (g_evTail != g_evHead) {
    const Ev e = g_ev[g_evTail];
    g_evTail = g_evTail + 1;
    Burst &b = g_burst[e.sw];
    if (!b.open) { b.open = true; b.edges = 0; }
    if (b.edges < MAX_BURST_EDGES) b.t[b.edges] = e.c;
    if (b.edges < 255) b.edges++;
    b.lastLevel = e.level;
    b.lastC = e.c;
  }
  const uint32_t nowC = esp_cpu_get_cycle_count();
  for (uint8_t i = 0; i < NSW; i++)
    if (g_burst[i].open && (nowC - g_burst[i].lastC) > BURST_QUIET_US * CYC_PER_US)
      closeBurst(i);
}

static String bounceReport() {
  String s = String("bounce run=") + (g_bounceOn ? 1 : 0) + " dropped=" + String((unsigned long)g_evDropped);
  for (uint8_t i = 0; i < NSW; i++) {
    const Stat &t = g_stat[i];
    s += String(" | ") + SW_NAME[i] + " press n=" + t.pressN + " maxEdges=" + t.pressEdgesMax +
         " maxSpan=" + t.pressSpanMaxUs + "us; release n=" + t.relN + " maxEdges=" + t.relEdgesMax +
         " maxSpan=" + t.relSpanMaxUs + "us; glitches=" + t.glitchN;
  }
  return s;
}

namespace Buttons {

void tick() {
  if (g_bounceOn) bounceTick();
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
  // Bounce measurement: `bounce` starts it (and reports), `bounce stop` ends it.
  if (arg == "bounce") {
    if (g_run) return "ERR stop the identification test first (diag buttons stop)";
    if (!g_bounceOn) bounceStart();
    return bounceReport();
  }
  if (arg == "bounce stop") {
    const String r = bounceReport();
    if (g_bounceOn) bounceStop();
    return r;
  }
  if (arg == "start") {
    if (g_run) return "ERR buttons test already running";
    if (g_bounceOn) return "ERR stop bounce measurement first (diag buttons bounce stop)";
    begin();
    return "OK buttons test started: press the symbol shown on the panel";
  }
  if (arg == "stop") {
    if (!g_run) return "OK buttons test not running";
    finish("stopped");
    return "OK buttons test stopped";
  }
  if (!arg.isEmpty() && arg != "status") return "ERR diag buttons [status|start|stop|bounce|bounce stop]";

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

#endif  // ENABLE_BUTTON_DIAG
