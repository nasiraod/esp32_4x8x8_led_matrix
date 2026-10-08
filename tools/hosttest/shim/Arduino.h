// Just enough Arduino for knobui.cpp and the real display_mgr.h / otamgr.h to
// compile on a host. Not a general emulation - only what those files touch.
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stddef.h>
#include <string>

class String {
 public:
  std::string s;
  String() {}
  String(const char *c) : s(c ? c : "") {}
  String(int v) : s(std::to_string(v)) {}
  String(unsigned v) : s(std::to_string(v)) {}
  String(long v) : s(std::to_string(v)) {}
  String(unsigned long v) : s(std::to_string(v)) {}
  size_t length() const { return s.size(); }
  const char *c_str() const { return s.c_str(); }
  bool isEmpty() const { return s.empty(); }
  String &operator+=(const String &o) { s += o.s; return *this; }
  bool operator==(const String &o) const { return s == o.s; }
  bool operator==(const char *c) const { return s == c; }
  bool operator!=(const String &o) const { return s != o.s; }
};
inline String operator+(const String &a, const String &b) { String r; r.s = a.s + b.s; return r; }
inline String operator+(const String &a, const char *b)   { String r; r.s = a.s + b; return r; }
inline String operator+(const char *a, const String &b)   { String r; r.s = std::string(a) + b.s; return r; }

// The test drives time by hand.
unsigned long millis();
