#include "common.h"
#include "hardware.h"
#include "hibernate.h"
#include "adc.h"
#include "extmod.h"
#include "event.h"
#include "gps.h"
#include "gps_io.h"
#include "lpm.h"
#include "modem_main.h"
#include "power.h"
#include "sys.h"
#include "wd.h"
#include "wdog.h"
#include "log.h"

LOG_DEF("HIB");

// The hibernate state must survive a real reset (watchdog, power cycle), so
// it is kept in the backup domain words provided by the low power driver.
// Stop wakeups keep the RAM and the same state in place.
#define _BKP_ACTIVE 0                 // magic while a cycle is running
#define _BKP_TIMES  1                 // off in the high half, on in the low half
#define _BKP_MAGIC  0x48494245UL      // "HIBE"

#define _TEST_REPLY_GRACE (100 * OS_TIMER_MS)    // let the DBG=70 reply drain
#define _MODEM_OFF_RETRY  (1 * OS_TIMER_SECOND)  // retry period of the modem off
#define _POWER_CHECK_PERIOD 60                   // [s] RTC ticks (1 minute)
#define _POWER_CHECK_TM (1200 * OS_TIMER_MS)     // awake window for the check

static bool _active = false;   // hibernate cycle running
static bool _rq = false;       // entry requested, waiting for the reply
static bool _rq_own = false;   // request was made by the last command
static bool _test_rq = false;  // DBG=70 immediate OFF request
static bool _want_off = false; // enter an OFF period next
static os_timer_t _off_retry = 0; // retry time after a failed modem off
static os_timer_t _test_rq_time = 0;
static hibernate_mode_e _mode = HIBERNATE_MODE_TEMPORARY; // RAM only

static u16 _off_min = HIBERNATE_OFF_DEF; // sleep period
static u16 _on_min  = HIBERNATE_ON_DEF;  // awake period

static os_timer_t _rq_time = 0;
static u32 _rq_grace = 0;
static os_timer_t _on_deadline = 0;

static bool _minutes_valid(u16 off_min, u16 on_min)
{
    return ((off_min >= HIBERNATE_OFF_MIN) && (off_min <= HIBERNATE_OFF_MAX)
         && (on_min >= HIBERNATE_ON_MIN) && (on_min <= HIBERNATE_ON_MAX));
}

static void _state_save(bool active)
{
    lpm_backup_set(_BKP_TIMES, ((u32)_off_min << 16) | _on_min);
    lpm_backup_set(_BKP_ACTIVE, active ? _BKP_MAGIC : 0);
}

static bool _state_load(void)
{
    u32 times;

    if (lpm_backup_get(_BKP_ACTIVE) != _BKP_MAGIC)
        return (false);

    times = lpm_backup_get(_BKP_TIMES);

    if (! _minutes_valid((u16)(times >> 16), (u16)(times & 0xFFFF)))
    {   // backup content is not ours, start from the defaults
        lpm_backup_set(_BKP_ACTIVE, 0);
        return (false);
    }

    _off_min = (u16)(times >> 16);
    _on_min  = (u16)(times & 0xFFFF);
    return (true);
}

static bool _key_active(void)
{   // INP_KEY is not inverted, the active state is the high level
    return (HW_KEY_IN ? true : false);
}

static void _power_down(void)
{   // everything switchable except the CPU, SRAM and the RTC. In Stop mode
    // the GPIO configuration and output levels are retained.
    gps_io_pwr(OFF);

    // the module stays powered and was put to sleep by extmod_suspend(); do not
    // assert its reset, the state must survive for extmod_resume()

    HW_CAN_SHDN_HI; // high is the shutdown state, see can_init()

    HW_MODEM_DTR_HI; // modem sleep
    HW_MODEM_OE_LOW; // modem level shifter off

    HW_SIREN_OFF;
    HW_LOCK_OUT_OFF;
    HW_UNLOCK_OUT_OFF;
    HW_LED_OFF;

    power_suspend(); // no battery charging or test load
    adc_suspend();   // the ADC would keep drawing in Stop
}

