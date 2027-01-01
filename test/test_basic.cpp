/// @file test_basic.cpp
/// @brief Native behavior and fault-injection tests for the passive PCA9555 driver.

#include <cstddef>
#include <cstdint>

#include <unity.h>

#include "PCA9555/PCA9555.h"
#include "common/I2cTransport.h"

namespace PCA9555 {

struct PCA9555TestAccess {
  static void checkInvalidPair(uint8_t pair) {
    PCA9555 device;
    device._invalidateShadowPair(PAIR_ALL_WRITABLE);
    device._observed.mismatchPairs = PAIR_ALL_WRITABLE;
    const RegisterImage before = device._shadow;
    device._establishShadowPair(pair, 0x1234U);
    TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.shadowValidPairs());
    TEST_ASSERT_EQUAL_HEX8(PAIR_ALL_WRITABLE, device.uncertainPairs());
    TEST_ASSERT_EQUAL_HEX16(before.outputs, device._shadow.outputs);
    TEST_ASSERT_EQUAL_HEX16(before.polarity, device._shadow.polarity);
    TEST_ASSERT_EQUAL_HEX16(before.directions, device._shadow.directions);
    TEST_ASSERT_EQUAL_HEX8(0U, device._knownRegs);

    device._recordPairObservation(pair, 0x1234U, 100U);
    TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device._observed.validPairs);
    TEST_ASSERT_EQUAL_HEX8(PAIR_ALL_WRITABLE, device._observed.mismatchPairs);
    TEST_ASSERT_EQUAL_HEX8(PAIR_ALL_WRITABLE, device._observed.uncertainPairs);
    TEST_ASSERT_EQUAL_UINT32(0U, device._observed.observedAtMs);
  }
};

}  // namespace PCA9555

using namespace PCA9555;

namespace {

static constexpr size_t FAKE_LOG_CAPACITY = 128U;
static constexpr size_t FAKE_BUFFER_CAPACITY = 8U;

struct FakeTransaction {
  char type = '?';
  uint8_t address = 0;
  uint8_t reg = 0;
  uint32_t timeoutMs = 0;
  uint8_t tx[FAKE_BUFFER_CAPACITY] = {};
  size_t txLen = 0;
  uint8_t rx[FAKE_BUFFER_CAPACITY] = {};
  size_t rxRequested = 0;
  size_t rxProduced = 0;
  size_t dataBytesApplied = 0;
  TransportResult result{};
};

struct FakeFault {
  bool armed = false;
  char type = '?';
  uint8_t reg = 0;
  TransportResult result{};
  size_t dataBytesToApply = 0;
  size_t rxBytesToProduce = 0;
  size_t txLen = 0;  // Zero matches any length.
};

struct FakeBus {
  uint32_t nowMs = 1000U;
  uint8_t address = cmd::BASE_ADDRESS;
  bool present = true;
  bool enforceAddress = true;
  uint8_t pointer = 0;
  uint32_t writeCalls = 0;
  uint32_t readCalls = 0;
  size_t transactionCount = 0;
  FakeTransaction transactions[FAKE_LOG_CAPACITY] = {};
  FakeFault fault{};

  uint8_t regs[8] = {
      0xFF, 0xFF,  // Inputs, externally driven in the fake.
      0xFF, 0xFF,  // Output latches.
      0x00, 0x00,  // Polarity.
      0xFF, 0xFF   // Directions: all inputs.
  };
};

uint8_t pairedRegisterAt(uint8_t startReg, size_t offset) {
  return static_cast<uint8_t>((startReg & 0xFEU) |
      ((startReg + static_cast<uint8_t>(offset)) & 0x01U));
}

uint8_t readableRegister(const FakeBus& bus, uint8_t reg) {
  if (reg == cmd::REG_INPUT_PORT_0) {
    return static_cast<uint8_t>(bus.regs[reg] ^ bus.regs[cmd::REG_POLARITY_INV_0]);
  }
  if (reg == cmd::REG_INPUT_PORT_1) {
    return static_cast<uint8_t>(bus.regs[reg] ^ bus.regs[cmd::REG_POLARITY_INV_1]);
  }
  return reg <= cmd::REG_CONFIG_PORT_1 ? bus.regs[reg] : 0xFFU;
}

void copyBytes(uint8_t* dst, size_t capacity, const uint8_t* src, size_t len) {
  if (dst == nullptr || src == nullptr) {
    return;
  }
  const size_t count = len < capacity ? len : capacity;
  for (size_t i = 0; i < count; ++i) {
    dst[i] = src[i];
  }
}

FakeTransaction* beginTransaction(FakeBus& bus, char type, uint8_t address,
                                  uint32_t timeoutMs, const uint8_t* tx,
                                  size_t txLen, size_t rxRequested) {
  if (bus.transactionCount >= FAKE_LOG_CAPACITY) {
    return nullptr;
  }
  FakeTransaction& transaction = bus.transactions[bus.transactionCount++];
  transaction = FakeTransaction{};
  transaction.type = type;
  transaction.address = address;
  transaction.timeoutMs = timeoutMs;
  transaction.reg = tx != nullptr && txLen > 0U ? tx[0] : 0U;
  transaction.txLen = txLen;
  transaction.rxRequested = rxRequested;
  copyBytes(transaction.tx, FAKE_BUFFER_CAPACITY, tx, txLen);
  return &transaction;
}

size_t applyWriteData(FakeBus& bus, const uint8_t* data, size_t len,
                      size_t maximumDataBytes) {
  if (data == nullptr || len < 2U || data[0] > cmd::REG_CONFIG_PORT_1) {
    return 0U;
  }
  const size_t available = len - 1U;
  const size_t count = maximumDataBytes < available ? maximumDataBytes : available;
  size_t applied = 0U;
  for (size_t i = 0; i < count; ++i) {
    const uint8_t reg = pairedRegisterAt(data[0], i);
    if (reg != cmd::REG_INPUT_PORT_0 && reg != cmd::REG_INPUT_PORT_1) {
      bus.regs[reg] = data[i + 1U];
      ++applied;
    }
  }
  return applied;
}

void fillReadData(FakeBus& bus, uint8_t startReg, uint8_t* rx, size_t len) {
  for (size_t i = 0; i < len; ++i) {
    rx[i] = readableRegister(bus, pairedRegisterAt(startReg, i));
  }
}

bool matchingFault(const FakeBus& bus, char type, uint8_t reg, size_t txLen) {
  return bus.fault.armed && bus.fault.type == type && bus.fault.reg == reg &&
      (bus.fault.txLen == 0U || bus.fault.txLen == txLen);
}

TransportResult fakeWrite(uint8_t address, const uint8_t* data, size_t len,
                          uint32_t timeoutMs, void* user) {
  FakeBus& bus = *static_cast<FakeBus*>(user);
  ++bus.writeCalls;
  FakeTransaction* transaction =
      beginTransaction(bus, 'W', address, timeoutMs, data, len, 0U);
  if (data == nullptr || len == 0U) {
    return TransportResult::Error(TransportCode::IO_ERROR, -100,
                                  WriteEffect::NOT_ATTEMPTED);
  }
  if (!bus.present || (bus.enforceAddress && address != bus.address)) {
    const TransportResult result = TransportResult::Error(
        TransportCode::NACK_ADDRESS, -101, WriteEffect::NOT_ATTEMPTED);
    if (transaction != nullptr) transaction->result = result;
    return result;
  }

  if (matchingFault(bus, 'W', data[0], len)) {
    const FakeFault fault = bus.fault;
    bus.fault.armed = false;
    if (fault.result.completedTxBytes >= 1U) {
      bus.pointer = data[0];
    }
    const size_t applied = applyWriteData(bus, data, len, fault.dataBytesToApply);
    if (transaction != nullptr) {
      transaction->dataBytesApplied = applied;
      transaction->result = fault.result;
    }
    return fault.result;
  }

  bus.pointer = data[0];
  const size_t applied = applyWriteData(bus, data, len, len - 1U);
  const TransportResult result{TransportCode::OK, 0, WriteEffect::COMMITTED,
                               len, 0U};
  if (transaction != nullptr) {
    transaction->dataBytesApplied = applied;
    transaction->result = result;
  }
  return result;
}

TransportResult fakeWriteRead(uint8_t address, const uint8_t* tx, size_t txLen,
                              uint8_t* rx, size_t rxLen, uint32_t timeoutMs,
                              void* user) {
  FakeBus& bus = *static_cast<FakeBus*>(user);
  ++bus.readCalls;
  FakeTransaction* transaction =
      beginTransaction(bus, 'R', address, timeoutMs, tx, txLen, rxLen);
  if (tx == nullptr || txLen == 0U || rx == nullptr || rxLen == 0U) {
    return TransportResult::Error(TransportCode::IO_ERROR, -102,
                                  WriteEffect::NOT_ATTEMPTED);
  }
  if (!bus.present || (bus.enforceAddress && address != bus.address)) {
    const TransportResult result = TransportResult::Error(
        TransportCode::NACK_ADDRESS, -103, WriteEffect::NOT_ATTEMPTED);
    if (transaction != nullptr) transaction->result = result;
    return result;
  }

  if (matchingFault(bus, 'R', tx[0], txLen)) {
    const FakeFault fault = bus.fault;
    bus.fault.armed = false;
    if (fault.result.completedTxBytes >= txLen ||
        fault.result.completedRxBytes != 0U ||
        fault.result.writeEffect != WriteEffect::NOT_ATTEMPTED) {
      bus.pointer = tx[0];
    }
    const size_t produced = fault.rxBytesToProduce < rxLen
        ? fault.rxBytesToProduce : rxLen;
    fillReadData(bus, tx[0], rx, produced);
    if (transaction != nullptr) {
      transaction->rxProduced = produced;
      copyBytes(transaction->rx, FAKE_BUFFER_CAPACITY, rx, produced);
      transaction->result = fault.result;
    }
    return fault.result;
  }

  bus.pointer = tx[0];
  fillReadData(bus, tx[0], rx, rxLen);
  const TransportResult result = TransportResult::Ok(txLen, rxLen);
  if (transaction != nullptr) {
    transaction->rxProduced = rxLen;
    copyBytes(transaction->rx, FAKE_BUFFER_CAPACITY, rx, rxLen);
    transaction->result = result;
  }
  return result;
}

uint32_t fakeNowMs(void* user) {
  return static_cast<FakeBus*>(user)->nowMs;
}

Config makeConfig(FakeBus& bus) {
  Config config;
  config.i2cWrite = fakeWrite;
  config.i2cWriteRead = fakeWriteRead;
  config.i2cUser = &bus;
  config.nowMs = fakeNowMs;
  config.timeUser = &bus;
  config.i2cAddress = bus.address;
  config.i2cTimeoutMs = 10U;
  return config;
}

void clearTransactions(FakeBus& bus) {
  bus.transactionCount = 0U;
}

uint32_t busTraffic(const FakeBus& bus) {
  return bus.readCalls + bus.writeCalls;
}

void armWriteFault(FakeBus& bus, uint8_t reg, TransportCode code,
                   WriteEffect effect, size_t dataBytesApplied,
                   int32_t detail = -200) {
  const size_t completedTxBytes = effect == WriteEffect::NOT_ATTEMPTED
      ? 0U : 1U + dataBytesApplied;
  bus.fault = FakeFault{
      true, 'W', reg,
      TransportResult::Error(code, detail, effect, completedTxBytes, 0U),
      dataBytesApplied, 0U};
}

void armReadFault(FakeBus& bus, uint8_t reg, TransportCode code,
                  size_t rxBytesProduced = 0U, int32_t detail = -201,
                  WriteEffect commandEffect = WriteEffect::COMMITTED,
                  size_t completedTxBytes = 1U) {
  bus.fault = FakeFault{
      true, 'R', reg,
      TransportResult::Error(code, detail, commandEffect,
                             completedTxBytes, rxBytesProduced),
      0U, rxBytesProduced};
}

void fakePowerCycle(FakeBus& bus) {
  // TI SCPS131J, Tables 8-3 through 8-7. Keep POR independent of the driver.
  bus.regs[0x02U] = 0xFFU;
  bus.regs[0x03U] = 0xFFU;
  bus.regs[0x04U] = 0x00U;
  bus.regs[0x05U] = 0x00U;
  bus.regs[0x06U] = 0xFFU;
  bus.regs[0x07U] = 0xFFU;
  bus.pointer = 0U;
}

RegisterImage image(uint16_t outputs = 0xA55AU,
                    uint16_t polarity = 0x1122U,
                    uint16_t directions = 0xF00FU) {
  return RegisterImage{outputs, polarity, directions};
}

void assertTransaction(const FakeBus& bus, size_t index, char type,
                       uint8_t reg) {
  TEST_ASSERT_TRUE(index < bus.transactionCount);
  TEST_ASSERT_EQUAL_CHAR(type, bus.transactions[index].type);
  TEST_ASSERT_EQUAL_HEX8(reg, bus.transactions[index].reg);
}

void assertPairWrite(const FakeBus& bus, size_t index, uint8_t reg,
                     uint8_t port0, uint8_t port1) {
  assertTransaction(bus, index, 'W', reg);
  const uint8_t expected[] = {reg, port0, port1};
  TEST_ASSERT_EQUAL_UINT(sizeof(expected), bus.transactions[index].txLen);
  TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, bus.transactions[index].tx, sizeof(expected));
}

OperationResult takeResult(PCA9555::PCA9555& device, uint32_t requestId) {
  OperationResult result;
  TEST_ASSERT_TRUE(device.takeOperationResult(requestId, result).ok());
  TEST_ASSERT_EQUAL_UINT32(requestId, result.requestId);
  return result;
}

OperationResult applyImage(PCA9555::PCA9555& device, FakeBus& bus,
                           const RegisterImage& expected,
                           uint32_t requestId = 1U,
                           uint32_t nowMs = 100U) {
  (void)bus;
  TEST_ASSERT_TRUE(device.startApplyImage(requestId, expected, nowMs, 100U).inProgress());
  uint8_t used = 0U;
  TEST_ASSERT_TRUE(device.pollOperation(requestId, nowMs, 8U, used).ok());
  TEST_ASSERT_EQUAL_UINT8(8U, used);
  return takeResult(device, requestId);
}

void bindAndApply(PCA9555::PCA9555& device, FakeBus& bus,
                  const RegisterImage& expected = image()) {
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  const OperationResult result = applyImage(device, bus, expected);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::SUCCEEDED),
                          static_cast<uint8_t>(result.outcome));
}

void assertBusSilentSince(const FakeBus& bus, uint32_t before) {
  TEST_ASSERT_EQUAL_UINT32(before, busTraffic(bus));
}

Status attemptCachedRmw(PCA9555::PCA9555& device, uint8_t pair) {
  if (pair == PAIR_OUTPUTS) return device.togglePin(Pin::P00);
  if (pair == PAIR_POLARITY) return device.setInvertBits(pinMask(Pin::P00));
  return device.configureInputBits(pinMask(Pin::P04));
}

uint8_t allWritableExcept(uint8_t pair) {
  return static_cast<uint8_t>(
      static_cast<uint8_t>(PAIR_ALL_WRITABLE) & static_cast<uint8_t>(~pair));
}

// PCA9555-DRV-001: restore the low latch on P00 before enabling it again.
constexpr RegisterImage INPUT_UPDATE_IMAGE{0x5AFCU, 0x0000U, 0x3CF8U};

struct InputUpdate {
  Status (*run)(PCA9555::PCA9555&);
  uint8_t direction0;
  uint8_t direction1;
};

constexpr InputUpdate INPUT_UPDATES[] = {
    {[](PCA9555::PCA9555& d) { return d.configureInputBits(0x0002U); },
     0xFAU, 0x3CU},
    {[](PCA9555::PCA9555& d) { return d.setDirection(Pin::P10, Direction::INPUT_MODE); },
     0xF8U, 0x3DU},
    {[](PCA9555::PCA9555& d) { return d.setPinDirection(Pin::P02, true); },
     0xFCU, 0x3CU}};

void prepareInputUpdateAfterPor(PCA9555::PCA9555& device, FakeBus& bus) {
  bindAndApply(device, bus, INPUT_UPDATE_IMAGE);
  fakePowerCycle(bus);
  clearTransactions(bus);
}

void assertInputUpdate(const PCA9555::PCA9555& device, const FakeBus& bus,
                       uint8_t direction0, uint8_t direction1) {
  TEST_ASSERT_EQUAL_UINT(2U, bus.transactionCount);
  assertPairWrite(bus, 0U, 0x02U, 0xFCU, 0x5AU);
  assertPairWrite(bus, 1U, 0x06U, direction0, direction1);
  TEST_ASSERT_EQUAL_HEX8(0xFCU, bus.regs[0x02U]);
  TEST_ASSERT_EQUAL_HEX8(0x5AU, bus.regs[0x03U]);
  TEST_ASSERT_EQUAL_HEX8(direction0, bus.regs[0x06U]);
  TEST_ASSERT_EQUAL_HEX8(direction1, bus.regs[0x07U]);
  TEST_ASSERT_EQUAL_HEX8(PAIR_ALL_WRITABLE, device.shadowValidPairs());
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.uncertainPairs());
}

}  // namespace

void setUp() {}
void tearDown() {}

void test_single_pair_helpers_reject_masks_without_changing_evidence() {
  const uint8_t invalidPairs[] = {PAIR_ALL_WRITABLE, PAIR_ALL,
                                PAIR_OUTPUTS | PAIR_POLARITY, PAIR_NONE, 0x80U};
  for (uint8_t pair : invalidPairs) {
    PCA9555TestAccess::checkInvalidPair(pair);
  }
}

void test_status_and_typed_value_helpers() {
  constexpr PortData ports = PortData::fromCombined(0xA55AU);
  TEST_ASSERT_EQUAL_HEX8(0x5A, ports.port0);
  TEST_ASSERT_EQUAL_HEX8(0xA5, ports.port1);
  TEST_ASSERT_EQUAL_HEX16(0xA55A, ports.combined());
  TEST_ASSERT_TRUE(Status::Ok().ok());
  TEST_ASSERT_TRUE(Status::Error(Err::I2C_BUS, "bus", 7).is(Err::I2C_BUS));
  TEST_ASSERT_EQUAL_STRING("OK", errorName(Err::OK));
  TEST_ASSERT_EQUAL_STRING("I2C_NACK_ADDR", errorName(Err::I2C_NACK_ADDR));
  TEST_ASSERT_EQUAL_STRING("OFFLINE_RESERVED", errorName(Err::OFFLINE));
  TEST_ASSERT_EQUAL_STRING("UNSUPPORTED", errorName(Err::UNSUPPORTED));
  TEST_ASSERT_EQUAL_STRING("UNKNOWN", errorName(static_cast<Err>(0xFFU)));

  const RegisterImage expected{0x8001U, 0U, 0xFFFEU};
  TEST_ASSERT_EQUAL_UINT8(0U, pinIndex(Pin::P00));
  TEST_ASSERT_EQUAL_UINT8(15U, pinIndex(Pin::P17));
  TEST_ASSERT_EQUAL_HEX16(0x0001, pinMask(Pin::P00));
  TEST_ASSERT_EQUAL_HEX16(0x8000, pinMask(Pin::P17));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Port::PORT_1),
                          static_cast<uint8_t>(portOf(Pin::P10)));
  TEST_ASSERT_EQUAL_UINT8(7U, bitOf(Pin::P17));
  TEST_ASSERT_TRUE(isOutput(expected, Pin::P00));
  TEST_ASSERT_FALSE(isOutput(expected, Pin::P17));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Level::HIGH_LEVEL),
                          static_cast<uint8_t>(levelFor(expected, Pin::P17)));
  TEST_ASSERT_TRUE(isValidAddress(0x20U));
  TEST_ASSERT_TRUE(isValidAddress(0x27U));
  TEST_ASSERT_FALSE(isValidAddress(0x1FU));
  TEST_ASSERT_FALSE(isValidAddress(0x28U));

  ObservedState observed{};
  observed.validPairs = PAIR_OUTPUTS;
  TEST_ASSERT_TRUE(observed.valid(PAIR_OUTPUTS));
  TEST_ASSERT_FALSE(observed.valid(PAIR_ALL_WRITABLE));
  TEST_ASSERT_FALSE(observed.valid(PAIR_ALL));
  TEST_ASSERT_FALSE(observed.valid(PAIR_NONE));

  observed.validPairs = PAIR_ALL_WRITABLE;
  TEST_ASSERT_TRUE(observed.valid(PAIR_ALL_WRITABLE));
  TEST_ASSERT_FALSE(observed.valid(PAIR_ALL));
  TEST_ASSERT_FALSE(observed.valid(PAIR_NONE));

  observed.validPairs = PAIR_ALL;
  TEST_ASSERT_TRUE(observed.valid(PAIR_ALL_WRITABLE));
  TEST_ASSERT_TRUE(observed.valid(PAIR_ALL));
  TEST_ASSERT_FALSE(observed.valid(PAIR_NONE));
}

void test_bind_and_begin_are_passive_for_all_valid_addresses() {
  for (uint8_t address = 0x20U; address <= 0x27U; ++address) {
    FakeBus bus;
    bus.address = address;
    PCA9555::PCA9555 device;
    Config config = makeConfig(bus);
    config.i2cAddress = address;
    TEST_ASSERT_TRUE(device.bind(config).ok());
    TEST_ASSERT_TRUE(device.isBound());
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::READY),
                            static_cast<uint8_t>(device.state()));
    TEST_ASSERT_EQUAL_UINT32(0U, busTraffic(bus));

    PCA9555::PCA9555 alias;
    TEST_ASSERT_TRUE(alias.begin(config).ok());
    TEST_ASSERT_TRUE(alias.isBound());
    TEST_ASSERT_EQUAL_UINT32(0U, busTraffic(bus));
  }
}

void test_invalid_rebind_preserves_live_binding_without_io() {
  FakeBus first;
  first.address = 0x23U;
  PCA9555::PCA9555 device;
  Config good = makeConfig(first);
  good.i2cAddress = 0x23U;
  TEST_ASSERT_TRUE(device.bind(good).ok());

  FakeBus second;
  Config bad = makeConfig(second);
  bad.i2cWrite = nullptr;
  TEST_ASSERT_TRUE(device.bind(bad).is(Err::INVALID_CONFIG));
  TEST_ASSERT_TRUE(device.isBound());
  TEST_ASSERT_EQUAL_HEX8(0x23, device.getConfig().i2cAddress);
  TEST_ASSERT_TRUE(device.getConfig().i2cUser == &first);
  TEST_ASSERT_EQUAL_UINT32(0U, busTraffic(first));
  TEST_ASSERT_EQUAL_UINT32(0U, busTraffic(second));

  bad = makeConfig(second);
  bad.i2cAddress = 0x28U;
  TEST_ASSERT_TRUE(device.bind(bad).is(Err::INVALID_CONFIG));
  bad = makeConfig(second);
  bad.i2cTimeoutMs = 0U;
  TEST_ASSERT_TRUE(device.bind(bad).is(Err::INVALID_CONFIG));
  bad.i2cTimeoutMs = MAX_I2C_TIMEOUT_MS + 1U;
  TEST_ASSERT_TRUE(device.bind(bad).is(Err::INVALID_CONFIG));
  TEST_ASSERT_EQUAL_HEX8(0x23, device.getConfig().i2cAddress);
}

void test_successful_live_rebind_is_passive_and_resets_driver_evidence() {
  FakeBus first;
  PCA9555::PCA9555 device;
  bindAndApply(device, first, image());
  armReadFault(first, cmd::REG_OUTPUT_PORT_0, TransportCode::BUS_ERROR, 0U,
               -120);
  PortData outputs{};
  TEST_ASSERT_TRUE(device.readOutputs(outputs).is(Err::I2C_BUS));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::DEGRADED),
                          static_cast<uint8_t>(device.state()));
  TEST_ASSERT_TRUE(device.totalSuccess() > 0U);
  TEST_ASSERT_EQUAL_UINT32(1U, device.totalFailures());
  TEST_ASSERT_TRUE(device.shadowValidPairs() != PAIR_NONE);
  const uint32_t firstTraffic = busTraffic(first);

  FakeBus second;
  second.address = 0x25U;
  const Config replacement = makeConfig(second);
  TEST_ASSERT_TRUE(device.begin(replacement).ok());
  assertBusSilentSince(first, firstTraffic);
  TEST_ASSERT_EQUAL_UINT32(0U, busTraffic(second));
  TEST_ASSERT_TRUE(device.isBound());
  TEST_ASSERT_TRUE(device.getConfig().i2cUser == &second);
  TEST_ASSERT_EQUAL_HEX8(0x25, device.getConfig().i2cAddress);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::READY),
                          static_cast<uint8_t>(device.state()));
  TEST_ASSERT_EQUAL_UINT32(0U, device.totalSuccess());
  TEST_ASSERT_EQUAL_UINT32(0U, device.totalFailures());
  TEST_ASSERT_EQUAL_UINT8(0U, device.consecutiveFailures());
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.shadowValidPairs());
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.uncertainPairs());
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.lastObservedState().validPairs);
  TEST_ASSERT_FALSE(device.operationActive());
  TEST_ASSERT_FALSE(device.operationResultPending());

  TEST_ASSERT_TRUE(device.probe().ok());
  TEST_ASSERT_EQUAL_UINT32(1U, busTraffic(second));
}

void test_probe_is_explicit_one_transfer_and_health_neutral() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  TEST_ASSERT_TRUE(device.probe().ok());
  TEST_ASSERT_EQUAL_UINT32(1U, bus.writeCalls);
  TEST_ASSERT_EQUAL_UINT32(0U, bus.readCalls);
  TEST_ASSERT_EQUAL_UINT32(0U, device.totalSuccess());
  TEST_ASSERT_EQUAL_UINT32(0U, device.totalFailures());
  assertTransaction(bus, 0U, 'W', cmd::REG_CONFIG_PORT_0);

  bus.present = false;
  const uint32_t before = busTraffic(bus);
  const Status status = device.probe();
  TEST_ASSERT_TRUE(status.is(Err::DEVICE_NOT_FOUND));
  TEST_ASSERT_EQUAL_UINT32(before + 1U, busTraffic(bus));
  TEST_ASSERT_EQUAL_UINT32(0U, device.totalFailures());
}

