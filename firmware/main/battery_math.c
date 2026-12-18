#include "battery_math.h"

float batt_volts_from_adc_mv(int adc_mv)
{
    float adc_v = (float)adc_mv / 1000.0f + 0.02f;
    return adc_v * 4.0f;
}

int batt_percent(float volts)
{
    float pct = (volts - BATT_EMPTY_V) / (BATT_FULL_V - BATT_EMPTY_V) * 100.0f;
    if (pct < 0.0f) {
        return 0;
    }
    if (pct > 100.0f) {
        return 100;
    }
    return (int)pct;
}

bool batt_low_update(batt_low_t *st, float volts, bool charging)
{
    if (!charging && volts >= BATT_PLAUSIBLE_MIN_V && volts <= BATT_EMPTY_V) {
        if (st->low_count < BATT_LOW_SAMPLES) {
            st->low_count++;
        }
    } else {
        st->low_count = 0;
    }
    return st->low_count >= BATT_LOW_SAMPLES;
}
