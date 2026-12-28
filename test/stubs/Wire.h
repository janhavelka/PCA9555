/// @file Wire.h
/// @brief Minimal Wire stub for native testing
#pragma once

#include <cstdint>
#include <cstddef>

class TwoWire {
public:
  bool begin(int sda = -1, int scl = -1, uint32_t freq = 0) {
    (void)sda;
    (void)scl;
    (void)freq;
    return _beginResult;
  }
  void setTimeOut(uint32_t timeoutMs) { _timeoutMs = timeoutMs; }
  uint32_t getTimeOut() const { return _timeoutMs; }

  void beginTransmission(uint8_t) {}
  size_t write(const uint8_t* data, size_t len) {
    if (len != 0U) _lastCommand = data[0];
    return len;
  }
  uint8_t lastCommand() const { return _lastCommand; }
  uint8_t endTransmission(bool stop = true) { (void)stop; return _endTransmissionResult; }

  size_t requestFrom(uint8_t addr, size_t len) {
    (void)addr;
    _remaining = _requestFromOverrideEnabled ? _requestFromOverride : len;
    return _remaining;
  }

  int available() const { return static_cast<int>(_remaining); }
  int read() {
    if (_remaining == 0U) return -1;
    --_remaining;
    return 0;
  }

  void _setEndTransmissionResult(uint8_t result) { _endTransmissionResult = result; }
  void _clearEndTransmissionResult() { _endTransmissionResult = 0; }
  void _setRequestFromResult(size_t len) {
    _requestFromOverrideEnabled = true;
    _requestFromOverride = len;
  }
  void _setBeginResult(bool result) { _beginResult = result; }

private:
  uint8_t _lastCommand = 0;
  size_t _remaining = 0;
  uint32_t _timeoutMs = 0;
  uint8_t _endTransmissionResult = 0;
  bool _requestFromOverrideEnabled = false;
  size_t _requestFromOverride = 0;
  bool _beginResult = true;
};

inline TwoWire Wire;
