/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Native Home Screen and Main Application Menu
 * Wire up all ported applications: Messages, Contacts, Tools, Music, Files, Games, Settings.
 *
 * SPDX-License-Identifier: MIT
 */
#include "veebha_ui.h"
#include "veebha_db.h"
#include "veebha_notif.h"
#include "veebha_font.h"
#include "sdk/include/veebha_hal.h"
#include <stdio.h>
#include <time.h>

#if BOARD_HAS_HAL_CALENDAR
#include "hal_calendar.h"
#endif
#if BOARD_HAS_HAL_PMD
#include "hal_pmd.h"
#endif
#if BOARD_HAS_HAL_TORCH
#include "hal_torch.h"
#endif
#if BOARD_HAS_HAL_USB
#include "usb_cdc.h"
#endif
#if BOARD_HAS_HAL_SYS_STATS
#include "hal_backlight.h"
#include "sys_stats.h"
#endif
#if BOARD_HAS_HAL_AUDIO_PLAYER
#include "audio_player.h"
#endif
#if BOARD_HAS_HAL_TIMER
#include "timer.h"
#endif

static void home_format_clock(char *time_buf, size_t tn, char *date_buf, size_t dn)
{
#if BOARD_HAS_HAL_CALENDAR
    static const char *const s_mon_names[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    hal_calendar_time_t tm;
    if (hal_CalendarGetTime(&tm)) {
        const char *wd = hal_CalendarGetWeekdayName(tm.wDay);
        const char *mn = (tm.month >= 1 && tm.month <= 12) ? s_mon_names[tm.month - 1] : "Nov";
        snprintf(time_buf, tn, "%02u:%02u", (unsigned)tm.hour, (unsigned)tm.min);
        snprintf(date_buf, dn, "%s, %02u %s %u",
                 wd, (unsigned)tm.day, mn, (unsigned)tm.year);
    } else {
        snprintf(time_buf, tn, "13:30");
        snprintf(date_buf, dn, "Tue, 10 Nov 2026");
    }
#else
    time_t raw = time(NULL);
    struct tm *t = localtime(&raw);
    if (t) {
        snprintf(time_buf, tn, "%02d:%02d", t->tm_hour, t->tm_min);
        strftime(date_buf, dn, "%a, %d %b %Y", t);
    } else {
        snprintf(time_buf, tn, "10:00");
        snprintf(date_buf, dn, "Mon, 10 Nov 2026");
    }
#endif
}

/* Forward external app launch entrypoints */
extern void veebha_app_messages_open(void);
extern void veebha_app_contacts_open(void);
extern void veebha_app_tools_open(void);
extern void veebha_app_sysinfo_open(void);
extern void veebha_app_music_open(void);
extern void veebha_app_files_open(void);
extern void veebha_app_brick_game_open(void);
extern void veebha_app_chip8_open(void);
extern void veebha_app_gb_open(void);
extern void veebha_app_nes_open(void);
extern void veebha_app_j2me_open(void);
extern void veebha_app_mgr_gui_open(void);
extern void veebha_app_camera_open(void);

/* Forward screen declarations */
static screen_t s_home_screen;
static screen_t s_menu_screen;
static screen_t s_settings_screen;
void ui_lock_screen_open(void);
static void recent_push(const char *name, const veebha_icon_t *icon, void (*open)(void));
void veebha_quickswitch_open(void);

/* ---- Idle / Home Screen ------------------------------------------------- */

/* If card geometry, opacity, order, or unconditional drawing changes, the
 * optional viewport preclear must be reviewed or disabled. */
#define HOME_CARD_HEIGHT 40
#define READY_CARD_Y     (UI_TOP + 100)
#define STATUS_STRIP_Y   (UI_TOP + 74)

static int s_home_sel = -1; /* -1 = none, 0 = actionable card */

static void home_card_draw(int y, const veebha_icon_t *icon, const char *label, const char *value,
                           int level, int max, uint16_t bar_color, bool sel)
{
    int x = UI_PAD, w = LCD_WIDTH - 2 * UI_PAD;

    ui_card_bg(x, y, w, HOME_CARD_HEIGHT, sel);
    if (sel) {
        gfx_fill(x, y + 3, 3, HOME_CARD_HEIGHT - 6, C_ACCENT);
    }
    gfx_icon(x + 6, y + 4, icon, sel ? C_ON_HI : C_ACCENT);
    gfx_text(x + 24, y + 5, label, sel ? C_ON_HI : C_TEXT, FONT_BODY, 1, w - 30);
    int vw = gfx_text_width(value, FONT_SMALL, 1);
    gfx_text(x + w - 6 - vw, y + 6, value, sel ? C_ON_HI : C_DIM, FONT_SMALL, 1, 0);

    if (max > 0)
        gfx_bar(x + 6, y + 21, w - 12, 3, level, max, bar_color);
}

/* Compact one-line status strip: battery + link status, bounded inside screen width. */
static void home_status_strip(const char *bat_txt, const veebha_icon_t *link_icon,
                              const char *net_txt, uint16_t bat_col)
{
    const int max_w = LCD_WIDTH - 2 * UI_PAD;
    const int icon_w = VEEBHA_ICON_SIZE;
    int gap_icon = 3;
    int gap = 10;

    int bat_w = gfx_text_width(bat_txt, FONT_SMALL, 1);
    int net_w = gfx_text_width(net_txt, FONT_SMALL, 1);
    int total = icon_w + gap_icon + bat_w + gap + icon_w + gap_icon + net_w;
    if (total > max_w) {
        gap = 5;
        gap_icon = 2;
        total = icon_w + gap_icon + bat_w + gap + icon_w + gap_icon + net_w;
    }
    int net_max = 0;
    if (total > max_w) {
        int avail = max_w - (icon_w + gap_icon + bat_w + gap + icon_w + gap_icon);
        net_max = avail > 16 ? avail : 16;
        total = max_w;
    }

    int x = (LCD_WIDTH - total) / 2;
    if (x < UI_PAD) x = UI_PAD;
    int y = STATUS_STRIP_Y;
    int ty = y + (icon_w - gfx_text_height(FONT_SMALL, 1)) / 2;

    gfx_icon(x, y, &icon_power, bat_col);
    x += icon_w + gap_icon;
    gfx_text(x, ty, bat_txt, C_DIM, FONT_SMALL, 1, 0);
    x += bat_w + gap;

    gfx_icon(x, y, link_icon ? link_icon : &icon_sim, C_OK);
    x += icon_w + gap_icon;
    gfx_text(x, ty, net_txt, C_DIM, FONT_SMALL, 1, net_max);
}

static bool s_home_theme_loaded = false;

static void home_draw(screen_t *s)
{
    (void)s;
    if (!s_home_theme_loaded) {
        s_home_theme_loaded = true;
        int saved = db_get_int("disp.theme", THEME_DARK_AMBER);
        /* Migration: the old 5-preset build stored Light=2 / Cool Cyan=4.
         * Anything outside the current 3 presets falls back to the default. */
        if (saved < 0 || saved >= THEME_COUNT) {
            saved = THEME_DARK_AMBER;
            db_set_int("disp.theme", saved);
        }
        if (saved != g_theme_id) ui_theme_apply(saved);
        extern void veebha_panel_load_profile(void);
        veebha_panel_load_profile();
    }

    char time_buf[16];
    char date_buf[32];
    char bat_buf[40];
    int bat_pct = 85;
    bool charging_now = false;
    uint16_t bat_col = C_OK;

    home_format_clock(time_buf, sizeof(time_buf), date_buf, sizeof(date_buf));

#if BOARD_HAS_HAL_PMD
    bat_pct = (int)hal_PmdGetBatteryPercent();
    UINT16 mv = hal_PmdGetBatteryMv();
    BOOL chg = hal_PmdIsChargerPlugged();
    snprintf(bat_buf, sizeof(bat_buf), "%d%% %u.%02uV",
             bat_pct, (unsigned)(mv / 1000), (unsigned)((mv % 1000) / 10));
    charging_now = chg ? true : false;
    bat_col = chg ? C_ACCENT : (bat_pct > 20 ? C_OK : C_BAD);
#else
    snprintf(bat_buf, sizeof(bat_buf), "85%% | 4.15V");
    charging_now = false;
#endif

    /* Large Digital Clock */
    gfx_text_centered(UI_TOP + 12, time_buf, C_TEXT, FONT_HUGE, 1);
    gfx_text_centered(UI_TOP + 46, date_buf, C_DIM, FONT_BODY, 1);

    /* Compact status strip: icons, not full-height rows */
    veebha_sys_metrics_t sysm;
    veebha_hal_get_sys_metrics(&sysm);
    veebha_status_info_t st;
    veebha_hal_get_status(&st);
#if BOARD_HAS_HAL_USB
    const char *link_txt = (usb_cdc_get_state() == USB_STATE_CONFIGURED) ? "USB CDC" :
                           (st.usb_conn ? "USB VBUS" : "No SIM");
    const veebha_icon_t *link_ic = st.usb_conn ? &icon_usb : &icon_sim;
    home_status_strip(bat_buf, link_ic, link_txt, bat_col);
#else
    home_status_strip(bat_buf, st.usb_conn ? &icon_usb : &icon_sim,
                      st.usb_conn ? "USB" : "Jio 4G", bat_col);
#endif

    /* Single contextual actionable card */
    if (sysm.audio_active) {
        char audio_lbl[24], audio_val[24];
        snprintf(audio_lbl, sizeof(audio_lbl), "%s", sysm.audio_playing ? "Now Playing" : "Paused");
        snprintf(audio_val, sizeof(audio_val), "%s %02u:%02u",
                 sysm.audio_format,
                 (unsigned)(sysm.audio_elapsed_s / 60u),
                 (unsigned)(sysm.audio_elapsed_s % 60u));
        int max_s = (sysm.audio_total_s > 0) ? (int)sysm.audio_total_s : 100;
        int cur_s = (sysm.audio_total_s > 0) ? (int)sysm.audio_elapsed_s : 50;
        home_card_draw(READY_CARD_Y, &icon_music, audio_lbl, audio_val, cur_s, max_s,
                       sysm.audio_playing ? C_CYAN : C_DIM, s_home_sel == 0);
    } else if (charging_now) {
        home_card_draw(READY_CARD_Y, &icon_power, "Charging", "Battery care active", bat_pct, 100,
                       C_ACCENT, s_home_sel == 0);
    } else {
        home_card_draw(READY_CARD_Y, &icon_apps, "VeebhaOS", "Ready  * Recent", 0, 0,
                       C_ACCENT, s_home_sel == 0);
    }

    /* Softkey hint reflects selection */
    s_home_screen.center = (s_home_sel == 0) ? "Open" : "Menu";
    s_home_screen.left   = "Menu";
    s_home_screen.right  = "Contacts";

}

/* Missed-call badge on the Contacts shortcut (right softkey) */
static int home_badge(screen_t *s)
{
    (void)s;
    return veebha_badge_missed_get();
}

#ifdef VEEBHA_HOME_CLEAR_OPT
/* Skip clearing only the middle bands that home_draw will later replace
 * completely with opaque card pixels. All corners remain cleared because
 * their antialiased coverage blends with the background. */
bool veebha_home_clear_viewport(screen_t *s)
{
    if (s != &s_home_screen || s->draw != home_draw || s->overlay ||
        UI_PAD < 0 || UI_PAD * 2 >= LCD_WIDTH || UI_RADIUS < 0 ||
        UI_RADIUS > 12 || UI_RADIUS * 2 >= HOME_CARD_HEIGHT ||
        UI_RADIUS * 2 >= LCD_WIDTH - 2 * UI_PAD || UI_CONTENT_H <= 0)
        return false;
    const int band_y[] = {READY_CARD_Y};
    int cursor = UI_TOP;
    for (unsigned i = 0; i < sizeof(band_y) / sizeof(band_y[0]); ++i) {
        int top = band_y[i] + UI_RADIUS;
        int bottom = band_y[i] + HOME_CARD_HEIGHT - UI_RADIUS;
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

static void home_open_card(int idx)
{
    veebha_sys_metrics_t sysm;
    veebha_hal_get_sys_metrics(&sysm);

    switch (idx) {
    case 0:
        if (sysm.audio_active) {
            recent_push("Music", &icon_music, veebha_app_music_open);
            veebha_app_music_open();
        } else {
            ui_push(&s_menu_screen);
        }
        break;
    default:
        ui_push(&s_menu_screen);
        break;
    }
}

static void home_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (ev->code == KEY_UP || ev->code == KEY_DOWN) {
        s_home_sel = (s_home_sel == 0) ? -1 : 0;
        return;
    } else if (ev->code == KEY_CENTER) {
        if (s_home_sel >= 0) home_open_card(s_home_sel);
        else ui_push(&s_menu_screen);
        return;
    } else if (ev->code == KEY_LSOFT) {
        ui_push(&s_menu_screen);
        return;
    } else if (ev->code == KEY_DIAL) {
        veebha_app_music_open();
        return;
    } else if (ev->code == KEY_STAR) {
        /* Quick shortcut: open recent/app switcher */
        veebha_quickswitch_open();
        return;
    } else if (ev->code == KEY_END) {
        ui_lock_screen_open();
        return;
    } else if (ev->code == KEY_RSOFT) {
        veebha_app_contacts_open();
        return;
    }
}

static screen_t s_home_screen = {
    .title  = "VeebhaOS",
    .left   = "Menu",
    .center = "Menu",
    .right  = "Contacts",
    .draw   = home_draw,
    .key    = home_key,
    .badge  = home_badge
};

/* ---- Main Application Launcher Menu ------------------------------------- */

/* SOS: alert flash + real notification, reachable from the Power menu. */
static void sos_fire(void)
{
    int n = veebha_notif_push("SOS alert", "Emergency alert dispatched (demo)",
                              &icon_info, C_BAD, NULL);
    (void)n;
#if BOARD_HAS_HAL_PMD && BOARD_HAS_HAL_TIMER
    hal_PmdSetVibrator(TRUE);
    timer_delay_ms(400);
    hal_PmdSetVibrator(FALSE);
#endif
    ui_toast("SOS sent", 2000);
}

static void on_power_picked(int choice, void *ctx)
{
    (void)ctx;
    if (choice == 0) ui_lock_screen_open();
    else if (choice == 1) veebha_app_sysinfo_open();
    else if (choice == 2) sos_fire();
}

static void open_power_dialog(void)
{
    static const char *const opts[] = { "Lock keypad", "System info", "SOS alert" };
    ui_choose("Power", opts, 3, 0, on_power_picked, NULL);
}

typedef struct {
    const char *name;
    const char *detail;
    const veebha_icon_t *icon;
    void (*open)(void);
} menu_entry_t;

void veebha_home_open_settings(void)
{
    ui_push(&s_settings_screen);
}

static void open_settings(void)
{
    veebha_home_open_settings();
}

static void on_game_picked(int choice, void *ctx)
{
    (void)ctx;
    if (choice == 0) veebha_app_brick_game_open();
    else if (choice == 1) veebha_app_snake_open();
    else if (choice == 2) veebha_app_chip8_open();
    else if (choice == 3) veebha_app_gb_open();
    else if (choice == 4) veebha_app_nes_open();
    else if (choice == 5) veebha_app_j2me_open();
}

static void open_games_menu(void)
{
    static const char *const games[] = {
        "Brick Breaker", "Retro Snake", "CHIP-8 Console", "Game Boy (GB/GBC)", "NES Console", "Java (J2ME)"
    };
    ui_choose("Select Game", games, 6, 0, on_game_picked, NULL);
}

static const menu_entry_t s_menu_entries[] = {
    { "Messages",    "Inbox & SMS",   &icon_notes,  veebha_app_messages_open },
    { "Contacts",    "Address Book",  &icon_apps,   veebha_app_contacts_open },
    { "Call Log",    "Recent Calls",  &icon_phone,  veebha_phone_log_open },
    { "Music",       "Now Playing",   &icon_music,  veebha_app_music_open },
    { "Camera",      "Live Viewfinder", &icon_screen, veebha_app_camera_open },
    { "FM Radio",    "Stereo Tuner",  &icon_radio,  veebha_app_radio_open },
    { "Voice Rec",   "Audio Notes",   &icon_record, veebha_app_recorder_open },
    { "Notes",       "Memo Pad",      &icon_notes,  veebha_app_notes_open },
    { "Alarms",      "5 Alarms",      &icon_alarm,  veebha_app_alarm_open },
    { "Tools",       "Calc & Timer",  &icon_tools,  veebha_app_tools_open },
    { "My Apps",     "Dynamic RAM",   &icon_apps,   veebha_app_mgr_gui_open },
    { "Games",       "Arcade Hub",    &icon_play,   open_games_menu },
    { "Files",       "SD Card VFS",   &icon_folder, veebha_app_files_open },
    { "USB Shell",   "Agent & Debug", &icon_usb,    veebha_app_usb_open },
    { "Settings",    "Configuration", &icon_gear,   open_settings },
    { "Monitor",     "Live CPU & RAM", &icon_chart,  veebha_app_monitor_open },
    { "Graph View",  "Live Charts",    &icon_chart,  veebha_app_graphs_open },
    { "Sys Info",    "MIPS & Kernel",  &icon_cpu,    veebha_app_sysinfo_open },
    { "Power",       "Reboot / Off",  &icon_power,  open_power_dialog },
};

#define MENU_COLS 3
#define MENU_ROWS 3
#define MENU_PER_PAGE (MENU_COLS * MENU_ROWS)

static int s_menu_sel = 0; /* remembered across opens */

static int menu_count(void)
{
    return (int)(sizeof(s_menu_entries) / sizeof(s_menu_entries[0]));
}

static void menu_enter(screen_t *s)
{
    (void)s;
    int count = menu_count();
    if (s_menu_sel < 0 || s_menu_sel >= count) s_menu_sel = 0;
}

static void menu_draw(screen_t *s)
{
    (void)s;
    const int cols = MENU_COLS;
    const int rows = MENU_ROWS;
    const int per  = MENU_PER_PAGE;
    const int count = menu_count();
    const int pages = (count + per - 1) / per;
    int page = s_menu_sel / per;
    if (page < 0) page = 0;
    if (page >= pages) page = pages - 1;
    int start = page * per;

    int area_y = UI_TOP + 2;
    int area_h = UI_CONTENT_H - 10; /* room for page dots */
    int cell_w = (LCD_WIDTH - 2 * UI_PAD) / cols;
    int cell_h = area_h / rows;
    int grid_w = cell_w * cols;
    int grid_x = (LCD_WIDTH - grid_w) / 2;

    for (int i = 0; i < per; i++) {
        int idx = start + i;
        if (idx >= count) break;
        int rr = i / cols;
        int cc = i % cols;
        int x = grid_x + cc * cell_w;
        int y = area_y + rr * cell_h;
        bool sel = (idx == s_menu_sel);

        if (sel) {
            gfx_round(x + 1, y + 2, cell_w - 2, cell_h - 4, UI_RADIUS, C_ACCENT);
        } else {
            ui_card_bg(x + 1, y + 2, cell_w - 2, cell_h - 4, false);
        }

        uint16_t fg = sel ? C_SEL_TEXT : C_TEXT;
        uint16_t ic = sel ? C_SEL_TEXT : C_ACCENT;
        const veebha_icon_t *icon = s_menu_entries[idx].icon;
        const int big_sz = VEEBHA_ICON_SIZE * 2;
        int icon_x = x + (cell_w - big_sz) / 2;
        int icon_y = y + 5;
        if (icon) gfx_icon_2x(icon_x, icon_y, icon, ic);

        /* App badges (unread SMS / missed calls) */
        {
            int badge = 0;
            if (idx == 0) badge = veebha_badge_msg_get();         /* Messages */
            else if (idx == 2) badge = veebha_badge_missed_get(); /* Call Log (missed ledger) */
            if (badge > 0) {
                char b[4];
                snprintf(b, sizeof(b), badge > 9 ? "9+" : "%d", badge);
                int bw = gfx_text_width(b, FONT_SMALL, 1) + 6;
                int bx = icon_x + big_sz - 4;
                if (bx + bw > x + cell_w - 3) bx = x + cell_w - 3 - bw;
                int by = icon_y - 1;
                gfx_round(bx, by, bw, 11, 5, C_BAD);
                gfx_text(bx + 3, by + 2, b, C_WHITE, FONT_SMALL, 1, 0);
            }
        }

        const char *name = s_menu_entries[idx].name;
        int tw = gfx_text_width(name, FONT_SMALL, 1);
        int tx = x + (cell_w - tw) / 2;
        if (tx < x + 3) tx = x + 3;
        gfx_text(tx, y + cell_h - 14, name, fg, FONT_SMALL, 1, cell_w - 6);
    }

    /* page dots */
    if (pages > 1) {
        int dot_y = UI_TOP + UI_CONTENT_H - 6;
        int total_w = pages * 10 - 4;
        int dot_x = (LCD_WIDTH - total_w) / 2;
        for (int p = 0; p < pages; p++) {
            uint16_t col = (p == page) ? C_ACCENT : C_DIM;
            gfx_round(dot_x + p * 10, dot_y, 6, 4, 1, col);
        }
        /* hint */
        char hint[24];
        snprintf(hint, sizeof(hint), "%d/%d", (page + 1) & 0xFF, pages & 0xFF);
        gfx_text(LCD_WIDTH - UI_PAD - gfx_text_width(hint, FONT_SMALL, 1), dot_y - 2,
                 hint, C_DIM, FONT_SMALL, 1, 0);
    }
}

#define RECENT_MAX 4
typedef struct {
    const char *name;
    const veebha_icon_t *icon;
    void (*open)(void);
} recent_app_t;

static recent_app_t s_recent[RECENT_MAX];
static int s_recent_count = 0;

static void recent_push(const char *name, const veebha_icon_t *icon, void (*open)(void))
{
    if (!name || !open) return;
    int found = -1;
    for (int i = 0; i < s_recent_count; i++) {
        if (s_recent[i].open == open) { found = i; break; }
    }
    if (found >= 0) {
        recent_app_t tmp = s_recent[found];
        for (int j = found; j > 0; j--) s_recent[j] = s_recent[j - 1];
        s_recent[0] = tmp;
        s_recent[0].name = name;
        s_recent[0].icon = icon;
        return;
    }
    int n = s_recent_count < RECENT_MAX ? s_recent_count + 1 : RECENT_MAX;
    for (int j = n - 1; j > 0; j--) s_recent[j] = s_recent[j - 1];
    s_recent[0].name = name;
    s_recent[0].icon = icon;
    s_recent[0].open = open;
    s_recent_count = n;
}

static void qs_item(void *ctx, int i, char *text, int tn, char *detail, int dn)
{
    (void)ctx; (void)detail; (void)dn;
    if (i < 0 || i >= s_recent_count) { if (tn > 0) text[0] = 0; return; }
    snprintf(text, (size_t)tn, "%s", s_recent[i].name ? s_recent[i].name : "");
}

static const veebha_icon_t *qs_icon(void *ctx, int i)
{
    (void)ctx;
    if (i < 0 || i >= s_recent_count) return NULL;
    return s_recent[i].icon;
}

static list_t s_qs_list = { .count = 0, .item = qs_item, .icon = qs_icon };
static screen_t s_quickswitch_screen;

static void qs_draw(screen_t *s)
{
    (void)s;
    if (s_recent_count == 0) {
        gfx_text_centered(UI_TOP + UI_CONTENT_H / 2 - 10, "No recent apps", C_DIM, FONT_BODY, 1);
        gfx_text_centered(UI_TOP + UI_CONTENT_H / 2 + 8, "Open an app from Menu", C_DIM, FONT_SMALL, 1);
        return;
    }
    s_qs_list.count = s_recent_count;
    if (s_qs_list.sel >= s_recent_count) s_qs_list.sel = s_recent_count - 1;
    list_draw(&s_qs_list);
}

static void qs_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;
    if (s_recent_count > 0 && list_key(&s_qs_list, ev)) return;

    if (ev->code == KEY_CENTER || ev->code == KEY_LSOFT) {
        if (s_recent_count > 0 && s_qs_list.sel >= 0 && s_qs_list.sel < s_recent_count) {
            void (*open)(void) = s_recent[s_qs_list.sel].open;
            ui_pop();
            if (open) open();
        }
    } else if (ev->code == KEY_RSOFT || ev->code == KEY_STAR) {
        ui_pop();
    }
}

static screen_t s_quickswitch_screen = {
    .title = "Recent Apps",
    .left = "Open",
    .center = "",
    .right = "Close",
    .draw = qs_draw,
    .key = qs_key
};

void veebha_quickswitch_open(void)
{
    s_qs_list.sel = 0;
    s_qs_list.top = 0;
    s_qs_list.count = s_recent_count;
    ui_push(&s_quickswitch_screen);
}

static void menu_open_selected(void)
{
    int count = menu_count();
    if (s_menu_sel < 0 || s_menu_sel >= count) return;
    if (s_menu_entries[s_menu_sel].open) {
        recent_push(s_menu_entries[s_menu_sel].name, s_menu_entries[s_menu_sel].icon,
                    s_menu_entries[s_menu_sel].open);
        s_menu_entries[s_menu_sel].open();
    } else {
        ui_message(s_menu_entries[s_menu_sel].name, "App launching soon!");
    }
}

static void menu_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    const int cols = MENU_COLS;
    const int rows = MENU_ROWS;
    const int per  = MENU_PER_PAGE;
    const int count = menu_count();
    const int pages = (count + per - 1) / per;
    int page = s_menu_sel / per;
    if (page < 0) page = 0;
    int start = page * per;
    int pos = s_menu_sel - start;
    if (pos < 0) pos = 0;
    int r = pos / cols;
    int c = pos % cols;

    /* number jump 1-9 on current page */
    if (ev->code >= KEY_1 && ev->code <= KEY_9) {
        int idx = start + (int)(ev->code - KEY_1);
        if (idx < count) {
            s_menu_sel = idx;
            menu_open_selected();
        }
        return;
    }

    switch (ev->code) {
    case KEY_LEFT:
        if (c > 0) {
            s_menu_sel--;
        } else if (page > 0) {
            int ni = (page - 1) * per + r * cols + (cols - 1);
            if (ni >= count) ni = count - 1;
            s_menu_sel = ni;
        } else {
            int ni = start + r * cols + (cols - 1);
            if (ni >= count) ni = count - 1;
            s_menu_sel = ni;
        }
        break;
    case KEY_RIGHT:
        if (c < cols - 1 && (s_menu_sel + 1) < count && ((pos + 1) / cols) == r) {
            s_menu_sel++;
        } else if (page < pages - 1) {
            int ni = (page + 1) * per + r * cols;
            if (ni >= count) ni = count - 1;
            s_menu_sel = ni;
        } else {
            s_menu_sel = start + r * cols;
        }
        break;
    case KEY_UP:
        if (r > 0) {
            s_menu_sel -= cols;
        } else if (page > 0) {
            int ni = (page - 1) * per + (rows - 1) * cols + c;
            if (ni >= count) ni = count - 1;
            s_menu_sel = ni;
        } else {
            int ni = start + (rows - 1) * cols + c;
            while (ni >= count && ni >= start + cols) ni -= cols;
            if (ni >= count) ni = count - 1;
            s_menu_sel = ni;
        }
        break;
    case KEY_DOWN:
        if (r < rows - 1 && (s_menu_sel + cols) < count) {
            s_menu_sel += cols;
        } else if (page < pages - 1) {
            int ni = (page + 1) * per + c;
            if (ni >= count) ni = count - 1;
            s_menu_sel = ni;
        } else {
            int ni = start + c;
            if (ni >= count) ni = count - 1;
            s_menu_sel = ni;
        }
        break;
    case KEY_CENTER:
    case KEY_LSOFT:
        menu_open_selected();
        break;
    case KEY_STAR:
        veebha_quickswitch_open();
        return;
    case KEY_RSOFT:
        ui_pop();
        break;
    default:
        return;
    }

    if (s_menu_sel < 0) s_menu_sel = 0;
    if (s_menu_sel >= count) s_menu_sel = count - 1;
}

