/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Universal Quick Settings & Notification Drawer (Part 3)
 * Accessible globally via '#' key or long-press CALL key.
 *
 * Layout: optional ONGOING slot (now playing), a live NOTIFICATIONS list
 * fed by the veebha_notif ring buffer (real events, newest first, with
 * overflow indicator), and a compact 3x2 QUICK CONTROLS toggle grid
 * (Torch, Bluetooth, Silent, Brightness, Volume, Profile).
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_ui.h"
#include "veebha_notif.h"
#include "sdk/include/veebha_hal.h"
#include "veebha_db.h"
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include <stdlib.h>

#if BOARD_HAS_HAL_TORCH
#include "hal_torch.h"
#endif
#if BOARD_HAS_HAL_PMD
#include "hal_pmd.h"
#endif
#if BOARD_HAS_HAL_BT
#include "hal_bt.h"
#endif
#if BOARD_HAS_HAL_AUDIO_PLAYER
#include "audio_player.h"
#endif
#if BOARD_HAS_HAL_SYS_STATS
#include "hal_backlight.h"
#include "sys_stats.h"
#endif
#if BOARD_HAS_HAL_TIMER
#include "timer.h"
#endif

static inline void panel_haptic_60ms(void)
{
#if BOARD_HAS_HAL_PMD && BOARD_HAS_HAL_TIMER
    hal_PmdSetVibrator(TRUE);
    timer_delay_ms(60);
    hal_PmdSetVibrator(FALSE);
#endif
}

static screen_t s_panel_screen;
static bool s_panel_active = false;

/* Forward declarations */
void veebha_panel_close(void);

/* ---- Quick control state ---------------------------------------------- */
static int s_qs_torch = 0;
static int s_qs_torch_lvl = 4;   /* 1..7 (simulator mock) */
static int s_qs_bt = 1;
static int s_qs_silent = 0;
static int s_qs_brightness = 3;  /* 1..5 */
static int s_qs_volume = 4;      /* 1..5 */
static int s_profile = 0;        /* 0 Normal, 1 Silent, 2 Outdoor */

static const char *const s_profile_names[3] = { "Normal", "Silent", "Outdoor" };

bool veebha_panel_is_silent(void)
{
    return (s_qs_silent != 0);
}

bool veebha_panel_is_torch(void)
{
    return (s_qs_torch != 0);
}

bool veebha_panel_is_bt(void)
{
    return (s_qs_bt != 0);
}

const char *veebha_panel_profile_name(void)
{
    return s_profile_names[s_profile];
}

/* ---- Sections & cursor model ------------------------------------------ */
#define GRID_COLS 3
#define GRID_ROWS 2
#define TILE_COUNT (GRID_COLS * GRID_ROWS)

#define NOTIF_ROW_H   26
#define NOTIF_STEP    28
#define ONGOING_H     26
#define HDR_H         14
#define GRID_TILE_H   36
#define GRID_GAP      4

static int s_panel_cursor = 0;   /* ongoing? 0.. : notif rows.. : grid cells.. */

/* ---- Profiles ---------------------------------------------------------- */
static void apply_qs_brightness(int step_1_to_5);  /* fwd */

static void apply_qs_volume(int step_0_to_5)
{
    if (step_0_to_5 < 0) step_0_to_5 = 0;
    if (step_0_to_5 > 5) step_0_to_5 = 5;
    s_qs_volume = step_0_to_5;
#if BOARD_HAS_HAL_AUDIO_PLAYER
    audio_player_set_volume((UINT8)(step_0_to_5 * 3));
#endif
}

static void apply_profile(int p, bool persist)
{
    if (p < 0) p = 0;
    if (p > 2) p = 2;
    s_profile = p;

    switch (p) {
    case 0: /* Normal */
        s_qs_silent = 0;
        apply_qs_brightness(3);
        s_qs_volume = 4;
        break;
    case 1: /* Silent */
        s_qs_silent = 1;
        panel_haptic_60ms();
        break;
    case 2: /* Outdoor */
        s_qs_silent = 0;
        apply_qs_brightness(5);
        s_qs_volume = 5;
        break;
    }
    if (persist) db_set_int("profile", p);
}

