/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Board Entrypoint: Reliance JioPhone F320B (Linux Kernel)
 *
 * SPDX-License-Identifier: MIT
 */

#include "lvgl.h"
#include "boards/board_config.h"
#include "drivers/hal_display.h"
#include "drivers/hal_input.h"
#include "sdk/hal/hal_display.h"
#include "sdk/hal/hal_keypad.h"
#include "sdk/hal/hal_power.h"
#include "sdk/hal/hal_audio.h"
#include "sdk/core/os_kernel.h"
#include "veebha_win_mgr.h"
#include "veebha_templates.h"
#include "veebha_softkeys.h"
#include "veebha_overlays.h"
#include "veebha_status_bar.h"
#include "veebha_t9.h"
#include "veebha_theme.h"
#include "veebha_log.h"
#include "veebha_event.h"
#include "veebha_irq.h"
#include "sdk/text/font_fallback.h"
#include "apps/common/mock_telephony.h"
#include "apps/home/app_idle.h"
#include "apps/home/app_launcher.h"
#include "apps/dialer/app_dialer.h"
#include "apps/contacts/app_contacts.h"
#include "apps/messages/app_messages.h"
#include "apps/calllogs/app_calllogs.h"
#include "apps/settings/app_settings.h"
#include "apps/music/app_music.h"
#include "apps/files/app_files.h"
#include "apps/calendar/app_calendar.h"
#include "apps/tools/app_tools.h"
#include "apps/tools/app_calc.h"
#include "apps/tools/app_stopwatch.h"
#include "apps/tools/app_alarm.h"
#include "apps/tools/app_textread.h"
#include "apps/game/app_game.h"
#include "apps/gallery/app_gallery.h"
#include "apps/recorder/app_recorder.h"
#include "apps/overlays/boot_screen.h"
#include "apps/overlays/screen_saver.h"
#include "apps/overlays/usb_select.h"
#include "apps/settings/app_bt.h"
#include "apps/settings/app_bt_scan.h"
#include "apps/settings/app_tethering.h"
#include "apps/telephony/app_incall.h"
#include "veebha_connectivity.h"
#include "veebha_live_pill.h"
#include "boards/board_info.h"
#include "drivers/mock/mock_connectivity.h"
#include "app_registry.h"
#include "sdk/vfs/os_vfs.h"
#include "sdk/storage/os_nvram.h"
#include "sdk/core/wallpaper.h"
#include "sdk/include/veebha_i18n.h"
#include "sdk/text/indic_shaper.h"
#include "sdk/text/font_fallback.h"
#include "sdk/include/veebha_vapp.h"
#include "sdk/core/vapp_loader.h"
#include "apps/tools/app_funzone.h"
#include "apps/browser/app_browser.h"

#include <stdio.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <time.h>
#include <pthread.h>

#define TAG "JIO_MAIN"

static lv_group_t *g_keypad_group = NULL;
static volatile bool s_running = true;

static void sigint_handler(int sig)
{
    (void)sig;
    s_running = false;
}

static uint32_t linux_tick_get(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    signal(SIGINT, sigint_handler);
    signal(SIGTERM, sigint_handler);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGHUP, SIG_IGN);

    printf("========================================================\n");
    printf("  VeebhaOS v%s - %s\n", VEEBHA_OS_VERSION, CONFIG_BOARD_NAME);
    printf("  Author: %s | Target: %s\n", VEEBHA_BUILD_AUTHOR, CONFIG_BOARD_NAME);
    printf("  Display: %ux%u px (16-bit RGB565) | Kernel: Linux\n",
           CONFIG_DISP_HOR_RES, CONFIG_DISP_VER_RES);
    printf("========================================================\n");

    /* 1. Core Kernel OSAL & Event Queue */
    os_kernel_init();
    os_event_init();
    os_irq_init();

    /* 2. Initialize LVGL 9 Core Graphics Library */
    lv_init();
    lv_tick_set_cb(linux_tick_get);
    veebha_fonts_init();

    /* 3. Initialize Hardware Drivers */
    if (!hal_display_init()) {
        fprintf(stderr, "[FATAL] Failed to initialize Jio display driver!\n");
        return 1;
    }

    if (!hal_input_init()) {
        fprintf(stderr, "[FATAL] Failed to initialize Jio keypad driver!\n");
        return 1;
    }

    hal_power_init();
    hal_audio_init();

    /* 4. Setup Keypad Navigation Group & Window Manager */
    g_keypad_group = lv_group_create();
    lv_group_set_default(g_keypad_group);
    lv_indev_set_group(hal_input_get_lv_indev(), g_keypad_group);

    win_mgr_init(g_keypad_group);

    /* 5. Initialize Core Subsystems & Applications */
    os_nvram_init();
    app_settings_init();
    os_app_registry_init();
    vfs_init();
    app_files_init();
    app_music_init();
    app_calendar_init();
    app_tools_init();
    app_stopwatch_init();
    app_alarm_init();
    app_textread_init();
    app_game_init();
    app_gallery_init();
    app_recorder_init();
    screen_saver_init();
    mock_connectivity_init();
    app_bt_init();

    /* Launch Home Screen (Idle) */
    boot_screen_start(app_idle_open);

    printf("[JIO_MAIN] VeebhaOS started successfully on JioPhone F320B!\n");

    /* 6. Main Presentation & Event Dispatch Loop */
    while (s_running) {
        /* Poll keypad long-press timer */
        hal_input_poll();

        os_lvgl_lock();

        /* Drain and dispatch system events (calls, SMS, battery) */
        os_event_t evt;
        while (os_event_poll(&evt)) {
            os_dispatch_system_event(&evt);
        }

        /* Run LVGL timers and render updates */
        uint32_t sleep_ms = lv_timer_handler();
        os_lvgl_unlock();

        if (sleep_ms < 5) sleep_ms = 5;
        if (sleep_ms > 33) sleep_ms = 33;

        usleep(sleep_ms * 1000);
    }

    printf("[JIO_MAIN] Shutting down VeebhaOS...\n");
    hal_input_deinit();
    hal_display_deinit();

    return 0;
}
