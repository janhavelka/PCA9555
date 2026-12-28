# PCA9555 Chip Notes

Use this bring-up checklist alongside the
[TI PCA9555 datasheet](https://www.ti.com/lit/ds/symlink/pca9555.pdf)
(SCPS131J, March 2021). The [datasheet extraction](datasheet_extraction.md)
collects the electrical limits, test conditions and timing tables.

## Identity And Limits

- PCA9555 is a 16-bit I2C/SMBus I/O expander with two 8-bit ports:
  `P00-P07` and `P10-P17`.
- Supply range is 2.3 V to 5.5 V.
- I2C supports Standard Mode up to 100 kHz and Fast Mode up to 400 kHz.
- The 7-bit address range is `0x20` through `0x27`, selected by A0, A1, and A2.
- A0/A1/A2 must be tied high or low and must not float. Do not change address
  pins between an I2C START and STOP.
- The PCA9555 has no chip-ID register. An ACK or plausible register value
  cannot establish device identity.
- PCA9555 shares address space with other I2C I/O expanders. PCA9535-style
  substitutions must account for the PCA9555 internal pull-ups.
- The device does not respond to the I2C general-call address.
- There is no software reset command and no reset pin. Reset requires power
  cycling VCC through the POR thresholds.

## I/O Electrical Notes

- P-port and address inputs are 5 V tolerant up to 5.5 V across the operating
  VCC range. SCL and SDA high-level input must not exceed VCC.
- Each I/O pin has an internal approximately 100 kOhm pull-up when used as an
  input. The pull-up is not software configurable.
- Inputs held low draw additional standby current through the internal pull-up.
  For low-power designs, leave unused inputs high or configure them as outputs
  driven high when safe.
- Active-low LED loads from VCC can bias an off input pin near `VCC - Vf` and
  increase standby current. Use a documented mitigation such as a parallel
  resistor or separate LED supply rail when that circuit style is required.
- Output pins are push-pull. Limit each pin to 25 mA sink and 10 mA source
  (§6.3). Check the required logic levels separately. At 0.5 V low, for
  example, the guaranteed P-port sink current is 8 mA (§6.5).
- Limit each 8-bit port to 100 mA sink and 80 mA source, and the device to
  200 mA sink and 160 mA source (§6.5, notes 2 and 3).
- Output registers report latch values. To check a pin, sample the Input
  Port register and account for polarity inversion. Use an instrument to
  verify the actual voltage under load.
- Do not externally drive a pin that is configured as an output.

## Interrupt Wiring Notes

- INT is open-drain and active low. Pull it up to VCC when used (Table 5-1).
- Interrupt output timing is microsecond-scale; debounce and event policy belong
  in the application.

See the [register reference](register_reference.md) for INT servicing and
the shared-bus pointer-park workaround.

## Power And Layout Notes

- Wait for VCC to stabilize within the 2.3–5.5 V operating range before
  I2C access. The POR rising threshold is below this range. TI specifies
  no fixed post-threshold delay.
- For a full reset, follow the fall, re-ramp and rise timing in Table 10-1
  and take VCC below the falling POR threshold (§8.3.1).
- Size external SDA/SCL pull-ups for the actual bus capacitance, speed and
  sink-current limits of all devices (Figures 9-4 and 9-5).
- Place a 0.1 uF bypass capacitor close to VCC/GND. A larger bulk capacitor can
  help with short supply disturbances.
- Keep power and ground routing low impedance. The datasheet layout guidance
  does not require high-speed differential-style constraints for normal I2C
  speeds.

## Hardware Checklist

- Strap A0/A1/A2 deliberately and document the resulting address.
- Use current-limited loads when validating outputs.
- Verify output latch defaults, polarity defaults, and configuration defaults
  after a true power cycle.
- Confirm all input levels with known released/high and pulled-low states.
- Capture INT assertion/clear behavior with the final pull-up value.
- Confirm application re-read or debounce policy for transitions near the input
  read ACK/NACK edge.
- For shared-bus protocol validation, use the owner-exclusive sequence defined
  in [register_reference.md](register_reference.md).
