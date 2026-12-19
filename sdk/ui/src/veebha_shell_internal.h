/*
 * VeebhaOS - Internal Shell Module Interface
 * Shared helpers and split command module prototypes (core / fs / hw).
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef VEEBHA_SHELL_INTERNAL_H
#define VEEBHA_SHELL_INTERNAL_H

#include "veebha_shell.h"
#include "veebha_ui.h"
#include "boards/board_info.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Core helpers defined in veebha_shell.c */
uint32_t shell_ticks_ms(void);
void     shell_puts(veebha_shell_out_fn out_fn, void *ctx, const char *s);
void     shell_printf(veebha_shell_out_fn out_fn, void *ctx, const char *fmt, ...);
bool     shell_str_eq_nocase(const char *a, const char *b);
bool     shell_parse_u32(const char *s, uint32_t *out);
bool     shell_parse_mem_size(const char *s, uint32_t *out);

/* Filesystem commands (veebha_shell_fs.c) */
void veebha_shell_cmd_ls(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_cat(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_df(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_mkdir(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_rm(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_put(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
bool veebha_shell_fs_feed_byte(uint8_t ch, veebha_shell_out_fn out_fn, void *ctx);

/* Hardware debug / register / kload commands (veebha_shell_hw.c) */
void veebha_shell_cmd_peek(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_poke(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_hexdump(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_dump(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_cam(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_hwprobe(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_memprobe(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_bench(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_freq(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_memclk(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_ebc(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
#if BOARD_HAS_HAL_SYS_STATS && defined(VEEBHA_POWER_DIAG)
void veebha_shell_cmd_powerdiag(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
#endif
void veebha_shell_cmd_pmu(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_regs(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_voc(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_aud(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_fm(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_bt(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_gpadc(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_sdinfo(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_flash(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_i2cscan(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_lcd(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_dma(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_vocclk(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_keypad(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_kload(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
void veebha_shell_cmd_kexec(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx);
bool veebha_shell_hw_feed_byte(uint8_t ch, veebha_shell_out_fn out_fn, void *ctx);

#endif /* VEEBHA_SHELL_INTERNAL_H */
