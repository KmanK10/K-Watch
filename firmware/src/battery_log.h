#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"

// How often a sample is taken while the clock is valid and a battery is present.
#define BATTERY_LOG_INTERVAL_S  300
// Ring buffer: 48 hours at one sample every 5 minutes (~6KB in NVS).
#define BATTERY_LOG_CAPACITY    (48 * 12)

typedef struct __attribute__((packed)) {
    uint32_t time;          // Unix seconds (UTC)
    uint16_t mv;
    int8_t percent;         // -1 if unknown at sample time
    uint8_t flags;          // bit0 charging, bit1 usb
    uint16_t screen_on_s;   // seconds the screen was on since the previous sample
} battery_sample_t;

#define BATTERY_FLAG_CHARGING  (1u << 0)
#define BATTERY_FLAG_USB       (1u << 1)

void battery_log_init(void);

// Call from the main loop. Records a sample when the interval has elapsed, or
// when `force` is set (charge/USB changes). Cheap when nothing is due.
void battery_log_poll(bool force);

// So screen-on time can be attributed between samples.
void battery_log_set_screen_on(bool on);

size_t battery_log_count(void);
// Copies up to `max` oldest→newest samples. Returns how many were written.
size_t battery_log_copy(battery_sample_t *out, size_t max);

// Owns the returned array; caller adds it to a cJSON object and deletes the parent.
// If max_samples is 0, includes the whole ring; otherwise the newest max_samples.
cJSON *battery_log_json(size_t max_samples);
