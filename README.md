# PCA9555 Driver Library

Framework-neutral C++17 driver for the TI PCA9555 16-bit I/O expander. The
library owns the chip register protocol. The application owns the I2C bus,
serialization, scheduling, retry policy, bus recovery, and device health
policy.

**v3.0.3** is the latest published release. This README describes the current
tree. See the Unreleased section of the [changelog](CHANGELOG.md)
for changes since that tag.

Start by binding the transport and initializing the register shadows.
Use cooperative operations to limit the number of transfers per owner cycle.
The [hardware runbook](docs/hardware_validation.md) lists the available
ESP32-S3 evidence and remaining electrical and shared-bus checks.

## Design summary

- `bind()` and its compatibility alias `begin()` validate and store callbacks.
  They perform no I2C.
- `detach()` and `end()` perform no I2C.
- `probe()` is the explicit address-response check. The PCA9555 has no identity
  register, so an ACK is not chip identity proof.
- Transport callbacks return one terminal `TransportResult` for exactly one
  physical attempt. The driver does not retry or recover the bus.
- A synchronous register transfer uses one callback. Input reads can also
  require a pointer park, and direction changes can require a latch preload.
  Each costs at most two callbacks. A full `readObservedState()` snapshot
  takes up to three callbacks. Local validation failures and empty masks use none.
- Compound apply, verify, and input-read work has one fixed cooperative
  operation slot with a caller-supplied request ID, admission time,
  whole-operation timeout, and transfer budget.
- Writable intent, observed register values, shadow validity, and uncertain
  write effects are separate state.
- Public pin, port, level, and direction arguments use typed enums.
- The core uses no Arduino, ESP-IDF, heap allocation, logging, delay, task, or
  bus-global state.

## Electrical safety

- PCA9555 outputs are push-pull. Do not use them as power drivers. Check the TI
  data sheet's per-pin and package current limits for the actual board voltage
  and load.
- After power-on reset, all pins are inputs, output latches are high, and the
  device has weak internal pull-ups. Hardware must provide a safe state during
  reset and before firmware can communicate.
- Preload output latches before changing pins from input to output. Use
  `configureOutputs()` for a synchronous update or `startApplyImage()` for a
  complete verified image.
- INT is active-low and open-drain and needs an external pull-up. Library I2C
  methods are not ISR-safe; defer service to the bus owner.
- Input sense includes configured polarity inversion. Output-latch readback is
  not proof of physical pin voltage.
- The PCA9555 has no software reset. A caller-owned recovery policy can apply
  and verify a known register image, but cannot reproduce a power cycle.

See [chip notes](docs/chip_notes.md), the
[register reference](docs/register_reference.md), and the
[hardware validation runbook](docs/hardware_validation.md).

## Installation

Pin a reviewed tag or immutable commit. To install the published release
with PlatformIO, add this entry to your environment.

```ini
lib_deps =
  https://github.com/janhavelka/PCA9555.git#v3.0.3
```

For a manual install, add `include/` to the compiler's include path and
compile `src/PCA9555.cpp` as C++17. For ESP-IDF, use the repository root as
a [component](docs/espidf.md).

## Bind and probe

The application adapter must map its transport result to the library's typed
terminal result. It must not retry, recover the bus, retain buffer pointers, or
call the same driver recursively.

```cpp
#include <PCA9555/PCA9555.h>

PCA9555::TransportResult writeOnce(
    uint8_t address, const uint8_t* data, size_t size,
    uint32_t timeoutMs, void* user);

PCA9555::TransportResult writeReadOnce(
    uint8_t address, const uint8_t* tx, size_t txSize,
    uint8_t* rx, size_t rxSize, uint32_t timeoutMs, void* user);

PCA9555::PCA9555 device;
PCA9555::Status bindAndProbe(void* bus) {
  PCA9555::Config config;
  config.i2cWrite = writeOnce;
  config.i2cWriteRead = writeReadOnce;
  config.i2cUser = bus;
  config.i2cAddress = 0x20;
  config.i2cTimeoutMs = 20;

  const auto status = device.bind(config);
  if (!status.ok()) return status;
  return device.probe();
}
```

Supply the two callbacks and keep their context valid throughout the binding.
A rejected `bind()` preserves the old binding. A failed `probe()` leaves the
new binding in place for diagnostics.

