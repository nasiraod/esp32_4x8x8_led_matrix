#pragma once
#include <Arduino.h>

namespace Cmd {

// Where a command came from. Anything that arrives over a network - HTTP, TCP,
// BLE - is unauthenticated, so it gets the restricted set: the commands that
// reboot the board, change or forget its WiFi, or deliberately hang it stay
// serial-only (docs/REMOTE-CONTROL.md, "no destructive commands"). The default is
// the restricted one, so a new caller has to ask for the trusted one by name.
enum Source : uint8_t { SRC_NET, SRC_SERIAL };

// Parses one command line and returns a single-line reply. Shared by every
// control surface, so they all behave identically apart from that restriction.
String handle(const String &line, Source src = SRC_NET);

}  // namespace Cmd