void test_por_default_check_is_explicit_and_non_identity() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  PortData directions{};
  TEST_ASSERT_TRUE(device.checkPorDefaults(directions).ok());
  TEST_ASSERT_EQUAL_HEX16(0xFFFF, directions.combined());
  TEST_ASSERT_EQUAL_UINT32(1U, bus.readCalls);

  bus.regs[cmd::REG_CONFIG_PORT_0] = 0xFEU;
  bus.regs[cmd::REG_CONFIG_PORT_1] = 0x7FU;
  const Status mismatch = device.checkPorDefaults(directions);
  TEST_ASSERT_TRUE(mismatch.is(Err::CONFIG_REG_MISMATCH));
  TEST_ASSERT_EQUAL_INT32(0x7FFE, mismatch.detail);
  TEST_ASSERT_EQUAL_HEX16(0x7FFE, directions.combined());
}

void test_apply_operation_budget_and_exactly_once_result() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  const RegisterImage expected = image();
  const uint32_t before = busTraffic(bus);
  TEST_ASSERT_TRUE(device.startApplyImage(41U, expected, 100U, 50U).inProgress());
  assertBusSilentSince(bus, before);

  uint8_t used = 99U;
  TEST_ASSERT_TRUE(device.pollOperation(41U, 100U, 0U, used).inProgress());
  TEST_ASSERT_EQUAL_UINT8(0U, used);
  assertBusSilentSince(bus, before);

  TEST_ASSERT_TRUE(device.pollOperation(41U, 101U, 1U, used).inProgress());
  TEST_ASSERT_EQUAL_UINT8(1U, used);
  TEST_ASSERT_EQUAL_UINT32(before + 1U, busTraffic(bus));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationPhase::APPLY_POLARITY),
                          static_cast<uint8_t>(device.operationPhase()));

  TEST_ASSERT_TRUE(device.pollOperation(41U, 102U, 8U, used).ok());
  TEST_ASSERT_EQUAL_UINT8(7U, used);
  TEST_ASSERT_FALSE(device.operationActive());
  TEST_ASSERT_TRUE(device.operationResultPending());
  TEST_ASSERT_EQUAL_UINT32(before + 8U, busTraffic(bus));
  assertTransaction(bus, 0U, 'W', cmd::REG_OUTPUT_PORT_0);
  assertTransaction(bus, 1U, 'W', cmd::REG_POLARITY_INV_0);
  assertTransaction(bus, 2U, 'W', cmd::REG_CONFIG_PORT_0);

  TEST_ASSERT_TRUE(device.startVerifyImage(42U, expected, 103U, 50U).is(Err::BUSY));
  OperationResult wrong;
  TEST_ASSERT_TRUE(device.takeOperationResult(42U, wrong).is(Err::BUSY));
  const OperationResult result = takeResult(device, 41U);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationKind::APPLY_IMAGE),
                          static_cast<uint8_t>(result.kind));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::SUCCEEDED),
                          static_cast<uint8_t>(result.outcome));
  TEST_ASSERT_EQUAL_UINT8(8U, result.transactionsUsed);
  TEST_ASSERT_EQUAL_HEX8(PAIR_ALL, result.completedPairs);
  TEST_ASSERT_TRUE(device.takeOperationResult(41U, wrong).is(Err::NO_RESULT));
}

void test_request_identity_rejects_zero_wrong_and_overlapping_ids_bus_silently() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  const uint32_t before = busTraffic(bus);
  TEST_ASSERT_TRUE(device.startApplyImage(0U, image(), 0U, 10U).is(Err::INVALID_PARAM));
  TEST_ASSERT_TRUE(device.startApplyImage(1001U, image(), 0U, 10U).inProgress());
  TEST_ASSERT_TRUE(device.startVerifyImage(1002U, image(), 0U, 10U).is(Err::BUSY));
  uint8_t used = 9U;
  Status status = device.pollOperation(1002U, 0U, 1U, used);
  TEST_ASSERT_TRUE(status.is(Err::BUSY));
  TEST_ASSERT_EQUAL_INT32(static_cast<int32_t>(BusyDetail::REQUEST_ID_MISMATCH),
                          status.detail);
  TEST_ASSERT_EQUAL_UINT8(0U, used);
  TEST_ASSERT_TRUE(device.cancelOperation(1002U).is(Err::BUSY));
  TEST_ASSERT_TRUE(device.timeoutOperation(1002U).is(Err::BUSY));
  assertBusSilentSince(bus, before);

  TEST_ASSERT_TRUE(device.cancelOperation(1001U).ok());
  const OperationResult cancelled = takeResult(device, 1001U);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::CANCELLED),
                          static_cast<uint8_t>(cancelled.outcome));
  TEST_ASSERT_TRUE(device.startVerifyImage(1002U, image(), 1U, 10U).inProgress());
  TEST_ASSERT_TRUE(device.cancelOperation(1002U).ok());
  TEST_ASSERT_EQUAL_UINT32(1002U, takeResult(device, 1002U).requestId);
  OperationResult stale;
  TEST_ASSERT_TRUE(device.takeOperationResult(1001U, stale).is(Err::NO_RESULT));
}

void test_deadline_is_exact_wrap_safe_and_bus_silent() {
  {
    FakeBus bus;
    PCA9555::PCA9555 device;
    TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
    TEST_ASSERT_TRUE(device.startVerifyImage(51U, image(), 100U, 10U).inProgress());
    uint8_t used = 7U;
    const Status status = device.pollOperation(51U, 110U, 0U, used);
    TEST_ASSERT_TRUE(status.is(Err::TIMEOUT));
    TEST_ASSERT_EQUAL_UINT8(0U, used);
    TEST_ASSERT_EQUAL_UINT32(0U, busTraffic(bus));
    const OperationResult result = takeResult(device, 51U);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::TIMED_OUT),
                            static_cast<uint8_t>(result.outcome));
    TEST_ASSERT_EQUAL_UINT8(0U, result.transactionsUsed);
  }

  {
    FakeBus bus;
    PCA9555::PCA9555 device;
    TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
    const uint32_t start = UINT32_MAX - 15U;
    TEST_ASSERT_TRUE(device.startVerifyImage(52U, image(), start, 32U).inProgress());
    uint8_t used = 7U;
    TEST_ASSERT_TRUE(device.pollOperation(52U, UINT32_MAX, 0U, used).inProgress());
    TEST_ASSERT_EQUAL_UINT8(0U, used);
    TEST_ASSERT_TRUE(device.pollOperation(52U, 15U, 0U, used).inProgress());
    TEST_ASSERT_EQUAL_UINT8(0U, used);
    TEST_ASSERT_TRUE(device.pollOperation(52U, 16U, 0U, used).is(Err::TIMEOUT));
    TEST_ASSERT_EQUAL_UINT8(0U, used);
    TEST_ASSERT_EQUAL_UINT32(0U, busTraffic(bus));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::TIMED_OUT),
                            static_cast<uint8_t>(takeResult(device, 52U).outcome));
  }

  {
    FakeBus bus;
    PCA9555::PCA9555 device;
    TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
    TEST_ASSERT_TRUE(device.startVerifyImage(
        53U, image(), 1U, static_cast<uint32_t>(INT32_MAX) + 1U).is(Err::INVALID_PARAM));
    TEST_ASSERT_TRUE(device.startVerifyImage(
        53U, image(), 1U, static_cast<uint32_t>(INT32_MAX)).inProgress());
    TEST_ASSERT_TRUE(device.cancelOperation(53U).ok());
    (void)takeResult(device, 53U);
  }
}

void test_input_cancel_runs_required_pointer_park_before_terminal_result() {
  FakeBus bus;
  bus.regs[cmd::REG_INPUT_PORT_0] = 0x12U;
  bus.regs[cmd::REG_INPUT_PORT_1] = 0x34U;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  TEST_ASSERT_TRUE(device.startReadInputs(61U, 100U, 50U).inProgress());

  uint8_t used = 0U;
  TEST_ASSERT_TRUE(device.pollOperation(61U, 100U, 1U, used).inProgress());
  TEST_ASSERT_EQUAL_UINT8(1U, used);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationPhase::POINTER_PARK),
                          static_cast<uint8_t>(device.operationPhase()));
  TEST_ASSERT_TRUE(device.cancelOperation(61U).inProgress());
  TEST_ASSERT_TRUE(device.operationActive());

  TEST_ASSERT_TRUE(device.pollOperation(61U, 101U, 0U, used).inProgress());
  TEST_ASSERT_EQUAL_UINT8(0U, used);
  TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);

  const Status terminal = device.pollOperation(61U, 102U, 1U, used);
  TEST_ASSERT_TRUE(terminal.is(Err::CANCELLED));
  TEST_ASSERT_EQUAL_UINT8(1U, used);
  TEST_ASSERT_EQUAL_UINT(2U, bus.transactionCount);
  assertTransaction(bus, 0U, 'R', cmd::REG_INPUT_PORT_0);
  assertTransaction(bus, 1U, 'W', cmd::ERRATA_SAFE_CMD);

  const OperationResult result = takeResult(device, 61U);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::CANCELLED),
                          static_cast<uint8_t>(result.outcome));
  TEST_ASSERT_FALSE(result.cleanupRequired);
  TEST_ASSERT_TRUE(result.cleanupAttempted);
  TEST_ASSERT_TRUE(result.cleanupStatus.ok());
  TEST_ASSERT_TRUE(result.observed.valid(PAIR_INPUTS));
  TEST_ASSERT_EQUAL_HEX16(0x3412, result.observed.inputs);
}

void test_input_timeout_runs_pointer_park_and_preserves_timeout_cause() {
  FakeBus bus;
  bus.regs[cmd::REG_INPUT_PORT_0] = 0xA5U;
  bus.regs[cmd::REG_INPUT_PORT_1] = 0x5AU;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  TEST_ASSERT_TRUE(device.startReadInputs(62U, 100U, 2U).inProgress());
  uint8_t used = 0U;
  TEST_ASSERT_TRUE(device.pollOperation(62U, 100U, 1U, used).inProgress());
  TEST_ASSERT_EQUAL_UINT8(1U, used);
  TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationPhase::POINTER_PARK),
                          static_cast<uint8_t>(device.operationPhase()));

  // Deadline processing is CPU-only. With no transfer budget the timeout is
  // latched, but owed pointer cleanup keeps the operation active and bus-silent.
  const Status latched = device.pollOperation(62U, 102U, 0U, used);
  TEST_ASSERT_TRUE(latched.inProgress());
  TEST_ASSERT_EQUAL_UINT8(0U, used);
  TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
  TEST_ASSERT_TRUE(device.operationActive());
  TEST_ASSERT_FALSE(device.operationResultPending());

  const Status status = device.pollOperation(62U, 102U, 1U, used);
  TEST_ASSERT_TRUE(status.is(Err::TIMEOUT));
  TEST_ASSERT_EQUAL_UINT8(1U, used);
  TEST_ASSERT_EQUAL_UINT(2U, bus.transactionCount);
  assertTransaction(bus, 1U, 'W', cmd::ERRATA_SAFE_CMD);
  const OperationResult result = takeResult(device, 62U);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::TIMED_OUT),
                          static_cast<uint8_t>(result.outcome));
  TEST_ASSERT_EQUAL_UINT8(2U, result.transactionsUsed);
  TEST_ASSERT_TRUE(result.cleanupAfterDeadline);
  TEST_ASSERT_TRUE(result.cleanupAttempted);
  TEST_ASSERT_EQUAL_HEX16(0x5AA5, result.observed.inputs);
}

void test_explicit_input_timeout_before_deadline_runs_cleanup_without_late_flag() {
  FakeBus bus;
  bus.regs[cmd::REG_INPUT_PORT_0] = 0x5AU;
  bus.regs[cmd::REG_INPUT_PORT_1] = 0xA5U;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  TEST_ASSERT_TRUE(device.startReadInputs(620U, 100U, 100U).inProgress());

  uint8_t used = 0U;
  TEST_ASSERT_TRUE(device.pollOperation(620U, 100U, 1U, used).inProgress());
  TEST_ASSERT_EQUAL_UINT8(1U, used);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationPhase::POINTER_PARK),
                          static_cast<uint8_t>(device.operationPhase()));
  TEST_ASSERT_TRUE(device.timeoutOperation(620U).inProgress());

  const Status terminal = device.pollOperation(620U, 101U, 1U, used);
  TEST_ASSERT_TRUE(terminal.is(Err::TIMEOUT));
  TEST_ASSERT_EQUAL_UINT8(1U, used);
  TEST_ASSERT_EQUAL_UINT(2U, bus.transactionCount);
  assertTransaction(bus, 1U, 'W', cmd::ERRATA_SAFE_CMD);

  const OperationResult result = takeResult(device, 620U);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::TIMED_OUT),
                          static_cast<uint8_t>(result.outcome));
  TEST_ASSERT_TRUE(result.status.is(Err::TIMEOUT));
  TEST_ASSERT_TRUE(result.cleanupAttempted);
  TEST_ASSERT_TRUE(result.cleanupStatus.ok());
  TEST_ASSERT_FALSE(result.cleanupRequired);
  TEST_ASSERT_FALSE(result.cleanupAfterDeadline);
  TEST_ASSERT_EQUAL_HEX16(0xA55A, result.observed.inputs);
}

void test_cancel_cause_survives_deadline_during_required_pointer_cleanup() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  TEST_ASSERT_TRUE(device.startReadInputs(621U, 100U, 2U).inProgress());
  uint8_t used = 0U;
  TEST_ASSERT_TRUE(device.pollOperation(621U, 100U, 1U, used).inProgress());
  TEST_ASSERT_TRUE(device.cancelOperation(621U).inProgress());
  const Status terminal = device.pollOperation(621U, 102U, 1U, used);
  TEST_ASSERT_TRUE(terminal.is(Err::CANCELLED));
  TEST_ASSERT_EQUAL_UINT8(1U, used);
  TEST_ASSERT_EQUAL_UINT(2U, bus.transactionCount);
  const OperationResult result = takeResult(device, 621U);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::CANCELLED),
                          static_cast<uint8_t>(result.outcome));
  TEST_ASSERT_TRUE(result.status.is(Err::CANCELLED));
  TEST_ASSERT_TRUE(result.cleanupAfterDeadline);
  TEST_ASSERT_TRUE(result.cleanupAttempted);
  TEST_ASSERT_TRUE(result.cleanupStatus.ok());
}

void test_input_pointer_park_failure_keeps_valid_input_evidence() {
  FakeBus bus;
  bus.regs[cmd::REG_INPUT_PORT_0] = 0x0FU;
  bus.regs[cmd::REG_INPUT_PORT_1] = 0xF0U;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  armWriteFault(bus, cmd::ERRATA_SAFE_CMD, TransportCode::BUS_ERROR,
                WriteEffect::NOT_ATTEMPTED, 0U, -301);
  TEST_ASSERT_TRUE(device.startReadInputs(63U, 100U, 20U).inProgress());
  uint8_t used = 0U;
  const Status status = device.pollOperation(63U, 100U, 2U, used);
  TEST_ASSERT_TRUE(status.is(Err::I2C_BUS));
  TEST_ASSERT_EQUAL_UINT8(2U, used);
  const OperationResult result = takeResult(device, 63U);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::FAILED),
                          static_cast<uint8_t>(result.outcome));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationPhase::POINTER_PARK),
                          static_cast<uint8_t>(result.terminalPhase));
  TEST_ASSERT_TRUE(result.observed.valid(PAIR_INPUTS));
  TEST_ASSERT_EQUAL_HEX16(0xF00F, result.observed.inputs);
  TEST_ASSERT_TRUE(result.cleanupRequired);
  TEST_ASSERT_TRUE(result.cleanupAttempted);
  TEST_ASSERT_TRUE(result.cleanupStatus.is(Err::I2C_BUS));
}

void test_active_operation_blocks_synchronous_i2c_and_pointer_park_interleaving() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, RegisterImage{});
  clearTransactions(bus);
  TEST_ASSERT_TRUE(device.startReadInputs(631U, 100U, 50U).inProgress());

  PortData values;
  TEST_ASSERT_TRUE(device.readOutputs(values).is(Err::BUSY));
  TEST_ASSERT_TRUE(device.probe().is(Err::BUSY));
  TEST_ASSERT_EQUAL_UINT(0U, bus.transactionCount);

  uint8_t used = 0U;
  TEST_ASSERT_TRUE(device.pollOperation(631U, 100U, 1U, used).inProgress());
  TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationPhase::POINTER_PARK),
                          static_cast<uint8_t>(device.operationPhase()));
  TEST_ASSERT_TRUE(device.writeOutputs(PortData::fromCombined(0U)).is(Err::BUSY));
  TEST_ASSERT_TRUE(device.readOutputs(values).is(Err::BUSY));
  TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);

  TEST_ASSERT_TRUE(device.pollOperation(631U, 101U, 1U, used).ok());
  (void)takeResult(device, 631U);
}

void test_cancel_before_first_transfer_is_immediate_and_bus_silent() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  TEST_ASSERT_TRUE(device.startApplyImage(64U, image(), 0U, 10U).inProgress());
  TEST_ASSERT_TRUE(device.cancelOperation(64U).ok());
  TEST_ASSERT_EQUAL_UINT32(0U, busTraffic(bus));
  const OperationResult result = takeResult(device, 64U);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::CANCELLED),
                          static_cast<uint8_t>(result.outcome));
  TEST_ASSERT_EQUAL_UINT8(0U, result.transactionsUsed);
}

void test_cancel_and_explicit_timeout_after_apply_phase_preserve_partial_evidence() {
  for (uint8_t mode = 0U; mode < 2U; ++mode) {
    FakeBus bus;
    PCA9555::PCA9555 device;
    TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
    const uint32_t requestId = static_cast<uint32_t>(65U + mode);
    TEST_ASSERT_TRUE(device.startApplyImage(requestId, image(), 0U, 100U).inProgress());
    uint8_t used = 0U;
    TEST_ASSERT_TRUE(device.pollOperation(requestId, 0U, 1U, used).inProgress());
    TEST_ASSERT_EQUAL_UINT8(1U, used);
    const uint32_t before = busTraffic(bus);
    const Status terminal = mode == 0U
        ? device.cancelOperation(requestId)
        : device.timeoutOperation(requestId);
    TEST_ASSERT_TRUE(terminal.ok());
    assertBusSilentSince(bus, before);
    const OperationResult result = takeResult(device, requestId);
    TEST_ASSERT_EQUAL_HEX8(PAIR_OUTPUTS, result.completedPairs);
    TEST_ASSERT_EQUAL_UINT8(1U, result.transactionsUsed);
    TEST_ASSERT_EQUAL_UINT8(
        static_cast<uint8_t>(mode == 0U ? OperationOutcome::CANCELLED
                                        : OperationOutcome::TIMED_OUT),
        static_cast<uint8_t>(result.outcome));
  }
}

void test_apply_reports_failure_at_every_phase_without_hidden_retry() {
  static constexpr char TYPES[] = {
      'W', 'W', 'W', 'R', 'R', 'R', 'R', 'W'};
  static constexpr uint8_t REGS[] = {
      cmd::REG_OUTPUT_PORT_0,
      cmd::REG_POLARITY_INV_0,
      cmd::REG_CONFIG_PORT_0,
      cmd::REG_OUTPUT_PORT_0,
      cmd::REG_POLARITY_INV_0,
      cmd::REG_CONFIG_PORT_0,
      cmd::REG_INPUT_PORT_0,
      cmd::ERRATA_SAFE_CMD};
  static constexpr OperationPhase PHASES[] = {
      OperationPhase::APPLY_OUTPUTS,
      OperationPhase::APPLY_POLARITY,
      OperationPhase::APPLY_DIRECTIONS,
      OperationPhase::VERIFY_OUTPUTS,
      OperationPhase::VERIFY_POLARITY,
      OperationPhase::VERIFY_DIRECTIONS,
      OperationPhase::READ_INPUTS,
      OperationPhase::POINTER_PARK};
  static constexpr uint8_t COMPLETED_BEFORE_FAILURE[] = {
      PAIR_NONE,
      PAIR_OUTPUTS,
      static_cast<uint8_t>(PAIR_OUTPUTS | PAIR_POLARITY),
      PAIR_ALL_WRITABLE,
      PAIR_ALL_WRITABLE,
      PAIR_ALL_WRITABLE,
      PAIR_ALL_WRITABLE,
      PAIR_ALL};

  for (size_t failedPhase = 0U; failedPhase < 8U; ++failedPhase) {
    FakeBus bus;
    PCA9555::PCA9555 device;
    TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
    if (TYPES[failedPhase] == 'W') {
      armWriteFault(bus, REGS[failedPhase], TransportCode::BUS_ERROR,
                    WriteEffect::NOT_ATTEMPTED, 0U,
                    static_cast<int32_t>(-310 - failedPhase));
      if (PHASES[failedPhase] == OperationPhase::POINTER_PARK) {
        bus.fault.txLen = 1U;
      }
    } else {
      armReadFault(bus, REGS[failedPhase], TransportCode::BUS_ERROR, 0U,
                   static_cast<int32_t>(-310 - failedPhase));
    }
    TEST_ASSERT_TRUE(device.startApplyImage(70U, image(), 10U, 100U).inProgress());
    uint8_t used = 0U;
    const Status status = device.pollOperation(70U, 10U, 10U, used);
    TEST_ASSERT_TRUE(status.is(Err::I2C_BUS));
    const size_t expectedTransfers = failedPhase + 1U +
        (PHASES[failedPhase] == OperationPhase::READ_INPUTS ? 1U : 0U);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(expectedTransfers), used);
    TEST_ASSERT_EQUAL_UINT(expectedTransfers, bus.transactionCount);
    for (size_t transfer = 0U; transfer <= failedPhase; ++transfer) {
      assertTransaction(bus, transfer, TYPES[transfer], REGS[transfer]);
    }
    const OperationResult result = takeResult(device, 70U);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::FAILED),
                            static_cast<uint8_t>(result.outcome));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(PHASES[failedPhase]),
                            static_cast<uint8_t>(result.terminalPhase));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(expectedTransfers),
                            result.transactionsUsed);
    TEST_ASSERT_EQUAL_HEX8(COMPLETED_BEFORE_FAILURE[failedPhase],
                           result.completedPairs);
    TEST_ASSERT_EQUAL(failedPhase >= 6U, result.cleanupAttempted);
    if (result.terminalPhase == OperationPhase::VERIFY_OUTPUTS) {
      // The writes set every completion bit before any successful readback.
      TEST_ASSERT_EQUAL_HEX8(PAIR_ALL_WRITABLE, result.completedPairs);
      TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, result.mismatchPairs);
      TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, result.observed.validPairs);
    }
    if (failedPhase >= 6U) {
      TEST_ASSERT_TRUE(result.observed.valid(PAIR_ALL_WRITABLE));
      TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationKind::APPLY_IMAGE),
                              static_cast<uint8_t>(result.kind));
      TEST_ASSERT_EQUAL_HEX8(
          PAIR_ALL_WRITABLE,
          static_cast<uint8_t>(result.completedPairs & PAIR_ALL_WRITABLE));
      TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, result.mismatchPairs);
    }
    if (failedPhase == 6U) {
      TEST_ASSERT_TRUE(result.cleanupStatus.ok());
      TEST_ASSERT_FALSE(result.cleanupRequired);
    } else if (failedPhase == 7U) {
      TEST_ASSERT_TRUE(result.cleanupStatus.is(Err::I2C_BUS));
      TEST_ASSERT_TRUE(result.cleanupRequired);
    }
  }
}

void test_verify_reports_failure_at_every_phase_and_retains_completed_pairs() {
  static constexpr uint8_t REGS[] = {
      cmd::REG_OUTPUT_PORT_0,
      cmd::REG_POLARITY_INV_0,
      cmd::REG_CONFIG_PORT_0};
  static constexpr uint8_t PAIRS[] = {
      PAIR_OUTPUTS,
      PAIR_POLARITY,
      PAIR_DIRECTIONS};
  static constexpr OperationPhase PHASES[] = {
      OperationPhase::VERIFY_OUTPUTS,
      OperationPhase::VERIFY_POLARITY,
      OperationPhase::VERIFY_DIRECTIONS};

  for (size_t failedPhase = 0U; failedPhase < 3U; ++failedPhase) {
    FakeBus bus;
    PCA9555::PCA9555 device;
    bindAndApply(device, bus);
    clearTransactions(bus);
    armReadFault(bus, REGS[failedPhase], TransportCode::TIMEOUT, 0U,
                 static_cast<int32_t>(-320 - failedPhase));
    TEST_ASSERT_TRUE(device.startVerifyImage(71U, image(), 20U, 100U).inProgress());
    uint8_t used = 0U;
    const Status status = device.pollOperation(71U, 20U, 10U, used);
    TEST_ASSERT_TRUE(status.is(Err::I2C_TIMEOUT));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(failedPhase + 1U), used);
    const OperationResult result = takeResult(device, 71U);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::FAILED),
                            static_cast<uint8_t>(result.outcome));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(PHASES[failedPhase]),
                            static_cast<uint8_t>(result.terminalPhase));
    uint8_t expectedValid = PAIR_NONE;
    for (size_t i = 0U; i < failedPhase; ++i) expectedValid |= PAIRS[i];
    TEST_ASSERT_EQUAL_HEX8(expectedValid, result.observed.validPairs);
    TEST_ASSERT_EQUAL_HEX8(expectedValid, result.completedPairs);
  }

  FakeBus successBus;
  PCA9555::PCA9555 successDevice;
  const RegisterImage expected = image();
  bindAndApply(successDevice, successBus, expected);
  clearTransactions(successBus);
  TEST_ASSERT_TRUE(
      successDevice.startVerifyImage(711U, expected, 21U, 100U).inProgress());
  TEST_ASSERT_EQUAL_UINT(0U, successBus.transactionCount);
  uint8_t used = 0U;
  TEST_ASSERT_TRUE(successDevice.pollOperation(711U, 21U, 3U, used).ok());
  TEST_ASSERT_EQUAL_UINT(3U, successBus.transactionCount);
  for (size_t i = 0U; i < 3U; ++i) {
    assertTransaction(successBus, i, 'R', REGS[i]);
  }
  const OperationResult success = takeResult(successDevice, 711U);
  TEST_ASSERT_EQUAL_HEX8(PAIR_ALL_WRITABLE, success.completedPairs);
}

