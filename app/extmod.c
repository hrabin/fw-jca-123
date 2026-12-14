#include "common.h"
#include "access.h"
#include "extmod.h"
#include "inp.h"
#include "log.h"
#include "gpio.h"
#include "system.h"

LOG_DEF("EXT");

#define _BUF_SIZE TTY_BUF_SIZE

#define _SUSPEND_CMD "SUSPEND" // module low power command (hibernate)
#define _SUSPEND_REPLY "SUSPEND" // module answers "SUSPEND OK"
#define _WAKEUP_CMD  "WAKEUP"  // module wakeup command (hibernate resume)
#define _WAKEUP_REPLY  "READY" // module restarts and answers "READY"

static tty_parse_callback_t _rx_callback = NULL;

static bool _connected = false;
static char _tx_buf[_BUF_SIZE];
static size_t _tx_buf_rd_idx = 0;
static size_t _tx_buf_wr_idx = 0;

static char _rx_buf[_BUF_SIZE];
static size_t _rx_len = 0;

static bool _process_response(char *data, size_t len);
static bool _process_input(char *data, size_t len);

static void _clear_buf(void)
{
    _tx_buf_rd_idx = _tx_buf_wr_idx;
}

// ---- module presence test ----

#define _TEST_CMD        "AT+VERSION"
// match the *answer*, not the echo: the module echoes "AT+VERSION", but only
// the reply carries the '=' ("+VERSION=JDY-25M-V1.731")
#define _TEST_REPLY      "+VERSION="
#define _BOOT_DELAY_MS   200   // module boot time after the reset is released
#define _TEST_TMOUT_MS   500

// Reply to the pending command (extmod_cmd). A reply is OK when the first
// strlen(response) bytes of a received line match; the module may append more.
#define _CMD_TMOUT_MS   500
#define _WAKEUP_TMOUT_MS 1000 // module restarts on wakeup, READY comes later

static const ascii *_response = NULL;
static volatile bool _response_done = false;
static bool _rx_direct = false; // pump RX here (init, before tasks run)

static bool _response_match(const char *line)
{
    if ((_response == NULL) || _response_done)
        return (false);

    if (strnicmp(line, _response, (unsigned char)strlen(_response)) != 0)
        return (false);

    _response_done = true;
    LOG_DEBUG("response: %s", line);
    return (true);
}

static void _rx_task(void)
{
    s16 ch;

    while ((ch = HW_EXT_UART_GETCHAR()) >= 0)
    {
        if ((ch == '\r') || (ch == '\n'))
        {
            ch = '\0';
        }
        _rx_buf[_rx_len] = ch;

        if (ch =='\0')
        {
            if (_rx_len>0)
            {
                if (_response_match(_rx_buf))
                {   // expected answer to the pending command
                }
                else if (_process_response(_rx_buf, _rx_len))
                {   // response consumed as AT command response
                }
                else if (_process_input(_rx_buf, _rx_len))
                {   // response consumed as input activity
                }
                else if (_rx_callback != NULL)
                {
                    LOG_INFO("rx: %s", _rx_buf);

                    if (_connected)
                        _rx_callback(_rx_buf);
                }

                _rx_len = 0;
            }
        }
        else if (_rx_len < (_BUF_SIZE-1))
            _rx_len++;
    }
}

static bool _ext_comm_test(void)
{   // drop whatever the module said while it was booting
    while (HW_EXT_UART_GETCHAR() >= 0)
        ;

    return (extmod_cmd(_TEST_CMD, _TEST_REPLY, _TEST_TMOUT_MS));
}

bool extmod_init(tty_parse_callback_t callback)
{
    HW_EXT_RST_INIT;
    HW_EXT_RST_LOW;
    HW_EXT_PWRC_INIT;
    HW_EXT_PWRC_HI;
    HW_EXT_UART_INIT(115200); // The module default is 9600
    _rx_callback = callback;
    OS_DELAY(1);
    HW_EXT_RST_HI;

    HW_EXT_UART_BREAK; // wakeup in case module deep-sleep

    // Verify the module is really there and answering.  Nothing else is
    // reading UART4 at this point (extmod_task() runs later, from task_app_slow),
    // so the reply is pumped here directly.
    OS_DELAY(_BOOT_DELAY_MS);

    _rx_direct = true;

    bool result = _ext_comm_test();
    _rx_direct = false;
    if (! result)
    {
        LOG_ERROR("no answer to " _TEST_CMD);
    }

    return (result);
}

