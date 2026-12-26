# PCA9555 functional bug audit

2026-12-25 · [`main` at `0cbaf9732760`](https://github.com/janhavelka/PCA9555/commit/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8)

**2 confirmed functional bugs.**

## Scope and evidence

Framework-independent driver and public contracts, Arduino and native ESP-IDF examples including transport adapters, diagnostic setup and restoration, and Arduino serial HIL execution and result classification.

Read the complete core implementation and cross-checked transport evidence, pair wrapping, cached RMW, cancellation, timeout, mandatory pointer cleanup and result retention against public declarations and targeted existing tests. No confirmed core issue emerged. Executed a host-only probe of the extracted HIL run() function with a fake serial session and a failing mutating benchmark warmup. Its recorded command sequence was only allhigh confirm, and the runner returned FAIL without attempting recovery despite recovery metadata. Arduino mixed stress admission and the corresponding native limit were checked statically. No physical fixtures or SDK runtime were exercised.

The native Unity test binary passed all 74 tests with none ignored. It was built directly from the driver and test sources with MinGW GCC 15.1 on Windows.

[`src/PCA9555.cpp:149-265`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/src/PCA9555.cpp#L149-L265) · [`src/PCA9555.cpp:267-439`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/src/PCA9555.cpp#L267-L439) · [`src/PCA9555.cpp:456-553`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/src/PCA9555.cpp#L456-L553) · [`src/PCA9555.cpp:555-940`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/src/PCA9555.cpp#L555-L940) · [`src/PCA9555.cpp:1006-1357`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/src/PCA9555.cpp#L1006-L1357) · [`include/PCA9555/PCA9555.h:73-87`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/include/PCA9555/PCA9555.h#L73-L87) · [`include/PCA9555/PCA9555.h:167-190`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/include/PCA9555/PCA9555.h#L167-L190) · [`README.md:226-305`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/README.md#L226-L305) · [`examples/common/I2cTransport.h:90-220`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/examples/common/I2cTransport.h#L90-L220) · [`examples/01_basic_bringup_cli/main.cpp:1694-1875`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/examples/01_basic_bringup_cli/main.cpp#L1694-L1875) · [`examples/espidf_basic/main/main.cpp:143-250`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/examples/espidf_basic/main/main.cpp#L143-L250) · [`tools/run_i2c_hil.py:1060-1102`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/tools/run_i2c_hil.py#L1060-L1102) · [`tools/run_i2c_hil.py:1317-1483`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/tools/run_i2c_hil.py#L1317-L1483) · [`tools/run_i2c_hil.py:1901-1945`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/tools/run_i2c_hil.py#L1901-L1945)

## 1. Failed destructive benchmark warmup skips fixture recovery

**Medium severity.** The runner can leave a test fixture in an altered state after a failed warmup. This requires an explicitly enabled output test with recovery metadata. Actual pin state was not measured.

[`docs/hardware_validation.md:70-75`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/docs/hardware_validation.md#L70-L75) · [`tools/run_i2c_hil.py:673-701`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/tools/run_i2c_hil.py#L673-L701) · [`tools/run_i2c_hil.py:797-807`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/tools/run_i2c_hil.py#L797-L807) · [`tools/run_i2c_hil.py:1414-1444`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/tools/run_i2c_hil.py#L1414-L1444) · [`tools/run_i2c_hil.py:1901-1928`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/tools/run_i2c_hil.py#L1901-L1928)

**Reproduction** Benchmark allhigh confirm with output tests enabled and the default nonzero warmup count. Have the first warmup fail after its output-latch write commits, for example when the direction write fails. The fake serial probe produced this control-flow outcome directly.

**Observed behavior** The warmup path invokes only the primary command and breaks on failure. Unlike the measured aggregate path, it never issues the recovery command specified by the command metadata. The fixture can retain the mutated latch or direction state at the end of the run. Successful warmup iterations also bypass recovery between commands.

**Recommended fix** Apply the aggregate recovery policy to warmup commands. When serial framing is intact, attempt the fixture recovery and record its outcome even if the primary command fails. If framing is lost, stop sending commands and report recovery as pending.

**Regression test** Use a fake serial session to assert `allhigh confirm` followed by `recover confirm` for successful and failed warmups with complete responses. Verify a missing prompt stops dispatch. Record failed recovery and abort subsequent measurement.

## 2. Arduino mixed stress accepts counts above the native CLI limit

**Low severity.** The two example parsers accept different counts. A confirmed, unusually large Arduino run can delay restoration and further input until its loop ends. The ordinary `stress` command retains its limit.

[`examples/01_basic_bringup_cli/main.cpp:52-52`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/examples/01_basic_bringup_cli/main.cpp#L52-L52) · [`examples/01_basic_bringup_cli/main.cpp:1779-1823`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/examples/01_basic_bringup_cli/main.cpp#L1779-L1823) · [`examples/01_basic_bringup_cli/main.cpp:2700-2718`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/examples/01_basic_bringup_cli/main.cpp#L2700-L2718) · [`examples/01_basic_bringup_cli/main.cpp:2826-2832`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/examples/01_basic_bringup_cli/main.cpp#L2826-L2832) · [`examples/espidf_basic/main/main.cpp:53-57`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/examples/espidf_basic/main/main.cpp#L53-L57) · [`examples/espidf_basic/main/main.cpp:1656-1675`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/examples/espidf_basic/main/main.cpp#L1656-L1675) · [`docs/CODE_AUDIT.md:90`](https://github.com/janhavelka/PCA9555/blob/0cbaf9732760c3c72bd1bbffb51050ee7c817ff8/docs/CODE_AUDIT.md#L90)

**Reproduction** Trace the Arduino parser with stress_mix 2147483647 confirm against a fake backend. Stop at dispatch. The native ESP-IDF parser rejects that input with a 10,000-cycle limit.

**Observed behavior** After explicit confirmation and successful setup the Arduino CLI accepts positive counts up to `INT_MAX`. It runs that many iterations synchronously before restoring the fixture and accepting further input. An iteration can make several calls or fail early. Arduino `stress` and native `stress_mix` enforce a 10,000 limit.

**Recommended fix** Apply the existing MAX_STRESS_COUNT limit to the Arduino mixed stress admission and report the same accepted count range as the native command.

**Regression test** Exercise confirmed mixed stress counts 0, 1, 10000, 10001 and INT_MAX. Verify out-of-range commands perform no I2C and both example implementations enforce identical limits.