void veebha_panel_apply_profile(int p)
{
    apply_profile(p, true);
}

/* Restore persisted profile at boot (battery-friendly: no vibrate on load). */
void veebha_panel_load_profile(void)
{
    int p = db_get_int("profile", 0);
    if (p < 0 || p > 2) p = 0;
    s_profile = p;
    if (p == 0) {
        s_qs_silent = 0;
    } else if (p == 1) {
        s_qs_silent = 1;
    } else {
        s_qs_silent = 0;
        s_qs_volume = 5;
        apply_qs_brightness(5);
    }
}

/* ---- Ongoing slot (now playing) ---------------------------------------- */
static bool ongoing_audio(veebha_sys_metrics_t *out)
{
    veebha_sys_metrics_t sysm;
    veebha_hal_get_sys_metrics(&sysm);
    if (out) *out = sysm;
    return sysm.audio_active;
}

/* ---- Notif helpers ------------------------------------------------------ */
static int notif_visible_fit(int y_start, bool ongoing)
{
    int grid_reserved = HDR_H + GRID_ROWS * GRID_TILE_H + (GRID_ROWS - 1) * GRID_GAP + 2;
    int avail = UI_BOTTOM - y_start - HDR_H - grid_reserved;
    int fit = avail / NOTIF_STEP;
    if (fit < 0) fit = 0;
    (void)ongoing;
    return fit;
}

/* Cursor row bookkeeping (recomputed per draw/key from current state) */
static int cursor_row_count(bool ongoing, int fit)
{
    return (ongoing ? 1 : 0) + fit + TILE_COUNT;
}

/* ---- Drawing ------------------------------------------------------------ */
static void draw_section_header(int y, const char *text)
{
    gfx_text(UI_PAD + 2, y + 3, text, C_ACCENT, FONT_SMALL, 1, LCD_WIDTH - 2 * UI_PAD - 4);
}

static void draw_ongoing_row(int y, bool sel)
{
    veebha_sys_metrics_t sysm;
    bool a = ongoing_audio(&sysm);
    if (!a) return;

    int w = LCD_WIDTH - 2 * UI_PAD;
    ui_card_bg(UI_PAD, y, w, ONGOING_H, sel);
    if (sel)
        gfx_fill(UI_PAD, y + 3, 2, ONGOING_H - 6, C_ACCENT);

    gfx_icon(UI_PAD + 6, y + (ONGOING_H - VEEBHA_ICON_SIZE) / 2, &icon_music,
             sysm.audio_playing ? C_CYAN : C_DIM);

    char desc[48];
    const char *track = sysm.audio_track[0] ? sysm.audio_track : sysm.audio_format;
    snprintf(desc, sizeof(desc), "%s", track);
    gfx_text(UI_PAD + 24, y + 4, sysm.audio_playing ? "Music Player" : "Music Paused",
             sel ? C_ON_HI : C_TEXT, FONT_SMALL, 1, 0);
    gfx_text(UI_PAD + 24, y + 15, desc, sel ? C_ON_HI : C_DIM, FONT_SMALL, 1, w - 60);

    char tm[12];
    snprintf(tm, sizeof(tm), "%02u:%02u",
             (unsigned)(sysm.audio_elapsed_s / 60u), (unsigned)(sysm.audio_elapsed_s % 60u));
    int tw = gfx_text_width(tm, FONT_SMALL, 1);
    gfx_text(UI_PAD + w - 6 - tw, y + 10, tm, sel ? C_ON_HI : C_CYAN, FONT_SMALL, 1, 0);
}

