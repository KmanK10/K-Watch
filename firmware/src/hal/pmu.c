// AXP2101 power management chip. Register map cross-checked against XPowersLib.

#include "pmu.h"
#include "board_pins.h"

#if defined(BOARD_TWATCH_S3)

#include "battery_gauge.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "i2c_bus.h"

#define AXP2101_ADDR        0x34
#define AXP2101_CHIP_ID     0x4A

#define REG_STATUS1         0x00
#define STATUS1_BATTERY     (1 << 3)
#define STATUS1_VBUS_GOOD   (1 << 5)
#define REG_STATUS2         0x01
#define STATUS2_CHG_MASK    0x07
#define STATUS2_CHG_DONE    4
#define STATUS2_VBUS_LIMITED (1 << 3)
#define REG_IC_TYPE         0x03
#define REG_COMMON_CFG      0x10
#define COMMON_SOFT_PWROFF  (1 << 0)
#define REG_CHG_GAUGE_WDT   0x18
#define WDT_EN              (1 << 0)
#define CELL_CHARGE_EN      (1 << 1)
#define GAUGE_MODULE_EN     (1 << 3)
#define REG_VOFF_SET        0x24
#define REG_PEK_TIME        0x27
#define PEK_OFF_TIME_10S    (3 << 2)   // bits [3:2] = 11b → 10 s hold to power off
#define REG_ADC_CTRL        0x30
#define REG_ADC_VBAT_H      0x34
#define REG_INTEN1          0x40
#define REG_INTSTS1         0x48
#define REG_TS_PIN_CTRL     0x50
#define REG_IPRECHG         0x61
#define REG_ICC_CHG         0x62
#define REG_ITERM_CHG       0x63
#define REG_CV_CHG          0x64
#define REG_BAT_DET_CTRL    0x68
#define REG_DCDC_ONOFF      0x80
#define REG_LDO_ONOFF0      0x90
#define REG_LDO_ONOFF1      0x91
#define REG_ALDO1_VOL       0x92
#define REG_BLDO2_VOL       0x97

// REG_LDO_ONOFF0 bits
#define LDO_ALDO1           (1 << 0)  // RTC backup supply
#define LDO_ALDO2           (1 << 1)  // display backlight
#define LDO_ALDO3           (1 << 2)  // touch controller
#define LDO_ALDO4           (1 << 3)  // LoRa radio
#define LDO_BLDO1           (1 << 4)
#define LDO_BLDO2           (1 << 5)  // DRV2605 haptics
#define LDO_CPUSLDO         (1 << 6)
#define LDO_DLDO1           (1 << 7)

// Interrupt bits in INTSTS2 (0x49) and INTSTS3 (0x4A)
#define IRQ2_PKEY_LONG      (1 << 2)
#define IRQ2_PKEY_SHORT     (1 << 3)
#define IRQ2_BAT_REMOVE     (1 << 4)
#define IRQ2_BAT_INSERT     (1 << 5)
#define IRQ2_VBUS_REMOVE    (1 << 6)
#define IRQ2_VBUS_INSERT    (1 << 7)
#define IRQ3_CHG_START      (1 << 3)
#define IRQ3_CHG_DONE       (1 << 4)

// Anything outside this is a bad reading, not a LiPo.
#define VBAT_MIN_MV         2500
#define VBAT_MAX_MV         4500

#define LDO_MV(mv)          (((mv) - 500) / 100)

// The cells used in this watch are standard 3.7V LiPos: never charge above 4.2V.
#define CV_4V2              3
#define ICC_100MA           4
#define IPRECHG_50MA        2
#define ITERM_25MA          1

static const char *TAG = "pmu";
static i2c_master_dev_handle_t s_dev;
static SemaphoreHandle_t s_lock;   // guards s_last and s_gauge
static pmu_status_t s_last = {.battery_percent = -1};   // last good reading; I2C glitches keep the UI stable
static battery_gauge_t s_gauge;
static bool s_backlight_on;

esp_err_t pmu_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) {
        return ESP_ERR_NO_MEM;
    }
    s_dev = i2c_bus_add_main(AXP2101_ADDR);

    uint8_t id;
    esp_err_t err = i2c_reg_read(s_dev, REG_IC_TYPE, &id, 1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "AXP2101 not responding: %s", esp_err_to_name(err));
        return err;
    }
    if (id != AXP2101_CHIP_ID) {
        ESP_LOGW(TAG, "Unexpected chip id 0x%02X", id);
    }

    // Rails: everything at 3.3V, only what is in use switched on.
    for (uint8_t reg = REG_ALDO1_VOL; reg <= REG_BLDO2_VOL; reg++) {
        i2c_reg_update(s_dev, reg, 0x1F, LDO_MV(3300));
    }
    i2c_reg_write(s_dev, REG_LDO_ONOFF0, LDO_ALDO1 | LDO_ALDO3);
    i2c_reg_update(s_dev, REG_LDO_ONOFF1, 0x01, 0);       // DLDO2 off
    i2c_reg_update(s_dev, REG_DCDC_ONOFF, 0x1E, 0);       // DC2-DC5 off, DC1 powers the ESP32

    i2c_reg_update(s_dev, REG_VOFF_SET, 0x07, 0);         // shut down below 2.6V

    // TS pin is not wired to a thermistor; leaving it enabled blocks charging.
    i2c_reg_update(s_dev, REG_TS_PIN_CTRL, 0x1F, 0x10);
    i2c_reg_update(s_dev, REG_ADC_CTRL, 0x0F, 0x0D);      // VBAT, VBUS, VSYS on; TS off
    i2c_reg_update(s_dev, REG_BAT_DET_CTRL, 0x01, 0x01);

    i2c_reg_update(s_dev, REG_IPRECHG, 0x0F, IPRECHG_50MA);
    i2c_reg_update(s_dev, REG_ICC_CHG, 0x1F, ICC_100MA);
    i2c_reg_update(s_dev, REG_ITERM_CHG, 0x0F, ITERM_25MA);
    i2c_reg_update(s_dev, REG_CV_CHG, 0x07, CV_4V2);
    // Cell charge + gauge on; PMU watchdog off (bit0). A running WDT can kill the rails.
    i2c_reg_write(s_dev, REG_CHG_GAUGE_WDT, CELL_CHARGE_EN | GAUGE_MODULE_EN);
    (void)WDT_EN;
    // Accidental long holds were powering the watch off (~4s default). Prefer 10s.
    i2c_reg_update(s_dev, REG_PEK_TIME, 0x0C, PEK_OFF_TIME_10S);

    // Interrupts: only the ones we act on.
    i2c_reg_write(s_dev, REG_INTEN1, 0x00);
    i2c_reg_write(s_dev, REG_INTEN1 + 1, IRQ2_PKEY_SHORT | IRQ2_PKEY_LONG |
                                         IRQ2_VBUS_INSERT | IRQ2_VBUS_REMOVE |
                                         IRQ2_BAT_INSERT | IRQ2_BAT_REMOVE);
    i2c_reg_write(s_dev, REG_INTEN1 + 2, IRQ3_CHG_START | IRQ3_CHG_DONE);
    pmu_read_events();

    ESP_LOGI(TAG, "AXP2101 ready, charge limit 4.2V");
    return ESP_OK;
}