static screen_t s_menu_screen = {
    .title  = "Main Menu",
    .left   = "Open",
    .center = "",
    .right  = "Back",
    .enter  = menu_enter,
    .draw   = menu_draw,
    .key    = menu_key
};

#ifdef VEEBHA_MENU_CLEAR_OPT
bool veebha_menu_clear_viewport(screen_t *s)
{
    (void)s;
    return false;
}
#endif

/* ---- Settings Screen ----------------------------------------------------- */

static int s_kpled_on = 1;
static int s_vibr_on  = 0;
static int s_idle_on  = 1;
static int s_vol_lvl  = 8;
static int s_bright_idx = 3; /* 0..4 -> 20%, 40%, 60%, 80%, 100% */
static int s_timeout_idx = 0; /* 0..4 -> 15s, 30s, 60s, 120s, Never */

/* Theme names come from ui_theme_name()/ui_theme_count() in veebha_ui.c */
static const char *s_timeout_names[] = { "15 seconds", "30 seconds", "1 minute", "2 minutes", "Never" };
#if BOARD_HAS_HAL_SYS_STATS
static const unsigned s_timeout_secs[] = { 15, 30, 60, 120, 0 };
#endif
static const char *s_bright_names[] = { "20% (Dim)", "40% (Low)", "60% (Med)", "80% (High)", "100% (Max)" };

