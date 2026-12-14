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
// Any valid command received while awake ends a temporary or one-shot
// hibernation; INP_KEY going active ends any cycle. A fixed hibernation is
// kept running across commands.
//
// Both periods are in minutes and may be changed by the command
// HIBERNATE=<off>[,<on>[,<mode>]] (the ON time defaults to 10 min when
// omitted); the limits below are enforced there. The command starts with the
// OFF period after its reply is sent, and then cycles OFF/ON. The optional
// mode selects when the hibernation ends:
//   0 = temporary: until any valid command (default)
//   1 = one shot:  only one OFF/ON cycle
//   2 = fixed:     until changed by a HIBERNATE command or restart
//                  (kept in RAM only, not in the backup domain)
// HIBERNATE=0 switches the hibernate mode off.

#define HIBERNATE_OFF_DEF   (4 * 60)        // [min]
#define HIBERNATE_ON_DEF    (10)            // [min]

#define HIBERNATE_OFF_MIN   10              // [min]
#define HIBERNATE_OFF_MAX   (24 * 60)       // [min]
#define HIBERNATE_ON_MIN    1               // [min]
#define HIBERNATE_ON_MAX    60              // [min]

typedef enum {
    HIBERNATE_MODE_TEMPORARY = 0, // until any valid command
    HIBERNATE_MODE_ONESHOT   = 1, // only one OFF/ON cycle
    HIBERNATE_MODE_FIXED     = 2  // until changed by a HIBERNATE command or restart
} hibernate_mode_e;
#define HIBERNATE_MODE_KEEP  0xFF     // internal: keep the current mode

// Delay between the command request and the OFF entry, letting the command
// reply leave: short for the local console/extension module, longer for an
// SMS reply through the modem.
#define HIBERNATE_REPLY_GRACE_FAST 200     // [ms]
#define HIBERNATE_REPLY_GRACE_SMS  (10*1000) // [ms]

// the OFF period is counted in seconds; one RTC wakeup timer cycle is 1 s
#if ((HIBERNATE_OFF_MAX * 60) > 131072L) || ((HIBERNATE_OFF_MIN * 60) < 1)
  #error "HIBERNATE_OFF range does not fit the RTC wakeup timer"
#endif

bool hibernate_init(void);
void hibernate_task(void);
bool hibernate_resume(void);   // true when the boot continues a hibernation

// Test entry: request an immediate OFF period without the ON period of a
// normal cycle. Uses the current periods and saves the cycle state; the
// request is handled by hibernate_task().
void hibernate_enter_now(void);

// Request to enter hibernate mode after the current command reply is sent.
// The periods are in minutes; 0 keeps the current value. mode is one of
// hibernate_mode_e or HIBERNATE_MODE_KEEP. reply_grace_ms is the delay before
// the OFF entry (see HIBERNATE_REPLY_GRACE_*). The cycle starts with the OFF
// period. Returns false when a period or the mode is out of range.
bool hibernate_request(u16 off_min, u16 on_min, u8 mode, u32 reply_grace_ms);

// Switch the hibernate mode off: cancel a request and end an active cycle.
void hibernate_off(void);

// call for every successfully processed command: ends an active hibernation
// in temporary/one-shot mode, leaves a fixed mode running
void hibernate_command(void);

#endif // ! HIBERNATE_H