void test_read_observed_state_rejection_leaves_caller_sample_untouched() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  const ObservedState prior{image(), 0x1357U, PAIR_ALL, PAIR_OUTPUTS,
                            PAIR_POLARITY, 42U};
  const auto checkRejection = [&](Err expected) {
    ObservedState sample = prior;
    TEST_ASSERT_TRUE(device.readObservedState(sample).is(expected));
    TEST_ASSERT_EQUAL_HEX16(prior.registers.outputs, sample.registers.outputs);
    TEST_ASSERT_EQUAL_HEX16(prior.registers.polarity, sample.registers.polarity);
    TEST_ASSERT_EQUAL_HEX16(prior.registers.directions, sample.registers.directions);
    TEST_ASSERT_EQUAL_HEX16(prior.inputs, sample.inputs);
    TEST_ASSERT_EQUAL_HEX8(prior.validPairs, sample.validPairs);
    TEST_ASSERT_EQUAL_HEX8(prior.mismatchPairs, sample.mismatchPairs);
    TEST_ASSERT_EQUAL_HEX8(prior.uncertainPairs, sample.uncertainPairs);
    TEST_ASSERT_EQUAL_UINT32(prior.observedAtMs, sample.observedAtMs);
    TEST_ASSERT_EQUAL_UINT32(0U, busTraffic(bus));
  };
  checkRejection(Err::NOT_INITIALIZED);
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  TEST_ASSERT_TRUE(device.startReadInputs(712U, 0U, 100U).inProgress());
  checkRejection(Err::BUSY);
  TEST_ASSERT_TRUE(device.cancelOperation(712U).ok());
  (void)takeResult(device, 712U);
}

void test_read_observed_state_failure_returns_only_current_partial_evidence() {
  static constexpr uint8_t REGS[] = {
      cmd::REG_OUTPUT_PORT_0,
      cmd::REG_POLARITY_INV_0,
      cmd::REG_CONFIG_PORT_0};
  static constexpr uint8_t PAIRS[] = {
      PAIR_OUTPUTS,
      PAIR_POLARITY,
      PAIR_DIRECTIONS};

  for (size_t failedRead = 0U; failedRead < 3U; ++failedRead) {
    FakeBus bus;
    PCA9555::PCA9555 device;
    bindAndApply(device, bus);

    // Seed a complete prior observation, then make every writable pair
    // uncertain so successful diagnostic reads must report partial evidence.
    ObservedState prior;
    TEST_ASSERT_TRUE(device.readObservedState(prior).ok());
    TEST_ASSERT_EQUAL_HEX8(PAIR_ALL_WRITABLE, prior.validPairs);

    armWriteFault(bus, cmd::REG_OUTPUT_PORT_0, TransportCode::TIMEOUT,
                  WriteEffect::MAY_HAVE_COMMITTED, 0U, -325);
    TEST_ASSERT_TRUE(
        device.writeOutputs(PortData::fromCombined(0x1357U)).is(Err::I2C_TIMEOUT));
    armWriteFault(bus, cmd::REG_POLARITY_INV_0, TransportCode::TIMEOUT,
                  WriteEffect::MAY_HAVE_COMMITTED, 0U, -326);
    TEST_ASSERT_TRUE(
        device.setPolarity(PortData::fromCombined(0x2468U)).is(Err::I2C_TIMEOUT));
    armWriteFault(bus, cmd::REG_CONFIG_PORT_0, TransportCode::TIMEOUT,
                  WriteEffect::MAY_HAVE_COMMITTED, 0U, -327);
    TEST_ASSERT_TRUE(
        device.setConfiguration(PortData{0xFFU, 0xFFU}).is(Err::I2C_TIMEOUT));
    TEST_ASSERT_EQUAL_HEX8(PAIR_ALL_WRITABLE, device.uncertainPairs());

    clearTransactions(bus);
    const int32_t detail = static_cast<int32_t>(-328 - failedRead);
    armReadFault(bus, REGS[failedRead], TransportCode::BUS_ERROR, 0U, detail);
    ObservedState observed{};
    observed.validPairs = PAIR_ALL;
    observed.mismatchPairs = PAIR_ALL;
    observed.uncertainPairs = PAIR_ALL;

    const Status status = device.readObservedState(observed);
    TEST_ASSERT_TRUE(status.is(Err::I2C_BUS));
    TEST_ASSERT_EQUAL_INT32(detail, status.detail);
    TEST_ASSERT_EQUAL_UINT(failedRead + 1U, bus.transactionCount);
    for (size_t read = 0U; read <= failedRead; ++read) {
      assertTransaction(bus, read, 'R', REGS[read]);
    }

    uint8_t expectedValid = PAIR_NONE;
    for (size_t read = 0U; read < failedRead; ++read) {
      expectedValid = static_cast<uint8_t>(expectedValid | PAIRS[read]);
    }
    TEST_ASSERT_EQUAL_HEX8(expectedValid, observed.validPairs);
    TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, observed.mismatchPairs);
    TEST_ASSERT_EQUAL_HEX8(PAIR_ALL_WRITABLE, observed.uncertainPairs);
    TEST_ASSERT_EQUAL_HEX8(device.uncertainPairs(), observed.uncertainPairs);
  }
}

void test_verify_reports_exact_pair_mismatches_without_changing_expected_state() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  const RegisterImage expected = image(0x1234U, 0x5678U, 0x9ABCU);
  bindAndApply(device, bus, expected);
  bus.regs[cmd::REG_OUTPUT_PORT_1] ^= 0x80U;
  bus.regs[cmd::REG_POLARITY_INV_0] ^= 0x04U;
  bus.regs[cmd::REG_CONFIG_PORT_0] ^= 0x01U;
  clearTransactions(bus);

  TEST_ASSERT_TRUE(device.startVerifyImage(72U, expected, 30U, 100U).inProgress());
  uint8_t used = 0U;
  const Status status = device.pollOperation(72U, 30U, 3U, used);
  TEST_ASSERT_TRUE(status.is(Err::VERIFY_MISMATCH));
  TEST_ASSERT_EQUAL_UINT8(3U, used);
  const OperationResult result = takeResult(device, 72U);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::MISMATCH),
                          static_cast<uint8_t>(result.outcome));
  TEST_ASSERT_EQUAL_HEX8(PAIR_ALL_WRITABLE, result.observed.validPairs);
  TEST_ASSERT_EQUAL_HEX8(PAIR_ALL_WRITABLE, result.mismatchPairs);
  TEST_ASSERT_EQUAL_HEX16(
      static_cast<uint16_t>(expected.outputs ^ 0x8000U),
      result.observed.registers.outputs);
  TEST_ASSERT_EQUAL_HEX16(
      static_cast<uint16_t>(expected.directions ^ 0x0001U),
      result.observed.registers.directions);

  // Definite mismatches invalidate RMW eligibility. Further reads may update
  // observations but must not silently adopt hardware state as write intent.
  ObservedState reread;
  TEST_ASSERT_TRUE(device.readObservedState(reread).ok());
  clearTransactions(bus);
  Status outputRmw = device.writePin(Pin::P00, Level::HIGH_LEVEL);
  Status polarityRmw = device.setPinPolarity(Pin::P00, true);
  Status directionRmw = device.configureInputBits(0x0001U);
  TEST_ASSERT_TRUE(outputRmw.is(Err::SHADOW_INVALID) ||
                   outputRmw.is(Err::STATE_UNCERTAIN));
  TEST_ASSERT_TRUE(polarityRmw.is(Err::SHADOW_INVALID) ||
                   polarityRmw.is(Err::STATE_UNCERTAIN));
  TEST_ASSERT_TRUE(directionRmw.is(Err::SHADOW_INVALID) ||
                   directionRmw.is(Err::STATE_UNCERTAIN));
  TEST_ASSERT_EQUAL_UINT(0U, bus.transactionCount);
}

void test_ambiguous_output_write_is_terminal_and_never_replayed() {
  static constexpr size_t APPLIED_COUNTS[] = {0U, 1U, 2U};
  for (size_t applied : APPLIED_COUNTS) {
    FakeBus bus;
    PCA9555::PCA9555 device;
    bindAndApply(device, bus, RegisterImage{});
    clearTransactions(bus);
    armWriteFault(bus, cmd::REG_OUTPUT_PORT_0, TransportCode::TIMEOUT,
                  WriteEffect::MAY_HAVE_COMMITTED, applied, -330);
    const Status status = device.writeOutputs(PortData::fromCombined(0x1234U));
    TEST_ASSERT_TRUE(status.is(Err::I2C_TIMEOUT));
    TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
    TEST_ASSERT_EQUAL_UINT(applied, bus.transactions[0].dataBytesApplied);
    TEST_ASSERT_TRUE((device.uncertainPairs() & PAIR_OUTPUTS) != 0U);
    TEST_ASSERT_TRUE((device.shadowValidPairs() & PAIR_OUTPUTS) == 0U);
    TEST_ASSERT_EQUAL_UINT32(1U, device.totalFailures());
  }
}

void test_ambiguous_apply_never_advances_to_unsafe_later_phase() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  armWriteFault(bus, cmd::REG_OUTPUT_PORT_0, TransportCode::BUS_ERROR,
                WriteEffect::MAY_HAVE_COMMITTED, 1U, -331);
  TEST_ASSERT_TRUE(device.startApplyImage(73U, image(), 0U, 100U).inProgress());
  uint8_t used = 0U;
  const Status status = device.pollOperation(73U, 0U, 8U, used);
  TEST_ASSERT_TRUE(status.is(Err::I2C_BUS));
  TEST_ASSERT_EQUAL_UINT8(1U, used);
  TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
  const OperationResult result = takeResult(device, 73U);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::INDETERMINATE),
                          static_cast<uint8_t>(result.outcome));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationPhase::APPLY_OUTPUTS),
                          static_cast<uint8_t>(result.terminalPhase));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WriteEffect::MAY_HAVE_COMMITTED),
                          static_cast<uint8_t>(result.lastWriteEffect));
  TEST_ASSERT_EQUAL_HEX8(PAIR_OUTPUTS, result.uncertainPairs);
}

void test_ambiguous_apply_write_is_terminal_at_each_write_phase() {
  static constexpr uint8_t REGS[] = {
      cmd::REG_OUTPUT_PORT_0,
      cmd::REG_POLARITY_INV_0,
      cmd::REG_CONFIG_PORT_0};
  static constexpr uint8_t PAIRS[] = {
      PAIR_OUTPUTS,
      PAIR_POLARITY,
      PAIR_DIRECTIONS};
  static constexpr uint8_t COMPLETED_BEFORE[] = {
      PAIR_NONE,
      PAIR_OUTPUTS,
      static_cast<uint8_t>(PAIR_OUTPUTS | PAIR_POLARITY)};
  static constexpr OperationPhase PHASES[] = {
      OperationPhase::APPLY_OUTPUTS,
      OperationPhase::APPLY_POLARITY,
      OperationPhase::APPLY_DIRECTIONS};

  for (size_t failedPhase = 0U; failedPhase < 3U; ++failedPhase) {
    FakeBus bus;
    PCA9555::PCA9555 device;
    TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
    armWriteFault(bus, REGS[failedPhase], TransportCode::TIMEOUT,
                  WriteEffect::MAY_HAVE_COMMITTED, 1U,
                  static_cast<int32_t>(-3310 - failedPhase));

    TEST_ASSERT_TRUE(
        device.startApplyImage(730U, image(), 0U, 100U).inProgress());
    uint8_t used = 0U;
    TEST_ASSERT_TRUE(
        device.pollOperation(730U, 0U, 8U, used).is(Err::I2C_TIMEOUT));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(failedPhase + 1U), used);
    TEST_ASSERT_EQUAL_UINT(failedPhase + 1U, bus.transactionCount);

    const OperationResult result = takeResult(device, 730U);
    TEST_ASSERT_EQUAL_UINT8(
        static_cast<uint8_t>(OperationOutcome::INDETERMINATE),
        static_cast<uint8_t>(result.outcome));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(PHASES[failedPhase]),
                            static_cast<uint8_t>(result.terminalPhase));
    TEST_ASSERT_EQUAL_UINT8(
        static_cast<uint8_t>(WriteEffect::MAY_HAVE_COMMITTED),
        static_cast<uint8_t>(result.lastWriteEffect));
    TEST_ASSERT_EQUAL_HEX8(COMPLETED_BEFORE[failedPhase],
                           result.completedPairs);
    TEST_ASSERT_EQUAL_HEX8(PAIRS[failedPhase], result.uncertainPairs);
    TEST_ASSERT_EQUAL_HEX8(
        COMPLETED_BEFORE[failedPhase],
        static_cast<uint8_t>(result.shadowValidPairs & PAIR_ALL_WRITABLE));
  }
}

void test_short_successful_apply_write_never_advances_or_fakes_success() {
  static constexpr size_t COMPLETED_TX[] = {0U, 1U, 2U};
  for (size_t index = 0U; index < 3U; ++index) {
    FakeBus bus;
    PCA9555::PCA9555 device;
    bindAndApply(device, bus, RegisterImage{});
    clearTransactions(bus);

    const bool registerDataAccepted = COMPLETED_TX[index] > 1U;
    bus.fault = FakeFault{
        true,
        'W',
        cmd::REG_OUTPUT_PORT_0,
        TransportResult{TransportCode::OK, -3315,
                        registerDataAccepted
                            ? WriteEffect::MAY_HAVE_COMMITTED
                            : WriteEffect::NOT_ATTEMPTED,
                        COMPLETED_TX[index], 0U},
        registerDataAccepted ? 1U : 0U,
        0U};

    TEST_ASSERT_TRUE(
        device.startApplyImage(731U, image(0x1234U), 0U, 100U).inProgress());
    uint8_t used = 0U;
    TEST_ASSERT_TRUE(
        device.pollOperation(731U, 0U, 8U, used).is(Err::I2C_ERROR));
    TEST_ASSERT_EQUAL_UINT8(1U, used);
    TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
    assertTransaction(bus, 0U, 'W', cmd::REG_OUTPUT_PORT_0);

    const OperationResult result = takeResult(device, 731U);
    TEST_ASSERT_EQUAL_UINT8(
        static_cast<uint8_t>(registerDataAccepted
                                 ? OperationOutcome::INDETERMINATE
                                 : OperationOutcome::FAILED),
        static_cast<uint8_t>(result.outcome));
    TEST_ASSERT_EQUAL_UINT8(
        static_cast<uint8_t>(OperationPhase::APPLY_OUTPUTS),
        static_cast<uint8_t>(result.terminalPhase));
    TEST_ASSERT_EQUAL_HEX8(
        registerDataAccepted ? PAIR_OUTPUTS : PAIR_NONE,
        result.uncertainPairs);
    const uint8_t expectedShadow = registerDataAccepted
        ? allWritableExcept(PAIR_OUTPUTS)
        : static_cast<uint8_t>(PAIR_ALL_WRITABLE);
    TEST_ASSERT_EQUAL_HEX8(
        expectedShadow,
        static_cast<uint8_t>(result.shadowValidPairs & PAIR_ALL_WRITABLE));
    TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, result.completedPairs);
  }
}

void test_not_attempted_write_failure_is_definite_not_indeterminate() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, RegisterImage{});
  const uint8_t validBefore = device.shadowValidPairs();
  clearTransactions(bus);
  armWriteFault(bus, cmd::REG_OUTPUT_PORT_0, TransportCode::NACK_ADDRESS,
                WriteEffect::NOT_ATTEMPTED, 0U, -332);
  const Status status = device.writeOutputs(PortData::fromCombined(0x0000U));
  TEST_ASSERT_TRUE(status.is(Err::I2C_NACK_ADDR));
  TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
  TEST_ASSERT_EQUAL_HEX8(validBefore, device.shadowValidPairs());
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.uncertainPairs());
}

void test_non_ok_transport_cannot_claim_definite_committed_write() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, RegisterImage{});
  clearTransactions(bus);
  armWriteFault(bus, cmd::REG_OUTPUT_PORT_0, TransportCode::TIMEOUT,
                WriteEffect::COMMITTED, 2U, -334);
  TEST_ASSERT_TRUE(device.startApplyImage(741U, image(0x1234U), 10U, 100U)
                       .inProgress());
  uint8_t used = 0U;
  TEST_ASSERT_TRUE(device.pollOperation(741U, 10U, 1U, used).is(Err::I2C_TIMEOUT));
  TEST_ASSERT_EQUAL_UINT8(1U, used);
  TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
  const OperationResult result = takeResult(device, 741U);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::INDETERMINATE),
                          static_cast<uint8_t>(result.outcome));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WriteEffect::MAY_HAVE_COMMITTED),
                          static_cast<uint8_t>(result.lastWriteEffect));
  TEST_ASSERT_TRUE((result.uncertainPairs & PAIR_OUTPUTS) != 0U);
  TEST_ASSERT_TRUE((result.shadowValidPairs & PAIR_OUTPUTS) == 0U);
  const uint32_t before = busTraffic(bus);
  TEST_ASSERT_TRUE(device.writePin(Pin::P00, Level::HIGH_LEVEL)
                       .is(Err::STATE_UNCERTAIN));
  assertBusSilentSince(bus, before);
}

void test_matching_verify_reconciles_an_ambiguous_full_commit_without_reapply() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  const RegisterImage original{};
  bindAndApply(device, bus, original);
  const RegisterImage intended{0x1234U, 0U, 0xFFFFU};
  clearTransactions(bus);
  armWriteFault(bus, cmd::REG_OUTPUT_PORT_0, TransportCode::TIMEOUT,
                WriteEffect::MAY_HAVE_COMMITTED, 2U, -333);
  TEST_ASSERT_TRUE(device.writeOutputs(PortData::fromCombined(intended.outputs))
                       .is(Err::I2C_TIMEOUT));
  TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);

  clearTransactions(bus);
  TEST_ASSERT_TRUE(device.startVerifyImage(74U, intended, 10U, 100U).inProgress());
  uint8_t used = 0U;
  TEST_ASSERT_TRUE(device.pollOperation(74U, 10U, 3U, used).ok());
  const OperationResult verified = takeResult(device, 74U);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::SUCCEEDED),
                          static_cast<uint8_t>(verified.outcome));
  TEST_ASSERT_EQUAL_UINT(3U, bus.transactionCount);
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.uncertainPairs());
  TEST_ASSERT_EQUAL_HEX8(PAIR_ALL_WRITABLE, device.shadowValidPairs());
  TEST_ASSERT_EQUAL_HEX8(PAIR_ALL_WRITABLE, verified.completedPairs);

  clearTransactions(bus);
  TEST_ASSERT_TRUE(device.togglePin(Pin::P00).ok());
  TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
}

void test_mixed_verify_reconciles_matches_and_keeps_mismatch_fenced() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, RegisterImage{});

  armWriteFault(bus, cmd::REG_OUTPUT_PORT_0, TransportCode::TIMEOUT,
                WriteEffect::MAY_HAVE_COMMITTED, 2U, -335);
  TEST_ASSERT_TRUE(device.writeOutputs(PortData::fromCombined(0x1234U))
                       .is(Err::I2C_TIMEOUT));
  armWriteFault(bus, cmd::REG_POLARITY_INV_0, TransportCode::TIMEOUT,
                WriteEffect::MAY_HAVE_COMMITTED, 2U, -336);
  TEST_ASSERT_TRUE(device.setPolarity(PortData::fromCombined(0x00F0U))
                       .is(Err::I2C_TIMEOUT));
  TEST_ASSERT_EQUAL_HEX8(
      static_cast<uint8_t>(PAIR_OUTPUTS | PAIR_POLARITY),
      device.uncertainPairs());

  const RegisterImage expected{0x1234U, 0x0F0FU, 0xFFFFU};
  clearTransactions(bus);
  TEST_ASSERT_TRUE(
      device.startVerifyImage(742U, expected, 10U, 100U).inProgress());
  uint8_t used = 0U;
  TEST_ASSERT_TRUE(
      device.pollOperation(742U, 10U, 3U, used).is(Err::VERIFY_MISMATCH));
  const OperationResult result = takeResult(device, 742U);
  TEST_ASSERT_EQUAL_HEX8(PAIR_POLARITY, result.mismatchPairs);
  TEST_ASSERT_EQUAL_HEX8(PAIR_ALL_WRITABLE, result.completedPairs);
  TEST_ASSERT_EQUAL_HEX16(0x1234, result.observed.registers.outputs);
  TEST_ASSERT_EQUAL_HEX16(0x00F0, result.observed.registers.polarity);
  TEST_ASSERT_EQUAL_HEX8(PAIR_POLARITY, device.uncertainPairs());
  TEST_ASSERT_EQUAL_HEX8(
      static_cast<uint8_t>(PAIR_OUTPUTS | PAIR_DIRECTIONS),
      device.shadowValidPairs());

  clearTransactions(bus);
  TEST_ASSERT_TRUE(device.togglePin(Pin::P00).ok());
  TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
  const uint32_t beforePolarityRmw = busTraffic(bus);
  TEST_ASSERT_TRUE(device.setInvertBits(pinMask(Pin::P00))
                       .is(Err::STATE_UNCERTAIN));
  assertBusSilentSince(bus, beforePolarityRmw);
}

void test_invalid_output_shadow_fences_all_output_rmw_paths_without_io() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, RegisterImage{});
  armWriteFault(bus, cmd::REG_OUTPUT_PORT_0, TransportCode::TIMEOUT,
                WriteEffect::MAY_HAVE_COMMITTED, 1U, -340);
  TEST_ASSERT_TRUE(device.writeOutputs(PortData::fromCombined(0xFFFEU))
                       .is(Err::I2C_TIMEOUT));
  const uint32_t before = busTraffic(bus);

  TEST_ASSERT_TRUE(device.writePin(Pin::P00, Level::LOW_LEVEL).is(Err::STATE_UNCERTAIN));
  TEST_ASSERT_TRUE(device.preloadOutput(Pin::P00, Level::LOW_LEVEL).is(Err::STATE_UNCERTAIN));
  TEST_ASSERT_TRUE(device.preloadOutputs(0x0001U, 0U).is(Err::STATE_UNCERTAIN));
  TEST_ASSERT_TRUE(device.setOutputBits(0x0001U).is(Err::STATE_UNCERTAIN));
  TEST_ASSERT_TRUE(device.clearOutputBits(0x0001U).is(Err::STATE_UNCERTAIN));
  TEST_ASSERT_TRUE(device.toggleOutputBits(0x0001U).is(Err::STATE_UNCERTAIN));
  TEST_ASSERT_TRUE(device.togglePin(Pin::P00).is(Err::STATE_UNCERTAIN));
  TEST_ASSERT_TRUE(device.configureOutputs(0x0001U, 0U).is(Err::STATE_UNCERTAIN));
  assertBusSilentSince(bus, before);
}

void test_invalid_direction_and_polarity_shadows_fence_relevant_rmw_paths() {
  {
    FakeBus bus;
    PCA9555::PCA9555 device;
    bindAndApply(device, bus, RegisterImage{0xFFFFU, 0U, 0x0000U});
    armWriteFault(bus, cmd::REG_CONFIG_PORT_0, TransportCode::BUS_ERROR,
                  WriteEffect::MAY_HAVE_COMMITTED, 1U, -341);
    TEST_ASSERT_TRUE(device.setConfiguration(PortData::fromCombined(0xFFFFU))
                         .is(Err::I2C_BUS));
    const uint32_t before = busTraffic(bus);
    TEST_ASSERT_TRUE(device.configureInputBits(0x0001U).is(Err::STATE_UNCERTAIN));
    TEST_ASSERT_TRUE(device.configureOutputBits(0x0001U).is(Err::STATE_UNCERTAIN));
    TEST_ASSERT_TRUE(device.setDirection(Pin::P00, Direction::INPUT_MODE)
                         .is(Err::STATE_UNCERTAIN));
    TEST_ASSERT_TRUE(device.setPinDirection(Pin::P00, true)
                         .is(Err::STATE_UNCERTAIN));
    assertBusSilentSince(bus, before);
  }

  {
    FakeBus bus;
    PCA9555::PCA9555 device;
    bindAndApply(device, bus, RegisterImage{});
    armWriteFault(bus, cmd::REG_POLARITY_INV_0, TransportCode::TIMEOUT,
                  WriteEffect::MAY_HAVE_COMMITTED, 1U, -342);
    TEST_ASSERT_TRUE(device.setPolarity(PortData::fromCombined(0x0101U))
                         .is(Err::I2C_TIMEOUT));
    const uint32_t before = busTraffic(bus);
    TEST_ASSERT_TRUE(device.setPinPolarity(Pin::P00, true).is(Err::STATE_UNCERTAIN));
    TEST_ASSERT_TRUE(device.setInvertBits(0x0001U).is(Err::STATE_UNCERTAIN));
    TEST_ASSERT_TRUE(device.clearInvertBits(0x0001U).is(Err::STATE_UNCERTAIN));
    assertBusSilentSince(bus, before);
  }
}

void test_successful_read_after_por_updates_observed_not_write_shadow() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  const RegisterImage expected{0xA55AU, 0x1234U, 0x0FF0U};
  bindAndApply(device, bus, expected);
  fakePowerCycle(bus);
  clearTransactions(bus);

  ObservedState observed;
  TEST_ASSERT_TRUE(device.readObservedState(observed).ok());
  TEST_ASSERT_EQUAL_UINT(3U, bus.transactionCount);
  TEST_ASSERT_EQUAL_HEX8(PAIR_ALL_WRITABLE,
                         static_cast<uint8_t>(observed.validPairs & PAIR_ALL_WRITABLE));
  TEST_ASSERT_EQUAL_HEX16(0xFFFF, observed.registers.outputs);
  TEST_ASSERT_EQUAL_HEX16(0x0000, observed.registers.polarity);
  TEST_ASSERT_EQUAL_HEX16(0xFFFF, observed.registers.directions);

  clearTransactions(bus);
  const Status blocked = device.writePin(Pin::P00, Level::HIGH_LEVEL);
  TEST_ASSERT_TRUE(blocked.is(Err::SHADOW_INVALID) ||
                   blocked.is(Err::STATE_UNCERTAIN));
  TEST_ASSERT_EQUAL_UINT(0U, bus.transactionCount);

  const OperationResult reconciled = applyImage(device, bus, expected, 76U, 200U);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::SUCCEEDED),
                          static_cast<uint8_t>(reconciled.outcome));
  TEST_ASSERT_EQUAL_HEX16(expected.outputs,
      static_cast<uint16_t>(bus.regs[cmd::REG_OUTPUT_PORT_0] |
          (static_cast<uint16_t>(bus.regs[cmd::REG_OUTPUT_PORT_1]) << 8U)));
}

void test_input_updates_preload_both_latches_after_expander_por() {
  for (const InputUpdate& update : INPUT_UPDATES) {
    FakeBus bus;
    PCA9555::PCA9555 device;
    prepareInputUpdateAfterPor(device, bus);
    TEST_ASSERT_TRUE(update.run(device).ok());
    assertInputUpdate(device, bus, update.direction0, update.direction1);
  }
}

