# PCA9555 ESP-IDF CLI Example

This native ESP-IDF example owns the I2C bus and console. It uses the
[PCA9555 component](../../docs/espidf.md) without Arduino or `Wire`.

## Build and configure

Run these commands from the repository root in an ESP-IDF shell. Use
`esp32s2` in place of `esp32s3` for the S2. Keep the checkout directory
named `PCA9555`, as required by the example's component dependency.

```text
idf.py -C examples/espidf_basic set-target esp32s3
idf.py -C examples/espidf_basic build
```

To change the primary console, run `idf.py -C examples/espidf_basic menuconfig`
between these commands. The CLI configures blocking input on the selected
UART, USB CDC or USB Serial/JTAG console where available. Send commands
terminated by CR. Output uses CRLF. A secondary output console cannot accept
commands.

## Bring up a fixture

The [example](main/main.cpp) defaults to SDA GPIO8, SCL GPIO9, 400 kHz,
a 50 ms transfer timeout and address `0x20`. Check the board, address straps,
pull-ups, supply and loads before connecting hardware. Set a different
`gCfg.i2cAddress` in `beginDriver()` before `bind()` if needed.

Start with `help`, `probe` and `health`. Startup binds callbacks and probes the
address without initializing the writable register image. Ordinary reads
cannot establish the shadow needed by commands such as `wpin`.

Commands that change outputs, direction or polarity require a final
`confirm` token. This includes patterns, `sweep`, `walk`, `selftest`,
`stress_mix`, `recover` and raw writes to Output or Polarity registers
(`0x02` through `0x05`). Omit `confirm` on a valid command for a preview.
Read-only `stress` needs no confirmation, but its input reads can clear INT.

On a compatible fixture, `recover confirm` applies and verifies the example
image. It writes high output latches before setting normal polarity and
making all pins inputs. Pins already configured as outputs can drive high
during this sequence. The command does not recover the bus.

Building this example is not hardware validation. The [hardware runbook](../../docs/hardware_validation.md#open-gates)
tracks native console checks separately from Arduino ESP32-S3 evidence.
