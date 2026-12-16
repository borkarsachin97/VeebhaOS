/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Core Framebuffer Drawing Primitives
 * Anti-aliased text, rounded shapes, and integer SWAR alpha blending.
 *
 * SPDX-License-Identifier: MIT
 */
#include "veebha_ui.h"
#include "sdk/include/veebha_hal.h"
#include <string.h>

static inline uint32_t gfx_prof_now(void) { return veebha_hal_prof_ticks(); }

veebha_draw_prof_t g_veebha_draw_prof;
static int s_gfx_prof_depth = 0;

#define GFX_PROF_ENTER() \
    bool _p_active = g_veebha_draw_prof.enabled && (s_gfx_prof_depth == 0); \
    uint32_t _p_t0 = _p_active ? gfx_prof_now() : 0; \
    if (_p_active) s_gfx_prof_depth++

#define GFX_PROF_LEAVE(ticks_field, calls_field) do { \
    if (_p_active) { \
        g_veebha_draw_prof.ticks_field += (gfx_prof_now() - _p_t0); \
        g_veebha_draw_prof.calls_field++; \
        s_gfx_prof_depth--; \
    } \
} while (0)

#define MAX_RADIUS 12

/* Framebuffer definition (32-byte aligned for clean DMA/GOUDA bursts & cachelines) */
#if defined(__GNUC__)
uint16_t g_veebha_framebuffer[LCD_WIDTH * LCD_HEIGHT] __attribute__((aligned(32)));
#else
uint16_t g_veebha_framebuffer[LCD_WIDTH * LCD_HEIGHT];
#endif

/* ---- Fast Integer SWAR RGB565 Blending ---------------------------------- */

static inline uint32_t spread(uint16_t c)
{
    return (c | (uint32_t)c << 16) & 0x07e0f81fu;
}

/* a: 0..32; red, green and blue channels blended in a single multiply */
static inline uint16_t mix(uint16_t bg, uint32_t fg_spread, unsigned a)
{
    uint32_t b = (fg_spread * a + spread(bg) * (32 - a)) >> 5 & 0x07e0f81fu;
    return (uint16_t)(b | b >> 16);
}

/* Precomputed loop-invariant blend constants for fixed coverage alpha */
typedef struct {
    uint32_t fg_scaled;
    uint32_t inv32;
    uint16_t solid;
    unsigned a;
} blend_t;

static inline blend_t blend_prepare(uint32_t fg_spread, unsigned a)
{
    blend_t b;
    b.a         = a;
    b.fg_scaled = fg_spread * a;
    b.inv32     = 32u - a;
    b.solid     = (uint16_t)(fg_spread | (fg_spread >> 16));
    return b;
}

static inline uint16_t blend_apply(uint16_t bg, const blend_t *k)
{
    uint32_t b = (k->fg_scaled + spread(bg) * k->inv32) >> 5 & 0x07e0f81fu;
    return (uint16_t)(b | (b >> 16));
}

static inline void blend_k(int x, int y, const blend_t *k)
{
    if ((unsigned)x >= LCD_WIDTH || (unsigned)y >= LCD_HEIGHT || !k->a)
        return;
    uint16_t *p = &lcd_fb[y * LCD_WIDTH + x];
    *p = (k->a >= 32u) ? k->solid : blend_apply(*p, k);
}

static inline void blend(int x, int y, uint32_t fg, unsigned a)
{
    uint16_t *p;

    if ((unsigned)x >= LCD_WIDTH || (unsigned)y >= LCD_HEIGHT || !a)
        return;
    p = &lcd_fb[y * LCD_WIDTH + x];
    *p = a >= 32 ? (uint16_t)(fg | fg >> 16) : mix(*p, fg, a);
}

static inline unsigned a4to32(unsigned a4)
{
    return a4 * 2 + (a4 >= 8);
}

/* ---- Rectangles & Lines ------------------------------------------------- */

static bool clip(int *x, int *y, int *w, int *h)
{
    if (*x < 0) { *w += *x; *x = 0; }
    if (*y < 0) { *h += *y; *y = 0; }
    if (*x + *w > LCD_WIDTH) *w = LCD_WIDTH - *x;
    if (*y + *h > LCD_HEIGHT) *h = LCD_HEIGHT - *y;
    return *w > 0 && *h > 0;
}