`probe()` sends one command byte (`0x06`) without updating health. It returns
`DEVICE_NOT_FOUND` only when the adapter reports a proven address NACK. On the
pinned Arduino-ESP32 3.3.11 with ESP-IDF 5.5.5, an absent device can produce
Wire result 4 on this nonempty write. A bus error alone cannot establish
absence. The commands `probe 0x20` and `scan` of the examples send only the
address, and there a missing answer is a proof.

Return `TransportResult::Ok(txBytes, rxBytes)` with exact byte counts.
The driver rejects a short success. On failure, include the counts known
at the device boundary and report `WriteEffect` conservatively.

- On a register write, use `NOT_ATTEMPTED` only if no register data was accepted.
- On a write-read, the relevant phase is the command byte. Report
  `NOT_ATTEMPTED` for proven rejection, `COMMITTED` for proven acceptance,
  or `MAY_HAVE_COMMITTED` if acceptance is unknown.

The adapter must enforce the timeout supplied to each callback. Configure
`Config::i2cTimeoutMs` from 1 to 1000 ms (default 50). Binding leaves bus
settings unchanged.

## Error handling

Every fallible API returns `Status`. The driver never logs, throws, retries, or
turns a failed callback into success. `Status::msg` always points to static
storage; `Status::detail` carries error-specific numeric evidence.

| Status | Meaning and caller action |
| --- | --- |
| `INVALID_CONFIG`, `INVALID_PARAM`, `NOT_INITIALIZED` | Local validation or binding failure. No callback is invoked. |
| `BUSY` | Another operation owns the device, a result is pending, or the request ID does not match. Inspect `BusyDetail`; do not bypass ownership. |
| `DEVICE_NOT_FOUND` | Explicit `probe()` received an address NACK. This is address-response evidence, not chip identity. |
| `I2C_NACK_ADDR`, `I2C_NACK_DATA`, `I2C_TIMEOUT`, `I2C_BUS`, `I2C_ERROR` | One transport callback failed. The adapter detail is retained and health is updated for tracked calls. |
| `TIMEOUT` | The caller-owned cooperative operation deadline expired or the caller explicitly requested timeout. It is distinct from one callback timing out. |
| `SHADOW_INVALID`, `STATE_UNCERTAIN` | Cached read-modify-write is unsafe: the settings of the chip are not known. Verify or apply a complete caller-owned image before continuing. |
| `VERIFY_MISMATCH` | Readback did not match the complete expected image. Inspect `OperationResult::mismatchPairs`. |
| `CONFIG_REG_MISMATCH` | `checkPorDefaults()` read Configuration registers that are not `0xFF/0xFF`. `Status::detail` carries the observed 16-bit value. |
| `UNSUPPORTED` | A raw `writeRegister()`/`writeRegisters()` targeted a Configuration register. Use the named direction APIs so latches are preloaded first. |
| `IN_PROGRESS`, `NO_RESULT`, `CANCELLED` | Cooperative lifecycle evidence; keep the exact request ID and consume each terminal result once. `IN_PROGRESS` is also the success reply of `startApplyImage()`/`startVerifyImage()`/`startReadInputs()` admission. |

A synchronous input read can return an error after receiving valid data
if the pointer park fails. If both transfers fail, the read error is returned
and `lastError()` holds the park error. Use the cooperative result to distinguish these cases explicitly.
Check `result.observed.valid(PAIR_INPUTS)` and the cleanup fields.

`readObservedState()` leaves the caller's sample unchanged on an unbound or
busy rejection. A transfer failure returns the partial sample from this call.
Check `validPairs` before using it.

## Typed synchronous APIs

A fresh `bind()` leaves the protocol shadow empty. Each cached update needs a
valid, certain shadow for the pairs it uses. For example, `writePin()` needs
only the output latch pair.

| Update | Required shadow |
| --- | --- |
| `writePin()`, `togglePin()`, `preloadOutput()` and partial `preloadOutputs()` | Outputs |
| `setOutputBits()`, `clearOutputBits()`, `toggleOutputBits()` | Outputs |
| `configureInputBits()` | Directions, plus outputs if any pin remains an output |
| `configureOutputs()`, `configureOutputBits()` | Outputs and directions |
| `setDirection()`, `setPinDirection()` | Directions, plus outputs if any pin will be an output |
| `setConfiguration()`, `setPortConfiguration()` | Outputs if any requested pin is an output, none for all inputs |
| `setPinPolarity()`, `setInvertBits()`, `clearInvertBits()` | Polarity |

