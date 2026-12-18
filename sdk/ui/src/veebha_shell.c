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

#include "veebha_shell.h"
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
static uint32_t shell_ticks_ms(void) { return timer_get_ms(); }
#else
static uint32_t shell_ticks_ms(void)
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

/* Simulated scratch register block for safe peek/poke testing without HW map */
#if !BOARD_HAS_SHELL_HW_DEBUG
static uint32_t s_sim_regs[64];
#endif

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

static void shell_puts(veebha_shell_out_fn out_fn, void *ctx, const char *s)
{
    if (!out_fn || !s) return;
    out_fn((const uint8_t *)s, strlen(s), ctx);
}

static void shell_printf(veebha_shell_out_fn out_fn, void *ctx, const char *fmt, ...)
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

static bool str_eq_nocase(const char *a, const char *b)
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

static bool parse_u32(const char *s, uint32_t *out)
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

static bool parse_mem_size(const char *s, uint32_t *out)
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
        "                            alarm tools brick snake files sysinfo usb monitor apps)\n"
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
                if (str_eq_nocase(argv[i], key_map[k].name)) {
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

#if BOARD_HAS_SHELL_HW_DEBUG
/*
 * On RDA8809 MIPS XCPU:
 *   - Physical addresses 0x00000000..0x1FFFFFFF (e.g. 0x01A00000 sys_ctrl)
 *     lie in unmapped KUSEG if dereferenced directly, causing a TLB exception.
 *     Automatically translate physical addresses (< 0x20000000) to KSEG1
 *     (uncached MMIO/RAM window: addr | 0xA0000000).
 *   - KSEG0 (0x80000000..0x9FFFFFFF) and KSEG1 (0xA0000000..0xBFFFFFFF) are
 *     valid direct-mapped segments.
 *   - 0x20000000..0x7FFFFFFF and 0xC0000000..0xFFFFFFFF are unmapped TLB space.
 */
static bool translate_obtel_addr(uint32_t addr, uint32_t *out_kseg)
{
    if (addr < 0x20000000u) {
        *out_kseg = addr | 0xA0000000u;
        return true;
    }
    if (addr >= 0x80000000u && addr < 0xC0000000u) {
        *out_kseg = addr;
        return true;
    }
    return false;
}

static bool safe_obtel_read(uint32_t kseg_addr, int width, uint32_t *out_val)
{
    uint32_t exc_before = os_get_exception_count();
    os_set_probe_guard(1);
    uint32_t v = 0;
    if (width == 1) {
        __asm__ volatile (
            ".set push\n\t"
            ".set noreorder\n\t"
            "move %0, $zero\n\t"
            "lbu  %0, 0(%1)\n\t"
            "nop\n\t"
            ".set pop\n\t"
            : "=&r"(v) : "r"(kseg_addr) : "memory"
        );
    } else if (width == 2) {
        __asm__ volatile (
            ".set push\n\t"
            ".set noreorder\n\t"
            "move %0, $zero\n\t"
            "lhu  %0, 0(%1)\n\t"
            "nop\n\t"
            ".set pop\n\t"
            : "=&r"(v) : "r"(kseg_addr) : "memory"
        );
    } else {
        __asm__ volatile (
            ".set push\n\t"
            ".set noreorder\n\t"
            "move %0, $zero\n\t"
            "lw   %0, 0(%1)\n\t"
            "nop\n\t"
            ".set pop\n\t"
            : "=&r"(v) : "r"(kseg_addr) : "memory"
        );
    }
    os_set_probe_guard(0);
    *out_val = v;
    return (os_get_exception_count() == exc_before);
}

static bool safe_obtel_write(uint32_t kseg_addr, int width, uint32_t val)
{
    uint32_t exc_before = os_get_exception_count();
    os_set_probe_guard(1);
    if (width == 1) {
        __asm__ volatile (
            ".set push\n\t"
            ".set noreorder\n\t"
            "nop\n\t"
            "sb   %0, 0(%1)\n\t"
            "nop\n\t"
            ".set pop\n\t"
            : : "r"(val), "r"(kseg_addr) : "memory"
        );
    } else if (width == 2) {
        __asm__ volatile (
            ".set push\n\t"
            ".set noreorder\n\t"
            "nop\n\t"
            "sh   %0, 0(%1)\n\t"
            "nop\n\t"
            ".set pop\n\t"
            : : "r"(val), "r"(kseg_addr) : "memory"
        );
    } else {
        __asm__ volatile (
            ".set push\n\t"
            ".set noreorder\n\t"
            "nop\n\t"
            "sw   %0, 0(%1)\n\t"
            "nop\n\t"
            ".set pop\n\t"
            : : "r"(val), "r"(kseg_addr) : "memory"
        );
    }
    os_set_probe_guard(0);
    return (os_get_exception_count() == exc_before);
}
#endif

static void cmd_peek(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    if (argc < 2) {
        shell_puts(out_fn, ctx, "usage: peek ADDR [COUNT] [b|h|w]\n");
        return;
    }

    uint32_t addr = 0;
    uint32_t count = 1;
    int width = 4;

    if (!parse_u32(argv[1], &addr)) {
        shell_puts(out_fn, ctx, "ERR invalid address\n");
        return;
    }

    for (int i = 2; i < argc; i++) {
        if (str_eq_nocase(argv[i], "b")) width = 1;
        else if (str_eq_nocase(argv[i], "h")) width = 2;
        else if (str_eq_nocase(argv[i], "w")) width = 4;
        else if (!parse_u32(argv[i], &count)) {
            shell_printf(out_fn, ctx, "ERR invalid argument '%s'\n", argv[i]);
            return;
        }
    }

    if (count == 0) count = 1;
    if (count > 256) count = 256;

    if (addr & (uint32_t)(width - 1)) {
        shell_printf(out_fn, ctx, "ERR address 0x%08x not aligned to %d bytes\n", (unsigned)addr, width);
        return;
    }

#if !BOARD_HAS_SHELL_HW_DEBUG
    /* On host/generic builds, map simulated 32-bit addresses safely into s_sim_regs */
    for (uint32_t i = 0; i < count; i++) {
        uint32_t cur = addr + i * (uint32_t)width;
        uint32_t off = cur % (uint32_t)sizeof(s_sim_regs);
        off &= ~(uint32_t)(width - 1);
        const uint8_t *base = (const uint8_t *)s_sim_regs;
        uint32_t val = (width == 1) ? base[off] :
                       (width == 2) ? *(const uint16_t *)(base + off) :
                                      *(const uint32_t *)(base + off);
        shell_printf(out_fn, ctx, "0x%08x: 0x%0*x\n", (unsigned)cur, width * 2, (unsigned)val);
    }
    return;
#else
    for (uint32_t i = 0; i < count; i++) {
        uint32_t cur = addr + i * (uint32_t)width;
        uint32_t val = 0;
        uint32_t kseg_addr = 0;
        if (!translate_obtel_addr(cur, &kseg_addr)) {
            shell_printf(out_fn, ctx, "ERR unmapped MIPS address 0x%08x (use 0x00000000..0x1FFFFFFF or KSEG0/KSEG1)\n",
                         (unsigned)cur);
            return;
        }
        if (!safe_obtel_read(kseg_addr, width, &val)) {
            shell_printf(out_fn, ctx, "ERR memory fault reading 0x%08x (KSEG 0x%08x, cause=0x%08x)\n",
                         (unsigned)cur, (unsigned)kseg_addr, (unsigned)os_get_last_exc_cause());
            return;
        }
        shell_printf(out_fn, ctx, "0x%08x: 0x%0*x\n", (unsigned)cur, width * 2, (unsigned)val);
    }
#endif
}

static void cmd_poke(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    if (argc < 3) {
        shell_puts(out_fn, ctx, "usage: poke ADDR VAL [b|h|w]\n");
        return;
    }

    uint32_t addr = 0, val = 0;
    int width = 4;

    if (!parse_u32(argv[1], &addr) || !parse_u32(argv[2], &val)) {
        shell_puts(out_fn, ctx, "ERR invalid address or value\n");
        return;
    }

    if (argc >= 4) {
        if (str_eq_nocase(argv[3], "b")) width = 1;
        else if (str_eq_nocase(argv[3], "h")) width = 2;
        else if (str_eq_nocase(argv[3], "w")) width = 4;
    }

    if (addr & (uint32_t)(width - 1)) {
        shell_printf(out_fn, ctx, "ERR address 0x%08x not aligned to %d bytes\n", (unsigned)addr, width);
        return;
    }

#if !BOARD_HAS_SHELL_HW_DEBUG
    {
        uint32_t off = (addr % (uint32_t)sizeof(s_sim_regs)) & ~(uint32_t)(width - 1);
        uint8_t *base = (uint8_t *)s_sim_regs;
        if (width == 1) base[off] = (uint8_t)val;
        else if (width == 2) *(uint16_t *)(base + off) = (uint16_t)val;
        else *(uint32_t *)(base + off) = val;
        shell_printf(out_fn, ctx, "OK [0x%08x] <= 0x%0*x\n", (unsigned)addr, width * 2, (unsigned)val);
        return;
    }
#else
    uint32_t kseg_addr = 0;
    if (!translate_obtel_addr(addr, &kseg_addr)) {
        shell_printf(out_fn, ctx, "ERR unmapped MIPS address 0x%08x (use 0x00000000..0x1FFFFFFF or KSEG0/KSEG1)\n",
                     (unsigned)addr);
        return;
    }
    if (!safe_obtel_write(kseg_addr, width, val)) {
        shell_printf(out_fn, ctx, "ERR memory fault writing 0x%08x (KSEG 0x%08x, cause=0x%08x)\n",
                     (unsigned)addr, (unsigned)kseg_addr, (unsigned)os_get_last_exc_cause());
        return;
    }
    shell_printf(out_fn, ctx, "OK [0x%08x] <= 0x%0*x\n", (unsigned)addr, width * 2, (unsigned)val);
#endif
}

#if BOARD_HAS_SHELL_HW_DEBUG
static bool safe_mem_read_block(uint32_t kseg_addr, uint8_t *dst, uint32_t len)
{
    uint32_t offset = 0;
    /* Read unaligned leading bytes */
    while (offset < len && ((kseg_addr + offset) & 3) != 0) {
        uint32_t val = 0;
        if (!safe_obtel_read(kseg_addr + offset, 1, &val)) {
            return false;
        }
        dst[offset++] = (uint8_t)val;
    }
    /* Read aligned 32-bit words */
    while (offset + 4 <= len) {
        uint32_t val = 0;
        if (!safe_obtel_read(kseg_addr + offset, 4, &val)) {
            return false;
        }
        memcpy(&dst[offset], &val, 4);
        offset += 4;
    }
    /* Read unaligned trailing bytes */
    while (offset < len) {
        uint32_t val = 0;
        if (!safe_obtel_read(kseg_addr + offset, 1, &val)) {
            return false;
        }
        dst[offset++] = (uint8_t)val;
    }
    return true;
}
#else
static bool safe_mem_read_block(uint32_t addr, uint8_t *dst, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++) {
        uint32_t off = (addr + i) % (uint32_t)sizeof(s_sim_regs);
        dst[i] = ((const uint8_t *)s_sim_regs)[off];
    }
    return true;
}
#endif

static void cmd_hexdump(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    if (argc < 2) {
        shell_puts(out_fn, ctx, "usage: hd <ADDR> [COUNT]\n");
        return;
    }

    uint32_t addr = 0;
    uint32_t count = 64;

    if (!parse_u32(argv[1], &addr)) {
        shell_puts(out_fn, ctx, "ERR invalid address\n");
        return;
    }

    if (argc >= 3) {
        if (!parse_mem_size(argv[2], &count) || count == 0) {
            shell_puts(out_fn, ctx, "ERR invalid count\n");
            return;
        }
    }

    if (count > 4096) count = 4096;

    uint32_t kseg_base = addr;
#if BOARD_HAS_SHELL_HW_DEBUG
    if (!translate_obtel_addr(addr, &kseg_base)) {
        shell_printf(out_fn, ctx, "ERR unmapped MIPS address 0x%08x\n", (unsigned)addr);
        return;
    }
#endif

    uint8_t line_buf[16];
    uint32_t offset = 0;

    while (offset < count) {
        uint32_t line_len = (count - offset > 16) ? 16 : (count - offset);
        if (!safe_mem_read_block(kseg_base + offset, line_buf, line_len)) {
            shell_printf(out_fn, ctx, "ERR memory fault at 0x%08x\n", (unsigned)(addr + offset));
            return;
        }

        char hex_part[52];
        char ascii_part[20];
        int hp = 0;

        for (uint32_t i = 0; i < 16; i++) {
            if (i == 8) {
                hex_part[hp++] = ' ';
            }
            if (i < line_len) {
                uint8_t b = line_buf[i];
                static const char hex_chars[] = "0123456789abcdef";
                hex_part[hp++] = hex_chars[(b >> 4) & 0x0F];
                hex_part[hp++] = hex_chars[b & 0x0F];
                hex_part[hp++] = ' ';
                ascii_part[i] = (b >= 32 && b <= 126) ? (char)b : '.';
            } else {
                hex_part[hp++] = ' ';
                hex_part[hp++] = ' ';
                hex_part[hp++] = ' ';
                ascii_part[i] = ' ';
            }
        }
        hex_part[hp] = '\0';
        ascii_part[line_len] = '\0';

        shell_printf(out_fn, ctx, "%08x: %s |%s|\n",
                     (unsigned)(addr + offset), hex_part, ascii_part);

        offset += line_len;
    }
}