static bool _modem_off(void)
{   // the modem must be powered down before the unit goes dark. This wakes
    // it first and reports whether it confirmed, see modem_main_power_off().
    if (modem_main_state() == MODEM_MAIN_STATE_OFF)
        return (true);

    if (modem_main_power_off())
        return (true);

    LOG_ERROR("modem stayed on, retry");
    return (false);
}

static bool _wakeup_arm(void)
{
    // 1 s periodic RTC ticks: they feed the hardware watchdog during Stop
    // and count the elapsed OFF time; the OFF loop stops after _off_min.
    if (! lpm_wakeup_timer_set(1))
    {   // no wakeup possible, do not power down
        LOG_ERROR("wakeup timer failed, stay ON");
        return (false);
    }
    return (true);
}

static bool _power_check_window(void)
{   // Short awake window inside the OFF period: restore clock and ADC, let
    // the tasks run so power_task() samples the fresh ADC reading, and
    // report whether a new event was created. Returns with the scheduler
    // suspended again; the caller either re-enters Stop or ends the OFF
    // period. On the wake path the clock and ADC stay restored for the
    // normal resume code.
    event_cnt_t ev = event_cnt_get();
    bool wake = false;

    lpm_stop_uart_wake_disable(); // normal UART handles RX while awake
    sys_clock_restore(); // Stop left the MCU on HSI16
    adc_resume();
    adc_read_sync(); // fresh values before power_task() can run

    OS_TASK_RESUME_ALL();

    LOG_DEBUGL(LOG_SELECT_SLEEP, "power check");

    os_timer_t deadline = os_timer_get() + _POWER_CHECK_TM;
    while (os_timer_get() < deadline)
    {
        wd_feed();
        wdog_task_feed_current(); // the comm task is running this check
        OS_DELAY(10);

        if (! _active || _rq || _test_rq)
        {   // a command ended the hibernation or requested a new entry
            wake = true;
            break;
        }

        if (event_cnt_get() != ev)
        {   // e.g. power_task() reported a power/battery event
            wake = true;
            break;
        }
    }

    OS_TASK_SUSPEND_ALL();

    if (! wake)
    {   // no event: back to the powered down OFF state
        _power_down();
        lpm_stop_uart_wake_enable();
        lpm_wake_clear();
    }

    return (wake);
}

static void _off_period(void)
{
    bool gps_was_on = gps_on();
    u32 off_sec = (u32)_off_min * 60;
    u32 elapsed = 0;

    LOG_DEBUG("SUSPEND");
    extmod_suspend(); // module to sleep + TX parked high

    // let the last console line (the SUSPEND response log) leave before the
    // USART clock stops in Stop mode
    {
        u16 wait = 50;
        while (! uart1_idle() && wait--)
            OS_DELAY(1);
    }

    // no task may touch a powered down peripheral before the mode is entered
    OS_TASK_SUSPEND_ALL();
    _power_down();
    lpm_wake_clear();
    lpm_stop_uart_wake_enable(); // USART1_RX activity ends the OFF period

    for (;;)
    {
        wd_feed();
        lpm_wake_clear();
        lpm_stop();

        u32 wake = lpm_wake_get();

        if (wake & LPM_WAKE_UART)
            break;

        if (wake & LPM_WAKE_RTC)
        {
            if (++elapsed >= off_sec)
                break;

            if ((elapsed % _POWER_CHECK_PERIOD) == 0)
            {
                if (_power_check_window())
                    break; // new event: run the ON period, stay in hibernate
            }
        }
    }

    lpm_wake_clear();
    lpm_stop_uart_wake_disable();
    lpm_wakeup_timer_stop();
    sys_clock_restore(); // Stop left the MCU running on HSI16

    power_resume();
    if (gps_was_on)
        gps_io_pwr(ON);
    extmod_wakeup_uart(); // restore the UART while the scheduler is still suspended
    adc_resume();
    adc_read_sync(); // valid readings before power_task() runs again
    if (modem_main_state() == MODEM_MAIN_STATE_OFF)
        modem_main_rq_state(MODEM_MAIN_STATE_NET_OK);

    _on_deadline = os_timer_get() + _on_min * 60 * OS_TIMER_SECOND;

    OS_TASK_RESUME_ALL();
    extmod_resume(); // send WAKEUP to the module

    LOG_WARNING("resume, ON %d min, OFF %d min", _on_min, _off_min);
}

