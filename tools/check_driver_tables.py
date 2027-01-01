#!/usr/bin/env python3
"""Compare the driver tables with the code.

1. Every constant of CommandTable.h has a literal row in the native test, and
   every test function runs.
2. The header table of writing calls names exactly the calls that write.
3. Every chip function of the data sheet has its README row, and each row names
   existing calls or says why there is none.
4. Every declared public call has a definition.
5. The console uses every public call.

The check then breaks its own input in memory. Each fault must be found.
"""
from __future__ import annotations

import collections
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parents[1]
HEADER = "include/PCA9555/PCA9555.h"
TEST = "test/test_driver/test_basic.cpp"
CONSOLE = "examples/common/Pca9555Console.cpp"
CONSTANT_RE = re.compile(r"^static constexpr uint(?:8|16)_t (\w+)\s*=", re.MULTILINE)
ROW_RE = re.compile(r'^\s*CONSTANT\((\w+), (?:0x[0-9A-F]+|\d+)U, "[^"]+"\)', re.MULTILINE)
BODY_RE = re.compile(
    r"^[\w:]+(?: [\w:]+)* \*?PCA9555::(\w+)\([^;{]*?\)(?: const)? \{(\n.*?^|[^\n]*)\}$",
    re.MULTILINE | re.DOTALL,
)
INLINE_RE = re.compile(r"\b(\w+)\([^;{}]*\)(?: const)?\s*\{([^{}]*)\}")
CALL_RE = re.compile(r"\b(\w+)\s*\(")
NAME_RE = re.compile(r"(\w+)\(\)")
DECLARATION_RE = re.compile(r"\b(\w+)\([^;{}()]*\)(?: const)?\s*;")
DEFINITION_RE = re.compile(
    r"^[\w:]+(?: [\w:]+)* \*?PCA9555::(\w+)\([^;{}()]*\)(?: const)? \{", re.MULTILINE
)

# TI SCPS131J, read independently of the README: section and function with the
# call that must stand in the row. None: the driver has no call for it.
CHIP_FUNCTIONS = {
    "§8.3.1 Power-on reset": None,
    "§8.3.1 Power-on values": "checkPorDefaults",
    "§8.3.2 Pin as input or output": "setDirection",
    "§8.4.1 Interrupt output INT": None,
    "§8.4.1 Clear an interrupt by reading the port": "clearInterrupts",
    "§8.4.1.1 Interrupt erratum": "applyInterruptErrataWorkaround",
    "§8.5.1 General call": None,
    "§8.5.2.1 Eight addresses": "bind",
    "§8.5.2.2 Command byte for eight registers": "readRegister",
    "§8.5.2.2 Read without a command byte": "readSelectedRegister",
    "§8.5.2.3 Input port registers": "readInputs",
    "§8.5.2.3 Output port registers": "writeOutputs",
    "§8.5.2.3 Polarity inversion registers": "setPolarity",
    "§8.5.2.3 Configuration registers": "setConfiguration",
    "§8.5.2.4 Register pairs": "writeRegisters",
    "§8.5.2.4.1 Many data bytes in one write": "writeOutputSequence",
    "§8.5.2.4.2 Many data bytes in one read": "readInputSequenceBlocking",
}

# Calls that the console reaches under another name, or whose value it has from another call.
SAME_CALLS = {
    "begin": "bind",
    "consecutiveFailures": "getSettings",
    "driverState": "getSettings",
    "end": "detach",
    "isInitialized": "isBound",
    "lastError": "getSettings",
    "lastErrorMs": "getSettings",
    "lastOkMs": "getSettings",
    "shadowValidPairs": "getSettings",
    "state": "getSettings",
    "uncertainPairs": "getSettings",
}

texts: dict[str, str] = {}


class CheckFailed(Exception):
    pass


def read(path: str) -> str:
    if path not in texts:
        texts[path] = (ROOT / path).read_text(encoding="utf-8")
    return texts[path]


def without_comments(text: str) -> str:
    return re.sub(r"//[^\n]*|/\*.*?\*/", "", text, flags=re.DOTALL)


def fail(message: str) -> None:
    raise CheckFailed(message)


