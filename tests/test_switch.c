#include "test.h"
#include <string.h>
#include "switch.h"
#include "cfg.h"

// CFG_ID_MAIN_SWITCH is a row of decimal digits, one per switch.
// Digit 0 is the battery mode: 0 = rechargeable, 1 = primary cell.

static void _cfg_set(const char *value)
{
    memset(cfg_test_main_switch, 0, sizeof(cfg_test_main_switch));
    strncpy(cfg_test_main_switch, value, CFG_ITEM_SIZE - 1);
    cfg_test_main_switch_valid = true;
    switch_init();
}

TEST(switch_default_is_rechargeable)
{
    cfg_test_main_switch_valid = false;
    switch_init();
    ASSERT_EQ(SWITCH_BATTERY_MODE_RECHARGEABLE,
              switch_get(SWITCH_ID_BATTERY_MODE));
}

TEST(switch_battery_mode)
{
    _cfg_set("0");
    ASSERT_EQ(SWITCH_BATTERY_MODE_RECHARGEABLE,
              switch_get(SWITCH_ID_BATTERY_MODE));

    _cfg_set("1");
    ASSERT_EQ(SWITCH_BATTERY_MODE_PRIMARY,
              switch_get(SWITCH_ID_BATTERY_MODE));

    _cfg_set("2"); // unknown value is reported as is
    ASSERT_EQ(2, switch_get(SWITCH_ID_BATTERY_MODE));
}

TEST(switch_digit_row)
{
    _cfg_set("02501");
    ASSERT_EQ(0, switch_get(0));
    ASSERT_EQ(2, switch_get(1));
    ASSERT_EQ(5, switch_get(2));
    ASSERT_EQ(0, switch_get(3));
    ASSERT_EQ(1, switch_get(4));
    ASSERT_EQ(0, switch_get(5));  // past the end reads as 0
    ASSERT_EQ(0, switch_get(200));
}

TEST(switch_invalid_digit_stops_parse)
{
    _cfg_set("1x501");
    ASSERT_EQ(SWITCH_BATTERY_MODE_PRIMARY,
              switch_get(SWITCH_ID_BATTERY_MODE)); // leading digit is valid
    ASSERT_EQ(0, switch_get(1));                    // parsing stopped at 'x'
    ASSERT_EQ(0, switch_get(2));
}

TEST(switch_empty_value)
{
    _cfg_set("");
    ASSERT_EQ(SWITCH_BATTERY_MODE_RECHARGEABLE,
              switch_get(SWITCH_ID_BATTERY_MODE));
}

TEST(switch_reinit)
{
    _cfg_set("0");
    ASSERT_EQ(SWITCH_BATTERY_MODE_RECHARGEABLE,
              switch_get(SWITCH_ID_BATTERY_MODE));

    memset(cfg_test_main_switch, 0, sizeof(cfg_test_main_switch));
    strcpy(cfg_test_main_switch, "1");
    switch_reinit();
    ASSERT_EQ(SWITCH_BATTERY_MODE_PRIMARY,
              switch_get(SWITCH_ID_BATTERY_MODE));
}
