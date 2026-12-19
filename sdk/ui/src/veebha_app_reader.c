/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Streaming TXT / Markdown E-Book Reader (Native Direct Framebuffer)
 * Streams a sliding byte window directly from FatFs or POSIX so multi-megabyte
 * books use only a few hundred bytes of RAM. Saves per-file reading bookmarks
 * via VDB1 (db_get_int / db_set_int).
 *
 * Controls:
 *   UP / LEFT   : Previous page
 *   DOWN / RIGHT: Next page
 *   5 / CENTER  : Toggle font size (Small <-> Body)
 *   # / LSOFT   : Toggle HUD progress bar
 *   RSOFT / END : Save bookmark and exit
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_ui.h"
#include "veebha_db.h"
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>

#if BOARD_HAS_FATFS
#include "ff.h"
extern bool veebha_sd_ensure_mounted(void);
#endif

#define READER_BUF_SIZE   2048
#define READER_MAX_HIST   32
#define READER_MAX_LINES  24
#define READER_LINE_LEN   64

static char     s_path[192];
static char     s_title[48];
static char     s_bmk_key[32];
static uint32_t s_file_size = 0;
static uint32_t s_page_off = 0;
static uint32_t s_next_off = 0;
static uint32_t s_hist[READER_MAX_HIST];
static int      s_hist_top = 0;
static bool     s_small_font = false;
static bool     s_show_hud = true;
static bool     s_loaded = false;
static bool     s_is_md = false;
static char     s_err[64];

static uint8_t  s_win[READER_BUF_SIZE];
static uint32_t s_win_len = 0;

static char     s_lines[READER_MAX_LINES][READER_LINE_LEN];
static uint8_t  s_line_kind[READER_MAX_LINES]; /* 0=body, 1=heading, 2=bullet */
static int      s_line_count = 0;

static screen_t s_reader_screen;

/* Short stable hash for VDB1 bookmark key (<= 24 chars) */
static void make_bmk_key(const char *path, char *out, size_t n)
{
    uint32_t h = 2166136261u;
    for (const char *p = path; *p; p++) {
        h ^= (uint8_t)*p;
        h *= 16777619u;
    }
    snprintf(out, n, "rbm.%08x", (unsigned)h);
}

static bool is_md_path(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (!dot) return false;
    char e0 = dot[1], e1 = dot[2], e2 = dot[3];
    if (e0 >= 'A' && e0 <= 'Z') e0 = (char)(e0 + 32);
    if (e1 >= 'A' && e1 <= 'Z') e1 = (char)(e1 + 32);
    return (e0 == 'm' && e1 == 'd' && e2 == '\0');
}

static void save_bookmark(void)
{
    if (!s_loaded || !s_bmk_key[0]) return;
    db_set_int(s_bmk_key, (int)s_page_off);
    db_save_file(NULL);
}

