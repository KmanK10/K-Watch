#include "battery_log.h"

#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "pmu.h"
#include "settings.h"

#define NVS_NS           "batlog"
#define NVS_KEY          "ring"
#define LOG_VERSION      1
#define FIRST_VALID_YEAR 2024

static const char *TAG = "batlog";

typedef struct {
    uint8_t version;
    uint16_t count;
    uint16_t next;       // index of the next write (oldest when full)
    battery_sample_t samples[BATTERY_LOG_CAPACITY];
} battery_ring_t;

static battery_ring_t s_ring;
static int64_t s_last_sample_us;
static int64_t s_screen_on_since_us;   // 0 while the screen is off
static uint32_t s_screen_on_accum_s;   // uncredited screen-on seconds since last sample
static bool s_have_sample;

static bool clock_ok(void)
{
    time_t now = time(NULL);
    struct tm t;
    localtime_r(&now, &t);
    return t.tm_year + 1900 >= FIRST_VALID_YEAR;
}

static void save_ring(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_set_blob(h, NVS_KEY, &s_ring, sizeof(s_ring));
    nvs_commit(h);
    nvs_close(h);
}

static void load_ring(void)
{
    memset(&s_ring, 0, sizeof(s_ring));
    s_ring.version = LOG_VERSION;

    nvs_handle_t h;
    battery_ring_t saved;
    size_t len = sizeof(saved);
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    if (nvs_get_blob(h, NVS_KEY, &saved, &len) == ESP_OK && len == sizeof(saved) &&
        saved.version == LOG_VERSION && saved.count <= BATTERY_LOG_CAPACITY &&
        saved.next < BATTERY_LOG_CAPACITY) {
        s_ring = saved;
    }
    nvs_close(h);
}

static uint8_t power_mode_flags(void)
{
    const settings_t *s = settings_get();
    uint8_t flags = 0;
    if (s->sleep_mode) {
        flags |= BATTERY_FLAG_SLEEP;
    }
    if (s->power_save) {
        flags |= BATTERY_FLAG_SAVER;
    }
    if (s->bluetooth && !s->sleep_mode && !s->power_save) {
        flags |= BATTERY_FLAG_BLE;
    }
    return flags;
}

static uint32_t take_screen_on_s(void)
{
    if (s_screen_on_since_us != 0) {
        int64_t now = esp_timer_get_time();
        s_screen_on_accum_s += (uint32_t)((now - s_screen_on_since_us) / 1000000);
        s_screen_on_since_us = now;
    }
    uint32_t s = s_screen_on_accum_s;
    s_screen_on_accum_s = 0;
    if (s > 0xFFFF) {
        s = 0xFFFF;
    }
    return s;
}

static void record(const pmu_status_t *p, bool force_reason)
{
    if (!p->battery_present || !clock_ok()) {
        return;
    }

    battery_sample_t sample = {
        .time = (uint32_t)time(NULL),
        .mv = p->battery_mv,
        .percent = (int8_t)(p->battery_percent > 127 ? 127 : p->battery_percent),
        .flags = (p->charging ? BATTERY_FLAG_CHARGING : 0) | (p->usb_connected ? BATTERY_FLAG_USB : 0) |
                 power_mode_flags(),
        .screen_on_s = (uint16_t)take_screen_on_s(),
    };

    if (s_ring.count < BATTERY_LOG_CAPACITY) {
        s_ring.samples[s_ring.count++] = sample;
        s_ring.next = s_ring.count % BATTERY_LOG_CAPACITY;
    } else {
        s_ring.samples[s_ring.next] = sample;
        s_ring.next = (s_ring.next + 1) % BATTERY_LOG_CAPACITY;
    }
    s_last_sample_us = esp_timer_get_time();
    s_have_sample = true;
    save_ring();

    ESP_LOGI(TAG, "%s %ld mV %d%% chg=%d usb=%d ble=%d saver=%d sleep=%d screen=%us (%u samples)",
             force_reason ? "event" : "sample", (long)sample.mv, (int)sample.percent,
             (sample.flags & BATTERY_FLAG_CHARGING) != 0, (sample.flags & BATTERY_FLAG_USB) != 0,
             (sample.flags & BATTERY_FLAG_BLE) != 0, (sample.flags & BATTERY_FLAG_SAVER) != 0,
             (sample.flags & BATTERY_FLAG_SLEEP) != 0, (unsigned)sample.screen_on_s,
             (unsigned)s_ring.count);
}

