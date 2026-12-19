/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Music Player Application (Native Direct Framebuffer)
 * Now playing screen with 60x60 album art, seek, volume overlay,
 * repeat/shuffle toggles, and real SD Card MP3/WAV hardware playback.
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_ui.h"
#include <stdio.h>
#include <string.h>

#if BOARD_HAS_FATFS
#include "ff.h"
extern bool veebha_sd_ensure_mounted(void);
#endif
#if BOARD_HAS_HAL_AUDIO_PLAYER
#include "audio_player.h"
#include "hal_ana_abb.h"
#endif

typedef struct {
    char title[64];
    char path[128];
    const char *artist;
    int duration_sec;
} track_t;

#define MAX_SD_TRACKS 24

static track_t s_tracks[MAX_SD_TRACKS] = {
    { "Metta & Nirvana",   "/Metta.mp3",    "VeebhaOS Soundscapes", 185 },
    { "Chiptune Journey",  "/Chiptune.mp3", "8-Bit Retro Lab",     140 },
    { "MIPS Beat Symphony","/MIPSBeat.mp3", "RDA8809 XCPU",        210 },
    { "FreeRTOS Pulse",    "/Pulse.mp3",    "Silicon Harmonics",   160 },
    { "Midnight Drive",    "/Midnight.mp3", "Synthwave Dream",     195 },
    { "Low-Power Groove",  "/Groove.mp3",   "LPS Standby Band",    172 },
};

static int s_track_count = 6;
#if BOARD_HAS_FATFS && BOARD_HAS_HAL_AUDIO_PLAYER
static bool s_has_sd_tracks = false;
#endif

typedef enum {
    REPEAT_OFF = 0,
    REPEAT_ALL,
    REPEAT_ONE,
    REPEAT_MODE_COUNT
} repeat_mode_t;

static int  s_cur_track    = 0;
static int  s_progress_sec = 0;
static bool s_playing      = false;
static bool s_shuffle      = false;
static repeat_mode_t s_repeat = REPEAT_ALL;
static int  s_volume       = 4; /* 1..5 */
static int  s_vol_timer    = 0; /* countdown frames for volume overlay */

static screen_t s_np_screen;
static screen_t s_queue_screen;
static list_t   s_queue_list;

#if BOARD_HAS_FATFS && BOARD_HAS_HAL_AUDIO_PLAYER
static bool is_audio_file(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (!dot || dot == name) return false;
    char ext[8];
    size_t i = 0;
    for (const char *p = dot + 1; *p && i < sizeof(ext) - 1; p++) {
        ext[i++] = (*p >= 'A' && *p <= 'Z') ? (char)(*p + 32) : *p;
    }
    ext[i] = '\0';
    return (strcmp(ext, "mp3") == 0) ||
           (strcmp(ext, "wav") == 0) ||
           (strcmp(ext, "flac") == 0);
}

static void scan_dir_for_audio(const char *dir_path)
{
    DIR dir;
    FILINFO fno;
    if (f_opendir(&dir, dir_path) != FR_OK) return;
    while (s_track_count < MAX_SD_TRACKS) {
        if (f_readdir(&dir, &fno) != FR_OK || fno.fname[0] == 0)
            break;
        if (fno.fattrib & AM_DIR)
            continue;
        if (is_audio_file(fno.fname)) {
            strncpy(s_tracks[s_track_count].title, fno.fname, sizeof(s_tracks[0].title) - 1);
            s_tracks[s_track_count].title[sizeof(s_tracks[0].title) - 1] = '\0';
            if (strcmp(dir_path, "/") == 0)
                snprintf(s_tracks[s_track_count].path, sizeof(s_tracks[0].path), "/%s", fno.fname);
            else
                snprintf(s_tracks[s_track_count].path, sizeof(s_tracks[0].path), "%s/%s", dir_path, fno.fname);
            s_tracks[s_track_count].artist = "SD Card Audio";
            s_tracks[s_track_count].duration_sec = (fno.fsize > 16000) ? (int)(fno.fsize / 16000) : 120;
            s_track_count++;
        }
    }
    f_closedir(&dir);
}

