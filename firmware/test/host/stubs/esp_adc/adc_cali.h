// Host stub (test_phase5_3.c): what battery.c calls, backed by test_phase5_3.c.
#pragma once
#include "esp_err.h"
typedef void *adc_cali_handle_t;
esp_err_t adc_cali_raw_to_voltage(adc_cali_handle_t h, int raw, int *mv);