static void draw_notif_row(int y, int idx, bool sel)
{
    veebha_notif_t n;
    if (!veebha_notif_get(idx, &n)) return;

    int w = LCD_WIDTH - 2 * UI_PAD;
    ui_card_bg(UI_PAD, y, w, NOTIF_ROW_H, sel);
    if (sel)
        gfx_fill(UI_PAD, y + 3, 2, NOTIF_ROW_H - 6, C_ACCENT);

    gfx_icon(UI_PAD + 6, y + (NOTIF_ROW_H - VEEBHA_ICON_SIZE) / 2,
             n.icon ? n.icon : &icon_info, n.color);

    char age[8];
    veebha_notif_age(&n, age, sizeof(age));
    int time_w = gfx_text_width(age, FONT_SMALL, 1);
    gfx_text(UI_PAD + 24, y + 4, n.title, sel ? C_ON_HI : C_TEXT, FONT_SMALL, 1, 0);
    gfx_text(UI_PAD + w - 6 - time_w, y + 4, age, sel ? C_ON_HI : C_DIM, FONT_SMALL, 1, 0);
    gfx_text(UI_PAD + 24, y + 15, n.desc, sel ? C_ON_HI : C_DIM, FONT_SMALL, 1, w - 30);
}

static uint16_t torch_icon_color(bool sel)
{
    if (s_qs_torch) return sel ? C_SEL_TEXT : C_TORCH;
    return sel ? C_SEL_TEXT : C_DIM;
}

static void tile_state_text(int i, char *buf, int n)
{
    switch (i) {
    case 0:
        snprintf(buf, (size_t)n, s_qs_torch ? "On Lv%d" : "Off", s_qs_torch_lvl);
        break;
    case 1:
        snprintf(buf, (size_t)n, s_qs_bt ? "On" : "Off");
        break;
    case 2:
        snprintf(buf, (size_t)n, s_qs_silent ? "On" : "Off");
        break;
    case 3: {
        int pct = (s_qs_brightness * 100) / 5;
        snprintf(buf, (size_t)n, "%d%%", pct);
        break;
    }
    case 4:
        if (s_qs_volume == 0) snprintf(buf, (size_t)n, "Mute");
        else snprintf(buf, (size_t)n, "%d/5", s_qs_volume);
        break;
    case 5:
        snprintf(buf, (size_t)n, "%s", s_profile_names[s_profile]);
        break;
    }
}

static void tile_draw(int i, int x, int y, int w, int h, bool sel)
{
    if (sel)
        gfx_round(x, y, w, h, UI_RADIUS, C_ACCENT);
    else
        ui_card_bg(x, y, w, h, false);

    static const veebha_icon_t *const icons[TILE_COUNT] = {
        &icon_torch, &icon_bt, &icon_vibrate, &icon_sun, &icon_speaker, &icon_gear
    };
    static const char *const labels[TILE_COUNT] = {
        "Torch", "BT", "Silent", "Bright", "Volume", "Profile"
    };

    uint16_t ic;
    switch (i) {
    case 0: ic = torch_icon_color(sel); break;
    case 1: ic = sel ? C_SEL_TEXT : (s_qs_bt ? C_ACCENT : C_DIM); break;
    case 2: ic = sel ? C_SEL_TEXT : (s_qs_silent ? C_ACCENT : C_DIM); break;
    case 3:
    case 4:
    case 5: ic = sel ? C_SEL_TEXT : C_ACCENT; break;
    default: ic = sel ? C_SEL_TEXT : C_DIM; break;
    }

    int ix = x + (w - VEEBHA_ICON_SIZE) / 2;
    gfx_icon(ix, y + 3, icons[i], ic);

    int lw = gfx_text_width(labels[i], FONT_SMALL, 1);
    gfx_text(x + (w - lw) / 2, y + 16, labels[i], sel ? C_SEL_TEXT : C_TEXT, FONT_SMALL, 1, w - 4);

    char state[16];
    tile_state_text(i, state, sizeof(state));
    int sw = gfx_text_width(state, FONT_SMALL, 1);
    gfx_text(x + (w - sw) / 2, y + 25, state, sel ? C_SEL_TEXT : C_DIM, FONT_SMALL, 1, w - 4);
}

