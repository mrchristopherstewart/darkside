// CST816S touch over I2C0 (polled), merged with injected input into one LVGL pointer device.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "lvgl.h"

typedef struct {
    bool ok;            // controller created
    int chip_id;        // reg 0xA7, -1 until read
    int fw_version;     // reg 0xA9, -1 until read
    uint32_t read_errors;
    uint32_t presses;   // pressed transitions seen by LVGL (real or injected)
    int16_t last_x, last_y;
} touch_info_t;

// I2C bus, CST816S, and the LVGL input device on disp. Never fatal: without a
// controller, injected input still works.
esp_err_t touch_init(lv_disp_t *disp);

// Injected input (used by devcmd): press at x, y (or move there), and release.
void touch_inject_press(int16_t x, int16_t y);
void touch_inject_release(void);

// True if a real or injected touch is down now (reads the controller; used for wake).
bool touch_any_pressed(void);

// Wake from soft-off: the touch now down (if any) is not passed to LVGL; it acts again after the next release.
void touch_swallow_until_release(void);

void touch_get_info(touch_info_t *out);
int touch_int_level(void);

#include "sdkconfig.h"
#if CONFIG_LIFEPUCK_DEV_BUILD
// When the press state handed to LVGL last changed (esp_timer us; devcmd perf, A13's touch-to-refresh wait).
int64_t devcmd_touch_last_change_us(void);
#endif
