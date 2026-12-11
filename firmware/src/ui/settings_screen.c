#include "settings_screen.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "battery_log.h"
#include "hal/pmu.h"
#include "settings.h"
#include "ui/screens.h"
#include "ui/theme.h"
#include "ui/time_picker.h"

#define CONTENT_W          200
#define ROW_H              44
#define CONFIRM_MS         3000

#define SLIDER_ROW_H       68
#define BRIGHTNESS_MIN     10
#define BRIGHTNESS_STEP    5

#define CHART_H            100
#define CHART_POINTS       36
#define CHART_PAD_Y        6
#define CHART_PAD_LEFT     48   // room for 4-digit mV labels (e.g. 4200)
#define CHART_PAD_BOTTOM   16   // room for time labels

static const uint8_t TIMEOUT_STEPS[] = {10, 15, 30};

typedef enum {
    ROW_BRIGHTNESS,
    ROW_TIMEOUT,
    ROW_SLEEP_COLOR,
    ROW_SLEEP_START,
    ROW_SLEEP_END,
    ROW_SLEEP_MODE,
    ROW_SLEEP_SCHEDULE,
    ROW_RAISE_TO_WAKE,
    ROW_TAP_TO_WAKE,
    ROW_NOTIFY_VIBRATE,
    ROW_CLOCK_24H,
    ROW_BLUETOOTH,
    ROW_DND,
    ROW_TOUCH_FEEDBACK,
    ROW_POWER_SAVE,
    ROW_COUNT,
} row_id_t;

typedef enum {
    PAGE_GENERAL,
    PAGE_DISPLAY,
    PAGE_SLEEP,
    PAGE_BATTERY,
    PAGE_CONNECTIVITY,
    PAGE_COUNT,
} page_id_t;

static lv_obj_t *s_page;                 // root Settings menu
static lv_obj_t *s_build;                // parent while building rows
static lv_obj_t *s_sub[PAGE_COUNT];
static lv_obj_t *s_values[ROW_COUNT];    // value label or switch
static lv_obj_t *s_brightness_slider;
static lv_obj_t *s_about;
static char s_about_text[96];

static lv_obj_t *s_bat_percent;
static lv_obj_t *s_bat_voltage;
static lv_obj_t *s_bat_state;
static lv_obj_t *s_bat_samples;
static lv_obj_t *s_bat_chart;
static lv_obj_t *s_bat_segs[CHART_POINTS - 1];
static lv_obj_t *s_bat_empty;
static lv_obj_t *s_bat_y_hi;
static lv_obj_t *s_bat_y_lo;
static lv_obj_t *s_bat_x_left;
static lv_obj_t *s_bat_x_right;
static lv_obj_t *s_bat_axis_y;
static lv_obj_t *s_bat_axis_x;
static lv_point_precise_t s_bat_pts[CHART_POINTS];
static lv_point_precise_t s_bat_seg_pts[CHART_POINTS - 1][2];

// A red row that needs a second tap within CONFIRM_MS before it acts.
typedef struct {
    const char *text;
    const char *confirm_text;
    const char *done_text;
    lv_obj_t *label;
    lv_timer_t *timer;
    void (*cb)(void);
} confirm_row_t;

static confirm_row_t s_reset = {
    .text = "Factory reset",
    .confirm_text = "Tap again to erase all",
    .done_text = "Erasing...",
};

// Forget when paired; Pair phone / Waiting… when not.
static bool s_phone_paired;
static bool s_phone_waiting;
static lv_obj_t *s_phone_label;
static lv_timer_t *s_phone_confirm_timer;
static void (*s_forget_cb)(void);
static void (*s_pair_cb)(void);
static void (*s_cancel_pair_cb)(void);

static uint8_t next_step(const uint8_t *steps, size_t count, uint8_t current)
{
    for (size_t i = 0; i < count; i++) {
        if (steps[i] > current) {
            return steps[i];
        }
    }
    return steps[0];
}

