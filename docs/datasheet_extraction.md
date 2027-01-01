# PCA9555 datasheet extraction

## 1. Source documents

Page and section numbers refer to the
[TI PCA9555 datasheet, SCPS131J](https://www.ti.com/lit/ds/symlink/pca9555.pdf)
(August 2005, revised March 2021). TI's
[I2C auto-increment application note, SLVAFL0](https://www.ti.com/lit/an/slvafl0/slvafl0.pdf)
(July 2024, §§4–5, pp. 4–5) explains paired transfers. The device datasheet
takes precedence over the generic application note.

For board bring-up see the [chip notes](chip_notes.md). For direct access,
safe output enable and interrupt servicing see the
[register reference](register_reference.md).

### Changes affecting older designs

TI added the interrupt erratum in Revision F. Revision J limits SCL and SDA
high inputs to VCC, updates the POR and standby-current data and raises
the maximum SCL and SDA capacitances from 7 pF to 8 and 9.5 pF respectively
(§4, pp. 2–3).

## 2. Device and packages

The TI PCA9555 has two 8-bit ports. Unlike the PCA9535 it includes internal
I/O pull-ups. The PCF8575 shares the pin and address assignment but requires
different software. The PCF8575, PCF8575C and PCF8574 also share this address
range. Each target needs a unique address (§8.1, p. 14).

| Package | Pins | Body Size (nom) | Part Marking |
|---------|------|------------------|--------------|
| SSOP (DB) | 24 | 8.20 mm × 5.30 mm | PD9555 |
| SSOP (DBQ) | 24 | 8.65 mm × 3.90 mm | PCA9555 |
| TVSOP (DGV) | 24 | 5.00 mm × 4.40 mm | PD9555 |
| SOIC (DW) | 24 | 15.4 mm × 7.50 mm | PCA9555 |
| TSSOP (PW) | 24 | 7.80 mm × 4.40 mm | PD9555 |
| VQFN (RGE) | 24 | 4.00 mm × 4.00 mm | PD9555 |

Nominal dimensions come from p. 1. Markings come from the package option
addendum dated 9 November 2025, which lists PCA9555DBQR as obsolete.
Check the current ordering entry for the exact suffix.

### Pin assignments

Use Table 5-1 and Figures 5-1 and 5-2 (p. 4, top view). The RGE package
also has an exposed thermal pad. Pin numbers increase consecutively within
each port.

| Pin Name | DB/DBQ/DGV/DW/PW Pin # | QFN (RGE) Pin # |
|----------|----------------------------|------------------|
| INT | 1 | 22 |
| A1 | 2 | 23 |
| A2 | 3 | 24 |
| P00 | 4 | 1 |
| P07 | 11 | 8 |
| GND | 12 | 9 |
| P10 | 13 | 10 |
| P17 | 20 | 17 |
| A0 | 21 | 18 |
| SCL | 22 | 19 |
| SDA | 23 | 20 |
| VCC | 24 | 21 |

| Pin Name | Direction | Type | Description | Notes |
|----------|-----------|------|-------------|-------|
| SDA | Bidirectional | Open-drain (I2C) | Serial data | External pullup to VCC required |
| SCL | Input | I2C | Serial clock | External pullup to VCC required |
| INT | Output | Open-drain, active low | Interrupt output | External pullup to VCC required |
| A0 | Input | Digital | Address bit 0 | Connect directly to VCC or GND |
| A1 | Input | Digital | Address bit 1 | Connect directly to VCC or GND |
| A2 | Input | Digital | Address bit 2 | Connect directly to VCC or GND |
| P00–P07 | Bidirectional | Push-pull | Port 0 I/O pins | 5 V tolerant as input, internal ≈100 kΩ pull-up |
| P10–P17 | Bidirectional | Push-pull | Port 1 I/O pins | 5 V tolerant as input, internal ≈100 kΩ pull-up |
| VCC | Power | — | Supply voltage | 2.3 V to 5.5 V |
| GND | Power | — | Ground | — |

### Latch-up and ESD

- Latch-up performance exceeds 100 mA under JESD78 Class II (§1, p. 1).
- Section 6.2 (p. 5) lists 2000 V HBM (JS-001) and 1000 V CDM
  (JESD22-C101 or JS-002) for all pins. TI references JEP155 and JEP157
  for manufacturing with standard ESD controls at 500 V HBM and 250 V CDM.
- The 200 V Machine Model claim (A115-A) appears in the feature list
  on p. 1 only. Section 6.2 omits that model.

## 3. Bus address

The 7-bit address is `0100 A2 A1 A0`. The wire address byte appends a
low bit for write or a high bit for read. Strap A2–A0 directly to VCC or
ground and keep them stable from START through STOP. The PCA9555 ignores
general call. TI describes I2C and SMBus operation without specifying
an SMBus revision (Table 5-1, p. 4, §8.5.1, p. 17 and Table 8-2, p. 19).

| A2 | A1 | A0 | 7-bit Address (hex) | 7-bit Address (dec) |
|----|----|----|---------------------|---------------------|
| L | L | L | 0x20 | 32 |
| L | L | H | 0x21 | 33 |
| L | H | L | 0x22 | 34 |
| L | H | H | 0x23 | 35 |
| H | L | L | 0x24 | 36 |
| H | L | H | 0x25 | 37 |
| H | H | L | 0x26 | 38 |
| H | H | H | 0x27 | 39 |

## 4. Electrical limits

### Recommended operating conditions (§6.3, p. 5)

| Parameter | Min | Max | Unit | Notes |
|-----------|-----|-----|------|-------|
| VCC supply voltage | 2.3 | 5.5 | V | — |
| Operating temperature | –40 | 85 | °C | — |
| VIH (SCL, SDA) | 0.7 × VCC | VCC | V | — |
| VIH (A0–A2, P-ports) | 0.7 × VCC | 5.5 | V | 5 V tolerant |
| VIL (SCL, SDA) | –0.5 | 0.3 × VCC | V | — |
| VIL (A0–A2, P-ports) | –0.5 | 0.3 × VCC | V | — |
| IOH per I/O pin | — | –10 | mA | Source current max |
| IOL per I/O pin | — | 25 | mA | Sink current max |

TI notes increased supply current for voltages applied above VCC.
For P-port pins the 5.5 V input rating applies when configured as inputs
(§8.3.2, p. 15).

### Absolute maximum ratings (§6.1, p. 5)

These are stress limits. Design for the operating conditions above.
Exceeding the stress limits risks damage, and sustained exposure at the
limits can reduce reliability.

| Parameter | Symbol | Min | Max | Unit | Notes |
|-----------|--------|-----|-----|------|-------|
| Supply voltage range | VCC | –0.5 | 6 | V | — |
| Input voltage range | VI | –0.5 | 6 | V | (2) |
| Output voltage range | VO | –0.5 | 6 | V | (2) |
| Input clamp current (VI < 0) | IIK | — | –20 | mA | — |
| Output clamp current (VO < 0) | IOK | — | –20 | mA | — |
| I/O clamp current (VO < 0 or VO > VCC) | IIOK | — | ±20 | mA | — |
| Continuous output low current | IOL | — | 50 | mA | VO = 0 to VCC |
| Continuous output high current | IOH | — | –50 | mA | VO = 0 to VCC |
| Continuous current through GND | ICC | — | –250 | mA | — |
| Continuous current through VCC | ICC | — | 160 | mA | — |
| Storage temperature range | Tstg | –65 | 150 | °C | — |

Section 6.1 note 2 allows exceptions to the negative input voltage rating
and the output voltage rating subject to the input and output current
limits. Consult the original conditions before relying on an exception.

### Drive strength (§6.5, p. 7)

Typical values in §6.5 use nominal supplies of 2.5, 3.3 or 5 V and a 25 °C
ambient temperature. Limits apply over the recommended temperature range
unless stated otherwise.

P-port high-level voltage at the indicated source current follows.

| IOH | VCC | VOH Min | Unit |
|-----|-----|---------|------|
| –8 mA | 2.3 V | 1.8 | V |
| –8 mA | 3 V | 2.6 | V |
| –8 mA | 4.75 V | 4.1 | V |
| –10 mA | 2.3 V | 1.7 | V |
| –10 mA | 3 V | 2.5 | V |
| –10 mA | 4.75 V | 4.0 | V |

The following sink currents apply at the indicated low-level output voltage.
Use the minimum column to check guaranteed drive at a given voltage.

| Output | VOL | IOL Min | IOL Typ | IOL Max | Unit | VCC |
|--------|-----|---------|---------|---------|------|-----|
| SDA | 0.4 V | 3 | — | — | mA | 2.3–5.5 V |
| P port | 0.5 V | 8 | 20 | — | mA | 2.3–5.5 V |
| P port | 0.7 V | 10 | 24 | — | mA | 2.3–5.5 V |
| INT | 0.4 V | 3 | — | — | mA | 2.3–5.5 V |

Observe the aggregate limits in §6.5 notes 2 and 3 along with the per-pin
limits in §6.3. Limit sinking to 100 mA per port and 200 mA total, and
sourcing to 80 mA per port and 160 mA total. Check the supply and ground
current ratings too.

### Input clamp and leakage (§6.5, p. 7)

| Parameter | Symbol | Test Condition | VCC | Min | Typ | Max | Unit |
|-----------|--------|----------------|-----|-----|-----|-----|------|
| Input diode clamp voltage | VIK | II = –18 mA | 2.3–5.5 V | –1.2 | — | — | V |
| Input current (SCL, SDA) | II | VI = VCC or GND | 2.3–5.5 V | — | — | ±1 | μA |
| Input current (A2–A0) | II | VI = VCC or GND | 2.3–5.5 V | — | — | ±1 | μA |
| P-port input high current | IIH | VI = VCC | 2.3–5.5 V | — | — | 1 | μA |
| P-port input low current | IIL | VI = GND | 2.3–5.5 V | — | — | –100 | μA |

### Supply current (§6.5, p. 7)

For the operating and standby measurements, the I/Os are inputs with
no external load and IO = 0. Operating measurements use inputs at VCC
or GND and a 400 kHz clock. Standby measurements use a stopped clock.
The ΔICC test holds one input at VCC − 0.6 V and all others at VCC or GND.

| Condition | VCC | Typ | Max | Unit |
|-----------|-----|-----|-----|------|
| Operating (400 kHz, inputs, no load) | 5.5 V | 100 | 200 | μA |
| Operating (400 kHz, inputs, no load) | 3.6 V | 30 | 75 | μA |
| Operating (400 kHz, inputs, no load) | 2.7 V | 20 | 50 | μA |
| Standby, all inputs low | 5.5 V | 1.1 | 1.5 | mA |
| Standby, all inputs low | 3.6 V | 0.7 | 1.3 | mA |
| Standby, all inputs low | 2.7 V | 0.5 | 1 | mA |
| Standby, all inputs high | 5.5 V | 2.5 | 3.5 | μA |
| Standby, all inputs high | 3.6 V | 1 | 1.8 | μA |
| Standby, all inputs high | 2.7 V | 0.7 | 1.6 | μA |
| ΔICC (1 input at VCC−0.6 V) | 2.3–5.5 V | — | 1.5 | mA |

A grounded input draws current through its pull-up. The separate ΔICC
entry measures the effect of an intermediate input voltage. Use the
standby rows for the actual supply and input levels. The 1 μA headline
on p. 1 does not apply at every voltage.

### Pin capacitance (§6.5, p. 7)

These values apply with the pin at VCC or GND over VCC = 2.3–5.5 V.

| Pin | Typ | Max | Unit |
|-----|-----|-----|------|
| SCL (CI) | 3 | 8 | pF |
| SDA (Cio) | 3 | 9.5 | pF |
| P port (Cio) | 3.7 | 9.5 | pF |

### Thermal information (§6.4, p. 6)

| Thermal Metric | DB (SSOP) | DBQ (QSOP) | DGV (TVSOP) | DW (SOIC) | PW (TSSOP) | RGE (QFN) | Unit |
|----------------|-----------|------------|-------------|-----------|------------|-----------|------|
| RθJA (junction-to-ambient) | 92.9 | 81.8 | 105.4 | 66.7 | 108.8 | 48.4 | °C/W |
| RθJC(top) (junction-to-case top) | 53.5 | 39.3 | 36.7 | 36.7 | 54 | 58.1 | °C/W |
| RθJB (junction-to-board) | 50.4 | 36.0 | 50.8 | 36.7 | 62.8 | 27.1 | °C/W |
| ψJT (junction-to-top char.) | 21.9 | 7.6 | 2.4 | 13.1 | 11.1 | 3.3 | °C/W |
| ψJB (junction-to-board char.) | 50.1 | 35.6 | 50.3 | 62.3 | 62.3 | 27.2 | °C/W |
| RθJC(bot) (junction-to-case bottom) | n/a | n/a | n/a | n/a | n/a | 15.3 | °C/W |

## 5. Timing

### Standard Mode (§6.6, pp. 7–8)

| Parameter | Symbol | Min | Max | Unit |
|-----------|--------|-----|-----|------|
| Clock frequency | fSCL | 0 | 100 | kHz |
| Clock high time | tSCH | 4 | — | μs |
| Clock low time | tSCL | 4.7 | — | μs |
| I2C spike time | tSP | — | 50 | ns |
| Data setup time | tSDS | 250 | — | ns |
| Data hold time | tSDH | 0 | — | ns |
| Input rise time | tICR | — | 1000 | ns |
| Input fall time | tICF | — | 300 | ns |
| Output fall time | tOCF | — | 300 | ns |
| Bus free time (stop→start) | tBUF | 4.7 | — | μs |
| Start/repeated-start setup | tSTS | 4.7 | — | μs |
| Start/repeated-start hold | tSTH | 4 | — | μs |
| Stop condition setup | tSPS | 4 | — | μs |
| Valid data time (SCL low → SDA out) | tVD(DATA) | — | 3.45 | μs |
| Valid ACK time | tVD(ACK) | — | 3.45 | μs |

### Fast Mode (§6.6, p. 8)

| Parameter | Symbol | Min | Max | Unit |
|-----------|--------|-----|-----|------|
| Clock frequency | fSCL | 0 | 400 | kHz |
| Clock high time | tSCH | 0.6 | — | μs |
| Clock low time | tSCL | 1.3 | — | μs |
| I2C spike time | tSP | — | 50 | ns |
| Data setup time | tSDS | 100 | — | ns |
| Data hold time | tSDH | 0 | — | ns |
| Input rise time | tICR | 20 | 300 | ns |
| Input fall time | tICF | 20×(VCC/5.5V) | 300 | ns |
| Output fall time | tOCF | 20×(VCC/5.5V) | 300 | ns |
| Bus free time (stop→start) | tBUF | 1.3 | — | μs |
| Start/repeated-start setup | tSTS | 0.6 | — | μs |
| Start/repeated-start hold | tSTH | 0.6 | — | μs |
| Stop condition setup | tSPS | 0.6 | — | μs |
| Valid data time (SCL low → SDA out) | tVD(DATA) | — | 0.9 | μs |
| Valid ACK time | tVD(ACK) | — | 0.9 | μs |

Both modes specify up to 400 pF per bus line. The output fall-time
limits use a 10–400 pF bus.

### P-port switching (§6.7, p. 8)

The switching limits apply over the recommended temperature range with
CL ≤ 100 pF unless otherwise stated.

| Parameter | Symbol | From | To | Min | Max | Unit |
|-----------|--------|------|----|-----|-----|------|
| Interrupt valid time | tIV | P port | INT | — | 4 | μs |
| Interrupt reset delay | tIR | SCL | INT | — | 4 | μs |
| Output data valid | tPV | SCL | P port | — | 200 | ns |
| Input data setup time | tPS | P port | SCL | 150 | — | ns |
| Input data hold time | tPH | P port | SCL | 1 | — | μs |

### Measurement conditions (Figures 7-1 and 7-2, pp. 12–13)

- SDA uses a 1 kΩ pull-up to VCC and a 50 pF load. The P-port test uses
  100 pF. Both loads include the probe and fixture.
- The input generator uses PRR ≤ 10 MHz, 50 Ω source impedance and rise
  and fall times ≤ 30 ns.
- For tPV, TI measures from 0.7 × VCC on SCL to the midpoint of the
  pin transition, one output and one transition at a time.
- Figure 7-2 shows setup relative to the rising ACK clock at 0.3 × VCC
  and hold relative to that edge at 0.7 × VCC.

## 6. Power-on reset

Rising VCC releases reset and initializes the writable registers and bus
state machine. A subsequent reset requires a supply cycle below the falling
threshold. There is no reset pin, software reset command or nonvolatile
register storage documented for this device (§§8.1 and 8.3.1, pp. 14–15,
Table 8-3, p. 19 and §10.1, pp. 27–28).

### POR trip points

| Source | Condition | Min (V) | Typ (V) | Max (V) |
| --- | --- | --- | --- | --- |
| §6.5, p. 7 | VPORR, rising | — | 1.2 | 1.5 |
| §6.5, p. 7 | VPORF, falling | 0.75 | 1 | — |
| Table 10-1, p. 27 | VPORR, rising | 1.033 | — | 1.428 |
| Table 10-1, p. 27 | VPORF, falling | 0.767 | — | 1.144 |

The §6.5 rising test specifies VI at VCC or GND with IO = 0. Table 10-1
covers −40 to 85 °C. Figure 10-4 shows POR hysteresis. TI does not explain
the different limits in the two tables. For a full reset, follow the
discharge to ground in Figure 10-1. Before I2C traffic, wait until VCC is
stable in the recommended 2.3–5.5 V operating range. The datasheet gives
no fixed post-threshold delay.

### Supply sequencing (Table 10-1, Figures 10-1 through 10-3, pp. 27–28)

| Parameter | Condition | Min | Max | Unit |
| --- | --- | --- | --- | --- |
| VCC_FT | Fall time, Figure 10-1 | 1 | 100 | ms |
| VCC_RT | Rise time, Figure 10-1 | 0.01 | 100 | ms |
| VCC_TRR_GND | Time before re-ramp from GND | 0.001 | — | ms |
| VCC_TRR_VPOR50 | Time before re-ramp from VPOR_MIN − 50 mV | 0.001 | — | ms |
| VCC_GH | Glitch level at 1 μs width | — | 1.2 | V |
| VCC_GW | Glitch width at half the supply voltage | — | — | μs |

Glitch depth and width interact. Table 10-1 leaves the width limit blank.
TI identifies bypass capacitance, source impedance and device impedance
as factors. Validate reset behavior on the actual board.

## 7. Register data paths

See the [register map](register_reference.md) for byte addresses, access
rights and defaults. Each bit index maps to the same pin across all four
pairs. For example, bit 3 in each Port 1 register concerns P13. The
datasheet uses I1.3, O1.3, N1.3 and C1.3 for this pin (Tables 8-3 through
8-7, pp. 19–20).

- The Configuration bit gates the output driver. In input mode both
  transistors are off and the approximately 100 kΩ pull-up biases an
  otherwise undriven pin high. In output mode Q1 or Q2 drives the level
  already in the output latch. The latch starts high at POR but can be
  preloaded while the pin is still an input.
- The Input Port register samples the pin in either direction. A write to
  it has no effect. TI does not specify the ACK response to such a write.
  Reading the Output Port returns the latch value.
- Figure 8-2 shows polarity applied to the sampled value on readback.
  The interrupt comparison uses a separate path. TI describes polarity
  inversion for inputs and does not specify an interrupt on a polarity write.
- Figure 8-1 places the input filter on the I2C lines and the low-pass
  filter on the interrupt path. It gives no debounce interval for P-port
  samples.

Sources are Figures 8-1 and 8-2, pp. 14–15, §8.3.2, p. 15 and
§8.5.2.3, p. 20.

## 8. I2C transfers

Write the command byte after the address with the write bit. Figure 8-7
sets bits 7–3 to zero and uses bits 2–0 to select one of eight registers.
Other command values are unspecified (§8.5.2.2, p. 19).

In the examples, S is START, Sr is repeated START and P is STOP. W and R
are the address byte with the low bit cleared and set respectively.
A is ACK and N is the controller's final NACK. For address `0x20`, W is
`0x40` and R is `0x41`.

```text
Output pair          S W A 02 A Port0 A Port1 A P
Configuration pair   S W A 06 A Cfg0  A Cfg1  A P
Input pair           S W A 00 A Sr R A Port0 A Port1 N P
Pointer park         S W A 02 A P
```

- A data burst alternates between the two registers in the selected pair,
  starting at either port. The chip specifies no byte-count limit. Selecting
  a different pair requires a new command. The library uses one or two data
  bytes per transfer, and up to 64 in `writeOutputSequence()`,
  `readInputSequenceBlocking()` and `readSelectedRegister()`.
- The output change follows the ACK clock for each byte. Reading the
  inputs also samples the ports separately. Account for the setup, hold and
  output-valid limits above when correlating pin changes with a bus trace.
- A subsequent read can use the stored selector. A repeated START during
  a read can change that selector to the register being accessed. For
  instance, a read starting at Port 1 can leave Port 0 selected if restarted
  during Port 0. TI does not describe the selector after a read that ends with
  STOP. The driver selects the starting register explicitly. Only
  `readSelectedRegister()` relies on the stored selector.
- TI shows STOP terminating transfers and describes the last acknowledged
  data in Figures 8-11 and 8-12. For a normal read the controller ACKs
  each intermediate byte and NACKs the final byte.

See §8.5.2.4 and Figures 8-8 through 8-12, pp. 21–23, Figure 7-2, p. 13
and SLVAFL0 §§4–5, pp. 4–5.

### Interrupt timing and erratum (§8.4.1, p. 16)

The open-drain INT output can signal a rising or falling input edge.
Each port's source resets independently on return to its original state
or during that port's read ACK/NACK pulse after the rising SCL edge.
A transition during this pulse can be missed or produce a short pulse.
Changing an output to an input can generate a false interrupt. Output
pins themselves do not generate change interrupts.

Writing to another device does not clear INT. However, §8.4.1.1 documents
a false clear when the last PCA9555 command was `0x00` and another target
acknowledges a read address. The command alone can create this condition
even if no input data was read. The command-only park above selects
`0x02` without changing the output latch. See the
[register reference](register_reference.md) for cleanup and bus ownership.

## 9. Board design examples

### Application circuit (§9.1.1, pp. 24–25)

Figure 9-1 uses address `0x24`, a 5 V supply and 10 kΩ pull-ups on SDA,
SCL and INT. P00 drives an LED through 2 kΩ. P02 and P03 control the
counter reset and switch. P01, P04–P07 and P10–P17 are inputs for the
sensor, alarm, switch and keypad. Table 9-1 lists 400 kHz and a 25 mA
sink rating. TI presents these as design examples. Check the actual
loads and rise times before using those values.

An unlit LED connected to VCC can bias the pin about 1.2 V below VCC in
TI's example, increasing supply current. Figures 9-2 and 9-3 illustrate
a 100 kΩ parallel pull-up path or an LED supply at least 1.2 V above
the expander supply. Check current limiting and pin voltages for each
operating state.

### Pull-up sizing (Figures 9-4 and 9-5, p. 26)

The rise-time limit sets a maximum resistance. At 400 pF, Figure 9-4
shows about 3 kΩ for Standard Mode (1 μs) and 0.9 kΩ for Fast Mode
(300 ns). Lower bus capacitance permits higher resistance.

For a pull-up rail above 2 V, Figure 9-5 uses
`Rp_min = (Vpullup − 0.4 V) / 3 mA`. This gives about 1.53 kΩ at 5 V
and 0.97 kΩ at 3.3 V. The figure's lower-voltage curve uses
`VOL = 0.2 × VCC` and 2 mA below the PCA9555 operating range.
Check that the permitted resistance ranges overlap for every participant.
For example, at 5 V and 400 pF the Fast Mode maximum is below the
minimum. Reduce capacitance or bus speed in that case.

### Layout (§11, p. 29)

TI recommends short connections to the local bypass and bulk capacitors,
wide power and ground traces and signal traces that fan out without
right-angle bends. Choose capacitances for the board. Values such as
0.1 μF and 10 μF are examples. The two-layer example routes
signals above a split power and ground plane. For dense layouts, TI
suggests separate internal power and ground planes with vias close to
the surface-mount pads.
