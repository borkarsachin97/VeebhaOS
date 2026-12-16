/*
 * VeebhaOS - Linux evdev input helper for JioPhone F320B
 * Kept separate from veebha_ui.h so <linux/input.h> KEY_* macros do not collide.
 *
 * SPDX-License-Identifier: MIT
 */

#include <stdint.h>
#include <unistd.h>
#include <linux/input.h>

int jio_evdev_read_key(int fd, uint16_t *code, int32_t *val)
{
    struct input_event ev;
    if (fd < 0) return 0;
    while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
        if (ev.type == EV_KEY && ev.value != 2) {
            *code = ev.code;
            *val  = ev.value;
            return 1;
        }
    }
    return 0;
}