static void refresh_sd_tracks(void)
{
    if (!veebha_sd_ensure_mounted()) return;
    int prev_count = s_track_count;
    s_track_count = 0;
    scan_dir_for_audio("/My Music");
    scan_dir_for_audio("/Music");
    scan_dir_for_audio("/Audio");
    scan_dir_for_audio("/");
    if (s_track_count > 0) {
        s_has_sd_tracks = true;
        if (s_cur_track >= s_track_count) s_cur_track = 0;
    } else {
        s_track_count = prev_count;
    }
    s_queue_list.count = s_track_count;
}
#endif

static void start_current_track(void)
{
    s_progress_sec = 0;
#if BOARD_HAS_FATFS && BOARD_HAS_HAL_AUDIO_PLAYER
    if (s_has_sd_tracks && s_track_count > 0) {
        audio_player_init();
        if (audio_player_play(s_tracks[s_cur_track].path)) {
            s_playing = true;
        }
    }
#else
    s_playing = true;
#endif
    s_np_screen.center = s_playing ? "Pause" : "Play";
}

/* ---- Now Playing Screen ------------------------------------------------- */

#define ART_SIZE 60
static uint16_t s_art_buf[ART_SIZE * ART_SIZE];
static char     s_art_track[128] = {0};
static bool     s_art_valid = false;

static void music_try_load_album_art(const char *track_path)
{
    if (!track_path || !track_path[0]) {
        s_art_valid = false;
        s_art_track[0] = '\0';
        return;
    }
    if (strcmp(s_art_track, track_path) == 0)
        return;

    snprintf(s_art_track, sizeof(s_art_track), "%s", track_path);
    s_art_valid = false;

    char dir[128];
    const char *slash = strrchr(track_path, '/');
    if (slash && slash > track_path) {
        size_t dl = (size_t)(slash - track_path);
        if (dl >= sizeof(dir)) dl = sizeof(dir) - 1;
        memcpy(dir, track_path, dl);
        dir[dl] = '\0';
    } else {
        dir[0] = '\0';
    }

    static const char *const candidates[] = {
        "cover.jpg", "cover.jpeg", "cover.bmp",
        "folder.jpg", "Folder.jpg", "COVER.JPG", "COVER.BMP"
    };
    char art_path[160];
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        snprintf(art_path, sizeof(art_path), "%s/%s", dir, candidates[i]);
        if (veebha_img_load_thumb(art_path, s_art_buf, ART_SIZE, ART_SIZE)) {
            s_art_valid = true;
            return;
        }
    }
}

static void draw_album_art(int cx, int cy, const char *track_path)
{
    /* 60x60 Album Art Frame */
    int x = cx - 30;
    int y = cy - 30;
    music_try_load_album_art(track_path);

    gfx_round(x - 1, y - 1, 62, 62, 6, C_CARD);
    if (s_art_valid) {
        gfx_blit(x, y, ART_SIZE, ART_SIZE, s_art_buf);
        return;
    }

    gfx_round(x, y, 60, 60, 6, C_CARD);
    gfx_round(x + 2, y + 2, 56, 56, 4, C_BG);

    /* Vinyl record decorative circles */
    gfx_round(x + 6, y + 6, 48, 48, 24, C_CARD);
    gfx_round(x + 15, y + 15, 30, 30, 15, C_BG);
    gfx_round(x + 22, y + 22, 16, 16, 8, C_ACCENT);

    /* Music icon centered in vinyl hub */
    gfx_icon(cx - VEEBHA_ICON_SIZE / 2, cy - VEEBHA_ICON_SIZE / 2, &icon_music, C_WHITE);
}

