# Hardware Validation

`tools/run_pca9555_hil.py` tests a PCA9555 on a board over the diagnostic console.
It sends every command, compares the answers and all settings, puts the old settings
back and ends with one verdict. Results lie in `hil_logs/`, which Git ignores. The
PCA9555 has no identity register, so an answer proves only that a device is at the
address. A person reads the type from the chip.

## Evidence On Record

The [July 2026 reports](https://github.com/janhavelka/PCA9555/tree/v3.0.1/docs/reports)
summarize the following Arduino ESP32-S3 runs. Both used the old runner and carried
the verdict `OPERATOR_REVIEW_REQUIRED`. They predate v3.0.3 and provide no electrical,
analyzer, reset or shared-bus evidence. Neither ESP32-S2 nor native ESP-IDF
has runtime qualification on record. The present console and plan have run only
against a model of the chip on a PC.

| Date | Target | Result |
| --- | --- | --- |
| 2026-07-31 | COM4, v3.0.1 release candidate, pioarduino `55.03.311` (Arduino-ESP32 `3.3.11`, ESP-IDF `v5.5.5`), `0x20`, 400 kHz, SDA GPIO8 / SCL GPIO9 | 46/46 automated results (45 serial commands and one state comparison). The 22 bus-silent CLI guard cases left reported health and settings unchanged. The extended plan passed 72/72 commands including all four odd-start pair reads, eight scalar register reads, a 32/32 sweep, a 16/16 walking-one test and 24 complete-image recoveries. |
| 2026-07-22 | COM7 | One device-side input-read and pointer-park stress command completed 15,000,000 operations in about 73 minutes with zero reported failures. |

The COM4 session ended `READY` with 2,604 tracked successes and zero failures.
Those counters included successful pointer parks. Since v3.0.3 a successful
park leaves health unchanged. Compare counts only under matching rules.

## What To Wire

One PCA9555 at SDA GPIO 8 and SCL GPIO 9 with pull-ups, supply and ground. INT needs a
pull-up to VCC too (TI SCPS131J table 5-1), but nobody has to listen to it. Leave all 16
pins open. Nobody has to do anything during the run.

A case drives pins only with `--allow-load`, and then it drives all 16 pins low and
high. **Never run it with something at the pins that must not switch, or that drives a
pin itself.** Without `--allow-load` all pins that are inputs stay inputs, also if
something is connected to them, with one exception: the commands in `off` of the bench
file always run, for example after an error. `safe` can make pins drive if the firmware
has its own safe state. So name only `release` there if no pin may drive.

The start of the console frees the bus and only reads. If other devices are on the
bus, check that nobody else uses it during the run.

## The Bench File

Copy `docs/hil/bench.example.json` from the repository to a place outside of it, one
file for each chip, and change:

| Field | What to write |
| --- | --- |
| `board` | The six digits that `version` shows as `board` |
| `label` | Your name for the board, as it is written on it |
| `target` | `esp32s3` or `esp32s2` |
| `dtr` | `true` for the ESP32-S2 with Arduino (USB CDC with TinyUSB), else `false` |
| `part` | Type, package and marking of the chip as you read them. `part_proof` stays `person` |
| `probe` | The address that A2, A1 and A0 select. For another one than 0x20 build the firmware with the define `PCA9555_I2C_ADDRESS`, see `examples/README.md` |
| `supply_mv`, `wiring` | What you measured and connected |
| `other_devices` | Every other device on the bus as `{"addr": "0x21", "name": "second PCA9555", "general_call_ok": true}`. The last part is needed with the class `bus`, which only frees the bus with clocks and a STOP |
| `allowed_classes` | Leave `load` out if something is connected to the pins |
| `off` | `release` makes all pins inputs. Name `safe` if your load needs driven levels to be off |
| `load` | What is connected to the pins, and for how many seconds it may be on |
| `ranges` | Levels of the pins, see below |
| `operator` | Your initials |

`ranges` has two numbers for `inputs`, with bit 0 for P00 and bit 15 for P17: the pins
that are surely high while they are inputs, and the pins that may be high. Open pins are
high because of the pull-ups of 100 kOhm in the chip (TI SCPS131J §8.3.2), so `[65535, 65535]`
is right if nothing is connected. P00 at GND is `[65534, 65534]`. If nobody knows the
level of P17 it is `[32767, 65535]`. Without `inputs` only the levels of outputs are
judged. If the firmware has its own `PCA9555_SAFE_OUTPUTS` and `PCA9555_SAFE_DIRECTIONS`,
write them as `"safe_outputs": [<value>, <value>]` and `"safe_directions"`.

## Run A Target

Flash the console from a clean checkout, press reset, close every terminal and run
from this same checkout (`python -m pip install pyserial` is needed for a port):

```text
python tools/run_pca9555_hil.py --bench <BENCH_FILE> --dry-run --full
python tools/run_pca9555_hil.py --bench <BENCH_FILE> --port <PORT> --framework arduino --full
```

The first line opens nothing and lists every command. `--framework esp-idf` is for
the ESP-IDF example. Without `--full` or an `--allow` option the runner only reads,
which clears INT. A full run takes one to two minutes. `--help` lists all options.

| Verdict | Exit code | Meaning |
| --- | --- | --- |
| PASS | 0 | Everything that the options allow ran and was good, and the settings are as before |
| FAIL | 1 | Board, chip or library did something wrong, for example a restart or a late answer |
| BLOCKED | 2 | Nothing was tested, for example wrong firmware or a wrong bench file |
| INCONCLUSIVE | 3 | Nobody can tell, for example after Ctrl+C or a lost port |

`result.json` in `hil_logs/<run_id>/` has every step, and in `not_tested` what this run
says nothing about. If a run was killed, `--restore-from <FOLDER>` puts the settings
back. Store the result of the newest full run for each target and framework as
`docs/hil/<run_id>.json` and add a line to the evidence above. A PASS does not close
the gates below that need an instrument.

The runner opens the port once. Each start of the ESP32 has its own number. If it
restarts after the first answer to `version`, the run ends with FAIL. The runner cannot
see a restart before this answer, for example one that the opening of the port causes.

### Long runs

The last two cases repeat cycles. `inputs_long` writes only the polarity,
`outputs_long` also drives all pins. Each cycle writes settings that differ from those
after power on and compares all of them before its first write and at its end, so it
finds a restart of the chip alone, also between two cycles. `--soak-cycles <N>` or `--soak-seconds <S>` makes them longer, each up to 7 days.
The number of cycles is fixed before the start from the slowest allowed cycle, 2 s and
4 s, so a fast board ends earlier. The first bad answer ends the soak.

### On this PC

`python tools/test_pca9555_plan.py` runs the same plan against the console with a model
of the chip, on good boards, with one fault each that must not pass, and stopped in the
middle. CI runs it too. With `--program <FILE>` it only builds this console, which
the runner takes with its own `--program <FILE>`. This is no hardware evidence.

## Open Gates

| Gate | Required evidence | Status |
| --- | --- | --- |
| Console on a board | A full run with PASS for ESP32-S2 and ESP32-S3, with Arduino and with ESP-IDF, stored in `docs/hil/` | OPEN: the present console has not run on a board. Builds and the PC test do not show how the serial port behaves |
| Address, POR, and pin map | Intended addresses `0x20`-`0x27`; settings after a true power on, with `por` and `config`; released/high and pulled-low observations for all 16 inputs | PARTIAL: `0x20` answer and reads only |
| Output safety | Current-limited observations of all outputs, and logic-analyzer proof that latches are written before direction changes | PARTIAL: read-back, `sweep` and `walk` only |
| Polarity and INT | Polarity observations; INT assertion and clear captures for Port 0, Port 1 and both; re-read and debounce in the application | PARTIAL: register reads only |
| Errata cleanup | I2C decode proving that the nonzero pointer follows input reads without another transfer in between | PARTIAL: 15M successful cleanups, no analyzer capture |
| Fault and reconciliation | Wrong address, disconnect and reconnect, cancel and timeout, lost write, restart of the PCA9555 alone, and a complete image written by the application | PARTIAL: PC tests only, and the image on a board with the old runner |
| Bus speeds and sharing | 100 kHz and 380 kHz runs and a long soak with another active device on the bus | PARTIAL: 400 kHz with one device on ESP32-S3 only |
| Review package | Record of the setup, wiring evidence, results, analyzer captures and reviewer sign-off | PARTIAL: short summaries only |

Two checks need a hand but no instrument:

1. Restart of the chip alone: `drive 0x0001 0 confirm`, switch the supply of the
   PCA9555 off and on again, then `out pin 1 low confirm`. It must say `VERIFY_MISMATCH`
   and `effect=none`, and `config` must show 0xffff, 0x0000, 0xffff.
2. Restart of the ESP32 alone: `drive 0x0001 0 confirm`, press reset. P00 must stay low,
   and `config` must show the same as before.

Do not claim production-grade, field-proven, or fully hardware-validated status
until every applicable row is complete and reviewed.
