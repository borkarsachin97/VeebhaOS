/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * System Icons (12x12 4-bit Alpha Maps)
 * SPDX-License-Identifier: MIT
 */
#ifndef VEEBHA_ICONS_H
#define VEEBHA_ICONS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct { uint8_t a[72]; } veebha_icon_t;
#define VEEBHA_ICON_SIZE 12

extern const veebha_icon_t icon_apps;
extern const veebha_icon_t icon_folder;
extern const veebha_icon_t icon_file;
extern const veebha_icon_t icon_music;
extern const veebha_icon_t icon_radio;
extern const veebha_icon_t icon_tools;
extern const veebha_icon_t icon_chart;
extern const veebha_icon_t icon_gear;
extern const veebha_icon_t icon_power;
extern const veebha_icon_t icon_torch;
extern const veebha_icon_t icon_vibrate;
extern const veebha_icon_t icon_sim;
extern const veebha_icon_t icon_usb;
extern const veebha_icon_t icon_clock;
extern const veebha_icon_t icon_sun;
extern const veebha_icon_t icon_screen;
extern const veebha_icon_t icon_cpu;
extern const veebha_icon_t icon_info;
extern const veebha_icon_t icon_play;
extern const veebha_icon_t icon_record;
extern const veebha_icon_t icon_mic;
extern const veebha_icon_t icon_restart;
extern const veebha_icon_t icon_calc;
extern const veebha_icon_t icon_notes;
extern const veebha_icon_t icon_alarm;
extern const veebha_icon_t icon_dot_on;
extern const veebha_icon_t icon_dot_off;
extern const veebha_icon_t icon_speaker;
extern const veebha_icon_t icon_card;
extern const veebha_icon_t icon_speaker_off;
extern const veebha_icon_t icon_headphones;
extern const veebha_icon_t icon_headset;
extern const veebha_icon_t icon_bt;
extern const veebha_icon_t icon_phone;
extern const veebha_icon_t icon_phone_missed;

#ifdef __cplusplus
}
#endif

#endif /* VEEBHA_ICONS_H */
