/*
 * VeebhaOS - Shared 90-degree CCW Landscape Display & Keypad Helpers for Emulators
 * Virtual canvas: 220x176 (rotated 90 deg CCW onto 176x220 physical framebuffer).
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef VEEBHA_EMU_ROT_H
#define VEEBHA_EMU_ROT_H

#include "veebha_ui.h"

#ifdef __cplusplus
extern "C" {
#endif

#define EMU_LAND_W 220
#define EMU_LAND_H 176

/* Unified landscape emulator button bitmask (NES / GB / CHIP-8). */
enum {
    EMU_KEY_A      = (1u << 0), /* 0 */
    EMU_KEY_B      = (1u << 1), /* OK (KEY_CENTER) */
    EMU_KEY_SELECT = (1u << 2), /* * / LSoft */
    EMU_KEY_START  = (1u << 3), /* 5 / # */
    EMU_KEY_UP     = (1u << 4), /* 6 / Right / diag 3,9 */
    EMU_KEY_DOWN   = (1u << 5), /* 4 / Left  / diag 1,7 */
    EMU_KEY_LEFT   = (1u << 6), /* 2 / Up    / diag 3,1 */
    EMU_KEY_RIGHT  = (1u << 7), /* 8 / Down  / diag 9,7 */
};

/* Clear shared 8-row ISRAM strip buffer before launching an emulator. */
void veebha_emu_strip_clear(void);

/* Return pointer to landscape row buffer inside 8-row ISRAM strip (0..219 pixels). */
uint16_t *veebha_emu_strip_row(int ly);

/* Flush `rows` (1..8, band_y0 aligned to 8) from [x0..x1) into lcd_fb rotated 90 deg CCW. */
void veebha_emu_strip_flush(int band_y0, int rows, int x0, int x1);

/* Rotated 90-deg CCW fill, 1px rect, and small text drawing into lcd_fb. */
void veebha_emu_fill_ccw(int lx, int ly, int lw, int lh, uint16_t c);
void veebha_emu_rect_ccw(int lx, int ly, int lw, int lh, uint16_t c);
void veebha_emu_text_ccw(int lx, int ly, const char *txt, uint16_t fg);
void veebha_emu_text_centered_ccw(int ly, const char *txt, uint16_t fg);

/* Convert a UI key event code into rotated landscape EMU_KEY_* flags. */
uint32_t veebha_emu_key_bit(uint8_t ui_code);

/* Poll live hardware keypad matrix on OBTEL B10 for simultaneous/diagonal play. */
uint32_t veebha_emu_poll_hw_keys(void);

#ifdef __cplusplus
}
#endif

#endif /* VEEBHA_EMU_ROT_H */
