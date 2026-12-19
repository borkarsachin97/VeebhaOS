/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Core UI Navigation Loop & Screen Stack Manager
 * SPDX-License-Identifier: MIT
 */
#include "veebha_ui.h"
#include "sdk/include/veebha_hal.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>

#if !BOARD_HAS_HAL_STATUS
__attribute__((weak)) void veebha_hal_get_status(veebha_status_info_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    time_t raw = time(NULL);
    struct tm *info = localtime(&raw);
    if (info) {
        out->hour = (uint8_t)info->tm_hour;
        out->min  = (uint8_t)info->tm_min;
        out->has_time = true;
    } else {
        out->hour = 12;
        out->min  = 0;
    }
    out->battery_pct = 85;
    /* Simulator: reflect Quick Panel state so status icons are live. */
    {
        extern bool veebha_panel_is_silent(void);
        extern bool veebha_panel_is_torch(void);
        extern bool veebha_panel_is_bt(void);
        out->silent_mode = veebha_panel_is_silent();
        out->torch_on = veebha_panel_is_torch();
        out->bt_on = veebha_panel_is_bt();
        out->bt_conn = false;
        out->usb_conn = false;
        out->sd_mounted = true;
    }
}

uint32_t veebha_hal_status_sig(void)
{
    veebha_status_info_t st;
    veebha_hal_get_status(&st);
    return ((uint32_t)st.hour << 24) | ((uint32_t)st.min << 16) | ((uint32_t)st.battery_pct << 8) |
           (st.silent_mode ? 1u : 0u) | (st.torch_on ? 2u : 0u) | (st.bt_on ? 4u : 0u);
}

uint32_t veebha_hal_prof_ticks(void) { return 0; }
uint32_t veebha_hal_uptime_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0)
        return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
    return 1;
}

void veebha_hal_get_sys_metrics(veebha_sys_metrics_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->cpu_mhz       = 312;
    out->mem_mhz       = 104;
    out->cpu_load_pm   = 120;
    out->heap_free_kb  = 1480;
    out->heap_total_kb = 1536;
    out->heap_min_kb   = 1440;
    out->batt_mv       = 4150;
    out->batt_pct      = 85;
    out->fps           = 60;
    out->frame_us      = 1200;
    snprintf(out->audio_format, sizeof(out->audio_format), "NONE");
}

void veebha_hal_fill32(void *dst, uint32_t pattern32, uint32_t size_bytes)
{
    if (!dst || size_bytes < 4u) return;
    uint32_t *p = (uint32_t *)dst;
    uint32_t words = size_bytes >> 2;
    while (words--) *p++ = pattern32;
}
#endif

/* ---- Theme presets ------------------------------------------------------ */
static const ui_theme_t s_themes[THEME_COUNT] = {
    [THEME_DARK_AMBER] = {
        .bg       = RGB(24, 24, 28),
        .bar      = RGB(18, 18, 22),
        .title    = RGB(24, 24, 28),
        .card     = RGB(42, 42, 52),
        .card_hi  = RGB(64, 64, 78),
        .text     = RGB(240, 240, 240),
        .dim      = RGB(160, 160, 175),
        .accent   = RGB(235, 160, 48),   /* amber */
        .sel_text = RGB(24, 24, 28),
        .on_hi    = RGB(240, 240, 240),
        .ok       = RGB(110, 195, 120),
        .warn     = RGB(235, 160, 48),
        .bad      = RGB(220, 80, 70),
        .cyan     = RGB(80, 195, 235),
        .divider  = RGB(58, 58, 72),
        .card_fill = 1,
    },
    [THEME_OLED_BLACK] = {
        .bg       = RGB(0, 0, 0),
        .bar      = RGB(0, 0, 0),
        .title    = RGB(0, 0, 0),
        .card     = RGB(8, 8, 10),
        .card_hi  = RGB(58, 38, 10),
        .text     = RGB(245, 243, 238),
        .dim      = RGB(163, 160, 152),
        .accent   = RGB(255, 176, 46),
        .sel_text = RGB(0, 0, 0),
        .on_hi    = RGB(255, 200, 110),
        .ok       = RGB(120, 215, 140),
        .warn     = RGB(255, 186, 64),
        .bad      = RGB(240, 96, 84),
        .cyan     = RGB(96, 210, 245),
        .divider  = RGB(52, 52, 58),
        .card_fill = 0,
    },
    [THEME_HIGH_CONTRAST] = {
        .bg       = RGB(0, 0, 0),
        .bar      = RGB(0, 0, 0),
        .title    = RGB(0, 0, 0),
        .card     = RGB(0, 0, 0),
        .card_hi  = RGB(255, 255, 255),
        .text     = RGB(255, 255, 255),
        .dim      = RGB(210, 210, 210),
        .accent   = RGB(255, 255, 255),
        .sel_text = RGB(0, 0, 0),
        .on_hi    = RGB(0, 0, 0),
        .ok       = RGB(0, 235, 100),
        .warn     = RGB(255, 220, 0),
        .bad      = RGB(255, 70, 70),
        .cyan     = RGB(0, 225, 255),
        .divider  = RGB(140, 140, 140),
        .card_fill = 1,
    },
};

