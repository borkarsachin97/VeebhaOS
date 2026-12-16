/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Contacts Application (Native Direct Framebuffer)
 * Phonebook directory with call trigger and details card.
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_ui.h"
#include "veebha_phone.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    const char *name;
    const char *phone;
    const char *label;
} contact_t;

static const contact_t s_contacts[] = {
    { "Sachin Arunrao Borkar", "+91 98765 43210", "Mobile" },
    { "Customer Care",         "198",             "Toll Free" },
    { "Emergency Services",    "112",             "Police/EMS" },
    { "Voicemail",             "123",             "Service" },
    { "Hardware Lab",          "+91 91234 56789", "Office" },
    { "OBTEL B10 Test Line",   "+91 90000 11111", "MIPS Target" },
};

#define CONTACTS_COUNT (sizeof(s_contacts) / sizeof(s_contacts[0]))

static void contact_item(void *ctx, int i, char *text, int tn, char *detail, int dn)
{
    (void)ctx;
    snprintf(text, (size_t)tn, "%s", s_contacts[i].name);
    snprintf(detail, (size_t)dn, "%s", s_contacts[i].label);
}

static const veebha_icon_t *contact_icon(void *ctx, int i)
{
    (void)ctx; (void)i;
    return &icon_apps;
}

static list_t s_contacts_list = {
    .count = CONTACTS_COUNT,
    .item  = contact_item,
    .icon  = contact_icon
};

static int s_sel_for_action = 0;
static void on_action_picked_log(int choice, void *ctx);

static void run_call(void)
{
    const contact_t *c = &s_contacts[s_sel_for_action];
    veebha_phone_dial(c->name, c->phone);
}

static void run_message(void)
{
    const contact_t *c = &s_contacts[s_sel_for_action];
    veebha_app_sms_compose(c->name, c->phone);
}

static void on_action_picked(int choice, void *ctx);
static void on_action_picked_log(int choice, void *ctx);

static void on_action_picked(int choice, void *ctx)
{
    (void)ctx;
    if (choice == 0) run_call();
    else if (choice == 1) run_message();
}

/* Same 3 options; index 2 opens the call log screen. */
static void on_action_picked_log(int choice, void *ctx)
{
    if (choice == 2) {
        veebha_phone_log_open();
        return;
    }
    on_action_picked(choice, ctx);
}

static void contacts_enter(screen_t *s)
{
    (void)s;
    s_contacts_list.sel = 0;
    s_contacts_list.top = 0;
}

static void contacts_draw(screen_t *s)
{
    (void)s;
    list_draw(&s_contacts_list);
}

static void contacts_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (list_key(&s_contacts_list, ev))
        return;

    s_sel_for_action = s_contacts_list.sel;
    if (s_sel_for_action < 0 || s_sel_for_action >= (int)CONTACTS_COUNT) return;

    if (ev->code == KEY_CENTER) {
        static const char *const opts[] = { "Call", "Send message", "Call log" };
        ui_choose(s_contacts[s_sel_for_action].name, opts, 3, 0, on_action_picked_log, NULL);
    } else if (ev->code == KEY_DIAL || ev->code == KEY_LSOFT) {
        run_call();                       /* green key dials straight away */
    } else if (ev->code == KEY_RSOFT) {
        ui_pop();
    }
}

static screen_t s_contacts_screen = {
    .title  = "Contacts",
    .left   = "Call",
    .center = "Options",
    .right  = "Back",
    .enter  = contacts_enter,
    .draw   = contacts_draw,
    .key    = contacts_key
};

void veebha_app_contacts_open(void)
{
    extern void veebha_badge_missed_clear(void);
    veebha_badge_missed_clear();
    ui_push(&s_contacts_screen);
}
