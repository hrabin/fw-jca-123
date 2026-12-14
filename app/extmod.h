#ifndef EXTMOD_H
#define EXTMOD_H

#include "type.h"
#include "tty.h"

// Extension module slot on the expansion connector (J3): UART4 + power/reset
// lines. The module may be a BLE (JDY-25M), ZigBee or RF receiver; the same
// command/console and hibernate handshake (SUSPEND/WAKEUP) is used for all.

bool extmod_init(tty_parse_callback_t callback);
bool extmod_connected(void);
bool extmod_cmd(const ascii *cmd, const ascii *response, size_t timeout_ms);
void extmod_suspend(void);
void extmod_wakeup_uart(void);
void extmod_resume(void);
void extmod_send(const void *buf, size_t count);
void extmod_task(void);

#endif // ! EXTMOD_H
