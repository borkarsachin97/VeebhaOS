/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Core User Interface & Drawing Interfaces
 * SPDX-License-Identifier: MIT
 */
#ifndef VEEBHA_UI_H
#define VEEBHA_UI_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "boards/board_config.h"
#include "veebha_font.h"
#include "veebha_icons.h"

/* ---- Display dimensions from board config ------------------------------- */
#ifndef LCD_WIDTH
#define LCD_WIDTH  CONFIG_DISP_HOR_RES
#endif

#ifndef LCD_HEIGHT
#define LCD_HEIGHT CONFIG_DISP_VER_RES
#endif

/* RGB565 frame back buffer: flat array allocated per board */
extern uint16_t g_veebha_framebuffer[LCD_WIDTH * LCD_HEIGHT];
#define lcd_fb g_veebha_framebuffer

/* Fast RGB565 Packer */
#define RGB(r, g, b) ((uint16_t)((((r) & 0xf8) << 8) | (((g) & 0xfc) << 3) | ((b) >> 3)))

/* ---- Standard Viewport Metrics ------------------------------------------ */
#define UI_STATUS_H   16
#define UI_TITLE_H    18
#define UI_SOFT_H     20
#define UI_TOP        (UI_STATUS_H + UI_TITLE_H)
#define UI_BOTTOM     (LCD_HEIGHT - UI_SOFT_H)
#define UI_CONTENT_H  (UI_BOTTOM - UI_TOP)
#define UI_ROW_H      22                /* Height of a list card row */
#define UI_PAD        4                 /* Screen horizontal margin */
#define UI_RADIUS     3                 /* Subtle rounded rectangle radius */

/* ---- Theme Palette (runtime-swappable, 3 curated presets) --------------- */
typedef enum {
    THEME_DARK_AMBER = 0,   /* default */
    THEME_OLED_BLACK,       /* pure-black, amber accents */
    THEME_HIGH_CONTRAST,    /* black/white, max legibility */
    THEME_COUNT
} ui_theme_id_t;

typedef struct {
    uint16_t bg;
    uint16_t bar;
    uint16_t title;
    uint16_t card;
    uint16_t card_hi;
    uint16_t text;
    uint16_t dim;
    uint16_t accent;
    uint16_t sel_text;
    uint16_t on_hi;      /* text/icon color on a selected C_CARD_HI background */
    uint16_t ok;
    uint16_t warn;
    uint16_t bad;
    uint16_t cyan;
    uint16_t divider;
    uint8_t  card_fill;     /* 0 = cards are outline-only (true-black battery save) */
} ui_theme_t;

extern ui_theme_t g_theme;
extern int g_theme_id;

void        ui_theme_apply(int id);
const char *ui_theme_name(int id);
int         ui_theme_count(void);

/* Color macros resolve to the active theme (no static-init use). */
#define C_BG       (g_theme.bg)
#define C_BAR      (g_theme.bar)
#define C_TITLE    (g_theme.title)
#define C_CARD     (g_theme.card)
#define C_CARD_HI  (g_theme.card_hi)
#define C_TEXT     (g_theme.text)
#define C_DIM      (g_theme.dim)
#define C_ACCENT   (g_theme.accent)
#define C_SEL_TEXT (g_theme.sel_text)
#define C_ON_HI    (g_theme.on_hi)
#define C_OK       (g_theme.ok)
#define C_WARN     (g_theme.warn)
#define C_BAD      (g_theme.bad)
#define C_ERR      C_BAD
#define C_CYAN     (g_theme.cyan)
#define C_DIVIDER  (g_theme.divider)
#define C_CARDS_FILLED (g_theme.card_fill)

/* Absolute / semantic colors (not theme-swapped). */
#define C_WHITE    RGB(255, 255, 255)
#define C_BLACK    RGB(0, 0, 0)
#define C_TORCH    RGB(255, 215, 0)     /* Torch/flashlight warm yellow */

/* App badge pill (unread SMS / missed calls). Draws nothing when count <= 0. */
void ui_badge_draw(int x, int y, int count);

/* Theme-aware card background: filled in normal themes, outline-only in
 * outline mode (true-black OLED), and always a solid accent when selected. */
