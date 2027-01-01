# Examples

| Folder | What it does |
| --- | --- |
| `01_basic_bringup_cli/` | Diagnostic console on Arduino |
| `espidf_basic/` | The same console on ESP-IDF |
| `common/` | Sources of the console and the I2C callbacks for both frameworks |
| `common/testkit/` | Shared console and I2C bus, a copy that is never edited here |

SDA is GPIO 8 and SCL is GPIO 9, `common/BoardConfig.h` changes that. Both lines
need pull-ups.

The examples start with the chip at 0x20, A2, A1 and A0 at GND. For another address
set the build define `PCA9555_I2C_ADDRESS`, for example `-DPCA9555_I2C_ADDRESS=0x21`.
With PlatformIO it stands in `build_flags`, for ESP-IDF in the environment variable
`EXTRA_CPPFLAGS`.

## Start the console

```bash
python -m platformio run -e esp32s3dev -t upload -t monitor
idf.py -C examples/espidf_basic set-target esp32s3 build flash monitor
```

Both work with ESP32-S3 (USB Serial/JTAG) and ESP32-S2 (USB CDC). Use
`esp32s2dev` or `esp32s2` for the S2.

The start frees the bus and shows the settings of the chip. It writes nothing, so
pins that drive something stay as they are. It does not wait for a terminal, so
press Enter if you see no prompt.

## A first session

```text
> version
> config
> pins
> read
> read pin 8
> pol 0x00ff
> pol 0
> stress 1000
```

`help` lists all commands, `help outputs` one group and `help drive` one command.
Commands are lower case, numbers are decimal or `0x`. `cancel` stops a command
that runs. The list is also in the [README](../README.md#console-commands).

- Pins have the numbers 0 to 15: 0 is P00, 7 is P07, 8 is P10 and 15 is P17. Port 0
  is the low byte of a value and port 1 the high byte.
- `config` reads all settings from the chip, also without a started driver. Then it
  asks the PCA9555 that has answered last, `chip at` is its address. `last` shows
  what the last reads have found, without the bus.
- Each command that writes compares all settings before and after it. If the chip
  has restarted alone, the command says `VERIFY_MISMATCH` and writes nothing. Then
  look at `config`. `init` takes the chip as it is, and `apply` writes what you want.
- After `wreg` for one port, an unclear error or `invalidate` the driver does not
  trust its settings, and some commands say `SHADOW_INVALID` or `STATE_UNCERTAIN`.
  `init` reads them again.
- Each read of the pins clears INT. `effect` does not show it, because the chip does
  not say if an interrupt was waiting. INT has no register, so look at the line.
- `addr 0x21` only selects the address. `init` then starts the driver there.
- `probe` sees that a device answers. The PCA9555 has no identity register.
- `reg select 0` leaves the pointer at an input register, so a read of another device
  can clear INT. End with `park`.

## Commands that ask first

A pin that is an output can switch something on your board. So all commands that
write latches or make outputs need `confirm`:

```text
> drive 0x0003 0x0001 confirm
> out pin 1 high confirm
> dir in 0x0002 confirm
> release
```

- `drive` writes the latches first and then the directions. The first number names
  the pins, the second one their levels.
- `dir in` asks too, because the driver writes the latches and directions of all
  pins. The other outputs get their known levels again.
- `release` makes all pins inputs. It never asks, writes no latch, ends a running
  command and works in every state, also without a started driver.
- All pins as inputs is not the off state of every load. `safe` writes the latches
  and directions of `PCA9555_SAFE_OUTPUTS` and `PCA9555_SAFE_DIRECTIONS` in
  `common/BoardConfig.h`. Without your values it is the state after power on.
- `walk`, `sweep` and `selftest` drive all 16 pins. They read the settings first and
  put them back, also after an error or a stop, and then say `restored=yes`. If the
  chip has restarted in the meantime or has another pattern than written, they say
  `VERIFY_MISMATCH`. `cleanup` is the first error while the settings are put back. With
  `restored=no` this did not work, and `released=yes` says that all pins are inputs now.
  `selftest` also reads the level of each pin, so a load that holds a pin is an error.

No command brings old outputs back by itself after a restart of the chip.

## An operation step by step

The `op` commands start an operation of the driver that moves on only with
`op poll`. So every transfer can be watched, and the operation stopped with `cancel`:

```text
> op verify 0xffff 0 0xffff
> op poll 1
> op
> op poll 2
```

`op apply` is not restart-proof. The pause between two `op poll` is its purpose, and
if the chip restarts in it, the latches are high again. The next `op poll` can then
make the pins outputs that drive high. The end says `VERIFY_MISMATCH`. Use `apply`
if something is connected to the pins.