static bool _process_response(char *data, size_t len)
{   // here we parse only module related AT command responses
    // i.e. :
    // +VERSION=JDY-25M-V1.731

    if (data[0] != '+')
    {
        return (false); // dont mind any response which does not begin with "+"
    }

    data++; // skip the "+"
    if (strcmp(data, "CONNECTED") == 0)
    {
        _clear_buf();
        _connected = true;
        LOG_DEBUG("connected");
    }
    else if (strcmp(data, "DISCONNECT") == 0)
    {
        _connected = false;
        LOG_DEBUG("disconnected");
    }
    else
    {
        LOG_INFO("unknown: %s", data);
    }
    return (true);
}

// ---- RF key fobs ----
//
// Four remote controls ("key fobs") are reported outside the periphery range,
// at index 16 .. 19 (8 .. 15 are skipped by the receiver). They use the same
// line format, but for a fob `inp` is a command instead of an input level:
// 20 = unset, 21 = set. Each fob is reported under its own event source
// (EVENT_SOURCE_USER1 .. EVENT_SOURCE_USER4) so the event log and the CMS report
// carry its configurable "User N" name and SIA zone.

#define _FOB_IDX_FIRST 16
#define _FOB_COUNT     4

// The state bits, as they go on the wire.
#define DEV_LOST    BIT(0)
#define DEV_ERROR   BIT(1)
#define DEV_TAMPER  BIT(2)
#define DEV_BATTERY BIT(3)

// `inp` as a level: the input's state now, sent on the periodic re-send.
#define DEV_INPUT_INACTIVE 0
#define DEV_INPUT_ACTIVE   1

// `inp` as an edge: sent when it happens, and never repeated by the re-send.
// The two share their numbers with the fob packet's set/unset command.
#define DEV_INPUT_DEACTIVATED 20
#define DEV_INPUT_ACTIVATED   21

// A momentary event. Nothing here produces it: an IAS Zone has alarm and
// restore bits and no pulse, so a momentary sensor is an activation and a
// deactivation. Reserved for a source that says otherwise.
#define DEV_INPUT_PULSE 22


#define _RF_INP_IDLE   DEV_INPUT_INACTIVE

static bool _process_fob(unsigned int idx, unsigned int state, unsigned int inp)
{
    access_t access;
    unsigned int fob;

    if ((idx < _FOB_IDX_FIRST) || (idx >= (_FOB_IDX_FIRST + _FOB_COUNT)))
    {
        return (false);
    }

    fob = idx - _FOB_IDX_FIRST;

    if (state != 0)
    {   // lost/error/tamper/low battery of the controller itself
        LOG_INFO("FOB%u: state %u", fob + 1, state);
    }

    if (inp == 0)
    {
        LOG_INFO("FOB%u: state", fob + 1);
        return (true);
    }

    if ((inp != DEV_INPUT_ACTIVATED) && (inp != DEV_INPUT_DEACTIVATED))
    {
        LOG_INFO("FOB%u: unknown command %u", fob + 1, inp);
        return (true);
    }

    memset(&access, 0, sizeof(access));
    access.auth = ACCESS_USER;
    access.source = (event_source_e)(EVENT_SOURCE_USER1 + fob);
    access.channel = EVENT_CHANNEL_RF; // a wireless remote control

    if (inp == DEV_INPUT_ACTIVATED)
    {
        LOG_INFO("FOB%u: set", fob + 1);
        system_set(&access);
    }
    else
    {
        LOG_INFO("FOB%u: unset", fob + 1);
        system_unset(&access);
    }

    return (true);
}

static bool _process_input(char *data, size_t len)
{   // RF receiver activity line
    //
    // DEV: <idx>,<state>,<inp>
    //
    // `idx` is the sensor's index, the number supported is 0 .. 7 for
    // peripheries and 16 .. 19 for key fobs (see _process_fob()).
    // `state` is a bitfield: 0 all ok, `1` lost, `2` error, `4` tamper, `8` low battery, added together. 
    // `inp` is the alarm input, `0` inactive or `1` active (a command for a fob).
    // Every sensor's line goes out when it changes and all of them again every
    // 15 minutes, so a host that missed one catches up. The whole table is also
    // re-sent when a sensor is learned or erased, since that renumbers the indices.
    //
    // For a periphery only `inp` is used for now, it feeds INP_RF1 .. INP_RF8
    // like a wired pin; `state` is only logged.

    static const ascii INP_KEY[] = "DEV:";
    unsigned int idx, state, inp;
    char tail;

    if (strncmp(data, INP_KEY, strlen(INP_KEY)) != 0)
    {
        return (false);
    }

    if (sscanf(data + strlen(INP_KEY), "%u,%u,%u%c", &idx, &state, &inp, &tail) != 3)
    {
        LOG_INFO("RF: bad line \"%s\"", data);
        return (true); // consumed, must not reach the command parser
    }

    if (_process_fob(idx, state, inp))
    {   // key fob remote control
        return (true);
    }

    if (idx >= INP_RF_COUNT)
    {
        LOG_INFO("RF: no periphery %u", idx);
        return (true);
    }

    if (inp == DEV_INPUT_ACTIVATED)
        inp = DEV_INPUT_ACTIVE;
    else if (inp == DEV_INPUT_DEACTIVATED)
        inp = DEV_INPUT_INACTIVE;

    if ((inp != DEV_INPUT_ACTIVE) && (inp != DEV_INPUT_INACTIVE))
    {   // documented values are 0 (inactive) and 1 (active)
        LOG_INFO("RF: bad line \"%s\"", data);
        return (true);
    }

    if (state != 0)
    {   // lost/error/tamper/low battery, not handled yet
        LOG_INFO("RF%u: state %u", idx + 1, state);
    }

    LOG_DEBUG("RF%u: %s", idx + 1, (inp != 0) ? "active" : "inactive");

    inp_rf_set((u8)idx, (inp != _RF_INP_IDLE));

    return (true);
}

