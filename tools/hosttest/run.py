#!/usr/bin/env python3
"""Build and run the host-side knob tests. See README.md in this directory.

    python tools/hosttest/run.py

Needs any C++17 compiler. Tries g++, then clang++, then zig (pip install ziglang).
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.normpath(os.path.join(HERE, "..", "..", "src"))


def find_compiler():
    for name in ("g++", "clang++"):
        if shutil.which(name):
            return [name]
    # Ask it to run rather than just import it: a half-deleted install still
    # imports fine and then fails with a confusing error.
    probe = [sys.executable, "-m", "ziglang", "version"]
    try:
        if subprocess.run(probe, capture_output=True).returncode == 0:
            return [sys.executable, "-m", "ziglang", "c++"]
    except OSError:
        pass
    return None


# Each test: its source, and the repo files it compiles against. knob tests need
# a fake Display; the spec-grammar tests are a pure header and need nothing.
TESTS = [
    ("test_knob.cpp", ["fake_display.cpp"], [os.path.join(SRC, "knobui.cpp")]),
    ("test_spec.cpp", [], []),
]


def run_one(cc, name, local_extra, repo_extra):
    out_dir = tempfile.mkdtemp(prefix="hosttest_")
    exe = os.path.join(out_dir, name.replace(".cpp", ".exe" if os.name == "nt" else ""))

    cmd = cc + [
        "-std=c++17", "-Wall", "-Wextra", "-Wno-unused-parameter",
        "-I", os.path.join(HERE, "shim"),     # a stand-in Arduino.h, found before any real one
        "-I", SRC,
        os.path.join(HERE, name),
    ] + [os.path.join(HERE, f) for f in local_extra] + repo_extra + ["-o", exe]

    build = subprocess.run(cmd, capture_output=True, text=True)
    if build.returncode != 0:
        print(build.stdout + build.stderr)
        return build.returncode

    # zig compiles its own libc++ the first time and is very chatty about it, so
    # show only diagnostics that point at our files.
    ours = re.compile(r"(knobui|encoder_decode|specparse|test_knob|test_spec|fake_display)\.(cpp|h):\d+")
    for line in build.stderr.splitlines():
        if ours.search(line) and "warning" in line:
            print(line)

    try:
        print("=== %s ===" % name)
        return subprocess.run([exe]).returncode
    finally:
        shutil.rmtree(out_dir, ignore_errors=True)


def main():
    cc = find_compiler()
    if not cc:
        print("No C++ compiler found. Install one, or:  pip install ziglang")
        return 2
    failed = 0
    for name, local_extra, repo_extra in TESTS:
        if run_one(cc, name, local_extra, repo_extra) != 0:
            failed += 1
    print()
    print("ALL TEST FILES PASSED" if not failed else "%d TEST FILE(S) FAILED" % failed)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
