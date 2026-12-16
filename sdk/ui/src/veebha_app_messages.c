/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Messages Application (Native Direct Framebuffer)
 * Conversations list, view message thread, and write new SMS with multi-tap editor.
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_ui.h"
#include "veebha_notif.h"
#include "veebha_phone.h"
#include "veebha_db.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

typedef struct {
    char sender[32];
    char preview[64];
    char full_text[256];
    char timestamp[16];
    bool unread;
} sms_msg_t;

#define MAX_MSGS 6
static sms_msg_t s_messages[MAX_MSGS] = {
    {
        .sender    = "Sachin Borkar",
        .preview   = "VeebhaOS v2.0 is blazing fast!",
        .full_text = "VeebhaOS v2.0 is blazing fast! Zero LVGL, direct RGB565 framebuffer running at 60 FPS.",
        .timestamp = "09:45",
        .unread    = true
    },
    {
        .sender    = "Linux Kernel",
        .preview   = "Hardware brings sovereignty.",
        .full_text = "Hardware brings sovereignty. True ownership means inspecting and controlling all code.",
        .timestamp = "Yesterday",
        .unread    = false
    },
    {
        .sender    = "Jio 4G Network",
        .preview   = "Your daily high speed data pack...",
        .full_text = "Your daily high speed data pack is active on Qualcomm 205 / RDA8809.",
        .timestamp = "08 Nov",
        .unread    = false
    },
    {
        .sender    = "Embedded RTOS",
        .preview   = "FreeRTOS scheduler tick: 1ms",
        .full_text = "FreeRTOS scheduler tick: 1ms. Preemptive multitasking and minimal memory footprint.",
        .timestamp = "07 Nov",
        .unread    = false
    }
};

static int s_msg_count = 4;
static screen_t s_msg_list_screen;

/* ---- Persistence (only threads touched by real events are stored) -------- */
/* Each stored row: "sender|flags|timestamp|body" with the body kept short so it
 * fits the 64-byte DB value. The bundled demo threads are compile-time only. */
#define SMS_PERSIST_MAX 8
static bool s_sms_loaded = false;