static void panel_draw(screen_t *s)
{
    (void)s;
#if BOARD_HAS_HAL_TORCH
    s_qs_torch = hal_TorchIsOn() ? 1 : 0;
    s_qs_torch_lvl = (int)hal_TorchGetLevel();
#endif
#if BOARD_HAS_HAL_BT
    s_qs_bt = hal_BtIsPowered() ? 1 : 0;
#endif
#if BOARD_HAS_HAL_AUDIO_PLAYER
    {
        int hwv = (int)audio_player_get_volume();
        s_qs_volume = (hwv <= 0) ? 0 : ((hwv + 2) / 3);
        if (s_qs_volume > 5) s_qs_volume = 5;
    }
#endif
    gfx_fill(0, UI_TOP, LCD_WIDTH, UI_CONTENT_H, C_BG);

    bool ongoing = ongoing_audio(NULL);
    int notif_n  = veebha_notif_count();

    int y = UI_TOP + 3;

    /* ONGOING slot */
    if (ongoing) {
        bool sel = (s_panel_cursor == 0);
        draw_ongoing_row(y, sel);
        y += ONGOING_H + 3;
    }

    int notif_base = y;
    int fit = notif_visible_fit(y, ongoing);
    if (fit > notif_n) fit = notif_n;

    int grid_reserved = HDR_H + GRID_ROWS * GRID_TILE_H + (GRID_ROWS - 1) * GRID_GAP + 2;
    int grid_y = UI_BOTTOM - grid_reserved;
    (void)notif_base;

    /* Notifications section (overflow count shown right of header) */
    char hdr[32];
    snprintf(hdr, sizeof(hdr), "NOTIFICATIONS (%d)", notif_n);
    draw_section_header(y, hdr);
    {
        /* Right-aligned hint. Picks the longest variant that still clears the
         * section title (High Contrast's wide glyphs need the short one). */
        char more[24];
        const char *hint = NULL;
        if (notif_n > fit) {
            snprintf(more, sizeof(more), "+%d more", notif_n - fit);
            hint = more;
        } else if (notif_n > 0) {
            static const char *const variants[] = { "hold OK:clear", "OK:clear", "clear" };
            int right = UI_PAD + 2 + LCD_WIDTH - 2 * UI_PAD - 4;
            int limit = UI_PAD + 2 + gfx_text_width(hdr, FONT_SMALL, 1) + 20;
            for (unsigned v = 0; v < sizeof(variants) / sizeof(variants[0]); v++) {
                int vw = gfx_text_width(variants[v], FONT_SMALL, 1);
                if (right - vw > limit) { hint = variants[v]; break; }
            }
        }
        if (hint) {
            int hw = gfx_text_width(hint, FONT_SMALL, 1);
            int right = UI_PAD + 2 + LCD_WIDTH - 2 * UI_PAD - 4;
            gfx_text(right - hw, y + 3, hint, C_DIM, FONT_SMALL, 1, 0);
        }
    }
    y += HDR_H;

    int ongoing_off = ongoing ? 1 : 0;
    if (notif_n == 0) {
        int cw = LCD_WIDTH - 2 * UI_PAD;
        ui_card_bg(UI_PAD, y, cw, NOTIF_ROW_H, false);
        gfx_icon(UI_PAD + 8, y + (NOTIF_ROW_H - VEEBHA_ICON_SIZE) / 2, &icon_info, C_DIM);
        gfx_text(UI_PAD + 26, y + (NOTIF_ROW_H - gfx_text_height(FONT_SMALL, 1)) / 2,
                 "All caught up", C_DIM, FONT_SMALL, 1, cw - 34);
        y += NOTIF_STEP;
    } else {
        for (int i = 0; i < fit; i++) {
            bool sel = (s_panel_cursor == ongoing_off + i);
            draw_notif_row(y, i, sel);
            y += NOTIF_STEP;
        }
    }

    /* Quick Controls grid */
    draw_section_header(grid_y, "QUICK CONTROLS");
    int cell_w = (LCD_WIDTH - 2 * UI_PAD - (GRID_COLS - 1) * GRID_GAP) / GRID_COLS;
    int grid_top = grid_y + HDR_H;
    int grid_total_w = GRID_COLS * cell_w + (GRID_COLS - 1) * GRID_GAP;
    int grid_x = (LCD_WIDTH - grid_total_w) / 2;

    int grid_cursor0 = ongoing_off + fit;
    for (int i = 0; i < TILE_COUNT; i++) {
        int col = i % GRID_COLS;
        int row = i / GRID_COLS;
        int tx = grid_x + col * (cell_w + GRID_GAP);
        int ty = grid_top + row * (GRID_TILE_H + GRID_GAP);
        bool sel = (s_panel_cursor == grid_cursor0 + i);
        tile_draw(i, tx, ty, cell_w, GRID_TILE_H, sel);
    }

    /* Clamp cursor if content shrank */
    int rows = cursor_row_count(ongoing, fit);
    if (s_panel_cursor >= rows) s_panel_cursor = rows - 1;
    if (s_panel_cursor < 0) s_panel_cursor = 0;

    /* Dynamic softkey label */
    if (s_panel_cursor < ongoing_off + fit) {
        s_panel_screen.left = "Open";
    } else {
        int cell = s_panel_cursor - ongoing_off - fit;
        s_panel_screen.left = (cell == 3 || cell == 4) ? "Adjust" : (cell == 5 ? "Cycle" : "Toggle");
    }
}

