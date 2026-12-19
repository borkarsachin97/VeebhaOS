/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Native Camera Application & Live Viewfinder
 * 1:1 Pixel Mapping (176x160 Viewport, 0% Scaling Distortion)
 * Integer YUYV Depacketizer & Direct RGB565 Blit Engine
 * LED Flashlight Torch Control & Shutter Snapshot Capture
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_ui.h"
#include "veebha_icons.h"
#include <stdio.h>
#include <string.h>

#if BOARD_HAS_FATFS
#include "ff.h"
extern bool veebha_sd_ensure_mounted(void);
#else
#include <sys/stat.h>
#endif

#if BOARD_HAS_HAL_CAMERA
#include "hal_camera.h"
#include "cam_bf30a2.h"
#if BOARD_HAS_HAL_TORCH
#include "hal_torch.h"
#endif
#if BOARD_HAS_HAL_TIMER
#include "timer.h"
#endif
#define HAS_HW_CAMERA 1
#else
#define HAS_HW_CAMERA 0
#endif

#define CAM_VIEWPORT_X      0
#define CAM_VIEWPORT_Y      24
#define CAM_VIEWPORT_W      ((LCD_WIDTH <= 240) ? LCD_WIDTH : 240)
#define CAM_VIEWPORT_H      (((LCD_HEIGHT - 60) <= 160) ? (LCD_HEIGHT - 60) : 160)

#define SENSOR_RAW_LINES    160
#define SENSOR_LINE_BYTES   640
#define SENSOR_BUF_SIZE     (SENSOR_RAW_LINES * SENSOR_LINE_BYTES) // 102,400 bytes

#define SENSOR_ACTIVE_X_OFFSET  26  // 26 dummy/OB pixels before active scene in BF30A2 SPI packet
#define CROP_X_OFFSET           ((240 - CAM_VIEWPORT_W) / 2)
#define CROP_BYTE_OFFSET        ((SENSOR_ACTIVE_X_OFFSET + CROP_X_OFFSET) * 2)

/* Viewfinder State */
static bool     s_cam_initialized = false;
static bool     s_torch_active    = false;
static bool     s_snapshot_mode   = false;
static int      s_flash_effect    = 0;
static uint32_t s_frame_count     = 0;
static uint32_t s_fps             = 0;
static uint32_t s_last_fps_ms     = 0;
static uint32_t s_snap_time_ms    = 0;

/* Framebuffers */
#if HAS_HW_CAMERA
static uint8_t  s_raw_buffer[SENSOR_BUF_SIZE] __attribute__((aligned(16)));
#endif
static uint16_t s_viewfinder_fb[CAM_VIEWPORT_W * CAM_VIEWPORT_H] __attribute__((aligned(16)));

static screen_t s_camera_screen;

/* ---- Fast Integer YUV422 to RGB565 Conversion (Zero Floats) ------------- */

