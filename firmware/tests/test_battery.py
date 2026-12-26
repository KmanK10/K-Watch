"""Run the real battery code against the logged discharge, without ESP32 hardware.

Usage: python3 -m unittest discover -s tests
Requires a host C compiler (CC, or cc).
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "src"
DATA = ROOT / "tests/data/discharge_2026-12-14.csv"

sys.path.insert(0, str(ROOT / "tools"))
import battery_curve  # noqa: E402

PMU_STUBS = {
    "esp_err.h": """
        #pragma once
        typedef int esp_err_t;
        #define ESP_OK 0
        #define ESP_FAIL -1
        #define ESP_ERR_NO_MEM 0x101
        static inline const char *esp_err_to_name(esp_err_t e) { (void)e; return ""; }
    """,
    "esp_log.h": """
        #define ESP_LOGE(tag, ...) ((void)(tag))
        #define ESP_LOGW(tag, ...) ((void)(tag))
        #define ESP_LOGI(tag, ...) ((void)(tag))
    """,
    "esp_timer.h": """
        #include <stdint.h>
        int64_t esp_timer_get_time(void);
    """,
    "freertos/FreeRTOS.h": "#define portMAX_DELAY 0xffffffffu\n",
    "freertos/semphr.h": """
        typedef int *SemaphoreHandle_t;
        SemaphoreHandle_t xSemaphoreCreateMutex(void);
        void xSemaphoreTake(SemaphoreHandle_t m, unsigned wait);
        void xSemaphoreGive(SemaphoreHandle_t m);
    """,
    "driver/i2c_master.h": """
        #pragma once
        typedef void *i2c_master_dev_handle_t;
    """,
}

GAUGE_TEST = r"""
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "battery_gauge.h"
#include "battery_guard.h"

#define MIN 60000LL

static int step(battery_gauge_t *g, int64_t *now, int64_t dt, battery_gauge_input_t in)
{
    *now += dt;
    return battery_gauge_update(g, &in, *now);
}

static void curve(void)
{
    assert(battery_curve_percent(0) == 0 && battery_curve_percent(3300) == 0);
    assert(battery_curve_percent(4206) == 100 && battery_curve_percent(5000) == 100);
    assert(battery_curve_percent(3902) == 50 && battery_curve_percent(3587) == 10);
    for (int mv = 3000; mv < 4300; mv++) {
        float up = battery_curve_percent(mv + 1) - battery_curve_percent(mv);
        assert(up >= 0 && up < 2);
    }
}

// A dip on the flattest part of the curve, where 30 mV is worth over 10%.
static void sag(void)
{
    battery_gauge_t g = {0};
    int64_t now = 0;
    battery_gauge_input_t rest = {.mv = 4049}, dip = {.mv = 4019}, lit = {.mv = 4019, .loaded = true};
    assert(step(&g, &now, 0, rest) == 75);
    for (int i = 0; i < 6; i++) step(&g, &now, 5 * MIN, rest);
    for (int i = 0; i < 10; i++) assert(step(&g, &now, 1000, lit) == 75);    // screen wake
    for (int i = 0; i < 5; i++) assert(step(&g, &now, 200, dip) == 75);     // radio burst
    for (int i = 0; i < 300; i++) assert(step(&g, &now, 1000, lit) >= 74);  // 5 min of flashlight
    int before = step(&g, &now, 1000, rest);
    // One bad 5-minute sample moves it a little, never by the full amount, and it never goes back up.
    int after = step(&g, &now, 5 * MIN, dip);
    assert(after >= before - 3);
    for (int i = 0; i < 12; i++) {
        int p = step(&g, &now, 5 * MIN, rest);
        assert(p <= after);
        after = p;
    }
}

// Even a large lasting drop eases in at no more than half a percent a minute.
static void drop(void)
{
    battery_gauge_t g = {0};
    int64_t now = 0;
    step(&g, &now, 0, (battery_gauge_input_t){.mv = 4049});
    int last = step(&g, &now, 20 * MIN, (battery_gauge_input_t){.mv = 4049});
    assert(last == 75);
    for (int i = 0; i < 20; i++) {
        int p = step(&g, &now, 5 * MIN, (battery_gauge_input_t){.mv = 3802});
        assert(p <= last && p >= last - 3);
        last = p;
    }
    assert(last >= 25 && last <= 27);
}

