/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * JioPhone F320B Hardware Abstraction Layer: Display Driver (Linux Kernel)
 *
 * SPDX-License-Identifier: MIT
 */

#define _GNU_SOURCE
#include "sdk/hal/hal_display.h"
#include "drivers/hal_display.h"
#include "boards/jio_f320b/drivers/hal_display_jio.h"
#include "boards/board_config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <linux/fb.h>
#include <poll.h>

#define BUFFER_ROWS (CONFIG_DISP_VER_RES / 10) /* 32 rows */
#define BUFFER_PIXELS (CONFIG_DISP_HOR_RES * BUFFER_ROWS)
#define BUFFER_SIZE_BYTES (BUFFER_PIXELS * sizeof(lv_color16_t))

#define WS_PORT 9090
#define MAX_WS_CLIENTS 8

static lv_display_t *s_disp = NULL;

/* 240x320 16-bit RGB565 Framebuffer */
static uint16_t s_framebuffer[CONFIG_DISP_HOR_RES * CONFIG_DISP_VER_RES];
/* 240x320 32-bit RGBA shadow buffer for streaming */
static uint32_t s_rgba_buffer[CONFIG_DISP_HOR_RES * CONFIG_DISP_VER_RES];

static uint8_t s_buf1[BUFFER_SIZE_BYTES];
static uint8_t s_buf2[BUFFER_SIZE_BYTES];

static int s_fb_fd = -1;
static uint16_t *s_fb_mmap = NULL;

/* WebSocket Server for Live Display Output */
static int s_ws_server_fd = -1;
static int s_ws_clients[MAX_WS_CLIENTS] = { -1, -1, -1, -1, -1, -1, -1, -1 };
static pthread_mutex_t s_ws_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_t s_ws_thread;
static volatile bool s_ws_running = false;

/* Convert RGB565 to RGBA32 */
static inline void rgb565_to_rgba32(const uint16_t *src, uint32_t *dst, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        uint16_t p = src[i];
        uint8_t r = (p >> 11) & 0x1F;
        uint8_t g = (p >> 5) & 0x3F;
        uint8_t b = p & 0x1F;
        r = (r * 527 + 23) >> 6;
        g = (g * 259 + 33) >> 6;
        b = (b * 527 + 23) >> 6;
        dst[i] = ((uint32_t)r) | (((uint32_t)g) << 8) | (((uint32_t)b) << 16) | (0xFF000000U);
    }
}

/* Base64 encode for WebSocket handshake */
static const char b64_table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void base64_encode(const unsigned char *in, size_t len, char *out)
{
    for (size_t i = 0; i < len; i += 3) {
        uint32_t val = (in[i] << 16) | ((i + 1 < len ? in[i + 1] : 0) << 8) | (i + 2 < len ? in[i + 2] : 0);
        *out++ = b64_table[(val >> 18) & 0x3F];
        *out++ = b64_table[(val >> 12) & 0x3F];
        *out++ = (i + 1 < len) ? b64_table[(val >> 6) & 0x3F] : '=';
        *out++ = (i + 2 < len) ? b64_table[val & 0x3F] : '=';
    }
    *out = '\0';
}

/* SHA1 for WebSocket accept key */
#define SHA1_ROL(val, bits) (((val) << (bits)) | ((val) >> (32 - (bits))))

static void sha1_transform(uint32_t state[5], const uint8_t buffer[64])
{
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
    uint32_t w[80];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)buffer[i*4] << 24) | ((uint32_t)buffer[i*4+1] << 16) |
               ((uint32_t)buffer[i*4+2] << 8) | ((uint32_t)buffer[i*4+3]);
    }
    for (int i = 16; i < 80; i++) {
        w[i] = SHA1_ROL(w[i-3] ^ w[i-8] ^ w[i-14] ^ w[i-16], 1);
    }
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) { f = (b & c) | ((~b) & d); k = 0x5A827999; }
        else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
        else { f = b ^ c ^ d; k = 0xCA62C1D6; }
        uint32_t temp = SHA1_ROL(a, 5) + f + e + k + w[i];
        e = d; d = c; c = SHA1_ROL(b, 30); b = a; a = temp;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d; state[4] += e;
}

