// Phase 5.4 (docs/PHASE5-PLAN.md batch 5.4): when the backlight dims. PURE C, host-tested. power.c polls it; bl_ctl.c
// runs the ramp. After AUTODIM_TIMEOUT_MS without a touch, unless the setting is off or a block bit is set.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define AUTODIM_TIMEOUT_MS 60000u

// One bit per reason it may not dim (the plan's finding 6); clearing one leaves the others. DIMBLK_UPDATE is batch 5.5's
// Update mode: nothing sets it yet.
#define DIMBLK_TIMER   (1u << 0)   // the round timer runs (Q10)
#define DIMBLK_WIFI    (1u << 1)   // Wi-Fi mode (Q11)
#define DIMBLK_LOWBATT (1u << 2)   // the 10 % warning is up
#define DIMBLK_ALERT   (1u << 3)   // a timer-end alert is pending
#define DIMBLK_UPDATE  (1u << 4)

// A dev-only, RAM-only override (devcmd dim-test): off, or seconds replacing the 60 s, or none.
#define AUTODIM_OVERRIDE_NONE 0
#define AUTODIM_OVERRIDE_OFF  (-1)

bool autodim_should_dim(bool enabled, int64_t idle_ms, uint32_t timeout_ms, uint32_t block_mask);
void autodim_apply_override(int override_s, bool *enabled, uint32_t *timeout_ms);

// One poll: what to do now. A dim is asked for once per idle stretch, so a brightness change on a dimmed screen stays
// put. A dimmed screen that should not be dimmed undims: a touch has already done that itself, so this is how a
// blocker arriving on a dimmed screen makes it readable. fired is the caller's, false at the start.
typedef enum { AUTODIM_NONE, AUTODIM_DIM, AUTODIM_UNDIM } autodim_action_t;
autodim_action_t autodim_step(bool *fired, bool want_dim, bool dimmed);
