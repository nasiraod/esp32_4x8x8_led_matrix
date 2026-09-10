#include "blesrv.h"
#include "config.h"

#if !ENABLE_BLE
namespace Ble {
void begin() {}
bool start(bool) { return false; }
void tick() {}
bool connected() { return false; }
bool active() { return false; }
String address() { return String("n/a"); }
bool advertising() { return false; }
bool setAdvertising(bool) { return false; }
}  // namespace Ble
#else

#include "commands.h"
#include <NimBLEDevice.h>
#include <esp_bt.h>

namespace Ble {

static NimBLECharacteristic *txChar       = nullptr;
static NimBLEServer         *srv          = nullptr;
static volatile bool         g_connected  = false;
static volatile bool         g_restartAdv = false;
static bool                  g_active     = false;

// Writes arrive on the NimBLE host task, not loop(). Buffer them and run the
// parser from tick() on the main task, so the display is only ever touched from
// one context.
//
// A fixed buffer under a mutex, never a String under a portMUX spinlock: a
// spinlock disables interrupts and String growth can malloc, which must not
// happen in that state.
static char              rxBuf[512];
static size_t            rxLen = 0;
static SemaphoreHandle_t rxMux = nullptr;

class ServerCB : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer *, NimBLEConnInfo &) override {
    g_connected = true;
  }
  void onDisconnect(NimBLEServer *, NimBLEConnInfo &, int) override {
    g_connected  = false;
    g_restartAdv = true;
  }
};

class RxCB : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic *c, NimBLEConnInfo &) override {
    const NimBLEAttValue v = c->getValue();   // getAttVal() is protected in 2.x
    if (v.length() == 0 || rxMux == nullptr) return;
    if (xSemaphoreTake(rxMux, pdMS_TO_TICKS(20)) != pdTRUE) return;
    size_t n = v.length();
    if (rxLen + n > sizeof(rxBuf) - 1) n = sizeof(rxBuf) - 1 - rxLen;
    if (n) {
      memcpy(rxBuf + rxLen, v.c_str(), n);
      rxLen += n;
      rxBuf[rxLen] = 0;
    }
    xSemaphoreGive(rxMux);
  }
};

// Deferred on purpose. BLE hung rev-0 silicon within seconds, and a stack
// that wedges during setup() takes OTA down with it - leaving only the
// BOOT/EN button dance to recover. Starting it from a command instead means
// a hang is always one power cycle away from a healthy board, because
// nothing here is persisted.
void begin() {
#if BLE_AUTOSTART
  start(false);          // start() forces modem sleep off on rev-0 silicon
#else
  Serial.println(F("[ble] autostart off - use 'diag ble on' to start"));
#endif
}

