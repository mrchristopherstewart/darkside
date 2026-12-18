#include "batt_ui.h"

#include <string.h>
#include "battery_math.h"

void batt_ui_init(batt_ui_t *b)
{
    memset(b, 0, sizeof(*b));
    b->shown = -1;
    b->armed = true;
}

float batt_ui_input(float volts, int fake_pct)
{
    if (fake_pct >= 0) {
        return (float)fake_pct;
    }
    float pct = (volts - BATT_EMPTY_V) * 100.0f;
    return pct < 0.0f ? 0.0f : pct > 100.0f ? 100.0f : pct;
}

bool batt_ui_sample(batt_ui_t *b, float input_pct, bool gpio_charging)
{
    b->win[b->next] = input_pct;
    b->next = (uint8_t)((b->next + 1) % BATT_UI_WINDOW);
    if (b->n < BATT_UI_WINDOW) {
        b->n++;
    }
    float sum = 0.0f;
    for (int i = 0; i < b->n; i++) {
        sum += b->win[i];
    }
    b->avg = sum / (float)b->n;

    float d = b->avg - (float)b->shown;
    if (b->shown < 0 || d >= BATT_UI_JUMP || d <= -BATT_UI_JUMP) {
        b->shown = (int8_t)(b->avg + 0.5f);
    } else if (d < -BATT_UI_HYST) {
        b->shown--;
    } else if (d >= 1.0f) {
        b->shown++;   // Phase 5.4: the last step of a rise settles on a steady reading (PHASE5_3-KAREN finding 1)
    }

    b->chg_run = gpio_charging ? (b->chg_run < BATT_UI_CHG_SAMPLES ? b->chg_run + 1 : b->chg_run) : 0;
    b->charging = b->chg_run >= BATT_UI_CHG_SAMPLES;
    if (b->charging || b->avg > BATT_UI_REARM_ABOVE) {
        b->armed = true;
    }
    bool low = !b->charging && b->avg < BATT_UI_WARN_BELOW;
    b->low_run = low ? (b->low_run < BATT_UI_WARN_SAMPLES ? b->low_run + 1 : b->low_run) : 0;
    if (b->armed && b->low_run >= BATT_UI_WARN_SAMPLES) {
        b->armed = false;
        return true;
    }
    return false;
}
