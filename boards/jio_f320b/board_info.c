/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Board Descriptor: Reliance JioPhone F320B (Linux Kernel)
 *
 * SPDX-License-Identifier: MIT
 */

#include "boards/board_info.h"

static const board_info_t s_jio_board_info = {
    .brand              = "Jio",
    .model              = "JioPhone F320B",
    .codename           = "jio_f320b",
    .cpu_name           = "Qualcomm Snapdragon 205 (MSM8905 Dual-Core)",
    .arch               = "armv7l / Linux Kernel",
    .cpu_clock_mhz      = 1100,
    .ram_size_kb        = 524288,   /* 512 MB LPDDR3 */
    .flash_size_kb      = 4194304,  /* 4 GB eMMC */
    .display_width      = 240,
    .display_height     = 320,
    .display_controller = "Qualcomm MDSS DSI / Linux Framebuffer",
    .color_format       = "RGB565",
    .gpu_blitter        = "Software CPU (Direct RGB565 Zero-FPU)",
    .modem_type         = "Qualcomm X5 LTE (Cat 4 VoLTE)",
    .connectivity_chip  = "WCN3610 (Wi-Fi 802.11b/g/n / BT 4.1)",
    .os_version         = VEEBHA_OS_VERSION,
    .os_developer       = VEEBHA_OS_DEVELOPER,
    .build_author       = VEEBHA_BUILD_AUTHOR,
    .build_timestamp    = __DATE__ " " __TIME__
};

const board_info_t * board_get_info(void)
{
    return &s_jio_board_info;
}

const board_info_t * board_info_get(void)
{
    return &s_jio_board_info;
}