/* ---- Key handling ------------------------------------------------------- */
static void activate_grid_cell(int cell)
{
    switch (cell) {
    case 0:
        s_qs_torch = !s_qs_torch;
#if BOARD_HAS_HAL_TORCH
        hal_TorchSet(s_qs_torch != 0);
#endif
        break;
    case 1:
        s_qs_bt = !s_qs_bt;
#if BOARD_HAS_HAL_BT
        if (s_qs_bt) {
            hal_BtPowerOn();
        } else {
            hal_BtPowerOff();
        }
#endif
        break;
    case 2:
        s_qs_silent = !s_qs_silent;
        if (s_qs_silent) {
            panel_haptic_60ms();
        }
        break;
    case 3:
        apply_qs_brightness((s_qs_brightness % 5) + 1);
        break;
    case 4:
        apply_qs_volume((s_qs_volume + 1) % 6);
        break;
    case 5:
        apply_profile((s_profile + 1) % 3, true);
        break;
    }
}

static void adjust_grid_cell(int cell, int delta)
{
    switch (cell) {
    case 0:
#if BOARD_HAS_HAL_TORCH
        if (s_qs_torch) {
            int lvl = (int)hal_TorchGetLevel() + delta;
            if (lvl < 1) lvl = 1;
            if (lvl > 7) lvl = 7;
            hal_TorchSetLevel((uint8_t)lvl);
            s_qs_torch_lvl = lvl;
        }
#else
        if (s_qs_torch) {
            s_qs_torch_lvl += delta;
            if (s_qs_torch_lvl < 1) s_qs_torch_lvl = 1;
            if (s_qs_torch_lvl > 7) s_qs_torch_lvl = 7;
        }
#endif
        break;
    case 3: {
        int next = s_qs_brightness + delta;
        if (next < 1) next = 1;
        if (next > 5) next = 5;
        apply_qs_brightness(next);
        break;
    }
    case 4:
        apply_qs_volume(s_qs_volume + delta);
        break;
    case 5:
        apply_profile((s_profile + (delta > 0 ? 1 : 2)) % 3, true);
        break;
    default:
        break;
    }
}

/* Long-press on Enter/LSK clears all notifications (when a notification
 * row - or the empty "All caught up" slot - is selected). */
static uint32_t s_enter_down_ms = 0;
static bool s_enter_held = false;

