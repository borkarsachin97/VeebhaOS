/*
 * VeebhaOS v2.0 - Dynamic Application & RAM Memory Manager
 *
 * Supports dynamic app loading, installation, memory tracking, execution,
 * and uninstallation via USB CDC Shell, SD card, and UI.
 *
 * Strict Zero-FPU, deterministic memory arena in 8MB PSRAM.
 * SPDX-License-Identifier: MIT
 */

#ifndef VEEBHA_APP_MGR_H
#define VEEBHA_APP_MGR_H

#include "veebha_ui.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VAPP_MAGIC             0x50504156 /* "VAPP" */
#define VAPP_ABI_VERSION       1
#define VAPP_MAX_APPS          16
#define VAPP_ARENA_SIZE        (256 * 1024) /* 256 KB Dedicated App RAM Pool */

typedef enum {
    VAPP_TYPE_GAME = 0,
    VAPP_TYPE_APP = 1,
    VAPP_TYPE_SOFTWARE = 2,
    VAPP_TYPE_EXTENSION = 3,
    VAPP_TYPE_UTILITY = 4,
    VAPP_TYPE_COUNT
} vapp_type_t;

typedef enum {
    VAPP_STATE_EMPTY = 0,
    VAPP_STATE_INSTALLED,
    VAPP_STATE_RUNNING,
    VAPP_STATE_PAUSED,
    VAPP_STATE_ERROR
} vapp_state_t;

/* Standard 162-byte VAPP binary package header */
typedef struct __attribute__((packed)) {
    uint32_t magic;              /* 0x50504156 ("VAPP") */
    uint16_t abi_version;       /* Current = 1 */
    uint16_t app_type;          /* vapp_type_t */
    char     name[32];          /* Display Name */
    char     author[24];        /* Author Name */
    char     version[12];       /* e.g. "1.0.0" */
    char     icon_symbol[8];    /* Icon identifier */
    char     description[64];   /* Short description */
    uint32_t req_heap_bytes;    /* Requested heap boundary */
    uint32_t code_size;         /* Executable / payload size */
    uint32_t app_id;            /* Unique App ID */
    uint16_t header_crc16;      /* Header CCITT CRC16 */
} vapp_pkg_header_t;

/* Active App Runtime Instance */
typedef struct {
    int               slot_id;
    vapp_state_t      state;
    vapp_pkg_header_t header;
    char              id_str[32];       /* Lowercase command identifier e.g. "stopwatch" */

    /* RAM Allocations in Dynamic Arena */
    uint8_t          *ram_base;
    size_t            ram_allocated;
    size_t            code_offset;
    size_t            heap_offset;
    size_t            peak_ram_used;

    /* Execution screen descriptor */
    screen_t          screen;

    /* MicroApp execution context & variables */
    int32_t           vars[16];
    char              str_vars[4][32];
    uint32_t          tick_counter;
    uint32_t          launch_time_ms;
} vapp_runtime_t;

/* ---- App Manager Core Lifecycle APIs ------------------------------------- */

void veebha_app_mgr_init(void);

/* Install / Load app binary package into RAM arena */
int  veebha_app_mgr_install(const uint8_t *pkg_data, size_t pkg_size, char *err_buf, size_t err_len);

/* Uninstall app, stopping it and freeing its RAM */
bool veebha_app_mgr_uninstall(const char *name_or_id);

/* Launch app on UI stack */
bool veebha_app_mgr_run(const char *name_or_id);

/* Stop running app and return to previous screen */
bool veebha_app_mgr_stop(const char *name_or_id);

/* Find app by name or ID */
vapp_runtime_t *veebha_app_mgr_find(const char *name_or_id);

/* Get list of all installed apps */
int  veebha_app_mgr_list(vapp_runtime_t **out_apps, int max_apps);

/* Query dynamic RAM arena statistics */
void veebha_app_mgr_get_ram_stats(size_t *total_bytes, size_t *used_bytes, size_t *free_bytes, int *app_count);

/* CCITT CRC16 calculation */
uint16_t veebha_vapp_crc16(const uint8_t *data, size_t len);

/* Open App Manager GUI */
void veebha_app_mgr_gui_open(void);

#ifdef __cplusplus
}
#endif

#endif /* VEEBHA_APP_MGR_H */
