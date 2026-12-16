# Hardware Bringup & Flashing Guide (Out-of-Tree Bare-Metal BSP Example)

Because RDA8809 / Coolsand vendor SDK headers use non-MIT licensing, board-specific FreeRTOS + SoC driver repositories are maintained **out-of-tree** and linked via `BSP_DIR=/path/to/bsp`. See [BSP & Clean-Room Architecture](../architecture/bsp-architecture.md).

---

## 1. Reference Hardware Target (OBTEL B10 / RDA8809)

| Subsystem | Specification |
| :--- | :--- |
| **SoC** | RDA Microelectronics RDA8809 (MIPS32 4Kc / MIPS16e XCPU) |
| **Memory** | Internal SRAM (`0x81C0_0000`) + External PSRAM (`0x8200_0000`, 4–8 MB) + SPI NOR Flash |
| **Display Panel** | 176x220 Portrait TFT LCD (`ILI9225G` over 26 MHz Gouda DMA blitter) |
| **Keypad & Audio** | Hardware Matrix Keypad, FM Tuner, Camera SPI (`BF30A2`), Stereo Audio Codec + VoC DSP |
| **Connectivity** | 2G GSM Baseband, Bluetooth, MicroSD (`FatFs` `0:/`), Micro-USB CDC-ACM (`veebha-shell`) |

---

## 2. Building with an External BSP (`BSP_DIR`)

1. Place or clone your hardware BSP repository externally (or inside `boards/obtel_b10/` locally).
2. *(Optional)* Apply third-party patches in [`ports/`](../../ports/README.md) if your BSP builds optional Game Boy, NES, or Java ME cores.
3. Compile via the root `Makefile`:

```bash
# Example with out-of-tree BSP directory
make obtel BSP_DIR=/path/to/obtel_b10
```

Your BSP's `board_*.h` header selects display dimensions (`176x220`) and enables hardware capability macros (`BOARD_HAS_RTOS_TASKS`, `BOARD_HAS_FATFS`, `BOARD_HAS_HAL_PMD`, `BOARD_HAS_HAL_CALENDAR`, `BOARD_HAS_HAL_SYS_STATS`, `BOARD_HAS_HAL_USB`, `BOARD_HAS_SHELL_HW_DEBUG`, etc.).

---

## 3. Flashing & Hot-Loading

Depending on your BSP target configuration:

* **Flash / Bootloader Deployment**: Flash the generated binary to external SPI NOR Flash using CoolWatcher / LOD flashing scripts provided with your hardware BSP.
* **USB Agent Shell Hot-Load (`kload`)**: If your running firmware enables `BOARD_HAS_SHELL_HW_DEBUG`, you can hot-load test images directly into upper PSRAM over USB CDC using [`tools/veebha-shell.py`](../../tools/veebha-shell.py):
  ```bash
  python3 tools/veebha-shell.py load build/veebha_os_v2.bin
  ```
* **Live Telemetry & Capture**:
  ```bash
  python3 tools/veebha-shell.py          # Interactive USB CDC shell (veebha> prompt)
  python3 tools/veebha-shell.py shot     # Capture 176x220 hardware framebuffer to PNG
  ```
