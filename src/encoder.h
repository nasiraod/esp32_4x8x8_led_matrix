#pragma once
#include <Arduino.h>

// ---------------------------------------------------------------------------
// The physical knob: turns pin activity into rotate / click / long-press events
// for KnobUi. Nothing here decides what those events MEAN.
//
// Rotation is decoded in a GPIO interrupt (a hand-turned encoder can change
// state faster than the main loop is guaranteed to look, and the loop does stall
// for a few milliseconds whenever a setting is written to flash). The switch is
// polled and debounced in tick() - a press lasts tens of milliseconds, so there
// is nothing to gain from an interrupt there.
//
// Build with -DENABLE_ENCODER=0 to remove it. KnobUi stays, so the `knob`
// command can still drive the interface with no hardware attached.
// ---------------------------------------------------------------------------

namespace Encoder {

void begin();
void tick();

// Encoders differ, and neither can be known until one is wired up, so both are
// runtime settings (persisted) rather than constants.
//
// Edges per detent: most have 4 (one full Gray-code cycle per click); some have
// 2 or 1. Wrong value = one click needs two turns (value too big) or one turn
// registers two clicks (too small).
void    setStepsPerDetent(uint8_t n);    // 1, 2 or 4
uint8_t stepsPerDetent();

// Swap the sense of rotation instead of re-soldering CLK and DT.
void setReverse(bool r);
bool reverse();

// For `knob` bring-up: confirm the wiring is alive before debugging behaviour.
int32_t  detents();       // net clicks since boot, after steps/reverse (CW positive)
uint32_t edgeCount();     // pin-change interrupts since boot, noise included
bool     switchDown();    // instantaneous switch level

}  // namespace Encoder
