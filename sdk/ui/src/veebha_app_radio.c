/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * FM Radio Application (Native Direct Framebuffer)
 * Analog frequency dial with tuning needle, presets list, auto-seek, and stereo indicator.
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_ui.h"
#include <stdio.h>

#if BOARD_HAS_HAL_FM
#include "hal_fm.h"
#include "hal_ana_abb.h"
#endif

typedef struct {
    int freq_tenths; /* e.g. 983 = 98.3 MHz */
    const char *name;
} station_t;

static const station_t s_stations[] = {
    { 911, "Radio One" },
    { 927, "Big FM" },
    { 935, "Red FM Superhits" },
    { 943, "Radio City" },
    { 983, "Radio Mirchi" },
    { 1007, "AIR Vividh Bharati" },
    { 1040, "Fever FM" },
    { 1072, "Veebha Retro FM" },
};

#define STATION_COUNT ((int)(sizeof(s_stations) / sizeof(s_stations[0])))

#define FM_MIN_TENTHS 870
#define FM_MAX_TENTHS 1080

static int  s_cur_freq = 983; /* 98.3 MHz */
static int  s_fm_vol   = 12;  /* 0..15 */
static bool s_muted    = false;

static screen_t s_radio_screen;
static screen_t s_presets_screen;

static const char *get_station_name(int freq)
{
    for (int i = 0; i < STATION_COUNT; i++) {
        if (s_stations[i].freq_tenths == freq) {
            return s_stations[i].name;
        }
    }
    return "Custom Frequency";
}

/* ---- Frequency Scale & Needle Drawing ----------------------------------- */

static void draw_radio_dial(int x, int y, int w, int h)
{
    gfx_round(x, y, w, h, UI_RADIUS, C_CARD);

    /* Frequency track boundary */
    int scale_x = x + 12;
    int scale_w = w - 24;
    int scale_y = y + 14;

    /* Base line */
    gfx_fill(scale_x, scale_y + 12, scale_w, 2, C_DIM);

    /* Major and minor ticks */
    for (int f = 880; f <= 1080; f += 20) {
        int tx = scale_x + ((f - FM_MIN_TENTHS) * scale_w) / (FM_MAX_TENTHS - FM_MIN_TENTHS);
        gfx_fill(tx, scale_y + 4, 1, 8, C_TEXT);
    }
    for (int f = 890; f <= 1070; f += 20) {
        int tx = scale_x + ((f - FM_MIN_TENTHS) * scale_w) / (FM_MAX_TENTHS - FM_MIN_TENTHS);
        gfx_fill(tx, scale_y + 8, 1, 4, C_DIM);
    }

    /* Red / Accent Tuning Needle */
    int needle_x = scale_x + ((s_cur_freq - FM_MIN_TENTHS) * scale_w) / (FM_MAX_TENTHS - FM_MIN_TENTHS);
    if (needle_x < scale_x) needle_x = scale_x;
    if (needle_x > scale_x + scale_w) needle_x = scale_x + scale_w;
    gfx_fill(needle_x - 1, scale_y - 2, 3, 18, C_ERR);

    /* Scale labels */
    gfx_text(scale_x - 2, y + 30, "88", C_DIM, FONT_SMALL, 1, 0);
    gfx_text(scale_x + scale_w / 2 - 8, y + 30, "98", C_DIM, FONT_SMALL, 1, 0);
    gfx_text(scale_x + scale_w - 14, y + 30, "108", C_DIM, FONT_SMALL, 1, 0);
}

