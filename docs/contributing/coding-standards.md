# VeebhaOS Coding Standards & Verification

All contributions to VeebhaOS v2.0 must adhere to strict embedded engineering standards designed to keep the codebase deterministic, portable across MIPS/ARM targets, and free of memory leaks.

---

## 1. Strict Language & Portability Rules

* **C99 Standard**: All OS core and application files must compile cleanly under `-std=c99` (`gcc`, `clang`, MIPS/ARM cross-toolchains) with zero warnings on `-Wall -Wextra`.
* **Zero Floating-Point (`float` / `double`)**: Never introduce floating-point variables, math literals (`1.5f`), or `<math.h>` calls in `sdk/`. See the [Zero-FPU Policy](../architecture/no-fpu-policy.md).
* **No Chip-Specific Checks in `sdk/`**: Never gate features with `#ifdef CONFIG_BOARD_OBTEL_B10` or vendor chip names inside `sdk/ui/` or `sdk/include/`. Always introduce or reuse a capability flag (`BOARD_HAS_*`) in [`boards/board_config.h`](../../boards/board_config.h).
* **Static Footprint Discipline**: Prefer fixed static buffers (`screen_t`, bounded arrays, `DB_MAX_ITEMS`) inside UI screens rather than unbounded per-frame heap allocations.

---

## 2. File & Symbol Naming Conventions

* **Headers & Core Engine**:
  * UI Engine & Apps: `sdk/ui/include/veebha_*.h` & `sdk/ui/src/veebha_*.c` (`ui_*`, `gfx_*`, `db_*`, `veebha_app_*`).
  * Generic HAL & Telemetry: `sdk/include/veebha_hal.h` (`veebha_hal_*`).
* **Native App Screen Entrypoints**: Name app entrypoints `veebha_app_<name>_open(void)` and register them cleanly in `sdk/ui/include/veebha_ui.h`.
* **Persistent Settings**: Read/write configuration via `veebha_db.h` (`db_get_int`, `db_set_int`, `db_get_str`, `db_set_str`, `db_save`).

---

## 3. Mandatory Pre-Commit Verification

Before opening a pull request or committing changes to `main`:

1. **Automated Simulator Verification**:
   ```bash
   make test
   ```
   Verifies screen navigation, keypad injection, Quick Settings panel, themes, VDB1 database persistence, and Agent Debug Shell `shot` responses across all built-in apps.

2. **AddressSanitizer & UBSan Verification**:
   ```bash
   make asan
   ```
   Confirms zero heap corruption, out-of-bounds accesses, or undefined behavior in `sdk/ui/`.

3. **Target Cross-Build Check (when touching BSP interfaces)**:
   ```bash
   make BOARD=jio_f320b
   # Or with an external hardware BSP:
   make obtel BSP_DIR=/path/to/board-bsp
   ```
