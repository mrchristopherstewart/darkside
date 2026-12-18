// Life Puck firmware (Phase 2b: the stock life counter, plus the 6/9 underline and auto-off). Boot order per
// docs/FIRMWARE-DESIGN.md "Boot order".
#include "app.h"
#include "battery.h"
#include "devcmd.h"
#include "display.h"
#include "esp_log.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "power.h"
#include "sdkconfig.h"
#include "store.h"
#include "touch.h"
#include "ui/ui.h"

static const char *TAG = "main";

static void nvs_init_logged(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "nvs: init ok");
        return;
    }
    // NO_FREE_PAGES, NEW_VERSION_FOUND or any other error: erase the nvs partition and init again.
    ESP_LOGW(TAG, "nvs: init failed (%s); erasing the nvs partition", esp_err_to_name(err));
    err = nvs_flash_erase();
    ESP_LOGW(TAG, "nvs: erase %s", esp_err_to_name(err));
    err = nvs_flash_init();
    if (err == ESP_OK) {
        ESP_LOGW(TAG, "nvs: init ok after erase");
    } else {
        ESP_LOGE(TAG, "nvs: init failed after erase (%s); continuing without NVS", esp_err_to_name(err));
    }
}

void app_main(void)
{
    // 1. Very first: GPIO7 high, then the hold rule (dev: hold on; release: hold off, always).
    power_early();

    // 2. Button input; the button task waits for the power-on press to be released.
    power_button_init();

    // 3. NVS, then the settings and game (store.c; a missing or rejected blob falls back to its defaults).
    nvs_init_logged();
    app_init();

    // 4. Display, backlight, touch, LVGL, battery.
    esp_err_t err = display_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "display init failed: %s", esp_err_to_name(err));
    }
    touch_init(display_lv_disp());
    battery_init();

    // 5. UI start, then the backlight and auto-off from the settings, the button logic, battery sampling, the save
    //    task, and devcmd (dev only). A cold boot (power-on reset) shows the boot splash over the first screen; any
    //    other reset (the way back from Update mode, a restart, a crash, a watchdog) does not.
    if (esp_reset_reason() == ESP_RST_POWERON) {
        ui_splash_request();
    }
    ui_start();
    display_show_first_frame();   // no boot static: the panel turns on with the first frame drawn, then app_start lights it
    app_start();
    power_start();
    battery_start();
    store_start();
#if CONFIG_LIFEPUCK_DEV_BUILD
    devcmd_start();
#endif
    ESP_LOGI(TAG, "boot complete");
}
