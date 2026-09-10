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

void   begin();                        // starts BLE unless BLE_AUTOSTART is 0
bool   start(bool disableModemSleep);  // bring BLE up on demand
void   tick();
bool   connected();
bool   active();                       // true once the stack has started
String address();                      // advertised address, read from the stack
bool   advertising();                  // currently broadcasting?
bool   setAdvertising(bool on);        // start/stop advertising (stack stays up)

}  // namespace Ble
