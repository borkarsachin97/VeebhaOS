/*
 * VeebhaOS - Persistent Key-Value Settings & Config Store
 *
 * Binary format ("VDB1", little-endian, CRC-32 protected):
 *   Header (16 bytes): magic "VDB1", version u16, count u16, data_len u32, hdr_crc32 u32
 *   Records: key_len u8, key[key_len], type u8, [int32 | str_len u8, str], rec_crc32 u32
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_db.h"
#include "veebha_ui.h"
#include <string.h>
#include <stdio.h>

#if BOARD_HAS_FATFS
#include "ff.h"
#endif
#if BOARD_HAS_HAL_SYS_STATS
#include "sys_stats.h"
#endif
#if BOARD_HAS_HAL_AUDIO_PLAYER
#include "audio_player.h"
#endif

#define DB_MAGIC 0x31424456u /* "VDB1" */
#define DB_VER   1

static db_entry_t s_entries[DB_MAX_ITEMS];
static int        s_count = 0;
static bool       s_inited = false;
static bool       s_dirty = false;
static bool       s_loading = false;

static uint32_t db_crc32(const void *data, uint32_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return ~crc;
}

static int find_idx(const char *key)
{
    if (!key) return -1;
    for (int i = 0; i < s_count; i++) {
        if (strncmp(s_entries[i].key, key, DB_KEY_MAX) == 0)
            return i;
    }
    return -1;
}

void db_init(void)
{
    if (s_inited) return;
    memset(s_entries, 0, sizeof(s_entries));
    s_count = 0;
    s_dirty = false;
    s_inited = true;
    s_loading = true;

    /* Populate sensible defaults (in-memory only; never auto-flush on init) */
    db_set_int("disp.bright", 6);
    db_set_int("disp.timeout", 15);
    db_set_int("disp.theme", 0);
    db_set_int("pwr.idle", 1);
    db_set_int("aud.vol", 8);
    s_loading = false;
    s_dirty = false;
}

bool db_set_int(const char *key, int32_t val)
{
    if (!s_inited) db_init();
    if (!key || !key[0]) return false;

    int idx = find_idx(key);
    if (idx < 0) {
        if (s_count >= DB_MAX_ITEMS) return false;
        idx = s_count++;
        memset(&s_entries[idx], 0, sizeof(db_entry_t));
        snprintf(s_entries[idx].key, DB_KEY_MAX, "%s", key);
    }
    if (s_entries[idx].type == DB_TYPE_INT && s_entries[idx].ival == val)
        return true;

    s_entries[idx].type = DB_TYPE_INT;
    s_entries[idx].ival = val;
    s_entries[idx].sval[0] = '\0';
    s_dirty = true;
#if BOARD_HAS_AUTO_DB_FLUSH
    if (!s_loading) db_save_file(NULL);
#endif
    return true;
}

int32_t db_get_int(const char *key, int32_t def)
{
    if (!s_inited) db_init();
    int idx = find_idx(key);
    if (idx < 0 || s_entries[idx].type != DB_TYPE_INT)
        return def;
    return s_entries[idx].ival;
}

bool db_set_str(const char *key, const char *val)
{
    if (!s_inited) db_init();
    if (!key || !key[0] || !val) return false;

    int idx = find_idx(key);
    if (idx < 0) {
        if (s_count >= DB_MAX_ITEMS) return false;
        idx = s_count++;
        memset(&s_entries[idx], 0, sizeof(db_entry_t));
        snprintf(s_entries[idx].key, DB_KEY_MAX, "%s", key);
    }
    if (s_entries[idx].type == DB_TYPE_STR &&
        strncmp(s_entries[idx].sval, val, DB_VAL_MAX) == 0)
        return true;

    s_entries[idx].type = DB_TYPE_STR;
    s_entries[idx].ival = 0;
    snprintf(s_entries[idx].sval, DB_VAL_MAX, "%s", val);
    s_dirty = true;
#if BOARD_HAS_AUTO_DB_FLUSH
    if (!s_loading) db_save_file(NULL);
#endif
    return true;
}