def compare(what: str, expected: set[str], found: set[str]) -> None:
    if expected != found:
        fail(f"{what}: missing {sorted(expected - found)}, unknown {sorted(found - expected)}")


def check_constants() -> int:
    constants = CONSTANT_RE.findall(read("include/PCA9555/CommandTable.h"))
    test = without_comments(read(TEST))
    rows = ROW_RE.findall(test)
    if not constants or len(rows) != len(set(rows)):
        fail("no constants found or a constant has two rows")
    compare("constants in the test table", set(constants), set(rows))
    compare("tests that run", set(re.findall(r"^void (test_\w+)\(", test, re.MULTILINE)),
            set(re.findall(r"\bRUN_TEST\((\w+)\)", test)))
    return len(rows)


def public_calls() -> tuple[set[str], str]:
    text = read(HEADER)
    start = text.index("class PCA9555 {")
    public = text[start:text.index("\n private:", start)]
    code = without_comments(public)
    declared = set(re.findall(r"\b(\w+)\([^;{]*\)(?: const)?\s*(?:;|\{)", code))
    return declared - {"PCA9555"}, code


def writing_calls(public: set[str], header_code: str) -> set[str]:
    bodies: dict[str, str] = {}
    for name, body in BODY_RE.findall(without_comments(read("src/PCA9555.cpp"))):
        bodies[name] = bodies.get(name, "") + body
    for name, body in INLINE_RE.findall(header_code):
        bodies.setdefault(name, body)
    writers = {name for name, body in bodies.items() if "_config.i2cWrite(" in body}
    if not writers:
        fail("no write callback found in the driver source")
    while True:
        more = {
            name for name, body in bodies.items()
            if name not in writers and writers & set(CALL_RE.findall(body))
        }
        if not more:
            break
        writers |= more
    # A start call writes nothing itself, but it decides what poll() writes.
    return (writers & public) | {name for name in public if name.startswith("start")}


def check_writers(public: set[str], header_code: str) -> int:
    rows = re.findall(r"^/// \| (.+?) \| .+? \| .+? \|$", read(HEADER), re.MULTILINE)
    listed = {name for row in rows for name in NAME_RE.findall(row)}
    compare("writing calls in the header table", writing_calls(public, header_code), listed)
    return len(listed)


def check_chip_functions(public: set[str]) -> int:
    header = read(HEADER)
    helpers = set(CALL_RE.findall(without_comments(header[:header.index("class PCA9555 {")])))
    visible = re.sub(r"<!--.*?-->", "", read("README.md"), flags=re.DOTALL)
    section = visible.split("\n## Chip Functions\n", 1)
    if len(section) != 2:
        fail("README has no chip function table")
    rows = re.findall(r"^\| (§\S+) \| (.+?) \| (.+?) \|$", section[1].split("\n## ", 1)[0],
                      re.MULTILINE)
    found = [f"{place} {re.split('[,:]', function)[0]}" for place, function, _ in rows]
    compare("chip functions in the README", set(CHIP_FUNCTIONS), set(found))
    if len(found) != len(CHIP_FUNCTIONS):
        fail("a chip function has two rows")
    for key, (place, function, calls) in zip(found, rows):
        names = set(NAME_RE.findall(calls))
        if CHIP_FUNCTIONS[key] is not None and CHIP_FUNCTIONS[key] not in names:
            fail(f"{key}: {CHIP_FUNCTIONS[key]}() is missing")
        if names - public - helpers:
            fail(f"{place} {function}: unknown calls {sorted(names - public - helpers)}")
        if not names and not calls.startswith("No call: "):
            fail(f"{place} {function}: neither a call nor a reason")
    return len(rows)


def check_definitions(header_code: str) -> int:
    code = header_code + without_comments(read("include/PCA9555/Config.h"))
    code = re.sub(r"\{[^{}]*\}", "{}", code)  # An inline body is no declaration.
    declared = collections.Counter(DECLARATION_RE.findall(code))
    defined = collections.Counter(DEFINITION_RE.findall(without_comments(read("src/PCA9555.cpp"))))
    if not declared or declared - defined:
        fail(f"declared without a definition: {sorted(declared - defined)}")
    return sum(declared.values())


