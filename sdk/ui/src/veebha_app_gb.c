/*
 * VeebhaOS - Game Boy / Game Boy Color Emulator App (gnuboy)
 * Renders 160x144 RGB565 directly into VeebhaOS 176x220 framebuffer.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "veebha_ui.h"
#include "veebha_emu_rot.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#define GB_OUT_W 200
#define GB_OUT_H 162
#define GB_OX    ((EMU_LAND_W - GB_OUT_W) / 2)
#define GB_OY    0

#if BOARD_HAS_RTOS_TASKS
#include "FreeRTOS.h"
#include "task.h"
#endif

#ifdef VEEBHA_HAS_GNUBOY

#include "defs.h"
#include "fb.h"
#include "input.h"
#include "pcm.h"
#include "rc.h"
#include "sys.h"
#include "rtc.h"
#include "regs.h"
#include "hw.h"
#include "lcd.h"
#include "cpu.h"
#include "loader.h"
#include "emu.h"

struct fb fb;
struct pcm pcm;
rcvar_t vid_exports[] = { RCV_END };
rcvar_t joy_exports[] = { RCV_END };
rcvar_t pcm_exports[] = { RCV_END };
rcvar_t menu_exports[] = { RCV_END };

static volatile bool s_gb_running = false;
static volatile bool s_gb_quit = false;
static volatile bool s_gb_loaded = false;
static bool s_gb_exports_inited = false;
static volatile uint32_t s_gb_frames = 0;
static uint32_t s_gb_drawn_frame = 0;
static uint32_t s_gb_fps = 0;
static uint32_t s_gb_fps_last_frames = 0;
static uint32_t s_gb_fps_last_tick = 0;
static uint32_t s_gb_hud_div = 0;
static uint32_t s_gb_shell_pad = 0;
static uint32_t s_gb_shell_latch = 0;
static bool s_gb_bg_cleared = false;
static char s_gb_err[96] = {0};
static char s_gb_title[40] = "Game Boy";
static screen_t s_gb_screen;
#if BOARD_HAS_RTOS_TASKS
static TaskHandle_t s_gb_task = NULL;
static volatile bool s_gb_task_exited = false;
static StaticTask_t s_gb_tcb;
#define GB_STACK_WORDS 2048
#if BOARD_HAS_EMU_ISRAM_STACK && defined(BOARD_EMU_ISRAM_STACK_ADDR)
#define GB_ISRAM_STACK ((StackType_t *)BOARD_EMU_ISRAM_STACK_ADDR)
#else
static StackType_t s_gb_stack[GB_STACK_WORDS];
#define GB_ISRAM_STACK s_gb_stack
#endif
#endif

/* gnuboy sys.h / defs.h callbacks */
void vid_preinit(void) {}
void vid_init(void)
{
    int ox = (LCD_WIDTH - 160) / 2;
    int oy = 24;
    fb.w = 160;
    fb.h = 144;
    fb.pelsize = 2;
    fb.pitch = LCD_WIDTH * 2;
    fb.indexed = 0;
    fb.ptr = (byte *)(lcd_fb + oy * LCD_WIDTH + ox);
    fb.enabled = 1;
    fb.dirty = 0;
    fb.yuv = 0;
    /* RGB565 little-endian */
    fb.cc[0].r = 3; fb.cc[0].l = 11;
    fb.cc[1].r = 2; fb.cc[1].l = 5;
    fb.cc[2].r = 3; fb.cc[2].l = 0;
    fb.cc[3].r = 8; fb.cc[3].l = 0;
}
void vid_close(void) { fb.enabled = 0; }
void vid_begin(void) { fb.ptr = (byte *)(lcd_fb + 24 * LCD_WIDTH + (LCD_WIDTH - 160) / 2); }
void vid_end(void) {}
void vid_setpal(int i, int r, int g, int b) { (void)i; (void)r; (void)g; (void)b; }
void vid_settitle(char *title)
{
    if (title && title[0])
        snprintf(s_gb_title, sizeof(s_gb_title), "%.39s", title);
}

void pcm_init(void) { pcm.hz = 0; pcm.buf = NULL; pcm.len = 0; }
int  pcm_submit(void) { return 0; }
void pcm_close(void) {}
void pcm_pause(int dopause) { (void)dopause; }

