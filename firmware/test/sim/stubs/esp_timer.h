// Host stub (test/sim): esp_timer_get_time() for the coin flip's mixer (ui_coin.c), from LVGL's simulated ms tick.
#pragma once
#include <stdint.h>
uint32_t lv_tick_get(void);
static inline int64_t esp_timer_get_time(void)
{
    return (int64_t)lv_tick_get() * 1000;
}
