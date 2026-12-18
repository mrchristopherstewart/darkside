// The UI: the Phase 3 screens (docs/UX-SPEC.md rev 2) and the Phase 1 bring-up screens.
// Screens draw the model (app.h) and turn touches into app_* calls; they keep no game state of their own.
#pragma once
#include <stdbool.h>
#include <stddef.h>

// Build every screen (under the LVGL lock) and show the counter. After app_init().
void ui_start(void);
// Before ui_start, on a cold boot only (main.c: a power-on reset): ui_start then shows the boot splash over the first
// screen for 1.2 s (ui_splash.c). Touches during it are ignored.
void ui_splash_request(void);

// Screen names: counter, menu, setlife, colours, timer, history, settings, brightness, autooff, system, coin
// (Phase 5), the bring-up screens pattern, touch, battery, and wifi (Phase 4; showing it does not start Wi-Fi).
// Returns false for an unknown name. Takes the LVGL lock.
bool ui_show_screen(const char *name);
const char *ui_screen_name(void);
const char *ui_screen_names(void);   // "counter|menu|...", for devcmd's help

// Full-frame redraw (for screen captures). Takes the LVGL lock.
void ui_redraw(void);

// The last input event a screen saw, e.g. "tap 120,60", "swipe up", "click dropped", "radial menu".
void ui_last_input(char *buf, size_t len);

// The counter's radial menu: open (during a long press), and the quadrant the finger is on ("none", "menu", ...).
bool ui_radial_open(void);
const char *ui_radial_selection(void);
// The counter's hold-to-confirm overlay: "none", "reset" or "toggle".
const char *ui_confirm_state(void);

#include "sdkconfig.h"
#if CONFIG_LIFEPUCK_DEV_BUILD
// devcmd ui-boxes (dev only): one JSON line with the current screen's boxes and touch targets. Takes the LVGL lock.
int devcmd_ui_boxes(char *buf, size_t len);
// Phase 4 (dev only, RAM): the A13 fallback "opaque plate" behind the number over an image (ui_counter.c). Caller holds
// the LVGL lock.
void devcmd_ui_set_img_plate(bool on);
// The drop shadow's offset over images (0..6 px, 0 = off; default 3), RAM only, for the A13 measurement.
void devcmd_ui_set_img_shadow(int px);
int devcmd_ui_img_shadow(void);
bool devcmd_ui_img_plate(void);
// Phase 5 (dev only, RAM): the coin flip's source: r >= 0 makes every flip give coin_pick(r & 1) (0: heads / P1,
// 1: tails / P2), -1 goes back to esp_random(). Caller holds the LVGL lock.
void devcmd_ui_coin_next(int r);
#endif