static bool read_window(uint32_t offset)
{
    s_win_len = 0;
    if (!s_path[0]) return false;

#if BOARD_HAS_FATFS
    if (!veebha_sd_ensure_mounted()) {
        snprintf(s_err, sizeof(s_err), "SD card not mounted");
        return false;
    }
    FIL f;
    if (f_open(&f, s_path, FA_READ) != FR_OK) {
        snprintf(s_err, sizeof(s_err), "Cannot open file");
        return false;
    }
    s_file_size = (uint32_t)f_size(&f);
    if (offset > s_file_size) offset = 0;
    f_lseek(&f, (FSIZE_t)offset);
    UINT br = 0;
    FRESULT fr = f_read(&f, s_win, sizeof(s_win), &br);
    f_close(&f);
    if (fr != FR_OK) {
        snprintf(s_err, sizeof(s_err), "SD read error");
        return false;
    }
    s_win_len = (uint32_t)br;
#else
    FILE *f = fopen(s_path, "rb");
    if (!f) {
        snprintf(s_err, sizeof(s_err), "Cannot open file");
        return false;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    s_file_size = (sz > 0) ? (uint32_t)sz : 0;
    if (offset > s_file_size) offset = 0;
    fseek(f, (long)offset, SEEK_SET);
    s_win_len = (uint32_t)fread(s_win, 1, sizeof(s_win), f);
    fclose(f);
#endif
    s_err[0] = '\0';
    return true;
}

static void layout_page(void)
{
    s_line_count = 0;
    int font = s_small_font ? FONT_SMALL : FONT_BODY;
    int line_h = s_small_font ? 12 : 14;
    int hud_h = s_show_hud ? 12 : 0;
    int avail_h = UI_CONTENT_H - 6 - hud_h;
    int max_rows = avail_h / line_h;
    if (max_rows > READER_MAX_LINES) max_rows = READER_MAX_LINES;
    if (max_rows < 1) max_rows = 1;

    int max_w = LCD_WIDTH - 2 * UI_PAD - 4;
    uint32_t pos = 0;

    while (s_line_count < max_rows && pos < s_win_len) {
        char *dst = s_lines[s_line_count];
        uint8_t kind = 0;

        /* Skip stray CR */
        if (s_win[pos] == '\r') { pos++; continue; }

        /* Blank paragraph line */
        if (s_win[pos] == '\n') {
            dst[0] = '\0';
            s_line_kind[s_line_count++] = 0;
            pos++;
            continue;
        }

        /* Lightweight Markdown prefix styling at start of paragraph */
        if (s_is_md) {
            if (s_win[pos] == '#') {
                kind = 1;
                while (pos < s_win_len && s_win[pos] == '#') pos++;
                while (pos < s_win_len && s_win[pos] == ' ') pos++;
            } else if ((s_win[pos] == '-' || s_win[pos] == '*') &&
                       pos + 1 < s_win_len && s_win[pos + 1] == ' ') {
                kind = 2;
                pos += 2;
            }
        }

        int len = 0;
        int last_space_len = -1;
        uint32_t last_space_pos = pos;
        int start_pos = (int)pos;
        char probe[READER_LINE_LEN];

        if (kind == 2) {
            dst[len++] = '*';
            dst[len++] = ' ';
        }

        while (pos < s_win_len && len < READER_LINE_LEN - 1) {
            unsigned char c = s_win[pos];
            if (c == '\r') { pos++; continue; }
            if (c == '\n') { pos++; break; }
            if (c == '\t') c = ' ';
            if (c < 0x20 || c > 0x7E) c = ' ';
            /* Strip inline Markdown emphasis characters lightly */
            if (s_is_md && (c == '`' || c == '*')) {
                pos++;
                continue;
            }

            memcpy(probe, dst, (size_t)len);
            probe[len] = (char)c;
            probe[len + 1] = '\0';
            if (gfx_text_width(probe, font, 1) > max_w) {
                if (last_space_len > (kind == 2 ? 2 : 0)) {
                    len = last_space_len;
                    pos = last_space_pos;
                } else if (len == (kind == 2 ? 2 : 0) && (int)pos == start_pos) {
                    dst[len++] = (char)c;
                    pos++;
                }
                break;
            }

            dst[len++] = (char)c;
            pos++;
            if (c == ' ') {
                last_space_len = len - 1;
                last_space_pos = pos;
            }
        }

        while (len > 0 && dst[len - 1] == ' ') len--;
        dst[len] = '\0';
        s_line_kind[s_line_count++] = kind;
    }

    s_next_off = s_page_off + pos;
    if (s_next_off > s_file_size) s_next_off = s_file_size;
}

static void load_page(uint32_t offset)
{
    s_page_off = offset;
    if (read_window(offset)) {
        s_loaded = true;
        layout_page();
    } else {
        s_loaded = false;
        s_line_count = 0;
    }
}

static void reader_draw(screen_t *s)
{
    (void)s;
    gfx_rect(0, UI_TOP, LCD_WIDTH, UI_CONTENT_H, C_BG);

    if (!s_loaded) {
        gfx_round(UI_PAD, UI_TOP + 24, LCD_WIDTH - 2 * UI_PAD, 72, UI_RADIUS, C_CARD);
        gfx_text_centered(UI_TOP + 42, "Reader", C_ACCENT, FONT_BODY, 1);
        gfx_text_centered(UI_TOP + 62, s_err[0] ? s_err : "No file opened", C_DIM, FONT_SMALL, 1);
        gfx_text_centered(UI_TOP + 76, "Open .txt/.md in Files", C_DIM, FONT_SMALL, 1);
        return;
    }

    int font = s_small_font ? FONT_SMALL : FONT_BODY;
    int line_h = s_small_font ? 12 : 14;
    int y = UI_TOP + 4;

    for (int i = 0; i < s_line_count; i++) {
        uint16_t col = C_TEXT;
        if (s_line_kind[i] == 1) col = C_ACCENT;
        else if (s_line_kind[i] == 2) col = C_CYAN;
        if (s_lines[i][0])
            gfx_text(UI_PAD + 2, y, s_lines[i], col, font, 1, 0);
        y += line_h;
    }

    if (s_show_hud) {
        int hy = UI_BOTTOM - 11;
        gfx_rect(0, hy, LCD_WIDTH, 11, C_CARD);
        uint32_t pct = (s_file_size > 0) ? ((s_next_off * 100u) / s_file_size) : 100u;
        if (pct > 100u) pct = 100u;
        char hud[40];
        snprintf(hud, sizeof(hud), "%u%%  %s  5:Size", (unsigned)pct, s_small_font ? "Sm" : "Md");
        gfx_text(UI_PAD, hy + 1, hud, C_DIM, FONT_SMALL, 1, 0);
        gfx_bar(LCD_WIDTH - 48 - UI_PAD, hy + 4, 48, 3, (int)pct, 100, C_ACCENT);
    }
}

static void reader_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (ev->code == KEY_RSOFT || ev->code == KEY_END) {
        save_bookmark();
        ui_pop();
        return;
    }
    if (!s_loaded) return;

    if (ev->code == KEY_DOWN || ev->code == KEY_RIGHT || ev->code == KEY_8 || ev->code == KEY_6) {
        if (s_next_off < s_file_size) {
            if (s_hist_top < READER_MAX_HIST) {
                s_hist[s_hist_top++] = s_page_off;
            } else {
                memmove(s_hist, s_hist + 1, sizeof(s_hist[0]) * (READER_MAX_HIST - 1));
                s_hist[READER_MAX_HIST - 1] = s_page_off;
            }
            load_page(s_next_off);
            ui_redraw();
        }
    } else if (ev->code == KEY_UP || ev->code == KEY_LEFT || ev->code == KEY_2 || ev->code == KEY_4) {
        if (s_hist_top > 0) {
            load_page(s_hist[--s_hist_top]);
            ui_redraw();
        } else if (s_page_off > 0) {
            uint32_t back = (s_page_off > 200u) ? (s_page_off - 200u) : 0u;
            load_page(back);
            ui_redraw();
        }
    } else if (ev->code == KEY_CENTER || ev->code == KEY_5) {
        s_small_font = !s_small_font;
        layout_page();
        ui_redraw();
    } else if (ev->code == KEY_HASH || ev->code == KEY_LSOFT) {
        s_show_hud = !s_show_hud;
        layout_page();
        ui_redraw();
    }
}

