/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Tools & Utility Application (Native Direct Framebuffer)
 * Calculator, Stopwatch, Flashlight Torch, and Unit Converter.
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_ui.h"
#include <stdio.h>

#if BOARD_HAS_HAL_TORCH
#include "hal_torch.h"
#endif

/* Forward declarations */
static screen_t s_tools_menu_screen;

/* ---- Simple Calculator --------------------------------------------------- */

static int32_t s_calc_val = 0;
static char s_calc_display[32] = "0";

static void calc_draw(screen_t *s)
{
    (void)s;
    /* Display Card */
    int y = UI_TOP + 8;
    int w = LCD_WIDTH - 2 * UI_PAD;
    gfx_round(UI_PAD, y, w, 44, UI_RADIUS, C_CARD);
    gfx_text_centered(y + 10, s_calc_display, C_TEXT, FONT_HUGE, 1);

    /* Instructions Card */
    y += 52;
    gfx_round(UI_PAD, y, w, UI_CONTENT_H - 68, UI_RADIUS, C_CARD);
    gfx_text(UI_PAD + 8, y + 8, "Keypad Input:", C_ACCENT, FONT_BODY, 1, 0);
    gfx_text(UI_PAD + 8, y + 26, "• 0-9: Enter digits", C_DIM, FONT_SMALL, 1, 0);
    gfx_text(UI_PAD + 8, y + 42, "• *: Multiply (x2)", C_DIM, FONT_SMALL, 1, 0);
    gfx_text(UI_PAD + 8, y + 58, "• #: Add (+10)", C_DIM, FONT_SMALL, 1, 0);
    gfx_text(UI_PAD + 8, y + 74, "• LSK: Clear (C)", C_DIM, FONT_SMALL, 1, 0);
}

static void calc_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (ev->code >= KEY_0 && ev->code <= KEY_9) {
        int d = ev->code - KEY_0;
        if (s_calc_val < 10000000) {
            s_calc_val = s_calc_val * 10 + d;
            snprintf(s_calc_display, sizeof(s_calc_display), "%d", s_calc_val);
            ui_redraw();
        }
    } else if (ev->code == KEY_STAR) {
        s_calc_val *= 2;
        snprintf(s_calc_display, sizeof(s_calc_display), "%d", s_calc_val);
        ui_redraw();
    } else if (ev->code == KEY_HASH) {
        s_calc_val += 10;
        snprintf(s_calc_display, sizeof(s_calc_display), "%d", s_calc_val);
        ui_redraw();
    } else if (ev->code == KEY_LSOFT) {
        s_calc_val = 0;
        snprintf(s_calc_display, sizeof(s_calc_display), "0");
        ui_redraw();
    } else if (ev->code == KEY_RSOFT) {
        ui_pop();
    }
}

static screen_t s_calc_screen = {
    .title  = "Calculator",
    .left   = "Clear",
    .center = "=",
    .right  = "Back",
    .draw   = calc_draw,
    .key    = calc_key
};

static void open_calculator(void)
{
    s_calc_val = 0;
    snprintf(s_calc_display, sizeof(s_calc_display), "0");
    ui_push(&s_calc_screen);
}

/* ---- Stopwatch ----------------------------------------------------------- */

static uint32_t s_sw_sec = 0;
static bool s_sw_running = false;
static screen_t s_sw_screen;

static void stopwatch_draw(screen_t *s)
{
    (void)s;
    char time_str[32];
    int min = s_sw_sec / 60;
    int sec = s_sw_sec % 60;
    snprintf(time_str, sizeof(time_str), "%02d:%02d", min, sec);

    int y = UI_TOP + 12;
    int w = LCD_WIDTH - 2 * UI_PAD;
    gfx_round(UI_PAD, y, w, 56, UI_RADIUS, C_CARD);
    gfx_text_centered(y + 14, time_str, C_TEXT, FONT_HUGE, 1);

    y += 66;
    gfx_round(UI_PAD, y, w, UI_CONTENT_H - 80, UI_RADIUS, C_CARD);
    gfx_icon(UI_PAD + 10, y + 10, &icon_clock, C_ACCENT);
    gfx_text(UI_PAD + 30, y + 8, s_sw_running ? "Status: Running" : "Status: Stopped",
             s_sw_running ? C_OK : C_DIM, FONT_BODY, 1, 0);
    gfx_text(UI_PAD + 10, y + 32, "Press Center to Start/Pause", C_DIM, FONT_SMALL, 1, 0);
    gfx_text(UI_PAD + 10, y + 48, "Press LSK to Reset to 00:00", C_DIM, FONT_SMALL, 1, 0);
}

