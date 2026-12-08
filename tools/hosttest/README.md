# Host-side tests

Two test files, both run by `python tools/hosttest/run.py`:

- **`test_spec.cpp`** - the time-of-day and duration grammars from
  `docs/REMOTE-CONTROL.md` (`src/specparse.h`): every example the spec gives,
  `1h30` as an error, a bare number meaning minutes, the 1 s to 24 h range,
  and "until" meaning tomorrow when the time has passed.
- **`test_knob.cpp`** - the rotary knob, below.

To check a LIVE device against that spec instead, use `tools/spec_check.py`.

# The rotary knob tests

```
python tools/hosttest/run.py
```

Compiles and runs, on your PC, the **real** `src/knobui.cpp` and
`src/encoder_decode.h` — no ESP32, no panel, no knob. Needs any C++17 compiler;
`g++` and `clang++` are tried first, then `pip install ziglang` works as a
self-contained fallback.

## What it covers

- **Quadrature decoding** — the arithmetic decoder agrees with the classic
  16-entry lookup table for every transition; clockwise/counter-clockwise cycles;
  contact bounce; impossible jumps.
- **Edges → clicks** — 1/2/4 edges per detent, a click split across ticks, a
  half-turn that is forgotten, truncation toward zero, `millis()` wraparound.
- **The push switch** — debounce, click on release, long press while held (and
  its release swallowed), glitches, and a switch held down at power-on.
- **The whole interface** — every state and every event: the stopwatch start from
  the clock, the menu (order, wrap, selection, timeout), brightness, clock-style
  and timer adjusters (apply, keep, undo), waking a blank panel, ignoring input
  during OTA.

## What it cannot cover

The pins themselves. `src/encoder.cpp` is deliberately thin glue — GPIO
interrupt, `digitalRead`, spinlock — and is the one part only a real knob can
test. `knob` on the device reports `edges`, `detents` and `sw=` for exactly that.

## How it works

`shim/Arduino.h` is a minimal stand-in (a `String` class and `millis()`), found
ahead of any real Arduino header. `fake_display.cpp` replaces `display_mgr.cpp`
for the handful of `Display::` calls the knob makes; its stopwatch, timer and
alert bodies are **copied from the real file**, not reinvented — a fake that
quietly differs from the real thing would prove nothing. If you change those
semantics in `display_mgr.cpp`, change them here too.

If no C++ compiler is installed (the owner's Windows PC has none), `pip install
--target <some temp folder> ziglang` and put that folder on `PYTHONPATH`; keep it
out of the repository and out of PlatformIO's own Python environment.

When changing `knobui.cpp`, it is worth confirming the tests can still fail:
break something on purpose (drop the `wake()` check, remove the timeout) and
check that a test goes red.
