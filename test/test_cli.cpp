/// @file test_cli.cpp
/// @brief Exercise actual command dispatch with the native Arduino stubs.

#include <unity.h>

#include "01_basic_bringup_cli/main.cpp"

SerialClass Serial;

void test_cli_port_direction_aliases_require_confirmation() {
  TwoWire wire;
  PCA9555::Config config;
  config.i2cWrite = transport::wireWrite;
  config.i2cWriteRead = transport::wireWriteRead;
  config.i2cUser = &wire;
  TEST_ASSERT_TRUE(device.bind(config).ok());

  for (const char* command : {"dir port 1 0xFF", "dport 1 0xFF"}) {
    Serial.output[0] = '\0';
    processCommand(command);
    TEST_ASSERT_NOT_NULL_MESSAGE(std::strstr(Serial.output, "change an 8-bit direction port"), command);
  }
  TEST_ASSERT_EQUAL_UINT32(0U, device.totalSuccess());
  for (const char* command : {"dir port 1 0xFF confirm", "dport 1 0xFF confirm"}) {
    Serial.output[0] = '\0';
    processCommand(command);
    TEST_ASSERT_EQUAL_HEX8(PCA9555::cmd::REG_CONFIG_PORT_1, wire.lastCommand());
    TEST_ASSERT_NOT_NULL_MESSAGE(std::strstr(Serial.output, "Port 1 config set to 0xFF"), command);
  }
  TEST_ASSERT_EQUAL_UINT32(2U, device.totalSuccess());
  TEST_ASSERT_TRUE(device.end().ok());
}

void test_cli_stress_admission() {
  // Fail the first setup read so even an accidentally admitted INT_MAX
  // request records its count without running the workload.
  unsigned calls = 0;
  PCA9555::Config config;
  config.i2cUser = &calls;
  config.i2cWrite = [](uint8_t, const uint8_t*, size_t, uint32_t, void* user) {
    ++*static_cast<unsigned*>(user);
    return PCA9555::TransportResult::Error(PCA9555::TransportCode::BUS_ERROR);
  };
  config.i2cWriteRead = [](uint8_t, const uint8_t*, size_t, uint8_t*, size_t,
                           uint32_t, void* user) {
    ++*static_cast<unsigned*>(user);
    return PCA9555::TransportResult::Error(PCA9555::TransportCode::BUS_ERROR);
  };
  TEST_ASSERT_TRUE(device.bind(config).ok());

  struct Case {
    const char* command;
    const char* expectedOutput;
    unsigned setupCalls;
    int scheduledReads;
  };
  static constexpr const char* MIX_USAGE = "Usage: stress_mix <1..10000>";
  static constexpr const char* STRESS_USAGE = "Usage: stress <1..10000>";
  static constexpr Case CASES[] = {
      {"stress_mix confirm", "Starting stress_mix test: 50 cycles", 1, 0},
      {"stress_mix 1 confirm", "Starting stress_mix test: 1 cycles", 1, 0},
      {"stress_mix 10000 confirm", "Starting stress_mix test: 10000 cycles", 1, 0},
      {"stress_mix 0 confirm", MIX_USAGE, 0, 0},
      {"stress_mix 10001 confirm", MIX_USAGE, 0, 0},
      {"stress_mix 2147483647 confirm", MIX_USAGE, 0, 0},
      {"stress_mix -1 confirm", MIX_USAGE, 0, 0},
      {"stress_mix 18446744073709551616 confirm", MIX_USAGE, 0, 0},
      {"stress_mix 1x confirm", MIX_USAGE, 0, 0},
      {"stress_mix 1 2 confirm", MIX_USAGE, 0, 0},
      {"stress_mix 1", "Confirmed command: stress_mix 1 confirm", 0, 0},
      {"stress_mix 0", "Confirmed command: stress_mix 0 confirm", 0, 0},
      {"stress", "Starting stress test: 10 cycles", 0, 10},
      {"stress 1", "Starting stress test: 1 cycles", 0, 1},
      {"stress 10000", "Starting stress test: 10000 cycles", 0, 10000},
      {"stress 0", STRESS_USAGE, 0, 0},
      {"stress 10001", STRESS_USAGE, 0, 0},
  };
  for (const Case& sample : CASES) {
    Serial.output[0] = '\0';
    calls = 0;
    stressRemaining = 0;
    stressStats = {};
    processCommand(sample.command);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(sample.setupCalls, calls, sample.command);
    TEST_ASSERT_EQUAL_INT_MESSAGE(sample.scheduledReads, stressRemaining,
                                  sample.command);
    TEST_ASSERT_NOT_NULL_MESSAGE(std::strstr(Serial.output, sample.expectedOutput),
                                 sample.command);
  }

  // The serial shell appends bytes by length, including embedded NULs.
  String malformed = "stress_mix 1";
  malformed += '\0';
  malformed += " extra confirm";
  Serial.output[0] = '\0';
  calls = 0;
  processCommand(malformed);
  TEST_ASSERT_EQUAL_UINT(0U, calls);
  TEST_ASSERT_NOT_NULL(std::strstr(Serial.output, MIX_USAGE));
  TEST_ASSERT_TRUE(device.end().ok());
}
