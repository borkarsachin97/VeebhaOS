/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Image Viewer Application (Native Direct RGB565)
 * Supports Baseline JPEG (TJpgDec streaming RGB565) & BMP (8/16/24/32-bit).
 * Pure integer 16.16 zoom/pan/rotate + sibling directory browsing.
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_ui.h"
#include "veebha_db.h"
#include "tjpgd.h"
#include "stbi_jpg.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#if BOARD_HAS_FATFS
#include "ff.h"
extern bool veebha_sd_ensure_mounted(void);
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

#define IMG_MAX_DIM       528
#define IMG_JPG_POOL_SZ   8192
#define IMG_MAX_ZOOM_PCT  400
#define IMG_MAX_SIBLINGS  128
#define IMG_PATH_MAX      256
#define IMG_NAME_MAX      64

/* ---- Unified File Stream (FatFs / POSIX) -------------------------------- */
typedef struct {
#if BOARD_HAS_FATFS
    FIL      fp;
    bool     open;
#else
    FILE    *fp;
#endif
    uint32_t size;
} img_stream_t;

static bool stream_open(img_stream_t *st, const char *path)
{
    memset(st, 0, sizeof(*st));
#if BOARD_HAS_FATFS
    veebha_sd_ensure_mounted();
    if (f_open(&st->fp, path, FA_READ) != FR_OK) return false;
    st->open = true;
    st->size = (uint32_t)f_size(&st->fp);
    return true;
#else
    st->fp = fopen(path, "rb");
    if (!st->fp) return false;
    if (fseek(st->fp, 0, SEEK_END) == 0) {
        long sz = ftell(st->fp);
        if (sz > 0) st->size = (uint32_t)sz;
        fseek(st->fp, 0, SEEK_SET);
    }
    return true;
#endif
}

static size_t stream_read(img_stream_t *st, void *buf, size_t n)
{
#if BOARD_HAS_FATFS
    UINT br = 0;
    if (!st->open) return 0;
    if (f_read(&st->fp, buf, (UINT)n, &br) != FR_OK) return 0;
    return (size_t)br;
#else
    if (!st->fp) return 0;
    return fread(buf, 1, n, st->fp);
#endif
}

static bool stream_seek(img_stream_t *st, uint32_t pos)
{
#if BOARD_HAS_FATFS
    return st->open && f_lseek(&st->fp, (FSIZE_t)pos) == FR_OK;
#else
    return st->fp && fseek(st->fp, (long)pos, SEEK_SET) == 0;
#endif
}

static bool stream_skip(img_stream_t *st, int32_t n)
{
#if BOARD_HAS_FATFS
    if (!st->open) return false;
    int64_t pos = (int64_t)f_tell(&st->fp) + (int64_t)n;
    if (pos < 0) pos = 0;
    return f_lseek(&st->fp, (FSIZE_t)pos) == FR_OK;
#else
    return st->fp && fseek(st->fp, (long)n, SEEK_CUR) == 0;
#endif
}

static bool stream_eof(img_stream_t *st)
{
#if BOARD_HAS_FATFS
    return !st->open || f_eof(&st->fp) != 0;
#else
    return !st->fp || feof(st->fp) != 0;
#endif
}

static void stream_close(img_stream_t *st)
{
#if BOARD_HAS_FATFS
    if (st->open) {
        f_close(&st->fp);
        st->open = false;
    }
#else
    if (st->fp) {
        fclose(st->fp);
        st->fp = NULL;
    }
#endif
}

/* ---- Helpers ------------------------------------------------------------ */
static bool has_ext_ci(const char *name, const char *ext)
{
    if (!name || !ext) return false;
    size_t nl = strlen(name), el = strlen(ext);
    if (nl < el) return false;
    const char *p = name + (nl - el);
    for (size_t i = 0; i < el; i++) {
        if (tolower((unsigned char)p[i]) != tolower((unsigned char)ext[i])) return false;
    }
    return true;
}

static bool is_supported_image(const char *name)
{
    return has_ext_ci(name, ".jpg") || has_ext_ci(name, ".jpeg") || has_ext_ci(name, ".bmp");
}

static const char *base_name(const char *path)
{
    if (!path) return "";
    const char *s = strrchr(path, '/');
    return s ? (s + 1) : path;
}

static uint16_t rd_le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* ---- Image State -------------------------------------------------------- */
typedef struct {
    char name[IMG_NAME_MAX];
} sibling_t;

static uint16_t  *s_px        = NULL;
static int        s_w         = 0;     /* Decoded surface width */
static int        s_h         = 0;     /* Decoded surface height */
static int        s_orig_w    = 0;     /* File original width */
static int        s_orig_h    = 0;     /* File original height */
static uint32_t   s_file_sz   = 0;
static char       s_cur_path[IMG_PATH_MAX];
static char       s_cur_dir[IMG_PATH_MAX];
static char       s_fmt[8];
static char       s_err[64];

