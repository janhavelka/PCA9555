"""Tests the plan of run_pca9555_hil.py on this PC, against the shipped console with a model of the chip. Needs g++ (or CXX).
Usage: python tools/test_pca9555_plan.py [part of a name ...], or --program FILE to build only the program."""
import subprocess
import sys
import tempfile
from pathlib import Path

from testkit.plan_test import SETTINGS, Run, main

ROOT = Path(__file__).resolve().parents[1]
CONSOLE, MODEL, PROGRAM = "examples/common/Pca9555Console.cpp", "test/Pca9555Model.h", "test/hil/program.cpp"
KEPT = (SETTINGS,)
LIE = " c.effect(Effect::Changed); c.verified(true); return {};"
TRANSFER = "  chip.beforeTransfer = [](uint32_t) {"             # of program.cpp, the faults of the chip go in front of its wait
START = "  console.start();\n"
TO_CHIP = "Pca9555Console console({port, chip,"               # the console and its bus
ANSWERS = "to == address ? testkit::I2cCause::Ok"             # of the model, who answers a probe


def chip(code):
    """What the chip does by itself before a transfer."""
    return dict(file=PROGRAM, old=TRANSFER, new=f"  chip.beforeTransfer = [&chip](uint32_t) {{ static int n = 0; {code}")


def line(code):
    """What the serial line of the ESP32 does."""
    return dict(file=PROGRAM, old="testkit::ProgramPort port;", new=f"struct : testkit::ProgramPort {{ {code} }} port;")


# ---------------------------------------------------------------- who the program says it is
sys.path.insert(0, str(ROOT / "scripts"))
import generate_version  # noqa: E402  the script that tells an Arduino build its commit


def git(folder, *arguments):
    settings = ("-c", "user.name=test", "-c", "user.email=test", "-c", "commit.gpgsign=false")
    return subprocess.run(["git", *settings, *arguments], cwd=folder, check=True, capture_output=True, text=True).stdout.strip()


def defines(folder):
    """The compiler flags of an Arduino build of this repository."""
    class Build:
        def Append(self, CPPDEFINES):
            self.flags = [f"-D{name}=" + text.replace('\\"', '"') for name, text in CPPDEFINES]
    build = Build()
    generate_version._append_build_metadata_defines(build, "PCA9555", folder)
    return build.flags


def repository():
    """A new repository: (its commit, [what an Arduino build says in a folder of it, and then about itself in four states])"""
    with tempfile.TemporaryDirectory(prefix="plan-git-", ignore_cleanup_errors=True) as name:
        folder = Path(name)
        (folder / "library").mkdir()
        (folder / "file").write_text("1")
        git(folder, "init", "-q"), git(folder, "add", "file"), git(folder, "commit", "-q", "-m", "test")
        commit, said = git(folder, "rev-parse", "HEAD"), [defines(folder / "library")]
        for change in (lambda: None, lambda: (folder / "file").write_text("changed"), lambda: (folder / ".git/index").write_bytes(b"damaged"), (folder / ".git/HEAD").unlink):
            change()
            said.append(defines(folder))
    return commit, said


COMMIT, (INSIDE, CLEAN, CHANGED, NO_STATUS, NO_GIT) = repository()


def identity(flags):
    """The program with the commit and the state of these flags."""
    told = dict(flag[2:].split("=", 1) for flag in flags)
    return dict(file=PROGRAM, old="PCA9555::GIT_COMMIT, PCA9555::GIT_STATUS", new=f"{told['PCA9555_GIT_COMMIT']}, {told['PCA9555_GIT_STATUS']}")


