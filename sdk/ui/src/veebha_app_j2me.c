/*
 * VeebhaOS - Java ME (CLDC 1.1 / MIDP 2.0 + Nokia UI) Runtime App
 * Hosts nano_j2me inside a dynamic FreeRTOS task (hardware) or tick loop (sim).
 * Zero static framebuffer/.bss overhead: VM heap, JAR bytes, and canvas FB
 * are dynamically allocated on launch and cleanly released on exit.
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_ui.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#if defined(VEEBHA_HAS_NANO_J2ME) || defined(NJ_VEEBHA_LITE)
#define VEEBHA_BUILD_NANO_J2ME 1
#elif defined(__has_include)
#if __has_include("nj2me/nj.h")
#define VEEBHA_BUILD_NANO_J2ME 1
#endif
#endif

#ifdef VEEBHA_BUILD_NANO_J2ME

#include "nj2me/nj.h"
#include "nj2me/nj_jit.h"

#if BOARD_HAS_RTOS_TASKS
#include "FreeRTOS.h"
#include "task.h"
#endif
#if BOARD_HAS_FATFS
#include "ff.h"
extern bool veebha_sd_ensure_mounted(void);
#else
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include <errno.h>
#endif
#if BOARD_HAS_HAL_PWM_BUZZER
#include "hal_pwm.h"
#endif
#if BOARD_HAS_HAL_TIMER
#include "timer.h"
#else
#include <sys/time.h>
#endif
#if BOARD_HAS_HAL_AUDIO_PLAYER
#include "audio_player.h"
#endif
#if BOARD_HAS_FREESTANDING_LIBC
extern void os_log_printf(const char *fmt, ...);
#endif
#if BOARD_HAS_J2ME_ARENA
extern void mips_dcache_invalidate(void);
extern void mips_cache_flush(void);
extern bool veebha_shell_is_kload_active(void);
#endif

/* ---- Constants & Dynamic State ------------------------------------------ */

#define J2ME_NATIVE_W    LCD_WIDTH
#define J2ME_NATIVE_H    LCD_HEIGHT
#define J2ME_QVGA_W      240
#define J2ME_QVGA_H      320
#define J2ME_EV_Q_CAP    32
#define J2ME_MAX_TONES   32
#define J2ME_SCAN_MAX    32
#define J2ME_PATH_MAX    256

#if BOARD_HAS_FATFS
#define J2ME_RMS_DIR     "/j2me_rms"
#define J2ME_FS_DIR      "/"
#else
#define J2ME_RMS_DIR     "/tmp/veebha_j2me_rms"
#define J2ME_FS_DIR      "/tmp/veebha_j2me_fs"
#endif

typedef struct {
    nj_vm   *vm;
    nj_app  *app;
    nj_port  port;
    uint8_t *jar_buf;
    nj_u4    jar_len;
    uint16_t *fb;
    uint16_t *pause_bak;
    int      w;
    int      h;
    bool     qvga_mode;
    bool     muted;
    volatile bool paused;
    volatile bool running;
    volatile bool quit_req;
    volatile bool task_exited;
    volatile bool vm_owned_done;
    bool     needs_restart;
    bool     err_shown;
    uint32_t frames;
    uint32_t drawn_frames;
    uint32_t ui_blits;
    uint32_t perf_fps;
    uint32_t perf_pres_fps;
    uint32_t perf_blits_s;
    uint32_t perf_frame_ms;
    uint32_t perf_sleep_ms;
    uint32_t perf_sleep_acc;
    uint32_t perf_insns_k;
    uint32_t perf_paints_s;
    uint32_t perf_sched_us;
    uint32_t perf_paint_us;
    uint32_t perf_present_us;
    uint32_t perf_pace_us;
    uint32_t perf_nat_us;
    uint32_t perf_gc_us;
    uint32_t perf_poly_us;
    nj_vm_stats perf_st;
    char     jar_path[J2ME_PATH_MAX];
    char     title[48];
    char     err[112];
    char     log_tail[2][96];
    uint8_t  log_idx;

    /* Millisecond clock anchor */
    uint32_t t0_anchor;

    /* Lockless input ring between UI key callback and VM thread */
    nj_event ev_q[J2ME_EV_Q_CAP];
    volatile uint8_t ev_head;
    volatile uint8_t ev_tail;

    /* Non-blocking tone sequence state */
    nj_audio_tone tones[J2ME_MAX_TONES];
    int      tone_count;
    int      tone_idx;
    uint32_t tone_until_ms;

    /* QVGA -> 176x220 downscale lookup tables (allocated only in qvga_mode) */
    uint16_t x_map[LCD_WIDTH];
    uint16_t y_map[LCD_HEIGHT];

#if BOARD_HAS_RTOS_TASKS
    TaskHandle_t task;
#endif
} j2me_ctx_t;

static j2me_ctx_t *s_ctx = NULL;
static screen_t    s_j2me_screen;
static int         s_pause_sel = 0;
static bool        s_pref_qvga = false;
static bool        s_pref_muted = false;

/* Picker list storage (freed when dismissed) */
static char      (*s_scan_paths)[J2ME_PATH_MAX] = NULL;
static char      (*s_scan_names)[48] = NULL;
static int         s_scan_count = 0;

/* Forward declarations */
void veebha_app_j2me_open_file(const char *path);

/* ---- Platform Memory Helpers (16-byte aligned for NJ_OBJ_ALIGN) --------- */

static void *os_malloc_raw(size_t sz)
{
#if BOARD_HAS_RTOS_TASKS
    return pvPortMalloc(sz);
#else
    return malloc(sz);
#endif
}

static void os_free_raw(void *p)
{
    if (!p) return;
#if BOARD_HAS_RTOS_TASKS
    vPortFree(p);
#else
    free(p);
#endif
}

#if BOARD_HAS_J2ME_ARENA
/* Reuse the idle staging region for J2ME C allocations (VM structs, PNG decode
 * buffers, thread stacks) so the RTOS heap can supply a larger contiguous Java heap. */
#define J2ME_ARENA_BASE  BOARD_J2ME_ARENA_BASE
#define J2ME_ARENA_SIZE  BOARD_J2ME_ARENA_SIZE
#define J2ME_ARENA_MAGIC 0xA5u

typedef struct {
    uint32_t size;
    uint8_t  free;
    uint8_t  magic;
    uint8_t  pad[10];
} j2me_arena_blk_t;

static bool     s_arena_active = false;
static uint32_t s_arena_used   = 0;
static uint32_t s_arena_peak   = 0;

static void j2me_arena_init(void)
{
    s_arena_active = false;
    s_arena_used = 0;
    s_arena_peak = 0;
    if (veebha_shell_is_kload_active()) return;
#ifdef BOARD_DCACHE_INVALIDATE
    BOARD_DCACHE_INVALIDATE();
#endif
    j2me_arena_blk_t *b = (j2me_arena_blk_t *)(uintptr_t)J2ME_ARENA_BASE;
    b->size = J2ME_ARENA_SIZE - (uint32_t)sizeof(j2me_arena_blk_t);
    b->free = 1u;
    b->magic = J2ME_ARENA_MAGIC;
    s_arena_active = true;
}

static void *j2me_arena_alloc(size_t n)
{
    if (!s_arena_active) return NULL;
    uint32_t want = ((uint32_t)n + 15u) & ~15u;
    if (want < 16u) want = 16u;
    uintptr_t end = (uintptr_t)J2ME_ARENA_BASE + J2ME_ARENA_SIZE;
    taskENTER_CRITICAL();
    uintptr_t cur = (uintptr_t)J2ME_ARENA_BASE;
    while (cur + sizeof(j2me_arena_blk_t) <= end) {
        j2me_arena_blk_t *b = (j2me_arena_blk_t *)cur;
        if (b->magic != J2ME_ARENA_MAGIC) break;
        if (b->free) {
            /* Coalesce consecutive free blocks on the fly */
            for (;;) {
                uintptr_t nxt_addr = cur + sizeof(j2me_arena_blk_t) + b->size;
                if (nxt_addr + sizeof(j2me_arena_blk_t) > end) break;
                j2me_arena_blk_t *nxt = (j2me_arena_blk_t *)nxt_addr;
                if (nxt->magic != J2ME_ARENA_MAGIC || !nxt->free) break;
                b->size += (uint32_t)sizeof(j2me_arena_blk_t) + nxt->size;
                nxt->magic = 0;
            }
            if (b->size >= want) {
                if (b->size >= want + (uint32_t)sizeof(j2me_arena_blk_t) + 16u) {
                    j2me_arena_blk_t *rem = (j2me_arena_blk_t *)(cur + sizeof(j2me_arena_blk_t) + want);
                    rem->size = b->size - want - (uint32_t)sizeof(j2me_arena_blk_t);
                    rem->free = 1u;
                    rem->magic = J2ME_ARENA_MAGIC;
                    b->size = want;
                }
                b->free = 0u;
                s_arena_used += b->size;
                if (s_arena_used > s_arena_peak) s_arena_peak = s_arena_used;
                taskEXIT_CRITICAL();
                return (void *)(cur + sizeof(j2me_arena_blk_t));
            }
        }
        cur += sizeof(j2me_arena_blk_t) + b->size;
    }
    taskEXIT_CRITICAL();
    return NULL;
}