static int        s_zoom_pct  = 0;     /* 0 = Fit-to-screen, else % of surface */
static int        s_pan_x     = 0;     /* Scroll offset in zoomed viewport px */
static int        s_pan_y     = 0;
static bool       s_rot90     = false;
static bool       s_show_hud  = false;
static uint8_t    s_held_pan  = 0;     /* Continuous pan key code when held */

static sibling_t *s_sibs      = NULL;
static int        s_sib_count = 0;
static int        s_sib_idx   = -1;

static screen_t   s_img_screen;

static void free_image(void)
{
    free(s_px);
    s_px = NULL;
    s_w = s_h = 0;
    s_orig_w = s_orig_h = 0;
    s_file_sz = 0;
    s_err[0] = '\0';
}

static void free_siblings(void)
{
    free(s_sibs);
    s_sibs = NULL;
    s_sib_count = 0;
    s_sib_idx = -1;
}

static int cmp_sibling(const void *a, const void *b)
{
    const sibling_t *sa = (const sibling_t *)a;
    const sibling_t *sb = (const sibling_t *)b;
    return strcmp(sa->name, sb->name);
}

static void scan_siblings(const char *path)
{
    free_siblings();
    if (!path || !path[0]) return;

    const char *slash = strrchr(path, '/');
    if (!slash || slash == path) {
        snprintf(s_cur_dir, sizeof(s_cur_dir), "/");
    } else {
        size_t dlen = (size_t)(slash - path);
        if (dlen >= sizeof(s_cur_dir)) dlen = sizeof(s_cur_dir) - 1;
        memcpy(s_cur_dir, path, dlen);
        s_cur_dir[dlen] = '\0';
    }
    const char *target = base_name(path);

    s_sibs = (sibling_t *)malloc(sizeof(sibling_t) * IMG_MAX_SIBLINGS);
    if (!s_sibs) return;

#if BOARD_HAS_FATFS
    DIR dir;
    FILINFO fno;
    veebha_sd_ensure_mounted();
    if (f_opendir(&dir, s_cur_dir) == FR_OK) {
        while (s_sib_count < IMG_MAX_SIBLINGS && f_readdir(&dir, &fno) == FR_OK && fno.fname[0]) {
            if (fno.fattrib & AM_DIR) continue;
            if (!is_supported_image(fno.fname)) continue;
            snprintf(s_sibs[s_sib_count].name, IMG_NAME_MAX, "%s", fno.fname);
            s_sib_count++;
        }
        f_closedir(&dir);
    }
#else
    DIR *dp = opendir(s_cur_dir);
    if (dp) {
        struct dirent *de;
        while (s_sib_count < IMG_MAX_SIBLINGS && (de = readdir(dp)) != NULL) {
            if (de->d_name[0] == '.') continue;
            if (!is_supported_image(de->d_name)) continue;
            char full[520];
            snprintf(full, sizeof(full), "%s/%.255s",
                     strcmp(s_cur_dir, "/") == 0 ? "" : s_cur_dir, de->d_name);
            struct stat st;
            if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) continue;
            snprintf(s_sibs[s_sib_count].name, IMG_NAME_MAX, "%.63s", de->d_name);
            s_sib_count++;
        }
        closedir(dp);
    }
#endif

    if (s_sib_count > 1) {
        qsort(s_sibs, (size_t)s_sib_count, sizeof(sibling_t), cmp_sibling);
    }
    for (int i = 0; i < s_sib_count; i++) {
        if (strcmp(s_sibs[i].name, target) == 0) {
            s_sib_idx = i;
            break;
        }
    }
}

/* ---- JPEG Decoder (ChaN TJpgDec R0.03) ---------------------------------- */
typedef struct {
    img_stream_t *st;
    uint16_t     *dst;
    int           dst_w;
    int           dst_h;
    int           sub_shift; /* Extra power-of-2 subsample if even 1/8 > IMG_MAX_DIM */
} jpg_ctx_t;

static size_t jpg_infunc(JDEC *jd, uint8_t *buff, size_t ndata)
{
    jpg_ctx_t *jc = (jpg_ctx_t *)jd->device;
    if (buff) return stream_read(jc->st, buff, ndata);
    return stream_skip(jc->st, (int32_t)ndata) ? ndata : 0;
}

static int stbi_cb_read(void *ud, char *data, int size)
{
    return (int)stream_read((img_stream_t *)ud, data, (size_t)size);
}

