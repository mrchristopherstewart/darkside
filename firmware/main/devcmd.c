// Dev-only serial command channel. Line protocol on the USB-Serial-JTAG console:
// one command per line; each command ends with exactly one result line that starts
// with "ok ", "err " or "{" (status JSON). Log lines may be interleaved.
#include "sdkconfig.h"
#if CONFIG_LIFEPUCK_DEV_BUILD

#include "devcmd.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app.h"
#include "autodim.h"
#include "battery.h"
#include "captive.h"
#include "board.h"
#include "display.h"
#include "game.h"
#include "images.h"
#include "power.h"
#include "store.h"
#include "touch.h"
#include "ui/ui.h"
#include "web.h"
#include "wifi_mode.h"
#include "driver/temperature_sensor.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/gpio_reg.h"
#include "soc/io_mux_reg.h"

static const char *devcmd_TAG = "devcmd";

#define DEVCMD_LINE_MAX     96
#define DEVCMD_TAP_MS       80
#define DEVCMD_SWIPE_STEPS  20
#define DEVCMD_SWIPE_STEP_PX 4
#define DEVCMD_SWIPE_STEP_MS 5   // < the 10 ms indev period, so every read sees >= 4 px (LVGL resets the gesture sum below 3 px)
#define DEVCMD_WIFI_SECONDS 60
#define DEVCMD_SCREENDUMP_MS 10000
#define DEVCMD_ARGS_MAX     8
#define DEVCMD_DRAG_STEPS   20
#define DEVCMD_DRAG_STEP_MS 10

static volatile bool devcmd_wifi_running;

