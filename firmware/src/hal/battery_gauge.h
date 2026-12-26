#pragma once

// Battery percent from cell voltage, for the T-Watch S3. No hardware access, so it runs in host tests.
//
// 100% to 0% is a straight line in runtime, measured on a full discharge (see battery_gauge.c).

#include <stdbool.h>
#include <stdint.h>

// 0% on the curve. Below this the LiPo has about 1% of its runtime left and falls off a cliff.
#define BATTERY_GAUGE_EMPTY_MV 3300

typedef struct {
    uint16_t mv;
    bool external_power;   // running from USB, so the battery is not draining
    bool charging;
    bool charge_done;      // the charger finished and stopped
    bool loaded;           // the backlight is on, which pulls the voltage down
} battery_gauge_input_t;

// Start zeroed. Zero it again when the battery is removed.
typedef struct {
    bool seeded;
    bool empty;
    int64_t seeded_ms;
    int64_t last_ms;
    float estimate;        // smoothed percent from voltage
    float shown;           // estimate with the direction and speed limits applied
} battery_gauge_t;

// The curve alone, 0 to 100, with no smoothing.
float battery_curve_percent(uint16_t mv);

// Takes a reading and returns the percent to show, 0 to 100. Any interval between readings works.
int battery_gauge_update(battery_gauge_t *g, const battery_gauge_input_t *in, int64_t now_ms);
