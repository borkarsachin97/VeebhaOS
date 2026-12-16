/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * JioPhone F320B Hardware Abstraction Layer: Power & Battery Subsystem (Linux)
 *
 * SPDX-License-Identifier: MIT
 */

#include "sdk/hal/hal_power.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h>

static uint8_t s_battery_pct = 85;
static uint16_t s_battery_mv = 4120;
static bool s_is_charging = false;

static void read_sysfs_battery(void)
{
    /* Try Linux standard power supply sysfs nodes */
    const char *cap_paths[] = {
        "/sys/class/power_supply/battery/capacity",
        "/sys/class/power_supply/bms/capacity",
        NULL
    };

    for (int i = 0; cap_paths[i]; i++) {
        FILE *f = fopen(cap_paths[i], "r");
        if (f) {
            int val = 0;
            if (fscanf(f, "%d", &val) == 1 && val >= 0 && val <= 100) {
                s_battery_pct = (uint8_t)val;
            }
            fclose(f);
            break;
        }
    }

    FILE *f_stat = fopen("/sys/class/power_supply/battery/status", "r");
    if (f_stat) {
        char status[32] = {0};
        if (fscanf(f_stat, "%31s", status) == 1) {
            s_is_charging = (strcmp(status, "Charging") == 0 || strcmp(status, "Full") == 0);
        }
        fclose(f_stat);
    }
}

void hal_power_init(void)
{
    read_sysfs_battery();
    printf("[HAL_POWER_JIO] Battery initialized at %u%% (charging: %d)\n",
           s_battery_pct, (int)s_is_charging);
}

uint8_t hal_power_get_battery_pct(void)
{
    read_sysfs_battery();
    return s_battery_pct;
}

uint16_t hal_power_get_battery_mv(void)
{
    return s_battery_mv;
}

bool hal_power_is_charging(void)
{
    return s_is_charging;
}

void hal_power_reboot(void)
{
    printf("[HAL_POWER_JIO] Reboot requested.\n");
    sync();
    exit(0);
}

void hal_power_shutdown(void)
{
    printf("[HAL_POWER_JIO] Shutdown requested.\n");
    sync();
    exit(0);
}
