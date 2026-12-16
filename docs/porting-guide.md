# VeebhaOS Porting Guide (FreeRTOS & Linux Kernel)

This guide describes how to bring up **VeebhaOS v2.0** on new embedded targets, spanning **bare-metal RTOS systems (FreeRTOS)** and **Linux kernel devices** (such as ARM feature phones and embedded SoCs).

---

## 1. Architecture Separation

VeebhaOS separates core UI, apps, and persistence from vendor-specific hardware drivers via three clean boundaries:
* **UI & Application Core (`sdk/ui/`)**: Portable C99 Direct-RGB565 framebuffer renderer (`g_veebha_framebuffer`), `screen_t` window stack, native apps, `veebha_db.c`, and `veebha_shell.c`.
* **Hardware Abstraction Header (`sdk/include/veebha_hal.h`)**: Status telemetry, uptime/profiling ticks, system performance metrics, and 32-bit block fill.
* **Capability Switchboard (`boards/board_config.h`)**: Compile-time `BOARD_HAS_*` flags that enable optional RTOS, FatFs, RTC, camera, FM, audio, Bluetooth, or USB paths per board.

---

## 2. Porting to FreeRTOS (Bare-Metal SoCs)

To bring up VeebhaOS on an MCU or baseband SoC running FreeRTOS (for example RDA/Coolsand MIPS32 or ARM Cortex-M/R):

### Step 2.1: Initialize UI Engine & Flush RGB565 Framebuffer
Allocate no external GUI library objects—simply point your LCD / DMA blitter at `g_veebha_framebuffer` (`lcd_fb`, `LCD_WIDTH * LCD_HEIGHT` 16-bit RGB565 pixels) after calling `ui_run_frame()`:

```c
#include "veebha_ui.h"

extern screen_t *veebha_home_get_screen(void);
extern void board_lcd_blit_rgb565(const uint16_t *fb, int w, int h);

void veebha_ui_task(void *arg) {
    (void)arg;
    ui_init();
    ui_push(veebha_home_get_screen());

    for (;;) {
        uint32_t now_ms = veebha_hal_uptime_ms();
        /* Push keypad hardware scan events with ui_handle_key(&ev) */
        if (ui_need_frame(now_ms)) {
            ui_run_frame();
            board_lcd_blit_rgb565(lcd_fb, LCD_WIDTH, LCD_HEIGHT);
        }
        vTaskDelay(pdMS_TO_TICKS(16)); /* ~60 FPS cadence */
    }
}
```

### Step 2.2: Feed Hardware Keypad Events
Translate hardware keypad matrix interrupts/scans into `key_event_t` values (`KEY_UP`, `KEY_DOWN`, `KEY_LEFT`, `KEY_RIGHT`, `KEY_CENTER`, `KEY_LSOFT`, `KEY_RSOFT`, `KEY_DIAL`, `KEY_END`, `KEY_0..KEY_9`, `KEY_STAR`, `KEY_HASH`):

```c
key_event_t ev = {
    .code = mapped_key,
    .down = pressed ? 1 : 0,
    .time = veebha_hal_uptime_ms()
};
ui_handle_key(&ev);
```

### Step 2.3: Implement `sdk/include/veebha_hal.h`
Provide your board's implementations of:
* `veebha_hal_get_status(veebha_status_info_t *out)` — battery percent, charging state, RSSI, SIM readiness, torch/BT/alarm/USB flags.
* `veebha_hal_uptime_ms(void)` & `veebha_hal_prof_ticks(void)` — millisecond clock and high-resolution timer ticks.
* `veebha_hal_get_sys_metrics(veebha_sys_metrics_t *out)` — CPU/PSRAM clock info, heap free/total bytes, active task count, and frame render time (`frame_us`).
* `veebha_hal_fill32(void *dst, uint32_t pattern32, uint32_t size_bytes)` — optional DMA/word-aligned fast clear used by `gfx_fill()`.

---

## 3. Porting to Linux Kernel Targets (e.g., KaiOS / Embedded Linux)

VeebhaOS supports running directly inside Linux userspace using POSIX threads, `CLOCK_MONOTONIC`, and Linux framebuffer or socket display bridges (as in `boards/jio_f320b/`).

### Step 3.1: Display Output (`/dev/fb0` or Overlay Bridge)
Present `g_veebha_framebuffer` (`LCD_WIDTH * LCD_HEIGHT * 2` bytes, RGB565) via:
* Direct `/dev/fb0` `mmap()` or `ioctl(FBIOPAN_DISPLAY)`, **or**
* Streaming the RGB565 buffer over an IPC/WebSocket bridge when co-existing with a stock display server (`tools/jio_display_bridge.py`).

### Step 3.2: Evdev Keypad Input Loop
Read `/dev/input/event*` (`struct input_event`) for `EV_KEY` events and forward mapped `key_event_t` presses/releases to `ui_handle_key(&ev)`.

### Step 3.3: Storage & Persistence
When `BOARD_HAS_FATFS` is `0`, [`sdk/ui/include/veebha_db.h`](../sdk/ui/include/veebha_db.h) automatically defaults `DB_DEFAULT_PATH` to `/tmp/veebha_sim.db` and `veebha_app_files.c` uses standard POSIX directories (`opendir`/`stat`).

---

## 4. Board Profile & Capability Registration (`boards/board_config.h`)

VeebhaOS v2.0 uses capability flags (`BOARD_HAS_*`) rather than board-specific checks inside `sdk/`. Keep your proprietary vendor SDK headers inside an external directory passed via `BSP_DIR=/path/to/bsp`, and declare supported subsystems in your board header (for example via `-DBOARD_BSP_HEADER=\"board_mydevice.h\"`):

```c
#define CONFIG_BOARD_NAME           "My Feature Phone"
#define CONFIG_DISP_HOR_RES         176
#define CONFIG_DISP_VER_RES         220

/* Opt-in driver & runtime capability flags (default 0 in boards/board_config.h) */
#define BOARD_HAS_RTOS_TASKS        1
#define BOARD_HAS_FATFS             1
#define BOARD_HAS_HAL_TIMER         1
#define BOARD_HAS_HAL_PMD           1
#define BOARD_HAS_HAL_CALENDAR      1
#define BOARD_HAS_HAL_AUDIO_PLAYER  1
```

Standardized HAL headers (`hal_pmd.h`, `hal_calendar.h`, `ff.h`, etc.) are included directly via `-I$(BSP_DIR)/include` and `-I$(BSP_DIR)/fatfs`. Leave any unsupported `BOARD_HAS_*` macro unset (`0`) to disable that hardware code path automatically without modifying `sdk/`.

Compile an external BSP with:
```bash
make BOARD=obtel_b10 BSP_DIR=/path/to/mydevice-bsp
```
