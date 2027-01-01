// The shipped console with the driver and a model of the chip. "pio test -e native -f test_console -a --write" stores the
// session and the command list of README.md again.
#include <unity.h>

#include <cstring>

#include "../Pca9555Model.h"
#include "../testkit/testkit_rig.h"
#include "common/Pca9555Bus.h"
#include "common/Pca9555Console.h"

using namespace testkit;

void setUp() {}
void tearDown() {}

namespace {

const std::string HERE = folderOf(__FILE__), ROOT = HERE + "../../";
bool isWriting = false;

Table table() {
  size_t rows = 0;
  const Row* const first = Pca9555Console::table(rows);
  return {first, first + rows};
}
void good(const std::string& wrong) { TEST_ASSERT_TRUE_MESSAGE(wrong.empty(), wrong.c_str()); }
/// The message shows the end of the text, because there stands the end of the command.
void check(bool isGood, const std::string& what, const std::string& text = "") {
  if (!isGood) good(what + "\n" + text.substr(text.size() > 1200 ? text.size() - 1200 : 0));
}
void checkHas(const std::string& text, const std::string& part, const std::string& what) { check(has(text, part), what + " wants: " + part, text); }

/// Console, driver, chip and board together. One at a time, because the rows know only one console.
struct Bench {
  Pca9555Model chip;
  Rig rig{[this] { return chip.ms; }, [this] { ++chip.ms; }, [this] { console.poll(); }};
  Pca9555Console console;
  std::string startText;

