# PCA9555 audit review

Reviewed 2026-12-28 against [`main` at `4dde892`](https://github.com/janhavelka/PCA9555/tree/4dde892a7db469b9fede4f2f388e192549ace093).

**Keep both December findings.** A destructive benchmark warmup can skip
fixture recovery (medium), and Arduino accepts oversized mixed stress runs
(low). The older report overstates Arduino probe diagnostics (O6). Review
also exposed a false failure in the HIL runner for `stress 0`.

No reviewed finding establishes an outstanding functional defect in the
framework-neutral driver. Four public documentation points merit clarification
in the tables below. They concern shadow prerequisites (D1), command pointer
changes (D11), proof of completed verification (O4) and rejected snapshot
requests (O5).

The [December audit](functional-audit-2026-12-25.md) examined `0cbaf97`.
The [September report](CODE_AUDIT.md) records resolutions through `29632b2`
(v3.0.3). Its “Open findings” heading preserves the original grouping.
I compared the [original findings](https://github.com/janhavelka/PCA9555/blob/079b90241ac787333c58660c91c5a131c252e9a3/docs/CODE_AUDIT.md)
with their `b6ed943` baseline and the subsequent changes. Driver, example,
test and HIL sources are unchanged since `29632b2`. The original report
mentions 80 discarded leads without listing them individually. This review
covers all 44 numbered items, five considered topics, the September follow-up
and both December findings.

## Issues to keep

### December 1 · Medium · Benchmark warmups skip recovery

**Confirmed.** After a clean setup, with output tests enabled, a positive
warmup count and a command carrying recovery metadata, the
[warmup loop](../tools/run_i2c_hil.py#L1901-L1945) sends only the primary
command. A framed failure ends the benchmark without requesting recovery.
Successful warmups also run back to back. The
[measured loop](../tools/run_i2c_hil.py#L1393-L1452) requests recovery before
applying its failure limit.

I ran the real `run()` with a fake serial connection, a valid startup health
reply, an empty setup plan, `--benchmark-command "allhigh confirm"` and one
measured sample. The table omits startup synchronization.

| Case | Commands sent after startup |
| --- | --- |
| First of three warmups returns `Status: I2C_BUS` and a prompt | `allhigh confirm` only. Exit 1. |
| Three successful warmups and successful measurement | Four `allhigh confirm` commands, then one `recover confirm`. |
| Zero warmups, failed measurement with prompt | `allhigh confirm`, then `recover confirm`. Exit 1. |
| Output tests disabled | Neither command. |
| Failed first warmup, one separately requested soak command | `allhigh confirm`, then `health`. The [soak decision](../tools/run_i2c_hil.py#L1947-L1975) still uses the earlier setup result. |

[Arduino `cmdAllHigh()`](../examples/01_basic_bringup_cli/main.cpp#L2105-L2112)
writes latches before directions. A later error can leave changes in place.
The host test demonstrates dispatch order only. It cannot establish which
writes committed or what the pins drove. The [fixture recovery image](hardware_validation.md#L70-L75)
does not restore arbitrary prior settings.

**Correction to the recommendation.** Record the primary and recovery outcomes
separately. Recover after a completed warmup even on a reported command error.
Stop subsequent work if recovery fails or command completion is uncertain.
The measured loop itself sends recovery after timeout, so copying it unchanged
would miss that distinction. A missing prompt alone is also an imprecise test
for lost framing. [`read_until()`](../tools/run_i2c_hil.py#L1245-L1260) accepts
complete expected evidence after an idle gap. [Existing tests](../tools/test_run_i2c_hil_parser.py#L785-L821)
distinguish this case from failure text without a prompt.

### December 2 · Low · Arduino accepts oversized mixed stress runs

**Confirmed.** I compiled the count-parsing paths from the two examples in a
temporary C++17 host harness with stand-ins for Arduino string and console
operations. The harness recorded dispatch in place of executing the workload.

| Confirmed `stress_mix` count | Arduino | Native ESP-IDF |
| --- | --- | --- |
| 0 | Reject | Reject |
| 1 and 10,000 | Dispatch | Dispatch |
| 10,001 and 2,147,483,647 | Dispatch | Reject |

[Arduino](../examples/01_basic_bringup_cli/main.cpp#L2700-L2743) checks
`INT_MAX` for `stress_mix` and 10,000 for ordinary `stress`.
[ESP-IDF](../examples/espidf_basic/main/main.cpp#L1656-L1676) caps mixed
stress at 10,000. Confirmation is still required. Setup can fail early.
Once setup succeeds, [the synchronous loop](../examples/01_basic_bringup_cli/main.cpp#L1745-L1828)
counts failures and continues until restoration. Each iteration can involve
several I2C transfers. Use the existing Arduino `MAX_STRESS_COUNT`
for mixed stress and check both sides of the limit before dispatch.

### O6 · Low · Arduino probe diagnosis remains adapter-dependent

**Partly resolved.** [`probe()`](../src/PCA9555.cpp#L492-L505) makes one
health-neutral command write selecting register `0x06`. It reports
`DEVICE_NOT_FOUND` only for an explicit address NACK. The
[Wire stub test](../test/test_basic.cpp#L2643-L2664) injects results 2 and 4
and correctly verifies both mappings. It cannot establish which result the
target supplies.

1. On Arduino-ESP32 3.3.11 the [HAL](https://github.com/espressif/arduino-esp32/blob/3.3.11/cores/esp32/esp32-hal-i2c-ng.c#L259-L276)
   uses `i2c_master_transmit` for one byte. Only an empty write uses the
   dedicated probe, as in the [Arduino scanner](../examples/common/I2cScanner.h#L77-L78).
2. The pinned ESP-IDF v5.5.5 [NACK path](https://github.com/espressif/esp-idf/blob/v5.5.5/components/esp_driver_i2c/i2c_master.c#L586-L606)
   can leave the synchronous transaction [without DONE status](https://github.com/espressif/esp-idf/blob/v5.5.5/components/esp_driver_i2c/i2c_master.c#L722-L733).
   That returns `ESP_ERR_INVALID_STATE`. The installed S2 and S3
   `libesp_driver_i2c.a` binaries both show this check in
   `s_i2c_transaction_start` (error `0x103`).
3. [Wire](https://github.com/espressif/arduino-esp32/blob/3.3.11/libraries/Wire/src/Wire.cpp#L445-L475)
   returns 4 for that error. The [adapter](../examples/common/I2cTransport.h#L85-L95)
   reports a bus error. A missing target can therefore produce `I2C_BUS`.

Keep the conservative error mapping. Narrow the September claim about
address diagnosis and verify it on a disconnected fixture before relying on
a particular error code. This limitation does not produce a successful probe.

### Additional finding · Low · The HIL runner rejects a correct stress warning

**Reproduced during A7 review.** With `--include-fault-tests`, the
[`stress 0` expectation](../tools/run_i2c_hil.py#L318) still looks for
`stress <positive count>`. [Arduino](../examples/01_basic_bringup_cli/main.cpp#L2728-L2739)
now prints `[W] Usage: stress <1..10000>` after color removal. Passing that
line and completion reason `prompt` to [`classify()`](../tools/run_i2c_hil.py#L1065-L1085)
returned `FAIL`. Match the current warning and add a test with that literal
response. The July hardware result predates the wording change.

## September findings, one by one

References below use line numbers at `4dde892` in the
[driver](../src/PCA9555.cpp), [header](../include/PCA9555/PCA9555.h),
[tests](../test/test_basic.cpp), [Arduino CLI](../examples/01_basic_bringup_cli/main.cpp),
[IDF CLI](../examples/espidf_basic/main/main.cpp) and [Wire adapter](../examples/common/I2cTransport.h).
“Fixed” refers to the source change. Hardware behavior still requires the
[open validation gates](hardware_validation.md#open-gates).

### Applied code findings

| ID | Verdict | Evidence and scope |
| --- | --- | --- |
| A1 | Fixed | A successful park could clear a failed read's health state when cleanup was owed. The original error still reached the caller. Only failed parks now update health. Driver 261–264, 456–463, tests 2194–2243. |
| A2 | Fixed | Re-establishing a pair clears stale live mismatch evidence. Uncertainty clearing already existed in the baseline. A retained comparison against a different caller image can legitimately disagree. Driver 273–284, tests 1558–1583, 1696–1743. |
| A3 | Fixed in native diagnostics | Startup and CLI probe use the [address-only API](https://docs.espressif.com/projects/esp-idf/en/v5.4/esp32s3/api-reference/peripherals/i2c.html#i2c-master-probe). Scan already did. Reject the initial recommendation to classify ambiguous transaction failures as address NACKs. IDF 143–190, 484, 519, 1704. |
| A4 | Fixed | IDF labels the second byte of an odd-start read with the wrapped partner, e.g. 3 then 2. IDF 659–662, 1933–1938. Tests 2331–2355 check byte order only. |
| A5 | Fixed with a different remedy | Restoring saved directions unconditionally could drive the diagnostic latch pattern. Both examples request all inputs on failed latch restore and allow one fallback on failed output-direction restore. Success depends on the bus. Arduino 334–428, IDF 705–779. |
| A6 | Fixed, impact qualified | Self-test and diagnostic setup failures now get phase-specific cleanup. All 16 pins can be outputs earlier. The normal Arduino bit test reaches cleanup with direction mask `0x0102`, leaving 14 outputs. Arduino 1493–1514, 1561–1628, 1745–1777, IDF 1228–1235, 1313–1320, 1405–1417, 1578–1591. |
| A7 | Fixed for ordinary stress | Both cap `stress` at 10,000. The separate mixed command and stale HIL expectation are covered above. Arduino 52, 2728–2743, IDF 57, 1522–1531. |
| A8 | Dead code removed | Both callers handled success before the mapper. No reachable zero-byte success was demonstrated. Wire 70–102, 149–153, 207–239. |
| A9 | Fixed, impact qualified | On success, IDF `pins` now uses five callbacks instead of 80, including one input-pair read and park. Sixteen prior reads do not prove sixteen actual INT transitions. IDF 595–628. |
| A10 | Fixed | Two zero-mask paths checked binding but skipped cooperative ownership. All nine now check both without needing a shadow. Driver 128–143, 1077–1087, 1161–1167, tests 1651–1694. |
| A11 | Fixed | A failed two-byte callback invalidates the pair centrally, including cooperative input reads. Driver 357–384, 765–794, tests 2218–2243. See O8 for rejected calls. |
| A12 | Fixed for reported inputs | Bare IDF `verbose` reports state. The numeric parser rejects `10` and trailing junk. It accepts numeric representations of 0 and 1 beyond the two literal spellings. IDF 337–354, 1940–1951. |

### Documentation findings

| ID | Verdict | Evidence and scope |
| --- | --- | --- |
| D1 | Original claim overstated, wording still too broad | The [old snippet](https://github.com/janhavelka/PCA9555/blob/b6ed943e3a0e150511e77f6a67cb9007f387f4c3/README.md#L146-L148) explicitly required prior apply. The [current cold start](../README.md#L148-L180) works, but `writePin` needs only the output shadow. Explicit verification can also establish matching pairs. Driver 606–617, 1033, 1077–1088. |
| D2 | Fixed | The [error table](../README.md#L125-L138) covers `CONFIG_REG_MISMATCH`, `UNSUPPORTED` and successful `IN_PROGRESS` admission. |
| D3 | Omission corrected | [Design summary](../README.md#L21-L27) gives the full snapshot cost. Three is the maximum. Rejection costs zero, and transfer failure can stop earlier. Driver 521–552. |
| D4 | Consolidated, evidence qualified | The [July record](hardware_validation.md#L17-L25) covers 22 CLI rejection cases and unchanged reported fields. It establishes neither physical fault injection nor analyzer-observed bus silence. |
| D5 | Resolved | [Chip notes](chip_notes.md) cover electrical wiring and link to the [register reference](register_reference.md#interrupt-and-errata-notes) for INT servicing and pointer parking. |
| D6 | Resolved | [Project guidance](../AGENTS.md#role-and-target) names all three build boundaries and the repository layout. The stale wording was local to the role and layout sections. |
| D7 | Editorial, resolved | The baseline diff for [the extraction](datasheet_extraction.md) removes 13 heading prefixes without changing technical content. |
| D8 | Editorial, resolved | The [index](README.md#documents) describes the extraction as a technical reference. |
| D9 | Resolved | [Contributor gates](../CONTRIBUTING.md#L29-L34) include the native IDF build and the Windows wrapper. |
| D10 | Resolved | [IDF notes](espidf.md#static-checks) describe textual checks. December 2 illustrates why matching command names cannot prove identical limits. |
| D11 | Partly resolved | Header 268–282 documents admission and apply's input read. Line 277 still claims verification leaves the command pointer alone. Polling selects `0x02`, `0x04` and `0x06` even though it skips input reads and parking. Driver 371–375, 414–420, 714–751. |
| D12 | Resolved for active requests | Header 284–295 and driver 639–674, 832–926 distinguish immediate termination from `IN_PROGRESS` while a park is owed. Cleanup needs a positive poll budget. |
| D13 | Superseded | The first log omitted changes and endorsed A3's ambiguous mapping. The [3.0.3 entry](../CHANGELOG.md#L22-L108) records the correction. Read its broader claims with the A1, A9, D1 and O6 qualifications here. |

### Findings originally marked open

| ID | Verdict | Evidence and scope |
| --- | --- | --- |
| O1 | Fixed, high severity overstated | Equality with cached intent suppressed seven requested updates. Nonzero requests now reassert the pair and propagate errors. A successful write alone cannot verify the entire device image. Tests 1616–1649. |
| O2 | Setup addressed, runtime unverified | IDF 81–133, 1960–1973 selects UART, USB CDC or USB Serial/JTAG. CDC uses the startup VFS. Neither the claimed prompt rate nor universal console failure was measured. [Board validation remains open](hardware_validation.md#open-gates). |
| O3 | Refuted | Even at the baseline, `activeRequestId()` exposed the retained ID. Consume the terminal result once before rebinding. Discarding it at detach would violate the contract. Header 236–244, 302–303, tests 2543–2578. |
| O4 | Correct behavior, clarify README | The original auditor withdrew the success proposal. An input or park error fails the entire apply. The [README](../README.md#L253-L259) mentions the late phase in prose. Require `terminalPhase` of `READ_INPUTS` or `POINTER_PARK` explicitly when inferring verified writes. Even a failed first verification can have every writable completion bit and no mismatch. Header 169–173, driver 682–724, tests 896–958. |
| O5 | Fixed, narrow the header | Partial snapshots on transfer failure contain driver-wide uncertainty. Unbound and busy rejections leave the caller's object untouched, so “on failure” in header 261–263 is too broad. Driver 521–552, tests 1019–1077. |
| O6 | Partly resolved | The one-write probe is real. Target-specific address diagnosis remains limited as detailed above. |
| O7 | Fixed | Establishment, invalidation and settings snapshots mirror driver uncertainty. A later matching scalar read cannot clear a whole-pair contradiction. Driver 267–284, 319–355, 1371–1374, tests 1719–1742. |
| O8 | Fixed | A bus-silent rejection preserves the old sample and timestamp. An attempted pair read that fails invalidates it. Driver 357–384, tests 1745–1783. |
| O9 | Portability fix | Wire result 3 now allows for command acceptance. On the pinned ESP32, `endTransmission(false)` stages the command. The stub can inject 3 there, while a zero-byte `requestFrom` is the relevant ambiguous receive path. Wire 207–225, tests 2598–2641. |
| O10 | Both test gaps closed | Tests 1696–1743 exercise uncertainty, full-pair rewrite and resumed cached writes. Tests 1785–1801 force an odd-register mismatch using a value equal to the low byte. These were coverage gaps. |

### Refactoring proposals

| ID | Disposition | Reason |
| --- | --- | --- |
| R1 | Partly applied | Three helpers reject invalid pair masks. The remaining comparison callers pass one pair constant each. No failing public path justifies new pointer accessors. Driver 273–296, 606–621, 723, 737, 751, tests 16–36. |
| R2 | Applied differently | Pair helpers infer the pair from the register, eliminating contradictory inputs. Driver 35–43, 414–429. |
| R3 | Optional, deferred | Writes, verification and final comparison record different evidence and transitions. No behavioral defect follows from using a switch. Driver 681–763. |
| R4 | Applied | Port selection and byte splicing use shared helpers. Driver 45–59, 1010–1015, 1132–1147. |
| R5 | Applied | One helper handles scalar writable-port reads. Driver 441–454, 1026, 1158, 1245. |
| R6 | Applied | Poll evaluates its supplied timestamp once and divides the budget among callbacks. Driver 846–911. |
| R7 | Reject removal | With 3 ms remaining, eight callbacks at the 1 ms minimum would exceed the allowance. Fair-share rounding alone cannot enforce the limit. Driver 886–910, tests 2515–2541. |
| R8 | Applied | Both examples call `portOf()` and `bitOf()` directly. Arduino 678–679, IDF 616–617. |
| R9 | Reject removal | Standalone observations and retained results need evidence independent of later driver changes. Removing public fields also breaks callers. Header 73–87, 169–190, driver 623–636. |

### Other items explicitly considered

| Item | Disposition |
| --- | --- |
| Shadow adoption | Retain caller intent. Ordinary reads can fence a shadow. Explicit verification against caller expectations can reconcile it. Driver 299–355, 606–617. |
| Extraction size | Editorial preference. The [reference](datasheet_extraction.md#1-source-documents) identifies its sources. This review did not revalidate every extracted value. |
| `Err::OFFLINE` | Reserved for source compatibility in [Status.h](../include/PCA9555/Status.h#L25-L51). No current driver emission is expected. |
| `MAX_ADDRESS` and `NUM_REGISTER_PAIRS` | Published [chip constants](../include/PCA9555/CommandTable.h#L70-L73) can be useful to callers without internal use. |
| Stress confirmation | Both ordinary stress commands now run without confirmation and may service INT through input reads. Both mixed commands require confirmation. Arduino 2700–2744, IDF 1522–1532, 1656–1675. |

### September follow-up checks

The second review revisited A3, A5, A6, A10, R8 and O2 above. Its remaining
CLI observations also check out with one wording qualification.

- **Long register read fixed.** IDF 1910–1917 skips five characters for
  `rreg ` and nine for `read reg `.
- **Confirmation scope clarified.** IDF 490–513 marks each mutating mask
  spelling. Some other long and short aliases share a suffix in help, so the
  claim that every spelling has its own marker is too broad. Ordinary stress
  confirmation is covered separately above.

## Verification limits

The native suite passed 74/74 with `.\scripts\pio.cmd test -e native`.
The version, core, CLI, IDF and HIL checks, host parser tests, Doxygen and
packaged consumer passed. The parser suite covers measured recovery but does
not catch the warmup omission or the stale `stress 0` warning.

The chip checks used TI
[PCA9555 SCPS131J, revised March 2021](https://www.ti.com/lit/ds/symlink/pca9555.pdf),
§8.4.1.1 for the interrupt erratum, §8.5.2.2 and Table 8-3 for command
selection, and §8.5.2.4.2 for paired reads. No board was flashed. No physical
pin state, electrical timing or interactive console behavior was measured.
