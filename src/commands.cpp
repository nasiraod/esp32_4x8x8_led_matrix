#include "commands.h"
#include "config.h"
#include "display_mgr.h"
#include "netmgr.h"
#include "sleepsched.h"
#include "icons.h"
#include "buildinfo.h"
#include <esp_chip_info.h>
#include "blesrv.h"
#include "encoder.h"
#include "knobui.h"
#include "buttons.h"
#include "switches.h"
#include "specparse.h"
#include <time.h>

namespace Cmd {

// Splits "verb rest-of-line" - the remainder is kept intact so that message
// text and strftime formats may contain spaces.
static void splitRaw(const String &in, String &head, String &rest) {
  const int sp = in.indexOf(' ');
  if (sp < 0) { head = in; rest = ""; }
  else        { head = in.substring(0, sp); rest = in.substring(sp + 1); rest.trim(); }
}

static void split(const String &in, String &verb, String &rest) {
  splitRaw(in, verb, rest);
  verb.toLowerCase();   // keywords only - never use this where case matters
}

// "90" = seconds, and "5m" / "1h30m" / "2m30s" / "MM:SS" all work.
// Returns milliseconds, or 0 if it cannot be parsed.
static uint32_t parseDuration(const String &in) {
  String v = in; v.trim(); v.toLowerCase();
  if (v.isEmpty()) return 0;

  if (v.indexOf(':') > 0) {                    // MM:SS
    const int c = v.indexOf(':');
    const long m = v.substring(0, c).toInt();
    const long sec = v.substring(c + 1).toInt();
    if (m < 0 || sec < 0 || sec > 59) return 0;
    return (uint32_t)((m * 60 + sec) * 1000L);
  }

  bool sawUnit = false;
  uint32_t total = 0;
  long num = 0;
  bool sawDigit = false;
  for (size_t i = 0; i < v.length(); i++) {
    const char c = v[i];
    if (c >= '0' && c <= '9') { num = num * 10 + (c - '0'); sawDigit = true; continue; }
    long mult = 0;
    if      (c == 'h') mult = 3600;
    else if (c == 'm') mult = 60;
    else if (c == 's') mult = 1;
    else return 0;                             // unexpected character
    if (!sawDigit) return 0;
    total += (uint32_t)(num * mult * 1000L);
    num = 0; sawDigit = false; sawUnit = true;
  }
  if (sawDigit) total += (uint32_t)(num * (sawUnit ? 1L : 1L) * 1000L);  // trailing = seconds
  return total;
}

// A bare non-negative integer, e.g. a flash speed in ms - never a duration
// suffix like "s"/"m"/"h", so it cannot be confused with parseDuration()'s
// input even if someone's message starts with a plain number.
static bool isPlainInt(const String &s) {
  if (s.isEmpty()) return false;
  for (size_t i = 0; i < s.length(); i++) if (!isDigit(s[i])) return false;
  return true;
}

static String fmtDuration(uint32_t ms) {
  const uint32_t sec = ms / 1000;
  char b[24];
  if (sec >= 3600) snprintf(b, sizeof(b), "%luh%02lum",
                            (unsigned long)(sec / 3600), (unsigned long)((sec % 3600) / 60));
  else if (sec >= 60) snprintf(b, sizeof(b), "%lum%02lus",
                               (unsigned long)(sec / 60), (unsigned long)(sec % 60));
  else snprintf(b, sizeof(b), "%lus", (unsigned long)sec);
  return String(b);
}

static bool clockSynced() { return time(nullptr) >= 100000; }

static String fmtLocal(time_t t) {
  struct tm tmv;
  localtime_r(&t, &tmv);
  char b[24];
  strftime(b, sizeof(b), "%Y-%m-%d %H:%M", &tmv);
  return String(b);
}

// The one status line docs/REMOTE-CONTROL.md defines, for `status` and a bare
// `screen`. The full dump this device used to print as `status` is now `info`.
static String specStatus() {
  const time_t now = time(nullptr);
  String s = "OK screen=";
  s += Display::screen() ? "on" : "off";
  s += " wake=";  s += (unsigned long)Display::wakeEpoch();
  s += " sleep="; s += Sleep::enabled() ? Sleep::window() : String("off");
  s += " time=";  s += (unsigned long)(now >= 100000 ? now : 0);
  s += " up=";    s += (unsigned long)(millis() / 1000UL);
  s += "s";
  return s;
}

static String statusLine() {
  String s;
  s += "mode=";    s += Display::modeName();
  s += " align=";  s += Display::justifyName();
  s += " scroll="; s += Display::scrollName();
  s += "(";        s += Display::scrollingNow() ? "scrolling" : "static";
  s += ") cols=";  s += Display::messageColumns();
  s += "/";        s += PANEL_COLUMNS;
  s += " speed=";  s += Display::speed();
  s += " bright="; s += Display::intensity();
  s += " font=";  s += Display::textFontName();
  s += " clock="; s += Display::clockStyleName();
  s += "/";       s += Display::clockFontName();
  s += " hw=";     s += Display::hwType();
  s += " screen="; s += Display::screen() ? "on" : "off";
  s += " sleep=";  s += Sleep::describe();
  s += " flip=";   s += Display::flip() ? "on" : "off";
  s += " mirror="; s += Display::mirror() ? "on" : "off";
  s += " timer=";   s += fmtDuration(Display::timerRemainingMs());
  s += Display::timerRunning() ? "/run" : "/stop";
  s += " sw=";      s += Display::swRunning() ? "run" : "stop";
  s += "/";         s += Display::swElapsedMs();
  s += "ms wifi=";  s += Net::stateName();
  s += " ip=";      s += Net::ip();
  s += " ssid=";    s += Net::ssid().isEmpty() ? String("(none)") : Net::ssid();
  s += " ble=";     s += Ble::active() ? (Ble::connected() ? "connected" : "advertising") : "off";
  s += " alert=";   s += Display::alertActive()
                         ? (fmtDuration(Display::alertRemainingMs()) + " left") : "off";
  s += " flash=";   s += Display::flashing() ? (String(Display::flashSpeed()) + "ms") : "off";
  s += " build=";   s += buildId();
  return s;
}

static String helpText() {
  return F(
    "commands: "
    "text <msg> | mode [text|stopwatch|timer|clock] | "
    "alert <time> [flash <speed-ms>] <msg>|off | flash <speed-ms> <msg>|off | "
    "ble [on|off] | knob [cw|ccw|click|long|steps 1|2|4|reverse on|off] | "
    "scroll on|off|auto | align left|center|right | font normal|narrow | "
    "speed <ms> | bright <0-15>|up|down|floor [<5-100> [hz]] | btn [role <switch> <role>|slot <1-4> press|long <cmd>|reset] | "
    "screen [on|off|toggle|off for <duration>|off until <HH:MM>] | sleep [<HH:MM> <HH:MM> [dim]|off] | "
    "flip on|off | mirror on|off | hw <0-7> | "
    "sw start|stop|toggle|reset | timer <5m|90s|MM:SS>|start|stop|reset | "
    "clock hmbar|hmblink|ms|hms|custom|font stock|big | "
    "tz <posix> | "
    "wifi status|set <ssid> [pass]|clear|portal | icons | build | status | info | reboot (serial only)");
}

String handle(const String &raw, Source src) {
  String line = raw;
  line.trim();
  if (line.isEmpty()) return "";

  String verb, rest;
  split(line, verb, rest);

  if (verb == "help" || verb == "?") return helpText();
  if (verb == "build" || verb == "version") return String("build ") + buildId();

  // Icons are written inline in message text, e.g. `text {bell} Laundry done`.
  if (verb == "icons") {
    String s2 = "icons: ";
    for (size_t i = 0; i < ICON_COUNT; i++) {
      if (i) s2 += " ";
      s2 += ICON_TABLE[i].name;
      if (ICON_TABLE[i].frames > 1) s2 += "*";
    }
    s2 += "  |  {name} still, {name*} animated";
    return s2;
  }
  if (verb == "status")              return specStatus();
  if (verb == "info")                return statusLine();     // the full dump

  if (verb == "text") {
    if (rest.isEmpty()) return "ERR text needs a message";
    Display::clearFlash();         // plain text means plain text, not still-blinking
    Display::setMessage(rest);
    Display::setMode(MODE_TEXT);
    return "OK text";
  }

  // Temporary message that reverts to whatever was showing before it, once
  // <time> elapses. The underlying mode is never actually switched away (see
  // Display::showAlert) - a clock keeps time and a stopwatch keeps counting
  // underneath, and nothing about the alert text is ever persisted, so a
  // reset mid-alert cannot leave it stuck on screen.
  //
  // "flash <speed-ms>" is an optional clause recognised right after <time>.
  // It needs the literal word "flash" because <time> and <speed-ms> are both
  // bare numbers and the message can legitimately start with one too (e.g.
  // "alert 10s 42 is the answer") - a pure positional "2 numbers then the
  // message" grammar cannot tell that apart from the flashing form. The one
  // case this still cannot distinguish is a message that is ITSELF meant to
  // start with the literal words "flash <number>" - vanishingly rare, and it
  // only costs that message an unwanted blink, not a parse error.
  if (verb == "alert") {
    if (rest.isEmpty() || rest.equalsIgnoreCase("status"))
      return Display::alertActive()
          ? String("alert ") + fmtDuration(Display::alertRemainingMs()) + " left"
          : String("alert off");
    if (rest.equalsIgnoreCase("off")) {
      Display::cancelAlert();
      return "OK alert off";
    }

    String timeTok, afterTime;
    splitRaw(rest, timeTok, afterTime);
    if (timeTok.isEmpty())
      return "ERR alert <time> [flash <speed-ms>] <message>";
    const uint32_t ms = parseDuration(timeTok);
    if (ms == 0) return String("ERR alert: bad time '") + timeTok + "'";

    uint16_t flashMs = 0;
    String message = afterTime;

    String maybeFlash, afterFlash;
    splitRaw(afterTime, maybeFlash, afterFlash);
    String maybeFlashLower = maybeFlash; maybeFlashLower.toLowerCase();
    if (maybeFlashLower == "flash") {
      String speedTok, afterSpeed;
      splitRaw(afterFlash, speedTok, afterSpeed);
      if (isPlainInt(speedTok)) {
        const long v = speedTok.toInt();
        if (v < 50 || v > 5000) return "ERR alert flash speed 50-5000 ms";
        flashMs = (uint16_t)v;
        message = afterSpeed;
      }
      // else: not actually the flash clause - message stays the whole of
      // afterTime, literal "flash" included.
    }
    if (message.isEmpty())
      return "ERR alert <time> [flash <speed-ms>] <message>";

    Display::showAlert(message, ms, flashMs);
    String out = String("OK alert ") + fmtDuration(ms);
    if (flashMs) out += " flash " + String(flashMs) + "ms";
    return out;
  }

  // Permanent flashing text - same thing `text` shows, with a blink layered
  // on top. Persisted like any other text setting, unlike `alert`'s flash.
  if (verb == "flash") {
    if (rest.isEmpty() || rest.equalsIgnoreCase("status"))
      return Display::flashing()
          ? String("flash ") + Display::flashSpeed() + "ms"
          : String("flash off");
    if (rest.equalsIgnoreCase("off")) {
      Display::clearFlash();
      return "OK flash off";
    }

    String speedTok, message;
    splitRaw(rest, speedTok, message);
    if (!isPlainInt(speedTok) || message.isEmpty())
      return "ERR flash <speed-ms> <message> | off";
    const long v = speedTok.toInt();
    if (v < 50 || v > 5000) return "ERR flash speed 50-5000 ms";

    Display::setMessage(message);
    Display::setMode(MODE_TEXT);
    Display::setFlash((uint16_t)v);
    return String("OK flash ") + v + "ms";
  }

  if (verb == "mode") {
    String m = rest; m.toLowerCase();
    // Bare "mode" queries rather than errors. No "OK" prefix: nothing changed,
    // so this reads like "build" does, and a caller can use the reply directly.
    if (m.isEmpty()) return String("mode ") + Display::modeName();
    if      (m == "text")      Display::setMode(MODE_TEXT);
    else if (m == "stopwatch" || m == "sw") Display::setMode(MODE_STOPWATCH);
    else if (m == "clock" || m == "time" || m == "date") Display::setMode(MODE_CLOCK);
    else if (m == "timer") Display::setMode(MODE_TIMER);
    else return "ERR mode [text|stopwatch|timer|clock]";
    return String("OK mode ") + Display::modeName();
  }

  if (verb == "scroll") {
    String v = rest; v.toLowerCase();
    if      (v == "on")   Display::setScroll(SCROLL_ON);
    else if (v == "off")  Display::setScroll(SCROLL_OFF);
    else if (v == "auto") Display::setScroll(SCROLL_AUTO);
    else return "ERR scroll on|off|auto";
    return String("OK scroll ") + Display::scrollName();
  }

  if (verb == "font") {
    String v = rest; v.toLowerCase();
    if (v.isEmpty()) return String("font=") + Display::textFontName() +
                            " (normal|narrow; narrow is 3x8 uppercase)";
    if      (v == "normal") Display::setTextFont(FONT_NORMAL);
    else if (v == "narrow") Display::setTextFont(FONT_NARROW);
    else return "ERR font normal|narrow";
    return String("OK font ") + Display::textFontName();
  }

  if (verb == "align") {
    String v = rest; v.toLowerCase();
    if      (v == "left")   Display::setJustify(JUST_LEFT);
    else if (v == "center" || v == "centre") Display::setJustify(JUST_CENTER);
    else if (v == "right")  Display::setJustify(JUST_RIGHT);
    else return "ERR align left|center|right";
    return String("OK align ") + Display::justifyName();
  }

  // Sleep schedule - blank or dim the panel between two times of day.
  //
  // `sleep <HH:MM> <HH:MM>` is the shared spec's form. The optional third
  // argument (dim to 0-15 instead of blanking) is this device's own extension; a
  // spec-only client never sends it and never sees it in a reply.
  if (verb == "sleep") {
    String v = rest; v.toLowerCase();
    if (v.isEmpty() || v == "status") {
      if (!Sleep::enabled()) return "OK sleep off";
      String s = String("OK sleep ") + Sleep::window();
      if (Sleep::dim() >= 0) s += String(" dim=") + Sleep::dim();
      return s;
    }
    if (v == "off" || v == "disable") {
      Sleep::disable();
      return "OK sleep off";
    }

    String a, restb, b, dimStr;
    splitRaw(rest, a, restb);
    splitRaw(restb, b, dimStr);

    const int s1 = specParseClock(a.c_str());
    const int s2 = specParseClock(b.c_str());
    if (s1 < 0 || s2 < 0)
      return "ERR bad time (use HH:MM, HMM or HHMM, optional trailing h): sleep <HH:MM> <HH:MM> | off";

    int dim = -1;                       // default: blank the screen
    if (dimStr.length()) {
      dim = dimStr.toInt();
      if (dim < 0 || dim > 15) return "ERR dim must be 0-15";
    }
    if (!Sleep::set(s1, s2, dim)) return "ERR start and end must differ";
    String s = String("OK sleep ") + Sleep::window();
    if (dim >= 0) s += String(" dim=") + dim;
    return s;
  }

  // `screen` follows docs/REMOTE-CONTROL.md. "Off" is the MAX7219's shutdown
  // register: the light and nothing else, so brightness is exactly what it was
  // when it comes back. A failed command never changes anything - everything is
  // parsed and checked before the screen is touched.
  if (verb == "screen" || verb == "display") {
    String sub, arg;
    splitRaw(rest, sub, arg);
    sub.toLowerCase();

    if (sub.isEmpty() || sub == "status") return specStatus();

    if (!arg.isEmpty() && sub != "off")
      return "ERR screen [on|off|toggle|off for <duration>|off until <HH:MM>]";

    if (sub == "on")     { Display::setScreen(true);  return "OK screen on"; }
    if (sub == "toggle") {
      Display::setScreen(!Display::screen());
      return String("OK screen ") + (Display::screen() ? "on" : "off");
    }

    if (sub == "off") {
      if (arg.isEmpty()) { Display::setScreen(false); return "OK screen off"; }

      String kw, val;
      splitRaw(arg, kw, val);
      kw.toLowerCase();

      time_t wake = 0;
      if (kw == "for") {
        const uint32_t secs = specParseDuration(val.c_str());
        if (!secs)
          return "ERR bad duration (use 45, 2:30, 1h30m or 90s; 1 second to 24 hours)";
        if (!clockSynced()) return "ERR clock not synced yet";
        wake = time(nullptr) + (time_t)secs;

      } else if (kw == "until") {
        const int m = specParseClock(val.c_str());
        if (m < 0) return "ERR bad time (use HH:MM, HMM or HHMM, optional trailing h)";
        if (!clockSynced()) return "ERR clock not synced yet";
        const time_t now = time(nullptr);
        struct tm tmv;
        localtime_r(&now, &tmv);
        const uint32_t sod = (uint32_t)(tmv.tm_hour * 3600 + tmv.tm_min * 60 + tmv.tm_sec);
        wake = now + (time_t)specSecondsUntil(sod, m);

      } else {
        return "ERR screen off [for <duration> | until <HH:MM>]";
      }

      Display::screenOffUntil(wake);
      return String("OK screen off until ") + fmtLocal(wake);
    }

    return "ERR screen [on|off|toggle|off for <duration>|off until <HH:MM>]";
  }

  // Upside-down mounting.
  if (verb == "flip") {
    String v = rest; v.toLowerCase();
    if      (v == "on")  Display::setFlip(true);
    else if (v == "off") Display::setFlip(false);
    else if (v == "toggle") Display::setFlip(!Display::flip());
    else if (!v.isEmpty()) return "ERR flip on|off|toggle";
    return String("OK flip ") + (Display::flip() ? "on" : "off");
  }

  // Panel tuning, kept at runtime so orientation never needs another reflash.
  if (verb == "mirror") {
    String v = rest; v.toLowerCase();
    if      (v == "on")  Display::setMirror(true);
    else if (v == "off") Display::setMirror(false);
    else return "ERR mirror on|off";
    return String("OK mirror ") + (Display::mirror() ? "on" : "off");
  }

  if (verb == "hw") {
    if (rest.isEmpty()) return String("hw=") + Display::hwType() + " (0-7)";
    if (!isPlainInt(rest)) return "ERR hw 0-7";        // toInt() would read "abc" as 0
    const long v = rest.toInt();
    if (v > 7) return "ERR hw 0-7";
    Display::setHwType((uint8_t)v);
    return String("OK hw ") + Display::hwType();
  }

  if (verb == "speed") {
    const long v = rest.toInt();
    if (v < 5 || v > 1000) return "ERR speed 5-1000 ms";
    Display::setSpeed((uint16_t)v);
    return String("OK speed ") + Display::speed();
  }

  if (verb == "bright" || verb == "brightness") {
    // `bright floor` tunes how dim level 0 is. Checked first, because the
    // toInt() below reads any non-numeric text as 0 - and 0 is a valid level.
    String bsub, barg;
    splitRaw(rest, bsub, barg);
    bsub.toLowerCase();
    if (bsub == "floor") {
      if (barg == "stats" || barg == "stats reset") {
        return String("bright floor ") + Display::dimStats(barg == "stats reset");
      }
      if (!barg.isEmpty()) {
        String pTok, hTok;
        splitRaw(barg, pTok, hTok);
        if (!isPlainInt(pTok) || (!hTok.isEmpty() && !isPlainInt(hTok)))
          return "ERR bright floor <5-100> [hz 200-4000]";
        const long p = pTok.toInt();
        const long h = hTok.isEmpty() ? (long)Display::floorHz() : hTok.toInt();
        if (p < 5 || p > 100)   return "ERR floor percent 5-100 (100 = off)";
        if (h < 200 || h > 4000) return "ERR floor hz 200-4000";
        if (!Display::setFloor((uint8_t)p, (uint16_t)h))
          return "ERR that makes an on or off phase under 60us - lower the percent or the hz";
      }
      String out = barg.isEmpty() ? String("bright floor ") : String("OK bright floor ");
      if (Display::floorPct() >= 100) return out + "off (level 0 = hardware minimum)";
      out += String(Display::floorPct()) + "% @" + String(Display::floorHz()) + "Hz level0=";
      out += Display::dimActive() ? "pwm" : "idle";
      const float lit = Display::dimLitPercent();
      if (lit >= 0) out += " lit=" + String(lit, 1) + "%";
      out += " toggles=" + String(Display::dimToggles());
      return out;
    }

    // Bare = query. It used to fall through to toInt(), which reads "" (and any
    // word) as 0 - a valid level - so asking the brightness blanked the panel.
    if (rest.isEmpty()) return String("bright ") + Display::intensity();
    // Relative steps, for the front-panel switches (a switch cannot say "9").
    // `up` wraps from 15 to 0 so one button cycles min..max..min; `down` stops at 0.
    String dir = rest; dir.toLowerCase();
    if (dir == "up" || dir == "down") {
      const int cur = (int)Display::intensity();
      const int nv = (dir == "up") ? (cur >= 15 ? 0 : cur + 1) : (cur <= 0 ? 0 : cur - 1);
      Display::setIntensity((uint8_t)nv);
      return String("OK bright ") + Display::intensity();
    }
    if (!isPlainInt(rest)) return "ERR bright 0-15|up|down";
    const long v = rest.toInt();
    if (v > 15) return "ERR bright 0-15";
    Display::setIntensity((uint8_t)v);
    return String("OK bright ") + Display::intensity();
  }

  // Front-panel switch layout (board 2).
  if (verb == "btn") return Switches::command(rest);

  // Countdown timer.
  if (verb == "timer") {
    String v = rest; v.toLowerCase();
    if (v.isEmpty() || v == "status")
      return String("timer ") + fmtDuration(Display::timerDurationMs()) +
             " remaining=" + fmtDuration(Display::timerRemainingMs()) +
             (Display::timerRunning() ? " running" :
              (Display::timerFinished() ? " done" : " stopped"));

    if      (v == "start")  Display::timerStart();
    else if (v == "stop")   Display::timerStop();
    else if (v == "toggle") Display::timerToggle();
    else if (v == "reset")  Display::timerReset();
    else {
      const uint32_t ms = parseDuration(rest);
      if (ms == 0) return "ERR timer <5m|90s|1h30m|MM:SS> | start|stop|toggle|reset";
      Display::timerSet(ms);
      Display::timerStart();                   // setting a duration starts it
    }
    Display::setMode(MODE_TIMER);
    return String("OK timer ") + fmtDuration(Display::timerRemainingMs()) +
           (Display::timerRunning() ? " running" : " stopped");
  }

  if (verb == "sw") {
    String v = rest; v.toLowerCase();
    if      (v == "start")  Display::swStart();
    else if (v == "stop")   Display::swStop();
    else if (v == "toggle") Display::swToggle();
    else if (v == "reset")  Display::swReset();
    else return "ERR sw start|stop|toggle|reset";
    Display::setMode(MODE_STOPWATCH);
    return String("OK sw ") + (Display::swRunning() ? "running " : "stopped ") +
           Display::swElapsedMs() + "ms";
  }

  if (verb == "clock") {
    String sub, args;
    split(rest, sub, args);
    if (sub.isEmpty() || sub == "status")
      return String("clock style=") + Display::clockStyleName() +
             " format=" + Display::clockFormat() +
             " font=" + Display::clockFontName() +
             " (hmbar|hmblink|ms|hms|hmsbig|custom <strftime>|font stock|big)";
    if (sub == "font") {
      String f = args; f.toLowerCase();
      if      (f == "stock" || f == "normal") Display::setClockFont(CFONT_STOCK);
      else if (f == "big")                    Display::setClockFont(CFONT_BIG);
      else return "ERR clock font stock|big";
      return String("OK clock font ") + Display::clockFontName() +
             (Display::clockFont() == CFONT_BIG && Display::clockStyle() == CLK_HM_BAR
                ? " (bar off - row 7 used by the digits)" : "");
    }
    if (sub == "hmbar")   { Display::setClockStyle(CLK_HM_BAR);   }
    else if (sub == "hmblink") { Display::setClockStyle(CLK_HM_BLINK); }
    else if (sub == "ms")      { Display::setClockStyle(CLK_MS);      }
    else if (sub == "hms")     { Display::setClockStyle(CLK_HMS);     }
    else if (sub == "hmsbig")  { Display::setClockStyle(CLK_HMS_BIG); }
    else if (sub == "custom") {
      if (args.isEmpty()) return "ERR clock custom <strftime>";
      Display::setClockFormat(args);
    }
    else return "ERR clock hmbar|hmblink|ms|hms|hmsbig|custom <strftime>";
    Display::setMode(MODE_CLOCK);
    return String("OK clock ") + Display::clockStyleName();
  }

  if (verb == "tz") {
    if (rest.isEmpty()) return String("tz=") + Net::tz();
    Net::setTz(rest);
    return String("OK tz ") + Net::tz();
  }

  if (verb == "wifi") {
    String sub, args;
    split(rest, sub, args);
    // Changing or forgetting the network is the one thing an unauthenticated
    // neighbour must never be able to do: the panel would be gone from the LAN.
    if ((sub == "set" || sub == "clear" || sub == "portal") && src != SRC_SERIAL)
      return String("ERR wifi ") + sub + " is serial-only";
    if (sub.isEmpty() || sub == "status")
      return String("wifi=") + Net::stateName() + " ip=" + Net::ip() +
             " ssid=" + (Net::ssid().isEmpty() ? String("(none)") : Net::ssid()) +
             " ap=" + Net::apSsid() + " host=" + Net::hostname();
    if (sub == "set") {
      String ss, pw;
      splitRaw(args, ss, pw);       // SSIDs are case-sensitive - never lowercase
      if (ss.isEmpty()) return "ERR wifi set <ssid> [pass]";
      // An SSID containing spaces cannot be expressed here; use the portal.
      Net::setCreds(ss, pw);
      return String("OK wifi connecting to ") + ss;
    }
    if (sub == "clear")  { Net::clearCreds();  return "OK wifi cleared, portal up"; }
    if (sub == "portal") { Net::forcePortal(); return "OK portal up"; }
    return "ERR wifi status|set|clear|portal";
  }




  // -------------------------------------------------------------------------
  // Errata probe (serial-only apart from `diag chip`). Kept because it is how
  // the rev-0 clock-switch hang was reproduced and can be reproduced again.
  //
  // Testing [CPU-3.5] "The CPU Crashes When the Clock Frequency Switches",
  // which affects ESP32 revision v0.0 ONLY and is fixed in v1.0. PlatformIO
  // builds this board at f_cpu=240MHz, and Arduino's setCpuFrequencyMhz()
  // uses rtc_clk_cpu_freq_set_config_fast(), which moves the PLL divider
  // straight from 240 to 160 with no intermediate step.
  //
  // Note APB stays at 80MHz for any CPU >= 80MHz, so this switch should NOT
  // disturb the UART. If serial garbles or dies here, that is the erratum.
  // -------------------------------------------------------------------------
  if (verb == "diag") {
    String sub, arg; splitRaw(rest, sub, arg); sub.toLowerCase(); arg.toLowerCase();
    // `cpu` can hard-hang the chip and `crash` hangs it on purpose; neither belongs
    // on an unauthenticated surface. Only the read-only report is.
    // `buttons` only reads six input pins and borrows the display for prompts.
    if (src != SRC_SERIAL && !sub.isEmpty() && sub != "chip" && sub != "buttons")
      return String("ERR diag ") + sub + " is serial-only";

    if (sub == "buttons") return Buttons::diag(arg);

    if (sub.isEmpty() || sub == "chip") {
      esp_chip_info_t ci; esp_chip_info(&ci);
      char b[200];
      snprintf(b, sizeof(b),
               "chip=ESP32 rev=%d cores=%d cpu=%luMHz apb=%luHz xtal=%luMHz "
               "heap=%lu ble=%s",
               (int)ci.revision, (int)ci.cores,
               (unsigned long)getCpuFrequencyMhz(),
               (unsigned long)getApbFrequency(),
               (unsigned long)getXtalFrequencyMhz(),
               (unsigned long)ESP.getFreeHeap(),
               Ble::active() ? "on" : "off");
      String out(b);
      if (Ble::active()) out += " bleaddr=" + Ble::address() + " blename=" BLE_DEVICE_NAME;
      return out;
    }

    if (sub == "cpu") {
      String freq, force; splitRaw(arg, freq, force);
      const uint32_t want = freq.toInt();
      if (want != 80 && want != 160 && want != 240)
        return "ERR diag cpu 80|160|240 [force]";
      // Errata CPU-3.5: on revision v0.0 a direct downward switch from 240MHz
      // hard-hangs the CPU - no serial, no ping, no watchdog recovery, so the
      // board needs a physical EN press. Measured, not theoretical. Keep the
      // probe available, but do not let it fire by accident.
      if (ESP.getChipRevision() < 1 && want < 240 && force != "force")
        return "ERR rev-0 silicon: this WILL hard-hang the board (errata "
               "CPU-3.5) and need a physical reset. Add 'force' if intended.";
      // Announce BEFORE the switch and drain the FIFO: if the crash is real,
      // this line is the last thing that ever comes out.
      Serial.printf("[diag] cpu %lu -> %lu MHz (apb %lu) ...\n",
                    (unsigned long)getCpuFrequencyMhz(), (unsigned long)want,
                    (unsigned long)getApbFrequency());
      Serial.flush();
      const bool ok = setCpuFrequencyMhz(want);
      Serial.printf("[diag] survived: cpu=%lu apb=%lu ok=%d\n",
                    (unsigned long)getCpuFrequencyMhz(),
                    (unsigned long)getApbFrequency(), (int)ok);
      Serial.flush();
      char b[96];
      snprintf(b, sizeof(b), "OK cpu=%luMHz apb=%luHz ok=%d",
               (unsigned long)getCpuFrequencyMhz(),
               (unsigned long)getApbFrequency(), (int)ok);
      return String(b);
    }

    // Deliberate task-watchdog reset, to exercise the OTA boot-retry path.
    // Blocks the loop until the TWDT panics, which reboots with reason 6
    // (ESP_RST_TASK_WDT) - a genuine "crashed" reason, unlike `reboot`, which
    // is ESP_RST_SW and is deliberately treated as harmless.
    if (sub == "crash") {
      Serial.println(F("[diag] blocking the loop until the task watchdog fires"));
      Serial.flush();
      for (;;) { }
    }

    if (sub == "ble") {
      if (arg == "on" || arg == "nosleep") {
        if (Ble::active()) return "ERR ble already up";
        const bool noSleep = (arg == "nosleep");
        Serial.printf("[diag] starting BLE, modem sleep %s ...\n",
                      noSleep ? "DISABLED" : "enabled (default)");
        Serial.flush();
        if (!Ble::start(noSleep)) return "ERR ble start failed";
        return noSleep ? "OK ble up, modem sleep disabled"
                       : "OK ble up, modem sleep at default";
      }
      return "ERR diag ble on|nosleep";
    }

    return "ERR diag chip|cpu <mhz> [force]|ble on|nosleep|crash|buttons [start|stop]";
  }

  // Reports what a phone would need to find the panel, and toggles the advert.
  // "off" stops broadcasting only; the stack stays up and any open connection
  // survives. See blesrv.cpp for why this is not a full deinit.
  if (verb == "ble") {
    String v = rest; v.toLowerCase();

    if (v == "on" || v == "off") {
      if (!Ble::active()) return "ERR ble is not running on this build";
      if (!Ble::setAdvertising(v == "on"))
        return String("ERR could not turn advertising ") + v;
    } else if (!v.isEmpty()) {
      return "ERR ble [on|off]";
    }

    if (!Ble::active()) return "ble off (not built in)";

    String out = "ble ";
    out += Ble::connected() ? "connected" : (Ble::advertising() ? "advertising" : "idle");
    out += " name=";  out += BLE_DEVICE_NAME;
    out += " addr=";  out += Ble::address();
    out += " uuid=";  out += BLE_SERVICE_UUID;
    return out;
  }

  // The rotary knob. `cw`/`ccw`/`click`/`long` feed KnobUi directly - the same
  // calls the real encoder makes - so the whole interface can be exercised from
  // here with nothing wired up. `steps` and `reverse` tune a real encoder.
  if (verb == "knob") {
    String sub, arg;
    splitRaw(rest, sub, arg);
    sub.toLowerCase();
    arg.toLowerCase();

    if (sub.isEmpty() || sub == "status") {
      return String("knob state=") + KnobUi::describe() +
             " steps=" + Encoder::stepsPerDetent() +
             " reverse=" + (Encoder::reverse() ? "on" : "off") +
             " detents=" + Encoder::detents() +
             " edges=" + Encoder::edgeCount() +
             " sw=" + (Encoder::switchDown() ? "down" : "up") +
             " pins=" + ENC_PIN_CLK + "/" + ENC_PIN_DT + "/" + ENC_PIN_SW;
    }

    if (sub == "cw" || sub == "ccw") {
      const long n = arg.isEmpty() ? 1 : arg.toInt();
      if (n < 1 || n > 20) return "ERR knob cw|ccw [1-20]";
      KnobUi::rotate(sub == "cw" ? (int)n : -(int)n);
      return String("OK knob ") + KnobUi::describe();
    }
    if (sub == "click") { KnobUi::click();     return String("OK knob ") + KnobUi::describe(); }
    if (sub == "long")  { KnobUi::longPress(); return String("OK knob ") + KnobUi::describe(); }

    if (sub == "steps") {
      const long n = arg.toInt();
      if (n != 1 && n != 2 && n != 4) return "ERR knob steps 1|2|4";
      Encoder::setStepsPerDetent((uint8_t)n);
      return String("OK knob steps ") + Encoder::stepsPerDetent();
    }
    if (sub == "reverse") {
      if      (arg == "on")  Encoder::setReverse(true);
      else if (arg == "off") Encoder::setReverse(false);
      else return "ERR knob reverse on|off";
      return String("OK knob reverse ") + (Encoder::reverse() ? "on" : "off");
    }

    return "ERR knob [cw|ccw [n]|click|long|steps 1|2|4|reverse on|off]";
  }

  if (verb == "reboot") {
    if (src != SRC_SERIAL) return "ERR reboot is serial-only";
    ESP.restart();
    return "OK";
  }

  return String("ERR unknown '") + verb + "' - try help";
}

}  // namespace Cmd
