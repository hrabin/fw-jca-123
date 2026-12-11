#include "common.h"
#include "switch.h"
#include "cfg.h"
#include "log.h"

LOG_DEF("SWITCH");

#define _SWITCH_DATA_SIZE (CFG_ITEM_SIZE - 1)

static ascii _switch[CFG_ITEM_SIZE]; // CFG_ID_MAIN_SWITCH digits
static int _switch_len;

static void _switch_load(void)
{
    ascii data[CFG_ITEM_SIZE];
    ascii row[CFG_ITEM_SIZE];
    buf_t buf;
    const ascii *src;
    int i = 0;

    memset(row, '0', sizeof(row));

    buf_init(&buf, data, sizeof(data));

    if (! cfg_read(&buf, CFG_ID_MAIN_SWITCH, ACCESS_SYSTEM))
    {
        LOG_ERROR("read failed, all switches = 0");
    }
    else
    {
        src = buf_data(&buf);

        for (; (i < _SWITCH_DATA_SIZE) && (src[i] != '\0'); i++)
        {
            if ((src[i] < '0') || (src[i] > '9'))
            {
                LOG_ERROR("invalid '%c' at %d", src[i], i);
                break;
            }
            row[i] = src[i];
        }
    }

    // publish the fully parsed row, so a reader sees either the old or the
    // new value, never a half-parsed one
    memcpy(_switch, row, sizeof(_switch));
    _switch_len = i;

    LOG_DEBUG("%.*s (battery mode %d)", _switch_len, _switch,
        switch_get(SWITCH_ID_BATTERY_MODE));
}

bool switch_init(void)
{
    _switch_load();
    return (true);
}

void switch_reinit(void)
{
    _switch_load();
}

u8 switch_get(u8 index)
{
    if (index >= _switch_len)
        return (0); // not configured

    return (_switch[index] - '0');
}
