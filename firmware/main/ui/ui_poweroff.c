// Batch 5.6 rev 3 (docs/PHASE5_6-POWEROFF-PLAN.md R3-4): the long press's cue. One full-screen object on
// lv_layer_top(), as the low-battery overlay (ui_lowbatt.c), drawn opaque by its own callback. It is only ever shown
// just before the real power-off, so it is never hidden again. It takes no lock itself: power.c holds the LVGL lock
// (a bounded wait, so the cut never waits on the UI). The object keeps LVGL's default PRESS_LOCK and has no click
// handler, so a tap during the cue's 500 ms reaches nothing beneath it.
#include "ui_internal.h"
#include "ui_poweroff.h"

static lv_obj_t *s_cue;

static void cue_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_DRAW_MAIN) {
        lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
        th_rect(ctx, 0, 0, 240, 240, 0, TH_VOID, LV_OPA_COVER, 0, 0, 0);
        th_text(ctx, TH_STEP, TH_TEXT, LV_OPA_COVER, 120, 124, 0, 0, "POWERING OFF");
        th_text(ctx, TH_LABEL, TH_DIM, LV_OPA_COVER, 120, 148, 0, 0, "release the button");
    }
}

void ui_poweroff_create(void)
{
    s_cue = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_cue);
    lv_obj_set_size(s_cue, 240, 240);
    lv_obj_clear_flag(s_cue, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_flag(s_cue, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(s_cue, cue_event_cb, LV_EVENT_DRAW_MAIN, NULL);
}

void ui_poweroff_cue_locked(void)
{
    if (s_cue == NULL) {
        return;
    }
    lv_obj_clear_flag(s_cue, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_cue);   // above the boot splash and any overlay, whatever order they were made in
    lv_obj_invalidate(s_cue);   // drawn by the LVGL task during power.c's 500 ms pause: no flush wait here (rev 3.4)
}