void ev_poll(int wait) { (void)wait; }
void joy_init(void) {}
void joy_poll(void) {}
void joy_close(void) {}
void kb_init(void) {}
void kb_poll(void) {}
void kb_close(void) {}

void sys_checkdir(char *path, int wr) { (void)path; (void)wr; }
void sys_sleep(int us) { (void)us; }
void sys_sanitize(char *s) { (void)s; }
void sys_initpath(void) {}
void *sys_timer(void) { return NULL; }
int sys_elapsed(struct timeval *prev) { (void)prev; return 16743; }

void die(char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_gb_err, sizeof(s_gb_err), fmt ? fmt : "gnuboy error", ap);
    va_end(ap);
    s_gb_running = false;
}
void doevents(void) {}
void menu_enter(void) {}

void veebha_gb_scanline(int gb_y, const unsigned char *buf, const unsigned short *pal)
{
    if (!buf || !pal || (unsigned)gb_y >= 144u) return;
    int oy0 = (gb_y * GB_OUT_H) / 144;
    int oy1 = ((gb_y + 1) * GB_OUT_H) / 144;
    uint16_t *dst = veebha_emu_strip_row(GB_OY + oy0) + GB_OX;
    const unsigned char *s = buf;
    for (int x = 0; x < 160; x += 4, s += 4, dst += 5) {
        dst[0] = pal[s[0]];
        dst[1] = pal[s[1]];
        uint16_t p2 = pal[s[2]];
        dst[2] = p2;
        dst[3] = p2;
        dst[4] = pal[s[3]];
    }
    int ly = GB_OY + oy0;
    if ((ly & 7) == 7) {
        veebha_emu_strip_flush(ly & ~7, 8, GB_OX, GB_OX + GB_OUT_W);
    }
    if (oy1 > oy0 + 1) {
        int ly2 = ly + 1;
        memcpy(veebha_emu_strip_row(ly2) + GB_OX,
               veebha_emu_strip_row(ly) + GB_OX,
               GB_OUT_W * sizeof(uint16_t));
        if ((ly2 & 7) == 7) {
            veebha_emu_strip_flush(ly2 & ~7, 8, GB_OX, GB_OX + GB_OUT_W);
        }
    }
    if (gb_y == 143) {
        int end_y = GB_OY + GB_OUT_H;
        int rem = end_y & 7;
        if (rem) veebha_emu_strip_flush(end_y & ~7, rem, GB_OX, GB_OX + GB_OUT_W);
    }
}

static void gb_sync_keys(void)
{
    uint32_t pad = s_gb_shell_pad | s_gb_shell_latch | veebha_emu_poll_hw_keys();
    s_gb_shell_latch = 0;
    pad_set(PAD_A,      (pad & EMU_KEY_A) ? 1 : 0);
    pad_set(PAD_B,      (pad & EMU_KEY_B) ? 1 : 0);
    pad_set(PAD_SELECT, (pad & EMU_KEY_SELECT) ? 1 : 0);
    pad_set(PAD_START,  (pad & EMU_KEY_START) ? 1 : 0);
    pad_set(PAD_UP,     (pad & EMU_KEY_UP) ? 1 : 0);
    pad_set(PAD_DOWN,   (pad & EMU_KEY_DOWN) ? 1 : 0);
    pad_set(PAD_LEFT,   (pad & EMU_KEY_LEFT) ? 1 : 0);
    pad_set(PAD_RIGHT,  (pad & EMU_KEY_RIGHT) ? 1 : 0);
}