void test_input_updates_require_latch_rewrite_after_output_mismatch() {
  for (const InputUpdate& update : INPUT_UPDATES) {
    FakeBus bus;
    PCA9555::PCA9555 device;
    prepareInputUpdateAfterPor(device, bus);
    PortData outputs{};
    TEST_ASSERT_TRUE(device.readOutputs(outputs).ok());
    TEST_ASSERT_EQUAL_HEX16(0xFFFFU, outputs.combined());
    TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.shadowValidPairs());
    TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.uncertainPairs());
    clearTransactions(bus);

    TEST_ASSERT_TRUE(update.run(device).is(Err::SHADOW_INVALID));
    TEST_ASSERT_EQUAL_UINT(0U, bus.transactionCount);
    TEST_ASSERT_EQUAL_HEX8(0xFFU, bus.regs[0x06U]);
    TEST_ASSERT_EQUAL_HEX8(0xFFU, bus.regs[0x07U]);

    TEST_ASSERT_TRUE(device.writeOutputs(PortData::fromCombined(0x5AFCU)).ok());
    TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
    assertPairWrite(bus, 0U, 0x02U, 0xFCU, 0x5AU);
    clearTransactions(bus);

    // The latches are known again. Polarity and directions are still lost.
    TEST_ASSERT_TRUE(update.run(device).is(Err::SHADOW_INVALID));
    TEST_ASSERT_EQUAL_UINT(0U, bus.transactionCount);
    (void)applyImage(device, bus, INPUT_UPDATE_IMAGE, 2U, 200U);
    clearTransactions(bus);
    TEST_ASSERT_TRUE(update.run(device).ok());
    assertInputUpdate(device, bus, update.direction0, update.direction1);
  }
}

void test_input_updates_reject_uncertain_latches_without_io() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, INPUT_UPDATE_IMAGE);
  armWriteFault(bus, 0x02U, TransportCode::TIMEOUT,
                WriteEffect::MAY_HAVE_COMMITTED, 1U);
  TEST_ASSERT_TRUE(device.writeOutputs(PortData::fromCombined(0x1234U))
                       .is(Err::I2C_TIMEOUT));
  TEST_ASSERT_EQUAL_HEX8(allWritableExcept(PAIR_OUTPUTS), device.shadowValidPairs());
  TEST_ASSERT_EQUAL_HEX8(PAIR_OUTPUTS, device.uncertainPairs());
  clearTransactions(bus);
  for (const InputUpdate& update : INPUT_UPDATES) {
    TEST_ASSERT_TRUE(update.run(device).is(Err::STATE_UNCERTAIN));
    TEST_ASSERT_EQUAL_UINT(0U, bus.transactionCount);
  }

  // A direction mismatch takes precedence over uncertain latches.
  fakePowerCycle(bus);
  PortData directions{};
  TEST_ASSERT_TRUE(device.getConfiguration(directions).ok());
  clearTransactions(bus);
  TEST_ASSERT_TRUE(device.configureInputBits(0x0002U).is(Err::SHADOW_INVALID));
  TEST_ASSERT_EQUAL_UINT(0U, bus.transactionCount);
}

void test_failed_input_preload_leaves_directions_untouched_after_por() {
  static constexpr struct {
    WriteEffect effect;
    size_t applied;
  } FAULTS[] = {
      {WriteEffect::NOT_ATTEMPTED, 0U},
      {WriteEffect::MAY_HAVE_COMMITTED, 0U},
      {WriteEffect::MAY_HAVE_COMMITTED, 1U},
      {WriteEffect::MAY_HAVE_COMMITTED, 2U}};

  for (const auto& fault : FAULTS) {
    FakeBus bus;
    PCA9555::PCA9555 device;
    prepareInputUpdateAfterPor(device, bus);
    armWriteFault(bus, 0x02U, TransportCode::TIMEOUT,
                  fault.effect, fault.applied, -390);
    const Status status = device.configureInputBits(0x0002U);
    TEST_ASSERT_TRUE(status.is(Err::I2C_TIMEOUT));
    TEST_ASSERT_EQUAL_INT32(-390, status.detail);
    TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
    assertPairWrite(bus, 0U, 0x02U, 0xFCU, 0x5AU);
    TEST_ASSERT_EQUAL_UINT(fault.applied, bus.transactions[0].dataBytesApplied);
    TEST_ASSERT_EQUAL_HEX8(fault.applied >= 1U ? 0xFCU : 0xFFU, bus.regs[0x02U]);
    TEST_ASSERT_EQUAL_HEX8(fault.applied == 2U ? 0x5AU : 0xFFU, bus.regs[0x03U]);
    TEST_ASSERT_EQUAL_HEX8(0xFFU, bus.regs[0x06U]);
    TEST_ASSERT_EQUAL_HEX8(0xFFU, bus.regs[0x07U]);

    clearTransactions(bus);
    if (fault.effect == WriteEffect::NOT_ATTEMPTED) {
      TEST_ASSERT_EQUAL_HEX8(PAIR_ALL_WRITABLE, device.shadowValidPairs());
      TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.uncertainPairs());
      TEST_ASSERT_TRUE(device.configureInputBits(0x0002U).ok());
      assertInputUpdate(device, bus, 0xFAU, 0x3CU);
    } else {
      TEST_ASSERT_EQUAL_HEX8(allWritableExcept(PAIR_OUTPUTS), device.shadowValidPairs());
      TEST_ASSERT_EQUAL_HEX8(PAIR_OUTPUTS, device.uncertainPairs());
      TEST_ASSERT_TRUE(device.configureInputBits(0x0002U).is(Err::STATE_UNCERTAIN));
      TEST_ASSERT_EQUAL_UINT(0U, bus.transactionCount);
    }
  }
}

void test_failed_input_direction_write_preserves_preloaded_latches() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  prepareInputUpdateAfterPor(device, bus);
  armWriteFault(bus, 0x06U, TransportCode::BUS_ERROR,
                WriteEffect::MAY_HAVE_COMMITTED, 1U, -391);
  const Status status = device.configureInputBits(0x0002U);
  TEST_ASSERT_TRUE(status.is(Err::I2C_BUS));
  TEST_ASSERT_EQUAL_INT32(-391, status.detail);
  TEST_ASSERT_EQUAL_UINT(2U, bus.transactionCount);
  assertPairWrite(bus, 0U, 0x02U, 0xFCU, 0x5AU);
  assertPairWrite(bus, 1U, 0x06U, 0xFAU, 0x3CU);
  TEST_ASSERT_EQUAL_HEX8(0xFCU, bus.regs[0x02U]);
  TEST_ASSERT_EQUAL_HEX8(0x5AU, bus.regs[0x03U]);
  TEST_ASSERT_EQUAL_HEX8(0xFAU, bus.regs[0x06U]);
  TEST_ASSERT_EQUAL_HEX8(0xFFU, bus.regs[0x07U]);
  TEST_ASSERT_EQUAL_HEX8(allWritableExcept(PAIR_DIRECTIONS), device.shadowValidPairs());
  TEST_ASSERT_EQUAL_HEX8(PAIR_DIRECTIONS, device.uncertainPairs());
}

void test_release_last_output_needs_no_latch_shadow() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, RegisterImage{0x5AFCU, 0x0000U, 0xFFFEU});
  TEST_ASSERT_TRUE(device.writeRegister(0x03U, 0xFFU).ok());
  TEST_ASSERT_EQUAL_HEX8(allWritableExcept(PAIR_OUTPUTS), device.shadowValidPairs());
  clearTransactions(bus);

  TEST_ASSERT_TRUE(device.configureInputBits(0x0001U).ok());
  TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
  assertPairWrite(bus, 0U, 0x06U, 0xFFU, 0xFFU);
  TEST_ASSERT_EQUAL_HEX8(allWritableExcept(PAIR_OUTPUTS), device.shadowValidPairs());
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.uncertainPairs());
}

void test_a_changed_pair_ends_the_trust_in_all_pairs() {
  static constexpr uint8_t PAIRS[] = {
      PAIR_OUTPUTS,
      PAIR_POLARITY,
      PAIR_DIRECTIONS};
  static constexpr uint16_t POR_VALUES[] = {0xFFFFU, 0x0000U, 0xFFFFU};

  for (size_t index = 0U; index < 3U; ++index) {
    FakeBus bus;
    PCA9555::PCA9555 device;
    bindAndApply(device, bus, image());
    fakePowerCycle(bus);
    clearTransactions(bus);

    PortData value{};
    Status status = Status::Error(Err::INVALID_PARAM, "read not attempted");
    if (PAIRS[index] == PAIR_OUTPUTS) status = device.readOutputs(value);
    if (PAIRS[index] == PAIR_POLARITY) status = device.getPolarity(value);
    if (PAIRS[index] == PAIR_DIRECTIONS) status = device.getConfiguration(value);
    TEST_ASSERT_TRUE(status.ok());
    TEST_ASSERT_EQUAL_HEX16(POR_VALUES[index], value.combined());
    TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);

    const ObservedState observed = device.lastObservedState();
    TEST_ASSERT_TRUE(observed.valid(static_cast<StatePair>(PAIRS[index])));
    uint16_t observedValue = observed.registers.outputs;
    if (PAIRS[index] == PAIR_POLARITY) observedValue = observed.registers.polarity;
    if (PAIRS[index] == PAIR_DIRECTIONS) observedValue = observed.registers.directions;
    TEST_ASSERT_EQUAL_HEX16(POR_VALUES[index], observedValue);
    TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.shadowValidPairs());

    const uint32_t beforeRmw = busTraffic(bus);
    for (uint8_t pair : PAIRS) {
      TEST_ASSERT_TRUE(attemptCachedRmw(device, pair).is(Err::SHADOW_INVALID));
    }
    assertBusSilentSince(bus, beforeRmw);
  }
}

void test_named_and_raw_reads_end_the_trust_on_any_observed_mismatch() {
  static constexpr uint8_t REGS[] = {
      cmd::REG_OUTPUT_PORT_0,
      cmd::REG_POLARITY_INV_0,
      cmd::REG_CONFIG_PORT_0};
  static constexpr uint8_t PAIRS[] = {
      PAIR_OUTPUTS,
      PAIR_POLARITY,
      PAIR_DIRECTIONS};

  // Read modes: named one-byte API, raw one-byte API, raw full-pair API.
  for (uint8_t mode = 0U; mode < 3U; ++mode) {
    for (size_t index = 0U; index < 3U; ++index) {
      FakeBus bus;
      PCA9555::PCA9555 device;
      bindAndApply(device, bus, image());
      bus.regs[REGS[index]] ^= 0x01U;
      clearTransactions(bus);

      uint8_t values[2] = {0U, 0U};
      Status status;
      if (mode == 0U && PAIRS[index] == PAIR_OUTPUTS) {
        status = device.readOutput(Port::PORT_0, values[0]);
      } else if (mode == 0U && PAIRS[index] == PAIR_POLARITY) {
        status = device.getPortPolarity(Port::PORT_0, values[0]);
      } else if (mode == 0U) {
        status = device.getPortConfiguration(Port::PORT_0, values[0]);
      } else if (mode == 1U) {
        status = device.readRegister(REGS[index], values[0]);
      } else {
        status = device.readRegisters(REGS[index], values, 2U);
      }
      TEST_ASSERT_TRUE(status.ok());
      TEST_ASSERT_EQUAL_HEX8(bus.regs[REGS[index]], values[0]);
      TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
      TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.shadowValidPairs());
      TEST_ASSERT_EQUAL_HEX8(
          PAIRS[index],
          static_cast<uint8_t>(device.lastObservedState().mismatchPairs &
                               PAIRS[index]));

      const uint32_t beforeRmw = busTraffic(bus);
      for (uint8_t pair : PAIRS) {
        TEST_ASSERT_TRUE(attemptCachedRmw(device, pair).is(Err::SHADOW_INVALID));
      }
      assertBusSilentSince(bus, beforeRmw);
    }
  }
}

void test_verify_caller_mismatch_preserves_a_truthful_protocol_shadow() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  const RegisterImage hardware = image();
  bindAndApply(device, bus, hardware);
  RegisterImage callerExpected = hardware;
  callerExpected.outputs ^= pinMask(Pin::P00);
  clearTransactions(bus);

  TEST_ASSERT_TRUE(
      device.startVerifyImage(751U, callerExpected, 10U, 100U).inProgress());
  uint8_t used = 0U;
  TEST_ASSERT_TRUE(
      device.pollOperation(751U, 10U, 3U, used).is(Err::VERIFY_MISMATCH));
  TEST_ASSERT_EQUAL_UINT8(3U, used);
  const OperationResult result = takeResult(device, 751U);
  TEST_ASSERT_EQUAL_HEX8(PAIR_OUTPUTS, result.mismatchPairs);
  TEST_ASSERT_EQUAL_HEX16(hardware.outputs, result.observed.registers.outputs);
  TEST_ASSERT_EQUAL_HEX8(PAIR_ALL_WRITABLE, result.shadowValidPairs);
  TEST_ASSERT_EQUAL_HEX8(PAIR_ALL_WRITABLE, device.shadowValidPairs());

  clearTransactions(bus);
  TEST_ASSERT_TRUE(device.togglePin(Pin::P00).ok());
  TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
}

void test_verify_matching_external_image_reconciles_observation_and_shadow() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  const RegisterImage original = image();
  bindAndApply(device, bus, original);
  RegisterImage external = original;
  external.outputs ^= pinMask(Pin::P00);
  bus.regs[cmd::REG_OUTPUT_PORT_0] =
      static_cast<uint8_t>(external.outputs & 0xFFU);
  bus.regs[cmd::REG_OUTPUT_PORT_1] =
      static_cast<uint8_t>((external.outputs >> 8U) & 0xFFU);
  clearTransactions(bus);

  TEST_ASSERT_TRUE(
      device.startVerifyImage(752U, external, 10U, 100U).inProgress());
  uint8_t used = 0U;
  TEST_ASSERT_TRUE(device.pollOperation(752U, 10U, 3U, used).ok());
  const OperationResult result = takeResult(device, 752U);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::SUCCEEDED),
                          static_cast<uint8_t>(result.outcome));
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, result.mismatchPairs);
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE,
                         device.lastObservedState().mismatchPairs);
  TEST_ASSERT_EQUAL_HEX8(PAIR_ALL_WRITABLE, device.shadowValidPairs());
  clearTransactions(bus);
  TEST_ASSERT_TRUE(device.togglePin(Pin::P01).ok());
  TEST_ASSERT_EQUAL_HEX16(
      static_cast<uint16_t>(external.outputs ^ pinMask(Pin::P01)),
      static_cast<uint16_t>(bus.regs[cmd::REG_OUTPUT_PORT_0] |
          (static_cast<uint16_t>(bus.regs[cmd::REG_OUTPUT_PORT_1]) << 8U)));
}

void test_nonzero_idempotent_cached_updates_reassert_and_report_transport_status() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, RegisterImage{0x0001U, 0x0001U, 0x0001U});
  clearTransactions(bus);
  const uint32_t successesBefore = device.totalSuccess();

  TEST_ASSERT_TRUE(device.writePin(Pin::P00, Level::HIGH_LEVEL).ok());
  TEST_ASSERT_TRUE(device.setOutputBits(0x0001U).ok());
  TEST_ASSERT_TRUE(device.clearOutputBits(0x0002U).ok());
  TEST_ASSERT_TRUE(device.configureInputBits(0x0001U).ok());
  TEST_ASSERT_TRUE(device.setPinPolarity(Pin::P00, true).ok());
  TEST_ASSERT_TRUE(device.setInvertBits(0x0001U).ok());
  TEST_ASSERT_TRUE(device.clearInvertBits(0x0002U).ok());
  TEST_ASSERT_EQUAL_UINT(8U, bus.transactionCount);
  TEST_ASSERT_EQUAL_UINT32(successesBefore + 8U, device.totalSuccess());
  assertTransaction(bus, 0U, 'W', 0x02U);
  assertTransaction(bus, 1U, 'W', 0x02U);
  assertTransaction(bus, 2U, 'W', 0x02U);
  assertPairWrite(bus, 3U, 0x02U, 0x01U, 0x00U);
  assertPairWrite(bus, 4U, 0x06U, 0x01U, 0x00U);
  assertTransaction(bus, 5U, 'W', 0x04U);
  assertTransaction(bus, 6U, 'W', 0x04U);
  assertTransaction(bus, 7U, 'W', 0x04U);

  armWriteFault(bus, 0x02U, TransportCode::BUS_ERROR,
                WriteEffect::NOT_ATTEMPTED, 0U, -349);
  TEST_ASSERT_TRUE(device.writePin(Pin::P00, Level::HIGH_LEVEL)
                       .is(Err::I2C_BUS));
  TEST_ASSERT_EQUAL_UINT(9U, bus.transactionCount);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::DEGRADED),
                          static_cast<uint8_t>(device.state()));
  TEST_ASSERT_EQUAL_UINT8(1U, device.consecutiveFailures());
  TEST_ASSERT_TRUE(device.lastError().is(Err::I2C_BUS));
}

void test_full_preload_alone_establishes_the_shadow_needed_for_write_pin() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  TEST_ASSERT_TRUE(device.preloadOutputs(1U, 1U).is(Err::SHADOW_INVALID));
  TEST_ASSERT_EQUAL_UINT32(0U, busTraffic(bus));
  TEST_ASSERT_TRUE(device.preloadOutputs(0xFFFFU, 0xA55AU).ok());
  TEST_ASSERT_EQUAL_HEX8(PAIR_OUTPUTS, device.shadowValidPairs());
  TEST_ASSERT_TRUE(device.writePin(Pin::P00, Level::HIGH_LEVEL).ok());
  TEST_ASSERT_EQUAL_HEX8(0x5B, bus.regs[cmd::REG_OUTPUT_PORT_0]);
  TEST_ASSERT_EQUAL_HEX8(0xA5, bus.regs[cmd::REG_OUTPUT_PORT_1]);
}

void test_configuration_needs_only_output_shadow_when_enabling_outputs() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  const PortData directions = PortData::fromCombined(0xFFFEU);
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  TEST_ASSERT_TRUE(device.setConfiguration(directions).is(Err::SHADOW_INVALID));
  TEST_ASSERT_TRUE(device.setPortConfiguration(Port::PORT_0, 0xFEU)
                       .is(Err::SHADOW_INVALID));
  TEST_ASSERT_EQUAL_UINT32(0U, busTraffic(bus));
  TEST_ASSERT_TRUE(device.setPortConfiguration(Port::PORT_0, 0xFFU).ok());
  TEST_ASSERT_TRUE(device.setConfiguration(PortData::fromCombined(0xFFFFU)).ok());

  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  TEST_ASSERT_TRUE(device.preloadOutputs(0xFFFFU, 0x0001U).ok());
  TEST_ASSERT_TRUE(device.setPortConfiguration(Port::PORT_0, 0xFEU).ok());
  TEST_ASSERT_EQUAL_HEX8(PAIR_OUTPUTS, device.shadowValidPairs());
  TEST_ASSERT_TRUE(device.setConfiguration(directions).ok());
}

void test_empty_masks_need_no_shadow_and_respect_normal_guards() {
  FakeBus bus;
  PCA9555::PCA9555 device;

  TEST_ASSERT_TRUE(device.preloadOutputs(0U, 0U).is(Err::NOT_INITIALIZED));
  TEST_ASSERT_TRUE(device.configureOutputs(0U, 0U).is(Err::NOT_INITIALIZED));
  TEST_ASSERT_TRUE(device.setOutputBits(0U).is(Err::NOT_INITIALIZED));
  TEST_ASSERT_TRUE(device.clearOutputBits(0U).is(Err::NOT_INITIALIZED));
  TEST_ASSERT_TRUE(device.toggleOutputBits(0U).is(Err::NOT_INITIALIZED));
  TEST_ASSERT_TRUE(device.configureInputBits(0U).is(Err::NOT_INITIALIZED));
  TEST_ASSERT_TRUE(device.configureOutputBits(0U).is(Err::NOT_INITIALIZED));
  TEST_ASSERT_TRUE(device.setInvertBits(0U).is(Err::NOT_INITIALIZED));
  TEST_ASSERT_TRUE(device.clearInvertBits(0U).is(Err::NOT_INITIALIZED));

  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.shadowValidPairs());
  clearTransactions(bus);

  TEST_ASSERT_TRUE(device.preloadOutputs(0U, 0xFFFFU).ok());
  TEST_ASSERT_TRUE(device.configureOutputs(0U, 0xFFFFU).ok());
  TEST_ASSERT_TRUE(device.setOutputBits(0U).ok());
  TEST_ASSERT_TRUE(device.clearOutputBits(0U).ok());
  TEST_ASSERT_TRUE(device.toggleOutputBits(0U).ok());
  TEST_ASSERT_TRUE(device.configureInputBits(0U).ok());
  TEST_ASSERT_TRUE(device.configureOutputBits(0U).ok());
  TEST_ASSERT_TRUE(device.setInvertBits(0U).ok());
  TEST_ASSERT_TRUE(device.clearInvertBits(0U).ok());
  TEST_ASSERT_EQUAL_UINT(0U, bus.transactionCount);

  TEST_ASSERT_TRUE(
      device.startVerifyImage(750U, RegisterImage{}, 10U, 100U).inProgress());
  TEST_ASSERT_TRUE(device.preloadOutputs(0U, 0U).is(Err::BUSY));
  TEST_ASSERT_TRUE(device.configureOutputs(0U, 0U).is(Err::BUSY));
  TEST_ASSERT_TRUE(device.setOutputBits(0U).is(Err::BUSY));
  TEST_ASSERT_TRUE(device.clearOutputBits(0U).is(Err::BUSY));
  TEST_ASSERT_TRUE(device.toggleOutputBits(0U).is(Err::BUSY));
  TEST_ASSERT_TRUE(device.configureInputBits(0U).is(Err::BUSY));
  TEST_ASSERT_TRUE(device.configureOutputBits(0U).is(Err::BUSY));
  TEST_ASSERT_TRUE(device.setInvertBits(0U).is(Err::BUSY));
  TEST_ASSERT_TRUE(device.clearInvertBits(0U).is(Err::BUSY));
  TEST_ASSERT_EQUAL_UINT(0U, bus.transactionCount);
  TEST_ASSERT_TRUE(device.cancelOperation(750U).ok());
  (void)takeResult(device, 750U);
}

void test_full_pair_rewrite_clears_mismatch_and_uncertainty_evidence() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  const RegisterImage expected = image();
  bindAndApply(device, bus, expected);

  bus.regs[cmd::REG_OUTPUT_PORT_0] ^= 0x01U;
  PortData observed{};
  TEST_ASSERT_TRUE(device.readOutputs(observed).ok());
  TEST_ASSERT_EQUAL_HEX8(PAIR_OUTPUTS,
      static_cast<uint8_t>(device.lastObservedState().mismatchPairs &
                           PAIR_OUTPUTS));
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE,
      static_cast<uint8_t>(device.shadowValidPairs() & PAIR_OUTPUTS));

  TEST_ASSERT_TRUE(
      device.writeOutputs(PortData::fromCombined(expected.outputs)).ok());
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE,
      static_cast<uint8_t>(device.lastObservedState().mismatchPairs &
                           PAIR_OUTPUTS));
  TEST_ASSERT_EQUAL_HEX8(PAIR_OUTPUTS,
      static_cast<uint8_t>(device.shadowValidPairs() & PAIR_OUTPUTS));

  const uint16_t intended = 0x1357U;
  armWriteFault(bus, cmd::REG_OUTPUT_PORT_0, TransportCode::TIMEOUT,
                WriteEffect::MAY_HAVE_COMMITTED, 2U, -3491);
  TEST_ASSERT_TRUE(device.writeOutputs(PortData::fromCombined(intended))
                       .is(Err::I2C_TIMEOUT));
  TEST_ASSERT_EQUAL_HEX8(PAIR_OUTPUTS, device.uncertainPairs());
  TEST_ASSERT_EQUAL_HEX8(PAIR_OUTPUTS,
      device.lastObservedState().uncertainPairs);
  SettingsSnapshot uncertain = device.getSettings();
  TEST_ASSERT_EQUAL_HEX8(uncertain.uncertainPairs,
                         uncertain.observed.uncertainPairs);
  const uint32_t beforeBlocked = busTraffic(bus);
  TEST_ASSERT_TRUE(device.writePin(Pin::P00, Level::HIGH_LEVEL)
                       .is(Err::STATE_UNCERTAIN));
  assertBusSilentSince(bus, beforeBlocked);

  TEST_ASSERT_TRUE(device.writeOutputs(PortData::fromCombined(intended)).ok());
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.uncertainPairs());
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE,
                         device.lastObservedState().uncertainPairs);
  const SettingsSnapshot recovered = device.getSettings();
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, recovered.uncertainPairs);
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, recovered.observed.uncertainPairs);
  TEST_ASSERT_TRUE(device.writePin(Pin::P00, Level::HIGH_LEVEL).ok());
}

void test_rejected_pair_reads_preserve_observations_until_a_callback_fails() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, RegisterImage{});
  const ObservedState before = device.lastObservedState();
  TEST_ASSERT_TRUE(before.valid(PAIR_INPUTS));
  TEST_ASSERT_TRUE(before.valid(PAIR_OUTPUTS));
  clearTransactions(bus);

  TEST_ASSERT_TRUE(
      device.startVerifyImage(753U, RegisterImage{}, 10U, 100U).inProgress());
  PortData values{};
  TEST_ASSERT_TRUE(device.readOutputs(values).is(Err::BUSY));
  TEST_ASSERT_TRUE(device.readInputs(values).is(Err::BUSY));
  TEST_ASSERT_EQUAL_UINT(0U, bus.transactionCount);
  const ObservedState afterBusy = device.lastObservedState();
  TEST_ASSERT_EQUAL_HEX8(before.validPairs, afterBusy.validPairs);
  TEST_ASSERT_EQUAL_HEX16(before.inputs, afterBusy.inputs);
  TEST_ASSERT_EQUAL_HEX16(before.registers.outputs,
                          afterBusy.registers.outputs);
  TEST_ASSERT_EQUAL_UINT32(before.observedAtMs, afterBusy.observedAtMs);
  TEST_ASSERT_TRUE(device.cancelOperation(753U).ok());
  (void)takeResult(device, 753U);

  armReadFault(bus, cmd::REG_OUTPUT_PORT_0, TransportCode::BUS_ERROR,
               0U, -3492);
  TEST_ASSERT_TRUE(device.readOutputs(values).is(Err::I2C_BUS));
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE,
      static_cast<uint8_t>(device.lastObservedState().validPairs &
                           PAIR_OUTPUTS));
  TEST_ASSERT_TRUE(device.lastObservedState().valid(PAIR_INPUTS));

  armReadFault(bus, cmd::REG_INPUT_PORT_0, TransportCode::BUS_ERROR,
               0U, -3493, WriteEffect::MAY_HAVE_COMMITTED, 0U);
  TEST_ASSERT_TRUE(device.readInputs(values).is(Err::I2C_BUS));
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE,
      static_cast<uint8_t>(device.lastObservedState().validPairs &
                           PAIR_INPUTS));
}

