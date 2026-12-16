/*
 * VeebhaOS - Notification Ring Buffer & App Badges (Part 3)
 *
 * Single real source of notifications for the Quick Panel and badge hooks.
 * Producers call veebha_notif_push(); the panel renders newest-first.
 * Badge counters (unread SMS / missed calls) are tiny monotonic counters
 * that apps increment on events and clear when the matching app opens.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef VEEBHA_NOTIF_H
#define VEEBHA_NOTIF_H

#include "veebha_ui.h"
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VEEBHA_NOTIF_MAX 8

typedef struct {
    char title[24];
    char desc[48];
    uint32_t stamp_ms;               /* veebha_hal_uptime_ms() at push time */
    const veebha_icon_t *icon;
    uint16_t color;
    void (*open_app)(void);
} veebha_notif_t;

/* Push a notification (newest wins; oldest evicted when full). Returns index or -1. */
int  veebha_notif_push(const char *title, const char *desc,
                       const veebha_icon_t *icon, uint16_t color,
                       void (*open_app)(void));
/* Same, with an explicit age in seconds (used to seed demo/older events). */
int  veebha_notif_push_aged(const char *title, const char *desc,
                            const veebha_icon_t *icon, uint16_t color,
                            void (*open_app)(void), uint32_t age_s);
/* Number of pending notifications (0..VEEBHA_NOTIF_MAX). */
int  veebha_notif_count(void);
/* Fetch by recency index (0 = newest). */
bool veebha_notif_get(int recency_idx, veebha_notif_t *out);
/* Drop all notifications (e.g. after "clear all"). */
void veebha_notif_clear(void);
/* Format age like "now", "7m", "3h" for display. */
void veebha_notif_age(const veebha_notif_t *n, char *buf, int buf_len);

/* Badge counters (monotonic; apps clear their own on open). */
void veebha_badge_msg_add(int delta);
int  veebha_badge_msg_get(void);
void veebha_badge_msg_clear(void);
void veebha_badge_missed_add(int delta);
int  veebha_badge_missed_get(void);
void veebha_badge_missed_clear(void);

#ifdef __cplusplus
}
#endif

#endif /* VEEBHA_NOTIF_H */