An empty mask checks binding and cooperative ownership, then returns without
requiring a shadow or using I2C. A full `preloadOutputs(0xFFFF, values)`
supplies the entire latch pair and needs no prior shadow. The following
example initializes all three pairs before enabling a pin.

```cpp
using namespace PCA9555;

// Cold start assumes all pins are inputs after power-on reset.
// These three complete pair writes establish the whole writable shadow.
Status status = device.preloadOutputs(0xFFFF, 0xFFFF);              // latches high
if (status.ok()) status = device.setPolarity(PortData::fromCombined(0x0000));
if (status.ok()) status = device.setConfiguration(PortData::fromCombined(0xFFFF));

// The per-pin helpers work from here on.
if (status.ok()) status = device.preloadOutput(Pin::P03, Level::LOW_LEVEL);
if (status.ok()) status = device.setDirection(Pin::P03, Direction::OUTPUT_MODE);
if (status.ok()) status = device.writePin(Pin::P03, Level::HIGH_LEVEL);

Level sense = Level::LOW_LEVEL;
if (status.ok()) status = device.readPin(Pin::P10, sense);

PortData outputs{};
if (status.ok()) status = device.readOutputs(outputs);
if (!status.ok()) {
  // Caller handles the exact error; the driver does not retry.
}
```

Use `startApplyImage()` to write and verify a complete caller-owned image
cooperatively. If the device may already hold that image, poll an operation
started with `startVerifyImage()` to establish each matching pair as it is
read back. An ordinary read that differs from the last known value ends the
trust in all three pairs. Reads never adopt device values as caller intent.

The `Pin` names match the data sheet: `P00` through `P07`, then `P10` through
`P17`. A `PinMask` uses bit 0 for P00 and bit 15 for P17. Helpers such as
`pinMask()`, `portOf()`, `bitOf()`, `isOutput()`, and `levelFor()` keep mapping
logic out of application code.

## Cooperative operations

The driver has one operation slot. The owner supplies a nonzero request ID
and a monotonic millisecond timestamp. A successful start returns
`IN_PROGRESS` without doing I2C. Only schedule polls for an admitted request.

```cpp
// Call once, then retain the request ID if admission succeeded.
PCA9555::Status startApply(uint32_t id, uint32_t nowMs) {
  const PCA9555::RegisterImage target{0xFFFF, 0x0000, 0xFFFF};
  return device.startApplyImage(id, target, nowMs, 100);
}

// Call once per owner cycle with a fresh timestamp. Budget one callback.
PCA9555::Status pollApply(uint32_t id, uint32_t nowMs,
                          PCA9555::OperationResult& result) {
  uint8_t used = 0;
  const auto status = device.pollOperation(id, nowMs, 1, used);
  if (status.inProgress() || !device.operationResultPending()) return status;

  const auto taken = device.takeOperationResult(id, result);
  return taken.ok() ? result.status : taken;
}
```

While `pollApply()` returns `IN_PROGRESS`, keep the request scheduled. Once
the owner takes its result, inspect it even on failure. A successful take
confirms delivery. The operation itself can still have failed.

### Fixed transfer bounds

| Operation | Maximum callbacks | Phases |
| --- | ---: | --- |
| `startApplyImage()` | 8 | write outputs, polarity, directions; verify all three; read inputs; pointer park |
| `startVerifyImage()` | 3 | read and compare outputs, polarity, directions |
| `startReadInputs()` | 2 | read both input ports; pointer park |

These bounds are exposed as `MAX_APPLY_IMAGE_TRANSACTIONS`,
`MAX_VERIFY_IMAGE_TRANSACTIONS`, and `MAX_READ_INPUTS_TRANSACTIONS`. The final
pointer-park transfer after a completed input read, or after a failed receive
whose command may have reached the chip, is mandatory and cannot be disabled.