static void devcmd_reply(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void devcmd_reply(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    fflush(stdout);
}

static bool devcmd_parse_int(const char *s, int lo, int hi, int *out)
{
    if (s == NULL) {
        return false;
    }
    char *end;
    long v = strtol(s, &end, 10);
    if (*end != '\0' || v < lo || v > hi) {
        return false;
    }
    *out = (int)v;
    return true;
}

static void devcmd_press(int x, int y, int ms)
{
    touch_inject_press((int16_t)x, (int16_t)y);
    vTaskDelay(pdMS_TO_TICKS(ms));
    touch_inject_release();
}

static void devcmd_swipe(const char *dir, int x, int y)
{
    int dx = 0, dy = 0;
    if (strcmp(dir, "up") == 0) {
        dy = -DEVCMD_SWIPE_STEP_PX;
    } else if (strcmp(dir, "down") == 0) {
        dy = DEVCMD_SWIPE_STEP_PX;
    } else if (strcmp(dir, "left") == 0) {
        dx = -DEVCMD_SWIPE_STEP_PX;
    } else {
        dx = DEVCMD_SWIPE_STEP_PX;
    }
    for (int i = 0; i <= DEVCMD_SWIPE_STEPS; i++) {
        touch_inject_press((int16_t)(x + dx * i), (int16_t)(y + dy * i));
        vTaskDelay(pdMS_TO_TICKS(DEVCMD_SWIPE_STEP_MS));
    }
    touch_inject_release();
}

// Press at x1,y1 and hold ms (a long press from 400 ms), then move to x2,y2 in 20 steps of 10 ms, hold 100 ms,
// release. Drives the counter's radial menu: long-press, drag to a quadrant, act on release.
static void devcmd_drag(int x1, int y1, int x2, int y2, int ms)
{
    touch_inject_press((int16_t)x1, (int16_t)y1);
    vTaskDelay(pdMS_TO_TICKS(ms));
    for (int i = 1; i <= DEVCMD_DRAG_STEPS; i++) {
        touch_inject_press((int16_t)(x1 + (x2 - x1) * i / DEVCMD_DRAG_STEPS),
                           (int16_t)(y1 + (y2 - y1) * i / DEVCMD_DRAG_STEPS));
        vTaskDelay(pdMS_TO_TICKS(DEVCMD_DRAG_STEP_MS));
    }
    vTaskDelay(pdMS_TO_TICKS(100));
    touch_inject_release();
}

// Status fields for GPIO7: "gpio7" is the pad level read back (GPIO_IN bit 7, through gpio_get_level; it reads 0
// whenever the pad's input enable is off), "gpio7_out" is the output register bit (GPIO_OUT bit 7) and "gpio7_ie"
// the input-enable register bit (IO_MUX_GPIO7_REG FUN_IE, bit 9). While the hold is on, the pad keeps the
// configuration latched when the hold was set, so the two register bits can differ from what the pad does.
// The least free stack each task has had, in bytes (IDF FreeRTOS: StackType_t is uint8_t), or -1 if not found. The
// Phase 2b NVS writes (store_flush) run on button, battery, store and devcmd; the UI runs on taskLVGL.
static int devcmd_stack_free(const char *task)
{
    TaskHandle_t h = xTaskGetHandle(task);
    return h ? (int)uxTaskGetStackHighWaterMark(h) : -1;
}

static const char *devcmd_wifi_state(void)
{
    wifi_status_t w;
    wifi_mode_get(&w);
    memset(w.password, 0, sizeof(w.password));
    return wifi_state_name(w.state);
}

static void devcmd_status(void)
{
    battery_state_t b;
    battery_get(&b);
    touch_info_t t;
    touch_get_info(&t);
    char last[32];
    ui_last_input(last, sizeof(last));
    app_lock();
    const game_t *g = app_game();
    int life0 = g->life[0], life1 = g->life[1], players = g->players;
    app_unlock();
    int dim_test = devcmd_power_dim_test_get();
    char dim_over[12];
    if (dim_test > 0) {
        snprintf(dim_over, sizeof(dim_over), "%d", dim_test);
    } else {
        strcpy(dim_over, dim_test == AUTODIM_OVERRIDE_OFF ? "off" : "none");
    }
    printf("{\"build\":\"dev\",\"life\":[%d,%d],\"mode\":%d,\"screen\":\"%s\",\"radial\":\"%s\","
           "\"idle_ms\":%lld,\"autooff_ms\":%lu,\"autooff_test_s\":%d,"
           "\"batt_v\":%.3f,\"batt_pct\":%d,\"batt_adc_mv\":%d,\"batt_cal\":%s,\"charging\":%s,"
           "\"hold\":%d,\"gpio7\":%d,\"gpio7_out\":%d,\"gpio7_ie\":%d,\"soft_off\":%s,\"brightness\":%d,"
           "\"dimmed\":%s,\"bl_duty\":%lu,\"dim_override\":\"%s\","
           "\"touch\":{\"ok\":%s,\"id\":%d,\"fw\":%d,\"int\":%d,\"errors\":%lu,\"presses\":%lu,\"x\":%d,\"y\":%d},"
           "\"confirm\":\"%s\",\"last_input\":\"%s\",\"heap_free\":%lu,\"heap_min\":%lu,"
           "\"stack_free\":{\"lvgl\":%d,\"button\":%d,\"battery\":%d,\"store\":%d,\"devcmd\":%d,\"httpd\":%d,"
           "\"wifi_mode\":%d},\"dl_flush\":%d,\"force_dl\":%d,"
           "\"wifi\":\"%s\",\"wifi_ran\":%s,\"uptime_ms\":%lld,\"reset_reason\":%d}\n",
           life0, life1, players, ui_screen_name(), ui_radial_open() ? ui_radial_selection() : "closed",
           (long long)power_idle_ms(), (unsigned long)power_autooff_timeout_ms(), devcmd_power_autooff_test_s(),
           b.volts, b.percent, b.adc_mv, b.calibrated ? "true" : "false",
           b.charging ? "true" : "false", power_hold_is_set(), power_hold_pin_level(),
           (int)((REG_READ(GPIO_OUT_REG) >> BOARD_PIN_POWER_HOLD) & 1), (REG_READ(IO_MUX_GPIO7_REG) & FUN_IE) ? 1 : 0,
           power_is_soft_off() ? "true" : "false", display_get_brightness(),
           display_is_dimmed() ? "true" : "false", (unsigned long)devcmd_display_bl_duty(), dim_over,
           t.ok ? "true" : "false", t.chip_id, t.fw_version, touch_int_level(), (unsigned long)t.read_errors,
           (unsigned long)t.presses, t.last_x, t.last_y, ui_confirm_state(), last,
           (unsigned long)esp_get_free_heap_size(), (unsigned long)esp_get_minimum_free_heap_size(),
           devcmd_stack_free("taskLVGL"), devcmd_stack_free("button"), devcmd_stack_free("battery"),
           devcmd_stack_free("store"), devcmd_stack_free("devcmd"), devcmd_stack_free("httpd"),
           devcmd_stack_free("wifi_mode"), devcmd_power_dl_flush_result(), devcmd_power_force_dl(),
           devcmd_wifi_state(), wifi_mode_ran() ? "true" : "false", (long long)(esp_timer_get_time() / 1000),
           (int)esp_reset_reason());
    fflush(stdout);
}

static const char *devcmd_timer_name(int st)
{
    return st == GAME_TIMER_RUNNING ? "running" : st == GAME_TIMER_PAUSED ? "paused" : "off";
}

// {"game":{...},"underline":[..],"last":{..},"undo":..,"rows":N,"hist":[newest first, at most 5]}: the same game
// fields as host_tests.exe --blob-decode game prints, so a run list can compare them with the import tool's values.
// Phase 5 (keys added): "undo" is the newest burst's sum ("+3") while undo is offered, else "nothing"; "rows" the
// History rows (bursts); each record's "cont" is 1 when it continues the previous record's burst.
static void devcmd_game_json(void)
{
    app_lock();
    const game_t *g = app_game();
    char d[8];
    game_format_delta(g->last.delta, d, sizeof(d));
    printf("{\"game\":{\"players\":%d,\"life\":[%d,%d],\"start\":[%d,%d],\"timer\":{\"state\":\"%s\","
           "\"duration_s\":%lu,\"remaining_s\":%lu},\"clock_s\":%lu,\"hist_count\":%d},\"underline\":[%s,%s],"
           "\"last\":{\"seq\":%lu,\"player\":%d,\"delta\":\"%s\"},",
           g->players, g->life[0], g->life[1], g->start_life[0], g->start_life[1], devcmd_timer_name(g->timer.state),
           (unsigned long)g->timer.duration_s, (unsigned long)g->timer.remaining_s, (unsigned long)g->clock_s,
           game_hist_count(g), game_life_underlined(g->life[0]) ? "true" : "false",
           g->players == 2 && game_life_underlined(g->life[1]) ? "true" : "false", (unsigned long)g->last.seq,
           g->last.player + 1, g->last.seq ? d : "");
    int up = 0, us = 0;
    if (game_undo_available(g) && game_burst_newest(g, &up, &us) > 0) {
        game_format_delta(us, d, sizeof(d));
    } else {
        strcpy(d, "nothing");
    }
    printf("\"undo\":\"%s\",\"rows\":%d,\"hist\":[", d, game_hist_rows(g));
    int n = game_hist_count(g);
    for (int i = n - 1, k = 0; i >= 0 && k < 5; i--, k++) {
        const game_hist_rec_t *h = game_hist_get(g, i);
        game_format_delta(h->delta, d, sizeof(d));
        printf("%s{\"ts\":%lu,\"player\":%d,\"delta\":\"%s\",\"life\":[%d,%d],\"cont\":%d}", k ? "," : "",
               (unsigned long)h->ts_s, h->player + 1, d, h->life[0], h->life[1], h->cont);
    }
    app_unlock();
    printf("]}\n");
    fflush(stdout);
}

static void devcmd_settings_json(void)
{
    char st[STORE_JSON_MAX];
    store_json(st, sizeof(st));
    app_lock();
    const settings_t *s = app_settings();
    printf("{\"settings\":{\"brightness\":%d,\"show_battery\":%s,\"autooff_enabled\":%s,\"autooff_min\":%d,"
           "\"color\":[\"%06lX\",\"%06lX\"]},\"image\":[%d,%d],\"battery_mode\":%d,\"autodim\":%s,\"store\":%s}\n", s->brightness,
           s->show_battery ? "true" : "false", s->autooff_enabled ? "true" : "false", s->autooff_min,
           (unsigned long)s->color[0], (unsigned long)s->color[1], s->image[0], s->image[1], app_battery_mode(),
           app_autodim() ? "true" : "false", st);
    app_unlock();
    fflush(stdout);
}

// set life|start P V, set mode 1|2, set brightness PCT, set battery 0|1|2, set color P RRGGBB, set autooff 0|1 [MIN],
// set timer SECONDS, set timer-on 0|1. Each goes through the same app_* call the screens use. Phase 5: set coin-next
// heads|tails|p1|p2|random (RAM only). Batch 5.5: set usb -1|0|1 (RAM only).
static void devcmd_set(int argc, char **argv)
{
    const char *what = argc > 1 ? argv[1] : "";
    int a = 0, b = 0;
    bool ok = false;
    app_lock();
    if ((strcmp(what, "life") == 0 || strcmp(what, "start") == 0) && argc == 4 &&
            devcmd_parse_int(argv[2], 1, 2, &a) && devcmd_parse_int(argv[3], -999, 999, &b)) {
        if (what[0] == 'l') {
            app_set_life(a - 1, b);
        } else {
            app_set_start_life(a - 1, b);
        }
        ok = true;
    } else if (strcmp(what, "mode") == 0 && argc == 3 && devcmd_parse_int(argv[2], 1, 2, &a)) {
        if (app_game()->players != a) {
            app_toggle_players();   // as the radial menu's toggle: a reset, then the other mode
        }
        ok = true;
    } else if (strcmp(what, "brightness") == 0 && argc == 3 && devcmd_parse_int(argv[2], 1, 100, &a)) {
        app_set_brightness(a);
        ok = true;
    } else if (strcmp(what, "battery") == 0 && argc == 3 && devcmd_parse_int(argv[2], 0, 2, &a)) {
        app_set_battery_mode(a);   // Phase 5.3: 0 hidden, 1 bar, 2 %
        ok = true;
    } else if (strcmp(what, "color") == 0 && argc == 4 && devcmd_parse_int(argv[2], 1, 2, &a) &&
               strlen(argv[3]) == 6 && strspn(argv[3], "0123456789abcdefABCDEF") == 6) {
        app_set_color(a - 1, (uint32_t)strtoul(argv[3], NULL, 16));
        ok = true;
    } else if (strcmp(what, "autooff") == 0 && (argc == 3 || argc == 4) && devcmd_parse_int(argv[2], 0, 1, &a) &&
               (argc == 3 || devcmd_parse_int(argv[3], 1, 255, &b))) {
        app_set_autooff(a == 1, argc == 4 ? b : app_settings()->autooff_min);
        ok = true;
    } else if (strcmp(what, "timer") == 0 && argc == 3 && devcmd_parse_int(argv[2], 0, (int)GAME_TIMER_MAX_S, &a)) {
        app_timer_set_duration((uint32_t)a);
        ok = true;
    } else if (strcmp(what, "timer-on") == 0 && argc == 3 && devcmd_parse_int(argv[2], 0, 1, &a)) {
        app_timer_enable(a == 1);
        ok = true;
    } else if (strcmp(what, "image") == 0 && argc == 4 && devcmd_parse_int(argv[2], 1, 2, &a) &&
               devcmd_parse_int(argv[3], 0, SETTINGS_IMAGE_MAX, &b)) {
        app_set_image(a - 1, b);   // 0 = the colour; 1..18 = that slot (a slot that isn't valid shows the colour)
        ok = true;
    } else if (strcmp(what, "imgshadow") == 0 && argc == 3 && devcmd_parse_int(argv[2], 0, 6, &a)) {
        devcmd_ui_set_img_shadow(a);   // RAM only: the shadow offset over images (0 = off) for the A13 measurement
        ok = true;
    } else if (strcmp(what, "imgplate") == 0 && argc == 3 && devcmd_parse_int(argv[2], 0, 1, &a)) {
        devcmd_ui_set_img_plate(a == 1);   // RAM only: the A13 fallback measurement (PHASE4-RUNLIST)
        ok = true;
    } else if (strcmp(what, "batt-pct") == 0 && argc == 3 && devcmd_parse_int(argv[2], -1, 100, &a)) {
        devcmd_battery_fake_pct(a);   // RAM only: what the plate shows (-1 = measured; its 1 s tick redraws it)
        ok = true;
    } else if (strcmp(what, "batt-chg") == 0 && argc == 3 && devcmd_parse_int(argv[2], -1, 1, &a)) {
        devcmd_battery_fake_chg(a);   // Phase 5.3, RAM only: what the plate and the warning see (-1 = measured)
        ok = true;
    } else if (strcmp(what, "usb") == 0 && argc == 3 && devcmd_parse_int(argv[2], -1, 1, &a)) {
        devcmd_power_set_usb(a);   // batch 5.5, RAM only: the USB test of Update mode's offer (-1 = the real one)
        ok = true;
    } else if (strcmp(what, "coin-next") == 0 && argc == 3) {
        // Phase 5, RAM only: every flip gives this result (heads / p1 the even r, tails / p2 the odd) until random
        static const char *const cn[] = { "heads", "tails", "p1", "p2", "random" };
        for (int i = 0; i < 5 && !ok; i++) {
            if (strcmp(argv[2], cn[i]) == 0) {
                devcmd_ui_coin_next(i == 4 ? -1 : i & 1);
                ok = true;
            }
        }
    }
    app_unlock();
    if (ok) {
        devcmd_reply("ok set %s", what);
    } else {
        devcmd_reply("err usage: set life|start P V | mode 1|2 | brightness 1..100 | battery 0|1|2 | color P RRGGBB | "
                     "image P 0..18 | imgplate 0|1 | imgshadow 0..6 | autooff 0|1 [MIN] | timer SECONDS | timer-on 0|1 | batt-pct -1..100 | "
                     "batt-chg -1..1 | usb -1|0|1 | "
                     "coin-next heads|tails|p1|p2|random");
    }
}

// act reset|toggle|timer|timer-reset|undo: the radial menu's reset and 1P/2P toggle, the timer label's tap and long
// press; Phase 5: undo, the UNDO wedges' action (the newest burst).
static void devcmd_act(int argc, char **argv)
{
    const char *what = argc == 2 ? argv[1] : "";
    bool ok = true, undone = false;
    app_lock();
    if (strcmp(what, "reset") == 0) {
        app_reset();
    } else if (strcmp(what, "toggle") == 0) {
        app_toggle_players();
    } else if (strcmp(what, "timer") == 0) {
        app_timer_toggle();
    } else if (strcmp(what, "timer-reset") == 0) {
        app_timer_reset();
    } else if (strcmp(what, "undo") == 0) {
        undone = app_undo();
    } else {
        ok = false;
    }
    app_unlock();
    if (ok && !undone && strcmp(what, "undo") == 0) {
        devcmd_reply("err act undo: nothing to undo");
    } else if (ok) {
        devcmd_reply("ok act %s", what);
    } else {
        devcmd_reply("err usage: act reset|toggle|timer|timer-reset|undo");
    }
}

static void devcmd_temp(void)
{
    temperature_sensor_handle_t h = NULL;
    const temperature_sensor_config_t cfg = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
    float c = 0;
    esp_err_t err = temperature_sensor_install(&cfg, &h);
    if (err == ESP_OK) {
        err = temperature_sensor_enable(h);
        if (err == ESP_OK) {
            err = temperature_sensor_get_celsius(h, &c);
            temperature_sensor_disable(h);
        }
        temperature_sensor_uninstall(h);
    }
    if (err == ESP_OK) {
        devcmd_reply("ok temp %.1f C", c);
    } else {
        devcmd_reply("err temp %s", esp_err_to_name(err));
    }
}

static void devcmd_wifi_task(void *arg)
{
    static bool devcmd_netif_ready;
    esp_err_t err = ESP_OK;
    if (!devcmd_netif_ready) {
        err = esp_netif_init();
        if (err == ESP_OK) {
            err = esp_event_loop_create_default();
            if (err == ESP_ERR_INVALID_STATE) {
                err = ESP_OK;
            }
        }
        if (err == ESP_OK && esp_netif_create_default_wifi_ap() == NULL) {
            err = ESP_FAIL;
        }
        devcmd_netif_ready = (err == ESP_OK);
    }
    const wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    if (err == ESP_OK) {
        err = esp_wifi_init(&init);
    }
    if (err == ESP_OK) {
        esp_wifi_set_storage(WIFI_STORAGE_RAM);
        wifi_config_t ap = { 0 };
        strlcpy((char *)ap.ap.ssid, "darkside-smoke", sizeof(ap.ap.ssid));
        ap.ap.ssid_len = strlen((char *)ap.ap.ssid);
        ap.ap.channel = 6;
        ap.ap.max_connection = 1;
        ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
        // Nobody joins this AP (the PC only scans), so the passphrase is random and never printed.
        static const char devcmd_alnum[] = "abcdefghijkmnpqrstuvwxyz23456789";
        for (int i = 0; i < 20; i++) {
            ap.ap.password[i] = devcmd_alnum[esp_random() % (sizeof(devcmd_alnum) - 1)];
        }
        err = esp_wifi_set_mode(WIFI_MODE_AP);
        if (err == ESP_OK) {
            err = esp_wifi_set_config(WIFI_IF_AP, &ap);
        }
        if (err == ESP_OK) {
            err = esp_wifi_start();
        }
        if (err == ESP_OK) {
            devcmd_reply("ok wifi-smoke AP up ssid=darkside-smoke ch=6 for %d s, heap_free=%lu", DEVCMD_WIFI_SECONDS,
                         (unsigned long)esp_get_free_heap_size());
            vTaskDelay(pdMS_TO_TICKS(DEVCMD_WIFI_SECONDS * 1000));
            esp_wifi_stop();
        }
        esp_wifi_deinit();
    }
    if (err == ESP_OK) {
        devcmd_reply("ok wifi-smoke done heap_free=%lu heap_min=%lu reset_reason=%d",
                     (unsigned long)esp_get_free_heap_size(), (unsigned long)esp_get_minimum_free_heap_size(),
                     (int)esp_reset_reason());
    } else {
        devcmd_reply("err wifi-smoke %s", esp_err_to_name(err));
    }
    devcmd_wifi_running = false;
    vTaskDelete(NULL);
}

// wifi opt (Phase 4.3, docs/PHASE4_3-BUILD.md): the AP link settings for the next `wifi on` (RAM only; the defaults
// again after a reboot). `wifi opt` prints them; `wifi opt reset`; `wifi opt KEY VALUE` with proto bgn|bg|b, txpwr
// 0 (default) or 8..84 (0.25 dBm), beacon 0 or 100..1000 (TU), dtim 0..10, inactive 0 or 10..600 (s), auth
// wpa2|wpa2wpa3, ampdutx default|off|on, http new|old (old: the Phase 4.2 server settings, for a before / after test),
// channel 0 (the scan's pick) or 1..11.
static void devcmd_wifi_opt(int argc, char **argv)
{
    wifi_ap_opts_t o;
    wifi_mode_get_opts(&o);
    int v = 0;
    bool ok = true;
    if (argc == 3 && strcmp(argv[2], "reset") == 0) {
        memset(&o, 0, sizeof(o));
    } else if (argc == 4) {
        const char *k = argv[2], *a = argv[3];
        if (strcmp(k, "proto") == 0 && strcmp(a, "bgn") == 0) {
            o.proto = 0;
        } else if (strcmp(k, "proto") == 0 && strcmp(a, "bg") == 0) {
            o.proto = WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G;
        } else if (strcmp(k, "proto") == 0 && strcmp(a, "b") == 0) {
            o.proto = WIFI_PROTOCOL_11B;
        } else if (strcmp(k, "txpwr") == 0 && (strcmp(a, "0") == 0 || devcmd_parse_int(a, 8, 84, &v))) {
            o.txpwr = (int8_t)v;
        } else if (strcmp(k, "beacon") == 0 && (strcmp(a, "0") == 0 || devcmd_parse_int(a, 100, 1000, &v))) {
            o.beacon_tu = (uint16_t)v;
        } else if (strcmp(k, "dtim") == 0 && devcmd_parse_int(a, 0, 10, &v)) {
            o.dtim = (uint8_t)v;
        } else if (strcmp(k, "inactive") == 0 && (strcmp(a, "0") == 0 || devcmd_parse_int(a, 10, 600, &v))) {
            o.inactive_s = (uint16_t)v;
        } else if (strcmp(k, "auth") == 0 && (strcmp(a, "wpa2") == 0 || strcmp(a, "wpa2wpa3") == 0)) {
            o.auth = strcmp(a, "wpa2wpa3") == 0;
        } else if (strcmp(k, "ampdutx") == 0 && (strcmp(a, "default") == 0 || strcmp(a, "off") == 0 ||
                                                 strcmp(a, "on") == 0)) {
            o.ampdu_tx = strcmp(a, "off") == 0 ? 1 : strcmp(a, "on") == 0 ? 2 : 0;
        } else if (strcmp(k, "http") == 0 && (strcmp(a, "new") == 0 || strcmp(a, "old") == 0)) {
            o.http_old = strcmp(a, "old") == 0;
        } else if (strcmp(k, "channel") == 0 && devcmd_parse_int(a, 0, 11, &v)) {
            o.channel = (uint8_t)v;
        } else if (strcmp(k, "portal") == 0 && (strcmp(a, "43") == 0 || strcmp(a, "0") == 0)) {
            o.portal43 = strcmp(a, "43") == 0;   // Phase 4.4: 43 = the Phase 4.3 captive portal (design 2)
        } else if (strcmp(k, "probes") == 0 && (strcmp(a, "0") == 0 || strcmp(a, "1") == 0)) {
            o.probes = strcmp(a, "1") == 0;   // Phase 5.0: count the softAP's probe requests (wifi_probe.h)
        } else {
            ok = false;
        }
    } else if (argc != 2) {
        ok = false;
    }
    if (!ok) {
        devcmd_reply("err usage: wifi opt [reset | proto bgn|bg|b | txpwr 0|8..84 | beacon 0|100..1000 | dtim 0..10 | "
                     "inactive 0|10..600 | auth wpa2|wpa2wpa3 | ampdutx default|off|on | http new|old | "
                     "channel 0..11 | portal 43|0 | probes 0|1]");
        return;
    }
    wifi_mode_set_opts(&o);
    devcmd_reply("ok wifi opt proto=%u txpwr=%d beacon=%u dtim=%u inactive=%u auth=%s ampdutx=%s http=%s channel=%u "
                 "portal=%u probes=%u (next wifi on)", o.proto, o.txpwr, o.beacon_tu, o.dtim, o.inactive_s,
                 o.auth ? "wpa2wpa3" : "wpa2", o.ampdu_tx == 1 ? "off" : o.ampdu_tx == 2 ? "on" : "default",
                 o.http_old ? "old" : "new", o.channel, o.portal43 ? 43u : 0u, o.probes);
}

// wifi on [IDLE_S] | wifi off | wifi status (Phase 4). `wifi on` is the dev twin of Settings -> Wi-Fi: it starts Wi-Fi
// mode (never at boot) and shows its screen; IDLE_S (30..600, RAM only) shortens the 10 min idle timeout for a test.
// The status line carries the session password: this channel is the dev build's USB console only.
static void devcmd_wifi(int argc, char **argv)
{
    const char *sub = argc > 1 ? argv[1] : "";
    int idle = 0;
    if (strcmp(sub, "on") == 0 && (argc == 2 || (argc == 3 && devcmd_parse_int(argv[2], 30, 600, &idle)))) {
        bool ok = wifi_mode_start((uint32_t)idle * 1000u);
        ui_show_screen("wifi");
        wifi_status_t w;
        wifi_mode_get(&w);
        memset(w.password, 0, sizeof(w.password));
        if (ok) {
            devcmd_reply("ok wifi on (%s) idle_limit_ms=%lu heap_free=%lu", wifi_state_name(w.state),
                         (unsigned long)w.idle_limit_ms, (unsigned long)w.heap_free);
        } else {
            devcmd_reply("err wifi refused: %s", w.msg);
        }
    } else if (strcmp(sub, "off") == 0 && argc == 2) {
        bool was = wifi_mode_active();
        wifi_mode_stop("devcmd");
        devcmd_reply("ok wifi off (%s)", was ? "stopping" : "was not on");
    } else if (strcmp(sub, "status") == 0 && argc == 2) {
        wifi_status_t w;
        wifi_mode_get(&w);
        uint32_t opened = 0;
        int peak = 0;
        web_counts(&opened, &peak);
        static wifi_sta_list_t sl;   // Phase 4.3: the first station's signal as the AP hears it (0: none)
        int sta_rssi = 0;
        if (w.state == WIFI_ON && esp_wifi_ap_get_sta_list(&sl) == ESP_OK && sl.num > 0) {
            sta_rssi = sl.sta[0].rssi;
        }
        web_diag_t wd;   // Phase 4.4: this session's sends that failed, sessions closed unanswered, 503s
        web_diag(&wd);
        wifi_probe_t p;   // Phase 5.0 (T3): this session's probe requests and its read-back event mask
        wifi_mode_probe_get(&p);
        printf("{\"wifi\":{\"state\":\"%s\",\"ssid\":\"%s\",\"password\":\"%s\",\"clients\":%d,\"requests\":%lu,"
               "\"uploads_ok\":%lu,\"uploads_failed\":%lu,\"upload_slot\":%d,\"upload_pct\":%d,\"msg\":\"%s\","
               "\"idle_ms\":%lu,\"idle_limit_ms\":%lu,\"heap_free\":%lu,\"heap_min\":%lu,\"heap_at_start\":%lu,"
               "\"channel\":%d,\"aps_heard\":%d,\"bw\":%d,\"joins\":%lu,\"leaves\":%lu,\"leave_reason\":%d,"
               "\"dns_on\":%s,\"dns_queries\":%lu,\"dns_answers\":%lu,\"redirects\":%lu,\"wrong_host\":%lu,"
               "\"ui_lowmem\":%s,\"dma_largest\":%lu,"
               "\"proto\":%d,\"txpwr\":%d,\"beacon\":%d,\"dtim\":%d,\"inactive\":%d,\"auth\":%d,\"ampdu_tx\":%s,"
               "\"validated\":%s,\"checks_ok\":%lu,\"dns_denied\":%lu,\"http_open\":%d,\"http_opened\":%lu,"
               "\"http_peak\":%d,\"sta_rssi\":%d,"
               "\"session\":%lu,\"requests_session\":%lu,\"heap_min_session\":%lu,\"largest_min_session\":%lu,"
               "\"http_send_fail\":%lu,\"http_send_errno\":%d,\"http_closed_unserved\":%lu,\"guard_503\":%lu,"
               "\"channel_steps\":%lu,\"channel_denied\":%lu,"
               "\"probe_rx\":%lu,\"probe_near\":%lu,\"probe_near_ago_ms\":%lld,\"probe_max_rssi\":%d,"
               "\"event_mask\":%lu,"
               "\"portal\":\"%s\","
               "\"ran\":%s}}\n", wifi_state_name(w.state), w.ssid, w.password, w.clients, (unsigned long)w.requests,
               (unsigned long)w.uploads_ok, (unsigned long)w.uploads_failed, w.upload_slot, w.upload_pct, w.msg,
               (unsigned long)w.idle_ms, (unsigned long)w.idle_limit_ms, (unsigned long)w.heap_free,
               (unsigned long)w.heap_min, (unsigned long)w.heap_at_start,
               w.channel, w.aps_heard, w.bw, (unsigned long)w.joins, (unsigned long)w.leaves, w.leave_reason,
               w.dns_on ? "true" : "false", (unsigned long)captive_queries(), (unsigned long)captive_answers(),
               (unsigned long)w.redirects, (unsigned long)w.wrong_host, display_lowmem_on() ? "true" : "false",
               (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_DMA), w.proto, w.txpwr, w.beacon_tu, w.dtim,
               w.inactive_s, w.auth, w.ampdu_tx ? "true" : "false", w.validated ? "true" : "false",
               (unsigned long)w.checks_ok, (unsigned long)captive_denied(), web_open_sockets(),
               (unsigned long)opened, peak, sta_rssi, (unsigned long)w.session, (unsigned long)w.requests_session,
               (unsigned long)w.heap_min_session, (unsigned long)w.largest_min_session, (unsigned long)wd.send_fail,
               wd.send_errno, (unsigned long)wd.closed_unserved, (unsigned long)wd.guard_503,
               (unsigned long)w.channel_steps, (unsigned long)w.channel_denied,
               (unsigned long)p.rx, (unsigned long)p.near, (long long)p.near_ago_ms, p.max_rssi, (unsigned long)p.mask,
               wifi_mode_portal_open() ? "open" : "captive", wifi_mode_ran() ? "true" : "false");
        fflush(stdout);
        memset(&w, 0, sizeof(w));
    } else if (strcmp(sub, "opt") == 0) {
        devcmd_wifi_opt(argc, argv);
    } else if (strcmp(sub, "conns") == 0 && argc == 2) {
        // Phase 4.4 (docs/PHASE4_4-PLAN.md item 3): the session's last page and API requests, oldest first (web.h)
        static web_conn_t c[WEB_CONNS];
        int n = web_conns(c, WEB_CONNS);
        printf("{\"conns\":[");
        for (int i = 0; i < n; i++) {
            printf("%s{\"kind\":\"%s\",\"t_open\":%lu,\"t_start\":%lu,\"t_end\":%lu,\"bytes\":%lu,\"heap_at_start\":%lu,"
                   "\"heap_min_during\":%lu,\"result\":%d}", i ? "," : "", web_conn_kind(c[i].kind),
                   (unsigned long)c[i].t_open, (unsigned long)c[i].t_start, (unsigned long)c[i].t_end,
                   (unsigned long)c[i].bytes, (unsigned long)c[i].heap_at_start, (unsigned long)c[i].heap_min_during,
                   c[i].result);
        }
        printf("],\"n\":%d}\n", n);
        fflush(stdout);
    } else if (strcmp(sub, "kick") == 0 && argc == 2) {
        // Phase 4.4 (W-DROP): the puck deauthenticates every station; the phone may rejoin by itself or not
        if (!wifi_mode_active()) {
            devcmd_reply("err wifi kick: wi-fi is not on");
        } else {
            wifi_mode_request_kick();
            devcmd_reply("ok wifi kick (every station, within 250 ms)");
        }
    } else {
        devcmd_reply("err usage: wifi on [IDLE_S 30..600] | wifi off | wifi status | wifi opt ... | wifi conns | "
                     "wifi kick");
    }
}

// images: the slots (header, CRC through the flash map), one JSON line.
static void devcmd_images(void)
{
    static char devcmd_img[2600];
    images_json(devcmd_img, sizeof(devcmd_img));
    printf("{\"images\":%s,\"mapped\":%s,\"generation\":%lu}\n", devcmd_img, images_init() ? "true" : "false",
           (unsigned long)images_generation());
    fflush(stdout);
}

static void devcmd_help(void)
{
    devcmd_reply("ok commands: tap X Y | press X Y MS | swipe up|down|left|right X Y | drag X1 Y1 X2 Y2 MS | "
                 "touch down X Y|move X Y|up | redraw | status | game | settings | set ... | act ... | flush | "
                 "autooff-test S | dim-test off|S|0 | poweroff-dryrun | panic | screen %s | ui-boxes | perf [reset] | wifi-smoke | temp | "
                 "brightness PCT | screendump | soft-off | dl | dlwdt 30..300 | wifi on [IDLE_S]|off|status|opt|conns|kick | images | help",
                 ui_screen_names());
}

// Every command wakes the puck from soft-off before it runs, except these: status, game, settings, help, ui-boxes
// and perf only read, soft-off is the command itself, and tap, press, swipe, drag and touch wake it the way a finger
// does (power.c's touch poll).
static bool devcmd_keeps_soft_off(const char *cmd)
{
    static const char *const devcmd_no_wake[] = { "status", "game", "settings", "help", "soft-off", "tap", "press",
                                                  "swipe", "drag", "touch", "ui-boxes", "perf", "images" };
    for (size_t i = 0; i < sizeof(devcmd_no_wake) / sizeof(devcmd_no_wake[0]); i++) {
        if (strcmp(cmd, devcmd_no_wake[i]) == 0) {
            return true;
        }
    }
    return false;
}

static void devcmd_handle(char *line)
{
    char *argv[DEVCMD_ARGS_MAX] = { 0 };
    int argc = 0;
    for (char *tok = strtok(line, " \t"); tok && argc < DEVCMD_ARGS_MAX; tok = strtok(NULL, " \t")) {
        argv[argc++] = tok;
    }
    if (argc == 0) {
        return;
    }
    power_note_usb();   // release plan R1.3: a sign of USB for the standby-off guard
    const char *cmd = argv[0];
    int x, y, ms;
    if (power_is_soft_off() && !devcmd_keeps_soft_off(cmd)) {
        power_wake();
    }

    if (strcmp(cmd, "tap") == 0) {
        if (argc != 3 || !devcmd_parse_int(argv[1], 0, 239, &x) || !devcmd_parse_int(argv[2], 0, 239, &y)) {
            devcmd_reply("err usage: tap X Y (0..239)");
            return;
        }
        devcmd_press(x, y, DEVCMD_TAP_MS);
        devcmd_reply("ok tap %d %d", x, y);
    } else if (strcmp(cmd, "press") == 0) {
        if (argc != 4 || !devcmd_parse_int(argv[1], 0, 239, &x) || !devcmd_parse_int(argv[2], 0, 239, &y) ||
                !devcmd_parse_int(argv[3], 1, 10000, &ms)) {
            devcmd_reply("err usage: press X Y MS (0..239, 1..10000 ms)");
            return;
        }
        devcmd_press(x, y, ms);
        devcmd_reply("ok press %d %d %d", x, y, ms);
    } else if (strcmp(cmd, "swipe") == 0) {
        bool dir_ok = argc == 4 && (strcmp(argv[1], "up") == 0 || strcmp(argv[1], "down") == 0 ||
                                    strcmp(argv[1], "left") == 0 || strcmp(argv[1], "right") == 0);
        if (!dir_ok || !devcmd_parse_int(argv[2], 0, 239, &x) || !devcmd_parse_int(argv[3], 0, 239, &y)) {
            devcmd_reply("err usage: swipe up|down|left|right X Y");
            return;
        }
        devcmd_swipe(argv[1], x, y);
        devcmd_reply("ok swipe %s %d %d", argv[1], x, y);
    } else if (strcmp(cmd, "drag") == 0) {
        int x2, y2;
        if (argc != 6 || !devcmd_parse_int(argv[1], 0, 239, &x) || !devcmd_parse_int(argv[2], 0, 239, &y) ||
                !devcmd_parse_int(argv[3], 0, 239, &x2) || !devcmd_parse_int(argv[4], 0, 239, &y2) ||
                !devcmd_parse_int(argv[5], 1, 10000, &ms)) {
            devcmd_reply("err usage: drag X1 Y1 X2 Y2 MS (0..239, 1..10000 ms)");
            return;
        }
        devcmd_drag(x, y, x2, y2, ms);
        devcmd_reply("ok drag %d %d %d %d %d", x, y, x2, y2, ms);
    } else if (strcmp(cmd, "touch") == 0) {
        // Stateful injection (UX-SPEC 12 item 6): a press that stays down across other commands (a screendump of the
        // radial menu or of the hold ring), moved, then released.
        const char *sub = argc > 1 ? argv[1] : "";
        if ((strcmp(sub, "down") == 0 || strcmp(sub, "move") == 0) && argc == 4 && devcmd_parse_int(argv[2], 0, 239, &x) &&
                devcmd_parse_int(argv[3], 0, 239, &y)) {
            touch_inject_press((int16_t)x, (int16_t)y);
            devcmd_reply("ok touch %s %d %d", sub, x, y);
        } else if (strcmp(sub, "up") == 0 && argc == 2) {
            touch_inject_release();
            devcmd_reply("ok touch up");
        } else {
            devcmd_reply("err usage: touch down X Y | touch move X Y | touch up");
        }
    } else if (strcmp(cmd, "ui-boxes") == 0) {
        static char devcmd_boxes[2560];
        devcmd_ui_boxes(devcmd_boxes, sizeof(devcmd_boxes));
        devcmd_reply("%s", devcmd_boxes);
    } else if (strcmp(cmd, "perf") == 0) {
        if (argc > 2 || (argc == 2 && strcmp(argv[1], "reset") != 0)) {
            devcmd_reply("err usage: perf [reset]");
            return;
        }
        static char devcmd_perf[512];
        devcmd_display_perf_json(devcmd_perf, sizeof(devcmd_perf), argc == 2);
        devcmd_reply("%s", devcmd_perf);
    } else if (strcmp(cmd, "game") == 0) {
        devcmd_game_json();
    } else if (strcmp(cmd, "settings") == 0) {
        devcmd_settings_json();
    } else if (strcmp(cmd, "set") == 0) {
        devcmd_set(argc, argv);
    } else if (strcmp(cmd, "act") == 0) {
        devcmd_act(argc, argv);
    } else if (strcmp(cmd, "flush") == 0) {
        devcmd_reply("ok flush keys=%d", store_flush());
    } else if (strcmp(cmd, "autooff-test") == 0) {
        if (argc != 2 || !devcmd_parse_int(argv[1], 0, 3600, &x)) {
            devcmd_reply("err usage: autooff-test S (1..3600 s; 0 = use the setting)");
            return;
        }
        devcmd_power_autooff_test(x);   // RAM only; the on/off setting still applies
        devcmd_reply("ok autooff-test %d timeout_ms=%lu", x, (unsigned long)power_autooff_timeout_ms());
    } else if (strcmp(cmd, "dim-test") == 0) {
        if (argc == 2 && strcmp(argv[1], "off") == 0) {
            x = AUTODIM_OVERRIDE_OFF;
        } else if (argc != 2 || !devcmd_parse_int(argv[1], 0, 600, &x) || x == 1) {
            devcmd_reply("err usage: dim-test off | S (2..600 s) | 0 (back to the setting)");
            return;
        }
        devcmd_power_dim_test(x);   // RAM only; the setting and NVS do not change
        devcmd_reply("ok dim-test %s", argv[1]);
    } else if (strcmp(cmd, "redraw") == 0) {
        ui_redraw();
        devcmd_reply("ok redraw");
    } else if (strcmp(cmd, "status") == 0) {
        devcmd_status();
    } else if (strcmp(cmd, "poweroff-dryrun") == 0) {
        power_off_dryrun();
        devcmd_reply("ok poweroff-dryrun hold=%d gpio7=%d", power_hold_is_set(), power_hold_pin_level());
    } else if (strcmp(cmd, "panic") == 0) {
        devcmd_reply("ok panic (rebooting)");
        vTaskDelay(pdMS_TO_TICKS(50));
        abort();
    } else if (strcmp(cmd, "screen") == 0) {
        if (argc != 2 || !ui_show_screen(argv[1])) {
            devcmd_reply("err usage: screen %s", ui_screen_names());
            return;
        }
        devcmd_reply("ok screen %s", argv[1]);
    } else if (strcmp(cmd, "wifi-smoke") == 0) {
        if (devcmd_wifi_running) {
            devcmd_reply("err wifi-smoke already running");
            return;
        }
        if (wifi_mode_smoke_conflict()) {
            devcmd_reply("err wifi-smoke refused: Wi-Fi mode ran in this boot (reboot first: panic)");
            return;
        }
        wifi_mode_note_smoke();   // Wi-Fi mode and dl refuse for the rest of this boot
        devcmd_wifi_running = true;
        if (xTaskCreate(devcmd_wifi_task, "devcmd_wifi", 4096, NULL, 5, NULL) != pdPASS) {
            devcmd_wifi_running = false;
            devcmd_reply("err wifi-smoke task");
        }
    } else if (strcmp(cmd, "wifi") == 0) {
        devcmd_wifi(argc, argv);
    } else if (strcmp(cmd, "images") == 0) {
        devcmd_images();
    } else if (strcmp(cmd, "temp") == 0) {
        devcmd_temp();
    } else if (strcmp(cmd, "brightness") == 0) {
        if (argc != 2 || !devcmd_parse_int(argv[1], 0, 100, &x)) {
            devcmd_reply("err usage: brightness PCT (0..100)");
            return;
        }
        display_set_brightness(x);
        devcmd_reply("ok brightness %d", display_get_brightness());
    } else if (strcmp(cmd, "screendump") == 0) {
        int strips = 0, bytes = 0;
        const char *e = devcmd_display_screendump(DEVCMD_SCREENDUMP_MS, &strips, &bytes);
        if (e) {
            devcmd_reply("err screendump %s", e);
        } else {
            devcmd_reply("ok screendump strips=%d bytes=%d", strips, bytes);
        }
    } else if (strcmp(cmd, "soft-off") == 0) {
        power_soft_off();   // the button's soft-off: backlight 0, panel off, LVGL paused; the hold is untouched
        devcmd_reply("ok soft-off");
    } else if (strcmp(cmd, "dl") == 0) {
        if (!power_hold_is_set()) {
            devcmd_reply("err dl refused: hold=0 (a reset would drop power)");
            return;
        }
        if (wifi_mode_active() || wifi_mode_ran()) {
            // Wi-Fi active, or used earlier in this boot: refused, not de-initialised first (carry-forward 14: no dl
            // in a boot where the radio ran; reboot with `panic`, then dl).
            devcmd_reply("err dl refused: wi-fi %s in this boot (reboot first: panic)", wifi_mode_active() ? "is on" : "ran");
            return;
        }
        devcmd_reply("ok dl (rebooting to download mode)");
        usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(200));
        vTaskDelay(pdMS_TO_TICKS(50));   // let the host read the reply before the port's device resets
        devcmd_power_reboot_to_download();
        devcmd_reply("err dl refused: hold=0 (a reset would drop power)");   // only if the hold dropped meanwhile
    } else if (strcmp(cmd, "dlwdt") == 0) {
        // Batch 5.5a (PLAN Phase 0 step 3.5, the watchdog-timeout test): dl's two gates, then the RTC watchdog armed
        // (a core reset after S) and read back, then dl's reset into download mode WITHOUT dl's watchdog disable. One
        // word: "dl wdt 60" is a plain dl (the dl branch compares the whole first word).
        int s = 0;
        int gate = devcmd_power_dlwdt_gate(power_hold_is_set(), wifi_mode_active() || wifi_mode_ran(),
                                           argc == 2 ? argv[1] : NULL, &s);
        if (gate == DLWDT_DENY_HOLD) {
            devcmd_reply("err dlwdt denied: hold=0 (a reset would drop power)");
            return;
        }
        if (gate == DLWDT_DENY_WIFI) {
            devcmd_reply("err dlwdt denied: wi-fi ran in this boot (reboot first: panic)");
            return;
        }
        if (gate != DLWDT_OK) {
            devcmd_reply("err usage: dlwdt 30..300");
            return;
        }
        uint32_t cfg0 = 0, cfg1 = 0;
        uint32_t slow_hz = devcmd_power_arm_rtc_wdt(s, &cfg0, &cfg1);
        devcmd_reply("ok dlwdt %d cfg0=0x%08lx cfg1=0x%08lx slow_hz=%lu (rebooting to download mode)", s,
                     (unsigned long)cfg0, (unsigned long)cfg1, (unsigned long)slow_hz);
        usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(200));
        vTaskDelay(pdMS_TO_TICKS(50));   // let the host read the reply before the port's device resets
        cfg0 = devcmd_power_reboot_to_download_wdt();   // returns only if the hold dropped meanwhile, disarmed
        devcmd_reply("err dlwdt denied: hold=0 (watchdog disarmed, cfg0=0x%08lx)", (unsigned long)cfg0);
    } else if (strcmp(cmd, "help") == 0) {
        devcmd_help();
    } else {
        devcmd_reply("err unknown command '%s' (try help)", cmd);
    }
}

