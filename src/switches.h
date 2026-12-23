#pragma once
#include <Arduino.h>

// ---------------------------------------------------------------------------
// The six front-panel switches on board 2, as a way to drive the panel instead of
// the rotary knob. Build with -DENABLE_SWITCHES=1 (and usually -DENABLE_ENCODER=0)
// to use them; the wall panel, which has the encoder, builds without.
//
// Each switch has a ROLE:
//   mode    press = next menu item (a clockwise turn of the knob: opens the menu
//           when idle); long press = previous item
//   enter   press = click of the knob; long press = long press of the knob
//           (cancel / reset), so the whole menu in knobui.h works unchanged
//   slot1-4 press and long press each run a stored command line (several can be
//           chained with ';'), e.g.  bright up   or   mode stopwatch; sw toggle
//   off     does nothing
//
// Roles and slot commands are set with the `btn` command and persist in NVS.
// Slot commands run exactly like network commands, so nothing destructive
// (reboot, wifi ...) can be put on a switch.
//
// A switch is identified by its symbol (sun tree wheel mountains sailboat waves)
// or by its schematic name (sw1..sw6); see AGENTS.md for the pin of each.
// ---------------------------------------------------------------------------
namespace Switches {

void begin();
void tick();

// The `btn` command (everything after the verb). One reply line.
String command(const String &rest);

// The switch setup as a JSON object for /api/status, or "null" in a build with no
// switches (the page then hides its Buttons card):
//   {"sw":["sun",...],"role":["slot1",...],"press":["bright up",...],"long":[...]}
// `sw` and `role` are per switch (SW1..SW6); `press` and `long` are per slot 1-4.
String json();

}  // namespace Switches
