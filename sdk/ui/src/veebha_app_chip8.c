/*
 * VeebhaOS - CHIP-8 / Super-CHIP / XO-CHIP Retro Console Emulator
 * Integer VM (64 KB RAM, 64x32 & 128x64, 2 bitplanes, direct lcd_fb)
 * Supports built-in Pong or loading .ch8 ROMs from SD card / mem:staging.
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_ui.h"
#include "veebha_emu_rot.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define C8_MAX_W 128
#define C8_MAX_H 64
#define C8_OUT_W 208
#define C8_OUT_H 144
#define C8_OX    ((EMU_LAND_W - C8_OUT_W) / 2)
#define C8_OY    10
#define C8_MEM_SZ 65536

typedef struct {
    screen_t s;
    uint8_t *mem;
    uint8_t *rom_copy;
    uint32_t rom_len;
    uint8_t  v[16];
    uint8_t  rpl[16];
    uint16_t I;
    uint16_t pc;
    uint16_t stack[16];
    uint8_t  sp;
    uint8_t  delay_t;
    uint8_t  sound_t;
    uint8_t  hires;
    uint8_t  plane;
    uint8_t  gfx[2][C8_MAX_W * C8_MAX_H];
    uint8_t  keys[16];
    uint32_t rng;
    char     rom_name[32];
    bool     loaded;
    bool     bg_cleared;
    bool     dirty;
    uint32_t shell_pad;
} chip8_t;

static chip8_t s_c8;
static uint8_t s_c8_xmap[C8_OUT_W];
static uint8_t s_c8_ymap[C8_OUT_H];
static uint8_t s_c8_map_hires = 0xFF;

static const uint8_t s_fontset[80] = {
    0xF0,0x90,0x90,0x90,0xF0, 0x20,0x60,0x20,0x20,0x70,
    0xF0,0x10,0xF0,0x80,0xF0, 0xF0,0x10,0xF0,0x10,0xF0,
    0x90,0x90,0xF0,0x10,0x10, 0xF0,0x80,0xF0,0x10,0xF0,
    0xF0,0x80,0xF0,0x90,0xF0, 0xF0,0x10,0x20,0x40,0x40,
    0xF0,0x90,0xF0,0x90,0xF0, 0xF0,0x90,0xF0,0x10,0xF0,
    0xF0,0x90,0xF0,0x90,0x90, 0xE0,0x90,0xE0,0x90,0xE0,
    0xF0,0x80,0x80,0x80,0xF0, 0xE0,0x90,0x90,0x90,0xE0,
    0xF0,0x80,0xF0,0x80,0xF0, 0xF0,0x80,0xF0,0x80,0x80
};

/* Super-CHIP 8x10 big hex digits (0-9) at 0x050..0x0B3 */
static const uint8_t s_bigfont[100] = {
    0xFF,0xFF,0xC3,0xC3,0xC3,0xC3,0xC3,0xC3,0xFF,0xFF,
    0x18,0x38,0x78,0x18,0x18,0x18,0x18,0x18,0xFF,0xFF,
    0xFF,0xFF,0x03,0x03,0xFF,0xFF,0xC0,0xC0,0xFF,0xFF,
    0xFF,0xFF,0x03,0x03,0x7F,0x7F,0x03,0x03,0xFF,0xFF,
    0xC3,0xC3,0xC3,0xC3,0xFF,0xFF,0x03,0x03,0x03,0x03,
    0xFF,0xFF,0xC0,0xC0,0xFF,0xFF,0x03,0x03,0xFF,0xFF,
    0xFF,0xFF,0xC0,0xC0,0xFF,0xFF,0xC3,0xC3,0xFF,0xFF,
    0xFF,0xFF,0x03,0x03,0x06,0x0C,0x18,0x18,0x18,0x18,
    0xFF,0xFF,0xC3,0xC3,0xFF,0xFF,0xC3,0xC3,0xFF,0xFF,
    0xFF,0xFF,0xC3,0xC3,0xFF,0xFF,0x03,0x03,0xFF,0xFF
};

