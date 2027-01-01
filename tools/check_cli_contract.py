#!/usr/bin/env python3
"""Rules of the examples and of the hardware document that no compiler sees.

The table of the console proves its commands at compile time, the test test_console runs them.
"""
from __future__ import annotations

import configparser
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
ARDUINO_MAIN = "examples/01_basic_bringup_cli/main.cpp"
IDF_MAIN = "examples/espidf_basic/main/main.cpp"
# The shared parts in testkit/ are the only code that touches Wire, i2c_master.h or a serial port.
OWN_TRANSPORT = r"\bWire\.(?!h>)|TwoWire|endTransmission|i2c_master|driver/i2c|Serial\.(?:read|available)|fgets"


def fail(msg: str) -> None:
    print(f"CLI contract FAILED: {msg}")
    raise SystemExit(1)


def read(name: str) -> str:
    path = ROOT / name
    if not path.is_file():
        fail(f"missing {name}")
    return path.read_text(encoding="utf-8")


def check_hardware_document() -> None:
    """Nobody may claim more than the evidence shows."""
    text = read("docs/hardware_validation.md")
    for phrase in ("tools/run_pca9555_hil.py", "hil_logs/", "no identity register", "shared-bus evidence", "| PARTIAL"):
        if phrase not in text:
            fail(f"docs/hardware_validation.md must say {phrase!r}")
    if "hil_logs/" not in read(".gitignore").splitlines():
        fail(".gitignore must have hil_logs/")
    both = (text + read("README.md")).lower()
    for what in ("hardware validation", "field-grade validation", "industry-grade validation", "production validation", "hardware tests"):
        if f"{what} passed" in both:
            fail(f"nothing proves the claim \"{what} passed\"")


def main() -> int:
    for path in (ROOT / "examples").rglob("*"):
        if "testkit" in path.parts or path.suffix not in (".cpp", ".h"):
            continue
        name = path.relative_to(ROOT).as_posix()
        code = re.sub(r"//.*", "", read(name))
        if found := re.search(OWN_TRANSPORT, code):
            fail(f"{name} must use the shared bus and port, not {found.group()!r}")
        if re.search(r"while\s*\(\s*!\s*Serial", code):
            fail(f"{name} must not wait for Serial: on the ESP32-S2 it stays false without RTS")

    for name in (ARDUINO_MAIN, IDF_MAIN):
        text = read(name)
        for token in ("Pca9555Console console({port, bus, PCA9555::GIT_COMMIT, PCA9555::GIT_STATUS,",
                      "console.start();", "console.poll();"):
            if token not in text:
                fail(f"{name} must run the shared console: {token!r}")
        if len(text.splitlines()) > 40:
            fail(f"{name} must stay thin, commands belong into Pca9555Console.cpp")

    # DTR only with TinyUSB, which sends nothing without it. For all others DTR and RTS select reset and boot mode.
    config = configparser.ConfigParser(inline_comment_prefixes=(";",))
    config.read_string(read("platformio.ini"))
    if (config["env"]["monitor_rts"], config["env"]["monitor_dtr"], config["env"]["monitor_eol"]) != ("0", "0", "LF"):
        fail("[env] must have monitor_rts = 0, monitor_dtr = 0 and monitor_eol = LF")
    for section in config.sections():
        if not section.startswith("env:"):
            continue
        env = config[section]
        if env.get("monitor_rts", "0") != "0" or env.get("monitor_eol", "LF") != "LF":
            fail(f"[{section}] must not change monitor_rts or monitor_eol")
        if (env.get("monitor_dtr", "0") == "1") != ("ARDUINO_USB_MODE=0" in env.get("build_flags", "")):
            fail(f"[{section}] needs monitor_dtr = 1 with ARDUINO_USB_MODE=0, and only then")

    check_hardware_document()
    print("CLI contract PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