static void stopwatch_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (ev->code == KEY_CENTER) {
        s_sw_running = !s_sw_running;
        s_sw_screen.center = s_sw_running ? "Pause" : "Start";
        ui_redraw();
    } else if (ev->code == KEY_LSOFT) {
        s_sw_sec = 0;
        s_sw_running = false;
        s_sw_screen.center = "Start";
        ui_redraw();
    } else if (ev->code == KEY_RSOFT) {
        ui_pop();
    }
}

static screen_t s_sw_screen = {
    .title   = "Stopwatch",
    .left    = "Reset",
    .center  = "Start",
    .right   = "Back",
    .draw    = stopwatch_draw,
    .key     = stopwatch_key,
    .tick_ms = 50
};

static void open_stopwatch(void)
{
    s_sw_sec = 0;
    s_sw_running = false;
    s_sw_screen.center = "Start";
    ui_push(&s_sw_screen);
}

extern void veebha_app_timer_open(void);

static void toggle_torch_tool(void)
{
#if BOARD_HAS_HAL_TORCH
    bool on = hal_TorchToggle();
    ui_toast(on ? "Torch LED: ON" : "Torch LED: OFF", 1500);
#else
    static bool s_sim_torch = false;
    s_sim_torch = !s_sim_torch;
    ui_toast(s_sim_torch ? "Torch Light: ON" : "Torch Light: OFF", 1500);
#endif
}

static void open_unit_converter(void)
{
    ui_message("Unit Converter",
               "1 km = 1000 m = 0.621 mi\n"
               "1 kg = 1000 g = 2.205 lb\n"
               "1 in = 25.4 mm");
}

/* ---- Tools Menu List ----------------------------------------------------- */

typedef struct {
    const char *name;
    const char *detail;
    const veebha_icon_t *icon;
    void (*open)(void);
} tool_item_t;

static const tool_item_t s_tools[] = {
    { "Graph View",     "Telemetry",    &icon_chart, veebha_app_graphs_open },
    { "System Monitor", "CPU & Mem",    &icon_cpu,   veebha_app_monitor_open },
    { "Calculator",     "Integer Math", &icon_calc,  open_calculator },
    { "Stopwatch",      "Elapsed",      &icon_clock, open_stopwatch },
    { "Timer",          "Countdown",    &icon_alarm, veebha_app_timer_open },
    { "Torch Light",    "LED Lamp",     &icon_torch, toggle_torch_tool },
    { "Unit Converter", "Length/Mass",  &icon_tools, open_unit_converter }
};

#define TOOLS_COUNT (sizeof(s_tools) / sizeof(s_tools[0]))

static void tools_item(void *ctx, int i, char *text, int tn, char *detail, int dn)
{
    (void)ctx;
    snprintf(text, (size_t)tn, "%s", s_tools[i].name);
    snprintf(detail, (size_t)dn, "%s", s_tools[i].detail);
}

static const veebha_icon_t *tools_icon(void *ctx, int i)
{
    (void)ctx;
    return s_tools[i].icon;
}

static list_t s_tools_list = {
    .count = TOOLS_COUNT,
    .item  = tools_item,
    .icon  = tools_icon
};

static void tools_enter(screen_t *s)
{
    (void)s;
    s_tools_list.sel = 0;
    s_tools_list.top = 0;
}

static void tools_draw(screen_t *s)
{
    (void)s;
    list_draw(&s_tools_list);
}

static void tools_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (list_key(&s_tools_list, ev))
        return;

    if (ev->code == KEY_CENTER || ev->code == KEY_LSOFT) {
        if (s_tools[s_tools_list.sel].open)
            s_tools[s_tools_list.sel].open();
        else
            ui_message(s_tools[s_tools_list.sel].name, "Tool active!");
    } else if (ev->code == KEY_RSOFT) {
        ui_pop();
    }
}

static screen_t s_tools_menu_screen = {
    .title  = "Tools",
    .left   = "Open",
    .center = "Select",
    .right  = "Back",
    .enter  = tools_enter,
    .draw   = tools_draw,
    .key    = tools_key
};

void veebha_app_tools_open(void)
{
    ui_push(&s_tools_menu_screen);
}
