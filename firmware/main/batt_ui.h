// Phase 5.3: what the battery plate and the 10 % warning are told (docs/PHASE5-PLAN.md batch 5.3). Pure C, host-tested;
// it is fed one sample a second by ui_lowbatt.c and touches no hardware, so it can never reach the cut-off.
//   the input:   the percent as a float: a dev fake's value while one is active, else (V - 3.30) x 100 clamped to 0..100.
//   the average: over the last BATT_UI_WINDOW samples (fewer just after boot).
//   the shown value: a change of BATT_UI_JUMP or more jumps to the rounded average; inside that band it steps down
//                once the average is under shown - BATT_UI_HYST and up once it is 1.0 or more above shown, so a reading
//                alternating 11 / 10 neither flickers nor stalls, and a rise settles on a steady reading.
//   charging:    only after BATT_UI_CHG_SAMPLES samples in a row with GPIO20 low, so one flicker counts for nothing.
//   the warning: fires once, on BATT_UI_WARN_SAMPLES samples in a row with the average under BATT_UI_WARN_BELOW while not
//                charging. It re-arms after debounced charging, or once the average is above BATT_UI_REARM_ABOVE.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define BATT_UI_WINDOW       10
#define BATT_UI_JUMP         1.5f
#define BATT_UI_HYST         0.5f
#define BATT_UI_WARN_BELOW   11.0f   // a truncated reading of 10 or less
#define BATT_UI_REARM_ABOVE  15.0f
#define BATT_UI_WARN_SAMPLES 5
#define BATT_UI_CHG_SAMPLES  5

typedef struct {
    float win[BATT_UI_WINDOW];
    float avg;
    uint8_t n, next, low_run, chg_run;
    int8_t shown;      // 0..100; -1 before the first sample
    bool charging;     // debounced
    bool armed;
} batt_ui_t;

void batt_ui_init(batt_ui_t *b);
// fake_pct: a dev fake's percent, or < 0 for none (the release build has none).
float batt_ui_input(float volts, int fake_pct);
// One sample. Returns true on the sample that fires the warning.
bool batt_ui_sample(batt_ui_t *b, float input_pct, bool gpio_charging);
