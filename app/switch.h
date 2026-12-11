#ifndef SWITCH_H
#define SWITCH_H

#include "type.h"

// CFG_ID_MAIN_SWITCH holds a row of decimal digits, one digit per switch,
// in the order of switch_id_e. Missing trailing digits read as 0, so the
// default "0" means every switch is off.
//
// Example: "02501" -> battery mode 0, switch 1 = 2, switch 2 = 5, ...
#define SWITCH_ID_BATTERY_MODE  0

typedef enum {
    SWITCH_BATTERY_MODE_RECHARGEABLE = 0, // allow charging
    SWITCH_BATTERY_MODE_PRIMARY      = 1  // primary (non-chargeable) cell
} switch_battery_mode_e;

bool switch_init(void);
void switch_reinit(void);
u8 switch_get(u8 index);

#endif // ! SWITCH_H
