/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Remote Agent & Hardware Debug Shell (USB CDC / UART / TCP)
 * Ported & adapted from SM-B310E OS shell (os/net/shell.c).
 *
 * Binary transfer protocol (compatible with veebha-shell.py):
 *   shot -> "DATA 77440\n", 77440 raw RGB565 bytes, "END <crc32_hex>\n", "veebha> "
 *
 * Interactive / scripted commands:
 *   help                     List commands
 *   shot                     Dump 176x220 RGB565 framebuffer with IEEE CRC32
 *   key <NAME>...            Inject keypresses (up down left right center lsoft rsoft 0-9 * #)
 *   peek <ADDR> [N] [b|h|w]  Read memory / hardware registers live
 *   poke <ADDR> <VAL> [b|h|w]Write memory / hardware register live
 *   ps / info / sys          Dump CPU, RAM, USB, and UI screen stack status
 *   open <APP>               Launch native app directly
 *   close                    Close apps back to Home screen
 *   torch [on|off|toggle]    Control hardware flashlight LED live
 *   torch level <0..7>       Set torch brightness (0 turns it off)
 *   bl <0..255>              Set LCD backlight PWM level live
 *   freq <MHz>               Set CPU frequency live (26, 52, 104, 208, 312)
 *   echo <TEXT>              Print text
 *   reboot                   Trigger hardware soft reset
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_shell_internal.h"
#include "veebha_ui.h"
#include "veebha_db.h"
#include "veebha_app_mgr.h"
#include "boards/board_info.h"
#if defined(__has_include)
#if __has_include("build_version.h")
#define VEEBHA_HAVE_BUILD_VERSION_H 1
#endif
#endif

#if defined(VEEBHA_HAVE_BUILD_VERSION_H)
#include "build_version.h"
#elif BOARD_HAS_HAL_SYS_STATS
#include "build_version.h"
#else
#ifndef VEEBHA_BUILD_NUM
#define VEEBHA_BUILD_NUM      0
#endif
#ifndef VEEBHA_GIT_HASH
#define VEEBHA_GIT_HASH       "sim"
#endif
#ifndef VEEBHA_GIT_DESC
#define VEEBHA_GIT_DESC       "simulator"
#endif
#ifndef VEEBHA_BUILD_DATE
#define VEEBHA_BUILD_DATE     __DATE__
#endif
#ifndef VEEBHA_BUILD_TIME
#define VEEBHA_BUILD_TIME     __TIME__
#endif
#ifndef VEEBHA_BUILD_TARGET
#define VEEBHA_BUILD_TARGET   "simulator"
#endif
#endif
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>

#if BOARD_HAS_SHELL_HW_DEBUG
#include "hal_sys_ctrl.h"
#include "hal_wdt.h"
#include "global_macros.h"
#include "sys_ctrl.h"
#include "mem_bridge.h"
#include "hal_ispi.h"
#include "hal_ana_abb.h"
#include "hal_ana_gpadc.h"
#include "hal_aif.h"
#include "cfg_regs.h"
#include "aif.h"
#include "sys_irq.h"
#include "sys_ifc.h"
#include "bb_ifc.h"
#include "os_vector_table.h"
#include "hal_spi_flash.h"
#include "hal_i2c.h"
#include "hal_gouda.h"
#include "hal_gpio.h"
#include "camera.h"
#include "hal_voc.h"
#include "hal_dma.h"
#include "dma.h"
#include "lcd_ili9225g.h"
#endif
#if BOARD_HAS_HAL_PMD
#include "hal_pmd.h"
#endif
#if BOARD_HAS_HAL_TORCH
#include "hal_torch.h"
#endif
#if BOARD_HAS_HAL_SYS_STATS
#include "hal_backlight.h"
#include "sys_stats.h"
#endif
#if BOARD_HAS_HAL_CALENDAR
#include "hal_calendar.h"
#endif
#if BOARD_HAS_HAL_FM
#include "hal_fm.h"
#endif
#if BOARD_HAS_HAL_BT
#include "hal_bt.h"
#endif
#if BOARD_HAS_HAL_USB
#include "usb_cdc.h"
#include "usb_msc.h"
#include "hal_usb.h"
#endif
#if BOARD_HAS_HAL_SDMMC
#include "mcd_sdmmc.h"
#endif
#if BOARD_HAS_HAL_KEYPAD_MATRIX
#include "keypad.h"
#endif
#if BOARD_HAS_HAL_PWM_BUZZER
#include "hal_pwm.h"
#endif
#if BOARD_HAS_HAL_CAMERA
#include "hal_camera.h"
#include "cam_bf30a2.h"
#endif
#if BOARD_HAS_HAL_AUDIO_PLAYER
#include "audio_player.h"
#endif
#if BOARD_HAS_FATFS
#include "ff.h"
#else
#include <dirent.h>
#include <sys/stat.h>
#endif
#if BOARD_HAS_RTOS_TASKS
#include "FreeRTOS.h"
#include "task.h"
#endif
#if BOARD_HAS_HAL_TIMER
#include "timer.h"
uint32_t shell_ticks_ms(void) { return timer_get_ms(); }
#else
uint32_t shell_ticks_ms(void)
{
    static uint32_t s_fake_ms = 1000;
    s_fake_ms += 16;
    return s_fake_ms;
}
#endif

extern screen_t *veebha_home_get_screen(void);
extern void veebha_panel_toggle(void);

#define SHELL_PROMPT    "veebha> "
#define SHELL_LINE_MAX  160
#define SHELL_MAX_ARGS  16

static char     s_line_buf[SHELL_LINE_MAX];
static int      s_line_len = 0;
static char     s_last_cmd[48] = "none";
static uint32_t s_cmd_count = 0;


/* ---- IEEE 802.3 CRC32 (matches Python zlib.crc32) ----------------------- */

uint32_t veebha_crc32_ieee(uint32_t crc, const void *buf, size_t len)
{
    static const uint32_t lut[16] = {
        0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu,
        0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
        0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu,
        0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu
    };
    const uint8_t *p = (const uint8_t *)buf;
    uint32_t c = ~crc;
    for (size_t i = 0; i < len; i++) {
        c ^= p[i];
        c = (c >> 4) ^ lut[c & 0x0Fu];
        c = (c >> 4) ^ lut[c & 0x0Fu];
    }
    return ~c;
}

/* ---- Output Formatting Helpers ------------------------------------------ */

void shell_puts(veebha_shell_out_fn out_fn, void *ctx, const char *s)
{
    if (!out_fn || !s) return;
    out_fn((const uint8_t *)s, strlen(s), ctx);
}

void shell_printf(veebha_shell_out_fn out_fn, void *ctx, const char *fmt, ...)
{
    if (!out_fn) return;
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) {
        if ((size_t)n >= sizeof(buf)) n = (int)(sizeof(buf) - 1);
        out_fn((const uint8_t *)buf, (size_t)n, ctx);
    }
}

void veebha_shell_prompt(veebha_shell_out_fn out_fn, void *ctx)
{
    shell_puts(out_fn, ctx, SHELL_PROMPT);
}

/* ---- String & Number Parsing Helpers ------------------------------------ */

bool shell_str_eq_nocase(const char *a, const char *b)
{
    while (*a && *b) {
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b + 32) : *b;
        if (ca != cb) return false;
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0');
}

bool shell_parse_u32(const char *s, uint32_t *out)
{
    if (!s || !*s) return false;
    uint32_t v = 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        if (!*s) return false;
        while (*s) {
            char c = *s++;
            uint32_t d;
            if (c >= '0' && c <= '9') d = (uint32_t)(c - '0');
            else if (c >= 'a' && c <= 'f') d = (uint32_t)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') d = (uint32_t)(c - 'A' + 10);
            else return false;
            v = (v << 4) | d;
        }
    } else {
        while (*s) {
            char c = *s++;
            if (c < '0' || c > '9') return false;
            v = v * 10u + (uint32_t)(c - '0');
        }
    }
    *out = v;
    return true;
}

bool shell_parse_mem_size(const char *s, uint32_t *out)
{
    if (!s || !*s) return false;
    uint32_t v = 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        if (!*s) return false;
        while (*s) {
            char c = *s++;
            uint32_t d;
            if (c >= '0' && c <= '9') d = (uint32_t)(c - '0');
            else if (c >= 'a' && c <= 'f') d = (uint32_t)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') d = (uint32_t)(c - 'A' + 10);
            else return false;
            v = (v << 4) | d;
        }
        *out = v;
        return true;
    }

    /* Decimal with optional suffix k/K/m/M/b/B (e.g. 128k, 4m, 128kb, 4mb) */
    while (*s && *s >= '0' && *s <= '9') {
        v = v * 10u + (uint32_t)(*s++ - '0');
    }

    if (*s) {
        char suffix = *s++;
        if (suffix == 'k' || suffix == 'K') {
            v *= 1024u;
        } else if (suffix == 'm' || suffix == 'M') {
            v *= (1024u * 1024u);
        } else if (suffix == 'b' || suffix == 'B') {
            /* bytes */
        } else {
            return false;
        }
        if (*s == 'b' || *s == 'B') s++;
        if (*s != '\0') return false;
    }

    *out = v;
    return true;
}

static int split_args(char *line, char **argv, int max_args)
{
    int argc = 0;
    char *p = line;
    while (*p && argc < max_args) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (!*p) break;
        if (*p == '"') {
            p++;
            argv[argc++] = p;
            while (*p && *p != '"') p++;
            if (*p == '"') *p++ = '\0';
        } else {
            argv[argc++] = p;
            while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
            if (*p) *p++ = '\0';
        }
    }
    return argc;
}

/* ---- Command Handlers --------------------------------------------------- */

