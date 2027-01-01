#include "Pca9555Console.h"

#include <cstdio>
#include <iterator>

#include "Pca9555Bus.h"

using namespace testkit;
namespace pca = ::PCA9555;  // the driver class has the name of its namespace
using pca::Err;
using pca::ObservedState;
using pca::OperationResult;
using pca::PortData;
using pca::RegisterImage;
using pca::Status;

namespace {

constexpr uint32_t TRANSFER_MS = 50;     // limit of one transfer
constexpr uint32_t OPERATION_MS = 4000;  // of one operation of the driver, at most 8 transfers
constexpr uint32_t END_MS = 10000;       // of a command that is no job from its beginning, at most 21 transfers, and of a test without its patterns
constexpr uint16_t ALL = 0xFFFF;         // pins

Pca9555Console* app = nullptr;
pca::PCA9555& chip() { return app->chip; }
uint32_t now() { return app->board.port.now(); }

// ---------------------------------------------------------------- names
constexpr const char* PINS[] = {"P00", "P01", "P02", "P03", "P04", "P05", "P06", "P07", "P10", "P11", "P12", "P13", "P14", "P15", "P16", "P17"};
constexpr const char* STATES[] = {"UNINIT", "READY", "DEGRADED"};
constexpr const char* PHASES[] = {"none", "APPLY_OUTPUTS", "APPLY_POLARITY", "APPLY_DIRECTIONS", "VERIFY_OUTPUTS", "VERIFY_POLARITY", "VERIFY_DIRECTIONS",
                                  "READ_INPUTS", "POINTER_PARK", "COMPLETE"};
static_assert(std::size(PHASES) == static_cast<size_t>(pca::OperationPhase::COMPLETE) + 1);
constexpr const char* OUTCOMES[] = {"NONE", "ACTIVE", "SUCCEEDED", "FAILED", "CANCELLED", "TIMED_OUT", "MISMATCH", "INDETERMINATE"};
static_assert(std::size(OUTCOMES) == static_cast<size_t>(pca::OperationOutcome::INDETERMINATE) + 1);
constexpr const char* PAIRS[] = {"none", "outputs", "polarity", "outputs+polarity", "directions", "outputs+directions", "polarity+directions", "all"};
static_assert(pca::PAIR_ALL_WRITABLE == 7 << 1);

template <size_t N, class E>
const char* nameOf(const char* const (&names)[N], E e) {
  return static_cast<size_t>(e) < N ? names[static_cast<size_t>(e)] : "unknown";
}
/// Names of the settings in a mask of pairs.
const char* settingsIn(uint8_t pairs) { return PAIRS[(pairs & pca::PAIR_ALL_WRITABLE) >> 1]; }
const char* yesNo(bool yes) { return yes ? "yes" : "no"; }
const char* highLow(bool high) { return high ? "high" : "low"; }

Result answer(const Status& s) {
  if (s.ok() || s.inProgress()) return {};
  return {pca::errorName(s.code), static_cast<int32_t>(s.code), s.detail, s.msg};
}
Status different(const char* text, uint16_t found) { return Status::Error(Err::VERIFY_MISMATCH, text, found); }

/// Reads what was written before. Nobody else reports a wrong bit that the chip has acknowledged.
Status readBack(pca::PCA9555& d, Status (pca::PCA9555::*read)(PortData&), uint16_t wanted) {
  PortData found;
  const Status s = (d.*read)(found);
  return s.ok() && found.combined() != wanted ? different("The chip has another value than written", found.combined()) : s;
}

// ---------------------------------------------------------------- arguments and values
uint16_t word(const Call& c, size_t place) { return static_cast<uint16_t>(c.integer(place)); }
uint8_t byte(const Call& c, size_t place) { return static_cast<uint8_t>(c.integer(place)); }
PortData both(uint16_t value) { return PortData::fromCombined(value); }
pca::Port port(const Call& c) { return static_cast<pca::Port>(c.integer(0)); }
pca::Pin pin(const Call& c) { return static_cast<pca::Pin>(c.integer(0)); }

/// s is the result of the read that has filled the value.
Result show(Call& c, const char* key, const Status& s, const uint16_t& value, unsigned digits = 4) {
  const Result r = answer(s);
  if (r.ok()) c.hexValue(key, value, digits);
  else c.notRead(key, r);
  return r;
}
Result showPort(Call& c, const Status& s, const uint8_t& value) {
  const Result r = show(c, "value", s, value, 2);
  c.value("port", c.integer(0));
  return r;
}
Result showPin(Call& c, const char* key, const Status& s, const char* text) {
  const Result r = answer(s);
  c.value("pin", PINS[c.integer(0)]);
  c.value(key, r, std::string_view(text));
  return r;
}
void showSettings(Call& c, const Result& r, const RegisterImage& chipHas) {
  const auto one = [&](const char* key, uint16_t value) { r.ok() ? c.hexValue(key, value, 4) : c.notRead(key, r); };
  one("outputs", chipHas.outputs);
  one("polarity", chipHas.polarity);
  one("directions", chipHas.directions);
}

// ---------------------------------------------------------------- operations of the driver
/// Moves the operation to its end and takes its result.
Status finish(pca::PCA9555& d, const Status& started, OperationResult& result) {
  if (!started.inProgress()) return started;
  const uint32_t id = d.activeRequestId();
  uint8_t used = 0;
  for (uint8_t n = 0; d.operationActive() && n <= pca::MAX_APPLY_IMAGE_TRANSACTIONS; ++n) (void)d.pollOperation(id, now(), 1, used);
  const Status s = d.takeOperationResult(id, result);
  return s.ok() ? result.status : s;
}
/// The driver knows the settings of the chip afterwards. Writes nothing.
Status learn(pca::PCA9555& d, ObservedState& seen) {
  OperationResult result;
  const Status s = d.readObservedState(seen);
  return s.ok() ? finish(d, d.startVerifyImage(++app->request, seen.registers, now(), OPERATION_MS), result) : s;
}
/// Order: first the outputs that become inputs, then the latches, then the new outputs. So no pin ever drives a level that nobody
/// wants, and for this the chip must show that they are inputs.
Status startApply(pca::PCA9555& d, const RegisterImage& wanted, uint32_t limitMs) {
  ObservedState before;
  Status s = learn(d, before);
  if (s.ok()) s = d.configureInputBits(wanted.directions);
  if (s.ok()) s = readBack(d, &pca::PCA9555::getConfiguration, static_cast<uint16_t>(before.registers.directions | wanted.directions));
  return s.ok() ? d.startApplyImage(++app->request, wanted, now(), limitMs) : s;
}
Status apply(pca::PCA9555& d, const RegisterImage& wanted, OperationResult& result) { return finish(d, startApply(d, wanted, OPERATION_MS), result); }

// ---------------------------------------------------------------- settings
/// An error if the chip has another setting than the driver has known.
Status sameAsKnown(const Status& s, const ObservedState& seen) {
  return s.ok() && seen.mismatchPairs ? different("The chip has other settings than the driver knows, see config and init", seen.mismatchPairs) : s;
}
Status compare() {
  ObservedState seen;
  return sameAsKnown(chip().readObservedState(seen), seen);
}
/// Compares before and after the write. So a chip that has restarted alone is found before the driver makes its pins outputs again.
template <class Write>
Result change(Call& c, Write&& write) {
  Status s = compare();
  if (s.ok()) s = write();
  if (s.ok()) s = compare();
  c.verified(s.ok());
  return answer(s);
}

pca::Config setup(uint8_t address) {
  pca::Config config;
  pca9555_bus::connect(config, app->bus);
  config.i2cAddress = address;
  config.i2cTimeoutMs = TRANSFER_MS;
  config.nowMs = [](void*) { return now(); };
  return config;
}
/// Takes the chip as it is. Without an answer the driver stays unbound, so that "release" goes to the chip that has answered last.
Result init(Call& c) {
  ObservedState seen;
  Status s = chip().bind(setup(app->selected));
  if (s.ok()) s = learn(chip(), seen);
  if (s.ok()) showSettings(c, {}, seen.registers);  // pins can drive already
  else (void)chip().detach();
  return answer(s);
}
Result freeBus() {
  const I2cReset r = app->bus.reset();
  if (r.ok()) return {};
  return answer(Status::Error(Err::I2C_BUS, r.lines == I2cLines::SdaLow ? "SDA stays low" : r.lines == I2cLines::SclLow ? "SCL stays low" : "The I2C driver did not start", r.driver));
}
Result startChip(Call& c) {
  const Result r = freeBus();
  return r.ok() ? init(c) : r;
}
Result unbind(Call&) { return answer(chip().detach()); }
Result invalidate(Call&) { return answer(chip().invalidateDeviceState()); }

/// For commands that the runner needs in every state. Without a started driver they go to the PCA9555 that has answered last.
uint8_t usedAddress() { return chip().isBound() ? chip().getConfig().i2cAddress : app->answered; }
template <class Use>
Status withDriver(Use&& use) {
  if (chip().isBound()) return use(chip());
  pca::PCA9555 other;
  const Status s = other.bind(setup(app->answered));
  return s.ok() ? use(other) : s;
}
Result config(Call& c) {
  ObservedState seen;
  const Result r = answer(withDriver([&](pca::PCA9555& d) { return d.readObservedState(seen); }));
  if (r.ok()) c.hexValue("chip", usedAddress(), 2, named("chip at"));
  showSettings(c, r, seen.registers);
  return r;
}
Result powerOn(Call& c) {
  PortData directions;
  const Status s = chip().checkPorDefaults(directions);
  const bool differs = s.code == Err::CONFIG_REG_MISMATCH;
  const Result r = differs ? Result{} : answer(s);
  c.value("all_inputs", r, yesNo(!differs));
  return r;
}

Result showState(Call& c) {
  const pca::SettingsSnapshot s = chip().getSettings();
  c.value("state", nameOf(STATES, s.state));
  c.value("known", settingsIn(s.shadowValidPairs), named("settings the driver knows"));
  c.value("uncertain", settingsIn(s.uncertainPairs), named("after a failed write"));
  return {};
}
Result health(Call& c) {
  const pca::SettingsSnapshot s = chip().getSettings();
  c.value("state", nameOf(STATES, s.state));
  c.value("failures", s.consecutiveFailures, named("failures in a row"));
  c.value("total_failed", s.totalFailures);
  c.value("total_ok", s.totalSuccess);
  c.value("last_ok_ms", s.lastOkMs, named("last good transfer at", 0, "ms"));
  c.value("last_error_ms", s.lastErrorMs, named("last failed transfer at", 0, "ms"));
  c.value("last_error", pca::errorName(s.lastError.code));
  c.value("last_detail", s.lastError.detail);
  return {};
}
/// What the last reads have shown, also those of other commands.
Result last(Call& c) {
  const ObservedState& seen = chip().lastObservedState();
  const auto one = [&](const char* key, pca::StatePair pair, uint16_t value) { seen.valid(pair) ? c.hexValue(key, value, 4) : c.value(key, "unknown"); };
  one("outputs", pca::PAIR_OUTPUTS, seen.registers.outputs);
  one("polarity", pca::PAIR_POLARITY, seen.registers.polarity);
  one("directions", pca::PAIR_DIRECTIONS, seen.registers.directions);
  one("inputs", pca::PAIR_INPUTS, seen.inputs);
  c.value("differ", settingsIn(seen.mismatchPairs), named("not as the driver knew"));
  c.value("read_ms", seen.observedAtMs, named("read at", 0, "ms"));
  return {};
}

// ---------------------------------------------------------------- off
template <class Switch>
Result switchOff(Call& c, Switch&& turn) {
  if (!chip().isBound()) c.hexValue("addr", app->answered, 2);
  const Status s = withDriver(turn);
  c.verified(s.ok());
  return answer(s);
}
/// All pins are inputs. Works also if the driver does not know the settings.
Status letGo(pca::PCA9555& d) {
  const Status s = d.setConfiguration(both(ALL));
  return s.ok() ? readBack(d, &pca::PCA9555::getConfiguration, ALL) : s;
}
Result release(Call& c) { return switchOff(c, letGo); }
Result safe(Call& c) {
  return switchOff(c, [](pca::PCA9555& d) {
    PortData polarity;  // it stays
    OperationResult result;
    const Status s = d.getPolarity(polarity);
    return s.ok() ? apply(d, {app->board.safeOutputs, polarity.combined(), app->board.safeDirections}, result) : s;
  });
}

// ---------------------------------------------------------------- inputs
Result read(Call& c) {
  PortData data;
  const Status s = chip().readInputs(data);
  return show(c, "inputs", s, data.combined());
}
Result readPort(Call& c) {
  uint8_t value = 0;
  const Status s = chip().readInput(port(c), value);
  return showPort(c, s, value);
}
Result readPin(Call& c) {
  bool high = false;
  const Status s = chip().readPin(pin(c), high);
  return showPin(c, "level", s, highLow(high));
}
Result readFast(Call& c) {
  PortData samples[pca::MAX_SEQUENCE_PAIRS];
  const size_t count = static_cast<size_t>(c.integer(0));
  const Result r = answer(chip().readInputSequenceBlocking(samples, count));
  if (!r.ok()) c.notRead("inputs", r);
  for (size_t i = 0; r.ok() && i < count; ++i) {
    c.hexValue("inputs", samples[i].combined(), 4, numbered());
    c.row();
  }
  return r;
}
Result readPins(Call& c) {
  ObservedState seen;
  PortData levels;
  Status s = chip().readObservedState(seen);
  if (s.ok()) s = chip().readInputs(levels);
  const Result r = answer(s);
  if (!r.ok()) c.notRead("pin", r);
  for (uint8_t i = 0; r.ok() && i < std::size(PINS); ++i) {
    const auto is = [i](uint16_t pins) { return (pins >> i & 1) != 0; };
    char text[48];
    std::snprintf(text, sizeof text, "%s %s, %s, latch %s%s", PINS[i], is(seen.registers.directions) ? "input" : "output", highLow(is(levels.combined())),
                  highLow(is(seen.registers.outputs)), is(seen.registers.polarity) ? ", inverted" : "");
    c.value("pin", text, plain());
    c.row();
  }
  return r;
}
Result clearInterrupts(Call&) { return answer(chip().clearInterrupts()); }
Result park(Call&) { return answer(chip().applyInterruptErrataWorkaround()); }

// ---------------------------------------------------------------- outputs
Result outputs(Call& c) {
  PortData data;
  const Status s = chip().readOutputs(data);
  return show(c, "outputs", s, data.combined());
}
Result outputPort(Call& c) {
  uint8_t value = 0;
  const Status s = chip().readOutput(port(c), value);
  return showPort(c, s, value);
}
Result outputPin(Call& c) {
  bool high = false;
  const Status s = chip().readOutputPin(pin(c), high);
  return showPin(c, "latch", s, highLow(high));
}
Result writeOutputs(Call& c) {
  return change(c, [&] { return chip().writeOutputs(both(word(c, 0))); });
}
Result writeOutputPort(Call& c) {
  return change(c, [&] { return chip().writeOutput(port(c), byte(c, 1)); });
}
Result writeOutputPin(Call& c) {
  return change(c, [&] { return chip().writePin(pin(c), c.choice(1) == 1); });
}
Result setOutputs(Call& c) {
  return change(c, [&] { return chip().setOutputBits(word(c, 0)); });
}
Result clearOutputs(Call& c) {
  return change(c, [&] { return chip().clearOutputBits(word(c, 0)); });
}
Result toggleOutputs(Call& c) {
  return change(c, [&] { return chip().toggleOutputBits(word(c, 0)); });
}
Result maskOutputs(Call& c) {
  return change(c, [&] { return chip().preloadOutputs(word(c, 0), word(c, 1)); });
}
Result writeFast(Call& c) {
  uint8_t bytes[2 * pca::MAX_SEQUENCE_PAIRS];
  PortData values[pca::MAX_SEQUENCE_PAIRS];
  const size_t size = c.hex(0, bytes, sizeof bytes);
  if (size % 2) return answer(Status::Error(Err::INVALID_PARAM, "Give two bytes for each step, port 0 and port 1", static_cast<int32_t>(size)));
  for (size_t i = 0; i < size; i += 2) values[i / 2] = {bytes[i], bytes[i + 1]};
  return change(c, [&] { return chip().writeOutputSequence(values, size / 2); });
}

// ---------------------------------------------------------------- directions
Result directions(Call& c) {
  PortData data;
  const Status s = chip().getConfiguration(data);
  return show(c, "directions", s, data.combined());
}
Result directionPort(Call& c) {
  uint8_t value = 0;
  const Status s = chip().getPortConfiguration(port(c), value);
  return showPort(c, s, value);
}
Result directionPin(Call& c) {
  bool input = false;
  const Status s = chip().getPinDirection(pin(c), input);
  return showPin(c, "direction", s, input ? "in" : "out");
}
Result setDirections(Call& c) {
  return change(c, [&] { return chip().setConfiguration(both(word(c, 0))); });
}
Result setDirectionPort(Call& c) {
  return change(c, [&] { return chip().setPortConfiguration(port(c), byte(c, 1)); });
}
Result setDirectionPin(Call& c) {
  return change(c, [&] { return chip().setPinDirection(pin(c), c.choice(1) == 0); });
}
Result makeInputs(Call& c) {
  return change(c, [&] { return chip().configureInputBits(word(c, 0)); });
}
Result makeOutputs(Call& c) {
  return change(c, [&] { return chip().configureOutputBits(word(c, 0)); });
}
Result drive(Call& c) {
  return change(c, [&] { return chip().configureOutputs(word(c, 0), word(c, 1)); });
}
Result allHigh(Call& c) {
  return change(c, [] { return chip().configureOutputs(ALL, ALL); });
}
Result allLow(Call& c) {
  return change(c, [] { return chip().configureOutputs(ALL, 0); });
}

// ---------------------------------------------------------------- polarity
Result polarity(Call& c) {
  PortData data;
  const Status s = chip().getPolarity(data);
  return show(c, "polarity", s, data.combined());
}
Result polarityPort(Call& c) {
  uint8_t value = 0;
  const Status s = chip().getPortPolarity(port(c), value);
  return showPort(c, s, value);
}
Result polarityPin(Call& c) {
  bool inverted = false;
  const Status s = chip().getPinPolarity(pin(c), inverted);
  return showPin(c, "inverted", s, yesNo(inverted));
}
Result setPolarity(Call& c) {
  return change(c, [&] { return chip().setPolarity(both(word(c, 0))); });
}
Result setPolarityPort(Call& c) {
  return change(c, [&] { return chip().setPortPolarity(port(c), byte(c, 1)); });
}
Result setPolarityPin(Call& c) {
  return change(c, [&] { return chip().setPinPolarity(pin(c), c.isOn(1)); });
}
Result invert(Call& c) {
  return change(c, [&] { return chip().setInvertBits(word(c, 0)); });
}
Result doNotInvert(Call& c) {
  return change(c, [&] { return chip().clearInvertBits(word(c, 0)); });
}

// ---------------------------------------------------------------- registers
Result showRegister(Call& c) {
  uint8_t value = 0;
  const Status s = chip().readRegister(byte(c, 0), value);
  return show(c, "value", s, value, 2);
}
Result showRegisters(Call& c) {
  uint8_t bytes[2] = {};
  const size_t count = static_cast<size_t>(c.integer(1));
  const Result r = answer(chip().readRegisters(byte(c, 0), bytes, count));
  if (r.ok()) c.bytes("data", bytes, count);
  else c.notRead("data", r);
  return r;
}
Result selectRegister(Call& c) { return answer(chip().selectRegister(byte(c, 0))); }
Result readOn(Call& c) {
  uint8_t bytes[2 * pca::MAX_SEQUENCE_PAIRS];
  const size_t count = static_cast<size_t>(c.integer(0));
  const Result r = answer(chip().readSelectedRegister(bytes, count));
  if (r.ok()) c.bytes("data", bytes, count);
  else c.notRead("data", r);
  return r;
}
Result writeRegister(Call& c) {
  return change(c, [&] { return chip().writeRegister(byte(c, 0), byte(c, 1)); });
}
Result writeRegisters(Call& c) {
  const uint8_t bytes[] = {byte(c, 1), byte(c, 2)};
  return change(c, [&] { return chip().writeRegisters(byte(c, 0), bytes, sizeof bytes); });
}

// ---------------------------------------------------------------- bus
Result scan(Call& c) {
  c.startJob(60000);
  Status first;
  uint32_t found = 0;
  for (uint8_t address = 0x08; address <= 0x77 && c.keepGoing(); ++address) {
    const I2cResult r = app->bus.probe(address, TRANSFER_MS);
    if (r.ok()) c.hexValue("addr", address, 2, plain()), ++found;
    else if (r.cause != I2cCause::Nack && first.ok()) first = pca9555_bus::status(r);
  }
  if (first.ok()) c.atEnd("found", found);
  return answer(first);
}
Result showAddress(Call& c) {
  c.hexValue("addr", app->selected, 2, named("selected"));
  if (chip().isBound()) c.hexValue("used", chip().getConfig().i2cAddress, 2);
  else c.value("used", "none");
  return {};
}
Result selectAddress(Call& c) {
  app->selected = byte(c, 0);
  return showAddress(c);
}
Result showPresence(Call& c, const Status& s, uint8_t address) {
  if (!s.ok()) return answer(s);
  c.hexValue("addr", address, 2, named("answers at"));
  c.value("identity", "none");  // the chip has no number of its own
  return {};
}
Result probe(Call& c) {
  const Status s = withDriver([](pca::PCA9555& d) { return d.probe(); });
  return showPresence(c, s, usedAddress());
}
Result probeAddress(Call& c) { return showPresence(c, pca9555_bus::status(app->bus.probe(byte(c, 0), TRANSFER_MS)), byte(c, 0)); }
Result busRecover(Call& c) {
  const Result r = freeBus();
  c.effect(r.ok() ? Effect::Changed : Effect::Unknown);
  c.verified(r.ok());
  return r;
}

// ---------------------------------------------------------------- whole image
RegisterImage image(const Call& c) { return {word(c, 0), word(c, 1), word(c, 2)}; }

/// result has no request number if the operation did not start.
Result showOperation(Call& c, const Status& s, const OperationResult& result) {
  const Result r = answer(s);
  if (!result.requestId) return r;
  c.value("outcome", nameOf(OUTCOMES, result.outcome));
  c.value("phase", nameOf(PHASES, result.terminalPhase), named("last step"));
  c.value("transfers", result.transactionsUsed);
  c.value("done", settingsIn(result.completedPairs));
  c.value("differ", settingsIn(result.mismatchPairs), named("other than wanted"));
  c.value("uncertain", settingsIn(result.uncertainPairs), named("after a failed write"));
  if (result.observed.valid(pca::PAIR_INPUTS)) c.hexValue("inputs", result.observed.inputs, 4);
  if (result.cleanupAttempted) c.value("park", pca::errorName(result.cleanupStatus.code));
  return r;
}
Result applyImage(Call& c) {
  OperationResult result;
  const Status s = apply(chip(), image(c), result);
  c.verified(s.ok());
  return showOperation(c, s, result);
}
Result verifyImage(Call& c) {
  OperationResult result;
  const Status s = finish(chip(), chip().startVerifyImage(++app->request, image(c), now(), OPERATION_MS), result);
  return showOperation(c, s, result);
}

// ---------------------------------------------------------------- operations by hand
/// Only "op poll" moves the operation on, "cancel" ends it.
Result byHand(Call& c, const Status& started) {
  if (!started.inProgress()) return answer(started);
  c.startJob(DAY_MS);
  while (chip().operationActive() && c.pause(20)) {
  }
  if (chip().operationActive()) (void)chip().cancelOperation(chip().activeRequestId());
  OperationResult result;
  const Status s = finish(chip(), started, result);
  c.verified(s.ok());
  return showOperation(c, s, result);
}
Result handApply(Call& c) { return byHand(c, startApply(chip(), image(c), DAY_MS)); }
Result handVerify(Call& c) { return byHand(c, chip().startVerifyImage(++app->request, image(c), now(), DAY_MS)); }
Result handRead(Call& c) { return byHand(c, chip().startReadInputs(++app->request, now(), DAY_MS)); }
Result handState(Call& c) {
  c.value("active", yesNo(chip().operationActive()));
  c.value("request", chip().activeRequestId());
  c.value("phase", nameOf(PHASES, chip().operationPhase()), named("next step"));
  c.value("result_waits", yesNo(chip().operationResultPending()));
  return {};
}
Result handPoll(Call& c) {
  uint8_t used = 0;
  const Status s = chip().pollOperation(chip().activeRequestId(), now(), byte(c, 0), used);
  c.value("transfers", used);
  c.value("phase", nameOf(PHASES, chip().operationPhase()), named("next step"));
  c.value("done", yesNo(!chip().operationActive()));
  return answer(s);
}
Result handTimeout(Call&) { return answer(chip().timeoutOperation(chip().activeRequestId())); }

// ---------------------------------------------------------------- tests
constexpr Result STOPPED = {"CANCELLED", -1, 0, ""};  // the console says why

/// Works whatever the test has left: an unknown state after an error, a chip that has restarted. "cleanup" shows the first error, also
/// if a later try has worked. If none works, the pins at least let go of the last pattern.
void putBack(Call& c, const RegisterImage& before) {
  Status first, s;
  for (int attempt = 0; attempt < 3; ++attempt) {
    OperationResult result;
    s = apply(chip(), before, result);
    if (first.ok()) first = s;
    if (s.ok()) break;
  }
  c.restored(s.ok());
  c.cleanup(answer(first));
  if (!s.ok()) c.atEnd("released", yesNo(letGo(chip()).ok()));
}
/// A test that switches pins. All settings of the chip are as before at its end, also after an error or a stop.
template <class Test>
Result withRestore(Call& c, uint32_t limitMs, Test&& test) {
  c.startJob(limitMs);
  ObservedState before;
  const Status read = learn(chip(), before), s = sameAsKnown(read, before);
  if (!s.ok()) {
    if (before.mismatchPairs) (void)chip().invalidateDeviceState();  // else the driver would know what learn() has found
    return answer(s);
  }
  if (!c.keepGoing()) return STOPPED;  // before anything has changed
  Result r = test();
  if (r.ok()) r = answer(compare());  // a chip that has restarted in the meantime did not drive its pins
  putBack(c, before.registers);
  return r;
}
/// Shows the patterns one after the other on all 16 pins. Each must be in the latches before the next one comes.
template <class Pattern>
Result showPatterns(Call& c, uint8_t count, Pattern&& pattern) {
  const uint32_t ms = static_cast<uint32_t>(c.integer(0));
  return withRestore(c, count * (ms + 3 * TRANSFER_MS) + END_MS, [&] {
    Status s;
    for (uint8_t i = 0; i < count; ++i) {
      s = i ? chip().writeOutputs(both(pattern(i))) : chip().configureOutputs(ALL, pattern(0));
      if (s.ok()) s = readBack(chip(), &pca::PCA9555::readOutputs, pattern(i));
      if (!s.ok() || !c.pause(ms)) break;
    }
    return answer(s);
  });
}
Result walk(Call& c) {
  return showPatterns(c, 16, [](uint8_t i) { return static_cast<uint16_t>(1U << i); });
}
Result sweep(Call& c) {
  return showPatterns(c, 32, [](uint8_t i) { return static_cast<uint16_t>(i < 16 ? (2U << i) - 1 : 0xFFFEU << (i - 16)); });
}
/// A sample is bad if a read fails or if a setting is not as known. So it finds a chip that has restarted.
Result stress(Call& c) {
  const uint32_t count = static_cast<uint32_t>(c.integer(0));
  Samples samples("inputs");
  c.startSamples(count * 250 + END_MS);
  for (uint32_t i = 0; i < count && c.keepGoing(); ++i) {
    PortData data;
    Status s = compare();
    if (s.ok()) s = chip().readInputs(data);
    c.sample(samples, answer(s), data.combined());
    if (samples.count() == 100) c.row(samples);
  }
  c.row(samples);
  return {};
}

/// One call, and what the chip must have afterwards.
struct Step {
  Status (*write)();
  uint16_t wanted;
};
template <size_t N>
Result runSteps(Call& c, const Step (&steps)[N], Status (pca::PCA9555::*read)(PortData&)) {
  for (const Step& step : steps) {
    if (!c.keepGoing()) return STOPPED;
    Status s = step.write();
    if (s.ok()) s = readBack(chip(), read, step.wanted);
    if (!s.ok()) return answer(s);
  }
  return {};
}
constexpr Step LATCHES[] = {
    {[] { return chip().writeOutputs({0xAA, 0x55}); }, 0x55AA},
    {[] { return chip().writeOutput(pca::Port::PORT_1, 0x0F); }, 0x0FAA},
    {[] { return chip().setOutputBits(0x0005); }, 0x0FAF},
    {[] { return chip().clearOutputBits(0x0A00); }, 0x05AF},
    {[] { return chip().toggleOutputBits(0xF000); }, 0xF5AF},
    {[] { return chip().togglePin(pca::Pin::P17); }, 0x75AF},
    {[] { return chip().writePin(pca::Pin::P00, pca::Level::LOW_LEVEL); }, 0x75AE},
    {[] { return chip().preloadOutput(pca::Pin::P17, pca::Level::HIGH_LEVEL); }, 0xF5AE},
    {[] { return chip().preloadOutputs(0x00FF, 0x0012); }, 0xF512},
    {[] { return chip().writeRegister(pca::cmd::REG_OUTPUT_PORT_0, 0x34); }, 0xF534},
    {[] { constexpr uint8_t BYTES[] = {0x78, 0x56}; return chip().writeRegisters(pca::cmd::REG_OUTPUT_PORT_0, BYTES, 2); }, 0x5678},
};
constexpr Step POLARITY[] = {
    {[] { return chip().setPolarity({0xAA, 0x55}); }, 0x55AA},
    {[] { return chip().setPortPolarity(pca::Port::PORT_0, 0xF0); }, 0x55F0},
    {[] { return chip().setPinPolarity(pca::Pin::P17, true); }, 0xD5F0},
    {[] { return chip().setInvertBits(0x000F); }, 0xD5FF},
    {[] { return chip().clearInvertBits(0xC0C0); }, 0x153F},
};
constexpr Step DIRECTIONS[] = {
    {[] { return chip().setConfiguration({0xAA, 0x55}); }, 0x55AA},
    {[] { return chip().setPortConfiguration(pca::Port::PORT_0, 0xF0); }, 0x55F0},
    {[] { return chip().setPinDirection(pca::Pin::P17, true); }, 0xD5F0},
    {[] { return chip().setDirection(pca::Pin::P16, pca::Direction::OUTPUT_MODE); }, 0x95F0},
    {[] { return chip().configureInputBits(0x000F); }, 0x95FF},
    {[] { return chip().configureOutputBits(0xC0C0); }, 0x153F},
    {[] { return chip().configureOutputs(0x0F0F, 0x0505); }, 0x1030},
};
Result testProbe(Call&) {
  const uint32_t before = chip().totalSuccess() + chip().totalFailures();
  const Status s = chip().probe();
  return answer(s.ok() && chip().totalSuccess() + chip().totalFailures() != before ? different("probe() has changed the health counters", 0) : s);
}
/// Nothing outside changes here, because all pins are inputs.
Result testLatches(Call& c) {
  const Status s = letGo(chip());
  return s.ok() ? runSteps(c, LATCHES, &pca::PCA9555::readOutputs) : answer(s);
}
Result testPolarity(Call& c) { return runSteps(c, POLARITY, &pca::PCA9555::getPolarity); }
Result testDirections(Call& c) { return runSteps(c, DIRECTIONS, &pca::PCA9555::getConfiguration); }
/// Each pin must follow its latch. A load that holds a pin at the other level is an error too.
Result testLevels(Call& c) {
  Status s = chip().configureOutputs(ALL, 0);
  for (const uint16_t inverted : {0x0000, 0xFFFF}) {
    if (s.ok()) s = chip().setPolarity(both(inverted));
    for (const uint16_t level : {0x5555, 0xAAAA, 0x0000, 0xFFFF}) {
      if (!c.keepGoing()) return STOPPED;
      uint16_t found = 0;
      if (s.ok()) s = chip().writeOutputs(both(level));
      if (s.ok()) s = chip().readInputsAndClearInterrupt(found);
      if (s.ok() && found != (level ^ inverted)) s = different("A pin does not follow its latch, detail has the pins", found ^ level ^ inverted);
    }
  }
  return answer(s);
}
constexpr struct {
  const char* name;
  Function run;
} CHECKS[] = {{"probe", testProbe}, {"latches", testLatches}, {"polarity", testPolarity}, {"directions", testDirections}, {"levels", testLevels}};

Result selftest(Call& c) {
  return withRestore(c, 30000, [&] {
    for (const auto& check : CHECKS) {
      if (!c.keepGoing()) break;
      const Result r = check.run(c);
      if (!r.ok()) {
        c.atEnd("at", check.name);
        return r;
      }
      c.value("passed", check.name, plain());
    }
    return Result{};
  });
}

// ---------------------------------------------------------------- table
constexpr const char* SWITCH = "pins that are outputs change at once, which may switch what is connected to them";
constexpr const char* DRIVE = "pins start to drive, which may switch what is connected to them";
constexpr const char* PAUSE = "pins start to drive, and they can drive high if the chip restarts between two op poll";
constexpr const char* LET_GO = "these pins let go and the other outputs get their latches again, both may switch what is connected";
constexpr const char* TEST = "all 16 pins drive low and high, which may switch what is connected to them";

constexpr Row TABLE[] = {
    HELP, VERSION.alias("ver"), STATUS(showState), RESULT, CANCEL, COLOR,

    Row("read", "", Class::Clears, "inputs", "Read all pins. Like every read of pins it clears INT", read),
    Row("read port", "<port:0..1>", Class::Clears, "inputs", "Read one port", readPort).example("read port 0"),
    Row("read pin", "<pin:0..15>", Class::Clears, "inputs", "Read one pin, 0 is P00, 8 is P10, 15 is P17", readPin).example("read pin 8"),
    Row("read fast", "<count:1..32>", Class::Clears, "inputs", "Read all pins often in one transfer", readFast).example("read fast 8"),
    Row("pins", "", Class::Clears, "inputs", "Direction, level, latch, polarity of each pin", readPins),
    Row("int clear", "", Class::Clears, "inputs", "Read all pins only to clear INT", clearInterrupts),
    Row("park", "", Class::Read, "inputs", "Send command byte 02h, so that other chips cannot clear INT", park),

    Row("out", "", Class::Read, "outputs", "Read the latches, bit 0 is P00", outputs),
    Row("out port", "<port:0..1>", Class::Read, "outputs", "Read the latches of one port", outputPort).example("out port 1"),
    Row("out pin", "<pin:0..15>", Class::Read, "outputs", "Read the latch of one pin", outputPin).example("out pin 8"),
    Row("out", "<value:0..65535>", Class::Load, "outputs", "Write all latches", writeOutputs).change(SWITCH).example("out 0x00ff confirm"),
    Row("out port", "<port:0..1> <value:0..255>", Class::Load, "outputs", "Write the latches of a port", writeOutputPort).change(SWITCH).example("out port 1 0x0f confirm"),
    Row("out pin", "<pin:0..15> <low|high>", Class::Load, "outputs", "Write the latch of one pin", writeOutputPin).change(SWITCH).example("out pin 8 high confirm"),
    Row("out set", "<mask:0..65535>", Class::Load, "outputs", "These latches high", setOutputs).change(SWITCH).example("out set 0x0100 confirm"),
    Row("out clear", "<mask:0..65535>", Class::Load, "outputs", "These latches low", clearOutputs).change(SWITCH).example("out clear 0x0100 confirm"),
    Row("out toggle", "<mask:0..65535>", Class::Load, "outputs", "Change these latches", toggleOutputs).change(SWITCH).example("out toggle 0x0100 confirm"),
    Row("out mask", "<mask:0..65535> <values:0..65535>", Class::Load, "outputs", "Write only these latches", maskOutputs).change(SWITCH).example("out mask 0x0300 0x0100 confirm"),
    Row("out fast", "<data:hex 2..64>", Class::Load, "outputs", "Port 0, port 1 and again in one transfer", writeFast).change(SWITCH).example("out fast 00ffff0000ff confirm"),

    Row("release", "", Class::Setting, "directions", "All pins are inputs, works in every state", release).off(),
    Row("safe", "", Class::Setting, "directions", "Safe state of BoardConfig.h, works in every state", safe).off(),
    Row("dir", "", Class::Read, "directions", "Read the directions, 1 is an input", directions),
    Row("dir port", "<port:0..1>", Class::Read, "directions", "Read the directions of one port", directionPort).example("dir port 1"),
    Row("dir pin", "<pin:0..15>", Class::Read, "directions", "Read the direction of one pin", directionPin).example("dir pin 8"),
    Row("dir", "<value:0..65535>", Class::Load, "directions", "Write all latches, then all directions", setDirections).change(DRIVE).example("dir 0xff00 confirm"),
    Row("dir port", "<port:0..1> <value:0..255>", Class::Load, "directions", "The same for one port", setDirectionPort).change(DRIVE).example("dir port 1 0xf0 confirm"),
    Row("dir pin", "<pin:0..15> <in|out>", Class::Load, "directions", "Latches, then one pin", setDirectionPin).change(DRIVE).example("dir pin 8 out confirm"),
    Row("dir in", "<mask:0..65535>", Class::Load, "directions", "Latches, then these pins are inputs", makeInputs).change(LET_GO).example("dir in 0x0100 confirm"),
    Row("dir out", "<mask:0..65535>", Class::Load, "directions", "Latches, then these pins are outputs", makeOutputs).change(DRIVE).example("dir out 0x0100 confirm"),
    Row("drive", "<mask:0..65535> <values:0..65535>", Class::Load, "directions", "These pins are outputs at these levels", drive).change(DRIVE).example("drive 0x0300 0x0100 confirm"),
    Row("allhigh", "", Class::Load, "directions", "All pins are outputs and high", allHigh).change(DRIVE),
    Row("alllow", "", Class::Load, "directions", "All pins are outputs and low", allLow).change(DRIVE),

    Row("pol", "", Class::Read, "polarity", "Read the polarity, 1 inverts what is read", polarity),
    Row("pol port", "<port:0..1>", Class::Read, "polarity", "Read the polarity of one port", polarityPort).example("pol port 1"),
    Row("pol pin", "<pin:0..15>", Class::Read, "polarity", "Read the polarity of one pin", polarityPin).example("pol pin 8"),
    Row("pol", "<value:0..65535>", Class::Setting, "polarity", "Write the polarity of all pins", setPolarity).example("pol 0x00ff"),
    Row("pol port", "<port:0..1> <value:0..255>", Class::Setting, "polarity", "Write the polarity of one port", setPolarityPort).example("pol port 1 0x0f"),
    Row("pol pin", "<pin:0..15> <on|off>", Class::Setting, "polarity", "Invert one pin or not", setPolarityPin).example("pol pin 8 on"),
    Row("pol set", "<mask:0..65535>", Class::Setting, "polarity", "Invert these pins too", invert).example("pol set 0x0100"),
    Row("pol clear", "<mask:0..65535>", Class::Setting, "polarity", "Do not invert these pins", doNotInvert).example("pol clear 0x0100"),

    Row("init", "", Class::Setting, "chip", "Start the driver at the address of addr, it takes the chip as it is", init).alias("begin"),
    Row("config", "", Class::Read, "chip", "Read all settings from the chip", config).alias("cfg"),
    Row("last", "", Class::Cached, "chip", "What the last reads have shown", last),
    Row("apply", "<outputs:0..65535> <polarity:0..65535> <directions:0..65535>", Class::Load, "chip", "Write all and compare", applyImage)
        .change(DRIVE).example("apply 0x00ff 0 0xff00 confirm"),
    Row("verify", "<outputs:0..65535> <polarity:0..65535> <directions:0..65535>", Class::Read, "chip", "Compare all settings", verifyImage)
        .example("verify 0xffff 0 0xffff"),
    Row("por", "", Class::Read, "chip", "Are all pins inputs as after power on?", powerOn),
    Row("invalidate", "", Class::Setting, "chip", "Tell the driver that the chip lost its settings", invalidate),
    Row("health", "", Class::Cached, "chip", "Counters and last error of the driver", health).alias("drv"),
    Row("unbind", "", Class::Setting, "chip", "Forget the chip, no transfer", unbind).alias("end"),

    Row("reg", "<reg:0..7>", Class::Clears, "registers", "Read a register, 0 and 1 clear INT", showRegister).example("reg 6"),
    Row("reg", "<reg:0..7> <count:1..2>", Class::Clears, "registers", "Read one or both registers of a pair", showRegisters).example("reg 6 2"),
    Row("reg select", "<reg:0..7>", Class::Read, "registers", "Send only this command byte", selectRegister).example("reg select 2"),
    Row("reg next", "<count:1..64>", Class::Clears, "registers", "Read from the selected register, no command byte", readOn).example("reg next 4"),
    Row("wreg", "<reg:2..5> <value:0..255>", Class::Load, "registers", "Write a latch or polarity register", writeRegister).change(SWITCH).example("wreg 2 0x55 confirm"),
    Row("wreg", "<reg:2..5> <value:0..255> <next:0..255>", Class::Load, "registers", "Write both of a pair", writeRegisters).change(SWITCH).example("wreg 2 0x55 0xaa confirm"),

    Row("scan", "", Class::Read, "bus", "Look for devices", scan),
    Row("probe", "", Class::Read, "bus", "Does the chip answer? It has no identity", probe),
    Row("probe", "<addr:0x08..0x77>", Class::Read, "bus", "Does a device answer at this address?", probeAddress).example("probe 0x20"),
    Row("addr", "", Class::Cached, "bus", "Selected address and the one in use", showAddress),
    Row("addr", "<addr:0x20..0x27>", Class::Cached, "bus", "Select the address for init", selectAddress).example("addr 0x20"),
    Row("busrecover", "", Class::Bus, "bus", "Free a stuck bus", busRecover).change("clocks go out that end the transfer of any device"),

    Row("op", "", Class::Cached, "operations", "State of the operation that op poll moves on", handState),
    Row("op apply", "<outputs:0..65535> <polarity:0..65535> <directions:0..65535>", Class::Load, "operations", "Write all, not restart-proof", handApply)
        .change(PAUSE).example("op apply 0x00ff 0 0xff00 confirm"),
    Row("op verify", "<outputs:0..65535> <polarity:0..65535> <directions:0..65535>", Class::Read, "operations", "Compare all", handVerify)
        .example("op verify 0xffff 0 0xffff"),
    Row("op read", "", Class::Clears, "operations", "Read all pins", handRead),
    Row("op poll", "<transfers:0..255>", Class::Setting, "operations", "Move it on by so many transfers", handPoll).example("op poll 1").step("op apply,op verify,op read"),
    Row("op timeout", "", Class::Setting, "operations", "End it as if its time was over", handTimeout).step("op apply,op verify,op read"),

    Row("stress", "<count:1..100000>", Class::Clears, "tests", "Read pins and settings, a changed setting is an error", stress).example("stress 1000"),
    Row("walk", "<ms:0..1000>", Class::Load, "tests", "One high pin after the other, then as before", walk).change(TEST).example("walk 100 confirm"),
    Row("sweep", "<ms:0..1000>", Class::Load, "tests", "Pins go high one by one, then low", sweep).change(TEST).example("sweep 100 confirm"),
    Row("selftest", "", Class::Load, "tests", "Latches, polarity, directions, levels", selftest).change(TEST),
};
static_assert(firstBadRow(TABLE) == -1);

const char* cleanOf(std::string_view gitStatus) { return gitStatus == "clean" ? "yes" : gitStatus == "dirty" ? "no" : "unknown"; }

}  // namespace

// ---------------------------------------------------------------- the program around it
I2cResult Pca9555Console::ReportedBus::transfer(uint8_t address, const uint8_t* tx, size_t txSize, uint8_t* rx, size_t rxSize, uint32_t limitMs) {
  const I2cResult r = owner_.board.bus.transfer(address, tx, txSize, rx, rxSize, limitMs);
  if (r.ok()) owner_.answered = address;
  const bool writes = txSize > 1;  // the first byte only selects a register
  owner_.console.effect(!writes || r.noEffect() ? Effect::None : r.ok() ? Effect::Changed : Effect::Unknown);
  (void)owner_.console.wait(0, END_MS);
  return r;
}

Pca9555Console::Pca9555Console(const Pca9555Board& mainBoard)
    : board(mainBoard),
      identity{"PCA9555", pca::VERSION, mainBoard.commit, cleanOf(mainBoard.gitStatus), "PCA9555", "none"},
      console(mainBoard.port, identity, TABLE),
      bus(*this) {
  app = this;
}
void Pca9555Console::start() { console.start(startChip); }
const Row* Pca9555Console::table(size_t& rows) {
  rows = std::size(TABLE);
  return TABLE;
}
