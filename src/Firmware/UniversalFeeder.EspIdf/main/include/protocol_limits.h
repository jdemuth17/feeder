#pragma once

#include <stdbool.h>
#include <stdint.h>

#define FEEDER_DEFAULT_DURATION_MS 5000
#define FEEDER_MAX_DURATION_MS 120000
#define FEEDING_SEQUENCE_CHIME_COUNT 3
#define FEEDING_SEQUENCE_CHIME_DURATION_MS 3000
#define FEEDER_MAX_CHIME_COUNT 10
#define FEEDER_MAX_CHIME_DURATION_MS 10000
#define FEEDER_MAX_CHIME_LEAD_MS 60000
#define SCHEDULE_NTP_GRACE_MS 120000
#define FEEDER_REASONABLE_EPOCH 1577836800LL

typedef enum {
    FEEDER_ENABLED_MISSING = 0,
    FEEDER_ENABLED_BOOL_FALSE = 1,
    FEEDER_ENABLED_BOOL_TRUE = 2,
    FEEDER_ENABLED_NUMBER = 3,
} feeder_enabled_kind_t;

int feeder_clamp_duration_ms(int duration_ms);
int feeder_clamp_feed_chime_count(int count);
int feeder_clamp_chime_command_count(int count);
int feeder_clamp_chime_duration_ms(int duration_ms, int fallback);
int feeder_clamp_chime_lead_ms(int lead_ms);
bool feeder_schedule_enabled(feeder_enabled_kind_t kind, int number_value);
bool feeder_schedule_clock_trusted(int64_t unix_time, int sntp_completed, int64_t uptime_ms);
