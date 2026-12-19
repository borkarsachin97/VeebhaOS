/*
 * VeebhaOS - Remote Agent Shell Filesystem Commands
 * (ls, cat, df, mkdir, rm, put streaming upload)
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_shell_internal.h"
#include <stdio.h>
#include <string.h>

#if BOARD_HAS_FATFS
#include "ff.h"
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

void veebha_shell_cmd_ls(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    const char *path = (argc >= 2) ? argv[1] : "";
#if BOARD_HAS_FATFS
    extern bool veebha_sd_ensure_mounted(void);
    if (!veebha_sd_ensure_mounted()) {
        shell_puts(out_fn, ctx, "ERR SD card mount failed\n");
        return;
    }
    DIR dir;
    FILINFO fno;
    FRESULT res = f_opendir(&dir, path);
    if (res != FR_OK) {
        shell_printf(out_fn, ctx, "ERR f_opendir('%s') failed: %d\n", path, (int)res);
        return;
    }
    shell_printf(out_fn, ctx, "Directory of '%s':\n", path[0] ? path : "/");
    uint32_t file_count = 0;
    uint32_t dir_count = 0;
    uint32_t total_bytes = 0;
    char batch[512];
    size_t blen = 0;

    for (;;) {
        res = f_readdir(&dir, &fno);
        if (res != FR_OK || fno.fname[0] == 0) break;
        char line[192];
        int n;
        if (fno.fattrib & AM_DIR) {
            n = snprintf(line, sizeof(line), "  <DIR>          %-32s\n", fno.fname);
            dir_count++;
        } else {
            n = snprintf(line, sizeof(line), "  %10u B   %-32s\n", (unsigned)fno.fsize, fno.fname);
            file_count++;
            total_bytes += (uint32_t)fno.fsize;
        }
        if (n > 0) {
            size_t ln = (size_t)n;
            if (ln >= sizeof(line)) ln = sizeof(line) - 1;
            if (blen + ln > sizeof(batch)) {
                if (blen > 0) out_fn((const uint8_t *)batch, blen, ctx);
                blen = 0;
            }
            if (ln > sizeof(batch)) {
                out_fn((const uint8_t *)line, ln, ctx);
            } else {
                memcpy(batch + blen, line, ln);
                blen += ln;
            }
        }
    }
    if (blen > 0) out_fn((const uint8_t *)batch, blen, ctx);
    f_closedir(&dir);
    shell_printf(out_fn, ctx, "%u file(s) (%u bytes), %u dir(s)\n",
                 (unsigned)file_count, (unsigned)total_bytes, (unsigned)dir_count);
#else
    const char *dpath = path[0] ? path : ".";
    DIR *d = opendir(dpath);
    if (!d) {
        shell_printf(out_fn, ctx, "ERR opendir('%s') failed\n", dpath);
        return;
    }
    shell_printf(out_fn, ctx, "Directory of '%s':\n", dpath);
    struct dirent *de;
    uint32_t file_count = 0, dir_count = 0, total_bytes = 0;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char full[512];
        snprintf(full, sizeof(full), "%s/%s", dpath, de->d_name);
        struct stat st;
        if (stat(full, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                shell_printf(out_fn, ctx, "  <DIR>          %-32s\n", de->d_name);
                dir_count++;
            } else {
                shell_printf(out_fn, ctx, "  %10u B   %-32s\n", (unsigned)st.st_size, de->d_name);
                file_count++;
                total_bytes += (uint32_t)st.st_size;
            }
        }
    }
    closedir(d);
    shell_printf(out_fn, ctx, "%u file(s) (%u bytes), %u dir(s)\n",
                 (unsigned)file_count, (unsigned)total_bytes, (unsigned)dir_count);
#endif
}

void veebha_shell_cmd_cat(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    if (argc < 2) {
        shell_puts(out_fn, ctx, "usage: cat <path> [max_bytes]\n");
        return;
    }
    const char *path = argv[1];
    uint32_t max_bytes = 1024;
    if (argc >= 3) {
        shell_parse_u32(argv[2], &max_bytes);
        if (max_bytes > 8192) max_bytes = 8192;
    }
#if BOARD_HAS_FATFS
    extern bool veebha_sd_ensure_mounted(void);
    if (!veebha_sd_ensure_mounted()) {
        shell_puts(out_fn, ctx, "ERR SD card mount failed\n");
        return;
    }
    FIL fil;
    FRESULT fr = f_open(&fil, path, FA_READ);
    if (fr != FR_OK) {
        shell_printf(out_fn, ctx, "ERR failed to open '%s': %d\n", path, (int)fr);
        return;
    }
    static uint8_t s_cat_buf[256];
    UINT total_read = 0;
    while (total_read < max_bytes) {
        UINT to_read = (UINT)(max_bytes - total_read);
        if (to_read > sizeof(s_cat_buf)) to_read = sizeof(s_cat_buf);
        UINT br = 0;
        fr = f_read(&fil, s_cat_buf, to_read, &br);
        if (fr != FR_OK || br == 0) break;
        out_fn(s_cat_buf, br, ctx);
        total_read += br;
    }
    f_close(&fil);
    shell_printf(out_fn, ctx, "\n[EOF %s: %u bytes read]\n", path, (unsigned)total_read);
#else
    FILE *f = fopen(path, "rb");
    if (!f) {
        shell_printf(out_fn, ctx, "ERR failed to open '%s'\n", path);
        return;
    }
    uint8_t buf[256];
    uint32_t total = 0;
    while (total < max_bytes) {
        size_t to_read = max_bytes - total;
        if (to_read > sizeof(buf)) to_read = sizeof(buf);
        size_t n = fread(buf, 1, to_read, f);
        if (n == 0) break;
        out_fn(buf, n, ctx);
        total += (uint32_t)n;
    }
    fclose(f);
    shell_printf(out_fn, ctx, "\n[EOF %s: %u bytes read]\n", path, (unsigned)total);
#endif
}

void veebha_shell_cmd_df(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    (void)argc; (void)argv;
#if BOARD_HAS_FATFS
    DWORD fre_clust = 0;
    FATFS *fs = NULL;
    FRESULT res = f_getfree("", &fre_clust, &fs);
    if (res != FR_OK || !fs) {
        shell_printf(out_fn, ctx, "ERR f_getfree failed: %d\n", (int)res);
        return;
    }
    DWORD tot_sect = (fs->n_fatent - 2) * fs->csize;
    DWORD fre_sect = fre_clust * fs->csize;
    uint32_t total_mb = (uint32_t)(tot_sect / 2048);
    uint32_t free_mb  = (uint32_t)(fre_sect / 2048);
    uint32_t used_mb  = (total_mb > free_mb) ? (total_mb - free_mb) : 0;
    uint32_t pct = (total_mb > 0) ? (used_mb * 100 / total_mb) : 0;

    shell_puts(out_fn, ctx, "Filesystem        Total       Used       Free  Use%  Mounted on\n");
    shell_printf(out_fn, ctx, "FatFs (SD)   %6u MB  %6u MB  %6u MB  %3u%%  /\n",
                 (unsigned)total_mb, (unsigned)used_mb, (unsigned)free_mb, (unsigned)pct);
#else
    shell_puts(out_fn, ctx, "Filesystem        Total       Used       Free  Use%  Mounted on\n");
    shell_puts(out_fn, ctx, "Simulated SD 15193 MB   1240 MB  13953 MB    8%  /\n");
#endif
}

void veebha_shell_cmd_mkdir(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    if (argc < 2) {
        shell_puts(out_fn, ctx, "usage: mkdir <path>\n");
        return;
    }
    const char *path = argv[1];
#if BOARD_HAS_FATFS
    extern bool veebha_sd_ensure_mounted(void);
    if (!veebha_sd_ensure_mounted()) {
        shell_puts(out_fn, ctx, "ERR SD card mount failed\n");
        return;
    }
    FRESULT fr = f_mkdir(path);
    if (fr == FR_OK) {
        shell_printf(out_fn, ctx, "OK created directory '%s'\n", path);
    } else {
        shell_printf(out_fn, ctx, "ERR f_mkdir('%s') failed: %d\n", path, (int)fr);
    }
#else
    (void)path;
    shell_puts(out_fn, ctx, "mkdir only on hardware\n");
#endif
}

void veebha_shell_cmd_rm(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    if (argc < 2) {
        shell_puts(out_fn, ctx, "usage: rm <path>\n");
        return;
    }
    const char *path = argv[1];
#if BOARD_HAS_FATFS
    extern bool veebha_sd_ensure_mounted(void);
    if (!veebha_sd_ensure_mounted()) {
        shell_puts(out_fn, ctx, "ERR SD card mount failed\n");
        return;
    }
    FRESULT fr = f_unlink(path);
    if (fr == FR_OK) {
        shell_printf(out_fn, ctx, "OK removed '%s'\n", path);
    } else {
        shell_printf(out_fn, ctx, "ERR f_unlink('%s') failed: %d\n", path, (int)fr);
    }
#else
    (void)path;
    shell_puts(out_fn, ctx, "rm only on hardware\n");
#endif
}

#if BOARD_HAS_FATFS
static FIL s_put_fil;
static uint32_t s_put_total = 0;
static uint32_t s_put_remaining = 0;
static uint32_t s_put_crc = 0;
static uint32_t s_put_last_ms = 0;
static uint8_t s_put_buf[2048];
static uint16_t s_put_buf_len = 0;
static bool s_put_active = false;

void veebha_shell_cmd_put(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    if (argc < 3) {
        shell_puts(out_fn, ctx, "usage: put <path> <size_in_bytes>\n");
        return;
    }
    const char *path = argv[1];
    uint32_t size = 0;
    if (!shell_parse_u32(argv[2], &size) || size == 0) {
        shell_puts(out_fn, ctx, "ERR invalid size\n");
        return;
    }
    extern bool veebha_sd_ensure_mounted(void);
    if (!veebha_sd_ensure_mounted()) {
        shell_puts(out_fn, ctx, "ERR SD card mount failed\n");
        return;
    }
    if (s_put_active) {
        f_close(&s_put_fil);
        s_put_active = false;
    }
    FRESULT fr = f_open(&s_put_fil, path, FA_CREATE_ALWAYS | FA_WRITE);
    if (fr != FR_OK) {
        shell_printf(out_fn, ctx, "ERR f_open('%s') failed: %d\n", path, (int)fr);
        return;
    }
    s_put_total = size;
    s_put_remaining = size;
    s_put_crc = 0;
    s_put_buf_len = 0;
    s_put_active = true;
    s_put_last_ms = shell_ticks_ms();

    shell_printf(out_fn, ctx, "READY %u\n", (unsigned)size);
}
#else
void veebha_shell_cmd_put(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx)
{
    (void)argc; (void)argv;
    shell_puts(out_fn, ctx, "ERR put only available on physical hardware\n");
}
#endif

bool veebha_shell_fs_feed_byte(uint8_t ch, veebha_shell_out_fn out_fn, void *ctx)
{
#if BOARD_HAS_FATFS && BOARD_HAS_SHELL_KLOAD && BOARD_HAS_SHELL_HW_DEBUG
    if (!s_put_active) return false;
    uint32_t now = shell_ticks_ms();
    if (s_put_last_ms != 0 && (now - s_put_last_ms) > 200 && (ch == 0x03 || ch == 0x1B)) {
        s_put_active = false;
        s_put_remaining = 0;
        s_put_buf_len = 0;
        f_close(&s_put_fil);
        shell_puts(out_fn, ctx, "\nABORT put cancelled by user\n");
        veebha_shell_prompt(out_fn, ctx);
        return true;
    }
    if (s_put_last_ms != 0 && (now - s_put_last_ms) > 5000) {
        s_put_active = false;
        s_put_remaining = 0;
        s_put_buf_len = 0;
        f_close(&s_put_fil);
        shell_puts(out_fn, ctx, "\nERR put timeout (idle > 5s)\n");
        veebha_shell_prompt(out_fn, ctx);
        return false;
    }
    s_put_last_ms = now;
    s_put_buf[s_put_buf_len++] = ch;
    s_put_crc = veebha_crc32_ieee(s_put_crc, &ch, 1);
    s_put_remaining--;

    if (s_put_buf_len == sizeof(s_put_buf) || s_put_remaining == 0) {
        extern void hal_WdtPet(void);
        hal_WdtPet();
        UINT bw = 0;
        f_write(&s_put_fil, s_put_buf, s_put_buf_len, &bw);
        hal_WdtPet();
        s_put_buf_len = 0;
    }

    if (s_put_remaining == 0) {
        f_close(&s_put_fil);
        s_put_active = false;
        shell_printf(out_fn, ctx, "OK CRC %08x\n", (unsigned)s_put_crc);
        veebha_shell_prompt(out_fn, ctx);
    }
    return true;
#else
    (void)ch; (void)out_fn; (void)ctx;
    return false;
#endif
}