static void cmd_dump(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    if (argc < 3) {
        shell_puts(out_fn, ctx, "usage: dump <ADDR> <SIZE> [sd_file]\n");
        return;
    }

    uint32_t addr = 0;
    uint32_t size = 0;

    if (!parse_u32(argv[1], &addr)) {
        shell_puts(out_fn, ctx, "ERR invalid address\n");
        return;
    }

    if (!parse_mem_size(argv[2], &size) || size == 0) {
        shell_puts(out_fn, ctx, "ERR invalid size (use e.g. 128k, 4m, 0x1000, 64)\n");
        return;
    }

    uint32_t kseg_base = addr;
#if BOARD_HAS_SHELL_HW_DEBUG
    if (!translate_obtel_addr(addr, &kseg_base)) {
        shell_printf(out_fn, ctx, "ERR unmapped MIPS address 0x%08x (use 0x00000000..0x1FFFFFFF or KSEG0/KSEG1)\n",
                     (unsigned)addr);
        return;
    }
#endif

    const char *sd_file = (argc >= 4) ? argv[3] : NULL;
    if (sd_file && (strcmp(sd_file, "-") == 0 || strcmp(sd_file, "stdout") == 0)) {
        sd_file = NULL;
    }

#if BOARD_HAS_FATFS && BOARD_HAS_SHELL_HW_DEBUG
    if (sd_file) {
        extern bool veebha_sd_ensure_mounted(void);
        if (!veebha_sd_ensure_mounted()) {
            shell_puts(out_fn, ctx, "ERR SD card mount failed\n");
            return;
        }

        FIL fil;
        FRESULT fr = f_open(&fil, sd_file, FA_CREATE_ALWAYS | FA_WRITE);
        if (fr != FR_OK) {
            shell_printf(out_fn, ctx, "ERR f_open('%s') failed: %d\n", sd_file, (int)fr);
            return;
        }

        uint8_t chunk_buf[512];
        uint32_t remaining = size;
        uint32_t cur_addr = kseg_base;
        uint32_t crc = 0;
        bool fault = false;

        while (remaining > 0) {
            uint32_t chunk_len = (remaining > sizeof(chunk_buf)) ? sizeof(chunk_buf) : remaining;
            if (!safe_mem_read_block(cur_addr, chunk_buf, chunk_len)) {
                fault = true;
                break;
            }

            UINT bw = 0;
            fr = f_write(&fil, chunk_buf, chunk_len, &bw);
            if (fr != FR_OK || bw != chunk_len) {
                f_close(&fil);
                shell_printf(out_fn, ctx, "ERR SD card write failed: %d\n", (int)fr);
                return;
            }

            crc = veebha_crc32_ieee(crc, chunk_buf, chunk_len);
            cur_addr += chunk_len;
            remaining -= chunk_len;

            /* USB service is owned by its interrupt-driven worker. */
        }

        f_close(&fil);

        if (fault) {
            shell_printf(out_fn, ctx, "ERR memory fault at address 0x%08x\n", (unsigned)cur_addr);
        } else {
            shell_printf(out_fn, ctx, "OK dumped %u bytes from 0x%08x to '%s' (CRC32: 0x%08x)\n",
                         (unsigned)size, (unsigned)addr, sd_file, (unsigned)crc);
        }
        return;
    }
#endif

    /* Binary streaming mode over USB CDC / UART */
    shell_printf(out_fn, ctx, "DATA %u\n", (unsigned)size);

    uint8_t chunk_buf[256];
    uint32_t remaining = size;
    uint32_t cur_addr = kseg_base;
    uint32_t crc = 0;
    bool fault = false;

    while (remaining > 0) {
        uint32_t chunk_len = (remaining > sizeof(chunk_buf)) ? sizeof(chunk_buf) : remaining;
        if (!safe_mem_read_block(cur_addr, chunk_buf, chunk_len)) {
            fault = true;
            break;
        }

        if (out_fn) {
            out_fn(chunk_buf, chunk_len, ctx);
        }

        crc = veebha_crc32_ieee(crc, chunk_buf, chunk_len);
        cur_addr += chunk_len;
        remaining -= chunk_len;
    }

    if (fault) {
        /* Pad remaining requested bytes so host receiver does not hang waiting on EOF */
        memset(chunk_buf, 0xFF, sizeof(chunk_buf));
        while (remaining > 0) {
            uint32_t chunk_len = (remaining > sizeof(chunk_buf)) ? sizeof(chunk_buf) : remaining;
            if (out_fn) {
                out_fn(chunk_buf, chunk_len, ctx);
            }
            crc = veebha_crc32_ieee(crc, chunk_buf, chunk_len);
            remaining -= chunk_len;
        }
        shell_printf(out_fn, ctx, "\nERR memory fault at address 0x%08x\n", (unsigned)cur_addr);
    } else {
        shell_printf(out_fn, ctx, "END %08x\n", (unsigned)crc);
    }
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
    if (argc < 2 || str_eq_nocase(argv[1], "list")) {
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
    if (str_eq_nocase(argv[1], "get") && argc >= 3) {
        if (!db_has(argv[2])) {
            shell_printf(out_fn, ctx, "ERR: key not found\n");
            return;
        }
        const char *s = db_get_str(argv[2], NULL);
        if (s) shell_printf(out_fn, ctx, "%s = \"%s\"\n", argv[2], s);
        else shell_printf(out_fn, ctx, "%s = %d\n", argv[2], (int)db_get_int(argv[2], 0));
        return;
    }
    if (str_eq_nocase(argv[1], "set") && argc >= 4) {
        uint32_t uval = 0;
        if (parse_u32(argv[3], &uval)) {
            db_set_int(argv[2], (int32_t)uval);
            db_apply_settings();
            shell_printf(out_fn, ctx, "OK %s = %d\n", argv[2], (int)(int32_t)uval);
        } else {
            db_set_str(argv[2], argv[3]);
            shell_printf(out_fn, ctx, "OK %s = \"%s\"\n", argv[2], argv[3]);
        }
        return;
    }
    if (str_eq_nocase(argv[1], "del") && argc >= 3) {
        shell_printf(out_fn, ctx, "%s\n", db_del(argv[2]) ? "OK" : "ERR: not found");
        return;
    }
    shell_printf(out_fn, ctx, "Usage: db [list | get <k> | set <k> <v> | del <k>]\n");
}

#if BOARD_HAS_HAL_USB
static void cmd_usbmsc(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    if (argc >= 2 && str_eq_nocase(argv[1], "on")) {
        shell_puts(out_fn, ctx, "Switching USB to Mass Storage (RO)... CDC shell will detach.\n");
        usb_set_mode(USB_MODE_MSC);
        return;
    }
    if (argc >= 2 && str_eq_nocase(argv[1], "off")) {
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
    if (str_eq_nocase(app, "home")) {
        while (ui_depth() > 1) ui_pop();
    } else if (str_eq_nocase(app, "messages") || str_eq_nocase(app, "msg")) {
        veebha_app_messages_open();
    } else if (str_eq_nocase(app, "contacts")) {
        veebha_app_contacts_open();
    } else if (str_eq_nocase(app, "music")) {
        veebha_app_music_open();
    } else if (str_eq_nocase(app, "radio") || str_eq_nocase(app, "fm")) {
        veebha_app_radio_open();
    } else if (str_eq_nocase(app, "recorder") || str_eq_nocase(app, "rec")) {
        veebha_app_recorder_open();
    } else if (str_eq_nocase(app, "notes")) {
        veebha_app_notes_open();
    } else if (str_eq_nocase(app, "alarm") || str_eq_nocase(app, "alarms")) {
        veebha_app_alarm_open();
    } else if (str_eq_nocase(app, "tools") || str_eq_nocase(app, "calc")) {
        veebha_app_tools_open();
    } else if (str_eq_nocase(app, "brick") || str_eq_nocase(app, "games")) {
        veebha_app_brick_game_open();
    } else if (str_eq_nocase(app, "snake")) {
        veebha_app_snake_open();
    } else if (str_eq_nocase(app, "chip8") || str_eq_nocase(app, "ch8")) {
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
    } else if (str_eq_nocase(app, "gb") || str_eq_nocase(app, "gbc") || str_eq_nocase(app, "gnuboy")) {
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
    } else if (str_eq_nocase(app, "nes") || str_eq_nocase(app, "infones")) {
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
    } else if (str_eq_nocase(app, "j2me") || str_eq_nocase(app, "java") || str_eq_nocase(app, "jar")) {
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
    } else if (str_eq_nocase(app, "files")) {
        veebha_app_files_open();
    } else if (str_eq_nocase(app, "img") || str_eq_nocase(app, "image") || str_eq_nocase(app, "gallery")) {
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
    } else if (str_eq_nocase(app, "sysinfo") || str_eq_nocase(app, "info")) {
        veebha_app_sysinfo_open();
    } else if (str_eq_nocase(app, "usb")) {
        veebha_app_usb_open();
    } else if (str_eq_nocase(app, "monitor") || str_eq_nocase(app, "mon")) {
        veebha_app_monitor_open();
    } else if (str_eq_nocase(app, "graphs") || str_eq_nocase(app, "graph")) {
        veebha_app_graphs_open();
    } else if (str_eq_nocase(app, "panel")) {
        veebha_panel_toggle();
    } else if (str_eq_nocase(app, "apps")) {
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
    if (argc >= 2 && str_eq_nocase(argv[1], "scan")) {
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

    if (argc >= 4 && str_eq_nocase(argv[1], "pin")) {
#if BOARD_HAS_SHELL_HW_DEBUG
        const char *type = argv[2];
        uint32_t num = 0;
        if (argc > 5 || !parse_u32(argv[3], &num)) {
            shell_puts(out_fn, ctx, "Usage: torch pin <gpo|gpio|pmu|pwl> <number> [value]\n");
            return;
        }
        uint32_t val = 1;
        if (argc == 5 && !parse_u32(argv[4], &val)) {
            shell_puts(out_fn, ctx, "ERR invalid pin value\n");
            return;
        }

        if (str_eq_nocase(type, "gpo")) {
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
        } else if (str_eq_nocase(type, "gpio")) {
            if (num >= 32 || val > 1) {
                shell_puts(out_fn, ctx, "ERR GPIO must be 0..31 and value 0 or 1\n");
                return;
            }
            hal_GpioSetPinDirection((UINT8)num, HAL_GPIO_DIR_OUTPUT);
            hal_GpioSetPin((UINT8)num, val ? TRUE : FALSE);
            shell_printf(out_fn, ctx, "OK GPIO %u <= %u\n", (unsigned)num, (unsigned)val);
        } else if (str_eq_nocase(type, "pmu")) {
            if (num > 0xffff) {
                shell_puts(out_fn, ctx, "ERR PMU value must fit in 16 bits\n");
                return;
            }
            hal_IspiWrite(HAL_ISPI_CS_PMU, 0x3E, (UINT16)num);
            shell_printf(out_fn, ctx, "OK PMU 0x3E <= 0x%04x\n", (unsigned)num);
        } else if (str_eq_nocase(type, "pwl")) {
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
    if (argc >= 2 && str_eq_nocase(argv[1], "level")) {
        uint32_t level;
        if (argc != 3 || !parse_u32(argv[2], &level) || level > 7) {
            shell_puts(out_fn, ctx, "Usage: torch level <0..7>\n");
            return;
        }
        hal_TorchSetLevel((uint8_t)level);
        shell_printf(out_fn, ctx, "OK torch=%s level=%u\n",
                     hal_TorchIsOn() ? "ON" : "OFF", (unsigned)hal_TorchGetLevel());
        return;
    }
    if (argc >= 2 && str_eq_nocase(argv[1], "status")) {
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
    if (argc < 2 || str_eq_nocase(argv[1], "toggle")) {
#if BOARD_HAS_HAL_TORCH
        state = hal_TorchToggle();
#else
        static bool sim_torch = false;
        sim_torch = !sim_torch;
        state = sim_torch;
#endif
    } else if (str_eq_nocase(argv[1], "on") || strcmp(argv[1], "1") == 0) {
        state = true;
#if BOARD_HAS_HAL_TORCH
        hal_TorchSet(state);
#endif
    } else if (str_eq_nocase(argv[1], "off") || strcmp(argv[1], "0") == 0) {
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
    if (argc >= 2 && (str_eq_nocase(argv[1], "off") || str_eq_nocase(argv[1], "suspend") || str_eq_nocase(argv[1], "stop") || strcmp(argv[1], "0") == 0)) {
        hal_PmdSetCharging(FALSE);
        shell_puts(out_fn, ctx, "OK Charging SUSPENDED (VBUS isolated, battery will not charge)\n");
        return;
    }
    if (argc >= 2 && (str_eq_nocase(argv[1], "on") || str_eq_nocase(argv[1], "resume") || str_eq_nocase(argv[1], "start") || strcmp(argv[1], "1") == 0)) {
        hal_PmdSetCharging(TRUE);
        shell_puts(out_fn, ctx, "OK Charging RESUMED (CC/CV charging active)\n");
        return;
    }
    if (argc >= 3 && str_eq_nocase(argv[1], "limit")) {
        uint32_t ma = 400;
        parse_u32(argv[2], &ma);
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

static void cmd_cam(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_HAL_CAMERA && BOARD_HAS_SHELL_HW_DEBUG
    if (argc >= 2 && str_eq_nocase(argv[1], "probe")) {
        // Use the same sequencing as capture: VCAM, pinmux, MCLK and sensor reset.
        bf30a2_power_on();
        shell_puts(out_fn, ctx, "Camera powered for sensor probe.\n");

        // 3. Probe I2C Bus 2 for sensor at 0x6E
        if (!hal_I2cOpen(HAL_I2C_BUS_2, HAL_I2C_SPEED_100K)) {
            shell_puts(out_fn, ctx, "ERR failed to open I2C Bus 2\n");
            bf30a2_power_off();
            return;
        }

        uint8_t id_h = 0, id_l = 0;
        bool ok_h = hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0xFC, &id_h);
        bool ok_l = hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0xFD, &id_l);

        if (ok_h && ok_l) {
            uint16_t chip_id = ((uint16_t)id_h << 8) | id_l;
            shell_printf(out_fn, ctx,
                         "SUCCESS: Camera sensor detected on I2C Bus 2 (0x6E)!\n"
                         "Chip ID Register (0xFC:0xFD) = 0x%04X (ID_H: 0x%02X, ID_L: 0x%02X)\n",
                         (unsigned)chip_id, (unsigned)id_h, (unsigned)id_l);
            if (chip_id == 0x3B02 || chip_id == 0x30A2 || id_h == 0x30 || id_h == 0x3A) {
                shell_puts(out_fn, ctx, chip_id == 0x3B02
                    ? "Sensor Identified: BYD BF3A01 / BF30A2 (0.3MP CMOS Sensor)\n"
                    : "Sensor Identified: BYD BF30A2 (0.3MP CMOS Sensor)\n");
            } else {
                shell_printf(out_fn, ctx, "Sensor Identified: CMOS Camera Sensor (ID 0x%04X)\n", (unsigned)chip_id);
            }
        } else {
            shell_puts(out_fn, ctx, "I2C probe to 0x6E did not acknowledge register read.\n");
        }

        hal_I2cClose(HAL_I2C_BUS_2);
        bf30a2_power_off();
        return;
    }

    if (argc >= 3 && str_eq_nocase(argv[1], "reg")) {
        uint32_t reg_addr = 0;
        uint32_t reg_val = 0;
        if (argc > 4 || !parse_u32(argv[2], &reg_addr) || reg_addr > 0xff ||
            (argc == 4 && (!parse_u32(argv[3], &reg_val) || reg_val > 0xff))) {
            shell_puts(out_fn, ctx, "Usage: cam reg <00..ff> [00..ff]\n");
            return;
        }

        // Use the same rail, mux, clock and reset sequence as frame capture.
        bf30a2_power_on();

        if (!hal_I2cOpen(HAL_I2C_BUS_2, HAL_I2C_SPEED_100K)) {
            shell_puts(out_fn, ctx, "ERR failed to open I2C Bus 2\n");
            return;
        }

        if (argc >= 4) {
            bool ok = hal_I2cWriteReg(HAL_I2C_BUS_2, 0x6E, (uint8_t)reg_addr, (uint8_t)reg_val);
            shell_printf(out_fn, ctx, "I2C 0x6E [0x%02x] <= 0x%02x (%s)\n",
                         (unsigned)reg_addr, (unsigned)reg_val, ok ? "OK" : "NACK/FAIL");
        } else {
            uint8_t rval = 0;
            bool ok = hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, (uint8_t)reg_addr, &rval);
            shell_printf(out_fn, ctx, "I2C 0x6E [0x%02x] = 0x%02x (%s)\n",
                         (unsigned)reg_addr, (unsigned)rval, ok ? "OK" : "NACK/FAIL");
        }
        hal_I2cClose(HAL_I2C_BUS_2);
        return;
    }

    if (argc >= 2 && str_eq_nocase(argv[1], "diag")) {
        // Reuse the capture path so diagnostics observe the actual pinmux.
        bf30a2_power_on();

        shell_puts(out_fn, ctx, "=== Camera Hardware Diagnostic & Live State ===\n");

        // PMU
        uint16_t reg02 = hal_IspiRead(HAL_ISPI_CS_PMU, PMU_REG_LDO_SETTINGS);
        uint16_t reg03 = hal_IspiRead(HAL_ISPI_CS_PMU, PMU_REG_LDO_ACTIVE1);
        shell_printf(out_fn, ctx,
                     "[PMU] LDO_SETTINGS (0x02): 0x%04X (VCAM_EN=%u)\n"
                     "[PMU] LDO_ACTIVE1  (0x03): 0x%04X (VCAM_OFF=%u)\n",
                     (unsigned)reg02, (unsigned)((reg02 >> 5) & 1),
                     (unsigned)reg03, (unsigned)((reg03 >> 8) & 1));

        // SysCtrl Clocks & Pinmux
        uint32_t clk_cam = hwp_sysCtrl->Cfg_Clk_Camera_Out;
        uint32_t clk_per = hwp_sysCtrl->Clk_Per_Mode;
        uint32_t clk_oth = hwp_sysCtrl->Clk_Other_Enable;
        uint32_t alt_mux = hwp_configRegs->Alt_mux_select;
        uint32_t gpio_mode = hwp_configRegs->GPIO_Mode;
        shell_printf(out_fn, ctx,
                     "[CLK] Cfg_Clk_Camera_Out : 0x%08X (MCLK_EN=%u, Div=%u)\n"
                     "[CLK] Clk_Per_Mode       : 0x%08X (CAM_MANUAL=%u)\n"
                     "[CLK] Clk_Other_Enable   : 0x%08X (OC_PIX=%u)\n"
                     "[MUX] Alt_mux_select     : 0x%08X (DBG_CAM=%u, SERIAL_CAM=%u, CAM1_GPIO=%u)\n"
                     "[MUX] GPIO_Mode          : 0x%08X (D7_GPIO=%u, PCLK_GPIO=%u)\n"
                     "[GPIO] Val=0x%08X, OEN=0x%08X (CAM_RST/G5=%u, CAM_PDN/G7=%u)\n",
                     (unsigned)clk_cam, (unsigned)(clk_cam & 1), (unsigned)((clk_cam >> 8) & 15),
                     (unsigned)clk_per, (unsigned)((clk_per >> 7) & 1),
                     (unsigned)clk_oth, (unsigned)((clk_oth >> 14) & 1),
                     (unsigned)alt_mux, (unsigned)(alt_mux & 3), (unsigned)((alt_mux >> 27) & 1),
                     (unsigned)((alt_mux >> 28) & 1),
                     (unsigned)gpio_mode, (unsigned)((gpio_mode >> 27) & 1), (unsigned)((gpio_mode >> 28) & 1),
                     (unsigned)hwp_gpio->gpio_val, (unsigned)hwp_gpio->gpio_oen_val,
                     (unsigned)((hwp_gpio->gpio_val >> 5) & 1),
                     (unsigned)((hwp_gpio->gpio_val >> 7) & 1));

        // Camera Controller MMIO
        shell_printf(out_fn, ctx,
                     "[CAM] CTRL               : 0x%08X (EN=%u, FMT=%u, RST_POL=%u, VSYNC_POL=%u)\n"
                     "[CAM] STATUS             : 0x%08X (OVFL=%u, FSTART=%u, FEND=%u, FIFO_EMPTY=%u)\n"
                     "[CAM] IRQ_CAUSE          : 0x%08X\n"
                     "[CAM] CAM_SPI_REG_0      : 0x%08X (LINES=%u, BLOCKS=%u, VSYNC_INV=%u)\n"
                     "[CAM] CAM_SPI_REG_1      : 0x%08X (CLK_DIV=%u)\n"
                     "[CAM] CAM_SPI_REG_4      : 0x%08X (BLOCKS_PER_PKT=%u, MASTER2_EN=%u)\n"
                     "[CAM] CAM_SPI_REG_5      : 0x%08X (SYNC_CODE=0x%06X)\n"
                     "[CAM] CAM_SPI_REG_6      : 0x%08X (FS=0x%02X, FE=0x%02X, LS=0x%02X, DATA=0x%02X)\n"
                     "[CAM] CAM_SPI_OBSERVE_0  : 0x%08X (DATA_ERR=%u, LN_ERR=%u, W_ERR=%u, H_ERR=%u, S_ERR=%u, LINE_ID=%u)\n"
                     "[CAM] CAM_SPI_OBSERVE_1  : 0x%08X (OBS_W=%u, OBS_H=%u)\n",
                     (unsigned)hwp_camera->CTRL,
                     (unsigned)(hwp_camera->CTRL & 1),
                     (unsigned)((hwp_camera->CTRL >> 4) & 3),
                     (unsigned)((hwp_camera->CTRL >> 8) & 1),
                     (unsigned)((hwp_camera->CTRL >> 10) & 1),
                     (unsigned)hwp_camera->STATUS,
                     (unsigned)(hwp_camera->STATUS & 1),
                     (unsigned)((hwp_camera->STATUS >> 1) & 1),
                     (unsigned)((hwp_camera->STATUS >> 2) & 1),
                     (unsigned)((hwp_camera->STATUS >> 4) & 1),
                     (unsigned)hwp_camera->IRQ_CAUSE,
                     (unsigned)hwp_camera->CAM_SPI_REG_0,
                     (unsigned)((hwp_camera->CAM_SPI_REG_0 >> 22) & 0x3FF),
                     (unsigned)((hwp_camera->CAM_SPI_REG_0 >> 12) & 0x3FF),
                     (unsigned)((hwp_camera->CAM_SPI_REG_0 >> 11) & 1),
                     (unsigned)hwp_camera->CAM_SPI_REG_1,
                     (unsigned)(hwp_camera->CAM_SPI_REG_1 & 0xFFFF),
                     (unsigned)hwp_camera->CAM_SPI_REG_4,
                     (unsigned)((hwp_camera->CAM_SPI_REG_4 >> 6) & 0x3FF),
                     (unsigned)(hwp_camera->CAM_SPI_REG_4 & 1),
                     (unsigned)hwp_camera->CAM_SPI_REG_5,
                     (unsigned)(hwp_camera->CAM_SPI_REG_5 & 0xFFFFFF),
                     (unsigned)hwp_camera->CAM_SPI_REG_6,
                     (unsigned)((hwp_camera->CAM_SPI_REG_6 >> 24) & 0xFF),
                     (unsigned)((hwp_camera->CAM_SPI_REG_6 >> 16) & 0xFF),
                     (unsigned)((hwp_camera->CAM_SPI_REG_6 >> 8) & 0xFF),
                     (unsigned)(hwp_camera->CAM_SPI_REG_6 & 0xFF),
                     (unsigned)hwp_camera->CAM_SPI_OBSERVE_REG_0,
                     (unsigned)((hwp_camera->CAM_SPI_OBSERVE_REG_0 >> 28) & 1),
                     (unsigned)((hwp_camera->CAM_SPI_OBSERVE_REG_0 >> 27) & 1),
                     (unsigned)((hwp_camera->CAM_SPI_OBSERVE_REG_0 >> 26) & 1),
                     (unsigned)((hwp_camera->CAM_SPI_OBSERVE_REG_0 >> 25) & 1),
                     (unsigned)((hwp_camera->CAM_SPI_OBSERVE_REG_0 >> 24) & 1),
                     (unsigned)(hwp_camera->CAM_SPI_OBSERVE_REG_0 & 0xFFFF),
                     (unsigned)hwp_camera->CAM_SPI_OBSERVE_REG_1,
                     (unsigned)((hwp_camera->CAM_SPI_OBSERVE_REG_1 >> 16) & 0xFFFF),
                     (unsigned)(hwp_camera->CAM_SPI_OBSERVE_REG_1 & 0xFFFF));

        // Sensor I2C
        if (hal_I2cOpen(HAL_I2C_BUS_2, HAL_I2C_SPEED_100K)) {
            uint8_t id_h = 0, id_l = 0;
            hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0xFC, &id_h);
            hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0xFD, &id_l);

            // Bank 0
            hal_I2cWriteReg(HAL_I2C_BUS_2, 0x6E, 0xFE, 0x00);
            uint8_t b0_00 = 0, b0_02 = 0, b0_15 = 0, b0_3c = 0, b0_3e = 0;
            hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0x00, &b0_00);
            hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0x02, &b0_02);
            hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0x15, &b0_15);
            hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0x3C, &b0_3c);
            hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0x3E, &b0_3e);

            // Bank 1
            hal_I2cWriteReg(HAL_I2C_BUS_2, 0x6E, 0xFE, 0x01);
            uint8_t b1_50 = 0, b1_51 = 0, b1_52 = 0, b1_53 = 0, b1_56 = 0, b1_58 = 0, b1_5a = 0, b1_5b = 0, b1_5c = 0, b1_5d = 0;
            hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0x50, &b1_50);
            hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0x51, &b1_51);
            hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0x52, &b1_52);
            hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0x53, &b1_53);
            hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0x56, &b1_56);
            hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0x58, &b1_58);
            hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0x5A, &b1_5a);
            hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0x5B, &b1_5b);
            hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0x5C, &b1_5c);
            hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0x5D, &b1_5d);

            // Bank 2 (SPI Serial CSI)
            hal_I2cWriteReg(HAL_I2C_BUS_2, 0x6E, 0xFE, 0x02);
            uint8_t b2_01 = 0, b2_03 = 0, b2_0b = 0, b2_0e = 0, b2_fd = 0;
            hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0x01, &b2_01);
            hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0x03, &b2_03);
            hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0x0B, &b2_0b);
            hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0x0E, &b2_0e);
            hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, 0xFD, &b2_fd);
            hal_I2cWriteReg(HAL_I2C_BUS_2, 0x6E, 0xFE, 0x00);

            hal_I2cClose(HAL_I2C_BUS_2);

            shell_printf(out_fn, ctx,
                         "[I2C] Sensor ID (0xFC:0xFD) = 0x%02X%02X\n"
                         "[I2C] Bank 0: [0x00]=0x%02X [0x02]=0x%02X [0x15]=0x%02X [0x3C]=0x%02X [0x3E]=0x%02X\n"
                         "[I2C] Bank 1: [0x50]=0x%02X [0x51]=0x%02X [0x52]=0x%02X [0x53]=0x%02X [0x56]=0x%02X [0x58]=0x%02X [0x5A]=0x%02X [0x5B]=0x%02X [0x5C]=0x%02X [0x5D]=0x%02X\n"
                         "[I2C] Bank 2: [0x01]=0x%02X [0x03]=0x%02X [0x0B]=0x%02X [0x0E]=0x%02X [0xFD]=0x%02X (SPI_EN=%u)\n",
                         (unsigned)id_h, (unsigned)id_l,
                         (unsigned)b0_00, (unsigned)b0_02, (unsigned)b0_15, (unsigned)b0_3c, (unsigned)b0_3e,
                         (unsigned)b1_50, (unsigned)b1_51, (unsigned)b1_52, (unsigned)b1_53,
                         (unsigned)b1_56, (unsigned)b1_58, (unsigned)b1_5a, (unsigned)b1_5b, (unsigned)b1_5c, (unsigned)b1_5d,
                         (unsigned)b2_01, (unsigned)b2_03, (unsigned)b2_0b, (unsigned)b2_0e, (unsigned)b2_fd,
                         (unsigned)((b2_fd >> 2) & 1));
        } else {
            shell_puts(out_fn, ctx, "[I2C] ERR failed to open I2C Bus 2\n");
        }
        return;
    }

    if (argc >= 2 && (str_eq_nocase(argv[1], "shot") || str_eq_nocase(argv[1], "capture"))) {
        static uint8_t s_cam_buf[320 * 240 * 2] __attribute__((aligned(16)));
        size_t cam_bytes = sizeof(s_cam_buf);
        BOOL do_init = TRUE;
        if (argc >= 3 && str_eq_nocase(argv[2], "raw")) {
            do_init = FALSE;
        }
        if (bf30a2_capture_frame_ex(s_cam_buf, cam_bytes, do_init)) {
            uint32_t crc = veebha_crc32_ieee(0, s_cam_buf, cam_bytes);
            shell_printf(out_fn, ctx, "DATA %u\n", (unsigned)cam_bytes);
            if (out_fn) {
                out_fn(s_cam_buf, cam_bytes, ctx);
            }
            shell_printf(out_fn, ctx, "END %08x\n", (unsigned)crc);
        } else {
            shell_puts(out_fn, ctx, "ERR camera capture failed or timed out\n");
        }
        return;
    }

    if (argc >= 2 && (str_eq_nocase(argv[1], "dump") || str_eq_nocase(argv[1], "regs"))) {
        uint32_t bank = 0;
        if (argc >= 3) parse_u32(argv[2], &bank);

        hal_PmdEnableLdo(PMD_LDO_ID_CAM, TRUE);
        hwp_sysCtrl->REG_DBG = SYS_CTRL_PROTECT_UNLOCK;
        hwp_sysCtrl->Cfg_Clk_Camera_Out = 0x07ff3f01;
        hwp_sysCtrl->Clk_Per_Enable = SYS_CTRL_ENABLE_PER_CAMERA;
        hwp_sysCtrl->Sys_Rst_Clr = SYS_CTRL_CLR_RST_CAMERA;

        if (!hal_I2cOpen(HAL_I2C_BUS_2, HAL_I2C_SPEED_100K)) {
            shell_puts(out_fn, ctx, "ERR failed to open I2C Bus 2\n");
            return;
        }
        hal_I2cWriteReg(HAL_I2C_BUS_2, 0x6E, 0xFE, (uint8_t)bank);
        shell_printf(out_fn, ctx, "=== I2C 0x6E register dump, bank %u ===\n", (unsigned)bank);
        for (uint32_t base = 0; base < 0x100; base += 16) {
            uint8_t v[16];
            for (uint32_t i = 0; i < 16; i++) {
                v[i] = 0;
                hal_I2cReadReg(HAL_I2C_BUS_2, 0x6E, (uint8_t)(base + i), &v[i]);
            }
            shell_printf(out_fn, ctx,
                         "%02X: %02X %02X %02X %02X %02X %02X %02X %02X  %02X %02X %02X %02X %02X %02X %02X %02X\n",
                         (unsigned)base,
                         (unsigned)v[0], (unsigned)v[1], (unsigned)v[2], (unsigned)v[3],
                         (unsigned)v[4], (unsigned)v[5], (unsigned)v[6], (unsigned)v[7],
                         (unsigned)v[8], (unsigned)v[9], (unsigned)v[10], (unsigned)v[11],
                         (unsigned)v[12], (unsigned)v[13], (unsigned)v[14], (unsigned)v[15]);
        }
        hal_I2cWriteReg(HAL_I2C_BUS_2, 0x6E, 0xFE, 0x00);
        hal_I2cClose(HAL_I2C_BUS_2);
        return;
    }

    if (argc >= 2 && (str_eq_nocase(argv[1], "obs") || str_eq_nocase(argv[1], "observe") || str_eq_nocase(argv[1], "mon"))) {
        uint32_t count = 5;
        if (argc >= 3) parse_u32(argv[2], &count);
        if (count > 50) count = 50;
        shell_printf(out_fn, ctx, "Sampling camera OBS registers %u times...\n", (unsigned)count);
        for (uint32_t i = 0; i < count; i++) {
            uint32_t stat = hwp_camera->STATUS;
            uint32_t irq = hwp_camera->IRQ_CAUSE;
            uint32_t obs0 = hwp_camera->CAM_SPI_OBSERVE_REG_0;
            uint32_t obs1 = hwp_camera->CAM_SPI_OBSERVE_REG_1;
            shell_printf(out_fn, ctx,
                         "[%2u] STAT=0x%08X (OVFL=%u FSTART=%u FEND=%u FIFO_MT=%u) IRQ=0x%08X\n"
                         "     OBS0=0x%08X (DATA_ERR=%u LN_ERR=%u W_ERR=%u H_ERR=%u LINE=%u)\n"
                         "     OBS1=0x%08X (W=%u H=%u)\n",
                         (unsigned)i,
                         (unsigned)stat, (unsigned)(stat & 1), (unsigned)((stat >> 1) & 1),
                         (unsigned)((stat >> 2) & 1), (unsigned)((stat >> 4) & 1),
                         (unsigned)irq,
                         (unsigned)obs0, (unsigned)((obs0 >> 28) & 1), (unsigned)((obs0 >> 27) & 1),
                         (unsigned)((obs0 >> 26) & 1), (unsigned)((obs0 >> 25) & 1), (unsigned)(obs0 & 0xFFFF),
                         (unsigned)obs1, (unsigned)((obs1 >> 16) & 0xFFFF), (unsigned)(obs1 & 0xFFFF));
            timer_delay_ms(50);
        }
        return;
    }

    if (argc >= 2 && str_eq_nocase(argv[1], "init")) {
        shell_puts(out_fn, ctx, "Initializing BF30A2 sensor registers...\n");
        if (bf30a2_init()) {
            shell_puts(out_fn, ctx, "OK sensor initialized with full 132-entry table\n");
        } else {
            shell_puts(out_fn, ctx, "ERR sensor initialization failed\n");
        }
        return;
    }

    // Default: status dump
    shell_puts(out_fn, ctx, "=== RDA8809 Camera Controller & Sensor Subsystem ===\n");
    shell_printf(out_fn, ctx,
                 "Hardware Base Address  : 0x%08X (HWP_CAMERA_T)\n"
                 "Supported Sensor Family: BYD BF3A01 / BF30A2\n"
                 "Sensor I2C Bus         : I2C Bus 2 (Address: 0x6E)\n"
                 "Sensor Clock (MCLK)    : 10.4 MHz - 24 MHz (camClkDiv)\n"
                 "Parallel Interface     : 8-bit DVP (CAM_D0..D7, PCLK, VSYNC, HREF)\n"
                 "Serial Interface       : 1/2-lane Serial SPI CSI Mode\n",
                 REG_CAMERA_BASE);
    shell_puts(out_fn, ctx,
                 "DMA & FIFO             : 80x32-bit hardware FIFO RAM to PSRAM\n"
                 "Hardware Formats       : RGB565 (native preview), YUV422, JPEG\n"
                 "Hardware Subsampling   : 1:1, 1:2, 1:3, 1:4 (Rows & Columns)\n");

    uint32_t ctrl = hwp_camera->CTRL;
    uint32_t status = hwp_camera->STATUS;
    uint16_t vcam_off = (hal_PmdGetCachedAct1() & PMU_ACT1_VCAM_OFF);

    shell_printf(out_fn, ctx,
                 "VCAM Power Rail (PMU)  : %s (2.8V LDO)\n"
                 "Camera Controller CTRL : 0x%08X\n"
                 "Camera Controller STAT : 0x%08X\n",
                 vcam_off ? "OFF (Power Gated)" : "ON",
                 (unsigned)ctrl,
                 (unsigned)status);

    shell_puts(out_fn, ctx,
                 "Commands:\n"
                 "  cam probe             Power on VCAM & MCLK, read sensor Chip ID\n"
                 "  cam reg <ADDR> [VAL]  Read/write sensor register over I2C 0x6E\n"
                 "  cam shot              Capture a 320x240 YUV422 frame from sensor\n"
                 "  cam diag              Inspect live PMU, clocks, pinmux, SPI & sensor registers\n");
