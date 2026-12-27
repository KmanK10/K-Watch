#pragma once

#include <stdbool.h>
#include <time.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

typedef enum {
    BOARD_EVT_PMU,     // button, USB or charger event: call pmu_read_events()
    BOARD_EVT_TOUCH,   // finger down while the screen was off
    BOARD_EVT_IMU,     // motion feature fired: call imu_read_events()
} board_event_t;

// Brings up every peripheral, sets the system clock from the RTC and
// configures automatic light sleep. Interrupts are posted to `events`.
esp_err_t board_init(QueueHandle_t events);

// Sets both the RTC chip and the system clock from local time. The RTC keeps local time.
void board_set_time(const struct tm *t);

// False while the clock is only the firmware's build time, after the RTC lost power. True once
// the phone sets it, or straight away if the RTC kept running.
bool board_clock_valid(void);

// The local time zone as a fixed offset from UTC (seconds east), from the companion app.
// Until it's known the offset is 0, so time(NULL) is local time rather than true UTC.
// Changing it keeps the local time the same and saves it for the next boot.
void board_set_utc_offset(int32_t seconds);
int32_t board_utc_offset(void);

// Interrupt lines are level-triggered and disarm themselves when they fire.
void board_rearm(board_event_t evt);

// Touch only needs to wake the watch while the screen is off.
void board_set_touch_wake(bool enable);

// Light sleep stops the backlight PWM and SPI, so block it while the screen is on.
void board_set_screen_awake(bool awake);

// Caps the CPU at 80 MHz. Light sleep stays on either way.
void board_set_power_save(bool on);

// True while a USB host (e.g. a PC) is sending SOF packets on the S3 USB port.
// Wall chargers and power-only cables stay false; they only assert VBUS on the PMU.
bool board_usb_host_connected(void);
