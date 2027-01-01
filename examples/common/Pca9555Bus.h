// The I2C callbacks of the driver on the shared bus of testkit/, for Arduino and ESP-IDF.
#pragma once

#include <PCA9555/Config.h>

#include "testkit/testkit_i2c.h"

namespace pca9555_bus {

/// Only a transfer that never reached the chip is NOT_ATTEMPTED. After every other error nobody knows what the chip has taken.
inline PCA9555::TransportResult answer(const testkit::I2cResult& r, size_t txSize) {
  using PCA9555::TransportCode;
  using PCA9555::WriteEffect;
  if (r.ok()) return PCA9555::TransportResult::Ok(txSize, r.received);
  const TransportCode code = r.cause == testkit::I2cCause::Nack      ? TransportCode::NACK_ADDRESS  // only from probe()
                             : r.cause == testkit::I2cCause::Timeout ? TransportCode::TIMEOUT
                                                                     : TransportCode::IO_ERROR;
  return PCA9555::TransportResult::Error(code, r.raw, r.noEffect() ? WriteEffect::NOT_ATTEMPTED : WriteEffect::MAY_HAVE_COMMITTED);
}
/// The same for a transfer that the driver does not know, like a probe.
inline PCA9555::Status status(const testkit::I2cResult& r) {
  using PCA9555::Err;
  if (r.ok()) return PCA9555::Status::Ok();
  if (r.cause == testkit::I2cCause::Nack) return PCA9555::Status::Error(Err::I2C_NACK_ADDR, "Nobody answers at this address", r.raw);
  return PCA9555::Status::Error(r.cause == testkit::I2cCause::Timeout ? Err::I2C_TIMEOUT : Err::I2C_ERROR, "I2C error", r.raw);
}
inline PCA9555::TransportResult write(uint8_t address, const uint8_t* data, size_t size, uint32_t limitMs, void* user) {
  return answer(static_cast<testkit::I2cBus*>(user)->write(address, data, size, limitMs), size);
}
inline PCA9555::TransportResult writeRead(uint8_t address, const uint8_t* tx, size_t txSize, uint8_t* rx, size_t rxSize, uint32_t limitMs, void* user) {
  return answer(static_cast<testkit::I2cBus*>(user)->transfer(address, tx, txSize, rx, rxSize, limitMs), txSize);
}
inline PCA9555::TransportResult read(uint8_t address, uint8_t* data, size_t size, uint32_t limitMs, void* user) {
  return answer(static_cast<testkit::I2cBus*>(user)->read(address, data, size, limitMs), 0);
}

/// The bus must live as long as the driver uses it.
inline void connect(PCA9555::Config& config, testkit::I2cBus& bus) {
  config.i2cWrite = write;
  config.i2cWriteRead = writeRead;
  config.i2cRead = read;  // only for readSelectedRegister()
  config.i2cUser = &bus;
}

}  // namespace pca9555_bus