/* Built-in classic CHIP-8 Pong ROM */
static const uint8_t s_pong_rom[] = {
    0x6A,0x02, 0x6B,0x0C, 0x6C,0x3F, 0x6D,0x0C, 0xA2,0xEA, 0xDA,0xB6, 0xDC,0xD6, 0x6E,0x00,
    0x22,0xD4, 0x66,0x03, 0x68,0x02, 0x60,0x60, 0xF0,0x15, 0xF0,0x07, 0x30,0x00, 0x12,0x1A,
    0xC7,0x17, 0x77,0x08, 0x69,0xFF, 0xA2,0xF0, 0xD6,0x71, 0xA2,0xEA, 0xDA,0xB6, 0xDC,0xD6,
    0x60,0x01, 0xE0,0xA1, 0x7B,0xFE, 0x60,0x04, 0xE0,0xA1, 0x7B,0x02, 0x60,0x1F, 0x8B,0x02,
    0xDA,0xB6, 0x60,0x0C, 0xE0,0xA1, 0x7D,0xFE, 0x60,0x0D, 0xE0,0xA1, 0x7D,0x02, 0x60,0x1F,
    0x8D,0x02, 0xDC,0xD6, 0xA2,0xF0, 0xD6,0x71, 0x86,0x84, 0x87,0x94, 0x60,0x3F, 0x86,0x02,
    0x61,0x1F, 0x87,0x12, 0x46,0x02, 0x12,0x78, 0x68,0x02, 0x63,0x01, 0x80,0x70, 0x80,0xB5,
    0x12,0x8A, 0x46,0x3F, 0x12,0x82, 0x68,0xFE, 0x63,0x01, 0x80,0x70, 0x80,0xD5, 0x3F,0x01,
    0x12,0xA2, 0x61,0x02, 0x80,0x15, 0x3F,0x01, 0x12,0xBA, 0x80,0x15, 0x3F,0x01, 0x12,0xC8,
    0x80,0x15, 0x3F,0x01, 0x12,0xC2, 0x60,0x20, 0xF0,0x18, 0x22,0xD4, 0x8E,0x34, 0x22,0xD4,
    0x66,0x3E, 0x33,0x01, 0x66,0x03, 0x68,0xFE, 0x33,0x01, 0x68,0x02, 0x12,0x16, 0x79,0xFF,
    0x49,0xFE, 0x69,0xFF, 0x12,0xC8, 0x79,0x01, 0x49,0x02, 0x69,0x01, 0x60,0x04, 0xF0,0x18,
    0x76,0x01, 0x46,0x40, 0x76,0xFE, 0x12,0x6C, 0xA2,0xF2, 0xFE,0x33, 0xF2,0x65, 0xF1,0x29,
    0x64,0x14, 0x65,0x00, 0xD4,0x55, 0x74,0x15, 0xF2,0x29, 0xD4,0x55, 0x00,0xEE, 0x80,0x80,
    0x80,0x80, 0x80,0x80, 0x80,0x00, 0x00,0x00, 0x00,0x00
};

static uint8_t c8_rand(void)
{
    s_c8.rng = s_c8.rng * 1664525u + 1013904223u;
    return (uint8_t)((s_c8.rng >> 24) & 0xFFu);
}

static void c8_update_maps(void)
{
    if (s_c8_map_hires == s_c8.hires) return;
    uint32_t w = s_c8.hires ? 128u : 64u;
    uint32_t h = s_c8.hires ? 64u : 32u;
    for (uint32_t x = 0; x < C8_OUT_W; x++) s_c8_xmap[x] = (uint8_t)((x * w) / C8_OUT_W);
    for (uint32_t y = 0; y < C8_OUT_H; y++) s_c8_ymap[y] = (uint8_t)((y * h) / C8_OUT_H);
    s_c8_map_hires = s_c8.hires;
}

