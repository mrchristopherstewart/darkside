#include "touch.h"

#include "board.h"
#include "display.h"
#include "power.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_touch_cst816s.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "touch";

static i2c_master_bus_handle_t s_bus;
static esp_lcd_panel_io_handle_t s_io;
static esp_lcd_touch_handle_t s_tp;
static SemaphoreHandle_t s_hw_lock;      // serialises controller reads (LVGL task vs wake polling)
static lv_indev_drv_t s_indev_drv;

static portMUX_TYPE s_inj_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_inj_active;
static int16_t s_inj_x, s_inj_y;

static touch_info_t s_info = { .chip_id = -1, .fw_version = -1 };
static bool s_last_pressed;
static volatile bool s_swallow;   // the touch that woke the puck or undimmed it: kept from LVGL until it is released
#if CONFIG_LIFEPUCK_DEV_BUILD
static bool devcmd_touch_lv_pressed;              // the state LVGL was last given
static volatile int64_t devcmd_touch_change_us;   // when it last changed (devcmd perf: the touch-to-refresh wait)

int64_t devcmd_touch_last_change_us(void)
{
    return devcmd_touch_change_us;
}
#endif

static void touch_read_ids(void)
{
    uint8_t v = 0;
    if (s_info.chip_id < 0 && esp_lcd_panel_io_rx_param(s_io, 0xA7, &v, 1) == ESP_OK) {
        s_info.chip_id = v;
        if (esp_lcd_panel_io_rx_param(s_io, 0xA9, &v, 1) == ESP_OK) {
            s_info.fw_version = v;
        }
        ESP_LOGI(TAG, "CST816S chip id 0x%02X, fw 0x%02X", s_info.chip_id, s_info.fw_version & 0xFF);
    }
}

// Reads the controller. Returns true with x, y if a finger is down.
static bool touch_hw_read(int16_t *x, int16_t *y)
{
    if (s_tp == NULL) {
        return false;
    }
    bool pressed = false;
    xSemaphoreTake(s_hw_lock, portMAX_DELAY);
    if (esp_lcd_touch_read_data(s_tp) == ESP_OK) {
        esp_lcd_touch_point_data_t pt;
        uint8_t cnt = 0;
        if (esp_lcd_touch_get_data(s_tp, &pt, &cnt, 1) == ESP_OK && cnt > 0) {
            *x = (int16_t)pt.x;
            *y = (int16_t)pt.y;
            pressed = true;
        }
        touch_read_ids();   // the controller may have been asleep at boot
    } else {
        s_info.read_errors++;   // CST816S NACKs while in its own sleep mode
    }
    xSemaphoreGive(s_hw_lock);
    return pressed;
}

static bool touch_inject_get(int16_t *x, int16_t *y)
{
    bool active;
    portENTER_CRITICAL(&s_inj_lock);
    active = s_inj_active;
    *x = s_inj_x;
    *y = s_inj_y;
    portEXIT_CRITICAL(&s_inj_lock);
    return active;
}

static void touch_lv_read_cb(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    int16_t x, y;
    bool pressed = touch_inject_get(&x, &y);   // injected input wins while active
    if (!pressed) {
        pressed = touch_hw_read(&x, &y);
    }
    if (pressed) {
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        if (x >= BOARD_LCD_H_RES) x = BOARD_LCD_H_RES - 1;
        if (y >= BOARD_LCD_V_RES) y = BOARD_LCD_V_RES - 1;
        s_info.last_x = x;
        s_info.last_y = y;
        if (!s_last_pressed) {
            s_info.presses++;
        }
        power_note_activity();   // any touch, real or injected, restarts the auto-off countdown (stock read_cb)
        if (!s_last_pressed && display_is_dimmed()) {   // Phase 5.4: true while ramping too (the plan's finding 28)
            display_dim(false);
            s_swallow = true;     // the next touch on a dimmed screen only restores it (UX-SPEC 10.10)
        }
    }
    s_last_pressed = pressed;
    if (s_swallow) {
        if (pressed) {
            pressed = false;      // LVGL sees no press, so the waking tap changes nothing
        } else {
            s_swallow = false;    // released: the next touch is a normal one
        }
    }
    data->point.x = s_info.last_x;
    data->point.y = s_info.last_y;
    data->state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
#if CONFIG_LIFEPUCK_DEV_BUILD
    if (pressed != devcmd_touch_lv_pressed) {
        devcmd_touch_lv_pressed = pressed;
        devcmd_touch_change_us = esp_timer_get_time();
    }
#endif
}