void test_odd_scalar_mismatch_compares_against_high_shadow_byte() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, RegisterImage{0xA55AU, 0U, 0xFFFFU});
  bus.regs[cmd::REG_OUTPUT_PORT_1] = 0x5AU;
  clearTransactions(bus);

  uint8_t value = 0U;
  TEST_ASSERT_TRUE(device.readRegister(cmd::REG_OUTPUT_PORT_1, value).ok());
  TEST_ASSERT_EQUAL_HEX8(0x5A, value);
  TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE,
      static_cast<uint8_t>(device.shadowValidPairs() & PAIR_OUTPUTS));
  TEST_ASSERT_EQUAL_HEX8(PAIR_OUTPUTS,
      static_cast<uint8_t>(device.lastObservedState().mismatchPairs &
                           PAIR_OUTPUTS));
}

void test_repeated_failures_never_gate_owner_requested_io_or_retry_internally() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, RegisterImage{});
  clearTransactions(bus);
  const uint32_t failuresBefore = device.totalFailures();
  const uint32_t successesBefore = device.totalSuccess();

  for (uint8_t i = 0U; i < 8U; ++i) {
    armReadFault(bus, cmd::REG_OUTPUT_PORT_0, TransportCode::BUS_ERROR, 0U,
                 static_cast<int32_t>(-350 - i));
    PortData outputs;
    TEST_ASSERT_TRUE(device.readOutputs(outputs).is(Err::I2C_BUS));
    TEST_ASSERT_EQUAL_UINT(i + 1U, bus.transactionCount);
  }
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::DEGRADED),
                          static_cast<uint8_t>(device.state()));
  TEST_ASSERT_EQUAL_UINT32(failuresBefore + 8U, device.totalFailures());

  PortData outputs;
  TEST_ASSERT_TRUE(device.readOutputs(outputs).ok());
  TEST_ASSERT_EQUAL_UINT(9U, bus.transactionCount);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::READY),
                          static_cast<uint8_t>(device.state()));
  TEST_ASSERT_EQUAL_UINT8(0U, device.consecutiveFailures());
  TEST_ASSERT_EQUAL_UINT32(successesBefore + 1U, device.totalSuccess());
}

void test_consecutive_failure_counter_saturates_without_gating_io() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());

  for (uint16_t attempt = 0U; attempt < 256U; ++attempt) {
    armReadFault(bus, cmd::REG_OUTPUT_PORT_0, TransportCode::BUS_ERROR, 0U,
                 static_cast<int32_t>(-4000 - attempt));
    PortData outputs{};
    TEST_ASSERT_TRUE(device.readOutputs(outputs).is(Err::I2C_BUS));
  }
  TEST_ASSERT_EQUAL_UINT32(256U, bus.readCalls);
  TEST_ASSERT_EQUAL_UINT8(UINT8_MAX, device.consecutiveFailures());
  TEST_ASSERT_EQUAL_UINT32(256U, device.totalFailures());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::DEGRADED),
                          static_cast<uint8_t>(device.state()));

  PortData outputs{};
  TEST_ASSERT_TRUE(device.readOutputs(outputs).ok());
  TEST_ASSERT_EQUAL_UINT32(257U, bus.readCalls);
  TEST_ASSERT_EQUAL_UINT8(0U, device.consecutiveFailures());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::READY),
                          static_cast<uint8_t>(device.state()));
}

void test_safe_direction_change_writes_latch_before_direction() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, RegisterImage{});
  clearTransactions(bus);
  TEST_ASSERT_TRUE(device.configureOutputs(0x0101U, 0x0100U).ok());
  TEST_ASSERT_EQUAL_UINT(2U, bus.transactionCount);
  assertTransaction(bus, 0U, 'W', cmd::REG_OUTPUT_PORT_0);
  assertTransaction(bus, 1U, 'W', cmd::REG_CONFIG_PORT_0);
  TEST_ASSERT_EQUAL_HEX8(0xFE, bus.regs[cmd::REG_OUTPUT_PORT_0]);
  TEST_ASSERT_EQUAL_HEX8(0xFF, bus.regs[cmd::REG_OUTPUT_PORT_1]);
  TEST_ASSERT_EQUAL_HEX8(0xFE, bus.regs[cmd::REG_CONFIG_PORT_0]);
  TEST_ASSERT_EQUAL_HEX8(0xFE, bus.regs[cmd::REG_CONFIG_PORT_1]);
}

void test_typed_port_pin_direction_and_polarity_round_trip() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, RegisterImage{});

  TEST_ASSERT_TRUE(device.writeOutput(Port::PORT_0, 0xAAU).ok());
  TEST_ASSERT_TRUE(device.writeOutput(Port::PORT_1, 0x55U).ok());
  PortData outputs;
  TEST_ASSERT_TRUE(device.readOutputs(outputs).ok());
  TEST_ASSERT_EQUAL_HEX16(0x55AA, outputs.combined());
  Level outputLevel = Level::LOW_LEVEL;
  TEST_ASSERT_TRUE(device.readOutputPin(Pin::P01, outputLevel).ok());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Level::HIGH_LEVEL),
                          static_cast<uint8_t>(outputLevel));

  TEST_ASSERT_TRUE(device.setPolarity(PortData::fromCombined(0x0101U)).ok());
  bool inverted = false;
  TEST_ASSERT_TRUE(device.getPinPolarity(Pin::P00, inverted).ok());
  TEST_ASSERT_TRUE(inverted);
  TEST_ASSERT_TRUE(device.setPinPolarity(Pin::P00, false).ok());

  TEST_ASSERT_TRUE(device.setDirection(Pin::P00, Direction::OUTPUT_MODE).ok());
  Direction direction = Direction::INPUT_MODE;
  TEST_ASSERT_TRUE(device.getPinDirection(Pin::P00, direction).ok());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Direction::OUTPUT_MODE),
                          static_cast<uint8_t>(direction));
}

void test_port_scoped_configuration_polarity_and_settings_evidence() {
  FakeBus bus;
  bus.address = 0x24U;
  PCA9555::PCA9555 device;
  const RegisterImage initial{0xA55AU, 0x0000U, 0xFFFFU};
  bindAndApply(device, bus, initial);
  clearTransactions(bus);

  TEST_ASSERT_TRUE(
      device.setPortConfiguration(Port::PORT_1, 0xFEU).ok());
  TEST_ASSERT_EQUAL_UINT(2U, bus.transactionCount);
  assertTransaction(bus, 0U, 'W', cmd::REG_OUTPUT_PORT_1);
  assertTransaction(bus, 1U, 'W', cmd::REG_CONFIG_PORT_1);
  TEST_ASSERT_EQUAL_HEX8(0xA5, bus.regs[cmd::REG_OUTPUT_PORT_1]);
  TEST_ASSERT_EQUAL_HEX8(0xFE, bus.regs[cmd::REG_CONFIG_PORT_1]);
  TEST_ASSERT_TRUE((device.shadowValidPairs() & PAIR_DIRECTIONS) != 0U);

  clearTransactions(bus);
  TEST_ASSERT_TRUE(device.setPortPolarity(Port::PORT_1, 0x80U).ok());
  TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
  assertTransaction(bus, 0U, 'W', cmd::REG_POLARITY_INV_1);
  TEST_ASSERT_EQUAL_HEX8(0x80, bus.regs[cmd::REG_POLARITY_INV_1]);
  TEST_ASSERT_TRUE((device.shadowValidPairs() & PAIR_POLARITY) != 0U);

  const uint32_t beforeInvalid = busTraffic(bus);
  TEST_ASSERT_TRUE(device.setPortConfiguration(static_cast<Port>(2U), 0U)
                       .is(Err::INVALID_PARAM));
  TEST_ASSERT_TRUE(device.setPortPolarity(static_cast<Port>(2U), 0U)
                       .is(Err::INVALID_PARAM));
  assertBusSilentSince(bus, beforeInvalid);

  clearTransactions(bus);
  bus.nowMs = 2222U;
  armWriteFault(bus, cmd::REG_OUTPUT_PORT_1, TransportCode::TIMEOUT,
                WriteEffect::NOT_ATTEMPTED, 0U, -353);
  TEST_ASSERT_TRUE(device.setPortConfiguration(Port::PORT_1, 0xFCU)
                       .is(Err::I2C_TIMEOUT));
  TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
  TEST_ASSERT_EQUAL_HEX8(0xFE, bus.regs[cmd::REG_CONFIG_PORT_1]);

  const SettingsSnapshot direct = device.getSettings();
  SettingsSnapshot copied{};
  TEST_ASSERT_TRUE(device.getSettings(copied).ok());
  TEST_ASSERT_TRUE(direct.initialized);
  TEST_ASSERT_EQUAL_HEX8(0x24, direct.i2cAddress);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::DEGRADED),
                          static_cast<uint8_t>(direct.state));
  TEST_ASSERT_EQUAL_UINT8(1U, direct.consecutiveFailures);
  TEST_ASSERT_EQUAL_UINT32(1U, direct.totalFailures);
  TEST_ASSERT_TRUE(direct.lastError.is(Err::I2C_TIMEOUT));
  TEST_ASSERT_EQUAL_INT32(-353, direct.lastError.detail);
  TEST_ASSERT_EQUAL_UINT32(2222U, direct.lastErrorMs);
  TEST_ASSERT_EQUAL_UINT8(direct.shadowValidPairs, copied.shadowValidPairs);
  TEST_ASSERT_EQUAL_UINT8(direct.uncertainPairs, copied.uncertainPairs);
  TEST_ASSERT_EQUAL_UINT32(direct.totalSuccess, copied.totalSuccess);
  TEST_ASSERT_EQUAL_UINT32(direct.totalFailures, copied.totalFailures);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(direct.state),
                          static_cast<uint8_t>(copied.state));
}

void test_failed_safe_preload_never_advances_direction() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, RegisterImage{});
  clearTransactions(bus);
  armWriteFault(bus, cmd::REG_OUTPUT_PORT_0, TransportCode::TIMEOUT,
                WriteEffect::NOT_ATTEMPTED, 0U, -351);
  TEST_ASSERT_TRUE(device.configureOutputs(0x0001U, 0U).is(Err::I2C_TIMEOUT));
  TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
  TEST_ASSERT_EQUAL_HEX8(0xFF, bus.regs[cmd::REG_CONFIG_PORT_0]);
}

void test_failed_direction_after_preload_retains_partial_and_uncertain_evidence() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, RegisterImage{});
  clearTransactions(bus);
  armWriteFault(bus, cmd::REG_CONFIG_PORT_0, TransportCode::BUS_ERROR,
                WriteEffect::MAY_HAVE_COMMITTED, 1U, -352);
  TEST_ASSERT_TRUE(device.configureOutputs(0x0001U, 0U).is(Err::I2C_BUS));
  TEST_ASSERT_EQUAL_UINT(2U, bus.transactionCount);
  assertTransaction(bus, 0U, 'W', cmd::REG_OUTPUT_PORT_0);
  assertTransaction(bus, 1U, 'W', cmd::REG_CONFIG_PORT_0);
  TEST_ASSERT_EQUAL_HEX8(0xFE, bus.regs[cmd::REG_OUTPUT_PORT_0]);
  TEST_ASSERT_TRUE((device.uncertainPairs() & PAIR_DIRECTIONS) != 0U);
}

void test_raw_configuration_writes_are_rejected_without_io() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, RegisterImage{});
  clearTransactions(bus);
  const uint8_t data[2] = {0U, 0U};
  TEST_ASSERT_TRUE(device.writeRegister(cmd::REG_CONFIG_PORT_0, 0U)
                       .is(Err::UNSUPPORTED));
  TEST_ASSERT_TRUE(device.writeRegister(cmd::REG_CONFIG_PORT_1, 0U)
                       .is(Err::UNSUPPORTED));
  TEST_ASSERT_TRUE(device.writeRegisters(cmd::REG_CONFIG_PORT_0, data, 2U)
                       .is(Err::UNSUPPORTED));
  TEST_ASSERT_TRUE(device.writeRegisters(cmd::REG_CONFIG_PORT_1, data, 2U)
                       .is(Err::UNSUPPORTED));
  TEST_ASSERT_EQUAL_UINT(0U, bus.transactionCount);
}

void test_partial_raw_write_invalidates_whole_pair_until_full_pair_write() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, RegisterImage{});
  clearTransactions(bus);
  TEST_ASSERT_TRUE(device.writeRegister(cmd::REG_OUTPUT_PORT_0, 0xAAU).ok());
  TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
  TEST_ASSERT_TRUE((device.shadowValidPairs() & PAIR_OUTPUTS) == 0U);
  const uint32_t before = busTraffic(bus);
  TEST_ASSERT_TRUE(device.writePin(Pin::P00, Level::LOW_LEVEL).is(Err::SHADOW_INVALID));
  assertBusSilentSince(bus, before);

  const uint8_t outputs[2] = {0xAAU, 0x55U};
  TEST_ASSERT_TRUE(device.writeRegisters(cmd::REG_OUTPUT_PORT_0, outputs, 2U).ok());
  TEST_ASSERT_TRUE((device.shadowValidPairs() & PAIR_OUTPUTS) != 0U);
  TEST_ASSERT_TRUE(device.writePin(Pin::P00, Level::HIGH_LEVEL).ok());
  TEST_ASSERT_EQUAL_HEX8(0xAB, bus.regs[cmd::REG_OUTPUT_PORT_0]);
  TEST_ASSERT_EQUAL_HEX8(0x55, bus.regs[cmd::REG_OUTPUT_PORT_1]);
}

void test_synchronous_input_reads_always_park_pointer_and_return_both_ports() {
  FakeBus bus;
  bus.regs[cmd::REG_INPUT_PORT_0] = 0x12U;
  bus.regs[cmd::REG_INPUT_PORT_1] = 0x34U;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  PortData inputs;
  TEST_ASSERT_TRUE(device.readInputs(inputs).ok());
  TEST_ASSERT_EQUAL_HEX16(0x3412, inputs.combined());
  TEST_ASSERT_EQUAL_UINT(2U, bus.transactionCount);
  assertTransaction(bus, 0U, 'R', cmd::REG_INPUT_PORT_0);
  assertTransaction(bus, 1U, 'W', cmd::ERRATA_SAFE_CMD);
  TEST_ASSERT_EQUAL_HEX8(cmd::ERRATA_SAFE_CMD, bus.pointer);

  clearTransactions(bus);
  uint16_t combined = 0U;
  TEST_ASSERT_TRUE(device.readInputsAndClearInterrupt(combined).ok());
  TEST_ASSERT_EQUAL_HEX16(0x3412, combined);
  TEST_ASSERT_EQUAL_UINT(2U, bus.transactionCount);
}

void test_failed_input_command_effect_controls_synchronous_pointer_cleanup() {
  {
    FakeBus bus;
    bus.pointer = cmd::REG_CONFIG_PORT_1;
    PCA9555::PCA9555 device;
    TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
    armReadFault(bus, cmd::REG_INPUT_PORT_0, TransportCode::TIMEOUT,
                 0U, -355, WriteEffect::COMMITTED, 1U);
    PortData inputs{0xA5U, 0x5AU};
    TEST_ASSERT_TRUE(device.readInputs(inputs).is(Err::I2C_TIMEOUT));
    TEST_ASSERT_EQUAL_HEX16(0x5AA5, inputs.combined());
    TEST_ASSERT_EQUAL_UINT(2U, bus.transactionCount);
    assertTransaction(bus, 0U, 'R', cmd::REG_INPUT_PORT_0);
    assertTransaction(bus, 1U, 'W', cmd::ERRATA_SAFE_CMD);
    TEST_ASSERT_EQUAL_HEX8(cmd::ERRATA_SAFE_CMD, bus.pointer);
  }

  {
    FakeBus bus;
    bus.pointer = cmd::REG_CONFIG_PORT_1;
    PCA9555::PCA9555 device;
    TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
    armReadFault(bus, cmd::REG_INPUT_PORT_0, TransportCode::NACK_ADDRESS,
                 0U, -356, WriteEffect::NOT_ATTEMPTED, 0U);
    uint8_t value = 0xA5U;
    TEST_ASSERT_TRUE(
        device.readInput(Port::PORT_0, value).is(Err::I2C_NACK_ADDR));
    TEST_ASSERT_EQUAL_HEX8(0xA5, value);
    TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
    TEST_ASSERT_EQUAL_HEX8(cmd::REG_CONFIG_PORT_1, bus.pointer);
  }

  {
    FakeBus bus;
    PCA9555::PCA9555 device;
    TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
    armReadFault(bus, cmd::REG_INPUT_PORT_1, TransportCode::BUS_ERROR,
                 0U, -357, WriteEffect::MAY_HAVE_COMMITTED, 0U);
    uint8_t value = 0x3CU;
    TEST_ASSERT_TRUE(
        device.readRegister(cmd::REG_INPUT_PORT_1, value).is(Err::I2C_BUS));
    TEST_ASSERT_EQUAL_HEX8(0x3C, value);
    TEST_ASSERT_EQUAL_UINT(2U, bus.transactionCount);
    assertTransaction(bus, 1U, 'W', cmd::ERRATA_SAFE_CMD);
  }

  {
    FakeBus bus;
    PCA9555::PCA9555 device;
    TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
    armReadFault(bus, cmd::REG_INPUT_PORT_0, TransportCode::IO_ERROR,
                 1U, -3571, WriteEffect::NOT_ATTEMPTED, 0U);
    PortData inputs{0x55U, 0xAAU};
    TEST_ASSERT_TRUE(device.readInputs(inputs).is(Err::I2C_ERROR));
    TEST_ASSERT_EQUAL_HEX16(0xAA55, inputs.combined());
    TEST_ASSERT_EQUAL_UINT(2U, bus.transactionCount);
    assertTransaction(bus, 1U, 'W', cmd::ERRATA_SAFE_CMD);
  }

  {
    FakeBus bus;
    PCA9555::PCA9555 device;
    TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
    bus.fault = FakeFault{
        true, 'R', cmd::REG_INPUT_PORT_0,
        TransportResult{TransportCode::OK, -358, WriteEffect::COMMITTED,
                        1U, 1U},
        0U, 1U};
    PortData inputs{0x12U, 0x34U};
    TEST_ASSERT_TRUE(device.readInputs(inputs).is(Err::I2C_ERROR));
    TEST_ASSERT_EQUAL_HEX16(0x3412, inputs.combined());
    TEST_ASSERT_EQUAL_UINT(2U, bus.transactionCount);
    assertTransaction(bus, 1U, 'W', cmd::ERRATA_SAFE_CMD);
  }
}

void test_failed_cooperative_input_read_preserves_primary_and_cleanup_evidence() {
  {
    FakeBus bus;
    PCA9555::PCA9555 device;
    TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
    armReadFault(bus, cmd::REG_INPUT_PORT_0, TransportCode::TIMEOUT,
                 0U, -359, WriteEffect::COMMITTED, 1U);
    TEST_ASSERT_TRUE(device.startReadInputs(761U, 100U, 100U).inProgress());
    uint8_t used = 0U;
    TEST_ASSERT_TRUE(device.pollOperation(761U, 100U, 1U, used).inProgress());
    TEST_ASSERT_EQUAL_UINT8(1U, used);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationPhase::POINTER_PARK),
                            static_cast<uint8_t>(device.operationPhase()));
    TEST_ASSERT_TRUE(device.cancelOperation(761U).inProgress());
    armWriteFault(bus, cmd::ERRATA_SAFE_CMD, TransportCode::BUS_ERROR,
                  WriteEffect::NOT_ATTEMPTED, 0U, -360);
    TEST_ASSERT_TRUE(
        device.pollOperation(761U, 101U, 1U, used).is(Err::I2C_TIMEOUT));
    TEST_ASSERT_EQUAL_UINT8(1U, used);
    const OperationResult result = takeResult(device, 761U);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::FAILED),
                            static_cast<uint8_t>(result.outcome));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationPhase::READ_INPUTS),
                            static_cast<uint8_t>(result.terminalPhase));
    TEST_ASSERT_TRUE(result.status.is(Err::I2C_TIMEOUT));
    TEST_ASSERT_TRUE(result.cleanupAttempted);
    TEST_ASSERT_TRUE(result.cleanupRequired);
    TEST_ASSERT_TRUE(result.cleanupStatus.is(Err::I2C_BUS));
    TEST_ASSERT_FALSE(result.cleanupAfterDeadline);
    TEST_ASSERT_EQUAL_UINT8(2U, result.transactionsUsed);
  }

  {
    FakeBus bus;
    bus.pointer = cmd::REG_CONFIG_PORT_1;
    PCA9555::PCA9555 device;
    TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
    armReadFault(bus, cmd::REG_INPUT_PORT_0, TransportCode::NACK_ADDRESS,
                 0U, -361, WriteEffect::NOT_ATTEMPTED, 0U);
    TEST_ASSERT_TRUE(device.startReadInputs(762U, 100U, 100U).inProgress());
    uint8_t used = 0U;
    TEST_ASSERT_TRUE(
        device.pollOperation(762U, 100U, 2U, used).is(Err::I2C_NACK_ADDR));
    TEST_ASSERT_EQUAL_UINT8(1U, used);
    TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
    TEST_ASSERT_EQUAL_HEX8(cmd::REG_CONFIG_PORT_1, bus.pointer);
    const OperationResult result = takeResult(device, 762U);
    TEST_ASSERT_FALSE(result.cleanupRequired);
    TEST_ASSERT_FALSE(result.cleanupAttempted);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationPhase::READ_INPUTS),
                            static_cast<uint8_t>(result.terminalPhase));
  }

  {
    FakeBus bus;
    PCA9555::PCA9555 device;
    TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
    armReadFault(bus, cmd::REG_INPUT_PORT_0, TransportCode::BUS_ERROR,
                 0U, -362, WriteEffect::MAY_HAVE_COMMITTED, 0U);
    TEST_ASSERT_TRUE(device.startReadInputs(763U, 100U, 2U).inProgress());
    uint8_t used = 0U;
    TEST_ASSERT_TRUE(device.pollOperation(763U, 100U, 1U, used).inProgress());
    TEST_ASSERT_TRUE(
        device.pollOperation(763U, 102U, 1U, used).is(Err::I2C_BUS));
    const OperationResult result = takeResult(device, 763U);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::FAILED),
                            static_cast<uint8_t>(result.outcome));
    TEST_ASSERT_TRUE(result.status.is(Err::I2C_BUS));
    TEST_ASSERT_TRUE(result.cleanupAttempted);
    TEST_ASSERT_FALSE(result.cleanupRequired);
    TEST_ASSERT_TRUE(result.cleanupAfterDeadline);
  }
}

void test_input_read_failures_survive_successful_cleanup_in_health_and_validity() {
  {
    FakeBus bus;
    PCA9555::PCA9555 device;
    bindAndApply(device, bus, RegisterImage{});
    TEST_ASSERT_TRUE(device.lastObservedState().valid(PAIR_INPUTS));
    clearTransactions(bus);
    const uint32_t successesBefore = device.totalSuccess();
    const uint32_t failuresBefore = device.totalFailures();

    armReadFault(bus, cmd::REG_INPUT_PORT_0, TransportCode::BUS_ERROR,
                 0U, -363, WriteEffect::MAY_HAVE_COMMITTED, 0U);
    PortData inputs{};
    TEST_ASSERT_TRUE(device.readInputs(inputs).is(Err::I2C_BUS));
    TEST_ASSERT_EQUAL_UINT(2U, bus.transactionCount);
    assertTransaction(bus, 1U, 'W', cmd::ERRATA_SAFE_CMD);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::DEGRADED),
                            static_cast<uint8_t>(device.state()));
    TEST_ASSERT_EQUAL_UINT8(1U, device.consecutiveFailures());
    TEST_ASSERT_EQUAL_UINT32(successesBefore, device.totalSuccess());
    TEST_ASSERT_EQUAL_UINT32(failuresBefore + 1U, device.totalFailures());
    TEST_ASSERT_FALSE(device.lastObservedState().valid(PAIR_INPUTS));
  }

  {
    FakeBus bus;
    PCA9555::PCA9555 device;
    bindAndApply(device, bus, RegisterImage{});
    TEST_ASSERT_TRUE(device.lastObservedState().valid(PAIR_INPUTS));
    clearTransactions(bus);
    const uint32_t successesBefore = device.totalSuccess();

    armReadFault(bus, cmd::REG_INPUT_PORT_0, TransportCode::TIMEOUT,
                 0U, -364, WriteEffect::MAY_HAVE_COMMITTED, 0U);
    TEST_ASSERT_TRUE(device.startReadInputs(764U, 100U, 100U).inProgress());
    uint8_t used = 0U;
    TEST_ASSERT_TRUE(
        device.pollOperation(764U, 100U, 2U, used).is(Err::I2C_TIMEOUT));
    TEST_ASSERT_EQUAL_UINT8(2U, used);
    TEST_ASSERT_FALSE(device.lastObservedState().valid(PAIR_INPUTS));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::DEGRADED),
                            static_cast<uint8_t>(device.state()));
    TEST_ASSERT_EQUAL_UINT8(1U, device.consecutiveFailures());
    TEST_ASSERT_EQUAL_UINT32(successesBefore, device.totalSuccess());
    const OperationResult result = takeResult(device, 764U);
    TEST_ASSERT_TRUE(result.cleanupAttempted);
    TEST_ASSERT_TRUE(result.cleanupStatus.ok());
    TEST_ASSERT_FALSE(result.cleanupRequired);
  }
}

void test_interrupt_helpers_are_bounded_exclusive_and_preserve_not_attempted_pointer() {
  FakeBus bus;
  bus.pointer = cmd::REG_CONFIG_PORT_1;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());

  TEST_ASSERT_TRUE(device.clearInterrupts().ok());
  TEST_ASSERT_EQUAL_UINT(2U, bus.transactionCount);
  assertTransaction(bus, 0U, 'R', cmd::REG_INPUT_PORT_0);
  assertTransaction(bus, 1U, 'W', cmd::ERRATA_SAFE_CMD);
  TEST_ASSERT_EQUAL_HEX8(cmd::ERRATA_SAFE_CMD, bus.pointer);

  clearTransactions(bus);
  bus.pointer = cmd::REG_CONFIG_PORT_1;
  armWriteFault(bus, cmd::ERRATA_SAFE_CMD, TransportCode::NACK_DATA,
                WriteEffect::NOT_ATTEMPTED, 0U, -361);
  TEST_ASSERT_TRUE(device.applyInterruptErrataWorkaround()
                       .is(Err::I2C_NACK_DATA));
  TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
  TEST_ASSERT_EQUAL_HEX8(cmd::REG_CONFIG_PORT_1, bus.pointer);

  clearTransactions(bus);
  TEST_ASSERT_TRUE(device.startVerifyImage(760U, image(), 0U, 100U)
                       .inProgress());
  TEST_ASSERT_TRUE(device.clearInterrupts().is(Err::BUSY));
  TEST_ASSERT_TRUE(device.applyInterruptErrataWorkaround().is(Err::BUSY));
  TEST_ASSERT_EQUAL_UINT(0U, bus.transactionCount);
  TEST_ASSERT_TRUE(device.cancelOperation(760U).ok());
  (void)takeResult(device, 760U);
}

