#ifndef HIBERNATE_H
#define HIBERNATE_H

#include "type.h"

// Low power "hibernate" mode: the unit stays awake for the ON time and then
// sleeps for the OFF time, repeating. During the OFF period the CPU is in
// Stop mode with every switchable peripheral powered down; SRAM and the
// application state are retained and the execution continues on wakeup. The
// RTC wakeup timer ticks every second to feed the hardware watchdog and
// count the OFF time; USART1_RX activity ends the OFF period early. A real
// reset (watchdog, power cycle) resumes the cycle from the backup domain.
// Any valid command received while awake, or INP_KEY going active, ends the
// hibernation.
//
// Both periods are in minutes and may be changed by the command
// HIBERNATE=<off>[,<on>] (the ON time defaults to 10 min when omitted); the
// limits below are enforced there.

#define HIBERNATE_OFF_DEF   (4 * 60)        // [min]
#define HIBERNATE_ON_DEF    (10)            // [min]

#define HIBERNATE_OFF_MIN   10              // [min]
#define HIBERNATE_OFF_MAX   (24 * 60)       // [min]
#define HIBERNATE_ON_MIN    1               // [min]
#define HIBERNATE_ON_MAX    60              // [min]

// the OFF period is counted in seconds; one RTC wakeup timer cycle is 1 s
#if ((HIBERNATE_OFF_MAX * 60) > 131072L) || ((HIBERNATE_OFF_MIN * 60) < 1)
  #error "HIBERNATE_OFF range does not fit the RTC wakeup timer"
#endif

bool hibernate_init(void);
void hibernate_task(void);
bool hibernate_resume(void);   // true when the boot continues a hibernation

// Test entry: enter the OFF period immediately, without the reply grace and
// the ON period of a normal cycle. Uses the current periods and saves the
// cycle state, so the wake-up reset resumes hibernate normally.
void hibernate_enter_now(void);

// Request to enter hibernate mode after the current command reply is sent.
// The periods are in minutes; 0 keeps the current value. Returns false when a
// period is outside the limits above.
bool hibernate_request(u16 off_min, u16 on_min);

// call for every successfully processed command: ends an active hibernation
void hibernate_command(void);

#endif // ! HIBERNATE_H
