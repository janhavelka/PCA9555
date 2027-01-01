// Diagnostic console of the PCA9555 on ESP-IDF. Its commands are in examples/common/Pca9555Console.cpp.
#include "BoardConfig.h"
#include "Pca9555Console.h"
#include "testkit/testkit_i2c_port.h"
#include "testkit/testkit_port.h"

namespace {
testkit::BoardPort port;
testkit::BoardI2c bus;
Pca9555Console console({port, bus, PCA9555::GIT_COMMIT, PCA9555::GIT_STATUS, board::I2C_ADDRESS, board::SAFE_OUTPUTS, board::SAFE_DIRECTIONS});
}  // namespace

extern "C" void app_main() {
  port.begin();
  (void)bus.begin(board::I2C_SDA, board::I2C_SCL);  // the console tells an error
  console.start();
  while (true) console.poll();
}
