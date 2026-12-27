#pragma once

// Decides when an empty battery should turn the watch off. No hardware access, so it runs in host tests.

#include <stdbool.h>
#include <stdint.h>

// The voltage has to stay below empty this long, over this many readings with none above.
#define BATTERY_GUARD_LOW_MS        (60 * 1000)
#define BATTERY_GUARD_LOW_READINGS  5
// How long the notice shows before the power goes. Plugging in during it cancels the shutdown.
#define BATTERY_GUARD_NOTICE_MS     (10 * 1000)

typedef enum {
    BATTERY_GUARD_NONE,
    BATTERY_GUARD_WARN,        // show the notice; power goes off in BATTERY_GUARD_NOTICE_MS
    BATTERY_GUARD_CANCEL,      // plugged in after WARN; close the notice
    BATTERY_GUARD_POWER_OFF,   // repeated every second until the power is really off
} battery_guard_action_t;

typedef struct {
    bool fresh;                // false if the PMU could not be read; the rest is then ignored
    bool external_power;
    uint16_t mv;
    bool busy;                 // an alarm is ringing; let it finish before the notice
} battery_guard_input_t;

// Start zeroed.
typedef struct {
    int readings;
    int64_t low_since_ms;
    bool warned;
    int64_t off_at_ms;
    int64_t next_check_ms;     // when to call battery_guard_update() again; sooner is fine
} battery_guard_t;

battery_guard_action_t battery_guard_update(battery_guard_t *g, const battery_guard_input_t *in,
                                            uint16_t empty_mv, int64_t now_ms);
