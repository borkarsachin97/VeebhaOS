/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Board Configuration: Reliance JioPhone F320B (Linux Kernel)
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef BOARDS_JIO_F320B_BOARD_JIO_F320B_H
#define BOARDS_JIO_F320B_BOARD_JIO_F320B_H

#ifdef __cplusplus
extern "C" {
#endif

#define CONFIG_BOARD_NAME "JioPhone F320B (Linux Kernel)"

/* Kernel Architecture */
#define CONFIG_KERNEL_LINUX 1

/* Display Configuration: 240x320 portrait RGB565 */
#define CONFIG_DISP_HOR_RES 240
#define CONFIG_DISP_VER_RES 320
#define CONFIG_COLOR_DEPTH  16

#define CONFIG_STATUS_BAR_HEIGHT  20
#define CONFIG_SOFTKEY_BAR_HEIGHT 22

/* Hardware Capabilities */
#define CONFIG_BOARD_SUPPORT_2G          1
#define CONFIG_BOARD_SUPPORT_3G          1
#define CONFIG_BOARD_SUPPORT_4G          1
#define CONFIG_BOARD_SUPPORT_WIFI        1
#define CONFIG_BOARD_SUPPORT_BLUETOOTH   1
#define CONFIG_BOARD_SUPPORT_FM_RADIO    1
#define CONFIG_BOARD_SUPPORT_SDCARD      1
#define CONFIG_BOARD_SUPPORT_CAMERA      1
#define CONFIG_BOARD_SUPPORT_TORCH       1
#define CONFIG_BOARD_SUPPORT_AUDIO_JACK  1
#define CONFIG_BOARD_SUPPORT_VIBRATOR    1

#define CONFIG_HAS_BATTERY   1
#define CONFIG_HAS_RTC       1
#define CONFIG_HAS_BLUETOOTH 1
#define CONFIG_HAS_CELLULAR  1
#define CONFIG_HAS_SDCARD    1
#define CONFIG_HAS_AUDIO     1

/* Memory Pool: 8.0 MB Dynamic Pool */
#define CONFIG_LV_MEM_SIZE (8 * 1024 * 1024U)

#ifdef __cplusplus
}
#endif

#endif /* BOARDS_JIO_F320B_BOARD_JIO_F320B_H */
