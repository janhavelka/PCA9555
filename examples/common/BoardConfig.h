// Pins and safe state of the examples, for Arduino and ESP-IDF. Change them for your board.
#pragma once

#include <stdint.h>

// The chip that the examples use, chosen by its pins A2, A1, A0: 0x20 is all GND, 0x27 all VCC. Also as build define.
#ifndef PCA9555_I2C_ADDRESS
#define PCA9555_I2C_ADDRESS 0x20
#endif

// What the command "safe" writes: latches (1 is high) and directions (1 is input), bit 0 is P00 and bit 15 is P17.
// The default is the state after power on. A load that needs a driven level to be off needs other values here.
#ifndef PCA9555_SAFE_OUTPUTS
#define PCA9555_SAFE_OUTPUTS 0xFFFF
#endif
#ifndef PCA9555_SAFE_DIRECTIONS
#define PCA9555_SAFE_DIRECTIONS 0xFFFF
#endif

namespace board {

constexpr int I2C_SDA = 8;
constexpr int I2C_SCL = 9;
constexpr uint8_t I2C_ADDRESS = PCA9555_I2C_ADDRESS;
static_assert(PCA9555_I2C_ADDRESS >= 0x20 && PCA9555_I2C_ADDRESS <= 0x27, "A PCA9555 has an address from 0x20 to 0x27");
constexpr uint16_t SAFE_OUTPUTS = PCA9555_SAFE_OUTPUTS;
constexpr uint16_t SAFE_DIRECTIONS = PCA9555_SAFE_DIRECTIONS;

}  // namespace board
