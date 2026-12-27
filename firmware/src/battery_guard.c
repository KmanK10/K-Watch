#include "battery_guard.h"

// The main loop wakes about this often anyway; the voltage moves under 40 mV in that time.
#define CHECK_NORMAL_MS  (5 * 60 * 1000)
#define CHECK_NEAR_MS    (60 * 1000)
#define CHECK_LOW_MS     (10 * 1000)
#define CHECK_NOTICE_MS  1000
#define NEAR_EMPTY_MV    100   // above empty

battery_guard_action_t battery_guard_update(battery_guard_t *g, const battery_guard_input_t *in,
                                            uint16_t empty_mv, int64_t now_ms)
{
    if (!in->fresh) {
        // Never cut the power on a remembered reading: USB may have been plugged in since.
        g->next_check_ms = now_ms + (g->warned ? CHECK_NOTICE_MS : CHECK_LOW_MS);
        return BATTERY_GUARD_NONE;
    }
    if (in->external_power) {
        bool warned = g->warned;
        *g = (battery_guard_t){.next_check_ms = now_ms + CHECK_NORMAL_MS};
        return warned ? BATTERY_GUARD_CANCEL : BATTERY_GUARD_NONE;
    }
    if (g->warned) {
        g->next_check_ms = now_ms + CHECK_NOTICE_MS;
        return now_ms >= g->off_at_ms ? BATTERY_GUARD_POWER_OFF : BATTERY_GUARD_NONE;
    }
    if (in->mv >= empty_mv) {
        g->readings = 0;
        g->next_check_ms = now_ms + (in->mv < empty_mv + NEAR_EMPTY_MV ? CHECK_NEAR_MS : CHECK_NORMAL_MS);
        return BATTERY_GUARD_NONE;
    }

    if (g->readings == 0) {
        g->low_since_ms = now_ms;
    }
    if (g->readings < BATTERY_GUARD_LOW_READINGS) {
        g->readings++;
    }
    g->next_check_ms = now_ms + CHECK_LOW_MS;
    if (g->readings < BATTERY_GUARD_LOW_READINGS || now_ms - g->low_since_ms < BATTERY_GUARD_LOW_MS ||
        in->busy) {
        return BATTERY_GUARD_NONE;
    }
    g->warned = true;
    g->off_at_ms = now_ms + BATTERY_GUARD_NOTICE_MS;
    g->next_check_ms = now_ms + CHECK_NOTICE_MS;
    return BATTERY_GUARD_WARN;
}
