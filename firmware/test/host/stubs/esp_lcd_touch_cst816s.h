// Host stub (test_phase5_4.c compiles the real touch.c): the types its touch_init and touch_hw_read name. Neither runs:
// touch_init is never called, and with no controller s_tp is NULL.
#pragma once
#include <stdint.h>
#include "esp_err.h"
#include "esp_lcd_panel_io.h"
typedef void *esp_lcd_touch_handle_t;
typedef struct { uint16_t x, y; } esp_lcd_touch_point_data_t;
typedef struct {
    uint16_t x_max, y_max;
    int rst_gpio_num, int_gpio_num;
    struct { unsigned reset : 1, interrupt : 1; } levels;
    struct { unsigned swap_xy : 1, mirror_x : 1, mirror_y : 1; } flags;
} esp_lcd_touch_config_t;
#define ESP_LCD_TOUCH_IO_I2C_CST816S_CONFIG() { .scl_speed_hz = 0 }
esp_err_t esp_lcd_touch_new_i2c_cst816s(esp_lcd_panel_io_handle_t io, const esp_lcd_touch_config_t *cfg, esp_lcd_touch_handle_t *out);
esp_err_t esp_lcd_touch_read_data(esp_lcd_touch_handle_t tp);
esp_err_t esp_lcd_touch_get_data(esp_lcd_touch_handle_t tp, esp_lcd_touch_point_data_t *pt, uint8_t *cnt, uint8_t max);