static bool *toggle_field(settings_t *s, row_id_t row)
{
    switch (row) {
    case ROW_SLEEP_MODE: return &s->sleep_mode;
    case ROW_SLEEP_SCHEDULE: return &s->sleep_schedule;
    case ROW_RAISE_TO_WAKE: return &s->raise_to_wake;
    case ROW_TAP_TO_WAKE: return &s->tap_to_wake;
    case ROW_NOTIFY_VIBRATE: return &s->notify_vibrate;
    case ROW_CLOCK_24H: return &s->clock_24h;
    case ROW_BLUETOOTH: return &s->bluetooth;
    case ROW_DND: return &s->dnd;
    case ROW_TOUCH_FEEDBACK: return &s->touch_feedback;
    case ROW_POWER_SAVE: return &s->power_save;
    default: return NULL;
    }
}

static void format_time(char *buf, size_t len, uint16_t minutes, bool h24)
{
    int hour = minutes / 60, minute = minutes % 60;
    if (h24) {
        snprintf(buf, len, "%02d:%02d", hour, minute);
    } else {
        snprintf(buf, len, "%d:%02d %s", hour % 12 == 0 ? 12 : hour % 12, minute, hour < 12 ? "AM" : "PM");
    }
}

static void refresh_battery(void)
{
    if (!s_bat_percent) {
        return;
    }
    pmu_status_t p;
    pmu_get_status(&p);
    if (p.battery_percent < 0) {
        lv_label_set_text(s_bat_percent, "—");
    } else {
        lv_label_set_text_fmt(s_bat_percent, "%d%%", p.battery_percent);
    }
    if (p.battery_mv == 0) {
        lv_label_set_text(s_bat_voltage, "—");
    } else {
        lv_label_set_text_fmt(s_bat_voltage, "%u.%02u V", p.battery_mv / 1000, (p.battery_mv % 1000) / 10);
    }
    if (p.charging) {
        lv_label_set_text(s_bat_state, "Charging");
    } else if (p.usb_connected) {
        lv_label_set_text(s_bat_state, "USB power");
    } else if (!p.battery_present) {
        lv_label_set_text(s_bat_state, "No battery");
    } else {
        lv_label_set_text(s_bat_state, "On battery");
    }
    size_t count = battery_log_count();
    lv_label_set_text_fmt(s_bat_samples, "%u", (unsigned)count);

    battery_sample_t ordered[BATTERY_LOG_CAPACITY];
    size_t n = battery_log_copy(ordered, BATTERY_LOG_CAPACITY);
    for (size_t i = 1; i < n; i++) {
        battery_sample_t key = ordered[i];
        size_t j = i;
        while (j > 0 && ordered[j - 1].time > key.time) {
            ordered[j] = ordered[j - 1];
            j--;
        }
        ordered[j] = key;
    }

    if (n == 0) {
        for (size_t i = 0; i < CHART_POINTS - 1; i++) {
            if (s_bat_segs[i]) {
                lv_obj_set_hidden(s_bat_segs[i], true);
            }
        }
        lv_obj_set_hidden(s_bat_axis_y, true);
        lv_obj_set_hidden(s_bat_axis_x, true);
        lv_obj_set_hidden(s_bat_y_hi, true);
        lv_obj_set_hidden(s_bat_y_lo, true);
        lv_obj_set_hidden(s_bat_x_left, true);
        lv_obj_set_hidden(s_bat_x_right, true);
        lv_obj_set_hidden(s_bat_empty, false);
        return;
    }
    lv_obj_set_hidden(s_bat_empty, true);
    lv_obj_set_hidden(s_bat_axis_y, false);
    lv_obj_set_hidden(s_bat_axis_x, false);
    lv_obj_set_hidden(s_bat_y_hi, false);
    lv_obj_set_hidden(s_bat_y_lo, false);
    lv_obj_set_hidden(s_bat_x_left, false);
    lv_obj_set_hidden(s_bat_x_right, false);

    size_t points = n < CHART_POINTS ? n : CHART_POINTS;
    uint16_t lo = 4200, hi = 3000;
    for (size_t i = 0; i < points; i++) {
        size_t src = n <= CHART_POINTS ? i : (i * (n - 1)) / (points - 1);
        uint16_t mv = ordered[src].mv;
        if (mv > 0 && mv < lo) {
            lo = mv;
        }
        if (mv > hi) {
            hi = mv;
        }
    }
    if (hi <= lo) {
        lo = hi > 50 ? hi - 50 : 0;
        hi = lo + 100;
    } else {
        uint16_t pad = (hi - lo) / 10;
        if (pad < 20) {
            pad = 20;
        }
        if (lo > pad) {
            lo -= pad;
        } else {
            lo = 0;
        }
        hi += pad;
    }

    int32_t w = lv_obj_get_width(s_bat_chart);
    int32_t h = lv_obj_get_height(s_bat_chart);
    if (w < 40) {
        w = CONTENT_W - 24;
    }
    if (h < 40) {
        h = CHART_H;
    }
    int32_t plot_x0 = CHART_PAD_LEFT;
    int32_t plot_y0 = CHART_PAD_Y;
    int32_t plot_w = w - CHART_PAD_LEFT - 4;
    int32_t plot_h = h - CHART_PAD_Y - CHART_PAD_BOTTOM;
    if (plot_w < 8) {
        plot_w = 8;
    }
    if (plot_h < 8) {
        plot_h = 8;
    }

    lv_obj_set_pos(s_bat_axis_y, plot_x0, plot_y0);
    lv_obj_set_size(s_bat_axis_y, 1, plot_h);
    lv_obj_set_pos(s_bat_axis_x, plot_x0, plot_y0 + plot_h);
    lv_obj_set_size(s_bat_axis_x, plot_w, 1);

    lv_label_set_text_fmt(s_bat_y_hi, "%u", hi);
    lv_label_set_text_fmt(s_bat_y_lo, "%u", lo);
    lv_obj_align_to(s_bat_y_hi, s_bat_axis_y, LV_ALIGN_OUT_LEFT_TOP, -4, -4);
    lv_obj_align_to(s_bat_y_lo, s_bat_axis_y, LV_ALIGN_OUT_LEFT_BOTTOM, -4, 4);

    bool h24 = settings_get()->clock_24h;
    char tbuf[16];
    time_t t0 = (time_t)ordered[0].time;
    struct tm tm0;
    localtime_r(&t0, &tm0);
    format_time(tbuf, sizeof(tbuf), (uint16_t)(tm0.tm_hour * 60 + tm0.tm_min), h24);
    lv_label_set_text(s_bat_x_left, tbuf);
    time_t t1 = (time_t)ordered[n - 1].time;
    struct tm tm1;
    localtime_r(&t1, &tm1);
    format_time(tbuf, sizeof(tbuf), (uint16_t)(tm1.tm_hour * 60 + tm1.tm_min), h24);
    lv_label_set_text(s_bat_x_right, tbuf);
    lv_obj_align_to(s_bat_x_left, s_bat_axis_x, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 2);
    lv_obj_align_to(s_bat_x_right, s_bat_axis_x, LV_ALIGN_OUT_BOTTOM_RIGHT, 0, 2);

    size_t srcs[CHART_POINTS];
    for (size_t i = 0; i < points; i++) {
        size_t src = n <= CHART_POINTS ? i : (i * (n - 1)) / (points - 1);
        srcs[i] = src;
        uint16_t mv = ordered[src].mv;
        int32_t x = points == 1 ? plot_x0 + plot_w / 2
                                : plot_x0 + (int32_t)(i * (plot_w - 1) / (points - 1));
        int32_t y = plot_y0 + plot_h - (int32_t)((uint32_t)(mv - lo) * plot_h / (hi - lo));
        s_bat_pts[i].x = x;
        s_bat_pts[i].y = y;
    }
    size_t segs = points > 1 ? points - 1 : 0;
    for (size_t i = 0; i < segs; i++) {
        s_bat_seg_pts[i][0] = s_bat_pts[i];
        s_bat_seg_pts[i][1] = s_bat_pts[i + 1];
        bool charging = false;
        for (size_t s = srcs[i]; s <= srcs[i + 1]; s++) {
            if (ordered[s].flags & BATTERY_FLAG_CHARGING) {
                charging = true;
                break;
            }
        }
        lv_obj_set_style_line_color(s_bat_segs[i], charging ? lv_color_hex(0x2EBD59) : UI_COLOR_ACCENT, 0);
        lv_line_set_points(s_bat_segs[i], s_bat_seg_pts[i], 2);
        lv_obj_set_hidden(s_bat_segs[i], false);
    }
    for (size_t i = segs; i < CHART_POINTS - 1; i++) {
        lv_obj_set_hidden(s_bat_segs[i], true);
    }
}

