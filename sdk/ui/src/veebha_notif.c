/*
 * VeebhaOS - Notification Ring Buffer & App Badges (Part 3)
 *
 * SPDX-License-Identifier: MIT
 */
#include "veebha_notif.h"
#include "sdk/include/veebha_hal.h"
#include <string.h>
#include <stdio.h>

static veebha_notif_t s_ring[VEEBHA_NOTIF_MAX];
static int s_head = 0;    /* next slot to write */
static int s_count = 0;

static int slot_of(int recency_idx)
{
    /* recency 0 = newest = slot (s_head - 1 + MAX) % MAX */
    int idx = (s_head - 1 - recency_idx) % VEEBHA_NOTIF_MAX;
    if (idx < 0) idx += VEEBHA_NOTIF_MAX;
    return idx;
}

static int push_common(const char *title, const char *desc,
                       const veebha_icon_t *icon, uint16_t color,
                       void (*open_app)(void), uint32_t stamp_ms)
{
    if (!title || !title[0]) return -1;
    veebha_notif_t *n = &s_ring[s_head];
    memset(n, 0, sizeof(*n));
    snprintf(n->title, sizeof(n->title), "%s", title);
    snprintf(n->desc, sizeof(n->desc), "%s", desc ? desc : "");
    n->stamp_ms = stamp_ms;
    n->icon = icon;
    n->color = color;
    n->open_app = open_app;
    s_head = (s_head + 1) % VEEBHA_NOTIF_MAX;
    if (s_count < VEEBHA_NOTIF_MAX) s_count++;
    return 0;
}

int veebha_notif_push(const char *title, const char *desc,
                      const veebha_icon_t *icon, uint16_t color,
                      void (*open_app)(void))
{
    return push_common(title, desc, icon, color, open_app, veebha_hal_uptime_ms());
}

int veebha_notif_push_aged(const char *title, const char *desc,
                           const veebha_icon_t *icon, uint16_t color,
                           void (*open_app)(void), uint32_t age_s)
{
    uint32_t now = veebha_hal_uptime_ms();
    uint32_t stamp = (now > age_s * 1000u) ? now - age_s * 1000u : 0;
    return push_common(title, desc, icon, color, open_app, stamp);
}

int veebha_notif_count(void)
{
    return s_count;
}

bool veebha_notif_get(int recency_idx, veebha_notif_t *out)
{
    if (!out || recency_idx < 0 || recency_idx >= s_count) return false;
    *out = s_ring[slot_of(recency_idx)];
    return true;
}

void veebha_notif_clear(void)
{
    s_head = 0;
    s_count = 0;
    memset(s_ring, 0, sizeof(s_ring));
}

void veebha_notif_age(const veebha_notif_t *n, char *buf, int buf_len)
{
    if (!n || !buf || buf_len <= 0) return;
    uint32_t now = veebha_hal_uptime_ms();
    uint32_t age_s = (now >= n->stamp_ms) ? (now - n->stamp_ms) / 1000u : 0;
    if (age_s < 60) {
        snprintf(buf, (size_t)buf_len, "now");
    } else if (age_s < 3600) {
        snprintf(buf, (size_t)buf_len, "%um", (unsigned)(age_s / 60u));
    } else if (age_s < 86400) {
        snprintf(buf, (size_t)buf_len, "%uh", (unsigned)(age_s / 3600u));
    } else {
        snprintf(buf, (size_t)buf_len, "%ud", (unsigned)(age_s / 86400u));
    }
}

/* ---- Badge counters --------------------------------------------------- */
static int s_badge_msg = 0;
static int s_badge_missed = 0;

void veebha_badge_msg_add(int delta)
{
    s_badge_msg += delta;
    if (s_badge_msg < 0) s_badge_msg = 0;
}
int veebha_badge_msg_get(void) { return s_badge_msg; }
void veebha_badge_msg_clear(void) { s_badge_msg = 0; }

void veebha_badge_missed_add(int delta)
{
    s_badge_missed += delta;
    if (s_badge_missed < 0) s_badge_missed = 0;
}
int veebha_badge_missed_get(void) { return s_badge_missed; }
void veebha_badge_missed_clear(void) { s_badge_missed = 0; }
