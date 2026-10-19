#ifndef INP_H
#define INP_H

#include "type.h"

typedef enum {
    INP_KEY,
    INP_LOCK,
    INP_UNLOCK,
    INP_DOOR,
    INP_INP1,
    INP_INP2,
    INP_INP3,
    INP_SHOCK,
    INP_RF1,   // wireless peripheries reported by the RF receiver
    INP_RF2,   // (DEV: lines on the expansion UART), see inp_rf_set()
    INP_RF3,
    INP_RF4,
    INP_RF5,
    INP_RF6,
    INP_RF7,
    INP_RF8,
    INP_SIZE // size limit
#define INP_NONE INP_SIZE
} inp_id_t;

#define INP_RF_COUNT 8
#define INP_RF_MASK  (0xFF << INP_RF1)

#define    INP_KEY_MASK    (1 << INP_KEY)
#define    INP_LOCK_MASK   (1 << INP_LOCK)
#define    INP_UNLOCK_MASK (1 << INP_UNLOCK)
#define    INP_DOOR_MASK   (1 << INP_DOOR)
#define    INP_INP1_MASK   (1 << INP_INP1)
#define    INP_INP2_MASK   (1 << INP_INP2)
#define    INP_INP3_MASK   (1 << INP_INP3)
#define    INP_SHOCK_MASK  (1 << INP_SHOCK)

bool inp_init(void);
const ascii *inp_name(int pin);
u32 inp_state(void);
u32 inp_get(void);
void inp_enable(bool state);
void inp_set_bypass(u8 inp, bool state);
bool inp_rf_set(u8 rf, bool active);
void inp_task(void);

#endif // ! INP_H
