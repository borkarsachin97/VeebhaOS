/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * USB Debug & Agent Shell Status App (Native Direct Framebuffer)
 * Displays live USB CDC state, TX/RX counters, IRQs, and remote shell telemetry.
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_ui.h"
#include "veebha_shell.h"
#include <stdio.h>

#if BOARD_HAS_HAL_USB
#include "hal_usb.h"
#include "usb_cdc.h"
#include "usb_msc.h"
#endif
#if BOARD_HAS_HAL_PMD
#include "hal_pmd.h"
#endif

static void usb_app_draw(screen_t *s)
{
    int y = UI_TOP + 6;
    int w = LCD_WIDTH - 2 * UI_PAD;
    char buf[48];

    /* 1. USB Controller State Card */
    gfx_round(UI_PAD, y, w, 40, UI_RADIUS, C_CARD);
    gfx_icon(UI_PAD + 8, y + 6, &icon_usb, C_ACCENT);

#if BOARD_HAS_HAL_USB
    usb_device_state_t st = usb_cdc_get_state();
    const char *st_str = usb_cdc_get_state_string();
#if BOARD_HAS_HAL_PMD
    bool vbus = (hal_PmdIsChargerPlugged() != FALSE);
#else
    bool vbus = false;
#endif
    uint16_t st_color = C_WARN;

    s->center = (st == USB_STATE_DETACHED) ? "Connect" : "Disconnect";

    gfx_text(UI_PAD + 24, y + 6,
             (usb_get_mode() == USB_MODE_MSC) ? "USB Mass Storage (RO)" : "DWC2 USB CDC-ACM",
             C_TEXT, FONT_BODY, 1, 0);
    if (st == USB_STATE_CONFIGURED) {
        snprintf(buf, sizeof(buf), "State: CONFIGURED%s", usb_cdc_has_irq_fault() ? " [FLT]" : "");
        st_color = usb_cdc_has_irq_fault() ? C_BAD : C_OK;
    } else if (st == USB_STATE_DETACHED) {
        snprintf(buf, sizeof(buf), "State: DETACHED (%s)", vbus ? "Off" : "No USB");
        st_color = C_BAD;
    } else {
        snprintf(buf, sizeof(buf), "State: %s (%u)%s", st_str,
                 (unsigned)usb_cdc_get_irq_count(),
                 usb_cdc_has_irq_fault() ? " FLT" : "");
        st_color = usb_cdc_has_irq_fault() ? C_BAD : C_WARN;
    }
    gfx_text(UI_PAD + 24, y + 22, buf, st_color, FONT_SMALL, 1, 0);
#else
    (void)s;
    gfx_text(UI_PAD + 24, y + 6, "TCP Agent Shell", C_TEXT, FONT_BODY, 1, 0);
    gfx_text(UI_PAD + 24, y + 22, "Port 2323 (Active)", C_OK, FONT_SMALL, 1, 0);
#endif

    /* 2. Traffic & IRQ Counters Card */
    y += 46;
    gfx_round(UI_PAD, y, w, 56, UI_RADIUS, C_CARD);
#if BOARD_HAS_HAL_USB
    snprintf(buf, sizeof(buf), "%u B", (unsigned)usb_cdc_get_total_bytes_sent());
    ui_kv(UI_PAD + 8, y + 6, w - 16, "TX Sent", buf, C_TEXT);

    snprintf(buf, sizeof(buf), "%u B", (unsigned)usb_cdc_get_total_bytes_recv());
    ui_kv(UI_PAD + 8, y + 22, w - 16, "RX Recv", buf, C_TEXT);

#if BOARD_HAS_HAL_PMD
    snprintf(buf, sizeof(buf), "%s (%umV)", vbus ? "PLUGGED" : "UNPLUGGED", (unsigned)hal_PmdGetBatteryMv());
#else
    snprintf(buf, sizeof(buf), "%s", vbus ? "PLUGGED" : "UNPLUGGED");
#endif
    ui_kv(UI_PAD + 8, y + 38, w - 16, "VBUS / Bat", buf, vbus ? C_OK : C_WARN);
#else
    ui_kv(UI_PAD + 8, y + 6, w - 16, "Endpoint", "127.0.0.1:2323", C_TEXT);
    ui_kv(UI_PAD + 8, y + 22, w - 16, "Protocol", "Raw + CRC32", C_TEXT);
    ui_kv(UI_PAD + 8, y + 38, w - 16, "Framebuf", "176x220 RGB565", C_ACCENT);
#endif

    /* 3. Remote Agent Shell Telemetry Card */
    y += 62;
    gfx_round(UI_PAD, y, w, 46, UI_RADIUS, C_CARD);
    snprintf(buf, sizeof(buf), "%u", (unsigned)veebha_shell_cmd_count());
    ui_kv(UI_PAD + 8, y + 6, w - 16, "Shell Cmds", buf, C_OK);
    ui_kv(UI_PAD + 8, y + 24, w - 16, "Last Cmd", veebha_shell_last_cmd(), C_ACCENT);
}

static void usb_app_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (ev->code == KEY_CENTER) {
#if BOARD_HAS_HAL_USB
        if (usb_cdc_get_state() == USB_STATE_DETACHED) {
            usb_cdc_user_connect();
        } else {
            usb_cdc_user_disconnect();
        }
#endif
        ui_redraw();
    } else if (ev->code == KEY_UP || ev->code == KEY_DOWN) {
#if BOARD_HAS_HAL_USB
        usb_set_mode(usb_get_mode() == USB_MODE_CDC ? USB_MODE_MSC : USB_MODE_CDC);
#endif
        ui_redraw();
    } else if (ev->code == KEY_LSOFT) {
        ui_message("USB Agent Shell",
            "On PC run:\n"
            "tools/veebha-shell.py shot\n"
            "tools/veebha-shell.py cmd ps\n"
            "tools/veebha-shell.py key ok");
    } else if (ev->code == KEY_RSOFT) {
        ui_pop();
    }
}

static screen_t s_usb_screen = {
    .title   = "USB Agent Shell",
    .left    = "Help",
    .center  = "Disconnect",
    .right   = "Back",
    .draw    = usb_app_draw,
    .key     = usb_app_key,
    .tick_ms = 250
};

void veebha_app_usb_open(void)
{
    ui_push(&s_usb_screen);
}
