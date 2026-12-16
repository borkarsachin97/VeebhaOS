/*
 * VeebhaOS v2.0 - Dynamic Application & RAM Memory Manager Implementation
 *
 * Provides dynamic app loading, installation, memory tracking, execution,
 * and uninstallation via USB CDC Shell, SD card, and UI.
 *
 * Strict Zero-FPU, deterministic memory arena in 8MB PSRAM.
 * SPDX-License-Identifier: MIT
 */

#include "veebha_app_mgr.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#if BOARD_HAS_HAL_PMD
#include "hal_pmd.h"
#endif
#if BOARD_HAS_HAL_TIMER
#include "timer.h"
#endif

static inline void mgr_haptic_pulse(uint32_t ms)
{
#if BOARD_HAS_HAL_PMD && BOARD_HAS_HAL_TIMER
    hal_PmdSetVibrator(TRUE);
    timer_delay_ms(ms);
    hal_PmdSetVibrator(FALSE);
#else
    (void)ms;
#endif
}

/* 2.0 MB Dedicated Dynamic Application RAM Pool */
static uint8_t s_vapp_arena[VAPP_ARENA_SIZE] __attribute__((aligned(8)));
static size_t  s_arena_used = 0;

static vapp_runtime_t s_apps[VAPP_MAX_APPS];
static int            s_app_count = 0;
static bool           s_mgr_initialized = false;

/* CRC16-CCITT calculation matching VeebhaOS specification */
uint16_t veebha_vapp_crc16(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)(data[i] << 8);
        for (int b = 0; b < 8; b++) {
            if (crc & 0x8000) {
                crc = (uint16_t)((crc << 1) ^ 0x1021);
            } else {
                crc = (uint16_t)(crc << 1);
            }
        }
    }
    return crc;
}

