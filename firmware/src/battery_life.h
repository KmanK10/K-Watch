#pragma once

// Rough days of runtime left at the current charge and power mode.
// 0 when the percent is unknown. This is an estimate from the ~320 mAh cell
// and typical draw, not a fuel-gauge measurement (the AXP2101 has no current sense).

float battery_life_days(int percent);