void ui_card_bg(int x, int y, int w, int h, bool sel);

/* Font Selection Enums */
enum {
    FONT_SMALL,
    FONT_LARGE,
    FONT_BODY,
    FONT_HUGE
};

/* ---- Keypad Event Packet ----------------------------------------------- */
enum {
    KEY_DIAL   = 0x01,
    KEY_END    = 0x02,
    KEY_UP     = 0x04,
    KEY_DOWN   = 0x05,
    KEY_LEFT   = 0x06,
    KEY_RIGHT  = 0x07,
    KEY_LSOFT  = 0x08,
    KEY_RSOFT  = 0x09,
    KEY_CENTER = 0x0d,
    KEY_HASH   = 0x23,
    KEY_STAR   = 0x2a,
    KEY_0      = 0x30,
    KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9,
    KEY_HS_CENTER = 0x70,
    KEY_HS_PLUS   = 0x71,
    KEY_HS_MINUS  = 0x72
};

typedef struct key_event {
    uint8_t  code;
    uint8_t  down;                      /* 1 = press, 0 = release */
    uint32_t time;                      /* Timestamp in milliseconds */
} key_event_t;

/* Graph rendering flags for gfx_graph_ex */
#define GFX_GRAPH_GRID  (1u << 0)
#define GFX_GRAPH_AREA  (1u << 1)
#define GFX_GRAPH_AUTO  (1u << 2)

/* ---- Core GFX Primitives (veebha_gfx.c) --------------------------------- */
void gfx_fill(int x, int y, int w, int h, uint16_t c);
void gfx_hline(int x, int y, int w, uint16_t c);
void gfx_rect(int x, int y, int w, int h, uint16_t c);

/* Decode one UTF-8 codepoint, advancing *s. Returns 0 at end of string. */
uint16_t utf8_next(const char **s);

/* Blit a 4-bit alpha bitmap (font glyph / icon) into the framebuffer. */
void gfx_alpha_map(int x, int y, int w, int h, const uint8_t *bits, uint16_t c);
void gfx_line(int x0, int y0, int x1, int y1, uint16_t c);
int  gfx_text(int x, int y, const char *s, uint16_t c, int font, int scale, int max_w);
int  gfx_text_width(const char *s, int font, int scale);
int  gfx_text_centered(int y, const char *s, uint16_t c, int font, int scale);
int  gfx_text_height(int font, int scale);
void gfx_round(int x, int y, int w, int h, int r, uint16_t c);
void gfx_round_alpha(int x, int y, int w, int h, int r, uint16_t c, int alpha);
void gfx_shade(int x, int y, int w, int h, uint16_t c, int alpha);
void gfx_icon(int x, int y, const veebha_icon_t *icon, uint16_t c);
void gfx_icon_2x(int x, int y, const veebha_icon_t *icon, uint16_t c);
void gfx_blit(int x, int y, int w, int h, const uint16_t *px);
void gfx_bar(int x, int y, int w, int h, int value, int max, uint16_t c);
void gfx_switch(int x, int y, bool on);
int  gfx_pill(int x, int y, const char *text, uint16_t bg, uint16_t fg);
int  gfx_graph(int x, int y, int w, int h, const uint16_t *v, int n, int head, int max, uint16_t c);
int  gfx_graph_ex(int x, int y, int w, int h, const uint16_t *v, int n, int head,
                  int max, uint16_t c, uint32_t flags,
                  int *out_min, int *out_max, int *out_last);

/* ---- Screen Navigation Model (veebha_ui.c) ------------------------------ */
typedef struct screen screen_t;
struct screen {
    const char *title;
    const char *left, *center, *right;                  /* Softkey labels */
    void (*enter)(screen_t *s);                         /* Screen activated */
    void (*leave)(screen_t *s);                         /* Screen deactivated */
    void (*draw)(screen_t *s);                          /* Render viewport */
    void (*key)(screen_t *s, const key_event_t *ev);    /* Handle input */
    void (*tick)(screen_t *s);                          /* Periodic tick */
    void *data;
    bool free_on_pop;                                   /* Auto-free on pop */
    uint32_t tick_ms;                                   /* 0 = 1000 ms default */
    void *app;
    bool overlay;                                       /* Render over parent */
    int (*badge)(screen_t *s);                          /* Badge count shown beside right softkey */
};