Set the whole-operation timeout to 1 through `INT32_MAX` milliseconds.
It counts from the time given to the start call. The first poll that reaches
it ends the operation, if this poll comes at most 49.7 days after the start.
A poll time up to 60 s older than the start counts as the start.
Each poll checks the limit once at entry. It divides the
remaining allowance among the callbacks it can issue, with a minimum of
1 ms each and a maximum of `Config::i2cTimeoutMs`. A zero budget performs
no transfer. An owed pointer park can run after the deadline with the full
configured callback timeout. An operation can also pass its limit by the time
by which the adapter passes the timeout of one callback.

Cancellation and caller-forced timeout are cooperative. If an input read
completed, or its command phase may have reached the chip before the receive
failed, pointer-park cleanup remains required and gets one bounded attempt
before the terminal result becomes available. The original read failure stays
the primary result; cleanup outcome is reported separately in
`OperationResult`. `cleanupAfterDeadline` is set only when that cleanup is
polled at or after the stored operation deadline; an explicit earlier
`timeoutOperation()` request does not set it.

`OperationResult::outcome` and `status` describe the entire operation. If an
apply fails, the terminal result still proves the writable image was read
back and matched when all four conditions hold.

- `kind == APPLY_IMAGE`
- `terminalPhase` is `READ_INPUTS` or `POINTER_PARK`
- `(completedPairs & PAIR_ALL_WRITABLE) == PAIR_ALL_WRITABLE`
- `mismatchPairs == PAIR_NONE`

Check the phase because writes set the completion bits before readback.
Even failure on the first verification read can leave all writable bits set
and no mismatch recorded. A later input or park error still requires attention.
Inspect `status`, `cleanupAttempted`, `cleanupStatus` and `cleanupRequired` before
deciding how to proceed.

A terminal result remains pending until taken exactly once. While work is
active or a result is pending, new operation admission and binding replacement
return `Err::BUSY` with a stable `BusyDetail`. A wrong request ID cannot consume
or advance another request. While an operation is active, other public I2C
methods return `Err::BUSY` without invoking a callback, so no synchronous call
can interleave between its phases.

`detach()`/`end()` never perform I2C. Detaching during ordinary active work
cancels it and retains the terminal result for one take. The retained request ID
remains available through `activeRequestId()`, so a replacement owner can take
the result before rebinding. If an input transaction already owes pointer-park
cleanup, detach returns `Err::BUSY` and keeps the binding so the caller can give
that cleanup its bounded poll.

## Register state and write ambiguity

`RegisterImage` is caller-owned desired state. The driver's internal shadow is
protocol state established per pair by a complete, certain write or matching
readback during explicit apply or verify. `ObservedState` is
readback evidence and never becomes caller intent implicitly.

| Evidence | Interpretation |
| --- | --- |
| `ObservedState::validPairs` | Complete pairs sampled in one transfer per pair. A later scalar observation clears the corresponding validity bit. |
| `shadowValidPairs()` | Writable pairs available for cached updates. |
| `lastObservedState().mismatchPairs` | Contradictions with a valid protocol shadow. |
| `OperationResult::mismatchPairs` | Differences from the caller's expected image. The hardware can still match an earlier shadow. |
| `uncertainPairs()` | Driver-wide ambiguous write effects. Snapshot uncertainty can include pairs outside that sample's `validPairs`. |
| `WriteEffect` | Evidence about the transmit phase of a single callback. It cannot establish complete-image verification. |

When a write may have committed, the affected shadow is invalidated before a
later cached update can overwrite unrelated bits. Use `startVerifyImage()` to
reconcile pairs whose readback matches a complete known expectation, or
`startApplyImage()` to write and verify a complete safe image. The library does
not select that image or retry it.

The [register reference](docs/register_reference.md) explains how raw access
affects the shadow, which registers are writable and how odd addresses wrap.

## Restart of the chip

After a restart of the chip alone all latches are high, polarity is normal and
all pins are inputs. The driver does not notice this by itself, and the chip has
no flag for it. Until someone finds out, cached updates use the old settings:
`writePin()` changes a latch of a pin that no longer drives, and a direction
update enables the other outputs again, with their known latches.

- If the application knows of a restart or brown-out, call
  `invalidateDeviceState()`. It uses no I2C. Cached updates then answer
  `SHADOW_INVALID`, or `STATE_UNCERTAIN` after an ambiguous write, until an image
  was applied or verified. Nothing is restored by itself.
- To look for a restart, call `readObservedState()` or run `startVerifyImage()`.
  One setting that differs from its last known value ends the trust in all pairs.
