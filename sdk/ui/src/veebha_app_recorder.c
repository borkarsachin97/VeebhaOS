/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Voice Sound Recorder (Native Direct Framebuffer)
 * Dynamic VU meter animation, elapsed timer, gain slider, and recordings library.
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_ui.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    char name[20];
    int duration_sec;
} rec_entry_t;

#define MAX_RECORDINGS 8
static rec_entry_t s_recs[MAX_RECORDINGS] = {
    { "REC0001.WAV", 45 },
    { "REC0002.WAV", 112 },
    { "REC0003.WAV", 18 },
};
static int s_rec_count = 3;

static bool s_recording = false;
static int  s_rec_sec = 0;
static int  s_mic_gain = 8; /* 1..15 */
static int  s_meter_seed = 42;

static screen_t s_recorder_screen;
static screen_t s_recs_list_screen;

/* ---- Recorder View ------------------------------------------------------ */

static void draw_vu_meter(int cx, int cy)
{
    /* 12 EQ bars centered */
    int num_bars = 12;
    int bar_w = 6;
    int gap = 3;
    int total_w = num_bars * (bar_w + gap) - gap;
    int start_x = cx - total_w / 2;
    int max_h = 36;

    for (int i = 0; i < num_bars; i++) {
        int h = 4;
        if (s_recording) {
            /* Pseudo-random dynamic fluctuation */
            s_meter_seed = (s_meter_seed * 1103515245 + 12345) & 0x7FFFFFFF;
            int factor = (s_meter_seed % 100);
            h = 4 + (factor * (max_h - 4)) / 100;
        }
        int bx = start_x + i * (bar_w + gap);
        int by = cy + max_h / 2 - h;
        uint16_t col = (h > 26) ? C_ERR : (h > 18) ? C_ACCENT : C_OK;
        gfx_fill(bx, by, bar_w, h, col);
    }
}

static void recorder_draw(screen_t *s)
{
    (void)s;
    int y = UI_TOP + 16;

    /* Status badge */
    if (s_recording) {
        gfx_text_centered(y, "● RECORDING...", C_ERR, FONT_BODY, 1);
        s_rec_sec++;
    } else {
        gfx_text_centered(y, "■ STANDBY", C_DIM, FONT_BODY, 1);
    }

    /* Big Digital Duration */
    char dur_buf[32];
    snprintf(dur_buf, sizeof(dur_buf), "%02d:%02d", s_rec_sec / 60, s_rec_sec % 60);
    gfx_text_centered(y + 24, dur_buf, C_TEXT, FONT_HUGE, 1);

    /* VU Meter box */
    int card_y = y + 60;
    int w = LCD_WIDTH - 2 * UI_PAD;
    gfx_round(UI_PAD, card_y, w, 50, UI_RADIUS, C_CARD);
    draw_vu_meter(LCD_WIDTH / 2, card_y + 8);

    /* Mic Gain Controller */
    int gy = card_y + 56;
    gfx_round(UI_PAD, gy, w, 28, UI_RADIUS, C_CARD);
    gfx_icon(UI_PAD + 8, gy + 8, &icon_mic, C_ACCENT);

    char gain_buf[24];
    snprintf(gain_buf, sizeof(gain_buf), "Gain: %d/15", s_mic_gain);
    gfx_text(UI_PAD + 24, gy + 8, gain_buf, C_TEXT, FONT_SMALL, 1, 0);
    gfx_bar(UI_PAD + 94, gy + 12, w - 102, 4, s_mic_gain, 15, C_ACCENT);
}

static void recorder_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (ev->code == KEY_CENTER) {
        s_recording = !s_recording;
        if (s_recording) {
            s_rec_sec = 0;
            s_recorder_screen.center = "Stop";
        } else {
            s_recorder_screen.center = "Record";
            if (s_rec_sec > 1 && s_rec_count < MAX_RECORDINGS) {
                snprintf(s_recs[s_rec_count].name, sizeof(s_recs[0].name), "REC%04d.WAV", s_rec_count + 1);
                s_recs[s_rec_count].duration_sec = s_rec_sec;
                s_rec_count++;
            }
        }
        ui_redraw();
    } else if (ev->code == KEY_LEFT) {
        if (s_mic_gain > 1) {
            s_mic_gain--;
            ui_redraw();
        }
    } else if (ev->code == KEY_RIGHT) {
        if (s_mic_gain < 15) {
            s_mic_gain++;
            ui_redraw();
        }
    } else if (ev->code == KEY_LSOFT) {
        ui_push(&s_recs_list_screen);
    } else if (ev->code == KEY_RSOFT) {
        if (s_recording) s_recording = false;
        ui_pop();
    }
}

/* ---- Recordings Library Screen ------------------------------------------ */

static void recs_item(void *ctx, int i, char *text, int tn, char *detail, int dn)
{
    (void)ctx;
    if (i < 0 || i >= s_rec_count) return;
    snprintf(text, (size_t)tn, "%s", s_recs[i].name);
    snprintf(detail, (size_t)dn, "%02d:%02d", s_recs[i].duration_sec / 60, s_recs[i].duration_sec % 60);
}

static const veebha_icon_t *recs_icon(void *ctx, int i)
{
    (void)ctx; (void)i;
    return &icon_record;
}

static list_t s_recs_list = {
    .count = 0,
    .item  = recs_item,
    .icon  = recs_icon
};

static void recs_draw(screen_t *s)
{
    (void)s;
    s_recs_list.count = s_rec_count;
    if (s_rec_count == 0) {
        gfx_text_centered(UI_TOP + 60, "No Recordings", C_TEXT, FONT_BODY, 1);
        return;
    }
    list_draw(&s_recs_list);
}

static void recs_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (s_rec_count > 0 && list_key(&s_recs_list, ev)) {
        ui_redraw();
        return;
    }

    if (ev->code == KEY_CENTER) {
        if (s_rec_count > 0) {
            char msg[64];
            snprintf(msg, sizeof(msg), "Playing %s\n(%d sec)",
                     s_recs[s_recs_list.sel].name,
                     s_recs[s_recs_list.sel].duration_sec);
            ui_message("Playback", msg);
        }
    } else if (ev->code == KEY_RSOFT) {
        ui_pop();
    }
}

static screen_t s_recorder_screen = {
    .title   = "Voice Recorder",
    .left    = "Library",
    .center  = "Record",
    .right   = "Back",
    .draw    = recorder_draw,
    .key     = recorder_key,
    .tick_ms = 100
};

static screen_t s_recs_list_screen = {
    .title  = "Audio Clips",
    .left   = NULL,
    .center = "Play",
    .right  = "Back",
    .draw   = recs_draw,
    .key    = recs_key
};

void veebha_app_recorder_open(void)
{
    s_recording = false;
    s_rec_sec = 0;
    s_recorder_screen.center = "Record";
    ui_push(&s_recorder_screen);
}