static void refresh(void)
{
    settings_t s = *settings_get();
    if (s_values[ROW_BRIGHTNESS]) {
        uint8_t cap = settings_brightness_cap(&s);
        if (cap < BRIGHTNESS_MIN) {
            cap = BRIGHTNESS_MIN;
        }
        uint8_t shown = s.brightness > cap ? cap : s.brightness;
        lv_label_set_text_fmt(s_values[ROW_BRIGHTNESS], "%d%%", shown);
        lv_slider_set_range(s_brightness_slider, BRIGHTNESS_MIN, cap);
        lv_slider_set_value(s_brightness_slider, shown, LV_ANIM_OFF);
    }
    if (s_values[ROW_TIMEOUT]) {
        lv_label_set_text_fmt(s_values[ROW_TIMEOUT], "%d s", s.screen_timeout_s);
    }
    if (s_values[ROW_SLEEP_COLOR]) {
        lv_label_set_text(s_values[ROW_SLEEP_COLOR], s.sleep_green ? "Green" : "Red");
    }
    if (s_values[ROW_SLEEP_START] && s_values[ROW_SLEEP_END]) {
        char buf[16];
        format_time(buf, sizeof(buf), s.sleep_start, s.clock_24h);
        lv_label_set_text(s_values[ROW_SLEEP_START], buf);
        format_time(buf, sizeof(buf), s.sleep_end, s.clock_24h);
        lv_label_set_text(s_values[ROW_SLEEP_END], buf);
        lv_obj_set_hidden(lv_obj_get_parent(s_values[ROW_SLEEP_START]), !s.sleep_schedule);
        lv_obj_set_hidden(lv_obj_get_parent(s_values[ROW_SLEEP_END]), !s.sleep_schedule);
    }
    for (row_id_t row = ROW_SLEEP_MODE; row < ROW_COUNT; row++) {
        if (s_values[row]) {
            lv_obj_set_state(s_values[row], LV_STATE_CHECKED, *toggle_field(&s, row));
        }
    }
    refresh_battery();
}