uint32_t pmu_read_events(void)
{
    uint8_t sts[3] = {0};
    i2c_reg_read(s_dev, REG_INTSTS1, sts, sizeof(sts));
    for (int i = 0; i < 3; i++) {
        i2c_reg_write(s_dev, REG_INTSTS1 + i, 0xFF);
    }

    uint32_t evt = 0;
    if (sts[1] & IRQ2_PKEY_SHORT)  evt |= PMU_EVT_BUTTON_SHORT;
    if (sts[1] & IRQ2_PKEY_LONG)   evt |= PMU_EVT_BUTTON_LONG;
    if (sts[1] & IRQ2_VBUS_INSERT) evt |= PMU_EVT_USB_IN;
    if (sts[1] & IRQ2_VBUS_REMOVE) evt |= PMU_EVT_USB_OUT;
    if (sts[1] & IRQ2_BAT_INSERT)  evt |= PMU_EVT_BATTERY_IN;
    if (sts[1] & IRQ2_BAT_REMOVE)  evt |= PMU_EVT_BATTERY_OUT;
    if (sts[2] & IRQ3_CHG_START)   evt |= PMU_EVT_CHARGE_START;
    if (sts[2] & IRQ3_CHG_DONE)    evt |= PMU_EVT_CHARGE_DONE;
    return evt;
}

static void read_status(pmu_status_t *s)
{
    uint8_t st[2] = {0};
    if (i2c_reg_read(s_dev, REG_STATUS1, st, sizeof(st)) != ESP_OK) {
        *s = s_last;
        s->fresh = false;
        return;
    }

    bool vbus = (st[0] & STATUS1_VBUS_GOOD) != 0;
    *s = (pmu_status_t){
        .usb_connected = vbus && !(st[1] & STATUS2_VBUS_LIMITED),
        .battery_present = (st[0] & STATUS1_BATTERY) != 0,
        .charging = ((st[1] >> 5) & 0x03) == 0x01,
        .battery_percent = -1,
    };
    // A weak charger can drop out of usb_connected while still powering the watch.
    s->external_power = vbus || s->charging;

    if (!s->battery_present) {
        s_gauge = (battery_gauge_t){0};
        s->fresh = true;
        s_last = *s;
        return;
    }

    uint8_t v[2] = {0};
    bool ok = i2c_reg_read(s_dev, REG_ADC_VBAT_H, v, sizeof(v)) == ESP_OK;
    uint16_t mv = ((v[0] & 0x1F) << 8) | v[1];
    if (!ok || mv < VBAT_MIN_MV || mv > VBAT_MAX_MV) {
        s->battery_mv = s_last.battery_mv;
        s->battery_percent = s_last.battery_percent;
        return;
    }

    s->battery_mv = mv;
    // The AXP2101's own percent (0xA4) is far off for this cell, so it comes from the voltage.
    const battery_gauge_input_t in = {
        .mv = mv,
        .external_power = s->external_power,
        .charging = s->charging,
        .charge_done = vbus && (st[1] & STATUS2_CHG_MASK) == STATUS2_CHG_DONE,
        .loaded = s_backlight_on,
    };
    s->battery_percent = battery_gauge_update(&s_gauge, &in, esp_timer_get_time() / 1000);
    s->fresh = true;
    s_last = *s;
}

void pmu_get_status(pmu_status_t *s)
{
    // The phone status push reads this from the timer task while the main loop does too.
    xSemaphoreTake(s_lock, portMAX_DELAY);
    read_status(s);
    xSemaphoreGive(s_lock);
}

void pmu_set_backlight_power(bool on)
{
    s_backlight_on = on;
    i2c_reg_update(s_dev, REG_LDO_ONOFF0, LDO_ALDO2, on ? LDO_ALDO2 : 0);
}

void pmu_set_haptics_power(bool on)
{
    i2c_reg_update(s_dev, REG_LDO_ONOFF0, LDO_BLDO2, on ? LDO_BLDO2 : 0);
}

void pmu_power_off(void)
{
    i2c_reg_update(s_dev, REG_COMMON_CFG, COMMON_SOFT_PWROFF, COMMON_SOFT_PWROFF);
}

#endif
