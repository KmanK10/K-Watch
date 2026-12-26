"""Turns a logged discharge run into the voltage curve in src/hal/battery_gauge.c.

Usage: python3 tools/battery_curve.py tests/data/discharge_2026-12-14.csv

Percent is defined as the share of runtime left before the voltage reaches EMPTY_MV, so on a
steady load it falls in a straight line. The CSV needs elapsed_h and voltage_mv; rows without
elapsed_h (logged on the charger) are skipped.
"""
import csv
import sys

EMPTY_MV = 3300
PERCENTS = [100, 99, 98, 97, *range(95, 4, -5), 4, 3, 2, 1, 0]


def load(path):
    with open(path, newline="") as f:
        rows = [r for r in csv.DictReader(f) if r["elapsed_h"]]
    return [float(r["elapsed_h"]) for r in rows], [int(r["voltage_mv"]) for r in rows]


def interpolate(x, x0, x1, y0, y1):
    return y0 + (x - x0) * (y1 - y0) / (x1 - x0)


def runtime_to_empty(hours, mv):
    for i in range(1, len(mv)):
        if mv[i] < EMPTY_MV:
            return interpolate(EMPTY_MV, mv[i - 1], mv[i], hours[i - 1], hours[i])
    raise ValueError(f"the run never drops below {EMPTY_MV} mV")


def falling(mv):
    """Closest never-rising curve (isotonic regression), which averages out load dips."""
    blocks = []
    for v in mv:
        blocks.append([v, 1])
        while len(blocks) > 1 and blocks[-2][0] < blocks[-1][0]:
            v2, n2 = blocks.pop()
            v1, n1 = blocks[-1]
            blocks[-1] = [(v1 * n1 + v2 * n2) / (n1 + n2), n1 + n2]
    return [v for v, n in blocks for _ in range(n)]


def curve(hours, mv):
    full = runtime_to_empty(hours, mv)
    smooth = falling(mv)
    points = []
    for percent in PERCENTS:
        t = full * (1 - percent / 100)
        i = next(i for i in range(1, len(hours)) if hours[i] >= t)
        points.append((round(interpolate(t, hours[i - 1], hours[i], smooth[i - 1], smooth[i])), percent))
    return full, points


if __name__ == "__main__":
    full_hours, table = curve(*load(sys.argv[1]))
    print(f"// {full_hours:.2f} h from full to {EMPTY_MV} mV")
    for point in table:
        print("    {%d, %d}," % point)
