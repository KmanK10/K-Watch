#pragma once

// User settings, kept in flash.

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t brightness;          // percent
    uint8_t screen_timeout_s;
    bool raise_to_wake;
    bool tap_to_wake;
    bool notify_vibrate;         // timers and alarms always vibrate
    bool clock_24h;
    bool bluetooth;              // user preference; always on after a restart. Sleep and power save override it off.
    bool dnd;                    // notifications go quietly into the list; always off after a restart
    bool touch_feedback;         // clicks for taps, scroll wheels and dragging
    bool celsius;                // weather temperatures; Fahrenheit when false
    bool wind_kmh;               // weather wind speeds; mph when false
    bool touch_lock;             // touches only wake the watch face; always off after a restart
    bool sleep_mode;             // tinted, dim, touch locked, quiet, no raise to wake, Bluetooth off
    bool sleep_green;            // sleep mode tint; red when false
    bool sleep_schedule;         // sleep mode turns on at sleep_start and off at sleep_end
    uint16_t sleep_start;        // minutes after midnight
    uint16_t sleep_end;
    bool power_save;             // Bluetooth off, no wrist/tap wake, dimmer screen, slower CPU
} settings_t;

#define SETTINGS_BRIGHTNESS_MIN       10
#define SETTINGS_SLEEP_BRIGHTNESS     10
#define SETTINGS_POWER_SAVE_BRIGHTNESS 20

// The brightest the backlight may be right now. Sleep and power save each impose a ceiling.
static inline uint8_t settings_brightness_cap(const settings_t *s)
{
    uint8_t cap = 100;
    if (s->sleep_mode && cap > SETTINGS_SLEEP_BRIGHTNESS) {
        cap = SETTINGS_SLEEP_BRIGHTNESS;
    }
    if (s->power_save && cap > SETTINGS_POWER_SAVE_BRIGHTNESS) {
        cap = SETTINGS_POWER_SAVE_BRIGHTNESS;
    }
    return cap;
}

void settings_init(void);
const settings_t *settings_get(void);

// Saves the new settings and tells the change listener.
void settings_update(const settings_t *s);
// Applies the new settings without saving, for live changes like dragging a slider.
// Call settings_update when done, or they are lost on restart.
void settings_preview(const settings_t *s);
void settings_on_change(void (*cb)(const settings_t *s));

// Writes brightness, snapped to the current ceiling. A slider parked at that ceiling does not
// replace a brighter saved preference; returns false in that case.
bool settings_apply_brightness(uint8_t value, bool commit);
