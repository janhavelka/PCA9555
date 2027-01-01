/// @file PCA9555.h
/// @brief Passive, framework-neutral PCA9555 16-bit I/O expander driver.
#pragma once

#include <cstddef>
#include <cstdint>

#include "PCA9555/CommandTable.h"
#include "PCA9555/Config.h"
#include "PCA9555/Status.h"
#include "PCA9555/Version.h"

namespace PCA9555 {

/// Passive binding and latest tracked-transfer health state.
enum class DriverState : uint8_t {
  UNINIT = 0,
  READY,
  DEGRADED
};

/// Physical PCA9555 8-bit port selector.
enum class Port : uint8_t { PORT_0 = 0, PORT_1 = 1 };

/// Data-sheet pin names in linear bit order from P00 through P17.
enum class Pin : uint8_t {
  P00 = 0, P01, P02, P03, P04, P05, P06, P07,
  P10, P11, P12, P13, P14, P15, P16, P17
};

/// Typed binary pin or output-latch level.
enum class Level : uint8_t { LOW_LEVEL = 0, HIGH_LEVEL = 1 };

/// Typed pin direction; PCA9555 configuration bits use the inverse encoding.
enum class Direction : uint8_t {
  INPUT_MODE = 0,
  OUTPUT_MODE = 1
};

/// Sixteen-bit mask with bit 0=P00 and bit 15=P17.
using PinMask = uint16_t;

/// Register-pair evidence bits used by ObservedState and OperationResult.
enum StatePair : uint8_t {
  PAIR_NONE = 0,
  PAIR_INPUTS = 1U << 0,
  PAIR_OUTPUTS = 1U << 1,
  PAIR_POLARITY = 1U << 2,
  PAIR_DIRECTIONS = 1U << 3,
  PAIR_ALL_WRITABLE = PAIR_OUTPUTS | PAIR_POLARITY | PAIR_DIRECTIONS,
  PAIR_ALL = PAIR_INPUTS | PAIR_ALL_WRITABLE
};

/// Two-port byte representation of one complete PCA9555 register pair.
struct PortData {
  uint8_t port0 = 0;  ///< Port 0 byte, mapped to combined bits 0 through 7.
  uint8_t port1 = 0;  ///< Port 1 byte, mapped to combined bits 8 through 15.

  /// Combine Port 0 as the low byte and Port 1 as the high byte.
  constexpr uint16_t combined() const {
    return static_cast<uint16_t>(
        static_cast<uint16_t>(port0) |
        (static_cast<uint16_t>(port1) << 8U));
  }

  /// Split a 16-bit value into low-byte Port 0 and high-byte Port 1 values.
  static constexpr PortData fromCombined(uint16_t value) {
    return PortData{static_cast<uint8_t>(value & 0xFFU),
                    static_cast<uint8_t>((value >> 8U) & 0xFFU)};
  }
};

/// Complete caller-owned writable PCA9555 state.
struct RegisterImage {
  uint16_t outputs = 0xFFFFU;   ///< Output-latch pair, high by default.
  uint16_t polarity = 0x0000U;  ///< Input polarity pair; one means inverted.
  uint16_t directions = 0xFFFFU;  ///< One means input, matching the chip.
};

/// Hardware observations. Validity is explicit and reads never change intent.
struct ObservedState {
  RegisterImage registers{};  ///< Writable register samples. Check validPairs before using a pair.
  uint16_t inputs = 0;        ///< Input samples. Check validPairs before using both ports.
  uint8_t validPairs = PAIR_NONE;  ///< Complete pairs observed in one transfer.
  uint8_t mismatchPairs = PAIR_NONE;  ///< Pairs differing from the comparison basis.
  uint8_t uncertainPairs = PAIR_NONE;  ///< Driver-wide ambiguous-write evidence.
  uint32_t observedAtMs = 0;  ///< Time of the latest observation of any pair, from pollOperation() or Config::nowMs.