- A restart between the two writes of one direction update stays unseen: the pins
  then drive the high power-on latches until the latches are written again.
- Settings equal to the power-on values prove nothing. `startVerifyImage()` with a
  default `RegisterImage` checks whether all writable registers hold these values.

## Health and ownership

`DriverState` has exactly three states:

- `UNINIT`: no valid binding;
- `READY`: bound, with no tracked failure since the latest tracked success;
- `DEGRADED`: bound, with a tracked transport failure since the latest tracked
  success.

A successful bind resets the counters. Tracked failures increment them even
when a later cleanup succeeds. A successful pointer park leaves health
unchanged. A failed park counts as a failure. The diagnostic `probe()` never
updates health. The caller decides when to retry or recover the bus.

Set `Config::nowMs` for health and synchronous observation timestamps.
Without that hook they are zero. Cooperative observations use the timestamp
passed to `pollOperation()`. Use the same time base for both.

Pin and nonzero mask updates reassert each required register pair even
when unchanged. When updating directions, these helpers write both latches
first if any pin will be an output. Each transfer counts separately
in the health counters. These counters never suppress a requested transfer.

The class is non-copyable, non-movable, single-threaded, non-reentrant, and not
ISR-safe. Keep it in stable storage and serialize every call through one owner.

## Interrupt errata

INT has no register, so the driver cannot report it. Watch the line in the
application and read the port to clear it. A read of one pin or one port clears
the interrupt of all eight pins of that port. A pin that changes from output to
input can cause a false interrupt. Call `clearInterrupts()` or `readInputs()`
after such a change. `startApplyImage()` already ends with this read.

Use `readInputs()` or `startReadInputs()` to service both ports.
Keep the bus exclusive from the input read through the pointer park,
including between polls. A scalar read services only the selected port.
If the park fails, the pointer can still be unsafe. Follow the
[interrupt and errata notes](docs/register_reference.md)
before allowing another target read.

## Chip Functions

Sections of TI SCPS131J and the calls for them. The header table at the
`PCA9555` class lists all calls that write. `tools/check_driver_tables.py`
compares both tables with the code.

| Section | Chip function | Calls |
| --- | --- | --- |
| §8.3.1 | Power-on reset | No call: the chip has no reset command. Only its supply can restart it, then see `invalidateDeviceState()`. |
| §8.3.1 | Power-on values | `checkPorDefaults()` for the directions, `startVerifyImage()` with a default `RegisterImage` for all |
| §8.3.2 | Pin as input or output | `setDirection()`, `setPinDirection()`, `configureOutputs()`, `configureInputBits()`, `configureOutputBits()`, `setPortConfiguration()`, `startApplyImage()` |
| §8.4.1 | Interrupt output INT | No call: INT has no register. The application watches the line. |
| §8.4.1 | Clear an interrupt by reading the port | `clearInterrupts()`, `readInputsAndClearInterrupt()`, `readInputs()`, `readInput()`, `readPin()`, `startReadInputs()` |
| §8.4.1.1 | Interrupt erratum, command byte other than 00h after a read | `applyInterruptErrataWorkaround()`, done by every input read except `readSelectedRegister()` |
| §8.5.1 | General call | No call: the chip does not answer it. |
| §8.5.2.1 | Eight addresses | `bind()`, `begin()`, `isValidAddress()` |
| §8.5.2.2 | Command byte for eight registers | `readRegister()`, `writeRegister()` |
| §8.5.2.2 | Read without a command byte, with the optional `i2cRead` callback | `selectRegister()`, `readSelectedRegister()` |
| §8.5.2.3 | Input port registers | `readInputs()`, `readInput()`, `readPin()`, `startReadInputs()` |
| §8.5.2.3 | Output port registers | `writeOutputs()`, `writeOutput()`, `writePin()`, `setOutputBits()`, `clearOutputBits()`, `toggleOutputBits()`, `togglePin()`, `preloadOutputs()`, `readOutputs()`, `readOutput()`, `readOutputPin()` |
| §8.5.2.3 | Polarity inversion registers | `setPolarity()`, `setPortPolarity()`, `setPinPolarity()`, `setInvertBits()`, `clearInvertBits()`, `getPolarity()`, `getPortPolarity()`, `getPinPolarity()` |
| §8.5.2.3 | Configuration registers | `setConfiguration()`, `setPortConfiguration()`, `getConfiguration()`, `getPortConfiguration()`, `getPinDirection()` |
| §8.5.2.4 | Register pairs, also from the odd register | `readRegisters()`, `writeRegisters()` |
| §8.5.2.4.1 | Many data bytes in one write, for output patterns | `writeOutputSequence()` |
| §8.5.2.4.2 | Many data bytes in one read, for input samples | `readInputSequenceBlocking()` |