static void _end(void)
{   // leave the hibernate mode, keep running
    LOG_WARNING("end");

    _active = false;
    _rq = false;
    _rq_own = false;
    _test_rq = false;
    _want_off = false;
    _off_retry = 0;
    _mode = HIBERNATE_MODE_TEMPORARY;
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
        _on_deadline = os_timer_get() + _on_min * 60 * OS_TIMER_SECOND;
        LOG_WARNING("resume, ON %d min, OFF %d min", _on_min, _off_min);
    }
    return (true);
}

bool hibernate_resume(void)
{
    return (_active);
}

bool hibernate_request(u16 off_min, u16 on_min, u8 mode, u32 reply_grace_ms)
{   // 0 keeps the current value, any other value must be in range;
    // mode HIBERNATE_MODE_KEEP keeps the current mode
    if ((off_min != 0)
     && ((off_min < HIBERNATE_OFF_MIN) || (off_min > HIBERNATE_OFF_MAX)))
        return (false);

    if ((on_min != 0)
     && ((on_min < HIBERNATE_ON_MIN) || (on_min > HIBERNATE_ON_MAX)))
        return (false);

    if ((mode != HIBERNATE_MODE_KEEP) && (mode > HIBERNATE_MODE_FIXED))
        return (false);

    if (off_min != 0)
        _off_min = off_min;

    if (on_min != 0)
        _on_min = on_min;

    if (mode != HIBERNATE_MODE_KEEP)
        _mode = (hibernate_mode_e)mode;

    _rq = true;
    _rq_own = true;
    _rq_time = os_timer_get();
    _rq_grace = reply_grace_ms;
    LOG_WARNING("requested, OFF %d min, ON %d min, mode %d",
        _off_min, _on_min, _mode);
    return (true);
}

void hibernate_off(void)
{   // switch the hibernate mode off: cancel a request and end the cycle
    LOG_WARNING("off");
    _end();
    _rq_own = true; // the HIBERNATE=0 command itself does not end it again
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

    if (_mode == HIBERNATE_MODE_FIXED)
        return; // only a HIBERNATE command changes or stops a fixed mode

    _end();
}

void hibernate_task(void)
{
    os_timer_t now = os_timer_get();

    if (_test_rq)
    {
        if (now < _test_rq_time + _TEST_REPLY_GRACE)
            return; // let the command reply leave first

        _test_rq = false;
        _rq = false;
        _active = true;
        _state_save(true);
        _want_off = true;
        _off_retry = 0;
        LOG_WARNING("test OFF for %d min", _off_min);
    }
    else if (_rq)
    {
        if (now < _rq_time + _rq_grace)
            return; // let the command reply go out first

        if (_key_active())
            return; // postponed while INP_KEY is active

        _rq = false;
        _active = true;
        _state_save(true);
        _want_off = true;     // hibernate part first after the reply
        _off_retry = 0;
        LOG_WARNING("start, OFF %d min, ON %d min, mode %d",
            _off_min, _on_min, _mode);
    }

    if (! _active)
        return;

    if (_key_active())
    {   // INP_KEY keeps the unit awake and ends the hibernation
        _end();
        return;
    }

    if (! _want_off)
    {
        if (now < _on_deadline)
            return; // ON period still running

        if (_mode == HIBERNATE_MODE_ONESHOT)
        {   // one OFF/ON cycle is complete
            LOG_WARNING("one shot done");
            _end();
            return;
        }

        _want_off = true;
    }

    if (now < _off_retry)
        return; // wait for the modem off retry

    LOG_WARNING("OFF for %d min", _off_min);

    if (! _modem_off())
    {   // power the modem down first, try again in a moment
        _off_retry = os_timer_get() + _MODEM_OFF_RETRY;
        return;
    }

    if (! _wakeup_arm())
    {
        _end();
        return;
    }

    _want_off = false;
    _off_period();
}

void hibernate_enter_now(void)
{   // test entry: request an immediate OFF period. The OFF entry runs in
    // hibernate_task() (the comm task), the command handler only returns.
    _test_rq = true;
    _test_rq_time = os_timer_get();
    LOG_WARNING("test OFF requested, %d min", _off_min);
}