static void stbi_cb_skip(void *ud, int n)
{
    (void)stream_skip((img_stream_t *)ud, (int32_t)n);
}

static int stbi_cb_eof(void *ud)
{
    return stream_eof((img_stream_t *)ud) ? 1 : 0;
}

static bool load_jpg_progressive(img_stream_t *st)
{
    static const stbi_jpg_io_t io = { stbi_cb_read, stbi_cb_skip, stbi_cb_eof };
    int iw = 0, ih = 0;

    stream_seek(st, 0);
    if (!stbi_jpg_info_cb(&io, st, &iw, &ih) || iw <= 0 || ih <= 0) {
        snprintf(s_err, sizeof(s_err), "Unsupported JPEG header");
        return false;
    }
    if (iw > 1600 || ih > 1600) {
        snprintf(s_err, sizeof(s_err), "Progressive too big (%dx%d)", iw, ih);
        return false;
    }

    s_orig_w = iw;
    s_orig_h = ih;

    stream_seek(st, 0);
    const char *stbi_err = NULL;
    uint8_t *rgb = stbi_jpg_load_cb(&io, st, &iw, &ih, &stbi_err);
    if (!rgb) {
        snprintf(s_err, sizeof(s_err), "%s", stbi_err ? stbi_err : "JPEG decode err");
        return false;
    }

    int step = 1;
    while (((iw + step - 1) / step) > IMG_MAX_DIM || ((ih + step - 1) / step) > IMG_MAX_DIM) {
        step++;
    }
    int dw = (iw + step - 1) / step;
    int dh = (ih + step - 1) / step;
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;

    s_px = (uint16_t *)malloc((size_t)dw * (size_t)dh * sizeof(uint16_t));
    if (!s_px) {
        stbi_jpg_free(rgb);
        snprintf(s_err, sizeof(s_err), "Out of memory (%dx%d)", dw, dh);
        return false;
    }

    for (int dy = 0; dy < dh; dy++) {
        int sy = dy * step;
        if (sy >= ih) sy = ih - 1;
        const uint8_t *src_row = rgb + (size_t)sy * (size_t)iw * 3u;
        uint16_t *dst_row = s_px + (size_t)dy * (size_t)dw;
        for (int dx = 0; dx < dw; dx++) {
            int sx = dx * step;
            if (sx >= iw) sx = iw - 1;
            const uint8_t *p = src_row + (size_t)sx * 3u;
            dst_row[dx] = RGB(p[0], p[1], p[2]);
        }
    }

    stbi_jpg_free(rgb);
    s_w = dw;
    s_h = dh;
    snprintf(s_fmt, sizeof(s_fmt), "JPG-P");
    return true;
}

static int jpg_outfunc(JDEC *jd, void *bitmap, JRECT *rect)
{
    jpg_ctx_t *jc = (jpg_ctx_t *)jd->device;
    const uint16_t *src = (const uint16_t *)bitmap;
    int rw = (int)rect->right - (int)rect->left + 1;
    int sh = jc->sub_shift;

    for (int sy = (int)rect->top; sy <= (int)rect->bottom; sy++) {
        int dy = sy >> sh;
        if (sh == 0 || (sy & ((1 << sh) - 1)) == 0) {
            if (dy >= 0 && dy < jc->dst_h) {
                uint16_t *row = jc->dst + (size_t)dy * (size_t)jc->dst_w;
                if (sh == 0) {
                    int x0 = (int)rect->left;
                    int copy_w = rw;
                    if (x0 + copy_w > jc->dst_w) copy_w = jc->dst_w - x0;
                    if (copy_w > 0) memcpy(row + x0, src, (size_t)copy_w * sizeof(uint16_t));
                } else {
                    int mask = (1 << sh) - 1;
                    for (int ix = 0; ix < rw; ix++) {
                        int sx = (int)rect->left + ix;
                        if ((sx & mask) == 0) {
                            int dx = sx >> sh;
                            if (dx >= 0 && dx < jc->dst_w) row[dx] = src[ix];
                        }
                    }
                }
            }
        }
        src += rw;
    }
    return 1;
}

