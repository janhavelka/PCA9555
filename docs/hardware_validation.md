# Hardware Validation

This runbook owns the hardware-evidence status of the library. It records what
automated target runs have proved, what remains open, and how to run the HIL
runner. Full machine transcripts are never committed; keep them under
`hil_logs/`, which Git ignores.

## Evidence On Record

Hardware qualification is scoped to Arduino ESP32-S3. ESP32-S2 and native
ESP-IDF are build/contract targets only; the S3 evidence does not validate
native ESP-IDF runtime behavior. An I2C ACK proves address response only — the
PCA9555 has no documented chip-ID register, so no run can claim chip identity.

| Date | Target | Result |
| --- | --- | --- |
| 2026-09-09 | Native ESP-IDF ESP32-S2 / ESP32-S3 console follow-up for v3.0.3 | NOT RUN — no board was flashed; local ESP-IDF tooling (`idf.py`) was unavailable. Typed-command handling, idle prompt behavior, and line endings remain unverified on UART, USB CDC, and USB Serial/JTAG. The console gate remains OPEN. |
| 2026-07-31 | ESP32-S3 on COM4, pioarduino `55.03.311` (Arduino-ESP32 `3.3.11`, ESP-IDF `v5.5.5`), PCA9555 at `0x20`, 400 kHz, SDA GPIO8 / SCL GPIO9 | Release-candidate full and fault plan 46/46; extended command plan 72/72 including all four odd-start paired-register wrap cases, all eight scalar register reads, a 32/32 sweep, a 16/16 walking-one test and 24 complete-image recoveries; the 22 bus-silent CLI guard/rejection cases left every reported health and settings field unchanged. Final health READY with 2,604 tracked successes and zero failures. |
| 2026-07-22 | ESP32-S3 on COM7 | 73-minute device-side input-read/pointer-park stress, 15,000,000 operations, zero failures. |

Neither run is electrical, analyzer, reset, or shared-bus evidence, and both
carry the runner verdict `OPERATOR_REVIEW_REQUIRED`. Every gate in the Open
Gates table below remains open. Detailed per-run transcripts live in Git
history; record a new row here when a run closes a gate rather than committing
another dated report file.

## Known Constraint

The June 2026 v2-era ESP32-S3 run used native USB CDC. Opening the port reset the
target, and long sessions also timed out, so the run did not prove continuous
firmware uptime. Use a non-resetting UART or another stable command channel for
the strongest uptime evidence. The runner keeps one serial session open by
default and correlates each known response with command-specific evidence so a
delayed prompt cannot be mistaken for the next command. Opening the native USB
CDC port can still reset some boards; do not reopen it during an uptime claim.
The runner configures DTR/RTS before opening the port, then sends a leading
newline and the read-only `health` command to establish fresh CLI framing
without touching I2C or changing PCA9555 state.

## Run A Target

Before driving pins, record the commit, board and framework, serial channel,
PCA9555 marking and address straps, supply voltage, I2C speed, pull-ups, INT
wiring, fixture, and current limits. Do not externally drive a pin configured
as an output. The PCA9555 has no software reset; POR testing requires a real
power cycle.

Build and flash the appropriate example, then install the runner dependency:

```text
python -m platformio run -e esp32s2dev
python -m platformio run -e esp32s3dev
python -m platformio run -e esp32s3dev -t upload
python -m pip install pyserial
```

The runner does not flash firmware. Its default pass is read-oriented:

```text
python tools/run_i2c_hil.py --port <PORT> --baud 115200 --address 0x20
```

Use `--dry-run` to inspect the plan and `--parser-self-test` to test the host
classifier. Opt in deliberately with `--include-output-tests`, `--include-soak`,
or `--include-fault-tests`; mutating CLI commands still require `confirm`.
`--include-fault-tests` runs bus-silent CLI guard checks for invalid arguments,
unknown commands, and missing confirmations, then proves the bracketing health
and all reported settings fields are unchanged. It does not inject I2C, wiring,
power, timeout, or brownout faults; those remain physical operator tests.
`--timeout-s` sets a minimum for both the command and its recovery. The
runner never shortens a command's reviewed bound.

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

The runner writes concise Markdown and JSON summaries, not full CLI
transcripts. Manual rows remain `OPERATOR_CHECK_REQUIRED`, and a serial PASS
remains `OPERATOR_REVIEW_REQUIRED`, until the checks below have attached
evidence. Runner output belongs in the ignored `hil_logs/` directory; when a run
changes the evidence status, edit the table above instead of committing the
generated file.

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