  /// Return true when every bit in one requested pair mask is valid.
  constexpr bool valid(StatePair pair) const {
    const uint8_t mask = static_cast<uint8_t>(pair);
    return mask != PAIR_NONE && (validPairs & mask) == mask;
  }
};

/// Convert a typed pin to its linear bit index.
constexpr uint8_t pinIndex(Pin pin) { return static_cast<uint8_t>(pin); }
/// Return true when pin names one of the sixteen PCA9555 pins.
constexpr bool isValidPin(Pin pin) { return pinIndex(pin) < 16U; }
/// Return the bit mask for a valid pin, or zero for an invalid value.
constexpr PinMask pinMask(Pin pin) {
  return isValidPin(pin)
             ? static_cast<PinMask>(static_cast<PinMask>(1U) << pinIndex(pin))
             : static_cast<PinMask>(0U);
}
/// Return the physical port containing a valid pin.
constexpr Port portOf(Pin pin) {
  return pinIndex(pin) < 8U ? Port::PORT_0 : Port::PORT_1;
}
/// Return the bit index within the physical port containing a valid pin.
constexpr uint8_t bitOf(Pin pin) {
  return static_cast<uint8_t>(pinIndex(pin) & 0x07U);
}
/// Return true for a legal PCA9555 7-bit address.
constexpr bool isValidAddress(uint8_t address) {
  return address >= 0x20U && address <= 0x27U;
}
/// Return true when a valid pin is configured as an output in image.
constexpr bool isOutput(const RegisterImage& image, Pin pin) {
  return isValidPin(pin) && (image.directions & pinMask(pin)) == 0U;
}
/// Return the output-latch level selected for pin in image.
constexpr Level levelFor(const RegisterImage& image, Pin pin) {
  return (image.outputs & pinMask(pin)) != 0U ? Level::HIGH_LEVEL
                                              : Level::LOW_LEVEL;
}

/// Cooperative compound operation type.
enum class OperationKind : uint8_t {
  NONE = 0,
  APPLY_IMAGE,
  VERIFY_IMAGE,
  READ_INPUTS
};

/// Observable protocol phase for cooperative operations.
enum class OperationPhase : uint8_t {
  NONE = 0,
  APPLY_OUTPUTS,
  APPLY_POLARITY,
  APPLY_DIRECTIONS,
  VERIFY_OUTPUTS,
  VERIFY_POLARITY,
  VERIFY_DIRECTIONS,
  READ_INPUTS,
  POINTER_PARK,
  COMPLETE
};

/// Terminal or active cooperative-operation disposition.
enum class OperationOutcome : uint8_t {
  NONE = 0,
  ACTIVE,
  SUCCEEDED,
  FAILED,
  CANCELLED,
  TIMED_OUT,
  MISMATCH,
  INDETERMINATE
};

/// Maximum callbacks used by one complete apply-image operation.
static constexpr uint8_t MAX_APPLY_IMAGE_TRANSACTIONS = 8U;
/// Maximum callbacks used by one complete verify-image operation.
static constexpr uint8_t MAX_VERIFY_IMAGE_TRANSACTIONS = 3U;
/// Maximum callbacks used by one complete cooperative input operation.
static constexpr uint8_t MAX_READ_INPUTS_TRANSACTIONS = 2U;

/// Maximum register pairs in one writeOutputSequence() or
/// readInputSequenceBlocking() call. The chip itself has no limit.
static constexpr size_t MAX_SEQUENCE_PAIRS = 32U;

/// Exactly-once terminal evidence retained by a cooperative operation.
/// outcome and status describe the whole operation, including input read and
/// pointer cleanup. For APPLY_IMAGE, a terminal READ_INPUTS or POINTER_PARK
/// phase is reached only after all writable pairs were read back and matched.
/// Check terminalPhase as well as completedPairs and mismatchPairs because
/// successful writes set their completion bits before verification.
struct OperationResult {
  uint32_t requestId = 0;  ///< Exact caller-supplied correlation ID.
  OperationKind kind = OperationKind::NONE;  ///< Admitted operation type.
  OperationOutcome outcome = OperationOutcome::NONE;  ///< Final disposition.
  OperationPhase terminalPhase = OperationPhase::NONE;  ///< Primary terminal phase.
  Status status = Status::Ok();  ///< Primary terminal status.
  Status cleanupStatus = Status::Ok();  ///< Pointer-park result when attempted.
  WriteEffect lastWriteEffect = WriteEffect::NOT_APPLICABLE;  ///< Latest apply-write effect.
  uint8_t transactionsUsed = 0;  ///< Total callbacks consumed by the operation.
  uint8_t completedPairs = PAIR_NONE;  ///< Pairs completed by this operation.
  uint8_t shadowValidPairs = PAIR_NONE;  ///< Protocol write-shadow validity.
  uint8_t mismatchPairs = PAIR_NONE;  ///< Pairs differing from caller expectation.
  uint8_t uncertainPairs = PAIR_NONE;  ///< Pairs with ambiguous write effects.
  bool cleanupRequired = false;  ///< Pointer park remains required after result.
  bool cleanupAttempted = false;  ///< A pointer-park callback was invoked.
  bool cleanupAfterDeadline = false;  ///< Cleanup polled at/after stored deadline.
  ObservedState observed{};  ///< Observations collected by this operation.

