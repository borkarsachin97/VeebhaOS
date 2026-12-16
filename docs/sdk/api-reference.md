# VeebhaOS Core SDK API Reference

The VeebhaOS v2.0 SDK provides pure C99 primitives for direct RGB565 graphics, `screen_t` window navigation, keypad handling, list/dialog widgets, CRC32 persistence, telephony, and hardware telemetry.

---

## 1. Screen & Window Stack (`veebha_ui.h`)

Declared in [`sdk/ui/include/veebha_ui.h`](../../sdk/ui/include/veebha_ui.h).

### `ui_push` / `ui_pop` / `ui_home`
```c
void ui_push(screen_t *s);
void ui_pop(void);
void ui_home(void);
```
Pushes a screen onto the 16-level navigation stack (`on_enter`), pops back one screen (`on_exit`), or returns straight to Home.

### `ui_redraw` / `ui_screen_mode`
```c
void ui_redraw(void);
void ui_screen_mode(screen_t *s, unsigned flags);
```
Marks the active screen dirty for the next frame or applies `UI_MODE_FULL`, `UI_MODE_RAW_KEYS`, or `UI_MODE_AWAKE`.

### Modal Dialogs & Lists (`veebha_widgets.h` / `veebha_ui.h`)
```c
void ui_toast(const char *msg, uint32_t duration_ms);
void ui_confirm(const char *title, const char *msg,
                void (*on_yes)(void *), void *arg);
void ui_message(const char *title, const char *msg);
void ui_choose(const char *title, const char **items, int count,
               int initial, void (*on_pick)(int idx, void *), void *arg);
```

---

## 2. Direct RGB565 Graphics Primitives (`veebha_gfx.c`)

All drawing writes directly into `g_veebha_framebuffer` (`lcd_fb`) using 16-bit RGB565 colors built with `RGB(r, g, b)` or active theme tokens (`C_BG`, `C_CARD`, `C_TEXT`, `C_MUTED`, `C_ACCENT`, `C_OK`, `C_WARN`, `C_ERR`):

```c
void gfx_fill(int x, int y, int w, int h, uint16_t color);
void gfx_rect(int x, int y, int w, int h, uint16_t color);
void gfx_hline(int x, int y, int w, uint16_t color);
void gfx_line(int x0, int y0, int x1, int y1, uint16_t color);
void gfx_round(int x, int y, int w, int h, int r, uint16_t color);
void gfx_round_alpha(int x, int y, int w, int h, int r, uint16_t color, uint8_t alpha);
void gfx_text(int x, int y, const char *s, uint16_t color, uint8_t font, uint8_t scale);
int  gfx_text_width(const char *s, uint8_t font, uint8_t scale);
void gfx_text_centered(int y, const char *s, uint16_t color, uint8_t font, uint8_t scale);
void gfx_bar(int x, int y, int w, int h, int val, int max, uint16_t fg, uint16_t bg);
void gfx_graph(int x, int y, int w, int h, const uint16_t *vals, int count,
               uint16_t max_val, uint16_t line_col, uint16_t bg_col);
```

---

## 3. Persistent Config Database (`veebha_db.h`)

Declared in [`sdk/ui/include/veebha_db.h`](../../sdk/ui/include/veebha_db.h):

```c
void db_init(void);
bool db_set_int(const char *key, int32_t val);
int32_t db_get_int(const char *key, int32_t def);
bool db_set_str(const char *key, const char *val);
const char *db_get_str(const char *key, const char *def);
bool db_del(const char *key);
bool db_has(const char *key);
```
Persists key-value settings using IEEE CRC32 verification in `VDB1` format (`0:/veebha.db` on FatFs or `/tmp/veebha_sim.db` on POSIX).

---

## 4. Hardware Abstraction & Telemetry (`veebha_hal.h`)

Declared in [`sdk/include/veebha_hal.h`](../../sdk/include/veebha_hal.h):

```c
void     veebha_hal_get_status(veebha_status_info_t *out);
uint32_t veebha_hal_status_sig(void);
uint32_t veebha_hal_prof_ticks(void);
uint32_t veebha_hal_uptime_ms(void);
void     veebha_hal_get_sys_metrics(veebha_sys_metrics_t *out);
void     veebha_hal_fill32(void *dst, uint32_t pattern32, uint32_t size_bytes);
```

---

## 5. Telephony & Shell (`veebha_phone.h`, `veebha_shell.h`)

* **Telephony**: `veebha_phone_dial()`, `veebha_phone_incoming()`, `veebha_phone_answer()`, `veebha_phone_hangup()`, `veebha_sms_add()`.
* **Agent Shell**: `veebha_shell_register_cmd()` allows boards or apps to register custom CLI commands alongside `shot`, `key`, `open`, `ps`, `peek`, and `poke`.
