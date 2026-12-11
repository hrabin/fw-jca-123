#include "common.h"
#include "hardware.h"
#include "hibernate.h"
#include "ble.h"
#include "gps_io.h"
#include "lpm.h"
#include "modem_main.h"
#include "log.h"

LOG_DEF("HIB");

// The hibernate state must survive the wake-up reset, so it is kept in the
// backup domain word provided by the low power driver.
#define _BKP_MAGIC  0x48494245UL // "HIBE"

#define _REPLY_GRACE      (10 * OS_TIMER_SECOND) // reply must leave first
#define _MODEM_OFF_RETRY  (1 * OS_TIMER_SECOND)  // retry period of the modem off
#define _MODULE_SUSPEND_CMD "SUSPEND"            // addon module on uart4

static bool _active = false;   // hibernate cycle running
static bool _rq = false;       // entry requested, waiting for the reply
static bool _rq_own = false;   // request was made by the last command

static os_timer_t _rq_time = 0;
static os_timer_t _on_deadline = 0;

static void _state_save(bool active)
{
    lpm_backup_set(active ? _BKP_MAGIC : 0);
}

static bool _state_load(void)
{
    return (lpm_backup_get() == _BKP_MAGIC);
}

static bool _key_active(void)
{   // INP_KEY is not inverted, the active state is the high level
    return (HW_KEY_IN ? true : false);
}

static void _module_suspend(void)
{   // tell the addon module to go to its own low power mode before the supply
    // is switched off. ble_cmd() handles the module power pin itself.
    LOG_DEBUG("%s", _MODULE_SUSPEND_CMD);
    ble_cmd(_MODULE_SUSPEND_CMD);
}

static void _power_down(void)
{   // everything switchable except the CPU and the RTC
    gps_io_pwr(OFF);

    HW_BLE_PWRC_LOW;
    HW_BLE_RST_LOW;

    HW_CAN_SHDN_LOW;

    HW_MODEM_DTR_HI; // modem sleep
    HW_MODEM_OE_LOW; // modem level shifter off

    HW_SIREN_OFF;
    HW_LOCK_OUT_OFF;
    HW_UNLOCK_OUT_OFF;
    HW_LED_OFF;

    HW_PWR_BAT_CHARGE_OFF;
    HW_PWR_BAT_TEST_OFF;
}

static bool _modem_off(void)
{   // the modem must be powered down before the unit goes dark
    if (modem_main_state() == MODEM_MAIN_STATE_OFF)
        return (true);

    modem_main_rq_state(MODEM_MAIN_STATE_OFF);
    modem_main_command(MODEM_COMMAND_OFF);
    return (false);
}

static void _end(void)
{   // leave the hibernate mode, keep running
    LOG_WARNING("end");

    _active = false;
    _rq = false;
    _rq_own = false;
    _state_save(false);

    lpm_wakeup_timer_stop();

    if (modem_main_state() == MODEM_MAIN_STATE_OFF)
        modem_main_rq_state(MODEM_MAIN_STATE_NET_OK);
}

bool hibernate_init(void)
{
    _active = _state_load();
    _rq = false;
    _rq_own = false;

    // the wakeup timer is only armed for the OFF period
    lpm_wakeup_timer_stop();

    if (_active)
    {   // woken by the RTC: run the ON period, then sleep again
        _on_deadline = os_timer_get() + HIBERNATE_ON_TIME * OS_TIMER_SECOND;
        LOG_WARNING("resume, ON for %d s", HIBERNATE_ON_TIME);
    }
    return (true);
}

bool hibernate_resume(void)
{
    return (_active);
}

void hibernate_request(void)
{
    _rq = true;
    _rq_own = true;
    _rq_time = os_timer_get();
    LOG_WARNING("requested");
}

void hibernate_command(void)
{
    if (_rq_own)
    {   // the HIBERNATE command itself does not end the mode
        _rq_own = false;
        return;
    }

    if (! _active)
        return; // a pending request is postponed, not cancelled

    _end();
}

void hibernate_task(void)
{
    os_timer_t now = os_timer_get();

    if (_rq)
    {
        if (now < _rq_time + _REPLY_GRACE)
            return; // let the command reply go out first

        if (_key_active())
            return; // postponed while INP_KEY is active

        _rq = false;
        _active = true;
        _state_save(true);
        _on_deadline = now + HIBERNATE_ON_TIME * OS_TIMER_SECOND;
        LOG_WARNING("start, ON for %d s", HIBERNATE_ON_TIME);
    }

    if (! _active)
        return;

    if (_key_active())
    {   // INP_KEY keeps the unit awake and ends the hibernation
        _end();
        return;
    }

    if (now < _on_deadline)
        return; // ON period still running

    LOG_WARNING("OFF for %d s", HIBERNATE_OFF_TIME);

    if (! _modem_off())
    {   // power the modem down first, try again in a moment
        _on_deadline = os_timer_get() + _MODEM_OFF_RETRY;
        return;
    }

    if (! lpm_wakeup_timer_set(HIBERNATE_OFF_TIME))
    {   // no wakeup possible, do not power down
        LOG_ERROR("wakeup timer failed, stay ON");

        _end();
        return;
    }

    _module_suspend();

    // no task may touch a powered down peripheral before the mode is entered
    vTaskSuspendAll();
    _power_down();
    lpm_shutdown(); // the RTC wakes the unit with a reset
    (void) xTaskResumeAll();

    // unreachable unless Shutdown mode failed
    lpm_wakeup_timer_stop();
    _end();
}