#else
    if (argc >= 2 && (str_eq_nocase(argv[1], "shot") || str_eq_nocase(argv[1], "capture"))) {
        static uint8_t s_sim_cam_buf[320 * 240 * 2];
        size_t cam_bytes = sizeof(s_sim_cam_buf);
        static const uint16_t test_colors[8] = {
            0xFFFF, 0xFFE0, 0x07FF, 0x07E0, 0xF81F, 0xF800, 0x001F, 0x0000
        };
        for (int y = 0; y < 240; y++) {
            for (int x = 0; x < 320; x++) {
                uint16_t c = test_colors[(x * 8) / 320];
                s_sim_cam_buf[(y * 320 + x) * 2 + 0] = (uint8_t)(c & 0xFF);
                s_sim_cam_buf[(y * 320 + x) * 2 + 1] = (uint8_t)(c >> 8);
            }
        }
        uint32_t crc = veebha_crc32_ieee(0, s_sim_cam_buf, cam_bytes);
        shell_printf(out_fn, ctx, "DATA %u\n", (unsigned)cam_bytes);
        if (out_fn) {
            out_fn(s_sim_cam_buf, cam_bytes, ctx);
        }
        shell_printf(out_fn, ctx, "END %08x\n", (unsigned)crc);
        return;
    }

    (void)argc; (void)argv;
    shell_puts(out_fn, ctx, "=== RDA8809 Camera Controller (Simulated) ===\n");
    shell_puts(out_fn, ctx, "Controller Base: 0x01A18000 | Sensor: BYD BF30A2 (I2C 0x6E)\n");
#endif
}

