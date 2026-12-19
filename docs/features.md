# VeebhaOS v2.0 Features & Capabilities

> **VeebhaOS v2.0** is a lightweight, freestanding C99 operating system designed for feature phones and embedded devices. Engineered around a custom **Direct-Framebuffer 16-bit RGB565 UI Engine** (Zero LVGL) and a strict **Zero-Floating-Point** policy, VeebhaOS delivers smooth graphics, live system telemetry, retro emulation, Java ME support, and capability-driven board portability.

<div align="center">

<img src="screenshots/veebhaos_overview_grid.png" width="880" alt="VeebhaOS v2.0 All Functions Grid View" />

</div>

---

## 1. System Shell & User Interface

* **Direct RGB565 Framebuffer Renderer (`veebha_gfx.c` / `veebha_widgets.c`)**: Renders sharp UI cards, rounded badges, vector/bitmap icons, progress bars, and softkey legends directly into `g_veebha_framebuffer`, flushable over hardware DMA blitters or SDL2.
* **Home & Live Activity Pill (`veebha_home.c`)**: Clock, date, battery/USB/modem status strip, and contextual quick-jump pill showing active audio or background tasks.
* **Quick Settings & Notifications Drawer (`veebha_panel.c`)**: Instant overlay for Notifications, Ongoing Audio controls, Torch level (`1..7`), Bluetooth toggle, Silent haptic profile, Brightness, Volume, and Power profile (`Normal` / `Silent` / `Outdoor`).
* **4 Swappable System Themes**: Live system-wide palette switching persisted in NVRAM across **Dark Amber**, **Dark Cyan**, **OLED Black**, and **High Contrast B&W**.
* **Multilingual Fonts**: Latin (`Montserrat`) plus Devanagari script demo and rendering (`veebha_font_deva.c`).

---

## 2. System Telemetry & Developer Shell

* **System Monitor (`veebha_app_monitor.c`)**: Four live pages covering CPU/Bus load & clock controls, Heap Memory, Battery Voltage & Power state, and Audio/Keypad I/O counters.
* **Quad Telemetry & Zoom Graphs**: 2x2 live graph view (`CPU`, `HEAP`, `BATT`, `FRAME ms`) plus full-height zoom mode with `MIN` / `AVG` / `PEAK` / `NOW` readouts.
* **Remote Agent & Debug Shell (`veebha_shell.c`, `veebha_shell_fs.c`, `veebha_shell_hw.c` & `tools/veebha-shell.py`)**:
  * Interactive CLI and binary protocol over USB CDC-ACM or loopback TCP (`127.0.0.1:2323`).
  * Supports CRC32-verified framebuffer capture (`shot`), automated key playback (`key`), app launching (`open`), DB config inspection (`db`), filesystem commands, and optional hardware diagnostics gated cleanly by `BOARD_HAS_SHELL_HW_DEBUG`.
* **Visual Regression Diff Tool (`tools/ui_diff.py`)**: Standard-library BMP screenshot comparator for automated UI regression checks.

---

## 3. Emulators & Java ME Runtime

* **Built-in Chip-8 Interpreter (`veebha_app_chip8.c`)**: Play `.ch8` / `.rom` games directly from storage.
* **90-degree CCW Landscape Rotation & Chords (`veebha_emu_rot.c`)**: Landscape scaling for wider emulation viewport with shared ISRAM strip buffers and diagonal keypad chord support.
* **Optional Ported Cores ([`ports/`](../ports/README.md))**:
  * **Game Boy / Game Boy Color**: `gnuboy` patch (`ports/gnuboy.patch`) supporting `.gb` and `.gbc` ROMs (up to 4 MB streaming bank cache).
  * **NES Console**: `InfoNES` patch (`ports/infones.patch`) supporting `.nes` ROMs.
  * **Java ME Runtime**: `nano_j2me` patch (`ports/nano_j2me.patch`) supporting `.jar` MIDP 2.0 / CLDC 1.1 / Nokia UI midlets with QVGA scaling and record stores.

---

## 4. Core Phone & Multimedia Suite

* **Telephony & Productivity**: Contacts directory, SMS Messages with T9 text editor, Call Log, Notes & Editor, Multi-Alarm Clock, Countdown Timer, Stopwatch, Calculator, and Unit Converter.
* **Multimedia**: Music Player (`MP3`, `WAV`, `FLAC` + `cover.jpg`/`cover.bmp` album art via `TJpgDec`), Image Viewer (`BMP` + Baseline/Progressive `JPEG` via ChaN `TJpgDec` and `stb_image.h`; `OK` zoom `100%`/Fit, `1`/`3` zoom ±10%, D-Pad pan/browse, `*` persistent 90° rotate, `#` file info overlay), Streaming TXT/Markdown E-Book Reader (`veebha_app_reader.c` with `VDB1` bookmarks), FM Radio tuner with presets and route toggle, Camera live viewfinder (`YUV422 -> RGB565` + `.bmp` snapshot save), Voice Recorder, and SD/Host File Explorer.
* **Arcade Classics**: Built-in Brick Breaker and Retro Snake.

---

## 5. Persistence & Hardware Portability (`BOARD_HAS_*`)

* **VDB1 CRC32 Key-Value Store (`veebha_db.c`)**: Compact binary database persisted to FatFs (`0:/veebha.db`) when `BOARD_HAS_FATFS` is enabled, or POSIX `/tmp/veebha_sim.db` on host targets.
* **Condition-Driven Capability Flags (`boards/board_config.h`)**: Every BSP opts into drivers individually (`BOARD_HAS_RTOS_TASKS`, `BOARD_HAS_FATFS`, `BOARD_HAS_HAL_PMD`, `BOARD_HAS_HAL_CALENDAR`, `BOARD_HAS_HAL_CAMERA`, `BOARD_HAS_HAL_FM`, `BOARD_HAS_HAL_BT`, `BOARD_HAS_HAL_USB`, `BOARD_HAS_HAL_SYS_STATS`, etc.) with zero chip names inside `sdk/`.