static inline uint16_t yuv_to_rgb565(int y, int d, int e)
{
    int r = y + ((359 * e) >> 8);
    int g = y - ((88 * d + 183 * e) >> 8);
    int b = y + ((454 * d) >> 8);

    if ((unsigned)r > 255) r = (r < 0) ? 0 : 255;
    if ((unsigned)g > 255) g = (g < 0) ? 0 : 255;
    if ((unsigned)b > 255) b = (b < 0) ? 0 : 255;

    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

#if HAS_HW_CAMERA
/*
 * Robust SPI Depacketizer:
 * Searches for BF30A2 Line Start markers (0xFFFFFF02 <line_num>),
 * extracts center 176 columns (352 bytes) from 480 payload bytes,
 * and converts to RGB565 into s_viewfinder_fb at the exact line row.
 * Eliminates line-sync shifts, padding overshoots, and right-edge green lines.
 */
static void depacketize_and_convert(const uint8_t *raw, uint32_t raw_size)
{
    uint32_t pos = 0;
    while (pos + 86 + 416 <= raw_size) {
        // Fast search for Line Start sync marker: 0xFF 0xFF 0xFF 0x02
        if (raw[pos] == 0xFF && raw[pos + 1] == 0xFF &&
            raw[pos + 2] == 0xFF && raw[pos + 3] == 0x02) {

            uint16_t ln_raw = ((uint16_t)raw[pos + 4] << 8) | raw[pos + 5];
            int line_idx = ln_raw >> 1; // Odd sensor lines sub-sampled: 1->0, 3->1, ... 319->159

            // Verify Data Header at pos + 80: 0xFF 0xFF 0xFF 0x40 0x01 0xE0
            const uint8_t *dh = raw + pos + 80;
            if (dh[0] == 0xFF && dh[1] == 0xFF && dh[2] == 0xFF &&
                dh[3] == 0x40 && dh[4] == 0x01 && dh[5] == 0xE0) {

                if (line_idx < CAM_VIEWPORT_H) {
                    const uint8_t *payload = dh + 6;
                    // Center-crop 176 pixels from 240-pixel active scene (skipping 26 dummy + 32 crop = 58 px / 116 bytes)
                    // Reading bytes 116..467 (well inside 532 pixel bytes, never reaching 0x00 padding at 532)
                    const uint8_t *crop_src = payload + CROP_BYTE_OFFSET;
                    uint16_t *dst = s_viewfinder_fb + line_idx * CAM_VIEWPORT_W;

                    for (int col = 0; col < CAM_VIEWPORT_W; col += 2) {
                        int y0 = crop_src[0];
                        int u  = crop_src[1];
                        int y1 = crop_src[2];
                        int v  = crop_src[3];
                        crop_src += 4;

                        int d = u - 128;
                        int e = v - 128;

                        dst[col]     = yuv_to_rgb565(y0, d, e);
                        dst[col + 1] = yuv_to_rgb565(y1, d, e);
                    }
                }
            }
            pos += 640; // Step to expected next line boundary
        } else {
            pos++;
        }
    }
}
#else
/* Simulator synthetic viewfinder card */
static void generate_sim_viewfinder(void)
{
    static int s_sim_phase = 0;
    s_sim_phase = (s_sim_phase + 2) % 360;

    for (int y = 0; y < CAM_VIEWPORT_H; y++) {
        uint16_t *dst = s_viewfinder_fb + y * CAM_VIEWPORT_W;
        for (int x = 0; x < CAM_VIEWPORT_W; x++) {
            int grid_x = (x + s_sim_phase) / 16;
            int grid_y = y / 16;
            uint16_t c = ((grid_x ^ grid_y) & 1) ? 0x2124 : 0x18E3;
            dst[x] = c;
        }
    }
}
#endif

/* ---- Screen Lifecycle Callbacks ----------------------------------------- */

static void camera_enter(screen_t *s)
{
    (void)s;
    s_snapshot_mode   = false;
    s_flash_effect    = 0;
    s_frame_count     = 0;
    s_fps             = 0;
    s_snap_time_ms    = 0;
    s_last_fps_ms     = 0;

#if HAS_HW_CAMERA
    s_cam_initialized = bf30a2_stream_start(s_raw_buffer, sizeof(s_raw_buffer));
#else
    s_cam_initialized = true;
#endif

    s_camera_screen.left   = s_torch_active ? "Torch:ON" : "Torch";
    s_camera_screen.center = "[Snap]";
    s_camera_screen.right  = "Back";

#if !HAS_HW_CAMERA
    generate_sim_viewfinder();
#endif
}

static void camera_leave(screen_t *s)
{
    (void)s;
#if HAS_HW_CAMERA
    if (s_cam_initialized) {
        bf30a2_stream_stop();
        s_cam_initialized = false;
    }
    if (s_torch_active) {
        hal_TorchSet(FALSE);
        s_torch_active = false;
    }
#endif
}

static void camera_tick(screen_t *s)
{
    (void)s;
    if (s_snapshot_mode) {
        return; // Frame is frozen in snapshot mode
    }

#if HAS_HW_CAMERA
    if (s_cam_initialized) {
        if (bf30a2_stream_poll_frame(s_raw_buffer, sizeof(s_raw_buffer))) {
            depacketize_and_convert(s_raw_buffer, sizeof(s_raw_buffer));
            s_frame_count++;
            ui_redraw();
        }
    }
#else
    generate_sim_viewfinder();
    s_frame_count++;
    ui_redraw();
#endif

    // Update live FPS calculation every 1000 ms
    uint32_t now = 0;
#if HAS_HW_CAMERA
    now = timer_get_ms();
#else
    static uint32_t s_sim_now = 0;
    s_sim_now += 16;
    now = s_sim_now;
#endif

    if (s_last_fps_ms == 0) {
        s_last_fps_ms = now;
    } else if ((now - s_last_fps_ms) >= 1000) {
        s_fps = s_frame_count;
        s_frame_count = 0;
        s_last_fps_ms = now;
        ui_redraw();
    }
}

static void draw_focus_reticle(int cx, int cy, int size, uint16_t color)
{
    int half = size / 2;
    int len  = 6;

    int x0 = cx - half;
    int x1 = cx + half;
    int y0 = cy - half;
    int y1 = cy + half;

    // Top-left
    gfx_fill(x0, y0, len, 1, color);
    gfx_fill(x0, y0, 1, len, color);

    // Top-right
    gfx_fill(x1 - len + 1, y0, len, 1, color);
    gfx_fill(x1, y0, 1, len, color);

    // Bottom-left
    gfx_fill(x0, y1, len, 1, color);
    gfx_fill(x0, y1 - len + 1, 1, len, color);

    // Bottom-right
    gfx_fill(x1 - len + 1, y1, len, 1, color);
    gfx_fill(x1, y1 - len + 1, 1, len, color);

    // Subtle center cross-dot
    gfx_fill(cx, cy, 1, 1, color);
}

static void camera_draw(screen_t *s)
{
    (void)s;

    // 1. Shutter Flash Effect (flash white when snap is taken)
    if (s_flash_effect > 0) {
        gfx_fill(CAM_VIEWPORT_X, CAM_VIEWPORT_Y, CAM_VIEWPORT_W, CAM_VIEWPORT_H, 0xFFFF);
        s_flash_effect--;
        return;
    }

    // 2. Blit 1:1 Live Viewfinder (176x160)
    gfx_blit(CAM_VIEWPORT_X, CAM_VIEWPORT_Y, CAM_VIEWPORT_W, CAM_VIEWPORT_H, s_viewfinder_fb);

    // 3. Focus Reticle in Viewport Center
    int cx = CAM_VIEWPORT_W / 2;
    int cy = CAM_VIEWPORT_Y + (CAM_VIEWPORT_H / 2);
    draw_focus_reticle(cx, cy, 32, s_snapshot_mode ? C_OK : 0x07E0);

    // 4. Viewfinder Live Status HUD (placed cleanly below header)
    int hud_y = CAM_VIEWPORT_Y + 6;
    if (!s_snapshot_mode) {
        // Green status dot + "LIVE" + FPS
        gfx_round(6, hud_y + 1, 6, 6, 3, 0x07E0);
        char hud_buf[32];
        if (s_fps > 0) {
            snprintf(hud_buf, sizeof(hud_buf), "LIVE %u FPS", (unsigned)s_fps);
        } else {
            snprintf(hud_buf, sizeof(hud_buf), "LIVE");
        }
        gfx_text(16, hud_y, hud_buf, C_TEXT, FONT_SMALL, 1, 0);
    } else {
        // Amber dot + "SNAP SAVED"
        gfx_round(6, hud_y + 1, 6, 6, 3, C_ACCENT);
        gfx_text(16, hud_y, "SNAP SAVED", C_TEXT, FONT_SMALL, 1, 0);
    }

    // 1:1 Resolution Tag in bottom right of viewport
    gfx_text(CAM_VIEWPORT_W - 56, CAM_VIEWPORT_Y + CAM_VIEWPORT_H - 12, "176x160", C_DIM, FONT_SMALL, 1, 0);

    // 5. Toast Notification for Snapshot Save
    uint32_t now = 0;
#if HAS_HW_CAMERA
    now = timer_get_ms();
#endif
    if (s_snapshot_mode && (now - s_snap_time_ms) < 2000) {
        int tw = 120;
        int th = 22;
        int tx = (LCD_WIDTH - tw) / 2;
        int ty = CAM_VIEWPORT_Y + 20;
        gfx_round(tx, ty, tw, th, UI_RADIUS, C_CARD);
        gfx_text_centered(ty + 5, "PHOTO CAPTURED", C_OK, FONT_SMALL, 1);
    }
}

static char     s_last_saved_path[64];
static uint16_t s_snap_seq = 1;

static bool camera_save_bmp(const uint16_t *fb, int w, int h)
{
    uint32_t row_bytes = ((uint32_t)w * 3u + 3u) & ~3u;
    uint32_t file_size = 54u + row_bytes * (uint32_t)h;
    uint8_t hdr[54] = {
        'B', 'M',
        (uint8_t)(file_size & 0xFF), (uint8_t)((file_size >> 8) & 0xFF),
        (uint8_t)((file_size >> 16) & 0xFF), (uint8_t)((file_size >> 24) & 0xFF),
        0, 0, 0, 0, 54, 0, 0, 0,
        40, 0, 0, 0,
        (uint8_t)(w & 0xFF), (uint8_t)((w >> 8) & 0xFF), 0, 0,
        (uint8_t)(h & 0xFF), (uint8_t)((h >> 8) & 0xFF), 0, 0,
        1, 0, 24, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
    };
    uint8_t row_buf[240 * 3 + 4];
    if (row_bytes > sizeof(row_buf)) return false;

#if BOARD_HAS_FATFS
    veebha_sd_ensure_mounted();
    f_mkdir("/Photos");
    FIL fp;
    char path[64];
    while (s_snap_seq < 9999) {
        snprintf(path, sizeof(path), "/Photos/cam_%04u.bmp", (unsigned)s_snap_seq++);
        if (f_open(&fp, path, FA_READ) == FR_OK) { f_close(&fp); continue; }
        break;
    }
    if (f_open(&fp, path, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) return false;
    UINT bw = 0;
    f_write(&fp, hdr, 54, &bw);
    for (int y = h - 1; y >= 0; y--) {
        const uint16_t *src = fb + (size_t)y * (size_t)w;
        for (int x = 0; x < w; x++) {
            uint16_t p = src[x];
            uint8_t r = (uint8_t)(((p >> 11) & 0x1F) << 3);
            uint8_t g = (uint8_t)(((p >> 5)  & 0x3F) << 2);
            uint8_t b = (uint8_t)((p         & 0x1F) << 3);
            row_buf[x * 3 + 0] = b;
            row_buf[x * 3 + 1] = g;
            row_buf[x * 3 + 2] = r;
        }
        for (uint32_t pad = (uint32_t)w * 3u; pad < row_bytes; pad++) row_buf[pad] = 0;
        f_write(&fp, row_buf, (UINT)row_bytes, &bw);
    }
    f_close(&fp);
    snprintf(s_last_saved_path, sizeof(s_last_saved_path), "%s", path);
    return true;
#else
    mkdir("/tmp/veebha_photos", 0755);
    char path[64];
    snprintf(path, sizeof(path), "/tmp/veebha_photos/cam_%04u.bmp", (unsigned)s_snap_seq++);
    FILE *fp = fopen(path, "wb");
    if (!fp) return false;
    fwrite(hdr, 1, 54, fp);
    for (int y = h - 1; y >= 0; y--) {
        const uint16_t *src = fb + (size_t)y * (size_t)w;
        for (int x = 0; x < w; x++) {
            uint16_t p = src[x];
            row_buf[x * 3 + 0] = (uint8_t)((p & 0x1F) << 3);
            row_buf[x * 3 + 1] = (uint8_t)(((p >> 5) & 0x3F) << 2);
            row_buf[x * 3 + 2] = (uint8_t)(((p >> 11) & 0x1F) << 3);
        }
        for (uint32_t pad = (uint32_t)w * 3u; pad < row_bytes; pad++) row_buf[pad] = 0;
        fwrite(row_buf, 1, row_bytes, fp);
    }
    fclose(fp);
    snprintf(s_last_saved_path, sizeof(s_last_saved_path), "%s", path);
    return true;
#endif
}

static void camera_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (ev->code == KEY_CENTER || ev->code == KEY_5) {
        // Shutter Snapshot Trigger
        if (!s_snapshot_mode) {
            s_snapshot_mode = true;
            s_flash_effect  = 1; // Trigger 1-frame white flash
            (void)camera_save_bmp(s_viewfinder_fb, CAM_VIEWPORT_W, CAM_VIEWPORT_H);
#if HAS_HW_CAMERA
            s_snap_time_ms  = timer_get_ms();
#endif
            s_camera_screen.center = "Resume";
        } else {
            // Resume live viewfinder
            s_snapshot_mode = false;
            s_camera_screen.center = "[Snap]";
        }
        ui_redraw();
    } else if (ev->code == KEY_LSOFT || ev->code == KEY_STAR) {
        // Toggle Flashlight LED Torch
        s_torch_active = !s_torch_active;
#if HAS_HW_CAMERA
        hal_TorchSet(s_torch_active ? TRUE : FALSE);
#endif
        s_camera_screen.left = s_torch_active ? "Torch:ON" : "Torch";
        ui_redraw();
    } else if (ev->code == KEY_RSOFT || ev->code == KEY_END) {
        // Exit Camera Application
        ui_pop();
    }
}

static screen_t s_camera_screen = {
    .title  = "Camera",
    .left   = "Torch [OFF]",
    .center = "[Snap]",
    .right  = "Back",
    .enter  = camera_enter,
    .leave  = camera_leave,
    .draw   = camera_draw,
    .key    = camera_key,
    .tick   = camera_tick,
    .tick_ms = 16, // 60 Hz responsive UI poll rate
};

void veebha_app_camera_open(void)
{
    ui_push(&s_camera_screen);
}