static void c8_reset(const uint8_t *rom, uint32_t len, const char *name)
{
    if (!s_c8.mem) s_c8.mem = (uint8_t *)malloc(C8_MEM_SZ);
    if (!s_c8.mem) return;
    memset(s_c8.mem, 0, C8_MEM_SZ);
    memset(s_c8.v, 0, sizeof(s_c8.v));
    memset(s_c8.stack, 0, sizeof(s_c8.stack));
    memset(s_c8.gfx, 0, sizeof(s_c8.gfx));
    memset(s_c8.keys, 0, sizeof(s_c8.keys));
    s_c8.I = 0;
    s_c8.pc = 0x200;
    s_c8.sp = 0;
    s_c8.delay_t = 0;
    s_c8.sound_t = 0;
    s_c8.hires = 0;
    s_c8.plane = 1;
    s_c8.rng = 0x12345678u;

    memcpy(s_c8.mem, s_fontset, sizeof(s_fontset));
    memcpy(s_c8.mem + 0x050, s_bigfont, sizeof(s_bigfont));
    if (rom && len > 0) {
        if (len > C8_MEM_SZ - 0x200) len = C8_MEM_SZ - 0x200;
        memcpy(s_c8.mem + 0x200, rom, len);
    }
    if (name && name != s_c8.rom_name)
        snprintf(s_c8.rom_name, sizeof(s_c8.rom_name), "%s", name);
    s_c8.loaded = true;
    s_c8.dirty = true;
    c8_update_maps();
}

static void c8_scroll_down(uint8_t n)
{
    int w = s_c8.hires ? 128 : 64;
    int h = s_c8.hires ? 64 : 32;
    if (n == 0 || n >= h) return;
    for (int p = 0; p < 2; p++) {
        if (!(s_c8.plane & (1u << p))) continue;
        memmove(&s_c8.gfx[p][n * C8_MAX_W], &s_c8.gfx[p][0], (size_t)(h - n) * C8_MAX_W);
        for (int y = 0; y < n; y++) memset(&s_c8.gfx[p][y * C8_MAX_W], 0, (size_t)w);
    }
}

static void c8_scroll_up(uint8_t n)
{
    int w = s_c8.hires ? 128 : 64;
    int h = s_c8.hires ? 64 : 32;
    if (n == 0 || n >= h) return;
    for (int p = 0; p < 2; p++) {
        if (!(s_c8.plane & (1u << p))) continue;
        memmove(&s_c8.gfx[p][0], &s_c8.gfx[p][n * C8_MAX_W], (size_t)(h - n) * C8_MAX_W);
        for (int y = h - n; y < h; y++) memset(&s_c8.gfx[p][y * C8_MAX_W], 0, (size_t)w);
    }
}

static void c8_scroll_right(void)
{
    int w = s_c8.hires ? 128 : 64;
    int h = s_c8.hires ? 64 : 32;
    for (int p = 0; p < 2; p++) {
        if (!(s_c8.plane & (1u << p))) continue;
        for (int y = 0; y < h; y++) {
            uint8_t *row = &s_c8.gfx[p][y * C8_MAX_W];
            memmove(row + 4, row, (size_t)(w - 4));
            memset(row, 0, 4);
        }
    }
}

static void c8_scroll_left(void)
{
    int w = s_c8.hires ? 128 : 64;
    int h = s_c8.hires ? 64 : 32;
    for (int p = 0; p < 2; p++) {
        if (!(s_c8.plane & (1u << p))) continue;
        for (int y = 0; y < h; y++) {
            uint8_t *row = &s_c8.gfx[p][y * C8_MAX_W];
            memmove(row, row + 4, (size_t)(w - 4));
            memset(row + w - 4, 0, 4);
        }
    }
}

