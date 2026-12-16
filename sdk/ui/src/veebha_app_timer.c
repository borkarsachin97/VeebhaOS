/*
 * VeebhaOS - Countdown Timer (Part 3 polish)
 *
 * Renders the timer inline on the Tools-callable screen and posts a real
 * notification into the veebha_notif ring buffer when it fires.
 * Uses UI tick_ms so it stays accurate without an RTOS dependency.
 *
 * SPDX-License-Identifier: MIT
 */
#include "veebha_ui.h"
#include "veebha_notif.h"
#include "sdk/include/veebha_hal.h"
#include <stdio.h>
#include <stdbool.h>

#define TIMER_PRESETS 5

static const int s_preset_s[TIMER_PRESETS] = { 60, 180, 300, 600, 1800 };
static const char *const s_preset_names[TIMER_PRESETS] = {
    "1 min", "3 min", "5 min", "10 min", "30 min"
};

static int  s_preset = 2;
static int  s_remaining_s = 300;
static bool s_running = false;
static bool s_has_fired = false;
static uint32_t s_last_tick_ms = 0;

void veebha_app_timer_open(void);

static screen_t s_timer_screen;
static void timer_tick(screen_t *s);

static void timer_reset(void)
{
    s_remaining_s = s_preset_s[s_preset];
    s_running = false;
    s_has_fired = false;
}

static void timer_draw(screen_t *s)
{
    (void)s;
    char buf[16];
    unsigned mm = (unsigned)(s_remaining_s / 60);
    unsigned ss = (unsigned)(s_remaining_s % 60);
    snprintf(buf, sizeof(buf), "%02u:%02u", mm, ss);

    gfx_text_centered(UI_TOP + 14, buf, s_has_fired ? C_BAD : C_TEXT, FONT_HUGE, 1);

    int w = LCD_WIDTH - 2 * UI_PAD;
    int done = s_preset_s[s_preset] - s_remaining_s;
    if (done < 0) done = 0;
    gfx_bar(UI_PAD + 10, UI_TOP + 56, w - 20, 6, done, s_preset_s[s_preset],
            s_running ? C_ACCENT : C_DIM);

    gfx_text_centered(UI_TOP + 72, s_has_fired ? "Time's up" :
                      (s_running ? "Running" : "Paused"),
                      s_has_fired ? C_BAD : (s_running ? C_OK : C_DIM), FONT_SMALL, 1);

    /* preset row */
    char pv[32];
    snprintf(pv, sizeof(pv), "Preset: %s", s_preset_names[s_preset]);
    gfx_text_centered(UI_TOP + 92, pv, C_TEXT, FONT_BODY, 1);
    gfx_text_centered(UI_TOP + 108, "Left/Right: preset", C_DIM, FONT_SMALL, 1);
}

static void timer_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;
    switch (ev->code) {
    case KEY_CENTER:
    case KEY_LSOFT:
        if (s_has_fired) {
            timer_reset();
        } else {
            s_running = !s_running;
            s_last_tick_ms = veebha_hal_uptime_ms();
        }
        break;
    case KEY_LEFT:
        if (!s_running) {
            s_preset = (s_preset + TIMER_PRESETS - 1) % TIMER_PRESETS;
            timer_reset();
        }
        break;
    case KEY_RIGHT:
        if (!s_running) {
            s_preset = (s_preset + 1) % TIMER_PRESETS;
            timer_reset();
        }
        break;
    case KEY_RSOFT:
        ui_pop();
        return;
    default:
        return;
    }
    ui_redraw();
}

static screen_t s_timer_screen = {
    .title   = "Timer",
    .left    = "Start",
    .center  = "Start",
    .right   = "Back",
    .draw    = timer_draw,
    .key     = timer_key,
    .tick    = timer_tick,
    .tick_ms = 200
};

/* Called from the UI tick path while the timer screen is visible. */
static void timer_tick(screen_t *s)
{
    (void)s;
    if (!s_running) return;
    uint32_t now = veebha_hal_uptime_ms();
    uint32_t dt = (now >= s_last_tick_ms) ? (now - s_last_tick_ms) : 0;
    if (dt < 1000u) return;
    uint32_t secs = dt / 1000u;
    s_last_tick_ms = now;

    if (secs >= (uint32_t)s_remaining_s) {
        s_remaining_s = 0;
        s_running = false;
        s_has_fired = true;
        s_timer_screen.left = "Reset";
        s_timer_screen.center = "Reset";
        veebha_notif_push("Timer finished", s_preset_names[s_preset],
                          &icon_alarm, C_WARN, veebha_app_timer_open);
        ui_toast("Timer finished", 2000);
    } else {
        s_remaining_s -= (int)secs;
    }
    ui_redraw();
}

void veebha_app_timer_open(void)
{
    if (s_remaining_s <= 0) timer_reset();
    s_timer_screen.left = s_has_fired ? "Reset" : "Start";
    s_timer_screen.center = s_has_fired ? "Reset" : (s_running ? "Pause" : "Start");
    ui_push(&s_timer_screen);
}
