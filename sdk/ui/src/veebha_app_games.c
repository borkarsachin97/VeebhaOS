/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Retro Arcade Game: Brick Breaker (Native Direct Framebuffer)
 * Strict Zero-FPU Integer Math, 60 FPS animation.
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_ui.h"
#include <stdio.h>

#define PADDLE_W   32
#define PADDLE_H   5
#define BALL_SZ    4
#define BRICK_ROWS 4
#define BRICK_COLS 6

typedef struct {
    screen_t s;
    int paddle_x;
    int ball_x, ball_y;
    int ball_dx, ball_dy;
    int score;
    bool game_over;
    bool won;
    uint8_t bricks[BRICK_ROWS][BRICK_COLS];
} brick_game_t;

static brick_game_t s_game;

static void reset_game(void)
{
    s_game.paddle_x = (LCD_WIDTH - PADDLE_W) / 2;
    s_game.ball_x = LCD_WIDTH / 2;
    s_game.ball_y = UI_TOP + 100;
    s_game.ball_dx = 2;
    s_game.ball_dy = -2;
    s_game.score = 0;
    s_game.game_over = false;
    s_game.won = false;

    for (int r = 0; r < BRICK_ROWS; r++) {
        for (int c = 0; c < BRICK_COLS; c++) {
            s_game.bricks[r][c] = 1;
        }
    }
}

static void brick_game_draw(screen_t *s)
{
    (void)s;
    /* Draw Bricks */
    int bw = (LCD_WIDTH - 2 * UI_PAD - 4) / BRICK_COLS;
    int bh = 8;
    int bricks_left = 0;

    for (int r = 0; r < BRICK_ROWS; r++) {
        for (int c = 0; c < BRICK_COLS; c++) {
            if (s_game.bricks[r][c]) {
                bricks_left++;
                int bx = UI_PAD + 2 + c * bw;
                int by = UI_TOP + 6 + r * (bh + 3);
                uint16_t color = (r == 0) ? C_BAD : ((r == 1) ? C_ACCENT : ((r == 2) ? C_OK : C_DIM));
                gfx_round(bx, by, bw - 2, bh, 2, color);
            }
        }
    }

    if (bricks_left == 0)
        s_game.won = true;

    /* Draw Paddle */
    int py = UI_BOTTOM - 12;
    gfx_round(s_game.paddle_x, py, PADDLE_W, PADDLE_H, 2, C_ACCENT);

    /* Draw Ball */
    gfx_fill(s_game.ball_x, s_game.ball_y, BALL_SZ, BALL_SZ, C_TEXT);

    /* Score HUD */
    char score_str[24];
    snprintf(score_str, sizeof(score_str), "Score: %d", s_game.score);
    gfx_text(UI_PAD + 4, UI_TOP + UI_CONTENT_H - 14, score_str, C_DIM, FONT_SMALL, 1, 0);

    /* Overlays */
    if (s_game.game_over) {
        gfx_shade(0, UI_TOP, LCD_WIDTH, UI_CONTENT_H, RGB(0, 0, 0), 160);
        gfx_round(UI_PAD + 10, UI_TOP + 40, LCD_WIDTH - 2 * UI_PAD - 20, 50, UI_RADIUS, C_CARD);
        gfx_text_centered(UI_TOP + 48, "GAME OVER", C_BAD, FONT_LARGE, 1);
        gfx_text_centered(UI_TOP + 68, "Press Center to Restart", C_TEXT, FONT_SMALL, 1);
    } else if (s_game.won) {
        gfx_shade(0, UI_TOP, LCD_WIDTH, UI_CONTENT_H, RGB(0, 0, 0), 160);
        gfx_round(UI_PAD + 10, UI_TOP + 40, LCD_WIDTH - 2 * UI_PAD - 20, 50, UI_RADIUS, C_CARD);
        gfx_text_centered(UI_TOP + 48, "YOU WIN!", C_OK, FONT_LARGE, 1);
        gfx_text_centered(UI_TOP + 68, "Press Center to Restart", C_TEXT, FONT_SMALL, 1);
    }
}

static void brick_game_tick(screen_t *s)
{
    (void)s;
    if (s_game.game_over || s_game.won) return;

    /* Ball physics */
    s_game.ball_x += s_game.ball_dx;
    s_game.ball_y += s_game.ball_dy;

    /* Wall bounce */
    if (s_game.ball_x <= UI_PAD) {
        s_game.ball_x = UI_PAD;
        s_game.ball_dx = -s_game.ball_dx;
    } else if (s_game.ball_x >= LCD_WIDTH - UI_PAD - BALL_SZ) {
        s_game.ball_x = LCD_WIDTH - UI_PAD - BALL_SZ;
        s_game.ball_dx = -s_game.ball_dx;
    }

    if (s_game.ball_y <= UI_TOP) {
        s_game.ball_y = UI_TOP;
        s_game.ball_dy = -s_game.ball_dy;
    }

    /* Paddle bounce */
    int py = UI_BOTTOM - 12;
    if (s_game.ball_y + BALL_SZ >= py && s_game.ball_y <= py + PADDLE_H) {
        if (s_game.ball_x + BALL_SZ >= s_game.paddle_x && s_game.ball_x <= s_game.paddle_x + PADDLE_W) {
            s_game.ball_dy = -s_game.ball_dy;
            s_game.ball_y = py - BALL_SZ;
        }
    }

    /* Brick collision */
    int bw = (LCD_WIDTH - 2 * UI_PAD - 4) / BRICK_COLS;
    int bh = 8;
    for (int r = 0; r < BRICK_ROWS; r++) {
        for (int c = 0; c < BRICK_COLS; c++) {
            if (s_game.bricks[r][c]) {
                int bx = UI_PAD + 2 + c * bw;
                int by = UI_TOP + 6 + r * (bh + 3);
                if (s_game.ball_x + BALL_SZ >= bx && s_game.ball_x <= bx + bw - 2 &&
                    s_game.ball_y + BALL_SZ >= by && s_game.ball_y <= by + bh) {
                    s_game.bricks[r][c] = 0;
                    s_game.ball_dy = -s_game.ball_dy;
                    s_game.score += 10;
                    break;
                }
            }
        }
    }

    /* Bottom out */
    if (s_game.ball_y > UI_BOTTOM) {
        s_game.game_over = true;
    }
}

static void brick_game_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (ev->code == KEY_LEFT || ev->code == KEY_4) {
        if (s_game.paddle_x > UI_PAD + 4)
            s_game.paddle_x -= 8;
        ui_redraw();
    } else if (ev->code == KEY_RIGHT || ev->code == KEY_6) {
        if (s_game.paddle_x + PADDLE_W < LCD_WIDTH - UI_PAD - 4)
            s_game.paddle_x += 8;
        ui_redraw();
    } else if (ev->code == KEY_CENTER) {
        if (s_game.game_over || s_game.won) {
            reset_game();
            ui_redraw();
        }
    } else if (ev->code == KEY_RSOFT) {
        ui_pop();
    }
}

static screen_t s_brick_game_screen = {
    .title   = "Brick Breaker",
    .left    = "< 4",
    .center  = "Play",
    .right   = "Back",
    .draw    = brick_game_draw,
    .tick    = brick_game_tick,
    .key     = brick_game_key,
    .tick_ms = 33 /* ~30 FPS */
};

void veebha_app_brick_game_open(void)
{
    reset_game();
    ui_push(&s_brick_game_screen);
}
