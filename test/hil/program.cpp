// The shipped console with a model of the chip as a program on stdin and stdout, in real time.
// tools/test_pca9555_plan.py runs the plan against it. Usage: program [file for the settings]
#include <cstdio>
#include <string>

#include "../Pca9555Model.h"
#include "common/Pca9555Console.h"
#include "common/testkit/testkit_program.h"

int main(int argc, char** argv) {
  testkit::ProgramPort port;
  Pca9555Model chip;
  chip.beforeTransfer = [](uint32_t) {  // about the time of a transfer of 4 bytes at 380 kHz
    const auto end = std::chrono::steady_clock::now() + std::chrono::microseconds(100);
    while (std::chrono::steady_clock::now() < end) {
    }
  };
  Pca9555Console console({port, chip, "0123456789abcdef0123456789abcdef01234567", "clean", chip.address});

  // One line with all that a run can change, at the start and after each change: latches, polarity, directions, then what console and driver know
  std::FILE* const file = argc > 1 ? std::fopen(argv[1], "w") : nullptr;
  std::string last;
  const auto note = [&] {
    std::string line;
    for (const uint8_t value : chip.settings()) line += std::to_string(value) + ' ';
    line += "selected " + std::to_string(console.selected) + " known " + std::to_string(console.chip.getSettings().shadowValidPairs);
    if (!file || line == last) return;
    std::fprintf(file, "%s\n", line.c_str());
    std::fflush(file);
    last = line;
  };
  console.start();
  note();
  chip.onChange = note;
  port.run([&] {
    console.poll();
    note();
  });
}