void battery_log_init(void)
{
    load_ring();
    s_last_sample_us = esp_timer_get_time();
    ESP_LOGI(TAG, "%u samples in history", (unsigned)s_ring.count);
}

void battery_log_set_screen_on(bool on)
{
    int64_t now = esp_timer_get_time();
    if (on) {
        if (s_screen_on_since_us == 0) {
            s_screen_on_since_us = now;
        }
    } else if (s_screen_on_since_us != 0) {
        s_screen_on_accum_s += (uint32_t)((now - s_screen_on_since_us) / 1000000);
        s_screen_on_since_us = 0;
    }
}

void battery_log_poll(bool force)
{
    pmu_status_t p;
    pmu_get_status(&p);
    if (!p.battery_present) {
        return;
    }

    int64_t now = esp_timer_get_time();
    bool due = !s_have_sample ||
               (now - s_last_sample_us) >= (int64_t)BATTERY_LOG_INTERVAL_S * 1000000;
    if (!force && !due) {
        return;
    }
    record(&p, force);
}

void battery_log_note_power_modes(void)
{
    uint8_t now = power_mode_flags();
    uint8_t prev = 0;
    bool have = s_ring.count > 0;
    if (have) {
        size_t latest = s_ring.count < BATTERY_LOG_CAPACITY
                            ? s_ring.count - 1
                            : (s_ring.next + BATTERY_LOG_CAPACITY - 1) % BATTERY_LOG_CAPACITY;
        prev = s_ring.samples[latest].flags & (BATTERY_FLAG_BLE | BATTERY_FLAG_SAVER | BATTERY_FLAG_SLEEP);
    }
    if (have && prev == now) {
        return;
    }
    battery_log_poll(true);
}

size_t battery_log_count(void)
{
    return s_ring.count;
}

size_t battery_log_copy(battery_sample_t *out, size_t max)
{
    size_t n = s_ring.count < max ? s_ring.count : max;
    if (n == 0) {
        return 0;
    }
    size_t start = s_ring.count < BATTERY_LOG_CAPACITY
                       ? 0
                       : s_ring.next;   // next is oldest when full
    for (size_t i = 0; i < n; i++) {
        out[i] = s_ring.samples[(start + i) % BATTERY_LOG_CAPACITY];
    }
    return n;
}

cJSON *battery_log_json(size_t max_samples)
{
    cJSON *arr = cJSON_CreateArray();
    if (!arr) {
        return NULL;
    }
    battery_sample_t ordered[BATTERY_LOG_CAPACITY];
    size_t n = battery_log_copy(ordered, BATTERY_LOG_CAPACITY);
    // Sort by wall time so a CTS clock jump does not scribble the companion chart.
    for (size_t i = 1; i < n; i++) {
        battery_sample_t key = ordered[i];
        size_t j = i;
        while (j > 0 && ordered[j - 1].time > key.time) {
            ordered[j] = ordered[j - 1];
            j--;
        }
        ordered[j] = key;
    }
    size_t start = 0;
    if (max_samples > 0 && n > max_samples) {
        start = n - max_samples;
    }
    for (size_t i = start; i < n; i++) {
        const battery_sample_t *s = &ordered[i];
        cJSON *o = cJSON_CreateObject();
        if (!o) {
            continue;
        }
        cJSON_AddNumberToObject(o, "t", (double)s->time);
        cJSON_AddNumberToObject(o, "p", s->percent);
        cJSON_AddNumberToObject(o, "mv", s->mv);
        cJSON_AddBoolToObject(o, "chg", (s->flags & BATTERY_FLAG_CHARGING) != 0);
        cJSON_AddBoolToObject(o, "usb", (s->flags & BATTERY_FLAG_USB) != 0);
        cJSON_AddBoolToObject(o, "ble", (s->flags & BATTERY_FLAG_BLE) != 0);
        cJSON_AddBoolToObject(o, "saver", (s->flags & BATTERY_FLAG_SAVER) != 0);
        cJSON_AddBoolToObject(o, "sleep", (s->flags & BATTERY_FLAG_SLEEP) != 0);
        cJSON_AddNumberToObject(o, "screen_s", s->screen_on_s);
        cJSON_AddItemToArray(arr, o);
    }
    return arr;
}