  /// Return true only for a final, consumable outcome.
  constexpr bool terminal() const {
    return outcome != OperationOutcome::NONE &&
           outcome != OperationOutcome::ACTIVE;
  }
};

/// By-value diagnostic snapshot of binding, health, and protocol evidence.
struct SettingsSnapshot {
  DriverState state = DriverState::UNINIT;  ///< Current driver state.
  bool initialized = false;  ///< Compatibility spelling for bound state.
  uint8_t i2cAddress = 0;  ///< Bound address, or zero while unbound.
  uint32_t lastOkMs = 0;  ///< Timestamp of latest tracked success.
  uint32_t lastErrorMs = 0;  ///< Timestamp of latest tracked failure.
  Status lastError = Status::Ok();  ///< Latest tracked failure status.
  uint8_t consecutiveFailures = 0;  ///< Failures since latest tracked success.
  uint32_t totalFailures = 0;  ///< Saturating tracked failure count since the last successful bind.
  uint32_t totalSuccess = 0;  ///< Saturating tracked success count since the last successful bind.
  uint8_t shadowValidPairs = PAIR_NONE;  ///< Cached-RMW-safe writable pairs.
  uint8_t uncertainPairs = PAIR_NONE;  ///< Pairs with ambiguous write effects.
  ObservedState observed{};  ///< Latest hardware observations.
};

/// Non-owning, single-threaded and non-reentrant driver. Public I2C methods are
/// not ISR-safe. The caller owns serialization, scheduling, transaction timeout,
/// retry eligibility and policy, health policy, and bus recovery.
///
/// A synchronous call makes at most two transfers, readObservedState() three.
/// Each takes at most Config::i2cTimeoutMs plus the time by which the adapter
/// can pass its limit.
///
/// The chip has no identity register. An answer at the address does not prove
/// that it is a PCA9555.
///
/// After a restart of the chip alone all latches are high, polarity is normal
/// and all pins are inputs. The driver does not notice this by itself. Cached
/// calls then still use the old settings. A read of a setting that differs from
/// the last value written or read ends the trust in all three pairs. Settings
/// equal to the power-on values cannot show a restart. To look for one, call
/// readObservedState() or startVerifyImage(). If the application knows of a
/// restart, call invalidateDeviceState().
///
/// INT has no register. The application watches the line. A read of an input
/// port clears the interrupt of all eight pins of that port. A pin that changes
/// from output to input can cause a false interrupt, so read the inputs after
/// such a change. startApplyImage() does this itself.
///
/// Calls that write to the chip. All registers are volatile: there is no wear,
/// no write limit and no permanent function. A power cycle restores the
/// power-on values. Latches and directions can switch a load. A failed write can
/// have an unknown effect, see uncertainPairs(). Every other public call writes
/// nothing, or only the command byte of its own read.
///
/// The same call with an old value does not always undo a change: a latch also
/// changes the level that a pin drives later, and a mask call does not know which
/// pins were different before. So save ObservedState::registers of
/// readObservedState() before the change. To go back, call configureInputBits()
/// with the saved directions, then startApplyImage() with the saved registers.
/// Pins that were inputs are then released before a latch changes. If
/// configureInputBits() returns Err::SHADOW_INVALID or Err::STATE_UNCERTAIN, set
/// all pins to inputs instead: setConfiguration(PortData::fromCombined(0xFFFF)).
/// The third column names a shorter way where one is enough.
///
/// | Call | Writes | Undo |
/// | --- | --- | --- |
/// | writeOutputs(), writeOutput(), writePin(), preloadOutput(), preloadOutputs(), setOutputBits(), clearOutputBits(), toggleOutputBits(), togglePin() | Latches. Pins that are outputs change at once | writeOutputs() with the saved latches |
/// | setConfiguration(), setPortConfiguration(), configureInputBits(), setDirection(), setPinDirection() | Latches with their known value if a pin is an output, then directions | setConfiguration() with the saved directions |
/// | configureOutputs(), configureOutputBits() | Latches, then directions. The pins start to drive | Both steps above |
/// | setPolarity(), setPortPolarity(), setPinPolarity(), setInvertBits(), clearInvertBits() | Polarity. Only the values that are read change | setPolarity() with the saved polarity |
/// | writeOutputSequence() | Latches, several times in one transfer. Pins that are outputs follow each value | writeOutputs() with the saved latches |
/// | writeRegister(), writeRegisters() | One or two latch or polarity registers | writeOutputs() or setPolarity() with the saved pair |
/// | startApplyImage() | Later by pollOperation(): latches, polarity, directions | Both steps above |
/// | pollOperation() | The writes of the active operation, and the pointer park | See the start call |
/// | startVerifyImage() | Later by pollOperation(): only the command byte of its reads | Not needed |
/// | startReadInputs() | Later by pollOperation(): command byte 02h as pointer park | Not needed |
/// | readInputs(), readInputsAndClearInterrupt(), clearInterrupts(), readInput(), readPin(), readInputSequenceBlocking(), applyInterruptErrataWorkaround() | Command byte 02h as pointer park | Not needed |
/// | readRegister(), readRegisters() | Command byte 02h as pointer park after an input port | Not needed |
/// | selectRegister() | The given command byte | Not needed |
/// | probe() | Command byte 06h | Not needed |
class PCA9555 {
 public:
  /// Construct an unbound driver without performing I2C.
  PCA9555() = default;
  /// Driver instances are not copyable because they retain one operation slot.
  PCA9555(const PCA9555&) = delete;
  /// Driver instances are not copy-assignable.
  PCA9555& operator=(const PCA9555&) = delete;
  /// Driver instances are not movable because callbacks may reference stable storage.
  PCA9555(PCA9555&&) = delete;
  /// Driver instances are not move-assignable.
  PCA9555& operator=(PCA9555&&) = delete;

