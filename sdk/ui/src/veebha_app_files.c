/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * File Manager Application (Native Direct Framebuffer)
 * FAT/SD card directory explorer with real FatFs SDMMC support and audio launch.
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_ui.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if BOARD_HAS_FATFS
#include "ff.h"
#endif
#if BOARD_HAS_HAL_SDMMC
#include "mcd_sdmmc.h"
#endif
#if BOARD_HAS_HAL_AUDIO_PLAYER
#include "audio_player.h"
#endif

extern void veebha_app_chip8_open_file(const char *path);
extern void veebha_app_gb_open_file(const char *path);
extern void veebha_app_nes_open_file(const char *path);
extern void veebha_app_j2me_open_file(const char *path);
extern void veebha_app_img_open_file(const char *path);

#define MAX_SD_ENTRIES 4096

typedef struct {
    uint32_t name_off;
    uint32_t size;
    bool is_dir;
} sd_entry_t;

static sd_entry_t *s_entries = NULL;
static int s_entry_count = 0;
static int s_entry_cap = 0;
static char *s_str_pool = NULL;
static size_t s_str_len = 0;
static size_t s_str_cap = 0;
static char s_cur_path[256] = "/";
static char s_title_buf[288] = "Files (/)";
static bool s_sd_mounted = false;

static void free_entries(void)
{
    free(s_entries);
    s_entries = NULL;
    s_entry_count = 0;
    s_entry_cap = 0;
    free(s_str_pool);
    s_str_pool = NULL;
    s_str_len = 0;
    s_str_cap = 0;
}

static bool push_entry(const char *name, uint32_t size, bool is_dir)
{
    if (!name || !name[0] || s_entry_count >= MAX_SD_ENTRIES)
        return false;
    if (s_entry_count >= s_entry_cap) {
        int new_cap = s_entry_cap ? (s_entry_cap * 2) : 64;
        if (new_cap > MAX_SD_ENTRIES) new_cap = MAX_SD_ENTRIES;
        sd_entry_t *np = (sd_entry_t *)realloc(s_entries, (size_t)new_cap * sizeof(sd_entry_t));
        if (!np) return false;
        s_entries = np;
        s_entry_cap = new_cap;
    }
    size_t nlen = strlen(name) + 1;
    if (s_str_len + nlen > s_str_cap) {
        size_t new_scap = s_str_cap ? (s_str_cap * 2) : 2048;
        while (new_scap < s_str_len + nlen) new_scap *= 2;
        char *sp = (char *)realloc(s_str_pool, new_scap);
        if (!sp) return false;
        s_str_pool = sp;
        s_str_cap = new_scap;
    }
    uint32_t off = (uint32_t)s_str_len;
    memcpy(s_str_pool + off, name, nlen);
    s_str_len += nlen;
    s_entries[s_entry_count].name_off = off;
    s_entries[s_entry_count].size = size;
    s_entries[s_entry_count].is_dir = is_dir;
    s_entry_count++;
    return true;
}

static inline const char *entry_name(int i)
{
    return (i >= 0 && i < s_entry_count && s_entries && s_str_pool)
           ? (s_str_pool + s_entries[i].name_off) : "";
}

#if BOARD_HAS_FATFS
static FATFS s_fatfs;
static DIR s_dir_tmp;
static FILINFO s_fno_tmp;
#endif
static char s_path_tmp[384];
static char s_msg_tmp[512];

static void format_size(uint32_t bytes, bool is_dir, char *out, size_t n)
{
    if (is_dir) {
        snprintf(out, n, "DIR");
    } else if (bytes >= 1024 * 1024) {
        snprintf(out, n, "%u.%u MB",
                 (unsigned)(bytes / (1024 * 1024)),
                 (unsigned)(((bytes % (1024 * 1024)) * 10) / (1024 * 1024)));
    } else if (bytes >= 1024) {
        snprintf(out, n, "%u KB", (unsigned)(bytes / 1024));
    } else {
        snprintf(out, n, "%u B", (unsigned)bytes);
    }
}

static bool has_ext_ci(const char *name, const char *ext)
{
    size_t nl = strlen(name);
    size_t el = strlen(ext);
    if (nl < el) return false;
    const char *p = name + (nl - el);
    for (size_t i = 0; i < el; i++) {
        char a = p[i];
        char b = ext[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b) return false;
    }
    return true;
}

static list_t s_files_list;
static screen_t s_files_screen;