  explicit Bench(bool isDead = false, uint8_t address = 0x20, uint16_t safeOutputs = 0xFFFF, uint16_t safeDirections = 0xFFFF, I2cLines lines = I2cLines::Free)
      : console({rig, chip, "0123456789abcdef0123456789abcdef01234567", "clean", address, safeOutputs, safeDirections}) {
    chip.address = address;
    chip.isDead = isDead;
    chip.lines = lines;
    console.start();
    startText = rig.say("");
  }
  std::string say(const std::string& line) { return rig.say(line); }
  void say(const Lines& lines) {
    for (const std::string& line : lines) checkHas(rig.say(line), ": OK (0)", line);
  }
  /// What each pin does, P00 first: H and L drive, - is an input.
  std::string driven() const {
    std::string levels;
    for (int port = 0; port < 2; ++port) {
      for (int bit = 0; bit < 8; ++bit) levels += (chip.reg[6 + port] >> bit & 1) ? '-' : (chip.reg[2 + port] >> bit & 1) ? 'H' : 'L';
    }
    return levels;
  }
};

/// Settings that differ from those after power on in each pair: P00 to P03 and P10 drive, with both levels.
const Lines SETUP = {"pol 0x8421", "drive 0x010f 0x0105 confirm"};
/// What the chip has after SETUP.
const Pca9555Model::Settings AFTER_SETUP = {0xF5, 0xFF, 0x21, 0x84, 0xF0, 0xFE};

const Lines TESTS = {"walk 1 confirm", "sweep 1 confirm", "selftest confirm"};

bool isSwitching(const Row& row) { return row.cls == Class::Setting || row.cls == Class::Load; }
bool isByHand(const std::string& line) { return starts(line, "op ") && line != "op poll 1" && line != "op timeout"; }

/// A command that changes something, with the lines that move it on.
std::string run(Bench& b, const std::string& line) { return b.rig.say(line, isByHand(line) ? Lines(10, "op poll 3") : Lines{}); }

/// Runs the line on a new bench for each of its transfers. test(bench, number of the transfer, how many come after it)
template <class Test>
void atEveryTransfer(const Lines& before, const std::string& line, Test&& test) {
  uint32_t count = 0;
  {
    Bench b;
    b.say(before);
    const uint32_t from = b.chip.transfers;
    run(b, line);
    count = b.chip.transfers - from;
  }
  for (uint32_t i = 0; i < count; ++i) {
    Bench b;
    b.say(before);
    test(b, b.chip.transfers + i, count - i - 1);
  }
}
/// The numbers of the transfers that write this register and its neighbour, counted from the first one of the line.
std::vector<uint32_t> writesOf(uint8_t reg, const Lines& before, const std::string& line) {
  Bench b;
  b.say(before);
  std::vector<uint32_t> found;
  b.chip.onChange = [&, from = b.chip.transfers] {
    const uint32_t number = b.chip.transfers - 1 - from;
    if ((b.chip.pointer | 1) == (reg | 1) && (found.empty() || found.back() != number)) found.push_back(number);
  };
  run(b, line);
  return found;
}
Lines linesThatSwitch() {
  Lines lines;
  for (const Row& row : table()) {
    if (isSwitching(row) && !starts(row.name, "op poll") && !starts(row.name, "op timeout")) lines.push_back(lineOf(row));
  }
  return lines;
}

// ---------------------------------------------------------------- documents
void test_the_session_and_the_command_list_are_as_stored() {
  Bench first;
  good(session(first.rig, first.startText, table(), HERE + "session.txt", isWriting));
  Bench second;
  good(commandList(second.rig, ROOT + "README.md", isWriting));
}
void test_the_console_takes_the_commands_of_the_documents() {
  Bench b;
  good(documented(b.rig, ROOT));
}

// ---------------------------------------------------------------- outputs
/// The old console wrote saved latches while the pins still were outputs.
/// At every moment a pin drives only a level that it had before or that the command wants.
void test_no_pin_ever_drives_a_level_that_nobody_wants() {
  const Lines ways = {"apply 0x00ff 0 0x0ff0 confirm", "op apply 0x0ff0 0 0xf00f confirm", "drive 0x0ff0 0x0550 confirm", "dir 0xff00 confirm",
                      "dir pin 8 out confirm", "dir in 0x0003 confirm", "release", "safe", "init", "pol 0", "unbind"};
  for (const std::string& line : ways) {
    Bench b(false, 0x20, 0x0F0F, 0x3333);
    b.say(SETUP);
    const std::string before = b.driven();
    Lines moments;
    b.chip.onChange = [&] { moments.push_back(b.driven()); };
    checkHas(run(b, line), line == "unbind" ? "effect=none" : ": OK (0)", line);
    const std::string after = b.driven();
    for (const std::string& moment : moments) {
      for (size_t pin = 0; pin < 16; ++pin) {
        check(moment[pin] == '-' || moment[pin] == before[pin] || moment[pin] == after[pin], line + "\n" + before + " before\n" + moment + " in between\n" + after + " after");
      }
    }
  }
}

/// The chip answers the write that makes P00 or P10 an input, but it has taken a wrong bit. This pin drives low and its new latch is high.
void test_the_latches_wait_until_the_pins_have_let_go() {
  const Lines low = {"drive 0xffff 0xfefe confirm"};
  const struct {
    Lines before;
    std::string line;
  } cases[] = {{low, "safe"}, {low, "apply 0xffff 0 0xffff confirm"}, {low, "apply 0xffff 0 0x0101 confirm"}, {low, "op apply 0xffff 0 0x0101 confirm"},
               {{}, "walk 1 confirm"}, {{}, "sweep 1 confirm"}, {{"out 0x0101 confirm"}, "walk 1 confirm"}, {low, "selftest confirm"}};
  for (const auto& [before, line] : cases) {
    const std::vector<uint32_t> writes = writesOf(6, before, line);
    TEST_ASSERT_GREATER_OR_EQUAL_size_t(2, writes.size());
    for (const bool isPort0 : {false, true}) {
      Bench b;
      b.say(before);
      const auto settings = b.chip.settings();
      const bool isSelftest = line == TESTS[2];
      const uint32_t at = b.chip.transfers + writes[isSelftest ? 0 : writes.size() - 2];  // the last one belongs to the image
      b.chip.flipAt = at;
      b.chip.flipPort0 = isPort0;
      std::string worst;
      b.chip.onChange = [&] {
        if (b.chip.transfers > at && b.driven()[isPort0 ? 0 : 8] == 'H') worst = b.driven();
      };
      const std::string text = run(b, line), what = line + " with a wrong bit for " + (isPort0 ? "P00" : "P10");
      check(worst.empty(), what + " drives " + worst, text);
      if (has(line, "apply") || line == "safe") {
        check(has(text, "VERIFY_MISMATCH (") && !has(text, "verified=yes"), what, text);
        checkHas(run(b, line), "verified=yes", line + " again");
      } else if (isSelftest) {
        check(has(text, "selftest: VERIFY_MISMATCH (") && has(text, "restored=yes") && b.chip.settings() == settings, what, text);
      } else {
        check(has(text, "restored=yes, cleanup=VERIFY_MISMATCH") && b.chip.settings() == settings, what, text);
      }
    }
  }
}

/// The runner sends it when nothing else answers.
void test_the_off_commands_work_in_every_state() {
  struct State {
    const char* name;
    std::function<void(Bench&)> make;
    Lines running;  // a job and what is typed during it
  };
  const State states[] = {
      {"nothing runs", [](Bench&) {}, {}},
      {"unbound", [](Bench& b) { b.say("unbind"); }, {}},
      {"settings not known", [](Bench& b) { b.say("invalidate"); }, {}},
      {"raw write", [](Bench& b) { b.say("wreg 2 0xff confirm"); }, {}},
      {"failed init", [](Bench& b) {
         b.chip.isDead = true;
         checkHas(b.say("init"), "I2C_TIMEOUT", "init");
         b.chip.isDead = false;
       }, {}},
      {"lost write", [](Bench& b) {
         b.chip.failFrom = b.chip.transfers + 3;
         b.chip.failures = 1;
         b.chip.chipHears = true;
         checkHas(b.say("out 0 confirm"), "I2C_TIMEOUT", "out");
       }, {}},
      {"another address selected", [](Bench& b) { b.say(Lines{"addr 0x27", "unbind"}); }, {}},
      {"chip has restarted", [](Bench& b) { b.chip.restart(); }, {}},
      {"stress", [](Bench&) {}, {"stress 10000"}},
      {"walk", [](Bench&) {}, {"walk 500 confirm"}},
      {"operation by hand", [](Bench&) {}, {"op apply 0 0 0 confirm"}},
      {"operation by hand half done", [](Bench&) {}, {"op apply 0 0 0 confirm", "op poll 3"}},
  };
  for (const State& state : states) {
    for (const std::string off : {"release", "safe"}) {
      Bench b(false, 0x20, 0x5A5A, 0xFF7F);
      b.say(SETUP);
      state.make(b);
      Lines during = state.running;
      during.push_back(off);
      const std::string text = b.rig.say(during[0], {during.begin() + 1, during.end()});
      const std::string what = off + " in state " + state.name;
      checkHas(text, off + ": OK (0), detail=0, effect=changed, verified=yes", what);
      if (off == "release") check(b.chip.reg[6] == 0xFF && b.chip.reg[7] == 0xFF, what, text);
      else check(b.chip.settings() == Pca9555Model::Settings{0x5A, 0x5A, b.chip.reg[4], b.chip.reg[5], 0x7F, 0xFF}, what, text);
      check(!b.console.chip.operationActive() && !b.console.chip.operationResultPending(), what + " leaves an operation", text);
      b.say(Lines{"probe", "config"});  // the runner needs both before it puts anything back
    }
  }
}
void test_release_never_writes_a_latch() {
  Bench b;
  b.say(SETUP);
  bool isLatch = false;
  b.chip.onChange = [&] { isLatch = isLatch || b.chip.pointer == 2 || b.chip.pointer == 3; };
  b.say("release");
  check(!isLatch, "release writes a latch");
}

// ---------------------------------------------------------------- errors, stops, restarts
/// The error is told, the next command works, and no command says verified after a write that got lost.
void test_one_lost_transfer_never_blocks_the_console() {
  size_t errors = 0;
  for (const std::string& line : linesThatSwitch()) {
    for (const bool chipHears : {false, true}) {
      atEveryTransfer(SETUP, line, [&](Bench& b, uint32_t at, uint32_t) {
        b.chip.failFrom = at;
        b.chip.failures = 1;
        b.chip.chipHears = chipHears;
        const std::string text = run(b, line), what = line + " with an error at transfer " + std::to_string(at);
        errors += has(text, "I2C_TIMEOUT (");
        check(has(text, "I2C_TIMEOUT (") || has(text, "restored=yes, cleanup=I2C_TIMEOUT"), what + " hides it", text);
        check(!b.console.chip.operationActive() && !b.console.chip.operationResultPending(), what + " leaves an operation", text);
        checkHas(b.say("release"), "release: OK (0), detail=0, effect=changed, verified=yes", what);
        checkHas(b.say("init"), "init: OK (0)", what);
        checkHas(b.say("apply 0x00ff 0 0xff00 confirm"), "verified=yes", what);
      });
    }
  }
  check(errors > 200, "too few errors: " + std::to_string(errors));
}
/// Nobody reports it, only the read back can find it.
void test_a_wrong_bit_in_a_write_is_found() {
  for (const std::string& line : linesThatSwitch()) {
    atEveryTransfer(SETUP, line, [&](Bench& b, uint32_t at, uint32_t) {
      bool isLastWrite = false, hasWritten = false;
      b.chip.flipAt = at;
      b.chip.onChange = [&] { hasWritten = true; isLastWrite = b.chip.transfers == at + 1; };
      const std::string text = run(b, line), what = line + " with a wrong bit in transfer " + std::to_string(at);
      if (!hasWritten || has(text, "restored=yes") || !isLastWrite) return;
      check(!has(text, "verified=yes") && has(text, "VERIFY_MISMATCH ("), what, text);
    });
  }
}
void test_the_tests_put_everything_back() {
  for (const std::string& line : TESTS) {
    enum { LOST, HEARD, STOP, RESTART, FLIP, EVENTS };
    for (int event = 0; event < EVENTS; ++event) {
      atEveryTransfer(SETUP, line, [&](Bench& b, uint32_t at, uint32_t left) {
        check(b.chip.settings() == AFTER_SETUP, "SETUP");
        if (event == LOST || event == HEARD) b.chip.failFrom = at, b.chip.failures = 1, b.chip.chipHears = event == HEARD;
        if (event == FLIP) b.chip.flipAt = at;
        b.chip.beforeTransfer = [&](uint32_t number) {
          if (number == at && event == STOP) b.rig.type("cancel\n");
          if (number == at && event == RESTART) b.chip.restart();
        };
        const std::string text = b.say(line), what = line + ", event " + std::to_string(event) + " at transfer " + std::to_string(at);
        if (event == RESTART && (left < 2 || !has(text, "restored=yes"))) return;  // after the last compare, or before the test has begun
        check(b.chip.settings() == AFTER_SETUP, what + " leaves other settings", text);
        check(has(text, "restored=yes") || has(text, "effect=none"), what + " does not say restored", text);
        if (event == STOP) checkHas(text, "cancel: OK (0)", what);
      });
    }
  }
}
/// A stop while a test reads the settings at its start: no pin may drive at any time, and nothing is written but what "release" writes.
void test_a_stop_before_a_test_keeps_all_pins_as_they_are() {
  const uint32_t reads = writesOf(2, {}, TESTS[0]).front();
  TEST_ASSERT_GREATER_OR_EQUAL_UINT32(3, reads);
  for (const std::string& line : TESTS) {
    for (const std::string stop : {"cancel", "release"}) {
      for (uint32_t i = 0; i < reads; ++i) {
        Bench b;
        uint32_t writes = 0;
        std::string worst;
        b.chip.beforeTransfer = [&, at = b.chip.transfers + i](uint32_t number) {
          if (number == at) b.rig.type(stop + "\n");
        };
        b.chip.onChange = [&] {
          ++writes;
          if (b.driven() != std::string(16, '-')) worst = b.driven();
        };
        const std::string text = b.say(line), what = stop + " at transfer " + std::to_string(i) + " of " + line;
        check(worst.empty(), what + " drives " + worst, text);
        check(writes == (stop == "release" ? 2 : 0), what + " writes", text);
        checkHas(text, ": CANCELLED (", what);
        checkHas(text, stop + ": OK (0)", what);
      }
    }
  }
}
/// The chip answers the write of a pattern, but it has taken a wrong bit. The next pattern would hide it.
void test_a_wrong_bit_in_a_pattern_ends_the_test() {
  for (const auto& [line, patterns] : {std::pair{"walk 1 confirm", 16U}, std::pair{"sweep 1 confirm", 32U}}) {
    const std::vector<uint32_t> writes = writesOf(2, SETUP, line);
    TEST_ASSERT_GREATER_THAN_size_t(patterns, writes.size());
    for (uint32_t i = 0; i < patterns; ++i) {
      for (const bool isPort0 : {false, true}) {
        Bench b;
        b.say(SETUP);
        const uint32_t at = b.chip.transfers + writes[i];
        b.chip.flipAt = at;
        b.chip.flipPort0 = isPort0;
        uint32_t later = 0;
        b.chip.onChange = [&] { later += b.chip.transfers > at + 1 && b.chip.pointer == 3; };
        const std::string text = b.say(line), what = std::string(line) + " with a wrong bit in pattern " + std::to_string(i);
        check(has(text, "VERIFY_MISMATCH (") && has(text, "restored=yes"), what, text);
        check(later <= 2, what + " shows more patterns", text);  // both of the restore
        check(b.chip.settings() == AFTER_SETUP, what + " leaves other settings", text);
      }
    }
  }
}
/// The first error stays visible. If nothing helps, no pin may go on with a pattern.
void test_errors_while_the_settings_are_put_back() {
  for (const std::string& line : TESTS) {
    for (const uint32_t failures : {1U, 2U, 3U}) {
      uint32_t given_up = 0;
      atEveryTransfer(SETUP, line, [&](Bench& b, uint32_t at, uint32_t) {
        b.chip.failFrom = at;
        b.chip.failures = failures;
        const std::string text = b.say(line), what = line + " with " + std::to_string(failures) + " errors from transfer " + std::to_string(at) + " on";
        check(has(text, "I2C_TIMEOUT (") || has(text, "cleanup=I2C_TIMEOUT"), what + " hides it", text);
        if (has(text, "restored=no")) {
          ++given_up;
          checkHas(text, "restored=no, cleanup=I2C_TIMEOUT, released=yes", what);
          check(b.driven() == std::string(16, '-'), what + " leaves " + b.driven(), text);
        } else {
          check(b.chip.settings() == AFTER_SETUP, what + " leaves other settings", text);
        }
      });
      check((given_up > 0) == (failures == 3), line + " gives up " + std::to_string(given_up) + " times after " + std::to_string(failures) + " errors");
    }
  }
  // A wrong bit, and after it is read back a lost transfer. The error of the test is the code, and of the restore the first one counts.
  const std::vector<uint32_t> latches = writesOf(2, SETUP, TESTS[0]), directions = writesOf(6, SETUP, TESTS[0]);
  for (const bool isInTest : {true, false}) {
    Bench b;
    b.say(SETUP);
    b.chip.flipAt = b.chip.transfers + (isInTest ? latches[4] : directions[directions.size() - 2]);
    b.chip.failFrom = b.chip.flipAt + 2;
    b.chip.failures = 1;
    const std::string text = b.say(TESTS[0]);
    checkHas(text, isInTest ? "walk: VERIFY_MISMATCH (" : "walk: OK (0)", "two errors");
    checkHas(text, isInTest ? "restored=yes, cleanup=I2C_TIMEOUT" : "restored=yes, cleanup=VERIFY_MISMATCH", "two errors");
  }
}
/// The pins have not shown the patterns then, so the test must not end with OK.
void test_a_restart_of_the_chip_during_a_test_is_an_error() {
  for (const std::string& line : TESTS) {
    uint32_t transfers = 0;
    for (const bool restarts : {false, true}) {
      Bench b;
      b.say(SETUP);
      const uint32_t from = b.chip.transfers;
      b.chip.beforeTransfer = [&](uint32_t number) {
        if (restarts && number == from + transfers / 2) b.chip.restart();
      };
      const std::string text = b.say(line);
      transfers = b.chip.transfers - from;
      check(has(text, "VERIFY_MISMATCH (") == restarts && has(text, "restored=yes"), line, text);
      check(b.chip.settings() == AFTER_SETUP, line + " leaves other settings", text);
    }
  }
}
/// Who starts the board must see which pins drive already.
void test_the_start_shows_the_settings_of_the_chip() {
  Bench b;
  checkHas(b.startText, "directions: 0xffff", "start");
  b.say(SETUP);
  checkHas(b.say("init"), "outputs: 0xfff5\n  polarity: 0x8421\n  directions: 0xfef0", "init");
}
void test_a_test_says_when_it_cannot_put_the_settings_back() {
  Bench b;
  b.say(SETUP);
  b.chip.failFrom = b.chip.transfers + 12;
  b.chip.failures = 100000;
  const std::string text = b.say("walk 1 confirm");
  checkHas(text, "I2C_TIMEOUT (", "walk");
  checkHas(text, "restored=no, cleanup=I2C_TIMEOUT", "walk");
  b.chip.failures = 0;
  checkHas(b.say("release"), "verified=yes", "release");
}
/// The chip alone has restarted, and nobody has told the driver. No command may make the old outputs drive again.
void test_a_restart_of_the_chip_is_found_before_a_pin_drives() {
  for (const Row& row : table()) {
    const std::string line = lineOf(row);
    if (!isSwitching(row) || row.isOff || line == "init" || line == "unbind" || line == "invalidate" || starts(line, "op poll") || starts(line, "op timeout")) continue;
    if (starts(line, "apply") || starts(line, "op apply")) continue;  // these name the whole state
    Bench b;
    b.say(SETUP);
    b.chip.restart();
    const auto before = b.chip.settings();
    const std::string text = b.say(line);
    checkHas(text, "VERIFY_MISMATCH (", line);
    checkHas(text, "effect=none", line);
    check(b.chip.settings() == before, line + " writes", text);
    checkHas(b.say("status"), "settings the driver knows: none", line);
    checkHas(b.say("dir out 0x0001 confirm"), "SHADOW_INVALID (", line);  // P00 was low, its latch is high now
    check(b.chip.settings() == before, "dir out after " + line + " writes");
    checkHas(b.say("init"), "init: OK (0)", line);
    checkHas(b.say("status"), "settings the driver knows: all", line);
  }
  Bench b;
  b.say(SETUP);
  b.chip.beforeTransfer = [&, from = b.chip.transfers](uint32_t number) {
    if (number == from + 50) b.chip.restart();
  };
  checkHas(b.say("stress 40"), "stress: VERIFY_MISMATCH (", "stress");
}

// ---------------------------------------------------------------- rows that only read
void test_reading_rows_write_no_setting() {
  for (const Row& row : table()) {
    if (isSwitching(row) || row.cls == Class::Bus) continue;
    Bench b;
    b.say(SETUP);
    bool hasWritten = false;
    b.chip.onChange = [&] { hasWritten = true; };
    const std::string line = lineOf(row), text = run(b, line);
    check(!hasWritten, line + " writes", text);
    check(!has(text, "effect=changed") && !has(text, "effect=unknown"), line, text);
  }
}
/// After each row the next read of another chip must not clear INT (8.4.1.1). Only "reg select" and "reg next" leave the pointer.
void test_rows_leave_the_pointer_where_int_is_safe() {
  for (const Row& row : table()) {
    const std::string line = lineOf(row);
    if (starts(line, "reg select") || starts(line, "reg next")) continue;
    Bench b;
    run(b, line);
    check(b.chip.pointer != 0, line + " leaves the pointer at 00h");
  }
}
void test_rows_with_confirm_ask_first() {
  for (const Row& row : table()) {
    if (!needsConfirm(row.cls)) continue;
    Bench b;
    const uint32_t before = b.chip.transfers;
    std::string line = lineOf(row);
    line.erase(line.rfind(" confirm"));
    const std::string text = b.say(line);
    checkHas(text, "CONFIRM_MISSING", line);
    checkHas(text, "[W] would change: ", line);
    check(b.chip.transfers == before, line + " uses the bus without confirm");
  }
}

// ---------------------------------------------------------------- a chip or a bus that is not there
void test_without_a_chip_every_command_ends_and_none_invents_a_value() {
  for (const Row& row : table()) {
    for (const bool isLost : {false, true}) {  // never there, or lost later
      Bench b(!isLost);
      if (!isLost) checkHas(b.startText, "[E] init: I2C_TIMEOUT (", row.name);
      b.chip.isDead = true;
      const std::string line = lineOf(row), text = b.rig.say(line, {"cancel"});
      const bool usesBus = row.cls != Class::Cached && line != "unbind" && line != "invalidate" && line != "busrecover confirm" && !starts(line, "op ") && !starts(line, "stress");
      if (usesBus) check(has(text, "[E] "), line + " says nothing about the missing chip", text);
      for (const char* invented : {"inputs: 0x", "outputs: 0x", "polarity: 0x", "directions: 0x", "value: 0x", "data: 0x", ": high", ": low", "direction: in", "direction: out", "inverted: yes", "inverted: no\n"}) {
        check(row.cls == Class::Cached || !has(text, invented), line, text);
      }
    }
  }
  Bench b(true);
  checkHas(b.say("scan"), "scan: I2C_TIMEOUT (", "scan");
  b.chip.isDead = false;
  b.say(Lines{"init", "read"});
}
void test_a_stuck_bus_is_told_at_the_start() {
  Bench b(false, 0x20, 0xFFFF, 0xFFFF, I2cLines::SdaLow);
  checkHas(b.startText, "init: I2C_BUS (", "start");
  checkHas(b.startText, "SDA stays low", "start");
  checkHas(b.say("busrecover confirm"), "I2C_BUS (", "busrecover");
  b.chip.lines = I2cLines::Free;
  b.say(Lines{"busrecover confirm", "init"});
}
/// The start writes nothing, so the outputs of a running board stay as they are.
void test_start_and_init_write_nothing() {
  Bench b;
  b.say(SETUP);
  bool hasWritten = false;
  b.chip.onChange = [&] { hasWritten = true; };
  b.say("init");
  check(!hasWritten, "init writes");
}
void test_a_chip_at_another_address() {
  Bench b(false, 0x27);
  checkHas(b.say("probe"), "answers at: 0x27", "probe");
  checkHas(b.say("scan"), "found=1", "scan");
  const uint32_t before = b.chip.transfers;
  checkHas(b.say("addr 0x20"), "used: 0x27", "addr");
  check(b.chip.transfers == before, "addr uses the bus");
  checkHas(b.say("init"), "I2C_ERROR (", "init");
  checkHas(b.say("release"), "addr: 0x27", "release");
}

// ---------------------------------------------------------------- bus adapter
void test_the_adapter_says_what_the_chip_may_have_taken() {
  const auto effect = [](I2cCause cause, bool sent) {
    I2cResult r;
    r.cause = cause;
    r.sent = sent;
    r.raw = 42;
    const PCA9555::TransportResult t = pca9555_bus::answer(r, 3);
    TEST_ASSERT_EQUAL_INT32(42, t.detail);
    TEST_ASSERT_FALSE(t.code == PCA9555::TransportCode::OK);
    return t.writeEffect;
  };
  TEST_ASSERT_TRUE(effect(I2cCause::Error, false) == PCA9555::WriteEffect::NOT_ATTEMPTED);  // refused before the bus was touched
  TEST_ASSERT_TRUE(effect(I2cCause::Nack, true) == PCA9555::WriteEffect::NOT_ATTEMPTED);
  TEST_ASSERT_TRUE(effect(I2cCause::Error, true) == PCA9555::WriteEffect::MAY_HAVE_COMMITTED);
  TEST_ASSERT_TRUE(effect(I2cCause::Timeout, true) == PCA9555::WriteEffect::MAY_HAVE_COMMITTED);
}
/// A job reads its input all the time, also during a pause.
void test_a_job_always_looks_for_input() {
  Bench b;
  b.rig.longestGapMs = 0;
  b.say(Lines{"walk 1000 confirm", "sweep 300 confirm", "selftest confirm", "stress 300", "scan"});
  TEST_ASSERT_LESS_OR_EQUAL_UINT32(100, b.rig.longestGapMs);
}

}  // namespace