static void sha1(const uint8_t *data, size_t len, uint8_t digest[20])
{
    uint32_t state[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    uint64_t total_bits = (uint64_t)len * 8;
    size_t i = 0;
    while (len >= 64) {
        sha1_transform(state, data + i);
        i += 64; len -= 64;
    }
    uint8_t block[64] = {0};
    memcpy(block, data + i, len);
    block[len] = 0x80;
    if (len >= 56) {
        sha1_transform(state, block);
        memset(block, 0, 64);
    }
    for (int j = 0; j < 8; j++) {
        block[56 + j] = (uint8_t)(total_bits >> ((7 - j) * 8));
    }
    sha1_transform(state, block);
    for (int j = 0; j < 5; j++) {
        digest[j*4] = (uint8_t)(state[j] >> 24);
        digest[j*4+1] = (uint8_t)(state[j] >> 16);
        digest[j*4+2] = (uint8_t)(state[j] >> 8);
        digest[j*4+3] = (uint8_t)(state[j]);
    }
}

static bool send_all(int fd, const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    while (len > 0) {
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n <= 0) {
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
                struct pollfd pfd = { .fd = fd, .events = POLLOUT };
                int pr = poll(&pfd, 1, 1000);
                if (pr > 0) continue;
                if (pr == 0) {
                    /* Socket busy; don't disconnect client, just drop remaining frame bytes */
                    return true;
                }
            }
            return false;
        }
        p += (size_t)n;
        len -= (size_t)n;
    }
    return true;
}