static void load_directory(const char *path)
{
    s_entry_count = 0;
    s_str_len = 0;
    if (path != s_cur_path) {
        strncpy(s_cur_path, path, sizeof(s_cur_path) - 1);
        s_cur_path[sizeof(s_cur_path) - 1] = '\0';
    }
    snprintf(s_title_buf, sizeof(s_title_buf), "SD: %s", s_cur_path);
    s_files_screen.title = s_title_buf;

#if BOARD_HAS_FATFS
    if (!s_sd_mounted) {
        FRESULT mres = f_mount(&s_fatfs, "", 1);
        s_sd_mounted = (mres == FR_OK);
    }

    if (s_sd_mounted) {
        if (strcmp(s_cur_path, "/") != 0 && strcmp(s_cur_path, "") != 0) {
            push_entry("..", 0, true);
        }

        FRESULT dres = f_opendir(&s_dir_tmp, s_cur_path);
#if BOARD_HAS_HAL_AUDIO_PLAYER
        if (dres != FR_OK && !audio_player_is_active()) {
#else
        if (dres != FR_OK) {
#endif
            /* Only retry mount when no background audio file is actively open */
            FRESULT mres = f_mount(&s_fatfs, "", 1);
            s_sd_mounted = (mres == FR_OK);
            if (s_sd_mounted) dres = f_opendir(&s_dir_tmp, s_cur_path);
        }
        if (dres == FR_OK) {
            while (s_entry_count < MAX_SD_ENTRIES) {
                if (f_readdir(&s_dir_tmp, &s_fno_tmp) != FR_OK || s_fno_tmp.fname[0] == 0)
                    break;
                if (s_fno_tmp.fname[0] == '.' && (s_fno_tmp.fname[1] == 0 || (s_fno_tmp.fname[1] == '.' && s_fno_tmp.fname[2] == 0)))
                    continue;
                if (!push_entry(s_fno_tmp.fname, (uint32_t)s_fno_tmp.fsize, (s_fno_tmp.fattrib & AM_DIR) != 0))
                    break;
            }
            f_closedir(&s_dir_tmp);
        }
    }
#else
    typedef struct { const char *name; uint32_t size; bool is_dir; } sim_ent_t;
    static const sim_ent_t s_sim_files[] = {
        { "vapps",        0,       true },
        { "music",        0,       true },
        { "photos",       0,       true },
        { "track01.mp3",  3420160, false },
        { "settings.cfg", 256,     false },
        { "readme.txt",   1240,    false },
    };
    s_sd_mounted = true;
    for (int i = 0; i < (int)(sizeof(s_sim_files) / sizeof(s_sim_files[0])); i++) {
        push_entry(s_sim_files[i].name, s_sim_files[i].size, s_sim_files[i].is_dir);
    }
#endif

    s_files_list.count = s_entry_count;
    s_files_list.sel = 0;
    s_files_list.top = 0;
    snprintf(s_title_buf, sizeof(s_title_buf), "SD: %s (%d)", s_cur_path, s_entry_count);
}

bool veebha_sd_ensure_mounted(void)
{
#if BOARD_HAS_FATFS
    if (!s_sd_mounted) {
        FRESULT mres = f_mount(&s_fatfs, "", 1);
        s_sd_mounted = (mres == FR_OK);
    }
    return s_sd_mounted;
#else
    return true;
#endif
}

static void file_item(void *ctx, int i, char *text, int tn, char *detail, int dn)
{
    (void)ctx;
    if (i < 0 || i >= s_entry_count) return;
    snprintf(text, (size_t)tn, "%s%s", entry_name(i), s_entries[i].is_dir ? "/" : "");
    format_size(s_entries[i].size, s_entries[i].is_dir, detail, (size_t)dn);
}

static const veebha_icon_t *file_icon(void *ctx, int i)
{
    (void)ctx;
    if (i < 0 || i >= s_entry_count) return &icon_file;
    if (s_entries[i].is_dir) return &icon_folder;
    const char *ename = entry_name(i);
    if (has_ext_ci(ename, ".mp3") || has_ext_ci(ename, ".wav") || has_ext_ci(ename, ".flac"))
        return &icon_music;
    return &icon_file;
}

static list_t s_files_list = {
    .count = 0,
    .item  = file_item,
    .icon  = file_icon
};

static void files_draw(screen_t *s)
{
    (void)s;
    if (!s_sd_mounted) {
        gfx_round(UI_PAD, UI_TOP + 24, LCD_WIDTH - 2 * UI_PAD, 80, UI_RADIUS, C_CARD);
        gfx_text_centered(UI_TOP + 42, "No SD Card Detected", C_ERR, FONT_BODY, 1);
        gfx_text_centered(UI_TOP + 62, "Insert FAT32 microSD", C_DIM, FONT_SMALL, 1);
        gfx_text_centered(UI_TOP + 78, "Press OK to retry mount", C_ACCENT, FONT_SMALL, 1);
        return;
    }
    if (s_entry_count == 0) {
        gfx_round(UI_PAD, UI_TOP + 24, LCD_WIDTH - 2 * UI_PAD, 60, UI_RADIUS, C_CARD);
        gfx_text_centered(UI_TOP + 48, "Folder is empty", C_DIM, FONT_BODY, 1);
        return;
    }
    list_draw(&s_files_list);
}

#ifdef VEEBHA_FILES_CLEAR_OPT
extern bool list_menu_clear_viewport(const list_t *l);
/* Only the mounted, nonempty Files list unconditionally draws row cards.
 * All Files state and UI rendering run sequentially on the single UI task,
 * so directory/list state cannot change between preclear and files_draw. */
bool veebha_files_clear_viewport(screen_t *s)
{
    if (s != &s_files_screen || s->overlay || s->draw != files_draw ||
        !s_sd_mounted || s_entry_count <= 0 || s_entry_count > MAX_SD_ENTRIES ||
        s_files_list.count != s_entry_count || s_files_list.item != file_item ||
        s_files_list.icon != file_icon || s_files_list.toggle != NULL)
        return false;
    return list_menu_clear_viewport(&s_files_list);
}
#endif

static void go_parent_dir(void)
{
    if (strcmp(s_cur_path, "/") == 0 || strcmp(s_cur_path, "") == 0)
        return;
    char *last = strrchr(s_cur_path, '/');
    if (!last || last == s_cur_path) {
        load_directory("/");
    } else {
        *last = '\0';
        load_directory(s_cur_path);
    }
}

static void files_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (!s_sd_mounted) {
        if (ev->code == KEY_CENTER || ev->code == KEY_LSOFT) {
            load_directory("/");
            ui_redraw();
        } else if (ev->code == KEY_RSOFT) {
            ui_pop();
        }
        return;
    }

    if (list_key(&s_files_list, ev))
        return;

    if (ev->code == KEY_CENTER || ev->code == KEY_LSOFT) {
        if (s_entry_count <= 0) return;
        const sd_entry_t *ent = &s_entries[s_files_list.sel];
        const char *ename = entry_name(s_files_list.sel);
        if (ent->is_dir) {
            if (strcmp(ename, "..") == 0) {
                go_parent_dir();
            } else {
                if (strcmp(s_cur_path, "/") == 0)
                    snprintf(s_path_tmp, sizeof(s_path_tmp), "/%s", ename);
                else
                    snprintf(s_path_tmp, sizeof(s_path_tmp), "%s/%s", s_cur_path, ename);
                load_directory(s_path_tmp);
            }
            ui_redraw();
            return;
        }

        if (strcmp(s_cur_path, "/") == 0)
            snprintf(s_path_tmp, sizeof(s_path_tmp), "/%s", ename);
        else
            snprintf(s_path_tmp, sizeof(s_path_tmp), "%s/%s", s_cur_path, ename);

#if BOARD_HAS_HAL_AUDIO_PLAYER
        if (has_ext_ci(ename, ".mp3") || has_ext_ci(ename, ".wav") || has_ext_ci(ename, ".flac")) {
            audio_player_init();
            veebha_app_music_open();
            audio_player_play(s_path_tmp);
            return;
        }
#endif
#if BOARD_HAS_FATFS
        if (has_ext_ci(ename, ".ch8") || has_ext_ci(ename, ".rom")) {
            veebha_app_chip8_open_file(s_path_tmp);
            return;
        }
        if (has_ext_ci(ename, ".gb") || has_ext_ci(ename, ".gbc")) {
            veebha_app_gb_open_file(s_path_tmp);
            return;
        }
        if (has_ext_ci(ename, ".nes")) {
            veebha_app_nes_open_file(s_path_tmp);
            return;
        }
#endif
        if (has_ext_ci(ename, ".jar")) {
            veebha_app_j2me_open_file(s_path_tmp);
            return;
        }
        if (has_ext_ci(ename, ".jpg") || has_ext_ci(ename, ".jpeg") || has_ext_ci(ename, ".bmp")) {
            veebha_app_img_open_file(s_path_tmp);
            return;
        }
        if (has_ext_ci(ename, ".txt") || has_ext_ci(ename, ".md") || has_ext_ci(ename, ".log")) {
            veebha_app_reader_open_file(s_path_tmp);
            return;
        }
        char sz_buf[24];
        format_size(ent->size, false, sz_buf, sizeof(sz_buf));
        snprintf(s_msg_tmp, sizeof(s_msg_tmp), "%s\nSize: %s (%u B)\nPath: %s",
                 ename, sz_buf, (unsigned)ent->size, s_path_tmp);
        ui_message("File Info", s_msg_tmp);
    } else if (ev->code == KEY_RSOFT) {
        if (strcmp(s_cur_path, "/") != 0) {
            go_parent_dir();
            ui_redraw();
        } else {
            ui_pop();
        }
    }
}

static void files_leave(screen_t *s)
{
    (void)s;
    free_entries();
}

static screen_t s_files_screen = {
    .title  = "Files (/sdcard)",
    .left   = "Open",
    .center = "Select",
    .right  = "Back",
    .draw   = files_draw,
    .key    = files_key,
    .leave  = files_leave
};

void veebha_app_files_open(void)
{
    load_directory("/");
    ui_push(&s_files_screen);
}