  /// Validate and store a passive binding with zero I2C.
  /// A failed replacement preserves the existing valid binding.
  Status bind(const Config& config);
  /// Compatibility alias for bind(); performs zero I2C.
  Status begin(const Config& config) { return bind(config); }
  /// Remove the binding with zero I2C when no pointer cleanup is owed.
  /// Ordinary active work becomes a retained cancellation result. A pending
  /// result remains exactly-once evidence; use activeRequestId() and
  /// takeOperationResult() before replacing the binding.
  Status detach();
  /// Compatibility alias for detach(); performs zero I2C.
  Status end() { return detach(); }
  /// Compatibility spelling for isBound().
  bool isInitialized() const { return _bound; }
  /// Return true when a valid Config is stored; device presence is not implied.
  bool isBound() const { return _bound; }
  /// Return the current passive binding and tracked-transfer state.
  DriverState state() const { return _driverState; }
  /// Compatibility spelling for state().
  DriverState driverState() const { return _driverState; }
  /// Return the stored binding configuration.
  const Config& getConfig() const { return _config; }

  /// Report that the chip may have lost its settings, without I2C. Call it after
  /// a power loss or brown-out of the chip, or if another bus user wrote to it.
  /// Cached updates then return Err::SHADOW_INVALID, or Err::STATE_UNCERTAIN for
  /// a pair with an ambiguous write, until the pair is written completely or a
  /// startApplyImage() or startVerifyImage() matches it. Retained observations
  /// lose their validity. Binding, health and a pending result stay. Nothing is
  /// restored: the application decides which image to apply.
  /// Returns Err::NOT_INITIALIZED when unbound and Err::BUSY during an active
  /// operation. A restart during an operation can stay unseen: call this after it.
  Status invalidateDeviceState();

  /// Perform one raw, nonzero command-byte write without changing health counters.
  /// Only an address NACK reported by the adapter maps to Err::DEVICE_NOT_FOUND.
  /// A transport unable to distinguish the failing phase may report Err::I2C_BUS.
  Status probe();
  /// Read both Configuration registers and report whether they match POR defaults.
  /// This says nothing about latches and polarity. startVerifyImage() with a
  /// default RegisterImage compares all writable registers with these defaults.
  Status checkPorDefaults(PortData& observedDirections);
  /// Read a synchronous writable-register snapshot in zero to three callbacks.
  /// Err::NOT_INITIALIZED and Err::BUSY due to an active operation leave
  /// observed unchanged and perform no I2C. A transfer failure returns a partial
  /// snapshot. Only pairs read successfully in this call are valid and can
  /// contribute to mismatchPairs. In both partial and complete snapshots,
  /// uncertainPairs is driver-wide and can include pairs outside validPairs.
  /// This can block for up to 3 * Config::i2cTimeoutMs. Use startVerifyImage()
  /// when the external owner needs transaction budgeting.
  Status readObservedState(ObservedState& observed);
  /// Return the latest retained hardware observations.
  const ObservedState& lastObservedState() const { return _observed; }

