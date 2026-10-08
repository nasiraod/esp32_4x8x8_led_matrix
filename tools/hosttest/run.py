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
    try:
        import ziglang  # noqa: F401
        return [sys.executable, "-m", "ziglang", "c++"]
    except ImportError:
        return None


def main():
    cc = find_compiler()
    if not cc:
        print("No C++ compiler found. Install one, or:  pip install ziglang")
        return 2

    out_dir = tempfile.mkdtemp(prefix="knobtest_")
    exe = os.path.join(out_dir, "test_knob.exe" if os.name == "nt" else "test_knob")

    cmd = cc + [
        "-std=c++17", "-Wall", "-Wextra", "-Wno-unused-parameter",
        "-I", os.path.join(HERE, "shim"),     # a stand-in Arduino.h, found before any real one
        "-I", SRC,
        os.path.join(HERE, "test_knob.cpp"),
        os.path.join(HERE, "fake_display.cpp"),
        os.path.join(SRC, "knobui.cpp"),      # the REAL knob UI, unmodified
        "-o", exe,
    ]
    build = subprocess.run(cmd, capture_output=True, text=True)
    if build.returncode != 0:
        print(build.stdout + build.stderr)
        return build.returncode

    # zig compiles its own libc++ the first time and is very chatty about it, so
    # show only diagnostics that point at our files.
    ours = re.compile(r"(knobui|encoder_decode|test_knob|fake_display)\.(cpp|h):\d+")
    for line in build.stderr.splitlines():
        if ours.search(line) and "warning" in line:
            print(line)

    try:
        return subprocess.run([exe]).returncode
    finally:
        shutil.rmtree(out_dir, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