static bool ws_handshake(int client_fd)
{
    char buf[2048];
    ssize_t n = recv(client_fd, buf, sizeof(buf) - 1, 0);
    if (n <= 0) return false;
    buf[n] = '\0';
    printf("[HAL_DISP_JIO] Handshake received (%zd bytes):\n%s\n", n, buf);

    char *key_start = strcasestr(buf, "Sec-WebSocket-Key:");
    if (!key_start) {
        printf("[HAL_DISP_JIO] Handshake failed: Sec-WebSocket-Key not found\n");
        return false;
    }
    key_start += strlen("Sec-WebSocket-Key:");
    while (*key_start == ' ' || *key_start == '\t') key_start++;
    char *key_end = strstr(key_start, "\r\n");
    if (!key_end) key_end = strstr(key_start, "\n");
    if (!key_end) return false;

    char key[64] = {0};
    size_t key_len = (size_t)(key_end - key_start);
    while (key_len > 0 && (key_start[key_len-1] == ' ' || key_start[key_len-1] == '\r')) key_len--;
    if (key_len >= sizeof(key)) return false;
    memcpy(key, key_start, key_len);
    key[key_len] = '\0';

    char combined[128];
    snprintf(combined, sizeof(combined), "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", key);

    uint8_t hash[20];
    sha1((const uint8_t *)combined, strlen(combined), hash);

    char accept_key[64];
    base64_encode(hash, 20, accept_key);

    char response[256];
    int rlen = snprintf(response, sizeof(response),
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Accept: %s\r\n\r\n", accept_key);

    bool ok = send_all(client_fd, response, (size_t)rlen);
    if (ok) {
        printf("[HAL_DISP_JIO] Handshake response sent successfully (Accept: %s)\n", accept_key);
    } else {
        printf("[HAL_DISP_JIO] Handshake response send failed!\n");
    }
    return ok;
}

static bool ws_send_binary(int client_fd, const void *data, size_t len)
{
    /* Check if socket buffer is ready to accept data without dropping the client */
    struct pollfd pfd = { .fd = client_fd, .events = POLLOUT };
    int pr = poll(&pfd, 1, 100);
    if (pr == 0) {
        /* Socket output buffer is busy; skip this frame cleanly without disconnecting */
        return true;
    }
    if (pr < 0) {
        if (errno == EINTR) return true;
        return false;
    }

    uint8_t header[10];
    header[0] = 0x82; /* FIN + Binary Frame */
    size_t header_len = 0;

    if (len < 126) {
        header[1] = (uint8_t)len;
        header_len = 2;
    } else if (len <= 65535) {
        header[1] = 126;
        header[2] = (uint8_t)((len >> 8) & 0xFF);
        header[3] = (uint8_t)(len & 0xFF);
        header_len = 4;
    } else {
        header[1] = 127;
        uint64_t len64 = (uint64_t)len;
        for (int i = 0; i < 8; i++) {
            header[2 + i] = (uint8_t)((len64 >> ((7 - i) * 8)) & 0xFF);
        }
        header_len = 10;
    }

    if (!send_all(client_fd, header, header_len)) return false;
    return send_all(client_fd, data, len);
}

/* Background listener for WebSocket screen clients */
static void *ws_server_thread_func(void *arg)
{
    (void)arg;
    while (s_ws_running) {
        struct sockaddr_in client_addr;
        socklen_t client_len = sizeof(client_addr);
        int new_fd = accept(s_ws_server_fd, (struct sockaddr *)&client_addr, &client_len);
        if (new_fd < 0) {
            usleep(10000);
            continue;
        }

        struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
        setsockopt(new_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        if (ws_handshake(new_fd)) {
            fcntl(new_fd, F_SETFL, O_NONBLOCK);
            int sndbuf = 512 * 1024;
            setsockopt(new_fd, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));
            pthread_mutex_lock(&s_ws_mutex);
            int slot = -1;
            for (int i = 0; i < MAX_WS_CLIENTS; i++) {
                if (s_ws_clients[i] < 0) {
                    slot = i;
                    break;
                }
            }
            if (slot < 0) {
                /* If all slots are full, evict slot 0 */
                close(s_ws_clients[0]);
                s_ws_clients[0] = -1;
                slot = 0;
            }
            s_ws_clients[slot] = new_fd;
            printf("[HAL_DISP_JIO] Display client connected in slot %d!\n", slot);
            /* Send initial frame immediately */
            rgb565_to_rgba32(s_framebuffer, s_rgba_buffer, CONFIG_DISP_HOR_RES * CONFIG_DISP_VER_RES);
            ws_send_binary(new_fd, s_rgba_buffer, CONFIG_DISP_HOR_RES * CONFIG_DISP_VER_RES * sizeof(uint32_t));
            pthread_mutex_unlock(&s_ws_mutex);
        } else {
            close(new_fd);
        }
    }
    return NULL;
}

static void broadcast_frame(void)
{
    rgb565_to_rgba32(s_framebuffer, s_rgba_buffer, CONFIG_DISP_HOR_RES * CONFIG_DISP_VER_RES);

    pthread_mutex_lock(&s_ws_mutex);
    for (int i = 0; i < MAX_WS_CLIENTS; i++) {
        if (s_ws_clients[i] >= 0) {
            if (!ws_send_binary(s_ws_clients[i], s_rgba_buffer, CONFIG_DISP_HOR_RES * CONFIG_DISP_VER_RES * sizeof(uint32_t))) {
                close(s_ws_clients[i]);
                s_ws_clients[i] = -1;
            }
        }
    }
    pthread_mutex_unlock(&s_ws_mutex);
}

void hal_display_poll_ws_keys(void)
{
    pthread_mutex_lock(&s_ws_mutex);
    for (int i = 0; i < MAX_WS_CLIENTS; i++) {
        if (s_ws_clients[i] < 0) continue;

        uint8_t ws_buf[1024];
        ssize_t r = recv(s_ws_clients[i], ws_buf, sizeof(ws_buf) - 1, MSG_DONTWAIT);
        if (r > 0) {
            size_t offset = 0;
            while (offset + 2 <= (size_t)r) {
                uint8_t b0 = ws_buf[offset];
                uint8_t b1 = ws_buf[offset + 1];
                uint8_t opcode = b0 & 0x0F;

                if (opcode == 0x08) { /* WebSocket Close Frame */
                    close(s_ws_clients[i]);
                    s_ws_clients[i] = -1;
                    break;
                }

                bool is_masked = (b1 & 0x80) != 0;
                size_t plen = b1 & 0x7F;
                size_t hdr_len = 2;

                if (plen == 126) {
                    if (offset + 4 > (size_t)r) break;
                    plen = ((size_t)ws_buf[offset + 2] << 8) | ws_buf[offset + 3];
                    hdr_len = 4;
                } else if (plen == 127) {
                    break;
                }

                uint8_t mask[4] = {0};
                if (is_masked) {
                    if (offset + hdr_len + 4 > (size_t)r) break;
                    memcpy(mask, &ws_buf[offset + hdr_len], 4);
                    hdr_len += 4;
                }

                if (offset + hdr_len + plen > (size_t)r) {
                    break;
                }

                uint8_t *payload = &ws_buf[offset + hdr_len];
                if (is_masked) {
                    for (size_t j = 0; j < plen; j++) {
                        payload[j] ^= mask[j % 4];
                    }
                }

                if (opcode == 0x01) { /* Text frame */
                    char json_str[256];
                    size_t copy_len = plen < (sizeof(json_str) - 1) ? plen : (sizeof(json_str) - 1);
                    memcpy(json_str, payload, copy_len);
                    json_str[copy_len] = '\0';

                    char *k_ptr = strstr(json_str, "\"k\":");
                    char *p_ptr = strstr(json_str, "\"p\":");
                    if (k_ptr && p_ptr) {
                        int code = atoi(k_ptr + 4);
                        int pressed = atoi(p_ptr + 4);
                        printf("[HAL_INPUT_WS] Key received: code=%d, pressed=%d\n", code, pressed);
                        hal_input_handle_raw_key((uint16_t)code, pressed != 0);
                    }
                }

                offset += hdr_len + plen;
            }
        } else if (r == 0) {
            printf("[HAL_DISP_JIO] Display client in slot %d disconnected (recv=0)\n", i);
            close(s_ws_clients[i]);
            s_ws_clients[i] = -1;
        } else if (r < 0) {
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                printf("[HAL_DISP_JIO] Client in slot %d error (errno=%d: %s)\n",
                       i, errno, strerror(errno));
                close(s_ws_clients[i]);
                s_ws_clients[i] = -1;
            }
        }
    }
    pthread_mutex_unlock(&s_ws_mutex);
}