  /// Admit a bounded write-and-verify of a complete caller-owned image.
  /// Admission performs zero I2C and returns Err::IN_PROGRESS on success;
  /// timeoutMs must be 1 through INT32_MAX. The operation writes and reads back
  /// all three writable pairs, then reads both input ports and parks the command
  /// pointer. Reading both ports services pending interrupts. New edges can
  /// assert INT again. A pin that is an output now drives its new latch before
  /// the directions change. If it becomes an input, call configureInputBits()
  /// first to keep it from driving that level.
  Status startApplyImage(uint32_t requestId, const RegisterImage& image,
                         uint32_t nowMs, uint32_t timeoutMs);
  /// Admit a bounded readback comparison against a complete caller image.
  /// Admission performs zero I2C and returns Err::IN_PROGRESS on success.
  /// During a complete verification, polling selects register pairs with
  /// command bytes 0x02, 0x04 and 0x06, changing the command pointer.
  /// It skips input reads and pointer parking. A pair that matches expected is
  /// trusted again. A pair that differs only from expected, and not from the last
  /// known settings, does not end the trust in the others.
  Status startVerifyImage(uint32_t requestId, const RegisterImage& expected,
                          uint32_t nowMs, uint32_t timeoutMs);
  /// Admit an exclusive two-port input read and required pointer park.
  /// Admission performs zero I2C and returns Err::IN_PROGRESS on success.
  Status startReadInputs(uint32_t requestId, uint32_t nowMs,
                         uint32_t timeoutMs);
  /// Advance the matching operation by at most transactionBudget callbacks.
  /// Returns Err::IN_PROGRESS while work remains, otherwise the terminal status.
  /// The time limit counts from nowMs of the start call. The first poll that
  /// reaches it ends the operation. The time from the start to this poll must be
  /// at most 49.7 days (UINT32_MAX - 60000 ms). A nowMs up to 60 s older than the
  /// start counts as the start. An operation can pass its limit by the time by
  /// which the adapter passes its own, and by an owed pointer park.
  Status pollOperation(uint32_t requestId, uint32_t nowMs,
                       uint8_t transactionBudget, uint8_t& transactionsUsed);
  /// Request cooperative cancellation of the matching active operation.
  /// Returns Status::Ok() once the result is terminal, or Err::IN_PROGRESS while
  /// a required pointer park still owes one bounded pollOperation() call.
  Status cancelOperation(uint32_t requestId);
  /// Request a caller-forced cooperative timeout of the matching operation.
  /// Returns Status::Ok() once the result is terminal, or Err::IN_PROGRESS while
  /// a required pointer park still owes one bounded pollOperation() call.
  Status timeoutOperation(uint32_t requestId);
  /// Consume the matching terminal result exactly once.
  Status takeOperationResult(uint32_t requestId, OperationResult& result);
  /// Return true while a cooperative operation still owns the device.
  bool operationActive() const { return _operation.active; }
  /// Return true while an unconsumed terminal result blocks new admission.
  bool operationResultPending() const { return _operation.resultPending; }
  /// Return the active or pending request ID, or zero when the slot is empty.
  uint32_t activeRequestId() const { return _operation.requestId; }
  /// Return the current cooperative protocol phase.
  OperationPhase operationPhase() const { return _operation.phase; }

  /// Read both input ports and then perform the mandatory pointer park.
  /// This holds for all input reads: if the read fails, its error is returned and
  /// the output stays unchanged. The park is still tried unless the command was
  /// proven not sent. If both fail, the park error is in lastError(). If only the
  /// park fails, its error is returned and the output holds the value that was read.
  Status readInputs(PortData& data);
  /// Read both input ports, clear both interrupt sources, and return 16 bits.
  Status readInputsAndClearInterrupt(uint16_t& value);
  /// Read and discard both input ports, then perform the pointer park.
  Status clearInterrupts();
  /// Read one input port, then perform the pointer park.
  /// This clears the interrupt of all eight pins of the port.
  Status readInput(Port port, uint8_t& value);
  /// Read one pin's input sense, then perform the pointer park.
  /// This clears the interrupt of all eight pins of its port.
  Status readPin(Pin pin, Level& level);
  /// Boolean compatibility overload for readPin().
  Status readPin(Pin pin, bool& high);
  /// Read both input ports count times in one transfer, then park the pointer
  /// (TI SCPS131J section 8.5.2.4.2). The samples follow each other at bus speed,
  /// one pair every 18 clocks, 45 us at 400 kHz. The two ports of a pair are one
  /// byte apart. Each byte clears the interrupt of its port.
  /// count is 1 to MAX_SEQUENCE_PAIRS, otherwise Err::INVALID_PARAM. The transfer
  /// has 3 + 2 * count bytes and must fit into Config::i2cTimeoutMs. Blocks for at
  /// most two transfers. samples changes only if all pairs were read. Errors are
  /// reported as in readInputs(). lastObservedState() holds the last pair.
  Status readInputSequenceBlocking(PortData* samples, size_t count);