static const char *const s_theme_names[THEME_COUNT] = {
    "Dark Amber",
    "OLED Black",
    "High Contrast"
};

ui_theme_t g_theme = {
    .bg       = RGB(24, 24, 28),
    .bar      = RGB(18, 18, 22),
    .title    = RGB(24, 24, 28),
    .card     = RGB(42, 42, 52),
    .card_hi  = RGB(64, 64, 78),
    .text     = RGB(240, 240, 240),
    .dim      = RGB(160, 160, 175),
    .accent   = RGB(235, 160, 48),
    .sel_text = RGB(24, 24, 28),
    .on_hi    = RGB(240, 240, 240),
    .ok       = RGB(110, 195, 120),
    .warn     = RGB(235, 160, 48),
    .bad      = RGB(220, 80, 70),
    .cyan     = RGB(80, 195, 235),
    .divider  = RGB(58, 58, 72),
    .card_fill = 1,
};

int g_theme_id = THEME_DARK_AMBER;

const char *ui_theme_name(int id)
{
    if (id < 0 || id >= THEME_COUNT) return s_theme_names[0];
    return s_theme_names[id];
}

int ui_theme_count(void)
{
    return THEME_COUNT;
}

static char     s_toast_msg[48] = "";
static uint32_t s_toast_until_ms = 0;

static inline uint32_t ui_prof_now(void) { return veebha_hal_prof_ticks(); }

#define MAX_DEPTH 12

static screen_t *s_stack[MAX_DEPTH];
static int s_depth = 0;
static bool s_dirty = true;
static bool s_body_dirty = true;

static inline void ui_mark_body_dirty(void)
{
    s_dirty = true;
    s_body_dirty = true;
}

extern screen_t *veebha_home_get_screen(void);
static bool s_locked = false;
static unsigned s_screen_flags = 0;
static uint32_t s_last_tick_ms = 0;

/* Chrome cache (avoids redrawing unchanged status/title/softkey bars) */
static bool        s_chrome_valid = false;
static screen_t   *s_chrome_screen = NULL;
static const char *s_chrome_title = NULL;
static const char *s_chrome_left = NULL;
static const char *s_chrome_center = NULL;
static const char *s_chrome_right = NULL;
static uint32_t    s_chrome_text_hash = 0;
static uint32_t    s_chrome_status_sig = 0;

void ui_theme_apply(int id)
{
    if (id < 0 || id >= THEME_COUNT) id = THEME_DARK_AMBER;
    g_theme = s_themes[id];
    g_theme_id = id;
    s_chrome_valid = false;
    ui_mark_body_dirty();
}

bool ui_is_locked(void) { return s_locked; }
void ui_set_locked(bool v)
{
    s_locked = v;
    s_chrome_valid = false;
    ui_mark_body_dirty();
}

static uint32_t fnv1a_step(uint32_t h, const char *str)
{
    if (!str) return (h ^ 0xFFu) * 16777619u;
    while (*str) {
        h ^= (uint8_t)*str++;
        h *= 16777619u;
    }
    return (h ^ 0xFEu) * 16777619u;
}

/* Status bar fallback state */
static int s_battery_pct = 85;

/* ---- Screen Stack Operations -------------------------------------------- */

int ui_depth(void)
{
    return s_depth;
}

screen_t *ui_top(void)
{
    return (s_depth > 0) ? s_stack[s_depth - 1] : NULL;
}

