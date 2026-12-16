/*
 * VeebhaOS - Telephony UI layer
 *
 * SPDX-License-Identifier: MIT
 */
#include "veebha_phone.h"
#include "veebha_ui.h"
#include "veebha_notif.h"
#include "sdk/include/veebha_hal.h"
#include "veebha_db.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/* ---- Weak board hooks --------------------------------------------------- */
#if defined(__GNUC__)
#define PHONE_WEAK __attribute__((weak))
#else
#define PHONE_WEAK
#endif

PHONE_WEAK bool veebha_phone_hal_dial(const char *number) { (void)number; return true; }
PHONE_WEAK void veebha_phone_hal_hangup(void) { }
PHONE_WEAK bool veebha_phone_hal_sms_send(const char *number, const char *text)
{
    (void)number; (void)text;
    return true;
}

/* ---- Call state --------------------------------------------------------- */
typedef struct {
    bool active;
    bool incoming;
    char name[24];
    char number[20];
    uint32_t started_ms;
} call_state_t;

static call_state_t s_call;

static screen_t s_call_screen;
static screen_t s_incoming_screen;

/* Bounded copy without printf machinery (and without truncation warnings). */
static void copy_str(char *dst, size_t n, const char *src)
{
    if (!dst || n == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t i = 0;
    while (i + 1 < n && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static uint32_t call_elapsed_s(void)
{
    if (!s_call.active) return 0;
    uint32_t now = veebha_hal_uptime_ms();
    if (now < s_call.started_ms) return 0;
    return (now - s_call.started_ms) / 1000u;
}

/* ---- Call log ----------------------------------------------------------- */
static call_entry_t s_log[VEEBHA_CALL_LOG_MAX];
static int s_log_count = 0;
static bool s_log_loaded = false;

/* One DB value per column: "name|number|dur".  Direction and epoch time go in
 * separate small keys so the 64-byte string limit is never a problem. */
static void log_restore(void)
{
    if (s_log_loaded) return;
    s_log_loaded = true;
#if VEEBHA_PHONE_RECORDING
    int n = db_get_int("call.count", 0);
    if (n < 0) n = 0;
    if (n > VEEBHA_CALL_LOG_MAX) n = VEEBHA_CALL_LOG_MAX;
    s_log_count = 0;
    char key[24];
    for (int i = 0; i < n; i++) {
        snprintf(key, sizeof(key), "call.%d", i);
        const char *v = db_get_str(key, NULL);
        if (!v || !v[0]) break;
        const char *bar = strchr(v, '|');
        if (!bar) break;
        memset(&s_log[s_log_count], 0, sizeof(s_log[0]));
        size_t nlen = (size_t)(bar - v);
        if (nlen >= sizeof(s_log[0].name)) nlen = sizeof(s_log[0].name) - 1;
        memcpy(s_log[s_log_count].name, v, nlen);
        s_log[s_log_count].name[nlen] = '\0';
        const char *bar2 = strchr(bar + 1, '|');
        const char *num = bar + 1;
        size_t numlen = bar2 ? (size_t)(bar2 - num) : strlen(num);
        if (numlen >= sizeof(s_log[0].number)) numlen = sizeof(s_log[0].number) - 1;
        memcpy(s_log[s_log_count].number, num, numlen);
        s_log[s_log_count].number[numlen] = '\0';
        if (bar2) s_log[s_log_count].duration_s = (uint16_t)atoi(bar2 + 1);

        snprintf(key, sizeof(key), "call.%d.dir", i);
        s_log[s_log_count].dir = (uint8_t)db_get_int(key, CALL_DIR_OUTGOING);
        snprintf(key, sizeof(key), "call.%d.when", i);
        s_log[s_log_count].when_ms = (uint32_t)db_get_int(key, 0);
        s_log_count++;
    }
#endif
}

static void log_persist(void)
{
#if VEEBHA_PHONE_RECORDING
    char key[24];
    db_set_int("call.count", s_log_count);
    for (int i = 0; i < s_log_count; i++) {
        /* name(24) + '|' + number(20) + '|' + dur -> always < 64 bytes */
        char v[DB_VAL_MAX];
        char nm[25], num[21];
        copy_str(nm, sizeof(nm), s_log[i].name);
        copy_str(num, sizeof(num), s_log[i].number);
        snprintf(v, sizeof(v), "%s|%s|%u", nm, num, (unsigned)s_log[i].duration_s);
        snprintf(key, sizeof(key), "call.%d", i);
        db_set_str(key, v);
        snprintf(key, sizeof(key), "call.%d.dir", i);
        db_set_int(key, (int32_t)s_log[i].dir);
        snprintf(key, sizeof(key), "call.%d.when", i);
        db_set_int(key, (int32_t)s_log[i].when_ms);
    }
#endif
}

static void log_push(const char *name, const char *number, uint8_t dir, uint16_t dur)
{
    log_restore();
    for (int i = VEEBHA_CALL_LOG_MAX - 1; i > 0; i--)
        s_log[i] = s_log[i - 1];
    memset(&s_log[0], 0, sizeof(s_log[0]));
    copy_str(s_log[0].name, sizeof(s_log[0].name), name);
    copy_str(s_log[0].number, sizeof(s_log[0].number), number);
    s_log[0].dir = dir;
    s_log[0].duration_s = dur;
    s_log[0].when_ms = veebha_hal_uptime_ms();
    if (s_log_count < VEEBHA_CALL_LOG_MAX) s_log_count++;
    log_persist();
}

int veebha_phone_log_count(void)
{
    log_restore();
    return s_log_count;
}

bool veebha_phone_log_get(int recency, call_entry_t *out)
{
    log_restore();
    if (!out || recency < 0 || recency >= s_log_count) return false;
    *out = s_log[recency];
    return true;
}

void veebha_phone_log_clear(void)
{
    s_log_loaded = true;
    s_log_count = 0;
    memset(s_log, 0, sizeof(s_log));
    log_persist();
}

/* ---- Active call screen -------------------------------------------------- */
static void call_draw(screen_t *s)
{
    (void)s;
    int y = UI_TOP + 14;
    gfx_text_centered(y, s_call.incoming ? "In Call" : "Calling", C_DIM, FONT_SMALL, 1);

    y += 26;
    gfx_icon(LCD_WIDTH / 2 - VEEBHA_ICON_SIZE / 2, y, &icon_phone, C_ACCENT);

    y += 24;
    char name_buf[28];
    copy_str(name_buf, sizeof(name_buf), s_call.name[0] ? s_call.name : s_call.number);
    gfx_text_centered(y, name_buf, C_TEXT, FONT_BODY, 1);
    gfx_text_centered(y + 16, s_call.number, C_DIM, FONT_SMALL, 1);

    y += 44;
    char t[16];
    uint32_t e = call_elapsed_s();
    snprintf(t, sizeof(t), "%02u:%02u", (unsigned)(e / 60u), (unsigned)(e % 60u));
    gfx_text_centered(y, t, C_OK, FONT_LARGE, 1);

    gfx_text_centered(UI_BOTTOM - 26, "AMR-NB 8kHz", C_DIM, FONT_SMALL, 1);
}

static void call_tick(screen_t *s)
{
    (void)s;
    ui_redraw();
}

static void call_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;
    if (ev->code == KEY_END || ev->code == KEY_RSOFT || ev->code == KEY_CENTER ||
        ev->code == KEY_LSOFT) {
        veebha_phone_hangup();
    }
}

static screen_t s_call_screen = {
    .title  = "Call",
    .left   = "",
    .center = "End",
    .right  = "End",
    .draw   = call_draw,
    .key    = call_key,
    .tick   = call_tick,
    .tick_ms = 500
};

bool veebha_phone_in_call(void) { return s_call.active; }

bool veebha_phone_dial(const char *name, const char *number)
{
    if (s_call.active) return false;
    memset(&s_call, 0, sizeof(s_call));
    copy_str(s_call.name, sizeof(s_call.name), name);
    copy_str(s_call.number, sizeof(s_call.number), number);
    s_call.active = true;
    s_call.incoming = false;
    s_call.started_ms = veebha_hal_uptime_ms();
    if (!veebha_phone_hal_dial(number)) {
        s_call.active = false;
        ui_toast("No network", 1500);
        return false;
    }
    log_push(name, number, CALL_DIR_OUTGOING, 0);
    s_call_screen.title = name && name[0] ? name : "Call";
    ui_push(&s_call_screen);
    return true;
}

void veebha_phone_hangup(void)
{
    if (!s_call.active) return;
    uint32_t dur = (uint32_t)call_elapsed_s();
    if (dur > 65535u) dur = 65535u;
    if (s_log_count > 0 && s_log[0].duration_s == 0) {
        s_log[0].duration_s = (uint16_t)dur;
        log_persist();
    }
    s_call.active = false;
    veebha_phone_hal_hangup();
    ui_pop();
    ui_toast("Call ended", 1200);
}

/* ---- Incoming call ------------------------------------------------------- */
static uint32_t s_ring_ms = 0;

static void incoming_draw(screen_t *s)
{
    (void)s;
    int y = UI_TOP + 18;
    gfx_icon(LCD_WIDTH / 2 - VEEBHA_ICON_SIZE / 2, y, &icon_phone, C_OK);
    y += 26;
    gfx_text_centered(y, s_call.name[0] ? s_call.name : "Unknown", C_TEXT, FONT_BODY, 1);
    gfx_text_centered(y + 16, s_call.number, C_DIM, FONT_SMALL, 1);
    gfx_text_centered(y + 40, "Incoming call", C_OK, FONT_SMALL, 1);
    (void)s_ring_ms;
}

static void incoming_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;
    if (ev->code == KEY_CENTER || ev->code == KEY_DIAL || ev->code == KEY_LSOFT) {
        veebha_phone_answer();
    } else if (ev->code == KEY_END || ev->code == KEY_RSOFT) {
        /* Decline -> keep the ledger + notification as a missed call */
        veebha_phone_hal_hangup();
        s_call.active = false;
        veebha_badge_missed_add(1);
        ui_pop();
        ui_toast("Missed call", 1500);
        ui_redraw();
    }
}

static screen_t s_incoming_screen = {
    .title  = "Incoming Call",
    .left   = "Answer",
    .center = "Answer",
    .right  = "Decline",
    .draw   = incoming_draw,
    .key    = incoming_key
};

void veebha_phone_incoming(const char *name, const char *number)
{
    if (s_call.active) return;             /* busy: let the network handle it */
    memset(&s_call, 0, sizeof(s_call));
    copy_str(s_call.name, sizeof(s_call.name), name);
    copy_str(s_call.number, sizeof(s_call.number), number);
    s_ring_ms = veebha_hal_uptime_ms();

    char desc[48];
    snprintf(desc, sizeof(desc), "%s", number ? number : "");
    veebha_notif_push("Incoming call", desc, &icon_phone, C_OK, veebha_app_contacts_open);

    ui_push(&s_incoming_screen);
}

void veebha_phone_answer(void)
{
    s_call.active = true;
    s_call.incoming = true;
    s_call.started_ms = veebha_hal_uptime_ms();
    log_push(s_call.name, s_call.number, CALL_DIR_INCOMING, 0);
    ui_pop();                          /* leave the incoming screen */
    s_call_screen.title = s_call.name[0] ? s_call.name : "Call";
    ui_push(&s_call_screen);
}

/* ---- Call log screen ----------------------------------------------------- */
static void log_item(void *ctx, int i, char *text, int tn, char *detail, int dn)
{
    (void)ctx;
    call_entry_t e;
    if (!veebha_phone_log_get(i, &e)) { text[0] = 0; return; }
    snprintf(text, (size_t)tn, "%s", e.name[0] ? e.name : e.number);

    const char *dir = (e.dir == CALL_DIR_MISSED) ? "Missed" :
                      (e.dir == CALL_DIR_INCOMING) ? "In" : "Out";
    if (e.duration_s > 0)
        snprintf(detail, (size_t)dn, "%s %um%02us", dir,
                 (unsigned)(e.duration_s / 60), (unsigned)(e.duration_s % 60));
    else
        snprintf(detail, (size_t)dn, "%s", dir);
}

static const veebha_icon_t *log_icon(void *ctx, int i)
{
    (void)ctx;
    call_entry_t e;
    if (!veebha_phone_log_get(i, &e)) return NULL;
    return (e.dir == CALL_DIR_MISSED) ? &icon_phone_missed : &icon_phone;
}

static list_t s_log_list = { .item = log_item, .icon = log_icon };
static screen_t s_log_screen;

static void log_redraw(void)
{
    s_log_list.count = veebha_phone_log_count();
}

static void log_draw(screen_t *s)
{
    (void)s;
    log_redraw();
    if (s_log_list.count == 0) {
        gfx_text_centered(UI_TOP + UI_CONTENT_H / 2 - 6, "No recent calls", C_DIM, FONT_BODY, 1);
        return;
    }
    list_draw(&s_log_list);
}

static void log_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;
    log_redraw();
    if (list_key(&s_log_list, ev)) return;

    if (ev->code == KEY_CENTER || ev->code == KEY_DIAL) {
        call_entry_t e;
        if (veebha_phone_log_get(s_log_list.sel, &e)) {
            ui_pop();
            veebha_phone_dial(e.name, e.number);
        }
    } else if (ev->code == KEY_LSOFT) {
        call_entry_t e;
        if (veebha_phone_log_get(s_log_list.sel, &e)) {
            ui_pop();
            veebha_app_sms_compose(e.name, e.number);
        }
    } else if (ev->code == KEY_RSOFT) {
        ui_pop();
    }
}

static screen_t s_log_screen = {
    .title  = "Call Log",
    .left   = "Message",
    .center = "Call",
    .right  = "Back",
    .draw   = log_draw,
    .key    = log_key
};

void veebha_phone_log_open(void)
{
    s_log_list.sel = 0;
    s_log_list.top = 0;
    log_redraw();
    ui_push(&s_log_screen);
}

/* ---- Missed-call helper for external callers ---------------------------- */
void veebha_phone_missed(const char *name, const char *number)
{
    log_push(name, number, CALL_DIR_MISSED, 0);
    veebha_badge_missed_add(1);
    char desc[48];
    snprintf(desc, sizeof(desc), "%s", name && name[0] ? name : (number ? number : "Unknown"));
    veebha_notif_push("Missed call", desc, &icon_phone_missed, C_BAD, veebha_app_contacts_open);
}
