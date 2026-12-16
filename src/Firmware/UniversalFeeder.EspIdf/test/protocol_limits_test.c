#include <assert.h>
#include <stdio.h>
#include "protocol_limits.h"

int main(void)
{
    assert(feeder_clamp_duration_ms(0) == FEEDER_DEFAULT_DURATION_MS);
    assert(feeder_clamp_duration_ms(-5) == FEEDER_DEFAULT_DURATION_MS);
    assert(feeder_clamp_duration_ms(1000) == 1000);
    assert(feeder_clamp_duration_ms(999999) == FEEDER_MAX_DURATION_MS);

    assert(feeder_clamp_feed_chime_count(-1) == FEEDING_SEQUENCE_CHIME_COUNT);
    assert(feeder_clamp_feed_chime_count(0) == 0);
    assert(feeder_clamp_feed_chime_count(99) == FEEDER_MAX_CHIME_COUNT);

    assert(feeder_clamp_chime_command_count(0) == 0);
    assert(feeder_clamp_chime_command_count(-2) == 1);
    assert(feeder_clamp_chime_command_count(40) == FEEDER_MAX_CHIME_COUNT);

    assert(feeder_clamp_chime_duration_ms(0, 1000) == 1000);
    assert(feeder_clamp_chime_duration_ms(25000, 1000) == FEEDER_MAX_CHIME_DURATION_MS);
    assert(feeder_clamp_chime_lead_ms(-1) == 0);
    assert(feeder_clamp_chime_lead_ms(120000) == FEEDER_MAX_CHIME_LEAD_MS);

    assert(feeder_schedule_enabled(FEEDER_ENABLED_MISSING, 0) == true);
    assert(feeder_schedule_enabled(FEEDER_ENABLED_BOOL_FALSE, 1) == false);
    assert(feeder_schedule_enabled(FEEDER_ENABLED_BOOL_TRUE, 0) == true);
    assert(feeder_schedule_enabled(FEEDER_ENABLED_NUMBER, 0) == false);
    assert(feeder_schedule_enabled(FEEDER_ENABLED_NUMBER, 1) == true);

    assert(feeder_schedule_clock_trusted(1600000000LL, 1, 0) == true);
    assert(feeder_schedule_clock_trusted(100, 1, 999999) == false);
    assert(feeder_schedule_clock_trusted(1600000000LL, 0, 1000) == false);
    assert(feeder_schedule_clock_trusted(1600000000LL, 0, SCHEDULE_NTP_GRACE_MS) == true);

    printf("ok\n");
    return 0;
}
