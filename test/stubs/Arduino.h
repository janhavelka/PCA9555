/// @file Arduino.h
/// @brief Minimal Arduino stub for native testing
#pragma once

#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>
#include <cstdlib>

// Basic types
using byte = uint8_t;

// Timing stubs
inline uint32_t gMillisValue = 0;
inline void setMillis(uint32_t value) { gMillisValue = value; }
inline uint32_t millis() { return gMillisValue; }
inline uint32_t micros() { return 0; }
inline void delay(uint32_t ms) { (void)ms; }
inline void delayMicroseconds(uint32_t us) { (void)us; }
inline void yield() {}

// Board functions referenced by the bring-up CLI, unused in host tests.
inline constexpr int OUTPUT = 1, INPUT_PULLUP = 2, HIGH = 1, LOW = 0;
inline void pinMode(int, int) {}
inline void digitalWrite(int, int) {}
inline int digitalRead(int) { return HIGH; }
struct EspClass {
  const char* getCoreVersion() const { return "host"; }
  const char* getSdkVersion() const { return "host"; }
};
inline EspClass ESP;

// Serial stub
class SerialClass {
public:
  void begin(uint32_t baud) { (void)baud; }
  void print(const char* s) { (void)s; }
  void print(int) {}
  void println(const char* s = "") { (void)s; }
  void flush() {}
  char output[512] = {};
  template <typename... Args>
  void printf(const char* fmt, Args... args) {
    const size_t used = std::strlen(output);
    std::snprintf(output + used, sizeof(output) - used, fmt, args...);
  }
  int available() { return 0; }
  int read() { return -1; }
  operator bool() { return true; }
};

extern SerialClass Serial;

// String class (minimal stub)
class String {
public:
  String() = default;
  String(const char* s) : _data(s ? s : "") {}
  const char* c_str() const { return _data.c_str(); }
  size_t length() const { return _data.length(); }
  void reserve(size_t length) { _data.reserve(length); }
  void remove(size_t start) { _data.erase(start); }
  void trim() {
    _data.erase(0, _data.find_first_not_of(" \t\r\n"));
    _data.erase(_data.find_last_not_of(" \t\r\n") + 1U);
  }
  bool operator==(const char* text) const { return _data == text; }
  bool operator!=(const char* text) const { return _data != text; }
  bool endsWith(const char* suffix) const {
    const size_t len = std::strlen(suffix);
    return len <= length() && _data.compare(length() - len, len, suffix) == 0;
  }
  bool startsWith(const char* prefix) const {
    return _data.find(prefix) == 0;
  }
  String substring(size_t start) const {
    return String(_data.substr(start).c_str());
  }
  int toInt() const { return std::stoi(_data); }
  String& operator+=(char c) { _data += c; return *this; }
  String& operator+=(const char* s) { _data += s; return *this; }
private:
  std::string _data;
};
