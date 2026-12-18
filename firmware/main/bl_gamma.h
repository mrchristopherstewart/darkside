// Backlight gamma: perceived brightness (percent) to 10-bit LEDC duty. Pure C, host-tested.
#pragma once
#include <stdint.h>

#define BL_GAMMA_MIN_PCT 5
#define BL_GAMMA_MAX_PCT 100
#define BL_DUTY_MAX      1023

// pct is clamped to 5..100; returns round(1023 * (pct / 100)^2.2).
uint16_t bl_gamma_duty(int pct);
