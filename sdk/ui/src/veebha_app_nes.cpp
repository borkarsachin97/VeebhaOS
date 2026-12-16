/*
 * VeebhaOS - NES Console Emulator App (InfoNES)
 * Scales 256x240 RGB565 WorkFrame to 176x165 on VeebhaOS 176x220 LCD.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "veebha_ui.h"
#include "veebha_emu_rot.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#ifdef VEEBHA_HAS_INFONES

#include "InfoNES.h"
#include "InfoNES_System.h"
#include "InfoNES_pAPU.h"

#if BOARD_HAS_RTOS_TASKS || BOARD_HAS_FATFS
extern "C" {
#if BOARD_HAS_RTOS_TASKS
#include "FreeRTOS.h"
#include "task.h"
#endif
#if BOARD_HAS_FATFS
bool veebha_sd_ensure_mounted(void);
#endif
}
#endif

#define NES_OUT_W EMU_LAND_W
#define NES_OUT_H 164

WORD NesPalette[64] = {
    0x738e, 0x20d1, 0x0015, 0x4013, 0x880e, 0xa802, 0xa000, 0x7840,
    0x4140, 0x0200, 0x0280, 0x01c2, 0x19cb, 0x0000, 0x0000, 0x0000,
    0xbdd7, 0x039d, 0x21dd, 0x801e, 0xb817, 0xe00b, 0xd940, 0xca41,
    0x8b80, 0x0480, 0x0540, 0x0487, 0x0411, 0x0000, 0x0000, 0x0000,
    0xffdf, 0x3ddf, 0x5c9f, 0x445f, 0xf3df, 0xfb96, 0xfb8c, 0xfcc7,
    0xf5c7, 0x8682, 0x4ec9, 0x5fd3, 0x075b, 0x0000, 0x0000, 0x0000,
    0xffdf, 0xaf1f, 0xc69f, 0xd65f, 0xfe1f, 0xfe1b, 0xfdd6, 0xfed5,
    0xff14, 0xe7d4, 0xaf97, 0xb7d9, 0x9fde, 0x0000, 0x0000, 0x0000,
};

static uint8_t  s_x_map[NES_OUT_W];
static int16_t  s_y_map[NES_DISP_HEIGHT];
static bool     s_map_init = false;
static volatile bool s_nes_running = false;
static volatile bool s_nes_quit = false;
static volatile DWORD s_nes_pad1 = 0;
static volatile DWORD s_nes_pad1_latch = 0;
static volatile uint32_t s_nes_frames = 0;
static uint32_t s_nes_drawn_frame = 0;
static uint32_t s_nes_fps = 0;
static uint32_t s_nes_fps_last_frames = 0;
static uint32_t s_nes_fps_last_tick = 0;
static uint32_t s_nes_hud_div = 0;
static bool s_nes_bg_cleared = false;
static volatile uint32_t s_nes_lines = 0;
static char s_nes_err[96] = {0};
static screen_t s_nes_screen;
#if BOARD_HAS_RTOS_TASKS
static TaskHandle_t s_nes_task = NULL;
static StaticTask_t s_nes_tcb;
#define NES_STACK_WORDS 2048
#if BOARD_HAS_EMU_ISRAM_STACK && defined(BOARD_EMU_ISRAM_STACK_ADDR)
#define NES_ISRAM_STACK ((StackType_t *)BOARD_EMU_ISRAM_STACK_ADDR)
#else
static StackType_t s_nes_stack[NES_STACK_WORDS];
#define NES_ISRAM_STACK s_nes_stack
#endif
#endif

int InfoNES_Menu(void)
{
    return s_nes_quit ? -1 : 0;
}

int InfoNES_ReadRom(const char *pszFileName)
{
    FILE *fp = fopen(pszFileName, "rb");
    if (!fp) return -1;

    if (fread(&NesHeader, sizeof(NesHeader), 1, fp) != 1) {
        fclose(fp);
        return -1;
    }
    if (memcmp(NesHeader.byID, "NES\x1a", 4) != 0) {
        fclose(fp);
        return -1;
    }

    memset(SRAM, 0, SRAM_SIZE);
    if (NesHeader.byInfo1 & 4) {
        BYTE trainer[512];
        if (fread(trainer, 512, 1, fp) != 1) {
            fclose(fp);
            return -1;
        }
    }

    ROM = (BYTE *)malloc(NesHeader.byRomSize * 0x4000);
    if (!ROM) { fclose(fp); return -1; }
    if (fread(ROM, 0x4000, NesHeader.byRomSize, fp) != NesHeader.byRomSize) {
        free(ROM); ROM = NULL; fclose(fp); return -1;
    }

    if (NesHeader.byVRomSize > 0) {
        VROM = (BYTE *)malloc(NesHeader.byVRomSize * 0x2000);
        if (!VROM) { free(ROM); ROM = NULL; fclose(fp); return -1; }
        if (fread(VROM, 0x2000, NesHeader.byVRomSize, fp) != NesHeader.byVRomSize) {
            free(VROM); VROM = NULL; free(ROM); ROM = NULL; fclose(fp); return -1;
        }
    } else {
        VROM = NULL;
    }
    fclose(fp);
    return 0;
}

void InfoNES_ReleaseRom(void)
{
    if (ROM)  { free(ROM);  ROM = NULL; }
    if (VROM) { free(VROM); VROM = NULL; }
}

int InfoNES_IsScanlineVisible(int nLine)
{
    if ((unsigned)nLine >= (unsigned)NES_DISP_HEIGHT) return 0;
    return s_y_map[nLine] >= 0;
}

void InfoNES_LineDone(int nLine, WORD *pLine)
{
    s_nes_lines++;
    if (!pLine || (unsigned)nLine >= (unsigned)NES_DISP_HEIGHT) return;
    int oy = s_y_map[nLine];
    if (oy < 0) return;
    uint16_t *dst = veebha_emu_strip_row(oy);
    const uint8_t *xm = s_x_map;
    for (int x = 0; x < NES_OUT_W; x += 4, xm += 4, dst += 4) {
        dst[0] = pLine[xm[0]];
        dst[1] = pLine[xm[1]];
        dst[2] = pLine[xm[2]];
        dst[3] = pLine[xm[3]];
    }
    if ((oy & 7) == 7) {
        veebha_emu_strip_flush(oy & ~7, 8, 0, NES_OUT_W);
    } else if (oy == NES_OUT_H - 1) {
        int rem = NES_OUT_H & 7;
        if (rem) veebha_emu_strip_flush(NES_OUT_H & ~7, rem, 0, NES_OUT_W);
    }
}

void InfoNES_LoadFrame(void)
{
    s_nes_frames++;
#if BOARD_HAS_RTOS_TASKS
    if ((s_nes_frames & 7u) == 0) vTaskDelay(1);
#endif
}

void InfoNES_PadState(DWORD *pdwPad1, DWORD *pdwPad2, DWORD *pdwSystem)
{
    DWORD pad = s_nes_pad1 | s_nes_pad1_latch | veebha_emu_poll_hw_keys();
    s_nes_pad1_latch = 0;
    *pdwPad1 = pad;
    *pdwPad2 = 0;
    *pdwSystem = s_nes_quit ? PAD_SYS_QUIT : 0;
}

void *InfoNES_MemoryCopy(void *dest, const void *src, int count)
{
    return memcpy(dest, src, (size_t)count);
}

void *InfoNES_MemorySet(void *dest, int c, int count)
{
    return memset(dest, c, (size_t)count);
}

void InfoNES_DebugPrint(char *pszMsg) { (void)pszMsg; }

void InfoNES_Wait(void) {}

void InfoNES_SoundInit(void) {}
int  InfoNES_SoundOpen(int samples_per_sync, int sample_rate) { (void)samples_per_sync; (void)sample_rate; return 1; }
void InfoNES_SoundClose(void) {}
void InfoNES_SoundOutput(int samples, BYTE *wave1, BYTE *wave2, BYTE *wave3, BYTE *wave4, BYTE *wave5)
{
    (void)samples; (void)wave1; (void)wave2; (void)wave3; (void)wave4; (void)wave5;
}

void InfoNES_MessageBox(char *pszMsg, ...)
{
    va_list ap;
    va_start(ap, pszMsg);
    vsnprintf(s_nes_err, sizeof(s_nes_err), pszMsg ? pszMsg : "NES error", ap);
    va_end(ap);
}

#if BOARD_HAS_RTOS_TASKS
static void nes_task(void *arg)
{
    (void)arg;
    InfoNES_Cycle();
    InfoNES_ReleaseRom();
    s_nes_running = false;
    s_nes_task = NULL;
    vTaskDelete(NULL);
}
#endif

static void nes_draw(screen_t *s)
{
    (void)s;
    if (!s_nes_running) {
        gfx_round(UI_PAD, UI_TOP + 24, LCD_WIDTH - 2 * UI_PAD, 96, UI_RADIUS, C_CARD);
        gfx_text_centered(UI_TOP + 36, "NES Console (InfoNES)", C_ACCENT, FONT_BODY, 1);
        if (s_nes_err[0]) {
            gfx_text_centered(UI_TOP + 62, s_nes_err, C_BAD, FONT_SMALL, 1);
        } else {
            gfx_text_centered(UI_TOP + 58, "Put .nes ROMs (Mario)", C_TEXT, FONT_SMALL, 1);
            gfx_text_centered(UI_TOP + 74, "on SD card and open", C_TEXT, FONT_SMALL, 1);
            gfx_text_centered(UI_TOP + 90, "from Files app!", C_OK, FONT_SMALL, 1);
        }
        return;
    }

    if (!s_nes_bg_cleared) {
        gfx_fill(0, 0, LCD_WIDTH, LCD_HEIGHT, C_BG);
        veebha_emu_text_ccw(104, NES_OUT_H + 2, "5:St 0:A OK:B RS:Exit", C_DIM);
        s_nes_bg_cleared = true;
        s_nes_hud_div = 0;
    }
    if (s_nes_hud_div == 0 || (s_nes_hud_div & 3u) == 0) {
        char hint[32];
#if BOARD_HAS_EMU_PROFILE
        extern volatile uint32_t g_nes_prof_k_us, g_nes_prof_d_us, g_nes_prof_l_us, g_nes_prof_tot_us;
        snprintf(hint, sizeof(hint), "K%lu D%lu L%lu T%lu %luF",
                 (unsigned long)(g_nes_prof_k_us / 1000),
                 (unsigned long)(g_nes_prof_d_us / 1000),
                 (unsigned long)(g_nes_prof_l_us / 1000),
                 (unsigned long)(g_nes_prof_tot_us / 1000),
                 (unsigned long)s_nes_fps);
        if (g_nes_prof_tot_us == 0) s_nes_hud_div = 0;
        else s_nes_hud_div++;
#else
        snprintf(hint, sizeof(hint), "NES %luFPS", (unsigned long)s_nes_fps);
        s_nes_hud_div++;
#endif
        veebha_emu_fill_ccw(0, NES_OUT_H, 102, EMU_LAND_H - NES_OUT_H, C_BG);
        veebha_emu_text_ccw(4, NES_OUT_H + 2, hint, C_DIM);
    } else {
        s_nes_hud_div++;
    }
}

static void nes_tick(screen_t *s)
{
    (void)s;
    if (!s_nes_running) return;
#if BOARD_HAS_RTOS_TASKS
    uint32_t now_tick = (uint32_t)xTaskGetTickCount();
    uint32_t dt = now_tick - s_nes_fps_last_tick;
    if (dt >= pdMS_TO_TICKS(1000)) {
        uint32_t df = s_nes_frames - s_nes_fps_last_frames;
        s_nes_fps = (df * pdMS_TO_TICKS(1000) + dt / 2) / dt;
        s_nes_fps_last_frames = s_nes_frames;
        s_nes_fps_last_tick = now_tick;
    }
#endif
    if (s_nes_frames != s_nes_drawn_frame) {
        s_nes_drawn_frame = s_nes_frames;
        ui_redraw();
    }
}

static void nes_leave(screen_t *s)
{
    (void)s;
    s_nes_quit = true;
    s_nes_running = false;
#if BOARD_HAS_RTOS_TASKS
    for (int i = 0; i < 200 && s_nes_task != NULL; i++) vTaskDelay(1);
#endif
    ui_screen_mode(&s_nes_screen, 0);
}

static void nes_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (ev->down && ev->code == KEY_RSOFT) {
        ui_pop();
        return;
    }
    if (!s_nes_running) return;

    DWORD mask = veebha_emu_key_bit(ev->code);
    if (mask) {
        if (ev->down) { s_nes_pad1 |= mask; s_nes_pad1_latch |= mask; }
        else          s_nes_pad1 &= ~mask;
    }
}

extern "C" void veebha_app_nes_open_file(const char *path)
{
#if BOARD_HAS_RTOS_TASKS
    if (s_nes_task != NULL) {
        s_nes_quit = true;
        for (int i = 0; i < 50 && s_nes_task != NULL; i++) vTaskDelay(1);
    }
#endif
    s_nes_running = false;
    s_nes_quit = false;
    s_nes_pad1 = 0;
    s_nes_frames = 0;
    s_nes_drawn_frame = 0;
    s_nes_bg_cleared = false;
    s_nes_err[0] = '\0';
    memset(lcd_fb, 0, sizeof(lcd_fb));
    veebha_emu_strip_clear();
    if (!s_map_init) {
        for (int x = 0; x < NES_OUT_W; x++)
            s_x_map[x] = (uint8_t)((x * NES_DISP_WIDTH) / NES_OUT_W);
        for (int y = 0; y < NES_DISP_HEIGHT; y++) {
            int oy = (y * NES_OUT_H) / NES_DISP_HEIGHT;
            int next_oy = (y + 1 < NES_DISP_HEIGHT)
                              ? (((y + 1) * NES_OUT_H) / NES_DISP_HEIGHT)
                              : -1;
            s_y_map[y] = (oy != next_oy) ? (int16_t)oy : (int16_t)-1;
        }
        s_map_init = true;
    }

    if (path && path[0]) {
#if BOARD_HAS_FATFS
        veebha_sd_ensure_mounted();
#endif
        InfoNES_Init();
        if (InfoNES_Load(path) == 0) {
            APU_Mute = 1;
            FrameSkip = 1;
#if BOARD_HAS_RTOS_TASKS
            s_nes_running = true;
            s_nes_task = xTaskCreateStatic(nes_task, "NES", NES_STACK_WORDS, NULL, 2, NES_ISRAM_STACK, &s_nes_tcb);
#endif
        } else {
            snprintf(s_nes_err, sizeof(s_nes_err), "Invalid or missing .nes");
        }
    }

    s_nes_screen.title  = "NES Console";
    s_nes_screen.left   = "B";
    s_nes_screen.center = "A";
    s_nes_screen.right  = "Exit";
    s_nes_screen.tick_ms = 16;
    s_nes_screen.draw   = nes_draw;
    s_nes_screen.key    = nes_key;
    s_nes_screen.tick   = nes_tick;
    s_nes_screen.leave  = nes_leave;
    ui_push(&s_nes_screen);
    ui_screen_mode(&s_nes_screen, (s_nes_running ? UI_MODE_FULL : 0u) | UI_MODE_RAW_KEYS | UI_MODE_AWAKE);
}

extern "C" void veebha_app_nes_open(void)
{
    veebha_app_nes_open_file(NULL);
}

#else

extern "C" void veebha_app_nes_open_file(const char *path)
{
    (void)path;
    ui_message("NES Console", "InfoNES not compiled in this build.");
}

extern "C" void veebha_app_nes_open(void)
{
    veebha_app_nes_open_file(NULL);
}

#endif
