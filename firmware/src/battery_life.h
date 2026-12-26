#pragma once

// Rough days of runtime left at this percent and the current power mode; 0 when the percent is
// unknown. Scaled from a measured full discharge with Bluetooth on. The AXP2101 has no current
// sense, so the other modes are estimates relative to that run.
float battery_life_days(int percent);
