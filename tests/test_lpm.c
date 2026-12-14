#include "test.h"
#include "lpm.h"

// RTC wakeup timer setup. The counter is 16 bit, so periods above 65536 s use
// the same 1 Hz clock with the 2^16 extension; this doubles the range to
// 131072 s, which is what the 24 h hibernate limit needs.

TEST(lpm_wut_plain_range)
{
    lpm_wut_clock_e clock;
    u32 reload;

    ASSERT(lpm_wut_calc(1, &clock, &reload));
    ASSERT_EQ(LPM_WUT_CLOCK_1HZ, clock);
    ASSERT_EQ(0, reload);

    ASSERT(lpm_wut_calc(3600, &clock, &reload));   // 1 h
    ASSERT_EQ(LPM_WUT_CLOCK_1HZ, clock);
    ASSERT_EQ(3599, reload);

    ASSERT(lpm_wut_calc(0x10000UL, &clock, &reload)); // 65536 s, last plain value
    ASSERT_EQ(LPM_WUT_CLOCK_1HZ, clock);
    ASSERT_EQ(65535, reload);
}

TEST(lpm_wut_extended_range)
{
    lpm_wut_clock_e clock;
    u32 reload;

    ASSERT(lpm_wut_calc(0x10001UL, &clock, &reload)); // first extended value
    ASSERT_EQ(LPM_WUT_CLOCK_1HZ_EXT, clock);
    ASSERT_EQ(0, reload);

    ASSERT(lpm_wut_calc(86400, &clock, &reload));     // 24 h, the hibernate max
    ASSERT_EQ(LPM_WUT_CLOCK_1HZ_EXT, clock);
    ASSERT_EQ(86400 - 65537, reload);

    ASSERT(lpm_wut_calc(0x20000UL, &clock, &reload)); // 131072 s, last value
    ASSERT_EQ(LPM_WUT_CLOCK_1HZ_EXT, clock);
    ASSERT_EQ(65535, reload);
}

TEST(lpm_wut_rejects_out_of_range)
{
    lpm_wut_clock_e clock;
    u32 reload;

    ASSERT(!lpm_wut_calc(0, &clock, &reload));
    ASSERT(!lpm_wut_calc(0x20000UL + 1, &clock, &reload));
}

TEST(lpm_wut_hibernate_limits)
{
    lpm_wut_clock_e clock;
    u32 reload;
    u32 sec;

    // the hibernate limits, expressed in minutes, must both fit
    sec = 10u * 60;                       // HIBERNATE_OFF_MIN
    ASSERT(lpm_wut_calc(sec, &clock, &reload));
    ASSERT_EQ(599, reload);

    sec = 24u * 60 * 60;                  // HIBERNATE_OFF_MAX
    ASSERT(lpm_wut_calc(sec, &clock, &reload));
    ASSERT_EQ(LPM_WUT_CLOCK_1HZ_EXT, clock);
    ASSERT_EQ(86400 - 65537, reload);
}
