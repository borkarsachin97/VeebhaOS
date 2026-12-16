/*
 * VeebhaOS - Board / Hardware Abstraction Interface for Core UI & SDK
 *
 * Isolates hardware queries (status bar telemetry, monotonic timers, prof ticks)
 * from sdk/ui/ so UI apps and chrome do not depend on board-specific headers.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef VEEBHA_HAL_H
#define VEEBHA_HAL_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t hour;
    uint8_t min;
    uint8_t battery_pct;
    bool    has_time;
    bool    charging;
    bool    bt_on;
    bool    bt_conn;
    bool    usb_conn;
    bool    sd_mounted;
    bool    hp_plugged;
    bool    torch_on;
    bool    silent_mode;
} veebha_status_info_t;

typedef struct {
    uint16_t cpu_mhz;
    uint16_t mem_mhz;
    uint16_t cpu_load_pm;
    uint16_t heap_free_kb;
    uint16_t heap_total_kb;
    uint16_t heap_min_kb;
    uint16_t batt_mv;
    uint8_t  batt_pct;
    uint8_t  fps;
    uint32_t frame_us;
    bool     audio_active;
    bool     audio_playing;
    char     audio_format[8];
    char     audio_track[32];
    uint32_t audio_elapsed_s;
    uint32_t audio_total_s;
    uint32_t audio_underruns;
} veebha_sys_metrics_t;

void     veebha_hal_get_status(veebha_status_info_t *out);
uint32_t veebha_hal_status_sig(void);
uint32_t veebha_hal_prof_ticks(void);
uint32_t veebha_hal_uptime_ms(void);
void     veebha_hal_get_sys_metrics(veebha_sys_metrics_t *out);
void     veebha_hal_fill32(void *dst, uint32_t pattern32, uint32_t size_bytes);

#ifdef __cplusplus
}
#endif

#endif /* VEEBHA_HAL_H */