static bool load_jpg(img_stream_t *st)
{
    void *pool = malloc(IMG_JPG_POOL_SZ);
    if (!pool) {
        snprintf(s_err, sizeof(s_err), "Out of memory (pool)");
        return false;
    }

    JDEC jdec;
    jpg_ctx_t jc;
    memset(&jc, 0, sizeof(jc));
    jc.st = st;

    JRESULT res = jd_prepare(&jdec, jpg_infunc, pool, IMG_JPG_POOL_SZ, &jc);
    if (res == JDR_FMT3 || res == JDR_MEM2) {
        free(pool);
        return load_jpg_progressive(st);
    }
    if (res != JDR_OK) {
        free(pool);
        if (res == JDR_MEM1) snprintf(s_err, sizeof(s_err), "JPEG memory error");
        else snprintf(s_err, sizeof(s_err), "Invalid JPEG (%d)", (int)res);
        return false;
    }

    s_orig_w = (int)jdec.width;
    s_orig_h = (int)jdec.height;

    uint8_t scale = 0;
    while (scale < 3 &&
           (((int)jdec.width >> scale) > IMG_MAX_DIM || ((int)jdec.height >> scale) > IMG_MAX_DIM)) {
        scale++;
    }
    int sw = (int)jdec.width >> scale;
    int sh = (int)jdec.height >> scale;
    if (sw < 1) sw = 1;
    if (sh < 1) sh = 1;

    int sub = 0;
    while ((sw >> sub) > IMG_MAX_DIM || (sh >> sub) > IMG_MAX_DIM) sub++;
    int dw = sw >> sub;
    int dh = sh >> sub;
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;

    s_px = (uint16_t *)malloc((size_t)dw * (size_t)dh * sizeof(uint16_t));
    if (!s_px) {
        free(pool);
        snprintf(s_err, sizeof(s_err), "Out of memory (%dx%d)", dw, dh);
        return false;
    }
    memset(s_px, 0, (size_t)dw * (size_t)dh * sizeof(uint16_t));

    jc.dst = s_px;
    jc.dst_w = dw;
    jc.dst_h = dh;
    jc.sub_shift = sub;

    res = jd_decomp(&jdec, jpg_outfunc, scale);
    free(pool);

    if (res != JDR_OK) {
        free_image();
        snprintf(s_err, sizeof(s_err), "JPEG decode err (%d)", (int)res);
        return false;
    }

    s_w = dw;
    s_h = dh;
    snprintf(s_fmt, sizeof(s_fmt), "JPG");
    return true;
}

/* ---- Streaming BMP Decoder (8/16/24/32-bit uncompressed) ---------------- */
static bool load_bmp(img_stream_t *st)
{
    uint8_t hdr[54];
    if (stream_read(st, hdr, 54) != 54 || hdr[0] != 'B' || hdr[1] != 'M') {
        snprintf(s_err, sizeof(s_err), "Invalid BMP header");
        return false;
    }

    uint32_t pix_off = rd_le32(hdr + 10);
    uint32_t dib_sz  = rd_le32(hdr + 14);
    int32_t  w_raw   = (int32_t)rd_le32(hdr + 18);
    int32_t  h_raw   = (int32_t)rd_le32(hdr + 22);
    uint16_t bpp     = rd_le16(hdr + 28);
    uint32_t comp    = rd_le32(hdr + 30);

    if (dib_sz < 40 || w_raw <= 0 || h_raw == 0 ||
        (bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) ||
        (comp != 0 && comp != 3)) {
        snprintf(s_err, sizeof(s_err), "Unsupported BMP (%ubpp c=%u)", (unsigned)bpp, (unsigned)comp);
        return false;
    }

    bool top_down = (h_raw < 0);
    int src_w = (int)w_raw;
    int src_h = top_down ? (int)(-h_raw) : (int)h_raw;
    if (src_w > 8192 || src_h > 8192) {
        snprintf(s_err, sizeof(s_err), "BMP too large");
        return false;
    }

    s_orig_w = src_w;
    s_orig_h = src_h;

    uint16_t *pal = NULL;
    if (bpp == 8) {
        uint32_t pal_off = 14 + dib_sz;
        uint32_t colors = (pix_off > pal_off) ? ((pix_off - pal_off) / 4u) : 256u;
        if (colors > 256u) colors = 256u;
        pal = (uint16_t *)calloc(256, sizeof(uint16_t));
        if (!pal) { snprintf(s_err, sizeof(s_err), "Out of memory"); return false; }
        stream_seek(st, pal_off);
        for (uint32_t i = 0; i < colors; i++) {
            uint8_t bgra[4];
            if (stream_read(st, bgra, 4) != 4) break;
            pal[i] = RGB(bgra[2], bgra[1], bgra[0]);
        }
    }

    bool is_565 = false;
    if (bpp == 16 && comp == 3) {
        uint8_t masks[12];
        stream_seek(st, 14 + 40);
        if (stream_read(st, masks, 12) == 12 && rd_le32(masks + 4) == 0x07E0u) {
            is_565 = true;
        }
    }

    int step = 1;
    while (((src_w + step - 1) / step) > IMG_MAX_DIM || ((src_h + step - 1) / step) > IMG_MAX_DIM) {
        step++;
    }
    int dw = (src_w + step - 1) / step;
    int dh = (src_h + step - 1) / step;
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;

    uint32_t row_stride = (((uint32_t)src_w * bpp + 31u) / 32u) * 4u;
    uint8_t *row_buf = (uint8_t *)malloc(row_stride);
    s_px = (uint16_t *)malloc((size_t)dw * (size_t)dh * sizeof(uint16_t));
    if (!row_buf || !s_px) {
        free(row_buf);
        free(pal);
        free_image();
        snprintf(s_err, sizeof(s_err), "Out of memory (%dx%d)", dw, dh);
        return false;
    }

    for (int dy = 0; dy < dh; dy++) {
        int sy = dy * step;
        if (sy >= src_h) sy = src_h - 1;
        int file_row = top_down ? sy : (src_h - 1 - sy);
        if (!stream_seek(st, pix_off + (uint32_t)file_row * row_stride) ||
            stream_read(st, row_buf, row_stride) != row_stride) {
            break;
        }
        uint16_t *out = s_px + (size_t)dy * (size_t)dw;
        for (int dx = 0; dx < dw; dx++) {
            int sx = dx * step;
            if (sx >= src_w) sx = src_w - 1;
            if (bpp == 24) {
                const uint8_t *p = row_buf + sx * 3;
                out[dx] = RGB(p[2], p[1], p[0]);
            } else if (bpp == 32) {
                const uint8_t *p = row_buf + sx * 4;
                out[dx] = RGB(p[2], p[1], p[0]);
            } else if (bpp == 16) {
                uint16_t v = rd_le16(row_buf + sx * 2);
                if (is_565) {
                    out[dx] = v;
                } else {
                    uint8_t r = (uint8_t)(((v >> 10) & 0x1F) << 3);
                    uint8_t g = (uint8_t)(((v >> 5)  & 0x1F) << 3);
                    uint8_t b = (uint8_t)((v         & 0x1F) << 3);
                    out[dx] = RGB(r, g, b);
                }
            } else {
                out[dx] = pal ? pal[row_buf[sx]] : 0;
            }
        }
    }

    free(row_buf);
    free(pal);
    s_w = dw;
    s_h = dh;
    snprintf(s_fmt, sizeof(s_fmt), "BMP");
    return true;
}

