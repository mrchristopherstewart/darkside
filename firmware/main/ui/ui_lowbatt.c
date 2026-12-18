// Phase 5.3 (docs/PHASE5-PLAN.md batch 5.3): the 1 s sample that feeds batt_ui.c, on every screen, and the 10 % warning
// (UX-SPEC 10.10): one full-screen object on lv_layer_top(), so it covers whatever screen is up. It only reads
// battery_get(): it never powers off and never touches Wi-Fi. A sample that changes nothing draws nothing.
// The overlay is a single object drawn by its own callback, and its 8 s are counted on the sample's own timer: boot
// heap is what Wi-Fi mode has to live on (PHASE5_2-SESSION-LARRY, H5-GUARD).
#include <stdio.h>
#include "autodim.h"
#include "battery.h"
#include "batt_ui.h"
#include "power.h"
#include "ui_internal.h"

#define LOWBATT_TICK_MS       1000
#define LOWBATT_OVERLAY_TICKS 8      // the overlay's life in samples: closes by itself after 8 s

static batt_ui_t s_bu;
static lv_obj_t *s_overlay;
static int s_overlay_ticks;          // samples left; 0: hidden
static char s_title[20];

int ui_lowbatt_shown(void)
{
    return s_bu.shown;
}

static void overlay_close(void)
{
    if (s_overlay_ticks) {
        s_overlay_ticks = 0;
        lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
        power_dim_block(DIMBLK_LOWBATT, false);
    }
}

// The whole press belongs to the overlay (PRESS_LOCK, on by default): a touch that opens on it never reaches a screen,
// and it ends on CLICKED (which follows even a swipe, carry-forward 3), so the trailing events of the tap are its own
// too. If the 8 s run out mid-press, the rest of that press still lands here, on a hidden object. PRESS_LOST cannot
// reach it here: PRESS_LOCK stops LVGL's search for a new object, and nothing calls lv_indev_wait_release.
static void overlay_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_DRAW_MAIN) {
        lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
        th_rect(ctx, 0, 0, 240, 240, 0, TH_VOID, LV_OPA_COVER, 0, 0, 0);   // opaque: UX-SPEC 4.3 holds over images
        th_arc_at(ctx, 120, 120, 116, 3, 0, 360, TH_RED, LV_OPA_COVER, false);
        th_text(ctx, TH_ICONS, TH_RED, LV_OPA_COVER, 120, 88, 0, 0, LV_SYMBOL_BATTERY_1);
        th_text(ctx, TH_STEP, TH_RED, LV_OPA_COVER, 120, 124, 0, 0, s_title);
        th_text(ctx, TH_LABEL, TH_TEXT, LV_OPA_COVER, 120, 146, 0, 0, "Plug in soon. Shown once.");
        th_text(ctx, TH_MICRO, TH_DIM, LV_OPA_COVER, 120, 170, 0, 1, "TAP TO DISMISS");
    } else if (code == LV_EVENT_CLICKED || code == LV_EVENT_PRESS_LOST) {
        overlay_close();
    }
}

static void overlay_open(void)
{
    // The warning means 10 % or less. An average under 11.0 can still be showing 11 until it passes 10.5.
    int pct = s_bu.shown > 10 ? 10 : s_bu.shown;
    snprintf(s_title, sizeof(s_title), "BATTERY %d %%", pct);
    s_overlay_ticks = LOWBATT_OVERLAY_TICKS;
    power_dim_block(DIMBLK_LOWBATT, true);   // Phase 5.4: a warning on a dimmed screen must be readable: this undims too
    lv_obj_clear_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_invalidate(s_overlay);
}

// The plate's input, as battery_get() reports it (so `set batt-pct` and `set batt-chg` reach the average, D1). A
// puck whose ADC never started has no reading to act on, and a fake has its own.
static void lowbatt_tick_cb(lv_timer_t *t)
{
    if (s_overlay_ticks && --s_overlay_ticks == 0) {
        lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
        power_dim_block(DIMBLK_LOWBATT, false);
    }
    battery_state_t b;
    battery_get(&b);
    int fake = -1;
#if CONFIG_LIFEPUCK_DEV_BUILD
    fake = devcmd_battery_fake_pct_get();
#endif
    if ((b.valid || fake >= 0) && batt_ui_sample(&s_bu, batt_ui_input(b.volts, fake), b.charging)) {
        overlay_open();
    }
}

void ui_lowbatt_create(void)
{
    batt_ui_init(&s_bu);
    s_overlay = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_overlay);
    lv_obj_set_size(s_overlay, 240, 240);
    lv_obj_clear_flag(s_overlay, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(s_overlay, overlay_event_cb, LV_EVENT_ALL, NULL);
    lv_timer_create(lowbatt_tick_cb, LOWBATT_TICK_MS, NULL);
}

#if CONFIG_LIFEPUCK_DEV_BUILD
int devcmd_ui_lowbatt_json(char *buf, size_t len)
{
    return snprintf(buf, len, ",\"lowbatt\":\"%s\",\"batt_ui\":{\"shown\":%d,\"avg\":%.1f,\"n\":%d,\"low_run\":%d,"
                    "\"charging\":%s,\"armed\":%s}", s_overlay_ticks ? "shown" : "none", s_bu.shown, (double)s_bu.avg,
                    s_bu.n, s_bu.low_run, s_bu.charging ? "true" : "false", s_bu.armed ? "true" : "false");
}
#endif
