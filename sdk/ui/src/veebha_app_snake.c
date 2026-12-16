/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Classic Retro Snake Arcade (Native Direct Framebuffer)
 * Integer grid physics, keypad 2/4/6/8 controls, food generation,
 * score tracking, and instant game over restart.
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_ui.h"
#include <stdio.h>

#define GRID_COLS 16
#define GRID_ROWS 18
#define CELL_SIZE 10

#define ARENA_X ((LCD_WIDTH - (GRID_COLS * CELL_SIZE)) / 2)
#define ARENA_Y (UI_TOP + 20)
#define MAX_SNAKE_LEN (GRID_COLS * GRID_ROWS)

typedef struct {
    int8_t x;
    int8_t y;
} point_t;

typedef enum {
    DIR_UP = 0,
    DIR_RIGHT,
    DIR_DOWN,
    DIR_LEFT
} dir_t;

static point_t s_snake[MAX_SNAKE_LEN];
static int     s_snake_len = 4;
static dir_t   s_snake_dir = DIR_RIGHT;
static point_t s_food;
static int     s_score = 0;
static int     s_high_score = 120;
static bool    s_game_over = false;
static bool    s_paused = false;
static int     s_tick_counter = 0;
static int     s_speed_div = 6; /* update every 6 frames */

static screen_t s_snake_screen;

static void spawn_food(void)
{
    static unsigned seed = 987654321;
    bool collision;
    do {
        collision = false;
        seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF;
        s_food.x = seed % GRID_COLS;
        seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF;
        s_food.y = seed % GRID_ROWS;

        for (int i = 0; i < s_snake_len; i++) {
            if (s_snake[i].x == s_food.x && s_snake[i].y == s_food.y) {
                collision = true;
                break;
            }
        }
    } while (collision);
}

static void snake_reset(void)
{
    s_snake_len = 4;
    s_snake_dir = DIR_RIGHT;
    s_score = 0;
    s_game_over = false;
    s_paused = false;
    s_tick_counter = 0;
    s_speed_div = 6;

    int start_x = 6;
    int start_y = 8;
    for (int i = 0; i < s_snake_len; i++) {
        s_snake[i].x = start_x - i;
        s_snake[i].y = start_y;
    }
    spawn_food();
}

static void snake_step(void)
{
    if (s_game_over || s_paused) return;

    point_t head = s_snake[0];
    switch (s_snake_dir) {
        case DIR_UP:    head.y--; break;
        case DIR_DOWN:  head.y++; break;
        case DIR_LEFT:  head.x--; break;
        case DIR_RIGHT: head.x++; break;
    }

    /* Wall collision */
    if (head.x < 0 || head.x >= GRID_COLS || head.y < 0 || head.y >= GRID_ROWS) {
        s_game_over = true;
        if (s_score > s_high_score) s_high_score = s_score;
        return;
    }

    /* Self collision */
    for (int i = 0; i < s_snake_len - 1; i++) {
        if (s_snake[i].x == head.x && s_snake[i].y == head.y) {
            s_game_over = true;
            if (s_score > s_high_score) s_high_score = s_score;
            return;
        }
    }

    /* Check Food */
    bool ate = (head.x == s_food.x && head.y == s_food.y);
    if (ate) {
        s_score += 10;
        if (s_snake_len < MAX_SNAKE_LEN) s_snake_len++;
        if (s_score % 50 == 0 && s_speed_div > 2) {
            s_speed_div--; /* speed up */
        }
        spawn_food();
    }

    /* Move body */
    for (int i = s_snake_len - 1; i > 0; i--) {
        s_snake[i] = s_snake[i - 1];
    }
    s_snake[0] = head;
}

static void snake_draw(screen_t *s)
{
    (void)s;

    /* Update game loop */
    s_tick_counter++;
    if (s_tick_counter >= s_speed_div) {
        s_tick_counter = 0;
        snake_step();
    }

    /* Score Header HUD */
    char hud_buf[48];
    snprintf(hud_buf, sizeof(hud_buf), "Score: %d  Best: %d", s_score, s_high_score);
    gfx_text_centered(UI_TOP + 4, hud_buf, C_ACCENT, FONT_SMALL, 1);

    /* Arena Border */
    int aw = GRID_COLS * CELL_SIZE;
    int ah = GRID_ROWS * CELL_SIZE;
    gfx_round(ARENA_X - 2, ARENA_Y - 2, aw + 4, ah + 4, 3, C_CARD);
    gfx_fill(ARENA_X, ARENA_Y, aw, ah, C_BG);

    /* Food */
    int fx = ARENA_X + s_food.x * CELL_SIZE;
    int fy = ARENA_Y + s_food.y * CELL_SIZE;
    gfx_round(fx + 1, fy + 1, CELL_SIZE - 2, CELL_SIZE - 2, 2, C_ERR);

    /* Snake Body */
    for (int i = 0; i < s_snake_len; i++) {
        int sx = ARENA_X + s_snake[i].x * CELL_SIZE;
        int sy = ARENA_Y + s_snake[i].y * CELL_SIZE;
        uint16_t col = (i == 0) ? C_OK : C_ACCENT;
        gfx_round(sx + 1, sy + 1, CELL_SIZE - 2, CELL_SIZE - 2, (i == 0) ? 3 : 2, col);
    }

    /* Modals: Paused or Game Over */
    if (s_game_over) {
        int my = ARENA_Y + ah / 2 - 25;
        gfx_round(ARENA_X + 10, my, aw - 20, 50, 4, C_CARD);
        gfx_text_centered(my + 10, "GAME OVER!", C_ERR, FONT_BODY, 1);
        gfx_text_centered(my + 28, "Press Center to retry", C_TEXT, FONT_SMALL, 1);
    } else if (s_paused) {
        int my = ARENA_Y + ah / 2 - 20;
        gfx_round(ARENA_X + 16, my, aw - 32, 40, 4, C_CARD);
        gfx_text_centered(my + 12, "PAUSED", C_ACCENT, FONT_BODY, 1);
    }
}

static void snake_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (s_game_over) {
        if (ev->code == KEY_CENTER || ev->code == KEY_LSOFT) {
            snake_reset();
            ui_redraw();
        } else if (ev->code == KEY_RSOFT) {
            ui_pop();
        }
        return;
    }

    /* Keypad 2/4/6/8 or D-Pad navigation */
    if (ev->code == KEY_UP || ev->code == KEY_2) {
        if (s_snake_dir != DIR_DOWN) s_snake_dir = DIR_UP;
    } else if (ev->code == KEY_DOWN || ev->code == KEY_8) {
        if (s_snake_dir != DIR_UP) s_snake_dir = DIR_DOWN;
    } else if (ev->code == KEY_LEFT || ev->code == KEY_4) {
        if (s_snake_dir != DIR_RIGHT) s_snake_dir = DIR_LEFT;
    } else if (ev->code == KEY_RIGHT || ev->code == KEY_6) {
        if (s_snake_dir != DIR_LEFT) s_snake_dir = DIR_RIGHT;
    } else if (ev->code == KEY_CENTER) {
        s_paused = !s_paused;
        s_snake_screen.center = s_paused ? "Resume" : "Pause";
        ui_redraw();
    } else if (ev->code == KEY_RSOFT) {
        ui_pop();
    }
}

static screen_t s_snake_screen = {
    .title   = "Snake",
    .left    = "Restart",
    .center  = "Pause",
    .right   = "Exit",
    .draw    = snake_draw,
    .key     = snake_key,
    .tick_ms = 20
};

void veebha_app_snake_open(void)
{
    snake_reset();
    ui_push(&s_snake_screen);
}
