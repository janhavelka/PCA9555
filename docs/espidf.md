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

The [bring-up CLI](https://github.com/janhavelka/PCA9555/blob/main/examples/espidf_basic/README.md) uses `app_main()`,
`driver/i2c_master.h`, `esp_timer_get_time()` and `vTaskDelay()`. It creates
the bus before calling `bind()`. The startup check, `probe` and `scan` call
`i2c_master_probe()` directly. They check address response only and do not
update the driver's health counters. A timeout or bus error is distinct from
an address NACK.

The example adds a device handle on the first data transfer and reuses it
for subsequent transfers to the same address. Each callback returns one
terminal `TransportResult` without retrying. A setup failure before the
transfer reports `NOT_ATTEMPTED`. A failed native transmit or combined
write-read reports `MAY_HAVE_COMMITTED` because the error can leave the
failed phase unknown. After an input read, this distinction tells the
driver whether it owes [pointer parking](register_reference.md).

## Static checks

`python tools/check_idf_example_contract.py` checks component metadata,
native API references, command names, confirmation text and selected safety
guards. The two examples implement their own command parsers and output
formats. For example, native `settings` and `health` print the same summary.
The Arduino HIL runner expects Arduino-specific responses.

The [hardware runbook](hardware_validation.md) tracks outstanding
native console and hardware checks. Compilation and source checks alone
cannot establish interactive behavior on either target.
