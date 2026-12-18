// The boot splash data (tools/make_splash.py output). Generated.
#pragma once
#include <stdint.h>

typedef struct {
    uint8_t x, y, len;   // pixels x .. x + len - 1 of screen row y
} ui_splash_run_t;

#define UI_SPLASH_RUNS 347

extern const ui_splash_run_t ui_splash_runs[UI_SPLASH_RUNS];
extern const uint8_t ui_splash_ix[];    // one palette index per run pixel, run after run
extern const uint8_t ui_splash_pal[];   // R, G, B per palette entry
