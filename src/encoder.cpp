#include "encoder.h"
#include "config.h"

#if !ENABLE_ENCODER

namespace Encoder {
void     begin() {}
void     tick() {}
void     setStepsPerDetent(uint8_t) {}
uint8_t  stepsPerDetent() { return 4; }
void     setReverse(bool) {}
bool     reverse() { return false; }
int32_t  detents() { return 0; }
uint32_t edgeCount() { return 0; }
bool     switchDown() { return false; }
}  // namespace Encoder

#else

#include "encoder_decode.h"
#include "knobui.h"
#include <Preferences.h>

#define ENC_DEBOUNCE_MS    25UL     // contact bounce on the switch settles well inside this
#define ENC_LONG_PRESS_MS  700UL
#define ENC_IDLE_RESET_MS  400UL    // a half-turn that goes nowhere is forgotten

namespace Encoder {

static Preferences g_prefs;
static uint8_t     g_steps   = 4;
static bool        g_reverse = false;

// Written by the ISR, drained by tick(). Both ends take the spinlock: on one
// core it just masks interrupts, which is exactly the exclusion needed.
static portMUX_TYPE      s_mux   = portMUX_INITIALIZER_UNLOCKED;
static volatile uint8_t  s_old   = 0;       // previous (CLK<<1)|DT
static volatile int32_t  s_edges = 0;       // net valid edges not yet consumed
static volatile uint32_t s_isrs  = 0;       // every interrupt, valid or not

static int32_t g_detents = 0;

// Everything this touches is in RAM or in the instruction stream: digitalRead()
// and encDelta() are both ISR-safe, and the counters are plain statics. Nothing
// here may read a const table out of flash (see encoder_decode.h).
static void IRAM_ATTR onEdge() {
  const uint8_t ab = (uint8_t)((digitalRead(ENC_PIN_CLK) << 1) | digitalRead(ENC_PIN_DT));
  const int8_t  d  = encDelta(s_old, ab);
  s_old  = ab;
  s_isrs = s_isrs + 1;       // not ++ : C++20 deprecates it on a volatile
  if (d) {
    portENTER_CRITICAL_ISR(&s_mux);
    s_edges = s_edges + d;
    portEXIT_CRITICAL_ISR(&s_mux);
  }
}

void begin() {
  g_prefs.begin("knob", false);
  g_steps = g_prefs.getUChar("spd", 4);
  if (g_steps != 1 && g_steps != 2 && g_steps != 4) g_steps = 4;
  g_reverse = g_prefs.getUChar("rev", 0) != 0;

  pinMode(ENC_PIN_CLK, INPUT_PULLUP);
  pinMode(ENC_PIN_DT,  INPUT_PULLUP);
  pinMode(ENC_PIN_SW,  INPUT_PULLUP);

  s_old = (uint8_t)((digitalRead(ENC_PIN_CLK) << 1) | digitalRead(ENC_PIN_DT));
  attachInterrupt(digitalPinToInterrupt(ENC_PIN_CLK), onEdge, CHANGE);
  attachInterrupt(digitalPinToInterrupt(ENC_PIN_DT),  onEdge, CHANGE);

  Serial.printf("[knob] clk=%d dt=%d sw=%d steps/detent=%u reverse=%s\n",
                ENC_PIN_CLK, ENC_PIN_DT, ENC_PIN_SW, (unsigned)g_steps,
                g_reverse ? "on" : "off");
}

void tick() {
  const uint32_t now = millis();

  // ---- rotation --------------------------------------------------------------
  int32_t edges;
  portENTER_CRITICAL(&s_mux);
  edges   = s_edges;
  s_edges = 0;
  portEXIT_CRITICAL(&s_mux);

  static EncAccum accum;
  const int whole = accum.feed(edges, now, (int)g_steps, ENC_IDLE_RESET_MS);
  if (whole) {
    const int d = g_reverse ? -whole : whole;
    g_detents += d;
    KnobUi::rotate(d);
  }

  // ---- switch ----------------------------------------------------------------
  static SwDebounce sw;
  switch (sw.update(digitalRead(ENC_PIN_SW) != 0, now, ENC_DEBOUNCE_MS, ENC_LONG_PRESS_MS)) {
    case SW_CLICK: KnobUi::click();     break;
    case SW_LONG:  KnobUi::longPress(); break;
    default: break;
  }
}

void setStepsPerDetent(uint8_t n) {
  if (n != 1 && n != 2 && n != 4) return;
  g_steps = n;
  g_prefs.putUChar("spd", n);
}
uint8_t stepsPerDetent() { return g_steps; }

void setReverse(bool r) {
  g_reverse = r;
  g_prefs.putUChar("rev", r ? 1 : 0);
}
bool reverse() { return g_reverse; }

int32_t  detents()    { return g_detents; }
uint32_t edgeCount()  { return s_isrs; }
bool     switchDown() { return digitalRead(ENC_PIN_SW) == 0; }

}  // namespace Encoder

#endif  // ENABLE_ENCODER
