#include "switches.h"
#include "config.h"

#if !ENABLE_SWITCHES

namespace Switches {
void   begin() {}
void   tick() {}
String command(const String &) {
  return "ERR this build has no switches (ENABLE_SWITCHES is 0)";
}
String json() { return "null"; }
}  // namespace Switches

#else  // ENABLE_SWITCHES

#include "encoder_decode.h"      // SwDebounce: debounce + click/long, host-tested
#include "knobui.h"
#include "display_mgr.h"
#include "commands.h"
#include <Preferences.h>
#include <driver/gpio.h>

// Pressed = low (10k pull-up to 3V3 on the board). Measured on board 2: a press is
// one clean edge and a release chatters for under 0.6 ms (AGENTS.md section 3).
#define SW_DEBOUNCE_MS  25UL
#define SW_LONG_MS      700UL
#define SLOT_MAX_LEN    80

static const uint8_t NSW = 6;
static const uint8_t SW_PIN[NSW] = { SW_PIN_LIST };
static const char *const SYMBOL[NSW] = {
  "sun", "tree", "wheel", "mountains", "sailboat", "waves"     // SW1 .. SW6
};

enum Role : uint8_t { R_OFF, R_MODE, R_ENTER, R_SLOT1, R_SLOT2, R_SLOT3, R_SLOT4, R_COUNT };
static const char *const ROLE_NAME[R_COUNT] = {
  "off", "mode", "enter", "slot1", "slot2", "slot3", "slot4"
};

// Placeholder layout (chosen by what each symbol suggests, not by where it sits on
// the panel): wheel = mode, mountains = enter, the other four are the slots.
static const uint8_t DEFAULT_ROLE[NSW] = {
  R_SLOT1, R_SLOT2, R_MODE, R_ENTER, R_SLOT3, R_SLOT4
};
static const char *const DEFAULT_PRESS[4] = {
  "bright up", "mode clock", "sw toggle", "timer toggle"
};
static const char *const DEFAULT_LONG[4] = {
  "bright down", "screen toggle", "sw reset", "timer reset"
};

