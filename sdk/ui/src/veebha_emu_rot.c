/*
 * VeebhaOS - Shared 90-degree CCW Landscape Display & Keypad Helpers for Emulators
 *
 * Rotation mapping (90 deg counter-clockwise: screen on left, keypad on right):
 *   Landscape (lx in 0..219, ly in 0..175) -> lcd_fb[lx * LCD_WIDTH + (LCD_WIDTH - 1 - ly)]
 *
 * SPDX-License-Identifier: MIT
 */
#include "veebha_emu_rot.h"
#include "veebha_font.h"
#include <string.h>

#if BOARD_HAS_HAL_KEYPAD_MATRIX
#include "keypad.h"
#endif

#if BOARD_HAS_EMU_ISRAM_STACK && defined(BOARD_EMU_STRIP_ADDR)
/* 8 x 220 x 2 = 3520 B in board ISRAM, shared across emulators. */
#define EMU_STRIP ((uint16_t (*)[EMU_LAND_W])BOARD_EMU_STRIP_ADDR)
#else
static uint16_t s_emu_strip[8][EMU_LAND_W];
#define EMU_STRIP s_emu_strip
#endif

void veebha_emu_strip_clear(void)
{
    memset(EMU_STRIP, 0, sizeof(uint16_t) * 8u * EMU_LAND_W);
}

uint16_t *veebha_emu_strip_row(int ly)
{
    return EMU_STRIP[ly & 7];
}

void veebha_emu_strip_flush(int band_y0, int rows, int x0, int x1)
{
    if (rows <= 0) return;
    if (rows > 8) rows = 8;
    if (x0 < 0) x0 = 0;
    if (x1 > EMU_LAND_W) x1 = EMU_LAND_W;

    if (rows == 8 && (band_y0 & 7) == 0 && band_y0 >= 0 && band_y0 + 8 <= EMU_LAND_H) {
        const uint16_t *r0 = EMU_STRIP[0];
        const uint16_t *r1 = EMU_STRIP[1];
        const uint16_t *r2 = EMU_STRIP[2];
        const uint16_t *r3 = EMU_STRIP[3];
        const uint16_t *r4 = EMU_STRIP[4];
        const uint16_t *r5 = EMU_STRIP[5];
        const uint16_t *r6 = EMU_STRIP[6];
        const uint16_t *r7 = EMU_STRIP[7];
        const int x_base = LCD_WIDTH - 8 - band_y0;
        uint32_t *dst32 = (uint32_t *)&lcd_fb[x0 * LCD_WIDTH + x_base];
        for (int lx = x0; lx < x1; lx++, dst32 += (LCD_WIDTH / 2)) {
            dst32[0] = (uint32_t)r7[lx] | ((uint32_t)r6[lx] << 16);
            dst32[1] = (uint32_t)r5[lx] | ((uint32_t)r4[lx] << 16);
            dst32[2] = (uint32_t)r3[lx] | ((uint32_t)r2[lx] << 16);
            dst32[3] = (uint32_t)r1[lx] | ((uint32_t)r0[lx] << 16);
        }
        return;
    }

    for (int r = 0; r < rows; r++) {
        int ly = band_y0 + r;
        if ((unsigned)ly >= (unsigned)EMU_LAND_H) continue;
        const int lcd_x = LCD_WIDTH - 1 - ly;
        const uint16_t *src = EMU_STRIP[ly & 7];
        uint16_t *dst = &lcd_fb[x0 * LCD_WIDTH + lcd_x];
        for (int lx = x0; lx < x1; lx++, dst += LCD_WIDTH) {
            *dst = src[lx];
        }
    }
}

void veebha_emu_fill_ccw(int lx, int ly, int lw, int lh, uint16_t c)
{
    if (lx < 0) { lw += lx; lx = 0; }
    if (ly < 0) { lh += ly; ly = 0; }
    if (lx + lw > EMU_LAND_W) lw = EMU_LAND_W - lx;
    if (ly + lh > EMU_LAND_H) lh = EMU_LAND_H - ly;
    if (lw <= 0 || lh <= 0) return;

    int px0 = LCD_WIDTH - (ly + lh);
    for (int row = 0; row < lw; row++) {
        uint16_t *dst = &lcd_fb[(lx + row) * LCD_WIDTH + px0];
        for (int col = 0; col < lh; col++)
            dst[col] = c;
    }
}

void veebha_emu_rect_ccw(int lx, int ly, int lw, int lh, uint16_t c)
{
    if (lw <= 0 || lh <= 0) return;
    veebha_emu_fill_ccw(lx, ly, lw, 1, c);
    if (lh > 1) veebha_emu_fill_ccw(lx, ly + lh - 1, lw, 1, c);
    if (lh > 2) {
        veebha_emu_fill_ccw(lx, ly + 1, 1, lh - 2, c);
        if (lw > 1) veebha_emu_fill_ccw(lx + lw - 1, ly + 1, 1, lh - 2, c);
    }
}

static uint32_t spread565(uint16_t c)
{
    return (c | ((uint32_t)c << 16)) & 0x07e0f81fU;
}

static uint16_t mix565(uint16_t dst, uint32_t fg, unsigned a32)
{
    uint32_t d = spread565(dst);
    uint32_t r = d + (((fg - d) * a32) >> 5);
    r &= 0x07e0f81fU;
    return (uint16_t)(r | (r >> 16));
}

static const veebha_glyph_t *small_glyph(uint16_t ch)
{
    const veebha_font_t *f = &font_small;
    const veebha_glyph_t *q = NULL;
    for (int i = 0; i < f->count; i++) {
        if (f->glyphs[i].code == ch) return &f->glyphs[i];
        if (f->glyphs[i].code == '?') q = &f->glyphs[i];
    }
    return q ? q : &f->glyphs[0];
}

