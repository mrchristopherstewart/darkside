// Host stub (test_phase5_4.c compiles the real touch.c): the types its touch_init names. touch_init is never called.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"
#include "driver/i2c_master.h"
typedef void *esp_lcd_panel_io_handle_t;
typedef struct { uint32_t scl_speed_hz; } esp_lcd_panel_io_i2c_config_t;
esp_err_t esp_lcd_panel_io_rx_param(esp_lcd_panel_io_handle_t io, int cmd, void *param, size_t size);
esp_err_t esp_lcd_new_panel_io_i2c(i2c_master_bus_handle_t bus, const esp_lcd_panel_io_i2c_config_t *cfg, esp_lcd_panel_io_handle_t *out);