namespace Switches {

static Preferences g_prefs;
static uint8_t     g_role[NSW];
static String      g_press[4];
static String      g_long[4];
static SwDebounce  g_sw[NSW];
static uint32_t    g_events = 0;          // presses + long presses seen since boot
static uint16_t    g_count[NSW][2];       // per switch: [0] presses, [1] long presses
static int8_t      g_lastSw = -1;
static bool        g_lastLong = false;

// ---------------------------------------------------------------------------

static void saveRoles() { g_prefs.putBytes("roles", g_role, NSW); }
static void saveSlot(uint8_t s) {
  g_prefs.putString((String("p") + (s + 1)).c_str(), g_press[s]);
  g_prefs.putString((String("l") + (s + 1)).c_str(), g_long[s]);
}

static void loadDefaults() {
  for (uint8_t i = 0; i < NSW; i++) g_role[i] = DEFAULT_ROLE[i];
  for (uint8_t s = 0; s < 4; s++) { g_press[s] = DEFAULT_PRESS[s]; g_long[s] = DEFAULT_LONG[s]; }
}

// A saved layout is only trusted if it is sane: every role known, and each of
// mode / enter / slotN on at most one switch.
static bool rolesValid(const uint8_t *r) {
  uint8_t seen[R_COUNT] = {0};
  for (uint8_t i = 0; i < NSW; i++) {
    if (r[i] >= R_COUNT) return false;
    if (r[i] != R_OFF && ++seen[r[i]] > 1) return false;
  }
  return true;
}

void begin() {
  g_prefs.begin("btn", false);
  loadDefaults();
  uint8_t saved[NSW];
  if (g_prefs.getBytesLength("roles") == NSW) {
    g_prefs.getBytes("roles", saved, NSW);
    if (rolesValid(saved)) memcpy(g_role, saved, NSW);
  }
  for (uint8_t s = 0; s < 4; s++) {
    const String pk = String("p") + (s + 1), lk = String("l") + (s + 1);
    if (g_prefs.isKey(pk.c_str())) g_press[s] = g_prefs.getString(pk.c_str(), g_press[s]);
    if (g_prefs.isKey(lk.c_str())) g_long[s]  = g_prefs.getString(lk.c_str(), g_long[s]);
  }
  // Direction only, no pinMode(): IO19 is the display's SPI MISO and pinMode()
  // would detach it from the peripheral.
  for (uint8_t i = 0; i < NSW; i++) gpio_set_direction((gpio_num_t)SW_PIN[i], GPIO_MODE_INPUT);
  Serial.printf("[sw] switches on: debounce %lums long %lums\n",
                (unsigned long)SW_DEBOUNCE_MS, (unsigned long)SW_LONG_MS);
}

// ---------------------------------------------------------------------------
// Doing things
// ---------------------------------------------------------------------------

// Run "a; b; c" through the normal parser. Network trust level on purpose.
static String runChain(const String &chain) {
  String last = "(nothing to do)";
  int from = 0;
  while (from <= (int)chain.length()) {
    int semi = chain.indexOf(';', from);
    if (semi < 0) semi = chain.length();
    String one = chain.substring(from, semi);
    one.trim();
    if (!one.isEmpty()) last = Cmd::handle(one, Cmd::SRC_NET);
    from = semi + 1;
  }
  return last;
}

static void act(uint8_t sw, bool isLong) {
  const uint8_t role = g_role[sw];
  g_events++; g_lastSw = (int8_t)sw; g_lastLong = isLong; g_count[sw][isLong ? 1 : 0]++;
  Serial.printf("[sw] %s %s -> %s\n", SYMBOL[sw], isLong ? "long" : "press", ROLE_NAME[role]);
  switch (role) {
    case R_MODE:  KnobUi::rotate(isLong ? -1 : +1); return;
    case R_ENTER: if (isLong) KnobUi::longPress(); else KnobUi::click(); return;
    case R_SLOT1: case R_SLOT2: case R_SLOT3: case R_SLOT4: {
      const uint8_t s = role - R_SLOT1;
      const String &cmd = isLong ? g_long[s] : g_press[s];
      if (cmd.isEmpty()) return;
      // Same courtesy as the knob: a blanked panel swallows the first input, so a
      // bump in the dark cannot fire something nobody can see.
      if (!Display::screen()) { Display::setScreen(true); return; }
      Serial.printf("[sw]   %s => %s\n", cmd.c_str(), runChain(cmd).c_str());
      return;
    }
    default: return;
  }
}

void tick() {
  const uint32_t now = millis();
  for (uint8_t i = 0; i < NSW; i++) {
    switch (g_sw[i].update(gpio_get_level((gpio_num_t)SW_PIN[i]) != 0, now,
                           SW_DEBOUNCE_MS, SW_LONG_MS)) {
      case SW_CLICK: act(i, false); break;
      case SW_LONG:  act(i, true);  break;
      default: break;
    }
  }
}

// ---------------------------------------------------------------------------
// The `btn` command
// ---------------------------------------------------------------------------

static int findSwitch(String t) {
  t.toLowerCase();
  for (uint8_t i = 0; i < NSW; i++) {
    if (t == SYMBOL[i]) return i;
    if (t == String("sw") + (i + 1)) return i;
  }
  return -1;
}
static int findRole(String t) {
  t.toLowerCase();
  for (uint8_t r = 0; r < R_COUNT; r++) if (t == ROLE_NAME[r]) return r;
  return -1;
}

// Next whitespace-separated word of s; the rest (trimmed) stays in s.
static String word(String &s) {
  s.trim();
  const int sp = s.indexOf(' ');
  String w = sp < 0 ? s : s.substring(0, sp);
  s = sp < 0 ? String("") : s.substring(sp + 1);
  s.trim();
  return w;
}

static String status() {
  String out = String("btn events=") + g_events;
  if (g_lastSw >= 0) out += String(" last=") + SYMBOL[g_lastSw] + (g_lastLong ? "/long" : "/press");
  out += " |";
  for (uint8_t i = 0; i < NSW; i++) {
    out += ' ';
    out += SYMBOL[i];
    out += '=';
    out += ROLE_NAME[g_role[i]];
    out += String("(") + g_count[i][0] + "p/" + g_count[i][1] + "l)";   // seen since boot
  }
  for (uint8_t s = 0; s < 4; s++) {
    out += String(" | slot") + (s + 1) + " press=\"" + g_press[s] + "\" long=\"" + g_long[s] + "\"";
  }
  return out;
}

String command(const String &restIn) {
  String rest = restIn;
  const String sub = word(rest);
  String subl = sub; subl.toLowerCase();

  if (subl.isEmpty() || subl == "status") return status();

  if (subl == "reset") {
    loadDefaults();
    saveRoles();
    for (uint8_t s = 0; s < 4; s++) saveSlot(s);
    return String("OK ") + status();
  }

  // btn role <switch> <role>
  if (subl == "role") {
    const String sw = word(rest), rl = word(rest);
    const int i = findSwitch(sw), r = findRole(rl);
    if (i < 0 || r < 0 || !rest.isEmpty())
      return "ERR btn role <sun|tree|wheel|mountains|sailboat|waves|sw1-sw6> "
             "<mode|enter|slot1|slot2|slot3|slot4|off>";
    String note;
    if (r != R_OFF) {
      for (uint8_t k = 0; k < NSW; k++)
        if (k != i && g_role[k] == r) {        // one switch per role: take it over
          g_role[k] = R_OFF;
          note = String(" (") + SYMBOL[k] + " is now off)";
        }
    }
    g_role[i] = (uint8_t)r;
    saveRoles();
    return String("OK ") + SYMBOL[i] + "=" + ROLE_NAME[r] + note;
  }

  // btn slot <1-4> press|long <command...>|none
  if (subl == "slot") {
    const String n = word(rest);
    String which = word(rest);
    which.toLowerCase();
    if (n.length() != 1 || n[0] < '1' || n[0] > '4' || (which != "press" && which != "long"))
      return "ERR btn slot <1-4> press|long <command>|none";
    String cmd = rest;
    String cl = cmd; cl.toLowerCase();
    if (cl == "none") cmd = "";
    if (cmd.length() > SLOT_MAX_LEN) return "ERR command is too long (max 80 characters)";
    if (cl.indexOf("btn") >= 0) return "ERR a switch cannot run btn";
    const uint8_t s = n[0] - '1';
    (which == "press" ? g_press[s] : g_long[s]) = cmd;
    saveSlot(s);
    return String("OK slot") + n + " " + which + "=\"" + cmd + "\"";
  }

  return "ERR btn [status|role <switch> <role>|slot <1-4> press|long <command>|none|reset]";
}

// Slot text is free-form, so quote and backslash must be escaped; control
// characters cannot occur (the parser trims lines) but are dropped to be safe.
static void jsonStr(String &o, const String &s) {
  o += '"';
  for (size_t i = 0; i < s.length(); i++) {
    const char c = s[i];
    if (c == '"' || c == '\\') { o += '\\'; o += c; }
    else if ((uint8_t)c >= 0x20) o += c;
  }
  o += '"';
}

String json() {
  String o = "{\"sw\":[";
  for (uint8_t i = 0; i < NSW; i++) { if (i) o += ','; jsonStr(o, SYMBOL[i]); }
  o += "],\"role\":[";
  for (uint8_t i = 0; i < NSW; i++) { if (i) o += ','; jsonStr(o, ROLE_NAME[g_role[i]]); }
  o += "],\"press\":[";
  for (uint8_t s = 0; s < 4; s++) { if (s) o += ','; jsonStr(o, g_press[s]); }
  o += "],\"long\":[";
  for (uint8_t s = 0; s < 4; s++) { if (s) o += ','; jsonStr(o, g_long[s]); }
  o += "]}";
  return o;
}

}  // namespace Switches

#endif  // ENABLE_SWITCHES