static void set_sleep_start(uint16_t minutes)
{
    settings_t s = *settings_get();
    s.sleep_start = minutes;
    settings_update(&s);
    refresh();
}

static void set_sleep_end(uint16_t minutes)
{
    settings_t s = *settings_get();
    s.sleep_end = minutes;
    settings_update(&s);
    refresh();
}

static void on_row(lv_event_t *e)
{
    row_id_t row = (row_id_t)(uintptr_t)lv_event_get_user_data(e);
    settings_t s = *settings_get();
    if (row == ROW_SLEEP_START) {
        time_picker_open("Sleep starts", s.sleep_start, set_sleep_start);
        return;
    }
    if (row == ROW_SLEEP_END) {
        time_picker_open("Sleep ends", s.sleep_end, set_sleep_end);
        return;
    }
    if (row == ROW_TIMEOUT) {
        s.screen_timeout_s = next_step(TIMEOUT_STEPS, sizeof(TIMEOUT_STEPS), s.screen_timeout_s);
    } else if (row == ROW_SLEEP_COLOR) {
        s.sleep_green = !s.sleep_green;
    } else {
        bool *field = toggle_field(&s, row);
        *field = !*field;
    }
    settings_update(&s);
    refresh();
}

static void on_brightness(lv_event_t *e)
{
    int32_t value = lv_slider_get_value(s_brightness_slider);
    value = (value + BRIGHTNESS_STEP / 2) / BRIGHTNESS_STEP * BRIGHTNESS_STEP;
    settings_apply_brightness((uint8_t)value, lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED);
    const settings_t *s = settings_get();
    uint8_t cap = settings_brightness_cap(s);
    uint8_t shown = s->brightness > cap ? cap : s->brightness;
    lv_label_set_text_fmt(s_values[ROW_BRIGHTNESS], "%d%%", shown);
}

