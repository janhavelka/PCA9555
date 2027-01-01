// Diagnostic console of the PCA9555, one source for Arduino, ESP-IDF and the PC test.
#pragma once

#include <PCA9555/PCA9555.h>

#include "testkit/testkit_console.h"
#include "testkit/testkit_i2c.h"

/// What the main program gives to the console.
struct Pca9555Board {
  testkit::Port& port;
  testkit::I2cBus& bus;
  const char* commit;              // 40 digits or "unknown"
  const char* gitStatus;           // clean, dirty or unknown
  uint8_t address = 0x20;          // of the chip at the start
  uint16_t safeOutputs = 0xFFFF;   // for the command "safe"
  uint16_t safeDirections = 0xFFFF;
};

/// One object per program, because the rows of the table reach it through a pointer.
class Pca9555Console {
 public:
  explicit Pca9555Console(const Pca9555Board& mainBoard);

  /// Frees the bus and reads the settings of the chip, writes nothing. Port and bus must have begun.
  void start();
  /// One turn of the loop.
  void poll() { console.poll(); }
  /// For the PC test.
  static const testkit::Row* table(size_t& rows);

  // ---------------------------------------------------------------- for the rows
  /// Tells the console what every write did and lets it read its input after each transfer. Driver and rows use the bus only through it.
  class ReportedBus final : public testkit::I2cBus {
   public:
    explicit ReportedBus(Pca9555Console& owner) : owner_(owner) {}
    testkit::I2cResult transfer(uint8_t address, const uint8_t* tx, size_t txSize, uint8_t* rx, size_t rxSize, uint32_t limitMs) override;
    testkit::I2cResult probe(uint8_t address, uint32_t limitMs) override { return owner_.board.bus.probe(address, limitMs); }
    testkit::I2cReset reset(bool nineOnes = false) override { return owner_.board.bus.reset(nineOnes); }

   private:
    Pca9555Console& owner_;
  };

  const Pca9555Board board;
  const testkit::Identity identity;
  testkit::Console console;
  ReportedBus bus;
  PCA9555::PCA9555 chip;
  uint32_t request = 0;              // number of the last operation
  uint8_t selected = board.address;  // for the next init
  uint8_t answered = board.address;  // the PCA9555 that has answered last
};