static void cmd_help(veebha_shell_out_fn out_fn, void *ctx)
{
    shell_puts(out_fn, ctx,
        "VeebhaOS v2.0 Remote Agent & Hardware Debug Shell:\n"
        "  help                      Show this command summary\n"
        "  ver / version / build     Print firmware build number, git commit and timestamp\n"
        "  shot                      Dump 176x220 RGB565 framebuffer (DATA + CRC32)\n"
        "  key NAME...               Press keys (up down left right center lsoft rsoft 0-9 * #)\n"
        "  peek ADDR [COUNT] [b|h|w] Read hardware register / memory live\n"
        "  poke ADDR VAL [b|h|w]     Write hardware register / memory live\n"
        "  hd / hexdump ADDR [COUNT] Formatted hex + ASCII memory dump\n"
        "  dump ADDR SIZE [sd_file]  Dump memory to binary stream or SD card file\n"
        "  ps / info / sys           Dump CPU, memory, USB, and UI status\n"
        "  open APP                  Open app (messages contacts music radio recorder notes\n"
        "                            alarm tools brick snake files img reader sysinfo usb monitor apps)\n"
        "  app [CMD]                 Dynamic App & RAM Manager (list|info|ram|run|stop|install|uninstall|gui)\n"
        "  close                     Close active apps back to Home screen\n"
        "  tasks                     List FreeRTOS tasks, states, priorities, stack margins\n"
        "  gpadc [0..7]              Read 10-bit SAR GPADC channels (battery, VBUS, aux 0..5)\n"
        "  bat                       Read battery voltage, %, and charger status\n"
        "  sdinfo / sd               SD/MMC card CID/CSD, capacity, bus speed, registers\n"
        "  flash                     SPI NOR Flash JEDEC ID, status registers, geometry\n"
        "  i2cscan [1|2|3]           Scan I2C bus (0x08..0x77) for connected chips\n"
        "  ls [path]                 List files and directories on storage\n"
        "  cat <path> [max]          Read and display file contents\n"
        "  df                        Show storage disk space and cluster usage\n"
        "  lcd [speed|ac|osc|vcom|prof] LCD/GOUDA speed (max/turbo/fast/balanced/safe/hex) & stride tuning\n"
        "  dma [status|bench|auto]   Hardware memory-to-memory DMA status & benchmark\n"
        "  vocclk [MHz]              Read or set VoC audio DSP coprocessor clock MHz\n"
        "  keypad                    Inspect hardware 5x5 keypad matrix scan & events\n"
        "  rtc / date / time         Read or set hardware RTC [YYYY-MM-DD] [HH:MM[:SS]]\n"
        "  sync [TIMESTAMP]          Sync hardware clock from host timestamp\n"
        "  pmu [REG [VAL]|rails]     Read/write PMU ISPI register or dump power rails\n"
        "  regs [aud|pmu|aif|all]    Dump live hardware registers in one shot\n"
        "  aud [vol|route|tone|diag] Audio volume, routing (spk/hp), and diagnostics\n"
        "  voc / aud status          Inspect audio player and VoC DSP coprocessor state\n"
        "  fm [open|close|tune|vol]  FM tuner live control & status\n"
        "  torch [0|1|toggle|scan]   Control or scan hardware flashlight LED pins\n"
        "  charge [status|off|on|limit] Battery charger suspend & current limit\n"
        "  cam [info|probe|reg|shot|diag] Camera controller, sensor & hardware diagnostics\n"
        "  bl [0..255]               Set LCD backlight brightness live\n"
        "  vib [0|1|ms]              Control vibrator motor live\n"
        "  kpled [0..7]              Control keypad backlight LED (0=off, 1..7)\n"
        "  freq [MHz]                Read real clock + benchmark, or set CPU MHz live\n"
        "  bench                     Time a fixed CPU loop\n"
        "  ebc [show|set REG HEX]    Inspect/tune EBC CS1 PSRAM timings (40c/418/41c/latch)\n"
        "  hwprobe                   Register-only loop and read clock/cache settings\n"
        "  memprobe [read|write]     PSRAM scratch test (write modifies scratch)\n"
        "  top                       CPU load, heap, stack, frame time, power state\n"
        "  idle [0|1]                Toggle idle CPU clock-gating (Cpu_Sleep)\n"
        "  pwr [off|on|SEC]          Screen power state / auto-off timeout (0=never)\n"
        "  echo TEXT                 Print text\n"
        "  kload <size>              Stream binary image to staging RAM (0xA2680000)\n"
        "  kexec [size]              Hot-reload & boot staged binary into 0x82000280\n"
        "  reboot                    Trigger hardware soft reset\n");
}

static void cmd_shot(veebha_shell_out_fn out_fn, void *ctx)
{
    size_t fb_bytes = (size_t)(LCD_WIDTH * LCD_HEIGHT * 2);
    uint32_t crc = veebha_crc32_ieee(0, lcd_fb, fb_bytes);

    shell_printf(out_fn, ctx, "DATA %u\n", (unsigned)fb_bytes);
    if (out_fn) {
        out_fn((const uint8_t *)lcd_fb, fb_bytes, ctx);
    }
    shell_printf(out_fn, ctx, "END %08x\n", (unsigned)crc);
}

static void cmd_key(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    static const struct {
        const char *name;
        uint8_t code;
    } key_map[] = {
        { "up",     KEY_UP },
        { "down",   KEY_DOWN },
        { "left",   KEY_LEFT },
        { "right",  KEY_RIGHT },
        { "center", KEY_CENTER },
        { "ok",     KEY_CENTER },
        { "select", KEY_CENTER },
        { "lsoft",  KEY_LSOFT },
        { "rsoft",  KEY_RSOFT },
        { "back",   KEY_RSOFT },
        { "dial",   KEY_DIAL },
        { "call",   KEY_DIAL },
        { "end",    KEY_END },
        { "power",  KEY_END },
        { "star",   KEY_STAR },
        { "*",      KEY_STAR },
        { "hash",   KEY_HASH },
        { "#",      KEY_HASH },
    };

    if (argc < 2) {
        shell_puts(out_fn, ctx, "usage: key NAME... (up down left right center lsoft rsoft dial end 0-9 * #)\n");
        return;
    }

    for (int i = 1; i < argc; i++) {
        uint8_t code = 0;
        if (argv[i][0] >= '0' && argv[i][0] <= '9' && argv[i][1] == '\0') {
            code = (uint8_t)(KEY_0 + (argv[i][0] - '0'));
        } else {
            for (size_t k = 0; k < sizeof(key_map) / sizeof(key_map[0]); k++) {
                if (shell_str_eq_nocase(argv[i], key_map[k].name)) {
                    code = key_map[k].code;
                    break;
                }
            }
        }

        if (!code) {
            shell_printf(out_fn, ctx, "ERR unknown key '%s'\n", argv[i]);
            return;
        }

#if BOARD_HAS_HAL_SYS_STATS
        sys_power_activity();
        sys_power_wake();
#endif
        uint32_t now = shell_ticks_ms();
        key_event_t ev_down = { .code = code, .down = 1, .time = now };
        ui_handle_key(&ev_down);
        ui_run_frame();

        key_event_t ev_up = { .code = code, .down = 0, .time = now + 20 };
        ui_handle_key(&ev_up);
        ui_run_frame();
    }

    shell_puts(out_fn, ctx, "OK\n");
}


static void cmd_ps(veebha_shell_out_fn out_fn, void *ctx)
{
    screen_t *top = ui_top();
    const char *title = (top && top->title) ? top->title : "(Home/Idle)";
    const board_info_t *bi = board_get_info();

    shell_puts(out_fn, ctx, "=== VeebhaOS v2.0 Live Hardware & System Telemetry ===\n");
#if BOARD_HAS_SHELL_HW_DEBUG && BOARD_HAS_HAL_CALENDAR && BOARD_HAS_HAL_PMD && BOARD_HAS_RTOS_TASKS && BOARD_HAS_HAL_USB
    hal_calendar_time_t rtc_tm;
    char rtc_buf[32] = "N/A";
    if (hal_CalendarGetTime(&rtc_tm)) {
        hal_CalendarFormat(rtc_buf, sizeof(rtc_buf), &rtc_tm);
    }
    shell_printf(out_fn, ctx,
        "Board      : %s %s (%s)\n"
        "CPU Clock  : %u MHz\n"
        "Reset Cause: %s\n"
        "Uptime     : %u ms\n"
        "RTC Clock  : %s\n"
        "Battery    : %u mV (%u%%, raw=0x%03x, %s)\n"
        "Heap Free  : %u bytes\n"
        "USB State  : %s (TX: %u B, RX: %u B, IRQs: %u)\n",
        bi ? bi->brand : "Veebha",
        bi ? bi->model : "Target",
        bi ? bi->cpu_name : "Generic",
        (unsigned)(hal_SysGetCpuFreqHz() / 1000000u),
        hal_SysGetResetCauseString(),
        (unsigned)shell_ticks_ms(),
        rtc_buf,
        (unsigned)hal_PmdGetBatteryMv(),
        (unsigned)hal_PmdGetBatteryPercent(),
        (unsigned)hal_PmdGetBatteryRaw(),
        hal_PmdIsChargerPlugged() ? "CHARGING/VBUS" : "BATTERY",
        (unsigned)xPortGetFreeHeapSize(),
        usb_cdc_get_state_string(),
        (unsigned)usb_cdc_get_total_bytes_sent(),
        (unsigned)usb_cdc_get_total_bytes_recv(),
        (unsigned)usb_cdc_get_irq_count());
#else
    shell_printf(out_fn, ctx,
        "Board      : %s (%s)\n"
        "Uptime     : %u ms\n",
        bi ? bi->model : "VeebhaOS Target",
        bi ? bi->arch : "POSIX",
        (unsigned)shell_ticks_ms());
#endif
    shell_printf(out_fn, ctx,
        "Display    : %dx%d RGB565 (fb @ %p, %u bytes)\n"
        "UI Stack   : depth=%d, active=\"%s\"\n"
        "Build      : #%u (%s %s %s)\n"
        "Shell Cmds : %u (last: \"%s\")\n",
        LCD_WIDTH, LCD_HEIGHT, (void *)lcd_fb, (unsigned)(LCD_WIDTH * LCD_HEIGHT * 2),
        ui_depth(), title,
        (unsigned)VEEBHA_BUILD_NUM, VEEBHA_GIT_HASH, VEEBHA_BUILD_DATE, VEEBHA_BUILD_TIME,
        (unsigned)s_cmd_count, s_last_cmd);
}

