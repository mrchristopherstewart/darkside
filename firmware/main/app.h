// The model: the settings and the game, and every change the UI and devcmd can make. Each action applies the change
// (game.c / settings.c), starts the save debounce (store.c), keeps the backlight and auto-off in step (display.c,
// power.c) and tells the UI. Screens only call these and draw; they hold no game state of their own.
// Every function here must be called with the LVGL port lock held (LVGL event handlers already hold it; devcmd
// takes it with app_lock()).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "game.h"
#include "settings.h"

#define APP_CHANGED_GAME      1u   // lives, mode, history, start lives
#define APP_CHANGED_TIMER     2u   // timer state, duration or remaining
#define APP_CHANGED_SETTINGS  4u   // brightness, battery, colours, images, auto-off

void app_init(void);    // boot, before LVGL: store_load() into the model
void app_start(void);   // after LVGL and the UI: apply brightness and auto-off, start the game clock
void app_lock(void);
void app_unlock(void);

const game_t *app_game(void);
const settings_t *app_settings(void);

// The UI's listener, called (under the lock) after every change with APP_CHANGED_* bits.
void app_set_listener(void (*cb)(unsigned what));

// Counter input (stock gestures).
bool app_tap(int x, int y);
bool app_swipe(bool up, int x0, int y0);
// Game actions.
void app_set_life(int player, int life);         // direct (devcmd test setup); no history
void app_set_start_life(int player, int life);   // Set Life
void app_reset(void);
void app_toggle_players(void);
bool app_undo(void);                             // Phase 5: undo the newest burst (game_undo); false if none
unsigned app_timer_end_seq(void);                // Phase 5.2: bumps at every timer end; the alert's pending marker
void app_timer_toggle(void);
void app_timer_reset(void);
void app_timer_enable(bool on);
void app_timer_set_duration(uint32_t secs);
bool app_timer_step(int minutes);                // the Timer screen's steppers (game_timer_step's guard)
// Settings.
void app_set_brightness(int pct);
void app_set_show_battery(bool on);
int app_battery_mode(void);                      // Phase 5.3: 0 hidden, 1 bar, 2 % (derived: settings_battery_mode)
void app_set_battery_mode(int mode);
bool app_autodim(void);                          // Phase 5.4: the Settings wedge's AUTO-DIM
void app_set_autodim(bool on);
void app_set_color(int player, uint32_t rgb);
void app_set_image(int player, int image);       // Phase 4: 0 = the colour, 1..SETTINGS_IMAGE_MAX = an image slot + 1
void app_set_autooff(bool enabled, int minutes);
