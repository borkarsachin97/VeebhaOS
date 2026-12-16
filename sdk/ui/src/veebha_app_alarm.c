/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Alarm Clock Application (Native Direct Framebuffer)
 * Multi-alarm manager, time picker, repeat schedule, and ringing alert.
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_ui.h"
#include "veebha_db.h"
#include "veebha_notif.h"
#include <stdio.h>
#include <time.h>
#if BOARD_HAS_HAL_CALENDAR
#include "hal_calendar.h"
#endif

#define MAX_ALARMS 5

typedef struct {
    int hour;       /* 0..23 */
    int minute;     /* 0..59 */
    bool enabled;
    const char *label;
    const char *days;
} alarm_entry_t;

static alarm_entry_t s_alarms[MAX_ALARMS] = {
    { 6,  30, true,  "Morning Wake",  "Mon-Fri" },
    { 7,  15, false, "Exercise",      "Daily" },
    { 8,  0,  true,  "Standup Call",  "Mon-Fri" },
    { 14, 0,  false, "Siesta",        "Weekends" },
    { 22, 30, true,  "Bedtime",       "Daily" },
};

/* ---- Persistence (KV store; autosaves via db_set_int) -------------------- */
static bool s_alarm_loaded = false;

static void alarm_load(void)
{
    if (s_alarm_loaded) return;
    s_alarm_loaded = true;
    char key[24];
    for (int i = 0; i < MAX_ALARMS; i++) {
        snprintf(key, sizeof(key), "alarm.%d.h", i);
        int h = db_get_int(key, s_alarms[i].hour);
        if (h < 0 || h > 23) h = s_alarms[i].hour;
        s_alarms[i].hour = h;

        snprintf(key, sizeof(key), "alarm.%d.m", i);
        int m = db_get_int(key, s_alarms[i].minute);
        if (m < 0 || m > 59) m = s_alarms[i].minute;
        s_alarms[i].minute = m;

        snprintf(key, sizeof(key), "alarm.%d.e", i);
        s_alarms[i].enabled = db_get_int(key, s_alarms[i].enabled ? 1 : 0) != 0;
    }
}

static void alarm_save(int i)
{
    if (i < 0 || i >= MAX_ALARMS) return;
    char key[24];
    snprintf(key, sizeof(key), "alarm.%d.h", i);
    db_set_int(key, s_alarms[i].hour);
    snprintf(key, sizeof(key), "alarm.%d.m", i);
    db_set_int(key, s_alarms[i].minute);
    snprintf(key, sizeof(key), "alarm.%d.e", i);
    db_set_int(key, s_alarms[i].enabled ? 1 : 0);
}

static screen_t s_alarm_screen;
static screen_t s_alarm_edit_screen;
static int s_edit_idx = 0;
static int s_edit_field = 0; /* 0: hour, 1: minute */
static int s_temp_h = 6;
static int s_temp_m = 30;

/* ---- Ring detection (posts a real notification once per due alarm) -------- */
static int s_last_ring_min = -1;   /* minute-of-day already handled */

static void alarm_ring_check(void)
{
    int now_min = -1;
#if BOARD_HAS_HAL_CALENDAR
    hal_calendar_time_t tm;
    if (!hal_CalendarGetTime(&tm)) return;
    now_min = (int)tm.hour * 60 + (int)tm.min;
#else
    time_t raw = time(NULL);
    struct tm *t = localtime(&raw);
    if (!t) return;
    now_min = t->tm_hour * 60 + t->tm_min;
#endif
    if (now_min == s_last_ring_min) return;      /* once per minute */

    for (int i = 0; i < MAX_ALARMS; i++) {
        if (!s_alarms[i].enabled) continue;
        if (s_alarms[i].hour * 60 + s_alarms[i].minute == now_min) {
            char desc[48];
            snprintf(desc, sizeof(desc), "%s (%s)", s_alarms[i].label, s_alarms[i].days);
            veebha_notif_push("Alarm ringing", desc, &icon_alarm, C_WARN,
                              veebha_app_alarm_open);
            ui_toast("Alarm ringing", 2000);
            s_last_ring_min = now_min;
            return;
        }
    }
    s_last_ring_min = now_min;
}

static void alarm_tick(screen_t *s)
{
    (void)s;
    alarm_ring_check();
}

/* ---- Edit Alarm Screen -------------------------------------------------- */

