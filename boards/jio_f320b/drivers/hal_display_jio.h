/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * JioPhone F320B Hardware Abstraction Layer: Display Driver Header
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef BOARDS_JIO_F320B_DRIVERS_HAL_DISPLAY_JIO_H
#define BOARDS_JIO_F320B_DRIVERS_HAL_DISPLAY_JIO_H

#ifdef __cplusplus
extern "C" {
#endif

#include "sdk/hal/hal_display.h"
#include <stdint.h>
#include <stdbool.h>

/**
 * @brief Poll incoming WebSocket client connections for key events.
 */
void hal_display_poll_ws_keys(void);

/**
 * @brief Forward raw hardware/WebSocket key event to the input subsystem.
 */
void hal_input_handle_raw_key(uint16_t code, bool pressed);

#ifdef __cplusplus
}
#endif

#endif /* BOARDS_JIO_F320B_DRIVERS_HAL_DISPLAY_JIO_H */
