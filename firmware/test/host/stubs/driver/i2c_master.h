// Host stub (test_phase5_4.c compiles the real touch.c): the types its touch_init names. touch_init is never called.
#pragma once
#include "esp_err.h"
typedef void *i2c_master_bus_handle_t;
#define I2C_NUM_0 0
#define I2C_CLK_SRC_DEFAULT 0
typedef struct {
    int i2c_port, sda_io_num, scl_io_num, clk_source, glitch_ignore_cnt;
    struct { unsigned enable_internal_pullup : 1; } flags;
} i2c_master_bus_config_t;
esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t *cfg, i2c_master_bus_handle_t *out);
