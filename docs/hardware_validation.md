# Hardware Validation

The serial runner targets the Arduino ESP32-S3 example. Keep generated
summaries and any separate captures under `hil_logs/`, which Git ignores.
An I2C ACK proves address response only. The PCA9555 has no chip-ID register.

## Evidence On Record

The [July 2026 reports](https://github.com/janhavelka/PCA9555/tree/v3.0.1/docs/reports)
summarize the following Arduino ESP32-S3 runs. Both carried the verdict
`OPERATOR_REVIEW_REQUIRED`. They predate v3.0.3 and provide no electrical,
analyzer, reset or shared-bus evidence. Neither ESP32-S2 nor native ESP-IDF
has runtime qualification on record.

| Date | Target | Result |
| --- | --- | --- |
| 2026-07-31 | COM4, v3.0.1 release candidate, pioarduino `55.03.311` (Arduino-ESP32 `3.3.11`, ESP-IDF `v5.5.5`), `0x20`, 400 kHz, SDA GPIO8 / SCL GPIO9 | 46/46 automated results (45 serial commands and one state comparison). The 22 bus-silent CLI guard cases left reported health and settings unchanged. The extended plan passed 72/72 commands including all four odd-start pair reads, eight scalar register reads, a 32/32 sweep, a 16/16 walking-one test and 24 complete-image recoveries. |
| 2026-07-22 | COM7 | One device-side input-read and pointer-park stress command completed 15,000,000 operations in about 73 minutes with zero reported failures. |

The COM4 session ended `READY` with 2,604 tracked successes and zero failures.
Those counters included successful pointer parks. Since v3.0.3 a successful
park leaves health unchanged. Compare counts only under matching rules.

## Known Constraint

The June 2026 v2-era ESP32-S3 run used native USB CDC. Opening the port reset the
target, and long sessions also timed out, so the run did not prove continuous
firmware uptime. Use a non-resetting UART or another stable command channel for
the strongest uptime evidence. The runner keeps one serial session open by
default and correlates each known response with command-specific evidence so a
delayed prompt cannot be mistaken for the next command. Opening the native USB
CDC port can still reset some boards; do not reopen it during an uptime claim.
The runner sets DTR/RTS before opening the port. Start with an empty CLI line.
The leading newline can submit pending input. The following `health` command
establishes fresh framing without issuing I2C transfers.

## Run A Target

Before driving pins, record the commit, board and framework, serial channel,
PCA9555 marking and address straps, supply voltage, I2C speed, pull-ups, INT
wiring, fixture, and current limits. Do not externally drive a pin configured
as an output. The PCA9555 has no software reset; POR testing requires a real
power cycle.

Check bus ownership before powering the board. On ESP32 the Arduino example
pulses SCL, generates a STOP, initializes Wire, scans the bus and probes the
configured address at startup. Use a fixture where that sequence is safe.
Check pins in `examples/common/BoardConfig.h` and the address in `setup()`.
The runner's `--address` sets the expected scan result and report label.
It cannot change the firmware address.

Build and flash the ESP32-S3 example separately. For Windows use the
following commands. On other platforms substitute `python -m platformio`
for `.\scripts\pio.cmd`.

```text
.\scripts\pio.cmd run -e esp32s3dev -t upload
python -m pip install pyserial
```

Replace `<PORT>` with the actual serial port. The default commands leave
output settings alone. Input reads can acknowledge interrupts and change
the register pointer.

```text
python tools/run_i2c_hil.py --port <PORT> --baud 115200 --address 0x20
```

- `--dry-run` records the command plan without opening the port or exercising
  benchmark and soak loops. `--parser-self-test` tests host classification.
- `--include-output-tests` permits writes on a safe fixture. Mutating CLI
  commands still require `confirm`.
- `--include-soak` enables `stress 1000`. Use `--soak-duration-s` for a timed run.
- `--include-fault-tests` enables the built-in bus-silent CLI guard checks
  for invalid arguments, unknown commands and missing confirmations. The
  runner compares reported health and settings before and after the block.
  Physical I2C, wiring, timeout and power faults require separate tests.
- `--commands` replaces the built-in command plan, including the guard block
  and its state comparison. Declare any required recovery explicitly in
  JSON command objects.
- `--timeout-s` sets a minimum for the command and its recovery. The runner
  preserves longer command-specific bounds.

### Completion and fixture recovery

For a command with recovery metadata, the runner requests the configured
recovery once, immediately after the command completes. This includes benchmark
warmups, measured samples and soak steps, even when the primary command
reports an error or reaches the failure limit. The built-in `recover confirm`
applies the example fixture image (latches high, normal polarity, all inputs).
It does not restore arbitrary prior settings. Check the image against your
fixture before opting in.

- Supply one CLI command per entry. Line breaks, NUL, backspace and DEL can
  change what the CLI executes, so the runner rejects the whole step before
  sending either command. A confirmation preview does not automatically add
  a recovery write. JSON plans can explicitly specify a recovery command.
- Startup requires the driver health marker. An error and prompt from a
  previous command cannot authorize a new run.
- A prompt correlated with the command's response can establish completion.
  Complete expected evidence followed by the idle gap also counts when the
  prompt is delayed. Silence alone cannot establish completion.
- On timeout, lost serial connection or inconclusive idle, dispatch stops.
  If recovery was owed but could not be sent, the summary flags it as pending.
  If recovery was attempted and failed or remains unconfirmed, dispatch also
  stops regardless of the soak failure limit. In either case check the fixture
  and restore a known state before resuming.
- Check the primary and recovery results separately. A successful recovery
  cannot erase a primary error. A warmup anomaly prevents measurement and
  a benchmark anomaly prevents a subsequent soak. `--benchmark-warmup` counts
  primary attempts. Warmups and their recoveries are excluded from measured
  timing and counts. Measured recovery attempts count toward aggregate totals.
  A zero-byte write leaves recovery pending and adds no timing sample.

### Default command sequence

<!-- HIL_COMMAND_SEQUENCE_START -->
- `version`
- `help`
- `scan`
- `probe`
- `settings`
- `read`
- `outputs`
- `config`
- `polarity`
- `dump`
- `pins`
- `health`
- `stress 10`
- `health`
<!-- HIL_COMMAND_SEQUENCE_END -->

For a bounded eight-hour soak on a stable serial channel:

```text
python tools/run_i2c_hil.py --port <PORT> --soak-duration-s 28800 --soak-command-mix read,outputs,config,polarity,health,probe --report hil_logs/hil-validation-<TARGET>-YYYYMMDD.md
```

The runner writes Markdown and JSON summaries with bounded evidence.
A serial failure, timeout or response requiring review yields exit code 1.
Exit code 0 also covers dry runs, skipped steps and outstanding manual
checks. Read both the step results and the overall verdict. Manual rows
remain `OPERATOR_CHECK_REQUIRED`, so even a clean serial run still reports
`OPERATOR_REVIEW_REQUIRED`. Record new reviewed evidence here and update
the relevant gates.

## Open Gates

| Gate | Required evidence | Status |
| --- | --- | --- |
| Native ESP-IDF interactive console | ESP32-S2 and ESP32-S3 runs recording the board, commit, ESP-IDF version, and sdkconfig-selected primary console; typed `help` and `version` commands accepted, no repeated prompt while idle, and correct input/output line endings on that console | OPEN — no native ESP-IDF board was flashed or tested; Arduino HIL and CI builds do not establish console runtime behavior |
| Address, POR, and pin map | Intended addresses `0x20`-`0x27`; true-POR writable defaults; released/high and pulled-low observations for all 16 inputs | PARTIAL — `0x20` ACK/read evidence only |
| Output safety | Current-limited all-pin output observations, masked writes, and logic-analyzer proof that latches are preloaded before direction changes | PARTIAL — API/readback and sweep/walk only |
| Polarity and INT | Polarity observations; Port 0, Port 1, and both-port INT assertion/clear captures; application re-read/debounce behavior | PARTIAL — register/read stress only |
| Errata cleanup | I2C decode proving the nonzero pointer park follows input reads without another target transaction interleaving | PARTIAL — 15M successful cleanups, no analyzer capture |
| Fault and reconciliation | Wrong address, disconnect/reconnect, cancellation/timeout cleanup, ambiguous write, PCA9555-only brownout, and caller-owned complete-image apply/verify | PARTIAL — native transport injection, S3 fail-closed CLI guards, and HIL complete-image recovery only |
| Bus speeds and sharing | 100 kHz and 400 kHz runs plus a long soak with another active target through the real bus owner | PARTIAL — 400 kHz single-target S3 command/stress evidence only |
| Review package | Setup record, wiring evidence, concise runner summary, analyzer captures, reset/uptime telemetry, and reviewer sign-off | PARTIAL — concise runner summaries only |

Do not claim production-grade, field-proven, or fully hardware-validated status
until every applicable row is complete and reviewed.