int main(int argc, char** argv) {
  isWriting = argc > 1 && std::strcmp(argv[1], "--write") == 0;
  UNITY_BEGIN();
  RUN_TEST(test_the_session_and_the_command_list_are_as_stored);
  RUN_TEST(test_the_console_takes_the_commands_of_the_documents);
  RUN_TEST(test_no_pin_ever_drives_a_level_that_nobody_wants);
  RUN_TEST(test_the_latches_wait_until_the_pins_have_let_go);
  RUN_TEST(test_the_off_commands_work_in_every_state);
  RUN_TEST(test_release_never_writes_a_latch);
  RUN_TEST(test_one_lost_transfer_never_blocks_the_console);
  RUN_TEST(test_a_wrong_bit_in_a_write_is_found);
  RUN_TEST(test_the_tests_put_everything_back);
  RUN_TEST(test_a_stop_before_a_test_keeps_all_pins_as_they_are);
  RUN_TEST(test_a_wrong_bit_in_a_pattern_ends_the_test);
  RUN_TEST(test_errors_while_the_settings_are_put_back);
  RUN_TEST(test_a_restart_of_the_chip_during_a_test_is_an_error);
  RUN_TEST(test_the_start_shows_the_settings_of_the_chip);
  RUN_TEST(test_a_test_says_when_it_cannot_put_the_settings_back);
  RUN_TEST(test_a_restart_of_the_chip_is_found_before_a_pin_drives);
  RUN_TEST(test_reading_rows_write_no_setting);
  RUN_TEST(test_rows_leave_the_pointer_where_int_is_safe);
  RUN_TEST(test_rows_with_confirm_ask_first);
  RUN_TEST(test_without_a_chip_every_command_ends_and_none_invents_a_value);
  RUN_TEST(test_a_stuck_bus_is_told_at_the_start);
  RUN_TEST(test_start_and_init_write_nothing);
  RUN_TEST(test_a_chip_at_another_address);
  RUN_TEST(test_the_adapter_says_what_the_chip_may_have_taken);
  RUN_TEST(test_a_job_always_looks_for_input);
  return UNITY_END();
}
