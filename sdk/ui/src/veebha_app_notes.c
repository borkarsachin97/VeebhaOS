/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Notes Application (Native Direct Framebuffer)
 * Quick text notes with multi-tap T9 editor and list preview.
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_ui.h"
#include <stdio.h>
#include <string.h>

#define MAX_NOTES 16
#define NOTE_TEXT_LEN 160

typedef struct {
    char text[NOTE_TEXT_LEN];
    char preview[28];
} note_item_t;

static note_item_t s_notes[MAX_NOTES];
static int s_note_count = 0;

static void update_preview(int idx)
{
    if (idx < 0 || idx >= s_note_count) return;
    const char *src = s_notes[idx].text;
    char *dst = s_notes[idx].preview;
    int j = 0;
    while (*src && *src != '\n' && j < 27) {
        dst[j++] = *src++;
    }
    dst[j] = '\0';
}

static void on_note_saved(const char *text, void *ctx)
{
    (void)ctx;
    if (!text || !text[0]) return;

    if (s_note_count < MAX_NOTES) {
        snprintf(s_notes[s_note_count].text, NOTE_TEXT_LEN, "%s", text);
        update_preview(s_note_count);
        s_note_count++;
        ui_redraw();
    } else {
        ui_message("Notes", "Memory full!\nDelete old notes first.");
    }
}

static void create_new_note(void)
{
    ui_text_edit("New Note", "", NOTE_TEXT_LEN - 1, true, on_note_saved, NULL);
}

static void on_confirm_delete(void)
{
    extern list_t s_notes_list;
    int sel = s_notes_list.sel;
    if (sel >= 0 && sel < s_note_count) {
        for (int i = sel; i < s_note_count - 1; i++) {
            s_notes[i] = s_notes[i + 1];
        }
        s_note_count--;
        if (s_notes_list.sel >= s_note_count && s_notes_list.sel > 0) {
            s_notes_list.sel--;
        }
        ui_redraw();
    }
}

static void on_opt_picked(int choice, void *ctx)
{
    (void)ctx;
    if (choice == 0) {
        create_new_note();
    } else if (choice == 1) {
        if (s_note_count > 0) {
            ui_confirm("Delete", "Delete selected note?", on_confirm_delete);
        }
    } else if (choice == 2) {
        s_note_count = 0;
        ui_redraw();
    }
}

static void notes_options(void)
{
    static const char *const opts[] = { "New Note", "Delete Selected", "Clear All" };
    ui_choose("Options", opts, 3, 0, on_opt_picked, NULL);
}

static void notes_item(void *ctx, int i, char *text, int tn, char *detail, int dn)
{
    (void)ctx;
    if (i < 0 || i >= s_note_count) return;
    snprintf(text, (size_t)tn, "%s", s_notes[i].preview[0] ? s_notes[i].preview : "Empty Note");
    snprintf(detail, (size_t)dn, "Note #%d", i + 1);
}

static const veebha_icon_t *notes_icon(void *ctx, int i)
{
    (void)ctx; (void)i;
    return &icon_notes;
}

list_t s_notes_list = {
    .count = 0,
    .item  = notes_item,
    .icon  = notes_icon
};

static void notes_draw(screen_t *s)
{
    (void)s;
    s_notes_list.count = s_note_count;

    if (s_note_count == 0) {
        gfx_text_centered(UI_TOP + 60, "No Notes", C_TEXT, FONT_BODY, 1);
        gfx_text_centered(UI_TOP + 80, "Press 'New' to write", C_DIM, FONT_SMALL, 1);
        return;
    }

    list_draw(&s_notes_list);
}

static void notes_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (s_note_count > 0 && list_key(&s_notes_list, ev)) {
        ui_redraw();
        return;
    }

    if (ev->code == KEY_LSOFT) {
        notes_options();
    } else if (ev->code == KEY_CENTER) {
        if (s_note_count > 0) {
            int sel = s_notes_list.sel;
            if (sel >= 0 && sel < s_note_count) {
                char title[32];
                snprintf(title, sizeof(title), "Note #%d", sel + 1);
                ui_text_view(title, s_notes[sel].text);
            }
        } else {
            create_new_note();
        }
    } else if (ev->code == KEY_RSOFT) {
        ui_pop();
    }
}

static screen_t s_notes_screen = {
    .title  = "Notes",
    .left   = "Options",
    .center = "Open",
    .right  = "Back",
    .draw   = notes_draw,
    .key    = notes_key
};

void veebha_app_notes_open(void)
{
    /* Initialize sample notes if empty */
    if (s_note_count == 0) {
        snprintf(s_notes[0].text, NOTE_TEXT_LEN, "Welcome to VeebhaOS v2.0 direct framebuffer!");
        update_preview(0);
        snprintf(s_notes[1].text, NOTE_TEXT_LEN, "Grocery list:\n- Milk\n- Apples\n- Bread\n- Tea");
        update_preview(1);
        s_note_count = 2;
    }

    s_notes_list.sel = 0;
    s_notes_list.top = 0;
    ui_push(&s_notes_screen);
}
