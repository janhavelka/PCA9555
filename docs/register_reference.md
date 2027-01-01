# PCA9555 Register Reference

This reference summarizes the eight PCA9555 command-byte registers and the
library rules that apply to direct access helpers.

The [TI PCA9555 datasheet](https://www.ti.com/lit/ds/symlink/pca9555.pdf)
(SCPS131J, March 2021) specifies register selection and reset values in
Tables 8-3 through 8-7, and transfer order in §8.5.2.4.

## Register Map

| Reg | Name | Access | Reset value | Meaning |
| --- | --- | --- | --- | --- |
| `0x00` | Input Port 0 | R | Pin-dependent | Input-register sense for P00-P07. Values reflect physical logic levels after configured polarity inversion; they are not fixed reset constants. |
| `0x01` | Input Port 1 | R | Pin-dependent | Input-register sense for P10-P17. Values reflect physical logic levels after configured polarity inversion; they are not fixed reset constants. |
| `0x02` | Output Port 0 | R/W | `0xFF` | Latched output state for P00-P07. Pins follow these bits only when configured as outputs. |
| `0x03` | Output Port 1 | R/W | `0xFF` | Latched output state for P10-P17. Pins follow these bits only when configured as outputs. |
| `0x04` | Polarity Inversion 0 | R/W | `0x00` | `1 = invert input sense`, `0 = normal input sense` for P00-P07. |
| `0x05` | Polarity Inversion 1 | R/W | `0x00` | `1 = invert input sense`, `0 = normal input sense` for P10-P17. |
| `0x06` | Configuration 0 | R/W | `0xFF` | `1 = input with output driver high-Z and internal pull-up present`, `0 = push-pull output` for P00-P07. POR makes all pins inputs. |
| `0x07` | Configuration 1 | R/W | `0xFF` | `1 = input with output driver high-Z and internal pull-up present`, `0 = push-pull output` for P10-P17. POR makes all pins inputs. |

With Port 0 in the low byte, the writable defaults after a true power-on
reset are `0xFFFF` for the latches, `0x0000` for polarity and `0xFFFF` for
directions. Resetting the host alone does not reset the expander.

## Pair Auto-Increment

The PCA9555 auto-increments within the selected register pair only:

| Pair | Forward order | Odd-start wrap |
| --- | --- | --- |
| Input | `0x00` -> `0x01` | `0x01` -> `0x00` |
| Output | `0x02` -> `0x03` | `0x03` -> `0x02` |
| Polarity | `0x04` -> `0x05` | `0x05` -> `0x04` |
| Configuration | `0x06` -> `0x07` | `0x07` -> `0x06` |

Successive data bytes alternate within the selected pair, without a limit on
their number (§§8.5.2.4.1–8.5.2.4.2). `writeOutputSequence()` and
`readInputSequenceBlocking()` use this for up to 32 pairs. The direct register
calls take one or two bytes. A bulk buffer follows wire order,
so a two-byte transfer starting at an odd address handles Port 1 first.
The two ports update or sample at separate times within the transfer.

Auto-increment is always active and needs no enabling. Command-byte bits above
the documented `0x00` through `0x07` range are not specified by the datasheet;
keep command bytes inside that range.

## Output Enable Ordering

Configuration bit `1` is input and `0` is push-pull output, so clearing a
Configuration bit connects the pin to whatever the Output latch already holds.
Write the intended Output latch value **before** clearing the matching
Configuration bit, or the pin can drive a stale latch value. The library
enforces this in `configureOutputs()`, `configureOutputBits()`,
`configureInputBits()`, `setDirection()`, `setPinDirection()`, `setConfiguration()`,
`setPortConfiguration()` and the apply operation started by `startApplyImage()`.
Preloading a pin that is already an output can change its level immediately.

With a nonzero mask, `configureInputBits()` rewrites the directions of all
16 pins. This also applies when `setDirection()` or `setPinDirection()`
selects just one input. After an unnoticed expander reset, this write can
enable the other outputs again with their latches reset high
(§§8.3.1–8.3.2, Tables 8-5 and 8-7).
If any pin remains an output, the driver writes both cached latches first.
If all pins will be inputs, it writes only the direction pair.

## Direct Access Rules

- `readRegister()` and `readRegisters()` can read any register. Reading a
  single byte updates that byte in `ObservedState` and clears the pair's
  validity bit. Reading both bytes successfully sets that bit.
- Ordinary reads never establish the protocol shadow used for cached updates.
  A read that differs from the last value written or read ends the trust in all
  three writable pairs, because the chip may have restarted. This holds for each
  single register. `readSelectedRegister()` compares nothing.
- `writeRegister()` and `writeRegisters()` accept only Output or Polarity
  registers (`0x02` through `0x05`). Input registers are read-only. Direct
  Configuration writes would bypass the preload rule and return `UNSUPPORTED`.
- Each admitted direct write invalidates the pair's shadow before the
  physical attempt. A successful two-byte write establishes the pair again.
  A single-byte direct write leaves the shadow invalid. A failed write can
  leave the pair uncertain if register data may have reached the device.
- A write that may have reached the chip also ends the validity of the stored
  inputs and of the stored value of its pair in `lastObservedState()`.
- Cached read-modify-write helpers fail with `SHADOW_INVALID` or
  `STATE_UNCERTAIN` when their required pair is not safe to use.

## Presence, Defaults, and Reconciliation

- `bind()` and its `begin()` compatibility alias perform no I2C.
- A successful `probe()` means the configured address acknowledged one raw
  command-byte write selecting Configuration Port 0 (`0x06`). This changes
  the command pointer while leaving register data and health counters alone.
  The PCA9555 has no chip-ID register.
- `checkPorDefaults()` explicitly reads Configuration Port 0/1 and compares
  them with `0xFF/0xFF`. This is plausibility evidence, not identity proof.
- `startApplyImage()` and `startVerifyImage()` admit work with zero I2C.
  Polling an apply writes the image before readback. Polling a verify reads
  the writable pairs from the device and compares them with the caller's
  image. Matching pairs can re-establish the shadow. A mismatch with the
  caller's image can coexist with a valid shadow if the hardware still
  matches the previous intent. A mismatch with that intent ends the trust in
  all pairs. Pairs read afterwards that match the image are trusted again.

## Interrupt and Errata Notes

- An edge on a pin configured as an input can assert INT low (§8.4.1).
  Returning to the original input state can clear that source before a read.
  See [chip notes](chip_notes.md) for pull-up requirements.
- Reading an input port clears interrupt state for that port only. Reading Port 0
  does not clear Port 1, and reading Port 1 does not clear Port 0.
- The clear point is tied to the read ACK/NACK phase; an input transition during
  that clock can be lost or produce a very short INT pulse. Re-read or debounce
  at the application level when edge certainty matters.
- `readInputs()`, `readInputsAndClearInterrupt()` and `clearInterrupts()`
  service both ports on a successful read. New changes can assert INT again.
- Pins configured as outputs do not generate input-change interrupts.
- Changing an output to an input can cause a false interrupt if the pin state
  differs from the previous input-register state. Read the inputs after it.

### The errata condition and the pointer park

TI §8.4.1.1 describes a false INT clear when the last command byte was
`0x00` and another target acknowledges a read address on the same bus.
Even an incomplete read can leave this selector active.

The driver issues a command-only write of `cmd::ERRATA_SAFE_CMD` (`0x02`)
after reading either input port. A failed input read also requires this
attempt unless the adapter proves that the command was never accepted.
The bus owner must keep the read and park exclusive across the entire bus,
including between cooperative polls. Continue polling with a positive budget
for owed cleanup even after cancellation or timeout.

If parking fails, the pointer may still be unsafe. For cooperative work
inspect `cleanupAttempted`, `cleanupStatus` and `cleanupRequired`.
Synchronous calls return the read failure if both transfers fail. The park
failure is then in `lastError()`. A failed
read alone cannot prove a safe pointer. The caller can explicitly request
`applyInterruptErrataWorkaround()` before allowing another target read.