/* Screen Modes */
#define UI_MODE_FULL      1u    /* Fullscreen: suppresses top/bottom chrome */
#define UI_MODE_RAW_KEYS  2u    /* Raw key mode: passes every press/release without filter */
#define UI_MODE_AWAKE     4u    /* Keep display awake while keys are pressed */

void ui_push(screen_t *s);
void ui_pop(void);
void ui_home(void);
void ui_redraw(void);
void ui_refresh(void);
int  ui_depth(void);
screen_t *ui_top(void);
void ui_screen_mode(screen_t *s, unsigned flags);
bool ui_need_frame(uint32_t now_ms);                    /* Check dirty / tick schedule */
void ui_run_frame(void);                                /* Render single tick/frame */
void ui_handle_key(const key_event_t *ev);
bool ui_is_locked(void);
void ui_set_locked(bool v);
void ui_lock_screen_open(void);

/* ---- Interactive Widgets (veebha_widgets.c) ----------------------------- */
typedef struct {
    int count, sel, top;
    void (*item)(void *ctx, int i, char *text, int tn, char *detail, int dn);
    void *ctx;
    const veebha_icon_t *(*icon)(void *ctx, int i);
    int (*toggle)(void *ctx, int i);
} list_t;

void list_draw(list_t *l);
bool list_key(list_t *l, const key_event_t *ev);

void ui_confirm(const char *title, const char *message, void (*yes)(void));
void ui_message(const char *title, const char *message);
void ui_text_view(const char *title, const char *text);
void ui_choose(const char *title, const char *const *options, int n, int current,
               void (*picked)(int i, void *ctx), void *ctx);
void ui_kv(int x, int y, int w, const char *label, const char *value, uint16_t c);
void ui_toast(const char *msg, uint32_t duration_ms);

/* Multi-tap text editor */
void ui_text_edit(const char *title, const char *initial, int max, bool multiline,
                  void (*done)(const char *text, void *ctx), void *ctx);

/* Native Applications */
void veebha_app_messages_open(void);
void veebha_app_contacts_open(void);
void veebha_phone_log_open(void);
void veebha_deva_demo_draw(int x, int y);
void veebha_app_sms_compose(const char *to_name, const char *to_number);
void veebha_app_tools_open(void);
void veebha_app_brick_game_open(void);
void veebha_app_music_open(void);
void veebha_app_files_open(void);
void veebha_app_sysinfo_open(void);
void veebha_app_notes_open(void);
void veebha_app_alarm_open(void);
void veebha_app_recorder_open(void);
void veebha_app_radio_open(void);
void veebha_app_snake_open(void);
void veebha_app_usb_open(void);
void veebha_app_monitor_open(void);
void veebha_app_graphs_open(void);
void veebha_app_camera_open(void);
void veebha_app_img_open(void);
void veebha_app_img_open_file(const char *path);
bool veebha_img_load_thumb(const char *path, uint16_t *dst, int dst_w, int dst_h);
void veebha_app_reader_open(void);
void veebha_app_reader_open_file(const char *path);

/* Aggregated multi-frame ui_draw profiler (zero cost when enabled == false) */
typedef struct {
    bool     enabled;
    uint32_t frames;
    uint32_t ui_total_ticks;
    uint32_t bg_clear_ticks;
    uint32_t screen_draw_ticks;
    uint32_t bars_ticks;
    uint32_t status_hw_ticks;
    uint32_t status_draw_ticks;
    uint32_t text_ticks,      text_calls;
    uint32_t icon_ticks,      icon_calls;
    uint32_t round_ticks,     round_calls;
    uint32_t fill_ticks,      fill_calls;
    uint32_t other_gfx_ticks, other_gfx_calls;
} veebha_draw_prof_t;

extern veebha_draw_prof_t g_veebha_draw_prof;

#ifdef __cplusplus
}
#endif

#endif /* VEEBHA_UI_H */