static void np_draw(screen_t *s)
{
    (void)s;
    const track_t *t = &s_tracks[s_cur_track];
    int w = LCD_WIDTH - 2 * UI_PAD;
    int dur_sec = t->duration_sec > 0 ? t->duration_sec : 180;
    const char *title_str = t->title;
    const char *art_path = t->path;

#if BOARD_HAS_HAL_AUDIO_PLAYER
    if (audio_player_is_active()) {
        audio_player_status_t st = audio_player_get_status();
        s_playing = (st.state == PLAYER_STATE_PLAYING);
        s_np_screen.center = s_playing ? "Pause" : "Play";
        s_progress_sec = (int)st.elapsed_seconds;
        if (st.total_seconds > 0) dur_sec = (int)st.total_seconds;
        if (st.filename[0]) title_str = st.filename;
        s_volume = (st.volume + 2) / 3;
        if (s_volume < 1) s_volume = 1;
        if (s_volume > 5) s_volume = 5;
    }
#endif

    /* 1. Album Art Center Piece */
    int art_y = UI_TOP + 40;
    draw_album_art(LCD_WIDTH / 2, art_y, art_path);

#if BOARD_HAS_HAL_AUDIO_PLAYER
    if (audio_player_is_active()) {
        audio_player_status_t st = audio_player_get_status();
        const char *fmt = (st.format == PLAYER_FORMAT_FLAC) ? "FLAC" :
                          (st.format == PLAYER_FORMAT_MP3)  ? "MP3"  :
                          (st.format == PLAYER_FORMAT_WAV)  ? "WAV"  : "PCM";
        uint16_t fcol = (st.format == PLAYER_FORMAT_FLAC) ? C_CYAN :
                        (st.format == PLAYER_FORMAT_MP3)  ? C_ACCENT : C_OK;
        gfx_pill(UI_PAD + 4, UI_TOP + 6, fmt, fcol, C_SEL_TEXT);
        if (st.sample_rate > 0) {
            char sr[16];
            snprintf(sr, sizeof(sr), "%u.%uk",
                     (unsigned)(st.sample_rate / 1000u),
                     (unsigned)((st.sample_rate % 1000u) / 100u));
            gfx_pill(LCD_WIDTH - UI_PAD - 4 - gfx_text_width(sr, FONT_SMALL, 1) - 8,
                     UI_TOP + 6, sr, C_CARD, C_DIM);
        }
    }
#endif

    /* Volume Overlay Bar (visible for ~2 seconds after adjusting Up/Down) */
    if (s_vol_timer > 0) {
        s_vol_timer--;
        int vy = art_y + 36;
        gfx_round(UI_PAD + 16, vy, w - 32, 16, 4, C_CARD);
        gfx_icon(UI_PAD + 20, vy + 2, &icon_speaker, C_ACCENT);
        gfx_bar(UI_PAD + 36, vy + 6, w - 64, 4, s_volume, 5, C_ACCENT);
    }

    /* 2. Track Title & Artist */
    int meta_y = art_y + 42;
    gfx_text_centered(meta_y, title_str, C_TEXT, FONT_BODY, 1);
    gfx_text_centered(meta_y + 14, t->artist, C_DIM, FONT_SMALL, 1);

    /* 3. Progress Bar & Timestamps */
    int prog_y = meta_y + 30;
    gfx_bar(UI_PAD + 10, prog_y, w - 20, 4, s_progress_sec, dur_sec, C_ACCENT);

    char time_buf[32];
    snprintf(time_buf, sizeof(time_buf), "%02d:%02d", s_progress_sec / 60, s_progress_sec % 60);
    gfx_text(UI_PAD + 10, prog_y + 7, time_buf, C_DIM, FONT_SMALL, 1, 0);

    snprintf(time_buf, sizeof(time_buf), "%02d:%02d", dur_sec / 60, dur_sec % 60);
    int rem_w = gfx_text_width(time_buf, FONT_SMALL, 1);
    gfx_text(LCD_WIDTH - UI_PAD - 10 - rem_w, prog_y + 7, time_buf, C_DIM, FONT_SMALL, 1, 0);

    /* 4. Playback Mode Badges: Shuffle / Repeat / State */
    int badge_y = prog_y + 22;
    const char *state_str = s_playing ? "> PLAY" : "|| PAUSE";
    uint16_t state_col = s_playing ? C_OK : C_DIM;
    gfx_text_centered(badge_y, state_str, state_col, FONT_BODY, 1);

    const char *rep_str = (s_repeat == REPEAT_ALL) ? "# Rep:All" :
                          (s_repeat == REPEAT_ONE) ? "# Rep:1" : "# Rep:Off";
    gfx_text(UI_PAD + 10, badge_y + 1, rep_str, (s_repeat != REPEAT_OFF) ? C_ACCENT : C_DIM, FONT_SMALL, 1, 0);

    const char *shuf_str = s_shuffle ? "* Shuf" : "* Norm";
    int shuf_w = gfx_text_width(shuf_str, FONT_SMALL, 1);
    gfx_text(LCD_WIDTH - UI_PAD - 10 - shuf_w, badge_y + 1, shuf_str, s_shuffle ? C_ACCENT : C_DIM, FONT_SMALL, 1, 0);
}