static void set_audio_vol(int vol)
{
    s_vol_lvl = vol;
#if BOARD_HAS_HAL_AUDIO_PLAYER
    audio_player_set_volume((UINT8)vol);
#endif
    db_set_int("aud.vol", vol);
}

static void on_theme_picked(int choice, void *ctx)
{
    (void)ctx;
    ui_theme_apply(choice);
    db_set_int("disp.theme", g_theme_id);
    ui_redraw();
}

static void pick_theme(void)
{
    static const char *names[THEME_COUNT];
    int n = ui_theme_count();
    if (n > THEME_COUNT) n = THEME_COUNT;
    for (int i = 0; i < n; i++) names[i] = ui_theme_name(i);
    ui_choose("Theme", names, n, g_theme_id, on_theme_picked, NULL);
}

static void on_bright_picked(int choice, void *ctx)
{
    (void)ctx;
    if (choice < 0 || choice > 4) return;
    s_bright_idx = choice;
#if BOARD_HAS_HAL_SYS_STATS
    static const uint8_t s_idx_to_pmd[5] = { 1, 2, 4, 6, 7 };
    sys_power_set_brightness(s_idx_to_pmd[choice]);
    db_set_int("disp.bright", s_idx_to_pmd[choice]);
#else
    db_set_int("disp.bright", choice);
#endif
    ui_redraw();
}

