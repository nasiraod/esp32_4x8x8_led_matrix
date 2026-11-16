#pragma once
#include <stdint.h>
#include <string.h>
#include <stdlib.h>

// ---------------------------------------------------------------------------
// The two small grammars from docs/REMOTE-CONTROL.md, as pure functions with no
// Arduino in them, so they are unit-tested on a PC (tools/hosttest).
//
// They are used by the commands that spec defines - `sleep`, `screen off for`,
// `screen off until` - and nowhere else. `timer` and `alert` are this device's
// own and keep their older duration syntax (bare number = seconds, MM:SS), which
// would clash with the spec's (bare number = MINUTES, H:MM).
// ---------------------------------------------------------------------------

static inline bool specAllDigits(const char *p, size_t n) {
  if (n == 0) return false;
  for (size_t i = 0; i < n; i++) if (p[i] < '0' || p[i] > '9') return false;
  return true;
}

static inline int specNum(const char *p, size_t n) {
  int v = 0;
  for (size_t i = 0; i < n; i++) v = v * 10 + (p[i] - '0');
  return v;
}

// Time of day, 24-hour: "6:00", "06:00", "600", "0600", each with an optional
// trailing "h" ("0600h"). Returns minutes past midnight, or -1.
static inline int specParseClock(const char *s) {
  if (!s) return -1;
  size_t n = strlen(s);
  if (n == 0 || n > 8) return -1;

  char b[10];
  memcpy(b, s, n + 1);
  if (b[n - 1] == 'h' || b[n - 1] == 'H') b[--n] = 0;
  if (n == 0) return -1;

  int h, m;
  const char *colon = (const char *)memchr(b, ':', n);
  if (colon) {                                    // H:MM or HH:MM
    const size_t hl = (size_t)(colon - b);
    const size_t ml = n - hl - 1;
    if (hl < 1 || hl > 2 || ml != 2) return -1;
    if (!specAllDigits(b, hl) || !specAllDigits(colon + 1, ml)) return -1;
    h = specNum(b, hl);
    m = specNum(colon + 1, ml);
  } else {                                        // HMM or HHMM
    if (n != 3 && n != 4) return -1;
    if (!specAllDigits(b, n)) return -1;
    h = specNum(b, n - 2);
    m = specNum(b + n - 2, 2);
  }
  if (h > 23 || m > 59) return -1;
  return h * 60 + m;
}

// Duration: "2:30" (H:MM), or parts with units ("1h30m", "90s", "45m"), or a bare
// number meaning MINUTES ("45"). "1h30" is an error: a number left without its
// unit. Returns seconds in 1..86400, or 0 for anything else.
static inline uint32_t specParseDuration(const char *s) {
  if (!s) return 0;
  const size_t n = strlen(s);
  if (n == 0 || n > 12) return 0;

  const char *colon = (const char *)memchr(s, ':', n);
  uint32_t total = 0;

  if (colon) {                                    // H:MM
    const size_t hl = (size_t)(colon - s);
    const size_t ml = n - hl - 1;
    if (hl < 1 || hl > 2 || ml != 2) return 0;
    if (!specAllDigits(s, hl) || !specAllDigits(colon + 1, ml)) return 0;
    const int mm = specNum(colon + 1, ml);
    if (mm > 59) return 0;
    total = (uint32_t)(specNum(s, hl) * 3600 + mm * 60);

  } else if (specAllDigits(s, n)) {               // bare number = minutes
    if (n > 5) return 0;
    total = (uint32_t)specNum(s, n) * 60u;

  } else {                                        // 1h30m, 90s, 45m
    bool seenH = false, seenM = false, seenS = false;
    size_t i = 0;
    while (i < n) {
      size_t j = i;
      while (j < n && s[j] >= '0' && s[j] <= '9') j++;
      if (j == i || j == n) return 0;             // no number, or a number with no unit
      if (j - i > 5) return 0;
      const uint32_t v = (uint32_t)specNum(s + i, j - i);
      const char u = s[j] | 0x20;                 // lower-case
      if      (u == 'h' && !seenH) { seenH = true; total += v * 3600u; }
      else if (u == 'm' && !seenM) { seenM = true; total += v * 60u; }
      else if (u == 's' && !seenS) { seenS = true; total += v; }
      else return 0;                              // unknown or repeated unit
      i = j + 1;
    }
  }
  return (total >= 1 && total <= 86400u) ? total : 0;
}

// Seconds from `nowSecOfDay` (0..86399) to the next time the clock reads
// `targetMin` (minutes past midnight). That minute is "the next occurrence" - if
// it is now, or already past today, it means tomorrow, never zero seconds.
static inline uint32_t specSecondsUntil(uint32_t nowSecOfDay, int targetMin) {
  const int32_t delta = (int32_t)targetMin * 60 - (int32_t)nowSecOfDay;
  return (uint32_t)(delta > 0 ? delta : delta + 86400);
}