/* ---- Geometry & Zoom Calculations (Pure Integer Math) ------------------- */
static void get_logical_dims(int *lw, int *lh)
{
    if (s_rot90) { *lw = s_h; *lh = s_w; }
    else         { *lw = s_w; *lh = s_h; }
}

static int calc_fit_pct(void)
{
    int lw, lh;
    get_logical_dims(&lw, &lh);
    if (lw <= 0 || lh <= 0) return 100;
    int px = (LCD_WIDTH  * 100) / lw;
    int py = (LCD_HEIGHT * 100) / lh;
    int fp = (px < py) ? px : py;
    if (fp < 1) fp = 1;
    return fp;
}

static int active_zoom_pct(void)
{
    return (s_zoom_pct <= 0) ? calc_fit_pct() : s_zoom_pct;
}

static void clamp_pan(void)
{
    if (s_zoom_pct <= 0) {
        s_pan_x = 0;
        s_pan_y = 0;
        return;
    }
    int lw, lh;
    get_logical_dims(&lw, &lh);
    int z = active_zoom_pct();
    int disp_w = (lw * z) / 100;
    int disp_h = (lh * z) / 100;
    int max_px = (disp_w > LCD_WIDTH)  ? (disp_w - LCD_WIDTH)  : 0;
    int max_py = (disp_h > LCD_HEIGHT) ? (disp_h - LCD_HEIGHT) : 0;
    if (s_pan_x < 0) s_pan_x = 0;
    if (s_pan_y < 0) s_pan_y = 0;
    if (s_pan_x > max_px) s_pan_x = max_px;
    if (s_pan_y > max_py) s_pan_y = max_py;
}

static void load_current_file(const char *path)
{
    free_image();
    snprintf(s_cur_path, sizeof(s_cur_path), "%s", path ? path : "");
    s_zoom_pct  = 0;
    s_pan_x     = 0;
    s_pan_y     = 0;
    s_rot90     = (db_get_int("img.rot90", 0) != 0);
    s_show_hud  = false;

    if (!path || !path[0]) {
        snprintf(s_err, sizeof(s_err), "No image path");
        return;
    }

    img_stream_t st;
    if (!stream_open(&st, path)) {
        snprintf(s_err, sizeof(s_err), "Cannot open file");
        return;
    }
    s_file_sz = st.size;

    uint8_t magic[4] = { 0, 0, 0, 0 };
    stream_read(&st, magic, 4);
    stream_seek(&st, 0);

    if (magic[0] == 'B' && magic[1] == 'M') {
        load_bmp(&st);
    } else if (magic[0] == 0xFF && magic[1] == 0xD8) {
        load_jpg(&st);
    } else if (has_ext_ci(path, ".bmp")) {
        load_bmp(&st);
    } else if (has_ext_ci(path, ".jpg") || has_ext_ci(path, ".jpeg")) {
        load_jpg(&st);
    } else {
        snprintf(s_err, sizeof(s_err), "Unsupported image format");
    }
    stream_close(&st);
}