static void reader_leave(screen_t *s)
{
    (void)s;
    save_bookmark();
}

static screen_t s_reader_screen = {
    .title  = "Reader",
    .left   = "HUD",
    .center = "Size",
    .right  = "Back",
    .draw   = reader_draw,
    .key    = reader_key,
    .leave  = reader_leave
};

void veebha_app_reader_open_file(const char *path)
{
    if (!path || !path[0]) {
        veebha_app_reader_open();
        return;
    }
    snprintf(s_path, sizeof(s_path), "%s", path);
    const char *base = strrchr(path, '/');
    base = base ? (base + 1) : path;
    snprintf(s_title, sizeof(s_title), "%.47s", base);
    s_reader_screen.title = s_title;
    s_is_md = is_md_path(path);
    s_hist_top = 0;
    s_show_hud = true;

    make_bmk_key(path, s_bmk_key, sizeof(s_bmk_key));
    int saved = db_get_int(s_bmk_key, 0);
    if (saved < 0) saved = 0;
    load_page((uint32_t)saved);
    ui_push(&s_reader_screen);
}

void veebha_app_reader_open(void)
{
    if (s_path[0]) {
        veebha_app_reader_open_file(s_path);
        return;
    }
    s_loaded = false;
    s_err[0] = '\0';
    s_reader_screen.title = "Reader";
    ui_push(&s_reader_screen);
}