static void on_timeout_picked(int choice, void *ctx)
{
    (void)ctx;
    if (choice < 0 || choice > 4) return;
    s_timeout_idx = choice;
#if BOARD_HAS_HAL_SYS_STATS
    sys_power_set_timeout(s_timeout_secs[choice]);
    db_set_int("disp.timeout", (int32_t)s_timeout_secs[choice]);
#else
    db_set_int("disp.timeout", choice);
#endif
    ui_redraw();
}

static void pick_timeout(void)
{
    ui_choose("Screen Timeout", s_timeout_names, 5, s_timeout_idx, on_timeout_picked, NULL);
}

static void pick_brightness(void)
{
    ui_choose("Display Brightness", s_bright_names, 5, s_bright_idx, on_bright_picked, NULL);
}

static void settings_item(void *ctx, int i, char *text, int tn, char *detail, int dn)
{
    (void)ctx;
#if BOARD_HAS_HAL_SYS_STATS
    {
        uint8_t bl = sys_power_get_brightness();
        if (bl <= 1) s_bright_idx = 0;
        else if (bl <= 2) s_bright_idx = 1;
        else if (bl <= 4) s_bright_idx = 2;
        else if (bl <= 6) s_bright_idx = 3;
        else s_bright_idx = 4;
        s_idle_on = sys_idle_sleep_enabled() ? 1 : 0;
    }
#endif
#if BOARD_HAS_HAL_AUDIO_PLAYER
    s_vol_lvl = (int)audio_player_get_volume();
#endif
    switch (i) {
    /* Display */
    case 0:
        snprintf(text, (size_t)tn, "Theme");
        snprintf(detail, (size_t)dn, "%s", ui_theme_name(g_theme_id));
        break;
    case 1:
        snprintf(text, (size_t)tn, "Brightness");
        snprintf(detail, (size_t)dn, "%d%%", (s_bright_idx + 1) * 20);
        break;
    case 2:
        snprintf(text, (size_t)tn, "Timeout");
        snprintf(detail, (size_t)dn, "%s", s_timeout_names[s_timeout_idx]);
        break;
    /* Sound & input */
    case 3:
        snprintf(text, (size_t)tn, "Audio Volume");
        snprintf(detail, (size_t)dn, "%d/15", s_vol_lvl);
        break;
    case 4:
        snprintf(text, (size_t)tn, "Keypad Light");
        break;
    case 5:
        snprintf(text, (size_t)tn, "Vibrator Motor");
        break;
    /* System */
    case 6:
        snprintf(text, (size_t)tn, "Idle Deep Sleep");
        break;
    case 7:
    default:
        snprintf(text, (size_t)tn, "About VeebhaOS");
        snprintf(detail, (size_t)dn, "v2.0");
        break;
    }
}