static void jio_display_flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
    if (px_map) {
        int32_t w = lv_area_get_width(area);
        int32_t h = lv_area_get_height(area);
        const uint16_t *src = (const uint16_t *)px_map;

        printf("[HAL_DISP_JIO] Flush area: (%d,%d)-(%d,%d) [%dx%d] last=%d\n",
               area->x1, area->y1, area->x2, area->y2, w, h, lv_display_flush_is_last(disp));

        for (int32_t y = 0; y < h; y++) {
            int32_t dst_y = area->y1 + y;
            if (dst_y >= 0 && dst_y < CONFIG_DISP_VER_RES) {
                int32_t dst_x = area->x1;
                if (dst_x >= 0 && (dst_x + w) <= CONFIG_DISP_HOR_RES) {
                    memcpy(&s_framebuffer[dst_y * CONFIG_DISP_HOR_RES + dst_x],
                           &src[y * w],
                           w * sizeof(uint16_t));
                }
            }
        }

        if (lv_display_flush_is_last(disp)) {
            /* 1. Flush to Linux Framebuffer if available */
            if (s_fb_mmap) {
                memcpy(s_fb_mmap, s_framebuffer, sizeof(s_framebuffer));
            }
            /* 2. Broadcast to Live Screen Clients */
            broadcast_frame();
        }
    }

    lv_display_flush_ready(disp);
}

