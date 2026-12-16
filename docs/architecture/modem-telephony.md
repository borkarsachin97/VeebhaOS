# Telephony & Baseband Modem Architecture (`veebha_phone.h`)

VeebhaOS decouples user-facing telephony apps (Dialer, In-Call UI, Contacts, Call Log, and SMS Messages) from cellular baseband hardware using lightweight APIs and weak HAL hooks defined in [`sdk/ui/include/veebha_phone.h`](../../sdk/ui/include/veebha_phone.h) and implemented in [`sdk/ui/src/veebha_phone.c`](../../sdk/ui/src/veebha_phone.c).

---

## 1. Telephony Architecture Diagram

```text
+-----------------------------------------------------------------------+
|                    VeebhaOS Telephony Screens                         |
|    Home Quick-Dial  |  Call Log (veebha_phone_log_open)  |  Messages  |
+-----------------------------------------------------------------------+
|                 VeebhaOS Telephony Core (veebha_phone.c)              |
|  veebha_phone_dial() | veebha_phone_incoming() | veebha_sms_add()     |
+-----------------------------------+-----------------------------------+
                                    | Weak Board Hooks (overridable by BSP)
         +--------------------------+--------------------------+
         v                                                     v
+----------------------------+                      +----------------------------+
|  Simulator / Default Mock  |                      |  Hardware Modem Driver     |
|  In-memory call state,     |                      |  Overrides weak hooks:     |
|  history log, & SMS store  |                      |  veebha_phone_hal_dial()   |
|  (No hardware radio req'd) |                      |  veebha_phone_hal_hangup() |
+----------------------------+                      |  veebha_phone_hal_sms_send |
                                                    +----------------------------+
```

---

## 2. Core Telephony & SMS API (`veebha_phone.h`)

Applications interact with a unified state machine regardless of whether a physical cellular modem is attached:

```c
/* Outgoing & incoming call control */
bool veebha_phone_dial(const char *name, const char *number);
void veebha_phone_incoming(const char *name, const char *number);
bool veebha_phone_in_call(void);
void veebha_phone_answer(void);
void veebha_phone_hangup(void);

/* Call history log (newest first) */
int  veebha_phone_log_count(void);
bool veebha_phone_log_get(int recency, call_entry_t *out);
void veebha_phone_log_clear(void);
void veebha_phone_log_open(void);

/* SMS notifications & composition */
void veebha_sms_add(const char *sender, const char *text);
int  veebha_sms_unread(void);
void veebha_app_sms_compose(const char *to_name, const char *to_number);
```

---

## 3. Baseband BSP Hooks

A hardware BSP integrates an AT-command UART daemon or vendor RIL stack simply by implementing strong definitions for the three weak hooks declared in `veebha_phone.h`:

```c
/* Return true if call/SMS request was dispatched to the baseband radio */
bool veebha_phone_hal_dial(const char *number);
void veebha_phone_hal_hangup(void);
bool veebha_phone_hal_sms_send(const char *number, const char *text);
```

When an incoming ring or +CMT SMS arrives from the modem IRQ/UART thread, the BSP pushes `veebha_phone_incoming(name, number)` or `veebha_sms_add(sender, body)` cleanly so VeebhaOS displays the incoming call or notification toast immediately.
