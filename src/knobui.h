#pragma once
#include <Arduino.h>

// ---------------------------------------------------------------------------
// What the rotary knob DOES. Separate from encoder.cpp, which only turns pin
// wiggles into three events, so this can be driven identically from the real
// knob and from the `knob` command - that is how it is tested without hardware.
//
//   Idle (nothing on screen but the current mode)
//     turn      open the menu
//     click     clock      -> stopwatch, started from zero (or just shown, if
//                             one is already running - never resets a timing)
//               stopwatch  -> start / stop
//               timer      -> start / stop (a finished timer restarts)
//               text       -> nothing
//     long      stopwatch / timer -> reset; if already reset, back to the clock
//               text              -> back to the clock
//
//   Menu      CLOCK  WATCH  TIMER  TEXT  BRIGHT  STYLE  OFF
//     turn      move through the list
//     click     CLOCK/WATCH/TEXT switch mode; OFF blanks the panel;
//               TIMER/BRIGHT/STYLE open an adjuster
//     long      cancel
//     5s idle   cancel
//
//   Adjusters (BRIGHT, STYLE, TIMER)
//     turn      change the value
//     click     keep it       5s idle  keep it      long  cancel (undo)
//
// While the panel is blanked, the first input only wakes it and does nothing
// else, so a bump in the dark never fires an action you cannot see.
// ---------------------------------------------------------------------------

namespace KnobUi {

void begin();
void tick();                 // inactivity timeouts - call every loop

void rotate(int detents);    // + clockwise, - counter-clockwise
void click();
void longPress();

const char *stateName();     // "idle" | "menu" | "bright" | "style" | "timer"
String      describe();      // state plus what is on screen, no spaces: "menu:WATCH"

}  // namespace KnobUi
