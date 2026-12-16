#include "protocol_limits.h"

int feeder_clamp_duration_ms(int duration_ms)
{
    if (duration_ms <= 0) {
        return FEEDER_DEFAULT_DURATION_MS;
    }
    if (duration_ms > FEEDER_MAX_DURATION_MS) {
        return FEEDER_MAX_DURATION_MS;
    }
    return duration_ms;
}

int feeder_clamp_feed_chime_count(int count)
{
    if (count < 0) {
        return FEEDING_SEQUENCE_CHIME_COUNT;
    }
    if (count > FEEDER_MAX_CHIME_COUNT) {
        return FEEDER_MAX_CHIME_COUNT;
    }
    return count;
}

int feeder_clamp_chime_command_count(int count)
{
    if (count < 0) {
        return 1;
    }
    if (count > FEEDER_MAX_CHIME_COUNT) {
        return FEEDER_MAX_CHIME_COUNT;
    }
    return count;
}

int feeder_clamp_chime_duration_ms(int duration_ms, int fallback)
{
    if (duration_ms <= 0) {
        duration_ms = fallback;
    }
    if (duration_ms > FEEDER_MAX_CHIME_DURATION_MS) {
        return FEEDER_MAX_CHIME_DURATION_MS;
    }
    return duration_ms;
}

int feeder_clamp_chime_lead_ms(int lead_ms)
{
    if (lead_ms < 0) {
        return 0;
    }
    if (lead_ms > FEEDER_MAX_CHIME_LEAD_MS) {
        return FEEDER_MAX_CHIME_LEAD_MS;
    }
    return lead_ms;
}

bool feeder_schedule_enabled(feeder_enabled_kind_t kind, int number_value)
{
    switch (kind) {
    case FEEDER_ENABLED_BOOL_FALSE:
        return false;
    case FEEDER_ENABLED_BOOL_TRUE:
        return true;
    case FEEDER_ENABLED_NUMBER:
        return number_value != 0;
    case FEEDER_ENABLED_MISSING:
    default:
        return true;
    }
}

bool feeder_schedule_clock_trusted(int64_t unix_time, int sntp_completed, int64_t uptime_ms)
{
    if (unix_time <= FEEDER_REASONABLE_EPOCH) {
        return false;
    }
    if (sntp_completed) {
        return true;
    }
    return uptime_ms >= SCHEDULE_NTP_GRACE_MS;
}
