#ifndef HIBERNATE_H
#define HIBERNATE_H

#include "type.h"

// Low power "hibernate" mode: the unit stays awake for HIBERNATE_ON_TIME and
// then sleeps for HIBERNATE_OFF_TIME, repeating. During the OFF period the CPU
// is in Shutdown mode with every switchable peripheral powered down; only the
// RTC wakeup timer brings it back (that is a reset, so the cycle is resumed
// from the backup domain). Any valid command received while awake, or INP_KEY
// going active, ends the hibernation.

#ifndef HIBERNATE_ON_TIME
  #define HIBERNATE_ON_TIME   (10 * 60)     // [s] awake period
#endif
#ifndef HIBERNATE_OFF_TIME
  #define HIBERNATE_OFF_TIME  (4 * 60 * 60) // [s] sleep period
#endif

bool hibernate_init(void);
void hibernate_task(void);
bool hibernate_resume(void);   // true when the boot continues a hibernation

// request to enter hibernate mode after the current command reply is sent
void hibernate_request(void);

// call for every successfully processed command: ends an active hibernation
void hibernate_command(void);

#endif // ! HIBERNATE_H
