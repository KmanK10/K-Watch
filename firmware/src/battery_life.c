#include "battery_life.h"

#include "settings.h"

// Full to the shutdown voltage, measured Dec 12-14 2026 with Bluetooth on and 20 minutes of
// screen time. Percent is linear in this time (see hal/battery_gauge.c).
#define MEASURED_FULL_HOURS 30.4f

// Typical draw in mA. Only the ratio between two modes is used, and only the default settings
// have been measured. A 15-30 ms BLE interval is most of the draw.
static float draw_ma(bool saver, bool radio, bool raise_to_wake, bool tap_to_wake, int brightness)
{
    float ma = saver ? 1.6f : 2.2f;
    if (radio) {
        ma += 8.0f;
    }
    if (raise_to_wake) {
        ma += 0.4f;
    }
    if (tap_to_wake) {
        ma += 0.3f;
    }
    // A handful of short screen wakes a day, scaled by backlight.
    return ma + 0.8f * ((float)brightness / 100.0f);
}

float battery_life_days(int percent)
{
    if (percent < 0) {
        return 0;
    }
    const settings_t *s = settings_get();
    // Sleep and power save both drop the radio and the wrist and tap wake.
    bool awake = !s->sleep_mode && !s->power_save;
    int cap = settings_brightness_cap(s);
    float now = draw_ma(s->power_save, s->bluetooth && awake, s->raise_to_wake && awake,
                        s->tap_to_wake && awake, s->brightness < cap ? s->brightness : cap);
    float measured = draw_ma(false, true, true, true, 60);
    return MEASURED_FULL_HOURS * (percent / 100.0f) * (measured / now) / 24.0f;
}