static void c8_step(void)
{
    if (!s_c8.mem || !s_c8.loaded) return;
    uint16_t op = ((uint16_t)s_c8.mem[s_c8.pc] << 8) | s_c8.mem[(uint16_t)(s_c8.pc + 1)];
    s_c8.pc += 2;

    uint16_t nnn = op & 0x0FFFu;
    uint8_t  nn  = (uint8_t)(op & 0x00FFu);
    uint8_t  n   = (uint8_t)(op & 0x000Fu);
    uint8_t  x   = (uint8_t)((op >> 8) & 0x0Fu);
    uint8_t  y   = (uint8_t)((op >> 4) & 0x0Fu);

    switch (op & 0xF000u) {
    case 0x0000:
        if ((op & 0xFFF0u) == 0x00C0u) {
            c8_scroll_down(n);
            s_c8.dirty = true;
        } else if ((op & 0xFFF0u) == 0x00D0u) {
            c8_scroll_up(n);
            s_c8.dirty = true;
        } else if (op == 0x00E0) {
            for (int p = 0; p < 2; p++)
                if (s_c8.plane & (1u << p)) memset(s_c8.gfx[p], 0, sizeof(s_c8.gfx[p]));
            s_c8.dirty = true;
        } else if (op == 0x00EE && s_c8.sp > 0) {
            s_c8.pc = s_c8.stack[--s_c8.sp];
        } else if (op == 0x00FB) {
            c8_scroll_right();
            s_c8.dirty = true;
        } else if (op == 0x00FC) {
            c8_scroll_left();
            s_c8.dirty = true;
        } else if (op == 0x00FD) {
            s_c8.loaded = false;
        } else if (op == 0x00FE) {
            s_c8.hires = 0;
            c8_update_maps();
            s_c8.dirty = true;
        } else if (op == 0x00FF) {
            s_c8.hires = 1;
            c8_update_maps();
            s_c8.dirty = true;
        }
        break;
    case 0x1000: s_c8.pc = nnn; break;
    case 0x2000:
        if (s_c8.sp < 16) s_c8.stack[s_c8.sp++] = s_c8.pc;
        s_c8.pc = nnn;
        break;
    case 0x3000:
        if (s_c8.v[x] == nn) {
            uint16_t nxt = ((uint16_t)s_c8.mem[s_c8.pc] << 8) | s_c8.mem[(uint16_t)(s_c8.pc + 1)];
            s_c8.pc += (nxt == 0xF000u) ? 4 : 2;
        }
        break;
    case 0x4000:
        if (s_c8.v[x] != nn) {
            uint16_t nxt = ((uint16_t)s_c8.mem[s_c8.pc] << 8) | s_c8.mem[(uint16_t)(s_c8.pc + 1)];
            s_c8.pc += (nxt == 0xF000u) ? 4 : 2;
        }
        break;
    case 0x5000:
        if (n == 0) {
            if (s_c8.v[x] == s_c8.v[y]) {
                uint16_t nxt = ((uint16_t)s_c8.mem[s_c8.pc] << 8) | s_c8.mem[(uint16_t)(s_c8.pc + 1)];
                s_c8.pc += (nxt == 0xF000u) ? 4 : 2;
            }
        } else if (n == 2) {
            int dir = (x <= y) ? 1 : -1;
            int idx = 0;
            for (int r = x; ; r += dir) {
                s_c8.mem[(uint16_t)(s_c8.I + idx++)] = s_c8.v[r];
                if (r == y) break;
            }
        } else if (n == 3) {
            int dir = (x <= y) ? 1 : -1;
            int idx = 0;
            for (int r = x; ; r += dir) {
                s_c8.v[r] = s_c8.mem[(uint16_t)(s_c8.I + idx++)];
                if (r == y) break;
            }
        }
        break;
    case 0x6000: s_c8.v[x] = nn; break;
    case 0x7000: s_c8.v[x] = (uint8_t)(s_c8.v[x] + nn); break;
    case 0x8000:
        switch (n) {
        case 0x0: s_c8.v[x] = s_c8.v[y]; break;
        case 0x1: s_c8.v[x] |= s_c8.v[y]; break;
        case 0x2: s_c8.v[x] &= s_c8.v[y]; break;
        case 0x3: s_c8.v[x] ^= s_c8.v[y]; break;
        case 0x4: {
            uint16_t sum = (uint16_t)s_c8.v[x] + (uint16_t)s_c8.v[y];
            s_c8.v[0xF] = (sum > 255) ? 1 : 0;
            s_c8.v[x] = (uint8_t)(sum & 0xFFu);
            break;
        }
        case 0x5:
            s_c8.v[0xF] = (s_c8.v[x] >= s_c8.v[y]) ? 1 : 0;
            s_c8.v[x] = (uint8_t)(s_c8.v[x] - s_c8.v[y]);
            break;
        case 0x6:
            s_c8.v[0xF] = s_c8.v[x] & 1u;
            s_c8.v[x] >>= 1;
            break;
        case 0x7:
            s_c8.v[0xF] = (s_c8.v[y] >= s_c8.v[x]) ? 1 : 0;
            s_c8.v[x] = (uint8_t)(s_c8.v[y] - s_c8.v[x]);
            break;
        case 0xE:
            s_c8.v[0xF] = (s_c8.v[x] >> 7) & 1u;
            s_c8.v[x] <<= 1;
            break;
        default: break;
        }
        break;
    case 0x9000:
        if (s_c8.v[x] != s_c8.v[y]) {
            uint16_t nxt = ((uint16_t)s_c8.mem[s_c8.pc] << 8) | s_c8.mem[(uint16_t)(s_c8.pc + 1)];
            s_c8.pc += (nxt == 0xF000u) ? 4 : 2;
        }
        break;
    case 0xA000: s_c8.I = nnn; break;
    case 0xB000: s_c8.pc = (uint16_t)(nnn + s_c8.v[0]); break;
    case 0xC000: s_c8.v[x] = c8_rand() & nn; break;
    case 0xD000: {
        uint8_t w = s_c8.hires ? 128 : 64;
        uint8_t h = s_c8.hires ? 64 : 32;
        uint8_t vx = s_c8.v[x] % w;
        uint8_t vy = s_c8.v[y] % h;
        uint8_t rows = (n == 0) ? 16 : n;
        uint8_t cols = (n == 0) ? 16 : 8;
        uint16_t addr = s_c8.I;
        s_c8.v[0xF] = 0;
        for (int p = 0; p < 2; p++) {
            if (!(s_c8.plane & (1u << p))) continue;
            for (uint8_t row = 0; row < rows; row++) {
                uint8_t py = (uint8_t)((vy + row) % h);
                uint16_t bits;
                if (cols == 16) {
                    bits = ((uint16_t)s_c8.mem[addr] << 8) | s_c8.mem[(uint16_t)(addr + 1)];
                    addr += 2;
                } else {
                    bits = (uint16_t)s_c8.mem[addr++] << 8;
                }
                for (uint8_t col = 0; col < cols; col++) {
                    if (bits & (0x8000u >> col)) {
                        uint8_t px = (uint8_t)((vx + col) % w);
                        uint32_t idx = (uint32_t)py * C8_MAX_W + px;
                        if (s_c8.gfx[p][idx]) s_c8.v[0xF] = 1;
                        s_c8.gfx[p][idx] ^= 1u;
                    }
                }
            }
        }
        s_c8.dirty = true;
        break;
    }
    case 0xE000: {
        uint16_t nxt = ((uint16_t)s_c8.mem[s_c8.pc] << 8) | s_c8.mem[(uint16_t)(s_c8.pc + 1)];
        bool skip = false;
        if (nn == 0x9E && s_c8.keys[s_c8.v[x] & 0xF]) skip = true;
        else if (nn == 0xA1 && !s_c8.keys[s_c8.v[x] & 0xF]) skip = true;
        if (skip) s_c8.pc += (nxt == 0xF000u) ? 4 : 2;
        s_c8.dirty = true;
        break;
    }
    case 0xF000:
        if (op == 0xF000u) {
            s_c8.I = ((uint16_t)s_c8.mem[s_c8.pc] << 8) | s_c8.mem[(uint16_t)(s_c8.pc + 1)];
            s_c8.pc += 2;
        } else if (op == 0xF002u) {
            /* XO-CHIP audio pattern: silent stub */
        } else if (nn == 0x01u) {
            s_c8.plane = x & 0x03u;
        } else {
            switch (nn) {
            case 0x07: s_c8.v[x] = s_c8.delay_t; break;
            case 0x0A: {
                bool any = false;
                for (int k = 0; k < 16; k++) {
                    if (s_c8.keys[k]) { s_c8.v[x] = (uint8_t)k; any = true; break; }
                }
                if (!any) s_c8.pc -= 2;
                break;
            }
            case 0x15: s_c8.delay_t = s_c8.v[x]; break;
            case 0x18: s_c8.sound_t = s_c8.v[x]; break;
            case 0x1E: s_c8.I = (uint16_t)(s_c8.I + s_c8.v[x]); break;
            case 0x29: s_c8.I = (uint16_t)((s_c8.v[x] & 0xF) * 5); break;
            case 0x30: s_c8.I = (uint16_t)(0x050 + (s_c8.v[x] & 0xF) * 10); break;
            case 0x33:
                s_c8.mem[s_c8.I]                 = s_c8.v[x] / 100;
                s_c8.mem[(uint16_t)(s_c8.I + 1)] = (s_c8.v[x] / 10) % 10;
                s_c8.mem[(uint16_t)(s_c8.I + 2)] = s_c8.v[x] % 10;
                break;
            case 0x55:
                for (int i = 0; i <= x; i++) s_c8.mem[s_c8.I++] = s_c8.v[i];
                break;
            case 0x65:
                for (int i = 0; i <= x; i++) s_c8.v[i] = s_c8.mem[s_c8.I++];
                break;
            case 0x75:
                for (int i = 0; i <= x && i < 16; i++) s_c8.rpl[i] = s_c8.v[i];
                break;
            case 0x85:
                for (int i = 0; i <= x && i < 16; i++) s_c8.v[i] = s_c8.rpl[i];
                break;
            default: break;
            }
        }
        break;
    default: break;
    }
}

