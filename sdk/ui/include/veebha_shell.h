/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * Remote Agent & Hardware Debug Shell (USB CDC / UART / TCP)
 * Supports live framebuffer capture (shot), remote key injection (key),
 * live register inspection/tweaking (peek/poke), app launching, and telemetry.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef VEEBHA_SHELL_H
#define VEEBHA_SHELL_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*veebha_shell_out_fn)(const uint8_t *buf, size_t len, void *ctx);
typedef void (*veebha_shell_cmd_fn)(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);

void veebha_shell_init(void);
bool veebha_shell_register_cmd(const char *name, veebha_shell_cmd_fn fn);
void veebha_shell_prompt(veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_exec_line(const char *line, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_feed_byte(uint8_t ch, veebha_shell_out_fn out_fn, void *ctx);

const char *veebha_shell_last_cmd(void);
uint32_t    veebha_shell_cmd_count(void);
uint32_t    veebha_crc32_ieee(uint32_t crc, const void *buf, size_t len);
bool        veebha_shell_is_kload_active(void);

/* Native USB Debug Screen App */
void veebha_app_usb_open(void);

#ifdef __cplusplus
}
#endif

#endif /* VEEBHA_SHELL_H */
