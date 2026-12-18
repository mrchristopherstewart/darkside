// Battery maths and the low-battery debounce. Pure C, host-tested.
#pragma once
#include <stdbool.h>

#define BATT_EMPTY_V        3.30f   // 0 % and the low-battery cut-off (stock)
#define BATT_FULL_V         4.30f   // 100 % (stock)
#define BATT_PLAUSIBLE_MIN_V 2.50f  // below this the reading is treated as a sensor fault, never acted on
#define BATT_LOW_SAMPLES    5       // consecutive low samples (1 s apart) before the cut-off

// Stock formula: V_batt = (V_adc + 0.02 V) * 4, with V_adc = adc_mv / 1000.
float batt_volts_from_adc_mv(int adc_mv);

// Stock formula: (V - 3.3) / (4.3 - 3.3) * 100, truncated, clamped to 0..100.
int batt_percent(float volts);

typedef struct {
    int low_count;
} batt_low_t;

// Feed one sample. Returns true once BATT_LOW_SAMPLES consecutive samples were
// plausible, <= BATT_EMPTY_V and taken while not charging. Any other sample resets the count.
bool batt_low_update(batt_low_t *st, float volts, bool charging);
