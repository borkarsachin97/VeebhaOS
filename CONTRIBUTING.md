# Contributing to VeebhaOS

Thank you for contributing to **VeebhaOS**!

## Core Engineering Rules

1. **C99 & Zero Floating-Point in `sdk/`**: All core UI and SDK code must compile cleanly with `-std=c99` and no runtime `float`/`double` usage. See [No-FPU Policy](docs/architecture/no-fpu-policy.md).
2. **Capability Flags (`BOARD_HAS_*`) Only**: Never add chip-specific `#ifdef CONFIG_BOARD_*` checks inside `sdk/`. Declare capabilities in [`boards/board_config.h`](boards/board_config.h).
3. **Keep Vendor Code Out-of-Tree**: Proprietary SoC SDKs belong in external BSP repositories passed via `BSP_DIR=/path/to/bsp`. Third-party emulator/JVM cores belong as patches in [`ports/`](ports/README.md).
4. **Screen-Size Agnostic UI**: Derive layout from `LCD_WIDTH`, `LCD_HEIGHT`, `UI_TOP`, `UI_BOTTOM`, `UI_CONTENT_H`, and `UI_PAD` rather than hardcoded `176`/`220`.

## Before Opening a Pull Request

Run all checks locally:

```bash
make test -j$(nproc)
make asan -j$(nproc)          # Runs ASan + UBSan + LSan
cmake -B build_cmake -S . && cmake --build build_cmake -j$(nproc)
make BOARD=jio_f320b           # Optional if arm-linux-gnueabihf-gcc is installed
```

See [Coding Standards & Verification](docs/contributing/coding-standards.md) for naming conventions and details.