void test_scalar_observations_clear_pair_validity_until_a_full_pair_read() {
  {
    FakeBus bus;
    PCA9555::PCA9555 device;
    TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
    PortData inputs{};
    TEST_ASSERT_TRUE(device.readInputs(inputs).ok());
    TEST_ASSERT_TRUE(device.lastObservedState().valid(PAIR_INPUTS));

    uint8_t input0 = 0U;
    TEST_ASSERT_TRUE(device.readInput(Port::PORT_0, input0).ok());
    TEST_ASSERT_FALSE(device.lastObservedState().valid(PAIR_INPUTS));

    TEST_ASSERT_TRUE(device.readInputs(inputs).ok());
    TEST_ASSERT_TRUE(device.lastObservedState().valid(PAIR_INPUTS));
  }

  {
    FakeBus bus;
    PCA9555::PCA9555 device;
    bindAndApply(device, bus, image());
    TEST_ASSERT_TRUE(device.lastObservedState().valid(PAIR_OUTPUTS));

    uint8_t output0 = 0U;
    TEST_ASSERT_TRUE(device.readOutput(Port::PORT_0, output0).ok());
    TEST_ASSERT_FALSE(device.lastObservedState().valid(PAIR_OUTPUTS));

    uint8_t pair[2] = {};
    TEST_ASSERT_TRUE(
        device.readRegisters(cmd::REG_OUTPUT_PORT_0, pair, 2U).ok());
    TEST_ASSERT_TRUE(device.lastObservedState().valid(PAIR_OUTPUTS));

    TEST_ASSERT_TRUE(device.readRegister(cmd::REG_OUTPUT_PORT_1, output0).ok());
    TEST_ASSERT_FALSE(device.lastObservedState().valid(PAIR_OUTPUTS));
    TEST_ASSERT_TRUE(
        device.readRegisters(cmd::REG_OUTPUT_PORT_0, pair, 2U).ok());
    TEST_ASSERT_TRUE(device.lastObservedState().valid(PAIR_OUTPUTS));
  }
}

void test_synchronous_input_read_preserves_data_when_park_fails() {
  FakeBus bus;
  bus.regs[cmd::REG_INPUT_PORT_0] = 0xAAU;
  bus.regs[cmd::REG_INPUT_PORT_1] = 0x55U;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  armWriteFault(bus, cmd::ERRATA_SAFE_CMD, TransportCode::NACK_DATA,
                WriteEffect::NOT_ATTEMPTED, 0U, -360);
  PortData inputs{};
  const Status status = device.readInputs(inputs);
  TEST_ASSERT_TRUE(status.is(Err::I2C_NACK_DATA));
  TEST_ASSERT_EQUAL_HEX16(0x55AA, inputs.combined());
  TEST_ASSERT_EQUAL_UINT(2U, bus.transactionCount);
}

void test_register_pair_round_trip_and_odd_start_wrap_match_chip_protocol() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, RegisterImage{});
  clearTransactions(bus);
  const uint8_t values[2] = {0x12U, 0x34U};
  TEST_ASSERT_TRUE(device.writeRegisters(cmd::REG_OUTPUT_PORT_1, values, 2U).ok());
  TEST_ASSERT_EQUAL_HEX8(0x34, bus.regs[cmd::REG_OUTPUT_PORT_0]);
  TEST_ASSERT_EQUAL_HEX8(0x12, bus.regs[cmd::REG_OUTPUT_PORT_1]);

  // A complete odd-start write establishes the canonical combined shadow as
  // P1:P0 = 0x1234. The following RMW must preserve that byte ordering.
  TEST_ASSERT_TRUE(device.setOutputBits(0x0001U).ok());
  TEST_ASSERT_EQUAL_HEX8(0x35, bus.regs[cmd::REG_OUTPUT_PORT_0]);
  TEST_ASSERT_EQUAL_HEX8(0x12, bus.regs[cmd::REG_OUTPUT_PORT_1]);

  uint8_t readback[2] = {};
  TEST_ASSERT_TRUE(device.readRegisters(cmd::REG_OUTPUT_PORT_1, readback, 2U).ok());
  TEST_ASSERT_EQUAL_HEX8(0x12, readback[0]);
  TEST_ASSERT_EQUAL_HEX8(0x35, readback[1]);
  const ObservedState observed = device.lastObservedState();
  TEST_ASSERT_TRUE(observed.valid(PAIR_OUTPUTS));
  TEST_ASSERT_EQUAL_HEX16(0x1235, observed.registers.outputs);
  TEST_ASSERT_EQUAL_UINT(3U, bus.transactionCount);
}

void test_invalid_preload_pin_is_bus_silent() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, RegisterImage{});
  const uint32_t before = busTraffic(bus);
  TEST_ASSERT_TRUE(device.preloadOutput(static_cast<Pin>(16U), Level::LOW_LEVEL)
                       .is(Err::INVALID_PARAM));
  TEST_ASSERT_TRUE(device.preloadOutput(static_cast<Pin>(0xFFU), false)
                       .is(Err::INVALID_PARAM));
  TEST_ASSERT_TRUE(device.writePin(Pin::P00, static_cast<Level>(2U))
                       .is(Err::INVALID_PARAM));
  TEST_ASSERT_TRUE(device.preloadOutput(Pin::P00, static_cast<Level>(0xFFU))
                       .is(Err::INVALID_PARAM));
  assertBusSilentSince(bus, before);
}

void test_read_pin_preserves_output_on_read_failure_but_uses_data_on_park_failure() {
  {
    FakeBus bus;
    PCA9555::PCA9555 device;
    TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
    armReadFault(bus, cmd::REG_INPUT_PORT_0, TransportCode::TIMEOUT, 0U, -380);
    Level level = Level::HIGH_LEVEL;
    TEST_ASSERT_TRUE(device.readPin(Pin::P00, level).is(Err::I2C_TIMEOUT));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Level::HIGH_LEVEL),
                            static_cast<uint8_t>(level));

    armReadFault(bus, cmd::REG_INPUT_PORT_0, TransportCode::BUS_ERROR, 0U, -381);
    bool high = true;
    TEST_ASSERT_TRUE(device.readPin(Pin::P00, high).is(Err::I2C_BUS));
    TEST_ASSERT_TRUE(high);
  }

  {
    FakeBus bus;
    bus.regs[cmd::REG_INPUT_PORT_0] = 0x01U;
    PCA9555::PCA9555 device;
    TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
    armWriteFault(bus, cmd::ERRATA_SAFE_CMD, TransportCode::NACK_DATA,
                  WriteEffect::NOT_ATTEMPTED, 0U, -382);
    Level level = Level::LOW_LEVEL;
    TEST_ASSERT_TRUE(device.readPin(Pin::P00, level).is(Err::I2C_NACK_DATA));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Level::HIGH_LEVEL),
                            static_cast<uint8_t>(level));
  }
}

void test_read_inputs_and_clear_preserves_output_on_read_failure_and_returns_park_data() {
  FakeBus bus;
  bus.regs[cmd::REG_INPUT_PORT_0] = 0x12U;
  bus.regs[cmd::REG_INPUT_PORT_1] = 0x34U;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  uint16_t value = 0U;
  TEST_ASSERT_TRUE(device.readInputsAndClearInterrupt(value).ok());
  TEST_ASSERT_EQUAL_HEX16(0x3412, value);

  armReadFault(bus, cmd::REG_INPUT_PORT_0, TransportCode::TIMEOUT, 0U, -383);
  value = 0xA55AU;
  TEST_ASSERT_TRUE(device.readInputsAndClearInterrupt(value).is(Err::I2C_TIMEOUT));
  TEST_ASSERT_EQUAL_HEX16(0xA55A, value);

  bus.regs[cmd::REG_INPUT_PORT_0] = 0xABU;
  bus.regs[cmd::REG_INPUT_PORT_1] = 0xCDU;
  armWriteFault(bus, cmd::ERRATA_SAFE_CMD, TransportCode::BUS_ERROR,
                WriteEffect::NOT_ATTEMPTED, 0U, -384);
  value = 0U;
  TEST_ASSERT_TRUE(device.readInputsAndClearInterrupt(value).is(Err::I2C_BUS));
  TEST_ASSERT_EQUAL_HEX16(0xCDAB, value);
}

void test_input_registers_remain_read_only_in_fake_and_public_api() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  const uint32_t before = busTraffic(bus);
  TEST_ASSERT_TRUE(device.writeRegister(cmd::REG_INPUT_PORT_0, 0U)
                       .is(Err::INVALID_PARAM));
  TEST_ASSERT_EQUAL_UINT32(before, busTraffic(bus));
  TEST_ASSERT_EQUAL_HEX8(0xFF, bus.regs[cmd::REG_INPUT_PORT_0]);
}

void test_invalid_register_lengths_ports_and_pins_are_bus_silent() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  const uint32_t before = busTraffic(bus);
  uint8_t value = 0U;
  uint8_t data[3] = {};
  TEST_ASSERT_TRUE(device.readRegister(0x08U, value).is(Err::INVALID_PARAM));
  TEST_ASSERT_TRUE(device.readRegisters(cmd::REG_OUTPUT_PORT_0, data, 0U)
                       .is(Err::INVALID_PARAM));
  TEST_ASSERT_TRUE(device.readRegisters(cmd::REG_OUTPUT_PORT_0, data, 3U)
                       .is(Err::INVALID_PARAM));
  TEST_ASSERT_TRUE(device.writeRegisters(cmd::REG_OUTPUT_PORT_0, data, 3U)
                       .is(Err::INVALID_PARAM));
  TEST_ASSERT_TRUE(device.readOutput(static_cast<Port>(2U), value)
                       .is(Err::INVALID_PARAM));
  Level level = Level::LOW_LEVEL;
  TEST_ASSERT_TRUE(device.readPin(static_cast<Pin>(16U), level)
                       .is(Err::INVALID_PARAM));
  assertBusSilentSince(bus, before);
}

void test_transport_short_counts_are_rejected_and_never_fake_success() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, RegisterImage{});
  clearTransactions(bus);
  bus.fault = FakeFault{
      true, 'R', cmd::REG_OUTPUT_PORT_0,
      TransportResult{TransportCode::OK, 0, WriteEffect::NOT_APPLICABLE, 1U, 1U},
      0U, 1U};
  PortData outputs{0xAAU, 0xBBU};
  TEST_ASSERT_TRUE(device.readOutputs(outputs).is(Err::I2C_ERROR));
  TEST_ASSERT_EQUAL_HEX8(0xAA, outputs.port0);
  TEST_ASSERT_EQUAL_HEX8(0xBB, outputs.port1);
  TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
}

void test_transport_timeout_and_owner_deadline_remain_distinct() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  armReadFault(bus, cmd::REG_OUTPUT_PORT_0, TransportCode::TIMEOUT, 0U, -370);
  PortData outputs;
  TEST_ASSERT_TRUE(device.readOutputs(outputs).is(Err::I2C_TIMEOUT));
  TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);

  clearTransactions(bus);
  TEST_ASSERT_TRUE(device.startVerifyImage(81U, image(), 10U, 1U).inProgress());
  uint8_t used = 3U;
  TEST_ASSERT_TRUE(device.pollOperation(81U, 11U, 1U, used).is(Err::TIMEOUT));
  TEST_ASSERT_EQUAL_UINT8(0U, used);
  TEST_ASSERT_EQUAL_UINT(0U, bus.transactionCount);
  (void)takeResult(device, 81U);
}

void test_operation_callback_timeouts_share_remaining_deadline_budget() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, RegisterImage{});
  clearTransactions(bus);
  TEST_ASSERT_TRUE(device.startVerifyImage(811U, RegisterImage{}, 100U, 9U)
                       .inProgress());
  uint8_t used = 0U;
  TEST_ASSERT_TRUE(device.pollOperation(811U, 100U, 3U, used).ok());
  TEST_ASSERT_EQUAL_UINT8(3U, used);
  TEST_ASSERT_EQUAL_UINT(3U, bus.transactionCount);
  uint32_t timeoutSum = 0U;
  for (size_t i = 0U; i < bus.transactionCount; ++i) {
    TEST_ASSERT_TRUE(bus.transactions[i].timeoutMs > 0U);
    timeoutSum += bus.transactions[i].timeoutMs;
  }
  TEST_ASSERT_TRUE(timeoutSum <= 9U);
  (void)takeResult(device, 811U);
}

void test_near_deadline_callback_count_respects_minimum_timeout() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  TEST_ASSERT_TRUE(
      device.startApplyImage(812U, RegisterImage{}, 100U, 3U).inProgress());

  uint8_t used = 0U;
  TEST_ASSERT_TRUE(device.pollOperation(812U, 100U, 8U, used).inProgress());
  TEST_ASSERT_EQUAL_UINT8(3U, used);
  TEST_ASSERT_EQUAL_UINT(3U, bus.transactionCount);
  uint32_t timeoutSum = 0U;
  for (size_t i = 0U; i < bus.transactionCount; ++i) {
    TEST_ASSERT_EQUAL_UINT32(1U, bus.transactions[i].timeoutMs);
    timeoutSum += bus.transactions[i].timeoutMs;
  }
  TEST_ASSERT_EQUAL_UINT32(3U, timeoutSum);

  const uint32_t beforeDeadline = busTraffic(bus);
  TEST_ASSERT_TRUE(device.pollOperation(812U, 103U, 8U, used)
                       .is(Err::TIMEOUT));
  TEST_ASSERT_EQUAL_UINT8(0U, used);
  assertBusSilentSince(bus, beforeDeadline);
  const OperationResult result = takeResult(device, 812U);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::TIMED_OUT),
                          static_cast<uint8_t>(result.outcome));
}

void test_detach_is_passive_repeatable_and_retains_active_cancellation_result() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  TEST_ASSERT_TRUE(device.startApplyImage(82U, image(), 0U, 100U).inProgress());
  const uint32_t before = busTraffic(bus);
  TEST_ASSERT_TRUE(device.detach().ok());
  assertBusSilentSince(bus, before);
  TEST_ASSERT_FALSE(device.isBound());
  TEST_ASSERT_TRUE(device.detach().ok());
  TEST_ASSERT_TRUE(device.operationResultPending());
  TEST_ASSERT_EQUAL_UINT32(82U, device.activeRequestId());
  const OperationResult result = takeResult(device, device.activeRequestId());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::CANCELLED),
                          static_cast<uint8_t>(result.outcome));
  TEST_ASSERT_TRUE(device.detach().ok());
  TEST_ASSERT_TRUE(device.end().ok());
  assertBusSilentSince(bus, before);
}

void test_rebind_is_rejected_while_operation_or_result_is_pending() {
  FakeBus first;
  FakeBus second;
  second.address = 0x21U;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(first)).ok());
  TEST_ASSERT_TRUE(device.startApplyImage(83U, image(), 0U, 100U).inProgress());
  TEST_ASSERT_TRUE(device.bind(makeConfig(second)).is(Err::BUSY));
  TEST_ASSERT_TRUE(device.getConfig().i2cUser == &first);
  TEST_ASSERT_TRUE(device.cancelOperation(83U).ok());
  TEST_ASSERT_TRUE(device.bind(makeConfig(second)).is(Err::BUSY));
  (void)takeResult(device, 83U);
  TEST_ASSERT_TRUE(device.bind(makeConfig(second)).ok());
  TEST_ASSERT_TRUE(device.getConfig().i2cUser == &second);
  TEST_ASSERT_EQUAL_UINT32(0U, busTraffic(second));
}

void test_detach_refuses_to_abandon_required_pointer_cleanup() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  TEST_ASSERT_TRUE(device.startReadInputs(84U, 0U, 100U).inProgress());
  uint8_t used = 0U;
  TEST_ASSERT_TRUE(device.pollOperation(84U, 0U, 1U, used).inProgress());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationPhase::POINTER_PARK),
                          static_cast<uint8_t>(device.operationPhase()));
  const uint32_t before = busTraffic(bus);
  TEST_ASSERT_TRUE(device.detach().is(Err::BUSY));
  TEST_ASSERT_TRUE(device.isBound());
  assertBusSilentSince(bus, before);
  TEST_ASSERT_TRUE(device.cancelOperation(84U).inProgress());
  TEST_ASSERT_TRUE(device.pollOperation(84U, 1U, 1U, used).is(Err::CANCELLED));
  (void)takeResult(device, 84U);
  TEST_ASSERT_TRUE(device.detach().ok());
}

void test_wire_read_adapter_reports_command_phase_evidence() {
  TwoWire wire;
  const uint8_t command = cmd::REG_INPUT_PORT_0;
  uint8_t data[2] = {0U, 0U};

  wire._setEndTransmissionResult(2U);  // Address NACK.
  TransportResult result = transport::wireWriteRead(
      cmd::BASE_ADDRESS, &command, 1U, data, 2U, 10U, &wire);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WriteEffect::NOT_ATTEMPTED),
                          static_cast<uint8_t>(result.writeEffect));
  TEST_ASSERT_EQUAL_UINT32(0U, result.completedTxBytes);

  wire._setEndTransmissionResult(3U);  // Command-byte NACK.
  result = transport::wireWriteRead(
      cmd::BASE_ADDRESS, &command, 1U, data, 2U, 10U, &wire);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WriteEffect::MAY_HAVE_COMMITTED),
                          static_cast<uint8_t>(result.writeEffect));

  wire._setEndTransmissionResult(4U);  // Ambiguous bus error.
  result = transport::wireWriteRead(
      cmd::BASE_ADDRESS, &command, 1U, data, 2U, 10U, &wire);
  TEST_ASSERT_EQUAL_UINT8(
      static_cast<uint8_t>(WriteEffect::MAY_HAVE_COMMITTED),
      static_cast<uint8_t>(result.writeEffect));

  wire._clearEndTransmissionResult();
  wire._setRequestFromResult(0U);  // Combined transfer failed without read evidence.
  result = transport::wireWriteRead(
      cmd::BASE_ADDRESS, &command, 1U, data, 2U, 10U, &wire);
  TEST_ASSERT_EQUAL_UINT8(
      static_cast<uint8_t>(WriteEffect::MAY_HAVE_COMMITTED),
      static_cast<uint8_t>(result.writeEffect));
  TEST_ASSERT_EQUAL_UINT32(0U, result.completedTxBytes);
  TEST_ASSERT_EQUAL_UINT32(0U, result.completedRxBytes);

  wire._setRequestFromResult(1U);  // Accepted command, short receive.
  result = transport::wireWriteRead(
      cmd::BASE_ADDRESS, &command, 1U, data, 2U, 10U, &wire);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WriteEffect::COMMITTED),
                          static_cast<uint8_t>(result.writeEffect));
  TEST_ASSERT_EQUAL_UINT32(1U, result.completedTxBytes);
  TEST_ASSERT_EQUAL_UINT32(1U, result.completedRxBytes);
}

void test_wire_adapter_probe_reports_address_nack_and_stays_health_neutral() {
  TwoWire wire;
  PCA9555::PCA9555 device;
  Config config;
  config.i2cWrite = transport::wireWrite;
  config.i2cWriteRead = transport::wireWriteRead;
  config.i2cUser = &wire;
  config.i2cTimeoutMs = 10U;
  TEST_ASSERT_TRUE(device.bind(config).ok());

  wire._setEndTransmissionResult(2U);
  TEST_ASSERT_TRUE(device.probe().is(Err::DEVICE_NOT_FOUND));
  TEST_ASSERT_EQUAL_UINT32(0U, device.totalSuccess());
  TEST_ASSERT_EQUAL_UINT32(0U, device.totalFailures());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::READY),
                          static_cast<uint8_t>(device.state()));

  wire._setEndTransmissionResult(4U);
  TEST_ASSERT_TRUE(device.probe().is(Err::I2C_BUS));
  TEST_ASSERT_EQUAL_UINT32(0U, device.totalSuccess());
  TEST_ASSERT_EQUAL_UINT32(0U, device.totalFailures());
}

void test_wire_init_reports_begin_failure() {
  Wire._setBeginResult(false);
  TEST_ASSERT_FALSE(transport::initWire(8, 9, 400000U, 50U));
  Wire._setBeginResult(true);
  TEST_ASSERT_TRUE(transport::initWire(8, 9, 400000U, 50U));
}

// Times from DriverBench rules/driver/v1/vectors.json, group deadline.
void test_time_limit_counts_from_start_up_to_49_days() {
  struct Poll { uint32_t nowMs; bool expired; };
  static constexpr struct {
    uint32_t startMs;
    uint32_t limitMs;
    Poll polls[5];
    size_t count;
  } CASES[] = {
      {1000U, 500U, {{1000U, false}, {1499U, false}, {1500U, true}, {1501U, true}}, 4U},
      {4294967096U, 500U, {{4294967295U, false}, {0U, false}, {299U, false}, {300U, true}}, 4U},
      {4294966796U, 500U, {{4294967295U, false}, {0U, true}}, 2U},
      {0U, 1U, {{0U, false}, {1U, true}}, 2U},
      {1000U, 500U, {{2142721000U, true}}, 1U},   // 24.8 days
      {1000U, 500U, {{2151361000U, true}}, 1U},   // 24.9 days
      {1000U, 500U, {{2147485147U, true}}, 1U},   // 2^31 - 1 ms after the limit
      {1000U, 500U, {{2147485148U, true}}, 1U},
      {1000U, 500U, {{2147485149U, true}}, 1U},
      {1000U, 500U, {{4294081000U, true}}, 1U},   // 49.7 days
      {1000U, 500U, {{4294908295U, true}}, 1U},   // longest allowed gap
      {1000U, 500U, {{1500U, true}, {2151361500U, true}, {4294081500U, true},
                     {1000U, true}, {1499U, true}}, 5U},
      {4294962296U, 60000U, {{4294963296U, false}, {2151356000U, true}}, 2U},
      // A little older than the start counts as the start.
      {1000U, 500U, {{991U, false}, {1000U, false}, {1499U, false}, {1500U, true}}, 4U},
      {5U, 20U, {{4294967292U, false}, {5U, false}, {24U, false}, {25U, true}}, 4U},
      {100000U, 500U, {{40000U, false}, {100499U, false}, {100500U, true}}, 3U}};

  for (const auto& test : CASES) {
    FakeBus bus;
    PCA9555::PCA9555 device;
    TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
    TEST_ASSERT_TRUE(device.startApplyImage(21U, image(), test.startMs,
                                            test.limitMs).inProgress());
    bool ended = false;
    for (size_t i = 0U; i < test.count; ++i) {
      const bool last = i + 1U == test.count;
      const uint8_t budget = test.polls[i].expired || last ? 255U : 0U;
      uint8_t used = 9U;
      const Status status =
          device.pollOperation(21U, test.polls[i].nowMs, budget, used);
      TEST_ASSERT_EQUAL_UINT8(0U, used);
      if (ended) {
        TEST_ASSERT_TRUE(status.is(Err::BUSY));
      } else {
        TEST_ASSERT_TRUE(status.is(test.polls[i].expired ? Err::TIMEOUT
                                                         : Err::IN_PROGRESS));
        ended = test.polls[i].expired;
      }
    }
    TEST_ASSERT_EQUAL_UINT32(0U, busTraffic(bus));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::TIMED_OUT),
                            static_cast<uint8_t>(takeResult(device, 21U).outcome));
  }
}

void test_older_poll_time_gives_no_longer_transfer_timeout() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  Config config = makeConfig(bus);
  config.i2cTimeoutMs = 1000U;
  TEST_ASSERT_TRUE(device.bind(config).ok());
  TEST_ASSERT_TRUE(device.startVerifyImage(22U, image(), 1000U, 90U).inProgress());
  uint8_t used = 0U;
  TEST_ASSERT_TRUE(device.pollOperation(22U, 400U, 1U, used).inProgress());
  TEST_ASSERT_EQUAL_UINT32(90U, bus.transactions[0].timeoutMs);
}

void test_late_poll_runs_only_the_owed_pointer_park() {
  // 2^31 ms and 49.6 days after the limit at 110.
  static constexpr uint32_t LATE[] = {0x8000006EU, 4290000000U};
  for (uint32_t late : LATE) {
    FakeBus bus;
    PCA9555::PCA9555 device;
    TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
    TEST_ASSERT_TRUE(device.startReadInputs(23U, 100U, 10U).inProgress());
    uint8_t used = 0U;
    TEST_ASSERT_TRUE(device.pollOperation(23U, 100U, 1U, used).inProgress());
    TEST_ASSERT_TRUE(device.pollOperation(23U, late, 0U, used).inProgress());
    TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
    TEST_ASSERT_TRUE(device.pollOperation(23U, late, 255U, used).is(Err::TIMEOUT));
    TEST_ASSERT_EQUAL_UINT8(1U, used);
    TEST_ASSERT_EQUAL_UINT(2U, bus.transactionCount);
    TEST_ASSERT_EQUAL_UINT32(10U, bus.transactions[1].timeoutMs);
    const OperationResult result = takeResult(device, 23U);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::TIMED_OUT),
                            static_cast<uint8_t>(result.outcome));
    TEST_ASSERT_TRUE(result.cleanupAfterDeadline);
    TEST_ASSERT_FALSE(result.cleanupRequired);
  }
}

