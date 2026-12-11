#include "battery_life.h"

#include "settings.h"

// 502530 LiPo, realistically 300–350 mAh. See docs/plan.md.
#define BATTERY_MAH  320.0f

float battery_life_days(int percent)
{
    if (percent < 0) {
        return 0;
    }
    const settings_t *s = settings_get();
    bool saver = s->power_save;
    bool sleep = s->sleep_mode;
    // Sleep and power save both drop the radio. A 15–30 ms BLE interval is most of the draw.
    bool radio = s->bluetooth && !sleep && !saver;

    float ma = saver ? 1.6f : 2.2f;
    if (radio) {
        ma += 8.0f;
    }
    if (s->raise_to_wake && !sleep && !saver) {
        ma += 0.4f;
    }
    if (s->tap_to_wake && !sleep && !saver) {
        ma += 0.3f;
    }

    int bright = s->brightness;
    if (sleep && bright > 10) {
        bright = 10;
    }
    if (saver && bright > 20) {
        bright = 20;
    }
    // A handful of short screen wakes a day, scaled by backlight.
    ma += 0.8f * (bright / 100.0f);
    if (ma < 0.5f) {
        ma = 0.5f;
    }

    float mah = BATTERY_MAH * (percent / 100.0f);
    return mah / ma / 24.0f;
}