static void np_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (ev->code == KEY_CENTER) {
#if BOARD_HAS_HAL_AUDIO_PLAYER
        if (audio_player_is_active()) {
            audio_player_toggle_pause();
            s_playing = (audio_player_get_status().state == PLAYER_STATE_PLAYING);
#if BOARD_HAS_FATFS
        } else if (s_has_sd_tracks) {
            start_current_track();
#endif
        } else {
            s_playing = !s_playing;
        }
#else
        s_playing = !s_playing;
#endif
        s_np_screen.center = s_playing ? "Pause" : "Play";
        ui_redraw();
    } else if (ev->code == KEY_LEFT) {
        if (s_progress_sec > 3) {
            s_progress_sec = 0;
        } else {
            s_cur_track = (s_cur_track > 0) ? (s_cur_track - 1) : (s_track_count - 1);
        }
        start_current_track();
        ui_redraw();
    } else if (ev->code == KEY_RIGHT) {
        s_cur_track = (s_cur_track + 1) % s_track_count;
        start_current_track();
        ui_redraw();
    } else if (ev->code == KEY_UP) {
        if (s_volume < 5) s_volume++;
#if BOARD_HAS_HAL_AUDIO_PLAYER
        audio_player_set_volume((UINT8)(s_volume * 3));
#endif
        s_vol_timer = 20;
        ui_redraw();
    } else if (ev->code == KEY_DOWN) {
        if (s_volume > 1) s_volume--;
#if BOARD_HAS_HAL_AUDIO_PLAYER
        audio_player_set_volume((UINT8)(s_volume * 3));
#endif
        s_vol_timer = 20;
        ui_redraw();
    } else if (ev->code == KEY_STAR) {
        s_shuffle = !s_shuffle;
        ui_redraw();
    } else if (ev->code == KEY_HASH) {
        s_repeat = (repeat_mode_t)((s_repeat + 1) % REPEAT_MODE_COUNT);
        ui_redraw();
    } else if (ev->code == KEY_LSOFT) {
        ui_push(&s_queue_screen);
    } else if (ev->code == KEY_RSOFT) {
        ui_pop();
    }
}

/* ---- Queue / Playlist View ---------------------------------------------- */

static void queue_item(void *ctx, int i, char *text, int tn, char *detail, int dn)
{
    (void)ctx;
    if (i < 0 || i >= s_track_count) return;
    snprintf(text, (size_t)tn, "%d. %s", i + 1, s_tracks[i].title);
    snprintf(detail, (size_t)dn, "%02d:%02d", s_tracks[i].duration_sec / 60, s_tracks[i].duration_sec % 60);
}

static const veebha_icon_t *queue_icon(void *ctx, int i)
{
    (void)ctx;
    return (i == s_cur_track) ? &icon_play : &icon_music;
}

static list_t s_queue_list = {
    .count = 6,
    .item  = queue_item,
    .icon  = queue_icon
};

static void queue_draw(screen_t *s)
{
    (void)s;
    list_draw(&s_queue_list);
}

static void queue_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (list_key(&s_queue_list, ev)) {
        ui_redraw();
        return;
    }

    if (ev->code == KEY_CENTER) {
        s_cur_track = s_queue_list.sel;
        start_current_track();
        ui_pop(); /* Return to Now Playing */
    } else if (ev->code == KEY_RSOFT) {
        ui_pop();
    }
}

static screen_t s_np_screen = {
    .title   = "Now Playing",
    .left    = "Queue",
    .center  = "Play",
    .right   = "Back",
    .draw    = np_draw,
    .key     = np_key,
    .tick_ms = 1000
};

static screen_t s_queue_screen = {
    .title  = "Track Queue",
    .left   = NULL,
    .center = "Play",
    .right  = "Back",
    .draw   = queue_draw,
    .key    = queue_key
};

void veebha_app_music_open(void)
{
#if BOARD_HAS_FATFS && BOARD_HAS_HAL_AUDIO_PLAYER
    if (!s_has_sd_tracks) {
        refresh_sd_tracks();
    }
#endif
#if BOARD_HAS_HAL_AUDIO_PLAYER
    s_playing = audio_player_is_active() && (audio_player_get_status().state == PLAYER_STATE_PLAYING);
#endif
    s_np_screen.center = s_playing ? "Pause" : "Play";
    ui_push(&s_np_screen);
}
