#include "otamgr.h"
#include "config.h"
#include "display_mgr.h"
#include "netmgr.h"
#include <WiFi.h>
#include <ArduinoOTA.h>
#include <Preferences.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_system.h>
#include "esp_task_wdt.h"

namespace Ota {

static Preferences prefs;
static bool     g_begun    = false;   // ArduinoOTA started (needs WiFi)
static bool     g_active   = false;   // an update is being written
static bool     g_trusted  = false;   // this image has survived OTA_TRUST_MS
static uint32_t g_bootAt   = 0;
static int      g_lastPct  = -1;

// Display state to put back if an update fails (a success reboots anyway).
static TextFont   g_saveFont;
static ScrollPref g_saveScroll;
static DispMode   g_saveMode;
static String     g_saveMsg;
static bool       g_saveMsgSet;
static uint16_t   g_saveFlash;
static bool       g_saveScreen;
static time_t     g_saveWake;

// ---------------------------------------------------------------------------

static void showPct(unsigned pct) {
  if ((int)pct == g_lastPct) return;            // only redraw on a real change
  g_lastPct = (int)pct;

  char buf[16];
  snprintf(buf, sizeof(buf), "OTA %u%%", pct);
  Display::setMessage(buf);
  Display::tick();                              // paint it now, not next loop
  esp_task_wdt_reset();                         // flash writes block for a while
}

// A freshly written image is not trusted until it has run for OTA_TRUST_MS.
// The marker is set before rebooting into it, along with the label of the
// partition it went into and a boot-attempt counter.
//
// Recording the label matters: without it, rollback used
// esp_ota_get_next_update_partition() blindly, which always points at the
// opposite slot to whatever is running - so if anything had already sent us
// back to the old image, it would send us forward into the crashed one.
static void armPending() {
  const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);
  prefs.putUChar("pending", 1);
  prefs.putUChar("tries", 0);
  prefs.putString("pendlbl", next ? next->label : "");
}

static void clearPending(const char *why) {
  if (!prefs.getUChar("pending", 0)) return;
  prefs.putUChar("pending", 0);
  prefs.putUChar("tries", 0);
  prefs.remove("pendlbl");
  if (why) Serial.printf("[ota] %s\n", why);
}

// Boot-time rollback. If the marker is still set, the previous boot never
// reached the trust point.
//
// Only roll back when the reset reason says something went wrong - a person
// power-cycling the panel 10s after a good update should not trigger it.
static void rollbackIfNeeded() {
  if (!prefs.getUChar("pending", 0)) return;

  // Only judge the image we actually booted into. If we are running anything
  // other than the slot the update went to, the pending image is not what is
  // executing and rolling "back" would mean jumping into it.
  const esp_partition_t *run = esp_ota_get_running_partition();
  const String pend = prefs.getString("pendlbl", "");
  if (run && pend.length() && pend != run->label) {
    // The bootloader reverted the new image on its own. That happens when the
    // image hung before initArduino() could mark it valid - so it stayed in
    // PENDING_VERIFY and the bootloader chose the old slot on the next boot.
    //
    // On this rev-0 board that is a ~24% transient (4 hangs in 17 measured
    // boots), not evidence of a bad image, so give it another go rather than
    // discarding a perfectly good upload. esp_ota_set_boot_partition() writes
    // a fresh ota_select entry in the NEW state, which clears the ABORTED
    // marking the bootloader left behind.
    const uint8_t tries = prefs.getUChar("tries", 0) + 1;
    if (tries < OTA_BOOT_TRIES) {
      const esp_partition_t *want = esp_partition_find_first(
          ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, pend.c_str());
      if (want && esp_ota_set_boot_partition(want) == ESP_OK) {
        prefs.putUChar("tries", tries);
        Serial.printf("[ota] bootloader reverted the new image - retry %u of %u\n",
                      (unsigned)tries, (unsigned)OTA_BOOT_TRIES);
        Serial.flush();
        delay(200);
        ESP.restart();
      }
    }
    clearPending("new image failed every boot attempt - keeping the old one");
    return;
  }

  const esp_reset_reason_t r = esp_reset_reason();
  const bool crashed = (r == ESP_RST_PANIC) || (r == ESP_RST_INT_WDT) ||
                       (r == ESP_RST_TASK_WDT) || (r == ESP_RST_WDT) ||
                       (r == ESP_RST_BROWNOUT);

  if (!crashed) {
    Serial.printf("[ota] pending image, reset reason=%d looks deliberate - keeping it\n", (int)r);
    return;                                     // stay pending, keep counting
  }

  // Not every crash means a bad image. This panel's rev-0 board hangs on
  // roughly 24% of boots (4 of 17 measured) and comes back on the retry, so
  // condemning an image after one watchdog reset rejected good firmware about
  // one upload in four. Give it OTA_BOOT_TRIES attempts before giving up.
  const uint8_t tries = prefs.getUChar("tries", 0) + 1;
  if (tries < OTA_BOOT_TRIES) {
    prefs.putUChar("tries", tries);
    Serial.printf("[ota] boot %u of %u failed (reason=%d) - retrying this image\n",
                  (unsigned)tries, (unsigned)OTA_BOOT_TRIES, (int)r);
    return;                                     // carry on booting; if it hangs
  }                                             // again we land back here

  const esp_partition_t *other = esp_ota_get_next_update_partition(NULL);
  if (other && esp_ota_set_boot_partition(other) == ESP_OK) {
    clearPending(NULL);
    Serial.printf("[ota] image failed %u boots (reason=%d) - rolling back to %s\n",
                  (unsigned)tries, (int)r, other->label);
    Serial.flush();
    delay(200);
    ESP.restart();
  } else {
    clearPending("crash after update, but no valid previous image");
  }
}