static void chip8_draw(screen_t *s)
{
    (void)s;
    if (!s_c8.bg_cleared) {
        gfx_fill(0, 0, LCD_WIDTH, LCD_HEIGHT, C_BG);
        veebha_emu_rect_ccw(C8_OX - 2, C8_OY - 2, C8_OUT_W + 4, C8_OUT_H + 4, C_CARD);
        char info[48];
        snprintf(info, sizeof(info), "%.16s  *:Rst RS:Ex", s_c8.rom_name);
        veebha_emu_text_centered_ccw(C8_OY + C8_OUT_H + 6, info, C_DIM);
        s_c8.bg_cleared = true;
        s_c8.dirty = true;
    }

    if (!s_c8.dirty) return;
    s_c8.dirty = false;

    uint16_t pal[4] = {
        RGB(10, 14, 18),
        C_OK,
        C_ACCENT,
        C_TEXT
    };
    c8_update_maps();
    for (int y = 0; y < C8_OUT_H; y++) {
        uint32_t row_off = (uint32_t)s_c8_ymap[y] * C8_MAX_W;
        const uint8_t *p0 = &s_c8.gfx[0][row_off];
        const uint8_t *p1 = &s_c8.gfx[1][row_off];
        int ly = C8_OY + y;
        uint16_t *dst = veebha_emu_strip_row(ly) + C8_OX;
        for (int x = 0; x < C8_OUT_W; x += 4) {
            uint8_t sx0 = s_c8_xmap[x];
            uint8_t sx1 = s_c8_xmap[x + 1];
            uint8_t sx2 = s_c8_xmap[x + 2];
            uint8_t sx3 = s_c8_xmap[x + 3];
            dst[0] = pal[(p0[sx0] & 1u) | ((p1[sx0] & 1u) << 1)];
            dst[1] = pal[(p0[sx1] & 1u) | ((p1[sx1] & 1u) << 1)];
            dst[2] = pal[(p0[sx2] & 1u) | ((p1[sx2] & 1u) << 1)];
            dst[3] = pal[(p0[sx3] & 1u) | ((p1[sx3] & 1u) << 1)];
            dst += 4;
        }
        if ((ly & 7) == 7) {
            veebha_emu_strip_flush(ly & ~7, 8, C8_OX, C8_OX + C8_OUT_W);
        }
    }
    int rem = (C8_OY + C8_OUT_H) & 7;
    if (rem) {
        veebha_emu_strip_flush((C8_OY + C8_OUT_H) & ~7, rem, C8_OX, C8_OX + C8_OUT_W);
    }
}

