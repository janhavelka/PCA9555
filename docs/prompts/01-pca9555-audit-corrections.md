# Implement and verify the PCA9555 audit corrections in one pass

Work in this repository as the lead embedded engineer. Implement the outstanding
corrections from [the audit review](../audit-review.md), add regression tests,
audit the integrated result, fix confirmed gaps, commit, push and verify CI.
Complete the work in this run. The review was committed at `112af21`. Check the
live tree first and preserve any equivalent fixes already present.

## Start with the repository

1. Read [AGENTS.md](../../AGENTS.md) and any applicable nested instructions.
   Fetch and inspect the current branch, upstream, divergence, status and local
   changes. Fast-forward only when safe. Record the starting SHA and existing
   edits. Stay on this branch in this worktree. Preserve unrelated work.
2. Read [the workflow](../../.github/workflows/ci.yml), `CONTRIBUTING.md`,
   `platformio.ini`, the current test registrations and relevant contract
   checkers before editing. Compare [December's report](../functional-audit-2026-12-25.md)
   and [September's resolutions](../CODE_AUDIT.md) with the review. Treat the
   review as the scope and verify its claims against the implementation.
3. Keep the framework-neutral C++17 driver, public API, error values, transport
   callbacks, lifecycle, health accounting and chip protocol behavior unchanged.
   Keep example policy in examples. Avoid unrelated refactors, new dependencies,
   version bumps, releases, tags and edits to generated files or CI triggers.
   Use fake serial and host tests. Do not flash a board or drive a real fixture.

## Delegate and integrate

Spawn three subagents with the repository instructions and the following
exclusive assignments. Have each first reproduce or substantiate the issue,
then implement, test and self-review its own changes. Require file and symbol
references, test results and remaining uncertainty. Schedule in waves if needed.

| Owner | Files and responsibility |
| --- | --- |
| HIL agent | `tools/run_i2c_hil.py` and `tools/test_run_i2c_hil_parser.py`. Own both runner corrections and their tests. |
| CLI agent | `examples/01_basic_bringup_cli/main.cpp` and focused CLI admission tests. Check ESP-IDF parity. Coordinate any test-file additions with the lead. |
| Contracts agent | `README.md`, Doxygen comments in `include/PCA9555/PCA9555.h`, and the O6 qualification in `docs/CODE_AUDIT.md`. Trace every statement to code or evidence. |
| Lead | Integrate the diff, own `docs/hardware_validation.md`, `CHANGELOG.md` and any shared test files. Verify cross-file behavior, run the final checks and handle Git and CI. |

Only the lead may mutate Git. Subagents must not create branches or worktrees,
stage, commit, push, stash, reset or overwrite others' changes. Serialize builds
that share PlatformIO output or generate files. If delegation is unavailable,
perform each assignment and a separate review pass yourself and disclose that.

## 1. Recover after destructive benchmark warmups

Trace `run()`, `run_aggregate_commands()`, `recovery_spec_for()`, `read_until()`,
`command_result_is_serial_anomaly()`, `aggregate_result()` and the summary writers.
Reproduce the first failed warmup with `allhigh confirm`. Before the fix a
framed failure sends no recovery, and a requested soak can still run.

- Use the existing recovery metadata and timeout override. Share the smallest
  practical per-command logic between warmups and measured benchmark/soak
  steps. Default and file-based setup plans already insert recovery in
  `build_command_sequence()`. Avoid double recovery, recursive recovery of
  `recover confirm`, new retries, and any weakening of opt-in or confirmation.
- After a primary with recovery metadata and established completion, issue
  exactly one configured recovery immediately, including after a framed failure
  or review result, before applying the failure limit. A correlated `prompt`
  or conclusive `expected_evidence` can establish completion. Preserve existing
  delayed-prompt handling. A timeout, lost serial connection or inconclusive
  `idle` alone cannot establish completion. Do not send further commands in
  that case. Report recovery pending when it was owed but could not be sent.
- Preserve the primary outcome even if recovery succeeds. Retain the recovery
  outcome separately, including dual failures. A failed, timed-out or
  inconclusive recovery must stop further dispatch even when the soak failure
  limit exceeds one. Distinguish an attempted but unconfirmed recovery from
  one never sent. Surface unresolved recovery in both Markdown and JSON,
  including when primary evidence fills the normal display limit. Keep evidence
  bounded and ensure pending recovery cannot yield exit code zero.
- Stop warmups on any serial anomaly after handling owed recovery. Skip
  measurement and any requested soak. Recheck the benchmark result before
  starting soak instead of relying only on the pre-benchmark setup flag.
  Keep the existing manual-review, dry-run and opt-in skip semantics.
- Count warmups by primary attempts. Keep their results identifiable and
  exclude their calls and durations from measured counts, failure statistics,
  latency and rate. Preserve measured accounting, where recovery currently
  contributes to `len(results)`. Do not pass the warmup count directly as an
  aggregate command limit. Do not count unsent recovery as a physical attempt.

### Required host regressions

Exercise the real `run(argv)` path. In the test, replace `import_serial_module`
and `open_serial_with_retries` before invoking the runner. Use `--port FAKE`,
a temporary `--out` folder, and `--commands` pointing to a file containing
`[]`. Reply to startup with `=== Driver Health ===\r\n> `. Use
`--benchmark-command "allhigh confirm" --benchmark-count 1 --benchmark-warmup 3`
and `--include-output-tests` unless the case says otherwise. To detect soak
leakage add `--soak-duration-s 1 --soak-max-commands 1 --soak-command-mix health`.
Record exact writes after startup.
Use bounded fake responses or a controlled clock. Restore all patched objects.
Register the tests in the existing explicit test list so CI executes them.

Here `A` means `allhigh confirm` and `R` means `recover confirm`.

| Scenario | Required observations |
| --- | --- |
| Three successful warmups, one measurement | `A R A R A R A R`. Only the last pair contributes to measured stats. |
| First warmup returns `Status: I2C_BUS` plus prompt | `A R`. Preserve the failure even if recovery passes. No measurement or requested soak. Exit nonzero. |
| Primary passes or fails, recovery fails or times out | `A R` only. Both outcomes visible. No further work. Exit nonzero. |
| Incomplete primary, timeout or unresolved idle | `A` only. Pending recovery visible in both summaries. Exit nonzero. |
| Conclusive delayed prompt and framed review | Test separately. Preserve accepted evidence completion. A framed anomaly gets recovery and stops the benchmark. |
| Zero warmups, failed measured primary with prompt | `A R`. Keep the existing measured recovery ordering test green. No later soak. |
| Measured timeout or failed soak recovery | No unsafe follow-on command, even with a higher soak failure limit. |
| Output opt-in absent, read-only command, or explicit recovery | No unauthorized write, spurious recovery or recursive recovery. Check a timeout override on both steps. |

Inspect actual exit codes, `summary.json` and `summary.md`. Verify failure and
pending details survive aggregation and truncation. Preserve the existing
bounded serial behavior and keep transcripts out of Git.

## 2. Bound Arduino mixed stress and fix the HIL warning

- In Arduino `processCommand()`, use the existing `MAX_STRESS_COUNT` for
  `stress_mix` before narrowing or calling `runStressMix()`. Keep confirmation
  before parsing, the default of 50, strict token and trailing-argument checks,
  and existing restoration logic. Keep `stress_mix [N] [confirm]` in help.
  State the inclusive range 1..10000 and default in the description and
  show the correct range in usage. Preserve ordinary `stress` behavior.
- Compare with native `cmdStressMix()` and `parseOptionalU32Confirm()`.
  Exercise the real Arduino admission code on the host with dispatch recorded
  instead of running the workload. Check confirmed counts 0, 1, 10000, 10001,
  `INT_MAX`, negative, overflow, malformed and extra tokens. Only valid inputs
  may reach dispatch. Verify omitted count gives 50 and missing confirmation
  gives a preview without I2C. Check ordinary stress bounds too. Prefer a
  small test of the actual parser over a duplicate implementation or a
  string-presence check. Keep test doubles outside the firmware and register
  regression coverage in an existing CI suite.
- In `FAULT_GUARD_COMMANDS`, correct only the stale `stress 0` expectation.
  Match the normalized warning `[W] Usage: stress <1..10000>` with literal
  dots. Test a literal transcript independent of the regex, ANSI stripping,
  wrong range, wildcard lookalike, old wording, extra error and timeout.
  The correct rejection must pass. Hard failures and timeouts must dominate.
  Keep the reviewed fault allowlist, safety checks, snapshots and default
  command sequence intact. Never add a confirmed oversized run to physical HIL.

## 3. Correct the contracts and evidence

| Review item | Required correction |
| --- | --- |
| O6 | Keep the one-byte, health-neutral `probe()` and conservative error mapping. Document that only proven address NACK becomes `DEVICE_NOT_FOUND`. On pinned Arduino-ESP32 3.3.11 with IDF 5.5.5, a nonempty write can return Wire 4 and `I2C_BUS` for an absent target. Distinguish the empty scanner write and native address-only probe. Verify the framework references in the review and the stub cases for Wire 2 and 4. Add a dated qualification beside September O6 linking to the review. Keep the historical record and physical disconnect gate honest. |
| D1 | In README “Typed synchronous APIs”, keep the complete cold-start example. Explain per-helper shadow prerequisites, full-mask preload, empty-mask guards, and reconciliation by matching explicit verification. Ordinary reads cannot silently adopt intent. `writePin()` needs the output shadow alone. |
| D11 | In `startVerifyImage()` Doxygen, distinguish zero-I/O admission from polling, which sends selectors `0x02`, `0x04`, `0x06` on a complete verification. It skips input reads and their park. Remove the pointer-preservation claim. |
| O4 | Make the README's verified-writes rule explicit. Require `kind == APPLY_IMAGE`, terminal phase in `{READ_INPUTS, POINTER_PARK}`, all writable bits in `completedPairs` and `mismatchPairs == PAIR_NONE`. Writes already set completion bits before readback. Test the first verification failure as a counterexample and retain late error and cleanup reporting. |
| O5 | In `readObservedState()` Doxygen, distinguish unchanged caller output on `NOT_INITIALIZED` or active-operation `BUSY` from partial samples after a transfer failure. Explain zero to three callbacks, current-call valid pairs and driver-wide uncertainty. Check prefilled output on both early exits. |

Use current native tests where they already prove these statements. Add focused
assertions for uncovered cases. Update the hardware runbook's recovery and
completion rules, and add concise entries under `[Unreleased]`. Preserve
published versions, historical results and open hardware gates. Leave resolved
findings, rejected proposals and deferred refactors alone.

## 4. Audit, verify and deliver

1. As lead, inspect the entire diff against the starting SHA, including tests
   and untracked additions. Check every row above against actual control flow.
   Spawn a fresh read-only reviewer who did not implement the changes. Ask them
   to try to disprove each fix, inspect unsafe dispatch, hidden failures, wrong
   counts, parser bypasses, test registration and contract drift. Require
   concrete counterexamples and file references. Resolve confirmed findings,
   rerun affected tests and have the reviewer recheck fixes. Record any
   disagreement and the evidence behind the decision.
2. Run the relevant CI commands locally. On Windows use the managed wrapper
   for all PlatformIO calls. If it is missing, follow `AGENTS.md`. Do not
   install another Core.

   ```powershell
   python scripts/generate_version.py check
   python tools/check_core_timing_guard.py
   python tools/check_cli_contract.py
   python tools/check_idf_example_contract.py
   python tools/check_hil_contract.py
   python tools/test_run_i2c_hil_parser.py
   .\scripts\pio.cmd test -e native
   .\scripts\pio.cmd run -e esp32s2dev
   .\scripts\pio.cmd run -e esp32s3dev
   doxygen Doxyfile
   git diff --check
   ```

   Run the package gate too. CI uses `python tools/check_package.py`. On
   Windows use `.\scripts\pio.cmd pkg pack . --output <temporary-directory>`
   and the checker's `archive_members`, `validate_members`, `extract_checked`
   and `compile_consumer` helpers on that archive. Verify audits and prompts
   stay outside the package. Check native IDF builds for both targets via the
   existing v5.4 CI jobs. Report unavailable local checks accurately.
3. Follow the repository's commit and push policy for each meaningful verified
   chunk. Stage only owned hunks, inspect the staged diff and run
   `git diff --cached --check`. No AI attribution. Confirm upstream sync.
   Treat this runner and firmware integration as a major change. Use existing
   CI for the exact final pushed SHA and wait for terminal results. Fix
   confirmed failures at source, repeat verification for the final SHA and
   never weaken checks or force-push.
4. Return a concise table mapping each correction to files, tests and verdict.
   Include the self-audit and independent review outcomes, commit IDs, final
   CI link and status, synchronization, skipped checks and remaining hardware
   uncertainty. Keep generated logs, temporary probes and build outputs out
   of the commit.