static bool j2me_arena_free(void *p)
{
    uintptr_t addr = (uintptr_t)p;
    if (addr < (uintptr_t)J2ME_ARENA_BASE + sizeof(j2me_arena_blk_t) ||
        addr >= (uintptr_t)J2ME_ARENA_BASE + J2ME_ARENA_SIZE) {
        return false;
    }
    taskENTER_CRITICAL();
    j2me_arena_blk_t *b = (j2me_arena_blk_t *)(addr - sizeof(j2me_arena_blk_t));
    if (b->magic == J2ME_ARENA_MAGIC && !b->free) {
        b->free = 1u;
        if (s_arena_used >= b->size) s_arena_used -= b->size;
        else s_arena_used = 0;
    }
    taskEXIT_CRITICAL();
    return true;
}
#endif

static void *j2me_alloc(void *ud, nj_size n)
{
    (void)ud;
    size_t sz = (size_t)n;
    if (sz == 0) sz = 1;
#if BOARD_HAS_J2ME_ARENA
    /* Keep >1 MB single blocks (the Java GC heap) in RTOS heap and route VM metadata
     * & decoded sprite buffers into the staging arena. */
    if (sz <= 1024u * 1024u) {
        void *ap = j2me_arena_alloc(sz);
        if (ap) return ap;
    }
#endif
    void *raw = os_malloc_raw(sz + sizeof(void *) + 15u);
    if (!raw) return NULL;
    uintptr_t p = ((uintptr_t)raw + sizeof(void *) + 15u) & ~(uintptr_t)15u;
    ((void **)p)[-1] = raw;
    return (void *)p;
}

static void j2me_free(void *ud, void *p)
{
    (void)ud;
    if (!p) return;
#if BOARD_HAS_J2ME_ARENA
    if (j2me_arena_free(p)) return;
#endif
    void *raw = ((void **)p)[-1];
    os_free_raw(raw);
}

#if NJ_ENABLE_JIT
static void *j2me_code_alloc(void *ud, nj_size n)
{
    return j2me_alloc(ud, n);
}

static void j2me_code_free(void *ud, void *p, nj_size n)
{
    (void)n;
    j2me_free(ud, p);
}

static int j2me_code_commit(void *ud, void *p, nj_size n)
{
    (void)ud; (void)p; (void)n;
#ifdef BOARD_CACHE_FLUSH
    BOARD_CACHE_FLUSH();
#endif
    return 0;
}
#endif

/* ---- Platform Timing & Logging ------------------------------------------ */

static uint32_t j2me_raw_ms(void)
{
#ifdef BOARD_RAW_TIMER_MS
    return BOARD_RAW_TIMER_MS();
#elif BOARD_HAS_HAL_TIMER
    return (uint32_t)timer_get_ms();
#else
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint32_t)((uint64_t)tv.tv_sec * 1000ULL + (uint64_t)(tv.tv_usec / 1000));
#endif
}

static nj_u4 j2me_millis(void *ud)
{
    j2me_ctx_t *ctx = (j2me_ctx_t *)ud;
    uint32_t now = j2me_raw_ms();
    return ctx ? (nj_u4)(now - ctx->t0_anchor) : (nj_u4)now;
}

static void j2me_sleep_ms(void *ud, nj_u4 ms)
{
    j2me_ctx_t *ctx = (j2me_ctx_t *)ud;
#if BOARD_HAS_RTOS_TASKS
    uint32_t t0 = j2me_raw_ms();
    if (ms < 10u) {
        taskYIELD();
        if (ctx) ctx->perf_sleep_acc += (j2me_raw_ms() - t0);
        return;
    }
    TickType_t ticks = pdMS_TO_TICKS(ms);
    if (ticks == 0) ticks = 1;
    while (ticks > 0 && ctx && !ctx->quit_req) {
        TickType_t step = (ticks > 5) ? 5 : ticks;
        vTaskDelay(step);
        ticks -= step;
    }
    if (ctx) ctx->perf_sleep_acc += (j2me_raw_ms() - t0);
#else
    (void)ctx;
    if (ms > 0 && ms <= 5) usleep(ms * 1000u);
    else if (ms > 5) usleep(5000u); /* keep sim frame pump responsive */
#endif
}

static void j2me_idle(void *ud)
{
    j2me_ctx_t *ctx = (j2me_ctx_t *)ud;
#if BOARD_HAS_RTOS_TASKS
    (void)ctx;
    taskYIELD();
#else
    (void)ctx;
#endif
}

static void j2me_log(void *ud, int level, const char *msg)
{
    j2me_ctx_t *ctx = (j2me_ctx_t *)ud;
    if (!msg) return;
#if BOARD_HAS_FREESTANDING_LIBC
    if ((level <= 1 || (level == 2 && strncmp(msg, "thrown:", 7) == 0 && !strstr(msg, "RecordStoreNotFound"))) && ctx) {
        snprintf(ctx->log_tail[ctx->log_idx & 1u], sizeof(ctx->log_tail[0]), "%.95s", msg);
        ctx->log_idx++;
    }
    if (level <= 2) {
        os_log_printf("[J2ME] %s\n", msg);
    }
#else
    (void)ctx;
    if (level <= 1) {
        printf("[J2ME:%d] %s\n", level, msg);
    }
#endif
}

/* ---- Platform File & Directory Hooks (RMS + FileConnection) ------------- */

#if BOARD_HAS_FATFS

static void ensure_fatfs_parent_dir(const char *path)
{
    if (!path) return;
    if (strncmp(path, J2ME_RMS_DIR "/", sizeof(J2ME_RMS_DIR)) == 0) {
        (void)f_mkdir(J2ME_RMS_DIR);
    }
}

/* Collapse duplicate slashes and trim a trailing slash (except "/") for FatFS */
static const char *norm_sd_path(const char *in, char *buf, size_t cap)
{
    if (!in || !in[0] || cap < 2) return "/";
    size_t n = 0;
    for (size_t i = 0; in[i] && n + 1 < cap; i++) {
        if (in[i] == '/' && n > 0 && buf[n - 1] == '/') continue;
        buf[n++] = in[i];
    }
    while (n > 1 && buf[n - 1] == '/') n--;
    buf[n] = '\0';
    return buf;
}

static int j2me_file_open(void *ud, const char *name, const char *mode, nj_file *out)
{
    (void)ud;
    if (!name || !mode || !out) return NJ_ERR;
    veebha_sd_ensure_mounted();
    char pbuf[J2ME_PATH_MAX];
    const char *p = norm_sd_path(name, pbuf, sizeof(pbuf));
    BYTE fa = FA_READ;
    if (strchr(mode, 'w')) {
        ensure_fatfs_parent_dir(p);
        fa = FA_WRITE | FA_CREATE_ALWAYS;
        if (strchr(mode, '+')) fa |= FA_READ;
    } else if (strchr(mode, 'a')) {
        ensure_fatfs_parent_dir(p);
        fa = FA_WRITE | FA_OPEN_APPEND;
        if (strchr(mode, '+')) fa |= FA_READ;
    } else if (strchr(mode, '+')) {
        fa = FA_READ | FA_WRITE;
    }
    FIL *fp = (FIL *)os_malloc_raw(sizeof(FIL));
    if (!fp) return NJ_ERR_NOMEM;
    if (f_open(fp, p, fa) != FR_OK) {
        os_free_raw(fp);
        return NJ_ERR;
    }
    out->handle = fp;
    out->size = (nj_u4)f_size(fp);
    out->pos = 0;
    return NJ_OK;
}

