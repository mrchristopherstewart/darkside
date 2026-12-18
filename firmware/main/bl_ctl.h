// Phase 5.4 (docs/PHASE5-PLAN.md batch 5.4): the backlight's state machine, {awake, ramping, dimmed, asleep}. PURE C,
// host-tested, no hardware: each call returns the duty to write, or BL_CTL_NO_WRITE. display.c makes each call and its
// LEDC write together under one mutex, so a ramp write can never land after soft-off's 0 (the plan's finding 7).
//   The ramp is software: BL_CTL_RAMP_STEPS writes, one per bl_ctl_tick(), even steps of perceived % through the gamma
//   table down to bl_ctl_dim_pct(). Undim and a brightness change restore at once, from the ramp too.
//   Asleep wins: while asleep nothing but bl_ctl_sleep(false) leaves that state and nothing writes but the sleep's 0.
//   Below 25 % the dim level is the 5 % floor, and at 5 % there is nothing to dim to: bl_ctl_dim() stays awake, so a
//   screen that did not change does not swallow the next touch.
#pragma once
#include <stdbool.h>

#define BL_CTL_NO_WRITE   (-1)
#define BL_CTL_RAMP_STEPS 15     // at one tick per 20 ms: 300 ms

typedef enum { BL_CTL_AWAKE, BL_CTL_RAMPING, BL_CTL_DIMMED, BL_CTL_ASLEEP } bl_ctl_state_t;

typedef struct {
    bl_ctl_state_t state;
    int pct;     // the set brightness, perceived %; 0 = off
    int step;    // ramp steps done
} bl_ctl_t;

void bl_ctl_init(bl_ctl_t *b);
int bl_ctl_dim_pct(int pct);                  // max(5, round(0.2 x pct))
int bl_ctl_set_brightness(bl_ctl_t *b, int pct);   // clears a dim; asleep: remembered, no write
int bl_ctl_dim(bl_ctl_t *b);
int bl_ctl_undim(bl_ctl_t *b);
int bl_ctl_sleep(bl_ctl_t *b, bool sleep);    // false: awake, no write; the caller restores with set_brightness
int bl_ctl_tick(bl_ctl_t *b);
bool bl_ctl_is_dimmed(const bl_ctl_t *b);     // true while ramping too (the plan's finding 28)