// The first reading comes from a busy boot; it is corrected upwards, then held.
static void boot(void)
{
    battery_gauge_t g = {0};
    int64_t now = 0;
    assert(step(&g, &now, 0, (battery_gauge_input_t){.mv = 3880}) <= 40);
    step(&g, &now, 5 * MIN, (battery_gauge_input_t){.mv = 3902});
    int p = step(&g, &now, 4 * MIN, (battery_gauge_input_t){.mv = 3902});
    assert(p >= 49 && p <= 50);
    for (int i = 0; i < 20; i++) assert(step(&g, &now, 5 * MIN, (battery_gauge_input_t){.mv = 4000}) <= p);
}

static void charge(void)
{
    battery_gauge_t g = {0};
    int64_t now = 0;
    battery_gauge_input_t in = {.mv = 3500};
    int last = step(&g, &now, 0, in);
    for (int i = 0; i < 4; i++) last = step(&g, &now, 5 * MIN, in);
    assert(last == 4);

    // Plugging in lifts the voltage at once; the percent climbs from where it was.
    in.external_power = in.charging = true;
    for (int m = 0; m < 260; m++) {
        in.mv = 3700 + m * 3 > 4200 ? 4200 : 3700 + m * 3;
        if (m % 50 == 25) in.mv -= 60;   // charge noise
        int p = step(&g, &now, MIN, in);
        assert(p >= last && p <= last + 1 && p <= 99);
        last = p;
    }
    assert(last >= 95);
    // However high it reads, 100% waits for the charger to finish.
    in.mv = 4260;
    for (int m = 0; m < 120; m++) last = step(&g, &now, MIN, in);
    assert(last == 99);
    in.charging = false;
    in.charge_done = true;
    assert(step(&g, &now, MIN, in) == 100);
    // Topping up again later stays at 100.
    in.charge_done = false;
    in.charging = true;
    assert(step(&g, &now, MIN, in) == 100);

    // Unplugged: the cell relaxes and the percent eases down instead of jumping.
    in = (battery_gauge_input_t){.mv = 4150};
    last = 100;
    for (int i = 0; i < 60; i++) {
        int p = step(&g, &now, MIN, in);
        assert(p <= last && p >= last - 1);
        last = p;
    }
    assert(last == 97 || last == 98);
}

// 0% is only shown once the voltage is really below empty, and charging clears it.
static void empty(void)
{
    battery_gauge_t g = {0};
    int64_t now = 0;
    assert(step(&g, &now, 0, (battery_gauge_input_t){.mv = 3301}) == 1);
    for (int i = 0; i < 10; i++) assert(step(&g, &now, 5 * MIN, (battery_gauge_input_t){.mv = 3301}) == 1);
    assert(step(&g, &now, MIN, (battery_gauge_input_t){.mv = 3299}) == 0);
    assert(step(&g, &now, MIN, (battery_gauge_input_t){.mv = 3310}) == 0);
    assert(step(&g, &now, MIN, (battery_gauge_input_t){.mv = 3310, .external_power = true}) >= 1);

    // A deep dip at a healthy percent is not empty.
    g = (battery_gauge_t){0};
    step(&g, &now, 0, (battery_gauge_input_t){.mv = 3902});
    step(&g, &now, 20 * MIN, (battery_gauge_input_t){.mv = 3902});
    assert(step(&g, &now, 1000, (battery_gauge_input_t){.mv = 3250, .loaded = true}) >= 49);
}

static battery_guard_action_t guard(battery_guard_t *g, int64_t now, int mv, bool usb)
{
    battery_guard_input_t in = {.fresh = true, .external_power = usb, .mv = mv};
    return battery_guard_update(g, &in, 3300, now);
}

