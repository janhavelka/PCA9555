// A PCA9555 on the shared bus, for the tests on a PC. Written after TI SCPS131J, so it uses nothing of the driver.
#pragma once

#include <functional>
#include <vector>

#include "common/testkit/testkit_i2c.h"

class Pca9555Model final : public testkit::I2cBus {
 public:
  using Settings = std::vector<uint8_t>;

  // ---------------------------------------------------------------- the chip
  uint8_t address = 0x20;
  uint8_t outside[2] = {0xFF, 0xFF};  // level of a pin that is an input. The chip has pull-ups of 100 kOhm
  uint8_t reg[8];                     // registers 2 to 7 (Table 8-3), 0 and 1 are not used
  uint8_t pointer = 0;                // the command byte of the last transfer (8.5.2.2)
  uint32_t ms = 0;                    // the clock of the board. Each transfer takes 1 ms

  Pca9555Model() { restart(); }
  /// Power off and on (8.3.1). Nobody tells the driver.
  void restart() {
    for (uint8_t i = 0; i < 8; ++i) reg[i] = i == 4 || i == 5 ? 0x00 : 0xFF;
    pointer = 0;
    if (onChange) onChange();
  }
  uint8_t pins(uint8_t port) const { return static_cast<uint8_t>((reg[2 + port] & ~reg[6 + port]) | (outside[port] & reg[6 + port])); }
  /// Latches, polarity, directions.
  Settings settings() const { return {reg + 2, reg + 8}; }
  std::function<void()> onChange;  // after each byte that the chip has taken

  // ---------------------------------------------------------------- faults
  uint32_t transfers = 0;
  uint32_t failFrom = 0, failures = 0;  // these transfers end with a timeout
  bool chipHears = false;               // but the chip has taken them
  bool isDead = false;                  // no pull-ups: every transfer ends with a timeout
  uint32_t flipAt = UINT32_MAX;         // in this transfer bit 0 of the last written byte is wrong, and nobody says so
  bool flipPort0 = false;               // of the byte before it, if two are written
  testkit::I2cLines lines = testkit::I2cLines::Free;
  std::function<void(uint32_t)> beforeTransfer;

  // ---------------------------------------------------------------- the bus
  testkit::I2cResult transfer(uint8_t to, const uint8_t* tx, size_t txSize, uint8_t* rx, size_t rxSize, uint32_t) override {
    if (beforeTransfer) beforeTransfer(transfers);
    const uint32_t number = transfers++;
    ++ms;
    const bool fails = number - failFrom < failures;
    if (isDead || (fails && !chipHears)) return result(testkit::I2cCause::Timeout);
    if (to != address) return result(testkit::I2cCause::Error);
    if (txSize) pointer = tx[0];
    if (pointer > 7) return result(testkit::I2cCause::Error);
    for (size_t i = 1; i < txSize; ++i, pointer ^= 1) {  // the two registers of a pair take turns (8.5.2.4)
      if (pointer > 1) reg[pointer] = static_cast<uint8_t>(tx[i] ^ (number == flipAt && i + 1 + (flipPort0 && txSize > 2) == txSize));
      if (onChange) onChange();
    }
    for (size_t i = 0; i < rxSize; ++i) {
      const uint8_t from = static_cast<uint8_t>(pointer ^ (i & 1));
      rx[i] = from < 2 ? static_cast<uint8_t>(pins(from) ^ reg[4 + from]) : reg[from];
    }
    testkit::I2cResult r = result(fails ? testkit::I2cCause::Timeout : testkit::I2cCause::Ok);
    r.received = rxSize;
    return r;
  }
  testkit::I2cResult probe(uint8_t to, uint32_t) override {
    return result(isDead ? testkit::I2cCause::Timeout : to == address ? testkit::I2cCause::Ok : testkit::I2cCause::Nack);
  }
  testkit::I2cReset reset(bool) override { return {lines, 0}; }

 private:
  static testkit::I2cResult result(testkit::I2cCause cause) {
    testkit::I2cResult r;
    r.cause = cause;
    r.sent = true;
    r.maybeNack = cause == testkit::I2cCause::Error;
    r.raw = cause == testkit::I2cCause::Ok ? 0 : cause == testkit::I2cCause::Timeout ? 263 : -1;
    return r;
  }
};
