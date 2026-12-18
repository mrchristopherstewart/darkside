#pragma once
// Batch 5.6 rev 3 (docs/PHASE5_6-POWEROFF-PLAN.md): the long press's "POWERING OFF" cue, one full-screen object on
// lv_layer_top(). The caller (power.c, the button task) holds the LVGL lock, taken with a bounded wait.

void ui_poweroff_create(void);       // ui_start, under its lock: created hidden
void ui_poweroff_cue_locked(void);   // show it and invalidate it (the LVGL task draws it); the caller holds the LVGL lock