static void shutdown_guard(void)
{
    // Polled when asked: warns after a minute, turns off 10 s later, and keeps asking for it.
    battery_guard_t g = {0};
    int64_t now = 0;
    assert(guard(&g, now, 3500, false) == BATTERY_GUARD_NONE && g.next_check_ms == 5 * MIN);
    now = g.next_check_ms;
    assert(guard(&g, now, 3390, false) == BATTERY_GUARD_NONE && g.next_check_ms == now + MIN);
    now = g.next_check_ms;
    int64_t low = now;
    battery_guard_action_t a;
    while ((a = guard(&g, now, 3299, false)) == BATTERY_GUARD_NONE) now = g.next_check_ms;
    assert(a == BATTERY_GUARD_WARN && now - low == MIN);
    int64_t warned = now;
    now = g.next_check_ms;
    while ((a = guard(&g, now, 3310, false)) == BATTERY_GUARD_NONE) now = g.next_check_ms;
    assert(a == BATTERY_GUARD_POWER_OFF && now - warned == BATTERY_GUARD_NOTICE_MS);
    assert(guard(&g, now + 1000, 3290, false) == BATTERY_GUARD_POWER_OFF);

    // 3300 exactly is not low, and one reading above starts the minute again.
    g = (battery_guard_t){0};
    for (now = 0; now < 60 * MIN; now += 10000) {
        assert(guard(&g, now, now % 50000 ? 3200 : 3300, false) == BATTERY_GUARD_NONE);
    }
    // A dip under a minute never warns, however often it is read.
    g = (battery_guard_t){0};
    for (now = 0; now < MIN; now += 10) assert(guard(&g, now, 3100, false) == BATTERY_GUARD_NONE);
    assert(guard(&g, now, 3350, false) == BATTERY_GUARD_NONE);
    assert(guard(&g, now + 10, 3100, false) == BATTERY_GUARD_NONE);
    // Two readings far apart are not enough.
    g = (battery_guard_t){0};
    assert(guard(&g, 0, 3200, false) == BATTERY_GUARD_NONE);
    assert(guard(&g, 10 * MIN, 3200, false) == BATTERY_GUARD_NONE);

    // Never on USB, and plugging in during the wait starts over.
    g = (battery_guard_t){0};
    for (now = 0; now < 60 * MIN; now += 10000) assert(guard(&g, now, 3000, true) == BATTERY_GUARD_NONE);
    for (int i = 0; i < 6; i++, now += 10000) assert(guard(&g, now, 3200, false) == BATTERY_GUARD_NONE);
    assert(guard(&g, now, 3200, true) == BATTERY_GUARD_NONE);
    assert(guard(&g, now + 1000, 3200, false) == BATTERY_GUARD_NONE);

    // Plugging in during the notice cancels it, even at the last moment.
    g = (battery_guard_t){0};
    for (now = 0; guard(&g, now, 3200, false) != BATTERY_GUARD_WARN; now += 10000) {}
    assert(guard(&g, now + 60000, 3200, true) == BATTERY_GUARD_CANCEL && !g.warned);
    assert(guard(&g, now + 61000, 3200, false) == BATTERY_GUARD_NONE);

    // A failed read never turns it off: whether USB is plugged in is unknown.
    g = (battery_guard_t){0};
    for (now = 0; guard(&g, now, 3200, false) != BATTERY_GUARD_WARN; now += 10000) {}
    battery_guard_input_t stale = {.fresh = false, .mv = 3200};
    assert(battery_guard_update(&g, &stale, 3300, now + 60000) == BATTERY_GUARD_NONE);
    assert(guard(&g, now + 61000, 3200, false) == BATTERY_GUARD_POWER_OFF);

    // A ringing alarm holds the notice back until it is answered.
    g = (battery_guard_t){0};
    battery_guard_input_t ringing = {.fresh = true, .mv = 3200, .busy = true};
    for (now = 0; now < 3 * MIN; now += 10000) {
        assert(battery_guard_update(&g, &ringing, 3300, now) == BATTERY_GUARD_NONE);
    }
    assert(guard(&g, now, 3200, false) == BATTERY_GUARD_WARN);
}

// Replays "hours mv" lines; prints "hours percent" and then "off hours mv".
static void replay(void)
{
    battery_gauge_t gauge = {0};
    battery_guard_t g = {0};
    double h0 = -1, h1;
    int mv0 = 0, mv1;
    while (scanf("%lf %d", &h1, &mv1) == 2) {
        int64_t t1 = llround(h1 * 3600000);
        if (h0 >= 0) {
            // Between two logged samples the guard polls faster; use the straight line between them.
            int64_t t0 = llround(h0 * 3600000);
            while (g.next_check_ms < t1) {
                int64_t t = g.next_check_ms < t0 ? t0 : g.next_check_ms;
                int mv = mv0 + (int)lround((double)(mv1 - mv0) * (t - t0) / (t1 - t0));
                battery_gauge_update(&gauge, &(battery_gauge_input_t){.mv = mv}, t);
                if (guard(&g, t, mv, false) == BATTERY_GUARD_POWER_OFF) {
                    int p = battery_gauge_update(&gauge, &(battery_gauge_input_t){.mv = mv}, t);
                    printf("%f %d\noff %f %d\n", t / 3600000.0, p, t / 3600000.0, mv);
                    return;
                }
            }
        }
        printf("%f %d\n", h1, battery_gauge_update(&gauge, &(battery_gauge_input_t){.mv = mv1}, t1));
        h0 = h1;
        mv0 = mv1;
    }
}

int main(int argc, char **argv)
{
    (void)argv;
    if (argc > 1) {
        replay();
        return 0;
    }
    curve();
    sag();
    drop();
    boot();
    charge();
    empty();
    shutdown_guard();
    return 0;
}
"""

LIFE_TEST = r"""
#include <assert.h>
#include <stdio.h>
#include "battery_life.h"
#include "settings.h"