/* Writes two RGB565 pixels per naturally aligned word.  The may_alias
 * type makes the wider access legal when the underlying object is uint16_t.
 * The conservative per-pixel path remains available for comparison. */
#if defined(__GNUC__) && !defined(VEEBHA_GFX_DISABLE_WORD_FILL)
typedef uint32_t gfx_alias_word_t __attribute__((__may_alias__));
#endif
static inline void gfx_fill_span(uint16_t *p, int count, uint16_t color)
{
#if defined(__GNUC__) && !defined(VEEBHA_GFX_DISABLE_WORD_FILL)
    if (count > 0 && ((uintptr_t)p & 3u)) {
        *p++ = color;
        --count;
    }
    uint32_t pair = (uint32_t)color | ((uint32_t)color << 16);
    gfx_alias_word_t *words = (gfx_alias_word_t *)(void *)p;
    while (count >= 2) {
        *words++ = pair;
        count -= 2;
    }
    p = (uint16_t *)(void *)words;
#endif
    while (count-- > 0) *p++ = color;
}

void gfx_fill(int x, int y, int w, int h, uint16_t c)
{
    GFX_PROF_ENTER();
    if (clip(&x, &y, &w, &h)) {
        uint32_t bytes = (uint32_t)w * (uint32_t)h * 2u;
        if (w == LCD_WIDTH && (bytes & 3u) == 0u && bytes >= 4096u) {
            uint16_t *p = lcd_fb + y * LCD_WIDTH;
            if (((uintptr_t)p & 3u) == 0u) {
                uint32_t pair = (uint32_t)c | ((uint32_t)c << 16);
                veebha_hal_fill32(p, pair, bytes);
                GFX_PROF_LEAVE(fill_ticks, fill_calls);
                return;
            }
        }
        for (int j = 0; j < h; j++) {
            uint16_t *p = lcd_fb + (y + j) * LCD_WIDTH + x;
            gfx_fill_span(p, w, c);
        }
    }
    GFX_PROF_LEAVE(fill_ticks, fill_calls);
}