static void devcmd_task(void *arg)
{
    char line[DEVCMD_LINE_MAX];
    size_t len = 0;
    bool overflow = false;
    ESP_LOGI(devcmd_TAG, "ready (type help)");
    for (;;) {
        uint8_t c;
        if (usb_serial_jtag_read_bytes(&c, 1, portMAX_DELAY) != 1) {
            continue;
        }
        if (c == '\r' || c == '\n') {
            if (overflow) {
                devcmd_reply("err line too long");
            } else if (len > 0) {
                line[len] = '\0';
                devcmd_handle(line);
            }
            len = 0;
            overflow = false;
        } else if (len < sizeof(line) - 1) {
            line[len++] = (char)c;
        } else {
            overflow = true;
        }
    }
}

void devcmd_start(void)
{
    usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    esp_err_t err = usb_serial_jtag_driver_install(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(devcmd_TAG, "usb_serial_jtag driver: %s", esp_err_to_name(err));
        return;
    }
    // stdout goes through the driver too, so console output and command input don't race.
    usb_serial_jtag_vfs_use_driver();
    // 6 KB (was 4 KB): poweroff-dryrun and dl now reach store_flush() (NVS writes) on this task.
    xTaskCreate(devcmd_task, "devcmd", 6144, NULL, 5, NULL);
}

#endif // CONFIG_LIFEPUCK_DEV_BUILD
