#pragma once
#include <Arduino.h>

// ---------------------------------------------------------------------------
// BLE control surface - Nordic UART Service, on NimBLE.
//
// Understood by nRF Connect, Serial Bluetooth Terminal and most generic BLE
// terminal apps. Commands go through the same parser as TCP and serial, so all
// three behave identically.
//
// This is a retry: BLE hung the previous board (rev 0 silicon) even with WiFi
// disabled. Build with -DENABLE_BLE=0 to remove it again.
// ---------------------------------------------------------------------------

namespace Ble {

void begin();          // deferred: does NOT start the stack (see diag ble on)
bool start(bool disableModemSleep);   // actually brings BLE up, on demand
void tick();
bool connected();
bool active();     // true once the stack has actually started

}  // namespace Ble