static int settings_toggle(void *ctx, int i)
{
    (void)ctx;
#if BOARD_HAS_HAL_PMD
    if (i == 4) return hal_PmdGetKeypadLed() ? 1 : 0;
    if (i == 5) return hal_PmdGetVibrator() ? 1 : 0;
#else
    if (i == 4) return s_kpled_on;
    if (i == 5) return s_vibr_on;
#endif
#if BOARD_HAS_HAL_SYS_STATS
    if (i == 6) return sys_idle_sleep_enabled() ? 1 : 0;
#else
    if (i == 6) return s_idle_on;
#endif
    return -1;
}

static const veebha_icon_t *settings_icon(void *ctx, int i)
{
    (void)ctx;
    switch (i) {
    case 0: return &icon_screen;
    case 1: return &icon_sun;
    case 2: return &icon_power;
    case 3: return &icon_music;
    case 4: return &icon_sun;
    case 5: return &icon_vibrate;
    case 6: return &icon_power;
    case 7: return &icon_info;
    default: return NULL;
    }
}

static list_t s_settings_list = {
    .count  = 8,
    .item   = settings_item,
    .toggle = settings_toggle,
    .icon   = settings_icon
};

static void settings_draw(screen_t *s)
{
    (void)s;
    list_draw(&s_settings_list);
}

