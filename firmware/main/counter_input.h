// How the counter screen reads touch input. PURE C (no LVGL), host-tested. The UI feeds it LVGL's events and acts
// on the answers; game.h does the rest.
#pragma once
#include <stdbool.h>

// Carry-forward 3: LVGL 8.4 still sends SHORT_CLICKED and CLICKED when a press that produced a GESTURE is released
// (lv_indev.c indev_proc_release only checks scroll_obj and long_pr_sent, not gesture_sent). Without this filter a
// swipe would count +-5 and then +-1. One press = PRESSED ... RELEASED.
typedef struct {
    bool gesture_seen;   // a GESTURE came during the current press
    int start_x, start_y;   // where the current press started (a swipe applies to the half it started in)
} cin_t;

void cin_pressed(cin_t *c, int x, int y);   // LV_EVENT_PRESSED: a new press starts
void cin_gesture(cin_t *c);                 // LV_EVENT_GESTURE during this press
bool cin_click_allowed(const cin_t *c);     // on SHORT_CLICKED: false if this press was a swipe

// The long-press radial menu (stock 0x4201036e): drag to a quadrant, act on release. A finger within 50 px of the
// centre (dx^2 + dy^2 <= 2500) selects nothing; otherwise the quadrant, split at 120 on both axes.
typedef enum {
    RADIAL_NONE = 0,
    RADIAL_MENU = 1,      // top-left: the menu screen
    RADIAL_TOGGLE = 2,    // top-right: reset, then 1P <-> 2P
    RADIAL_HISTORY = 3,   // bottom-right: the history view
    RADIAL_RESET = 4,     // bottom-left: reset the game in the current mode
} radial_t;
radial_t radial_pick(int x, int y);
const char *radial_name(radial_t r);   // "none", "menu", "toggle", "history", "reset"
