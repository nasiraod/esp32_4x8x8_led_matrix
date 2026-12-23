#pragma once
#include <Arduino.h>

// Board 2's six front-panel switches (SW1..SW6, each a 10k pull-up to 3V3 with the
// switch pulling the line to GND). Today this module only holds two diagnostics
// (identify which GPIO is which symbol; measure bounce). They are compiled out
// unless ENABLE_BUTTON_DIAG is 1 in config.h; see the long comment at the top of
// buttons.cpp. With them out, tick() does nothing and diag() reports that.
namespace Buttons {

void tick();                       // call every loop; does nothing unless a test runs

// arg: "" / "status", "start", "stop", "bounce", "bounce stop". One reply line.
String diag(const String &arg);

}  // namespace Buttons
