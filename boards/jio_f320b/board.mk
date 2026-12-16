# VeebhaOS JioPhone F320B Board Makefile
# SPDX-License-Identifier: MIT

BOARD_DIR := boards/jio_f320b

BOARD_CFLAGS := -DCONFIG_BOARD_JIO_F320B=1 \
                -DCONFIG_KERNEL_LINUX=1 \
                -I$(BOARD_DIR) \
                -I$(BOARD_DIR)/drivers

BOARD_SRCS := $(BOARD_DIR)/jio_main.c \
              $(BOARD_DIR)/board_info.c \
              $(BOARD_DIR)/drivers/hal_display_jio.c \
              $(BOARD_DIR)/drivers/hal_keypad_jio.c \
              $(BOARD_DIR)/drivers/hal_power_jio.c \
              $(BOARD_DIR)/drivers/hal_audio_jio.c