  /// Write the complete two-port output-latch pair in one callback.
  Status writeOutputs(const PortData& data);
  /// Write one port's output latch without adopting the other port as intent.
  Status writeOutput(Port port, uint8_t value);
  /// Write count pairs to the output latches in one transfer (TI SCPS131J section
  /// 8.5.2.4.1). Pins that are outputs follow each value at bus speed, one pair
  /// every 18 clocks, 45 us at 400 kHz. Port 1 changes one byte after port 0.
  /// count is 1 to MAX_SEQUENCE_PAIRS, otherwise Err::INVALID_PARAM. The transfer
  /// has 2 + 2 * count bytes and must fit into Config::i2cTimeoutMs. The last pair
  /// stays. After a failed transfer any of the values can be in the latches, see
  /// uncertainPairs().
  Status writeOutputSequence(const PortData* values, size_t count);
  /// Read the complete output-latch pair as observation.
  Status readOutputs(PortData& data);
  /// Read one port's output latch as observation.
  Status readOutput(Port port, uint8_t& value);
  /// Update one output-latch bit using a valid, certain output shadow.
  /// Reasserts the complete pair even when the requested level already matches.
  Status writePin(Pin pin, Level level);
  /// Boolean compatibility overload for writePin().
  Status writePin(Pin pin, bool high);
  /// Read one output-latch bit; this is not physical pin-voltage proof.
  Status readOutputPin(Pin pin, Level& level);
  /// Boolean compatibility overload for readOutputPin().
  Status readOutputPin(Pin pin, bool& high);
  /// Set one output-latch bit without changing direction.
  Status preloadOutput(Pin pin, Level level);
  /// Boolean compatibility overload for preloadOutput().
  Status preloadOutput(Pin pin, bool high);
  /// Set selected output-latch bits without changing direction.
  /// A zero mask needs no shadow and is bus-silent after normal guards.
  Status preloadOutputs(PinMask mask, PinMask values);
  /// Set selected output-latch bits using the cached output shadow.
  /// A zero mask needs no shadow and is bus-silent after normal guards.
  /// A nonzero mask reasserts the complete pair even when all bits already match.
  Status setOutputBits(PinMask mask);
  /// Clear selected output-latch bits using the cached output shadow.
  /// A zero mask needs no shadow and is bus-silent after normal guards.
  /// A nonzero mask reasserts the complete pair even when all bits already match.
  Status clearOutputBits(PinMask mask);
  /// Toggle selected output-latch bits using the cached output shadow.
  /// A zero mask needs no shadow and is bus-silent after normal guards.
  Status toggleOutputBits(PinMask mask);
  /// Toggle one output-latch bit using the cached output shadow.
  Status togglePin(Pin pin);

  /// Safely write both direction bytes, preloading latches before any output enable.
  Status setConfiguration(const PortData& data);
  /// Safely write one direction byte, preloading its latch before output enable.
  Status setPortConfiguration(Port port, uint8_t value);
  /// Read the complete direction pair as observation.
  Status getConfiguration(PortData& data);
  /// Read one port's direction byte as observation.
  Status getPortConfiguration(Port port, uint8_t& value);
  /// Preload selected latch values, then enable those pins as outputs.
  /// A zero mask needs no shadow and is bus-silent after normal guards.
  Status configureOutputs(PinMask outputMask, PinMask outputValues);
  /// Configure selected pins as inputs in at most two transfers.
  /// A zero mask needs no shadow and is bus-silent after normal guards.
  /// A nonzero mask rewrites both direction bytes even if they already match.
  /// An all-input result needs only a valid direction shadow.
  /// If any pin remains an output, a valid output shadow is also required.
  /// In that case the driver writes both latches before the directions.
  Status configureInputBits(PinMask mask);
  /// Enable selected pins as outputs after safely preloading known latches.
  /// A zero mask needs no shadow and is bus-silent after normal guards.
  Status configureOutputBits(PinMask mask);
  /// Change one pin's direction in at most two transfers.
  /// An all-input result needs only a valid direction shadow.
  /// If any pin will be an output, a valid output shadow is also required.
  /// In that case the driver writes both latches before the directions.
  Status setDirection(Pin pin, Direction direction);
  /// Change one pin's direction in at most two transfers. True selects input.
  /// An all-input result needs only a valid direction shadow.
  /// If any pin will be an output, a valid output shadow is also required.
  /// In that case the driver writes both latches before the directions.
  Status setPinDirection(Pin pin, bool input);
  /// Read one pin direction into the typed result.
  Status getPinDirection(Pin pin, Direction& direction);
  /// Boolean compatibility overload; true means input.
  Status getPinDirection(Pin pin, bool& input);