static nj_s4 j2me_file_read(void *ud, nj_file *f, void *buf, nj_u4 n)
{
    (void)ud;
    if (!f || !f->handle || !buf) return -1;
    UINT br = 0;
    if (f_read((FIL *)f->handle, buf, (UINT)n, &br) != FR_OK) return -1;
    f->pos += (nj_u4)br;
    return (nj_s4)br;
}

static nj_s4 j2me_file_write(void *ud, nj_file *f, const void *buf, nj_u4 n)
{
    (void)ud;
    if (!f || !f->handle || !buf) return -1;
    UINT bw = 0;
    if (f_write((FIL *)f->handle, buf, (UINT)n, &bw) != FR_OK) return -1;
    f->pos += (nj_u4)bw;
    if (f->pos > f->size) f->size = f->pos;
    return (nj_s4)bw;
}

static int j2me_file_seek(void *ud, nj_file *f, nj_u4 pos)
{
    (void)ud;
    if (!f || !f->handle) return NJ_ERR;
    if (f_lseek((FIL *)f->handle, (FSIZE_t)pos) != FR_OK) return NJ_ERR;
    f->pos = pos;
    return NJ_OK;
}

static void j2me_file_close(void *ud, nj_file *f)
{
    (void)ud;
    if (!f || !f->handle) return;
    f_close((FIL *)f->handle);
    os_free_raw(f->handle);
    f->handle = NULL;
}

static int j2me_file_remove(void *ud, const char *name)
{
    (void)ud;
    if (!name) return NJ_ERR;
    veebha_sd_ensure_mounted();
    char pbuf[J2ME_PATH_MAX];
    const char *p = norm_sd_path(name, pbuf, sizeof(pbuf));
    return (f_unlink(p) == FR_OK) ? NJ_OK : NJ_ERR;
}

static int j2me_file_exists(void *ud, const char *name)
{
    (void)ud;
    if (!name) return 0;
    veebha_sd_ensure_mounted();
    char pbuf[J2ME_PATH_MAX];
    const char *p = norm_sd_path(name, pbuf, sizeof(pbuf));
    if (strcmp(p, "/") == 0) return 1;
    FILINFO fno;
    return (f_stat(p, &fno) == FR_OK) ? 1 : 0;
}

static int j2me_dir_open(void *ud, const char *path, void **out_handle)
{
    (void)ud;
    if (!path || !out_handle) return -1;
    veebha_sd_ensure_mounted();
    char pbuf[J2ME_PATH_MAX];
    const char *p = norm_sd_path(path, pbuf, sizeof(pbuf));
    DIR *dp = (DIR *)os_malloc_raw(sizeof(DIR));
    if (!dp) return -1;
    if (f_opendir(dp, p) != FR_OK) {
        os_free_raw(dp);
        return -1;
    }
    *out_handle = dp;
    return 0;
}

static int j2me_dir_next(void *ud, void *handle, char *name, nj_size cap, int *is_dir)
{
    (void)ud;
    if (!handle || !name || cap == 0) return -1;
    DIR *dp = (DIR *)handle;
    FILINFO fno;
    for (;;) {
        if (f_readdir(dp, &fno) != FR_OK) return -1;
        if (fno.fname[0] == '\0') return 0;
        if (strcmp(fno.fname, ".") == 0 || strcmp(fno.fname, "..") == 0) continue;
        snprintf(name, (size_t)cap, "%s", fno.fname);
        if (is_dir) *is_dir = (fno.fattrib & AM_DIR) ? 1 : 0;
        return 1;
    }
}

static void j2me_dir_close(void *ud, void *handle)
{
    (void)ud;
    if (!handle) return;
    f_closedir((DIR *)handle);
    os_free_raw(handle);
}

#else /* PC Simulator (POSIX) */

static void sim_ensure_dirs(void)
{
    (void)mkdir(J2ME_RMS_DIR, 0755);
    (void)mkdir(J2ME_FS_DIR, 0755);
}

static int j2me_file_open(void *ud, const char *name, const char *mode, nj_file *out)
{
    (void)ud;
    if (!name || !mode || !out) return NJ_ERR;
    sim_ensure_dirs();
    FILE *fp = fopen(name, mode);
    if (!fp) return NJ_ERR;
    long sz = 0;
    if (fseek(fp, 0, SEEK_END) == 0) {
        sz = ftell(fp);
        if (sz < 0) sz = 0;
        (void)fseek(fp, 0, SEEK_SET);
    }
    out->handle = fp;
    out->size = (nj_u4)sz;
    out->pos = 0;
    return NJ_OK;
}

static nj_s4 j2me_file_read(void *ud, nj_file *f, void *buf, nj_u4 n)
{
    (void)ud;
    if (!f || !f->handle || !buf) return -1;
    size_t r = fread(buf, 1, (size_t)n, (FILE *)f->handle);
    if (r == 0 && ferror((FILE *)f->handle)) return -1;
    f->pos += (nj_u4)r;
    return (nj_s4)r;
}

static nj_s4 j2me_file_write(void *ud, nj_file *f, const void *buf, nj_u4 n)
{
    (void)ud;
    if (!f || !f->handle || !buf) return -1;
    size_t w = fwrite(buf, 1, (size_t)n, (FILE *)f->handle);
    if (w == 0 && ferror((FILE *)f->handle)) return -1;
    f->pos += (nj_u4)w;
    if (f->pos > f->size) f->size = f->pos;
    return (nj_s4)w;
}

static int j2me_file_seek(void *ud, nj_file *f, nj_u4 pos)
{
    (void)ud;
    if (!f || !f->handle) return NJ_ERR;
    if (fseek((FILE *)f->handle, (long)pos, SEEK_SET) != 0) return NJ_ERR;
    f->pos = pos;
    return NJ_OK;
}

static void j2me_file_close(void *ud, nj_file *f)
{
    (void)ud;
    if (!f || !f->handle) return;
    fclose((FILE *)f->handle);
    f->handle = NULL;
}

static int j2me_file_remove(void *ud, const char *name)
{
    (void)ud;
    if (!name) return NJ_ERR;
    return (unlink(name) == 0) ? NJ_OK : NJ_ERR;
}

static int j2me_file_exists(void *ud, const char *name)
{
    (void)ud;
    if (!name) return 0;
    struct stat st;
    return (stat(name, &st) == 0) ? 1 : 0;
}

static int j2me_dir_open(void *ud, const char *path, void **out_handle)
{
    (void)ud;
    if (!path || !out_handle) return -1;
    sim_ensure_dirs();
    DIR *dp = opendir(path[0] ? path : ".");
    if (!dp) return -1;
    *out_handle = dp;
    return 0;
}