static void c8_sync_keys(void)
{
    uint32_t pad = s_c8.shell_pad | veebha_emu_poll_hw_keys();
    memset(s_c8.keys, 0, sizeof(s_c8.keys));
    if (pad & EMU_KEY_UP)     { s_c8.keys[0x2] = 1; s_c8.keys[0x1] = 1; }
    if (pad & EMU_KEY_DOWN)   { s_c8.keys[0x8] = 1; s_c8.keys[0x4] = 1; }
    if (pad & EMU_KEY_LEFT)     s_c8.keys[0x4] = 1;
    if (pad & EMU_KEY_RIGHT)    s_c8.keys[0x6] = 1;
    if (pad & EMU_KEY_START)    s_c8.keys[0x5] = 1;
    if (pad & EMU_KEY_A)      { s_c8.keys[0x0] = 1; s_c8.keys[0xA] = 1; }
    if (pad & EMU_KEY_B)        s_c8.keys[0xB] = 1;
    if (pad & EMU_KEY_SELECT)   s_c8.keys[0xC] = 1;
}

static void chip8_tick(screen_t *s)
{
    (void)s;
    c8_sync_keys();
    for (int i = 0; i < 24; i++) c8_step();
    if (s_c8.delay_t > 0) s_c8.delay_t--;
    if (s_c8.sound_t > 0) s_c8.sound_t--;
    if (s_c8.dirty) ui_redraw();
}