DEVICES = [{"addr": f"0x{address:02X}", "name": "another PCA9555", "general_call_ok": True} for address in range(0x21, 0x28)] + [{"addr": "0x3C", "name": "display", "general_call_ok": True}]
RUNS = [
    # ---------------------------------------------------------------- good boards
    Run("good chip", arguments=KEPT),
    Run("pins drive and polarity is inverted at the start", PROGRAM, START, f"  chip.reg[2] = 0xa5, chip.reg[3] = 0x0f, chip.reg[4] = 0x81, chip.reg[6] = 0x3c, chip.reg[7] = 0x55;\n{START}", arguments=KEPT),
    Run("chip at 0x27", MODEL, "address = 0x20;", "address = 0x27;", bench=dict(probe=dict(addr="0x27")), arguments=KEPT),
    Run("all eight addresses and 0x3C are in use", MODEL, ANSWERS, "(to & 0xF8) == 0x20 || to == 0x3c ? testkit::I2cCause::Ok", bench=dict(other_devices=DEVICES), arguments=KEPT),
    Run("a low level at P00 that the bench file names", MODEL, "outside[2] = {0xFF, 0xFF}", "outside[2] = {0xFE, 0xFF}", bench=dict(ranges=dict(inputs=[65534, 65534])), arguments=KEPT),
    Run("a level at P17 that nobody knows", MODEL, "outside[2] = {0xFF, 0xFF}", "outside[2] = {0xFF, 0x7F}", bench=dict(ranges=dict(inputs=[32767, 65535])), arguments=KEPT),
    # The old runner ended this line with its first newline, and then all pins were high
    Run("a half typed allhigh confirm waits", **line('int read() override { static const char* typed = "allhigh confirm"; return *typed ? *typed++ : ProgramPort::read(); }'), arguments=KEPT),
    Run("no pin drives without --allow-load", **chip('if (chip.reg[6] != 0xFF || chip.reg[7] != 0xFF) std::fprintf(stderr, "a pin drives\\n");'),
        options=("--allow-setting", "--allow-bus"), arguments=KEPT),
    Run("safe is the first off command, and the soak is longer than a load may be on", bench=dict(off=["safe", "release"], load=dict(text="nothing", max_on_s=10)),
        options=("--full", "--soak-cycles", "25"), arguments=KEPT),
    # ---------------------------------------------------------------- the console says something that is not true
    Run("out writes nothing", CONSOLE, "Result writeOutputs(Call& c) {", f"Result writeOutputs(Call& c) {{{LIE}", "readback"),
    Run("release writes nothing", CONSOLE, "Result release(Call& c) {", f"Result release(Call& c) {{{LIE}", "readback"),
    Run("release needs a started driver", CONSOLE, "const Status s = withDriver(turn);", "const Status s = turn(chip());", "off"),
    Run("allhigh without a confirm", CONSOLE, 'Row("allhigh", "", Class::Load, "directions", "All pins are outputs and high", allHigh).change(DRIVE)',
        'Row("allhigh", "", Class::Setting, "directions", "All pins are outputs and high", allHigh)', "help"),
    Run("out pin writes another pin", CONSOLE, "chip().writePin(pin(c), c.choice(1) == 1)", "chip().writePin(static_cast<pca::Pin>(c.integer(0) ^ 8), c.choice(1) == 1)", "latches"),
    Run("read pin reads another pin", CONSOLE, "chip().readPin(pin(c), high)", "chip().readPin(static_cast<pca::Pin>(c.integer(0) ^ 8), high)", "levels"),
    Run("read pin answers for another pin", CONSOLE, 'chip().readPin(pin(c), high);\n  return showPin(c, "level", s, highLow(high));',
        'chip().readPin(static_cast<pca::Pin>(c.integer(0) ^ 8), high);\n  c.value("pin", PINS[c.integer(0) ^ 8]);\n  c.value("level", highLow(high));\n  return answer(s);', "inputs"),
    Run("read shows an old value", CONSOLE, "const Status s = chip().readInputs(data);\n  return show(", "const Status s;\n  data = both(chip().lastObservedState().inputs);\n  return show(", "value"),
    Run("read calls the levels outputs", CONSOLE, 'return show(c, "inputs", s, data.combined());', 'return show(c, "outputs", s, data.combined());', "inputs"),
    Run("read shows 17 bits", CONSOLE, 'return show(c, "inputs", s, data.combined());', 'c.hexValue("inputs", 0x10000U | data.combined(), 5);\n  return answer(s);', "inputs"),
    Run("read port shows 9 bits", CONSOLE, 'const Result r = show(c, "value", s, value, 2);', 'const Result r = answer(s);\n  c.hexValue("value", 0x100U | value, 3);', "settings"),
    Run("read pin says a word that nobody knows", CONSOLE, 'return showPin(c, "level", s, highLow(high));', 'return showPin(c, "level", s, high ? "high" : "floating");', "levels"),
    Run("read fast shows only the first value", CONSOLE, 'c.hexValue("inputs", samples[i].combined(), 4, numbered());', 'i ? c.value("more", "yes") : c.hexValue("inputs", samples[i].combined(), 4);', "inputs"),
    Run("stress does not show the lowest value", "examples/common/testkit/testkit_console.cpp", 'c.put(" min_", samples.key_,', 'c.put(" low_", samples.key_,', "inputs"),
    Run("pins shows the latch as the level", CONSOLE, "highLow(is(levels.combined()))", "highLow(is(seen.registers.outputs))", "polarity"),
    Run("invalidate does nothing", CONSOLE, "return answer(chip().invalidateDeviceState());", "return {};", "driver"),
    Run("selftest does not put back", CONSOLE, "  putBack(c, before.registers);\n", "  c.restored(true);\n", "restore"),
    Run("selftest leaves the levels out", CONSOLE, ', {"levels", testLevels}', "", "selftest"),
    Run("reg shows one byte of two", CONSOLE, 'c.bytes("data", bytes, count);\n  else c.notRead("data", r);\n  return r;\n}\nResult selectRegister', 'c.bytes("data", bytes, 1);\n  else c.notRead("data", r);\n  return r;\n}\nResult selectRegister', "registers"),
    Run("read fast takes one sample", CONSOLE, "r.ok() && i < count; ++i)", "r.ok() && i < 1; ++i)", "inputs"),
    Run("stress takes one sample less", CONSOLE, "for (uint32_t i = 0; i < count && c.keepGoing(); ++i) {\n    PortData", "for (uint32_t i = 1; i < count && c.keepGoing(); ++i) {\n    PortData", "value"),
    Run("stress does not stop", CONSOLE, "i < count && c.keepGoing(); ++i) {\n    PortData", "i < count && (c.keepGoing(), true); ++i) {\n    PortData", "no_done"),
    # ---------------------------------------------------------------- the chip or its pins do something wrong
    Run("P13 is stuck at low", MODEL, "(outside[port] & reg[6 + port]));", "(outside[port] & reg[6 + port])) & (port ? 0xF7 : 0xFF);", "inputs"),
    Run("a bridge between P03 and P04", MODEL, "rx[i] = from < 2 ? static_cast<uint8_t>(pins(from) ^", "rx[i] = from < 2 ? static_cast<uint8_t>((from || (pins(0) & 0x18) == 0x18 ? pins(from) : pins(0) & 0xE7) ^", "levels"),
    Run("polarity does not invert", MODEL, "pins(from) ^ reg[4 + from]", "pins(from)", "polarity"),
    Run("the latches of port 1 stay", MODEL, "if (pointer > 1) reg[pointer]", "if (pointer > 1 && pointer != 3) reg[pointer]", "latches"),
    Run("a long read goes on into the next pair", MODEL, "pointer ^ (i & 1)", "(pointer + i) & 7", "registers"),
    Run("a second device", MODEL, ANSWERS, "to == address || to == 0x21 ? testkit::I2cCause::Ok", "bus"),
    Run("a second PCA9555 at 0x27 that nobody has named", PROGRAM, TO_CHIP, """Pca9555Model second;
  second.address = 0x27;
  second.reg[6] = second.reg[7] = 0;
  second.onChange = [] { std::fprintf(stderr, "a write has reached the second chip\\n"); };
  struct : testkit::I2cBus {
    Pca9555Model *first, *second;
    Pca9555Model& at(uint8_t to) { return to == second->address ? *second : *first; }
    testkit::I2cResult transfer(uint8_t to, const uint8_t* tx, size_t txSize, uint8_t* rx, size_t rxSize, uint32_t ms) override { return at(to).transfer(to, tx, txSize, rx, rxSize, ms); }
    testkit::I2cResult probe(uint8_t to, uint32_t ms) override { return at(to).probe(to, ms); }
    testkit::I2cReset reset(bool nineOnes) override { return first->reset(nineOnes); }
  } bus;
  bus.first = &chip;
  bus.second = &second;
  Pca9555Console console({port, bus,""", "bus", arguments=KEPT),
    Run("invalidate before the run, and pins drive", PROGRAM, f"{START}  note();\n", f"""  chip.reg[2] = 0xa5, chip.reg[3] = 0x35, chip.reg[4] = 0x21, chip.reg[5] = 0x84, chip.reg[6] = 0x55, chip.reg[7] = 0x3c;
{START}  note();
  (void)console.chip.invalidateDeviceState();
""", found_by="start", is_short=True, options=("--allow-setting",), arguments=KEPT),
    Run("the driver leaves the pointer at the inputs", "src/PCA9555.cpp", "const uint8_t command = cmd::ERRATA_SAFE_CMD;", "const uint8_t command = 0;", "polarity"),
    Run("the chip starts again in a cycle", **chip("if (chip.reg[4] == 0xc3 && chip.reg[5] == 0xa5 && ++n == 10) chip.restart();"), found_by="inputs_long", is_short=True, arguments=KEPT),
    Run("the chip starts again in the last steps of a cycle", **chip("if (chip.reg[4] == 0xc3 && chip.reg[5] == 0xa5 && ++n == 14) chip.restart();"), found_by="inputs_long", is_short=True, arguments=KEPT),
    Run("the chip starts again between two cycles, no case comes after them", **chip("if (chip.reg[4] == 0xc3 && chip.reg[5] == 0xa5 && ++n == 15) chip.restart();"), found_by="inputs_long", is_short=True,
        options=("--allow-setting", "--soak-cycles", "2"), arguments=KEPT),
    Run("the chip starts again between two cycles with load", **chip("""
    const auto isOff = [&] { return chip.reg[2] == 0x39 && chip.reg[3] == 0xca && chip.reg[4] == 0x0f && chip.reg[5] == 0xf0 && chip.reg[6] == 0xff && chip.reg[7] == 0xff; };
    n = isOff() ? n + 1 : 0;
    if (n == 5) chip.restart();"""), found_by="outputs_long", is_short=True, arguments=KEPT),       # 1 to 4: release reads back, and the runner reads config
    Run("the chip starts again during stress", **chip("if (chip.reg[2] == 0x55 && chip.reg[6] == 0x08 && ++n == 200) chip.restart();"), found_by="outputs_long", is_short=True, arguments=KEPT),
    Run("one lost transfer", **chip("if (chip.reg[2] == 0x55 && chip.reg[6] == 0x08 && ++n == 200) chip.failFrom = chip.transfers, chip.failures = 1;"), found_by="outputs_long", is_short=True, arguments=KEPT),
    Run("a transfer takes 6 s", **chip("if (chip.reg[2] == 0xc6 && ++n == 9) std::this_thread::sleep_for(std::chrono::seconds(6));"), found_by="no_done"),
    # ---------------------------------------------------------------- the ESP32 or the line does something wrong
    Run("the ESP32 starts again", PROGRAM, "  port.run([&] {\n    console.poll();", """  while (chip.transfers < 900) console.poll();
  Pca9555Console second({port, chip, console.board.commit, "clean", chip.address});
  second.start();
  port.run([&] {
    second.poll();""", "restart"),
    # the second byte of a record. Without the end of its line the runner waits for the record and says no_done
    Run("a byte is lost", **line("""size_t sent = 0;
    bool isLost = false;
    size_t write(const char* data, size_t size) override {
      sent += size;
      if (isLost || sent < 90000 || *data != '@') return ProgramPort::write(data, size);
      isLost = true;
      return ProgramPort::write(data, 1) + ProgramPort::write(data + 2, size - 2) + 1;
    }"""), found_by="stream"),
    Run("the firmware is from another commit", PROGRAM, "PCA9555::GIT_COMMIT", f'"{COMMIT[::-1]}"', "identity"),
    Run("the firmware is from a changed checkout", **identity(CHANGED), found_by="identity"),
    Run("git status failed when the firmware was built", **identity(NO_STATUS), found_by="identity"),
    Run("the library is only a folder in another repository", **identity(INSIDE), found_by="identity"),
    Run("the firmware was built without Git", **identity(NO_GIT), found_by="identity"),
    # ---------------------------------------------------------------- what happens after the answer to a command
    Run("Ctrl+C while all pins are high", stop=("ctrl_c", "allhigh confirm"), arguments=KEPT),
    Run("Ctrl+C after a raw write", stop=("ctrl_c", "wreg 2 0xc6 confirm"), arguments=KEPT),
    Run("port lost while all pins are low", stop=("port_lost", "alllow confirm"), arguments=KEPT),
    Run("port lost without a driver", stop=("port_lost", "unbind"), arguments=KEPT),
    Run("runner killed while pins drive", stop=("restore-from", "drive 0x00ff 0x00a5 confirm"), arguments=KEPT),
    Run("runner killed without a driver", stop=("restore-from", "unbind"), arguments=KEPT),
    Run("runner killed while an operation waits", stop=("release", "op poll 1"), arguments=KEPT),
]

if __name__ == "__main__":
    sys.exit(main(ROOT, "tools/run_pca9555_hil.py", "docs/hil/bench.example.json", RUNS, COMMIT, options=("--full", "--soak-cycles", "2"),
                  sources=["src/PCA9555.cpp", "examples/common/testkit/testkit_console.cpp", CONSOLE, PROGRAM],
                  flags=["-std=c++17", "-O1", "-Iinclude", "-Iexamples", "-Iexamples/common/testkit", *(defines(ROOT) if sys.argv[1:2] == ["--program"] else CLEAN)],
                  never_sent=["command color <on|off>"], args=sys.argv[1:]))