static void alarm_edit_draw(screen_t *s)
{
    (void)s;
    int y = UI_TOP + 30;
    gfx_text_centered(y, "Set Alarm Time", C_TEXT, FONT_BODY, 1);

    char hh[8], mm[8];
    snprintf(hh, sizeof(hh), "%02d", s_temp_h);
    snprintf(mm, sizeof(mm), "%02d", s_temp_m);

    int wh = gfx_text_width(hh, FONT_HUGE, 1);
    int wc = gfx_text_width(":", FONT_HUGE, 1);
    int total_w = 2 * wh + wc + 8;
    int x = (LCD_WIDTH - total_w) / 2;

    int ty = y + 26;
    /* Hour */
    gfx_text(x, ty, hh, (s_edit_field == 0) ? C_ACCENT : C_TEXT, FONT_HUGE, 1, 0);
    if (s_edit_field == 0) {
        gfx_fill(x, ty + gfx_text_height(FONT_HUGE, 1) + 2, wh, 2, C_ACCENT);
    }

    /* Colon */
    gfx_text(x + wh + 4, ty, ":", C_DIM, FONT_HUGE, 1, 0);

    /* Minute */
    int mx = x + wh + wc + 8;
    gfx_text(mx, ty, mm, (s_edit_field == 1) ? C_ACCENT : C_TEXT, FONT_HUGE, 1, 0);
    if (s_edit_field == 1) {
        gfx_fill(mx, ty + gfx_text_height(FONT_HUGE, 1) + 2, wh, 2, C_ACCENT);
    }

    /* Helper navigation texts */
    int hy = ty + 50;
    gfx_text_centered(hy, "Left/Right: Switch Field", C_DIM, FONT_SMALL, 1);
    gfx_text_centered(hy + 14, "Up/Down: Adjust", C_DIM, FONT_SMALL, 1);
}

static void alarm_edit_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (ev->code == KEY_LEFT || ev->code == KEY_RIGHT) {
        s_edit_field = 1 - s_edit_field;
        ui_redraw();
    } else if (ev->code == KEY_UP) {
        if (s_edit_field == 0) {
            s_temp_h = (s_temp_h + 1) % 24;
        } else {
            s_temp_m = (s_temp_m + 1) % 60;
        }
        ui_redraw();
    } else if (ev->code == KEY_DOWN) {
        if (s_edit_field == 0) {
            s_temp_h = (s_temp_h + 23) % 24;
        } else {
            s_temp_m = (s_temp_m + 59) % 60;
        }
        ui_redraw();
    } else if (ev->code == KEY_CENTER || ev->code == KEY_LSOFT) {
        /* Save */
        s_alarms[s_edit_idx].hour = s_temp_h;
        s_alarms[s_edit_idx].minute = s_temp_m;
        s_alarms[s_edit_idx].enabled = true;
        alarm_save(s_edit_idx);
        ui_pop();
    } else if (ev->code == KEY_RSOFT) {
        ui_pop();
    }
}

static screen_t s_alarm_edit_screen = {
    .title  = "Edit Alarm",
    .left   = "Save",
    .center = "Save",
    .right  = "Cancel",
    .draw   = alarm_edit_draw,
    .key    = alarm_edit_key
};

/* ---- Alarm List Screen -------------------------------------------------- */

static void alarm_item(void *ctx, int i, char *text, int tn, char *detail, int dn)
{
    (void)ctx;
    if (i < 0 || i >= MAX_ALARMS) return;
    const alarm_entry_t *a = &s_alarms[i];
    snprintf(text, (size_t)tn, "%02d:%02d  %s", a->hour, a->minute, a->enabled ? "[ON]" : "[OFF]");
    snprintf(detail, (size_t)dn, "%s (%s)", a->label, a->days);
}

static const veebha_icon_t *alarm_icon(void *ctx, int i)
{
    (void)ctx;
    return s_alarms[i].enabled ? &icon_alarm : &icon_clock;
}

static list_t s_alarm_list = {
    .count = MAX_ALARMS,
    .item  = alarm_item,
    .icon  = alarm_icon
};

static void alarm_draw(screen_t *s)
{
    (void)s;
    list_draw(&s_alarm_list);
}

static void alarm_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (list_key(&s_alarm_list, ev)) {
        ui_redraw();
        return;
    }

    if (ev->code == KEY_LSOFT) {
        /* Toggle active state directly */
        int sel = s_alarm_list.sel;
        if (sel >= 0 && sel < MAX_ALARMS) {
            s_alarms[sel].enabled = !s_alarms[sel].enabled;
            alarm_save(sel);
            ui_redraw();
        }
    } else if (ev->code == KEY_CENTER) {
        /* Edit time */
        s_edit_idx = s_alarm_list.sel;
        s_temp_h = s_alarms[s_edit_idx].hour;
        s_temp_m = s_alarms[s_edit_idx].minute;
        s_edit_field = 0;
        ui_push(&s_alarm_edit_screen);
    } else if (ev->code == KEY_RSOFT) {
        ui_pop();
    }
}

static screen_t s_alarm_screen = {
    .title  = "Alarms",
    .left   = "Toggle",
    .center = "Edit",
    .right  = "Back",
    .draw   = alarm_draw,
    .key    = alarm_key,
    .tick   = alarm_tick,
    .tick_ms = 1000
};

void veebha_app_alarm_open(void)
{
    alarm_load();
    s_alarm_list.sel = 0;
    s_alarm_list.top = 0;
    ui_push(&s_alarm_screen);
}