const char *db_get_str(const char *key, const char *def)
{
    if (!s_inited) db_init();
    int idx = find_idx(key);
    if (idx < 0 || s_entries[idx].type != DB_TYPE_STR)
        return def;
    return s_entries[idx].sval;
}

bool db_del(const char *key)
{
    if (!s_inited) db_init();
    int idx = find_idx(key);
    if (idx < 0) return false;
    if (idx < s_count - 1)
        s_entries[idx] = s_entries[s_count - 1];
    s_count--;
    s_dirty = true;
    return true;
}

bool db_has(const char *key)
{
    if (!s_inited) db_init();
    return find_idx(key) >= 0;
}

int db_count(void)
{
    if (!s_inited) db_init();
    return s_count;
}

const db_entry_t *db_entry_at(int idx)
{
    if (!s_inited) db_init();
    if (idx < 0 || idx >= s_count) return NULL;
    return &s_entries[idx];
}

bool db_is_dirty(void)
{
    return s_dirty;
}

static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool db_deserialize(const uint8_t *buf, uint32_t len)
{
    if (!buf || len < 16) return false;
    if (get_u32(buf) != DB_MAGIC) return false;
    uint16_t ver = get_u16(buf + 4);
    uint16_t cnt = get_u16(buf + 6);
    uint32_t data_len = get_u32(buf + 8);
    uint32_t hdr_crc = get_u32(buf + 12);
    if (ver != DB_VER || db_crc32(buf, 12) != hdr_crc) return false;
    if (16u + data_len > len) return false;

    bool was_loading = s_loading;
    s_loading = true;
    uint32_t pos = 16;
    for (uint16_t i = 0; i < cnt && pos < 16u + data_len; i++) {
        uint8_t klen = buf[pos];
        if (klen == 0 || klen >= DB_KEY_MAX || pos + 2u + klen > 16u + data_len)
            return false;
        char key[DB_KEY_MAX];
        memcpy(key, buf + pos + 1, klen);
        key[klen] = '\0';
        uint8_t type = buf[pos + 1 + klen];
        uint32_t rec_start = pos;
        pos += 2u + klen;
        if (type == DB_TYPE_INT) {
            if (pos + 8u > 16u + data_len) return false;
            int32_t v = (int32_t)get_u32(buf + pos);
            uint32_t rcrc = get_u32(buf + pos + 4);
            if (db_crc32(buf + rec_start, (pos + 4) - rec_start) != rcrc)
                return false;
            pos += 8;
            db_set_int(key, v);
        } else if (type == DB_TYPE_STR) {
            if (pos + 1u > 16u + data_len) return false;
            uint8_t slen = buf[pos];
            if (slen >= DB_VAL_MAX || pos + 1u + slen + 4u > 16u + data_len)
                return false;
            char sval[DB_VAL_MAX];
            memcpy(sval, buf + pos + 1, slen);
            sval[slen] = '\0';
            uint32_t rcrc = get_u32(buf + pos + 1 + slen);
            if (db_crc32(buf + rec_start, (pos + 1 + slen) - rec_start) != rcrc)
                return false;
            pos += 1u + slen + 4u;
            db_set_str(key, sval);
        } else {
            s_loading = was_loading;
            return false;
        }
    }
    s_loading = was_loading;
    s_dirty = false;
    return true;
}