void ui_screen_mode(screen_t *s, unsigned flags)
{
    (void)s;
    if (s_screen_flags != flags)
        s_chrome_valid = false;
    s_screen_flags = flags;
}

void ui_push(screen_t *s)
{
    if (!s || s_depth >= MAX_DEPTH)
        return;
    s_stack[s_depth++] = s;
    s_chrome_valid = false;
    ui_mark_body_dirty();
    if (s->enter)
        s->enter(s);
}

void ui_pop(void)
{
    if (s_depth <= 1)
        return;
    screen_t *top = s_stack[--s_depth];
    s_screen_flags = 0;
    s_chrome_valid = false;
    if (top->leave)
        top->leave(top);
    if (top->free_on_pop)
        free(top);
    ui_mark_body_dirty();
}

void ui_home(void)
{
    while (s_depth > 1) {
        screen_t *top = s_stack[--s_depth];
        if (top->leave)
            top->leave(top);
        if (top->free_on_pop)
            free(top);
    }
    s_screen_flags = 0;
    s_chrome_valid = false;
    ui_mark_body_dirty();
}

void ui_redraw(void)
{
    ui_mark_body_dirty();
}

void ui_toast(const char *msg, uint32_t duration_ms)
{
    if (!msg || !msg[0]) {
        s_toast_until_ms = 0;
        s_toast_msg[0] = '\0';
        return;
    }
    snprintf(s_toast_msg, sizeof(s_toast_msg), "%s", msg);
    uint32_t now = veebha_hal_uptime_ms();
    s_toast_until_ms = now + (duration_ms ? duration_ms : 1500u);
    ui_mark_body_dirty();
}

void ui_refresh(void)
{
    s_chrome_valid = false;
    ui_mark_body_dirty();
    ui_run_frame();
}

/* ---- Drawing Status & Bars ---------------------------------------------- */

