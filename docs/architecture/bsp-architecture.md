# Out-of-Tree Board Support Packages (BSP) & Licensing Architecture

To preserve strict license boundaries and keep the core open-source operating system clean, VeebhaOS enforces strict isolation between the **MIT-licensed Core OS** and **proprietary or vendor-specific hardware Board Support Packages (BSPs)**.

---

## 1. The Clean-Room Core vs. Vendor BSP Split

Microcontroller and feature phone vendors (RDA / Coolsand, Unisoc, MediaTek, Qualcomm) commonly distribute SDKs with incompatible or non-redistributable licensing terms. Mixing vendor headers directly into `sdk/` would prevent VeebhaOS from remaining genuinely open source under MIT.

```text
VeebhaOS/ (Public Open-Source Repository - MIT License)
├── boards/
│   ├── board_config.h       # Capability switchboard (BOARD_HAS_* defaults = 0)
│   ├── board_info.h         # Generic board metadata interface
│   ├── simulator/           # In-tree SDL2 Desktop Simulator (MIT)
│   └── jio_f320b/           # In-tree Linux ARMv7 board target (MIT)
├── sdk/
│   ├── include/             # Hardware-agnostic HAL & version interfaces (MIT)
│   └── ui/                  # Direct RGB565 UI engine, apps, DB, shell (MIT)
├── ports/                   # Third-party emulator/J2ME patch files (README + .patch)
└── tools/                   # Host utilities (veebha-shell.py, veebha-mirror.py)

<External Vendor BSP Directory> (Maintained separately, passed via BSP_DIR=...)
├── board_<target>.h         # Defines LCD size, BOARD_HAS_* = 1 flags
├── Makefile                 # Builds FreeRTOS/HAL + $(TOP_DIR)/sdk/ui/src/*.c
├── hal/ & include/          # Vendor register drivers, DMA blitter, FATFS, USB CDC
└── linker.ld                # Chip-specific SRAM/PSRAM/Flash memory map
```

---

## 2. Capability-Driven Portability (`BOARD_HAS_*`)

VeebhaOS v2.0 eliminates hardware-specific `#ifdef CONFIG_BOARD_<CHIP>` checks inside application and UI code. Instead, every optional hardware feature or runtime layer is controlled by a standardized boolean capability flag defined in [`boards/board_config.h`](../../boards/board_config.h):

| Capability Flag | Effect When Enabled (`1`) |
| :--- | :--- |
| **`BOARD_HAS_RTOS_TASKS`** | Enables FreeRTOS task telemetry in System Monitor (`ps` / CPU breakdown). |
| **`BOARD_HAS_FREESTANDING_LIBC`** | Avoids conflicting host libc expectations when linking bare-metal newlib/custom stubs. |
| **`BOARD_HAS_FATFS`** | Uses FatFs (`ff.h`, `0:/`) in File Manager, Music Player, Camera saves, Emulator ROM picker, and `VDB1` DB (`0:/veebha.db`). |
| **`BOARD_HAS_HAL_PMD`** | Enables battery mV/charging telemetry and backlight/torch HAL calls. |
| **`BOARD_HAS_HAL_CALENDAR`** | Backs system clock & alarms with hardware RTC (`hal_calendar.h`). |
| **`BOARD_HAS_HAL_SYS_STATS`** | Exposes CPU clock control (e.g. PLL clock stepping), PSRAM latency/burst telemetry, and memory diagnostics. |
| **`BOARD_HAS_HAL_CAMERA`** / **`BOARD_HAS_HAL_FM`** / **`BOARD_HAS_HAL_BT`** / **`BOARD_HAS_HAL_USB`** | Enables hardware camera viewfinder, FM radio tuner, Bluetooth control, or USB CDC serial transport. |
| **`BOARD_HAS_SHELL_HW_DEBUG`** | Enables optional `peek`/`poke`/`kload` hardware debug commands in `veebha_shell.c`. |

When any capability is `0`, `sdk/ui/src/` compiles portable software or POSIX fallbacks cleanly with zero compiler errors.

---

## 3. Building an Out-of-Tree Hardware BSP

Pass `BSP_DIR=<path>` to build against an external hardware repository without copying proprietary files into VeebhaOS:

```bash
# Example: Building an external RDA8809 BSP kept in ../vendor/obtel_b10
make BOARD=obtel_b10 BSP_DIR=/path/to/vendor/obtel_b10
```

Alternatively, pass `-DBOARD_BSP_HEADER=\"board_custom.h\"` in your BSP's `Makefile` so [`boards/board_config.h`](../../boards/board_config.h) loads your external board header directly.
