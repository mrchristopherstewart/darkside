#include "battery.h"

#include "battery_math.h"
#include "board.h"
#include "power.h"
#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "battery";

#define BATT_ADC_UNIT     ADC_UNIT_1
#define BATT_ADC_CHANNEL  ADC_CHANNEL_4     // GPIO4
#define BATT_ADC_ATTEN    ADC_ATTEN_DB_2_5
#define BATT_SAMPLES      64

static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_cali;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static battery_state_t s_state;

esp_err_t battery_init(void)
{
    // Log the charge pin's pad state before configuring it (stock never configured it).
    gpio_dump_io_configuration(stdout, 1ULL << BOARD_PIN_CHARGING);
    const gpio_config_t chg = {
        .pin_bit_mask = 1ULL << BOARD_PIN_CHARGING,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,     // probable reset state of U0RXD; also suits an open-drain CHRG output
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&chg);

    const adc_oneshot_unit_init_cfg_t unit = { .unit_id = BATT_ADC_UNIT };
    esp_err_t err = adc_oneshot_new_unit(&unit, &s_adc);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "adc unit: %s", esp_err_to_name(err));
        return err;
    }
    const adc_oneshot_chan_cfg_t ch = { .atten = BATT_ADC_ATTEN, .bitwidth = ADC_BITWIDTH_12 };
    err = adc_oneshot_config_channel(s_adc, BATT_ADC_CHANNEL, &ch);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "adc channel: %s", esp_err_to_name(err));
        return err;
    }
    const adc_cali_curve_fitting_config_t cal = {
        .unit_id = BATT_ADC_UNIT,
        .chan = BATT_ADC_CHANNEL,
        .atten = BATT_ADC_ATTEN,
        .bitwidth = ADC_BITWIDTH_12,
    };
    if (adc_cali_create_scheme_curve_fitting(&cal, &s_cali) != ESP_OK) {
        s_cali = NULL;
        ESP_LOGW(TAG, "no ADC calibration; voltage is approximate and the low-battery cut-off is disabled");
    }
    return ESP_OK;
}

static void battery_sample(battery_state_t *st)
{
    int sum = 0, n = 0;
    for (int i = 0; i < BATT_SAMPLES; i++) {
        int raw;
        if (adc_oneshot_read(s_adc, BATT_ADC_CHANNEL, &raw) == ESP_OK) {
            sum += raw;
            n++;
        }
    }
    int raw_avg = n ? sum / n : 0;
    int mv = 0;
    if (s_cali == NULL || adc_cali_raw_to_voltage(s_cali, raw_avg, &mv) != ESP_OK) {
        mv = raw_avg * 1000 / 4095;   // rough fallback only
    }
    st->adc_mv = mv;
    st->volts = batt_volts_from_adc_mv(mv);
    st->percent = batt_percent(st->volts);
    st->charging = gpio_get_level(BOARD_PIN_CHARGING) == 0;
    st->calibrated = s_cali != NULL;
    st->valid = n > 0;
}

static void battery_task(void *arg)
{
    batt_low_t low = { 0 };
    for (;;) {
        battery_state_t st;
        battery_sample(&st);
        portENTER_CRITICAL(&s_lock);
        s_state = st;
        portEXIT_CRITICAL(&s_lock);
        bool on_charge = st.charging;
#if CONFIG_LIFEPUCK_DEV_BUILD
        // Dev builds run on the USB host; never cut power there (the charge-pin reading is unverified).
        on_charge = on_charge || usb_serial_jtag_is_connected();
#endif
        if (st.valid && st.calibrated && batt_low_update(&low, st.volts, on_charge)) {
            power_low_battery_off(st.volts);
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void battery_start(void)
{
    if (s_adc == NULL) {
        return;
    }
    battery_state_t st;
    battery_sample(&st);
    portENTER_CRITICAL(&s_lock);
    s_state = st;
    portEXIT_CRITICAL(&s_lock);
    ESP_LOGI(TAG, "%.3f V (adc %d mV), %d %%, charging=%d, cal=%d", st.volts, st.adc_mv, st.percent,
             st.charging, st.calibrated);
    // 4 KB (was 3 KB): the low-battery path reaches store_flush() (NVS writes) on this task.
    xTaskCreate(battery_task, "battery", 4096, NULL, 3, NULL);
}

#if CONFIG_LIFEPUCK_DEV_BUILD
static volatile int devcmd_batt_fake_pct = -1;   // devcmd set batt-pct (dev only): -1 = the measured value
static volatile int devcmd_batt_fake_chg = -1;   // devcmd set batt-chg (dev only): -1 = the measured value

void devcmd_battery_fake_pct(int pct)
{
    devcmd_batt_fake_pct = pct < 0 ? -1 : pct > 100 ? 100 : pct;
}

int devcmd_battery_fake_pct_get(void)
{
    return devcmd_batt_fake_pct;
}

void devcmd_battery_fake_chg(int chg)
{
    devcmd_batt_fake_chg = chg < 0 ? -1 : chg > 0;
}
#endif

void battery_get(battery_state_t *out)
{
    portENTER_CRITICAL(&s_lock);
    *out = s_state;
    portEXIT_CRITICAL(&s_lock);
#if CONFIG_LIFEPUCK_DEV_BUILD
    if (devcmd_batt_fake_pct >= 0) {
        out->percent = devcmd_batt_fake_pct;   // what is shown only: the cut-off uses the task's own sample
    }
    if (devcmd_batt_fake_chg >= 0) {
        out->charging = devcmd_batt_fake_chg != 0;   // likewise
    }
#endif
}