static void radio_draw(screen_t *s)
{
    (void)s;
    int y = UI_TOP + 8;
    int w = LCD_WIDTH - 2 * UI_PAD;

    bool is_stereo = true;
    int rssi = 32;
    const char *route_str = "SPK";
#if BOARD_HAS_HAL_FM
    if (hal_FmIsOpen()) {
        UINT32 hw_khz = hal_FmGetFreq();
        if (hw_khz >= 87000 && hw_khz <= 108000)
            s_cur_freq = (int)(hw_khz / 100);
        is_stereo = hal_FmIsStereo() ? true : false;
        rssi = (int)hal_FmGetRssi();
        route_str = hal_AudIsHeadphoneActive() ? "HP" : "SPK";
    }
#endif

    /* Stereo Badge, RSSI & Audio Route Status */
    char badge_buf[32];
    snprintf(badge_buf, sizeof(badge_buf), "%s %ddB [%s]",
             is_stereo ? "STEREO" : "MONO", rssi, route_str);
    gfx_text(UI_PAD + 4, y, badge_buf, C_ACCENT, FONT_SMALL, 1, 0);

    char vol_buf[20];
    if (s_muted || s_fm_vol == 0)
        snprintf(vol_buf, sizeof(vol_buf), "MUTED");
    else
        snprintf(vol_buf, sizeof(vol_buf), "VOL %d/15", s_fm_vol);
    gfx_text(LCD_WIDTH - UI_PAD - gfx_text_width(vol_buf, FONT_SMALL, 1) - 4, y,
             vol_buf, (s_muted || s_fm_vol == 0) ? C_ERR : C_OK, FONT_SMALL, 1, 0);

    /* Big Digital Frequency */
    char freq_buf[32];
    char int_buf[16];
    snprintf(freq_buf, sizeof(freq_buf), "%d.%d", s_cur_freq / 10, s_cur_freq % 10);
    snprintf(int_buf, sizeof(int_buf), "%d", s_cur_freq / 10);
    gfx_text_centered(y + 14, freq_buf, C_TEXT, FONT_HUGE, 1);
    {
        int total_w = gfx_text_width(freq_buf, FONT_HUGE, 1);
        int int_w   = gfx_text_width(int_buf, FONT_HUGE, 1);
        int dot_x   = (LCD_WIDTH - total_w) / 2 + int_w + 2;
        gfx_fill(dot_x, y + 33, 3, 3, C_TEXT);
    }
    gfx_text_centered(y + 42, "MHz", C_DIM, FONT_SMALL, 1);

    /* Station Name Card */
    int card_y = y + 54;
    gfx_round(UI_PAD, card_y, w, 22, UI_RADIUS, C_CARD);
    gfx_icon(UI_PAD + 8, card_y + 5, &icon_radio, C_ACCENT);
    gfx_text(UI_PAD + 24, card_y + 5, get_station_name(s_cur_freq), C_TEXT, FONT_BODY, 1, 0);

    /* Analog Dial & Needle */
    int dial_y = card_y + 26;
    draw_radio_dial(UI_PAD, dial_y, w, 44);

    /* Controls help card */
    int help_y = dial_y + 48;
    gfx_round(UI_PAD, help_y, w, 28, UI_RADIUS, C_CARD);
    gfx_text_centered(help_y + 4, "L/R:Tune | U/D:Vol | 5:Seek", C_DIM, FONT_SMALL, 1);
    gfx_text_centered(help_y + 15, "*:Spk/HP | 1-8:Preset | 0:Off", C_DIM, FONT_SMALL, 1);
}

static void radio_sync_hw(void)
{
#if BOARD_HAS_HAL_FM
    if (!hal_FmIsOpen()) {
        hal_FmOpen((UINT32)s_cur_freq * 100u);
    } else {
        hal_FmTune((UINT32)s_cur_freq * 100u);
    }
    hal_FmSetVolume(s_muted ? 0 : (UINT8)s_fm_vol);
#endif
}