static void gb_draw(screen_t *s)
{
    (void)s;
    if (!s_gb_running) {
        gfx_round(UI_PAD, UI_TOP + 24, LCD_WIDTH - 2 * UI_PAD, 96, UI_RADIUS, C_CARD);
        gfx_text_centered(UI_TOP + 36, "Game Boy (gnuboy)", C_ACCENT, FONT_BODY, 1);
        if (s_gb_err[0]) {
            gfx_text_centered(UI_TOP + 62, s_gb_err, C_BAD, FONT_SMALL, 1);
        } else {
            gfx_text_centered(UI_TOP + 58, "Put .gb / .gbc ROMs", C_TEXT, FONT_SMALL, 1);
            gfx_text_centered(UI_TOP + 74, "on SD card and open", C_TEXT, FONT_SMALL, 1);
            gfx_text_centered(UI_TOP + 90, "from Files app!", C_OK, FONT_SMALL, 1);
        }
        return;
    }

    if (!s_gb_bg_cleared) {
        gfx_fill(0, 0, LCD_WIDTH, LCD_HEIGHT, C_BG);
        veebha_emu_text_ccw(92, GB_OUT_H + 3, "5:St 0:A OK:B RS:Exit", C_DIM);
        s_gb_bg_cleared = true;
        s_gb_hud_div = 0;
    }
    if (s_gb_hud_div == 0 || (s_gb_hud_div & 3u) == 0) {
        char hint[32];
        snprintf(hint, sizeof(hint), "%.10s %luF", s_gb_title, (unsigned long)s_gb_fps);
        veebha_emu_fill_ccw(0, GB_OUT_H + 1, 88, EMU_LAND_H - (GB_OUT_H + 1), C_BG);
        veebha_emu_text_ccw(4, GB_OUT_H + 3, hint, C_DIM);
    }
    s_gb_hud_div++;
}

#if BOARD_HAS_RTOS_TASKS
static void gb_task(void *arg)
{
    (void)arg;
    while (s_gb_running && !s_gb_quit) {
        gb_sync_keys();
        /* FrameSkip = 1: skip PPU scanline decoding on odd frames while preserving LY/STAT IRQs. */
        fb.enabled = ((s_gb_frames & 1u) == 0);
        cpu_emulate(2280);
        int guard = 0;
        while (R_LY > 0 && R_LY < 144 && (R_LCDC & 0x80) && s_gb_running && !s_gb_quit && ++guard < 1000)
            emu_step();
        rtc_tick();
        if (!(R_LCDC & 0x80))
            cpu_emulate(32832);
        guard = 0;
        while (R_LY > 0 && (R_LCDC & 0x80) && s_gb_running && !s_gb_quit && ++guard < 1000)
            emu_step();
        s_gb_frames++;
        if ((s_gb_frames & 7u) == 0) vTaskDelay(1);
    }
    if (s_gb_loaded) {
        s_gb_loaded = false;
        loader_unload();
    }
    s_gb_running = false;
    s_gb_task_exited = true;
    vTaskSuspend(NULL);
    for (;;) { vTaskDelay(10); }
}
#endif

static void gb_tick(screen_t *s)
{
    (void)s;
    if (!s_gb_running) return;
#if !BOARD_HAS_RTOS_TASKS
    gb_sync_keys();
    cpu_emulate(2280);
    while (R_LY > 0 && R_LY < 144 && s_gb_running)
        emu_step();
    rtc_tick();
    if (!(R_LCDC & 0x80))
        cpu_emulate(32832);
    while (R_LY > 0 && s_gb_running)
        emu_step();
    s_gb_frames++;
#else
    uint32_t now_tick = (uint32_t)xTaskGetTickCount();
    uint32_t dt = now_tick - s_gb_fps_last_tick;
    if (dt >= pdMS_TO_TICKS(1000)) {
        uint32_t df = s_gb_frames - s_gb_fps_last_frames;
        s_gb_fps = (df * pdMS_TO_TICKS(1000) + dt / 2) / dt;
        s_gb_fps_last_frames = s_gb_frames;
        s_gb_fps_last_tick = now_tick;
    }
#endif
    if (s_gb_frames != s_gb_drawn_frame) {
        s_gb_drawn_frame = s_gb_frames;
        ui_redraw();
    }
}

static void gb_leave(screen_t *s)
{
    (void)s;
    s_gb_quit = true;
    s_gb_running = false;
    s_gb_shell_pad = 0;
#if BOARD_HAS_RTOS_TASKS
    if (s_gb_task != NULL) {
        for (int i = 0; i < 500 && !s_gb_task_exited; i++) vTaskDelay(1);
        TaskHandle_t t = s_gb_task;
        s_gb_task = NULL;
        vTaskDelete(t);
    }
#endif
    if (s_gb_loaded) {
        s_gb_loaded = false;
        loader_unload();
    }
    ui_screen_mode(&s_gb_screen, 0);
}

