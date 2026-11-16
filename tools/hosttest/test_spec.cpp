// Host-side tests for the remote-control spec's grammars (src/specparse.h), using
// the real header. Every example the spec gives is here, plus the ways each rule
// can be got wrong.
#include "specparse.h"
#include <stdio.h>

static int g_checks = 0, g_fails = 0;
#define CHECK(cond) do { g_checks++; if (!(cond)) { g_fails++; \
    printf("  FAIL line %d: %s\n", __LINE__, #cond); } } while (0)

static void clockOk(const char *s, int want) {
  g_checks++;
  const int got = specParseClock(s);
  if (got != want) { g_fails++; printf("  FAIL clock \"%s\": got %d, want %d\n", s, got, want); }
}
static void clockBad(const char *s) { clockOk(s, -1); }
static void durOk(const char *s, uint32_t want) {
  g_checks++;
  const uint32_t got = specParseDuration(s);
  if (got != want) { g_fails++; printf("  FAIL duration \"%s\": got %u, want %u\n", s, got, want); }
}
static void durBad(const char *s) { durOk(s, 0); }

static void test(const char *name, void (*fn)()) {
  const int before = g_fails;
  fn();
  printf("%s %s\n", g_fails == before ? "ok  " : "FAIL", name);
}

// ---- time of day --------------------------------------------------------------

static void clock_spec_examples() {            // "6:00, 06:00, 0600, 0600h"
  clockOk("6:00", 360);  clockOk("06:00", 360);  clockOk("0600", 360);  clockOk("0600h", 360);
  clockOk("22:30", 22 * 60 + 30);  clockOk("04:30", 4 * 60 + 30);
}
static void clock_hmm_and_hhmm() {
  clockOk("600", 360);   clockOk("930", 9 * 60 + 30);  clockOk("1745", 17 * 60 + 45);
  clockOk("000", 0);     clockOk("0000", 0);
}
static void clock_trailing_h_on_every_form() {
  clockOk("6:00h", 360); clockOk("06:00h", 360); clockOk("600h", 360); clockOk("0600H", 360);
}
static void clock_bounds() {
  clockOk("0:00", 0);    clockOk("00:00", 0);    clockOk("23:59", 23 * 60 + 59);  clockOk("2359", 23 * 60 + 59);
  clockBad("24:00");     clockBad("2400");       clockBad("23:60");  clockBad("2360");   clockBad("99:99");
}
static void clock_rejects_malformed() {
  clockBad("");   clockBad("h");   clockBad(":");   clockBad("6:0");    clockBad("6:000");  clockBad("006:00");
  clockBad("60");  clockBad("12");  clockBad("12345"); clockBad("6.00"); clockBad("6 00"); clockBad("six");
  clockBad("-6:00"); clockBad("+600"); clockBad("6:00hh"); clockBad("6:00m"); clockBad(" 6:00"); clockBad("6:00 ");
  clockBad(":30"); clockBad("6:"); clockBad("6::00"); clockBad("12:3a");
}
static void clock_null() { CHECK(specParseClock(nullptr) == -1); }

// ---- duration -----------------------------------------------------------------

static void dur_spec_examples() {              // "2:30, 1h30m, 90s, 45m, 45"
  durOk("2:30", 2 * 3600 + 30 * 60);
  durOk("1h30m", 5400);   durOk("90s", 90);   durOk("45m", 2700);   durOk("45", 2700);
}
static void dur_bare_number_is_minutes_not_seconds() {
  durOk("1", 60);  durOk("90", 90 * 60);  durOk("60", 3600);  durOk("1440", 86400);
}
static void dur_1h30_is_an_error() {           // the spec calls this one out by name
  durBad("1h30");  durBad("2h15");  durBad("5m30");  durBad("1m1");
}
static void dur_range_is_one_second_to_24_hours() {
  durOk("1s", 1);  durOk("24h", 86400);  durOk("86400s", 86400);  durOk("1440m", 86400);  durOk("24:00", 86400);
  durBad("0");  durBad("0s");  durBad("0m");  durBad("0:00");
  durBad("24h1s");  durBad("25h");  durBad("1441");  durBad("86401s");  durBad("24:01");
}
static void dur_h_mm_form() {
  durOk("0:45", 2700);  durOk("1:00", 3600);  durOk("12:05", 12 * 3600 + 300);  durOk("00:30", 1800);
  durBad("2:3");  durBad("2:60");  durBad("2:300");  durBad(":30");  durBad("2:");  durBad("1:2:3");  durBad("2:30m");
}
static void dur_unit_parts() {
  durOk("1h", 3600);  durOk("90m", 5400);  durOk("1h1m1s", 3661);  durOk("2h0m5s", 7205);
  durOk("1H30M", 5400);  durOk("90S", 90);                      // case-insensitive
  durBad("1h1h");  durBad("1m1m");  durBad("5s5s");               // a unit may appear only once
}
static void dur_units_may_come_in_any_order() {
  // The spec does not require descending order, and rejecting "30m1h" would be
  // inventing a rule it never made.
  durOk("30m1h", 5400);  durOk("30s1m", 90);  durOk("1s1h", 3601);
}
static void dur_rejects_malformed() {
  durBad("");  durBad("h");  durBad("m");  durBad("s");  durBad("1x");  durBad("1d");  durBad("1.5h");
  durBad("-5");  durBad("+5");  durBad("5 m");  durBad(" 5m");  durBad("5m ");  durBad("1h 30m");
  durBad("5mm");  durBad("m5");  durBad("1h-30m");  durBad("abc");  durBad("999999999999");  durBad("100000");
}
static void dur_null() { CHECK(specParseDuration(nullptr) == 0); }

// ---- next occurrence ----------------------------------------------------------

static void until_later_today() {
  CHECK(specSecondsUntil(5 * 3600, 6 * 60) == 3600);            // 05:00 -> 06:00
  CHECK(specSecondsUntil(0, 23 * 60 + 59) == 23u * 3600 + 59 * 60);
}
static void until_already_passed_means_tomorrow() {
  CHECK(specSecondsUntil(7 * 3600, 6 * 60) == 23u * 3600);      // 07:00 -> tomorrow 06:00
  CHECK(specSecondsUntil(23 * 3600 + 59 * 60, 0) == 60);        // 23:59 -> 00:00
}
static void until_the_current_minute_means_tomorrow_never_now() {
  CHECK(specSecondsUntil(6 * 3600, 6 * 60) == 86400);           // exactly 06:00:00
  CHECK(specSecondsUntil(6 * 3600 + 30, 6 * 60) == 86400 - 30); // 06:00:30, target 06:00
  CHECK(specSecondsUntil(6 * 3600 - 1, 6 * 60) == 1);           // one second before
}
static void until_is_always_in_one_to_86400() {
  for (uint32_t now = 0; now < 86400; now += 37)
    for (int t = 0; t < 1440; t += 7) {
      const uint32_t d = specSecondsUntil(now, t);
      CHECK(d >= 1 && d <= 86400);
      CHECK((now + d) % 86400 == (uint32_t)t * 60 % 86400);     // lands exactly on the target
    }
}

int main() {
  test("clock: the spec's own examples",            clock_spec_examples);
  test("clock: HMM and HHMM",                       clock_hmm_and_hhmm);
  test("clock: trailing h on every form",           clock_trailing_h_on_every_form);
  test("clock: bounds",                             clock_bounds);
  test("clock: rejects malformed input",            clock_rejects_malformed);
  test("clock: null",                               clock_null);
  test("duration: the spec's own examples",         dur_spec_examples);
  test("duration: bare number is MINUTES",          dur_bare_number_is_minutes_not_seconds);
  test("duration: 1h30 is an error",                dur_1h30_is_an_error);
  test("duration: range is 1 s to 24 h",            dur_range_is_one_second_to_24_hours);
  test("duration: H:MM",                            dur_h_mm_form);
  test("duration: unit parts",                      dur_unit_parts);
  test("duration: units may come in any order",     dur_units_may_come_in_any_order);
  test("duration: rejects malformed input",         dur_rejects_malformed);
  test("duration: null",                            dur_null);
  test("until: later today",                        until_later_today);
  test("until: already passed means tomorrow",      until_already_passed_means_tomorrow);
  test("until: the current minute means tomorrow",  until_the_current_minute_means_tomorrow_never_now);
  test("until: always 1..86400 and lands on target", until_is_always_in_one_to_86400);

  printf("\n%d checks, %d failed\n", g_checks, g_fails);
  return g_fails ? 1 : 0;
}