static void settings_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (list_key(&s_settings_list, ev))
        return;

    /* Left/Right fine-tunes brightness (row 1) and volume (row 3) in place */
    if (ev->code == KEY_LEFT && s_settings_list.sel == 1 && s_bright_idx > 0) {
        on_bright_picked(s_bright_idx - 1, NULL);
        return;
    } else if (ev->code == KEY_RIGHT && s_settings_list.sel == 1 && s_bright_idx < 4) {
        on_bright_picked(s_bright_idx + 1, NULL);
        return;
    } else if (ev->code == KEY_LEFT && s_settings_list.sel == 3 && s_vol_lvl > 0) {
        set_audio_vol(s_vol_lvl - 1);
        ui_redraw();
        return;
    } else if (ev->code == KEY_RIGHT && s_settings_list.sel == 3 && s_vol_lvl < 15) {
        set_audio_vol(s_vol_lvl + 1);
        ui_redraw();
        return;
    }

    if (ev->code == KEY_CENTER || ev->code == KEY_LSOFT) {
        if (s_settings_list.sel == 0) {
            pick_theme();
        } else if (s_settings_list.sel == 1) {
            pick_brightness();
        } else if (s_settings_list.sel == 2) {
            pick_timeout();
        } else if (s_settings_list.sel == 3) {
            set_audio_vol((s_vol_lvl + 2) % 16);
            ui_redraw();
        } else if (s_settings_list.sel == 4) {
            s_kpled_on = !s_kpled_on;
#if BOARD_HAS_HAL_PMD
            BOOL next_kp = !hal_PmdGetKeypadLed();
            hal_PmdSetKeypadLed(next_kp, 4);
            s_kpled_on = next_kp ? 1 : 0;
#endif
            ui_redraw();
        } else if (s_settings_list.sel == 5) {
            s_vibr_on = !s_vibr_on;
#if BOARD_HAS_HAL_PMD
            BOOL next_vib = !hal_PmdGetVibrator();
            hal_PmdSetVibrator(next_vib);
            s_vibr_on = next_vib ? 1 : 0;
#endif
            ui_redraw();
        } else if (s_settings_list.sel == 6) {
            s_idle_on = !s_idle_on;
#if BOARD_HAS_HAL_SYS_STATS
            sys_idle_sleep_enable(s_idle_on ? TRUE : FALSE);
#endif
            db_set_int("pwr.idle", s_idle_on);
            ui_redraw();
        } else if (s_settings_list.sel == 7) {
            veebha_app_sysinfo_open();
        }
    } else if (ev->code == KEY_RSOFT) {
        ui_pop();
    }
}