// ---------------------------------------------------------------------------

void uploadBegin() {
  if (g_active) return;
  g_active  = true;
  g_lastPct = -1;
  Serial.println(F("[ota] update starting"));

  // Nothing is written to flash from here on, so what the update paints can never
  // become the saved mode or message - whether it succeeds, fails or loses power.
  Display::holdSaves(true);
  Display::cancelAlert();                       // first, so flashSpeed() is the saved one

  g_saveFont   = Display::textFont();
  g_saveScroll = Display::scroll();
  g_saveMode   = Display::mode();
  g_saveMsg    = Display::message();
  g_saveMsgSet = Display::messageWasSet();
  g_saveFlash  = Display::flashSpeed();
  g_saveScreen = Display::screen();
  g_saveWake   = Display::wakeEpoch();

  Display::setScreen(true);                     // so progress is visible
  Display::setMode(MODE_TEXT);
  Display::clearFlash();                        // a blink would hide "OTA nn%" mid-flash

  // In the narrow font the whole label always fits. Scrolling is forced off: the
  // string changes every percent, each rebuild would restart a scroll from
  // off-screen, and it would never be seen at all.
  Display::setTextFont(FONT_NARROW);
  Display::setScroll(SCROLL_OFF);

  showPct(0);
}

void uploadProgress(size_t done, size_t total) {
  esp_task_wdt_reset();                         // even for a body we are ignoring
  if (!g_active) return;
  if (total) showPct((unsigned)((done * 100) / total));
}

// Put the display back as it was before uploadBegin().
static void restoreDisplay() {
  Display::setTextFont(g_saveFont);
  Display::setScroll(g_saveScroll);
  Display::setMode(g_saveMode);
  Display::restoreMessage(g_saveMsg, g_saveMsgSet);
  Display::setFlash(g_saveFlash);
  if (!g_saveScreen) {
    if (g_saveWake) Display::screenOffUntil(g_saveWake);
    else            Display::setScreen(false);
  }
  Display::holdSaves(false);
}

void uploadEnd(bool ok) {
  // The HTTP and ArduinoOTA paths both report failure for an upload that never
  // started (wrong password). That must not touch the display at all.
  if (!g_active) return;
  g_active = false;
  Serial.printf("[ota] update %s\n", ok ? "succeeded" : "FAILED");

  if (ok) {
    Display::setMessage("OTA OK");              // saves stay held until the reboot
    Display::tick();
    armPending();                               // trust it only once it runs
  } else {
    restoreDisplay();
    Display::showAlert("OTA ERR", 5000);        // transient: reverts by itself
  }
}

bool inProgress() { return g_active; }

// ---------------------------------------------------------------------------

void begin() {
  prefs.begin("ota", false);
  g_bootAt = millis();

  const esp_partition_t *run = esp_ota_get_running_partition();
  Serial.printf("[ota] running from %s\n", run ? run->label : "?");

  rollbackIfNeeded();
}

static void startArduinoOTA() {
  ArduinoOTA.setHostname(Net::hostname());
  ArduinoOTA.setPassword(OTA_PASSWORD);

  ArduinoOTA.onStart([]() { uploadBegin(); });
  ArduinoOTA.onProgress([](unsigned int done, unsigned int total) {
    uploadProgress(done, total);
  });
  ArduinoOTA.onEnd([]() { uploadEnd(true); });
  ArduinoOTA.onError([](ota_error_t) { uploadEnd(false); });

  ArduinoOTA.begin();
  Serial.printf("[ota] ArduinoOTA ready on %s.local:3232\n", Net::hostname());
}

void tick() {
  if (!g_begun && WiFi.status() == WL_CONNECTED) {
    startArduinoOTA();
    g_begun = true;
  }
  if (g_begun) ArduinoOTA.handle();

  // Survived long enough: clear the marker and cancel any bootloader rollback.
  if (!g_trusted && (millis() - g_bootAt) > OTA_TRUST_MS) {
    g_trusted = true;
    clearPending("image survived - marked good");
    // Redundant in practice: the Arduino core marks a PENDING_VERIFY image
    // valid during initArduino(), because the weak verifyRollbackLater()
    // returns false. Kept so this still does the right thing if that hook is
    // ever overridden. It does NOT touch the task watchdog.
    esp_ota_mark_app_valid_cancel_rollback();
  }
}

}  // namespace Ota
