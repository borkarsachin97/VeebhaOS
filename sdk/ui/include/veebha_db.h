/*
 * VeebhaOS - Persistent Key-Value Settings & Config Store (ported from B310E db.c)
 *
 * Stores typed key-value pairs in RAM with optional CRC32-protected binary
 * persistence ("VDB1" format) on FatFs (0:/veebha.db) or host file.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef VEEBHA_DB_H
#define VEEBHA_DB_H

#include <stdbool.h>
#include <stdint.h>
#include "boards/board_config.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DB_KEY_MAX   32
#define DB_VAL_MAX   64
#define DB_MAX_ITEMS 48
#if BOARD_HAS_FATFS
#define DB_DEFAULT_PATH "0:/veebha.db"
#else
/* Host / POSIX target: writable location, survives restarts */
#define DB_DEFAULT_PATH "/tmp/veebha_sim.db"
#endif

typedef enum {
    DB_TYPE_NONE = 0,
    DB_TYPE_INT  = 1,
    DB_TYPE_STR  = 2
} db_type_t;

typedef struct {
    char      key[DB_KEY_MAX];
    uint8_t   type;
    int32_t   ival;
    char      sval[DB_VAL_MAX];
} db_entry_t;

void     db_init(void);
bool     db_set_int(const char *key, int32_t val);
int32_t  db_get_int(const char *key, int32_t def);
bool     db_set_str(const char *key, const char *val);
const char *db_get_str(const char *key, const char *def);
bool     db_del(const char *key);
bool     db_has(const char *key);
int      db_count(void);
const db_entry_t *db_entry_at(int idx);
bool     db_is_dirty(void);

/* Load/save binary VDB1 file (on target: FatFs; on host sim: stdio) */
bool     db_load_file(const char *path);
bool     db_save_file(const char *path);

/* Apply stored settings to board hardware / UI */
void     db_apply_settings(void);

#ifdef __cplusplus
}
#endif

#endif /* VEEBHA_DB_H */