bool start(bool disableModemSleep) {
  if (g_active) return false;

  // BT modem sleep is switched OFF by default here, and that is the single
  // thing that makes BLE usable on rev-0 silicon.
  //
  // Errata [CPU-3.5] - v0.0 only, fixed in v1.0 - hard-hangs the CPU on a
  // direct clock frequency switch. Modem sleep (mode ORIG, LPCLK = main XTAL)
  // drops to the low-power clock between BLE events and back again, so while
  // advertising it performs many such switches per second. Measured on the
  // rev-0 board at the stock 240 MHz, WiFi + BLE together, panel attached:
  //
  //     modem sleep on   died after 109s, then 82s (TG1WDT, stuck in Net::tick)
  //     modem sleep off  1094s, 0 resets, 0 stalls, incl. real BLE connections
  //
  // This is the ONLY rev-0 accommodation in the tree: the clock stays at the
  // stock 240 MHz, so one binary serves both boards.
  //
  // WiFi never provoked it because netmgr.cpp already calls
  // WiFi.setSleep(false) - the same workaround, applied to the other radio.
  // The cost is idle current, which does not matter on a mains-powered panel.
  const int rev = ESP.getChipRevision();
  if (rev < 1) disableModemSleep = true;
  rxMux = xSemaphoreCreateMutex();

  Serial.print(F("[ble] init... "));
  Serial.flush();                       // get this out BEFORE the stack starts,
                                        // in case init is what wedges things
  NimBLEDevice::init(BLE_DEVICE_NAME);
  NimBLEDevice::setPower(3);            // modest TX power; range is a room

  srv = NimBLEDevice::createServer();
  srv->setCallbacks(new ServerCB());

  NimBLEService *svc = srv->createService(BLE_SERVICE_UUID);

  // NimBLE creates the CCCD for NOTIFY automatically - no explicit 2902.
  txChar = svc->createCharacteristic(BLE_CHAR_TX_UUID, NIMBLE_PROPERTY::NOTIFY);

  NimBLECharacteristic *rx = svc->createCharacteristic(
      BLE_CHAR_RX_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
  rx->setCallbacks(new RxCB());

  // NimBLE 2.x starts services with the server; svc->start() is a deprecated
  // no-op and is deliberately omitted.

  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  adv->addServiceUUID(BLE_SERVICE_UUID);
  // setName() is required. NimBLEDevice::init() only sets the GAP device
  // name; NimBLE 2.x does NOT copy it into the advertising payload, so
  // without this the panel advertises unnamed and most scanner apps either
  // hide it or bury it among the other unnamed devices.
  //
  // Budget is 31 bytes: flags 3 + 128-bit service UUID 18 + "LEDPanel" 10 =
  // 31 exactly. Scan response stays enabled so a longer name can spill into
  // it rather than being silently dropped.
  adv->setName(BLE_DEVICE_NAME);
  adv->enableScanResponse(true);
  adv->start();

  g_active = true;
  Serial.print(F("advertising as '"));
  Serial.print(BLE_DEVICE_NAME);
  Serial.print(F("' addr="));
  Serial.println(NimBLEDevice::getAddress().toString().c_str());

  // The hypothesis under test: BT modem sleep switches the CPU clock at
  // runtime, and errata CPU-3.5 says rev-0 silicon crashes on some of those
  // switches. Disabling it removes the switching without removing BLE.
  if (disableModemSleep) {
    const esp_err_t e = esp_bt_sleep_disable();
    Serial.printf("[ble] esp_bt_sleep_disable -> %d (0=OK)\n", (int)e);
  }
  return true;
}

String address() {
  if (!g_active) return String("n/a");
  return String(NimBLEDevice::getAddress().toString().c_str());
}

bool advertising() {
  if (!g_active) return false;
  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  return adv && adv->isAdvertising();
}

// Start/stop advertising only - the controller stays initialised.
//
// Deliberately NOT a full NimBLEDevice::deinit(): tearing the stack down and
// bringing it back up is exactly the kind of thing that used to wedge this
// board, and none of that path is tested here. Stopping the advert hides the
// panel from scanners and drops nothing that is already connected, which is
// what "off" is actually wanted for.
bool setAdvertising(bool on) {
  if (!g_active) return false;
  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  if (!adv) return false;
  return on ? adv->start() : adv->stop();
}

void tick() {
  if (!g_active) return;

  if (g_restartAdv) {
    g_restartAdv = false;
    NimBLEDevice::getAdvertising()->start();
  }

  String in;
  if (rxLen && rxMux && xSemaphoreTake(rxMux, pdMS_TO_TICKS(20)) == pdTRUE) {
    in       = String(rxBuf);          // allocation happens on the main task
    rxLen    = 0;
    rxBuf[0] = 0;
    xSemaphoreGive(rxMux);
  }
  if (in.isEmpty()) return;

  // Terminal apps may or may not append a newline; treat each write as a
  // command, splitting on newlines where present.
  int start = 0;
  while (start < (int)in.length()) {
    int    nl   = in.indexOf('\n', start);
    String line = (nl < 0) ? in.substring(start) : in.substring(start, nl);
    line.trim();
    if (line.length()) {
      const String reply = Cmd::handle(line);
      if (reply.length() && txChar && g_connected)
        txChar->notify((const uint8_t *)reply.c_str(), reply.length());
    }
    if (nl < 0) break;
    start = nl + 1;
  }
}

bool connected() { return g_connected; }
bool active()    { return g_active; }

}  // namespace Ble
#endif  // ENABLE_BLE
