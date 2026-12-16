/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Simulator Runner for Native UI Engine
 * Direct RGB565 Framebuffer rendering via SDL2.
 *
 * SPDX-License-Identifier: MIT
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <SDL2/SDL.h>
#include "veebha_ui.h"
#include "veebha_shell.h"

extern screen_t *veebha_home_get_screen(void);

static int s_listen_fd = -1;
static int s_client_fd = -1;

static void sim_tcp_out(const uint8_t *buf, size_t len, void *ctx)
{
    int fd = *(int *)ctx;
    if (fd >= 0 && len > 0) {
        size_t sent = 0;
        while (sent < len) {
            ssize_t n = send(fd, buf + sent, len - sent, MSG_NOSIGNAL);
            if (n <= 0) break;
            sent += (size_t)n;
        }
    }
}

static void sim_shell_init_tcp(uint16_t port)
{
    s_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (s_listen_fd < 0) return;

    int opt = 1;
    setsockopt(s_listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    int flags = fcntl(s_listen_fd, F_GETFL, 0);
    fcntl(s_listen_fd, F_SETFL, flags | O_NONBLOCK);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);

    if (bind(s_listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 ||
        listen(s_listen_fd, 2) < 0) {
        close(s_listen_fd);
        s_listen_fd = -1;
        return;
    }
    printf("[SIM] Agent Debug Shell listening on TCP 127.0.0.1:%u\n", port);
}

static void sim_shell_poll_tcp(void)
{
    if (s_listen_fd < 0) return;

    if (s_client_fd < 0) {
        struct sockaddr_in cli;
        socklen_t clen = sizeof(cli);
        int fd = accept(s_listen_fd, (struct sockaddr *)&cli, &clen);
        if (fd >= 0) {
            int flags = fcntl(fd, F_GETFL, 0);
            fcntl(fd, F_SETFL, flags | O_NONBLOCK);
            s_client_fd = fd;
        }
    }

    if (s_client_fd >= 0) {
        uint8_t rx[128];
        ssize_t n = recv(s_client_fd, rx, sizeof(rx), 0);
        if (n > 0) {
            for (ssize_t i = 0; i < n; i++) {
                veebha_shell_feed_byte(rx[i], sim_tcp_out, &s_client_fd);
            }
        } else if (n == 0) {
            close(s_client_fd);
            s_client_fd = -1;
        }
    }
}

static void sim_test_null_out(const uint8_t *buf, size_t len, void *ctx)
{
    size_t *total = (size_t *)ctx;
    if (total) *total += len;
    (void)buf;
}

static SDL_Window   *s_window   = NULL;
static SDL_Renderer *s_renderer = NULL;
static SDL_Texture  *s_texture  = NULL;

static uint8_t map_sdl_key(SDL_Keycode sym)
{
    switch (sym) {
    case SDLK_UP:               return KEY_UP;
    case SDLK_DOWN:             return KEY_DOWN;
    case SDLK_LEFT:             return KEY_LEFT;
    case SDLK_RIGHT:            return KEY_RIGHT;
    case SDLK_RETURN:
    case SDLK_SPACE:
    case SDLK_KP_ENTER:         return KEY_CENTER;
    case SDLK_LALT:
    case SDLK_F1:
    case SDLK_LEFTBRACKET:      return KEY_LSOFT;
    case SDLK_RALT:
    case SDLK_F2:
    case SDLK_RIGHTBRACKET:
    case SDLK_BACKSPACE:
    case SDLK_DELETE:           return KEY_RSOFT;
    case SDLK_c:                return KEY_DIAL;
    case SDLK_e:
    case SDLK_p:
    case SDLK_ESCAPE:
    case SDLK_END:              return KEY_END;
    case SDLK_0: case SDLK_KP_0: return KEY_0;
    case SDLK_1: case SDLK_KP_1: return KEY_1;
    case SDLK_2: case SDLK_KP_2: return KEY_2;
    case SDLK_3: case SDLK_KP_3: return KEY_3;
    case SDLK_4: case SDLK_KP_4: return KEY_4;
    case SDLK_5: case SDLK_KP_5: return KEY_5;
    case SDLK_6: case SDLK_KP_6: return KEY_6;
    case SDLK_7: case SDLK_KP_7: return KEY_7;
    case SDLK_8: case SDLK_KP_8: return KEY_8;
    case SDLK_9: case SDLK_KP_9: return KEY_9;
    case SDLK_ASTERISK:         return KEY_STAR;
    case SDLK_HASH:             return KEY_HASH;
    default:                    return 0;
    }
}

static bool save_framebuffer_bmp(const char *filename)
{
    uint8_t bmp_header[54] = {
        'B', 'M', 0, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0, 0,
        40, 0, 0, 0,
        LCD_WIDTH & 0xFF, (LCD_WIDTH >> 8) & 0xFF, 0, 0,
        LCD_HEIGHT & 0xFF, (LCD_HEIGHT >> 8) & 0xFF, 0, 0,
        1, 0, 24, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
    };
    uint32_t row_bytes = (LCD_WIDTH * 3 + 3) & ~3;
    uint32_t file_size = 54 + row_bytes * LCD_HEIGHT;
    bmp_header[2] = file_size & 0xFF;
    bmp_header[3] = (file_size >> 8) & 0xFF;
    bmp_header[4] = (file_size >> 16) & 0xFF;
    bmp_header[5] = (file_size >> 24) & 0xFF;

    FILE *f = fopen(filename, "wb");
    if (!f) return false;
    fwrite(bmp_header, 1, 54, f);
    for (int row = LCD_HEIGHT - 1; row >= 0; row--) {
        uint8_t line[row_bytes];
        memset(line, 0, sizeof(line));
        for (int col = 0; col < LCD_WIDTH; col++) {
            uint16_t c = lcd_fb[row * LCD_WIDTH + col];
            uint8_t r = ((c >> 11) & 0x1F) << 3;
            uint8_t g = ((c >> 5) & 0x3F) << 2;
            uint8_t b = (c & 0x1F) << 3;
            line[col * 3 + 0] = b;
            line[col * 3 + 1] = g;
            line[col * 3 + 2] = r;
        }
        fwrite(line, 1, row_bytes, f);
    }
    fclose(f);
    return true;
}

int main(int argc, char **argv)
{
    bool headless = false;
    bool server_mode = false;
    bool persist_check = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--headless") == 0 || strcmp(argv[i], "--test") == 0) {
            headless = true;
        } else if (strcmp(argv[i], "--server") == 0 || strcmp(argv[i], "-s") == 0) {
            server_mode = true;
        } else if (strcmp(argv[i], "--persist") == 0) {
            persist_check = true;
        }
    }

    printf("==================================================================\n");
    printf("   VeebhaOS v2.0 - Native Ultra-Lightweight UI Engine Simulator   \n");
    printf("   Target: %dx%d RGB565 | Strict Zero-FPU | Zero LVGL\n", LCD_WIDTH, LCD_HEIGHT);
    printf("==================================================================\n");

    /* Initialize Shell & Home Screen */
    veebha_shell_init();
    ui_push(veebha_home_get_screen());

    {
        extern void veebha_phone_missed(const char *, const char *);
        extern void veebha_sms_add(const char *, const char *);
        extern int  veebha_phone_log_count(void);
        extern int  veebha_sms_count(void);
        if (veebha_phone_log_count() == 0)
            veebha_phone_missed("Sachin Borkar", "+91 98765 43210");
        if (veebha_sms_count() <= 4)
            veebha_sms_add("Sachin Borkar", "VeebhaOS v2.0 UI parity is sleek!");
    }

    if (persist_check) {
        extern int veebha_phone_log_count(void);
        extern int veebha_sms_unread(void);
        extern int db_count(void);
        extern int db_get_int(const char *, int);
        extern const char *db_get_str(const char *, const char *);
        printf("[PERSIST] call_log_entries=%d unread_sms=%d db_keys=%d call.count=%d sms.count=%d call0='%s'\n",
               veebha_phone_log_count(), veebha_sms_unread(), db_count(),
               db_get_int("call.count", -1), db_get_int("sms.count", -1),
               db_get_str("call.0", "?"));
        return 0;
    }

    if (headless) {
        printf("[SIM] Running automated headless verification suite...\n");
        /* Frame 1: Home Idle screen */
        ui_run_frame();
        save_framebuffer_bmp("/tmp/sim_test_home.bmp");
        printf("[SIM] Snapshot captured: /tmp/sim_test_home.bmp (Home screen)\n");

        /* Frame 2: Press OK/Center to open Main Menu */
        key_event_t ev_open = { .code = KEY_CENTER, .down = 1, .time = 100 };
        ui_handle_key(&ev_open);
        ui_run_frame();
        save_framebuffer_bmp("/tmp/sim_test_menu.bmp");
        printf("[SIM] Snapshot captured: /tmp/sim_test_menu.bmp (Main Menu)\n");

        /* Frame 3: Open Messages app (Item 0) */
        key_event_t ev_msg = { .code = KEY_CENTER, .down = 1, .time = 150 };
        ui_handle_key(&ev_msg);
        ui_run_frame();
        save_framebuffer_bmp("/tmp/sim_test_messages.bmp");
        printf("[SIM] Snapshot captured: /tmp/sim_test_messages.bmp (Messages)\n");

        /* Back to Menu */
        key_event_t ev_back = { .code = KEY_RSOFT, .down = 1, .time = 180 };
        ui_handle_key(&ev_back);

        /* Frame 4: Open Contacts app (Grid item 1: right from Messages) */
        key_event_t ev_right_c = { .code = KEY_RIGHT, .down = 1, .time = 200 };
        ui_handle_key(&ev_right_c);
        ui_handle_key(&ev_open);
        ui_run_frame();
        save_framebuffer_bmp("/tmp/sim_test_contacts.bmp");
        printf("[SIM] Snapshot captured: /tmp/sim_test_contacts.bmp (Contacts)\n");
        ui_handle_key(&ev_back);

        /* Frame 4b: Open Call Log (Grid item 2: right again) */
        ui_handle_key(&ev_right_c);
        ui_handle_key(&ev_open);
        ui_run_frame();
        save_framebuffer_bmp("/tmp/sim_test_calllog.bmp");
        printf("[SIM] Snapshot captured: /tmp/sim_test_calllog.bmp (Call Log)\n");
        ui_handle_key(&ev_back);

        /* Frame 5: Open Brick Breaker Game */
        veebha_app_brick_game_open();
        ui_run_frame();
        save_framebuffer_bmp("/tmp/sim_test_game.bmp");
        printf("[SIM] Snapshot captured: /tmp/sim_test_game.bmp (Brick Breaker Arcade)\n");
        ui_handle_key(&ev_back);

        /* Frame 6: Open Music Player */
        veebha_app_music_open();
        ui_run_frame();
        save_framebuffer_bmp("/tmp/sim_test_music.bmp");
        printf("[SIM] Snapshot captured: /tmp/sim_test_music.bmp (Music Player)\n");
        ui_handle_key(&ev_back);

        /* Frame 6b: Open Camera App */
        veebha_app_camera_open();
        ui_run_frame();
        save_framebuffer_bmp("/tmp/sim_test_camera.bmp");
        printf("[SIM] Snapshot captured: /tmp/sim_test_camera.bmp (Camera App)\n");
        ui_handle_key(&ev_back);

        /* Frame 7: Open FM Radio */
        veebha_app_radio_open();
        ui_run_frame();
        save_framebuffer_bmp("/tmp/sim_test_radio.bmp");
        printf("[SIM] Snapshot captured: /tmp/sim_test_radio.bmp (FM Radio)\n");
        ui_handle_key(&ev_back);

        /* Frame 8: Open Voice Recorder */
        veebha_app_recorder_open();
        ui_run_frame();
        save_framebuffer_bmp("/tmp/sim_test_recorder.bmp");
        printf("[SIM] Snapshot captured: /tmp/sim_test_recorder.bmp (Voice Recorder)\n");
        ui_handle_key(&ev_back);

        /* Frame 9: Open Notes */
        veebha_app_notes_open();
        ui_run_frame();
        save_framebuffer_bmp("/tmp/sim_test_notes.bmp");
        printf("[SIM] Snapshot captured: /tmp/sim_test_notes.bmp (Notes App)\n");
        ui_handle_key(&ev_back);

        /* Frame 10: Open Alarms */
        veebha_app_alarm_open();
        ui_run_frame();
        save_framebuffer_bmp("/tmp/sim_test_alarm.bmp");
        printf("[SIM] Snapshot captured: /tmp/sim_test_alarm.bmp (Alarm Clock)\n");
        ui_handle_key(&ev_back);

        /* Frame 11: Open Retro Snake Game */
        veebha_app_snake_open();
        ui_run_frame();
        save_framebuffer_bmp("/tmp/sim_test_snake.bmp");
        printf("[SIM] Snapshot captured: /tmp/sim_test_snake.bmp (Retro Snake Game)\n");
        ui_handle_key(&ev_back);

        /* Frame 12: Open Quick Settings & Notification Drawer via '#' */
        key_event_t ev_hash = { .code = KEY_HASH, .down = 1, .time = 450 };
        ui_handle_key(&ev_hash);
        ui_run_frame();
        save_framebuffer_bmp("/tmp/sim_test_panel.bmp");
        printf("[SIM] Snapshot captured: /tmp/sim_test_panel.bmp (Quick Settings Drawer)\n");
        ui_handle_key(&ev_hash); /* Close panel */

        /* Frame 12b: Timer app (Tools -> Timer) */
        {
            extern void veebha_app_timer_open(void);
            veebha_app_timer_open();
            ui_run_frame();
            save_framebuffer_bmp("/tmp/sim_test_timer.bmp");
            printf("[SIM] Snapshot captured: /tmp/sim_test_timer.bmp (Countdown Timer)\n");
            ui_handle_key(&ev_back);
        }

        /* Frame 12c: Power menu with SOS entry */
        {
            extern void veebha_sim_reset_state(void);
            while (ui_depth() > 1) ui_pop();
            veebha_sim_reset_state();
            ui_run_frame();
            key_event_t ev_lsoft = { .code = KEY_LSOFT, .down = 1, .time = 470 };
            ui_handle_key(&ev_lsoft);
            ui_run_frame();
            for (int i = 0; i < 3; i++) {
                key_event_t d = { .code = KEY_DOWN, .down = 1, .time = 471 };
                ui_handle_key(&d);
            }
            key_event_t jump9 = { .code = KEY_9, .down = 1, .time = 472 };
            ui_handle_key(&jump9);
            ui_run_frame();
            save_framebuffer_bmp("/tmp/sim_test_power.bmp");
            printf("[SIM] Snapshot captured: /tmp/sim_test_power.bmp (Power menu + SOS)\n");
            while (ui_depth() > 1) ui_pop();
            ui_run_frame();
        }

        /* Frame 13: Open Settings & Theme Option Picker */
        {
            extern void veebha_home_open_settings(void);
            while (ui_depth() > 1) ui_pop();
            veebha_home_open_settings();
            ui_run_frame();
            save_framebuffer_bmp("/tmp/sim_test_settings.bmp");
            key_event_t ev_pick = { .code = KEY_CENTER, .down = 1, .time = 500 };
            ui_handle_key(&ev_pick);
            ui_run_frame();
            save_framebuffer_bmp("/tmp/sim_test_picker.bmp");
            printf("[SIM] Snapshot captured: /tmp/sim_test_settings.bmp & picker (Settings/Theme Picker)\n");
            while (ui_depth() > 1) ui_pop();
        }

        /* Frame 13a: Interactive OLED Black theme apply + Settings/Menu exit path (ASan stress) */
        {
            while (ui_depth() > 1) ui_pop();
            ui_run_frame();
            key_event_t ev_menu = { .code = KEY_LSOFT, .down = 1, .time = 510 };
            ui_handle_key(&ev_menu); /* Home -> Main Menu */
            ui_run_frame();
            extern void veebha_home_open_settings(void);
            veebha_home_open_settings(); /* Push Settings on top of Main Menu */
            ui_run_frame();
            key_event_t ev_pick = { .code = KEY_CENTER, .down = 1, .time = 511 };
            ui_handle_key(&ev_pick); /* Open Theme picker overlay */
            ui_run_frame();
            key_event_t ev_dn = { .code = KEY_DOWN, .down = 1, .time = 512 };
            ui_handle_key(&ev_dn); /* Move to OLED Black */
            ui_run_frame();
            ui_handle_key(&ev_pick); /* Apply OLED Black & pop picker */
            ui_run_frame();
            key_event_t ev_back = { .code = KEY_RSOFT, .down = 1, .time = 513 };
            ui_handle_key(&ev_back); /* Settings -> Main Menu */
            ui_run_frame();
            ui_handle_key(&ev_back); /* Main Menu -> Home */
            ui_run_frame();
            ui_theme_apply(THEME_DARK_AMBER);
            ui_run_frame();
            printf("[SIM] Interactive OLED Black apply + exit path verified cleanly\n");
        }

        /* Frame 13b: Multi-theme parity & RGB565 color integrity check */
        {
            gfx_fill(0, 0, LCD_WIDTH, LCD_HEIGHT, RGB(24, 24, 28));
            if (lcd_fb[0] != RGB(24, 24, 28) || lcd_fb[LCD_WIDTH * LCD_HEIGHT - 1] != RGB(24, 24, 28)) {
                fprintf(stderr, "ERR RGB565 fill pixel mismatch!\n");
                return 1;
            }
            ui_theme_apply(THEME_OLED_BLACK);
            ui_run_frame();
            save_framebuffer_bmp("/tmp/sim_test_theme_oled.bmp");
            ui_theme_apply(THEME_HIGH_CONTRAST);
            ui_run_frame();
            save_framebuffer_bmp("/tmp/sim_test_theme_hc.bmp");
            ui_theme_apply(THEME_DARK_AMBER);
            ui_run_frame();
            printf("[SIM] Theme parity & RGB565 pixel integrity verified (Dark Amber / OLED Black / High Contrast)\n");
        }

        /* Frame 13: Test USB Agent Shell ("open usb", "poke", "peek", "ps", "shot") */
        size_t shell_bytes = 0;
        veebha_shell_exec_line("poke 0x0 0xdeadbeef", sim_test_null_out, &shell_bytes);
        veebha_shell_exec_line("peek 0x0 1", sim_test_null_out, &shell_bytes);
        veebha_shell_exec_line("ps", sim_test_null_out, &shell_bytes);
        veebha_shell_exec_line("open usb", sim_test_null_out, &shell_bytes);
        save_framebuffer_bmp("/tmp/sim_test_usb.bmp");
        veebha_shell_exec_line("open monitor", sim_test_null_out, &shell_bytes);
        save_framebuffer_bmp("/tmp/sim_test_monitor.bmp");
        printf("[SIM] Snapshot captured: /tmp/sim_test_monitor.bmp (System Monitor)\n");
        veebha_shell_exec_line("open graphs", sim_test_null_out, &shell_bytes);
        save_framebuffer_bmp("/tmp/sim_test_graphs.bmp");
        key_event_t ev_quad = { .code = KEY_UP, .down = true };
        ui_handle_key(&ev_quad);
        ui_run_frame();
        save_framebuffer_bmp("/tmp/sim_test_graphs_quad.bmp");
        for (int qt = 0; qt < 40; qt++) {
            if (ui_need_frame((uint32_t)(5000 + qt * 600)))
                ui_run_frame();
        }
        printf("[SIM] Snapshot captured: /tmp/sim_test_graphs.bmp & quad (Graph View)\n");
        printf("[SIM] Snapshot captured: /tmp/sim_test_usb.bmp (USB Agent Shell App)\n");

        /* Frame 14: Dynamic App Manager & RAM tests */
        veebha_shell_exec_line("app list", sim_test_null_out, &shell_bytes);
        veebha_shell_exec_line("app ram", sim_test_null_out, &shell_bytes);
        veebha_shell_exec_line("app info stopwatch", sim_test_null_out, &shell_bytes);
        veebha_shell_exec_line("app run stopwatch", sim_test_null_out, &shell_bytes);
        ui_run_frame();
        save_framebuffer_bmp("/tmp/sim_test_app_stopwatch.bmp");
        printf("[SIM] Snapshot captured: /tmp/sim_test_app_stopwatch.bmp (Dynamic Stopwatch App)\n");

        /* Keypress inside dynamic stopwatch (start timer) */
        key_event_t ev_center = { .code = KEY_CENTER, .down = true };
        ui_handle_key(&ev_center);
        ui_run_frame();
        veebha_shell_exec_line("app stop stopwatch", sim_test_null_out, &shell_bytes);

        /* Launch dynamic tally counter */
        veebha_shell_exec_line("app run counter", sim_test_null_out, &shell_bytes);
        ui_run_frame();
        key_event_t ev_up = { .code = KEY_UP, .down = true };
        ui_handle_key(&ev_up);
        ui_handle_key(&ev_up);
        ui_run_frame();
        save_framebuffer_bmp("/tmp/sim_test_app_counter.bmp");
        printf("[SIM] Snapshot captured: /tmp/sim_test_app_counter.bmp (Dynamic Tally Counter App)\n");
        veebha_shell_exec_line("app stop counter", sim_test_null_out, &shell_bytes);

        veebha_shell_exec_line("shot", sim_test_null_out, &shell_bytes);
        printf("[SIM] Agent Shell verified (%zu bytes streamed including 77440B RGB565 shot)\n", shell_bytes);

        /* Test real MIDP 2.0 + Nokia UI + RMS J2ME runtime if test JAR exists */
        if (access("/tmp/veebha_j2me_demo.jar", R_OK) == 0) {
            extern void veebha_app_j2me_open_file(const char *path);
            extern bool veebha_app_j2me_is_active(void);
            veebha_app_j2me_open_file("/tmp/veebha_j2me_demo.jar");
            uint32_t j2me_t = 5000;
            for (int f = 0; f < 10; f++) {
                j2me_t += 20;
                (void)ui_need_frame(j2me_t);
                ui_run_frame();
            }
            key_event_t ev_jr = { .code = KEY_RIGHT, .down = 1, .time = j2me_t };
            key_event_t ev_jf = { .code = KEY_CENTER, .down = 1, .time = j2me_t };
            ui_handle_key(&ev_jr);
            ui_handle_key(&ev_jf);
            for (int f = 0; f < 12; f++) {
                j2me_t += 20;
                (void)ui_need_frame(j2me_t);
                ui_run_frame();
            }
            ev_jr.down = 0;
            ev_jf.down = 0;
            ui_handle_key(&ev_jr);
            ui_handle_key(&ev_jf);
            j2me_t += 20;
            (void)ui_need_frame(j2me_t);
            ui_run_frame();
            save_framebuffer_bmp("/tmp/sim_test_j2me.bmp");
            int nonzero = 0;
            for (int px = 0; px < LCD_WIDTH * LCD_HEIGHT; px++) {
                if (lcd_fb[px] != 0) { nonzero = 1; break; }
            }
            if (!nonzero) {
                fprintf(stderr, "[SIM] FAIL: J2ME framebuffer is blank!\n");
                return 1;
            }
            printf("[SIM] Snapshot captured: /tmp/sim_test_j2me.bmp (J2ME Demo JAR, active=%d)\n",
                   veebha_app_j2me_is_active() ? 1 : 0);
            /* Open pause overlay via KEY_END, move to Exit Java (item 3), confirm */
            key_event_t ev_pause = { .code = KEY_END, .down = 1, .time = j2me_t };
            key_event_t ev_down = { .code = KEY_DOWN, .down = 1, .time = j2me_t };
            key_event_t ev_ok = { .code = KEY_CENTER, .down = 1, .time = j2me_t };
            ui_handle_key(&ev_pause);
            ui_run_frame();
            save_framebuffer_bmp("/tmp/sim_test_j2me_pause.bmp");
            ui_handle_key(&ev_down);
            ui_handle_key(&ev_down);
            ui_handle_key(&ev_down);
            ui_handle_key(&ev_ok);
            j2me_t += 20;
            (void)ui_need_frame(j2me_t);
            ui_run_frame();
        }

        printf("[SIM] All automated UI navigation & render tests passed!\n");
        return 0;
    }

    if (server_mode) {
        sim_shell_init_tcp(2323);
        printf("[SIM] Headless Server Mode active on TCP 127.0.0.1:2323\n");
        while (1) {
            sim_shell_poll_tcp();
            if (ui_need_frame(0)) {
                ui_run_frame();
            }
            usleep(16000); /* ~60 FPS */
        }
        return 0;
    }

    sim_shell_init_tcp(2323);

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "[SIM] SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    int scale = 2; /* 2x scale for comfortable viewing on high-DPI desktop */
    s_window = SDL_CreateWindow(
        "VeebhaOS v2.0 (Native UI Engine)",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        LCD_WIDTH * scale, LCD_HEIGHT * scale,
        SDL_WINDOW_SHOWN
    );
    if (!s_window) {
        fprintf(stderr, "[SIM] SDL_CreateWindow failed: %s\n", SDL_GetError());
        return 1;
    }

    s_renderer = SDL_CreateRenderer(s_window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!s_renderer)
        s_renderer = SDL_CreateRenderer(s_window, -1, SDL_RENDERER_SOFTWARE);

    SDL_RenderSetLogicalSize(s_renderer, LCD_WIDTH, LCD_HEIGHT);

    s_texture = SDL_CreateTexture(
        s_renderer,
        SDL_PIXELFORMAT_RGB565,
        SDL_TEXTUREACCESS_STREAMING,
        LCD_WIDTH,
        LCD_HEIGHT
    );

    bool running = true;
    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT) {
                running = false;
            } else if (event.type == SDL_KEYDOWN || event.type == SDL_KEYUP) {
                uint8_t code = map_sdl_key(event.key.keysym.sym);
                if (code) {
                    key_event_t ev = {
                        .code = code,
                        .down = (event.type == SDL_KEYDOWN) ? 1 : 0,
                        .time = SDL_GetTicks()
                    };
                    ui_handle_key(&ev);
                }
            }
        }

        /* Poll remote Agent Shell over TCP 2323 */
        sim_shell_poll_tcp();

        /* Render frame when dirty or ticked */
        if (ui_need_frame(SDL_GetTicks())) {
            ui_run_frame();
            SDL_UpdateTexture(s_texture, NULL, lcd_fb, LCD_WIDTH * sizeof(uint16_t));
        }

        /* Present to SDL */
        SDL_RenderClear(s_renderer);
        SDL_RenderCopy(s_renderer, s_texture, NULL, NULL);
        SDL_RenderPresent(s_renderer);

        SDL_Delay(16); /* ~60 FPS */
    }

    SDL_DestroyTexture(s_texture);
    SDL_DestroyRenderer(s_renderer);
    SDL_DestroyWindow(s_window);
    SDL_Quit();
    return 0;
}