bool hal_display_init(void)
{
    printf("[HAL_DISP_JIO] Initializing JioPhone F320B Display Driver (240x320 RGB565)...\n");

    memset(s_framebuffer, 0, sizeof(s_framebuffer));
    for (int i = 0; i < MAX_WS_CLIENTS; i++) s_ws_clients[i] = -1;

    /* 1. Attempt Linux Framebuffer detection (/dev/graphics/fb0 or /dev/fb0) */
    const char *fb_nodes[] = { "/dev/graphics/fb0", "/dev/fb0", NULL };
    for (int i = 0; fb_nodes[i]; i++) {
        int fd = open(fb_nodes[i], O_RDWR);
        if (fd >= 0) {
            struct fb_var_screeninfo vinfo;
            if (ioctl(fd, FBIOGET_VSCREENINFO, &vinfo) == 0) {
                printf("[HAL_DISP_JIO] Found Linux FB device %s (%ux%u, %ubpp)\n",
                       fb_nodes[i], vinfo.xres, vinfo.yres, vinfo.bits_per_pixel);
                s_fb_fd = fd;
                break;
            }
            close(fd);
        }
    }

    /* 2. Start WebSocket Display Streaming Server on Port 9090 */
    s_ws_server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (s_ws_server_fd >= 0) {
        int opt = 1;
        setsockopt(s_ws_server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

        struct sockaddr_in server_addr;
        memset(&server_addr, 0, sizeof(server_addr));
        server_addr.sin_family = AF_INET;
        server_addr.sin_addr.s_addr = htonl(INADDR_ANY);
        server_addr.sin_port = htons(WS_PORT);

        if (bind(s_ws_server_fd, (struct sockaddr *)&server_addr, sizeof(server_addr)) == 0) {
            if (listen(s_ws_server_fd, 8) == 0) {
                printf("[HAL_DISP_JIO] Display Stream server listening on port %d.\n", WS_PORT);
                s_ws_running = true;
                pthread_create(&s_ws_thread, NULL, ws_server_thread_func, NULL);
            }
        } else {
            fprintf(stderr, "[HAL_DISP_JIO] Note: Port %d bind: %s (will continue)\n", WS_PORT, strerror(errno));
        }
    }

    /* 3. Initialize LVGL Display Driver */
    s_disp = lv_display_create(CONFIG_DISP_HOR_RES, CONFIG_DISP_VER_RES);
    if (!s_disp) {
        fprintf(stderr, "[HAL_DISP_JIO] lv_display_create failed!\n");
        return false;
    }

    lv_display_set_color_format(s_disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(s_disp, jio_display_flush_cb);
    lv_display_set_buffers(s_disp, s_buf1, s_buf2, sizeof(s_buf1), LV_DISPLAY_RENDER_MODE_PARTIAL);

    printf("[HAL_DISP_JIO] Display initialized successfully!\n");
    return true;
}

void hal_display_deinit(void)
{
    s_ws_running = false;
    if (s_ws_server_fd >= 0) {
        close(s_ws_server_fd);
        s_ws_server_fd = -1;
    }
    for (int i = 0; i < MAX_WS_CLIENTS; i++) {
        if (s_ws_clients[i] >= 0) {
            close(s_ws_clients[i]);
            s_ws_clients[i] = -1;
        }
    }
    if (s_fb_fd >= 0) {
        close(s_fb_fd);
        s_fb_fd = -1;
    }
}

void hal_display_set_rotation(hal_disp_rot_t rot)
{
    if (!s_disp) return;
    switch (rot) {
    case HAL_DISP_ROT_90:
        lv_display_set_rotation(s_disp, LV_DISPLAY_ROTATION_90);
        break;
    case HAL_DISP_ROT_180:
        lv_display_set_rotation(s_disp, LV_DISPLAY_ROTATION_180);
        break;
    case HAL_DISP_ROT_270:
        lv_display_set_rotation(s_disp, LV_DISPLAY_ROTATION_270);
        break;
    case HAL_DISP_ROT_0:
    default:
        lv_display_set_rotation(s_disp, LV_DISPLAY_ROTATION_0);
        break;
    }
}

uint16_t hal_display_get_hor_res(void)
{
    return CONFIG_DISP_HOR_RES;
}

uint16_t hal_display_get_ver_res(void)
{
    return CONFIG_DISP_VER_RES;
}

lv_display_t * hal_display_get_lv_display(void)
{
    return s_disp;
}

void hal_display_set_backlight(uint8_t brightness_pct)
{
    (void)brightness_pct;
}
