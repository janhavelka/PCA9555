# ESP-IDF integration

## Component Boundary

The root `CMakeLists.txt` registers a C++17 component that compiles
`src/PCA9555.cpp` and exposes `include/`. The component has no Arduino or
Wire dependency. The manifest declares ESP32-S2 and ESP32-S3 with ESP-IDF
`>=5.5.5`. CI builds the native example on both targets with ESP-IDF 5.5.5 and 6.1.

The application owns the bus. Supply `Config::i2cWrite` and
`Config::i2cWriteRead` callbacks and a context that stays valid throughout
the binding. The [driver guide](../README.md) covers the callback contracts
and cooperative operations. Without `Config::nowMs`, health timestamps
remain zero.

## Native example

The [example](https://github.com/janhavelka/PCA9555/blob/main/examples/espidf_basic/main/main.cpp) is the same
diagnostic console as on Arduino, see the [examples guide](https://github.com/janhavelka/PCA9555/blob/main/examples/README.md).
`app_main()` only starts the port, the bus and the console. Their sources lie in
`examples/common/`, and nothing of them uses Arduino.

The shared bus in `examples/common/testkit/` uses `driver/i2c_master.h` with the
synchronous calls. `Pca9555Bus.h` turns its result into one `TransportResult`:
`NOT_ATTEMPTED` if the transfer was refused before the bus was touched or a probe
got no acknowledge, `MAY_HAVE_COMMITTED` after every other error. ESP-IDF uses the
same error for a missing acknowledge and for other causes, so a transfer with data
proves no absence. After an input read this tells the driver whether it owes
[pointer parking](register_reference.md).

The commands `probe 0x20` and `scan` send only the address and do not update the
health counters of the driver.

`sdkconfig.defaults` raises the receive buffer of USB CDC and the stack of the main
task. The console needs both.

## Static checks

`python tools/check_idf_example_contract.py` checks the component metadata, the
sources of the example and its settings. The native test `test_console` runs all
commands with a model of the chip. Compilation and these checks alone cannot
establish the behavior on a board, see the [hardware runbook](hardware_validation.md).
