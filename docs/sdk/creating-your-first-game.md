# Creating Your First 2D Game on VeebhaOS v2.0

This tutorial walks through creating a smooth, 60 FPS retro arcade screen in **VeebhaOS v2.0** using pure integer arithmetic and the native Direct-RGB565 framebuffer engine (zero LVGL, zero floating-point).

---

## 1. Native `screen_t` Game Lifecycle

Every built-in game (such as [`sdk/ui/src/veebha_app_snake.c`](../../sdk/ui/src/veebha_app_snake.c)) follows one simple pattern:
1. **Static Integer State**: Keep player position, velocity, score, and game-over flag in static integers.
2. **Tick & Render (`draw` + `tick_ms`)**: Set `.tick_ms = 16` or `20` on `screen_t` so the window manager drives your game loop smoothly.
3. **Direct Framebuffer Primitives (`gfx_*`)**: Paint shapes with `gfx_fill()`, `gfx_round()`, and `gfx_text_centered()`.
4. **Keypad Controls (`key`)**: Handle D-Pad (`KEY_UP/DOWN/LEFT/RIGHT`), numpad (`KEY_2/4/6/8`), `KEY_CENTER`, and `KEY_RSOFT` (`ui_pop()`).

---

## 2. Step 1: Define Game State

```c
#include "veebha_ui.h"
#include <stdio.h>

static int  s_px = LCD_WIDTH / 2;
static int  s_py = UI_TOP + UI_CONTENT_H / 2;
static int  s_vx = 2;
static int  s_score = 0;
static bool s_paused = false;

static screen_t s_my_game_screen;
```

---

## 3. Step 2: Implement Drawing & Physics (`tick` + `draw`)

```c
static void my_game_tick(screen_t *s, uint32_t dt_ms)
{
    (void)s;
    (void)dt_ms;
    if (s_paused) return;

    s_px += s_vx;
    if (s_px <= 10 || s_px >= LCD_WIDTH - 22) {
        s_vx = -s_vx;
        s_score += 10;
    }
}

static void my_game_draw(screen_t *s)
{
    (void)s;
    char hud[32];

    gfx_fill(0, UI_TOP, LCD_WIDTH, UI_CONTENT_H, C_BG);
    snprintf(hud, sizeof(hud), "SCORE %d", s_score);
    gfx_text(UI_PAD, UI_TOP + 4, hud, C_ACCENT, FONT_SMALL, 1);

    /* Draw player block using rounded rectangle */
    gfx_round(s_px, s_py, 12, 12, 3, s_paused ? C_WARN : C_OK);

    if (s_paused) {
        gfx_text_centered(UI_TOP + UI_CONTENT_H / 2, "PAUSED", C_ACCENT, FONT_BODY, 1);
    }
}
```

---

## 4. Step 3: Handle Keypad Input & Register the Screen

```c
static void my_game_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (ev->code == KEY_UP || ev->code == KEY_2) {
        if (s_py > UI_TOP + 20) s_py -= 6;
    } else if (ev->code == KEY_DOWN || ev->code == KEY_8) {
        if (s_py < UI_BOTTOM - 16) s_py += 6;
    } else if (ev->code == KEY_CENTER) {
        s_paused = !s_paused;
    } else if (ev->code == KEY_RSOFT) {
        ui_pop();
        return;
    }
    ui_redraw();
}

static screen_t s_my_game_screen = {
    .title   = "Pixel Bounce",
    .left    = "Pause",
    .center  = "OK",
    .right   = "Exit",
    .draw    = my_game_draw,
    .key     = my_game_key,
    .tick    = my_game_tick,
    .tick_ms = 20,
    .flags   = UI_MODE_AWAKE
};

void my_game_open(void)
{
    s_score = 0;
    s_paused = false;
    ui_push(&s_my_game_screen);
}
```

For full-screen arcade games without top status or bottom softkey chrome, add `UI_MODE_FULL` (`flags = UI_MODE_FULL | UI_MODE_AWAKE`) and render across `0..LCD_WIDTH x 0..LCD_HEIGHT`. Test your screen rapidly on desktop with `make sim` and inspect frames via `tools/veebha-shell.py shot`.
