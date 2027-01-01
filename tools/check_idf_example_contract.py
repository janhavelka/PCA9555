#!/usr/bin/env python3
"""The ESP-IDF example runs the shared console without Arduino, and its settings open the right port."""
from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
EXAMPLE = "examples/espidf_basic"
SHARED_SOURCES = ("Pca9555Console.cpp", "testkit/testkit_console.cpp")
NO_ARDUINO = (f"{EXAMPLE}/main/main.cpp", "examples/common/Pca9555Console.cpp", "examples/common/Pca9555Console.h",
              "examples/common/Pca9555Bus.h", "examples/common/BoardConfig.h")
FORBIDDEN_IDF_TOKENS = ("Arduino.h", "Wire.h", "TwoWire", "String", "Serial", "ArduinoCompat", "millis(", "delay(")
SETTINGS = {
    "sdkconfig.defaults": ("CONFIG_ESP_CONSOLE_USB_CDC_RX_BUF_SIZE=256", "CONFIG_ESP_MAIN_TASK_STACK_SIZE=6144"),
    "sdkconfig.defaults.esp32s2": ("CONFIG_ESP_CONSOLE_USB_CDC=y",),
    "sdkconfig.defaults.esp32s3": ("CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y",),
}


def fail(msg: str) -> None:
    print(f"IDF example contract FAILED: {msg}")
    raise SystemExit(1)


def read(name: str) -> str:
    path = ROOT / name
    if not path.is_file():
        fail(f"missing {name}")
    return path.read_text(encoding="utf-8")


def require_token(name: str, token: str) -> None:
    if token not in read(name):
        fail(f"{name} missing token '{token}'")


def main() -> int:
    read("CMakeLists.txt")
    read(f"{EXAMPLE}/CMakeLists.txt")
    require_token(f"{EXAMPLE}/main/main.cpp", 'extern "C" void app_main()')

    for name in NO_ARDUINO:
        code = re.sub(r"//.*", "", read(name))
        for token in FORBIDDEN_IDF_TOKENS:
            if token in code:
                fail(f"{name} contains Arduino token '{token}'")

    cmake = f"{EXAMPLE}/main/CMakeLists.txt"
    require_token(cmake, 'set(common "../../common")')
    for source in SHARED_SOURCES:
        require_token(cmake, f'"${{common}}/{source}"')
    require_token(cmake, 'include("${common}/testkit/testkit_git.cmake")')
    require_token(cmake, "testkit_git(${COMPONENT_LIB} PCA9555)")
    for name, lines in SETTINGS.items():
        for line in lines:
            require_token(f"{EXAMPLE}/{name}", line)

    for token in ("esp32s2", "esp32s3", "idf:"):
        require_token("idf_component.yml", token)

    print("IDF example contract PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