def check_console(public: set[str]) -> int:
    used = set(re.findall(r"(?:\bchip\(\)|\bd|\bother)\.(\w+)\(|PCA9555::(\w+)\)", without_comments(read(CONSOLE))))
    names = {name for pair in used for name in pair if name} & public
    compare("public calls in the console", public, names | {
        name for name, same in SAME_CALLS.items() if same in names})
    return len(public)


def check_all() -> str:
    public, header_code = public_calls()
    constants = check_constants()
    writers = check_writers(public, header_code)
    functions = check_chip_functions(public)
    definitions = check_definitions(header_code)
    calls = check_console(public)
    return (f"{constants} constants, {writers} writing calls, {functions} chip functions, "
            f"{definitions} definitions, {calls} calls in the console")


def must_find(path: str, old: str, new: str, message: str) -> None:
    original = read(path)
    broken = re.sub(old, lambda _: new, original, count=1, flags=re.MULTILINE)
    if broken == original:
        fail(f"negative control changed nothing: {old}")
    texts[path] = broken
    try:
        check_all()
    except CheckFailed as error:
        if message not in str(error):
            fail(f"negative control for '{message}' found something else: {error}")
    else:
        fail(f"negative control not found: {message}")
    finally:
        texts[path] = original


def main() -> int:
    source = "src/PCA9555.cpp"
    int_row = r"^\| §8\.4\.1 \| Clear an interrupt .*\n"
    try:
        summary = check_all()
        must_find("README.md", int_row, "", "missing ['§8.4.1 Clear an interrupt")
        must_find("README.md", int_row, "<!-- | §8.4.1 | Clear an interrupt by reading the port\n"
                  "| §8.4.1 | Clear an interrupt by reading the port | `clearInterrupts()` |\n-->\n",
                  "missing ['§8.4.1 Clear an interrupt")
        must_find("README.md", int_row, "| §8.3.1 | Power-on reset | No call: twice. |\n",
                  "missing ['§8.4.1 Clear an interrupt")
        must_find("README.md", int_row,
                  "| §8.4.1 | Clear an interrupt by reading the port | `probe()` |\n",
                  "clearInterrupts() is missing")
        must_find("README.md", r"^\| §8\.3\.1 \| Power-on values \| ",
                  "| §8.3.1 | Power-on values | `noSuchCall()`, ", "['noSuchCall']")
        must_find(HEADER, r"^/// \| probe\(\) .*\n", "", "missing ['probe']")
        must_find(HEADER, r"^/// \| probe\(\) ", "/// | probe(), bind() ", "unknown ['bind']")
        must_find(HEADER, r"^  Status probe\(\);", "  Status probe(); Status clearAll();",
                  "definition: ['clearAll']")
        must_find(TEST, r"^ *CONSTANT\(ERRATA_SAFE_CMD.*\n", "", "missing ['ERRATA_SAFE_CMD']")
        must_find(TEST, r"^( *)CONSTANT\(ERRATA_SAFE_CMD, 0x02U", "/*\nCONSTANT(ERRATA_SAFE_CMD, 0x02U*/",
                  "missing ['ERRATA_SAFE_CMD']")
        must_find(TEST, r"^ *RUN_TEST\(test_command_table_matches_the_data_sheet\);\n", "",
                  "missing ['test_command_table_matches_the_data_sheet']")
        must_find(source, r"^Status PCA9555::invalidateDeviceState\(", "Status invalidateDeviceState(",
                  "definition: ['invalidateDeviceState']")
        must_find(source, r"^Status PCA9555::probe\(\) \{", "Status PCA9555::detach() { return writeOutputs(PortData{}); }\n"
                  "Status PCA9555::probe() {", "missing ['detach', 'end']")
        must_find(source, r"^Status PCA9555::invalidateDeviceState\(", "Status PCA9555::other(",
                  "definition: ['invalidateDeviceState']")
        must_find(source, r"^Status PCA9555::readPin\(Pin pin, bool", "Status PCA9555::other(Pin pin, bool",
                  "definition: ['readPin']")
        must_find(CONSOLE, r"chip\(\)\.writeOutputSequence\(", "other(", "missing ['writeOutputSequence']")
    except CheckFailed as error:
        print(f"Driver table check FAILED: {error}")
        return 1
    print(f"Driver table check PASSED: {summary}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