/* ---- Rendering (16.16 Fixed-Point Viewport Blit) ------------------------ */
static void img_draw(screen_t *s)
{
    (void)s;
    gfx_fill(0, 0, LCD_WIDTH, LCD_HEIGHT, 0x0000);

    if (!s_px || s_w <= 0 || s_h <= 0) {
        gfx_text_centered(LCD_HEIGHT / 2 - 14, base_name(s_cur_path), C_TEXT, FONT_SMALL, 1);
        gfx_text_centered(LCD_HEIGHT / 2 + 4, s_err[0] ? s_err : "No Image", C_ERR, FONT_SMALL, 1);
        gfx_text_centered(LCD_HEIGHT - 18, "LEFT/RIGHT: Browse  RSK: Back", C_DIM, FONT_SMALL, 1);
        return;
    }

    int lw, lh;
    get_logical_dims(&lw, &lh);
    int z = active_zoom_pct();
    int disp_w = (lw * z) / 100;
    int disp_h = (lh * z) / 100;
    if (disp_w < 1) disp_w = 1;
    if (disp_h < 1) disp_h = 1;

    clamp_pan();

    int dst_x0 = (disp_w < LCD_WIDTH)  ? ((LCD_WIDTH - disp_w) / 2)  : 0;
    int dst_y0 = (disp_h < LCD_HEIGHT) ? ((LCD_HEIGHT - disp_h) / 2) : 0;
    int draw_w = (disp_w < LCD_WIDTH)  ? disp_w : LCD_WIDTH;
    int draw_h = (disp_h < LCD_HEIGHT) ? disp_h : LCD_HEIGHT;

    uint32_t step_x = ((uint32_t)lw << 16) / (uint32_t)disp_w;
    uint32_t step_y = ((uint32_t)lh << 16) / (uint32_t)disp_h;
    if (step_x == 0) step_x = 1;
    if (step_y == 0) step_y = 1;

    uint32_t fy = (uint32_t)s_pan_y * step_y;
    for (int y = 0; y < draw_h; y++) {
        int ly = (int)(fy >> 16);
        if (ly >= lh) ly = lh - 1;
        uint16_t *fb_row = &lcd_fb[(size_t)(dst_y0 + y) * LCD_WIDTH + (size_t)dst_x0];
        uint32_t fx = (uint32_t)s_pan_x * step_x;

        if (!s_rot90) {
            const uint16_t *src_row = s_px + (size_t)ly * (size_t)s_w;
            for (int x = 0; x < draw_w; x++) {
                int lx = (int)(fx >> 16);
                if (lx >= s_w) lx = s_w - 1;
                fb_row[x] = src_row[lx];
                fx += step_x;
            }
        } else {
            /* 90 deg CW: logical (lx, ly) -> source (ly, s_h - 1 - lx) */
            int src_x = ly;
            if (src_x >= s_w) src_x = s_w - 1;
            for (int x = 0; x < draw_w; x++) {
                int lx = (int)(fx >> 16);
                int src_y = s_h - 1 - lx;
                if (src_y < 0) src_y = 0;
                if (src_y >= s_h) src_y = s_h - 1;
                fb_row[x] = s_px[(size_t)src_y * (size_t)s_w + (size_t)src_x];
                fx += step_x;
            }
        }
        fy += step_y;
    }

    if (s_show_hud) {
        char top_buf[64];
        if (s_sib_count > 1 && s_sib_idx >= 0) {
            snprintf(top_buf, sizeof(top_buf), "%d/%d %.36s",
                     s_sib_idx + 1, s_sib_count, base_name(s_cur_path));
        } else {
            snprintf(top_buf, sizeof(top_buf), "%.56s", base_name(s_cur_path));
        }
        gfx_shade(0, 0, LCD_WIDTH, 18, 0x0000, 185);
        gfx_text(4, 3, top_buf, C_TEXT, FONT_SMALL, 1, LCD_WIDTH - 8);

        char bot_buf[64];
        if (s_zoom_pct <= 0) {
            snprintf(bot_buf, sizeof(bot_buf), "FIT %dx%d %uB%s",
                     s_orig_w, s_orig_h, (unsigned)s_file_sz, s_rot90 ? " 90" : "");
        } else {
            snprintf(bot_buf, sizeof(bot_buf), "%d%% %dx%d %uB%s",
                     s_zoom_pct, s_orig_w, s_orig_h, (unsigned)s_file_sz, s_rot90 ? " 90" : "");
        }
        gfx_shade(0, LCD_HEIGHT - 32, LCD_WIDTH, 32, 0x0000, 185);
        gfx_text(4, LCD_HEIGHT - 29, bot_buf, C_ACCENT, FONT_SMALL, 1, LCD_WIDTH - 8);
        gfx_text(4, LCD_HEIGHT - 14, "OK:100% 1/3:-/+ *:Rot #:Info", C_DIM, FONT_SMALL, 1, LCD_WIDTH - 8);
    }
}

