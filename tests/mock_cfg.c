// Shared host mock for configuration storage.
//
// switch.c includes the real app/cfg.h (quoted include resolves next to the
// source file), so the mock must provide the matching cfg_read() symbol and
// use the real CFG_ITEM_SIZE / CFG_ID_MAIN_SWITCH values.
#include "../app/cfg.h"

ascii cfg_test_main_switch[CFG_ITEM_SIZE];
bool cfg_test_main_switch_valid;

bool cfg_read(buf_t *dest, cfg_id_t id, access_auth_t auth)
{
    (void)auth;

    if ((id != CFG_ID_MAIN_SWITCH) || ! cfg_test_main_switch_valid)
        return (false);

    buf_append_str(dest, cfg_test_main_switch);
    return (true);
}