  /// Write the complete two-port input-polarity pair.
  Status setPolarity(const PortData& data);
  /// Write one port's input-polarity byte.
  Status setPortPolarity(Port port, uint8_t value);
  /// Read the complete input-polarity pair as observation.
  Status getPolarity(PortData& data);
  /// Read one port's input-polarity byte as observation.
  Status getPortPolarity(Port port, uint8_t& value);
  /// Set or clear one polarity bit using a valid, certain polarity shadow.
  /// Reasserts the complete pair even when the requested value already matches.
  Status setPinPolarity(Pin pin, bool inverted);
  /// Read one pin's input-polarity setting.
  Status getPinPolarity(Pin pin, bool& inverted);
  /// Set selected input-polarity bits using the cached polarity shadow.
  /// A zero mask needs no shadow and is bus-silent after normal guards.
  /// A nonzero mask reasserts the complete pair even when all bits already match.
  Status setInvertBits(PinMask mask);
  /// Clear selected input-polarity bits using the cached polarity shadow.
  /// A zero mask needs no shadow and is bus-silent after normal guards.
  /// A nonzero mask reasserts the complete pair even when all bits already match.
  Status clearInvertBits(PinMask mask);

  /// Read one register as observation; input reads also park the pointer.
  Status readRegister(uint8_t reg, uint8_t& value);
  /// Read one or two registers within a pair as observation.
  Status readRegisters(uint8_t startReg, uint8_t* buf, size_t len);
  /// Write one Output or Polarity register; Configuration writes are rejected.
  Status writeRegister(uint8_t reg, uint8_t value);
  /// Write one or two pair-local Output or Polarity registers.
  Status writeRegisters(uint8_t startReg, const uint8_t* buf, size_t len);

  /// Send only the command byte of a register, 0x00 to 0x07. The chip keeps it for
  /// readSelectedRegister() until the next command byte (TI SCPS131J section
  /// 8.5.2.2). Every other call that uses I2C sends its own, also probe().
  /// While an input register is selected, the interrupt erratum applies: a read of
  /// another device can clear INT. End with applyInterruptErrataWorkaround().
  /// This call itself does not need Config::i2cRead.
  Status selectRegister(uint8_t reg);
  /// Read len bytes without a command byte, 1 to 2 * MAX_SEQUENCE_PAIRS. This
  /// saves two bytes per read if the application looks at one port all the time.
  /// The chip starts at the selected register. Further bytes alternate between the
  /// two registers of the pair. After another call, a restart of the chip or a
  /// transfer of another bus user, another register answers. There is no pointer
  /// park, also not after an input register.
  /// The data sheet describes the stored register after a command byte and after a
  /// repeated START during a read (section 8.5.2.4.2), not after a read that ends
  /// with STOP. So select again if the order of the two ports matters.
  /// The driver does not know which register answers. So the values are not
  /// compared with known settings and do not appear in lastObservedState(). Use
  /// readRegisters() to look for a restart. buf changes only after success.
  /// Returns Err::UNSUPPORTED without I2C if Config::i2cRead is not set.
  Status readSelectedRegister(uint8_t* buf, size_t len);

  /// Perform only the nonzero pointer-park command for advanced diagnostics.
  Status applyInterruptErrataWorkaround();

  /// Return a by-value diagnostic snapshot without I2C.
  SettingsSnapshot getSettings() const;
  /// Store a diagnostic snapshot and return success without I2C.
  Status getSettings(SettingsSnapshot& out) const;
  /// Return the latest tracked-success timestamp.
  uint32_t lastOkMs() const { return _lastOkMs; }
  /// Return the latest tracked-failure timestamp.
  uint32_t lastErrorMs() const { return _lastErrorMs; }
  /// Return the latest tracked-failure status. After an input read whose pointer
  /// park also failed this is the park error.
  Status lastError() const { return _lastError; }
  /// Return the saturating failures-since-success count.
  uint8_t consecutiveFailures() const { return _consecutiveFailures; }
  /// Return the saturating tracked-failure count since the last successful bind.
  uint32_t totalFailures() const { return _totalFailures; }
  /// Return the saturating tracked-success count since the last successful bind.
  uint32_t totalSuccess() const { return _totalSuccess; }
  /// Return writable-pair bits safe for cached read-modify-write helpers.
  /// One readback that differs from a known value clears all of them, but not a
  /// value of readSelectedRegister().
  uint8_t shadowValidPairs() const { return _shadowValidPairs; }
  /// Return writable-pair bits with ambiguous hardware effects.
  uint8_t uncertainPairs() const { return _uncertainPairs; }

 private:
  // Native regression access for internal preconditions unreachable via the API.
  friend struct PCA9555TestAccess;

