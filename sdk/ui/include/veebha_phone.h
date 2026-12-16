/*
 * VeebhaOS - Telephony UI layer (calls, call log, SMS event plumbing)
 *
 * The modem/telephony stack talks to the UI through this module:
 *
 *   veebha_phone_incoming_call()  -> incoming-call screen, missed-call ledger
 *   veebha_phone_incoming_sms()   -> Messages inbox + notification + badge
 *   veebha_phone_dial()           -> outgoing call screen
 *
 * On hardware the board BSP overrides the weak HAL hooks
 * (veebha_phone_hal_dial/hangup/sms_send); the simulator uses the defaults.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef VEEBHA_PHONE_H
#define VEEBHA_PHONE_H

#include <stdbool.h>
#include <stdint.h>
#include "boards/board_config.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VEEBHA_CALL_LOG_MAX 10

/* Call recording: requires persistent storage (board BSP opts in). */
#if BOARD_HAS_FATFS
#define VEEBHA_PHONE_RECORDING 1
#else
#define VEEBHA_PHONE_RECORDING 1   /* host build: /tmp/veebha_sim.db */
#endif

typedef enum {
    CALL_DIR_OUTGOING = 0,
    CALL_DIR_INCOMING,
    CALL_DIR_MISSED
} call_dir_t;

typedef struct {
    char     name[24];
    char     number[20];
    uint8_t  dir;
    uint16_t duration_s;
    uint32_t when_ms;
} call_entry_t;

/* ---- Call control ------------------------------------------------------- */
bool veebha_phone_dial(const char *name, const char *number);   /* outgoing */
void veebha_phone_incoming(const char *name, const char *number);/* ring */
bool veebha_phone_in_call(void);
void veebha_phone_hangup(void);
void veebha_phone_answer(void);

/* ---- Call log (newest first) -------------------------------------------- */
int  veebha_phone_log_count(void);
bool veebha_phone_log_get(int recency, call_entry_t *out);
void veebha_phone_log_clear(void);
void veebha_phone_log_open(void);          /* pushes the Call Log screen */

/* ---- SMS events (implemented by the Messages app) ----------------------- */
void veebha_sms_add(const char *sender, const char *text);
int  veebha_sms_unread(void);
int  veebha_sms_count(void);
void veebha_app_sms_compose(const char *to_name, const char *to_number);

/* ---- Board hooks (weak; the BSP may override) --------------------------- */
bool veebha_phone_hal_dial(const char *number);
void veebha_phone_hal_hangup(void);
bool veebha_phone_hal_sms_send(const char *number, const char *text);

#ifdef __cplusplus
}
#endif
#endif /* VEEBHA_PHONE_H */