static uint32_t draw_status_bar(const veebha_status_info_t *st, uint32_t hw_ticks)
{
    uint32_t tp1 = ui_prof_now();
    if (g_veebha_draw_prof.enabled) {
        g_veebha_draw_prof.status_hw_ticks += hw_ticks;
    }

    char time_str[16];
    if (st->has_time) {
        snprintf(time_str, sizeof(time_str), "%02u:%02u", (unsigned)st->hour, (unsigned)st->min);
    } else {
        time_t raw = time(NULL);
        struct tm *lt = localtime(&raw);
        if (lt)
            snprintf(time_str, sizeof(time_str), "%02d:%02d", lt->tm_hour, lt->tm_min);
        else
            snprintf(time_str, sizeof(time_str), "--:--");
    }
    s_battery_pct = (int)st->battery_pct;
    bool charging    = st->charging;
    bool bt_on       = st->bt_on;
    bool bt_conn     = st->bt_conn;
    bool torch_on    = st->torch_on;
    bool usb_conn    = st->usb_conn;
    bool sd_mounted  = st->sd_mounted;
    bool hp_plugged  = st->hp_plugged;
    bool silent_mode = st->silent_mode;

    gfx_fill(0, 0, LCD_WIDTH, UI_STATUS_H, C_BAR);

    /* Clock: Centered horizontally */
    int time_w = gfx_text_width(time_str, FONT_SMALL, 1);
    int time_x = (LCD_WIDTH - time_w) / 2;
    int time_y = (UI_STATUS_H - gfx_text_height(FONT_SMALL, 1)) / 2;
    gfx_text(time_x, time_y, time_str, C_TEXT, FONT_SMALL, 1, 0);

    /* Left Indicators: Left-to-right from UI_PAD, stopping before time_x */
    int cur_x = UI_PAD;
    for (int i = 0; i < 4; i++) {
        int h = 3 + i * 2;
        gfx_fill(cur_x + i * 4, UI_STATUS_H - 3 - h, 2, h, (i < 3) ? C_ACCENT : C_CARD_HI);
    }
    cur_x += 18;

    if (bt_on && cur_x + VEEBHA_ICON_SIZE + 2 < time_x) {
        gfx_icon(cur_x, (UI_STATUS_H - VEEBHA_ICON_SIZE) / 2, &icon_bt, bt_conn ? C_ACCENT : C_DIM);
        cur_x += VEEBHA_ICON_SIZE + 2;
    }

    if (usb_conn && cur_x + VEEBHA_ICON_SIZE + 2 < time_x) {
        gfx_icon(cur_x, (UI_STATUS_H - VEEBHA_ICON_SIZE) / 2, &icon_usb, C_OK);
        cur_x += VEEBHA_ICON_SIZE + 2;
    }

    if (sd_mounted && cur_x + VEEBHA_ICON_SIZE + 2 < time_x) {
        gfx_icon(cur_x, (UI_STATUS_H - VEEBHA_ICON_SIZE) / 2, &icon_card, C_ACCENT);
        cur_x += VEEBHA_ICON_SIZE + 2;
    }

    if (hp_plugged && cur_x + VEEBHA_ICON_SIZE + 2 < time_x) {
        gfx_icon(cur_x, (UI_STATUS_H - VEEBHA_ICON_SIZE) / 2, &icon_headphones, C_TEXT);
        cur_x += VEEBHA_ICON_SIZE + 2;
    }

    /* Right Indicators: Battery on far right, then status icons to the left */
    int bat_w = 14;
    int bat_h = 8;
    int bat_x = LCD_WIDTH - UI_PAD - bat_w - 2;
    int bat_y = (UI_STATUS_H - bat_h) / 2;
    uint16_t bat_col = charging ? C_ACCENT : (s_battery_pct > 20 ? C_OK : C_BAD);

    /* Battery outline box */
    gfx_rect(bat_x, bat_y, bat_w, bat_h, bat_col);
    /* Battery positive terminal bump */
    gfx_fill(bat_x + bat_w, bat_y + 2, 2, bat_h - 4, bat_col);

    /* Battery level fill */
    int fill_w = ((s_battery_pct > 100 ? 100 : s_battery_pct) * (bat_w - 4)) / 100;
    if (fill_w < 1 && s_battery_pct > 0) fill_w = 1;
    if (fill_w > 0) {
        gfx_fill(bat_x + 2, bat_y + 2, fill_w, bat_h - 4, bat_col);
    }

    /* Battery percentage text */
    char bat_str[12];
    snprintf(bat_str, sizeof(bat_str), "%s%d%%", charging ? "+" : "", s_battery_pct);
    int bat_str_w = gfx_text_width(bat_str, FONT_SMALL, 1);
    int bat_text_x = bat_x - bat_str_w - 4;
    gfx_text(bat_text_x, time_y, bat_str, charging ? C_ACCENT : C_DIM, FONT_SMALL, 1, 0);

    /* Status icons immediately preceding the battery percentage (from right to left) */
    int right_x = bat_text_x - 3;

    if (torch_on && right_x - VEEBHA_ICON_SIZE > time_x + time_w + 4) {
        right_x -= VEEBHA_ICON_SIZE;
        gfx_icon(right_x, (UI_STATUS_H - VEEBHA_ICON_SIZE) / 2, &icon_torch, C_TORCH);
        right_x -= 3;
    }

    if (silent_mode && right_x - VEEBHA_ICON_SIZE > time_x + time_w + 4) {
        right_x -= VEEBHA_ICON_SIZE;
        gfx_icon(right_x, (UI_STATUS_H - VEEBHA_ICON_SIZE) / 2, &icon_vibrate, C_ACCENT);
        right_x -= 3;
    }

    if (g_veebha_draw_prof.enabled) {
        g_veebha_draw_prof.status_draw_ticks += (ui_prof_now() - tp1);
    }
    return 0;
}

void ui_card_bg(int x, int y, int w, int h, bool sel)
{
    if (sel) {
        gfx_round(x, y, w, h, UI_RADIUS, C_CARD_HI);
        return;
    }
    if (C_CARDS_FILLED) {
        gfx_round(x, y, w, h, UI_RADIUS, C_CARD);
    } else {
        /* Outline-only: keeps panels true black for OLED power saving. */
        gfx_round(x, y, w, h, UI_RADIUS, C_DIVIDER);
        gfx_round(x + 1, y + 1, w - 2, h - 2, UI_RADIUS > 1 ? UI_RADIUS - 1 : 1, C_BG);
    }
}