static void cmd_db(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    if (argc < 2 || shell_str_eq_nocase(argv[1], "list")) {
        int n = db_count();
        shell_printf(out_fn, ctx, "DB entries (%d, dirty=%d):\n", n, db_is_dirty() ? 1 : 0);
        for (int i = 0; i < n; i++) {
            const db_entry_t *e = db_entry_at(i);
            if (!e) continue;
            if (e->type == DB_TYPE_INT)
                shell_printf(out_fn, ctx, "  %s = %d\n", e->key, (int)e->ival);
            else if (e->type == DB_TYPE_STR)
                shell_printf(out_fn, ctx, "  %s = \"%s\"\n", e->key, e->sval);
        }
        return;
    }
    if (shell_str_eq_nocase(argv[1], "get") && argc >= 3) {
        if (!db_has(argv[2])) {
            shell_printf(out_fn, ctx, "ERR: key not found\n");
            return;
        }
        const char *s = db_get_str(argv[2], NULL);
        if (s) shell_printf(out_fn, ctx, "%s = \"%s\"\n", argv[2], s);
        else shell_printf(out_fn, ctx, "%s = %d\n", argv[2], (int)db_get_int(argv[2], 0));
        return;
    }
    if (shell_str_eq_nocase(argv[1], "set") && argc >= 4) {
        uint32_t uval = 0;
        if (shell_parse_u32(argv[3], &uval)) {
            db_set_int(argv[2], (int32_t)uval);
            db_apply_settings();
            shell_printf(out_fn, ctx, "OK %s = %d\n", argv[2], (int)(int32_t)uval);
        } else {
            db_set_str(argv[2], argv[3]);
            shell_printf(out_fn, ctx, "OK %s = \"%s\"\n", argv[2], argv[3]);
        }
        return;
    }
    if (shell_str_eq_nocase(argv[1], "del") && argc >= 3) {
        shell_printf(out_fn, ctx, "%s\n", db_del(argv[2]) ? "OK" : "ERR: not found");
        return;
    }
    shell_printf(out_fn, ctx, "Usage: db [list | get <k> | set <k> <v> | del <k>]\n");
}

#if BOARD_HAS_HAL_USB
static void cmd_usbmsc(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    if (argc >= 2 && shell_str_eq_nocase(argv[1], "on")) {
        shell_puts(out_fn, ctx, "Switching USB to Mass Storage (RO)... CDC shell will detach.\n");
        usb_set_mode(USB_MODE_MSC);
        return;
    }
    if (argc >= 2 && shell_str_eq_nocase(argv[1], "off")) {
        usb_set_mode(USB_MODE_CDC);
        shell_puts(out_fn, ctx, "Switching USB to CDC-ACM.\n");
        return;
    }
    shell_printf(out_fn, ctx, "USB mode: %s | MSC cmds=%u last_op=0x%02X\n",
                 usb_get_mode() == USB_MODE_MSC ? "MSC (Mass Storage RO)" : "CDC (Shell)",
                 (unsigned)usb_msc_get_cmd_count(), (unsigned)usb_msc_get_last_op());
}
#endif

static void cmd_ver(veebha_shell_out_fn out_fn, void *ctx)
{
    shell_puts(out_fn, ctx, "=== VeebhaOS Build Information ===\n");
    shell_printf(out_fn, ctx, "Target  : %s\n", VEEBHA_BUILD_TARGET);
    shell_printf(out_fn, ctx, "Build   : #%u\n", (unsigned)VEEBHA_BUILD_NUM);
    shell_printf(out_fn, ctx, "Commit  : %s\n", VEEBHA_GIT_HASH);
    shell_printf(out_fn, ctx, "Desc    : %s\n", VEEBHA_GIT_DESC);
    shell_printf(out_fn, ctx, "Built   : %s %s\n", VEEBHA_BUILD_DATE, VEEBHA_BUILD_TIME);
}

static void cmd_open(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    if (argc < 2) {
        shell_puts(out_fn, ctx,
            "usage: open APP\n"
            "  apps: home messages contacts music radio recorder notes\n"
            "        alarm tools brick snake files sysinfo usb monitor graphs panel\n");
        return;
    }

    const char *app = argv[1];
    if (shell_str_eq_nocase(app, "home")) {
        while (ui_depth() > 1) ui_pop();
    } else if (shell_str_eq_nocase(app, "messages") || shell_str_eq_nocase(app, "msg")) {
        veebha_app_messages_open();
    } else if (shell_str_eq_nocase(app, "contacts")) {
        veebha_app_contacts_open();
    } else if (shell_str_eq_nocase(app, "music")) {
        veebha_app_music_open();
    } else if (shell_str_eq_nocase(app, "camera") || shell_str_eq_nocase(app, "cam")) {
        veebha_app_camera_open();
    } else if (shell_str_eq_nocase(app, "radio") || shell_str_eq_nocase(app, "fm")) {
        veebha_app_radio_open();
    } else if (shell_str_eq_nocase(app, "recorder") || shell_str_eq_nocase(app, "rec")) {
        veebha_app_recorder_open();
    } else if (shell_str_eq_nocase(app, "notes")) {
        veebha_app_notes_open();
    } else if (shell_str_eq_nocase(app, "alarm") || shell_str_eq_nocase(app, "alarms")) {
        veebha_app_alarm_open();
    } else if (shell_str_eq_nocase(app, "tools") || shell_str_eq_nocase(app, "calc")) {
        veebha_app_tools_open();
    } else if (shell_str_eq_nocase(app, "brick") || shell_str_eq_nocase(app, "games")) {
        veebha_app_brick_game_open();
    } else if (shell_str_eq_nocase(app, "snake")) {
        veebha_app_snake_open();
    } else if (shell_str_eq_nocase(app, "chip8") || shell_str_eq_nocase(app, "ch8")) {
        extern void veebha_app_chip8_open(void);
        extern void veebha_app_chip8_open_file(const char *path);
        if (argc >= 3) {
            char path_buf[192];
            size_t pos = 0;
            for (int i = 2; i < argc && pos + 1 < sizeof(path_buf); i++) {
                if (i > 2 && pos + 1 < sizeof(path_buf)) path_buf[pos++] = ' ';
                size_t alen = strlen(argv[i]);
                if (pos + alen >= sizeof(path_buf)) alen = sizeof(path_buf) - 1 - pos;
                memcpy(path_buf + pos, argv[i], alen);
                pos += alen;
            }
            path_buf[pos] = '\0';
            veebha_app_chip8_open_file(path_buf);
        } else veebha_app_chip8_open();
    } else if (shell_str_eq_nocase(app, "gb") || shell_str_eq_nocase(app, "gbc") || shell_str_eq_nocase(app, "gnuboy")) {
        extern void veebha_app_gb_open(void);
        extern void veebha_app_gb_open_file(const char *path);
        if (argc >= 3) {
            char path_buf[192];
            size_t pos = 0;
            for (int i = 2; i < argc && pos + 1 < sizeof(path_buf); i++) {
                if (i > 2 && pos + 1 < sizeof(path_buf)) path_buf[pos++] = ' ';
                size_t alen = strlen(argv[i]);
                if (pos + alen >= sizeof(path_buf)) alen = sizeof(path_buf) - 1 - pos;
                memcpy(path_buf + pos, argv[i], alen);
                pos += alen;
            }
            path_buf[pos] = '\0';
            veebha_app_gb_open_file(path_buf);
        } else veebha_app_gb_open();
    } else if (shell_str_eq_nocase(app, "nes") || shell_str_eq_nocase(app, "infones")) {
        extern void veebha_app_nes_open(void);
        extern void veebha_app_nes_open_file(const char *path);
        if (argc >= 3) {
            char path_buf[192];
            size_t pos = 0;
            for (int i = 2; i < argc && pos + 1 < sizeof(path_buf); i++) {
                if (i > 2 && pos + 1 < sizeof(path_buf)) path_buf[pos++] = ' ';
                size_t alen = strlen(argv[i]);
                if (pos + alen >= sizeof(path_buf)) alen = sizeof(path_buf) - 1 - pos;
                memcpy(path_buf + pos, argv[i], alen);
                pos += alen;
            }
            path_buf[pos] = '\0';
            veebha_app_nes_open_file(path_buf);
        } else veebha_app_nes_open();
    } else if (shell_str_eq_nocase(app, "j2me") || shell_str_eq_nocase(app, "java") || shell_str_eq_nocase(app, "jar")) {
        extern void veebha_app_j2me_open(void);
        extern void veebha_app_j2me_open_file(const char *path);
        if (argc >= 3) {
            char path_buf[192];
            size_t pos = 0;
            for (int i = 2; i < argc && pos + 1 < sizeof(path_buf); i++) {
                if (i > 2 && pos + 1 < sizeof(path_buf)) path_buf[pos++] = ' ';
                size_t alen = strlen(argv[i]);
                if (pos + alen >= sizeof(path_buf)) alen = sizeof(path_buf) - 1 - pos;
                memcpy(path_buf + pos, argv[i], alen);
                pos += alen;
            }
            path_buf[pos] = '\0';
            veebha_app_j2me_open_file(path_buf);
        } else veebha_app_j2me_open();
    } else if (shell_str_eq_nocase(app, "reader") || shell_str_eq_nocase(app, "book") || shell_str_eq_nocase(app, "txt")) {
        if (argc >= 3) {
            char path_buf[192];
            size_t pos = 0;
            for (int i = 2; i < argc && pos + 1 < sizeof(path_buf); i++) {
                if (i > 2 && pos + 1 < sizeof(path_buf)) path_buf[pos++] = ' ';
                size_t alen = strlen(argv[i]);
                if (pos + alen >= sizeof(path_buf)) alen = sizeof(path_buf) - 1 - pos;
                memcpy(path_buf + pos, argv[i], alen);
                pos += alen;
            }
            path_buf[pos] = '\0';
            veebha_app_reader_open_file(path_buf);
        } else veebha_app_reader_open();
    } else if (shell_str_eq_nocase(app, "files")) {
        veebha_app_files_open();
    } else if (shell_str_eq_nocase(app, "img") || shell_str_eq_nocase(app, "image") || shell_str_eq_nocase(app, "gallery")) {
        if (argc >= 3) {
            char path_buf[192];
            size_t pos = 0;
            for (int i = 2; i < argc && pos + 1 < sizeof(path_buf); i++) {
                if (i > 2 && pos + 1 < sizeof(path_buf)) path_buf[pos++] = ' ';
                size_t alen = strlen(argv[i]);
                if (pos + alen >= sizeof(path_buf)) alen = sizeof(path_buf) - 1 - pos;
                memcpy(path_buf + pos, argv[i], alen);
                pos += alen;
            }
            path_buf[pos] = '\0';
            veebha_app_img_open_file(path_buf);
        } else veebha_app_img_open();
    } else if (shell_str_eq_nocase(app, "sysinfo") || shell_str_eq_nocase(app, "info")) {
        veebha_app_sysinfo_open();
    } else if (shell_str_eq_nocase(app, "usb")) {
        veebha_app_usb_open();
    } else if (shell_str_eq_nocase(app, "monitor") || shell_str_eq_nocase(app, "mon")) {
        veebha_app_monitor_open();
    } else if (shell_str_eq_nocase(app, "graphs") || shell_str_eq_nocase(app, "graph")) {
        veebha_app_graphs_open();
    } else if (shell_str_eq_nocase(app, "panel")) {
        veebha_panel_toggle();
    } else if (shell_str_eq_nocase(app, "apps")) {
        veebha_app_mgr_gui_open();
    } else if (veebha_app_mgr_run(app)) {
        /* Launched dynamic app from RAM arena */
    } else {
        shell_printf(out_fn, ctx, "ERR unknown app '%s'\n", app);
        return;
    }

    ui_run_frame();
    shell_printf(out_fn, ctx, "OK opened %s\n", app);
}