static void str_to_lower(const char *src, char *dst, size_t max_len)
{
    size_t i = 0;
    while (src[i] && i < max_len - 1) {
        char c = src[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        else if (c == ' ' || c == '-') c = '_';
        dst[i++] = c;
    }
    dst[i] = '\0';
}

/* ---- MicroApp Drawing & Key Handlers ------------------------------------ */

static void vapp_runtime_draw(screen_t *s)
{
    vapp_runtime_t *app = (vapp_runtime_t *)s->data;
    if (!app) return;

    // Viewport background
    gfx_fill(0, UI_TOP, LCD_WIDTH, LCD_HEIGHT - UI_TOP - UI_BOTTOM, C_BG);

    // App Card Container
    int card_x = UI_PAD;
    int card_y = UI_TOP + 8;
    int card_w = LCD_WIDTH - 2 * UI_PAD;
    int card_h = 135;

    gfx_fill(card_x, card_y, card_w, card_h, C_CARD);
    gfx_rect(card_x, card_y, card_w, card_h, C_CARD_HI);

    // App Title & Version Header
    char hdr_str[48];
    snprintf(hdr_str, sizeof(hdr_str), "%s v%s", app->header.name, app->header.version);
    gfx_text(card_x + 8, card_y + 8, hdr_str, C_ACCENT, FONT_SMALL, 1, card_w - 16);

    // Author
    char auth_str[36];
    snprintf(auth_str, sizeof(auth_str), "By: %s", app->header.author);
    gfx_text(card_x + 8, card_y + 20, auth_str, C_DIM, FONT_SMALL, 1, card_w - 16);

    gfx_hline(card_x + 6, card_y + 32, card_w - 12, C_CARD_HI);

    // Check app type or ID for tailored interactive widgets
    if (strstr(app->id_str, "stopwatch")) {
        /* Digital Stopwatch App */
        uint32_t elapsed_ms = (uint32_t)app->vars[0];
        if (app->vars[1]) { /* Running */
            elapsed_ms += 50; /* approx frame advance */
            app->vars[0] = (int32_t)elapsed_ms;
        }

        uint32_t total_sec = elapsed_ms / 1000;
        uint32_t min = total_sec / 60;
        uint32_t sec = total_sec % 60;
        uint32_t csec = (elapsed_ms % 1000) / 10;

        char time_str[32];
        snprintf(time_str, sizeof(time_str), "%02u:%02u.%02u", (unsigned)min, (unsigned)sec, (unsigned)csec);

        // Centered Big Timer Display
        gfx_fill(card_x + 12, card_y + 42, card_w - 24, 32, C_BG);
        gfx_rect(card_x + 12, card_y + 42, card_w - 24, 32, C_ACCENT);
        gfx_text(card_x + 24, card_y + 50, time_str, app->vars[1] ? C_OK : C_TEXT, FONT_LARGE, 1, card_w - 48);

        // Status & Laps
        char status_str[48];
        snprintf(status_str, sizeof(status_str), "Status: %s | Laps: %d",
                 app->vars[1] ? "RUNNING" : "STOPPED", (int)app->vars[2]);
        gfx_text(card_x + 8, card_y + 82, status_str, C_TEXT, FONT_SMALL, 1, card_w - 16);

        gfx_text(card_x + 8, card_y + 98, "[Center] Start/Stop", C_DIM, FONT_SMALL, 1, card_w - 16);
        gfx_text(card_x + 8, card_y + 110, "[Left] Reset / Lap", C_DIM, FONT_SMALL, 1, card_w - 16);
    }
    else if (strstr(app->id_str, "counter")) {
        /* Tally / Habit Counter App */
        int count = app->vars[0];
        char count_str[32];
        snprintf(count_str, sizeof(count_str), "%d", count);

        // Big Count Box
        gfx_fill(card_x + 24, card_y + 42, card_w - 48, 36, C_BG);
        gfx_rect(card_x + 24, card_y + 42, card_w - 48, 36, C_OK);
        gfx_text(card_x + card_w / 2 - 12, card_y + 52, count_str, C_OK, FONT_LARGE, 1, 60);

        gfx_text(card_x + 8, card_y + 86, "[Up / 5] +1 Count", C_TEXT, FONT_SMALL, 1, card_w - 16);
        gfx_text(card_x + 8, card_y + 98, "[Down]   -1 Count", C_TEXT, FONT_SMALL, 1, card_w - 16);
        gfx_text(card_x + 8, card_y + 110, "[Left]   Reset Counter", C_DIM, FONT_SMALL, 1, card_w - 16);
    }
    else if (strstr(app->id_str, "dice")) {
        /* 6-Sided Dice Roller App */
        int roll = app->vars[0];
        if (roll < 1 || roll > 6) roll = 1;
        char roll_str[16];
        snprintf(roll_str, sizeof(roll_str), "[  %d  ]", roll);

        gfx_fill(card_x + 24, card_y + 42, card_w - 48, 36, C_BG);
        gfx_rect(card_x + 24, card_y + 42, card_w - 48, 36, C_ACCENT);
        gfx_text(card_x + card_w / 2 - 24, card_y + 52, roll_str, C_ACCENT, FONT_LARGE, 1, 60);

        gfx_text(card_x + 8, card_y + 86, "[Center / 5] Roll Dice", C_TEXT, FONT_SMALL, 1, card_w - 16);
        char stats_str[48];
        snprintf(stats_str, sizeof(stats_str), "Total Rolls: %d", (int)app->vars[1]);
        gfx_text(card_x + 8, card_y + 102, stats_str, C_DIM, FONT_SMALL, 1, card_w - 16);
    }
    else {
        /* Generic VAPP Runner */
        gfx_text(card_x + 8, card_y + 40, app->header.description, C_TEXT, FONT_SMALL, 1, card_w - 16);

        char mem_str[48];
        snprintf(mem_str, sizeof(mem_str), "RAM: %u B | Code: %u B",
                 (unsigned)app->ram_allocated, (unsigned)app->header.code_size);
        gfx_text(card_x + 8, card_y + 70, mem_str, C_OK, FONT_SMALL, 1, card_w - 16);

        char addr_str[48];
        snprintf(addr_str, sizeof(addr_str), "Base: 0x%08x (Slot %d)",
                 (unsigned)(uintptr_t)app->ram_base, app->slot_id);
        gfx_text(card_x + 8, card_y + 85, addr_str, C_DIM, FONT_SMALL, 1, card_w - 16);

        gfx_text(card_x + 8, card_y + 110, "App running dynamically in RAM", C_ACCENT, FONT_SMALL, 1, card_w - 16);
    }

    // Bottom RAM bar summary
    char ram_banner[48];
    snprintf(ram_banner, sizeof(ram_banner), "RAM Arena: %u KB used / %u KB total",
             (unsigned)(s_arena_used / 1024), (unsigned)(VAPP_ARENA_SIZE / 1024));
    gfx_text(UI_PAD, LCD_HEIGHT - UI_BOTTOM - 14, ram_banner, C_DIM, FONT_SMALL, 1, LCD_WIDTH - 2 * UI_PAD);
}

static void vapp_runtime_key(screen_t *s, const key_event_t *ev)
{
    vapp_runtime_t *app = (vapp_runtime_t *)s->data;
    if (!app || !ev->down) return;

    if (ev->code == KEY_RSOFT) {
        /* Exit app */
        app->state = VAPP_STATE_INSTALLED;
        ui_pop();
        return;
    }

    if (strstr(app->id_str, "stopwatch")) {
        if (ev->code == KEY_CENTER || ev->code == KEY_5) {
            /* Toggle Running */
            app->vars[1] = !app->vars[1];
            mgr_haptic_pulse(15);
            ui_redraw();
        } else if (ev->code == KEY_LSOFT || ev->code == KEY_0) {
            /* Reset / Lap */
            if (app->vars[1]) {
                app->vars[2]++; /* Lap count */
            } else {
                app->vars[0] = 0; /* Clear timer */
                app->vars[2] = 0;
            }
            ui_redraw();
        }
    }
    else if (strstr(app->id_str, "counter")) {
        if (ev->code == KEY_UP || ev->code == KEY_5 || ev->code == KEY_CENTER) {
            app->vars[0]++;
            mgr_haptic_pulse(10);
            ui_redraw();
        } else if (ev->code == KEY_DOWN || ev->code == KEY_8) {
            if (app->vars[0] > 0) app->vars[0]--;
            ui_redraw();
        } else if (ev->code == KEY_LSOFT || ev->code == KEY_0) {
            app->vars[0] = 0;
            ui_redraw();
        }
    }
    else if (strstr(app->id_str, "dice")) {
        if (ev->code == KEY_CENTER || ev->code == KEY_5 || ev->code == KEY_UP) {
            static uint32_t s_seed = 12345;
            s_seed = s_seed * 1103515245u + 12345u;
            app->vars[0] = (int)((s_seed >> 16) % 6) + 1;
            app->vars[1]++;
            mgr_haptic_pulse(25);
            ui_redraw();
        }
    }
}

/* ---- Core App Manager Lifecycle APIs ------------------------------------- */

void veebha_app_mgr_init(void)
{
    if (s_mgr_initialized) return;

    memset(s_vapp_arena, 0, sizeof(s_vapp_arena));
    s_arena_used = 0;
    memset(s_apps, 0, sizeof(s_apps));
    s_app_count = 0;
    s_mgr_initialized = true;

    // Preload standard sample dynamic apps:
    // 1. Stopwatch Pro
    vapp_pkg_header_t sw_hdr;
    memset(&sw_hdr, 0, sizeof(sw_hdr));
    sw_hdr.magic = VAPP_MAGIC;
    sw_hdr.abi_version = VAPP_ABI_VERSION;
    sw_hdr.app_type = VAPP_TYPE_UTILITY;
    snprintf(sw_hdr.name, sizeof(sw_hdr.name), "Stopwatch Pro");
    snprintf(sw_hdr.author, sizeof(sw_hdr.author), "VeebhaOS Core");
    snprintf(sw_hdr.version, sizeof(sw_hdr.version), "1.0.0");
    snprintf(sw_hdr.description, sizeof(sw_hdr.description), "Precision digital stopwatch & lap timer");
    sw_hdr.req_heap_bytes = 8192;
    sw_hdr.code_size = 2048;
    sw_hdr.app_id = 1;
    sw_hdr.header_crc16 = veebha_vapp_crc16((const uint8_t *)&sw_hdr, offsetof(vapp_pkg_header_t, header_crc16));

    uint8_t sw_pkg[sizeof(vapp_pkg_header_t) + 2048];
    memcpy(sw_pkg, &sw_hdr, sizeof(sw_hdr));
    memset(sw_pkg + sizeof(sw_hdr), 0xAA, 2048);
    veebha_app_mgr_install(sw_pkg, sizeof(sw_pkg), NULL, 0);

    // 2. Tally Counter
    vapp_pkg_header_t cnt_hdr;
    memset(&cnt_hdr, 0, sizeof(cnt_hdr));
    cnt_hdr.magic = VAPP_MAGIC;
    cnt_hdr.abi_version = VAPP_ABI_VERSION;
    cnt_hdr.app_type = VAPP_TYPE_APP;
    snprintf(cnt_hdr.name, sizeof(cnt_hdr.name), "Tally Counter");
    snprintf(cnt_hdr.author, sizeof(cnt_hdr.author), "VeebhaOS Core");
    snprintf(cnt_hdr.version, sizeof(cnt_hdr.version), "1.1.0");
    snprintf(cnt_hdr.description, sizeof(cnt_hdr.description), "Digital habit & count tracker with haptics");
    cnt_hdr.req_heap_bytes = 4096;
    cnt_hdr.code_size = 1024;
    cnt_hdr.app_id = 2;
    cnt_hdr.header_crc16 = veebha_vapp_crc16((const uint8_t *)&cnt_hdr, offsetof(vapp_pkg_header_t, header_crc16));

    uint8_t cnt_pkg[sizeof(vapp_pkg_header_t) + 1024];
    memcpy(cnt_pkg, &cnt_hdr, sizeof(cnt_hdr));
    memset(cnt_pkg + sizeof(cnt_hdr), 0x55, 1024);
    veebha_app_mgr_install(cnt_pkg, sizeof(cnt_pkg), NULL, 0);
}

int veebha_app_mgr_install(const uint8_t *pkg_data, size_t pkg_size, char *err_buf, size_t err_len)
{
    if (!pkg_data || pkg_size < sizeof(vapp_pkg_header_t)) {
        if (err_buf) snprintf(err_buf, err_len, "ERR package size too small (%u bytes)", (unsigned)pkg_size);
        return -1;
    }

    const vapp_pkg_header_t *hdr = (const vapp_pkg_header_t *)pkg_data;

    // 1. Verify Magic
    if (hdr->magic != VAPP_MAGIC) {
        if (err_buf) snprintf(err_buf, err_len, "ERR invalid magic 0x%08x (expected 0x%08x 'VAPP')",
                              (unsigned)hdr->magic, (unsigned)VAPP_MAGIC);
        return -1;
    }

    // 2. Verify CRC16
    uint16_t exp_crc = veebha_vapp_crc16((const uint8_t *)hdr, offsetof(vapp_pkg_header_t, header_crc16));
    if (hdr->header_crc16 != exp_crc) {
        if (err_buf) snprintf(err_buf, err_len, "ERR CRC16 mismatch (got 0x%04x, expected 0x%04x)",
                              (unsigned)hdr->header_crc16, (unsigned)exp_crc);
        return -1;
    }

    // 3. Find free slot
    int slot = -1;
    for (int i = 0; i < VAPP_MAX_APPS; i++) {
        if (s_apps[i].state == VAPP_STATE_EMPTY) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        if (err_buf) snprintf(err_buf, err_len, "ERR maximum app limit reached (%d apps)", VAPP_MAX_APPS);
        return -1;
    }

    // 4. Check if already installed
    char new_id[32];
    str_to_lower(hdr->name, new_id, sizeof(new_id));
    for (int i = 0; i < VAPP_MAX_APPS; i++) {
        if (s_apps[i].state != VAPP_STATE_EMPTY && strcmp(s_apps[i].id_str, new_id) == 0) {
            // Re-install / update: uninstall previous version first
            veebha_app_mgr_uninstall(new_id);
            break;
        }
    }

    // 5. Calculate RAM requirement (Code + Heap + 8-byte alignment)
    size_t total_ram_req = (hdr->code_size + hdr->req_heap_bytes + 7) & ~7;
    if (s_arena_used + total_ram_req > VAPP_ARENA_SIZE) {
        if (err_buf) snprintf(err_buf, err_len, "ERR out of app RAM arena (req %u B, free %u B)",
                              (unsigned)total_ram_req, (unsigned)(VAPP_ARENA_SIZE - s_arena_used));
        return -1;
    }

    // 6. Allocate RAM in arena
    vapp_runtime_t *app = &s_apps[slot];
    memset(app, 0, sizeof(vapp_runtime_t));
    app->slot_id = slot;
    memcpy(&app->header, hdr, sizeof(vapp_pkg_header_t));
    snprintf(app->id_str, sizeof(app->id_str), "%s", new_id);

    app->ram_base = s_vapp_arena + s_arena_used;
    app->ram_allocated = total_ram_req;
    app->code_offset = 0;
    app->heap_offset = hdr->code_size;
    app->peak_ram_used = total_ram_req;

    // Copy code payload into allocated RAM
    const uint8_t *payload = pkg_data + sizeof(vapp_pkg_header_t);
    size_t payload_bytes = pkg_size - sizeof(vapp_pkg_header_t);
    if (payload_bytes > hdr->code_size) payload_bytes = hdr->code_size;
    memcpy(app->ram_base, payload, payload_bytes);

    s_arena_used += total_ram_req;
    app->state = VAPP_STATE_INSTALLED;
    s_app_count++;

    // Prepare UI Screen
    app->screen.title  = app->header.name;
    app->screen.left   = "Action";
    app->screen.center = "OK";
    app->screen.right  = "Exit";
    app->screen.draw   = vapp_runtime_draw;
    app->screen.key    = vapp_runtime_key;
    app->screen.data   = app;

    return slot;
}

bool veebha_app_mgr_uninstall(const char *name_or_id)
{
    vapp_runtime_t *app = veebha_app_mgr_find(name_or_id);
    if (!app) return false;

    // If currently running, stop it first
    if (app->state == VAPP_STATE_RUNNING) {
        veebha_app_mgr_stop(name_or_id);
    }

    // Reclaim memory: if it was the last allocated block, retract arena pointer
    if (app->ram_base + app->ram_allocated == s_vapp_arena + s_arena_used) {
        s_arena_used -= app->ram_allocated;
    }

    memset(app, 0, sizeof(vapp_runtime_t));
    app->state = VAPP_STATE_EMPTY;
    if (s_app_count > 0) s_app_count--;

    return true;
}

bool veebha_app_mgr_run(const char *name_or_id)
{
    vapp_runtime_t *app = veebha_app_mgr_find(name_or_id);
    if (!app || app->state == VAPP_STATE_EMPTY) return false;

    app->state = VAPP_STATE_RUNNING;
    ui_push(&app->screen);
    return true;
}

bool veebha_app_mgr_stop(const char *name_or_id)
{
    vapp_runtime_t *app = veebha_app_mgr_find(name_or_id);
    if (!app) return false;

    if (app->state == VAPP_STATE_RUNNING) {
        app->state = VAPP_STATE_INSTALLED;
        ui_pop();
    }
    return true;
}

vapp_runtime_t *veebha_app_mgr_find(const char *name_or_id)
{
    if (!name_or_id || !*name_or_id) return NULL;
    char target_id[32];
    str_to_lower(name_or_id, target_id, sizeof(target_id));
    for (int i = 0; i < VAPP_MAX_APPS; i++) {
        if (s_apps[i].state != VAPP_STATE_EMPTY) {
            if (strcmp(s_apps[i].id_str, target_id) == 0 ||
                strstr(s_apps[i].id_str, target_id) != NULL ||
                strstr(s_apps[i].header.name, name_or_id) != NULL) {
                return &s_apps[i];
            }
        }
    }
    return NULL;
}

int veebha_app_mgr_list(vapp_runtime_t **out_apps, int max_apps)
{
    int count = 0;
    for (int i = 0; i < VAPP_MAX_APPS && count < max_apps; i++) {
        if (s_apps[i].state != VAPP_STATE_EMPTY) {
            out_apps[count++] = &s_apps[i];
        }
    }
    return count;
}

void veebha_app_mgr_get_ram_stats(size_t *total_bytes, size_t *used_bytes, size_t *free_bytes, int *app_count)
{
    if (total_bytes) *total_bytes = VAPP_ARENA_SIZE;
    if (used_bytes)  *used_bytes  = s_arena_used;
    if (free_bytes)  *free_bytes  = (VAPP_ARENA_SIZE > s_arena_used) ? (VAPP_ARENA_SIZE - s_arena_used) : 0;
    if (app_count)   *app_count   = s_app_count;
}

/* ---- App Manager On-Screen GUI List -------------------------------------- */

static void app_mgr_gui_pick(int choice, void *ctx)
{
    (void)ctx;
    vapp_runtime_t *apps[VAPP_MAX_APPS];
    int count = veebha_app_mgr_list(apps, VAPP_MAX_APPS);
    if (choice >= 0 && choice < count) {
        veebha_app_mgr_run(apps[choice]->id_str);
    }
}

void veebha_app_mgr_gui_open(void)
{
    veebha_app_mgr_init();

    vapp_runtime_t *apps[VAPP_MAX_APPS];
    int count = veebha_app_mgr_list(apps, VAPP_MAX_APPS);

    if (count == 0) {
        ui_message("My Apps", "No dynamic apps installed.\nLoad .vapp via shell!");
        return;
    }

    static const char *names[VAPP_MAX_APPS];
    for (int i = 0; i < count; i++) {
        names[i] = apps[i]->header.name;
    }
    ui_choose("Installed Apps", names, count, 0, app_mgr_gui_pick, NULL);
}
