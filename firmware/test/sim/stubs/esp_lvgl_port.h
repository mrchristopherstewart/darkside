// Host stub (test/sim): the LVGL port lock (the simulator is single-threaded).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"
bool lvgl_port_lock(uint32_t timeout_ms);
void lvgl_port_unlock(void);
