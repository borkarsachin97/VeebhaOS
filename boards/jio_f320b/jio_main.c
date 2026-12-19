/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Board Entrypoint: Reliance JioPhone F320B (Linux Kernel, v2.0 Direct RGB565)
 * Presents g_veebha_framebuffer to /dev/graphics/fb0 (or /dev/fb0),
 * polls matrix_keypad + qpnp_pon evdev nodes, and hosts TCP Agent Shell :2323.
 *
 * SPDX-License-Identifier: MIT
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <linux/fb.h>
#include <time.h>

#include "boards/board_config.h"
#include "sdk/include/veebha_hal.h"
#include "sdk/include/veebha_version.h"
#include "sdk/ui/include/veebha_ui.h"
#include "sdk/ui/include/veebha_shell.h"

extern screen_t *veebha_home_get_screen(void);

static volatile sig_atomic_t s_running = 1;
static int       s_fb_fd      = -1;
static uint16_t *s_fb_mmap    = NULL;
static size_t    s_fb_map_len = 0;
static struct fb_var_screeninfo s_fb_vinfo;

static int s_keypad_fd = -1;
static int s_pon_fd    = -1;
static int s_listen_fd = -1;
static int s_client_fd = -1;

static void sigint_handler(int sig)
{
    (void)sig;
    s_running = 0;
}

static uint8_t map_jio_evdev_key(uint16_t code)
{
    switch (code) {
    case 103: return KEY_UP;
    case 108: return KEY_DOWN;
    case 105: return KEY_LEFT;
    case 106: return KEY_RIGHT;
    case 352:
    case 28:  return KEY_CENTER;
    case 139:
    case 228:
    case 183: return KEY_LSOFT;
    case 158:
    case 229:
    case 184:
    case 14:  return KEY_RSOFT;
    case 231:
    case 169: return KEY_DIAL;
    case 116: return KEY_END;
    case 2:   return KEY_1;
    case 3:   return KEY_2;
    case 4:   return KEY_3;
    case 5:   return KEY_4;
    case 6:   return KEY_5;
    case 7:   return KEY_6;
    case 8:   return KEY_7;
    case 9:   return KEY_8;
    case 10:  return KEY_9;
    case 11:  return KEY_0;
    case 522: return KEY_STAR;
    case 523: return KEY_HASH;
    default:  return 0;
    }
}

static bool jio_read_sysfs_str(const char *path, char *out, size_t n)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    ssize_t r = read(fd, out, n - 1);
    close(fd);
    if (r <= 0) return false;
    out[r] = '\0';
    return true;
}

static int jio_read_sysfs_int(const char *path, int fallback)
{
    char buf[32];
    if (!jio_read_sysfs_str(path, buf, sizeof(buf))) return fallback;
    return atoi(buf);
}

void jio_set_backlight(int level_0_255)
{
    if (level_0_255 < 0) level_0_255 = 0;
    if (level_0_255 > 255) level_0_255 = 255;
    static const char *const bl_paths[] = {
        "/sys/class/leds/lcd-backlight/brightness",
        "/sys/class/backlight/lcd-backlight/brightness",
        NULL
    };
    char buf[16];
    int n = snprintf(buf, sizeof(buf), "%d\n", level_0_255);
    for (int i = 0; bl_paths[i]; i++) {
        int fd = open(bl_paths[i], O_WRONLY);
        if (fd >= 0) {
            ssize_t w = write(fd, buf, (size_t)n);
            (void)w;
            close(fd);
            return;
        }
    }
}

void veebha_hal_get_status(veebha_status_info_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    time_t raw = time(NULL);
    struct tm *info = localtime(&raw);
    if (info) {
        out->hour = (uint8_t)info->tm_hour;
        out->min  = (uint8_t)info->tm_min;
        out->has_time = true;
    } else {
        out->hour = 12;
        out->min  = 0;
    }
    int cap = jio_read_sysfs_int("/sys/class/power_supply/battery/capacity", 85);
    if (cap < 0) cap = 0;
    if (cap > 100) cap = 100;
    out->battery_pct = (uint8_t)cap;

    char st[32] = {0};
    if (jio_read_sysfs_str("/sys/class/power_supply/battery/status", st, sizeof(st))) {
        out->charging = (strncmp(st, "Charging", 8) == 0);
    }
    out->sd_mounted = (access("/sdcard", F_OK) == 0 || access("/mnt/sdcard", F_OK) == 0);
    out->usb_conn = out->charging;
}