static void gb_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (ev->down && ev->code == KEY_RSOFT) {
        ui_pop();
        return;
    }
    if (!s_gb_running) return;

    uint32_t bits = veebha_emu_key_bit(ev->code);
    if (bits) {
        if (ev->down) { s_gb_shell_pad |= bits; s_gb_shell_latch |= bits; }
        else          s_gb_shell_pad &= ~bits;
    }
}

void veebha_app_gb_open_file(const char *path)
{
#if BOARD_HAS_RTOS_TASKS
    if (s_gb_task != NULL) {
        s_gb_quit = true;
        for (int i = 0; i < 500 && !s_gb_task_exited; i++) vTaskDelay(1);
        TaskHandle_t t = s_gb_task;
        s_gb_task = NULL;
        vTaskDelete(t);
    }
    s_gb_task_exited = false;
#endif
    if (s_gb_loaded) {
        s_gb_loaded = false;
        loader_unload();
    }
    s_gb_running = false;
    s_gb_quit = false;
    s_gb_frames = 0;
    s_gb_drawn_frame = 0;
    s_gb_fps = 0;
    s_gb_fps_last_frames = 0;
#if BOARD_HAS_RTOS_TASKS
    s_gb_fps_last_tick = (uint32_t)xTaskGetTickCount();
#else
    s_gb_fps_last_tick = 0;
#endif
    s_gb_shell_pad = 0;
    s_gb_shell_latch = 0;
    s_gb_bg_cleared = false;
    s_gb_err[0] = '\0';
    memset(lcd_fb, 0, sizeof(lcd_fb));
    veebha_emu_strip_clear();
    snprintf(s_gb_title, sizeof(s_gb_title), "Game Boy");

    if (path && path[0]) {
#if BOARD_HAS_FATFS
        extern bool veebha_sd_ensure_mounted(void);
        veebha_sd_ensure_mounted();
#endif
        if (!s_gb_exports_inited) {
            init_exports();
            rc_command("set savedir 0:");
            s_gb_exports_inited = true;
        }
        vid_preinit();
        vid_init();
        pcm_init();
        char *rom_dup = strdup(path);
        if (rom_dup && loader_init(rom_dup) == 0) {
            s_gb_loaded = true;
            emu_reset();
            vid_begin();
            lcd_begin();
            s_gb_running = true;
#if BOARD_HAS_RTOS_TASKS
            s_gb_task = xTaskCreateStatic(gb_task, "GB", GB_STACK_WORDS, NULL, 2, GB_ISRAM_STACK, &s_gb_tcb);
            if (!s_gb_task) {
                s_gb_running = false;
                s_gb_loaded = false;
                loader_unload();
                snprintf(s_gb_err, sizeof(s_gb_err), "GB task creation failed");
            }
#endif
        } else {
            if (rom_dup) free(rom_dup);
            const char *err = loader_get_error();
            snprintf(s_gb_err, sizeof(s_gb_err), "%s", err ? err : "ROM load failed");
        }
    }

    s_gb_screen.title  = s_gb_title;
    s_gb_screen.left   = "B";
    s_gb_screen.center = "A";
    s_gb_screen.right  = "Exit";
    s_gb_screen.tick_ms = 16;
    s_gb_screen.draw   = gb_draw;
    s_gb_screen.key    = gb_key;
    s_gb_screen.tick   = gb_tick;
    s_gb_screen.leave  = gb_leave;
    ui_push(&s_gb_screen);
    ui_screen_mode(&s_gb_screen, (s_gb_running ? UI_MODE_FULL : 0u) | UI_MODE_RAW_KEYS | UI_MODE_AWAKE);
}

void veebha_app_gb_open(void)
{
    veebha_app_gb_open_file(NULL);
}

#else

void veebha_app_gb_open_file(const char *path)
{
    (void)path;
    ui_message("Game Boy", "gnuboy not compiled in this build.");
}

void veebha_app_gb_open(void)
{
    veebha_app_gb_open_file(NULL);
}

#endif