static void end_confirm(confirm_row_t *c)
{
    if (c->timer) {
        lv_timer_delete(c->timer);
        c->timer = NULL;
    }
    lv_label_set_text(c->label, c->text);
}

static void on_confirm_timeout(lv_timer_t *t)
{
    end_confirm(lv_timer_get_user_data(t));
}

static void on_confirm_row(lv_event_t *e)
{
    confirm_row_t *c = lv_event_get_user_data(e);
    if (!c->timer) {
        lv_label_set_text(c->label, c->confirm_text);
        c->timer = lv_timer_create(on_confirm_timeout, CONFIRM_MS, c);
        return;
    }
    end_confirm(c);
    lv_label_set_text(c->label, c->done_text);
    if (c->cb) {
        c->cb();
    }
}

static void phone_row_label(const char *text)
{
    if (s_phone_label) {
        lv_label_set_text(s_phone_label, text);
    }
}

static void clear_phone_confirm(void)
{
    if (s_phone_confirm_timer) {
        lv_timer_delete(s_phone_confirm_timer);
        s_phone_confirm_timer = NULL;
    }
}

static void refresh_phone_row(void)
{
    clear_phone_confirm();
    s_phone_waiting = false;
    phone_row_label(s_phone_paired ? "Forget iPhone" : "Pair phone");
}

static void on_phone_confirm_timeout(lv_timer_t *t)
{
    (void)t;
    s_phone_confirm_timer = NULL;
    refresh_phone_row();
}

static void on_phone_row(lv_event_t *e)
{
    (void)e;
    if (s_phone_paired) {
        if (!s_phone_confirm_timer) {
            phone_row_label("Tap again to forget");
            s_phone_confirm_timer = lv_timer_create(on_phone_confirm_timeout, CONFIRM_MS, NULL);
            return;
        }
        clear_phone_confirm();
        s_phone_paired = false;
        phone_row_label("Pair phone");
        if (s_forget_cb) {
            s_forget_cb();
        }
        return;
    }
    if (s_phone_waiting) {
        refresh_phone_row();
        if (s_cancel_pair_cb) {
            s_cancel_pair_cb();
        }
        return;
    }
    s_phone_waiting = true;
    phone_row_label("Waiting...");
    if (s_pair_cb) {
        s_pair_cb();
    }
}

