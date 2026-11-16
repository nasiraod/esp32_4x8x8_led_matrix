#!/usr/bin/env python3
"""Check a live device against docs/REMOTE-CONTROL.md.

    python tools/spec_check.py 192.168.1.187
    python tools/spec_check.py hidaya-basic.local --check-refusals
    python tools/spec_check.py 192.168.1.187 --slow          # adds the 5-minute TCP idle test

Only the commands and replies the spec defines are used, so it works against any
device that implements it - that is the point of the spec. The device's sleep
window is saved first and put back at the end, and the screen is left on.

Two things are opt-in, because a device that does NOT follow the spec could act
on them:
  --check-refusals  sends `reboot`, `wifi clear` and friends and checks they are
                    REFUSED. Never use it on a device you have not read the code
                    of: one that does not refuse would reboot or forget its WiFi.
  --slow            waits just over 5 minutes to confirm an idle TCP client is
                    closed.

Exit status is the number of failed checks (0 = conforms).
"""
import argparse
import json
import re
import socket
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

passed = 0
failed = 0


def check(name, ok, detail=""):
    global passed, failed
    if ok:
        passed += 1
        print("  pass  " + name)
    else:
        failed += 1
        print("  FAIL  %s%s" % (name, ("   <- " + str(detail)) if detail != "" else ""))


class Dev:
    def __init__(self, host):
        self.host = host

    def raw(self, path, method="GET", headers=None, timeout=8):
        req = urllib.request.Request("http://%s%s" % (self.host, path), method=method,
                                     headers=headers or {})
        try:
            with urllib.request.urlopen(req, timeout=timeout) as r:
                return r.status, r.headers.get("Content-Type", ""), r.read().decode("utf-8", "replace")
        except urllib.error.HTTPError as e:
            return e.code, e.headers.get("Content-Type", "") if e.headers else "", e.read().decode("utf-8", "replace")

    def cmd(self, c):
        code, _ctype, body = self.raw("/api/cmd?c=" + urllib.parse.quote(c))
        return body.strip()

    STATUS_RE = re.compile(
        r"^OK screen=(on|off) wake=(\d+) sleep=(off|\d\d:\d\d-\d\d:\d\d) time=(\d+) up=(\d+)s$")

    def status(self):
        line = self.cmd("status")
        m = self.STATUS_RE.match(line)
        if not m:
            return None
        return dict(screen=m.group(1), wake=int(m.group(2)), sleep=m.group(3),
                    time=int(m.group(4)), up=int(m.group(5)), line=line)

    def js(self):
        code, ctype, body = self.raw("/api/status")
        return code, ctype, json.loads(body)


