# Window Manager & Screen Stack Architecture (`veebha_ui.c`)

Feature phone navigation differs fundamentally from desktop GUIs: users operate exclusively with a D-Pad, two Softkeys (`KEY_LSOFT` / `KEY_RSOFT`), Call/End keys, and a numeric keypad. VeebhaOS v2.0 implements a lightweight, stack-based native window manager inside [`sdk/ui/src/veebha_ui.c`](../../sdk/ui/src/veebha_ui.c) declared in [`sdk/ui/include/veebha_ui.h`](../../sdk/ui/include/veebha_ui.h).

---

## 1. The `screen_t` Navigation Model

Every application screen defines a lightweight `screen_t` descriptor (static or heap-allocated) containing lifecycle hooks, softkey labels, and flags:

```c
struct screen {
    const char *title;
    const char *left;    /* Left Softkey label (NULL = empty) */
    const char *center;  /* Center OK label (NULL = empty) */
    const char *right;   /* Right Softkey label (NULL = empty) */
    void (*on_enter)(screen_t *s);
    void (*on_exit)(screen_t *s);
    void (*draw)(screen_t *s);
    void (*key)(screen_t *s, const key_event_t *ev);
    void (*tick)(screen_t *s, uint32_t dt_ms);
    void      *user;
    uint16_t   tick_ms;  /* Non-zero enables periodic redraw/tick */
    uint8_t    flags;    /* UI_MODE_FULL | UI_MODE_RAW_KEYS | UI_MODE_AWAKE */
};
```

The window manager maintains a stack of up to `UI_MAX_STACK` (`16`) active screens:
1. **`ui_push(screen_t *s)`**: Calls `on_enter` and transitions immediately to the pushed screen.
2. **`ui_pop(void)`**: Calls `on_exit` on the top screen and reveals the underlying screen.
3. **`ui_home(void)`**: Pops all screens down to index `0` (Home / Idle screen).
4. **`ui_top(void)` / `ui_depth(void)`**: Inspects the active top screen or current stack depth.

---

## 2. Chrome Layout & Screen Regions

By default (`flags == 0`), the window manager automatically frames the top screen around a reserved content viewport (`UI_TOP .. UI_BOTTOM`):

```text
+-----------------------------------+  y = 0
| 12:45   [USB] [BATT] [Theme/Sig]  |  UI_STATUS_H (16px) - Status Bar
+-----------------------------------+  y = 16
| <Screen Title>                    |  UI_TITLE_H  (18px) - Title Header
+-----------------------------------+  y = UI_TOP (34px)
|                                   |
|  Client Application Viewport      |  UI_CONTENT_H
|  (LCD_WIDTH x UI_CONTENT_H)       |  (e.g. 176x166 on 176x220 panel)
|                                   |
+-----------------------------------+  y = UI_BOTTOM (LCD_HEIGHT - UI_SOFT_H)
| LSK (Menu)   [OK]   RSK (Back)    |  UI_SOFT_H (20px) - Softkey Bar
+-----------------------------------+  y = LCD_HEIGHT
```

---

## 3. Display & Input Modes (`screen.flags`)

Applications can customize chrome and power behavior with `ui_screen_mode(screen_t *s, unsigned flags)` or directly on `screen_t.flags`:

| Flag | Value | Behavior |
| :--- | :---: | :--- |
| **`UI_MODE_FULL`** | `1u` | Hides status strip, title header, and softkey bar; app owns `0..LCD_WIDTH x 0..LCD_HEIGHT` (used by emulators, Snake, Brick, and Camera viewfinder). |
| **`UI_MODE_RAW_KEYS`** | `2u` | Passes key events straight to `screen->key()` without triggering global shortcuts such as Quick Settings or screen-lock handling. |
| **`UI_MODE_AWAKE`** | `4u` | Prevents automatic backlight dim / screen lock while active (e.g., long-running emulators, Java ME midlets, or live telemetry monitors). |

---

## 4. Universal Overlays (`veebha_panel.c` & `veebha_notif.c`)

* **Quick Settings Drawer**: Holding `KEY_DIAL` (or invoking from Quick Actions) opens a native modal overlay (`veebha_panel.c`) above the current screen for Torch level (`0..7`), Bluetooth toggle, Silent mode, Brightness, Volume, and Power Profile (`Normal` / `Silent` / `Outdoor`), plus ongoing music playback controls and live notification cards.
* **Confirmation & Input Modals (`veebha_widgets.c` / `veebha_textedit.c`)**: `ui_confirm()`, `ui_message()`, `ui_choose()`, `ui_toast()`, and multi-tap/T9 `ui_text_edit()` push temporary overlay dialogs on the active stack and invoke completion callbacks cleanly.
