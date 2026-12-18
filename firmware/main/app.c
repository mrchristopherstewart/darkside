#include "app.h"

#include "display.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "power.h"
#include "store.h"

static const char *TAG = "app";

#define APP_TICK_MS 200   // game clock and timer resolution (the LVGL tick stops in soft-off, and so do they)

static settings_t s_settings;
static game_t s_game;
static void (*s_listener)(unsigned what);
static uint32_t s_last_tick;
static unsigned s_timer_end_seq;   // Phase 5.2: bumps at every GAME_ADV_TIMER_END; the alert's pending marker

void app_lock(void)
{
    lvgl_port_lock(0);
}

void app_unlock(void)
{
    lvgl_port_unlock();
}

const game_t *app_game(void)
{
    return &s_game;
}

const settings_t *app_settings(void)
{
    return &s_settings;
}

unsigned app_timer_end_seq(void)
{
    return s_timer_end_seq;
}

void app_set_listener(void (*cb)(unsigned what))
{
    s_listener = cb;
}

// After every change: save (debounced), keep power.c in step, tell the UI.
static void changed(unsigned what)
{
    store_note_change();
    power_set_timer_running(game_timer_running(&s_game));
    if (what & APP_CHANGED_SETTINGS) {
        power_set_autooff(s_settings.autooff_enabled, s_settings.autooff_min);
    }
    if (s_listener) {
        s_listener(what);
    }
}

void app_init(void)
{
    store_load(&s_settings, &s_game);
    ESP_LOGI(TAG, "%dP, life %d/%d, brightness %d, auto-off %s %d min, timer %u/%u s state %d",
             s_game.players, s_game.life[0], s_game.life[1], s_settings.brightness,
             s_settings.autooff_enabled ? "on" : "off", s_settings.autooff_min,
             (unsigned)s_game.timer.remaining_s, (unsigned)s_game.timer.duration_s, s_game.timer.state);
}

static void app_tick_cb(lv_timer_t *t)
{
    uint32_t elapsed = lv_tick_elaps(s_last_tick);
    s_last_tick += elapsed;
    unsigned f = game_advance(&s_game, elapsed);
    if (f & GAME_ADV_TIMER_END) {
        s_timer_end_seq++;            // Phase 5.2: the alert is pending until seen (ui_counter.c)
        changed(APP_CHANGED_TIMER);   // the timer paused at 0: a state change, saved
    } else if ((f & GAME_ADV_TIMER) && s_listener) {
        s_listener(APP_CHANGED_TIMER);   // a tick is not a change (saved every 60 s while running, savepol.h)
    }
}

void app_start(void)
{
    display_set_brightness(s_settings.brightness);
    power_set_autooff(s_settings.autooff_enabled, s_settings.autooff_min);
    power_set_autodim(s_settings.autodim);
    power_set_timer_running(game_timer_running(&s_game));
    app_lock();
    s_last_tick = lv_tick_get();
    lv_timer_create(app_tick_cb, APP_TICK_MS, NULL);
    app_unlock();
}

bool app_tap(int x, int y)
{
    game_set_now_ms(&s_game, lv_tick_get());   // Phase 5: the burst marks use the delta chip's clock
    bool c = game_tap(&s_game, x, y);
    if (c) {
        changed(APP_CHANGED_GAME);
    }
    return c;
}

bool app_swipe(bool up, int x0, int y0)
{
    game_set_now_ms(&s_game, lv_tick_get());
    bool c = game_swipe(&s_game, up, x0, y0);
    if (c) {
        changed(APP_CHANGED_GAME);
    }
    return c;
}

void app_set_life(int player, int life)
{
    game_set_life(&s_game, player, life);
    changed(APP_CHANGED_GAME);
}

void app_set_start_life(int player, int life)
{
    game_set_start_life(&s_game, player, life);
    changed(APP_CHANGED_GAME);
}

void app_reset(void)
{
    game_reset(&s_game);
    changed(APP_CHANGED_GAME | APP_CHANGED_TIMER);
}

void app_toggle_players(void)
{
    game_toggle_players(&s_game);
    changed(APP_CHANGED_GAME | APP_CHANGED_TIMER);
}

bool app_undo(void)
{
    bool c = game_undo(&s_game);
    if (c) {
        changed(APP_CHANGED_GAME);
    }
    return c;
}

void app_timer_toggle(void)
{
    if (game_timer_toggle(&s_game)) {
        changed(APP_CHANGED_TIMER);
    }
}

void app_timer_reset(void)
{
    game_timer_reset(&s_game);
    changed(APP_CHANGED_TIMER);
}

void app_timer_enable(bool on)
{
    game_timer_enable(&s_game, on);
    changed(APP_CHANGED_TIMER);
}

void app_timer_set_duration(uint32_t secs)
{
    game_timer_set_duration(&s_game, secs);
    changed(APP_CHANGED_TIMER);
}

bool app_timer_step(int minutes)
{
    bool c = game_timer_step(&s_game, minutes);
    if (c) {
        changed(APP_CHANGED_TIMER);
    }
    return c;
}

void app_set_brightness(int pct)
{
    s_settings.brightness = (uint8_t)(pct < 0 ? 0 : pct > 255 ? 255 : pct);
    settings_validate(&s_settings);
    display_set_brightness(s_settings.brightness);
    changed(APP_CHANGED_SETTINGS);
}

void app_set_show_battery(bool on)
{
    s_settings.show_battery = on;
    changed(APP_CHANGED_SETTINGS);
}

int app_battery_mode(void)
{
    return settings_battery_mode(&s_settings);
}

void app_set_battery_mode(int mode)
{
    settings_set_battery_mode(&s_settings, mode);
    changed(APP_CHANGED_SETTINGS);
}

bool app_autodim(void)
{
    return s_settings.autodim;
}

void app_set_autodim(bool on)
{
    s_settings.autodim = on;
    power_set_autodim(on);
    changed(APP_CHANGED_SETTINGS);
}

void app_set_color(int player, uint32_t rgb)
{
    if (player == 0 || player == 1) {
        s_settings.color[player] = rgb & 0xFFFFFFu;
        changed(APP_CHANGED_SETTINGS);
    }
}

void app_set_image(int player, int image)
{
    if ((player == 0 || player == 1) && image >= 0 && image <= SETTINGS_IMAGE_MAX) {
        s_settings.image[player] = (uint8_t)image;
        changed(APP_CHANGED_SETTINGS);
    }
}

void app_set_autooff(bool enabled, int minutes)
{
    s_settings.autooff_enabled = enabled;
    s_settings.autooff_min = (uint8_t)(minutes < 0 ? 0 : minutes > 255 ? 255 : minutes);
    settings_validate(&s_settings);
    changed(APP_CHANGED_SETTINGS);
}