bool extmod_connected(void)
{
    return (_connected);
}

bool extmod_cmd(const ascii *cmd, const ascii *response, size_t timeout_ms)
{
    const ascii *p = cmd;
    bool ok = true;

    _response = response;
    _response_done = (response == NULL);

    HW_EXT_PWRC_LOW;
    OS_DELAY(100);
    while (*p != '\0')
    {
        if (! HW_EXT_UART_PUTCHAR(*p))
        {
            LOG_ERROR("send failed");
            ok = false;
            break;
        }
        p++;
    }
    HW_EXT_UART_PUTCHAR('\r');
    HW_EXT_UART_PUTCHAR('\n');

    if (response == NULL)
    {
        OS_DELAY(100);
        HW_EXT_PWRC_HI;
        return (ok);
    }

    os_timer_t tmout = os_timer_get() + timeout_ms;
    while (! _response_done && (os_timer_get() < tmout))
    {
        if (_rx_direct)
            _rx_task(); // no tasks running yet (extmod_init)
        OS_DELAY(1);
    }

    ok = ok && _response_done;
    if (! _response_done)
        LOG_WARNING("no response to \"%s\"", cmd);

    _response = NULL;
    _response_done = false;
    HW_EXT_PWRC_HI;
    return (ok);
}

void extmod_suspend(void)
{   // Module side of the hibernate handshake: it saves its state on SUSPEND
    // and stays asleep only while its RX line (our TX) does not go low, so the
    // line is parked high for the whole low power period.
    if (! extmod_cmd(_SUSPEND_CMD, _SUSPEND_REPLY, _CMD_TMOUT_MS))
        LOG_WARNING(_SUSPEND_CMD " no answer");
    HW_EXT_UART_SLEEP;
}

void extmod_wakeup_uart(void)
{   // Restore the UART after extmod_suspend() without blocking; the hibernate
    // wakeup path calls this while the scheduler is still suspended.
    HW_EXT_UART_WAKEUP;
}

void extmod_resume(void)
{   // Undo extmod_suspend(): wake the module, like SUSPEND did on the sleep
    // side. Needs the scheduler running (extmod_cmd() delays).
    HW_EXT_UART_WAKEUP;
    HW_EXT_UART_BREAK; // 10 ms low on RX wakes the module
    if (! extmod_cmd(_WAKEUP_CMD, _WAKEUP_REPLY, _WAKEUP_TMOUT_MS))
        LOG_WARNING(_WAKEUP_CMD " no answer");
}

void extmod_send(const void *buf, size_t count)
{   // WARNING: low level printf output, must keep minimal
    u8 *ptr = (u8 *)buf;

    if (! _connected)
        return;

    while (count--)
    {
        size_t idx;
        idx = _tx_buf_wr_idx + 1;
        if (idx >= _BUF_SIZE)
            idx = 0;
        if (idx == _tx_buf_rd_idx)
            return; // overflow
        _tx_buf[idx] = *ptr++;
        _tx_buf_wr_idx = idx;
    }
}

void extmod_task(void)
{
    // RX task
    s16 ch;
    u16 n = 0;

    _rx_task();

    // TX task
    if (! _connected)
        return;

    if (_tx_buf_wr_idx != _tx_buf_rd_idx)
    {
        size_t idx = _tx_buf_rd_idx + 1;
        ch = _tx_buf[_tx_buf_rd_idx];

        if (idx >= _BUF_SIZE)
            idx = 0;

        if (! HW_EXT_UART_PUTCHAR(ch))
            return;

        _tx_buf_rd_idx = idx;

        n++;
        if ((ch == '\n') && (n > 128))
            return; // add some chunking
    }
}
