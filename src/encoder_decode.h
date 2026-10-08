#pragma once
#include <stdint.h>

// ---------------------------------------------------------------------------
// The encoder's logic, with no Arduino anywhere near it, so it can be unit-tested
// on a host - there is no way to test the real pins without the real knob, and
// everything fiddly lives here. encoder.cpp is just glue around this.
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Quadrature decoding. Also called from an ISR.
//
// A rotary encoder's A (CLK) and B (DT) lines trace a Gray code. Each state is
// (A << 1) | B. Turning clockwise on a KY-040, CLK leads DT, so from the idle
// position (11) the sequence is
//
//     11 -> 01 -> 00 -> 10 -> 11        clockwise        (+1 per edge)
//     11 -> 10 -> 00 -> 01 -> 11        counter-clockwise (-1 per edge)
//
// i.e. four edges per full cycle. Number the states by their position in the
// clockwise cycle (11=0, 01=1, 00=2, 10=3) and a valid edge is exactly +/-1
// modulo 4. Anything else - no change, or both lines changing at once (+2) - is
// contact bounce or a missed edge and counts for nothing, which is what makes
// this tolerant of the noisy contacts on cheap encoders.
//
// Done arithmetically rather than as a 16-entry table on purpose. A const table
// lives in flash, and an ISR that reads flash while the cache is disabled
// (every NVS or OTA write does that) crashes the chip. A constant and some
// shifts live in the instruction stream, which is in IRAM.
// ---------------------------------------------------------------------------

// Position of state s (0..3) in the clockwise cycle: 11->0, 01->1, 00->2, 10->3.
// Packed two bits per state into one constant: s=0 ->2, s=1 ->1, s=2 ->3, s=3 ->0.
#define ENC_POS_PACKED 0x36

static inline __attribute__((always_inline))
int8_t encDelta(uint8_t oldAB, uint8_t newAB) {
  const int po = (ENC_POS_PACKED >> ((oldAB & 3) << 1)) & 3;
  const int pn = (ENC_POS_PACKED >> ((newAB & 3) << 1)) & 3;
  const int d  = (pn - po) & 3;
  return d == 1 ? 1 : (d == 3 ? -1 : 0);
}

// ---------------------------------------------------------------------------
// Turning edges into detents.
//
// Most encoders produce four valid edges per click, some two, a few one. `steps`
// is that number. Whatever does not make a whole click yet is carried over, so a
// click that arrives in two bursts still counts once - but a half-turn that goes
// nowhere is forgotten after `idleResetMs`, otherwise stray half-clicks would
// pile up and fire a phantom click an hour later.
// ---------------------------------------------------------------------------
struct EncAccum {
  int32_t  acc        = 0;
  uint32_t lastEdgeAt = 0;

  // `edges` is the net valid edge count since the last call. Returns whole
  // detents, signed, truncating toward zero (so -5 edges at 4/click is -1, with
  // -1 carried, not -2).
  int feed(int32_t edges, uint32_t now, int steps, uint32_t idleResetMs) {
    if (edges) { acc += edges; lastEdgeAt = now; }
    else if (acc != 0 && (uint32_t)(now - lastEdgeAt) > idleResetMs) acc = 0;
    const int whole = acc / steps;
    acc -= whole * steps;
    return whole;
  }
};

// ---------------------------------------------------------------------------
// The push switch: debounce it, then say whether it was a click or a long press.
//
//   click  fires on RELEASE, and only if the press never went long
//   long   fires once, WHILE STILL HELD, the moment it passes `longMs`
//          (the release that follows is then swallowed)
//
// A switch that is already down when this starts - held at power-on, or its wire
// shorted to ground - is ignored until it has been seen released once, so a
// wiring fault cannot masquerade as a press-and-hold at every boot.
// ---------------------------------------------------------------------------
enum SwEvent : uint8_t { SW_NONE, SW_CLICK, SW_LONG };

struct SwDebounce {
  bool     armed     = false;
  bool     lastLevel = true;       // true = released (the pin is pulled up)
  bool     stable    = true;
  bool     longFired = false;
  uint32_t changedAt = 0;
  uint32_t pressedAt = 0;

  SwEvent update(bool level, uint32_t now, uint32_t debounceMs, uint32_t longMs) {
    if (!armed) {
      if (level) { armed = true; lastLevel = stable = true; }
      return SW_NONE;
    }

    if (level != lastLevel) { lastLevel = level; changedAt = now; }

    SwEvent ev = SW_NONE;
    if (level != stable && (uint32_t)(now - changedAt) >= debounceMs) {
      stable = level;
      if (!stable) { pressedAt = now; longFired = false; }
      else if (!longFired) ev = SW_CLICK;
    }
    if (!stable && !longFired && (uint32_t)(now - pressedAt) >= longMs) {
      longFired = true;
      ev = SW_LONG;
    }
    return ev;
  }
};