void ui_badge_draw(int x, int y, int count)
{
    if (count <= 0) return;
    char b[4];
    snprintf(b, sizeof(b), count > 9 ? "9+" : "%d", count);
    int bw = gfx_text_width(b, FONT_SMALL, 1) + 6;
    gfx_round(x, y, bw, 11, 5, C_BAD);
    gfx_text(x + 3, y + 2, b, C_WHITE, FONT_SMALL, 1, 0);
}

static void draw_bars(screen_t *s, const char *title)
{
    int bh = gfx_text_height(FONT_BODY, 1);
    int y = UI_BOTTOM + (UI_SOFT_H - bh) / 2;

    /* Title Bar */
    gfx_fill(0, UI_STATUS_H, LCD_WIDTH, UI_TITLE_H, C_TITLE);
    gfx_text(UI_PAD + 2, UI_STATUS_H + (UI_TITLE_H - gfx_text_height(FONT_LARGE, 1)) / 2,
             title ? title : "", C_TEXT, FONT_LARGE, 1, LCD_WIDTH - 2 * UI_PAD - 4);
    gfx_hline(0, UI_TOP - 1, LCD_WIDTH, C_DIVIDER);

    /* Softkey Deck Bar */
    gfx_fill(0, UI_BOTTOM, LCD_WIDTH, UI_SOFT_H, C_BAR);
    gfx_hline(0, UI_BOTTOM, LCD_WIDTH, C_DIVIDER);
    if (s->left && s->left[0])
        gfx_text(UI_PAD + 2, y, s->left, C_TEXT, FONT_BODY, 1, 50);

    if (s->center && s->center[0]) {
        int w = gfx_text_width(s->center, FONT_BODY, 1) + 16;
        gfx_round((LCD_WIDTH - w) / 2, UI_BOTTOM + 2, w, UI_SOFT_H - 4, UI_RADIUS, C_ACCENT);
        gfx_text_centered(y, s->center, C_SEL_TEXT, FONT_BODY, 1);
    }

    if (s->right && s->right[0])
        gfx_text(LCD_WIDTH - UI_PAD - 2 - gfx_text_width(s->right, FONT_BODY, 1),
                 y, s->right, C_TEXT, FONT_BODY, 1, 50);

    if (s->badge) {
        int count = s->badge(s);
        if (count > 0) {
            char b[4];
            snprintf(b, sizeof(b), count > 9 ? "9+" : "%d", count);
            int pw = gfx_text_width(b, FONT_SMALL, 1) + 6;
            int bx = 0;
            if (s->right && s->right[0]) {
                bx = LCD_WIDTH - UI_PAD - 2 - gfx_text_width(s->right, FONT_BODY, 1) - pw - 3;
            } else if (s->left && s->left[0]) {
                bx = UI_PAD + 2 + gfx_text_width(s->left, FONT_BODY, 1) + 3;
            }
            if (bx > 0) ui_badge_draw(bx, UI_BOTTOM + 4, count);
        }
    }
}

#ifdef VEEBHA_HOME_CLEAR_OPT
extern bool veebha_home_clear_viewport(screen_t *s);
#endif
#ifdef VEEBHA_MENU_CLEAR_OPT
extern bool veebha_menu_clear_viewport(screen_t *s);
#endif
#ifdef VEEBHA_FILES_CLEAR_OPT
extern bool veebha_files_clear_viewport(screen_t *s);
#endif
#ifdef VEEBHA_SYSINFO_CLEAR_OPT
extern bool veebha_sysinfo_clear_viewport(screen_t *s);
#endif
#ifdef VEEBHA_MONITOR_CLEAR_OPT
extern bool veebha_monitor_clear_viewport(screen_t *s);
#endif

/* ---- Core Frame Rendering Loop ------------------------------------------ */

bool ui_need_frame(uint32_t now_ms)
{
    if (s_depth == 0)
        return false;

    if (s_toast_msg[0]) {
        uint32_t up = veebha_hal_uptime_ms();
        if (up != 0 && (int32_t)(s_toast_until_ms - up) <= 0) {
            s_toast_msg[0] = '\0';
            ui_mark_body_dirty();
        }
    }

    screen_t *s = s_stack[s_depth - 1];
    uint32_t interval = s->tick_ms ? s->tick_ms : 1000;

    if ((now_ms - s_last_tick_ms) >= interval) {
        s_last_tick_ms = now_ms;
        if (s->tick) {
            extern bool veebha_app_j2me_is_active(void);
            s->tick(s);
            if (!veebha_app_j2me_is_active()) {
                ui_mark_body_dirty();
            }
        } else if (s->tick_ms != 0) {
            ui_mark_body_dirty();
        } else {
            uint32_t sig = veebha_hal_status_sig();
            if (!s_chrome_valid || sig != s_chrome_status_sig) {
                s_dirty = true;
                if (s == veebha_home_get_screen())
                    s_body_dirty = true;
            }
        }
    }

    return s_dirty;
}

