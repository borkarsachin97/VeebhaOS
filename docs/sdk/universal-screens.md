# Universal Multi-Screen & Responsive UI Design

VeebhaOS v2.0 decouples layout logic from fixed screen dimensions so applications adapt cleanly across compact **176x220**, **240x320 QVGA**, or larger portrait panels without LVGL overhead.

---

## 1. Display Resolution & Chrome Tokens (`veebha_ui.h`)

Never hardcode pixel widths like `176` or heights like `220` in UI code. Always derive coordinates from the compile-time layout macros in [`sdk/ui/include/veebha_ui.h`](../../sdk/ui/include/veebha_ui.h):

```c
#define LCD_WIDTH    CONFIG_DISP_HOR_RES
#define LCD_HEIGHT   CONFIG_DISP_VER_RES

#define UI_STATUS_H  16
#define UI_TITLE_H   18
#define UI_SOFT_H    20
#define UI_TOP       (UI_STATUS_H + UI_TITLE_H)       /* 34 px */
#define UI_BOTTOM    (LCD_HEIGHT - UI_SOFT_H)         /* LCD_HEIGHT - 20 */
#define UI_CONTENT_H (UI_BOTTOM - UI_TOP)             /* Usable chrome height */

#define UI_PAD       4
#define UI_ROW_H     22
#define UI_RADIUS    3
```

---

## 2. Relative Coordinate Patterns

### Safe Client Area Cards & Progress Bars
```c
static void my_screen_draw(screen_t *s) {
    (void)s;
    int card_x = UI_PAD;
    int card_w = LCD_WIDTH - (UI_PAD * 2);
    int y = UI_TOP + UI_PAD;

    gfx_round(card_x, y, card_w, 48, UI_RADIUS, C_CARD);
    gfx_text(card_x + 8, y + 8, "Telemetry Ready", C_TEXT, FONT_BODY, 1);
    gfx_bar(card_x + 8, y + 28, card_w - 16, 8, 75, 100, C_ACCENT, C_BG);
}
```

### Centered Fullscreen Viewports (`UI_MODE_FULL`)
When drawing pixel-grid arcade boards or rotated emulator buffers, compute margins dynamically from `(LCD_WIDTH - grid_w) / 2` and `(LCD_HEIGHT - grid_h) / 2` (or `UI_TOP` when keeping system chrome visible, as in `sdk/ui/src/veebha_app_snake.c`).

---

## 3. Fonts & Theme Tokens

* **Fonts**: `FONT_SMALL` and `FONT_BODY` scale automatically through `gfx_text()`, `gfx_text_width()`, and `gfx_text_centered()`, with UTF-8 Devanagari fallback via `veebha_font_deva.c`.
* **Theme Palette**: Use semantic theme colors (`C_BG`, `C_CARD`, `C_TEXT`, `C_MUTED`, `C_ACCENT`, `C_OK`, `C_WARN`, `C_ERR`) instead of raw hex values so all screens support **Dark Amber**, **Dark Cyan**, **OLED Black**, and **High Contrast B&W** automatically.