static int j2me_dir_next(void *ud, void *handle, char *name, nj_size cap, int *is_dir)
{
    (void)ud;
    if (!handle || !name || cap == 0) return -1;
    DIR *dp = (DIR *)handle;
    struct dirent *de;
    while ((de = readdir(dp)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        snprintf(name, (size_t)cap, "%s", de->d_name);
        if (is_dir) {
#ifdef DT_DIR
            *is_dir = (de->d_type == DT_DIR) ? 1 : 0;
#else
            *is_dir = 0;
#endif
        }
        return 1;
    }
    return 0;
}

static void j2me_dir_close(void *ud, void *handle)
{
    (void)ud;
    if (handle) closedir((DIR *)handle);
}

#endif /* BOARD_HAS_FATFS */

/* ---- Display & Input Callbacks ------------------------------------------ */

static int j2me_display_init(void *ud, int *width, int *height, int *stride, void **pixels)
{
    j2me_ctx_t *ctx = (j2me_ctx_t *)ud;
    *width  = ctx->w;
    *height = ctx->h;
    *stride = ctx->w * (int)sizeof(uint16_t);
    *pixels = ctx->fb ? ctx->fb : lcd_fb;
    return NJ_PIXFMT_RGB565;
}

static void j2me_display_present(void *ud, int x, int y, int w, int h)
{
    (void)x; (void)y; (void)w; (void)h;
    j2me_ctx_t *ctx = (j2me_ctx_t *)ud;
    if (ctx) ctx->frames++;
}

static void j2me_display_idle(void *ud)
{
    (void)ud;
}

static int j2me_input_poll(void *ud, nj_event *ev)
{
    j2me_ctx_t *ctx = (j2me_ctx_t *)ud;
    if (!ctx || !ev) return 0;
    uint8_t tail = ctx->ev_tail;
    if (tail == ctx->ev_head) return 0;
    *ev = ctx->ev_q[tail];
    ctx->ev_tail = (uint8_t)((tail + 1u) % J2ME_EV_Q_CAP);
    return 1;
}

static int j2me_input_push(void *ud, const nj_event *ev)
{
    j2me_ctx_t *ctx = (j2me_ctx_t *)ud;
    if (!ctx || !ev) return 0;
    uint8_t next = (uint8_t)((ctx->ev_head + 1u) % J2ME_EV_Q_CAP);
    if (next == ctx->ev_tail) return 0;
    ctx->ev_q[ctx->ev_head] = *ev;
    ctx->ev_head = next;
    return 1;
}

static const void *j2me_app_blob(void *ud, nj_u4 *size)
{
    j2me_ctx_t *ctx = (j2me_ctx_t *)ud;
    if (!ctx || !ctx->jar_buf) return NULL;
    if (size) *size = ctx->jar_len;
    return ctx->jar_buf;
}

/* ---- Tone Playback (Safe Ultra-Low Volume Hardware Buzzer) -------------- */

static void tone_apply_hw(j2me_ctx_t *ctx, nj_u2 freq_hz)
{
#if BOARD_HAS_HAL_PWM_BUZZER
    if (!ctx || ctx->muted || freq_hz < 152u) {
        hal_BuzzStop();
    } else {
        hal_BuzzStart(freq_hz, 4); /* conservative minimum speaker level */
    }
#else
    (void)ctx;
    (void)freq_hz;
#endif
}

static int j2me_tone_play(void *ud, const nj_audio_tone *tones, int count)
{
    j2me_ctx_t *ctx = (j2me_ctx_t *)ud;
    if (!ctx || !tones || count <= 0) return -1;
    int n = (count > J2ME_MAX_TONES) ? J2ME_MAX_TONES : count;
    for (int i = 0; i < n; i++) ctx->tones[i] = tones[i];
    ctx->tone_count = n;
    ctx->tone_idx = 0;
    ctx->tone_until_ms = j2me_millis(ctx) + ctx->tones[0].duration_ms;
    tone_apply_hw(ctx, ctx->tones[0].freq_hz);
    return 0;
}

static void j2me_tone_stop(void *ud)
{
    j2me_ctx_t *ctx = (j2me_ctx_t *)ud;
    if (ctx) {
        ctx->tone_count = 0;
        ctx->tone_idx = 0;
    }
#if BOARD_HAS_HAL_PWM_BUZZER
    hal_BuzzStop();
#else
    (void)ud;
#endif
}

static void tone_step(j2me_ctx_t *ctx)
{
    if (!ctx || ctx->tone_count <= 0) return;
    if (ctx->paused || ctx->muted) {
        j2me_tone_stop(ctx);
        return;
    }
    uint32_t now = j2me_millis(ctx);
    if ((int32_t)(now - ctx->tone_until_ms) >= 0) {
        ctx->tone_idx++;
        if (ctx->tone_idx >= ctx->tone_count) {
            j2me_tone_stop(ctx);
        } else {
            nj_u2 f = ctx->tones[ctx->tone_idx].freq_hz;
            ctx->tone_until_ms = now + ctx->tones[ctx->tone_idx].duration_ms;
            tone_apply_hw(ctx, f);
        }
    }
}

static int j2me_frame_hook(nj_vm *vm, void *ud)
{
    (void)vm;
    j2me_ctx_t *ctx = (j2me_ctx_t *)ud;
    if (!ctx) return 1;
    tone_step(ctx);
    return ctx->quit_req ? 1 : 0;
}

/* ---- JAR File Loader ---------------------------------------------------- */

static uint8_t *load_jar_bytes(const char *path, nj_u4 *out_len)
{
    if (!path || !path[0] || !out_len) return NULL;
    *out_len = 0;

    if (strcmp(path, "mem:staging") == 0) {
        FILE *fp = fopen(path, "rb");
        if (!fp) return NULL;
        if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return NULL; }
        long sz = ftell(fp);
        (void)fseek(fp, 0, SEEK_SET);
        if (sz <= 0 || sz > 1024L * 1024L) { fclose(fp); return NULL; }
        uint8_t *buf = (uint8_t *)os_malloc_raw((size_t)sz);
        if (!buf) { fclose(fp); return NULL; }
        size_t got = fread(buf, 1, (size_t)sz, fp);
        fclose(fp);
        if (got != (size_t)sz) { os_free_raw(buf); return NULL; }
        *out_len = (nj_u4)got;
        return buf;
    }

#if BOARD_HAS_FATFS
    veebha_sd_ensure_mounted();
    FIL fp;
    if (f_open(&fp, path, FA_READ) != FR_OK) return NULL;
    FSIZE_t sz = f_size(&fp);
    if (sz == 0 || sz > 1024u * 1024u) { f_close(&fp); return NULL; }
    uint8_t *buf = (uint8_t *)os_malloc_raw((size_t)sz);
    if (!buf) { f_close(&fp); return NULL; }
    UINT br = 0;
    FRESULT fr = f_read(&fp, buf, (UINT)sz, &br);
    f_close(&fp);
    if (fr != FR_OK || br != (UINT)sz) { os_free_raw(buf); return NULL; }
    *out_len = (nj_u4)br;
    return buf;
#else
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return NULL; }
    long sz = ftell(fp);
    (void)fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || sz > 4L * 1024L * 1024L) { fclose(fp); return NULL; }
    uint8_t *buf = (uint8_t *)os_malloc_raw((size_t)sz);
    if (!buf) { fclose(fp); return NULL; }
    size_t got = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    if (got != (size_t)sz) { os_free_raw(buf); return NULL; }
    *out_len = (nj_u4)got;
    return buf;
#endif
}

/* ---- VM Cleanup & Task Runner ------------------------------------------- */

static void destroy_vm_resources(j2me_ctx_t *ctx)
{
    if (!ctx) return;
    j2me_tone_stop(ctx);
    if (ctx->vm) {
        (void)nj_vm_set_halt_after_ms(ctx->vm, 250u);
        (void)nj_midp_destroy_app(ctx->vm, 1);
        (void)nj_vm_set_halt_after_ms(ctx->vm, 0u);
        if (ctx->app) {
            nj_app_close(ctx->vm, ctx->app);
            ctx->app = NULL;
        }
        (void)nj_vm_destroy(ctx->vm);
        ctx->vm = NULL;
    }
    ctx->vm_owned_done = true;
}

