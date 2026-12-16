# Reliance JioPhone F320B Hardware Bringup & Deployment Guide

This document details the hardware architecture, kernel OSAL integration, cross-compilation toolchain, and deployment steps for running **VeebhaOS** on the **Reliance JioPhone F320B** feature phone.

---

## 1. Hardware Specifications

The **Reliance JioPhone F320B** is a 4G VoLTE smart feature phone powered by Qualcomm's Snapdragon 205 platform running a Linux kernel.

| Subsystem | Specification |
| :--- | :--- |
| **System-on-Chip (SoC)** | Qualcomm Snapdragon 205 (MSM8905) |
| **CPU Architecture** | Dual-core ARM Cortex-A7 @ 1.1 GHz (ARMv7-A) |
| **Internal RAM** | 512 MB LPDDR3 RAM |
| **Internal Storage** | 4 GB eMMC Flash storage |
| **Display Panel** | 2.4-inch 240×320 QVGA Portrait TFT LCD (16-bit RGB565) |
| **Keypad** | 4×5 Matrix Physical Keypad + D-Pad + Softkeys + Power (`qpnp_pon`) |
| **Audio Subsystem** | Qualcomm WCD9326 Codec / ALSA audio |
| **Wireless & Cellular** | 4G LTE (Bands 3, 5, 40 VoLTE) + Wi-Fi 802.11 b/g/n + Bluetooth 4.1 LE |
| **Battery** | Removable Li-Ion 2000 mAh (3.7V) |
| **Interface Port** | Micro-USB 2.0 (High-Speed ADB, Mass Storage, Charging) |

---

## 2. Kernel & OSAL Architecture

Unlike bare-metal RTOS targets (such as the RDA8809 FreeRTOS port), the JioPhone F320B runs on top of the **Linux Kernel** (`CONFIG_KERNEL_LINUX=1`).

```text
+-------------------------------------------------------------+
|                 VeebhaOS Applications & Shell               |
|    (Idle Screen, 3x3 Launcher, Dialer, Settings, Games)     |
+-------------------------------------------------------------+
|              LVGL 9 Core Graphics & Window Manager          |
|                   (240x320 RGB565 Engine)                   |
+-------------------------------------------------------------+
|              VeebhaOS OSAL (CONFIG_KERNEL_LINUX)             |
|   POSIX Mutexes | Monotonic POSIX Clocks | POSIX Event Queue |
+-------------------------------------------------------------+
|                   JioPhone F320B HAL Drivers                |
|  hal_display_jio   |   hal_keypad_jio    |  hal_power_jio   |
|  (WS:9090 / FB)    | (/dev/input/event*) |   (sysfs power)  |
+-------------------------------------------------------------+
|                        Linux Kernel                         |
|        Qualcomm MSM8905 Linux 3.10 / Userspace Runtime      |
+-------------------------------------------------------------+
```

### Key Differences from FreeRTOS Target
* **POSIX Synchronization**: Kernel mutexes utilize `pthread_mutex_t` with `PTHREAD_MUTEX_RECURSIVE`.
* **Monotonic High-Resolution Timing**: System ticks and timing rely on `clock_gettime(CLOCK_MONOTONIC)`.
* **Standard Heap Allocation**: `os_kernel_malloc()` and `os_kernel_free()` bind to standard POSIX dynamic memory.
* **Non-destructive Userspace Execution**: Executes directly in userspace via ADB without modifying or flashing unsigned boot partitions.

---

## 3. Toolchain & Prerequisites

Cross-compilation requires an ARMv7 Linux hard-float toolchain (`arm-linux-gnueabihf`).

### Ubuntu / Debian Installation
```bash
sudo apt update
sudo apt install gcc-arm-linux-gnueabihf g++-arm-linux-gnueabihf cmake make adb
```

---

## 4. Building VeebhaOS for JioPhone F320B

To compile the static userspace binary for the JioPhone F320B:

```bash
cd /path/to/VeebhaOS
make BOARD=jio_f320b
```

The compiled executable is generated at:
```text
build_jio_f320b/veebha_os
```

To clean the build directory:
```bash
rm -rf build_jio_f320b
```

---

## 5. Deployment & Execution via ADB

1. **Connect the JioPhone to USB** and verify ADB connectivity:
   ```bash
   adb devices
   ```

2. **Forward Communication Ports**:
   ```bash
   adb forward tcp:2828 tcp:2828    # Gecko Marionette automation
   adb forward tcp:9090 tcp:9090    # VeebhaOS Display WebSocket server
   ```

3. **Push Executable to the Device**:
   ```bash
   adb push build_jio_f320b/veebha_os /data/local/tmp/veebha_os
   adb shell chmod 755 /data/local/tmp/veebha_os
   ```

4. **Launch VeebhaOS**:
   ```bash
   adb shell /data/local/tmp/veebha_os
   ```

5. **Display Overlay Bridge**:
   To present the display on the physical screen without stopping system services, launch the display bridge injector:
   ```bash
   python3 tools/jio_display_bridge.py
   ```

---

## 6. Keypad Mapping Reference

VeebhaOS natively maps Linux evdev scan codes from `/dev/input/event1` (`matrix_keypad`) and `/dev/input/event0` (`qpnp_pon`):

| Physical Button | Linux Evdev Code | VeebhaOS Key Symbol | Default Function |
| :--- | :--- | :--- | :--- |
| **D-Pad Up** | 103 | `VEEBHA_KEY_UP` | Navigate Up / Volume Up |
| **D-Pad Down** | 108 | `VEEBHA_KEY_DOWN` | Navigate Down / Volume Down |
| **D-Pad Left** | 105 | `VEEBHA_KEY_LEFT` | Navigate Left |
| **D-Pad Right** | 106 | `VEEBHA_KEY_RIGHT` | Navigate Right |
| **Center OK** | 352 / 28 | `VEEBHA_KEY_OK` | Select / Open App |
| **Left Softkey (LSK)** | 183 / 139 | `VEEBHA_KEY_LSK` | Menu / Primary Action |
| **Right Softkey (RSK)** | 184 / 158 / 14 | `VEEBHA_KEY_RSK` | Back / Exit App |
| **Call (Green)** | 169 / 231 | `VEEBHA_KEY_CALL` | Call / Quick Settings |
| **End / Power (Red)** | 116 | `VEEBHA_KEY_END` | Return to Idle / Sleep |
| **Numeric 0 - 9** | 11, 2..10 | `VEEBHA_KEY_NUM_0..9` | Dialer / T9 Input |
| **Star (*)** | 522 | `VEEBHA_KEY_STAR` | Task Switcher (Hold) |
| **Hash (#)** | 523 | `VEEBHA_KEY_HASH` | T9 Input Mode Toggle |