void gfx_line(int x0, int y0, int x1, int y1, uint16_t c)
{
    int dx = (x1 >= x0) ? (x1 - x0) : (x0 - x1);
    int sx = (x0 < x1) ? 1 : -1;
    int dy = -((y1 >= y0) ? (y1 - y0) : (y0 - y1));
    int sy = (y0 < y1) ? 1 : -1;
    int err = dx + dy;

    for (;;) {
        if ((unsigned)x0 < LCD_WIDTH && (unsigned)y0 < LCD_HEIGHT)
            lcd_fb[y0 * LCD_WIDTH + x0] = c;
        if (x0 == x1 && y0 == y1)
            break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void gfx_blit(int x, int y, int w, int h, const uint16_t *px)
{
    GFX_PROF_ENTER();
    int x0 = x, y0 = y;

    if (clip(&x, &y, &w, &h)) {
        for (int j = 0; j < h; j++) {
            memcpy(lcd_fb + (y + j) * LCD_WIDTH + x, px + (y - y0 + j) * w + (x - x0),
                   (size_t)w * sizeof(uint16_t));
        }
    }
    GFX_PROF_LEAVE(other_gfx_ticks, other_gfx_calls);
}

void gfx_hline(int x, int y, int w, uint16_t c)
{
    GFX_PROF_ENTER();
    int h = 1;
    if (clip(&x, &y, &w, &h)) {
        uint16_t *p = lcd_fb + y * LCD_WIDTH + x;
        gfx_fill_span(p, w, c);
    }
    GFX_PROF_LEAVE(fill_ticks, fill_calls);
}

void gfx_rect(int x, int y, int w, int h, uint16_t c)
{
    GFX_PROF_ENTER();
    if (w > 0 && h > 0) {
        gfx_hline(x, y, w, c);
        if (h > 1) {
            gfx_hline(x, y + h - 1, w, c);
            for (int j = y + 1; j < y + h - 1; j++) {
                if ((unsigned)j < LCD_HEIGHT) {
                    if ((unsigned)x < LCD_WIDTH)
                        lcd_fb[j * LCD_WIDTH + x] = c;
                    if ((unsigned)(x + w - 1) < LCD_WIDTH)
                        lcd_fb[j * LCD_WIDTH + x + w - 1] = c;
                }
            }
        }
    }
    GFX_PROF_LEAVE(fill_ticks, fill_calls);
}

/* ---- Anti-Aliased Rounded Corners & Shapes ------------------------------ */

static uint8_t corner_coverage[MAX_RADIUS + 1][MAX_RADIUS * MAX_RADIUS];
static bool corners_ready;

static void init_corners(void)
{
    corners_ready = true;
    for (int r = 1; r <= MAX_RADIUS; r++) {
        int r2_16 = r * r * 16;

        for (int py = 0; py < r; py++) {
            for (int px = 0; px < r; px++) {
                int dx0 = (r - 1 - px) * 4, dy0 = (r - 1 - py) * 4, hits = 0;

                for (int sy = 0; sy < 4; sy++) {
                    int dy = dy0 + sy * 2 + 1;
                    for (int sx = 0; sx < 4; sx++) {
                        int dx = dx0 + sx * 2 + 1;
                        if (dx * dx + dy * dy <= r2_16)
                            hits++;
                    }
                }
                corner_coverage[r][py * r + px] = (uint8_t)(hits * 2);
            }
        }
    }
}

static inline unsigned corner_alpha(int r, int px, int py)
{
    if (r > MAX_RADIUS) r = MAX_RADIUS;
    return corner_coverage[r][py * r + px];
}

void gfx_round_alpha(int x, int y, int w, int h, int r, uint16_t c, int alpha)
{
    GFX_PROF_ENTER();
    uint32_t fg = spread(c);

    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    if (r > MAX_RADIUS) r = MAX_RADIUS;
    if (r <= 0) {
        gfx_shade(x, y, w, h, c, alpha);
        GFX_PROF_LEAVE(round_ticks, round_calls);
        return;
    }
    if (!corners_ready)
        init_corners();

    /* Middle horizontal band */
    if (h > 2 * r)
        gfx_shade(x, y + r, w, h - 2 * r, c, alpha);

    /* Central vertical column of the top and bottom bands */
    if (w > 2 * r) {
        gfx_shade(x + r, y, w - 2 * r, r, c, alpha);
        gfx_shade(x + r, y + h - r, w - 2 * r, r, c, alpha);
    }

    /* Four corner squares */
    for (int py = 0; py < r; py++) {
        for (int px = 0; px < r; px++) {
            unsigned cov = corner_alpha(r, px, py);
            unsigned a = cov ? (cov * (unsigned)alpha + 128) >> 8 : 0;

            if (a) {
                const blend_t k = blend_prepare(fg, a);
                blend_k(x + px, y + py, &k);
                blend_k(x + w - 1 - px, y + py, &k);
                blend_k(x + px, y + h - 1 - py, &k);
                blend_k(x + w - 1 - px, y + h - 1 - py, &k);
            }
        }
    }
    GFX_PROF_LEAVE(round_ticks, round_calls);
}

void gfx_round(int x, int y, int w, int h, int r, uint16_t c)
{
    gfx_round_alpha(x, y, w, h, r, c, 256);
}

void gfx_shade(int x, int y, int w, int h, uint16_t c, int alpha)
{
    GFX_PROF_ENTER();
    uint32_t fg = spread(c);
    unsigned a = (unsigned)alpha >> 3;

    if (a && clip(&x, &y, &w, &h)) {
        if (a >= 32) {
            gfx_fill(x, y, w, h, c);
        } else {
            const blend_t k = blend_prepare(fg, a);
            for (int j = 0; j < h; j++) {
                uint16_t *p = lcd_fb + (y + j) * LCD_WIDTH + x;
                for (int i = 0; i < w; i++)
                    p[i] = blend_apply(p[i], &k);
            }
        }
    }
    GFX_PROF_LEAVE(fill_ticks, fill_calls);
}

/* ---- 4-bit Alpha Maps (Fonts & Icons) ----------------------------------- */

void gfx_alpha_map(int x, int y, int w, int h, const uint8_t *bits, uint16_t c)
{
    /* This private helper is used only for glyphs (uint8_t w/h) and
     * 12x12 icons. Bound both dimensions before calculating offsets:
     * max stride 128 * max height 255 = 32640, with no division. */
    if (!bits || w <= 0 || h <= 0 || w > 255 || h > 255)
        return;
    int clipped_x = x, clipped_y = y, clipped_w = w, clipped_h = h;
    if (!clip(&clipped_x, &clipped_y, &clipped_w, &clipped_h))
        return;
    size_t stride = ((size_t)w + 1) / 2;
    size_t sx = (size_t)((int64_t)clipped_x - x);
    size_t sy = (size_t)((int64_t)clipped_y - y);
    uint32_t fg = spread(c);
    uint16_t fg16 = c;

    blend_t lut[16];
    for (unsigned k = 0; k < 16u; k++)
        lut[k] = blend_prepare(fg, a4to32(k));

    for (int j = 0; j < clipped_h; ++j) {
        const uint8_t *row = bits + (sy + (size_t)j) * stride;
        uint16_t *dst = lcd_fb + (clipped_y + j) * LCD_WIDTH + clipped_x;
        size_t source_x = sx;
        for (int i = 0; i < clipped_w; ++i, ++source_x, ++dst) {
            uint8_t packed = row[source_x >> 1];
            unsigned a4 = (source_x & 1u) ? (packed & 15u) : (packed >> 4);
            if (a4 == 15u)
                *dst = fg16;
            else if (a4)
                *dst = blend_apply(*dst, &lut[a4]);
        }
    }
}

void gfx_icon(int x, int y, const veebha_icon_t *icon, uint16_t c)
{
    GFX_PROF_ENTER();
    if (icon)
        gfx_alpha_map(x, y, VEEBHA_ICON_SIZE, VEEBHA_ICON_SIZE, icon->a, c);
    GFX_PROF_LEAVE(icon_ticks, icon_calls);
}

static inline unsigned icon_sample_a4(const uint8_t *bits, int u, int v)
{
    if ((unsigned)u >= (unsigned)VEEBHA_ICON_SIZE || (unsigned)v >= (unsigned)VEEBHA_ICON_SIZE)
        return 0u;
    uint8_t packed = bits[(size_t)v * (VEEBHA_ICON_SIZE / 2) + (size_t)(u >> 1)];
    return (u & 1) ? (packed & 15u) : (packed >> 4);
}

void gfx_icon_2x(int x, int y, const veebha_icon_t *icon, uint16_t c)
{
    GFX_PROF_ENTER();
    if (icon) {
        const int sz = VEEBHA_ICON_SIZE * 2;
        int cx = x, cy = y, cw = sz, ch = sz;
        if (clip(&cx, &cy, &cw, &ch)) {
            uint32_t fg = spread(c);
            uint16_t fg16 = c;
            int sx0 = cx - x;
            int sy0 = cy - y;
            for (int j = 0; j < ch; j++) {
                int dy = sy0 + j;
                int v0 = (dy - 1) >> 1;
                int v1 = v0 + 1;
                unsigned wy0 = (dy & 1) ? 3u : 1u;
                unsigned wy1 = 4u - wy0;
                uint16_t *dst = lcd_fb + (cy + j) * LCD_WIDTH + cx;
                for (int i = 0; i < cw; i++, dst++) {
                    int dx = sx0 + i;
                    int u0 = (dx - 1) >> 1;
                    int u1 = u0 + 1;
                    unsigned wx0 = (dx & 1) ? 3u : 1u;
                    unsigned wx1 = 4u - wx0;
                    unsigned a00 = icon_sample_a4(icon->a, u0, v0);
                    unsigned a10 = icon_sample_a4(icon->a, u1, v0);
                    unsigned a01 = icon_sample_a4(icon->a, u0, v1);
                    unsigned a11 = icon_sample_a4(icon->a, u1, v1);
                    unsigned a240 = wy0 * (wx0 * a00 + wx1 * a10) +
                                    wy1 * (wx0 * a01 + wx1 * a11);
                    /* Steep edge-contrast ramp: crisp horizontal/vertical strokes
                     * without bilinear halos while keeping 45-degree edges smooth. */
                    if (a240 >= 144u) {
                        *dst = fg16;
                    } else if (a240 > 78u) {
                        unsigned a32 = ((a240 - 78u) * 31u + 32u) / 66u;
                        if (a32 >= 31u)
                            *dst = fg16;
                        else if (a32)
                            *dst = mix(*dst, fg, a32);
                    }
                }
            }
        }
    }
    GFX_PROF_LEAVE(icon_ticks, icon_calls);
}

/* ---- Anti-Aliased Typography -------------------------------------------- */

static const veebha_font_t *pick(int font, int scale)
{
    if (scale >= 2 && font == FONT_LARGE)
        return &font_huge;
    switch (font) {
    case FONT_SMALL: return &font_small;
    case FONT_LARGE: return &font_title;
    case FONT_HUGE:  return &font_huge;
    case FONT_BODY:
    default:         return &font_body;
    }
}

static int cap_height(const veebha_font_t *f)
{
    return (int)f->ascent;
}

#define GFX_FONT_CACHE_SLOTS 4
typedef struct {
    const veebha_font_t *font;
    int16_t ascii_idx[96]; /* ASCII 32..127 -> glyph index, or -1 */
} gfx_font_lut_t;
static gfx_font_lut_t s_font_lut[GFX_FONT_CACHE_SLOTS];
static uint8_t s_font_lut_next = 0;

static const veebha_glyph_t *find_glyph(const veebha_font_t *f, uint16_t ch)
{
    if (ch >= 32 && ch <= 127) {
        gfx_font_lut_t *lut = NULL;
        for (int s = 0; s < GFX_FONT_CACHE_SLOTS; s++) {
            if (s_font_lut[s].font == f) { lut = &s_font_lut[s]; break; }
        }
        if (!lut) {
            lut = &s_font_lut[s_font_lut_next];
            s_font_lut_next = (uint8_t)((s_font_lut_next + 1) % GFX_FONT_CACHE_SLOTS);
            lut->font = f;
            for (int k = 0; k < 96; k++) lut->ascii_idx[k] = -1;
            for (int i = 0; i < f->count; i++) {
                uint16_t code = f->glyphs[i].code;
                if (code >= 32 && code <= 127)
                    lut->ascii_idx[code - 32] = (int16_t)i;
            }
        }
        int16_t idx = lut->ascii_idx[ch - 32];
        return (idx >= 0) ? &f->glyphs[idx] : NULL;
    }

    for (int i = 0; i < f->count; i++) {
        if (f->glyphs[i].code == ch)
            return &f->glyphs[i];
    }
    return NULL;
}

/* Decode one UTF-8 sequence. Returns codepoint and advances *s.
 * Invalid bytes advance by one and return '?'. */
uint16_t utf8_next(const char **s)
{
    const unsigned char *p = (const unsigned char *)*s;
    uint16_t cp;
    int extra;

    if (!p || !*p) return 0;
    if (p[0] < 0x80) { cp = p[0]; extra = 0; }
    else if ((p[0] & 0xE0) == 0xC0) { cp = p[0] & 0x1F; extra = 1; }
    else if ((p[0] & 0xF0) == 0xE0) { cp = p[0] & 0x0F; extra = 2; }
    else if ((p[0] & 0xF8) == 0xF0) { cp = 0; extra = 3; }  /* >BMP: unsupported */
    else { *s += 1; return '?'; }

    for (int i = 1; i <= extra; i++) {
        if (!p[i]) { *s += 1; return '?'; }
        if ((p[i] & 0xC0) != 0x80) { *s += 1; return '?'; }
        cp = (uint16_t)((cp << 6) | (p[i] & 0x3F));
    }
    *s += extra + 1;
    return extra == 3 ? '?' : cp;
}

static const veebha_glyph_t *glyph_or(const veebha_font_t **f, uint16_t ch)
{
    const veebha_glyph_t *g = find_glyph(*f, ch);

    if (g) return g;
    if (ch >= 'a' && ch <= 'z') {
        g = find_glyph(*f, (uint16_t)(ch - 'a' + 'A'));
        if (g) return g;
    }
    g = find_glyph(*f, '?');
    return g ? g : find_glyph(*f, ' ');
}

int gfx_text_height(int font, int scale)
{
    return cap_height(pick(font, scale));
}

static int char_width(const veebha_font_t *f, uint16_t ch)
{
    const veebha_glyph_t *g = glyph_or(&f, ch);
    return g ? g->advance : 0;
}

int gfx_text_width(const char *s, int font, int scale)
{
    const veebha_font_t *f = pick(font, scale);
    int w = 0;

    if (!s) return 0;
    while (*s) {
        uint16_t cp = utf8_next(&s);
        if (!cp) break;
        w += char_width(f, cp);
    }
    return w;
}

static int draw_char(int x, int base, const veebha_font_t *f, uint16_t ch, uint16_t c)
{
    const veebha_glyph_t *g = glyph_or(&f, ch);

    if (!g) return 0;
    if (g->w)
        gfx_alpha_map(x + g->x, base + g->y, g->w, g->h, f->bits + g->offset, c);
    return g->advance;
}

int gfx_text(int x, int y, const char *s, uint16_t c, int font, int scale, int max_w)
{
    if (!s) return 0;
    GFX_PROF_ENTER();
    const veebha_font_t *f = pick(font, scale);
    int base = y + cap_height(f), x0 = x;

    /* Unlimited text cannot need truncation, so skip its measurement pass. */
    if (max_w > 0 && gfx_text_width(s, font, scale) > max_w) {
        int dots = 2 * char_width(f, '.');
        while (*s) {
            const char *next = s;
            uint16_t cp = utf8_next(&next);
            if (!cp) break;
            int cw = char_width(f, cp);
            if (x + cw - x0 > max_w - dots)
                break;
            x += draw_char(x, base, f, cp, c);
            s = next;
        }
        x += draw_char(x, base, f, '.', c);
        x += draw_char(x, base, f, '.', c);
        GFX_PROF_LEAVE(text_ticks, text_calls);
        return x - x0;
    }
    while (*s) {
        uint16_t cp = utf8_next(&s);
        if (!cp) break;
        x += draw_char(x, base, f, cp, c);
    }
    GFX_PROF_LEAVE(text_ticks, text_calls);
    return x - x0;
}

int gfx_text_centered(int y, const char *s, uint16_t c, int font, int scale)
{
    int w = gfx_text_width(s, font, scale);
    if (w > LCD_WIDTH - 4)
        w = LCD_WIDTH - 4;
    return gfx_text((LCD_WIDTH - w) / 2, y, s, c, font, scale, LCD_WIDTH - 4);
}

/* ---- Small Widgets (Bar, Switch, Graph) ---------------------------------- */

void gfx_bar(int x, int y, int w, int h, int value, int max, uint16_t c)
{
    int fill;

    if (max <= 0) max = 1;
    if (value < 0) value = 0;
    if (value > max) value = max;
    fill = (int)((int64_t)w * value / max);
    gfx_round(x, y, w, h, 1, C_CARD_HI);
    if (fill > 0)
        gfx_round(x, y, fill < 2 ? 2 : fill, h, 1, c);
}

void gfx_switch(int x, int y, bool on)
{
    int w = 20, h = 10, r = 4;
    gfx_round(x, y, w, h, r, on ? C_OK : C_CARD_HI);
    gfx_round(on ? (x + w - h) : x, y, h, h, r, C_TEXT);
}

int gfx_pill(int x, int y, const char *text, uint16_t bg, uint16_t fg)
{
    if (!text) return 0;
    int tw = gfx_text_width(text, FONT_SMALL, 1);
    int th = gfx_text_height(FONT_SMALL, 1);
    int pw = tw + 8;
    int ph = th + 4;
    gfx_round(x, y, pw, ph, 3, bg);
    gfx_text(x + 4, y + 2, text, fg, FONT_SMALL, 1, tw + 2);
    return pw;
}

int gfx_graph_ex(int x, int y, int w, int h, const uint16_t *v, int n, int head,
                 int max, uint16_t c, uint32_t flags,
                 int *out_min, int *out_max, int *out_last)
{
    GFX_PROF_ENTER();
    if (w < 8 || h < 8 || !v || n <= 0) {
        if (out_min) *out_min = 0;
        if (out_max) *out_max = 0;
        if (out_last) *out_last = 0;
        GFX_PROF_LEAVE(other_gfx_ticks, other_gfx_calls);
        return 1;
    }

    int inner_w = w - 6;
    int inner_h = h - 6;
    int samples = (inner_w < n) ? inner_w : n;
    int min_v = (int)v[(head - 1 + n) % n];
    int max_v = min_v;
    int last_v = min_v;

    for (int i = 0; i < samples; i++) {
        int idx = (head - 1 - i + n) % n;
        int val = (int)v[idx];
        if (val < min_v) min_v = val;
        if (val > max_v) max_v = val;
    }

    int scale_min = 0;
    int scale_max = max;
    if ((flags & GFX_GRAPH_AUTO) || scale_max <= 0) {
        if (max > 0 && max_v > min_v) {
            /* Auto-fit tightly around active range when max is provided as reference */
            int pad = (max_v - min_v) / 4;
            if (pad < 2) pad = 2;
            scale_min = (min_v > pad) ? (min_v - pad) : 0;
            scale_max = max_v + pad;
        } else {
            scale_max = (max_v > 0) ? max_v : 1;
        }
    }
    int span = scale_max - scale_min;
    if (span < 1) span = 1;

    gfx_round(x, y, w, h, UI_RADIUS, C_CARD);

    if (flags & GFX_GRAPH_GRID) {
        for (int g = 1; g <= 3; g++) {
            int gy = y + 3 + (inner_h * g) / 4;
            for (int gx = x + 4; gx < x + w - 4; gx += 4) {
                if ((unsigned)gy < LCD_HEIGHT && (unsigned)gx < LCD_WIDTH)
                    lcd_fb[gy * LCD_WIDTH + gx] = C_CARD_HI;
            }
        }
    } else {
        gfx_hline(x + 2, y + h / 2, w - 4, C_CARD_HI);
    }

    uint16_t area_col = mix(C_CARD, spread(c), 7);
    int prev_x = -1, prev_y = -1;
    int end_x = x + w - 4, end_y = y + h - 3;

    /* Map samples evenly across full inner_w even when n < inner_w */
    int plot_n = (samples > 1) ? samples : 1;
    for (int i = 0; i < samples; i++) {
        int idx = (head - 1 - i + n) % n;
        int val = (int)v[idx];
        if (val > scale_max) val = scale_max;
        if (val < scale_min) val = scale_min;
        int sx = (samples > 1)
                 ? (x + w - 4 - (i * (inner_w - 1)) / (plot_n - 1))
                 : (x + w - 4);
        int sy = y + h - 3 - (int)(((int64_t)(val - scale_min) * inner_h) / span);

        if (i == 0) {
            end_x = sx;
            end_y = sy;
        }
        if ((flags & GFX_GRAPH_AREA) && prev_x >= 0) {
            int cols = prev_x - sx;
            if (cols <= 0) cols = 1;
            for (int dx = 0; dx < cols; dx++) {
                int cx = sx + dx;
                int cy = sy + ((prev_y - sy) * dx) / cols;
                int fh = (y + h - 3) - cy;
                if (fh > 0) gfx_fill(cx, cy, 1, fh, area_col);
            }
        }
        if (prev_x >= 0) {
            gfx_line(sx, sy, prev_x, prev_y, c);
        } else if ((unsigned)sx < LCD_WIDTH && (unsigned)sy < LCD_HEIGHT) {
            lcd_fb[sy * LCD_WIDTH + sx] = c;
        }
        prev_x = sx;
        prev_y = sy;
    }

    /* Highlight latest sample dot */
    gfx_fill(end_x - 1, end_y - 1, 3, 3, c);

    if (out_min)  *out_min  = min_v;
    if (out_max)  *out_max  = max_v;
    if (out_last) *out_last = last_v;
    GFX_PROF_LEAVE(other_gfx_ticks, other_gfx_calls);
    return scale_max;
}

int gfx_graph(int x, int y, int w, int h, const uint16_t *v, int n, int head, int max, uint16_t c)
{
    return gfx_graph_ex(x, y, w, h, v, n, head, max, c,
                        GFX_GRAPH_GRID | GFX_GRAPH_AREA, NULL, NULL, NULL);
}