## Migration from 2.x

Version 3.0.0 is a breaking release:

- transport callbacks return `TransportResult`, not `Status`;
- `bind()`/`begin()` and `detach()`/`end()` are passive and return `Status`;
- presence and POR-default checks are explicit `probe()` and
  `checkPorDefaults()` calls;
- `DriverState::OFFLINE` is removed from the state machine; its error value is
  reserved only for source compatibility and v3 never gates I2C;
- lock hooks, offline thresholds, implicit reset-default checks, and cached
  desired configuration were removed from `Config`;
- typed `Pin`, `Port`, `Level`, and `Direction` values are the canonical API;
  narrow bool compatibility overloads remain where they preserve the same
  validation and hardware behavior;
- apply, verify, and input-read compounds use exact-ID cooperative operations;
- the v2 job scheduler, `tick()`, `recover()`, duplicate unlocked errata alias,
  last-job/input accessors, and ambiguous `isOnline()` helper were removed.
  Use the exact-ID operation API, returned input/result evidence, `isBound()`,
  explicit diagnostics, and caller-owned recovery policy;
- there is no rare-operation, maintenance, NVM, or calibration API because the
  PCA9555 has none of those chip functions.

## Examples

Both examples are the same diagnostic console, for
[Arduino](https://github.com/janhavelka/PCA9555/blob/main/examples/01_basic_bringup_cli/main.cpp)
and for [ESP-IDF](https://github.com/janhavelka/PCA9555/blob/main/examples/espidf_basic/main/main.cpp).
The [examples guide](https://github.com/janhavelka/PCA9555/blob/main/examples/README.md)
says how to start it and shows a first session. Pins, address and the safe state
of your board stand in `examples/common/BoardConfig.h`.

The console is a diagnostic tool, not a production bus manager. It owns the bus
alone. The start frees the bus, shows the settings of the chip and writes nothing.

Commands that can switch something outside need the last word `confirm`.
`release` makes all pins inputs, never asks and works in every state. `wreg`
writes only latches and polarity (registers 2 to 5). For the directions use the
`dir` commands, which write the latches first.

### Console commands

`help` shows this list. The word in brackets is the class: `read`, `cached` and
`clears` change nothing, `clears` also clears INT.

<!-- commands -->
```text
[console]
  help [group|command]             - [cached] List commands or explain one
  version                          - [cached] Library, commit, framework, board
  status                           - [cached] Last known state of driver and job
  result                           - [cached] End of the last command that was not cached
  cancel                           - [cached] Stop the running job
  color <on|off>                   - [cached] Colour of the text for people
[inputs]
  read                             - [clears] Read all pins. Like every read of pins it clears INT
  read port <port:0..1>            - [clears] Read one port
  read pin <pin:0..15>             - [clears] Read one pin, 0 is P00, 8 is P10, 15 is P17
  read fast <count:1..32>          - [clears] Read all pins often in one transfer
  pins                             - [clears] Direction, level, latch, polarity of each pin
  int clear                        - [clears] Read all pins only to clear INT
  park                             - [read] Send command byte 02h, so that other chips cannot clear INT
[outputs]
  out                              - [read] Read the latches, bit 0 is P00
  out port <port:0..1>             - [read] Read the latches of one port
  out pin <pin:0..15>              - [read] Read the latch of one pin
  out <value:0..65535> confirm     - [load] Write all latches
  out port <port:0..1> <value:0..255> confirm - [load] Write the latches of a port
  out pin <pin:0..15> <low|high> confirm - [load] Write the latch of one pin
  out set <mask:0..65535> confirm  - [load] These latches high
  out clear <mask:0..65535> confirm - [load] These latches low
  out toggle <mask:0..65535> confirm - [load] Change these latches
  out mask <mask:0..65535> <values:0..65535> confirm - [load] Write only these latches
  out fast <data:hex 2..64> confirm - [load] Port 0, port 1 and again in one transfer
[directions]
  release                          - [setting] All pins are inputs, works in every state
  safe                             - [setting] Safe state of BoardConfig.h, works in every state
  dir                              - [read] Read the directions, 1 is an input
  dir port <port:0..1>             - [read] Read the directions of one port
  dir pin <pin:0..15>              - [read] Read the direction of one pin
  dir <value:0..65535> confirm     - [load] Write all latches, then all directions
  dir port <port:0..1> <value:0..255> confirm - [load] The same for one port
  dir pin <pin:0..15> <in|out> confirm - [load] Latches, then one pin
  dir in <mask:0..65535> confirm   - [load] Latches, then these pins are inputs
  dir out <mask:0..65535> confirm  - [load] Latches, then these pins are outputs
  drive <mask:0..65535> <values:0..65535> confirm - [load] These pins are outputs at these levels
  allhigh confirm                  - [load] All pins are outputs and high
  alllow confirm                   - [load] All pins are outputs and low
[polarity]
  pol                              - [read] Read the polarity, 1 inverts what is read
  pol port <port:0..1>             - [read] Read the polarity of one port
  pol pin <pin:0..15>              - [read] Read the polarity of one pin
  pol <value:0..65535>             - [setting] Write the polarity of all pins
  pol port <port:0..1> <value:0..255> - [setting] Write the polarity of one port
  pol pin <pin:0..15> <on|off>     - [setting] Invert one pin or not
  pol set <mask:0..65535>          - [setting] Invert these pins too
  pol clear <mask:0..65535>        - [setting] Do not invert these pins
[chip]
  init                             - [setting] Start the driver at the address of addr, it takes the chip as it is
  config                           - [read] Read all settings from the chip
  last                             - [cached] What the last reads have shown
  apply <outputs:0..65535> <polarity:0..65535> <directions:0..65535> confirm - [load] Write all and compare
  verify <outputs:0..65535> <polarity:0..65535> <directions:0..65535> - [read] Compare all settings
  por                              - [read] Are all pins inputs as after power on?
  invalidate                       - [setting] Tell the driver that the chip lost its settings
  health                           - [cached] Counters and last error of the driver
  unbind                           - [setting] Forget the chip, no transfer
[registers]
  reg <reg:0..7>                   - [clears] Read a register, 0 and 1 clear INT
  reg <reg:0..7> <count:1..2>      - [clears] Read one or both registers of a pair
  reg select <reg:0..7>            - [read] Send only this command byte
  reg next <count:1..64>           - [clears] Read from the selected register, no command byte
  wreg <reg:2..5> <value:0..255> confirm - [load] Write a latch or polarity register
  wreg <reg:2..5> <value:0..255> <next:0..255> confirm - [load] Write both of a pair
[bus]
  scan                             - [read] Look for devices
  probe                            - [read] Does the chip answer? It has no identity
  probe <addr:0x08..0x77>          - [read] Does a device answer at this address?
  addr                             - [cached] Selected address and the one in use
  addr <addr:0x20..0x27>           - [cached] Select the address for init
  busrecover confirm               - [bus] Free a stuck bus
[operations]
  op                               - [cached] State of the operation that op poll moves on
  op apply <outputs:0..65535> <polarity:0..65535> <directions:0..65535> confirm - [load] Write all, not restart-proof
  op verify <outputs:0..65535> <polarity:0..65535> <directions:0..65535> - [read] Compare all
  op read                          - [clears] Read all pins
  op poll <transfers:0..255>       - [setting] Move it on by so many transfers
  op timeout                       - [setting] End it as if its time was over
[tests]
  stress <count:1..100000>         - [clears] Read pins and settings, a changed setting is an error
  walk <ms:0..1000> confirm        - [load] One high pin after the other, then as before
  sweep <ms:0..1000> confirm       - [load] Pins go high one by one, then low
  selftest confirm                 - [load] Latches, polarity, directions, levels
```

## Documentation

See the [documentation index](https://github.com/janhavelka/PCA9555/blob/main/docs/README.md) for chip references and the
[contributor guide](CONTRIBUTING.md) for build and test commands. Run
`doxygen Doxyfile` from the repository root to generate the API reference at
`docs/doxygen/html/index.html`. The generated HTML stays outside the package.

## License

MIT. See `LICENSE`.