#if BOARD_HAS_RTOS_TASKS
static void j2me_task(void *arg)
{
    j2me_ctx_t *ctx = (j2me_ctx_t *)arg;
    extern volatile nj_u4 g_nj_prof_sched_t, g_nj_prof_paint_t, g_nj_prof_present_t, g_nj_prof_pace_t;
    extern volatile nj_u4 g_nj_prof_native_t, g_nj_prof_gc_t, g_nj_prof_poly_t;
    nj_u4 win_sc0 = g_nj_prof_sched_t;
    nj_u4 win_pa0 = g_nj_prof_paint_t;
    nj_u4 win_pr0 = g_nj_prof_present_t;
    nj_u4 win_pc0 = g_nj_prof_pace_t;
    nj_u4 win_na0 = g_nj_prof_native_t;
    nj_u4 win_gc0 = g_nj_prof_gc_t;
    nj_u4 win_po0 = g_nj_prof_poly_t;
    uint32_t win_t0 = j2me_raw_ms();
    uint32_t win_frames = 0;
    uint32_t win_pres0 = ctx->frames;
    uint32_t win_blits0 = ctx->ui_blits;
    uint32_t win_work_ms = 0;
    nj_u8 win_insns0 = 0;
    nj_u8 win_paints0 = 0;
    nj_vm_get_stats(ctx->vm, &ctx->perf_st);
    win_insns0 = ctx->perf_st.insns;
    win_paints0 = ctx->perf_st.paints;
    while (ctx->running && !ctx->quit_req) {
        if (ctx->paused) {
            j2me_tone_stop(ctx);
            vTaskDelay(2);
            win_t0 = j2me_raw_ms();
            win_frames = 0;
            win_pres0 = ctx->frames;
            win_blits0 = ctx->ui_blits;
            win_work_ms = 0;
            ctx->perf_sleep_acc = 0;
            win_sc0 = g_nj_prof_sched_t;
            win_pa0 = g_nj_prof_paint_t;
            win_pr0 = g_nj_prof_present_t;
            win_pc0 = g_nj_prof_pace_t;
            win_na0 = g_nj_prof_native_t;
            win_gc0 = g_nj_prof_gc_t;
            win_po0 = g_nj_prof_poly_t;
            nj_vm_get_stats(ctx->vm, &ctx->perf_st);
            win_insns0 = ctx->perf_st.insns;
            win_paints0 = ctx->perf_st.paints;
            continue;
        }
        tone_step(ctx);
        if (!nj_vm_running(ctx->vm)) {
            nj_s4 code = nj_vm_exit_code(ctx->vm);
            if (code != 0 && !ctx->err[0]) {
                snprintf(ctx->err, sizeof(ctx->err), "MIDlet exited (%d)", (int)code);
            }
            break;
        }
        uint32_t tf0 = j2me_raw_ms();
        nj_status st = nj_midp_frame(ctx->vm);
        uint32_t dt = j2me_raw_ms() - tf0;
        if (st != NJ_OK && !ctx->quit_req) {
            if (!ctx->err[0]) {
                snprintf(ctx->err, sizeof(ctx->err), "VM stopped (%d)", (int)st);
            }
            break;
        }
        win_frames++;
        win_work_ms += dt;
        uint32_t now = j2me_raw_ms();
        uint32_t elapsed = now - win_t0;
        if (elapsed >= 1000u && win_frames > 0) {
            nj_u4 sc = g_nj_prof_sched_t, pa = g_nj_prof_paint_t;
            nj_u4 pr = g_nj_prof_present_t, pc = g_nj_prof_pace_t;
            nj_u4 na = g_nj_prof_native_t, gc = g_nj_prof_gc_t, po = g_nj_prof_poly_t;
            ctx->perf_fps = (win_frames * 1000u) / elapsed;
            ctx->perf_pres_fps = ((ctx->frames - win_pres0) * 1000u) / elapsed;
            ctx->perf_blits_s = ((ctx->ui_blits - win_blits0) * 1000u) / elapsed;
            ctx->perf_frame_ms = win_work_ms / win_frames;
            ctx->perf_sleep_ms = ctx->perf_sleep_acc / win_frames;
            ctx->perf_sched_us   = (((uint64_t)(nj_u4)(sc - win_sc0) * 62500ULL) >> 10) / win_frames;
            ctx->perf_paint_us   = (((uint64_t)(nj_u4)(pa - win_pa0) * 62500ULL) >> 10) / win_frames;
            ctx->perf_present_us = (((uint64_t)(nj_u4)(pr - win_pr0) * 62500ULL) >> 10) / win_frames;
            ctx->perf_pace_us    = (((uint64_t)(nj_u4)(pc - win_pc0) * 62500ULL) >> 10) / win_frames;
            ctx->perf_nat_us     = (((uint64_t)(nj_u4)(na - win_na0) * 62500ULL) >> 10) / win_frames;
            ctx->perf_gc_us      = (((uint64_t)(nj_u4)(gc - win_gc0) * 62500ULL) >> 10) / win_frames;
            ctx->perf_poly_us    = (((uint64_t)(nj_u4)(po - win_po0) * 62500ULL) >> 10) / win_frames;
            win_sc0 = sc; win_pa0 = pa; win_pr0 = pr; win_pc0 = pc;
            win_na0 = na; win_gc0 = gc; win_po0 = po;
            nj_vm_get_stats(ctx->vm, &ctx->perf_st);
            ctx->perf_insns_k = (uint32_t)(((ctx->perf_st.insns - win_insns0) * 1000ULL) / (elapsed * 1000ULL));
            ctx->perf_paints_s = (uint32_t)(((ctx->perf_st.paints - win_paints0) * 1000ULL) / elapsed);
            win_t0 = now;
            win_frames = 0;
            win_pres0 = ctx->frames;
            win_blits0 = ctx->ui_blits;
            win_work_ms = 0;
            ctx->perf_sleep_acc = 0;
            win_insns0 = ctx->perf_st.insns;
            win_paints0 = ctx->perf_st.paints;
        }
        taskYIELD();
    }
    destroy_vm_resources(ctx);
    ctx->running = false;
    ctx->task_exited = true;
    vTaskSuspend(NULL);
    for (;;) { vTaskDelay(10); }
}
#endif

static void free_ctx(j2me_ctx_t *ctx)
{
    if (!ctx) return;
#if BOARD_HAS_RTOS_TASKS
    if (ctx->task) {
        ctx->quit_req = true;
        ctx->paused = false;
        for (int i = 0; i < 300 && !ctx->task_exited; i++) {
            vTaskDelay(1);
        }
        TaskHandle_t t = ctx->task;
        ctx->task = NULL;
        vTaskDelete(t);
    }
#endif
    if (!ctx->vm_owned_done) {
        destroy_vm_resources(ctx);
    }
#if BOARD_HAS_J2ME_ARENA
    s_arena_active = false;
#endif
    os_free_raw(ctx->jar_buf);
    ctx->jar_buf = NULL;
    os_free_raw(ctx->pause_bak);
    ctx->pause_bak = NULL;
    os_free_raw(ctx->fb);
    ctx->fb = NULL;
    os_free_raw(ctx);
}

/* ---- Rendering, Pause Menu & Input Mapping ------------------------------ */

static void blit_qvga_fit(const j2me_ctx_t *ctx)
{
    for (int y = 0; y < LCD_HEIGHT; y++) {
        const uint16_t *src_row = ctx->fb + (size_t)ctx->y_map[y] * (size_t)ctx->w;
        uint16_t *dst_row = lcd_fb + y * LCD_WIDTH;
        for (int x = 0; x < LCD_WIDTH; x++) {
            dst_row[x] = src_row[ctx->x_map[x]];
        }
    }
}

static void draw_pause_overlay(j2me_ctx_t *ctx)
{
    int pw = 148, ph = 132;
    int px = (LCD_WIDTH - pw) / 2;
    int py = (LCD_HEIGHT - ph) / 2;
    gfx_shade(0, 0, LCD_WIDTH, LCD_HEIGHT, C_BLACK, 140);
    gfx_round(px, py, pw, ph, 6, C_CARD);
    gfx_rect(px, py, pw, ph, C_ACCENT);
    gfx_text_centered(py + 6, ctx->title[0] ? ctx->title : "Java ME", C_ACCENT, FONT_BODY, 1);

    const char *items[4] = {
        "Resume Game",
        ctx->qvga_mode ? "View: 240x320 Fit" : "View: 176x220 1:1",
        ctx->muted ? "Sound: Muted" : "Sound: Quiet",
        "Exit Java"
    };
    for (int i = 0; i < 4; i++) {
        int iy = py + 28 + i * 24;
        bool sel = (i == s_pause_sel);
        gfx_round(px + 8, iy, pw - 16, 20, 3, sel ? C_ACCENT : C_BG);
        gfx_text(px + 14, iy + 4, items[i], sel ? C_SEL_TEXT : C_TEXT, FONT_SMALL, 1, pw - 28);
    }
}

static void j2me_draw(screen_t *s)
{
    (void)s;
    j2me_ctx_t *ctx = s_ctx;
    if (!ctx) return;

    if (!ctx->running && ctx->err[0]) {
        gfx_fill(0, 0, LCD_WIDTH, LCD_HEIGHT, C_BG);
        gfx_round(UI_PAD, UI_TOP + 20, LCD_WIDTH - 2 * UI_PAD, 108, UI_RADIUS, C_CARD);
        gfx_text_centered(UI_TOP + 30, "Java (J2ME)", C_ACCENT, FONT_BODY, 1);
        gfx_text(UI_PAD + 8, UI_TOP + 54, ctx->err, C_BAD, FONT_SMALL, 1, LCD_WIDTH - 2 * UI_PAD - 16);
        gfx_text_centered(UI_TOP + 96, "Press Right/OK to Exit", C_DIM, FONT_SMALL, 1);
        return;
    }

    if (ctx->fb) {
        if (!ctx->qvga_mode && ctx->w == LCD_WIDTH && ctx->h == LCD_HEIGHT) {
            memcpy(lcd_fb, ctx->fb, (size_t)LCD_WIDTH * (size_t)LCD_HEIGHT * sizeof(uint16_t));
        } else {
            blit_qvga_fit(ctx);
        }
    } else if (ctx->paused && ctx->pause_bak) {
        memcpy(lcd_fb, ctx->pause_bak, (size_t)LCD_WIDTH * (size_t)LCD_HEIGHT * sizeof(uint16_t));
    }
    if (ctx->paused) {
        draw_pause_overlay(ctx);
    }
    ctx->ui_blits++;
}