void ui_run_frame(void)
{
    if (s_depth == 0)
        return;

    s_dirty = false;
    bool body_dirty = s_body_dirty;
    s_body_dirty = false;

    screen_t *s = s_stack[s_depth - 1];
    screen_t *under = (s_depth > 1) ? s_stack[s_depth - 2] : NULL;
    bool is_overlay = s->overlay && under;
    bool prof = g_veebha_draw_prof.enabled;
    uint32_t tf0 = prof ? ui_prof_now() : 0;
    uint32_t tf1 = tf0, tf2 = tf0;

    /* If screen mode is FULL, suppress UI chrome */
    if (s_screen_flags & UI_MODE_FULL) {
        s_chrome_valid = false;
        if (s->draw && (body_dirty || !s->tick_ms))
            s->draw(s);
        if (s_toast_msg[0]) {
        uint32_t now = veebha_hal_uptime_ms();
        if (now == 0 || (int32_t)(s_toast_until_ms - now) > 0) {
            int tw = gfx_text_width(s_toast_msg, FONT_SMALL, 1);
            int pw = tw + 14;
            if (pw > LCD_WIDTH - 12) pw = LCD_WIDTH - 12;
            int px = (LCD_WIDTH - pw) / 2;
            int py = UI_BOTTOM - 22;
            gfx_round(px, py, pw, 16, 4, C_ACCENT);
            gfx_text(px + 7, py + 4, s_toast_msg, C_SEL_TEXT, FONT_SMALL, 1, pw - 14);
        } else {
            s_toast_msg[0] = '\0';
        }
    }

    if (prof) {
            uint32_t dt = ui_prof_now() - tf0;
            g_veebha_draw_prof.screen_draw_ticks += dt;
            g_veebha_draw_prof.ui_total_ticks += dt;
            g_veebha_draw_prof.frames++;
        }
        return;
    }

    if (!body_dirty && s_chrome_valid && !is_overlay) {
        goto draw_chrome;
    }

    /* Only validated opaque interiors can be excluded; all other screens
     * and all modal overlays keep the original full clear. */
    bool viewport_cleared = false;
#ifdef VEEBHA_HOME_CLEAR_OPT
    if (!is_overlay) viewport_cleared = veebha_home_clear_viewport(s);
#endif
#ifdef VEEBHA_MENU_CLEAR_OPT
    if (!is_overlay && !viewport_cleared)
        viewport_cleared = veebha_menu_clear_viewport(s);
#endif
#ifdef VEEBHA_FILES_CLEAR_OPT
    if (!is_overlay && !viewport_cleared)
        viewport_cleared = veebha_files_clear_viewport(s);
#endif
#ifdef VEEBHA_SYSINFO_CLEAR_OPT
    if (!is_overlay && !viewport_cleared)
        viewport_cleared = veebha_sysinfo_clear_viewport(s);
#endif
#ifdef VEEBHA_MONITOR_CLEAR_OPT
    if (!is_overlay && !viewport_cleared)
        viewport_cleared = veebha_monitor_clear_viewport(s);
#endif
    if (!viewport_cleared)
        gfx_fill(0, UI_TOP, LCD_WIDTH, UI_CONTENT_H, C_BG);
    tf1 = prof ? ui_prof_now() : 0;

    /* Draw underlying screen if this is a modal overlay */
    if (is_overlay && under->draw)
        under->draw(under);

    /* Draw top screen */
    if (s->draw)
        s->draw(s);
    tf2 = prof ? ui_prof_now() : 0;

draw_chrome: ;
    /* Draw system bars only when chrome inputs or hardware status changed */
    const char *eff_title = (s->title && s->title[0]) ? s->title : (is_overlay && under ? under->title : "");
    uint32_t thash = fnv1a_step(2166136261u, eff_title);
    thash = fnv1a_step(thash, s->left);
    thash = fnv1a_step(thash, s->center);
    thash = fnv1a_step(thash, s->right);
    uint32_t tp0 = prof ? ui_prof_now() : 0;
    veebha_status_info_t st;
    veebha_hal_get_status(&st);
    uint32_t hw_ticks = prof ? (ui_prof_now() - tp0) : 0;
    uint32_t sig =
        ((uint32_t)st.hour << 24) |
        ((uint32_t)st.min  << 16) |
        ((uint32_t)st.battery_pct << 8) |
        ((uint32_t)st.charging << 0) | ((uint32_t)st.bt_on << 1) |
        ((uint32_t)st.bt_conn << 2) | ((uint32_t)st.usb_conn << 3) |
        ((uint32_t)st.sd_mounted << 4) | ((uint32_t)st.hp_plugged << 5) |
        ((uint32_t)st.torch_on << 6) | ((uint32_t)st.silent_mode << 7);

    if (is_overlay || !s_chrome_valid ||
        s_chrome_screen != s || s_chrome_text_hash != thash ||
        s_chrome_left != s->left || s_chrome_center != s->center ||
        s_chrome_right != s->right || s_chrome_status_sig != sig) {
        draw_bars(s, eff_title);
        draw_status_bar(&st, hw_ticks);
        s_chrome_valid = !is_overlay;
        s_chrome_screen = s;
        s_chrome_title = eff_title;
        s_chrome_left = s->left;
        s_chrome_center = s->center;
        s_chrome_right = s->right;
        s_chrome_text_hash = thash;
        s_chrome_status_sig = sig;
    }
    uint32_t tf3 = prof ? ui_prof_now() : 0;
    uint32_t tf4 = tf3;

    if (s_toast_msg[0]) {
        uint32_t now = veebha_hal_uptime_ms();
        if (now == 0 || (int32_t)(s_toast_until_ms - now) > 0) {
            int tw = gfx_text_width(s_toast_msg, FONT_SMALL, 1);
            int pw = tw + 14;
            if (pw > LCD_WIDTH - 12) pw = LCD_WIDTH - 12;
            int px = (LCD_WIDTH - pw) / 2;
            int py = UI_BOTTOM - 22;
            gfx_round(px, py, pw, 16, 4, C_ACCENT);
            gfx_text(px + 7, py + 4, s_toast_msg, C_SEL_TEXT, FONT_SMALL, 1, pw - 14);
        } else {
            s_toast_msg[0] = '\0';
        }
    }

    if (prof) {
        g_veebha_draw_prof.bg_clear_ticks    += (tf1 - tf0);
        g_veebha_draw_prof.screen_draw_ticks += (tf2 - tf1);
        g_veebha_draw_prof.bars_ticks        += (tf3 - tf2);
        g_veebha_draw_prof.ui_total_ticks    += (tf4 - tf0);
        g_veebha_draw_prof.frames++;
    }
}

