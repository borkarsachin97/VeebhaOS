# VeebhaOS v2.0 System Architecture Overview

VeebhaOS v2.0 is architected as a modular, four-layer embedded operating system engineered to deliver smooth UI performance, deterministic memory behavior, and capability-driven portability across MIPS32/ARM bare-metal microcontrollers, Linux feature phones, and desktop hosts.

---

## 1. Layered Architectural Stack

```text
+-------------------------------------------------------------------------+
|                    LAYER 4: NATIVE APPLICATIONS & PORTS                 |
|  Home | Dialer | Contacts | Messages | Music | Radio | Camera | Files   |
|  Sys Monitor & Graphs | Notes | Alarm | Snake | Brick | Chip-8 / Ports  |
+-------------------------------------------------------------------------+
|                  LAYER 3: DIRECT RGB565 UI & SHELL ENGINE               |
|  sdk/ui/src/: veebha_gfx.c | veebha_ui.c | veebha_widgets.c | panel/T9  |
|  veebha_db.c (VDB1 CRC32 KV Store) | veebha_shell.c (Agent Shell CLI)   |
+-------------------------------------------------------------------------+
|                 LAYER 2: CAPABILITY-DRIVEN SDK & HAL                    |
|  boards/board_config.h (BOARD_HAS_*) | sdk/include/veebha_hal.h         |
|  veebha_phone.h | veebha_emu_rot.h (Landscape + Key Chords)             |
+-------------------------------------------------------------------------+
|                  LAYER 1: IN-TREE & OUT-OF-TREE BSPs                    |
|  boards/simulator/ (SDL2 + TCP 2323) | boards/jio_f320b/ (Linux evdev)  |
|  External Hardware BSPs via BSP_DIR=... (FreeRTOS / Vendor Drivers)     |
+-------------------------------------------------------------------------+
```

---

## 2. Core Engineering Pillars

### 2.1 Zero-LVGL Direct RGB565 Graphics Engine
Instead of allocating widget object trees or retaining dynamic CSS-style structures, VeebhaOS v2.0 (adapted from [Flee-Time/SM-B310E](https://github.com/Flee-Time/SM-B310E/)) renders directly into the static 16-bit RGB565 framebuffer:
* **`g_veebha_framebuffer` (`lcd_fb`)**: `[LCD_WIDTH * LCD_HEIGHT]` 16-bit surface (e.g., 176x220 = 77,440 bytes).
* **Primitives (`veebha_gfx.c`)**: Rounded cards (`gfx_round`), alpha shading (`gfx_round_alpha`, `gfx_shade`), progress bars (`gfx_bar`), switches (`gfx_switch`), pills (`gfx_pill`), and live sparkline graphs (`gfx_graph`, `gfx_graph_ex`).
* **Window Stack (`veebha_ui.c`)**: Fixed 16-level `screen_t` stack (`UI_MAX_STACK = 16`) with automatic status strip, softkey bar, fullscreen modes (`UI_MODE_FULL`, `UI_MODE_RAW_KEYS`, `UI_MODE_AWAKE`), and quick-settings overlay (`veebha_panel.c`).

### 2.2 Condition-Driven Capability Flags (`BOARD_HAS_*`)
All hardware features live behind capability checks in [`boards/board_config.h`](../../boards/board_config.h) (`BOARD_HAS_RTOS_TASKS`, `BOARD_HAS_FATFS`, `BOARD_HAS_HAL_PMD`, `BOARD_HAS_HAL_CALENDAR`, `BOARD_HAS_HAL_CAMERA`, `BOARD_HAS_HAL_FM`, `BOARD_HAS_HAL_BT`, `BOARD_HAS_HAL_USB`, `BOARD_HAS_HAL_SYS_STATS`, `BOARD_HAS_SHELL_HW_DEBUG`). Unsupported paths compile out with zero overhead and zero chip names inside `sdk/`.

### 2.3 Persistent VDB1 CRC32 Storage (`veebha_db.c`)
System settings, theme choice, keypad preferences, alarms, and runtime state are stored in the `VDB1` key-value store (`DB_MAX_ITEMS = 48`), protected with IEEE CRC32 checksums and persisted automatically to FatFs (`0:/veebha.db` when `BOARD_HAS_FATFS` is enabled) or `/tmp/veebha_sim.db` on POSIX targets.

### 2.4 Strict Zero-Floating-Point Policy
Embedded MIPS32 and low-power ARMv7 cores typically lack a hardware FPU. Every subsystem in `sdk/ui/` relies strictly on integer math and bit-shifts (`yuv_to_rgb565`, audio progress bars, telemetry scaling, and landscape framebuffer rotators). See [No-FPU Policy](no-fpu-policy.md).

### 2.5 Dual-Mode Target Support & Third-Party `ports/`
* **Bare-Metal RTOS**: Compiles with external hardware BSPs (`BSP_DIR=/path/to/bsp`) running FreeRTOS and DMA LCD controllers.
* **Linux Kernel / POSIX**: Compiles natively on the Linux Desktop SDL2 Simulator and ARM Linux hardware targets (`boards/jio_f320b/`).
* **Optional Ported Cores (`ports/`)**: External patches (`gnuboy.patch`, `infones.patch`, `nano_j2me.patch`) integrate open-source emulators and MIDP 2.0 Java ME cleanly without bundling upstream forks.
