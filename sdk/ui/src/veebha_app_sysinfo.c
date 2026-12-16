/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * System Information Screen (Native Direct Framebuffer)
 * Displays Silicon specs, Memory, Kernel and Hardware status.
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_ui.h"
#include "boards/board_info.h"
#include <stdio.h>

#if BOARD_HAS_HAL_PMD
#include "hal_pmd.h"
#endif
#if BOARD_HAS_HAL_TIMER
#include "timer.h"
#endif
#if BOARD_HAS_RTOS_TASKS
#include "FreeRTOS.h"
#include "task.h"
#endif

static screen_t s_sysinfo_screen;
#define SYSINFO_CARD_Y1 (UI_TOP + 6)
#define SYSINFO_CARD_Y2 (SYSINFO_CARD_Y1 + 46)
#define SYSINFO_CARD_Y3 (SYSINFO_CARD_Y2 + 58)
#define SYSINFO_CARD_H1 40
#define SYSINFO_CARD_H2 52
#define SYSINFO_CARD_H3 52

static void sysinfo_draw(screen_t *s)
{
    (void)s;
    int y = SYSINFO_CARD_Y1;
    int w = LCD_WIDTH - 2 * UI_PAD;
    const board_info_t *bi = board_get_info();
    char buf[48];

    /* Card 1: OS Version & Author */
    gfx_round(UI_PAD, y, w, SYSINFO_CARD_H1, UI_RADIUS, C_CARD);
    gfx_icon(UI_PAD + 6, y + 6, &icon_info, C_ACCENT);
    gfx_text(UI_PAD + 24, y + 6, "VeebhaOS v2.0", C_TEXT, FONT_LARGE, 1, 0);
    gfx_text(UI_PAD + 24, y + 22, "Author: Sachin Borkar", C_DIM, FONT_SMALL, 1, 0);

    /* Card 2: Silicon & Kernel */
    y = SYSINFO_CARD_Y2;
    gfx_round(UI_PAD, y, w, SYSINFO_CARD_H2, UI_RADIUS, C_CARD);
    gfx_icon(UI_PAD + 6, y + 6, &icon_cpu, C_ACCENT);
    gfx_text(UI_PAD + 24, y + 6, "Hardware & Kernel", C_TEXT, FONT_BODY, 1, 0);
    if (bi) {
        snprintf(buf, sizeof(buf), "%s %uMHz", bi->cpu_name, (unsigned)bi->cpu_clock_mhz);
        gfx_text(UI_PAD + 24, y + 20, buf, C_DIM, FONT_SMALL, 1, 0);
    }
#if BOARD_HAS_RTOS_TASKS && BOARD_HAS_HAL_TIMER
    snprintf(buf, sizeof(buf), "FreeRTOS | Up: %us", (unsigned)(timer_get_ms() / 1000));
    gfx_text(UI_PAD + 24, y + 33, buf, C_DIM, FONT_SMALL, 1, 0);
#else
    gfx_text(UI_PAD + 24, y + 33, bi ? bi->arch : "POSIX Standard", C_DIM, FONT_SMALL, 1, 0);
#endif

    /* Card 3: Power, Memory & Display */
    y = SYSINFO_CARD_Y3;
    gfx_round(UI_PAD, y, w, SYSINFO_CARD_H3, UI_RADIUS, C_CARD);
    gfx_icon(UI_PAD + 6, y + 6, &icon_chart, C_ACCENT);
#if BOARD_HAS_HAL_PMD && BOARD_HAS_RTOS_TASKS
    gfx_text(UI_PAD + 24, y + 6, "Power & Memory", C_TEXT, FONT_BODY, 1, 0);
    snprintf(buf, sizeof(buf), "Bat: %umV (%u%%) %s",
             (unsigned)hal_PmdGetBatteryMv(),
             (unsigned)hal_PmdGetBatteryPercent(),
             hal_PmdIsChargerPlugged() ? "CHG" : "BAT");
    gfx_text(UI_PAD + 24, y + 20, buf, C_OK, FONT_SMALL, 1, 0);
    snprintf(buf, sizeof(buf), "Free Heap: %u KB", (unsigned)(xPortGetFreeHeapSize() / 1024));
    gfx_text(UI_PAD + 24, y + 33, buf, C_DIM, FONT_SMALL, 1, 0);
#else
    gfx_text(UI_PAD + 24, y + 6, "Graphics & Memory", C_TEXT, FONT_BODY, 1, 0);
    snprintf(buf, sizeof(buf), "Resolution: %dx%d RGB565", LCD_WIDTH, LCD_HEIGHT);
    gfx_text(UI_PAD + 24, y + 20, buf, C_DIM, FONT_SMALL, 1, 0);
    gfx_text(UI_PAD + 24, y + 33, "Math: 100% Strict Zero-FPU", C_OK, FONT_SMALL, 1, 0);
#endif
}

#ifdef VEEBHA_SYSINFO_CLEAR_OPT
/* Draw owns these opaque card rectangles; preserve all AA edges. */
bool veebha_sysinfo_clear_viewport(screen_t *s)
{
    if (s != &s_sysinfo_screen || s->draw != sysinfo_draw || s->overlay ||
        UI_PAD < 0 || UI_PAD * 2 >= LCD_WIDTH || UI_RADIUS < 0 || UI_RADIUS > 12 ||
        UI_RADIUS * 2 >= SYSINFO_CARD_H1 || UI_RADIUS * 2 >= SYSINFO_CARD_H2 ||
        UI_RADIUS * 2 >= SYSINFO_CARD_H3 || UI_RADIUS * 2 >= LCD_WIDTH - 2 * UI_PAD ||
        UI_CONTENT_H <= 0)
        return false;
    const int y[] = {SYSINFO_CARD_Y1, SYSINFO_CARD_Y2, SYSINFO_CARD_Y3};
    const int h[] = {SYSINFO_CARD_H1, SYSINFO_CARD_H2, SYSINFO_CARD_H3};
    int cursor = UI_TOP;
    for (unsigned i = 0; i < sizeof(y) / sizeof(y[0]); ++i) {
        int top = y[i] + UI_RADIUS;
        int bottom = y[i] + h[i] - UI_RADIUS;
        if (top < UI_TOP) top = UI_TOP;
        if (bottom > UI_BOTTOM) bottom = UI_BOTTOM;
        if (bottom <= top || top < cursor) continue;
        gfx_fill(0, cursor, LCD_WIDTH, top - cursor, C_BG);
        gfx_fill(0, top, UI_PAD, bottom - top, C_BG);
        gfx_fill(LCD_WIDTH - UI_PAD, top, UI_PAD, bottom - top, C_BG);
        cursor = bottom;
    }
    gfx_fill(0, cursor, LCD_WIDTH, UI_BOTTOM - cursor, C_BG);
    return true;
}
#endif

static void sysinfo_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;
    if (ev->code == KEY_RSOFT || ev->code == KEY_CENTER) {
        ui_pop();
    }
}

static screen_t s_sysinfo_screen = {
    .title  = "System Info",
    .left   = NULL,
    .center = "OK",
    .right  = "Back",
    .draw   = sysinfo_draw,
    .key    = sysinfo_key
};

void veebha_app_sysinfo_open(void)
{
    ui_push(&s_sysinfo_screen);
}