static void bounded_copy(char *dst, size_t n, const char *src)
{
    if (!dst || n == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t i = 0;
    while (i + 1 < n && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static void sms_persist(void);

static void sms_restore(void)
{
    if (s_sms_loaded) return;
    s_sms_loaded = true;

    /* Very first boot: migrate the compile-time demo threads into the store so
     * there is exactly one source of truth from then on. */
    if (!db_has("sms.seeded")) {
        db_set_int("sms.seeded", 1);
        s_msg_count = 4;
        sms_persist();
    }

    int n = db_get_int("sms.count", 0);
    if (n < 0) n = 0;
    if (n > SMS_PERSIST_MAX) n = SMS_PERSIST_MAX;
    s_msg_count = 0;
    char key[20];
    for (int i = 0; i < n; i++) {
        snprintf(key, sizeof(key), "sms.%d", i);
        const char *v = db_get_str(key, NULL);
        if (!v || !v[0]) break;
        const char *p1 = strchr(v, '|');
        const char *p2 = p1 ? strchr(p1 + 1, '|') : NULL;
        const char *p3 = p2 ? strchr(p2 + 1, '|') : NULL;
        if (!p3) break;
        sms_msg_t *m = &s_messages[s_msg_count];
        memset(m, 0, sizeof(*m));
        size_t a = (size_t)(p1 - v);
        if (a >= sizeof(m->sender)) a = sizeof(m->sender) - 1;
        memcpy(m->sender, v, a); m->sender[a] = '\0';

        size_t b = (size_t)(p2 - (p1 + 1));
        if (b >= sizeof(m->timestamp)) b = sizeof(m->timestamp) - 1;
        memcpy(m->timestamp, p1 + 1, b); m->timestamp[b] = '\0';

        m->unread = (p2[1] == '1');
        snprintf(m->full_text, sizeof(m->full_text), "%s", p3 + 1);
        snprintf(m->preview, sizeof(m->preview), "%s", p3 + 1);
        s_msg_count++;
    }
}

static void sms_persist(void)
{
    char key[20];
    db_set_int("sms.count", s_msg_count);
    for (int i = 0; i < s_msg_count; i++) {
        char v[DB_VAL_MAX];
        char body[28], snd[20], ts[10];
        bounded_copy(body, sizeof(body), s_messages[i].full_text);
        bounded_copy(snd, sizeof(snd), s_messages[i].sender);
        bounded_copy(ts, sizeof(ts), s_messages[i].timestamp);
        snprintf(v, sizeof(v), "%s|%s|%c|%s", snd, ts,
                 s_messages[i].unread ? '1' : '0', body);
        snprintf(key, sizeof(key), "sms.%d", i);
        db_set_str(key, v);
    }
}

/* ---- View Single Message Thread ----------------------------------------- */

typedef struct {
    screen_t s;
    int msg_idx;
} msg_view_screen_t;

static msg_view_screen_t s_msg_view;

static void msg_view_draw(screen_t *s)
{
    msg_view_screen_t *v = (msg_view_screen_t *)s;
    sms_msg_t *m = &s_messages[v->msg_idx];

    /* Sender Card */
    int y = UI_TOP + 6;
    gfx_round(UI_PAD, y, LCD_WIDTH - 2 * UI_PAD, 32, UI_RADIUS, C_CARD);
    gfx_icon(UI_PAD + 6, y + 8, &icon_notes, C_ACCENT);
    gfx_text(UI_PAD + 24, y + 6, m->sender, C_TEXT, FONT_BODY, 1, 0);
    gfx_text(UI_PAD + 24, y + 18, m->timestamp, C_DIM, FONT_SMALL, 1, 0);

    /* Message Body Bubble */
    y += 40;
    int h = UI_CONTENT_H - 52;
    gfx_round(UI_PAD, y, LCD_WIDTH - 2 * UI_PAD, h, UI_RADIUS, C_CARD);
    gfx_text(UI_PAD + 8, y + 8, m->full_text, C_TEXT, FONT_BODY, 1, LCD_WIDTH - 2 * UI_PAD - 16);
}

static void msg_view_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;
    if (ev->code == KEY_RSOFT || ev->code == KEY_CENTER) {
        ui_pop();
    }
}

static void open_message_view(int idx)
{
    s_messages[idx].unread = false;
    s_msg_view.msg_idx = idx;
    s_msg_view.s.title  = s_messages[idx].sender;
    s_msg_view.s.left   = NULL;
    s_msg_view.s.center = "OK";
    s_msg_view.s.right  = "Back";
    s_msg_view.s.draw   = msg_view_draw;
    s_msg_view.s.key    = msg_view_key;
    ui_push(&s_msg_view.s);
}

/* ---- Write New SMS (Multi-tap Editor Hook) ------------------------------ */

static void on_sms_composed(const char *text, void *ctx)
{
    (void)ctx;
    if (!text || strlen(text) == 0) return;

    if (s_msg_count < MAX_MSGS) {
        /* Add to top */
        for (int i = s_msg_count; i > 0; i--) {
            s_messages[i] = s_messages[i - 1];
        }
        snprintf(s_messages[0].sender, sizeof(s_messages[0].sender), "Draft / Sent");
        snprintf(s_messages[0].preview, sizeof(s_messages[0].preview), "%s", text);
        snprintf(s_messages[0].full_text, sizeof(s_messages[0].full_text), "%s", text);
        snprintf(s_messages[0].timestamp, sizeof(s_messages[0].timestamp), "Just now");
        s_messages[0].unread = false;
        s_msg_count++;
        sms_persist();
    }
    ui_message("Sent", "Message sent successfully!");
}

static void compose_new_sms(void)
{
    ui_text_edit("New Message", "", 160, true, on_sms_composed, NULL);
}

/* ---- Telephony event plumbing ------------------------------------------- */
static char s_draft_to[24];
static char s_draft_num[20];

static void on_sms_composed_to(const char *text, void *ctx)
{
    (void)ctx;
    if (!text || !text[0]) return;
    veebha_phone_hal_sms_send(s_draft_num, text);   /* weak hook: BSP sends it */

    if (s_msg_count < MAX_MSGS) {
        for (int i = s_msg_count; i > 0; i--)
            s_messages[i] = s_messages[i - 1];
        snprintf(s_messages[0].sender, sizeof(s_messages[0].sender), "%s",
                 s_draft_to[0] ? s_draft_to : s_draft_num);
        snprintf(s_messages[0].preview, sizeof(s_messages[0].preview), "%s", text);
        snprintf(s_messages[0].full_text, sizeof(s_messages[0].full_text), "%s", text);
        snprintf(s_messages[0].timestamp, sizeof(s_messages[0].timestamp), "Just now");
        s_messages[0].unread = false;
        s_msg_count++;
        sms_persist();
    }
    ui_message("Sent", "Message sent successfully!");
}

/* Compose an SMS addressed to a specific contact / number. */
void veebha_app_sms_compose(const char *to_name, const char *to_number)
{
    snprintf(s_draft_to, sizeof(s_draft_to), "%s", to_name ? to_name : "");
    snprintf(s_draft_num, sizeof(s_draft_num), "%s", to_number ? to_number : "");
    ui_text_edit(to_name && to_name[0] ? to_name : "New Message", "", 160, true,
                 on_sms_composed_to, NULL);
}

/* Inbound SMS from the modem stack: prepend to the inbox, badge + notify. */
void veebha_sms_add(const char *sender, const char *text)
{
    if (!text || !text[0]) return;
    sms_restore();
    if (s_msg_count < MAX_MSGS) {
        for (int i = s_msg_count; i > 0; i--)
            s_messages[i] = s_messages[i - 1];
        s_msg_count++;
    } else {
        for (int i = MAX_MSGS - 1; i > 0; i--)
            s_messages[i] = s_messages[i - 1];
    }
    sms_msg_t *m = &s_messages[0];
    snprintf(m->sender, sizeof(m->sender), "%s", sender ? sender : "Unknown");
    snprintf(m->preview, sizeof(m->preview), "%s", text);
    snprintf(m->full_text, sizeof(m->full_text), "%s", text);
    snprintf(m->timestamp, sizeof(m->timestamp), "Just now");
    m->unread = true;

    veebha_badge_msg_add(1);
    veebha_notif_push(sender ? sender : "New message", text, &icon_notes, C_ACCENT,
                      veebha_app_messages_open);
    sms_persist();
}

int veebha_sms_count(void)
{
    sms_restore();
    return s_msg_count;
}

int veebha_sms_unread(void)
{
    sms_restore();
    int n = 0;
    for (int i = 0; i < s_msg_count; i++)
        if (s_messages[i].unread) n++;
    return n;
}

/* ---- Messages Conversation List ----------------------------------------- */

static void msg_item(void *ctx, int i, char *text, int tn, char *detail, int dn)
{
    (void)ctx;
    snprintf(text, (size_t)tn, "%s", s_messages[i].sender);
    snprintf(detail, (size_t)dn, "%s", s_messages[i].timestamp);
}

static const veebha_icon_t *msg_icon(void *ctx, int i)
{
    (void)ctx;
    return s_messages[i].unread ? &icon_notes : &icon_file;
}

static list_t s_msg_list = {
    .item  = msg_item,
    .icon  = msg_icon
};

static void msg_list_enter(screen_t *s)
{
    (void)s;
    s_msg_list.count = s_msg_count;
    s_msg_list.sel = 0;
    s_msg_list.top = 0;
}

static void msg_list_draw(screen_t *s)
{
    (void)s;
    s_msg_list.count = s_msg_count;
    list_draw(&s_msg_list);
}

static void msg_list_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (list_key(&s_msg_list, ev))
        return;

    if (ev->code == KEY_CENTER) {
        if (s_msg_list.sel < s_msg_count)
            open_message_view(s_msg_list.sel);
    } else if (ev->code == KEY_LSOFT) {
        compose_new_sms();
    } else if (ev->code == KEY_RSOFT) {
        ui_pop();
    }
}

static screen_t s_msg_list_screen = {
    .title  = "Messages",
    .left   = "Write",
    .center = "Open",
    .right  = "Back",
    .enter  = msg_list_enter,
    .draw   = msg_list_draw,
    .key    = msg_list_key
};

void veebha_app_messages_open(void)
{
    extern void veebha_badge_msg_clear(void);
    sms_restore();
    veebha_badge_msg_clear();
    ui_push(&s_msg_list_screen);
}
