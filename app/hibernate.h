#ifndef HIBERNATE_H
#define HIBERNATE_H

#include "type.h"

// Low power "hibernate" mode: the unit stays awake for HIBERNATE_ON_TIME and
// then sleeps for HIBERNATE_OFF_TIME, repeating. During the OFF period the CPU
// is in Stop 1 mode with every switchable peripheral powered down; the RTC
// wakeup timer and the INP_KEY input (PB0) bring it back. Any valid command
// received while awake, or INP_KEY going active, ends the hibernation.

#ifndef HIBERNATE_ON_TIME
  #define HIBERNATE_ON_TIME   (10 * 60)     // [s] awake period
#endif
#ifndef HIBERNATE_OFF_TIME
  #define HIBERNATE_OFF_TIME  (4 * 60 * 60) // [s] sleep period
#endif

// The IWDG keeps running in Stop mode (LSI based, ~2.4 s with the default
// settings), so the OFF period is a sequence of short Stop cycles, one
// watchdog feed each. Must stay well below the shortest IWDG period.
#define HIBERNATE_WAKE_PERIOD (1) // [s]

bool hibernate_init(void);
void hibernate_task(void);
bool hibernate_resume(void);   // true when the boot continues a hibernation

// request to enter hibernate mode after the current command reply is sent
void hibernate_request(void);

// call for every successfully processed command: ends an active hibernation
void hibernate_command(void);

#endif // ! HIBERNATE_H