static void cmd_backlight(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    uint32_t level = 200;
    if (argc < 2 || !parse_u32(argv[1], &level) || level > 255) {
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

/* Diagnostic samples are wall-clock measurements, not a clock meter.
 * The assembly loop keeps its counter in a register; instruction fetch,
 * interrupts and scheduling can still affect the result. */
#if BOARD_HAS_SHELL_HW_DEBUG
static uint32_t probe_register_loop(uint32_t iterations)
{
    uint32_t start=timer_get_ticks();
    __asm__ volatile (
        ".set push\n\t"
        ".set noreorder\n\t"
        "1: addiu %0, %0, -1\n\t"
        "bnez %0, 1b\n\t"
        "nop\n\t"
        ".set pop\n\t"
        : "+r"(iterations) : : "memory");
    return timer_get_ticks()-start;
}

/* Two distinct buffers avoid intentionally accessing the same physical bytes
 * via both aliases during one run. They are isolated, private BSS scratch. */
#define PROBE_WORDS 1024u
#define PROBE_PASSES 16u
static volatile uint32_t probe_cached[PROBE_WORDS] __attribute__((aligned(256)));
static volatile uint32_t probe_uncached[PROBE_WORDS] __attribute__((aligned(256)));
static volatile uint32_t probe_read_sink;

static bool probe_is_psram(const volatile uint32_t *p)
{
    uintptr_t a=(uintptr_t)p;
    return a >= 0x82000000u && a <= 0x82800000u - PROBE_WORDS*sizeof(uint32_t);
}
static uint32_t probe_read_words(const volatile uint32_t *p, uint32_t *sum)
{
    uint32_t value=0, start=timer_get_ticks();
    for (unsigned j=0; j<PROBE_PASSES; ++j)
        for (unsigned i=0; i<PROBE_WORDS; ++i) value += p[i];
    uint32_t elapsed=timer_get_ticks()-start;
    *sum=value;
    probe_read_sink=value;
    return elapsed;
}
static uint32_t probe_write_words(volatile uint32_t *p)
{
    uint32_t start=timer_get_ticks();
    for (unsigned j=0; j<PROBE_PASSES; ++j)
        for (unsigned i=0; i<PROBE_WORDS; ++i) p[i]=(uint32_t)(i+j);
    return timer_get_ticks()-start;
}
static void probe_print_sample(veebha_shell_out_fn out_fn, void *ctx,
                               const char *label, uint32_t ticks, uint32_t sum)
{
    uint32_t us=(uint32_t)(((uint64_t)ticks*1000000u)/16384u);
    shell_printf(out_fn,ctx,"%s: ticks=%u us=%u bytes=%u sum=0x%08x\n",
                 label,(unsigned)ticks,(unsigned)us,
                 (unsigned)(PROBE_WORDS*PROBE_PASSES*sizeof(uint32_t)),(unsigned)sum);
}
#endif

static void cmd_hwprobe(veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_SHELL_HW_DEBUG
    shell_printf(out_fn,ctx,"PLL=0x%08x SEL=0x%08x SYS=0x%08x MEM=0x%08x CACHE=0x%08x\n",
                 (unsigned)hwp_sysCtrl->Pll_Ctrl,(unsigned)hwp_sysCtrl->Sel_Clock,
                 (unsigned)hwp_sysCtrl->Cfg_Clk_Sys,(unsigned)hwp_sysCtrl->Cfg_Clk_Mem_Bridge,
                 (unsigned)hwp_sysCtrl->Cfg_Cpus_Cache_Ram_Disable);
    uint32_t a=probe_register_loop(1000000u);
    uint32_t b=probe_register_loop(4000000u);
    shell_printf(out_fn,ctx,"register loop: 1M=%u ticks 4M=%u ticks (timer=16384 Hz)\n",
                 (unsigned)a,(unsigned)b);
    shell_puts(out_fn,ctx,"Elapsed time includes instruction fetch and interruptions; not an independent MHz measurement.\n");
#else
    shell_puts(out_fn,ctx,"hwprobe: not supported on this target\n");
#endif
}

static void cmd_memprobe(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_SHELL_HW_DEBUG
    if (argc != 2 || (!str_eq_nocase(argv[1],"read") && !str_eq_nocase(argv[1],"write"))) {
        shell_puts(out_fn,ctx,"usage: memprobe read | memprobe write (write modifies private scratch RAM)\n");
        return;
    }
    if (!probe_is_psram(probe_cached) || !probe_is_psram(probe_uncached)) {
        shell_puts(out_fn,ctx,"memprobe: scratch not in expected KSEG0 PSRAM; skipped\n");
        return;
    }
    volatile uint32_t *p0=probe_cached;
    volatile uint32_t *p1=(volatile uint32_t *)((uintptr_t)probe_uncached | 0x20000000u);
    shell_printf(out_fn,ctx,"scratch KSEG0=0x%08x KSEG1=0x%08x (different physical buffers)\n",
                 (unsigned)(uintptr_t)p0,(unsigned)(uintptr_t)p1);
    if (str_eq_nocase(argv[1],"read")) {
        uint32_t s0,s1,t0=probe_read_words(p0,&s0),t1=probe_read_words(p1,&s1);
        probe_print_sample(out_fn,ctx,"KSEG0 read ",t0,s0);
        probe_print_sample(out_fn,ctx,"KSEG1 read ",t1,s1);
    } else {
        uint32_t t0=probe_write_words(p0),t1=probe_write_words(p1);
        probe_print_sample(out_fn,ctx,"KSEG0 write",t0,0);
        probe_print_sample(out_fn,ctx,"KSEG1 write",t1,0);
    }
    shell_puts(out_fn,ctx,"Wall time includes loop and interrupts; no cache flush, DMA or bus drain proven.\n");
#else
    (void)argc; (void)argv;
    shell_puts(out_fn,ctx,"memprobe: not supported on this target\n");
#endif
}

static void cmd_bench(veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_HAL_SYS_STATS
    uint32_t us = hal_SysBenchUs();
    shell_printf(out_fn, ctx, "bench: 1M loop = %u us @ hw clock %u MHz (%u.%02u Mloop/s)\n",
                 (unsigned)us, (unsigned)(hal_SysGetCpuFreqHwHz() / 1000000u),
                 (unsigned)(us ? 1000000u / us : 0),
                 (unsigned)(us ? ((100000000u / us) % 100) : 0));
#else
    shell_puts(out_fn, ctx, "bench: n/a on simulator\n");
#endif
}

static void cmd_freq(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    if (argc < 2) {
#if BOARD_HAS_SHELL_HW_DEBUG
        shell_printf(out_fn, ctx, "CPU frequency: set=%u MHz hw-reg=%u MHz (Sel_Clock=0x%08x Cfg_Clk_Sys=0x%08x)\n",
                     (unsigned)(hal_SysGetCpuFreqHz() / 1000000u),
                     (unsigned)(hal_SysGetCpuFreqHwHz() / 1000000u),
                     (unsigned)hwp_sysCtrl->Sel_Clock, (unsigned)hwp_sysCtrl->Cfg_Clk_Sys);
        cmd_bench(out_fn, ctx);
#else
        shell_puts(out_fn, ctx, "CPU frequency: 312 MHz (simulated)\n");
#endif
        return;
    }
    uint32_t mhz = 312;
    if (!parse_u32(argv[1], &mhz)) {
        shell_puts(out_fn, ctx, "usage: freq <26|39|52|78|89|104|113|125|139|156|178|208|250|312>\n");
        return;
    }
#if BOARD_HAS_HAL_SYS_STATS
    static const struct { uint16_t mhz; HAL_SYS_FREQ_T f; } tbl[] = {
        {26, HAL_SYS_FREQ_26M}, {39, HAL_SYS_FREQ_39M}, {52, HAL_SYS_FREQ_52M}, {78, HAL_SYS_FREQ_78M},
        {89, HAL_SYS_FREQ_89M}, {104, HAL_SYS_FREQ_104M}, {113, HAL_SYS_FREQ_113M}, {125, HAL_SYS_FREQ_125M},
        {139, HAL_SYS_FREQ_139M}, {156, HAL_SYS_FREQ_156M}, {178, HAL_SYS_FREQ_178M}, {208, HAL_SYS_FREQ_208M},
        {250, HAL_SYS_FREQ_250M}, {312, HAL_SYS_FREQ_312M},
    };
    HAL_SYS_FREQ_T f = HAL_SYS_FREQ_312M;
    bool found = false;
    for (size_t i = 0; i < sizeof(tbl) / sizeof(tbl[0]); i++) {
        if (tbl[i].mhz == mhz) { f = tbl[i].f; found = true; break; }
    }
    if (!found) {
        shell_puts(out_fn, ctx, "ERR unsupported frequency\n");
        return;
    }
    hal_SysSetCpuFreq(f);
    shell_printf(out_fn, ctx, "OK freq=%u MHz (hw-reg=%u MHz)\n",
                 (unsigned)(hal_SysGetCpuFreqHz() / 1000000u),
                 (unsigned)(hal_SysGetCpuFreqHwHz() / 1000000u));
    cmd_bench(out_fn, ctx);
#else
    shell_printf(out_fn, ctx, "OK freq=%u MHz (simulated)\n", (unsigned)mhz);
#endif
}

static void cmd_memclk(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_SHELL_HW_DEBUG
    if (argc < 2) {
        shell_printf(out_fn, ctx, "MemBridge/PSRAM: hw-reg=%u MHz (Cfg_Clk_Mem_Bridge=0x%08x CS1_Mode=0x%08x CS1_Time=0x%08x)\n",
                     (unsigned)(hal_SysGetMemFreqHwHz() / 1000000u),
                     (unsigned)hwp_sysCtrl->Cfg_Clk_Mem_Bridge,
                     (unsigned)hwp_memBridge->CS_Config[1].CS_Mode,
                     (unsigned)hwp_memBridge->CS_Config[1].CS_Time);
        return;
    }
    uint32_t mhz = 0;
    if (!parse_u32(argv[1], &mhz) || mhz > 113u || !hal_SysSetMemFreq(mhz)) {
        shell_puts(out_fn, ctx, "usage: memclk <26|39|52|78|89|104|113>\n");
        return;
    }
    /* Verify KSEG1 uncached PSRAM integrity immediately after clock step */
    volatile uint32_t *scratch = (volatile uint32_t *)((uintptr_t)probe_uncached | 0x20000000u);
    uint32_t errs = 0;
    for (uint32_t i = 0; i < PROBE_WORDS; i++) scratch[i] = 0xA55A0000u ^ (i * 0x01010101u);
    for (uint32_t i = 0; i < PROBE_WORDS; i++) {
        if (scratch[i] != (0xA55A0000u ^ (i * 0x01010101u))) errs++;
    }
    shell_printf(out_fn, ctx, "OK memclk=%u MHz (Cfg_Clk_Mem_Bridge=0x%08x psram_errs=%u)\n",
                 (unsigned)(hal_SysGetMemFreqHwHz() / 1000000u),
                 (unsigned)hwp_sysCtrl->Cfg_Clk_Mem_Bridge, (unsigned)errs);
    cmd_bench(out_fn, ctx);
#else
    (void)argc; (void)argv;
    shell_puts(out_fn, ctx, "memclk: n/a on simulator\n");
#endif
}

/* `ebc` - inspect/set external-bus (PSRAM CS1) wait-state & mode registers.
 * Offsets match HWP_MEM_BRIDGE_T (CS_Time_Write=+0x40C, CS1_Mode=+0x418, CS1_Time=+0x41C).
 */
static void cmd_ebc(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_SHELL_HW_DEBUG
    if (argc >= 2 && strcmp(argv[1], "burst") == 0 && argc >= 3) {
        uint32_t en = 0;
        if (!parse_u32(argv[2], &en)) {
            shell_puts(out_fn, ctx, "usage: ebc burst <0|1>\n");
            return;
        }
        hal_SysSetPsramBurst(en != 0);
    } else if (argc >= 2 && strcmp(argv[1], "set") == 0 && argc >= 4) {
        uint32_t val = 0;
        if (!parse_u32(argv[3], &val)) {
            shell_puts(out_fn, ctx, "usage: ebc set <40c|418|41c|latch> <hex>\n");
            return;
        }
        if (strcmp(argv[2], "40c") == 0) {
            hwp_memBridge->CS_Time_Write = val;
        } else if (strcmp(argv[2], "418") == 0) {
            hwp_memBridge->CS_Config[1].CS_Mode = val;
        } else if (strcmp(argv[2], "41c") == 0) {
            hwp_memBridge->CS_Config[1].CS_Time = val;
        } else if (strcmp(argv[2], "latch") == 0) {
            hwp_memBridge->CS_Time_Write = val;
            hwp_memBridge->CS_Config[1].CS_Mode = hwp_memBridge->CS_Config[1].CS_Mode;
        } else {
            shell_puts(out_fn, ctx, "usage: ebc set <40c|418|41c|latch> <hex>\n");
            return;
        }
        (void)hwp_memBridge->EBC_Status;
    }

    const volatile uint32_t *stub = (const volatile uint32_t *)KSEG0(0x01C00278u);
    uint16_t didr = hal_SysGetPsramId();
    shell_printf(out_fn, ctx, "PSRAM DIDR           = 0x%04x (%s, id5=%u)\n",
                 (unsigned)didr, hal_SysGetPsramVendor(), (unsigned)(didr & 0x1Fu));
    shell_printf(out_fn, ctx, "EBC_CS_Time_Write    (0x40C) = 0x%08x\n", (unsigned)hwp_memBridge->CS_Time_Write);
    shell_printf(out_fn, ctx, "EBC_CS0_Mode/Time    (0x410/14) = 0x%08x / 0x%08x\n",
                 (unsigned)hwp_memBridge->CS_Config[0].CS_Mode,
                 (unsigned)hwp_memBridge->CS_Config[0].CS_Time);
    shell_printf(out_fn, ctx, "EBC_CS1_Mode         (0x418) = 0x%08x\n", (unsigned)hwp_memBridge->CS_Config[1].CS_Mode);
    shell_printf(out_fn, ctx, "EBC_CS1_Time         (0x41C) = 0x%08x\n", (unsigned)hwp_memBridge->CS_Config[1].CS_Time);
    shell_printf(out_fn, ctx, "stub pointer [81C00278]      = 0x%08x (words 0x%08x / 0x%08x)\n",
                 (unsigned)stub[0],
                 (unsigned)*(const volatile uint32_t *)KSEG0(0x01C00280u),
                 (unsigned)*(const volatile uint32_t *)KSEG0(0x01C00284u));
#else
    (void)argc; (void)argv;
    shell_puts(out_fn, ctx, "ebc: n/a on simulator\n");
#endif
}

#if BOARD_HAS_HAL_SYS_STATS && defined(VEEBHA_POWER_DIAG)
static void cmd_powerdiag(veebha_shell_out_fn out_fn, void *ctx)
{
    const power_diag_t *d = sys_power_diag_get();
    static const char *const names[6] = {"ON/notcfg", "ON/cfg", "DIM/notcfg", "DIM/cfg", "OFF/notcfg", "OFF/cfg"};
    shell_puts(out_fn, ctx, "Power diagnostic: cumulative 16384Hz ticks, idle, wakes, timer-group handler calls and samples; modulo 32-bit\n");
    for (int i = 0; i < 6; i++) {
        const power_diag_bin_t *b = &d->bins[i];
        shell_printf(out_fn, ctx, "%s ticks=%u idle=%u wakes=%u timer_group=%u samples=%u\n", names[i],
                     (unsigned)b->ticks, (unsigned)b->idle_ticks, (unsigned)b->wakes,
                     (unsigned)b->timer_irqs, (unsigned)b->samples);
    }
    shell_puts(out_fn, ctx, "notcfg does not prove battery power; boundary samples omitted; idle is approximate\n");
}
#endif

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
        sys_idle_sleep_enable(argv[1][0] == '1' || str_eq_nocase(argv[1], "on"));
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
        if (str_eq_nocase(argv[1], "off")) {
            sys_power_force_off();
        } else if (str_eq_nocase(argv[1], "on") || str_eq_nocase(argv[1], "wake")) {
            sys_power_wake();
        } else if (parse_u32(argv[1], &v)) {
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
    if (arg_idx < argc && (str_eq_nocase(argv[arg_idx], "set") || str_eq_nocase(argv[arg_idx], "sync"))) {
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
    if (arg_idx < argc && (str_eq_nocase(argv[arg_idx], "set") || str_eq_nocase(argv[arg_idx], "sync"))) {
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

static void cmd_pmu(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    if (argc >= 2 && str_eq_nocase(argv[1], "rails")) {
#if BOARD_HAS_HAL_PMD && BOARD_HAS_SHELL_HW_DEBUG
        uint16_t act1 = hal_PmdGetCachedAct1();
        uint16_t act2 = hal_PmdGetCachedAct2();
        shell_puts(out_fn, ctx, "=== RDA8809 PMU Power Rails & LDO Status ===\n");
        shell_printf(out_fn, ctx,
                     "VLCD (Display) : %s (%s)\n"
                     "VMMC (SD Card) : %s (%s)\n"
                     "VMIC (Mic Bias): %s\n"
                     "VUSB (USB PHY) : %s\n"
                     "VRF  (Radio RF): %s (%s)\n"
                     "VABB (Audio BB): %s\n"
                     "VPAD (IO Pads) : %s (%s)\n"
                     "VMEM (Memory)  : %s\n"
                     "VBL  (Backlight): %s\n"
                     "VIBR (Vibrator): %s\n"
                     "Charger VBUS   : %s\n",
                     (act1 & PMU_ACT1_VLCD_OFF) ? "OFF" : "ON", (act2 & PMU_ACT2_VLCD_VSEL_1_8) ? "1.8V" : "2.8V",
                     (act1 & PMU_ACT1_VMMC_OFF) ? "OFF" : "ON", (act2 & PMU_ACT2_VMMC_VSEL_1_8) ? "1.8V" : "2.8V",
                     (act1 & PMU_ACT1_VMIC_OFF) ? "OFF" : "ON",
                     (act1 & PMU_ACT1_VUSB_OFF) ? "OFF" : "ON",
                     (act1 & PMU_ACT1_VRF_OFF)  ? "OFF" : "ON", (act2 & PMU_ACT2_VRF_VSEL_1_8) ? "1.8V" : "2.8V",
                     (act1 & PMU_ACT1_VABB_OFF) ? "OFF" : "ON",
                     (act1 & PMU_ACT1_VPAD_OFF) ? "OFF" : "ON", (act2 & PMU_ACT2_VPAD_VSEL_1_8) ? "1.8V" : "2.8V",
                     (act1 & PMU_ACT1_VMEM_OFF) ? "OFF" : "ON",
                     (act1 & PMU_ACT1_VBLLED_OFF) ? "OFF" : "ON",
                     (act1 & PMU_ACT1_VIBR_OFF) ? "OFF" : "ON",
                     hal_PmdIsChargerPlugged() ? "PLUGGED (5V)" : "UNPLUGGED");
#else
        shell_puts(out_fn, ctx, "=== RDA8809 PMU Power Rails & LDO Status (Simulated) ===\n");
        shell_puts(out_fn, ctx,
                     "VLCD (Display) : ON (2.8V)\n"
                     "VMMC (SD Card) : ON (2.8V)\n"
                     "VMIC (Mic Bias): ON\n"
                     "VUSB (USB PHY) : ON\n"
                     "VRF  (Radio RF): ON (2.8V)\n"
                     "VABB (Audio BB): ON\n"
                     "VPAD (IO Pads) : ON (2.8V)\n"
                     "VMEM (Memory)  : ON\n"
                     "VBL  (Backlight): ON\n"
                     "VIBR (Vibrator): OFF\n"
                     "Charger VBUS   : PLUGGED (5V)\n");
#endif
        return;
    }
#if BOARD_HAS_SHELL_HW_DEBUG
    if (argc < 2) {
        static const uint8_t regs[] = {
            0x01, 0x02, 0x03, 0x05, 0x12, 0x14, 0x16, 0x17, 0x18, 0x24, 0x36, 0x3B
        };
        for (size_t i = 0; i < sizeof(regs); i++) {
            uint8_t r = regs[i];
            uint16_t v = hal_IspiRead(HAL_ISPI_CS_PMU, r);
            shell_printf(out_fn, ctx, "PMU[0x%02x] = 0x%04x\n", (unsigned)r, (unsigned)v);
        }
        return;
    }
    uint32_t reg = 0;
    if (!parse_u32(argv[1], &reg) || reg > 0x3F) {
        shell_puts(out_fn, ctx, "usage: pmu [REG [VAL]]\n");
        return;
    }
    if (argc >= 3) {
        uint32_t val = 0;
        if (!parse_u32(argv[2], &val)) {
            shell_puts(out_fn, ctx, "error: invalid value\n");
            return;
        }
        hal_IspiWrite(HAL_ISPI_CS_PMU, (UINT8)reg, (UINT16)val);
        shell_printf(out_fn, ctx, "OK PMU[0x%02x] <= 0x%04x (readback=0x%04x)\n",
                     (unsigned)reg, (unsigned)(val & 0xFFFFu),
                     (unsigned)hal_IspiRead(HAL_ISPI_CS_PMU, (UINT8)reg));
    } else {
        uint16_t v = hal_IspiRead(HAL_ISPI_CS_PMU, (UINT8)reg);
        shell_printf(out_fn, ctx, "PMU[0x%02x] = 0x%04x\n", (unsigned)reg, (unsigned)v);
    }
#else
    (void)argc; (void)argv;
    shell_puts(out_fn, ctx, "PMU ISPI not supported on this target\n");
#endif
}

static void cmd_vib(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    if (argc < 2) {
        shell_puts(out_fn, ctx, "usage: vib <0|1|ms>\n");
        return;
    }
    uint32_t v = 0;
    if (!parse_u32(argv[1], &v)) {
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
    if (!parse_u32(argv[1], &level) || level > 7) {
        shell_puts(out_fn, ctx, "usage: kpled <0..7>\n");
        return;
    }
#if BOARD_HAS_HAL_PMD
    hal_PmdSetKeypadLed(level > 0 ? TRUE : FALSE, (UINT8)level);
#endif
    shell_printf(out_fn, ctx, "OK kpled=%u\n", (unsigned)level);
}

static void cmd_regs(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_SHELL_HW_DEBUG
    const char *sub = (argc >= 2) ? argv[1] : "all";
    if (strcmp(sub, "pmu") == 0) {
        shell_puts(out_fn, ctx, "--- PMU ISPI Registers (0x00..0x3F) ---\n");
        shell_puts(out_fn, ctx, "      +0     +1     +2     +3     +4     +5     +6     +7\n");
        for (int row = 0; row < 0x40; row += 8) {
            shell_printf(out_fn, ctx, "0x%02x: ", row);
            for (int col = 0; col < 8; col++) {
                uint16_t val = hal_IspiRead(HAL_ISPI_CS_PMU, (UINT8)(row + col));
                shell_printf(out_fn, ctx, "%04x ", (unsigned)val);
            }
            shell_puts(out_fn, ctx, "\n");
        }
        return;
    }

    if (strcmp(sub, "aud") == 0 || strcmp(sub, "audio") == 0 || strcmp(sub, "all") == 0) {
        shell_puts(out_fn, ctx, "=== Audio Subsystem Registers ===\n");
        shell_printf(out_fn, ctx, "CFG_REGS: CHIP_ID=0x%08x pd_set=0x%08x sel_cfg=0x%08x\n",
                     (unsigned)hwp_configRegs->CHIP_ID,
                     (unsigned)hwp_configRegs->audio_pd_set,
                     (unsigned)hwp_configRegs->audio_sel_cfg);
        shell_printf(out_fn, ctx, "          spk_cfg=0x%08x head_gain=0x%08x rcv_gain=0x%08x\n",
                     (unsigned)hwp_configRegs->audio_spk_cfg,
                     (unsigned)hwp_configRegs->audio_head_gain,
                     (unsigned)hwp_configRegs->audio_rcv_gain);

        shell_printf(out_fn, ctx, "PMU_AUD : LDO_SET[0x02]=0x%04x LDO_ACT1[0x03]=0x%04x LDO_ACT5[0x07]=0x%04x LDO_LP1[0x08]=0x%04x\n",
                     (unsigned)hal_PmuRead(PMU_REG_LDO_SETTINGS),
                     (unsigned)hal_PmuRead(PMU_REG_LDO_ACTIVE_SETTING1),
                     (unsigned)hal_PmuRead(PMU_REG_LDO_ACTIVE_SETTING5),
                     (unsigned)hal_PmuRead(PMU_REG_LDO_LP_SETTING1));
        shell_printf(out_fn, ctx, "          HP_DET[0x11]=0x%04x SPK_PA1[0x27]=0x%04x DBL_BTL[0x36]=0x%04x KP_LED[0x3E]=0x%04x\n",
                     (unsigned)hal_PmuRead(PMU_REG_HP_DETECT_SETTING),
                     (unsigned)hal_PmuRead(PMU_REG_SPEAKER_PA_SETTING1),
                     (unsigned)hal_PmuRead(PMU_REG_THERMAL_CALIBRATION),
                     (unsigned)hal_PmuRead(PMU_REG_LED_SETTING5));
        shell_printf(out_fn, ctx, "          SPK_PA2[0x40]=0x%04x SPK_PA3[0x41]=0x%04x SPK_PA4[0x42]=0x%04x\n",
                     (unsigned)hal_PmuRead(PMU_REG_SPEAKER_PA_SETTING2),
                     (unsigned)hal_PmuRead(PMU_REG_SPEAKER_PA_SETTING3),
                     (unsigned)hal_PmuRead(PMU_REG_SPEAKER_PA_SETTING4));

        shell_printf(out_fn, ctx, "ABB_REG : Set1[0x02]=0x%04x LDO1[0x09]=0x%04x LDO2[0x0A]=0x%04x Mode[0x0C]=0x%04x Pwr[0x0E]=0x%04x\n",
                     (unsigned)hal_AbbRead(ABB_REG_CODEC_SETTING_1),
                     (unsigned)hal_AbbRead(ABB_REG_CODEC_LDO_SETTING1),
                     (unsigned)hal_AbbRead(ABB_REG_CODEC_LDO_SETTING2),
                     (unsigned)hal_AbbRead(ABB_REG_CODEC_MODE_SEL),
                     (unsigned)hal_AbbRead(ABB_REG_CODEC_POWER_CTRL));
        shell_printf(out_fn, ctx, "          Clk[0x11]=0x%04x PLL13[0x13]=0x%04x PLL14[0x14]=0x%04x Rst[0x1F]=0x%04x DigEn[0x29]=0x%04x\n",
                     (unsigned)hal_AbbRead(ABB_REG_CODEC_CLOCK_CODEC),
                     (unsigned)hal_AbbRead(ABB_REG_CODEC_PLL_13H),
                     (unsigned)hal_AbbRead(ABB_REG_CODEC_PLL_14H),
                     (unsigned)hal_AbbRead(ABB_REG_CODEC_RESET_CTRL),
                     (unsigned)hal_AbbRead(ABB_REG_CODEC_DIG_EN));
        shell_printf(out_fn, ctx, "          DacGain[0x2A]=0x%04x SDM_H[0x32]=0x%04x SDM_L[0x33]=0x%04x Sel[0x34]=0x%04x Div[0x35]=0x%04x HPDet[0x3D]=0x%04x\n",
                     (unsigned)hal_AbbRead(ABB_REG_CODEC_DIG_DAC_GAIN),
                     (unsigned)hal_AbbRead(ABB_REG_CODEC_SDM2_FREQ_HIGH),
                     (unsigned)hal_AbbRead(ABB_REG_CODEC_SDM2_FREQ_LOW),
                     (unsigned)hal_AbbRead(ABB_REG_CODEC_DIG_FREQ_SAMPLE_SEL),
                     (unsigned)hal_AbbRead(ABB_REG_CODEC_DIG_FREQ_SAMPLE_DIV),
                     (unsigned)hal_AbbRead(ABB_REG_CODEC_HP_DETECT_3DH));

        shell_printf(out_fn, ctx, "AIF_REGS: ctrl=0x%08x serial_ctrl=0x%08x tone=0x%08x side_tone=0x%08x TxStbDiv=0x%08x\n",
                     (unsigned)hwp_aif->ctrl,
                     (unsigned)hwp_aif->serial_ctrl,
                     (unsigned)hwp_aif->tone,
                     (unsigned)hwp_aif->side_tone,
                     (unsigned)hwp_sysCtrl->Cfg_Aif_Tx_Stb_Div);

        UINT16 hpReg = 0, hpMv = 0;
        UINT16 hpDet = hal_AudGetHeadphoneStatus(&hpReg, &hpMv);
        shell_printf(out_fn, ctx, "STATE   : Volume=%u/15 RouteMode=%s RouteActive=%s HPDetect=%u (PMU0x11=0x%04x GPADC1=%u mV) FM=%u\n",
                     (unsigned)hal_AbbGetVolume(),
                     hal_AudGetRoute() == HAL_AUD_ROUTE_AUTO ? "AUTO" :
                     (hal_AudGetRoute() == HAL_AUD_ROUTE_HEADPHONE ? "HEADPHONE" : "SPEAKER"),
                     hal_AudIsHeadphoneActive() ? "HEADPHONE" : "SPEAKER",
                     (unsigned)hpDet, (unsigned)hpReg, (unsigned)hpMv,
                     (unsigned)hal_AbbGetAudioRouteFm());
    }

    if (strcmp(sub, "aif") == 0 || strcmp(sub, "all") == 0) {
        shell_puts(out_fn, ctx, "=== Audio Interface (AIF) ===\n");
        shell_printf(out_fn, ctx, "AIF     : ctrl=0x%08x serial_ctrl=0x%08x tone=0x%08x side_tone=0x%08x load_pos=0x%08x\n",
                     (unsigned)hwp_aif->ctrl, (unsigned)hwp_aif->serial_ctrl,
                     (unsigned)hwp_aif->tone, (unsigned)hwp_aif->side_tone,
                     (unsigned)hwp_aif->load_pos);
        shell_printf(out_fn, ctx, "SYS_CTRL: Sel_Clock=0x%08x Cfg_Clk_Sys=0x%08x Cfg_Aif_Tx_Stb_Div=0x%08x\n",
                     (unsigned)hwp_sysCtrl->Sel_Clock,
                     (unsigned)hwp_sysCtrl->Cfg_Clk_Sys,
                     (unsigned)hwp_sysCtrl->Cfg_Aif_Tx_Stb_Div);
    }

    if (strcmp(sub, "all") == 0) {
        shell_puts(out_fn, ctx, "=== PMU ISPI (0x00..0x3F) ===\n");
        shell_puts(out_fn, ctx, "      +0     +1     +2     +3     +4     +5     +6     +7\n");
        for (int row = 0; row < 0x40; row += 8) {
            shell_printf(out_fn, ctx, "0x%02x: ", row);
            for (int col = 0; col < 8; col++) {
                uint16_t val = hal_IspiRead(HAL_ISPI_CS_PMU, (UINT8)(row + col));
                shell_printf(out_fn, ctx, "%04x ", (unsigned)val);
            }
            shell_puts(out_fn, ctx, "\n");
        }
    }
#else
    (void)argc; (void)argv;
    shell_puts(out_fn, ctx, "Register dump not supported on this target\n");
#endif
}

static void cmd_voc(veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_HAL_AUDIO_PLAYER && BOARD_HAS_SHELL_HW_DEBUG
    audio_player_status_t aps = audio_player_get_status();
    static const char * const st_names[] = { "STOPPED", "PLAYING", "PAUSED" };
    static const char * const fmt_names[] = { "NONE", "WAV", "MP3", "FLAC" };
    shell_puts(out_fn, ctx, "=== Audio Player & VoC DSP Coprocessor Status ===\n");
    shell_printf(out_fn, ctx,
                 "Player State : %s (format: %s)\n"
                 "File Track   : %s\n"
                 "Audio Stream : %u Hz, %u ch, %u bps (%u kbps)\n"
                 "Playback Time: %02u:%02u / %02u:%02u\n"
                 "Buffer Stats : %u bytes read, %u underruns, %u buffer swaps\n"
                 "VoC DSP      : %s\n",
                 (aps.state <= PLAYER_STATE_PAUSED) ? st_names[aps.state] : "UNKNOWN",
                 (aps.format <= PLAYER_FORMAT_FLAC) ? fmt_names[aps.format] : "UNKNOWN",
                 aps.filename[0] ? aps.filename : "(none)",
                 (unsigned)aps.sample_rate, (unsigned)aps.channels, (unsigned)aps.bits_per_sample, (unsigned)aps.bitrate_kbps,
                 (unsigned)(aps.elapsed_seconds / 60), (unsigned)(aps.elapsed_seconds % 60),
                 (unsigned)(aps.total_seconds / 60), (unsigned)(aps.total_seconds % 60),
                 (unsigned)aps.bytes_read, (unsigned)aps.underrun_count, (unsigned)aps.swap_count,
                 hal_VocStateActive() ? "ACTIVE / PROCESSING" : "STANDBY / IDLE");
#else
    shell_puts(out_fn, ctx,
        "=== Audio Player & VoC DSP Coprocessor Status (Simulated) ===\n"
        "Player State : STOPPED (format: NONE)\n"
        "File Track   : (none)\n"
        "Audio Stream : 0 Hz, 0 ch, 0 bps (0 kbps)\n"
        "Playback Time: 00:00 / 00:00\n"
        "Buffer Stats : 0 bytes read, 0 underruns, 0 buffer swaps\n"
        "VoC DSP      : STANDBY / IDLE\n");
#endif
}

static void cmd_aud(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    if (argc >= 2 && (str_eq_nocase(argv[1], "status") || str_eq_nocase(argv[1], "voc") || str_eq_nocase(argv[1], "player"))) {
        cmd_voc(out_fn, ctx);
        return;
    }
#if BOARD_HAS_SHELL_HW_DEBUG
    if (argc < 2) {
        UINT16 hpReg = 0, hpMv = 0;
        UINT16 hpDet = hal_AudGetHeadphoneStatus(&hpReg, &hpMv);
        BOOL applied_hp = FALSE;
        BOOL applied_valid = hal_AbbGetAppliedHeadphoneRoute(&applied_hp);
        BOOL live_hp = hal_AudIsHeadphoneActive();
        shell_printf(out_fn, ctx,
                     "Audio: vol=%u/15 route=%s (active=%s) hp_det=%u (PMU0x11=0x%04x GPADC1=%u mV) classD=%u fm=%u\n",
                     (unsigned)hal_AbbGetVolume(),
                     hal_AudGetRoute() == HAL_AUD_ROUTE_AUTO ? "AUTO" :
                     (hal_AudGetRoute() == HAL_AUD_ROUTE_HEADPHONE ? "HEADPHONE" : "SPEAKER"),
                     live_hp ? "HEADPHONE" : "SPEAKER",
                     (unsigned)hpDet, (unsigned)hpReg, (unsigned)hpMv,
                     (unsigned)hal_AbbGetSpeakerClassD(),
                     (unsigned)hal_AbbGetAudioRouteFm());
        shell_printf(out_fn, ctx, "Audio route: live_detection=%s last_applied=%s (driver state; not register readback)\n",
                     live_hp ? "HEADPHONE" : "SPEAKER",
                     !applied_valid ? "OFF/UNKNOWN" : applied_hp ? "HEADPHONE" : "SPEAKER");
        return;
    }
    if (strcmp(argv[1], "vol") == 0 && argc >= 3) {
        uint32_t v = 0;
        if (parse_u32(argv[2], &v) && v <= 15) {
            audio_player_set_volume((UINT8)v);
            shell_printf(out_fn, ctx, "OK volume=%u\n", (unsigned)v);
        } else {
            shell_puts(out_fn, ctx, "usage: aud vol <0..15>\n");
        }
    } else if (strcmp(argv[1], "play") == 0 && argc >= 3) {
        extern bool veebha_sd_ensure_mounted(void);
        if (!veebha_sd_ensure_mounted()) {
            shell_puts(out_fn, ctx, "ERR SD card mount failed\n");
            return;
        }
        audio_player_init();
        if (audio_player_play(argv[2])) {
            shell_printf(out_fn, ctx, "OK playing '%s' (vol=%u/15)\n", argv[2], (unsigned)audio_player_get_volume());
        } else {
            shell_printf(out_fn, ctx, "ERR failed to queue '%s'\n", argv[2]);
        }
    } else if (strcmp(argv[1], "stop") == 0) {
        audio_player_stop();
        shell_puts(out_fn, ctx, "OK audio stopped\n");
    } else if (strcmp(argv[1], "route") == 0 && argc >= 3) {
        if (strcmp(argv[2], "auto") == 0) {
            hal_AudSetRoute(HAL_AUD_ROUTE_AUTO);
            shell_puts(out_fn, ctx, "OK route=AUTO\n");
        } else if (strcmp(argv[2], "spk") == 0 || strcmp(argv[2], "speaker") == 0) {
            hal_AudSetRoute(HAL_AUD_ROUTE_SPEAKER);
            shell_puts(out_fn, ctx, "OK route=SPEAKER\n");
        } else if (strcmp(argv[2], "hp") == 0 || strcmp(argv[2], "headphone") == 0) {
            hal_AudSetRoute(HAL_AUD_ROUTE_HEADPHONE);
            shell_puts(out_fn, ctx, "OK route=HEADPHONE\n");
        } else {
            shell_puts(out_fn, ctx, "usage: aud route <auto|spk|hp>\n");
        }
    } else if (strcmp(argv[1], "tone") == 0 && argc >= 3) {
        uint32_t en = 0;
        parse_u32(argv[2], &en);
        hal_AbbOpen();
        hal_AbbEnableTestTone1k(en != 0);
        shell_printf(out_fn, ctx, "OK 1kHz test tone=%u\n", (unsigned)en);
    } else if (strcmp(argv[1], "diag") == 0) {
        hal_AbbAudioDumpDiagnostics();
        shell_puts(out_fn, ctx, "OK audio diagnostics dumped to log\n");
    } else {
        shell_puts(out_fn, ctx, "usage: aud [vol <0..15> | play <path> | stop | route <auto|spk|hp> | tone <0|1> | diag]\n");
    }
#else
    (void)argc; (void)argv;
    shell_puts(out_fn, ctx, "Audio control not supported on this target\n");
#endif
}

static void cmd_fm(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_HAL_FM
    if (argc < 2) {
        fm_status_t st;
        hal_FmGetStatus(&st);
        shell_printf(out_fn, ctx, "FM: opened=%u freq=%u kHz (%u.%u MHz) rssi=%u stereo=%u valid=%u vol=%u\n",
                     st.is_opened, st.freqKHz, st.freqKHz / 1000, (st.freqKHz % 1000) / 100,
                     st.rssi, st.is_stereo, st.is_valid_station, st.volume);
        return;
    }
    if (strcmp(argv[1], "open") == 0) {
        uint32_t freq = 0;
        if (argc >= 3) parse_u32(argv[2], &freq);
        hal_FmOpen(freq ? freq : 93500);
        shell_printf(out_fn, ctx, "OK FM opened @ %u kHz\n", (unsigned)(freq ? freq : 93500));
    } else if (strcmp(argv[1], "close") == 0 || strcmp(argv[1], "off") == 0) {
        hal_FmClose();
        shell_puts(out_fn, ctx, "OK FM closed\n");
    } else if (strcmp(argv[1], "tune") == 0 && argc >= 3) {
        uint32_t freq = 0;
        if (parse_u32(argv[2], &freq)) {
            hal_FmTune(freq);
            shell_printf(out_fn, ctx, "OK FM tuned to %u kHz\n", (unsigned)freq);
        } else {
            shell_puts(out_fn, ctx, "usage: fm tune <freq_khz>\n");
        }
    } else if (strcmp(argv[1], "vol") == 0 && argc >= 3) {
        uint32_t v = 0;
        if (parse_u32(argv[2], &v) && v <= 15) {
            hal_FmSetVolume((UINT8)v);
            shell_printf(out_fn, ctx, "OK FM volume=%u\n", (unsigned)v);
        } else {
            shell_puts(out_fn, ctx, "usage: fm vol <0..15>\n");
        }
    } else if (strcmp(argv[1], "regs") == 0) {
        hal_FmDumpRegisters();
        shell_puts(out_fn, ctx, "OK FM registers dumped\n");
    } else {
        shell_puts(out_fn, ctx, "usage: fm [open [FREQ] | close | tune <FREQ> | vol <0..15> | regs]\n");
    }
#else
    (void)argc; (void)argv;
    shell_puts(out_fn, ctx, "FM tuner not supported on this target\n");
#endif
}

static void cmd_bt(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_HAL_BT
    if (argc < 2 || str_eq_nocase(argv[1], "status")) {
        BOOL powered = hal_BtIsPowered();
        shell_puts(out_fn, ctx, "=== Bluetooth Subsystem (RDA8809 BT Core) ===\n");
        shell_printf(out_fn, ctx, "Power State : %s\n", powered ? "ON" : "OFF");
        if (powered) {
            hal_bt_status_t st;
            hal_BtProbe(&st);
            shell_printf(out_fn, ctx,
                         "Local Name  : %s\n"
                         "BD Address  : %02X:%02X:%02X:%02X:%02X:%02X\n"
                         "HCI Status  : %s\n"
                         "Connected   : %s (handle: 0x%04x)\n"
                         "Scanning    : %s\n"
                         "Paired Count: %u\n",
                         hal_BtGetLocalName(),
                         st.bd_addr[5], st.bd_addr[4], st.bd_addr[3],
                         st.bd_addr[2], st.bd_addr[1], st.bd_addr[0],
                         st.hci_ready ? "READY / ACTIVE" : "NOT READY",
                         st.connected ? "YES" : "NO", (unsigned)st.conn_handle,
                         hal_BtIsScanning() ? "YES" : "NO",
                         (unsigned)hal_BtGetPairedCount());
        }
        return;
    }
    if (str_eq_nocase(argv[1], "on")) {
        shell_puts(out_fn, ctx, "Powering ON Bluetooth controller...\n");
        if (hal_BtPowerOn()) {
            hal_BtInitRf();
            UINT8 bd_addr[6] = {0};
            if (hal_BtTestHci(bd_addr)) {
                shell_printf(out_fn, ctx, "OK Bluetooth powered ON (BD: %02X:%02X:%02X:%02X:%02X:%02X)\n",
                             bd_addr[5], bd_addr[4], bd_addr[3], bd_addr[2], bd_addr[1], bd_addr[0]);
            } else {
                shell_puts(out_fn, ctx, "OK Bluetooth powered ON (HCI initializing)\n");
            }
        } else {
            shell_puts(out_fn, ctx, "ERR failed to power ON Bluetooth\n");
        }
    } else if (str_eq_nocase(argv[1], "off")) {
        hal_BtPowerOff();
        shell_puts(out_fn, ctx, "OK Bluetooth powered OFF\n");
    } else if (str_eq_nocase(argv[1], "scan") || str_eq_nocase(argv[1], "inquiry")) {
        if (!hal_BtIsPowered()) {
            shell_puts(out_fn, ctx, "ERR Bluetooth is powered off. Run 'bt on' first.\n");
            return;
        }
        uint32_t sec = 10;
        if (argc >= 3) parse_u32(argv[2], &sec);
        if (sec > 30) sec = 30;
        hal_BtClearDiscoveredDevices();
        if (hal_BtStartInquiry((UINT8)sec)) {
            shell_printf(out_fn, ctx, "OK inquiry started (%u seconds). Run 'bt dev' to see discovered devices.\n", (unsigned)sec);
        } else {
            shell_puts(out_fn, ctx, "ERR failed to start inquiry\n");
        }
    } else if (str_eq_nocase(argv[1], "dev") || str_eq_nocase(argv[1], "devices") || str_eq_nocase(argv[1], "list")) {
        UINT8 count = hal_BtGetDiscoveredCount();
        shell_printf(out_fn, ctx, "Discovered devices: %u\n", (unsigned)count);
        for (UINT8 i = 0; i < count; i++) {
            const bt_remote_dev_t *dev = hal_BtGetDiscoveredDevice(i);
            if (dev) {
                shell_printf(out_fn, ctx, "  [%u] %02X:%02X:%02X:%02X:%02X:%02X  RSSI: %4d dBm  '%s'\n",
                             (unsigned)i,
                             dev->bd_addr[5], dev->bd_addr[4], dev->bd_addr[3],
                             dev->bd_addr[2], dev->bd_addr[1], dev->bd_addr[0],
                             (int)dev->rssi, dev->name[0] ? dev->name : "(unknown)");
            }
        }
    } else if (str_eq_nocase(argv[1], "name")) {
        if (argc >= 3) {
            hal_BtSetLocalName(argv[2]);
            shell_printf(out_fn, ctx, "OK Bluetooth name set to '%s'\n", argv[2]);
        } else {
            shell_printf(out_fn, ctx, "Bluetooth name: '%s'\n", hal_BtGetLocalName());
        }
    } else if (str_eq_nocase(argv[1], "connect") || str_eq_nocase(argv[1], "pair")) {
        if (argc < 3) {
            shell_puts(out_fn, ctx, "usage: bt connect <index | BD_ADDR (XX:XX:XX:XX:XX:XX)>\n");
            return;
        }
        UINT8 target_addr[6] = {0};
        if (strlen(argv[2]) <= 2) {
            uint32_t idx = 0;
            parse_u32(argv[2], &idx);
            const bt_remote_dev_t *dev = hal_BtGetDiscoveredDevice((UINT8)idx);
            if (!dev) {
                shell_printf(out_fn, ctx, "ERR invalid device index %u\n", (unsigned)idx);
                return;
            }
            memcpy(target_addr, dev->bd_addr, 6);
        } else {
            // Parse MAC e.g. 84:4B:F5:50:E1:48 or 844bf550e148
            const char *p = argv[2];
            int byte_idx = 5;
            while (*p && byte_idx >= 0) {
                while (*p == ':' || *p == '-') p++;
                if (!*p || !*(p + 1)) break;
                char c1 = *p++;
                char c2 = *p++;
                int h1 = (c1 >= '0' && c1 <= '9') ? (c1 - '0') : ((c1 >= 'a' && c1 <= 'f') ? (c1 - 'a' + 10) : ((c1 >= 'A' && c1 <= 'F') ? (c1 - 'A' + 10) : 0));
                int h2 = (c2 >= '0' && c2 <= '9') ? (c2 - '0') : ((c2 >= 'a' && c2 <= 'f') ? (c2 - 'a' + 10) : ((c2 >= 'A' && c2 <= 'F') ? (c2 - 'A' + 10) : 0));
                target_addr[byte_idx--] = (UINT8)((h1 << 4) | h2);
            }
        }
        shell_printf(out_fn, ctx, "Connecting to %02X:%02X:%02X:%02X:%02X:%02X...\n",
                     target_addr[5], target_addr[4], target_addr[3],
                     target_addr[2], target_addr[1], target_addr[0]);
        if (hal_BtConnect(target_addr)) {
            shell_puts(out_fn, ctx, "OK connection initiated\n");
        } else {
            shell_puts(out_fn, ctx, "ERR failed to initiate connection\n");
        }
    } else if (str_eq_nocase(argv[1], "disconnect") || str_eq_nocase(argv[1], "disc")) {
        hal_bt_status_t st;
        hal_BtProbe(&st);
        if (st.connected) {
            hal_BtDisconnect(st.conn_handle);
            shell_printf(out_fn, ctx, "OK disconnecting handle 0x%04X\n", (unsigned)st.conn_handle);
        } else {
            shell_puts(out_fn, ctx, "ERR not connected\n");
        }
    } else if (str_eq_nocase(argv[1], "dump") || str_eq_nocase(argv[1], "regs")) {
        hal_BtDumpRegisters();
        shell_puts(out_fn, ctx, "OK Bluetooth registers dumped\n");
    } else {
        shell_puts(out_fn, ctx, "usage: bt [status | on | off | scan [sec] | dev | connect <dev|MAC> | disc | name [NEW_NAME] | dump]\n");
    }
#else
    (void)argc; (void)argv;
    shell_puts(out_fn, ctx, "Bluetooth only available on physical hardware\n");
#endif
}

/* ---- Hardware Diagnostics & Agent Telemetry Commands ------------------- */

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

static void cmd_gpadc(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_SHELL_HW_DEBUG
    int target_chan = -1;
    if (argc >= 2) {
        uint32_t c = 0;
        if (parse_u32(argv[1], &c) && c < 8) {
            target_chan = (int)c;
        } else {
            shell_puts(out_fn, ctx, "usage: gpadc [0..7]\n");
            return;
        }
    }

    static const char * const chan_names[8] = {
        "Aux 0 (Pin)", "Aux 1 (Headset)", "Aux 2 (Pin)", "Aux 3 (Pin)",
        "Aux 4 (Pin)", "Aux 5 (Mic Bias)", "VBUS / Charger", "VBAT / Battery"
    };

    if (target_chan >= 0) {
        UINT16 raw = hal_AnaGpadcGetRaw((HAL_ANA_GPADC_CHAN_T)target_chan);
        UINT16 mv  = hal_AnaGpadcGet((HAL_ANA_GPADC_CHAN_T)target_chan);
        if (target_chan == 7) {
            mv = hal_AnaGpadcGetBatteryVolt();
            UINT8 pct = hal_AnaGpadcGetBatteryPercent();
            shell_printf(out_fn, ctx, "GPADC Ch7 (%s): raw=0x%03x (%u), voltage=%u mV (%u%%)\n",
                         chan_names[7], (unsigned)raw, (unsigned)raw, (unsigned)mv, (unsigned)pct);
        } else if (target_chan == 6) {
            mv = hal_AnaGpadcGetChargerVolt();
            shell_printf(out_fn, ctx, "GPADC Ch6 (%s): raw=0x%03x (%u), voltage=%u mV (%s)\n",
                         chan_names[6], (unsigned)raw, (unsigned)raw, (unsigned)mv,
                         hal_PmdIsChargerPlugged() ? "PLUGGED" : "UNPLUGGED");
        } else {
            shell_printf(out_fn, ctx, "GPADC Ch%d (%s): raw=0x%03x (%u), voltage=%u mV\n",
                         target_chan, chan_names[target_chan], (unsigned)raw, (unsigned)raw, (unsigned)mv);
        }
    } else {
        shell_puts(out_fn, ctx, "=== RDA8809 PMU GPADC Channels (10-bit SAR ADC) ===\n");
        shell_puts(out_fn, ctx, "Ch  Name             Raw     Dec     Voltage   Notes\n");
        shell_puts(out_fn, ctx, "--------------------------------------------------------\n");
        for (int i = 0; i < 8; i++) {
            UINT16 raw = hal_AnaGpadcGetRaw((HAL_ANA_GPADC_CHAN_T)i);
            UINT16 mv  = hal_AnaGpadcGet((HAL_ANA_GPADC_CHAN_T)i);
            char note[32] = "";
            if (i == 7) {
                mv = hal_AnaGpadcGetBatteryVolt();
                UINT8 pct = hal_AnaGpadcGetBatteryPercent();
                snprintf(note, sizeof(note), "%u%% charge", (unsigned)pct);
            } else if (i == 6) {
                mv = hal_AnaGpadcGetChargerVolt();
                snprintf(note, sizeof(note), "%s", hal_PmdIsChargerPlugged() ? "5V VBUS Present" : "Disconnected");
            }
            shell_printf(out_fn, ctx, "%-3d %-16s 0x%03x   %-7u %4u mV   %s\n",
                         i, chan_names[i], (unsigned)raw, (unsigned)raw, (unsigned)mv, note);
        }
    }
#else
    int target_chan = -1;
    if (argc >= 2) {
        uint32_t c = 0;
        if (parse_u32(argv[1], &c) && c < 8) target_chan = (int)c;
        else { shell_puts(out_fn, ctx, "usage: gpadc [0..7]\n"); return; }
    }
    static const char * const chan_names[8] = {
        "Aux 0 (Pin)", "Aux 1 (Headset)", "Aux 2 (Pin)", "Aux 3 (Pin)",
        "Aux 4 (Pin)", "Aux 5 (Mic Bias)", "VBUS / Charger", "VBAT / Battery"
    };
    if (target_chan >= 0) {
        shell_printf(out_fn, ctx, "GPADC Ch%d (%s): raw=0x%03x (simulated), voltage=%u mV\n",
                     target_chan, chan_names[target_chan], 0x2A0 + target_chan * 10, 3700 + target_chan * 50);
    } else {
        shell_puts(out_fn, ctx, "=== RDA8809 PMU GPADC Channels (Simulated) ===\n");
        shell_puts(out_fn, ctx, "Ch  Name             Raw     Dec     Voltage   Notes\n");
        shell_puts(out_fn, ctx, "--------------------------------------------------------\n");
        shell_puts(out_fn, ctx, "0   Aux 0 (Pin)      0x010   16         25 mV   Floating\n");
        shell_puts(out_fn, ctx, "1   Aux 1 (Headset)  0x008   8          12 mV   Unplugged\n");
        shell_puts(out_fn, ctx, "2   Aux 2 (Pin)      0x000   0           0 mV   GND\n");
        shell_puts(out_fn, ctx, "3   Aux 3 (Pin)      0x000   0           0 mV   GND\n");
        shell_puts(out_fn, ctx, "4   Aux 4 (Pin)      0x000   0           0 mV   GND\n");
        shell_puts(out_fn, ctx, "5   Aux 5 (Mic Bias) 0x120   288       450 mV   Internal\n");
        shell_puts(out_fn, ctx, "6   VBUS / Charger   0x350   848      5050 mV   5V VBUS Present\n");
        shell_puts(out_fn, ctx, "7   VBAT / Battery   0x2E8   744      4120 mV   94% charge\n");
    }
#endif
}

static void cmd_sdinfo(veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_HAL_SDMMC
    if (!mcd_IsOpen()) {
        mcd_Open();
    }
    mcd_card_info_t info;
    memset(&info, 0, sizeof(info));
    if (!mcd_GetCardInfo(&info)) {
        shell_puts(out_fn, ctx, "ERR SD card not detected or failed to read card info\n");
        return;
    }
    static const char * const types[] = {
        "Unknown", "SD v1.x", "SDSC v2.0", "SDHC/SDXC v2.0", "MMC"
    };
    static const char * const statuses[] = {
        "Not Present", "Inserted", "Open / Ready", "Error"
    };
    const char *t = (info.cardType <= MCD_CARD_TYPE_MMC) ? types[info.cardType] : "Unknown";
    const char *st = (info.status <= MCD_STATUS_ERROR) ? statuses[info.status] : "Unknown";

    shell_puts(out_fn, ctx, "=== SD/MMC Card Controller & Media Telemetry ===\n");
    shell_printf(out_fn, ctx,
                 "Card Status : %s (type: %s)\n"
                 "Product Name: %.6s\n"
                 "Serial Num  : 0x%08x\n"
                 "Manuf Date  : %02u/%04u\n"
                 "Capacity    : %u MB (%u.%u GB)\n"
                 "Sectors     : %u (sector size: %u bytes)\n"
                 "RCA Address : 0x%04x\n"
                 "Bus Mode    : %s\n"
                 "Bus Clock   : %u kHz\n",
                 st, t,
                 info.productName[0] ? info.productName : "N/A",
                 (unsigned)info.serialNumber,
                 (unsigned)info.manufMonth, (unsigned)info.manufYear,
                 (unsigned)info.capacityMB,
                 (unsigned)(info.capacityMB / 1024), (unsigned)((info.capacityMB % 1024) * 10 / 1024),
                 (unsigned)info.sectorCount, (unsigned)info.sectorSize,
                 (unsigned)info.rca,
                 info.is4BitBus ? "4-bit wide parallel bus" : "1-bit serial bus",
                 (unsigned)(info.clockFreqHz / 1000));
#else
    shell_puts(out_fn, ctx,
        "=== SD/MMC Card Controller & Media Telemetry (Simulated) ===\n"
        "Card Status : Open / Ready (type: SDHC/SDXC v2.0)\n"
        "Product Name: SL16G\n"
        "Serial Num  : 0x8A4B2190\n"
        "Manuf Date  : 03/2022\n"
        "Capacity    : 15193 MB (14.8 GB)\n"
        "Sectors     : 31116288 (sector size: 512 bytes)\n"
        "RCA Address : 0xAAAA\n"
        "Bus Mode    : 4-bit wide parallel bus\n"
        "Bus Clock   : 25000 kHz\n");
#endif
}

static void cmd_flash(veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_SHELL_HW_DEBUG
    hal_spi_flash_info_t info;
    memset(&info, 0, sizeof(info));
    bool ok = hal_SpiFlashGetInfo(&info);
    uint32_t jedec = hal_SpiFlashReadId();
    uint8_t st1 = hal_SpiFlashReadStatus1();
    uint8_t st2 = hal_SpiFlashReadStatus2();

    shell_puts(out_fn, ctx, "=== SPI NOR Flash Memory Subsystem ===\n");
    shell_printf(out_fn, ctx,
                 "JEDEC ID    : 0x%06x (Raw Read: 0x%06x)\n"
                 "Manufacturer: %s (0x%02x)\n"
                 "Memory Type : 0x%02x\n"
                 "Capacity ID : 0x%02x (%u KB / %u MB)\n"
                 "Status Reg 1: 0x%02x (WIP=%u, WEL=%u, BP=0x%x)\n"
                 "Status Reg 2: 0x%02x (QE/Quad=%u, CMP=%u)\n"
                 "MMIO Window : Base 0x%08x (Uncached Physical KSEG1)\n"
                 "State       : %s\n",
                 (unsigned)info.jedec_id, (unsigned)jedec,
                 info.manufacturer_name ? info.manufacturer_name : "Generic/Unknown",
                 (unsigned)info.manufacturer_id,
                 (unsigned)info.memory_type,
                 (unsigned)info.capacity_id,
                 (unsigned)(info.size_bytes / 1024),
                 (unsigned)(info.size_bytes / (1024 * 1024)),
                 (unsigned)st1,
                 (unsigned)(st1 & 0x01), (unsigned)((st1 >> 1) & 0x01), (unsigned)((st1 >> 2) & 0x07),
                 (unsigned)st2,
                 (unsigned)((st2 >> 1) & 0x01), (unsigned)((st2 >> 6) & 0x01),
                 (unsigned)SPI_FLASH_MEM_MAP_BASE,
                 ok ? "INITIALIZED & READY" : "UNKNOWN/FAULT");
#else
    shell_puts(out_fn, ctx,
        "=== SPI NOR Flash Memory Subsystem (Simulated) ===\n"
        "JEDEC ID    : 0xEF4016 (Winbond W25Q32)\n"
        "Manufacturer: Winbond (0xEF)\n"
        "Memory Type : 0x40\n"
        "Capacity ID : 0x16 (4096 KB / 4 MB)\n"
        "Status Reg 1: 0x00 (WIP=0, WEL=0, BP=0x0)\n"
        "Status Reg 2: 0x02 (QE/Quad=1, CMP=0)\n"
        "MMIO Window : Base 0x88000000 (Uncached Physical KSEG1)\n"
        "State       : INITIALIZED & READY\n");
#endif
}

static void cmd_i2cscan(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    uint32_t bus_num = 1;
    if (argc >= 2) {
        if (!parse_u32(argv[1], &bus_num) || bus_num < 1 || bus_num > 3) {
            shell_puts(out_fn, ctx, "usage: i2cscan [1|2|3] (default: 1)\n");
            return;
        }
    }
#if BOARD_HAS_SHELL_HW_DEBUG
    hal_i2c_bus_t bus = (hal_i2c_bus_t)(bus_num - 1);
    if (!hal_I2cOpen(bus, HAL_I2C_SPEED_100K)) {
        shell_printf(out_fn, ctx, "ERR failed to open I2C bus %u\n", (unsigned)bus_num);
        return;
    }

    uint8_t found[32];
    uint32_t count = hal_I2cScan(bus, found, sizeof(found));
    hal_I2cClose(bus);

    shell_printf(out_fn, ctx, "=== I2C Bus %u Device Scan (0x08..0x77 @ 100 kHz) ===\n", (unsigned)bus_num);
    if (count == 0) {
        shell_puts(out_fn, ctx, "No responsive I2C slave devices detected on this bus.\n");
    } else {
        shell_printf(out_fn, ctx, "Found %u responsive slave device(s):\n", (unsigned)count);
        for (uint32_t i = 0; i < count; i++) {
            uint8_t addr = found[i];
            const char *desc = "Unknown I2C peripheral";
            if (addr == 0x15) desc = "RDA Bluetooth Baseband / Core (I2C 0x15)";
            else if (addr == 0x16) desc = "RDA Bluetooth RF Transceiver (I2C 0x16)";
            else if (addr == 0x11) desc = "RDA FM Tuner (RDA5802E / RDA5807)";
            else if (addr == 0x3C || addr == 0x3D) desc = "SSD1306 / SH1106 OLED Display";
            else if (addr == 0x68 || addr == 0x69) desc = "MPU6050 IMU / DS1307 RTC";
            else if (addr == 0x50 || addr == 0x57) desc = "24Cxx I2C EEPROM";
            shell_printf(out_fn, ctx, "  - 0x%02x (7-bit address 0x%02x, 8-bit write: 0x%02x) -> %s\n",
                         (unsigned)addr, (unsigned)addr, (unsigned)(addr << 1), desc);
        }
    }
#else
    shell_printf(out_fn, ctx, "=== I2C Bus %u Device Scan (Simulated @ 100 kHz) ===\n", (unsigned)bus_num);
    if (bus_num == 1) {
        shell_puts(out_fn, ctx, "Found 2 responsive slave device(s):\n");
        shell_puts(out_fn, ctx, "  - 0x15 (7-bit address 0x15, 8-bit write: 0x2A) -> RDA Bluetooth Baseband / Core (I2C 0x15)\n");
        shell_puts(out_fn, ctx, "  - 0x16 (7-bit address 0x16, 8-bit write: 0x2C) -> RDA Bluetooth RF Transceiver (I2C 0x16)\n");
    } else {
        shell_puts(out_fn, ctx, "No responsive I2C slave devices detected on this bus.\n");
    }
#endif
}

static void cmd_ls(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    const char *path = (argc >= 2) ? argv[1] : "";
#if BOARD_HAS_FATFS
    extern bool veebha_sd_ensure_mounted(void);
    if (!veebha_sd_ensure_mounted()) {
        shell_puts(out_fn, ctx, "ERR SD card mount failed\n");
        return;
    }
    DIR dir;
    FILINFO fno;
    FRESULT res = f_opendir(&dir, path);
    if (res != FR_OK) {
        shell_printf(out_fn, ctx, "ERR f_opendir('%s') failed: %d\n", path, (int)res);
        return;
    }
    shell_printf(out_fn, ctx, "Directory of '%s':\n", path[0] ? path : "/");
    uint32_t file_count = 0;
    uint32_t dir_count = 0;
    uint32_t total_bytes = 0;
    char batch[512];
    size_t blen = 0;

    for (;;) {
        res = f_readdir(&dir, &fno);
        if (res != FR_OK || fno.fname[0] == 0) break;
        char line[192];
        int n;
        if (fno.fattrib & AM_DIR) {
            n = snprintf(line, sizeof(line), "  <DIR>          %-32s\n", fno.fname);
            dir_count++;
        } else {
            n = snprintf(line, sizeof(line), "  %10u B   %-32s\n", (unsigned)fno.fsize, fno.fname);
            file_count++;
            total_bytes += (uint32_t)fno.fsize;
        }
        if (n > 0) {
            size_t ln = (size_t)n;
            if (ln >= sizeof(line)) ln = sizeof(line) - 1;
            if (blen + ln > sizeof(batch)) {
                if (blen > 0) out_fn((const uint8_t *)batch, blen, ctx);
                blen = 0;
            }
            if (ln > sizeof(batch)) {
                out_fn((const uint8_t *)line, ln, ctx);
            } else {
                memcpy(batch + blen, line, ln);
                blen += ln;
            }
        }
    }
    if (blen > 0) out_fn((const uint8_t *)batch, blen, ctx);
    f_closedir(&dir);
    shell_printf(out_fn, ctx, "%u file(s) (%u bytes), %u dir(s)\n",
                 (unsigned)file_count, (unsigned)total_bytes, (unsigned)dir_count);
#else
    const char *dpath = path[0] ? path : ".";
    DIR *d = opendir(dpath);
    if (!d) {
        shell_printf(out_fn, ctx, "ERR opendir('%s') failed\n", dpath);
        return;
    }
    shell_printf(out_fn, ctx, "Directory of '%s':\n", dpath);
    struct dirent *de;
    uint32_t file_count = 0, dir_count = 0, total_bytes = 0;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char full[512];
        snprintf(full, sizeof(full), "%s/%s", dpath, de->d_name);
        struct stat st;
        if (stat(full, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                shell_printf(out_fn, ctx, "  <DIR>          %-32s\n", de->d_name);
                dir_count++;
            } else {
                shell_printf(out_fn, ctx, "  %10u B   %-32s\n", (unsigned)st.st_size, de->d_name);
                file_count++;
                total_bytes += (uint32_t)st.st_size;
            }
        }
    }
    closedir(d);
    shell_printf(out_fn, ctx, "%u file(s) (%u bytes), %u dir(s)\n",
                 (unsigned)file_count, (unsigned)total_bytes, (unsigned)dir_count);
#endif
}

static void cmd_cat(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    if (argc < 2) {
        shell_puts(out_fn, ctx, "usage: cat <path> [max_bytes]\n");
        return;
    }
    const char *path = argv[1];
    uint32_t max_bytes = 1024;
    if (argc >= 3) {
        parse_u32(argv[2], &max_bytes);
        if (max_bytes > 8192) max_bytes = 8192;
    }
#if BOARD_HAS_FATFS
    extern bool veebha_sd_ensure_mounted(void);
    if (!veebha_sd_ensure_mounted()) {
        shell_puts(out_fn, ctx, "ERR SD card mount failed\n");
        return;
    }
    FIL fil;
    FRESULT fr = f_open(&fil, path, FA_READ);
    if (fr != FR_OK) {
        shell_printf(out_fn, ctx, "ERR failed to open '%s': %d\n", path, (int)fr);
        return;
    }
    static uint8_t s_cat_buf[256];
    UINT total_read = 0;
    while (total_read < max_bytes) {
        UINT to_read = (UINT)(max_bytes - total_read);
        if (to_read > sizeof(s_cat_buf)) to_read = sizeof(s_cat_buf);
        UINT br = 0;
        fr = f_read(&fil, s_cat_buf, to_read, &br);
        if (fr != FR_OK || br == 0) break;
        out_fn(s_cat_buf, br, ctx);
        total_read += br;
    }
    f_close(&fil);
    shell_printf(out_fn, ctx, "\n[EOF %s: %u bytes read]\n", path, (unsigned)total_read);
#else
    FILE *f = fopen(path, "rb");
    if (!f) {
        shell_printf(out_fn, ctx, "ERR failed to open '%s'\n", path);
        return;
    }
    uint8_t buf[256];
    uint32_t total = 0;
    while (total < max_bytes) {
        size_t to_read = max_bytes - total;
        if (to_read > sizeof(buf)) to_read = sizeof(buf);
        size_t n = fread(buf, 1, to_read, f);
        if (n == 0) break;
        out_fn(buf, n, ctx);
        total += (uint32_t)n;
    }
    fclose(f);
    shell_printf(out_fn, ctx, "\n[EOF %s: %u bytes read]\n", path, (unsigned)total);
#endif
}

static void cmd_df(veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_FATFS
    DWORD fre_clust = 0;
    FATFS *fs = NULL;
    FRESULT res = f_getfree("", &fre_clust, &fs);
    if (res != FR_OK || !fs) {
        shell_printf(out_fn, ctx, "ERR f_getfree failed: %d\n", (int)res);
        return;
    }
    DWORD tot_sect = (fs->n_fatent - 2) * fs->csize;
    DWORD fre_sect = fre_clust * fs->csize;
    uint32_t total_mb = (uint32_t)(tot_sect / 2048);
    uint32_t free_mb  = (uint32_t)(fre_sect / 2048);
    uint32_t used_mb  = (total_mb > free_mb) ? (total_mb - free_mb) : 0;
    uint32_t pct = (total_mb > 0) ? (used_mb * 100 / total_mb) : 0;

    shell_puts(out_fn, ctx, "Filesystem        Total       Used       Free  Use%  Mounted on\n");
    shell_printf(out_fn, ctx, "FatFs (SD)   %6u MB  %6u MB  %6u MB  %3u%%  /\n",
                 (unsigned)total_mb, (unsigned)used_mb, (unsigned)free_mb, (unsigned)pct);
#else
    shell_puts(out_fn, ctx, "Filesystem        Total       Used       Free  Use%  Mounted on\n");
    shell_puts(out_fn, ctx, "Simulated SD 15193 MB   1240 MB  13953 MB    8%  /\n");
#endif
}

static void cmd_mkdir(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    if (argc < 2) {
        shell_puts(out_fn, ctx, "usage: mkdir <path>\n");
        return;
    }
    const char *path = argv[1];
#if BOARD_HAS_FATFS
    extern bool veebha_sd_ensure_mounted(void);
    if (!veebha_sd_ensure_mounted()) {
        shell_puts(out_fn, ctx, "ERR SD card mount failed\n");
        return;
    }
    FRESULT fr = f_mkdir(path);
    if (fr == FR_OK) {
        shell_printf(out_fn, ctx, "OK created directory '%s'\n", path);
    } else {
        shell_printf(out_fn, ctx, "ERR f_mkdir('%s') failed: %d\n", path, (int)fr);
    }
#else
    (void)path;
    shell_puts(out_fn, ctx, "mkdir only on hardware\n");
#endif
}

static void cmd_rm(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    if (argc < 2) {
        shell_puts(out_fn, ctx, "usage: rm <path>\n");
        return;
    }
    const char *path = argv[1];
#if BOARD_HAS_FATFS
    extern bool veebha_sd_ensure_mounted(void);
    if (!veebha_sd_ensure_mounted()) {
        shell_puts(out_fn, ctx, "ERR SD card mount failed\n");
        return;
    }
    FRESULT fr = f_unlink(path);
    if (fr == FR_OK) {
        shell_printf(out_fn, ctx, "OK removed '%s'\n", path);
    } else {
        shell_printf(out_fn, ctx, "ERR f_unlink('%s') failed: %d\n", path, (int)fr);
    }
#else
    (void)path;
    shell_puts(out_fn, ctx, "rm only on hardware\n");
#endif
}

#if BOARD_HAS_FATFS
static FIL s_put_fil;
static uint32_t s_put_total = 0;
static uint32_t s_put_remaining = 0;
static uint32_t s_put_crc = 0;
static uint32_t s_put_last_ms = 0;
static uint8_t s_put_buf[2048];
static uint16_t s_put_buf_len = 0;
static bool s_put_active = false;

static void cmd_put(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    if (argc < 3) {
        shell_puts(out_fn, ctx, "usage: put <path> <size_in_bytes>\n");
        return;
    }
    const char *path = argv[1];
    uint32_t size = 0;
    if (!parse_u32(argv[2], &size) || size == 0) {
        shell_puts(out_fn, ctx, "ERR invalid size\n");
        return;
    }
    extern bool veebha_sd_ensure_mounted(void);
    if (!veebha_sd_ensure_mounted()) {
        shell_puts(out_fn, ctx, "ERR SD card mount failed\n");
        return;
    }
    if (s_put_active) {
        f_close(&s_put_fil);
        s_put_active = false;
    }
    FRESULT fr = f_open(&s_put_fil, path, FA_CREATE_ALWAYS | FA_WRITE);
    if (fr != FR_OK) {
        shell_printf(out_fn, ctx, "ERR f_open('%s') failed: %d\n", path, (int)fr);
        return;
    }
    s_put_total = size;
    s_put_remaining = size;
    s_put_crc = 0;
    s_put_buf_len = 0;
    s_put_active = true;
    s_put_last_ms = shell_ticks_ms();

    shell_printf(out_fn, ctx, "READY %u\n", (unsigned)size);
}
#else
static void cmd_put(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    (void)argc; (void)argv;
    shell_puts(out_fn, ctx, "ERR put only available on physical hardware\n");
}
#endif

static void cmd_lcd(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_SHELL_HW_DEBUG
    if (argc >= 2 && !(str_eq_nocase(argv[1], "prof") || str_eq_nocase(argv[1], "profile"))) {
        if (str_eq_nocase(argv[1], "ac") && argc >= 3) {
            uint32_t v = 0;
            if (!parse_u32(argv[2], &v) || v > 0xFFFFu) {
                shell_puts(out_fn, ctx, "usage: lcd ac <0xHEX>\n");
                return;
            }
            lcd_ili9225g_set_ac_mode((uint16_t)v);
            shell_printf(out_fn, ctx, "OK LCD reg 0x0002 (AC driving)=0x%04x\n", (unsigned)v);
            return;
        }
        if (str_eq_nocase(argv[1], "osc") && argc >= 3) {
            uint32_t v = 0;
            if (!parse_u32(argv[2], &v) || v > 0xFFFFu) {
                shell_puts(out_fn, ctx, "usage: lcd osc <0xHEX>\n");
                return;
            }
            lcd_ili9225g_set_osc((uint16_t)v);
            shell_printf(out_fn, ctx, "OK LCD reg 0x000F (OSC)=0x%04x\n", (unsigned)v);
            return;
        }
        if (str_eq_nocase(argv[1], "vcom") && argc >= 3) {
            uint32_t v = 0;
            if (!parse_u32(argv[2], &v) || v > 0xFFFFu) {
                shell_puts(out_fn, ctx, "usage: lcd vcom <0xHEX>\n");
                return;
            }
            lcd_ili9225g_set_vcom((uint16_t)v);
            shell_printf(out_fn, ctx, "OK LCD reg 0x0014 (VCOM)=0x%04x\n", (unsigned)v);
            return;
        }
        if (str_eq_nocase(argv[1], "reg") && argc >= 4) {
            uint32_t r = 0, v = 0;
            if (!parse_u32(argv[2], &r) || !parse_u32(argv[3], &v) || r > 0xFFFFu || v > 0xFFFFu) {
                shell_puts(out_fn, ctx, "usage: lcd reg <0xREG> <0xVAL>\n");
                return;
            }
            lcd_ili9225g_write_reg((uint16_t)r, (uint16_t)v);
            shell_printf(out_fn, ctx, "OK LCD reg[0x%04x]=0x%04x\n", (unsigned)r, (unsigned)v);
            return;
        }

        const char *sp = (str_eq_nocase(argv[1], "speed") && argc >= 3) ? argv[2] : argv[1];
        bool ok = false;
        uint32_t raw = 0;
        if (str_eq_nocase(sp, "max"))             ok = hal_GoudaSetSpeed(HAL_GOUDA_SPEED_MAX);
        else if (str_eq_nocase(sp, "fast"))       ok = hal_GoudaSetSpeed(HAL_GOUDA_SPEED_FAST);
        else if (str_eq_nocase(sp, "balanced"))   ok = hal_GoudaSetSpeed(HAL_GOUDA_SPEED_BALANCED);
        else if (str_eq_nocase(sp, "safe"))       ok = hal_GoudaSetSpeed(HAL_GOUDA_SPEED_SAFE);
        else if (str_eq_nocase(sp, "overclock") || str_eq_nocase(sp, "turbo"))
                                                  ok = hal_GoudaSetSpeed(HAL_GOUDA_SPEED_OVERCLOCK);
        else if (str_eq_nocase(sp, "ultra"))      ok = hal_GoudaSetTimingRaw(GOUDA_MAKE_TIMING(1, 0, 3, 3));
        else if (parse_u32(sp, &raw))             ok = hal_GoudaSetTimingRaw(raw);
        else {
            shell_puts(out_fn, ctx,
                       "usage: gouda <max|fast|balanced|safe|overclock|ultra|0xTIMING>\n"
                       "       lcd [prof [N] | speed <...> | ac <hex> | osc <hex> | vcom <hex> | reg <r> <v>]\n");
            return;
        }
        if (!ok) {
            shell_puts(out_fn, ctx, "ERR invalid GOUDA timing (HW requires pwh > tas + tah)\n");
            return;
        }
        uint32_t t = hal_GoudaGetTimingRaw();
        uint32_t khz = hal_GoudaGetWriteFreqKHz();
        shell_printf(out_fn, ctx,
                     "OK GOUDA speed=%s timing=0x%08x (tas=%u tah=%u pwl=%u pwh=%u) write~%u.%02u MHz\n",
                     hal_GoudaGetSpeedName(hal_GoudaGetSpeed()), (unsigned)t,
                     (unsigned)(t & 7u), (unsigned)((t >> 4) & 7u),
                     (unsigned)((t >> 8) & 0x3Fu), (unsigned)((t >> 16) & 0x3Fu),
                     (unsigned)(khz / 1000u), (unsigned)((khz % 1000u) / 10u));
        return;
    }

    if (argc >= 2 && (str_eq_nocase(argv[1], "prof") || str_eq_nocase(argv[1], "profile"))) {
        uint32_t n = 50;
        if (argc >= 3) {
            if (!parse_u32(argv[2], &n) || n == 0) n = 50;
            if (n > 200) n = 200;
        }
        if (!hal_GoudaWaitIdle(50)) {
            shell_puts(out_fn, ctx, "ERR GOUDA busy, cannot profile lcd_fb safely\n");
            return;
        }
        memset(&g_veebha_draw_prof, 0, sizeof(g_veebha_draw_prof));
        g_veebha_draw_prof.enabled = true;
        for (uint32_t i = 0; i < n; i++) {
            ui_redraw();
            ui_run_frame();
        }
        g_veebha_draw_prof.enabled = false;

        veebha_draw_prof_t p = g_veebha_draw_prof;
        uint32_t fr = p.frames ? p.frames : 1;
        uint32_t tot = p.ui_total_ticks ? p.ui_total_ticks : 1;
        uint32_t prim_ticks = p.text_ticks + p.icon_ticks + p.round_ticks + p.fill_ticks + p.other_gfx_ticks;
        uint32_t non_gfx_ticks = (p.ui_total_ticks > prim_ticks) ? (p.ui_total_ticks - prim_ticks) : 0;

        #define PROF_US_AVG(t) ((unsigned)(((uint64_t)(t) * 1000000u) / (16384u * (uint64_t)fr)))
        #define PROF_PCT10(t)  ((unsigned)(((uint64_t)(t) * 1000u) / (uint64_t)tot))

        screen_t *top = ui_top();
        shell_printf(out_fn, ctx,
                     "=== ui_draw Aggregated Profile (%u frames, screen=\"%s\") ===\n"
                     "Total ui_draw : %u us/frame (%u ticks total)\n"
                     "-- High-Level Sections --\n"
                     "  bg_clear    : %5u us/f (%2u.%u%%) [%u ticks]\n"
                     "  screen_draw : %5u us/f (%2u.%u%%) [%u ticks]\n"
                     "  bars_draw   : %5u us/f (%2u.%u%%) [%u ticks]\n"
                     "  status_hw   : %5u us/f (%2u.%u%%) [%u ticks]\n"
                     "  status_draw : %5u us/f (%2u.%u%%) [%u ticks]\n",
                     (unsigned)fr, (top && top->title) ? top->title : "(Home)",
                     PROF_US_AVG(p.ui_total_ticks), (unsigned)p.ui_total_ticks,
                     PROF_US_AVG(p.bg_clear_ticks), PROF_PCT10(p.bg_clear_ticks)/10, PROF_PCT10(p.bg_clear_ticks)%10, (unsigned)p.bg_clear_ticks,
                     PROF_US_AVG(p.screen_draw_ticks), PROF_PCT10(p.screen_draw_ticks)/10, PROF_PCT10(p.screen_draw_ticks)%10, (unsigned)p.screen_draw_ticks,
                     PROF_US_AVG(p.bars_ticks), PROF_PCT10(p.bars_ticks)/10, PROF_PCT10(p.bars_ticks)%10, (unsigned)p.bars_ticks,
                     PROF_US_AVG(p.status_hw_ticks), PROF_PCT10(p.status_hw_ticks)/10, PROF_PCT10(p.status_hw_ticks)%10, (unsigned)p.status_hw_ticks,
                     PROF_US_AVG(p.status_draw_ticks), PROF_PCT10(p.status_draw_ticks)/10, PROF_PCT10(p.status_draw_ticks)%10, (unsigned)p.status_draw_ticks);

        shell_printf(out_fn, ctx,
                     "-- Exclusive GFX Primitives --\n"
                     "  gfx_text    : %5u us/f (%2u.%u%%) [%u ticks, %u calls/f]\n"
                     "  gfx_round   : %5u us/f (%2u.%u%%) [%u ticks, %u calls/f]\n"
                     "  gfx_icon    : %5u us/f (%2u.%u%%) [%u ticks, %u calls/f]\n"
                     "  gfx_fill*   : %5u us/f (%2u.%u%%) [%u ticks, %u calls/f]\n"
                     "  other_gfx   : %5u us/f (%2u.%u%%) [%u ticks, %u calls/f]\n"
                     "  non_gfx_cpu : %5u us/f (%2u.%u%%) [%u ticks]\n",
                     PROF_US_AVG(p.text_ticks), PROF_PCT10(p.text_ticks)/10, PROF_PCT10(p.text_ticks)%10, (unsigned)p.text_ticks, (unsigned)(p.text_calls / fr),
                     PROF_US_AVG(p.round_ticks), PROF_PCT10(p.round_ticks)/10, PROF_PCT10(p.round_ticks)%10, (unsigned)p.round_ticks, (unsigned)(p.round_calls / fr),
                     PROF_US_AVG(p.icon_ticks), PROF_PCT10(p.icon_ticks)/10, PROF_PCT10(p.icon_ticks)%10, (unsigned)p.icon_ticks, (unsigned)(p.icon_calls / fr),
                     PROF_US_AVG(p.fill_ticks), PROF_PCT10(p.fill_ticks)/10, PROF_PCT10(p.fill_ticks)%10, (unsigned)p.fill_ticks, (unsigned)(p.fill_calls / fr),
                     PROF_US_AVG(p.other_gfx_ticks), PROF_PCT10(p.other_gfx_ticks)/10, PROF_PCT10(p.other_gfx_ticks)%10, (unsigned)p.other_gfx_ticks, (unsigned)(p.other_gfx_calls / fr),
                     PROF_US_AVG(non_gfx_ticks), PROF_PCT10(non_gfx_ticks)/10, PROF_PCT10(non_gfx_ticks)%10, (unsigned)non_gfx_ticks);

        #undef PROF_US_AVG
        #undef PROF_PCT10
        return;
    }

    uint16_t tun_id = 0, r02 = 0, r0f = 0, r14 = 0;
    lcd_ili9225g_get_tuning(&tun_id, &r02, &r0f, &r14);
    uint16_t chip_id = tun_id;
    bool active = hal_GoudaIsActive();
    uint32_t frame_us = sys_frame_us();
    uint32_t fps = sys_fps();
    uint32_t ui_draw_us = 0, set_win_us = 0, blit_us = 0, total_us = 0;
    uint32_t cache_flush_us = 0, dma_us = 0;
    uint32_t t = hal_GoudaGetTimingRaw();
    uint32_t wkhz = hal_GoudaGetWriteFreqKHz();
    extern void veebha_gfx_get_profile(uint32_t *, uint32_t *, uint32_t *, uint32_t *);
    veebha_gfx_get_profile(&ui_draw_us, &set_win_us, &blit_us, &total_us);
    hal_GoudaGetProfile(&cache_flush_us, &dma_us);

    shell_puts(out_fn, ctx, "=== GOUDA 2D Engine & LCD Display Controller ===\n");
    shell_printf(out_fn, ctx,
                 "Controller ID: 0x%04x (%s, init=0x%04x)\n"
                 "Resolution   : 176 x 220 pixels (RGB565 16-bpp)\n"
                 "Framebuffer  : @ %p (%u bytes)\n"
                 "GOUDA Speed  : %s (~%u.%02u MHz strobe @ sys=%u MHz)\n"
                 "GOUDA State  : %s (Timing=0x%08x [tas=%u tah=%u pwl=%u pwh=%u], Ctrl=0x%08x)\n"
                 "Panel Tuning : reg02(AC)=0x%04x reg0F(OSC)=0x%04x reg14(VCOM)=0x%04x\n"
                 "Frame Render : %u us EMA (%u fps)\n"
                 "Last Frame   : %u us total | ui_draw=%u us | set_window=%u us | blit=%u us (wb_drain=%u us, gouda_dma=%u us)\n"
                 "Backlight    : %u / 255\n",
                 (unsigned)chip_id,
                 (chip_id == 0x9225 || chip_id == 0x9226) ? "ILI9225G / ILI9226 (176x220)" : "Unknown LCD Controller",
                 (unsigned)tun_id,
                 (void *)lcd_fb, (unsigned)(LCD_WIDTH * LCD_HEIGHT * 2),
                 hal_GoudaGetSpeedName(hal_GoudaGetSpeed()),
                 (unsigned)(wkhz / 1000u), (unsigned)((wkhz % 1000u) / 10u),
                 (unsigned)(hal_SysGetCpuFreqHwHz() / 1000000u),
                 active ? "BUSY (Blit in progress)" : "IDLE",
                 (unsigned)t, (unsigned)(t & 7u), (unsigned)((t >> 4) & 7u),
                 (unsigned)((t >> 8) & 0x3Fu), (unsigned)((t >> 16) & 0x3Fu),
                 (unsigned)hwp_gouda->gd_lcd_ctrl,
                 (unsigned)r02, (unsigned)r0f, (unsigned)r14,
                 (unsigned)frame_us, (unsigned)fps,
                 (unsigned)total_us, (unsigned)ui_draw_us, (unsigned)set_win_us,
                 (unsigned)blit_us, (unsigned)cache_flush_us, (unsigned)dma_us,
                 (unsigned)hal_BacklightGetLevel());
#else
    (void)argc; (void)argv;
    shell_puts(out_fn, ctx,
        "=== GOUDA 2D Engine & LCD Display Controller (Simulated) ===\n"
        "Controller ID: 0x9225 (ILI9225G / ILI9225B)\n"
        "Resolution   : 176 x 220 pixels (RGB565 16-bpp)\n"
        "Framebuffer  : @ %p (77440 bytes)\n"
        "GOUDA State  : IDLE\n"
        "Frame Render : 16666 us (60 fps)\n"
        "Backlight    : 255 / 255\n");
#endif
}

static void cmd_dma(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_SHELL_HW_DEBUG
    bool is_bench = (argc >= 1 && str_eq_nocase(argv[0], "dmabench")) ||
                    (argc >= 2 && str_eq_nocase(argv[1], "bench"));
    if (is_bench) {
        uint32_t kb = 32;
        int kb_arg = str_eq_nocase(argv[0], "dmabench") ? 1 : 2;
        if (argc > kb_arg) {
            if (!parse_u32(argv[kb_arg], &kb) || kb < 4u || kb > 128u) {
                shell_puts(out_fn, ctx, "usage: dma bench [4..128 KB]\n");
                return;
            }
        }
        uint32_t sz = kb * 1024u;
        uint8_t *src = (uint8_t *)pvPortMalloc(sz + 32u);
        uint8_t *dst = (uint8_t *)pvPortMalloc(sz + 32u);
        if (!src || !dst) {
            if (src) vPortFree(src);
            if (dst) vPortFree(dst);
            shell_puts(out_fn, ctx, "ERR malloc failed\n");
            return;
        }
        uintptr_t src_a = ((uintptr_t)src + 31u) & ~(uintptr_t)31u;
        uintptr_t dst_a = ((uintptr_t)dst + 31u) & ~(uintptr_t)31u;
        volatile uint32_t *s32 = (volatile uint32_t *)src_a;
        volatile uint32_t *d32 = (volatile uint32_t *)dst_a;
        const uint32_t reps = 8u;
        uint32_t words = sz / 4u;
        for (uint32_t i = 0; i < words; i++) {
            s32[i] = 0xA5005A00u ^ (i * 0x01010101u);
            d32[i] = 0;
        }

        uint32_t t0 = timer_get_ticks();
        for (uint32_t r = 0; r < reps; r++) {
            for (uint32_t i = 0; i < words; i++) d32[i] = s32[i];
        }
        uint32_t cpu_cp_dt = timer_get_ticks() - t0;
        uint32_t cpu_cp_us = (uint32_t)(((uint64_t)cpu_cp_dt * 1000000u) / (16384u * reps));

        for (uint32_t i = 0; i < words; i++) d32[i] = 0;
        bool cp_ok = true;
        t0 = timer_get_ticks();
        for (uint32_t r = 0; r < reps; r++) {
            if (!hal_DmaTryMemcpyHw((void *)dst_a, (const void *)src_a, sz)) { cp_ok = false; break; }
        }
        uint32_t dma_cp_dt = timer_get_ticks() - t0;
        uint32_t dma_cp_us = (uint32_t)(((uint64_t)dma_cp_dt * 1000000u) / (16384u * reps));

        uint32_t cp_errs = 0;
        for (uint32_t i = 0; i < words; i++) {
            if (d32[i] != s32[i]) cp_errs++;
        }

        t0 = timer_get_ticks();
        for (uint32_t r = 0; r < reps; r++) {
            for (uint32_t i = 0; i < words; i++) d32[i] = 0x5A5AA5A5u;
        }
        uint32_t cpu_fill_dt = timer_get_ticks() - t0;
        uint32_t cpu_fill_us = (uint32_t)(((uint64_t)cpu_fill_dt * 1000000u) / (16384u * reps));

        bool fill_ok = true;
        t0 = timer_get_ticks();
        for (uint32_t r = 0; r < reps; r++) {
            if (!hal_DmaTryMemset32Hw((void *)dst_a, 0x12345678u, sz)) { fill_ok = false; break; }
        }
        uint32_t dma_fill_dt = timer_get_ticks() - t0;
        uint32_t dma_fill_us = (uint32_t)(((uint64_t)dma_fill_dt * 1000000u) / (16384u * reps));

        uint32_t fill_errs = 0;
        for (uint32_t i = 0; i < words; i++) {
            if (d32[i] != 0x12345678u) fill_errs++;
        }

        vPortFree(src);
        vPortFree(dst);
        shell_printf(out_fn, ctx,
                     "DMA Bench (%u KB x%u aligned PSRAM):\n"
                     "  Copy: CPU=%u us | HW DMA=%u us (%s, errs=%u)\n"
                     "  Fill: CPU=%u us | HW DMA=%u us (%s, errs=%u)\n",
                     (unsigned)kb, (unsigned)reps,
                     (unsigned)cpu_cp_us, (unsigned)dma_cp_us, cp_ok ? "OK" : "FAIL", (unsigned)cp_errs,
                     (unsigned)cpu_fill_us, (unsigned)dma_fill_us, fill_ok ? "OK" : "FAIL", (unsigned)fill_errs);
        return;
    }
    if (argc >= 2 && str_eq_nocase(argv[1], "fbtest")) {
        /* Isolate DMA vs GOUDA: fill lcd_fb pattern via HW DMA and verify KSEG0 vs KSEG1 */
        uint32_t words = (LCD_WIDTH * LCD_HEIGHT * 2u) / 4u;
        uint32_t pat = 0x18C32946u;
        hal_GoudaWaitIdle(50);
        bool ok = hal_DmaTryMemset32Hw(lcd_fb, pat, words * 4u);
        volatile uint32_t *cached = (volatile uint32_t *)lcd_fb;
        volatile uint32_t *uncached = (volatile uint32_t *)((uintptr_t)lcd_fb | 0x20000000u);
        uint32_t cerr = 0, uerr = 0;
        for (uint32_t i = 0; i < words; i++) {
            if (cached[i] != pat) cerr++;
            if (uncached[i] != pat) uerr++;
        }
        ui_redraw();
        shell_printf(out_fn, ctx, "DMA FB integrity test (%u bytes @ %p): hw=%s kseg0_errs=%u kseg1_errs=%u\n",
                     (unsigned)(words * 4u), (void *)lcd_fb, ok ? "OK" : "FAIL", (unsigned)cerr, (unsigned)uerr);
        return;
    }
    if (argc >= 2 && str_eq_nocase(argv[1], "auto") && argc >= 3) {
        uint32_t en = 0;
        if (!parse_u32(argv[2], &en)) {
            shell_puts(out_fn, ctx, "usage: dma auto <0|1>\n");
            return;
        }
        hal_DmaSetAutoEnabled(en != 0);
        shell_printf(out_fn, ctx, "OK dma auto_offload=%s\n", hal_DmaIsAutoEnabled() ? "ON" : "OFF");
        return;
    }
    if (argc >= 2 && str_eq_nocase(argv[1], "reset")) {
        hal_DmaResetStats();
        shell_puts(out_fn, ctx, "OK DMA stats reset\n");
        return;
    }

    hal_dma_stats_t st;
    hal_DmaGetStats(&st);
    shell_printf(out_fn, ctx,
                 "=== System HW DMA (0x01A08000) ===\n"
                 "State       : %s (auto_offload=%s)\n"
                 "Memcpy      : %u calls, %u KB total (last=%u us)\n"
                 "Memset32    : %u calls, %u KB total (last=%u us)\n"
                 "Fallbacks   : %u\n",
                 st.initialized ? "READY" : "UNINIT",
                 st.auto_enabled ? "ON" : "OFF",
                 (unsigned)st.copy_calls, (unsigned)(st.copy_bytes / 1024u), (unsigned)st.last_copy_us,
                 (unsigned)st.fill_calls, (unsigned)(st.fill_bytes / 1024u), (unsigned)st.last_fill_us,
                 (unsigned)st.fallbacks);
#else
    (void)argc; (void)argv;
    shell_puts(out_fn, ctx, "dma: n/a on simulator\n");
#endif
}

static void cmd_vocclk(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_SHELL_HW_DEBUG
    if (argc >= 2) {
        uint32_t mhz = 0;
        if (!parse_u32(argv[1], &mhz) || !hal_VocSetFreq(mhz)) {
            shell_puts(out_fn, ctx, "usage: vocclk [26|39|52|78|104|156|208|250|312]\n");
            return;
        }
        shell_printf(out_fn, ctx, "OK VoC clock=%u MHz\n", (unsigned)(hal_VocGetFreqHz() / 1000000u));
        return;
    }
    shell_printf(out_fn, ctx, "VoC DSP Clock: %u MHz\n", (unsigned)(hal_VocGetFreqHz() / 1000000u));
#else
    (void)argc; (void)argv;
    shell_puts(out_fn, ctx, "vocclk: n/a on simulator\n");
#endif
}

static void cmd_keypad(veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_HAL_KEYPAD_MATRIX
    UINT32 low = 0, high = 0;
    UINT8 pwr = 0;
    keypad_scan(&low, &high, &pwr);
    shell_puts(out_fn, ctx, "=== Hardware 5x5 Keypad Matrix Status ===\n");
    shell_printf(out_fn, ctx,
                 "Matrix Low   : 0x%08x\n"
                 "Matrix High  : 0x%08x\n"
                 "Power Key    : %s\n"
                 "Any Pressed  : %s\n"
                 "Last Key     : %s (code: %d)\n"
                 "IRQs Fired   : %u\n"
                 "Press Events : %u\n",
                 (unsigned)low, (unsigned)high,
                 pwr ? "PRESSED" : "RELEASED",
                 keypad_is_any_pressed() ? "YES" : "NO",
                 keypad_get_last_key_name(), (int)keypad_get_last_key(),
                 (unsigned)keypad_get_irq_count(),
                 (unsigned)keypad_get_press_count());
#else
    shell_puts(out_fn, ctx,
        "=== Hardware 5x5 Keypad Matrix Status (Simulated) ===\n"
        "Matrix Low   : 0x00000000\n"
        "Matrix High  : 0x00000000\n"
        "Power Key    : RELEASED\n"
        "Any Pressed  : NO\n"
        "Last Key     : none (code: -1)\n"
        "IRQs Fired   : 0\n"
        "Press Events : 0\n");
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

    if (argc < 2 || str_eq_nocase(argv[1], "list")) {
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

    if (str_eq_nocase(argv[1], "ram") || str_eq_nocase(argv[1], "mem")) {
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

    if (str_eq_nocase(argv[1], "info")) {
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

    if (str_eq_nocase(argv[1], "run") || str_eq_nocase(argv[1], "start")) {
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

    if (str_eq_nocase(argv[1], "stop")) {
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

    if (str_eq_nocase(argv[1], "uninstall") || str_eq_nocase(argv[1], "remove")) {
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

    if (str_eq_nocase(argv[1], "load") || str_eq_nocase(argv[1], "chunk")) {
        if (argc >= 4 && (str_eq_nocase(argv[2], "chunk") || str_eq_nocase(argv[2], "write"))) {
            /* app load chunk <offset> <hex_data> */
            uint32_t offset = 0;
            if (!parse_u32(argv[3], &offset) || offset >= sizeof(s_staging_buf)) {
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
        } else if (argc >= 3 && (str_eq_nocase(argv[2], "finish") || str_eq_nocase(argv[2], "commit") || str_eq_nocase(argv[2], "install"))) {
            /* app load finish [size] */
            uint32_t req_size = (uint32_t)s_staging_len;
            if (argc >= 4) {
                parse_u32(argv[3], &req_size);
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
        } else if (argc >= 3 && str_eq_nocase(argv[2], "clear")) {
            s_staging_len = 0;
            shell_puts(out_fn, ctx, "OK staging buffer cleared\n");
            return;
        }
        shell_puts(out_fn, ctx, "usage: app load [chunk <offset> <hex> | finish [size] | clear]\n");
        return;
    }

    if (str_eq_nocase(argv[1], "gui")) {
        veebha_app_mgr_gui_open();
        ui_run_frame();
        shell_puts(out_fn, ctx, "OK opened App Manager GUI\n");
        return;
    }

    if (str_eq_nocase(argv[1], "install")) {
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

/* ---- Main Shell Command Dispatcher -------------------------------------- */

#if BOARD_HAS_SHELL_KLOAD && BOARD_HAS_SHELL_HW_DEBUG
static uint8_t *s_kload_ptr = NULL;
static uint32_t s_kload_remaining = 0;
static uint32_t s_kload_total = 0;
static uint32_t s_kload_crc = 0;
static uint32_t s_kload_last_ms = 0;
extern uint8_t kexec_trampoline_start[];
extern uint8_t kexec_trampoline_end[];

uint32_t veebha_kload_staged_size(void)
{
    return (s_kload_remaining == 0) ? s_kload_total : 0;
}
#endif

bool veebha_shell_is_kload_active(void)
{
#if BOARD_HAS_SHELL_KLOAD && BOARD_HAS_SHELL_HW_DEBUG
    return (s_kload_remaining > 0);
#else
    return false;
#endif
}

static void cmd_j2me(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    extern void veebha_app_j2me_get_stats(char *buf, size_t cap);
    extern void veebha_app_j2me_force_exit(void);
    if (argc >= 2 && str_eq_nocase(argv[1], "stop")) {
        veebha_app_j2me_force_exit();
        shell_puts(out_fn, ctx, "OK stopped\n");
        return;
    }
    char info[640];
    veebha_app_j2me_get_stats(info, sizeof(info));
    shell_puts(out_fn, ctx, info);
}

static void cmd_kload(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_SHELL_KLOAD && BOARD_HAS_SHELL_HW_DEBUG
    if (argc < 2) {
        shell_puts(out_fn, ctx, "Usage: kload <size_in_bytes>\n");
        return;
    }
    uint32_t size = 0;
    if (argc != 2 || !parse_u32(argv[1], &size) || size == 0 ||
        (size & 3u) != 0 || size > (1536 * 1024)) {
        shell_puts(out_fn, ctx, "ERR size must be 4-byte aligned and <= 1536KB\n");
        return;
    }

    {
        extern bool veebha_app_j2me_is_active(void);
        extern void veebha_app_j2me_force_exit(void);
        if (veebha_app_j2me_is_active()) {
            veebha_app_j2me_force_exit();
        }
    }

    s_kload_ptr = (uint8_t *)0xA2680000;
    s_kload_total = size;
    s_kload_remaining = size;
    s_kload_crc = 0;
    s_kload_last_ms = timer_get_ms();

    shell_printf(out_fn, ctx, "READY %u\n", (unsigned)size);
#else
    (void)argc; (void)argv;
    shell_puts(out_fn, ctx, "ERR kload not supported on this target\n");
#endif
}

static void cmd_kexec(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_SHELL_KLOAD && BOARD_HAS_SHELL_HW_DEBUG
    uint32_t size = s_kload_total;
    if (argc >= 2) {
        if (argc != 2 || !parse_u32(argv[1], &size)) {
            shell_puts(out_fn, ctx, "Usage: kexec [size_in_bytes]\n");
            return;
        }
    }
    if (size == 0 || (size & 3u) != 0 || size > (1536 * 1024) ||
        s_kload_remaining != 0 || size != s_kload_total) {
        shell_puts(out_fn, ctx, "ERR no binary loaded or invalid size\n");
        return;
    }

    if (veebha_crc32_ieee(0, (const void *)0xA2680000, size) != s_kload_crc) {
        shell_puts(out_fn, ctx, "ERR staged image CRC mismatch in RAM\n");
        return;
    }

    uint32_t trampoline_bytes = (uint32_t)kexec_trampoline_end - (uint32_t)kexec_trampoline_start;
    uint32_t trampoline_words = (trampoline_bytes + 3u) / 4u;
    if (trampoline_words == 0 || trampoline_words > 64u) {
        shell_puts(out_fn, ctx, "ERR invalid ISRAM relocator size\n");
        return;
    }

    shell_printf(out_fn, ctx, "OK booting %u bytes from 0xA2680000 to 0x82000280...\n", (unsigned)size);
    timer_delay_ms(50);

    // 1. Stop RTOS services, audio, SD card, watchdog & USB worker BEFORE disabling interrupts
    //    (hal_UsbClose via usb_cdc_prepare_reboot avoids post-portDISABLE_INTERRUPTS() FreeRTOS calls!)
    hal_WdtStop();
    audio_player_stop();
    mcd_Close();
    usb_cdc_prepare_reboot();

    // 2. Freeze FreeRTOS scheduler & disable CPU/system interrupts
    vTaskSuspendAll();
    extern volatile uint32_t g_freertos_scheduler_started;
    g_freertos_scheduler_started = 0;
    portDISABLE_INTERRUPTS();
    hwp_sysIrq->Mask_Clear = 0xFFFFFFFFu;
    hwp_sysIrq->Pulse_Mask_Clr = 0xFFFFFFFFu;
    hwp_sysIrq->Pulse_Clear = 0xFFFFFFFFu;
    hwp_sysIrq->SC = 0;

    // 3. Quiesce ALL active AHB/BB DMA controllers & peripheral IRQs cleanly
    hal_GoudaWaitIdle(50);
    hwp_gouda->gd_command = 0;
    hwp_gouda->gd_eof_irq_mask = 0;
    hwp_gouda->gd_eof_irq = 1;
    hwp_camera->CTRL &= ~CAMERA_ENABLE;

    hwp_dma->control = DMA_STOP_TRANSFER | DMA_INT_DONE_CLEAR;
    for (volatile uint32_t i = 0; i < 100000u && (hwp_dma->status & DMA_ENABLE); i++) {}
    hwp_dma->control = DMA_INT_DONE_CLEAR;

    hal_AifStopDma();
    hwp_bbIfc->ch[0].control = BB_IFC_DISABLE;
    hwp_bbIfc->ch[1].control = BB_IFC_DISABLE;
    for (int i = 0; i < SYS_IFC_STD_CHAN_NB; i++) {
        hwp_sysIfc->std_ch[i].control = SYS_IFC_DISABLE;
    }
    if (hal_VocStateActive()) {
        hal_VocClose();
    }
    hwp_keypad->KP_IRQ_MASK = 0;
    hwp_keypad->KP_IRQ_CLR = KEYPAD_KP_IRQ_CLR;
    hwp_timer->OSTimer_Ctrl = 0;
    hwp_timer->WDTimer_Ctrl = TIMER_STOP;
    hwp_timer->WDTimer_LoadVal = 0;
    hwp_timer->Timer_Irq_Mask_Clr = 0xFFFFFFFFu;
    hwp_timer->Timer_Irq_Clr = 0xFFFFFFFFu;

    // 4. Reset non-CPU, non-memory-bridge peripherals so new firmware starts from clean HW state
    {
        uint32_t sys_rst = SYS_CTRL_SET_RST_DMA | SYS_CTRL_SET_RST_GOUDA |
                           SYS_CTRL_SET_RST_KEYPAD | SYS_CTRL_SET_RST_PWM |
                           SYS_CTRL_SET_RST_UART | SYS_CTRL_SET_RST_UART2 |
                           SYS_CTRL_SET_RST_SPI1 | SYS_CTRL_SET_RST_SPI2 |
                           SYS_CTRL_SET_RST_SPI3 | SYS_CTRL_SET_RST_I2C |
                           SYS_CTRL_SET_RST_I2C2 | SYS_CTRL_SET_RST_I2C3 |
                           SYS_CTRL_SET_RST_GPADC | SYS_CTRL_SET_RST_SDMMC |
                           SYS_CTRL_SET_RST_CAMERA;
        uint32_t bb_rst  = SYS_CTRL_SET_RST_VOC | SYS_CTRL_SET_RST_AIF |
                           SYS_CTRL_SET_RST_IFC2 | SYS_CTRL_SET_RST_BB_IFC |
                           SYS_CTRL_SET_RST_SDMMC2;
        hwp_sysCtrl->REG_DBG = SYS_CTRL_PROTECT_UNLOCK;
        hwp_sysCtrl->Sys_Rst_Set = sys_rst;
        hwp_sysCtrl->BB_Rst_Set  = bb_rst;
        (void)hwp_sysCtrl->Sys_Rst_Set;
        hwp_sysCtrl->Sys_Rst_Clr = sys_rst;
        hwp_sysCtrl->BB_Rst_Clr  = bb_rst;
        hwp_sysCtrl->REG_DBG = SYS_CTRL_PROTECT_LOCK;
    }

    // 5. Drain write buffers & flush L1 caches AFTER all DMAs/peripherals are halted
    extern void mips_write_buffer_drain(void);
    extern void mips_cache_flush(void);
    mips_write_buffer_drain();
    mips_cache_flush();

    // 6. Copy the position-independent relocator into uncached ISRAM (0xA1C0C000) and execute
    volatile uint32_t *isram_dst = (volatile uint32_t *)0xA1C0C000;
    const volatile uint32_t *code_src = (const volatile uint32_t *)kexec_trampoline_start;
    for (uint32_t i = 0; i < trampoline_words; i++) {
        isram_dst[i] = code_src[i];
    }
    (void)isram_dst[0];
    __asm__ volatile("" ::: "memory");

    typedef void (*isram_trampoline_t)(uint32_t, uint32_t, uint32_t, uint32_t);
    isram_trampoline_t run_trampoline = (isram_trampoline_t)0xA1C0C000;
    uint32_t words = (size + 3) / 4;
    run_trampoline(0xA2680000, 0xA2000280, words, 0x82000280);
#else
    (void)argc; (void)argv;
    shell_puts(out_fn, ctx, "ERR kexec not supported on this target\n");
#endif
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
static void cmd_hwprobe_w(int argc, char **argv, veebha_shell_out_fn o, void *c) { (void)argc; (void)argv; cmd_hwprobe(o, c); }
static void cmd_bench_w(int argc, char **argv, veebha_shell_out_fn o, void *c) { (void)argc; (void)argv; cmd_bench(o, c); }
#if BOARD_HAS_HAL_SYS_STATS && defined(VEEBHA_POWER_DIAG)
static void cmd_powerdiag_w(int argc, char **argv, veebha_shell_out_fn o, void *c) { (void)argc; (void)argv; cmd_powerdiag(o, c); }
#endif
static void cmd_top_w(int argc, char **argv, veebha_shell_out_fn o, void *c) { (void)argc; (void)argv; cmd_top(o, c); }
static void cmd_bat_w(int argc, char **argv, veebha_shell_out_fn o, void *c) { (void)argc; (void)argv; cmd_bat(o, c); }
static void cmd_tasks_w(int argc, char **argv, veebha_shell_out_fn o, void *c) { (void)argc; (void)argv; cmd_tasks(o, c); }
static void cmd_sdinfo_w(int argc, char **argv, veebha_shell_out_fn o, void *c) { (void)argc; (void)argv; cmd_sdinfo(o, c); }
static void cmd_flash_w(int argc, char **argv, veebha_shell_out_fn o, void *c) { (void)argc; (void)argv; cmd_flash(o, c); }
static void cmd_df_w(int argc, char **argv, veebha_shell_out_fn o, void *c) { (void)argc; (void)argv; cmd_df(o, c); }
static void cmd_keypad_w(int argc, char **argv, veebha_shell_out_fn o, void *c) { (void)argc; (void)argv; cmd_keypad(o, c); }
static void cmd_voc_w(int argc, char **argv, veebha_shell_out_fn o, void *c) { (void)argc; (void)argv; cmd_voc(o, c); }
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
    { { "peek", NULL, NULL, NULL },                  cmd_peek,        false },
    { { "poke", NULL, NULL, NULL },                  cmd_poke,        false },
    { { "hd", "hexdump", NULL, NULL },               cmd_hexdump,     false },
    { { "dump", "mdump", "dumpmem", NULL },          cmd_dump,        false },
    { { "ps", "info", "sys", NULL },                 cmd_ps_w,        false },
    { { "open", NULL, NULL, NULL },                  cmd_open,        false },
    { { "j2me", "java", NULL, NULL },                cmd_j2me,        false },
    { { "app", "vapp", NULL, NULL },                 cmd_app,         false },
    { { "close", NULL, NULL, NULL },                 cmd_close_w,     false },
    { { "torch", NULL, NULL, NULL },                 cmd_torch,       false },
    { { "charge", "chg", NULL, NULL },               cmd_charge,      false },
    { { "cam", "camera", NULL, NULL },               cmd_cam,         false },
    { { "bl", "backlight", NULL, NULL },             cmd_backlight,   false },
    { { "freq", NULL, NULL, NULL },                  cmd_freq,        false },
    { { "memclk", NULL, NULL, NULL },                cmd_memclk,      false },
    { { "ebc", NULL, NULL, NULL },                   cmd_ebc,         false },
    { { "bench", NULL, NULL, NULL },                 cmd_bench_w,     false },
#if BOARD_HAS_HAL_SYS_STATS && defined(VEEBHA_POWER_DIAG)
    { { "powerdiag", NULL, NULL, NULL },             cmd_powerdiag_w, false },
#endif
    { { "hwprobe", NULL, NULL, NULL },               cmd_hwprobe_w,   false },
    { { "memprobe", NULL, NULL, NULL },              cmd_memprobe,    false },
    { { "top", NULL, NULL, NULL },                   cmd_top_w,       false },
    { { "idle", NULL, NULL, NULL },                  cmd_idle,        false },
    { { "pwr", "screen", NULL, NULL },               cmd_pwr,         false },
    { { "bat", "battery", NULL, NULL },              cmd_bat_w,       false },
    { { "tasks", "task", NULL, NULL },               cmd_tasks_w,     false },
    { { "gpadc", "adc", NULL, NULL },                cmd_gpadc,       false },
    { { "sdinfo", "sd", NULL, NULL },                cmd_sdinfo_w,    false },
    { { "flash", "sflash", NULL, NULL },             cmd_flash_w,     false },
    { { "i2c", "i2cscan", NULL, NULL },              cmd_i2cscan,     false },
    { { "ls", "dir", NULL, NULL },                   cmd_ls,          false },
    { { "cat", "type", NULL, NULL },                 cmd_cat,         false },
    { { "df", NULL, NULL, NULL },                    cmd_df_w,        false },
    { { "lcd", "gouda", NULL, NULL },                cmd_lcd,         false },
    { { "dma", "dmabench", NULL, NULL },             cmd_dma,         false },
    { { "vocclk", NULL, NULL, NULL },                cmd_vocclk,      false },
    { { "keypad", "kp", NULL, NULL },                cmd_keypad_w,    false },
    { { "voc", NULL, NULL, NULL },                   cmd_voc_w,       false },
    { { "rtc", "date", "time", "sync" },             cmd_rtc,         false },
    { { "timesync", NULL, NULL, NULL },              cmd_rtc,         false },
    { { "pmu", NULL, NULL, NULL },                   cmd_pmu,         false },
    { { "regs", NULL, NULL, NULL },                  cmd_regs,        false },
    { { "aud", "audio", NULL, NULL },                cmd_aud,         false },
    { { "fm", NULL, NULL, NULL },                    cmd_fm,          false },
    { { "bt", "bluetooth", NULL, NULL },             cmd_bt,          false },
    { { "mkdir", NULL, NULL, NULL },                 cmd_mkdir,       false },
    { { "rm", "del", NULL, NULL },                   cmd_rm,          false },
    { { "put", "upload", NULL, NULL },               cmd_put,         true  },
    { { "vib", NULL, NULL, NULL },                   cmd_vib,         false },
    { { "kpled", NULL, NULL, NULL },                 cmd_kpled,       false },
    { { "echo", NULL, NULL, NULL },                  cmd_echo_w,      false },
    { { "kload", "sysload", NULL, NULL },            cmd_kload,       true  },
    { { "kexec", "boot", "hotboot", NULL },          cmd_kexec,       true  },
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
            if (str_eq_nocase(cmd, s_builtin_cmds[i].names[n])) {
                s_builtin_cmds[i].fn(argc, argv, out_fn, ctx);
                if (!s_builtin_cmds[i].skip_prompt)
                    veebha_shell_prompt(out_fn, ctx);
                return;
            }
        }
    }
    for (int i = 0; i < s_ext_cmd_count; i++) {
        if (str_eq_nocase(cmd, s_ext_cmds[i].name)) {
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
#if BOARD_HAS_SHELL_KLOAD && BOARD_HAS_SHELL_HW_DEBUG
    if (s_kload_remaining > 0) {
        uint32_t now = timer_get_ms();
        if (s_kload_last_ms != 0 && (now - s_kload_last_ms) > 200 && (ch == 0x03 || ch == 0x1B)) {
            s_kload_remaining = 0;
            s_kload_last_ms = 0;
            s_line_len = 0;
            shell_puts(out_fn, ctx, "\nABORT kload cancelled by user\n");
            veebha_shell_prompt(out_fn, ctx);
            return;
        }
        if (s_kload_last_ms != 0 && (now - s_kload_last_ms) > 2000) {
            s_kload_remaining = 0;
            s_kload_last_ms = 0;
            s_line_len = 0;
            shell_puts(out_fn, ctx, "\nERR kload timeout (idle > 2s)\n");
            veebha_shell_prompt(out_fn, ctx);
            /* Continue processing ch as normal line byte below */
        } else {
            s_kload_last_ms = now;
            *s_kload_ptr++ = ch;
            s_kload_crc = veebha_crc32_ieee(s_kload_crc, &ch, 1);
            s_kload_remaining--;
            if (s_kload_remaining == 0) {
                s_kload_last_ms = 0;
                shell_printf(out_fn, ctx, "OK CRC %08x\n", (unsigned)s_kload_crc);
                veebha_shell_prompt(out_fn, ctx);
            }
            return;
        }
    }
    if (s_put_active) {
        uint32_t now = timer_get_ms();
        if (s_put_last_ms != 0 && (now - s_put_last_ms) > 200 && (ch == 0x03 || ch == 0x1B)) {
            s_put_active = false;
            s_put_remaining = 0;
            s_put_buf_len = 0;
            f_close(&s_put_fil);
            shell_puts(out_fn, ctx, "\nABORT put cancelled by user\n");
            veebha_shell_prompt(out_fn, ctx);
            return;
        }
        if (s_put_last_ms != 0 && (now - s_put_last_ms) > 5000) {
            s_put_active = false;
            s_put_remaining = 0;
            s_put_buf_len = 0;
            f_close(&s_put_fil);
            shell_puts(out_fn, ctx, "\nERR put timeout (idle > 5s)\n");
            veebha_shell_prompt(out_fn, ctx);
        } else {
            s_put_last_ms = now;
            s_put_buf[s_put_buf_len++] = ch;
            s_put_crc = veebha_crc32_ieee(s_put_crc, &ch, 1);
            s_put_remaining--;

            if (s_put_buf_len == sizeof(s_put_buf) || s_put_remaining == 0) {
                extern void hal_WdtPet(void);
                hal_WdtPet();
                UINT bw = 0;
                f_write(&s_put_fil, s_put_buf, s_put_buf_len, &bw);
                hal_WdtPet();
                s_put_buf_len = 0;
            }

            if (s_put_remaining == 0) {
                f_close(&s_put_fil);
                s_put_active = false;
                shell_printf(out_fn, ctx, "OK CRC %08x\n", (unsigned)s_put_crc);
                veebha_shell_prompt(out_fn, ctx);
            }
            return;
        }
    }
#endif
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
