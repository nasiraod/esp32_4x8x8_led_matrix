#pragma once
#include <Arduino.h>

// The six front-panel switches on board 2 (SW1..SW6, each a 10k pull-up to 3V3
// with the switch pulling the line to GND). Only the identification test exists
// so far: `diag buttons start` walks through the six symbols, showing each on
// the panel, and records which GPIO changed when the person pressed it.
namespace Buttons {

void tick();                       // call every loop; does nothing unless a test runs

// arg: "" / "status" (report), "start", "stop". Returns one reply line.
String diag(const String &arg);

}  // namespace Buttons