void test_invalidate_device_state_sends_nothing_and_drops_all_trust() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.invalidateDeviceState().is(Err::NOT_INITIALIZED));
  const RegisterImage wanted = image();
  bindAndApply(device, bus, wanted);
  TEST_ASSERT_TRUE(device.lastObservedState().valid(PAIR_ALL));
  bus.regs[2] = 0x00U;
  PortData outputs;
  TEST_ASSERT_TRUE(device.readOutputs(outputs).ok());
  TEST_ASSERT_EQUAL_HEX8(PAIR_OUTPUTS, device.lastObservedState().mismatchPairs);
  TEST_ASSERT_TRUE(device.invalidateDeviceState().ok());
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.lastObservedState().mismatchPairs);
  (void)applyImage(device, bus, wanted, 20U);
  const uint32_t successes = device.totalSuccess();

  // A running operation owns the state.
  TEST_ASSERT_TRUE(device.startVerifyImage(24U, wanted, 0U, 100U).inProgress());
  const Status active = device.invalidateDeviceState();
  TEST_ASSERT_TRUE(active.is(Err::BUSY));
  TEST_ASSERT_EQUAL_INT32(static_cast<int32_t>(BusyDetail::OPERATION_ACTIVE),
                          active.detail);
  TEST_ASSERT_TRUE(device.operationActive());
  TEST_ASSERT_EQUAL_HEX8(PAIR_ALL_WRITABLE, device.shadowValidPairs());
  TEST_ASSERT_TRUE(device.cancelOperation(24U).ok());

  // A pending result stays.
  fakePowerCycle(bus);
  clearTransactions(bus);
  TEST_ASSERT_TRUE(device.invalidateDeviceState().ok());
  TEST_ASSERT_TRUE(takeResult(device, 24U).status.is(Err::CANCELLED));
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.shadowValidPairs());
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.lastObservedState().validPairs);
  TEST_ASSERT_TRUE(device.writePin(Pin::P00, true).is(Err::SHADOW_INVALID));
  TEST_ASSERT_TRUE(device.setDirection(Pin::P00, Direction::INPUT_MODE)
                       .is(Err::SHADOW_INVALID));
  TEST_ASSERT_TRUE(device.setPinPolarity(Pin::P00, true).is(Err::SHADOW_INVALID));
  TEST_ASSERT_EQUAL_UINT(0U, bus.transactionCount);
  TEST_ASSERT_EQUAL_UINT32(successes, device.totalSuccess());
  TEST_ASSERT_TRUE(device.isBound());

  // The old settings are no longer a basis for a comparison, and an old
  // contradiction is gone too.
  ObservedState observed;
  TEST_ASSERT_TRUE(device.readObservedState(observed).ok());
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, observed.mismatchPairs);
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.shadowValidPairs());

  (void)applyImage(device, bus, wanted, 25U, 200U);
  TEST_ASSERT_TRUE(device.writePin(Pin::P00, true).ok());

  // An ambiguous write keeps its own, stronger mark.
  armWriteFault(bus, 0x02U, TransportCode::TIMEOUT,
                WriteEffect::MAY_HAVE_COMMITTED, 1U);
  TEST_ASSERT_TRUE(device.writeOutputs(PortData{}).is(Err::I2C_TIMEOUT));
  TEST_ASSERT_TRUE(device.invalidateDeviceState().ok());
  TEST_ASSERT_TRUE(device.writePin(Pin::P00, true).is(Err::STATE_UNCERTAIN));
}

void test_restart_seen_late_in_a_verify_ends_trust_in_earlier_pairs() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  const RegisterImage wanted{0xA55AU, 0x0000U, 0xF00FU};
  bindAndApply(device, bus, wanted);
  TEST_ASSERT_TRUE(device.startVerifyImage(26U, wanted, 0U, 100U).inProgress());
  uint8_t used = 0U;
  TEST_ASSERT_TRUE(device.pollOperation(26U, 0U, 1U, used).inProgress());
  fakePowerCycle(bus);  // After the latches were read and matched.
  TEST_ASSERT_TRUE(device.pollOperation(26U, 1U, 255U, used).is(Err::VERIFY_MISMATCH));
  const OperationResult result = takeResult(device, 26U);
  TEST_ASSERT_EQUAL_HEX8(PAIR_DIRECTIONS, result.mismatchPairs);
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, result.shadowValidPairs);
  TEST_ASSERT_TRUE(device.writePin(Pin::P00, true).is(Err::SHADOW_INVALID));
}

void test_each_changed_pair_is_reported_after_the_trust_has_ended() {
  {
    FakeBus bus;
    PCA9555::PCA9555 device;
    bindAndApply(device, bus, image());
    fakePowerCycle(bus);
    ObservedState observed;
    TEST_ASSERT_TRUE(device.readObservedState(observed).ok());
    TEST_ASSERT_EQUAL_HEX8(PAIR_ALL_WRITABLE, observed.mismatchPairs);
    TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.shadowValidPairs());
    // The chip's value is the last known one now.
    TEST_ASSERT_TRUE(device.readObservedState(observed).ok());
    TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, observed.mismatchPairs);

    // A new binding knows nothing about the chip.
    (void)applyImage(device, bus, image(), 30U);
    fakePowerCycle(bus);
    bus.regs[2] = 0x00U;
    TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
    TEST_ASSERT_TRUE(device.readObservedState(observed).ok());
    TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, observed.mismatchPairs);
  }
  {
    // One byte is enough to see it.
    FakeBus bus;
    PCA9555::PCA9555 device;
    bindAndApply(device, bus, image());
    fakePowerCycle(bus);
    uint8_t value = 0U;
    TEST_ASSERT_TRUE(device.readRegister(0x02U, value).ok());
    TEST_ASSERT_TRUE(device.readRegister(0x04U, value).ok());
    TEST_ASSERT_TRUE(device.readRegister(0x06U, value).ok());
    TEST_ASSERT_EQUAL_HEX8(PAIR_ALL_WRITABLE, device.lastObservedState().mismatchPairs);
  }
  {
    // The driver knows its own one-port write, so the next read is no contradiction.
    FakeBus bus;
    PCA9555::PCA9555 device;
    bindAndApply(device, bus, image());
    bus.regs[0x06U] = 0xFFU;
    PortData data;
    TEST_ASSERT_TRUE(device.getConfiguration(data).ok());
    TEST_ASSERT_TRUE(device.writeOutput(Port::PORT_0, 0x11U).ok());
    TEST_ASSERT_TRUE(device.readOutputs(data).ok());
    TEST_ASSERT_EQUAL_HEX16(0xA511U, data.combined());
    TEST_ASSERT_EQUAL_HEX8(PAIR_DIRECTIONS, device.lastObservedState().mismatchPairs);
  }
}

// Trust in latches and directions, but the other polarity port was never written.
// Each way to learn a polarity value must be a basis for the next read.
void test_a_value_that_was_only_read_is_compared_with_the_next_read() {
  using Call = Status (*)(PCA9555::PCA9555&);
  static constexpr Call READS[] = {
      [](PCA9555::PCA9555& d) { PortData data; return d.getPolarity(data); },
      [](PCA9555::PCA9555& d) { uint8_t value = 0U; return d.readRegister(0x04U, value); },
      [](PCA9555::PCA9555& d) { uint8_t value = 0U; return d.getPortPolarity(Port::PORT_0, value); },
      [](PCA9555::PCA9555& d) { bool on = false; return d.getPinPolarity(Pin::P02, on); },
      [](PCA9555::PCA9555& d) { ObservedState all; return d.readObservedState(all); }};
  static constexpr Call LEARNS[] = {
      READS[0], READS[1],
      [](PCA9555::PCA9555& d) { return d.setPortPolarity(Port::PORT_0, 0x04U); },
      [](PCA9555::PCA9555& d) { return d.writeRegister(0x04U, 0x04U); }};
  for (const Call learn : LEARNS) {
    for (const Call read : READS) {
      FakeBus bus;
      PCA9555::PCA9555 device;
      TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
      TEST_ASSERT_TRUE(device.writeOutputs(PortData{0xFCU, 0xFFU}).ok());
      TEST_ASSERT_TRUE(device.setConfiguration(PortData{0xFCU, 0xFFU}).ok());
      bus.regs[4] = 0x04U;
      TEST_ASSERT_TRUE(learn(device).ok());
      TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.lastObservedState().mismatchPairs);
      TEST_ASSERT_EQUAL_HEX8(PAIR_OUTPUTS | PAIR_DIRECTIONS, device.shadowValidPairs());

      fakePowerCycle(bus);
      TEST_ASSERT_TRUE(read(device).ok());
      TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.shadowValidPairs());
      clearTransactions(bus);
      // The driver must not drive P00 again with its old value.
      TEST_ASSERT_TRUE(device.configureInputBits(0x0002U).is(Err::SHADOW_INVALID));
      TEST_ASSERT_EQUAL_UINT(0U, bus.transactionCount);
    }
  }

  // Port 1 alone has changed, after a read of both ports and after a raw write of port 0.
  for (const Call learn : {LEARNS[0], LEARNS[3]}) {
    FakeBus bus;
    PCA9555::PCA9555 device;
    TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
    bus.regs[5] = 0x80U;
    if (learn == LEARNS[3]) {
      TEST_ASSERT_TRUE(device.setPolarity(PortData{0x00U, 0x80U}).ok());
    }
    TEST_ASSERT_TRUE(learn(device).ok());
    TEST_ASSERT_TRUE(device.writeOutputs(PortData{}).ok());
    bus.regs[5] = 0x00U;
    bool inverted = false;
    TEST_ASSERT_TRUE(device.getPinPolarity(Pin::P10, inverted).ok());
    TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.shadowValidPairs());
  }
}

// The way back that the table of writing calls in the header describes.
void test_saved_settings_undo_a_change() {
  using Call = Status (*)(PCA9555::PCA9555&);
  static constexpr Call CHANGES[] = {
      [](PCA9555::PCA9555& d) { return d.configureOutputs(0x0101U, 0x0100U); },
      [](PCA9555::PCA9555& d) { return d.configureOutputs(0x0101U, 0x0001U); },
      [](PCA9555::PCA9555& d) { return d.configureInputBits(0x0101U); },
      [](PCA9555::PCA9555& d) { return d.toggleOutputBits(0x0101U); },
      [](PCA9555::PCA9555& d) { return d.setInvertBits(0x0303U); },
      [](PCA9555::PCA9555& d) { return d.writeRegister(0x02U, 0x55U); }};
  for (const Call change : CHANGES) {
    for (unsigned start = 0U; start < 4U; ++start) {
      const uint16_t latches = (start & 1U) != 0U ? 0xA5A5U : 0xA4A4U;
      const uint16_t directions = (start & 2U) != 0U ? 0xF0F1U : 0xF0F0U;
      FakeBus bus;
      PCA9555::PCA9555 device;
      bindAndApply(device, bus, image(latches, 0x0102U, directions));
      ObservedState saved;
      TEST_ASSERT_TRUE(device.readObservedState(saved).ok());
      TEST_ASSERT_TRUE(change(device).ok());

      Status released = device.configureInputBits(saved.registers.directions);
      if (released.is(Err::SHADOW_INVALID)) {  // After the raw write of one port.
        released = device.setConfiguration(PortData::fromCombined(0xFFFFU));
      }
      TEST_ASSERT_TRUE(released.ok());
      TEST_ASSERT_EQUAL_HEX8(directions & 0xFFU, bus.regs[6] & directions & 0xFFU);
      (void)applyImage(device, bus, saved.registers, 28U, 200U);
      TEST_ASSERT_EQUAL_HEX8(latches & 0xFFU, bus.regs[2]);
      TEST_ASSERT_EQUAL_HEX8(latches >> 8U, bus.regs[3]);
      TEST_ASSERT_EQUAL_HEX8(0x02U, bus.regs[4]);
      TEST_ASSERT_EQUAL_HEX8(0x01U, bus.regs[5]);
      TEST_ASSERT_EQUAL_HEX8(directions & 0xFFU, bus.regs[6]);
      TEST_ASSERT_EQUAL_HEX8(directions >> 8U, bus.regs[7]);
    }
  }
}

void test_writes_drop_values_read_before_them() {
  struct Write {
    Status (*run)(PCA9555::PCA9555&);
    uint8_t reg;
    uint8_t lost;
  };
  static constexpr Write WRITES[] = {
      {[](PCA9555::PCA9555& d) { return d.writeOutputs(PortData{}); },
       0x02U, PAIR_INPUTS | PAIR_OUTPUTS},
      {[](PCA9555::PCA9555& d) { return d.writeOutput(Port::PORT_1, 0U); },
       0x03U, PAIR_INPUTS | PAIR_OUTPUTS},
      {[](PCA9555::PCA9555& d) { return d.setPolarity(PortData{}); },
       0x04U, PAIR_INPUTS | PAIR_POLARITY},
      {[](PCA9555::PCA9555& d) { return d.writeRegister(0x05U, 0xFFU); },
       0x05U, PAIR_INPUTS | PAIR_POLARITY},
      {[](PCA9555::PCA9555& d) {
         const uint8_t bytes[2] = {0x12U, 0x34U};
         return d.writeRegisters(0x03U, bytes, 2U);
       },
       0x03U, PAIR_INPUTS | PAIR_OUTPUTS},
      {[](PCA9555::PCA9555& d) { return d.setConfiguration(PortData{0xFFU, 0xFFU}); },
       0x06U, PAIR_INPUTS | PAIR_DIRECTIONS}};
  for (const Write& write : WRITES) {
    FakeBus bus;
    PCA9555::PCA9555 device;
    bindAndApply(device, bus, image());
    TEST_ASSERT_EQUAL_HEX8(PAIR_ALL, device.lastObservedState().validPairs);

    armWriteFault(bus, write.reg, TransportCode::NACK_ADDRESS,
                  WriteEffect::NOT_ATTEMPTED, 0U);
    TEST_ASSERT_TRUE(write.run(device).is(Err::I2C_NACK_ADDR));
    TEST_ASSERT_EQUAL_HEX8(PAIR_ALL, device.lastObservedState().validPairs);
    TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.uncertainPairs());

    TEST_ASSERT_TRUE(write.run(device).ok());
    TEST_ASSERT_EQUAL_HEX8(PAIR_ALL & ~write.lost, device.lastObservedState().validPairs);

    (void)applyImage(device, bus, image(), 27U, 200U);
    armWriteFault(bus, write.reg, TransportCode::TIMEOUT,
                  WriteEffect::MAY_HAVE_COMMITTED, 0U);
    TEST_ASSERT_TRUE(write.run(device).is(Err::I2C_TIMEOUT));
    TEST_ASSERT_EQUAL_HEX8(PAIR_ALL & ~write.lost, device.lastObservedState().validPairs);
  }
}

void test_pointer_park_is_the_literal_byte_02h() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(makeConfig(bus)).ok());
  PortData inputs;
  uint16_t combined = 0U;
  uint8_t value = 0U;
  uint8_t values[2] = {};
  Level level = Level::LOW_LEVEL;
  bool high = false;
  TEST_ASSERT_TRUE(device.readInputs(inputs).ok());
  TEST_ASSERT_TRUE(device.readInputsAndClearInterrupt(combined).ok());
  TEST_ASSERT_TRUE(device.clearInterrupts().ok());
  TEST_ASSERT_TRUE(device.readInput(Port::PORT_1, value).ok());
  TEST_ASSERT_TRUE(device.readPin(Pin::P00, level).ok());
  TEST_ASSERT_TRUE(device.readPin(Pin::P17, high).ok());
  TEST_ASSERT_TRUE(device.readRegister(0x00U, value).ok());
  TEST_ASSERT_TRUE(device.readRegisters(0x01U, values, 2U).ok());
  (void)applyImage(device, bus, image(), 28U);
  TEST_ASSERT_TRUE(device.startReadInputs(29U, 0U, 10U).inProgress());
  uint8_t used = 0U;
  TEST_ASSERT_TRUE(device.pollOperation(29U, 0U, 2U, used).ok());
  (void)takeResult(device, 29U);

  size_t parks = 0U;
  for (size_t i = 0U; i < bus.transactionCount; ++i) {
    const FakeTransaction& read = bus.transactions[i];
    if (read.type != 'R' || read.reg > 0x01U) continue;
    TEST_ASSERT_TRUE(i + 1U < bus.transactionCount);
    const FakeTransaction& park = bus.transactions[i + 1U];
    TEST_ASSERT_EQUAL_CHAR('W', park.type);
    TEST_ASSERT_EQUAL_UINT(1U, park.txLen);
    TEST_ASSERT_EQUAL_HEX8(0x02U, park.tx[0]);
    ++parks;
  }
  TEST_ASSERT_EQUAL_UINT(10U, parks);
  TEST_ASSERT_TRUE(device.applyInterruptErrataWorkaround().ok());
  TEST_ASSERT_EQUAL_HEX8(0x02U, bus.transactions[bus.transactionCount - 1U].tx[0]);
  TEST_ASSERT_EQUAL_HEX8(0x02U, bus.pointer);
}

void test_failed_read_and_park_return_the_read_error_and_keep_the_park_error() {
  FakeBus bus;
  Config config = makeConfig(bus);
  config.i2cWrite = [](uint8_t, const uint8_t*, size_t, uint32_t, void*) {
    return TransportResult::Error(TransportCode::BUS_ERROR, -71);
  };
  PCA9555::PCA9555 device;
  TEST_ASSERT_TRUE(device.bind(config).ok());
  armReadFault(bus, 0x00U, TransportCode::TIMEOUT, 0U, -70);
  PortData inputs{0x12U, 0x34U};
  const Status status = device.readInputs(inputs);
  TEST_ASSERT_TRUE(status.is(Err::I2C_TIMEOUT));
  TEST_ASSERT_EQUAL_INT32(-70, status.detail);
  TEST_ASSERT_EQUAL_HEX16(0x3412U, inputs.combined());
  TEST_ASSERT_TRUE(device.lastError().is(Err::I2C_BUS));
  TEST_ASSERT_EQUAL_INT32(-71, device.lastError().detail);
  TEST_ASSERT_EQUAL_UINT32(2U, device.totalFailures());
}

struct BusPair {
  FakeBus chip[2];  // 0x20 and 0x21 on one bus.
};

void test_two_devices_on_one_bus_do_not_change_each_other() {
  BusPair both;
  both.chip[1].address = 0x21U;
  both.chip[1].regs[0] = 0x0FU;
  Config config = makeConfig(both.chip[0]);
  config.i2cUser = &both;
  config.i2cWrite = [](uint8_t address, const uint8_t* data, size_t len,
                       uint32_t timeoutMs, void* user) {
    return fakeWrite(address, data, len, timeoutMs,
                     &static_cast<BusPair*>(user)->chip[address & 1U]);
  };
  config.i2cWriteRead = [](uint8_t address, const uint8_t* tx, size_t txLen,
                           uint8_t* rx, size_t rxLen, uint32_t timeoutMs, void* user) {
    return fakeWriteRead(address, tx, txLen, rx, rxLen, timeoutMs,
                         &static_cast<BusPair*>(user)->chip[address & 1U]);
  };
  PCA9555::PCA9555 first;
  PCA9555::PCA9555 second;
  TEST_ASSERT_TRUE(first.bind(config).ok());
  config.i2cAddress = 0x21U;
  TEST_ASSERT_TRUE(second.bind(config).ok());

  // Both operations run in turns, the first chip fails in the middle.
  const RegisterImage imageA{0x1234U, 0x0000U, 0xFF00U};
  const RegisterImage imageB{0xC0DEU, 0x00FFU, 0x0FF0U};
  TEST_ASSERT_TRUE(first.startApplyImage(31U, imageA, 0U, 100U).inProgress());
  TEST_ASSERT_TRUE(second.startApplyImage(32U, imageB, 0U, 200U).inProgress());
  uint8_t used = 0U;
  TEST_ASSERT_TRUE(first.pollOperation(31U, 0U, 1U, used).inProgress());
  TEST_ASSERT_TRUE(second.pollOperation(32U, 0U, 1U, used).inProgress());
  armWriteFault(both.chip[0], 0x04U, TransportCode::TIMEOUT,
                WriteEffect::MAY_HAVE_COMMITTED, 1U);
  TEST_ASSERT_TRUE(first.pollOperation(31U, 1U, 1U, used).is(Err::I2C_TIMEOUT));
  TEST_ASSERT_TRUE(second.pollOperation(32U, 1U, 255U, used).ok());
  TEST_ASSERT_EQUAL_UINT8(7U, used);

  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::INDETERMINATE),
                          static_cast<uint8_t>(takeResult(first, 31U).outcome));
  TEST_ASSERT_EQUAL_HEX8(PAIR_OUTPUTS, first.shadowValidPairs());
  TEST_ASSERT_EQUAL_HEX8(PAIR_POLARITY, first.uncertainPairs());
  TEST_ASSERT_EQUAL_UINT32(1U, first.totalFailures());

  const OperationResult good = takeResult(second, 32U);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OperationOutcome::SUCCEEDED),
                          static_cast<uint8_t>(good.outcome));
  TEST_ASSERT_EQUAL_HEX16(0xFFF0U, good.observed.inputs);  // 0x0F inverted.
  TEST_ASSERT_EQUAL_HEX8(PAIR_ALL_WRITABLE, second.shadowValidPairs());
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, second.uncertainPairs());
  TEST_ASSERT_EQUAL_UINT32(0U, second.totalFailures());
  TEST_ASSERT_TRUE(second.state() == DriverState::READY);

  TEST_ASSERT_TRUE(first.invalidateDeviceState().ok());
  TEST_ASSERT_TRUE(first.writePin(Pin::P00, true).is(Err::SHADOW_INVALID));
  TEST_ASSERT_TRUE(second.writePin(Pin::P00, true).ok());
  TEST_ASSERT_EQUAL_HEX8(0xDFU, both.chip[1].regs[2]);
  TEST_ASSERT_EQUAL_HEX8(0x34U, both.chip[0].regs[2]);
  for (const FakeBus& chip : both.chip) {
    for (size_t i = 0U; i < chip.transactionCount; ++i) {
      TEST_ASSERT_EQUAL_HEX8(chip.address, chip.transactions[i].address);
    }
  }
}

void test_input_update_preloads_latches_for_an_output_on_port_1_alone() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, RegisterImage{0x5AFCU, 0x0000U, 0xFEFEU});
  fakePowerCycle(bus);
  clearTransactions(bus);
  TEST_ASSERT_TRUE(device.configureInputBits(0x0001U).ok());
  assertInputUpdate(device, bus, 0xFFU, 0xFEU);
}

void test_bool_overloads_and_port_setters_keep_their_sense() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, RegisterImage{0x0000U, 0x0000U, 0xFFFFU});
  bool flag = true;
  TEST_ASSERT_TRUE(device.setPinDirection(Pin::P11, false).ok());
  TEST_ASSERT_EQUAL_HEX8(0xFDU, bus.regs[7]);
  TEST_ASSERT_TRUE(device.getPinDirection(Pin::P11, flag).ok());
  TEST_ASSERT_FALSE(flag);
  TEST_ASSERT_TRUE(device.setPinDirection(Pin::P11, true).ok());
  TEST_ASSERT_EQUAL_HEX8(0xFFU, bus.regs[7]);
  TEST_ASSERT_TRUE(device.getPinDirection(Pin::P11, flag).ok());
  TEST_ASSERT_TRUE(flag);

  TEST_ASSERT_TRUE(device.writePin(Pin::P02, true).ok());
  TEST_ASSERT_EQUAL_HEX8(0x04U, bus.regs[2]);
  TEST_ASSERT_TRUE(device.readOutputPin(Pin::P02, flag).ok());
  TEST_ASSERT_TRUE(flag);
  TEST_ASSERT_TRUE(device.preloadOutput(Pin::P02, false).ok());
  TEST_ASSERT_EQUAL_HEX8(0x00U, bus.regs[2]);
  TEST_ASSERT_TRUE(device.readOutputPin(Pin::P02, flag).ok());
  TEST_ASSERT_FALSE(flag);

  TEST_ASSERT_TRUE(device.setPinPolarity(Pin::P17, true).ok());
  TEST_ASSERT_EQUAL_HEX8(0x80U, bus.regs[5]);
  TEST_ASSERT_TRUE(device.getPinPolarity(Pin::P17, flag).ok());
  TEST_ASSERT_TRUE(flag);
  // The input register already contains the inversion, the driver adds none.
  Level level = Level::HIGH_LEVEL;
  TEST_ASSERT_TRUE(device.readPin(Pin::P17, level).ok());
  TEST_ASSERT_TRUE(level == Level::LOW_LEVEL);
  TEST_ASSERT_TRUE(device.readPin(Pin::P16, flag).ok());
  TEST_ASSERT_TRUE(flag);
  TEST_ASSERT_TRUE(device.setPinPolarity(Pin::P17, false).ok());
  TEST_ASSERT_EQUAL_HEX8(0x00U, bus.regs[5]);

  // A port write is part of the next cached update, a port read fills its half.
  TEST_ASSERT_TRUE(device.setPortPolarity(Port::PORT_0, 0x12U).ok());
  TEST_ASSERT_TRUE(device.setInvertBits(0x8000U).ok());
  TEST_ASSERT_EQUAL_HEX8(0x12U, bus.regs[4]);
  TEST_ASSERT_EQUAL_HEX8(0x80U, bus.regs[5]);
  uint8_t value = 0U;
  TEST_ASSERT_TRUE(device.readInput(Port::PORT_1, value).ok());
  TEST_ASSERT_EQUAL_HEX8(0x7FU, value);
  TEST_ASSERT_TRUE(device.readInput(Port::PORT_0, value).ok());
  TEST_ASSERT_EQUAL_HEX8(0xEDU, value);
  TEST_ASSERT_EQUAL_HEX16(0x7FEDU, device.lastObservedState().inputs);
}

void test_configuration_preloads_all_latches_and_stops_after_a_failed_preload() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus, RegisterImage{0x5AFCU, 0x0000U, 0xFFFFU});
  fakePowerCycle(bus);
  clearTransactions(bus);
  armWriteFault(bus, 0x02U, TransportCode::NACK_ADDRESS,
                WriteEffect::NOT_ATTEMPTED, 0U);
  TEST_ASSERT_TRUE(device.setConfiguration(PortData{0xFEU, 0xFFU}).is(Err::I2C_NACK_ADDR));
  TEST_ASSERT_EQUAL_UINT(1U, bus.transactionCount);
  TEST_ASSERT_TRUE(device.setConfiguration(PortData{0xFEU, 0xFFU}).ok());
  TEST_ASSERT_EQUAL_UINT(3U, bus.transactionCount);
  assertPairWrite(bus, 1U, 0x02U, 0xFCU, 0x5AU);
  assertPairWrite(bus, 2U, 0x06U, 0xFEU, 0xFFU);
  bus.nowMs = 4321U;
  TEST_ASSERT_TRUE(device.setPolarity(PortData{}).ok());
  TEST_ASSERT_EQUAL_UINT32(4321U, device.lastOkMs());
}

void test_not_attempted_with_accepted_data_bytes_is_uncertain() {
  FakeBus bus;
  PCA9555::PCA9555 device;
  bindAndApply(device, bus);
  armWriteFault(bus, 0x02U, TransportCode::NACK_DATA,
                WriteEffect::NOT_ATTEMPTED, 1U);
  bus.fault.result.completedTxBytes = 2U;
  TEST_ASSERT_TRUE(device.writeOutputs(PortData{}).is(Err::I2C_NACK_DATA));
  TEST_ASSERT_EQUAL_HEX8(PAIR_OUTPUTS, device.uncertainPairs());
}

