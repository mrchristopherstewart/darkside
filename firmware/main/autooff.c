#include "autooff.h"

void autooff_init(autooff_t *a, int64_t now_ms)
{
    a->last_activity_ms = now_ms;
}

void autooff_activity(autooff_t *a, int64_t now_ms)
{
    a->last_activity_ms = now_ms;
}

uint32_t autooff_timeout_ms(bool enabled, int minutes, int test_s)
{
    if (!enabled) {
        return 0;
    }
    if (test_s > 0) {
        return (uint32_t)test_s * 1000u;
    }
    return minutes > 0 ? (uint32_t)minutes * 60000u : 0;
}

bool autooff_poll(autooff_t *a, int64_t now_ms, uint32_t timeout_ms, bool timer_running)
{
    if (timer_running || timeout_ms == 0) {
        // A running timer holds the countdown at zero. With auto-off disabled, enabling it later also starts a
        // full countdown.
        a->last_activity_ms = now_ms;
        return false;
    }
    return now_ms - a->last_activity_ms >= (int64_t)timeout_ms;
}

int64_t autooff_idle_ms(const autooff_t *a, int64_t now_ms)
{
    return now_ms - a->last_activity_ms;
}

bool autooff_usb_recent(int64_t last_seen_ms, int64_t now_ms, int64_t window_ms)
{
    return last_seen_ms >= 0 && now_ms - last_seen_ms < window_ms;
}