static screen_t s_settings_screen = {
    .title  = "Settings",
    .left   = "Select",
    .center = "Toggle",
    .right  = "Back",
    .draw   = settings_draw,
    .key    = settings_key
};

/* ---- Lock Screen -------------------------------------------------------- */

static bool s_lock_armed = false;
static screen_t s_lock_screen;

static void lock_draw(screen_t *s)
{
    (void)s;
    char time_buf[16];
    char date_buf[32];
    home_format_clock(time_buf, sizeof(time_buf), date_buf, sizeof(date_buf));

    gfx_fill(0, UI_TOP, LCD_WIDTH, UI_CONTENT_H, C_BG);
    gfx_text_centered(UI_TOP + 18, time_buf, C_TEXT, FONT_HUGE, 1);
    gfx_text_centered(UI_TOP + 52, date_buf, C_DIM, FONT_BODY, 1);

    gfx_round(UI_PAD + 18, UI_TOP + 84, LCD_WIDTH - 2 * UI_PAD - 36, 38, UI_RADIUS, C_CARD);
    gfx_icon(LCD_WIDTH / 2 - VEEBHA_ICON_SIZE / 2, UI_TOP + 90, &icon_power, s_lock_armed ? C_ACCENT : C_DIM);
    gfx_text_centered(UI_TOP + 108, s_lock_armed ? "Now press *" : "Keypad locked", s_lock_armed ? C_ACCENT : C_DIM, FONT_SMALL, 1);

    gfx_text_centered(UI_TOP + 136, "Unlock: LSK then *", C_DIM, FONT_SMALL, 1);
}

static void lock_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (ev->code == KEY_LSOFT) {
        s_lock_armed = true;
        ui_toast("Now press *", 1200);
        return;
    }
    if (ev->code == KEY_STAR && s_lock_armed) {
        s_lock_armed = false;
        ui_set_locked(false);
        ui_pop();
        ui_toast("Unlocked", 900);
        return;
    }
    s_lock_armed = false;
    ui_toast("Locked: LSK then *", 1200);
}

static screen_t s_lock_screen = {
    .title = "VeebhaOS",
    .left = "Unlock",
    .center = "",
    .right = "",
    .draw = lock_draw,
    .key = lock_key
};

void ui_lock_screen_open(void)
{
    s_lock_armed = false;
    ui_set_locked(true);
    ui_push(&s_lock_screen);
}

/* Public API */
screen_t *veebha_home_get_screen(void)
{
    return &s_home_screen;
}

/* Simulator test hook: reset remembered selection so capture runs are deterministic. */
void veebha_sim_reset_state(void)
{
    s_home_sel = -1;
    s_menu_sel = 0;
}