static void cmd_torch(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    if (argc >= 2 && shell_str_eq_nocase(argv[1], "scan")) {
#if BOARD_HAS_HAL_TORCH && BOARD_HAS_HAL_TIMER
        shell_puts(out_fn, ctx, "=== Flashlight / Torch Check ===\n");
        shell_puts(out_fn, ctx, "Testing the supported PMU red torch sink for 1.5 seconds...\n");
        bool was_on = hal_TorchIsOn();
        uint8_t old_level = hal_TorchGetLevel();
        hal_TorchSet(true);
        timer_delay_ms(1500);
        hal_TorchSetLevel(old_level);
        if (!was_on) hal_TorchSet(false);
        shell_puts(out_fn, ctx, "Torch check complete; previous torch state restored.\n");
        return;
#else
        shell_puts(out_fn, ctx, "Torch scan simulated complete.\n");
        return;
#endif
    }

    if (argc >= 4 && shell_str_eq_nocase(argv[1], "pin")) {
#if BOARD_HAS_SHELL_HW_DEBUG
        const char *type = argv[2];
        uint32_t num = 0;
        if (argc > 5 || !shell_parse_u32(argv[3], &num)) {
            shell_puts(out_fn, ctx, "Usage: torch pin <gpo|gpio|pmu|pwl> <number> [value]\n");
            return;
        }
        uint32_t val = 1;
        if (argc == 5 && !shell_parse_u32(argv[4], &val)) {
            shell_puts(out_fn, ctx, "ERR invalid pin value\n");
            return;
        }

        if (shell_str_eq_nocase(type, "gpo")) {
            if (num > 6 || val > 1) {
                shell_puts(out_fn, ctx, "ERR GPO must be 0..6 and value 0 or 1\n");
                return;
            }
            if (num == 6) {
                hwp_configRegs->Alt_mux_select = (hwp_configRegs->Alt_mux_select & ~CFG_REGS_PWL1_MASK) | CFG_REGS_PWL1_GPO_6;
            }
            if (val) hal_GpoSet((UINT8)num);
            else hal_GpoClr((UINT8)num);
            shell_printf(out_fn, ctx, "OK GPO %u <= %u\n", (unsigned)num, (unsigned)val);
        } else if (shell_str_eq_nocase(type, "gpio")) {
            if (num >= 32 || val > 1) {
                shell_puts(out_fn, ctx, "ERR GPIO must be 0..31 and value 0 or 1\n");
                return;
            }
            hal_GpioSetPinDirection((UINT8)num, HAL_GPIO_DIR_OUTPUT);
            hal_GpioSetPin((UINT8)num, val ? TRUE : FALSE);
            shell_printf(out_fn, ctx, "OK GPIO %u <= %u\n", (unsigned)num, (unsigned)val);
        } else if (shell_str_eq_nocase(type, "pmu")) {
            if (num > 0xffff) {
                shell_puts(out_fn, ctx, "ERR PMU value must fit in 16 bits\n");
                return;
            }
            hal_IspiWrite(HAL_ISPI_CS_PMU, 0x3E, (UINT16)num);
            shell_printf(out_fn, ctx, "OK PMU 0x3E <= 0x%04x\n", (unsigned)num);
        } else if (shell_str_eq_nocase(type, "pwl")) {
            if (num > 255) {
                shell_puts(out_fn, ctx, "ERR PWL level must be 0..255\n");
                return;
            }
            hal_PwlSelLevel(HAL_PWL_1, (UINT8)num);
            shell_printf(out_fn, ctx, "OK PWL1 <= %u\n", (unsigned)num);
        } else {
            shell_puts(out_fn, ctx, "Usage: torch pin <gpo|gpio|pmu|pwl> <number> [value]\n");
        }
        return;
#endif
    }

#if BOARD_HAS_HAL_TORCH
    if (argc >= 2 && shell_str_eq_nocase(argv[1], "level")) {
        uint32_t level;
        if (argc != 3 || !shell_parse_u32(argv[2], &level) || level > 7) {
            shell_puts(out_fn, ctx, "Usage: torch level <0..7>\n");
            return;
        }
        hal_TorchSetLevel((uint8_t)level);
        shell_printf(out_fn, ctx, "OK torch=%s level=%u\n",
                     hal_TorchIsOn() ? "ON" : "OFF", (unsigned)hal_TorchGetLevel());
        return;
    }
    if (argc >= 2 && shell_str_eq_nocase(argv[1], "status")) {
        shell_printf(out_fn, ctx, "torch=%s level=%u channels=0x%02x\n",
                     hal_TorchIsOn() ? "ON" : "OFF",
                     (unsigned)hal_TorchGetLevel(),
                     (unsigned)hal_TorchGetChannels());
        return;
    }
    if (argc > 2) {
        shell_puts(out_fn, ctx, "Usage: torch [on|off|toggle|status|level <0..7>|scan]\n");
        return;
    }
#endif

    bool state = false;
    if (argc < 2 || shell_str_eq_nocase(argv[1], "toggle")) {
#if BOARD_HAS_HAL_TORCH
        state = hal_TorchToggle();
#else
        static bool sim_torch = false;
        sim_torch = !sim_torch;
        state = sim_torch;
#endif
    } else if (shell_str_eq_nocase(argv[1], "on") || strcmp(argv[1], "1") == 0) {
        state = true;
#if BOARD_HAS_HAL_TORCH
        hal_TorchSet(state);
#endif
    } else if (shell_str_eq_nocase(argv[1], "off") || strcmp(argv[1], "0") == 0) {
        state = false;
#if BOARD_HAS_HAL_TORCH
        hal_TorchSet(state);
#endif
    } else {
        shell_puts(out_fn, ctx, "Usage: torch [on|off|toggle|status|level <0..7>|scan]\n");
        return;
    }
    shell_printf(out_fn, ctx, "OK torch=%s\n", state ? "ON" : "OFF");
}

static void cmd_charge(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_HAL_PMD && BOARD_HAS_SHELL_HW_DEBUG
    if (argc >= 2 && (shell_str_eq_nocase(argv[1], "off") || shell_str_eq_nocase(argv[1], "suspend") || shell_str_eq_nocase(argv[1], "stop") || strcmp(argv[1], "0") == 0)) {
        hal_PmdSetCharging(FALSE);
        shell_puts(out_fn, ctx, "OK Charging SUSPENDED (VBUS isolated, battery will not charge)\n");
        return;
    }
    if (argc >= 2 && (shell_str_eq_nocase(argv[1], "on") || shell_str_eq_nocase(argv[1], "resume") || shell_str_eq_nocase(argv[1], "start") || strcmp(argv[1], "1") == 0)) {
        hal_PmdSetCharging(TRUE);
        shell_puts(out_fn, ctx, "OK Charging RESUMED (CC/CV charging active)\n");
        return;
    }
    if (argc >= 3 && shell_str_eq_nocase(argv[1], "limit")) {
        uint32_t ma = 400;
        shell_parse_u32(argv[2], &ma);
        hal_PmdSetChargeCurrent((UINT16)ma);
        shell_printf(out_fn, ctx, "OK Charging current limit set to %u mA\n", (unsigned)hal_PmdGetChargeCurrent());
        return;
    }

    // Default: status dump
    BOOL plugged = hal_PmdIsChargerPlugged();
    BOOL enabled = hal_PmdGetChargingEnabled();
    UINT16 current_ma = hal_PmdGetChargeCurrent();
    UINT16 batt_mv = hal_PmdGetBatteryMv();
    UINT8 batt_pct = hal_PmdGetBatteryPercent();
    UINT16 reg14 = hal_PmdReadReg(PMU_REG_CHARGER_STATUS);
    UINT16 reg15 = hal_PmdReadReg(0x15);

    shell_puts(out_fn, ctx, "=== VeebhaOS Battery & Charger Controller ===\n");
    shell_printf(out_fn, ctx,
                 "VBUS / Charger Plugged : %s (5.0V USB)\n"
                 "Charging State         : %s\n"
                 "Current Limit (CC Mode): %u mA\n"
                 "Battery Voltage        : %u mV\n"
                 "Battery Level          : %u %%\n"
                 "PMU Reg 0x14 (Status)  : 0x%04X\n"
                 "PMU Reg 0x15 (Control) : 0x%04X\n",
                 plugged ? "YES" : "NO",
                 enabled ? (plugged ? "CHARGING" : "ENABLED (unplugged)") : "SUSPENDED / OFF",
                 (unsigned)current_ma,
                 (unsigned)batt_mv,
                 (unsigned)batt_pct,
                 (unsigned)reg14,
                 (unsigned)reg15);
#else
    (void)argc; (void)argv;
    shell_puts(out_fn, ctx, "=== VeebhaOS Battery & Charger Controller (Simulated) ===\n");
    shell_puts(out_fn, ctx,
                 "VBUS / Charger Plugged : YES (5.0V USB)\n"
                 "Charging State         : CHARGING\n"
                 "Current Limit (CC Mode): 400 mA\n"
                 "Battery Voltage        : 4200 mV\n"
                 "Battery Level          : 100 %\n");
#endif
}


static void cmd_backlight(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    uint32_t level = 200;
    if (argc < 2 || !shell_parse_u32(argv[1], &level) || level > 255) {
        shell_puts(out_fn, ctx, "usage: bl <0..255>\n");
        return;
    }
#if BOARD_HAS_HAL_SYS_STATS
    uint8_t pmd = (uint8_t)((level * 7 + 127) / 255);
    if (pmd < 1 && level > 0) pmd = 1;
    sys_power_set_brightness(pmd);
    hal_BacklightSetLevel((uint8_t)level);
#endif
    shell_printf(out_fn, ctx, "OK backlight=%u\n", (unsigned)level);
}