static settings_t s = {.brightness = 60, .raise_to_wake = true, .tap_to_wake = true, .bluetooth = true};
const settings_t *settings_get(void) { return &s; }

int main(void)
{
    assert(battery_life_days(-1) == 0 && battery_life_days(0) == 0);
    float full = battery_life_days(100) * 24;
    printf("%f\n", full);
    assert(battery_life_days(50) * 24 > full / 2 - 0.01f && battery_life_days(50) * 24 < full / 2 + 0.01f);
    // Other modes are only relative estimates; check the order.
    s.brightness = 100;
    assert(battery_life_days(100) * 24 < full);
    s.brightness = 60;
    s.bluetooth = false;
    float no_radio = battery_life_days(100) * 24;
    s.bluetooth = true;
    s.sleep_mode = true;
    float sleep = battery_life_days(100) * 24;
    s.sleep_mode = false;
    s.power_save = true;
    float saver = battery_life_days(100) * 24;
    assert(full < no_radio && no_radio < sleep && sleep < saver);
    return 0;
}
"""

PMU_TEST = r"""
#include <assert.h>
#include <string.h>
#include "i2c_bus.h"
#include "pmu.h"
#include "freertos/semphr.h"

static uint8_t regs[256];
static int fail_read = -1;
static int64_t now_us;
static int locked;

int64_t esp_timer_get_time(void) { return now_us; }
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return &locked; }
void xSemaphoreTake(SemaphoreHandle_t m, unsigned wait) { (void)wait; assert(*m == 0); *m = 1; }
void xSemaphoreGive(SemaphoreHandle_t m) { assert(*m == 1); *m = 0; }
i2c_master_dev_handle_t i2c_bus_add_main(uint8_t addr) { assert(addr == 0x34); return regs; }
esp_err_t i2c_reg_read(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *buf, size_t len)
{
    assert(dev == regs);
    if (reg == fail_read) return ESP_FAIL;
    memcpy(buf, regs + reg, len);
    return ESP_OK;
}
esp_err_t i2c_reg_write(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t val)
{
    assert(dev == regs);
    regs[reg] = val;
    return ESP_OK;
}
esp_err_t i2c_reg_update(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t mask, uint8_t val)
{
    return i2c_reg_write(dev, reg, (regs[reg] & ~mask) | (val & mask));
}

static pmu_status_t read(int minutes, uint8_t st1, uint8_t st2, int mv)
{
    pmu_status_t s;
    memset(&s, 0xA5, sizeof(s));
    now_us += minutes * 60000000LL;
    regs[0] = st1;
    regs[1] = st2;
    regs[0x34] = mv >> 8;
    regs[0x35] = mv & 0xFF;
    pmu_get_status(&s);
    assert(locked == 0);
    return s;
}

#define BAT 0x08
#define VBUS 0x20
#define CHARGING 0x20
#define DISCHARGING 0x40
#define VBUS_LIMITED 0x08