def hhmm(minute):
    minute %= 1440
    return "%02d:%02d" % (minute // 60, minute % 60)


def local_minute_now(dev):
    """The device's local time-of-day in minutes, found without knowing its zone:
    `screen off for 1m` reports the local wake time, which is now + 1 minute."""
    r = dev.cmd("screen off for 1m")
    m = re.match(r"^OK screen off until (\d{4}-\d\d-\d\d) (\d\d):(\d\d)$", r)
    dev.cmd("screen on")
    if not m:
        return None
    return (int(m.group(2)) * 60 + int(m.group(3)) - 1) % 1440


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("host")
    ap.add_argument("--check-refusals", action="store_true")
    ap.add_argument("--slow", action="store_true")
    a = ap.parse_args()
    dev = Dev(a.host)

    s0 = dev.status()
    if s0 is None:
        print("The device did not answer `status` in the spec's format; got: %r" % dev.cmd("status"))
        return 1
    saved_sleep = s0["sleep"]
    print("Checking %s   (starting state: %s)\n" % (a.host, s0["line"]))
    try:
        run(dev, a)
    finally:
        dev.cmd("screen on")
        if saved_sleep == "off":
            dev.cmd("sleep off")
        else:
            dev.cmd("sleep " + saved_sleep.replace("-", " "))
        print("\nrestored: screen on, sleep %s" % saved_sleep)
    print("\n%d passed, %d failed" % (passed, failed))
    return failed


def run(dev, a):
    # ------------------------------------------------------------------ transport
    print("HTTP")
    code, ctype, body = dev.raw("/api/cmd")
    check("missing ?c= is 400", code == 400, code)
    code, ctype, body = dev.raw("/api/cmd?c=" + urllib.parse.quote("screen"))
    check("a command is 200 text/plain", code == 200 and ctype.startswith("text/plain"), (code, ctype))
    check("reply is exactly one line", len(body.strip().splitlines()) == 1, repr(body))
    code, ctype, body = dev.raw("/api/cmd?c=" + urllib.parse.quote("screen off for nonsense"))
    check("a FAILED command is still 200, with an ERR line",
          code == 200 and body.strip().startswith("ERR"), (code, body))

    # ------------------------------------------------------------------ status line
    print("\nstatus line")
    s = dev.status()
    check("`status` matches the spec's one line", s is not None, dev.cmd("status"))
    check("bare `screen` is the same line as `status`",
          re.sub(r" time=\d+ up=\d+s$", "", dev.cmd("screen")) ==
          re.sub(r" time=\d+ up=\d+s$", "", dev.cmd("status")))
    check("`help` is one line", len(dev.cmd("help").splitlines()) == 1)

    # ------------------------------------------------------------------ on / off / toggle
    print("\nscreen on / off / toggle")
    check("screen off", dev.cmd("screen off") == "OK screen off")
    check("  ...status says off", dev.status()["screen"] == "off")
    check("screen on", dev.cmd("screen on") == "OK screen on")
    check("  ...status says on", dev.status()["screen"] == "on")
    check("toggle (on -> off)", dev.cmd("screen toggle") == "OK screen off")
    check("toggle (off -> on)", dev.cmd("screen toggle") == "OK screen on")

    # ------------------------------------------------------------------ timers
    print("\nscreen off for / until")
    r = dev.cmd("screen off for 1m")
    check("`for` replies with the local wake time",
          re.match(r"^OK screen off until \d{4}-\d\d-\d\d \d\d:\d\d$", r) is not None, r)
    s = dev.status()
    check("  ...screen is off", s["screen"] == "off")
    check("  ...wake is ~60 s away", 50 <= s["wake"] - s["time"] <= 70, s["wake"] - s["time"])
    check("`screen on` cancels the timer", dev.cmd("screen on") == "OK screen on" and dev.status()["wake"] == 0)

    dev.cmd("screen off for 1m")
    dev.cmd("screen off")
    check("plain `screen off` clears an earlier timer", dev.status()["wake"] == 0, dev.status()["line"])
    dev.cmd("screen on")

    dev.cmd("screen off for 3s")
    check("a 3 s timer turns the screen off", dev.status()["screen"] == "off")
    t0 = time.time()
    while time.time() - t0 < 12 and dev.status()["screen"] == "off":
        time.sleep(0.5)
    s = dev.status()
    check("  ...and the DEVICE turns it back on by itself", s["screen"] == "on" and s["wake"] == 0,
          "after %.1fs: %s" % (time.time() - t0, s["line"]))

    now_min = local_minute_now(dev)
    check("could read the device's local time", now_min is not None)
    if now_min is not None:
        for form in ("%02d%02dh" , "%d:%02d", "%02d:%02d", "%d%02d"):
            t = (now_min + 5) % 1440
            arg = form % (t // 60, t % 60)
            r = dev.cmd("screen off until " + arg)
            s = dev.status()
            ok = (r.startswith("OK screen off until ") and r.endswith(hhmm(t)) and
                  s["screen"] == "off" and 4 * 60 <= s["wake"] - s["time"] <= 6 * 60 + 10)
            check("until %-6s -> wakes at %s, ~5 min away" % (arg, hhmm(t)), ok, "%s | %s" % (r, s["line"]))
            dev.cmd("screen on")

        past = (now_min - 2) % 1440
        dev.cmd("screen off until " + hhmm(past))
        s = dev.status()
        check("a time already passed today means TOMORROW",
              23 * 3600 <= s["wake"] - s["time"] <= 24 * 3600, s["wake"] - s["time"])
        dev.cmd("screen on")

        dev.cmd("screen off until " + hhmm(now_min))
        s = dev.status()
        check("the CURRENT minute also means tomorrow, never 'now'",
              s["screen"] == "off" and 23 * 3600 <= s["wake"] - s["time"] <= 24 * 3600 + 60,
              s["line"])
        dev.cmd("screen on")

    # ------------------------------------------------------------------ errors change nothing
    print("\na failed command never changes state")
    dev.cmd("screen on")
    base = dev.status()
    for bad, want in [
        ("screen off for 1h30",       "ERR bad duration"),     # the spec names this one
        ("screen off for 0",          "ERR bad duration"),
        ("screen off for 25h",        "ERR bad duration"),
        ("screen off for 1441",       "ERR bad duration"),
        ("screen off for",            "ERR"),
        ("screen off until 2460",     "ERR"),
        ("screen off until 24:00",    "ERR"),
        ("screen off until",          "ERR"),
        ("screen off sideways",       "ERR"),
        ("screen sideways",           "ERR"),
        ("sleep 6:00 6:00",           "ERR"),                  # start and end must differ
        ("sleep 6:00",                "ERR"),
        ("sleep 25:00 06:00",         "ERR"),
    ]:
        r = dev.cmd(bad)
        s = dev.status()
        check("%-26s -> %s, state untouched" % (bad, want),
              r.startswith(want) and s["screen"] == base["screen"] and s["wake"] == base["wake"]
              and s["sleep"] == base["sleep"], "%s | %s" % (r, s["line"]))

    print("\nduration and time grammars, as the device parses them")
    for dur, secs in [("45", 2700), ("2:30", 9000), ("1h30m", 5400), ("90s", 90), ("45m", 2700),
                      ("1H30M", 5400)]:
        r = dev.cmd("screen off for " + dur)
        w = dev.status()
        ok = r.startswith("OK screen off until ") and abs((w["wake"] - w["time"]) - secs) <= 6
        check("for %-6s = %d s" % (dur, secs), ok, "%s | %d" % (r, w["wake"] - w["time"]))
        dev.cmd("screen on")

    print("\ncase-insensitive")
    check("SCREEN OFF FOR 90S", dev.cmd("SCREEN OFF FOR 90S").startswith("OK screen off until "))
    check("Screen On", dev.cmd("Screen On") == "OK screen on")

    # ------------------------------------------------------------------ sleep window
    print("\nsleep window")
    dev.cmd("sleep off")
    check("`sleep off`", dev.cmd("sleep off") == "OK sleep off")
    check("bare `sleep` reports off", dev.cmd("sleep") == "OK sleep off")
    check("sleep 22:30 04:30 (wraps midnight)", dev.cmd("sleep 22:30 04:30") == "OK sleep 22:30-04:30")
    check("bare `sleep` reports the window", dev.cmd("sleep") == "OK sleep 22:30-04:30")
    check("status reports the window", dev.status()["sleep"] == "22:30-04:30")
    check("forms: 0600h 700 -> 06:00-07:00", dev.cmd("sleep 0600h 700") == "OK sleep 06:00-07:00")
    dev.cmd("sleep off")
    check("status reports off again", dev.status()["sleep"] == "off")

    if now_min is not None:
        inside = "sleep %s %s" % (hhmm(now_min - 2), hhmm(now_min + 20))
        outside = "sleep %s %s" % (hhmm(now_min + 60), hhmm(now_min + 120))
        dev.cmd("screen on")

        dev.cmd(inside)
        s = dev.status()
        check("setting a window around NOW darkens the screen IMMEDIATELY", s["screen"] == "off", s["line"])
        dev.cmd(outside)
        check("changing it to one that excludes now lights it IMMEDIATELY", dev.status()["screen"] == "on")

        dev.cmd(inside)
        check("(dark again)", dev.status()["screen"] == "off")
        dev.cmd("sleep off")
        check("`sleep off` turns the screen back on if the window had turned it off",
              dev.status()["screen"] == "on")

        dev.cmd(inside)
        dev.cmd("screen on")
        print("   (waiting 25 s to see whether the window fights a manual `screen on`...)")
        time.sleep(25)
        check("a manual `screen on` in the middle of a window STANDS", dev.status()["screen"] == "on",
              dev.status()["line"])
        dev.cmd("sleep off")

    # ------------------------------------------------------------------ JSON
    print("\nGET /api/status")
    dev.cmd("screen on")
    dev.cmd("sleep off")
    code, ctype, j = dev.js()
    check("200 application/json", code == 200 and "json" in ctype, (code, ctype))
    for key in ("device", "screen", "wake_epoch", "sleep", "time_epoch", "uptime_s"):
        check("has \"%s\"" % key, key in j)
    check("screen is \"on\" | \"off\"", j.get("screen") in ("on", "off"))
    check("idle: wake_epoch and sleep are null", j.get("wake_epoch") is None and j.get("sleep") is None, j)
    check("time_epoch and uptime_s are numbers",
          isinstance(j.get("time_epoch"), int) and isinstance(j.get("uptime_s"), int))
    dev.cmd("screen off for 1m")
    dev.cmd("sleep 03:00 04:00")
    code, ctype, j = dev.js()
    check("with a timer: wake_epoch is a number in the future",
          isinstance(j.get("wake_epoch"), int) and 0 < j["wake_epoch"] - j["time_epoch"] <= 70, j)
    check("with a window: sleep is \"HH:MM-HH:MM\"", j.get("sleep") == "03:00-04:00", j.get("sleep"))
    check("\"screen\" is off while the timer runs", j.get("screen") == "off")
    dev.cmd("screen on")
    dev.cmd("sleep off")

    # ------------------------------------------------------------------ TCP
    print("\nTCP :23")
    host = a.host

    def tcp(timeout=1.5):
        s = socket.create_connection((host, 23), timeout=5)
        s.settimeout(timeout)
        return s

    def drain(s, timeout=1.5):
        s.settimeout(timeout)
        data = b""
        try:
            while True:
                chunk = s.recv(4096)
                if not chunk:
                    break
                data += chunk
        except (socket.timeout, ConnectionError, OSError):
            pass
        return data

    c = tcp()
    time.sleep(0.6)
    check("no greeting banner is sent on connect", drain(c, 0.8) == b"")
    c.sendall(b"\xff\xfd\x01\xff\xfb\x03\xff\xfd\x1f\xff\xfa\x1f\x00\x50\x00\x18\xff\xf0screen\r\n")
    data = drain(c)
    check("telnet negotiation is ignored and the command still works",
          re.match(rb"^OK screen=(on|off) wake=\d+ sleep=\S+ time=\d+ up=\d+s\r\n$", data) is not None, data)
    check("...and the device sends no IAC bytes back (never answers negotiation)", b"\xff" not in data, data)
    c.sendall(b"screen on\nscreen\r\n")
    data = drain(c)
    check("two commands in one packet get two replies, each CRLF-terminated",
          data.count(b"\r\n") == 2 and data.startswith(b"OK screen on\r\n"), data)
    c.sendall(b"screen off for nonsense\r\n")
    check("an ERR reply comes back too", drain(c).startswith(b"ERR"))

    c2 = tcp()
    time.sleep(0.4)
    c2.sendall(b"screen\r\n")
    check("a second client works", drain(c2).startswith(b"OK screen="))
    try:
        c.sendall(b"screen\r\n")
        old = drain(c, 2.0)
        closed = (old == b"")
    except OSError:
        closed = True
    check("...and it REPLACED the first (the old one is closed)", closed)
    c2.close()
    try:
        c.close()
    except OSError:
        pass

    # ------------------------------------------------------------------ refusals
    if a.check_refusals:
        print("\nrefused on the network (--check-refusals)")
        for bad in ("reboot", "wifi clear", "wifi set spec-check-ssid", "wifi portal"):
            r = dev.cmd(bad)
            check("%-26s -> refused" % bad, r.startswith("ERR"), r)
        time.sleep(2)
        check("device still up after those", dev.status() is not None)
    else:
        print("\n(skipped: refusals of reboot / wifi ... - add --check-refusals)")

    # ------------------------------------------------------------------ idle
    if a.slow:
        print("\nTCP idle timeout (--slow, ~5.5 min)")
        c = tcp()
        c.sendall(b"screen\r\n")
        drain(c, 1.0)
        t0 = time.time()
        closed_at = None
        c.settimeout(10)
        while time.time() - t0 < 330:
            try:
                if c.recv(100) == b"":
                    closed_at = time.time() - t0
                    break
            except socket.timeout:
                continue
            except (ConnectionError, OSError):
                closed_at = time.time() - t0
                break
        check("an idle client is closed after ~5 minutes",
              closed_at is not None and 290 <= closed_at <= 320, closed_at)
    else:
        print("(skipped: 5-minute TCP idle close - add --slow)")


if __name__ == "__main__":
    sys.exit(main())