static void cmd_top(veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_HAL_SYS_STATS
    static const char *const pw[] = { "ON", "DIM", "OFF" };
    uint32_t l = sys_cpu_load_pm();
    shell_printf(out_fn, ctx,
        "CPU load   : %u.%u %% @ %u MHz (idle gating %s, %u wakeups)\n"
        "Frame      : %u us, %u fps\n"
        "Heap       : %u KB free, %u KB low-water, %u tasks\n"
        "UI stack   : %u B free\n"
        "Screen     : %s (timeout %us, idle %us)\n"
        "Key bounce : %u rejected\n",
        (unsigned)(l / 10), (unsigned)(l % 10), (unsigned)(hal_SysGetCpuFreqHwHz() / 1000000u),
        sys_idle_sleep_enabled() ? "ON" : "OFF", (unsigned)sys_idle_wakes(),
        (unsigned)sys_frame_us(), (unsigned)sys_fps(),
        (unsigned)(xPortGetFreeHeapSize() / 1024), (unsigned)(sys_heap_min_free() / 1024),
        (unsigned)sys_task_count(),
        (unsigned)(sys_ui_stack_free_words() * 4),
        pw[sys_power_state()], (unsigned)sys_power_get_timeout(),
        (unsigned)(sys_power_idle_ms(timer_get_ms()) / 1000),
        (unsigned)sys_bounce_rejected());
#else
    shell_puts(out_fn, ctx, "top: n/a on simulator\n");
#endif
}

static void cmd_idle(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_HAL_SYS_STATS
    if (argc >= 2)
        sys_idle_sleep_enable(argv[1][0] == '1' || shell_str_eq_nocase(argv[1], "on"));
    shell_printf(out_fn, ctx, "OK idle-gating=%s\n", sys_idle_sleep_enabled() ? "ON" : "OFF");
#else
    (void)argc; (void)argv;
    shell_puts(out_fn, ctx, "idle: n/a on simulator\n");
#endif
}

static void cmd_pwr(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_HAL_SYS_STATS
    if (argc >= 2) {
        uint32_t v = 0;
        if (shell_str_eq_nocase(argv[1], "off")) {
            sys_power_force_off();
        } else if (shell_str_eq_nocase(argv[1], "on") || shell_str_eq_nocase(argv[1], "wake")) {
            sys_power_wake();
        } else if (shell_parse_u32(argv[1], &v)) {
            sys_power_set_timeout(v);
        } else {
            shell_puts(out_fn, ctx, "usage: pwr [off|on|SECONDS(0=never)]\n");
            return;
        }
    }
    {
        static const char *const pw[] = { "ON", "DIM", "OFF" };
        shell_printf(out_fn, ctx, "OK screen=%s timeout=%us\n", pw[sys_power_state()],
                     (unsigned)sys_power_get_timeout());
    }
#else
    (void)argc; (void)argv;
    shell_puts(out_fn, ctx, "pwr: n/a on simulator\n");
#endif
}

static void cmd_bat(veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_HAL_PMD && BOARD_HAS_SHELL_HW_DEBUG
    UINT16 raw = hal_PmdGetBatteryRaw();
    UINT16 mv  = hal_PmdGetBatteryMv();
    UINT8  pct = hal_PmdGetBatteryPercent();
    BOOL   chg = hal_PmdIsChargerPlugged();
    UINT16 st  = hal_IspiRead(HAL_ISPI_CS_PMU, PMU_REG_CHARGER_STATUS);
    shell_printf(out_fn, ctx,
                 "Battery   : %u%% (%u mV, GPADC raw=0x%03x)\n"
                 "Charger   : %s (PMU_CHARGER_STATUS=0x%04x)\n",
                 (unsigned)pct, (unsigned)mv, (unsigned)raw,
                 chg ? "PLUGGED (AC_ON)" : "UNPLUGGED", (unsigned)st);
#else
    shell_puts(out_fn, ctx, "Battery   : 96% (4150 mV, simulated)\nCharger   : PLUGGED\n");
#endif
}

static uint8_t rtc_calc_weekday(uint16_t y, uint8_t m, uint8_t d)
{
    static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) y -= 1;
    return (uint8_t)((y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7);
}

static bool parse_digits_u32(const char **pp, uint32_t *pval)
{
    const char *p = *pp;
    if (*p < '0' || *p > '9') return false;
    uint32_t v = 0;
    while (*p >= '0' && *p <= '9') {
        v = v * 10 + (uint32_t)(*p - '0');
        p++;
    }
    *pval = v;
    *pp = p;
    return true;
}

static bool parse_date_str(const char *str, uint16_t *pyear, uint8_t *pmon, uint8_t *pday)
{
    const char *p = str;
    uint32_t y = 0, m = 0, d = 0;
    if (!parse_digits_u32(&p, &y)) return false;
    if (*p != '-' && *p != '/') return false;
    p++;
    if (!parse_digits_u32(&p, &m)) return false;
    if (*p != '-' && *p != '/') return false;
    p++;
    if (!parse_digits_u32(&p, &d)) return false;

    if (y < 100) y += 2000;
    if (y < 2000 || y > 2099 || m < 1 || m > 12 || d < 1 || d > 31) return false;

    *pyear = (uint16_t)y;
    *pmon = (uint8_t)m;
    *pday = (uint8_t)d;
    return true;
}

static bool parse_time_str(const char *str, uint8_t *phour, uint8_t *pmin, uint8_t *psec)
{
    const char *p = str;
    uint32_t h = 0, mi = 0, s = 0;
    if (!parse_digits_u32(&p, &h)) return false;
    if (*p != ':') return false;
    p++;
    if (!parse_digits_u32(&p, &mi)) return false;
    if (*p == ':') {
        p++;
        if (!parse_digits_u32(&p, &s)) return false;
    }
    if (h >= 24 || mi >= 60 || s >= 60) return false;

    *phour = (uint8_t)h;
    *pmin = (uint8_t)mi;
    *psec = (uint8_t)s;
    return true;
}

