"""Tests a PCA9555 on a board over its console. Usage: python tools/run_pca9555_hil.py --help

The board runs examples/01_basic_bringup_cli or examples/espidf_basic. docs/hardware_validation.md says what to wire and how
to start. A case drives a pin only with --allow-load.
"""
import sys

from testkit import BASE, main, row

PINS = [f"P{pin // 8}{pin % 8}" for pin in range(16)]
ALL = 0xFFFF
POWER_ON = dict(outputs="0xffff", polarity="0x0000", directions="0xffff")
OTHER = dict(outputs="0x35c6", polarity="0x0ff0", directions="0x00ff")      # differs from the power-on values in each byte, what SET_OTHER sets


# ---------------------------------------------------------------- steps
def ask(command, code="OK", effect="none", more=None, **fields):
    return dict(command=command, expect=dict(code=code, effect=effect, fields=fields), **more or {})


def put(command, fields=None, **after):
    """A command that changes the chip, and the settings that must then differ."""
    return dict(command=command, expect=dict(effect="changed", fields=fields or {}), after=after)


def refused(code, *commands):
    return [ask(command, code) for command in commands]


def quiet(*steps):
    """Nothing of this uses a transfer of the driver."""
    return [ask("health", more=dict(save="health")), *steps, ask("health", more=dict(same="health"))]


LOOK = ask("config", more=dict(save="at"))      # the settings that the judges of the next steps compare with
SET_OTHER = put("apply 0x35c6 0x0ff0 0x00ff confirm", **OTHER)
# for cases after which the driver does not know the chip until init or apply, also because the chip has started again
DRIVER = dict(state=["status"], own=["known"], free=["state", "uncertain"])
READY = ask("status", state="READY", known="all", uncertain="none")


# ---------------------------------------------------------------- judges: None if good, else what is wrong. A KeyError or ValueError is wrong too
WORDS = dict(level=dict(low=0, high=1), latch=dict(low=0, high=1), direction=dict(out=0, **{"in": 1}), inverted=dict(no=0, yes=1))      # of one pin
OF_PIN = dict(inputs="level", outputs="latch", directions="direction", polarity="inverted")


def values(answer, keys):
    """(value, its first pin, number of pins) for each pin, port or chip. Each row of the answer must have each of these keys."""
    for key in keys:
        found = [text for name, text in answer.items() if name.split(".")[0] == key]
        if len(found) != int(answer["rows"]):
            raise ValueError(f"{key} stands in {len(found)} of {answer['rows']} rows")
        for text in found:
            if key in WORDS:
                yield WORDS[key][text], PINS.index(answer["pin"]), 1
                continue
            first, count = (8 * int(answer["port"]), 8) if key == "value" else (0, 16)
            if not 0 <= int(text, 0) < 1 << count:
                raise ValueError(f"{key}={text} is no value of {count} pins")
            yield int(text, 0), first, count