void touch_swallow_until_release(void)
{
    s_swallow = true;
}

esp_err_t touch_init(lv_disp_t *disp)
{
    s_hw_lock = xSemaphoreCreateMutex();

    const i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = BOARD_PIN_TOUCH_SDA,
        .scl_io_num = BOARD_PIN_TOUCH_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    esp_err_t err = i2c_new_master_bus(&bus_cfg, &s_bus);
    if (err == ESP_OK) {
        esp_lcd_panel_io_i2c_config_t io_cfg = ESP_LCD_TOUCH_IO_I2C_CST816S_CONFIG();
        io_cfg.scl_speed_hz = BOARD_TOUCH_I2C_HZ;
        err = esp_lcd_new_panel_io_i2c(s_bus, &io_cfg, &s_io);
    }
    if (err == ESP_OK) {
        const esp_lcd_touch_config_t tp_cfg = {
            .x_max = BOARD_LCD_H_RES,
            .y_max = BOARD_LCD_V_RES,
            .rst_gpio_num = GPIO_NUM_NC,
            .int_gpio_num = BOARD_PIN_TOUCH_INT,   // input only; no callback, so no ISR
            .levels = { .reset = 0, .interrupt = 0 },
            .flags = { .swap_xy = 0, .mirror_x = 0, .mirror_y = 0 },
        };
        err = esp_lcd_touch_new_i2c_cst816s(s_io, &tp_cfg, &s_tp);
    }
    if (err == ESP_OK) {
        s_info.ok = true;
        touch_read_ids();
        if (s_info.chip_id < 0) {
            ESP_LOGW(TAG, "CST816S did not answer at boot (asleep?); will read IDs on first touch");
        }
        // The controller NACKs while asleep; count those errors here instead of logging each one.
        esp_log_level_set("i2c.master", ESP_LOG_NONE);
        esp_log_level_set("lcd_panel.io.i2c", ESP_LOG_NONE);
        esp_log_level_set("CST816S", ESP_LOG_NONE);
    } else {
        ESP_LOGE(TAG, "touch init failed (%s); injected input only", esp_err_to_name(err));
    }

    lvgl_port_lock(0);
    lv_indev_drv_init(&s_indev_drv);
    s_indev_drv.type = LV_INDEV_TYPE_POINTER;
    s_indev_drv.disp = disp;
    s_indev_drv.read_cb = touch_lv_read_cb;
    lv_indev_t *indev = lv_indev_drv_register(&s_indev_drv);
    lvgl_port_unlock();
    return indev ? err : ESP_FAIL;
}

void touch_inject_press(int16_t x, int16_t y)
{
    portENTER_CRITICAL(&s_inj_lock);
    s_inj_x = x;
    s_inj_y = y;
    s_inj_active = true;
    portEXIT_CRITICAL(&s_inj_lock);
}

void touch_inject_release(void)
{
    portENTER_CRITICAL(&s_inj_lock);
    s_inj_active = false;
    portEXIT_CRITICAL(&s_inj_lock);
}

bool touch_any_pressed(void)
{
    int16_t x, y;
    return touch_inject_get(&x, &y) || touch_hw_read(&x, &y);
}

void touch_get_info(touch_info_t *out)
{
    *out = s_info;
}

int touch_int_level(void)
{
    return gpio_get_level(BOARD_PIN_TOUCH_INT);
}