static void jio_fb_init(void)
{
    const char *fb_nodes[] = { "/dev/graphics/fb0", "/dev/fb0", NULL };
    for (int i = 0; fb_nodes[i]; i++) {
        int fd = open(fb_nodes[i], O_RDWR);
        if (fd < 0) continue;

        struct fb_fix_screeninfo finfo;
        if (ioctl(fd, FBIOGET_VSCREENINFO, &s_fb_vinfo) == 0 &&
            ioctl(fd, FBIOGET_FSCREENINFO, &finfo) == 0 &&
            finfo.smem_len > 0) {
            void *p = mmap(NULL, finfo.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            if (p != MAP_FAILED) {
                s_fb_fd = fd;
                s_fb_mmap = (uint16_t *)p;
                s_fb_map_len = finfo.smem_len;
                printf("[JIO_FB] Mapped %s (%ux%u, %ubpp)\n",
                       fb_nodes[i], s_fb_vinfo.xres, s_fb_vinfo.yres, s_fb_vinfo.bits_per_pixel);
                return;
            }
        }
        close(fd);
    }
    printf("[JIO_FB] Headless mode (no writable Linux fb0 mapped)\n");
}

static void jio_fb_present(void)
{
    if (!s_fb_mmap) return;
    if (s_fb_vinfo.bits_per_pixel == 16 && s_fb_vinfo.xres >= (uint32_t)LCD_WIDTH &&
        s_fb_vinfo.yres >= (uint32_t)LCD_HEIGHT) {
        if (s_fb_vinfo.xres == (uint32_t)LCD_WIDTH) {
            memcpy(s_fb_mmap, lcd_fb, sizeof(lcd_fb));
        } else {
            for (int y = 0; y < LCD_HEIGHT; y++) {
                memcpy(s_fb_mmap + (size_t)y * s_fb_vinfo.xres,
                       lcd_fb + (size_t)y * LCD_WIDTH,
                       (size_t)LCD_WIDTH * sizeof(uint16_t));
            }
        }
    }
}

extern int jio_evdev_read_key(int fd, uint16_t *code, int32_t *val);

static void jio_evdev_poll(uint32_t now_ms)
{
    int fds[2] = { s_keypad_fd, s_pon_fd };
    uint16_t code = 0;
    int32_t  val  = 0;
    for (int i = 0; i < 2; i++) {
        while (jio_evdev_read_key(fds[i], &code, &val)) {
            uint8_t k = map_jio_evdev_key(code);
            if (k) {
                key_event_t kev = { .code = k, .down = (uint8_t)(val != 0), .time = now_ms };
                ui_handle_key(&kev);
            }
        }
    }
}

static void jio_tcp_out(const uint8_t *buf, size_t len, void *ctx)
{
    int fd = *(int *)ctx;
    if (fd < 0 || len == 0) return;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, buf + sent, len - sent, MSG_NOSIGNAL);
        if (n <= 0) break;
        sent += (size_t)n;
    }
}

static void jio_shell_init_tcp(uint16_t port)
{
    s_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (s_listen_fd < 0) return;
    int opt = 1;
    setsockopt(s_listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    fcntl(s_listen_fd, F_SETFL, fcntl(s_listen_fd, F_GETFL, 0) | O_NONBLOCK);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);

    if (bind(s_listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 ||
        listen(s_listen_fd, 2) < 0) {
        close(s_listen_fd);
        s_listen_fd = -1;
        return;
    }
    printf("[JIO] Agent Debug Shell listening on TCP :%u\n", port);
}

static void jio_shell_poll_tcp(void)
{
    if (s_listen_fd < 0) return;
    if (s_client_fd < 0) {
        struct sockaddr_in cli;
        socklen_t clen = sizeof(cli);
        int fd = accept(s_listen_fd, (struct sockaddr *)&cli, &clen);
        if (fd >= 0) {
            fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
            s_client_fd = fd;
        }
    }
    if (s_client_fd >= 0) {
        uint8_t rx[128];
        ssize_t n = recv(s_client_fd, rx, sizeof(rx), 0);
        if (n > 0) {
            for (ssize_t i = 0; i < n; i++) {
                veebha_shell_feed_byte(rx[i], jio_tcp_out, &s_client_fd);
            }
        } else if (n == 0) {
            close(s_client_fd);
            s_client_fd = -1;
        }
    }
}

int main(int argc, char **argv)
{
    bool self_test = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--test") == 0) self_test = true;
    }

    signal(SIGINT, sigint_handler);
    signal(SIGTERM, sigint_handler);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGHUP, SIG_IGN);

    printf("========================================================\n");
    printf("  VeebhaOS v%s - %s\n", VEEBHA_OS_VERSION, CONFIG_BOARD_NAME);
    printf("  Display: %dx%d RGB565 | Kernel: Linux ARMv7\n", LCD_WIDTH, LCD_HEIGHT);
    printf("========================================================\n");

    veebha_shell_init();
    ui_push(veebha_home_get_screen());

    if (self_test) {
        ui_run_frame();
        key_event_t ev = { .code = KEY_CENTER, .down = 1, .time = 100 };
        ui_handle_key(&ev);
        ui_run_frame();
        printf("[JIO] Headless v2 UI smoke test passed (%dx%d)\n", LCD_WIDTH, LCD_HEIGHT);
        return 0;
    }

    jio_fb_init();
    s_keypad_fd = open("/dev/input/event1", O_RDONLY | O_NONBLOCK);
    s_pon_fd    = open("/dev/input/event0", O_RDONLY | O_NONBLOCK);
    jio_shell_init_tcp(2323);

    while (s_running) {
        uint32_t now_ms = veebha_hal_uptime_ms();
        jio_evdev_poll(now_ms);
        jio_shell_poll_tcp();
        if (ui_need_frame(now_ms)) {
            ui_run_frame();
            jio_fb_present();
        }
        usleep(16000);
    }

    if (s_client_fd >= 0) close(s_client_fd);
    if (s_listen_fd >= 0) close(s_listen_fd);
    if (s_keypad_fd >= 0) close(s_keypad_fd);
    if (s_pon_fd >= 0) close(s_pon_fd);
    if (s_fb_mmap && s_fb_mmap != MAP_FAILED) munmap(s_fb_mmap, s_fb_map_len);
    if (s_fb_fd >= 0) close(s_fb_fd);
    return 0;
}
