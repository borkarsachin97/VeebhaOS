# VeebhaOS

<div align="center">

**A modern, ultra-lightweight embedded operating system engineered for feature phones and low-power microcontrollers.**

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![Engine: Direct RGB565](https://img.shields.io/badge/UI-Direct%20RGB565%20(Zero%20LVGL)-gold.svg)](#system-architecture)
[![Math: Zero-FPU](https://img.shields.io/badge/FPU-Strict%20Zero--Float%20(Integer%20Only)-red.svg)](docs/architecture/no-fpu-policy.md)
[![Simulator: SDL2](https://img.shields.io/badge/Simulator-Linux%20%7C%20macOS%20%7C%20WSL-blue.svg)](docs/getting-started/quickstart-simulator.md)
[![Kernel: RTOS & Linux](https://img.shields.io/badge/Kernel-FreeRTOS%20%7C%20Linux%20Kernel-informational.svg)](docs/porting-guide.md)
[![Manifesto: Author Note](https://img.shields.io/badge/Manifesto-Release%20Note-purple.svg)](AUTHOR_NOTE.md)

</div>

> "Oneself is truly the refuge of oneself; what other refuge could there be?  
> With oneself thoroughly disciplined, one attains a refuge rarely found."  
> — **The Buddha (Dhammapada, Verse 160)**

<div align="center">

<br/>

<img src="docs/screenshots/veebhaos_overview_grid.png" width="900" alt="VeebhaOS v2.0 Feature Overview Grid" />

<br/>

<img src="docs/screenshots/veebhaos_hardware_grid.jpg" width="900" alt="VeebhaOS v2.0 Running Live on OBTEL B10 Silicon" />

</div>

---

## Overview

**VeebhaOS v2.0** is a freestanding C99 operating system designed for hardware-constrained feature phones and embedded devices (such as 176x220 or 240x320 RGB565 portrait displays). Version 2.0 replaces heavy toolkit abstractions with a custom **Direct-Framebuffer 16-bit RGB565 UI Engine** (Zero LVGL, zero floating-point arithmetic) paired with hardware-agnostic `BOARD_HAS_*` capability flags.

### Reference Targets & Out-of-Tree BSP Model
1. **Desktop Simulator (`boards/simulator/`)**: Full native SDL2 simulator running the direct-framebuffer UI engine, native apps, emulator/J2ME frontends, TCP Agent Shell (`127.0.0.1:2323`), and automated test suite on Linux, macOS, and Windows (WSL).
2. **Reliance JioPhone F320B (`boards/jio_f320b/`)**: Linux kernel ARM target (`CONFIG_BOARD_JIO_F320B`, `CONFIG_KERNEL_LINUX=1`) for Snapdragon 205 (MSM8905, 240x320 LCD, evdev keypad).
3. **External Hardware BSPs (`BSP_DIR=/path/to/bsp`)**: Bare-metal RTOS boards (e.g., RDA8809 MIPS32 targets) live out-of-tree and opt into OS subsystems strictly via compile-time capability flags (`BOARD_HAS_*`) in [`boards/board_config.h`](boards/board_config.h).

### Universal Portability (Capability-Driven HAL)
Core applications, telemetry views, settings storage, and the remote shell never hardcode a specific chip or board macro. Every board declares what peripherals and runtime layers it provides (`BOARD_HAS_FATFS`, `BOARD_HAS_RTOS_TASKS`, `BOARD_HAS_HAL_PMD`, `BOARD_HAS_HAL_SYS_STATS`, `BOARD_HAS_HAL_USB`, etc.), and unsupported subsystems compile out cleanly with zero runtime overhead.

See the [Porting Guide (FreeRTOS & Linux Kernel)](docs/porting-guide.md) and [`ports/README.md`](ports/README.md) for details.

---

## Key Features

* **Fast, Zero-Overhead Direct RGB565 UI Engine (Zero LVGL, Zero-FPU)**: Bare-metal software/DMA framebuffer renderer with smooth scrolling, rounded cards, crisp bitmap icons, softkey navigation (`LSK`/`RSK`/D-Pad), and T9 text editing using 100% integer math.
* **Idle Screen with Notifications & Live Status**: Home/idle screen displaying live notifications, ongoing activity/audio pill, time/date, **SIM**, **battery/charger**, and **USB** status indicators.
* **Quick Shortcuts (`#` & `*`)**:
  * Press **`#`** for **Quick Settings & Notifications** drawer (live notifications, media controls, torch level, Bluetooth, brightness, volume, and ring/power profiles).
  * Press **`*`** for **Recent Apps / Task Switcher** (and fast lock/unlock on the idle screen).
* **Multi-Page Grid Menu (3+ Pages)**: Paginated icon grid launcher spanning 3+ pages with dot/page indicators and instant D-Pad navigation.
* **Hookable, Portable UI Architecture**: Clean capability-driven HAL (`BOARD_HAS_*` flags in `boards/board_config.h` and `sdk/include/veebha_hal.h`) lets you hook the UI engine directly into **FreeRTOS**, **Linux kernel**, desktop SDL2, or custom bare-metal runtimes with zero chip coupling.
* **4 Built-in Themes & Multilingual Text**: Switch live between **Dark Amber**, **Dark Cyan**, **OLED Black**, and **High Contrast B&W**, with UTF-8 bitmap/vector font rendering (Latin + Devanagari).
* **Live System Monitor, Quad Graphs & Benchmarks**: Real-time sparkline graphs and benchmarks for **CPU load**, **clock/PSRAM speed**, **frame render time (FPS / us)**, **heap memory**, and **battery voltage/mV** (`Sys Monitor` + `2x2 Quad View` + shell `bench`/`hwprobe`/`memprobe`/`dmabench`).
* **10,000+ Games via Emulators & Java ME Runtime (`ports/`)**:
  * **Chip-8** built-in emulator (`.ch8` / `.rom`).
  * Optional third-party patches in [`ports/`](ports/README.md) for **Game Boy & Game Boy Color** (`gnuboy`, `.gb` / `.gbc` with demand-paged streaming bank cache), **NES** (`InfoNES`, `.nes`), and **Java ME** (`nano_j2me` MIDP 2.0 / CLDC 1.1 / Nokia UI `.jar`), with 90-degree CCW landscape scaling and keypad chords.
* **Built-in Apps, Multimedia & Phone Suite**: Dialer, Contacts, SMS Messages, Call Log, **Camera** (live viewfinder + `.bmp` snapshot save), **Streaming Text/Markdown Reader** (sliding window + `VDB1` bookmarks), **File Manager** (FatFs / host explorer), **Image Viewer** (BMP + Baseline/Progressive JPEG with zoom, pan, persistent 90° rotate, and file info overlay), **FM Radio**, **Music Player** (MP3/WAV/FLAC + album art), Voice Recorder, Notes, Alarm Clock, Countdown Timer, Brick Arcade, Retro Snake, and many more.
* **VDB1 CRC32 Config Store (`veebha_db.c`)**: Compact atomic CRC32-verified binary key-value database persisted to `0:/veebha.db` on FatFs targets or `/tmp/veebha_sim.db` on host POSIX targets.
* **USB Agent & Debug Shell with Hotload (`tools/veebha-shell.py`)**: Interactive CLI & binary protocol over USB CDC-ACM or loopback TCP (`127.0.0.1:2323`) for automated testing and execution — supporting CRC32 framebuffer captures (`shot`), key injection (`key`), app launching (`open`), live register/FS inspection, and **`kload`/`kexec` RAM hotload** on supported targets.

For a deeper feature walkthrough, see [Full Features Showcase](docs/features.md).

---

## System Architecture

```text
+-------------------------------------------------------------------------+
|                              APPLICATIONS                               |
|   Dialer | Contacts | Messages | Music | Radio | Camera | Files | Tools |
|   Monitor & Quad Graphs | Tools | Chip-8 / GB / NES / Java ME Runtime     |
+-------------------------------------------------------------------------+
|                    NATIVE UI ENGINE & WINDOW MANAGER                    |
|   Direct RGB565 Primitives | Screen Stack | Quick Panel | Lock & T9     |
+-------------------------------------------------------------------------+
|                  CAPABILITY-DRIVEN SDK (boards/board_config.h)          |
|   BOARD_HAS_RTOS_TASKS | BOARD_HAS_FATFS | BOARD_HAS_HAL_* Flags        |
+-------------------------------------------------------------------------+
|              IN-TREE TARGETS              |      EXTERNAL HW BSPs       |
|   Desktop SDL2 Simulator (boards/simulator)|   Bare-metal RTOS + LCD     |
|   JioPhone F320B Linux  (boards/jio_f320b) |   Passed via BSP_DIR=...    |
+-------------------------------------------------------------------------+
```

---

## Quick Start

### 1. Run Desktop Simulator

#### Prerequisites (Debian / Ubuntu / WSL)
```bash
sudo apt update
sudo apt install -y build-essential cmake libsdl2-dev
```

#### Build & Run
```bash
git clone https://github.com/borkarsachin97/VeebhaOS.git
cd VeebhaOS

# Launch interactive SDL2 desktop simulator (TCP shell on 127.0.0.1:2323)
make sim
```

### 2. Run Automated Test & Sanitizer Verification
```bash
# Automated headless UI, telemetry, theme, and Agent Shell verification
make test

# AddressSanitizer + UndefinedBehaviorSanitizer verification
make asan
```

### 3. Build for Target Boards & External BSPs
```bash
# Optional: hydrate third-party emulator/J2ME sources using patches in ports/
# See ports/README.md for exact upstream versions and patch commands.

# Build static Linux ARM32 binary for Reliance JioPhone F320B
make BOARD=jio_f320b

# Build an external bare-metal BSP via BSP_DIR
make obtel BSP_DIR=/path/to/board-bsp
```

---

## Desktop Simulator Keypad Controls

| Feature Phone Key | PC Keyboard Key | Functionality |
| :--- | :--- | :--- |
| **D-Pad Up / Down / Left / Right** | Arrow Keys | Directional navigation / focus movement |
| **OK / Enter Key** | `Enter` / `Space` | Select / confirm action / primary action |
| **Left Softkey (LSK)** | `Left Alt` / `F1` | Left softkey action displayed on bottom bar |
| **Right Softkey (RSK)** | `Right Alt` / `F2` / `Escape` | Right softkey action (Back / Exit / Cancel) |
| **Keypad 0–9, \*, #** | Numpad or Top Row `0`–`9`, `*`, `#` | Numeric entry, T9 text input, game controls |
| **Call Key (Green)** | `C` | Short press: Dial / Long press (600ms): Quick Settings |
| **End / Power Key (Red)**| `E` | Return to Home / Exit app |
| **Star Key (\*)** | `*` | Recent Apps / Task Switcher (and keypad lock on idle) |
| **Pound Key (#)** | `#` | Quick Settings & Notifications drawer (or T9 entry mode inside editors) |

---

## Documentation

Comprehensive guides are available in the [`docs/`](docs/) directory:

* **Getting Started & Porting**:
  * [Porting Guide (FreeRTOS & Linux Kernel)](docs/porting-guide.md)
  * [Desktop Simulator Quickstart Guide](docs/getting-started/quickstart-simulator.md)
  * [OBTEL B10 Hardware Bringup & Flashing Guide](docs/getting-started/obtel-b10-hardware.md)
  * [Reliance JioPhone F320B Hardware Bringup & Deployment Guide](docs/getting-started/jio-f320b-hardware.md)
* **Architecture**:
  * [System Architecture Overview](docs/architecture/overview.md)
  * [Telephony & Baseband Modem Architecture](docs/architecture/modem-telephony.md)
  * [Strict Zero-FPU Integer Arithmetic Policy](docs/architecture/no-fpu-policy.md)
  * [Out-of-Tree BSP & Clean-Room Licensing](docs/architecture/bsp-architecture.md)
  * [Window Manager & Navigation Model](docs/architecture/window-manager.md)
* **Hardware & Diagnostics**:
  * [USB CDC-ACM Logging & Debug Console](docs/hardware/usb-log-console.md)
* **SDK & UI Engine**:
  * [Universal Multi-Screen Layout Guidelines](docs/sdk/universal-screens.md)
  * [Creating Your First 2D Arcade Game (Tutorial)](docs/sdk/creating-your-first-game.md)
  * [Core SDK API Reference](docs/sdk/api-reference.md)
* **Features & Ports**:
  * [Full Features Showcase](docs/features.md)
  * [Third-Party Emulator & J2ME Patches (`ports/`)](ports/README.md)
  * [Author Manifesto & Release Note](AUTHOR_NOTE.md)
* **Contributing**:
  * [Coding Standards & Verification](docs/contributing/coding-standards.md)

---

## Acknowledgments & Special Thanks

Special thanks to **[@Flee-Time](https://github.com/Flee-Time)** ([Flee-Time/SM-B310E](https://github.com/Flee-Time/SM-B310E/)) and **Claude** for creating such a warm, crisp, and smooth native feature-phone UI architecture. Porting and adapting that direct RGB565 engine made it possible for VeebhaOS v2.0 to retire LVGL completely and deliver a fast, cohesive user experience on bare-metal hardware.

---

## License

VeebhaOS is open-source software licensed under the **MIT License**. See [LICENSE](LICENSE) for details.