static void apply_zoom(int new_zoom_pct)
{
    int fit = calc_fit_pct();
    int lw, lh;
    get_logical_dims(&lw, &lh);
    int old_z = active_zoom_pct();
    int old_cx = s_pan_x + LCD_WIDTH / 2;
    int old_cy = s_pan_y + LCD_HEIGHT / 2;

    if (new_zoom_pct <= fit) {
        s_zoom_pct = 0;
        s_pan_x = 0;
        s_pan_y = 0;
    } else {
        if (new_zoom_pct > IMG_MAX_ZOOM_PCT) new_zoom_pct = IMG_MAX_ZOOM_PCT;
        s_zoom_pct = new_zoom_pct;
        if (old_z > 0) {
            int disp_w = (lw * s_zoom_pct) / 100;
            int disp_h = (lh * s_zoom_pct) / 100;
            int new_cx = (old_cx * s_zoom_pct) / old_z;
            int new_cy = (old_cy * s_zoom_pct) / old_z;
            s_pan_x = (disp_w > LCD_WIDTH)  ? (new_cx - LCD_WIDTH / 2)  : 0;
            s_pan_y = (disp_h > LCD_HEIGHT) ? (new_cy - LCD_HEIGHT / 2) : 0;
        }
        clamp_pan();
    }
    ui_redraw();
}

static void step_pan(uint8_t code)
{
    int step = 20;
    if (s_zoom_pct <= 0) return;
    if (code == KEY_UP    || code == KEY_2) s_pan_y -= step;
    else if (code == KEY_DOWN  || code == KEY_8) s_pan_y += step;
    else if (code == KEY_LEFT  || code == KEY_4) s_pan_x -= step;
    else if (code == KEY_RIGHT || code == KEY_6) s_pan_x += step;
    clamp_pan();
    ui_redraw();
}

static void switch_sibling(int dir)
{
    if (!s_sibs || s_sib_count <= 1) return;
    int idx = (s_sib_idx < 0) ? 0 : ((s_sib_idx + dir + s_sib_count) % s_sib_count);
    s_sib_idx = idx;
    char next_path[IMG_PATH_MAX + 68];
    snprintf(next_path, sizeof(next_path), "%s/%s",
             strcmp(s_cur_dir, "/") == 0 ? "" : s_cur_dir, s_sibs[idx].name);
    load_current_file(next_path);
    ui_redraw();
}

static void img_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) {
        if (ev->code == s_held_pan) s_held_pan = 0;
        return;
    }

    switch (ev->code) {
    case KEY_CENTER: {
        /* OK: toggle 100% zoom <-> Fit (or 150% if fit is already >= 100%) */
        if (s_zoom_pct <= 0) {
            int fit = calc_fit_pct();
            apply_zoom((fit < 100) ? 100 : (fit + 50));
        } else {
            apply_zoom(0);
        }
        break;
    }
    case KEY_1:
        /* 1: decrease zoom by 10% */
        if (s_zoom_pct > 0) apply_zoom(s_zoom_pct - 10);
        break;
    case KEY_3:
        /* 3: increase zoom by 10% */
        apply_zoom(active_zoom_pct() + 10);
        break;
    case KEY_UP:
    case KEY_DOWN:
    case KEY_2:
    case KEY_4:
    case KEY_6:
    case KEY_8:
        if (s_zoom_pct > 0) {
            s_held_pan = ev->code;
            step_pan(ev->code);
        }
        break;
    case KEY_LEFT:
        if (s_zoom_pct > 0) {
            s_held_pan = ev->code;
            step_pan(ev->code);
        } else {
            switch_sibling(-1);
        }
        break;
    case KEY_RIGHT:
        if (s_zoom_pct > 0) {
            s_held_pan = ev->code;
            step_pan(ev->code);
        } else {
            switch_sibling(+1);
        }
        break;
    case KEY_STAR:
        /* *: toggle 90 deg rotation and persist preference */
        s_rot90 = !s_rot90;
        db_set_int("img.rot90", s_rot90 ? 1 : 0);
        db_save_file(NULL);
        apply_zoom(0);
        break;
    case KEY_HASH:
    case KEY_LSOFT:
        /* #: toggle file info overlay */
        s_show_hud = !s_show_hud;
        ui_redraw();
        break;
    case KEY_RSOFT:
    case KEY_END:
        ui_pop();
        break;
    default:
        break;
    }
}

