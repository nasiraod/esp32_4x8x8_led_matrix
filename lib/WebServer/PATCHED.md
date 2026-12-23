# Patched copy of the Arduino-ESP32 WebServer library

Copied from arduino-esp32 core 3.3.11 (`libraries/WebServer`, LGPL-2.1) and
changed in one way. PlatformIO prefers a library in `lib/` over the one bundled
with the framework, so this copy is what gets built.

**Why:** the stock server reads the request line and each header with a 5 s
stream timeout. A client that sends bytes but no CR (a browser trying HTTPS on
port 80, a port scan, a half-sent request) blocks `handleClient()` for 5 s + 5 s.
That is the whole 10 s task watchdog, so the board resets, and in setup-portal
mode the access point vanishes and comes back. Found on board 2 in December 2026.

**What changed:** `Parsing.cpp` sets `HTTP_REQUEST_READ_WAIT` (400 ms, defined in
`WebServer.h`) while it reads the request line and headers, and restores the
stock `HTTP_MAX_SEND_WAIT` before any body is read or response written. The
timeout also governs socket writes, so it must not stay short. A bad connection
now costs at most about a second of loop time, not a reset.

Everything else is unchanged. When updating the Arduino core, diff this copy
against the new `libraries/WebServer` and re-apply the three marked edits
(search `PATCH`).
