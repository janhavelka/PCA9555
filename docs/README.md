# PCA9555 Documentation

This folder keeps durable public project documentation. The repository
[README](../README.md) owns lifecycle, transport, cooperative-operation,
error-handling, and migration guidance. Runnable behavior lives in `examples/`,
and API contracts live in Doxygen comments under `include/PCA9555/`.

## Documents

- [Register reference](register_reference.md) explains the register map,
  pair wrapping, raw access, interrupt handling and errata.
- [Chip notes](chip_notes.md) cover wiring, electrical limits, reset and layout.
- [Hardware validation](hardware_validation.md) records target evidence,
  HIL runner usage, serial constraints and [open gates](hardware_validation.md#open-gates).
- [ESP-IDF notes](espidf.md) cover component setup, transport ownership
  and static contract checks.
- [Datasheet reference](datasheet_extraction.md) collects page-cited electrical
  and timing tables with their test conditions. The TI datasheet remains
  authoritative.
- The [changelog](../CHANGELOG.md), [security policy](../SECURITY.md) and
  [contributing guide](../CONTRIBUTING.md) cover version history, reporting
  issues and validating changes.

The [2026 audit records](https://github.com/janhavelka/PCA9555/tree/2b065fa5a9330b29e3bff343cf4b8913716f74a4/docs)
are preserved in Git history.

## Generated API Reference

Run `doxygen Doxyfile` from the repository root, then open
`docs/doxygen/html/index.html`. The generated tree is ignored by Git and is not
part of the public package. Doxygen reads public headers and selected durable
guides. It deliberately excludes example implementation internals and HIL
reports so the API reference stays focused.

Missing public-symbol documentation and Doxygen documentation errors fail the
generation command. Parameter names and types remain visible in each generated
signature; longer ownership, timing, and failure contracts stay next to their
public declarations and in the root README.

## External References

- [TI PCA9555 product page](https://www.ti.com/product/PCA9555)
- [TI PCA9555 datasheet](https://www.ti.com/lit/ds/symlink/pca9555.pdf)