static void panel_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    bool enter_key = (ev->code == KEY_CENTER || ev->code == KEY_LSOFT);
    if (enter_key && !ev->down) {
        s_enter_held = false;
        return;
    }
    if (!ev->down) return;

    bool ongoing = ongoing_audio(NULL);
    int notif_n  = veebha_notif_count();
    int y = UI_TOP + 3 + (ongoing ? ONGOING_H + 3 : 0);
    int fit = notif_visible_fit(y, ongoing);
    if (fit > notif_n) fit = notif_n;
    int ongoing_off = ongoing ? 1 : 0;
    int rows = cursor_row_count(ongoing, fit);
    int grid_cursor0 = ongoing_off + fit;

    if (ev->code == KEY_UP) {
        s_panel_cursor = (s_panel_cursor > 0) ? s_panel_cursor - 1 : rows - 1;
        ui_redraw();
    } else if (ev->code == KEY_DOWN) {
        s_panel_cursor = (s_panel_cursor + 1) % rows;
        ui_redraw();
    } else if (ev->code == KEY_LEFT || ev->code == KEY_RIGHT) {
        int cell = s_panel_cursor - grid_cursor0;
        int delta = (ev->code == KEY_RIGHT) ? 1 : -1;
        if (cell >= 0 && cell < TILE_COUNT) {
            if (cell == 5) {
                adjust_grid_cell(cell, delta);   /* profile: prev/next */
            } else if (cell == 3 || cell == 4 || cell == 0) {
                adjust_grid_cell(cell, delta);   /* brightness / volume / torch */
            } else {
                int col = cell % GRID_COLS;
                int next_col = col + delta;
                if (next_col >= 0 && next_col < GRID_COLS) {
                    s_panel_cursor += delta;
                }
            }
            ui_redraw();
        } else {
            int next = s_panel_cursor + delta;
            if (next >= 0 && next < rows) {
                s_panel_cursor = next;
                ui_redraw();
            }
        }
    } else if (ev->code == KEY_CENTER || ev->code == KEY_LSOFT) {
        /* Track hold for long-press clear-all */
        uint32_t now_ms = veebha_hal_uptime_ms();
        if (!s_enter_held) {
            s_enter_held = true;
            s_enter_down_ms = now_ms;
        } else if ((now_ms - s_enter_down_ms) > 700u && s_panel_cursor < ongoing_off + fit) {
            int cleared = veebha_notif_count();
            veebha_notif_clear();
            veebha_badge_msg_clear();
            veebha_badge_missed_clear();
            s_panel_cursor = 0;
            if (cleared > 0)
                ui_toast("Notifications cleared", 1200);
            ui_redraw();
            s_enter_held = false;
            return;
        }

        if (s_panel_cursor < ongoing_off + fit) {
            if (s_panel_cursor < ongoing_off) {
                veebha_panel_close();
                veebha_app_music_open();
                return;
            }
            veebha_notif_t n;
            if (veebha_notif_get(s_panel_cursor - ongoing_off, &n)) {
                void (*open_app)(void) = n.open_app;
                veebha_panel_close();
                if (open_app) open_app();
                return;
            }
        } else {
            activate_grid_cell(s_panel_cursor - grid_cursor0);
            ui_redraw();
        }
    } else if (ev->code == KEY_RSOFT || ev->code == KEY_HASH || ev->code == KEY_END) {
        veebha_panel_close();
    }
}

static screen_t s_panel_screen = {
    .title   = "Quick Settings",
    .left    = "Open",
    .center  = "Select",
    .right   = "Close",
    .draw    = panel_draw,
    .key     = panel_key,
    .overlay = true
};

void veebha_panel_open(void)
{
    if (s_panel_active) return;
    s_panel_active = true;
    s_panel_cursor = 0;
    ui_push(&s_panel_screen);
}

void veebha_panel_close(void)
{
    if (!s_panel_active) return;
    s_panel_active = false;
    ui_pop();
}

void veebha_panel_toggle(void)
{
    if (s_panel_active)
        veebha_panel_close();
    else
        veebha_panel_open();
}

bool veebha_panel_is_open(void)
{
    return s_panel_active;
}

static void apply_qs_brightness(int step_1_to_5)
{
    if (step_1_to_5 < 1) step_1_to_5 = 1;
    if (step_1_to_5 > 5) step_1_to_5 = 5;
    s_qs_brightness = step_1_to_5;
#if BOARD_HAS_HAL_SYS_STATS
    static const uint8_t s_step_to_pmd[6] = { 0, 1, 2, 4, 6, 7 };
    sys_power_set_brightness(s_step_to_pmd[step_1_to_5]);
#endif
}