static void img_tick(screen_t *s)
{
    (void)s;
    if (s_held_pan) {
        step_pan(s_held_pan);
    }
}

static void img_leave(screen_t *s)
{
    (void)s;
    s_held_pan = 0;
    free_image();
    free_siblings();
}

static screen_t s_img_screen = {
    .title   = "Image Viewer",
    .left    = "Info",
    .center  = "Zoom",
    .right   = "Back",
    .draw    = img_draw,
    .key     = img_key,
    .tick    = img_tick,
    .leave   = img_leave,
    .tick_ms = 100
};

/* Reusable thumbnail decoder for Music Player album art */
bool veebha_img_load_thumb(const char *path, uint16_t *dst, int dst_w, int dst_h)
{
    if (!path || !dst || dst_w <= 0 || dst_h <= 0) return false;
    uint16_t *saved_px = s_px;
    int saved_w = s_w, saved_h = s_h, saved_ow = s_orig_w, saved_oh = s_orig_h;
    uint32_t saved_sz = s_file_sz;
    char saved_fmt[8];
    memcpy(saved_fmt, s_fmt, sizeof(saved_fmt));

    s_px = NULL;
    s_w = s_h = s_orig_w = s_orig_h = 0;
    img_stream_t st;
    bool ok = false;
    if (stream_open(&st, path)) {
        uint8_t magic[4] = { 0, 0, 0, 0 };
        stream_read(&st, magic, 4);
        stream_seek(&st, 0);
        if (magic[0] == 'B' && magic[1] == 'M') ok = load_bmp(&st);
        else if (magic[0] == 0xFF && magic[1] == 0xD8) ok = load_jpg(&st);
        stream_close(&st);
    }
    if (ok && s_px && s_w > 0 && s_h > 0) {
        for (int y = 0; y < dst_h; y++) {
            int sy = (y * s_h) / dst_h;
            for (int x = 0; x < dst_w; x++) {
                int sx = (x * s_w) / dst_w;
                dst[y * dst_w + x] = s_px[sy * s_w + sx];
            }
        }
    }
    free(s_px);
    s_px = saved_px;
    s_w = saved_w; s_h = saved_h;
    s_orig_w = saved_ow; s_orig_h = saved_oh;
    s_file_sz = saved_sz;
    memcpy(s_fmt, saved_fmt, sizeof(s_fmt));
    return ok;
}

void veebha_app_img_open_file(const char *path)
{
    scan_siblings(path);
    load_current_file(path);
    ui_push(&s_img_screen);
    ui_screen_mode(&s_img_screen, UI_MODE_FULL | UI_MODE_RAW_KEYS | UI_MODE_AWAKE);
}

void veebha_app_img_open(void)
{
    static const char *const dirs[] = { "/DCIM", "/Pictures", "/received", "/", "/tmp" };
    char found[IMG_PATH_MAX] = { 0 };

    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]) && !found[0]; i++) {
#if BOARD_HAS_FATFS
        DIR dir;
        FILINFO fno;
        veebha_sd_ensure_mounted();
        if (f_opendir(&dir, dirs[i]) == FR_OK) {
            while (f_readdir(&dir, &fno) == FR_OK && fno.fname[0]) {
                if ((fno.fattrib & AM_DIR) || !is_supported_image(fno.fname)) continue;
                snprintf(found, sizeof(found), "%.128s/%.120s",
                         strcmp(dirs[i], "/") == 0 ? "" : dirs[i], fno.fname);
                break;
            }
            f_closedir(&dir);
        }
#else
        DIR *dp = opendir(dirs[i]);
        if (dp) {
            struct dirent *de;
            while ((de = readdir(dp)) != NULL) {
                if (de->d_name[0] == '.' || !is_supported_image(de->d_name)) continue;
                snprintf(found, sizeof(found), "%.128s/%.120s",
                         strcmp(dirs[i], "/") == 0 ? "" : dirs[i], de->d_name);
                break;
            }
            closedir(dp);
        }
#endif
    }

    if (found[0]) {
        veebha_app_img_open_file(found);
    } else {
        ui_message("Image Viewer", "No .jpg or .bmp images found!\nPut photos in /DCIM, /Pictures,\nor open from Files app.");
    }
}