static void cmd_rtc(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_HAL_CALENDAR
    hal_calendar_time_t rt;
    hal_CalendarGetTime(&rt);

    int arg_idx = 1;
    if (arg_idx < argc && (shell_str_eq_nocase(argv[arg_idx], "set") || shell_str_eq_nocase(argv[arg_idx], "sync"))) {
        arg_idx++;
    }

    if (arg_idx < argc) {
        bool date_set = false;
        bool time_set = false;
        char combined[32];
        const char *first = argv[arg_idx];

        const char *t_pos = strchr(first, 'T');
        if (!t_pos) t_pos = strchr(first, '_');

        if (t_pos && (size_t)(t_pos - first) < sizeof(combined) - 1) {
            size_t dlen = (size_t)(t_pos - first);
            memcpy(combined, first, dlen);
            combined[dlen] = '\0';
            if (parse_date_str(combined, &rt.year, &rt.month, &rt.day)) {
                date_set = true;
            }
            if (parse_time_str(t_pos + 1, &rt.hour, &rt.min, &rt.sec)) {
                time_set = true;
            }
        } else if (parse_date_str(first, &rt.year, &rt.month, &rt.day)) {
            date_set = true;
            if (arg_idx + 1 < argc && parse_time_str(argv[arg_idx + 1], &rt.hour, &rt.min, &rt.sec)) {
                time_set = true;
                arg_idx++;
            }
        } else if (parse_time_str(first, &rt.hour, &rt.min, &rt.sec)) {
            time_set = true;
        }

        if (date_set || time_set) {
            rt.wDay = rtc_calc_weekday(rt.year, rt.month, rt.day);
            if (!hal_CalendarSetTime(&rt)) {
                shell_puts(out_fn, ctx, "ERR failed to set hardware calendar\n");
                return;
            }
            ui_redraw();
        } else {
            shell_puts(out_fn, ctx, "usage: rtc [YYYY-MM-DD] [HH:MM[:SS]] | [YYYY-MM-DDTHH:MM:SS]\n");
            return;
        }
    }

    hal_CalendarGetTime(&rt);
    shell_printf(out_fn, ctx, "RTC: %04u-%02u-%02u %02u:%02u:%02u (%s)\n",
                 (unsigned)rt.year, (unsigned)rt.month, (unsigned)rt.day,
                 (unsigned)rt.hour, (unsigned)rt.min, (unsigned)rt.sec,
                 hal_CalendarGetWeekdayName(rt.wDay));
#else
    static uint16_t s_sim_year = 2026;
    static uint8_t  s_sim_mon  = 11;
    static uint8_t  s_sim_day  = 10;
    static uint8_t  s_sim_hour = 13;
    static uint8_t  s_sim_min  = 45;
    static uint8_t  s_sim_sec  = 0;
    static uint8_t  s_sim_wday = 2;

    int arg_idx = 1;
    if (arg_idx < argc && (shell_str_eq_nocase(argv[arg_idx], "set") || shell_str_eq_nocase(argv[arg_idx], "sync"))) {
        arg_idx++;
    }

    if (arg_idx < argc) {
        bool date_set = false;
        bool time_set = false;
        char combined[32];
        const char *first = argv[arg_idx];

        const char *t_pos = strchr(first, 'T');
        if (!t_pos) t_pos = strchr(first, '_');

        if (t_pos && (size_t)(t_pos - first) < sizeof(combined) - 1) {
            size_t dlen = (size_t)(t_pos - first);
            memcpy(combined, first, dlen);
            combined[dlen] = '\0';
            if (parse_date_str(combined, &s_sim_year, &s_sim_mon, &s_sim_day)) {
                date_set = true;
            }
            if (parse_time_str(t_pos + 1, &s_sim_hour, &s_sim_min, &s_sim_sec)) {
                time_set = true;
            }
        } else if (parse_date_str(first, &s_sim_year, &s_sim_mon, &s_sim_day)) {
            date_set = true;
            if (arg_idx + 1 < argc && parse_time_str(argv[arg_idx + 1], &s_sim_hour, &s_sim_min, &s_sim_sec)) {
                time_set = true;
                arg_idx++;
            }
        } else if (parse_time_str(first, &s_sim_hour, &s_sim_min, &s_sim_sec)) {
            time_set = true;
        }

        if (date_set || time_set) {
            s_sim_wday = rtc_calc_weekday(s_sim_year, s_sim_mon, s_sim_day);
            ui_redraw();
        } else {
            shell_puts(out_fn, ctx, "usage: rtc [YYYY-MM-DD] [HH:MM[:SS]] | [YYYY-MM-DDTHH:MM:SS]\n");
            return;
        }
    }

    static const char * const wnames[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    shell_printf(out_fn, ctx, "RTC: %04u-%02u-%02u %02u:%02u:%02u (%s)\n",
                 (unsigned)s_sim_year, (unsigned)s_sim_mon, (unsigned)s_sim_day,
                 (unsigned)s_sim_hour, (unsigned)s_sim_min, (unsigned)s_sim_sec,
                 wnames[s_sim_wday % 7]);
#endif
}


static void cmd_vib(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    if (argc < 2) {
        shell_puts(out_fn, ctx, "usage: vib <0|1|ms>\n");
        return;
    }
    uint32_t v = 0;
    if (!shell_parse_u32(argv[1], &v)) {
        shell_puts(out_fn, ctx, "usage: vib <0|1|ms>\n");
        return;
    }
#if BOARD_HAS_HAL_PMD && BOARD_HAS_HAL_TIMER
    if (v == 0) {
        hal_PmdSetVibrator(FALSE);
        shell_puts(out_fn, ctx, "OK vibrator=0\n");
    } else if (v == 1) {
        hal_PmdSetVibrator(TRUE);
        shell_puts(out_fn, ctx, "OK vibrator=1\n");
    } else {
        if (v > 2000) v = 2000;
        hal_PmdSetVibrator(TRUE);
        timer_delay_ms(v);
        hal_PmdSetVibrator(FALSE);
        shell_printf(out_fn, ctx, "OK vibrated %u ms\n", (unsigned)v);
    }
#else
    shell_printf(out_fn, ctx, "OK vibrator=%u (simulated)\n", (unsigned)v);
#endif
}

static void cmd_kpled(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    if (argc < 2) {
        shell_puts(out_fn, ctx, "usage: kpled <0..7>\n");
        return;
    }
    uint32_t level = 0;
    if (!shell_parse_u32(argv[1], &level) || level > 7) {
        shell_puts(out_fn, ctx, "usage: kpled <0..7>\n");
        return;
    }
#if BOARD_HAS_HAL_PMD
    hal_PmdSetKeypadLed(level > 0 ? TRUE : FALSE, (UINT8)level);
#endif
    shell_printf(out_fn, ctx, "OK kpled=%u\n", (unsigned)level);
}


static void cmd_tasks(veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_RTOS_TASKS
    UBaseType_t num_tasks = uxTaskGetNumberOfTasks();
    if (num_tasks > 32) num_tasks = 32;

    static TaskStatus_t s_task_status[32];
    UBaseType_t populated = uxTaskGetSystemState(s_task_status, num_tasks, NULL);

    static const char * const state_names[] = {
        "Running", "Ready", "Blocked", "Suspended", "Deleted"
    };

    shell_puts(out_fn, ctx, "=== FreeRTOS Active Task Schedule & Stack Margins ===\n");
    shell_puts(out_fn, ctx, "ID  Name             State     Pri Base  MinStack(W)  MinStack(B)\n");
    shell_puts(out_fn, ctx, "-----------------------------------------------------------------\n");

    for (UBaseType_t i = 0; i < populated; i++) {
        TaskStatus_t *ts = &s_task_status[i];
        const char *st_str = (ts->eCurrentState <= eDeleted) ? state_names[ts->eCurrentState] : "Unknown";
        shell_printf(out_fn, ctx, "%-3u %-16s %-9s %2u  %2u    %6u W      %6u B\n",
                     (unsigned)ts->xTaskNumber,
                     ts->pcTaskName ? ts->pcTaskName : "unnamed",
                     st_str,
                     (unsigned)ts->uxCurrentPriority,
                     (unsigned)ts->uxBasePriority,
                     (unsigned)ts->usStackHighWaterMark,
                     (unsigned)(ts->usStackHighWaterMark * 4));
    }

    shell_printf(out_fn, ctx, "Tasks: %u active | Heap: %u B free (lowest ever: %u B)\n",
                 (unsigned)populated,
                 (unsigned)xPortGetFreeHeapSize(),
                 (unsigned)xPortGetMinimumEverFreeHeapSize());
#else
    shell_puts(out_fn, ctx, "=== FreeRTOS Active Task Schedule (Simulated) ===\n");
    shell_puts(out_fn, ctx, "ID  Name             State     Pri Base  MinStack(W)  MinStack(B)\n");
    shell_puts(out_fn, ctx, "-----------------------------------------------------------------\n");
    shell_puts(out_fn, ctx, "1   UI_Main          Running    3   3      1420 W       5680 B\n");
    shell_puts(out_fn, ctx, "2   AudioPlayer      Blocked    4   4       890 W       3560 B\n");
    shell_puts(out_fn, ctx, "3   ShellCDC         Ready      2   2      1100 W       4400 B\n");
    shell_puts(out_fn, ctx, "4   IDLE             Ready      0   0       460 W       1840 B\n");
    shell_puts(out_fn, ctx, "5   Tmr Svc          Blocked    4   4       480 W       1920 B\n");
    shell_puts(out_fn, ctx, "Tasks: 5 active | Heap: 786432 B free (lowest ever: 720896 B)\n");
#endif
}


/* ---- Dynamic Application & RAM Management Commands -------------------- */

static int parse_hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Staging buffer for streaming app installation over USB/UART */
static uint8_t s_staging_buf[16384];
static size_t  s_staging_len = 0;

static void cmd_app(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    veebha_app_mgr_init();

    if (argc < 2 || shell_str_eq_nocase(argv[1], "list")) {
        vapp_runtime_t *apps[VAPP_MAX_APPS];
        int count = veebha_app_mgr_list(apps, VAPP_MAX_APPS);
        size_t total_ram, used_ram, free_ram;
        int app_count;
        veebha_app_mgr_get_ram_stats(&total_ram, &used_ram, &free_ram, &app_count);

        shell_printf(out_fn, ctx, "=== Dynamic Applications (%d installed) ===\n", count);
        shell_puts(out_fn, ctx, "ID  NAME                 TYPE      STATE      RAM     CODE\n");
        shell_puts(out_fn, ctx, "--  -------------------  --------  ---------  ------  ------\n");
        for (int i = 0; i < count; i++) {
            vapp_runtime_t *a = apps[i];
            const char *type_str = "APP";
            if (a->header.app_type == VAPP_TYPE_GAME) type_str = "GAME";
            else if (a->header.app_type == VAPP_TYPE_UTILITY) type_str = "UTIL";
            else if (a->header.app_type == VAPP_TYPE_EXTENSION) type_str = "EXT";

            const char *state_str = "READY";
            if (a->state == VAPP_STATE_RUNNING) state_str = "RUNNING";
            else if (a->state == VAPP_STATE_PAUSED) state_str = "PAUSED";
            else if (a->state == VAPP_STATE_ERROR) state_str = "ERROR";

            shell_printf(out_fn, ctx, "%-2d  %-19s  %-8s  %-9s  %5u B  %5u B\n",
                         a->slot_id, a->header.name, type_str, state_str,
                         (unsigned)a->ram_allocated, (unsigned)a->header.code_size);
        }
        shell_printf(out_fn, ctx, "RAM Arena: %u KB used / %u KB total (%u KB free)\n",
                     (unsigned)(used_ram / 1024), (unsigned)(total_ram / 1024), (unsigned)(free_ram / 1024));
        return;
    }

    if (shell_str_eq_nocase(argv[1], "ram") || shell_str_eq_nocase(argv[1], "mem")) {
        size_t total_ram, used_ram, free_ram;
        int app_count;
        veebha_app_mgr_get_ram_stats(&total_ram, &used_ram, &free_ram, &app_count);
        unsigned pct = (total_ram > 0) ? (unsigned)((used_ram * 100) / total_ram) : 0;
        shell_printf(out_fn, ctx,
            "=== Dynamic App RAM Arena ===\n"
            "  Pool Size   : %u KB (%u bytes)\n"
            "  Used RAM    : %u KB (%u bytes) [%u%%]\n"
            "  Free RAM    : %u KB (%u bytes)\n"
            "  Apps Loaded : %d / %d slots\n",
            (unsigned)(total_ram / 1024), (unsigned)total_ram,
            (unsigned)(used_ram / 1024), (unsigned)used_ram, pct,
            (unsigned)(free_ram / 1024), (unsigned)free_ram,
            app_count, VAPP_MAX_APPS);
        return;
    }

    if (shell_str_eq_nocase(argv[1], "info")) {
        if (argc < 3) {
            shell_puts(out_fn, ctx, "usage: app info <name_or_id>\n");
            return;
        }
        vapp_runtime_t *a = veebha_app_mgr_find(argv[2]);
        if (!a) {
            shell_printf(out_fn, ctx, "ERR app '%s' not found\n", argv[2]);
            return;
        }
        const char *type_str = "Application";
        if (a->header.app_type == VAPP_TYPE_GAME) type_str = "Game";
        else if (a->header.app_type == VAPP_TYPE_UTILITY) type_str = "Utility";
        else if (a->header.app_type == VAPP_TYPE_EXTENSION) type_str = "Extension";

        shell_printf(out_fn, ctx, "=== App Info: %s ===\n", a->header.name);
        shell_printf(out_fn, ctx, "  Name        : %s\n", a->header.name);
        shell_printf(out_fn, ctx, "  Author      : %s\n", a->header.author);
        shell_printf(out_fn, ctx, "  Version     : %s\n", a->header.version);
        shell_printf(out_fn, ctx, "  Type        : %s\n", type_str);
        shell_printf(out_fn, ctx, "  Description : %s\n", a->header.description);
        shell_printf(out_fn, ctx, "  State       : %s (Slot %d)\n",
                     (a->state == VAPP_STATE_RUNNING) ? "RUNNING" : "INSTALLED", a->slot_id);
        shell_printf(out_fn, ctx, "  RAM Base    : 0x%08x\n", (unsigned)(uintptr_t)a->ram_base);
        shell_printf(out_fn, ctx, "  RAM Total   : %u bytes (%u KB)\n",
                     (unsigned)a->ram_allocated, (unsigned)(a->ram_allocated / 1024));
        shell_printf(out_fn, ctx, "  Code Size   : %u bytes\n", (unsigned)a->header.code_size);
        shell_printf(out_fn, ctx, "  Heap Budget : %u bytes\n", (unsigned)a->header.req_heap_bytes);
        shell_printf(out_fn, ctx, "  Peak RAM    : %u bytes\n", (unsigned)a->peak_ram_used);
        return;
    }

    if (shell_str_eq_nocase(argv[1], "run") || shell_str_eq_nocase(argv[1], "start")) {
        if (argc < 3) {
            shell_puts(out_fn, ctx, "usage: app run <name_or_id>\n");
            return;
        }
        if (veebha_app_mgr_run(argv[2])) {
            ui_run_frame();
            shell_printf(out_fn, ctx, "OK launched app '%s'\n", argv[2]);
        } else {
            shell_printf(out_fn, ctx, "ERR failed to launch app '%s'\n", argv[2]);
        }
        return;
    }

    if (shell_str_eq_nocase(argv[1], "stop")) {
        if (argc < 3) {
            shell_puts(out_fn, ctx, "usage: app stop <name_or_id>\n");
            return;
        }
        if (veebha_app_mgr_stop(argv[2])) {
            ui_run_frame();
            shell_printf(out_fn, ctx, "OK stopped app '%s'\n", argv[2]);
        } else {
            shell_printf(out_fn, ctx, "ERR failed to stop app '%s'\n", argv[2]);
        }
        return;
    }

    if (shell_str_eq_nocase(argv[1], "uninstall") || shell_str_eq_nocase(argv[1], "remove")) {
        if (argc < 3) {
            shell_puts(out_fn, ctx, "usage: app uninstall <name_or_id>\n");
            return;
        }
        if (veebha_app_mgr_uninstall(argv[2])) {
            shell_printf(out_fn, ctx, "OK uninstalled app '%s' and freed arena memory\n", argv[2]);
        } else {
            shell_printf(out_fn, ctx, "ERR failed to uninstall app '%s' (not found)\n", argv[2]);
        }
        return;
    }

    if (shell_str_eq_nocase(argv[1], "load") || shell_str_eq_nocase(argv[1], "chunk")) {
        if (argc >= 4 && (shell_str_eq_nocase(argv[2], "chunk") || shell_str_eq_nocase(argv[2], "write"))) {
            /* app load chunk <offset> <hex_data> */
            uint32_t offset = 0;
            if (!shell_parse_u32(argv[3], &offset) || offset >= sizeof(s_staging_buf)) {
                shell_puts(out_fn, ctx, "ERR invalid offset\n");
                return;
            }
            if (argc < 5) {
                shell_puts(out_fn, ctx, "usage: app load chunk <offset> <hex>\n");
                return;
            }
            const char *hex = argv[4];
            size_t hlen = strlen(hex);
            if (hlen % 2 != 0) {
                shell_puts(out_fn, ctx, "ERR hex length must be even\n");
                return;
            }
            size_t blen = hlen / 2;
            if (offset + blen > sizeof(s_staging_buf)) {
                shell_puts(out_fn, ctx, "ERR chunk exceeds staging buffer\n");
                return;
            }
            for (size_t i = 0; i < blen; i++) {
                int hi = parse_hex_digit(hex[i * 2]);
                int lo = parse_hex_digit(hex[i * 2 + 1]);
                if (hi < 0 || lo < 0) {
                    shell_puts(out_fn, ctx, "ERR invalid hex digit\n");
                    return;
                }
                s_staging_buf[offset + i] = (uint8_t)((hi << 4) | lo);
            }
            if (offset + blen > s_staging_len) {
                s_staging_len = offset + blen;
            }
            shell_printf(out_fn, ctx, "OK chunk offset=%u bytes=%u\n", (unsigned)offset, (unsigned)blen);
            return;
        } else if (argc >= 3 && (shell_str_eq_nocase(argv[2], "finish") || shell_str_eq_nocase(argv[2], "commit") || shell_str_eq_nocase(argv[2], "install"))) {
            /* app load finish [size] */
            uint32_t req_size = (uint32_t)s_staging_len;
            if (argc >= 4) {
                shell_parse_u32(argv[3], &req_size);
            }
            if (req_size < sizeof(vapp_pkg_header_t) || req_size > s_staging_len) {
                shell_printf(out_fn, ctx, "ERR invalid package size (%u bytes staged)\n", (unsigned)s_staging_len);
                return;
            }
            char err[64];
            int slot = veebha_app_mgr_install(s_staging_buf, (size_t)req_size, err, sizeof(err));
            if (slot >= 0) {
                shell_printf(out_fn, ctx, "OK app installed in slot %d (%u bytes)\n", slot, (unsigned)req_size);
                s_staging_len = 0;
            } else {
                shell_printf(out_fn, ctx, "ERR install failed: %s\n", err);
            }
            return;
        } else if (argc >= 3 && shell_str_eq_nocase(argv[2], "clear")) {
            s_staging_len = 0;
            shell_puts(out_fn, ctx, "OK staging buffer cleared\n");
            return;
        }
        shell_puts(out_fn, ctx, "usage: app load [chunk <offset> <hex> | finish [size] | clear]\n");
        return;
    }

    if (shell_str_eq_nocase(argv[1], "gui")) {
        veebha_app_mgr_gui_open();
        ui_run_frame();
        shell_puts(out_fn, ctx, "OK opened App Manager GUI\n");
        return;
    }

    if (shell_str_eq_nocase(argv[1], "install")) {
        if (argc < 3) {
            shell_puts(out_fn, ctx, "usage: app install <hex_stream | file_path>\n");
            return;
        }

        const char *arg = argv[2];
        if ((arg[0] == 'h' || arg[0] == 'H') &&
            (arg[1] == 'e' || arg[1] == 'E') &&
            (arg[2] == 'x' || arg[2] == 'X') &&
            arg[3] == ':') {
            arg += 4;
        }

        size_t hex_len = strlen(arg);
        if (hex_len >= sizeof(vapp_pkg_header_t) * 2 && (hex_len % 2 == 0)) {
            size_t bin_len = hex_len / 2;
            static uint8_t s_install_buf[16384];
            if (bin_len > sizeof(s_install_buf)) {
                shell_puts(out_fn, ctx, "ERR package too large for direct install buffer\n");
                return;
            }
            bool hex_ok = true;
            for (size_t i = 0; i < bin_len; i++) {
                int hi = parse_hex_digit(arg[i * 2]);
                int lo = parse_hex_digit(arg[i * 2 + 1]);
                if (hi < 0 || lo < 0) {
                    hex_ok = false;
                    break;
                }
                s_install_buf[i] = (uint8_t)((hi << 4) | lo);
            }
            if (!hex_ok) {
                shell_puts(out_fn, ctx, "ERR invalid hex characters in payload\n");
                return;
            }
            char err[64];
            int slot = veebha_app_mgr_install(s_install_buf, bin_len, err, sizeof(err));
            if (slot >= 0) {
                shell_printf(out_fn, ctx, "OK app installed in slot %d (%u bytes)\n", slot, (unsigned)bin_len);
            } else {
                shell_printf(out_fn, ctx, "ERR installation failed: %s\n", err);
            }
            return;
        }

#if BOARD_HAS_FATFS
        FIL fp;
        if (f_open(&fp, arg, FA_READ) == FR_OK) {
            static uint8_t s_file_buf[16384];
            UINT br = 0;
            FRESULT fr = f_read(&fp, s_file_buf, sizeof(s_file_buf), &br);
            f_close(&fp);
            if (fr == FR_OK && br >= sizeof(vapp_pkg_header_t)) {
                char err[64];
                int slot = veebha_app_mgr_install(s_file_buf, br, err, sizeof(err));
                if (slot >= 0) {
                    shell_printf(out_fn, ctx, "OK app installed from file in slot %d (%u bytes)\n", slot, (unsigned)br);
                } else {
                    shell_printf(out_fn, ctx, "ERR install failed: %s\n", err);
                }
                return;
            } else {
                shell_printf(out_fn, ctx, "ERR failed reading file '%s'\n", arg);
                return;
            }
        }
#else
        FILE *f = fopen(arg, "rb");
        if (f) {
            static uint8_t s_file_buf[16384];
            size_t n = fread(s_file_buf, 1, sizeof(s_file_buf), f);
            fclose(f);
            if (n >= sizeof(vapp_pkg_header_t)) {
                char err[64];
                int slot = veebha_app_mgr_install(s_file_buf, n, err, sizeof(err));
                if (slot >= 0) {
                    shell_printf(out_fn, ctx, "OK app installed from file in slot %d (%u bytes)\n", slot, (unsigned)n);
                } else {
                    shell_printf(out_fn, ctx, "ERR install failed: %s\n", err);
                }
                return;
            }
        }
#endif
        shell_printf(out_fn, ctx, "ERR invalid package data or file '%s'\n", arg);
        return;
    }

    shell_puts(out_fn, ctx, "usage: app [list | info <app> | ram | run <app> | stop <app> | uninstall <app> | install <hex|path> | gui]\n");
}


static void cmd_j2me(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    extern void veebha_app_j2me_get_stats(char *buf, size_t cap);
    extern void veebha_app_j2me_force_exit(void);
    if (argc >= 2 && shell_str_eq_nocase(argv[1], "stop")) {
        veebha_app_j2me_force_exit();
        shell_puts(out_fn, ctx, "OK stopped\n");
        return;
    }
    char info[640];
    veebha_app_j2me_get_stats(info, sizeof(info));
    shell_puts(out_fn, ctx, info);
}


typedef struct {
    const char         *names[4];
    veebha_shell_cmd_fn fn;
    bool                skip_prompt;
} shell_cmd_def_t;

static void cmd_help_w(int argc, char **argv, veebha_shell_out_fn o, void *c) { (void)argc; (void)argv; cmd_help(o, c); }
static void cmd_ver_w(int argc, char **argv, veebha_shell_out_fn o, void *c) { (void)argc; (void)argv; cmd_ver(o, c); }
static void cmd_shot_w(int argc, char **argv, veebha_shell_out_fn o, void *c) { (void)argc; (void)argv; cmd_shot(o, c); }
static void cmd_ps_w(int argc, char **argv, veebha_shell_out_fn o, void *c) { (void)argc; (void)argv; cmd_ps(o, c); }
static void cmd_close_w(int argc, char **argv, veebha_shell_out_fn o, void *c) { (void)argc; (void)argv; while (ui_depth() > 1) ui_pop(); ui_run_frame(); shell_puts(o, c, "OK\n"); }
static void cmd_echo_w(int argc, char **argv, veebha_shell_out_fn o, void *c) {
    for (int i = 1; i < argc; i++) shell_printf(o, c, "%s%s", argv[i], (i + 1 < argc) ? " " : "");
    shell_puts(o, c, "\n");
}
static void cmd_top_w(int argc, char **argv, veebha_shell_out_fn o, void *c) { (void)argc; (void)argv; cmd_top(o, c); }
static void cmd_bat_w(int argc, char **argv, veebha_shell_out_fn o, void *c) { (void)argc; (void)argv; cmd_bat(o, c); }
static void cmd_tasks_w(int argc, char **argv, veebha_shell_out_fn o, void *c) { (void)argc; (void)argv; cmd_tasks(o, c); }
static void cmd_reboot_w(int argc, char **argv, veebha_shell_out_fn o, void *c) {
    (void)argc; (void)argv;
    shell_puts(o, c, "OK rebooting...\n");
#if BOARD_HAS_HAL_SYS_STATS
    hal_SysSoftReset();
#endif
}

static const shell_cmd_def_t s_builtin_cmds[] = {
    { { "help", "?", NULL, NULL },                   cmd_help_w,      false },
    { { "db", NULL, NULL, NULL },                    cmd_db,          false },
#if BOARD_HAS_HAL_USB
    { { "usbmsc", NULL, NULL, NULL },                cmd_usbmsc,      false },
#endif
    { { "ver", "version", "build", NULL },           cmd_ver_w,       false },
    { { "shot", NULL, NULL, NULL },                  cmd_shot_w,      false },
    { { "key", NULL, NULL, NULL },                   cmd_key,         false },
    { { "peek", NULL, NULL, NULL },                  veebha_shell_cmd_peek,        false },
    { { "poke", NULL, NULL, NULL },                  veebha_shell_cmd_poke,        false },
    { { "hd", "hexdump", NULL, NULL },               veebha_shell_cmd_hexdump,     false },
    { { "dump", "mdump", "dumpmem", NULL },          veebha_shell_cmd_dump,        false },
    { { "ps", "info", "sys", NULL },                 cmd_ps_w,        false },
    { { "open", NULL, NULL, NULL },                  cmd_open,        false },
    { { "j2me", "java", NULL, NULL },                cmd_j2me,        false },
    { { "app", "vapp", NULL, NULL },                 cmd_app,         false },
    { { "close", NULL, NULL, NULL },                 cmd_close_w,     false },
    { { "torch", NULL, NULL, NULL },                 cmd_torch,       false },
    { { "charge", "chg", NULL, NULL },               cmd_charge,      false },
    { { "cam", "camera", NULL, NULL },               veebha_shell_cmd_cam,         false },
    { { "bl", "backlight", NULL, NULL },             cmd_backlight,   false },
    { { "freq", NULL, NULL, NULL },                  veebha_shell_cmd_freq,        false },
    { { "memclk", NULL, NULL, NULL },                veebha_shell_cmd_memclk,      false },
    { { "ebc", NULL, NULL, NULL },                   veebha_shell_cmd_ebc,         false },
    { { "bench", NULL, NULL, NULL },                 veebha_shell_cmd_bench,     false },
#if BOARD_HAS_HAL_SYS_STATS && defined(VEEBHA_POWER_DIAG)
    { { "powerdiag", NULL, NULL, NULL },             veebha_shell_cmd_powerdiag, false },
#endif
    { { "hwprobe", NULL, NULL, NULL },               veebha_shell_cmd_hwprobe,   false },
    { { "memprobe", NULL, NULL, NULL },              veebha_shell_cmd_memprobe,    false },
    { { "top", NULL, NULL, NULL },                   cmd_top_w,       false },
    { { "idle", NULL, NULL, NULL },                  cmd_idle,        false },
    { { "pwr", "screen", NULL, NULL },               cmd_pwr,         false },
    { { "bat", "battery", NULL, NULL },              cmd_bat_w,       false },
    { { "tasks", "task", NULL, NULL },               cmd_tasks_w,     false },
    { { "gpadc", "adc", NULL, NULL },                veebha_shell_cmd_gpadc,       false },
    { { "sdinfo", "sd", NULL, NULL },                veebha_shell_cmd_sdinfo,    false },
    { { "flash", "sflash", NULL, NULL },             veebha_shell_cmd_flash,     false },
    { { "i2c", "i2cscan", NULL, NULL },              veebha_shell_cmd_i2cscan,     false },
    { { "ls", "dir", NULL, NULL },                   veebha_shell_cmd_ls,          false },
    { { "cat", "type", NULL, NULL },                 veebha_shell_cmd_cat,         false },
    { { "df", NULL, NULL, NULL },                    veebha_shell_cmd_df,        false },
    { { "lcd", "gouda", NULL, NULL },                veebha_shell_cmd_lcd,         false },
    { { "dma", "dmabench", NULL, NULL },             veebha_shell_cmd_dma,         false },
    { { "vocclk", NULL, NULL, NULL },                veebha_shell_cmd_vocclk,      false },
    { { "keypad", "kp", NULL, NULL },                veebha_shell_cmd_keypad,    false },
    { { "voc", NULL, NULL, NULL },                   veebha_shell_cmd_voc,       false },
    { { "rtc", "date", "time", "sync" },             cmd_rtc,         false },
    { { "timesync", NULL, NULL, NULL },              cmd_rtc,         false },
    { { "pmu", NULL, NULL, NULL },                   veebha_shell_cmd_pmu,         false },
    { { "regs", NULL, NULL, NULL },                  veebha_shell_cmd_regs,        false },
    { { "aud", "audio", NULL, NULL },                veebha_shell_cmd_aud,         false },
    { { "fm", NULL, NULL, NULL },                    veebha_shell_cmd_fm,          false },
    { { "bt", "bluetooth", NULL, NULL },             veebha_shell_cmd_bt,          false },
    { { "mkdir", NULL, NULL, NULL },                 veebha_shell_cmd_mkdir,       false },
    { { "rm", "del", NULL, NULL },                   veebha_shell_cmd_rm,          false },
    { { "put", "upload", NULL, NULL },               veebha_shell_cmd_put,         true  },
    { { "vib", NULL, NULL, NULL },                   cmd_vib,         false },
    { { "kpled", NULL, NULL, NULL },                 cmd_kpled,       false },
    { { "echo", NULL, NULL, NULL },                  cmd_echo_w,      false },
    { { "kload", "sysload", NULL, NULL },            veebha_shell_cmd_kload,       true  },
    { { "kexec", "boot", "hotboot", NULL },          veebha_shell_cmd_kexec,       true  },
    { { "reboot", "reset", NULL, NULL },             cmd_reboot_w,    false },
};

#define SHELL_MAX_EXT_CMDS 16
static struct {
    const char         *name;
    veebha_shell_cmd_fn fn;
} s_ext_cmds[SHELL_MAX_EXT_CMDS];
static int s_ext_cmd_count = 0;

bool veebha_shell_register_cmd(const char *name, veebha_shell_cmd_fn fn)
{
    if (!name || !name[0] || !fn || s_ext_cmd_count >= SHELL_MAX_EXT_CMDS)
        return false;
    s_ext_cmds[s_ext_cmd_count].name = name;
    s_ext_cmds[s_ext_cmd_count].fn   = fn;
    s_ext_cmd_count++;
    return true;
}

void veebha_shell_init(void)
{
    extern bool db_load_file(const char *path);
    extern void db_init(void);
    db_init();
#if !BOARD_HAS_FATFS
    db_load_file(NULL);
#endif
    veebha_app_mgr_init();
    s_line_len = 0;
    s_cmd_count = 0;
    snprintf(s_last_cmd, sizeof(s_last_cmd), "ready");
}

void veebha_shell_exec_line(const char *line, veebha_shell_out_fn out_fn, void *ctx)
{
    char copy[SHELL_LINE_MAX];
    char *argv[SHELL_MAX_ARGS];

    if (!line) return;
    snprintf(copy, sizeof(copy), "%s", line);

    int argc = split_args(copy, argv, SHELL_MAX_ARGS);
    if (argc == 0) {
        veebha_shell_prompt(out_fn, ctx);
        return;
    }

    snprintf(s_last_cmd, sizeof(s_last_cmd), "%s", argv[0]);
    s_cmd_count++;

    const char *cmd = argv[0];
    for (size_t i = 0; i < sizeof(s_builtin_cmds) / sizeof(s_builtin_cmds[0]); i++) {
        for (int n = 0; n < 4 && s_builtin_cmds[i].names[n]; n++) {
            if (shell_str_eq_nocase(cmd, s_builtin_cmds[i].names[n])) {
                s_builtin_cmds[i].fn(argc, argv, out_fn, ctx);
                if (!s_builtin_cmds[i].skip_prompt)
                    veebha_shell_prompt(out_fn, ctx);
                return;
            }
        }
    }
    for (int i = 0; i < s_ext_cmd_count; i++) {
        if (shell_str_eq_nocase(cmd, s_ext_cmds[i].name)) {
            s_ext_cmds[i].fn(argc, argv, out_fn, ctx);
            veebha_shell_prompt(out_fn, ctx);
            return;
        }
    }

    shell_printf(out_fn, ctx, "ERR unknown command '%s' (type 'help')\n", cmd);
    veebha_shell_prompt(out_fn, ctx);
}

void veebha_shell_feed_byte(uint8_t ch, veebha_shell_out_fn out_fn, void *ctx)
{
    if (veebha_shell_hw_feed_byte(ch, out_fn, ctx))
        return;
    if (veebha_shell_fs_feed_byte(ch, out_fn, ctx))
        return;
    if (ch == '\r') return;
    if (ch == 0x15) { /* Ctrl-U: silently discard partial line for clean prompt resync */
        s_line_len = 0;
        return;
    }
    if (ch == 0x03) { /* Ctrl-C: abort current line */
        s_line_len = 0;
        shell_puts(out_fn, ctx, "^C\n");
        veebha_shell_prompt(out_fn, ctx);
        return;
    }
    if (ch == '\n') {
        s_line_buf[s_line_len] = '\0';
        s_line_len = 0;
        veebha_shell_exec_line(s_line_buf, out_fn, ctx);
        return;
    }
    if (ch == 0x08 || ch == 0x7F) { /* Backspace */
        if (s_line_len > 0) s_line_len--;
        return;
    }
    if (s_line_len < SHELL_LINE_MAX - 1) {
        s_line_buf[s_line_len++] = (char)ch;
    }
}

const char *veebha_shell_last_cmd(void)
{
    return s_last_cmd;
}

uint32_t veebha_shell_cmd_count(void)
{
    return s_cmd_count;
}