static uint32_t db_serialize(uint8_t *buf, uint32_t cap)
{
    if (!buf || cap < 16) return 0;
    uint32_t pos = 16;
    uint16_t written = 0;

    for (int i = 0; i < s_count; i++) {
        uint8_t klen = (uint8_t)strlen(s_entries[i].key);
        if (klen == 0 || klen >= DB_KEY_MAX) continue;
        uint32_t rec_start = pos;
        uint32_t needed = 2u + klen + 4u +
            (s_entries[i].type == DB_TYPE_INT ? 4u : (1u + (uint32_t)strlen(s_entries[i].sval)));
        if (pos + needed > cap) break;

        buf[pos++] = klen;
        memcpy(buf + pos, s_entries[i].key, klen);
        pos += klen;
        buf[pos++] = s_entries[i].type;
        if (s_entries[i].type == DB_TYPE_INT) {
            put_u32(buf + pos, (uint32_t)s_entries[i].ival);
            pos += 4;
        } else {
            uint8_t slen = (uint8_t)strlen(s_entries[i].sval);
            buf[pos++] = slen;
            memcpy(buf + pos, s_entries[i].sval, slen);
            pos += slen;
        }
        uint32_t rcrc = db_crc32(buf + rec_start, pos - rec_start);
        put_u32(buf + pos, rcrc);
        pos += 4;
        written++;
    }

    put_u32(buf, DB_MAGIC);
    put_u16(buf + 4, DB_VER);
    put_u16(buf + 6, written);
    put_u32(buf + 8, pos - 16u);
    put_u32(buf + 12, db_crc32(buf, 12));
    return pos;
}

bool db_load_file(const char *path)
{
    if (!s_inited) db_init();
    if (!path || !path[0]) path = DB_DEFAULT_PATH;
    uint8_t buf[4096];
    uint32_t nread = 0;

#if BOARD_HAS_FATFS
    FIL f;
    if (f_open(&f, path, FA_READ) != FR_OK)
        return false;
    UINT br = 0;
    FRESULT res = f_read(&f, buf, sizeof(buf), &br);
    f_close(&f);
    if (res != FR_OK || br < 16) return false;
    nread = (uint32_t)br;
#else
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    nread = (uint32_t)fread(buf, 1, sizeof(buf), f);
    fclose(f);
    if (nread < 16) return false;
#endif
    return db_deserialize(buf, nread);
}

bool db_save_file(const char *path)
{
    if (!s_inited) db_init();
    if (!path || !path[0]) path = DB_DEFAULT_PATH;
    uint8_t buf[4096];
    uint32_t len = db_serialize(buf, sizeof(buf));
    if (len < 16) return false;

    char tmp_path[128];
    snprintf(tmp_path, sizeof(tmp_path), "%.120s.tmp", path);

#if BOARD_HAS_FATFS
    FIL f;
    if (f_open(&f, tmp_path, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK)
        return false;
    UINT bw = 0;
    FRESULT res = f_write(&f, buf, len, &bw);
    FRESULT sres = f_sync(&f);
    f_close(&f);
    if (res != FR_OK || sres != FR_OK || bw != len) {
        f_unlink(tmp_path);
        return false;
    }
    f_unlink(path);
    if (f_rename(tmp_path, path) != FR_OK) {
        /* Fallback direct write if rename fails on unusual filesystem state */
        if (f_open(&f, path, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) return false;
        res = f_write(&f, buf, len, &bw);
        f_close(&f);
        f_unlink(tmp_path);
        if (res != FR_OK || bw != len) return false;
    }
#else
    FILE *f = fopen(tmp_path, "wb");
    if (!f) return false;
    size_t bw = fwrite(buf, 1, len, f);
    int fl = fflush(f);
    fclose(f);
    if (bw != len || fl != 0) {
        remove(tmp_path);
        return false;
    }
    if (rename(tmp_path, path) != 0) {
        remove(tmp_path);
        return false;
    }
#endif
    s_dirty = false;
    return true;
}

void db_apply_settings(void)
{
    if (!s_inited) db_init();
#if BOARD_HAS_HAL_SYS_STATS
    int32_t bright = db_get_int("disp.bright", 6);
    if (bright < 1) bright = 1;
    if (bright > 7) bright = 7;
    sys_power_set_brightness((UINT8)bright);

    int32_t timeout = db_get_int("disp.timeout", 15);
    if (timeout < 0) timeout = 0;
    sys_power_set_timeout((UINT32)timeout);

    int32_t idle = db_get_int("pwr.idle", 1);
    sys_idle_sleep_enable(idle ? TRUE : FALSE);
#endif
#if BOARD_HAS_HAL_AUDIO_PLAYER
    int32_t vol = db_get_int("aud.vol", 8);
    if (vol < 0) vol = 0;
    if (vol > 15) vol = 15;
    audio_player_set_volume((UINT8)vol);
#endif
}