/* ---- Input Handling ----------------------------------------------------- */

void ui_handle_key(const key_event_t *ev)
{
    if (!ev || s_depth == 0)
        return;

    screen_t *s = s_stack[s_depth - 1];

    /* When locked, only the lock screen receives keys */
    if (s_locked) {
        if (s->key) s->key(s, ev);
        ui_mark_body_dirty();
        return;
    }

    /* Global Softkey Navigation */
    if (ev->down) {
        if (ev->code == KEY_END) {
            extern bool veebha_panel_is_open(void);
            extern void veebha_panel_close(void);
            if (veebha_panel_is_open()) {
                veebha_panel_close();
                return;
            }
            extern bool veebha_app_j2me_is_active(void);
            if (s_depth > 1 && !veebha_app_j2me_is_active()) {
                ui_home();
                return;
            }
        } else if (ev->code == KEY_HASH) {
            /* Global panel toggle on home/menu; let deeper screens/apps use '#'. */
            if (s_depth <= 2 && !(s_screen_flags & UI_MODE_RAW_KEYS)) {
                extern void veebha_panel_toggle(void);
                veebha_panel_toggle();
                return;
            }
        }
    }

    /* Pass to active screen */
    if (s->key)
        s->key(s, ev);

    ui_mark_body_dirty();
}
