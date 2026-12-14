#include "common.h"
#include "hardware.h"
#include "hibernate.h"
#include "ble.h"
#include "gps_io.h"
#include "lpm.h"
#include "modem_main.h"
#include "power.h"
#include "log.h"

LOG_DEF("HIB");

// The hibernate state must survive the wake-up reset, so it is kept in the
// backup domain words provided by the low power driver.
#define _BKP_ACTIVE 0                 // magic while a cycle is running
#define _BKP_TIMES  1                 // off in the high half, on in the low half
#define _BKP_MAGIC  0x48494245UL      // "HIBE"

#define _REPLY_GRACE      (10 * OS_TIMER_SECOND) // reply must leave first
#define _MODEM_OFF_RETRY  (1 * OS_TIMER_SECOND)  // retry period of the modem off

static bool _active = false;   // hibernate cycle running
static bool _rq = false;       // entry requested, waiting for the reply
static bool _rq_own = false;   // request was made by the last command

static u16 _off_min = HIBERNATE_OFF_DEF; // sleep period
static u16 _on_min  = HIBERNATE_ON_DEF;  // awake period

static os_timer_t _rq_time = 0;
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

// Pin state that must survive Shutdown. The GPIO configuration is lost when
// the mode is entered, so only these pulls keep an enable input from floating:
// an external regulator switched on by a floating enable costs far more than
// the whole sleep.
typedef struct {
    lpm_port_e port;
    u8 pin;
    lpm_pull_e pull;
} hold_t;

static const hold_t _HOLD[] = {
    // PB4 (GNSS_ON) is missing on purpose: the PWR pull registers provide no
    // pull-down for it, so the GNSS switch cannot be held off by firmware.
    // PA3 (BAT_ENA) is not here either: its level depends on the battery
    // state, so it is set in _power_down().
    {LPM_PORT_B, 12, LPM_PULL_DOWN}, // LTE_OE, modem level shifters off
    {LPM_PORT_B, 14, LPM_PULL_UP},   // CAN_SHDN, transceiver in shutdown
    {LPM_PORT_C,  0, LPM_PULL_DOWN}, // PWR_BAT_CHARGE, no charging
    {LPM_PORT_A,  4, LPM_PULL_DOWN}, // PWR_BAT_TEST, no battery load
    {LPM_PORT_C,  9, LPM_PULL_UP},   // BLE_PWRC, module disabled
    {LPM_PORT_C,  8, LPM_PULL_DOWN}, // BLE_RST, module held in reset
    {LPM_PORT_C,  5, LPM_PULL_UP},   // USART1_RX / WKUP5, idle high + wake source
};

static void _pin_hold(bool enable)
{
    u16 i;

    if (! enable)
    {
        lpm_pull_clear_all();
        return;
    }

    for (i=0; i<sizeof(_HOLD)/sizeof(_HOLD[0]); i++)
        lpm_pull_set(_HOLD[i].port, _HOLD[i].pin, _HOLD[i].pull);
}

static void _power_down(void)
{   // everything switchable except the CPU and the RTC
    gps_io_pwr(OFF);

    // the module is enabled by PWRC low (see ble_init()), so HIGH turns it
    // off; RST is kept asserted while it is off
    HW_BLE_PWRC_HI;
    HW_BLE_RST_LOW;

    HW_CAN_SHDN_HI; // high is the shutdown state, see can_init()

    HW_MODEM_DTR_HI; // modem sleep
    HW_MODEM_OE_LOW; // modem level shifter off

    HW_SIREN_OFF;
    HW_LOCK_OUT_OFF;
    HW_UNLOCK_OUT_OFF;
    HW_LED_OFF;

    HW_PWR_BAT_CHARGE_OFF;
    HW_PWR_BAT_TEST_OFF;

    // the battery switch is left to the power task decision: the pull keeps
    // that state while Shutdown has no GPIO output (PA3, R19 is DNP)
    lpm_pull_set(LPM_PORT_A, 3, power_bat_connected()
        ? LPM_PULL_UP : LPM_PULL_DOWN);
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
    if (! lpm_wakeup_timer_set((u32)_off_min * 60))
    {   // no wakeup possible, do not power down
        LOG_ERROR("wakeup timer failed, stay ON");
        return (false);
    }
    return (true);
}

static void _shutdown(void)
{
    LOG_DEBUG("SUSPEND");
    ble_suspend(); // module to sleep + TX parked high

    // no task may touch a powered down peripheral before the mode is entered
    vTaskSuspendAll();
    _power_down();
    _pin_hold(true);
    lpm_wkup_pin_enable(); // USART1_RX activity wakes the unit with a reset
    lpm_shutdown(); // the RTC wakeup timer or WKUP5 wakes the unit with a reset
    (void) xTaskResumeAll();

    // unreachable unless Shutdown mode failed
    lpm_wkup_pin_disable();
    _pin_hold(false);
    ble_resume();
    lpm_wakeup_timer_stop();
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
        _on_deadline = os_timer_get() + _on_min * 60 * OS_TIMER_SECOND;
        LOG_WARNING("resume, ON %d min, OFF %d min", _on_min, _off_min);
    }
    return (true);
}

bool hibernate_resume(void)
{
    return (_active);
}

bool hibernate_request(u16 off_min, u16 on_min)
{   // 0 keeps the current value, any other value must be in range
    if ((off_min != 0)
     && ((off_min < HIBERNATE_OFF_MIN) || (off_min > HIBERNATE_OFF_MAX)))
        return (false);

    if ((on_min != 0)
     && ((on_min < HIBERNATE_ON_MIN) || (on_min > HIBERNATE_ON_MAX)))
        return (false);

    if (off_min != 0)
        _off_min = off_min;

    if (on_min != 0)
        _on_min = on_min;

    _rq = true;
    _rq_own = true;
    _rq_time = os_timer_get();
    LOG_WARNING("requested, ON %d min, OFF %d min", _on_min, _off_min);
    return (true);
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
        _on_deadline = now + _on_min * 60 * OS_TIMER_SECOND;
        LOG_WARNING("start, ON %d min, OFF %d min", _on_min, _off_min);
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

    LOG_WARNING("OFF for %d min", _off_min);

    if (! _modem_off())
    {   // power the modem down first, try again in a moment
        _on_deadline = os_timer_get() + _MODEM_OFF_RETRY;
        return;
    }

    if (! _wakeup_arm())
    {
        _end();
        return;
    }

    _shutdown();
    _end();
}

void hibernate_enter_now(void)
{   // test entry: same power-down as hibernate_task(), without the reply
    // grace and the ON period
    LOG_WARNING("test OFF for %d min", _off_min);

    _active = true;
    _state_save(true);

    if (! _modem_off())
    {
        LOG_ERROR("LPM test: modem stayed on");
        _end();
        return;
    }

    if (! _wakeup_arm())
    {
        _end();
        return;
    }

    _shutdown();
    _end();
}
