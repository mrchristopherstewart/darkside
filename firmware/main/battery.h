// Battery voltage (ADC1 ch4, GPIO4, 2.5 dB, x4 divider), percent and charging (GPIO20).
#pragma once
#include <stdbool.h>
#include "esp_err.h"

typedef struct {
    float volts;
    int percent;
    bool charging;     // GPIO20 low (probable polarity)
    bool calibrated;   // ADC calibration scheme available; the low-battery cut-off needs it
    int adc_mv;
    bool valid;        // at least one sample taken
} battery_state_t;

esp_err_t battery_init(void);

// 1 s sampling task; it also runs the low-battery cut-off (PLAN D2).
void battery_start(void);

void battery_get(battery_state_t *out);

#include "sdkconfig.h"
#if CONFIG_LIFEPUCK_DEV_BUILD
// devcmd set batt-pct (UX-SPEC 12 item 6): fake the percent battery_get() reports (0..100; -1 = measured). The
// low-battery cut-off reads the battery task's own sample, so it never sees the fake value.
void devcmd_battery_fake_pct(int pct);
// Phase 5.3: the fake percent, or -1 = none (ui_lowbatt.c: which input the moving average takes).
int devcmd_battery_fake_pct_get(void);
// Phase 5.3: devcmd set batt-chg: fake the charging flag battery_get() reports (0 / 1; -1 = measured). Display only, as
// the percent: the cut-off reads the task's own sample.
void devcmd_battery_fake_chg(int chg);
#endif