void veebha_emu_text_ccw(int lx, int ly, const char *txt, uint16_t fg)
{
    if (!txt) return;
    const veebha_font_t *f = &font_small;
    int base_y = ly + (int)f->ascent;
    uint32_t fg32 = spread565(fg);

    for (const unsigned char *p = (const unsigned char *)txt; *p; p++) {
        uint16_t ch = *p;
        if (ch >= 'a' && ch <= 'z') {
            /* fallback cleanly if lowercase missing; font_small has full ASCII */
        }
        const veebha_glyph_t *g = small_glyph(ch);
        if (!g) continue;
        if (g->w && g->h) {
            int gx0 = lx + g->x;
            int gy0 = base_y + g->y;
            int stride = (g->w + 1) >> 1;
            const uint8_t *bits = f->bits + g->offset;
            for (int j = 0; j < g->h; j++) {
                int py = gy0 + j;
                if ((unsigned)py >= (unsigned)EMU_LAND_H) continue;
                int lcd_x = LCD_WIDTH - 1 - py;
                const uint8_t *row = bits + j * stride;
                for (int i = 0; i < g->w; i++) {
                    int px = gx0 + i;
                    if ((unsigned)px >= (unsigned)EMU_LAND_W) continue;
                    uint8_t packed = row[i >> 1];
                    unsigned a4 = (i & 1) ? (packed & 15u) : (packed >> 4);
                    if (!a4) continue;
                    uint16_t *dst = &lcd_fb[px * LCD_WIDTH + lcd_x];
                    if (a4 == 15u) {
                        *dst = fg;
                    } else {
                        unsigned a32 = (a4 << 1) + (a4 >> 2);
                        if (a32 > 31u) a32 = 31u;
                        *dst = mix565(*dst, fg32, a32);
                    }
                }
            }
        }
        lx += g->advance;
    }
}

void veebha_emu_text_centered_ccw(int ly, const char *txt, uint16_t fg)
{
    int tw = gfx_text_width(txt, FONT_SMALL, 1);
    int lx = (EMU_LAND_W - tw) / 2;
    if (lx < 2) lx = 2;
    veebha_emu_text_ccw(lx, ly, txt, fg);
}

uint32_t veebha_emu_key_bit(uint8_t code)
{
    switch (code) {
    case KEY_0:      return EMU_KEY_A;
    case KEY_CENTER: return EMU_KEY_B;
    case KEY_5:
    case KEY_HASH:   return EMU_KEY_START;
    case KEY_STAR:
    case KEY_LSOFT:  return EMU_KEY_SELECT;
    case KEY_6:
    case KEY_RIGHT:  return EMU_KEY_UP;
    case KEY_4:
    case KEY_LEFT:   return EMU_KEY_DOWN;
    case KEY_2:
    case KEY_UP:     return EMU_KEY_LEFT;
    case KEY_8:
    case KEY_DOWN:   return EMU_KEY_RIGHT;
    case KEY_3:      return EMU_KEY_UP | EMU_KEY_LEFT;
    case KEY_9:      return EMU_KEY_UP | EMU_KEY_RIGHT;
    case KEY_1:      return EMU_KEY_DOWN | EMU_KEY_LEFT;
    case KEY_7:      return EMU_KEY_DOWN | EMU_KEY_RIGHT;
    default:         return 0;
    }
}

uint32_t veebha_emu_poll_hw_keys(void)
{
#if BOARD_HAS_HAL_KEYPAD_MATRIX
    UINT32 lo = 0, hi = 0;
    UINT8 pwr = 0;
    uint32_t pad = 0;
    keypad_scan(&lo, &hi, &pwr);

    if (lo & (1u << KEY_CODE_0))                              pad |= EMU_KEY_A;
    if (lo & (1u << KEY_CODE_OK))                             pad |= EMU_KEY_B;
    if (lo & ((1u << KEY_CODE_STAR) | (1u << KEY_CODE_LS)))   pad |= EMU_KEY_SELECT;
    if (lo & ((1u << KEY_CODE_5) | (1u << KEY_CODE_HASH)))    pad |= EMU_KEY_START;

    if (lo & ((1u << KEY_CODE_6) | (1u << KEY_CODE_RIGHT)))   pad |= EMU_KEY_UP;
    if (lo & ((1u << KEY_CODE_4) | (1u << KEY_CODE_LEFT)))    pad |= EMU_KEY_DOWN;
    if (hi & (1u << (KEY_CODE_2 - 32)))                       pad |= EMU_KEY_LEFT;
    if (hi & (1u << (KEY_CODE_UP - 32)))                      pad |= EMU_KEY_LEFT;
    if (lo & ((1u << KEY_CODE_8) | (1u << KEY_CODE_DOWN)))    pad |= EMU_KEY_RIGHT;

    /* Diagonal combo keys */
    if (hi & (1u << (KEY_CODE_3 - 32)))                       pad |= EMU_KEY_UP | EMU_KEY_LEFT;
    if (lo & (1u << KEY_CODE_9))                              pad |= EMU_KEY_UP | EMU_KEY_RIGHT;
    if (hi & (1u << (KEY_CODE_1 - 32)))                       pad |= EMU_KEY_DOWN | EMU_KEY_LEFT;
    if (lo & (1u << KEY_CODE_7))                              pad |= EMU_KEY_DOWN | EMU_KEY_RIGHT;
    return pad;
#else
    return 0;
#endif
}
