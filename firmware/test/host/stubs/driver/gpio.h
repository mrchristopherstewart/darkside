// Host stub (test_power.c): the GPIO calls power.c makes, backed by test_power.c.
#pragma once
#include <stdint.h>
#include "esp_err.h"
#define GPIO_NUM_NC (-1)
typedef enum { GPIO_MODE_INPUT = 1, GPIO_MODE_INPUT_OUTPUT = 3 } gpio_mode_t;
typedef enum { GPIO_PULLUP_DISABLE = 0, GPIO_PULLUP_ENABLE = 1 } gpio_pullup_t;
typedef enum { GPIO_PULLDOWN_DISABLE = 0 } gpio_pulldown_t;
typedef enum { GPIO_INTR_DISABLE = 0 } gpio_int_type_t;
typedef struct {
    uint64_t pin_bit_mask;
    gpio_mode_t mode;
    gpio_pullup_t pull_up_en;
    gpio_pulldown_t pull_down_en;
    gpio_int_type_t intr_type;
} gpio_config_t;
esp_err_t gpio_config(const gpio_config_t *cfg);
esp_err_t gpio_set_level(int gpio, uint32_t level);
int gpio_get_level(int gpio);
esp_err_t gpio_hold_en(int gpio);
esp_err_t gpio_hold_dis(int gpio);
#include <stdio.h>
void gpio_dump_io_configuration(FILE *out, uint64_t mask);