static void chip8_leave(screen_t *s)
{
    (void)s;
    s_c8.loaded = false;
    s_c8.shell_pad = 0;
    ui_screen_mode(&s_c8.s, 0);
    if (s_c8.mem)      { free(s_c8.mem);      s_c8.mem = NULL; }
    if (s_c8.rom_copy) { free(s_c8.rom_copy); s_c8.rom_copy = NULL; }
    s_c8.rom_len = 0;
}

static void chip8_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    uint32_t bits = veebha_emu_key_bit(ev->code);
    if (bits) {
        if (ev->down) s_c8.shell_pad |= bits;
        else          s_c8.shell_pad &= ~bits;
        c8_sync_keys();
    }

    if (!ev->down) return;
    if (ev->code == KEY_STAR) {
        if (s_c8.rom_copy && s_c8.rom_len > 0)
            c8_reset(s_c8.rom_copy, s_c8.rom_len, s_c8.rom_name);
        else
            c8_reset(s_pong_rom, sizeof(s_pong_rom), "Pong (Built-in)");
        s_c8.bg_cleared = false;
        s_c8.dirty = true;
        ui_redraw();
    } else if (ev->code == KEY_RSOFT) {
        ui_pop();
    }
}

void veebha_app_chip8_open_file(const char *path)
{
    if (s_c8.rom_copy) { free(s_c8.rom_copy); s_c8.rom_copy = NULL; }
    s_c8.rom_len = 0;
    s_c8.bg_cleared = false;
    veebha_emu_strip_clear();

    bool ok = false;
    if (path && path[0]) {
#if BOARD_HAS_FATFS
        extern bool veebha_sd_ensure_mounted(void);
        veebha_sd_ensure_mounted();
#endif
        FILE *f = fopen(path, "rb");
        if (f) {
            uint8_t *buf = (uint8_t *)malloc(C8_MEM_SZ - 0x200);
            if (buf) {
                size_t br = fread(buf, 1, C8_MEM_SZ - 0x200, f);
                if (br > 0) {
                    s_c8.rom_copy = buf;
                    s_c8.rom_len = (uint32_t)br;
                    const char *base = strrchr(path, '/');
                    c8_reset(buf, (uint32_t)br, base ? base + 1 : path);
                    ok = true;
                } else {
                    free(buf);
                }
            }
            fclose(f);
        }
    }
    if (!ok) {
        c8_reset(s_pong_rom, sizeof(s_pong_rom), "Pong (Built-in)");
    }
    s_c8.s.title   = "CHIP-8 Console";
    s_c8.s.left    = NULL;
    s_c8.s.center  = NULL;
    s_c8.s.right   = "Exit";
    s_c8.s.tick_ms = 16;
    s_c8.s.draw    = chip8_draw;
    s_c8.s.key     = chip8_key;
    s_c8.s.tick    = chip8_tick;
    s_c8.s.leave   = chip8_leave;
    ui_push(&s_c8.s);
    ui_screen_mode(&s_c8.s, UI_MODE_FULL | UI_MODE_RAW_KEYS | UI_MODE_AWAKE);
}

void veebha_app_chip8_open(void)
{
    veebha_app_chip8_open_file(NULL);
}
