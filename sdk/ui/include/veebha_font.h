/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Anti-aliased Bitmap Fonts Definition
 * SPDX-License-Identifier: MIT
 */
#ifndef VEEBHA_FONT_H
#define VEEBHA_FONT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t code;              /* codepoint: ASCII, or a pre-shaped glyph id */
    uint16_t offset;            /* into the font's bitmap stream */
    uint8_t w, h;               /* ink box */
    int8_t x, y;                /* ink box from pen baseline */
    uint8_t advance;            /* glyph advance width */
} veebha_glyph_t;

typedef struct {
    uint8_t ascent, descent;
    uint16_t count;             /* glyphs in this font (was uint8_t = 255 max) */
    const veebha_glyph_t *glyphs; /* sorted by character code */
    const uint8_t *bits;          /* 4-bit alpha bitmap, two pixels per byte */
} veebha_font_t;

extern const veebha_font_t font_small;
extern const veebha_font_t font_body;
extern const veebha_font_t font_title;
extern const veebha_font_t font_huge;
extern const veebha_font_t font_deva;   /* Devanagari, pre-shaped at build time */

#ifdef __cplusplus
}
#endif

#endif /* VEEBHA_FONT_H */