  struct OperationSlot {
    bool active = false;
    bool resultPending = false;
    bool terminalRequested = false;
    uint32_t requestId = 0;
    uint32_t startMs = 0;
    uint32_t timeoutMs = 0;
    OperationKind kind = OperationKind::NONE;
    OperationPhase phase = OperationPhase::NONE;
    OperationOutcome requestedOutcome = OperationOutcome::NONE;
    OperationPhase requestedTerminalPhase = OperationPhase::NONE;
    Status requestedStatus = Status::Ok();
    RegisterImage expected{};
    OperationResult result{};
  };

  static Status _validateBinding(const Config& config);
  Status _boundStatus() const;
  Status _shadowStatus(uint8_t pairs) const;
  uint32_t _remainingMs(uint32_t nowMs) const;
  Status _startOperation(OperationKind kind, uint32_t requestId,
                         const RegisterImage& expected, uint32_t nowMs,
                         uint32_t timeoutMs, OperationPhase firstPhase);
  Status _executeOperationTransfer(uint32_t nowMs);
  void _finishOperation(OperationOutcome outcome, const Status& status,
                        OperationPhase terminalPhase);
  Status _requestTerminal(uint32_t requestId, OperationOutcome outcome,
                          const Status& status);
  void _learnRegister(uint8_t reg, uint8_t value);
  void _recordPairObservation(uint8_t pair, uint16_t value, uint32_t nowMs);
  void _compareObserved(uint8_t pair, uint16_t expected);
  Status _readRegs(uint8_t startReg, uint8_t* buf, size_t len,
                   WriteEffect* commandEffect = nullptr);
  Status _writeRegs(uint8_t startReg, const uint8_t* buf, size_t len,
                    uint8_t affectedPair, uint16_t intended);
  Status _readInputPair(PortData& data, bool& readCompleted);
  Status _readInputRegisters(uint8_t startReg, uint8_t* buf, size_t len,
                             bool& readCompleted);
  Status _readPin(Pin pin, Level& level, bool& readCompleted);
  Status _parkPointer();
  Status _readPair(uint8_t startReg, uint16_t& value, uint32_t nowMs);
  Status _writePair(uint8_t startReg, uint16_t value);
  Status _writePort(uint8_t reg, uint8_t value, uint8_t pair,
                    uint16_t intendedCombined);
  Status _readWritablePortRegister(uint8_t baseReg, Port port, uint8_t& value);

  static Status _mapTransportResult(const TransportResult& result,
                                    size_t expectedTx, size_t expectedRx,
                                    bool registerWrite, WriteEffect& effect);
  Status _i2cWriteReadRaw(const uint8_t* txBuf, size_t txLen,
                          uint8_t* rxBuf, size_t rxLen,
                          WriteEffect& commandEffect);
  Status _i2cWriteRaw(const uint8_t* buf, size_t len,
                      WriteEffect& effect);
  Status _i2cWriteReadTracked(const uint8_t* txBuf, size_t txLen,
                              uint8_t* rxBuf, size_t rxLen,
                              WriteEffect& commandEffect);
  Status _i2cReadTracked(uint8_t* rxBuf, size_t rxLen);
  Status _i2cWriteTracked(const uint8_t* buf, size_t len,
                          WriteEffect& effect);
  Status _i2cWriteCleanupTracked(const uint8_t* buf, size_t len,
                                  WriteEffect& effect);
  Status _updateHealth(const Status& status);
  uint32_t _nowMs() const;
  void _syncObservedRegister(uint8_t reg, uint8_t value, uint32_t nowMs);
  void _invalidateShadowPair(uint8_t pair);
  void _establishShadowPair(uint8_t pair, uint16_t value);

  Config _config{};
  bool _bound = false;
  DriverState _driverState = DriverState::UNINIT;

  uint32_t _lastOkMs = 0;
  uint32_t _lastErrorMs = 0;
  Status _lastError = Status::Ok();
  uint8_t _consecutiveFailures = 0;
  uint32_t _totalFailures = 0;
  uint32_t _totalSuccess = 0;

  RegisterImage _shadow{};
  uint8_t _shadowValidPairs = PAIR_NONE;  // Trusted for cached updates.
  uint8_t _knownRegs = 0;  // Bit n: _shadow has the last value written to or read from register n.
  uint8_t _uncertainPairs = PAIR_NONE;
  ObservedState _observed{};
  WriteEffect _lastWriteEffect = WriteEffect::NOT_APPLICABLE;

  OperationSlot _operation{};
  uint32_t _callbackTimeoutMs = 0;
  bool _insideOperationTransfer = false;
};

}  // namespace PCA9555