static void radio_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (ev->code == KEY_LEFT) {
#if BOARD_HAS_HAL_FM
        if (!hal_FmIsOpen()) hal_FmOpen((UINT32)s_cur_freq * 100u);
        hal_FmStepFreq(-100);
        s_cur_freq = (int)(hal_FmGetFreq() / 100);
#else
        if (s_cur_freq > FM_MIN_TENTHS) s_cur_freq--;
#endif
        ui_redraw();
    } else if (ev->code == KEY_RIGHT) {
#if BOARD_HAS_HAL_FM
        if (!hal_FmIsOpen()) hal_FmOpen((UINT32)s_cur_freq * 100u);
        hal_FmStepFreq(+100);
        s_cur_freq = (int)(hal_FmGetFreq() / 100);
#else
        if (s_cur_freq < FM_MAX_TENTHS) s_cur_freq++;
#endif
        ui_redraw();
    } else if (ev->code == KEY_UP) {
        if (s_fm_vol < 15) s_fm_vol++;
        s_muted = false;
        s_radio_screen.center = "Mute";
#if BOARD_HAS_HAL_FM
        hal_FmSetVolume((UINT8)s_fm_vol);
#endif
        ui_redraw();
    } else if (ev->code == KEY_DOWN) {
        if (s_fm_vol > 0) s_fm_vol--;
#if BOARD_HAS_HAL_FM
        hal_FmSetVolume(s_muted ? 0 : (UINT8)s_fm_vol);
#endif
        ui_redraw();
    } else if (ev->code == KEY_5) {
#if BOARD_HAS_HAL_FM
        if (!hal_FmIsOpen()) hal_FmOpen((UINT32)s_cur_freq * 100u);
        hal_FmSeek(TRUE);
        s_cur_freq = (int)(hal_FmGetFreq() / 100);
#else
        for (int i = 0; i < STATION_COUNT; i++) {
            if (s_stations[i].freq_tenths > s_cur_freq) {
                s_cur_freq = s_stations[i].freq_tenths;
                break;
            }
        }
#endif
        ui_redraw();
    } else if (ev->code >= KEY_1 && ev->code <= KEY_8) {
        int idx = ev->code - KEY_1;
        if (idx >= 0 && idx < STATION_COUNT) {
            s_cur_freq = s_stations[idx].freq_tenths;
            s_muted = false;
            s_radio_screen.center = "Mute";
            radio_sync_hw();
            ui_redraw();
        }
    } else if (ev->code == KEY_STAR) {
#if BOARD_HAS_HAL_FM
        HAL_AUD_ROUTE_T r = hal_AudGetRoute();
        r = (r == HAL_AUD_ROUTE_SPEAKER) ? HAL_AUD_ROUTE_HEADPHONE : HAL_AUD_ROUTE_SPEAKER;
        hal_AudSetRoute(r);
#endif
        ui_redraw();
    } else if (ev->code == KEY_0) {
#if BOARD_HAS_HAL_FM
        hal_FmClose();
#endif
        ui_pop();
    } else if (ev->code == KEY_CENTER) {
        s_muted = !s_muted;
        s_radio_screen.center = s_muted ? "Unmute" : "Mute";
        radio_sync_hw();
        ui_redraw();
    } else if (ev->code == KEY_LSOFT) {
        ui_push(&s_presets_screen);
    } else if (ev->code == KEY_RSOFT) {
        ui_pop();
    }
}

/* ---- Station Presets Screen --------------------------------------------- */

static void presets_item(void *ctx, int i, char *text, int tn, char *detail, int dn)
{
    (void)ctx;
    if (i < 0 || i >= STATION_COUNT) return;
    snprintf(text, (size_t)tn, "%s", s_stations[i].name);
    snprintf(detail, (size_t)dn, "%d.%d MHz", s_stations[i].freq_tenths / 10, s_stations[i].freq_tenths % 10);
}

static const veebha_icon_t *presets_icon(void *ctx, int i)
{
    (void)ctx;
    return (s_stations[i].freq_tenths == s_cur_freq) ? &icon_play : &icon_radio;
}

static list_t s_presets_list = {
    .count = STATION_COUNT,
    .item  = presets_item,
    .icon  = presets_icon
};

static void presets_draw(screen_t *s)
{
    (void)s;
    list_draw(&s_presets_list);
}

static void presets_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (list_key(&s_presets_list, ev)) {
        ui_redraw();
        return;
    }

    if (ev->code == KEY_CENTER) {
        s_cur_freq = s_stations[s_presets_list.sel].freq_tenths;
        s_muted = false;
        s_radio_screen.center = "Mute";
        radio_sync_hw();
        ui_pop();
    } else if (ev->code == KEY_RSOFT) {
        ui_pop();
    }
}

static screen_t s_radio_screen = {
    .title   = "FM Radio",
    .left    = "Presets",
    .center  = "Mute",
    .right   = "Back",
    .draw    = radio_draw,
    .key     = radio_key,
    .tick_ms = 500
};

static screen_t s_presets_screen = {
    .title  = "Favorite Stations",
    .left   = NULL,
    .center = "Tune",
    .right  = "Back",
    .draw   = presets_draw,
    .key    = presets_key
};

void veebha_app_radio_open(void)
{
    s_radio_screen.center = s_muted ? "Unmute" : "Mute";
    radio_sync_hw();
    ui_push(&s_radio_screen);
}