static nj_key map_veebha_key(uint8_t code)
{
    if (code >= KEY_0 && code <= KEY_9) {
        return (nj_key)(NJ_KEY_0 + (code - KEY_0));
    }
    switch (code) {
        case KEY_STAR:     return NJ_KEY_STAR;
        case KEY_HASH:     return NJ_KEY_POUND;
        case KEY_UP:       return NJ_KEY_UP;
        case KEY_DOWN:     return NJ_KEY_DOWN;
        case KEY_LEFT:     return NJ_KEY_LEFT;
        case KEY_RIGHT:    return NJ_KEY_RIGHT;
        case KEY_CENTER:   return NJ_KEY_FIRE;
        case KEY_LSOFT:    return NJ_KEY_SOFT_LEFT;
        case KEY_RSOFT:    return NJ_KEY_SOFT_RIGHT;
        case KEY_DIAL:     return NJ_KEY_GAME_A;
        case KEY_HS_PLUS:  return NJ_KEY_VOLUP;
        case KEY_HS_MINUS: return NJ_KEY_VOLDOWN;
        case KEY_HS_CENTER:return NJ_KEY_GAME_B;
        default:           return NJ_KEY_NONE;
    }
}

static void j2me_tick(screen_t *s)
{
    (void)s;
    j2me_ctx_t *ctx = s_ctx;
    if (!ctx) return;

#if !BOARD_HAS_RTOS_TASKS
    if (ctx->running && !ctx->paused && !ctx->quit_req && ctx->vm) {
        tone_step(ctx);
        if (!nj_vm_running(ctx->vm)) {
            ctx->running = false;
        } else {
            nj_status st = nj_midp_frame(ctx->vm);
            if (st != NJ_OK) {
                if (!ctx->err[0]) {
                    snprintf(ctx->err, sizeof(ctx->err), "VM stopped (%d)", (int)st);
                }
                ctx->running = false;
            }
        }
    }
#endif

    if (ctx->needs_restart) {
        char path_copy[J2ME_PATH_MAX];
        snprintf(path_copy, sizeof(path_copy), "%s", ctx->jar_path);
        ctx->needs_restart = false;
        ui_pop();
        veebha_app_j2me_open_file(path_copy);
        return;
    }

    if (!ctx->running && !ctx->err[0]) {
        ui_pop();
        return;
    }

    if (ctx->frames != ctx->drawn_frames || ctx->paused ||
        (!ctx->running && !ctx->err_shown)) {
        ctx->drawn_frames = ctx->frames;
        if (!ctx->running) ctx->err_shown = true;
        ui_redraw();
    }
}

static void set_paused_state(j2me_ctx_t *ctx, bool en)
{
    if (!ctx || ctx->paused == en) return;
    if (en) {
        if (!ctx->fb && !ctx->pause_bak) {
            ctx->pause_bak = (uint16_t *)os_malloc_raw((size_t)LCD_WIDTH * (size_t)LCD_HEIGHT * sizeof(uint16_t));
            if (ctx->pause_bak) {
                memcpy(ctx->pause_bak, lcd_fb, (size_t)LCD_WIDTH * (size_t)LCD_HEIGHT * sizeof(uint16_t));
            }
        }
        ctx->paused = true;
        s_pause_sel = 0;
        j2me_tone_stop(ctx);
    } else {
        ctx->paused = false;
        if (!ctx->fb && ctx->pause_bak) {
            memcpy(lcd_fb, ctx->pause_bak, (size_t)LCD_WIDTH * (size_t)LCD_HEIGHT * sizeof(uint16_t));
            os_free_raw(ctx->pause_bak);
            ctx->pause_bak = NULL;
        }
    }
    ui_redraw();
}

static void j2me_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    j2me_ctx_t *ctx = s_ctx;
    if (!ctx || !ev) return;

    if (!ctx->running) {
        if (ev->down && (ev->code == KEY_RSOFT || ev->code == KEY_END || ev->code == KEY_CENTER)) {
            ui_pop();
        }
        return;
    }

    if (ev->code == KEY_END && ev->down) {
        if (!ctx->paused) {
            set_paused_state(ctx, true);
        } else {
            set_paused_state(ctx, false);
            ctx->quit_req = true;
            ui_home();
        }
        return;
    }

    if (ctx->paused) {
        if (!ev->down) return;
        if (ev->code == KEY_UP) {
            s_pause_sel = (s_pause_sel + 3) % 4;
            ui_redraw();
        } else if (ev->code == KEY_DOWN) {
            s_pause_sel = (s_pause_sel + 1) % 4;
            ui_redraw();
        } else if (ev->code == KEY_RSOFT) {
            set_paused_state(ctx, false);
        } else if (ev->code == KEY_CENTER || ev->code == KEY_LSOFT) {
            if (s_pause_sel == 0) {
                set_paused_state(ctx, false);
            } else if (s_pause_sel == 1) {
                s_pref_qvga = !ctx->qvga_mode;
                ctx->needs_restart = true;
            } else if (s_pause_sel == 2) {
                ctx->muted = !ctx->muted;
                s_pref_muted = ctx->muted;
                if (ctx->muted) j2me_tone_stop(ctx);
                ui_redraw();
            } else {
                set_paused_state(ctx, false);
                ctx->quit_req = true;
                ui_pop();
            }
        }
        return;
    }

    nj_key nk = map_veebha_key(ev->code);
    if (nk != NJ_KEY_NONE) {
        nj_event nev;
        memset(&nev, 0, sizeof(nev));
        nev.type = ev->down ? NJ_EV_KEY_DOWN : NJ_EV_KEY_UP;
        nev.key  = (nj_u1)nk;
        (void)j2me_input_push(ctx, &nev);
    }
}

static void j2me_leave(screen_t *s)
{
    (void)s;
    j2me_ctx_t *ctx = s_ctx;
    s_ctx = NULL;
    free_ctx(ctx);
    ui_screen_mode(&s_j2me_screen, 0);
}

/* ---- Startup Helpers ---------------------------------------------------- */

static void build_qvga_maps(j2me_ctx_t *ctx)
{
    for (int x = 0; x < LCD_WIDTH; x++) {
        ctx->x_map[x] = (uint16_t)((x * J2ME_QVGA_W) / LCD_WIDTH);
    }
    for (int y = 0; y < LCD_HEIGHT; y++) {
        ctx->y_map[y] = (uint16_t)((y * J2ME_QVGA_H) / LCD_HEIGHT);
    }
}

static nj_vm *create_vm_adaptive(j2me_ctx_t *ctx)
{
#if BOARD_HAS_RTOS_TASKS
    size_t free_heap = xPortGetFreeHeapSize();
    nj_size reserve =
#if BOARD_HAS_J2ME_ARENA
        s_arena_active ? (360u * 1024u) :
#endif
        (1220u * 1024u);
    nj_size cap_max =
#if BOARD_HAS_J2ME_ARENA
        s_arena_active ? (2304u * 1024u) :
#endif
        (1280u * 1024u);
    nj_size cand = (free_heap > reserve + 256u * 1024u)
                   ? (nj_size)(free_heap - reserve) : (nj_size)(256u * 1024u);
    if (cand > cap_max) cand = cap_max;
    cand &= ~(nj_size)15u;
    const nj_size fallbacks[6] = {
        cand, 2304u * 1024u, 1792u * 1024u, 1024u * 1024u, 512u * 1024u, 256u * 1024u
    };
    for (int i = 0; i < 6; i++) {
        if (i > 0 && fallbacks[i] >= cand) continue;
        nj_vm *vm = nj_vm_create(&ctx->port, fallbacks[i]);
        if (vm) return vm;
    }
    return NULL;
#else
    return nj_vm_create(&ctx->port, 3u * 1024u * 1024u);
#endif
}