static void style_scroll_page(lv_obj_t *page)
{
    lv_obj_set_scrollable(page, true);
    lv_obj_set_scroll_dir(page, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(page, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_pad_top(page, 16, 0);
    lv_obj_set_style_pad_bottom(page, 24, 0);
    lv_obj_set_style_pad_row(page, 8, 0);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(page, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
}

static lv_obj_t *add_row(const char *name, lv_event_cb_t cb, void *user_data)
{
    lv_obj_t *row = lv_obj_create(s_build);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, CONTENT_W, ROW_H);
    lv_obj_set_style_bg_color(row, UI_COLOR_BUTTON, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(0x484848), LV_STATE_PRESSED);
    lv_obj_set_style_radius(row, 12, 0);
    lv_obj_set_style_pad_hor(row, 12, 0);
    lv_obj_set_clickable(row, true);
    lv_obj_set_gesture_bubble(row, true);
    lv_obj_set_scrollable(row, false);
    if (cb) {
        lv_obj_add_event_cb(row, cb, LV_EVENT_SHORT_CLICKED, user_data);
    }

    lv_obj_t *label = ui_label(row, &lv_font_montserrat_16, lv_color_white());
    lv_label_set_text(label, name);
    lv_obj_align(label, LV_ALIGN_LEFT_MID, 0, 0);
    return row;
}

static void add_value_row(const char *name, row_id_t id)
{
    lv_obj_t *row = add_row(name, on_row, (void *)(uintptr_t)id);
    s_values[id] = ui_label(row, &lv_font_montserrat_16, UI_COLOR_ACCENT);
    lv_obj_align(s_values[id], LV_ALIGN_RIGHT_MID, 0, 0);
}

static void add_brightness_row(void)
{
    lv_obj_t *row = add_row("Brightness", NULL, NULL);
    lv_obj_set_height(row, SLIDER_ROW_H);
    lv_obj_set_clickable(row, false);
    lv_obj_align(lv_obj_get_child(row, 0), LV_ALIGN_TOP_LEFT, 0, 10);

    s_values[ROW_BRIGHTNESS] = ui_label(row, &lv_font_montserrat_16, UI_COLOR_ACCENT);
    lv_obj_align(s_values[ROW_BRIGHTNESS], LV_ALIGN_TOP_RIGHT, 0, 10);

    lv_obj_t *slider = lv_slider_create(row);
    lv_slider_set_range(slider, BRIGHTNESS_MIN, 100);
    lv_obj_set_size(slider, CONTENT_W - 24 - 16, 8);
    lv_obj_align(slider, LV_ALIGN_BOTTOM_MID, 0, -14);
    lv_obj_set_style_bg_color(slider, lv_color_hex(0x5A5A5A), LV_PART_MAIN);
    lv_obj_set_style_bg_color(slider, UI_COLOR_ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(slider, lv_color_white(), LV_PART_KNOB);
    lv_obj_set_style_pad_all(slider, 6, LV_PART_KNOB);
    lv_obj_set_ext_click_area(slider, 14);
    lv_obj_add_event_cb(slider, on_brightness, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(slider, on_brightness, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(slider, on_brightness, LV_EVENT_PRESS_LOST, NULL);
    s_brightness_slider = slider;
}

static void add_toggle_row(const char *name, row_id_t id)
{
    lv_obj_t *row = add_row(name, on_row, (void *)(uintptr_t)id);
    lv_obj_t *sw = lv_switch_create(row);
    lv_obj_set_size(sw, 40, 22);
    lv_obj_set_style_bg_color(sw, lv_color_hex(0x5A5A5A), LV_PART_MAIN);
    lv_obj_set_style_bg_color(sw, UI_COLOR_ACCENT, LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_clickable(sw, false);
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, 0, 0);
    s_values[id] = sw;
}

static void add_confirm_row(confirm_row_t *c)
{
    lv_obj_t *row = add_row("", on_confirm_row, c);
    c->label = lv_obj_get_child(row, 0);
    lv_label_set_text(c->label, c->text);
    lv_obj_set_style_text_color(c->label, lv_palette_main(LV_PALETTE_RED), 0);
    lv_obj_align(c->label, LV_ALIGN_CENTER, 0, 0);
}

static void add_status_row(const char *name, lv_obj_t **value_out)
{
    lv_obj_t *row = add_row(name, NULL, NULL);
    lv_obj_set_clickable(row, false);
    *value_out = ui_label(row, &lv_font_montserrat_16, UI_COLOR_ACCENT);
    lv_obj_align(*value_out, LV_ALIGN_RIGHT_MID, 0, 0);
}

static void add_heading(const char *text)
{
    lv_obj_t *heading = ui_label(s_build, &lv_font_montserrat_16, UI_COLOR_ACCENT);
    lv_label_set_text(heading, text);
}

static void on_open_page(lv_event_t *e)
{
    page_id_t page = (page_id_t)(uintptr_t)lv_event_get_user_data(e);
    if (page >= PAGE_COUNT || !s_sub[page]) {
        return;
    }
    if (page == PAGE_BATTERY) {
        refresh_battery();
    } else {
        refresh();
    }
    lv_obj_scroll_to_y(s_sub[page], 0, LV_ANIM_OFF);
    ui_show_overlay(s_sub[page]);
}

static void add_menu_row(const char *name, page_id_t page)
{
    lv_obj_t *row = add_row(name, on_open_page, (void *)(uintptr_t)page);
    lv_obj_t *arrow = ui_label(row, &lv_font_montserrat_16, UI_COLOR_DIM);
    lv_label_set_text(arrow, LV_SYMBOL_RIGHT);
    lv_obj_align(arrow, LV_ALIGN_RIGHT_MID, 0, 0);
}

static lv_obj_t *make_subpage(const char *title)
{
    lv_obj_t *scr = ui_screen_create();
    style_scroll_page(scr);
    ui_on_swipe(scr, LV_EVENT_GESTURE_RIGHT, ui_close_overlay);
    s_build = scr;
    add_heading(title);
    return scr;
}

static lv_obj_t *axis_line(lv_obj_t *parent)
{
    lv_obj_t *line = lv_obj_create(parent);
    lv_obj_remove_style_all(line);
    lv_obj_set_style_bg_color(line, lv_color_hex(0x6A6A6A), 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(line, false);
    return line;
}

static void build_battery_page(void)
{
    s_sub[PAGE_BATTERY] = make_subpage("Battery");
    add_toggle_row("Power saver", ROW_POWER_SAVE);
    add_status_row("Charge", &s_bat_percent);
    add_status_row("Voltage", &s_bat_voltage);
    add_status_row("State", &s_bat_state);
    // Count of logged voltage samples (about one every 5 minutes).
    add_status_row("Samples", &s_bat_samples);

    lv_obj_t *card = lv_obj_create(s_build);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, CONTENT_W, CHART_H + 36);
    lv_obj_set_style_bg_color(card, UI_COLOR_BUTTON, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 12, 0);
    lv_obj_set_style_pad_all(card, 12, 0);
    lv_obj_set_scrollable(card, false);

    lv_obj_t *title = ui_label(card, &lv_font_montserrat_14, UI_COLOR_DIM);
    lv_label_set_text(title, "mV - green is charging");
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 0, 0);

    s_bat_chart = lv_obj_create(card);
    lv_obj_remove_style_all(s_bat_chart);
    lv_obj_set_size(s_bat_chart, CONTENT_W - 24, CHART_H);
    lv_obj_align(s_bat_chart, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_scrollable(s_bat_chart, false);
    // mV labels sit left of the axis; keep them from being clipped by the plot box.
    lv_obj_add_flag(s_bat_chart, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    lv_obj_add_flag(card, LV_OBJ_FLAG_OVERFLOW_VISIBLE);

    s_bat_axis_y = axis_line(s_bat_chart);
    s_bat_axis_x = axis_line(s_bat_chart);

    s_bat_y_hi = ui_label(s_bat_chart, &lv_font_montserrat_14, UI_COLOR_DIM);
    s_bat_y_lo = ui_label(s_bat_chart, &lv_font_montserrat_14, UI_COLOR_DIM);
    s_bat_x_left = ui_label(s_bat_chart, &lv_font_montserrat_14, UI_COLOR_DIM);
    s_bat_x_right = ui_label(s_bat_chart, &lv_font_montserrat_14, UI_COLOR_DIM);

    for (size_t i = 0; i < CHART_POINTS - 1; i++) {
        lv_obj_t *seg = lv_line_create(s_bat_chart);
        lv_obj_set_style_line_width(seg, 2, 0);
        lv_obj_set_style_line_color(seg, UI_COLOR_ACCENT, 0);
        lv_obj_set_style_line_rounded(seg, true, 0);
        lv_obj_set_hidden(seg, true);
        s_bat_segs[i] = seg;
    }

    s_bat_empty = ui_label(s_bat_chart, &lv_font_montserrat_14, UI_COLOR_DIM);
    lv_label_set_text(s_bat_empty, "No samples yet");
    lv_obj_center(s_bat_empty);
}

static void build_pages(void)
{
    s_sub[PAGE_GENERAL] = make_subpage("General");
    add_toggle_row("Do not disturb", ROW_DND);
    add_toggle_row("Buzz on notify", ROW_NOTIFY_VIBRATE);
    add_toggle_row("Touch feedback", ROW_TOUCH_FEEDBACK);
    add_toggle_row("24-hour clock", ROW_CLOCK_24H);

    s_sub[PAGE_DISPLAY] = make_subpage("Display");
    add_brightness_row();
    add_value_row("Screen timeout", ROW_TIMEOUT);
    add_toggle_row("Raise to wake", ROW_RAISE_TO_WAKE);
    add_toggle_row("Tap to wake", ROW_TAP_TO_WAKE);

    s_sub[PAGE_SLEEP] = make_subpage("Sleep");
    add_toggle_row("Sleep mode", ROW_SLEEP_MODE);
    add_value_row("Colour", ROW_SLEEP_COLOR);
    add_toggle_row("Schedule", ROW_SLEEP_SCHEDULE);
    add_value_row("Starts", ROW_SLEEP_START);
    add_value_row("Ends", ROW_SLEEP_END);

    build_battery_page();

    s_sub[PAGE_CONNECTIVITY] = make_subpage("Connectivity");
    add_toggle_row("Bluetooth", ROW_BLUETOOTH);
    lv_obj_t *phone_row = add_row("", on_phone_row, NULL);
    s_phone_label = lv_obj_get_child(phone_row, 0);
    lv_obj_set_style_text_color(s_phone_label, lv_palette_main(LV_PALETTE_RED), 0);
    lv_obj_align(s_phone_label, LV_ALIGN_CENTER, 0, 0);
    refresh_phone_row();
}

void settings_screen_create(lv_obj_t *parent)
{
    s_page = parent;
    style_scroll_page(s_page);
    s_build = s_page;

    add_heading(LV_SYMBOL_SETTINGS " Settings");
    add_menu_row("General", PAGE_GENERAL);
    add_menu_row("Display", PAGE_DISPLAY);
    add_menu_row("Sleep", PAGE_SLEEP);
    add_menu_row("Battery", PAGE_BATTERY);
    add_menu_row("Connectivity", PAGE_CONNECTIVITY);

    add_confirm_row(&s_reset);

    s_about = ui_label(s_page, &lv_font_montserrat_14, UI_COLOR_DIM);
    lv_obj_set_width(s_about, CONTENT_W);
    lv_obj_set_style_text_align(s_about, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(s_about, s_about_text);

    build_pages();
    refresh();
}

void settings_screen_on_show(void)
{
    lv_obj_scroll_to_y(s_page, 0, LV_ANIM_OFF);
    refresh();
}

void settings_screen_set_about(const char *text)
{
    snprintf(s_about_text, sizeof(s_about_text), "%s", text);
    if (s_about) {
        lv_label_set_text(s_about, s_about_text);
    }
}

void settings_screen_set_phone_paired(bool paired)
{
    if (s_phone_paired == paired) {
        return;
    }
    s_phone_paired = paired;
    refresh_phone_row();
}

void settings_screen_phone_pair_ended(void)
{
    if (!s_phone_paired) {
        refresh_phone_row();
    }
}

void settings_screen_on_forget(void (*cb)(void))
{
    s_forget_cb = cb;
}

void settings_screen_on_pair(void (*cb)(void))
{
    s_pair_cb = cb;
}

void settings_screen_on_cancel_pair(void (*cb)(void))
{
    s_cancel_pair_cb = cb;
}

void settings_screen_on_factory_reset(void (*cb)(void))
{
    s_reset.cb = cb;
}