int main(void)
{
    regs[3] = 0x4A;
    fail_read = 0;
    pmu_status_t s;
    assert(pmu_init() == ESP_OK);
    pmu_get_status(&s);
    assert(!s.fresh && s.battery_percent == -1 && s.battery_mv == 0);   // nothing read yet
    fail_read = -1;

    regs[0xA4] = 3;   // the chip's own percent is not used
    s = read(0, BAT, DISCHARGING, 3902);
    assert(s.fresh && s.battery_present && !s.usb_connected && !s.external_power && !s.charging);
    assert(s.battery_mv == 3902 && s.battery_percent == 50);

    // A failed or impossible reading keeps the old values and says so.
    fail_read = 0;
    s = read(1, BAT, DISCHARGING, 3200);
    assert(!s.fresh && s.battery_mv == 3902 && s.battery_percent == 50);
    fail_read = 0x34;
    s = read(1, BAT | VBUS, 0, 3200);
    assert(!s.fresh && s.external_power && s.battery_mv == 3902 && s.battery_percent == 50);
    fail_read = -1;
    s = read(1, BAT, DISCHARGING, 0);
    assert(!s.fresh && s.battery_mv == 3902 && s.battery_percent == 50);

    // A weak charger is not "USB connected", but the watch is still not on battery.
    s = read(1, BAT | VBUS, VBUS_LIMITED | DISCHARGING, 3200);
    assert(s.fresh && !s.usb_connected && s.external_power);

    s = read(1, BAT | VBUS, CHARGING | 2, 3950);
    assert(s.usb_connected && s.external_power && s.charging && s.battery_percent >= 50);
    s = read(1, BAT | VBUS, 4, 4200);
    assert(s.usb_connected && !s.charging && s.battery_percent == 100);

    s = read(1, 0, 0, 0);
    assert(s.fresh && !s.battery_present && s.battery_percent == -1 && s.battery_mv == 0);
    s = read(1, BAT, DISCHARGING, 3587);   // a different battery starts over
    assert(s.battery_percent == 10);

    // Readings with the backlight on barely count.
    s = read(20, BAT, DISCHARGING, 3587);
    pmu_set_backlight_power(true);
    s = read(1, BAT, DISCHARGING, 3500);
    assert(s.battery_percent == 10);

    regs[0x10] = 0x30;
    pmu_power_off();
    assert(regs[0x10] == 0x31);
    return 0;
}
"""


class BatteryTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.tmp = Path(tmp.name)
        cls.gauge = cls.build("gauge", GAUGE_TEST, ["hal/battery_gauge.c", "battery_guard.c"])
        cls.hours, cls.mv = battery_curve.load(DATA)

    @classmethod
    def build(cls, name, harness, sources, stubs=None, defines=()):
        inc = cls.tmp / f"{name}-include"
        inc.mkdir()
        for path, content in (stubs or {}).items():
            (inc / path).parent.mkdir(parents=True, exist_ok=True)
            (inc / path).write_text(content)
        test = cls.tmp / f"{name}.c"
        test.write_text(harness)
        exe = cls.tmp / name
        subprocess.run([
            os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra", "-Werror", *defines, f"-I{inc}",
            f"-I{SRC}", f"-I{SRC / 'hal'}", *[str(SRC / s) for s in sources], str(test), "-lm", "-o", str(exe),
        ], check=True)
        return exe

    def replay(self):
        lines = "".join(f"{h} {v}\n" for h, v in zip(self.hours, self.mv))
        out = subprocess.run([self.gauge, "replay"], input=lines, capture_output=True, text=True, check=True)
        *rows, off = out.stdout.splitlines()
        self.assertTrue(off.startswith("off "), "the replay never shut down")
        points = [(float(h), int(p)) for h, p in (r.split() for r in rows)]
        return points, float(off.split()[1]), int(off.split()[2])

    def test_curve_matches_the_logged_run(self):
        text = (SRC / "hal/battery_gauge.c").read_text().replace("BATTERY_GAUGE_EMPTY_MV, 0}", "3300, 0}")
        table = [(int(a), int(b)) for a, b in re.findall(r"\{(\d{4}), +(\d+)\}", text)]
        self.assertEqual(table, battery_curve.curve(self.hours, self.mv)[1])
        header = (SRC / "hal/battery_gauge.h").read_text()
        self.assertIn(f"#define BATTERY_GAUGE_EMPTY_MV {battery_curve.EMPTY_MV}\n", header)

    def test_gauge_and_guard(self):
        subprocess.run([self.gauge], check=True)

    def test_replayed_percent_follows_remaining_runtime(self):
        points, off_h, _ = self.replay()
        errors = [p - 100 * max(0, 1 - h / off_h) for h, p in points]
        self.assertLess(max(map(abs, errors)), 4)
        self.assertLess(sum(map(abs, errors)) / len(errors), 1.2)
        steps = [a[1] - b[1] for a, b in zip(points, points[1:])]
        self.assertGreaterEqual(min(steps), 0)
        self.assertLessEqual(max(steps), 3)
        self.assertEqual(points[0][1], 100)
        self.assertEqual(points[-1][1], 0)

    def test_replayed_shutdown(self):
        _, off_h, off_mv = self.replay()
        full = battery_curve.runtime_to_empty(self.hours, self.mv)
        self.assertGreater(off_h, full)
        self.assertLess(off_h - full, 3 / 60)
        self.assertGreater(off_mv, 3280)

    def test_time_remaining(self):
        exe = self.build("life", LIFE_TEST, ["battery_life.c"])
        out = subprocess.run([exe], capture_output=True, text=True, check=True)
        full = float(out.stdout)
        self.assertAlmostEqual(full, battery_curve.runtime_to_empty(self.hours, self.mv), delta=0.1)
        points, off_h, _ = self.replay()
        worst = max(abs(full * p / 100 - (off_h - h)) for h, p in points)
        self.assertLess(worst, 1.25)

    def test_pmu_driver(self):
        exe = self.build("pmu", PMU_TEST, ["hal/pmu.c", "hal/battery_gauge.c"], PMU_STUBS, ["-DBOARD_TWATCH_S3"])
        subprocess.run([exe], check=True)


if __name__ == "__main__":
    unittest.main()