def judges(open_low, open_high):
    """The levels of the inputs in the bench file: these pins are surely high, these may be high."""
    def expected(saved, pair):
        """(what the chip must show for this pair of registers, the pins for which this is known)"""
        at = {name: int(saved["at"][name], 16) for name in POWER_ON}
        if pair != "inputs":
            return at[pair], ALL
        return (at["outputs"] & ~at["directions"] | open_high & at["directions"]) ^ at["polarity"], ~at["directions"] | ~(open_low ^ open_high)

    def shows(pair, *keys):
        """Each pin in the answer is as the settings say. An output has the level of its latch, polarity inverts what is read.
        keys: what this command shows, if it is not the name of the pair."""
        def judge(answer, saved):
            want, known = expected(saved, pair)
            found = list(values(answer, keys or [pair]))
            wrong = [f"{PINS[pin]} on: {value:#x}, {want >> pin & (1 << count) - 1:#x} wanted" for value, pin, count in found
                     if (value ^ want >> pin) & known >> pin & (1 << count) - 1]
            return ", ".join(wrong) or (None if found else "no value")
        return judge

    def registers(first, count=1):
        """The bytes of an answer are those of this register, of the other one of its pair, and again."""
        def judge(answer, saved):
            want, known = expected(saved, ("inputs", *POWER_ON)[first // 2])
            found = bytes.fromhex(answer.get("data") or answer["value"][2:])
            good = all(not (byte ^ want >> port) & known >> port & 0xFF for byte, port in ((byte, 8 * ((first ^ n) & 1)) for n, byte in enumerate(found)))
            return None if good and len(found) == count else f"{found.hex()} from register {first} on, {count} bytes wanted, the settings are {saved['at']}"
        return judge

    def table(answer, saved):
        """The command "pins" shows the same as config and read."""
        (levels, known), at = expected(saved, "inputs"), {name: int(saved["at"][name], 16) for name in POWER_ON}
        for pin, name in enumerate(PINS):
            bit = {key: value >> pin & 1 for key, value in dict(at, levels=levels, known=known).items()}
            good = [f"{name} {'input' if bit['directions'] else 'output'}, {level}, latch {'high' if bit['outputs'] else 'low'}{', inverted' * bit['polarity']}"
                    for level in ("low", "high") if not bit["known"] or level == ("low", "high")[bit["levels"]]]
            if answer[f"pin.{pin}"] not in good:
                return f"{answer[f'pin.{pin}']!r}, {good} wanted"
        return None
    return shows, registers, table


# ---------------------------------------------------------------- the plan
def plan(bench):
    address, ranges, others = bench["probe"]["addr"], bench.get("ranges", {}), [x["addr"] for x in bench["other_devices"]]
    everybody = sorted([address, *others])
    empty = next((a for a in (f"0x{n:02x}" for n in range(0x27, 0x1F, -1)) if a not in everybody), None)
    shows, registers, table = judges(*ranges.get("inputs", [0, ALL]))
    safe_outputs, safe_directions = (f"0x{ranges.get(name, [ALL])[0]:04x}" for name in ("safe_outputs", "safe_directions"))

    OFF = dict(release=dict(directions="0xffff"), safe=dict(outputs=safe_outputs, directions=safe_directions))      # what they change
    off = next((command for command in bench["off"] if command in OFF), "release")

    LEVELS = [LOOK, ask("read", more=dict(judge=shows("inputs")))]

    def readings(command, pair):
        """All rows that read this pair of registers, for the chip, each port and each pin."""
        return [LOOK, ask(command, more=dict(judge=shows(pair))),
                *(ask(f"{command} port {port}", port=str(port), more=dict(judge=shows(pair, "value"))) for port in range(2)),
                *(ask(f"{command} pin {pin}", pin=name, more=dict(judge=shows(pair, OF_PIN[pair]))) for pin, name in enumerate(PINS))]

    def drive(command, **after):
        """A command that changes settings, then the level of each pin."""
        return [put(command, **after), *LEVELS]

    PARKED = [ask("read"), ask("reg next 1", more=dict(judge=registers(2)))]        # the pointer is not at the inputs, where a read of another chip clears INT
    EACH_SAMPLE = shows("inputs", "min_inputs", "max_inputs")

    def stress(count, **more):
        return dict(command=f"stress {count}", job=True, limit_ms=count * 250 + 20000, expect=dict(fields=dict(ok=str(count), failed="0")), judge=EACH_SAMPLE, **more)

    def by_hand(command, *polls, code="OK", effect="none", end=None, beside=(), more=None, **fields):
        """An operation that only "op poll" moves on. polls: (transfers, effect). beside: steps after the first poll.
        end: what ends it, else the last poll does. more: keys of the step that waits for its answer."""
        steps = [ask(f"op poll {n}", effect=what, transfers=str(n)) for n, what in polls]
        return [dict(command=command, job="steps"), *steps[:1], *beside, *steps[1:], *([end] if end else []),
                ask(None, code, effect, more, **fields)]

    not_tested = [("color", "only changes the text for people"),
                  ("INT", "its level needs a meter, a scope or a wire to the ESP32. Here it is only cleared"),
                  ("levels during a change", "that no pin drives a level in between that nobody wants needs a scope, test/test_console tests the order of the writes"),
                  ("current and voltage of an output", "need a load and a meter"),
                  ("restart of the chip", "needs a switched supply. The soak cases find one that happens"),
                  ("start of the ESP32 while pins drive", "needs a person at the reset button"),
                  ("the other addresses", "a run tests the address of the bench file")]
    if "inputs" not in ranges:
        not_tested.append(("level of the pins that are inputs", "no range inputs in the bench file"))
    if not empty:
        not_tested.append(("start without a chip", "all eight addresses are in use"))
    return dict(
        library="PCA9555", chip="PCA9555", start_writes="none",
        commands=BASE + [
            row("read", "-", "clears"),
            row("read port", "<port:0..1>", "clears"),
            row("read pin", "<pin:0..15>", "clears"),
            row("read fast", "<count:1..32>", "clears"),
            row("pins", "-", "clears"),
            row("int clear", "-", "clears"),
            row("park", "-", "read"),
            row("out", "-", "read"),
            row("out port", "<port:0..1>", "read"),
            row("out pin", "<pin:0..15>", "read"),
            row("out", "<value:0..65535>", "load"),
            row("out port", "<port:0..1> <value:0..255>", "load"),
            row("out pin", "<pin:0..15> <low|high>", "load"),
            row("out set", "<mask:0..65535>", "load"),
            row("out clear", "<mask:0..65535>", "load"),
            row("out toggle", "<mask:0..65535>", "load"),
            row("out mask", "<mask:0..65535> <values:0..65535>", "load"),
            row("out fast", "<data:hex 2..64>", "load"),
            row("release", "-", "setting"),
            row("safe", "-", "setting"),
            row("dir", "-", "read"),
            row("dir port", "<port:0..1>", "read"),
            row("dir pin", "<pin:0..15>", "read"),
            row("dir", "<value:0..65535>", "load"),
            row("dir port", "<port:0..1> <value:0..255>", "load"),
            row("dir pin", "<pin:0..15> <in|out>", "load"),
            row("dir in", "<mask:0..65535>", "load"),
            row("dir out", "<mask:0..65535>", "load"),
            row("drive", "<mask:0..65535> <values:0..65535>", "load"),
            row("allhigh", "-", "load"),
            row("alllow", "-", "load"),
            row("pol", "-", "read"),
            row("pol port", "<port:0..1>", "read"),
            row("pol pin", "<pin:0..15>", "read"),
            row("pol", "<value:0..65535>", "setting"),
            row("pol port", "<port:0..1> <value:0..255>", "setting"),
            row("pol pin", "<pin:0..15> <on|off>", "setting"),
            row("pol set", "<mask:0..65535>", "setting"),
            row("pol clear", "<mask:0..65535>", "setting"),
            row("init", "-", "setting"),
            row("config", "-", "read"),
            row("last"),
            row("apply", "<outputs:0..65535> <polarity:0..65535> <directions:0..65535>", "load"),
            row("verify", "<outputs:0..65535> <polarity:0..65535> <directions:0..65535>", "read"),
            row("por", "-", "read"),
            row("invalidate", "-", "setting"),
            row("health"),
            row("unbind", "-", "setting"),
            row("reg", "<reg:0..7>", "clears"),
            row("reg", "<reg:0..7> <count:1..2>", "clears"),
            row("reg select", "<reg:0..7>", "read"),
            row("reg next", "<count:1..64>", "clears"),
            row("wreg", "<reg:2..5> <value:0..255>", "load"),
            row("wreg", "<reg:2..5> <value:0..255> <next:0..255>", "load"),
            row("scan", "-", "read"),
            row("probe", "<addr:0x08..0x77>", "read"),
            row("addr"),
            row("addr", "<addr:0x20..0x27>"),
            row("busrecover", "-", "bus"),
            row("op"),
            row("op apply", "<outputs:0..65535> <polarity:0..65535> <directions:0..65535>", "load"),
            row("op verify", "<outputs:0..65535> <polarity:0..65535> <directions:0..65535>", "read"),
            row("op read", "-", "clears"),
            row("op poll", "<transfers:0..255>", "setting"),
            row("op timeout", "-", "setting"),
            row("stress", "<count:1..100000>", "clears"),
            row("walk", "<ms:0..1000>", "load"),
            row("sweep", "<ms:0..1000>", "load"),
            row("selftest", "-", "load"),
        ],
        config=dict(
            read=["config"],
            set=dict(addr="addr {addr}", used="init", known="init",             # only in cases with the state addr or status
                     outputs="apply {outputs} {polarity} {directions} confirm",  # the pins let go before the latches change
                     polarity="pol {polarity}", directions="apply {outputs} {polarity} {directions} confirm")),
        cases=[
            # ------------------------------------------------ only looks
            dict(id="start", kind="check", steps=[
                ask("status", state="READY", known="all", uncertain="none", job="none"),
                ask("addr", addr=address, used=address), ask(f"addr {address}", addr=address, used=address),
                ask("op", active="no", result_waits="no"), ask("health", state="READY", failures="0"),
                dict(command="help allhigh", expect=dict(fields={"class": "load", "confirm": "yes"})),
                ask("cancel", stopped="none")]),
            dict(id="bus", kind="check", steps=quiet(                            # none of them counts
                dict(command="scan", job=True, limit_ms=60000, expect=dict(fields=dict(
                    found=str(len(everybody)), **{f"addr.{i}" if others else "addr": a for i, a in enumerate(everybody)}))),
                ask("probe", addr=address, identity="none"), ask(f"probe {address}", addr=address),
                *([ask(f"probe {empty}", "I2C_NACK_ADDR")] if empty else []))),
            dict(id="settings", kind="check", steps=[
                *readings("out", "outputs"), *readings("dir", "directions"), *readings("pol", "polarity"),
                LOOK, ask("last", differ="none", more=dict(same="at", free=["chip", "inputs", "differ", "read_ms"])),
                dict(command="por", judge=lambda answer, saved: None if answer["all_inputs"] == ("yes" if saved["at"]["directions"] == "0xffff" else "no") else "wrong")]),
            dict(id="inputs", kind="check", steps=[
                *readings("read", "inputs"), ask("read fast 32", rows="32", more=dict(judge=shows("inputs"))), ask("pins", more=dict(judge=table)),
                ask("read pin 010", pin="P12"), ask("int clear"), ask("park"), stress(100)]),        # a number with 0 in front is decimal
            dict(id="registers", kind="check", steps=[
                LOOK, *(ask(f"reg {n}", more=dict(judge=registers(n))) for n in range(8)), *(ask(f"reg {n} 2", more=dict(judge=registers(n, 2))) for n in range(8)),
                ask("reg select 7"), ask("reg next 64", more=dict(judge=registers(7, 64))), ask("reg select 2"), ask("reg next 1", more=dict(judge=registers(2))), *PARKED]),
            # ------------------------------------------------ changes no pin
            dict(id="known", kind="check", steps=[ask("init"), READY]),         # if somebody has typed invalidate or wreg, the cases after it could not put that back
            dict(id="polarity", kind="write", field="polarity", test_values=["0x35c6", "0xca39"], during=[
                *LEVELS, ask("pins", more=dict(judge=table)), *readings("pol", "polarity"), *readings("read", "inputs"),
                *drive("pol 0x00ff", polarity="0x00ff"), *drive("pol port 1 0x81", polarity="0x81ff"), *drive("pol port 0 0x7e", polarity="0x817e"),
                *drive("pol pin 9 on", polarity="0x837e"), *drive("pol pin 6 off", polarity="0x833e"), *drive("pol set 0x3001", polarity="0xb33f"),
                *drive("pol clear 0x8038", polarity="0x3307"), *drive("pol 0xffff", polarity="0xffff"), *PARKED, *drive("pol 0", polarity="0x0000"), *PARKED]),     # one of them differs from the latches
            dict(id="driver", kind="check", **DRIVER, steps=[
                ask("invalidate", more=dict(after=dict(known="none"))), *refused("SHADOW_INVALID", "pol set 1"),
                put("pol 0x5a3c", polarity="0x5a3c", known="polarity"), ask("init", more=dict(after=dict(known="all"))), READY,
                ask("unbind", more=dict(after=dict(known="none"))), ask("status", state="UNINIT"), *refused("NOT_INITIALIZED", "read", "pol 0"), ask("config", chip=address),
                ask("init", more=dict(after=dict(known="all"))), READY]),
            *([dict(id="absent", kind="check", state=["addr"], own=["addr", "used"], steps=[
                ask(f"probe {empty}", "I2C_NACK_ADDR"),                          # else init would start the driver for a chip of somebody else
                ask(f"addr {empty}", addr=empty, used=address), ask("init", "I2C_ERROR"), ask("status", state="UNINIT"), ask("addr", addr=empty, used="none"),
                *refused("NOT_INITIALIZED", "read"), ask(f"addr {address}"), ask("init"), READY])] if empty else []),
            dict(id="by_hand", kind="check", **DRIVER, steps=[
                LOOK, *by_hand("op verify {outputs} {polarity} {directions}", (1, "none"), (2, "none"), outcome="SUCCEEDED", differ="none", beside=[
                    *refused("BUSY", "read", "pol 0", "op read"), ask("op", active="yes", phase="VERIFY_POLARITY"), ask("status", job="op verify"), ask("op poll 0", transfers="0")]),
                *by_hand("op read", (1, "none"), (1, "none"), outcome="SUCCEEDED", park="OK", more=dict(judge=shows("inputs"))),
                *by_hand("op verify {outputs} {polarity} {directions}", (1, "none"), code="TIMEOUT", outcome="TIMED_OUT", end=ask("op timeout")),
                *by_hand("op verify {outputs} {polarity} {directions}", (1, "none"), code="CANCELLED", outcome="CANCELLED", end=ask("cancel", stopped="op verify")),
                *refused("NO_JOB", "op poll 1", "op timeout"), ask("op", active="no", result_waits="no"), READY, dict(wait_ms=0, after={})]),
            dict(id="cancel", kind="check", steps=[
                LOOK, dict(command="stress 100000", job=True, limit_ms=25020000, cancel_ms=1000, expect=dict(code="CANCELLED", fields=dict(failed="0")), judge=EACH_SAMPLE),
                ask("result", name="stress"), ask("status", job="none")]),
            # ------------------------------------------------ pins drive
            dict(id="latches", kind="check", steps=[
                put("release", directions="0xffff"), *drive("out 0x35c6 confirm", outputs="0x35c6"), *readings("out", "outputs"),      # a latch does not reach an input
                *drive("dir 0 confirm", directions="0x0000"), *drive("out port 1 0x0f confirm", outputs="0x0fc6"), *drive("out port 0 0x5a confirm", outputs="0x0f5a"),
                *drive("out pin 0 high confirm", outputs="0x0f5b"), *drive("out pin 11 low confirm", outputs="0x075b"), *drive("out set 0xa004 confirm", outputs="0xa75f"),
                *drive("out clear 0x0110 confirm", outputs="0xa64f"), *drive("out toggle 0xff01 confirm", outputs="0x594e"),
                *drive("out mask 0x0ff0 0x0a50 confirm", outputs="0x5a5e"), *drive("out fast 00ffff00693c confirm", outputs="0x3c69")]),
            dict(id="directions", kind="check", steps=[
                put("release", directions="0xffff"), put("out 0x35c6 confirm", outputs="0x35c6"), *drive("dir 0xa5c3 confirm", directions="0xa5c3"), *readings("dir", "directions"),
                ask("pins", more=dict(judge=table)), *drive("dir port 0 0x55 confirm", directions="0xa555"), *drive("dir port 1 0x3c confirm", directions="0x3c55"),
                *drive("dir pin 10 out confirm", directions="0x3855"), *drive("dir pin 1 in confirm", directions="0x3857"), *drive("dir in 0xc000 confirm", directions="0xf857"),
                *drive("dir out 0xf000 confirm", directions="0x0857"), *drive("drive 0x00ff 0x00a5 confirm", outputs="0x35a5", directions="0x0800"), ask("por", all_inputs="no")]),
            dict(id="levels", kind="check", steps=[                              # each pin alone, so a bridge between two pins is found too
                *drive("allhigh confirm", outputs="0xffff", directions="0x0000"), *drive("alllow confirm", outputs="0x0000"),
                *(step for pin in range(16) for step in drive(f"out {1 << pin} confirm", outputs=f"0x{1 << pin:04x}")),
                *(step for pin in range(16) for step in drive(f"out {ALL ^ 1 << pin} confirm", outputs=f"0x{ALL ^ 1 << pin:04x}")),
                put("out 0x35c6 confirm", outputs="0x35c6"), *drive("pol 0xffff", polarity="0xffff"), *drive("pol 0x5a0f", polarity="0x5a0f"),
                *readings("read", "inputs"), ask("pins", more=dict(judge=table)), ask("read fast 2", rows="2", more=dict(judge=shows("inputs")))]),
            dict(id="image", kind="check", **DRIVER, steps=[
                put("apply 0x35c6 0x0ff0 0x00ff confirm", dict(outcome="SUCCEEDED", done="all", differ="none", uncertain="none", park="OK"), **OTHER), *LEVELS,
                ask("verify {outputs} {polarity} {directions}", outcome="SUCCEEDED", differ="none"),
                ask("verify 0x35c6 0x0ff1 0x00fe", "VERIFY_MISMATCH", outcome="MISMATCH", differ="polarity+directions"),
                put("apply 0xca39 0xf00f 0xff00 confirm", outputs="0xca39", polarity="0xf00f", directions="0xff00", known="all"), *LEVELS, READY]),
            dict(id="raw", kind="check", **DRIVER, steps=[
                put("release", directions="0xffff"), put("apply 0 0 0xffff confirm", outputs="0x0000", polarity="0x0000"),
                put("wreg 2 0xc6 confirm", outputs="0x00c6", known="polarity+directions"), *refused("SHADOW_INVALID", "out set 1 confirm"),
                put("wreg 3 0x35 confirm", outputs="0x35c6"), put("wreg 4 0xf0 confirm", polarity="0x00f0", known="directions"), put("wreg 5 0x0f confirm", polarity="0x0ff0"),
                LOOK, *(ask(f"reg {n}", more=dict(judge=registers(n))) for n in range(8)),
                put("wreg 2 0x12 0x34 confirm", outputs="0x3412", known="outputs+directions"), put("wreg 5 0x9a 0xbc confirm", polarity="0x9abc", known="all"),
                put("wreg 3 0x56 0x78 confirm", outputs="0x5678"), put("wreg 4 0xde 0xf0 confirm", polarity="0xf0de"), READY]),     # 3 and 5: then back to 2 and 4
            dict(id="apply_by_hand", kind="check", **DRIVER, steps=[
                SET_OTHER, *by_hand("op apply 0xca39 0xf00f 0xff00 confirm", (3, "changed"), (3, "none"), (2, "none"), effect="changed", outcome="SUCCEEDED", done="all", park="OK"),
                dict(wait_ms=0, after=dict(outputs="0xca39", polarity="0xf00f", directions="0xff00")), *LEVELS,
                *by_hand("op apply 0x35c6 0x0ff0 0x00ff confirm", (1, "changed"), code="CANCELLED", effect="changed", outcome="CANCELLED", end=ask("cancel", stopped="op apply")),
                SET_OTHER, READY]),
            dict(id="off", kind="check", **DRIVER, steps=[
                *drive("allhigh confirm", outputs="0xffff", directions="0x0000"), *drive("release", directions="0xffff"),
                put("alllow confirm", outputs="0x0000", directions="0x0000"),                                                 # also while an operation runs
                *by_hand("op apply 0xffff 0 0 confirm", (1, "changed"), code="CANCELLED", effect="changed", end=ask(off, effect="changed")),
                dict(wait_ms=0, after={"outputs": "0xffff", **OFF[off]}),
                put("alllow confirm", outputs="0x0000", directions="0x0000"), ask("unbind"), ask("release", effect="changed", addr=address),      # and without a driver
                ask("init"), dict(wait_ms=0, after=dict(directions="0xffff")),
                put("drive 0x0ff0 0x0a50 confirm", outputs="0x0a50", directions="0xf00f"), put("safe", **OFF["safe"]), READY]),
            dict(id="walk", kind="test", command="walk 20 confirm", limit_ms=20000),
            dict(id="sweep", kind="test", command="sweep 20 confirm", limit_ms=20000),
            dict(id="selftest", kind="test", command="selftest confirm", limit_ms=30000, expect=dict(fields=dict(rows="5"))),
            dict(id="cancel_walk", kind="check", steps=[
                SET_OTHER, dict(command="walk 1000 confirm", job=True, limit_ms=30000, cancel_ms=1500, expect=dict(code="CANCELLED", effect="changed", fields=dict(restored="yes")), after={})]),
            # ------------------------------------------------ bus and refusals
            dict(id="busrecover", kind="check", steps=[put("busrecover confirm"), *LEVELS, READY]),
            dict(id="refused", kind="check", steps=quiet(
                *refused("BAD_ARGUMENT", "read port 2", "read pin 16", "read pin -1", "read fast 0", "read fast 33", "out pin 16", "dir port 2", "pol pin 16", "verify 0 0", "reg 8",
                         "reg 0 3", "reg select 8", "reg next 0", "reg next 65", "probe 0x07", "addr 0x1f", "addr 0x28", "stress 0", "stress 100001"),
                *refused("UNKNOWN_COMMAND", "reset", "READ", "wpin 010 1", "recover confirm"))),
            dict(id="refused_setting", kind="check", steps=[
                *quiet(*refused("BAD_ARGUMENT", "pol 65536", "pol -1", "pol port 2 0", "pol port 0 256", "pol pin 16 on", "pol pin 0 high", "pol set", "release 1", "op poll 256")),
                dict(wait_ms=0, after={})]),
            dict(id="refused_load", kind="check", steps=[*quiet(
                *refused("CONFIRM_MISSING", "allhigh", "alllow", "out 0", "out pin 0 low", "dir 0", "dir pin 0 out", "drive 1 1", "apply 0 0 0", "wreg 2 0", "walk 0", "selftest"),
                *refused("BAD_ARGUMENT", "out 65536 confirm", "out port 2 0 confirm", "out port 0 256 confirm", "out pin 16 low confirm", "out pin 0 1 confirm", "dir pin 0 2 confirm",
                         "drive 1 confirm", "apply 0 0 confirm", "wreg 1 0 confirm", "wreg 6 0 confirm", "wreg 2 256 confirm", "out fast 0 confirm", "walk 1001 confirm"),
                *refused("INVALID_PARAM", "out fast 00ff00 confirm")), dict(wait_ms=0, after={})]),
            dict(id="refused_bus", kind="check", steps=[*quiet(*refused("CONFIRM_MISSING", "busrecover")), dict(wait_ms=0, after={})]),
            # ------------------------------------------------ for a long time
            dict(id="inputs_long", kind="soak", **DRIVER, cycles=10, cycle_ms=2000, fresh="the driver counts each good transfer, and stress compares all settings in each sample", cycle=[
                ask("health", more=dict(save="health")), put("pol 0x5a3c", polarity="0x5a3c"), *LEVELS, stress(250, after={}), put("pol 0xa5c3", polarity="0xa5c3"), *LEVELS,
                ask("health", total_failed=[0, 0], more=dict(minus="health", after={}))]),      # all settings again, so a restart in the last steps is found too
            dict(id="outputs_long", kind="soak", **DRIVER, cycles=10, cycle_ms=4000, fresh="each level is another one than before", cycle=[
                dict(wait_ms=0, after={}), ask("health", more=dict(save="health")), SET_OTHER, *LEVELS,      # apply writes all, so first all settings are compared
                *(step for pattern in ("0x5555", "0xaaaa") for step in drive(f"drive 0xffff {pattern} confirm", outputs=pattern, directions="0x0000")),
                put("out port 1 0x0f confirm", outputs="0x0faa"), put("dir pin 3 in confirm", directions="0x0008"), put("out toggle 0xffff confirm", outputs="0xf055"), *LEVELS,
                stress(250, after={}), *by_hand("op apply 0xca39 0xf00f 0xff00 confirm", (3, "changed"), (5, "none"), effect="changed"),
                dict(wait_ms=0, after=dict(outputs="0xca39", polarity="0xf00f", directions="0xff00")), *LEVELS,
                *(put(command, **OFF.get(command, {})) for command in bench["off"]),     # so that no load is on for too long
                ask("health", total_failed=[0, 0], more=dict(minus="health"))]),
            dict(id="end", kind="check", command="health", expect=dict(fields=dict(state="READY", failures="0"))),
        ],
        not_restorable=["An interrupt that waited before the run is cleared by the first read of the inputs."],
        not_tested=not_tested,
    )


if __name__ == "__main__":
    sys.exit(main(dict(normal=plan), __file__))