// Bytes of a long transfer, kept in full.
struct LongBus {
  uint8_t tx[80] = {};
  size_t txLen = 0;
  size_t rxLen = 0;
  uint32_t transfers = 0;
  TransportCode code = TransportCode::OK;      // Of the long transfer.
  WriteEffect effect = WriteEffect::MAY_HAVE_COMMITTED;
  TransportCode parkCode = TransportCode::OK;  // Of a command byte alone.
  uint8_t readReg = 0xFF;                      // Command byte of the long read.
  uint8_t pointer = 0;
  uint8_t selected[8] = {0x10, 0x21, 0x32, 0x43, 0x54, 0x65, 0x76, 0x87};
};

TransportResult longWrite(uint8_t, const uint8_t* data, size_t len, uint32_t, void* user) {
  LongBus& bus = *static_cast<LongBus*>(user);
  ++bus.transfers;
  if (len == 1U) {  // Command byte only. Keep the long transfer before it.
    bus.pointer = data[0];
    return bus.parkCode == TransportCode::OK
               ? TransportResult::Ok(1U, 0U)
               : TransportResult::Error(bus.parkCode, -84, WriteEffect::NOT_ATTEMPTED);
  }
  copyBytes(bus.tx, sizeof(bus.tx), data, len);
  bus.txLen = len;
  return bus.code == TransportCode::OK
             ? TransportResult::Ok(len, 0U)
             : TransportResult::Error(bus.code, -81, bus.effect,
                                      bus.effect == WriteEffect::NOT_ATTEMPTED ? 0U : 5U);
}

// Port 0 counts up from 0x00 and port 1 from 0x80, so every byte is different.
TransportResult longWriteRead(uint8_t, const uint8_t* tx, size_t txLen, uint8_t* rx,
                              size_t rxLen, uint32_t, void* user) {
  LongBus& bus = *static_cast<LongBus*>(user);
  ++bus.transfers;
  bus.pointer = bus.readReg = tx[0];
  bus.rxLen = rxLen;
  for (size_t i = 0U; i < rxLen; ++i) {
    rx[i] = static_cast<uint8_t>((((tx[0] + i) & 1U) != 0U ? 0x80U : 0U) + i / 2U);
  }
  if (bus.code == TransportCode::OK) return TransportResult::Ok(txLen, rxLen);
  return bus.effect == WriteEffect::NOT_ATTEMPTED
             ? TransportResult::Error(bus.code, -82, WriteEffect::NOT_ATTEMPTED)
             : TransportResult::Error(bus.code, -82, WriteEffect::COMMITTED, 1U, 3U);
}

// Starts at the selected register and alternates between the two of the pair.
TransportResult selectedRead(uint8_t address, uint8_t* rx, size_t rxLen, uint32_t,
                             void* user) {
  LongBus& bus = *static_cast<LongBus*>(user);
  ++bus.transfers;
  bus.rxLen = rxLen;
  TEST_ASSERT_EQUAL_HEX8(0x27U, address);
  for (size_t i = 0U; i < rxLen; ++i) rx[i] = bus.selected[bus.pointer ^ (i & 1U)];
  return bus.code == TransportCode::OK
             ? TransportResult::Ok(0U, rxLen)
             : TransportResult::Error(bus.code, -83, WriteEffect::NOT_APPLICABLE, 0U, 1U);
}

Config longConfig(LongBus& bus) {
  Config config;
  config.i2cWrite = longWrite;
  config.i2cWriteRead = longWriteRead;
  config.i2cRead = selectedRead;
  config.i2cUser = &bus;
  config.i2cAddress = 0x27U;
  return config;
}

void test_output_sequence_is_one_transfer_and_keeps_the_last_pair() {
  LongBus bus;
  PCA9555::PCA9555 device;
  PortData values[MAX_SEQUENCE_PAIRS + 1U];
  for (size_t i = 0U; i <= MAX_SEQUENCE_PAIRS; ++i) {
    values[i] = PortData{static_cast<uint8_t>(i), static_cast<uint8_t>(0xF0U ^ i)};
  }
  TEST_ASSERT_TRUE(device.writeOutputSequence(values, 1U).is(Err::NOT_INITIALIZED));
  TEST_ASSERT_TRUE(device.bind(longConfig(bus)).ok());
  TEST_ASSERT_TRUE(device.writeOutputSequence(nullptr, 1U).is(Err::INVALID_PARAM));
  TEST_ASSERT_TRUE(device.writeOutputSequence(values, 0U).is(Err::INVALID_PARAM));
  TEST_ASSERT_TRUE(device.writeOutputSequence(values, 33U).is(Err::INVALID_PARAM));
  TEST_ASSERT_TRUE(device.startVerifyImage(1U, image(), 0U, 10U).inProgress());
  TEST_ASSERT_TRUE(device.writeOutputSequence(values, 1U).is(Err::BUSY));
  TEST_ASSERT_TRUE(device.cancelOperation(1U).ok());
  TEST_ASSERT_EQUAL_UINT32(0U, bus.transfers);

  static constexpr size_t COUNTS[] = {1U, 3U, 32U};
  for (size_t count : COUNTS) {
    bus.transfers = 0U;
    TEST_ASSERT_TRUE(device.writeOutputSequence(values, count).ok());
    TEST_ASSERT_EQUAL_UINT32(1U, bus.transfers);
    TEST_ASSERT_EQUAL_UINT(1U + 2U * count, bus.txLen);
    TEST_ASSERT_EQUAL_HEX8(0x02U, bus.tx[0]);
    for (size_t i = 0U; i < count; ++i) {
      TEST_ASSERT_EQUAL_HEX8(values[i].port0, bus.tx[1U + 2U * i]);
      TEST_ASSERT_EQUAL_HEX8(values[i].port1, bus.tx[2U + 2U * i]);
    }
    TEST_ASSERT_EQUAL_HEX8(PAIR_OUTPUTS, device.shadowValidPairs());
    // The next cached update starts from the last pair.
    TEST_ASSERT_TRUE(device.setOutputBits(0x8000U).ok());
    TEST_ASSERT_EQUAL_HEX8(values[count - 1U].port0, bus.tx[1]);
    TEST_ASSERT_EQUAL_HEX8(values[count - 1U].port1 | 0x80U, bus.tx[2]);
  }

  // A proven rejection changes nothing, an unclear failure ends the trust.
  bus.code = TransportCode::NACK_ADDRESS;
  bus.effect = WriteEffect::NOT_ATTEMPTED;
  TEST_ASSERT_TRUE(device.writeOutputSequence(values, 3U).is(Err::I2C_NACK_ADDR));
  TEST_ASSERT_EQUAL_HEX8(PAIR_OUTPUTS, device.shadowValidPairs());
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.uncertainPairs());
  bus.code = TransportCode::TIMEOUT;
  bus.effect = WriteEffect::MAY_HAVE_COMMITTED;
  TEST_ASSERT_TRUE(device.writeOutputSequence(values, 3U).is(Err::I2C_TIMEOUT));
  TEST_ASSERT_EQUAL_HEX8(PAIR_OUTPUTS, device.uncertainPairs());
  TEST_ASSERT_TRUE(device.writePin(Pin::P00, true).is(Err::STATE_UNCERTAIN));
}

void test_input_sequence_is_one_read_and_one_pointer_park() {
  LongBus bus;
  PCA9555::PCA9555 device;
  PortData samples[MAX_SEQUENCE_PAIRS + 1U] = {};
  samples[MAX_SEQUENCE_PAIRS] = PortData{0xA5U, 0x5AU};
  TEST_ASSERT_TRUE(device.readInputSequenceBlocking(samples, 1U).is(Err::NOT_INITIALIZED));
  TEST_ASSERT_TRUE(device.bind(longConfig(bus)).ok());
  TEST_ASSERT_TRUE(device.readInputSequenceBlocking(nullptr, 1U).is(Err::INVALID_PARAM));
  TEST_ASSERT_TRUE(device.readInputSequenceBlocking(samples, 0U).is(Err::INVALID_PARAM));
  TEST_ASSERT_TRUE(device.readInputSequenceBlocking(samples, 33U).is(Err::INVALID_PARAM));
  TEST_ASSERT_TRUE(device.startVerifyImage(1U, image(), 0U, 10U).inProgress());
  TEST_ASSERT_TRUE(device.readInputSequenceBlocking(samples, 1U).is(Err::BUSY));
  TEST_ASSERT_TRUE(device.cancelOperation(1U).ok());
  TEST_ASSERT_EQUAL_UINT32(0U, bus.transfers);

  TEST_ASSERT_TRUE(device.readInputSequenceBlocking(samples, 32U).ok());
  TEST_ASSERT_EQUAL_UINT32(2U, bus.transfers);
  TEST_ASSERT_EQUAL_HEX8(0x00U, bus.readReg);
  TEST_ASSERT_EQUAL_UINT(64U, bus.rxLen);
  TEST_ASSERT_EQUAL_HEX8(0x02U, bus.pointer);
  for (size_t i = 0U; i < 32U; ++i) {
    TEST_ASSERT_EQUAL_HEX8(i, samples[i].port0);
    TEST_ASSERT_EQUAL_HEX8(0x80U + i, samples[i].port1);
  }
  TEST_ASSERT_EQUAL_HEX16(0x5AA5U, samples[32].combined());
  TEST_ASSERT_TRUE(device.lastObservedState().valid(PAIR_INPUTS));
  TEST_ASSERT_EQUAL_HEX16(0x9F1FU, device.lastObservedState().inputs);

  // The read is good and only the park fails: the values stay.
  bus.parkCode = TransportCode::TIMEOUT;
  const Status notParked = device.readInputSequenceBlocking(samples, 2U);
  TEST_ASSERT_TRUE(notParked.is(Err::I2C_TIMEOUT));
  TEST_ASSERT_EQUAL_INT32(-84, notParked.detail);
  TEST_ASSERT_EQUAL_HEX16(0x8101U, samples[1].combined());
  TEST_ASSERT_EQUAL_HEX16(0x8101U, device.lastObservedState().inputs);
  bus.parkCode = TransportCode::OK;

  // No command byte reached the chip, so there is nothing to park.
  samples[0] = PortData{0xA5U, 0x5AU};
  bus.transfers = 0U;
  bus.code = TransportCode::NACK_ADDRESS;
  bus.effect = WriteEffect::NOT_ATTEMPTED;
  TEST_ASSERT_TRUE(device.readInputSequenceBlocking(samples, 4U).is(Err::I2C_NACK_ADDR));
  TEST_ASSERT_EQUAL_HEX16(0x5AA5U, samples[0].combined());
  TEST_ASSERT_EQUAL_UINT32(1U, bus.transfers);

  bus.code = TransportCode::BUS_ERROR;
  bus.effect = WriteEffect::COMMITTED;
  bus.transfers = 0U;
  const Status failed = device.readInputSequenceBlocking(samples, 4U);
  TEST_ASSERT_TRUE(failed.is(Err::I2C_BUS));
  TEST_ASSERT_EQUAL_INT32(-82, failed.detail);
  TEST_ASSERT_EQUAL_HEX16(0x5AA5U, samples[0].combined());
  TEST_ASSERT_EQUAL_UINT32(2U, bus.transfers);
  TEST_ASSERT_EQUAL_HEX8(0x02U, bus.pointer);
  TEST_ASSERT_FALSE(device.lastObservedState().valid(PAIR_INPUTS));
}

void test_selected_register_is_read_without_a_command_byte() {
  LongBus bus;
  PCA9555::PCA9555 device;
  uint8_t data[66] = {0xEEU, 0xEEU};
  TEST_ASSERT_TRUE(device.selectRegister(0x00U).is(Err::NOT_INITIALIZED));
  TEST_ASSERT_TRUE(device.readSelectedRegister(data, 1U).is(Err::NOT_INITIALIZED));
  Config config = longConfig(bus);
  config.i2cRead = nullptr;
  TEST_ASSERT_TRUE(device.bind(config).ok());
  TEST_ASSERT_TRUE(device.readSelectedRegister(data, 1U).is(Err::UNSUPPORTED));
  TEST_ASSERT_EQUAL_UINT32(0U, device.totalSuccess() + device.totalFailures());
  TEST_ASSERT_TRUE(device.bind(longConfig(bus)).ok());
  TEST_ASSERT_TRUE(device.selectRegister(0x08U).is(Err::INVALID_PARAM));
  TEST_ASSERT_TRUE(device.readSelectedRegister(nullptr, 1U).is(Err::INVALID_PARAM));
  TEST_ASSERT_TRUE(device.readSelectedRegister(data, 0U).is(Err::INVALID_PARAM));
  TEST_ASSERT_TRUE(device.readSelectedRegister(data, 65U).is(Err::INVALID_PARAM));
  TEST_ASSERT_TRUE(device.startVerifyImage(1U, image(), 0U, 10U).inProgress());
  TEST_ASSERT_TRUE(device.selectRegister(0x00U).is(Err::BUSY));
  TEST_ASSERT_TRUE(device.readSelectedRegister(data, 1U).is(Err::BUSY));
  TEST_ASSERT_TRUE(device.cancelOperation(1U).ok());
  TEST_ASSERT_EQUAL_UINT32(0U, bus.transfers);

  for (uint8_t reg = 0U; reg < 8U; ++reg) {
    TEST_ASSERT_TRUE(device.selectRegister(reg).ok());
    TEST_ASSERT_TRUE(device.readSelectedRegister(data, 1U).ok());
    TEST_ASSERT_EQUAL_HEX8(bus.selected[reg], data[0]);
  }
  TEST_ASSERT_EQUAL_HEX8(0xEEU, data[1]);
  TEST_ASSERT_EQUAL_UINT32(16U, bus.transfers);
  TEST_ASSERT_EQUAL_UINT32(16U, device.totalSuccess());
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.lastObservedState().validPairs);
  TEST_ASSERT_EQUAL_HEX8(PAIR_NONE, device.shadowValidPairs());

  static constexpr size_t LENGTHS[] = {2U, 64U};
  for (const size_t len : LENGTHS) {
    data[len] = 0xEEU;
    TEST_ASSERT_TRUE(device.selectRegister(0x01U).ok());
    TEST_ASSERT_TRUE(device.readSelectedRegister(data, len).ok());
    TEST_ASSERT_EQUAL_UINT(len, bus.rxLen);
    for (size_t i = 0U; i < len; ++i) {
      TEST_ASSERT_EQUAL_HEX8((i & 1U) != 0U ? 0x10U : 0x21U, data[i]);
    }
    TEST_ASSERT_EQUAL_HEX8(0xEEU, data[len]);
  }

  bus.code = TransportCode::NACK_ADDRESS;
  data[0] = 0x3CU;
  TEST_ASSERT_TRUE(device.readSelectedRegister(data, 2U).is(Err::I2C_NACK_ADDR));
  TEST_ASSERT_EQUAL_HEX8(0x3CU, data[0]);
  TEST_ASSERT_EQUAL_UINT32(1U, device.totalFailures());
}

// Literal values read from TI SCPS131J. tools/check_driver_tables.py finds each
// constant that has no row here.
void test_command_table_matches_the_data_sheet() {
  struct Row { const char* name; uint8_t value; uint8_t literal; const char* place; };
#define CONSTANT(name, literal, place) {#name, cmd::name, literal, "SCPS131J " place}
  const Row rows[] = {
      CONSTANT(REG_INPUT_PORT_0, 0x00U, "Table 8-3"),
      CONSTANT(REG_INPUT_PORT_1, 0x01U, "Table 8-3"),
      CONSTANT(REG_OUTPUT_PORT_0, 0x02U, "Table 8-3"),
      CONSTANT(REG_OUTPUT_PORT_1, 0x03U, "Table 8-3"),
      CONSTANT(REG_POLARITY_INV_0, 0x04U, "Table 8-3"),
      CONSTANT(REG_POLARITY_INV_1, 0x05U, "Table 8-3"),
      CONSTANT(REG_CONFIG_PORT_0, 0x06U, "Table 8-3"),
      CONSTANT(REG_CONFIG_PORT_1, 0x07U, "Table 8-3"),
      CONSTANT(DEFAULT_OUTPUT, 0xFFU, "Table 8-5"),
      CONSTANT(DEFAULT_POLARITY, 0x00U, "Table 8-6"),
      CONSTANT(DEFAULT_CONFIG, 0xFFU, "Table 8-7"),
      CONSTANT(BASE_ADDRESS, 0x20U, "Table 8-2"),
      CONSTANT(MAX_ADDRESS, 0x27U, "Table 8-2"),
      CONSTANT(NUM_REGISTER_PAIRS, 4U, "8.5.2.4.1"),
      CONSTANT(NUM_REGISTERS, 8U, "8.5.2.4.1"),
      CONSTANT(PINS_PER_PORT, 8U, "8.1"),
      CONSTANT(TOTAL_PINS, 16U, "8.1"),
      CONSTANT(ERRATA_SAFE_CMD, 0x02U, "8.4.1.1.3, any command except 00h"),
  };
#undef CONSTANT
  for (const Row& row : rows) {
    TEST_ASSERT_EQUAL_HEX8_MESSAGE(row.literal, row.value, row.name);
  }
}

void test_cli_port_direction_aliases_require_confirmation();
void test_cli_stress_admission();

int main() {
  UNITY_BEGIN();

  RUN_TEST(test_single_pair_helpers_reject_masks_without_changing_evidence);
  RUN_TEST(test_status_and_typed_value_helpers);
  RUN_TEST(test_bind_and_begin_are_passive_for_all_valid_addresses);
  RUN_TEST(test_invalid_rebind_preserves_live_binding_without_io);
  RUN_TEST(test_successful_live_rebind_is_passive_and_resets_driver_evidence);
  RUN_TEST(test_probe_is_explicit_one_transfer_and_health_neutral);
  RUN_TEST(test_por_default_check_is_explicit_and_non_identity);
  RUN_TEST(test_apply_operation_budget_and_exactly_once_result);
  RUN_TEST(test_request_identity_rejects_zero_wrong_and_overlapping_ids_bus_silently);
  RUN_TEST(test_deadline_is_exact_wrap_safe_and_bus_silent);
  RUN_TEST(test_input_cancel_runs_required_pointer_park_before_terminal_result);
  RUN_TEST(test_input_timeout_runs_pointer_park_and_preserves_timeout_cause);
  RUN_TEST(test_explicit_input_timeout_before_deadline_runs_cleanup_without_late_flag);
  RUN_TEST(test_cancel_cause_survives_deadline_during_required_pointer_cleanup);
  RUN_TEST(test_input_pointer_park_failure_keeps_valid_input_evidence);
  RUN_TEST(test_active_operation_blocks_synchronous_i2c_and_pointer_park_interleaving);
  RUN_TEST(test_cancel_before_first_transfer_is_immediate_and_bus_silent);
  RUN_TEST(test_cancel_and_explicit_timeout_after_apply_phase_preserve_partial_evidence);
  RUN_TEST(test_apply_reports_failure_at_every_phase_without_hidden_retry);
  RUN_TEST(test_verify_reports_failure_at_every_phase_and_retains_completed_pairs);
  RUN_TEST(test_read_observed_state_rejection_leaves_caller_sample_untouched);
  RUN_TEST(test_read_observed_state_failure_returns_only_current_partial_evidence);
  RUN_TEST(test_verify_reports_exact_pair_mismatches_without_changing_expected_state);
  RUN_TEST(test_ambiguous_output_write_is_terminal_and_never_replayed);
  RUN_TEST(test_ambiguous_apply_never_advances_to_unsafe_later_phase);
  RUN_TEST(test_ambiguous_apply_write_is_terminal_at_each_write_phase);
  RUN_TEST(test_short_successful_apply_write_never_advances_or_fakes_success);
  RUN_TEST(test_not_attempted_write_failure_is_definite_not_indeterminate);
  RUN_TEST(test_non_ok_transport_cannot_claim_definite_committed_write);
  RUN_TEST(test_matching_verify_reconciles_an_ambiguous_full_commit_without_reapply);
  RUN_TEST(test_mixed_verify_reconciles_matches_and_keeps_mismatch_fenced);
  RUN_TEST(test_invalid_output_shadow_fences_all_output_rmw_paths_without_io);
  RUN_TEST(test_invalid_direction_and_polarity_shadows_fence_relevant_rmw_paths);
  RUN_TEST(test_successful_read_after_por_updates_observed_not_write_shadow);
  RUN_TEST(test_input_updates_preload_both_latches_after_expander_por);
  RUN_TEST(test_input_updates_require_latch_rewrite_after_output_mismatch);
  RUN_TEST(test_input_updates_reject_uncertain_latches_without_io);
  RUN_TEST(test_failed_input_preload_leaves_directions_untouched_after_por);
  RUN_TEST(test_failed_input_direction_write_preserves_preloaded_latches);
  RUN_TEST(test_release_last_output_needs_no_latch_shadow);
  RUN_TEST(test_a_changed_pair_ends_the_trust_in_all_pairs);
  RUN_TEST(test_named_and_raw_reads_end_the_trust_on_any_observed_mismatch);
  RUN_TEST(test_verify_caller_mismatch_preserves_a_truthful_protocol_shadow);
  RUN_TEST(test_verify_matching_external_image_reconciles_observation_and_shadow);
  RUN_TEST(test_nonzero_idempotent_cached_updates_reassert_and_report_transport_status);
  RUN_TEST(test_full_preload_alone_establishes_the_shadow_needed_for_write_pin);
  RUN_TEST(test_configuration_needs_only_output_shadow_when_enabling_outputs);
  RUN_TEST(test_empty_masks_need_no_shadow_and_respect_normal_guards);
  RUN_TEST(test_full_pair_rewrite_clears_mismatch_and_uncertainty_evidence);
  RUN_TEST(test_rejected_pair_reads_preserve_observations_until_a_callback_fails);
  RUN_TEST(test_odd_scalar_mismatch_compares_against_high_shadow_byte);
  RUN_TEST(test_repeated_failures_never_gate_owner_requested_io_or_retry_internally);
  RUN_TEST(test_consecutive_failure_counter_saturates_without_gating_io);
  RUN_TEST(test_safe_direction_change_writes_latch_before_direction);
  RUN_TEST(test_typed_port_pin_direction_and_polarity_round_trip);
  RUN_TEST(test_port_scoped_configuration_polarity_and_settings_evidence);
  RUN_TEST(test_failed_safe_preload_never_advances_direction);
  RUN_TEST(test_failed_direction_after_preload_retains_partial_and_uncertain_evidence);
  RUN_TEST(test_raw_configuration_writes_are_rejected_without_io);
  RUN_TEST(test_partial_raw_write_invalidates_whole_pair_until_full_pair_write);
  RUN_TEST(test_synchronous_input_reads_always_park_pointer_and_return_both_ports);
  RUN_TEST(test_failed_input_command_effect_controls_synchronous_pointer_cleanup);
  RUN_TEST(test_failed_cooperative_input_read_preserves_primary_and_cleanup_evidence);
  RUN_TEST(test_input_read_failures_survive_successful_cleanup_in_health_and_validity);
  RUN_TEST(test_interrupt_helpers_are_bounded_exclusive_and_preserve_not_attempted_pointer);
  RUN_TEST(test_scalar_observations_clear_pair_validity_until_a_full_pair_read);
  RUN_TEST(test_synchronous_input_read_preserves_data_when_park_fails);
  RUN_TEST(test_register_pair_round_trip_and_odd_start_wrap_match_chip_protocol);
  RUN_TEST(test_invalid_preload_pin_is_bus_silent);
  RUN_TEST(test_read_pin_preserves_output_on_read_failure_but_uses_data_on_park_failure);
  RUN_TEST(test_read_inputs_and_clear_preserves_output_on_read_failure_and_returns_park_data);
  RUN_TEST(test_input_registers_remain_read_only_in_fake_and_public_api);
  RUN_TEST(test_invalid_register_lengths_ports_and_pins_are_bus_silent);
  RUN_TEST(test_transport_short_counts_are_rejected_and_never_fake_success);
  RUN_TEST(test_transport_timeout_and_owner_deadline_remain_distinct);
  RUN_TEST(test_operation_callback_timeouts_share_remaining_deadline_budget);
  RUN_TEST(test_near_deadline_callback_count_respects_minimum_timeout);
  RUN_TEST(test_detach_is_passive_repeatable_and_retains_active_cancellation_result);
  RUN_TEST(test_rebind_is_rejected_while_operation_or_result_is_pending);
  RUN_TEST(test_detach_refuses_to_abandon_required_pointer_cleanup);
  RUN_TEST(test_wire_read_adapter_reports_command_phase_evidence);
  RUN_TEST(test_wire_adapter_probe_reports_address_nack_and_stays_health_neutral);
  RUN_TEST(test_wire_init_reports_begin_failure);
  RUN_TEST(test_time_limit_counts_from_start_up_to_49_days);
  RUN_TEST(test_older_poll_time_gives_no_longer_transfer_timeout);
  RUN_TEST(test_late_poll_runs_only_the_owed_pointer_park);
  RUN_TEST(test_invalidate_device_state_sends_nothing_and_drops_all_trust);
  RUN_TEST(test_restart_seen_late_in_a_verify_ends_trust_in_earlier_pairs);
  RUN_TEST(test_each_changed_pair_is_reported_after_the_trust_has_ended);
  RUN_TEST(test_a_value_that_was_only_read_is_compared_with_the_next_read);
  RUN_TEST(test_saved_settings_undo_a_change);
  RUN_TEST(test_writes_drop_values_read_before_them);
  RUN_TEST(test_pointer_park_is_the_literal_byte_02h);
  RUN_TEST(test_failed_read_and_park_return_the_read_error_and_keep_the_park_error);
  RUN_TEST(test_two_devices_on_one_bus_do_not_change_each_other);
  RUN_TEST(test_input_update_preloads_latches_for_an_output_on_port_1_alone);
  RUN_TEST(test_bool_overloads_and_port_setters_keep_their_sense);
  RUN_TEST(test_configuration_preloads_all_latches_and_stops_after_a_failed_preload);
  RUN_TEST(test_not_attempted_with_accepted_data_bytes_is_uncertain);
  RUN_TEST(test_output_sequence_is_one_transfer_and_keeps_the_last_pair);
  RUN_TEST(test_input_sequence_is_one_read_and_one_pointer_park);
  RUN_TEST(test_selected_register_is_read_without_a_command_byte);
  RUN_TEST(test_command_table_matches_the_data_sheet);
  RUN_TEST(test_cli_port_direction_aliases_require_confirmation);
  RUN_TEST(test_cli_stress_admission);

  return UNITY_END();
}