void veebha_app_j2me_open_file(const char *path)
{
    if (s_ctx) {
        free_ctx(s_ctx);
        s_ctx = NULL;
    }

    j2me_ctx_t *ctx = (j2me_ctx_t *)os_malloc_raw(sizeof(j2me_ctx_t));
    if (!ctx) {
        ui_message("Java (J2ME)", "Out of RAM starting J2ME.");
        return;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->t0_anchor = j2me_raw_ms();
    ctx->qvga_mode = s_pref_qvga;
    ctx->muted     = s_pref_muted;
    ctx->w         = ctx->qvga_mode ? J2ME_QVGA_W : J2ME_NATIVE_W;
    ctx->h         = ctx->qvga_mode ? J2ME_QVGA_H : J2ME_NATIVE_H;
    build_qvga_maps(ctx);
    snprintf(ctx->title, sizeof(ctx->title), "Java (J2ME)");
    if (path && path[0]) {
        snprintf(ctx->jar_path, sizeof(ctx->jar_path), "%s", path);
    }

    if (ctx->qvga_mode || ctx->w != LCD_WIDTH || ctx->h != LCD_HEIGHT) {
        ctx->fb = (uint16_t *)os_malloc_raw((size_t)ctx->w * (size_t)ctx->h * sizeof(uint16_t));
        if (!ctx->fb) {
            snprintf(ctx->err, sizeof(ctx->err), "No RAM for %dx%d FB", ctx->w, ctx->h);
            goto show_err;
        }
        memset(ctx->fb, 0, (size_t)ctx->w * (size_t)ctx->h * sizeof(uint16_t));
    } else {
        memset(lcd_fb, 0, sizeof(lcd_fb));
    }

    if (!path || !path[0]) {
        snprintf(ctx->err, sizeof(ctx->err), "No .jar file given.");
        goto show_err;
    }

#if BOARD_HAS_HAL_AUDIO_PLAYER
    if (audio_player_is_active()) audio_player_stop();
#endif

    ctx->jar_buf = load_jar_bytes(path, &ctx->jar_len);
    if (!ctx->jar_buf || ctx->jar_len == 0) {
        snprintf(ctx->err, sizeof(ctx->err), "Cannot read JAR:\n%.64s", path);
        goto show_err;
    }

#if BOARD_HAS_J2ME_ARENA
    /* Must run AFTER load_jar_bytes("mem:staging") finishes reading uncached staging RAM */
    j2me_arena_init();
#endif

    ctx->port.name               = "VeebhaOS";
    ctx->port.ud                 = ctx;
    ctx->port.millis             = j2me_millis;
    ctx->port.display_init       = j2me_display_init;
    ctx->port.display_present    = j2me_display_present;
    ctx->port.display_idle       = j2me_display_idle;
    ctx->port.input_poll         = j2me_input_poll;
    ctx->port.input_push         = j2me_input_push;
    ctx->port.alloc              = j2me_alloc;
    ctx->port.free               = j2me_free;
#if NJ_ENABLE_JIT
    ctx->port.code_alloc         = j2me_code_alloc;
    ctx->port.code_free          = j2me_code_free;
    ctx->port.code_commit        = j2me_code_commit;
#endif
    ctx->port.idle               = j2me_idle;
    ctx->port.sleep_ms           = j2me_sleep_ms;
    ctx->port.log                = j2me_log;
    ctx->port.file_open          = j2me_file_open;
    ctx->port.file_read          = j2me_file_read;
    ctx->port.file_write         = j2me_file_write;
    ctx->port.file_seek          = j2me_file_seek;
    ctx->port.file_close         = j2me_file_close;
    ctx->port.file_remove        = j2me_file_remove;
    ctx->port.file_exists        = j2me_file_exists;
    ctx->port.dir_open           = j2me_dir_open;
    ctx->port.dir_next           = j2me_dir_next;
    ctx->port.dir_close          = j2me_dir_close;
    ctx->port.app_blob           = j2me_app_blob;
    ctx->port.tone_play          = j2me_tone_play;
    ctx->port.tone_stop          = j2me_tone_stop;
    ctx->port.width              = ctx->w;
    ctx->port.height             = ctx->h;
    ctx->port.rms_dir            = J2ME_RMS_DIR;
    ctx->port.fs_dir             = J2ME_FS_DIR;
    ctx->port.fps_cap            = 0;
    ctx->port.show_before_background = 1;
    ctx->port.async_show         = 1;

    ctx->vm = create_vm_adaptive(ctx);
    if (!ctx->vm) {
        snprintf(ctx->err, sizeof(ctx->err), "VM out of RAM");
        goto show_err;
    }
    nj_vm_set_frame_hook(ctx->vm, j2me_frame_hook, ctx);
    (void)nj_vm_set_call_block_ms(ctx->vm, 0u);
    nj_vm_set_device(ctx->vm, nj_device_find("nokia6230"));

    ctx->app = nj_app_open(ctx->vm, ctx->jar_buf, ctx->jar_len);
    if (!ctx->app) {
        snprintf(ctx->err, sizeof(ctx->err), "Bad JAR / no MIDlet-1");
        goto show_err;
    }
    if (ctx->app->midlet_name[0]) {
        snprintf(ctx->title, sizeof(ctx->title), "%.47s", ctx->app->midlet_name);
    }

    const char *cls = nj_app_midlet_class(ctx->app, 0);
    if (!cls || !cls[0]) {
        snprintf(ctx->err, sizeof(ctx->err), "Missing MIDlet class");
        goto show_err;
    }

    nj_ref exc = NULL;
    nj_ref midlet = nj_vm_new_midlet(ctx->vm, cls, &exc);
    if (!midlet) {
        snprintf(ctx->err, sizeof(ctx->err), "Init fail: %.80s",
                 exc ? nj_ref_class_name(exc) : cls);
        goto show_err;
    }

    nj_status sst = nj_vm_start_app_async(ctx->vm, midlet);
    if (sst == NJ_ERR_UNSUPPORTED) {
        sst = nj_vm_start_app(ctx->vm, midlet);
    }
    if (sst != NJ_OK) {
        snprintf(ctx->err, sizeof(ctx->err), "startApp fail (%d)", (int)sst);
        goto show_err;
    }

    ctx->running = true;
#if BOARD_HAS_RTOS_TASKS
    if (xTaskCreate(j2me_task, "J2ME", 4096, ctx, 2, &ctx->task) != pdPASS) {
        ctx->task = NULL;
        ctx->running = false;
        snprintf(ctx->err, sizeof(ctx->err), "Task create failed");
        goto show_err;
    }
#endif

show_err:
    if (!ctx->running && ctx->vm) {
        destroy_vm_resources(ctx);
    }
    s_ctx = ctx;
    memset(&s_j2me_screen, 0, sizeof(s_j2me_screen));
    s_j2me_screen.title   = ctx->title;
    s_j2me_screen.left    = "Opt";
    s_j2me_screen.center  = "Fire";
    s_j2me_screen.right   = "Back";
    s_j2me_screen.tick_ms = 16;
    s_j2me_screen.draw    = j2me_draw;
    s_j2me_screen.key     = j2me_key;
    s_j2me_screen.tick    = j2me_tick;
    s_j2me_screen.leave   = j2me_leave;

    ui_push(&s_j2me_screen);
    ui_screen_mode(&s_j2me_screen,
                   (ctx->running ? UI_MODE_FULL : 0u) | UI_MODE_RAW_KEYS | UI_MODE_AWAKE);
}

/* ---- Built-in JAR Launcher from Games Menu ------------------------------ */

static bool ends_with_jar_ci(const char *name)
{
    if (!name) return false;
    size_t len = strlen(name);
    if (len < 4) return false;
    const char *e = name + len - 4;
    return (e[0] == '.') &&
           (e[1] == 'j' || e[1] == 'J') &&
           (e[2] == 'a' || e[2] == 'A') &&
           (e[3] == 'r' || e[3] == 'R');
}

static void free_scan_list(void)
{
    os_free_raw(s_scan_paths);
    os_free_raw(s_scan_names);
    s_scan_paths = NULL;
    s_scan_names = NULL;
    s_scan_count = 0;
}

static void scan_dir_for_jars(const char *dir_path)
{
    void *dh = NULL;
    if (j2me_dir_open(NULL, dir_path, &dh) != 0) return;
    char fname[128];
    int is_dir = 0;
    while (s_scan_count < J2ME_SCAN_MAX &&
           j2me_dir_next(NULL, dh, fname, sizeof(fname), &is_dir) == 1) {
        if (is_dir || !ends_with_jar_ci(fname)) continue;
        if (strcmp(dir_path, "/") == 0) {
            snprintf(s_scan_paths[s_scan_count], J2ME_PATH_MAX, "/%s", fname);
        } else {
            snprintf(s_scan_paths[s_scan_count], J2ME_PATH_MAX, "%s/%s", dir_path, fname);
        }
        snprintf(s_scan_names[s_scan_count], 48, "%.47s", fname);
        s_scan_count++;
    }
    j2me_dir_close(NULL, dh);
}

static void on_jar_picked(int choice, void *ctx)
{
    (void)ctx;
    if (choice >= 0 && choice < s_scan_count && s_scan_paths) {
        char chosen[J2ME_PATH_MAX];
        snprintf(chosen, sizeof(chosen), "%s", s_scan_paths[choice]);
        free_scan_list();
        veebha_app_j2me_open_file(chosen);
        return;
    }
    free_scan_list();
}

void veebha_app_j2me_open(void)
{
    free_scan_list();
    s_scan_paths = (char (*)[J2ME_PATH_MAX])os_malloc_raw(J2ME_SCAN_MAX * J2ME_PATH_MAX);
    s_scan_names = (char (*)[48])os_malloc_raw(J2ME_SCAN_MAX * 48);
    if (!s_scan_paths || !s_scan_names) {
        free_scan_list();
        ui_message("Java (J2ME)", "Out of RAM scanning JARs.");
        return;
    }
    s_scan_count = 0;

#if BOARD_HAS_FATFS
    veebha_sd_ensure_mounted();
    scan_dir_for_jars("/j2me");
    scan_dir_for_jars("/received");
    scan_dir_for_jars("/");
#else
    scan_dir_for_jars("/tmp");
    scan_dir_for_jars(".");
#endif

    if (s_scan_count <= 0) {
        free_scan_list();
        ui_message("Java (J2ME)", "No .jar files found!\nPut MIDP 2.0 .jar in\n/j2me or /received on SD,\nor open from Files app.");
        return;
    }

    static const char *opts[J2ME_SCAN_MAX];
    for (int i = 0; i < s_scan_count; i++) {
        opts[i] = s_scan_names[i];
    }
    ui_choose("Java (J2ME)", opts, s_scan_count, 0, on_jar_picked, NULL);
}

bool veebha_app_j2me_is_active(void)
{
    return (s_ctx != NULL && s_ctx->running);
}

void veebha_app_j2me_force_exit(void)
{
    if (!s_ctx) return;
    s_ctx->quit_req = true;
    s_ctx->paused = false;
    ui_home();
}

void veebha_app_j2me_get_stats(char *buf, size_t cap)
{
    if (!buf || cap == 0) return;
    j2me_ctx_t *ctx = s_ctx;
    if (!ctx) {
        snprintf(buf, cap, "J2ME idle (inactive)\n");
        return;
    }
    nj_vm_stats st;
    if (ctx->vm) nj_vm_get_stats(ctx->vm, &st);
    else st = ctx->perf_st;
#if BOARD_HAS_RTOS_TASKS && BOARD_HAS_EMU_PROFILE
    extern void veebha_gfx_get_profile(uint32_t *, uint32_t *, uint32_t *, uint32_t *);
    extern volatile nj_u4 g_nj_diag_poly_cnt, g_nj_diag_poly_c;
    extern volatile nj_s4 g_nj_diag_poly_x0, g_nj_diag_poly_y0, g_nj_diag_poly_x1, g_nj_diag_poly_y1;
    uint32_t udraw = 0, uwin = 0, ublit = 0, utot = 0;
    unsigned long jit_comp = 0, jit_exec = 0, jit_bc = 0, jit_flt = 0, jit_unsup = 0, jit_kb = 0;
#if NJ_ENABLE_JIT
    nj_jit_stats jst;
    if (ctx->vm && nj_jit_get_stats(ctx->vm, &jst)) {
        jit_comp = (unsigned long)jst.compiled_blocks;
        jit_exec = (unsigned long)jst.executed_blocks;
        jit_bc = (unsigned long)jst.bytecodes;
        jit_flt = (unsigned long)jst.faults;
        jit_unsup = (unsigned long)jst.unsupported_blocks;
        jit_kb = (unsigned long)(jst.peak_code_bytes / 1024u);
    }
#endif
    veebha_gfx_get_profile(&udraw, &uwin, &ublit, &utot);
    snprintf(buf, cap,
             "Title   : %s (running=%d paused=%d)\n"
             "Perf    : loop=%lu fps, paints=%lu/s, blits=%lu/s, frames=%lu\n"
             "CPU/VM  : frame=%lu ms, sleep=%lu ms, %lu k-insns/s, gc=%lu\n"
             "Split us: sched=%lu paint=%lu pres=%lu pace=%lu | LCD win=%lu blit=%lu\n"
             "Sub us  : nat=%lu gc=%lu poly=%lu | Poly=%lu (%ld,%ld)-(%ld,%ld) c=%08lx\n"
             "JIT     : comp=%lu exec=%lu bc=%lu flt=%lu unsup=%lu peak=%luKB\n"
             "JavaHeap: %lu / %lu KB (peak=%lu KB) | RTOSFree: %lu KB | Err: %s\n"
             "LogTail : %s | %s\n",
             ctx->title, (int)ctx->running, (int)ctx->paused,
             (unsigned long)ctx->perf_fps,
             (unsigned long)ctx->perf_paints_s,
             (unsigned long)ctx->perf_blits_s,
             (unsigned long)ctx->frames,
             (unsigned long)ctx->perf_frame_ms,
             (unsigned long)ctx->perf_sleep_ms,
             (unsigned long)ctx->perf_insns_k,
             (unsigned long)st.gc_count,
             (unsigned long)ctx->perf_sched_us,
             (unsigned long)ctx->perf_paint_us,
             (unsigned long)ctx->perf_present_us,
             (unsigned long)ctx->perf_pace_us,
             (unsigned long)uwin,
             (unsigned long)ublit,
             (unsigned long)ctx->perf_nat_us,
             (unsigned long)ctx->perf_gc_us,
             (unsigned long)ctx->perf_poly_us,
             (unsigned long)g_nj_diag_poly_cnt,
             (long)g_nj_diag_poly_x0, (long)g_nj_diag_poly_y0,
             (long)g_nj_diag_poly_x1, (long)g_nj_diag_poly_y1,
             (unsigned long)g_nj_diag_poly_c,
             jit_comp, jit_exec, jit_bc, jit_flt, jit_unsup, jit_kb,
             (unsigned long)(st.heap_used / 1024u),
             (unsigned long)(st.heap_size / 1024u),
             (unsigned long)(st.heap_peak / 1024u),
             (unsigned long)(xPortGetFreeHeapSize() / 1024u),
             ctx->err[0] ? ctx->err : "none",
             ctx->log_tail[0][0] ? ctx->log_tail[0] : "-",
             ctx->log_tail[1][0] ? ctx->log_tail[1] : "-");
#else
    snprintf(buf, cap,
             "Title: %s running=%d frames=%lu heap=%lu/%luK\n",
             ctx->title, (int)ctx->running, (unsigned long)ctx->frames,
             (unsigned long)(st.heap_used / 1024u), (unsigned long)(st.heap_size / 1024u));
#endif
}

#else

void veebha_app_j2me_open_file(const char *path)
{
    (void)path;
    ui_message("Java (J2ME)", "nano_j2me core is not linked on this build.\nSee ports/README.md to enable.");
}

void veebha_app_j2me_open(void)
{
    veebha_app_j2me_open_file(NULL);
}

bool veebha_app_j2me_is_active(void)
{
    return false;
}

void veebha_app_j2me_force_exit(void)
{
}

void veebha_app_j2me_get_stats(char *buf, size_t cap)
{
    if (buf && cap > 0) snprintf(buf, cap, "J2ME disabled (nano_j2me not linked)\n");
}

#endif /* VEEBHA_BUILD_NANO_J2ME */
