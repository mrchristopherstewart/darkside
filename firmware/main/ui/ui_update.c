// Phase 5 batch 5.5 (docs/PHASE5-PLAN.md "Batch 5.5"; UX-SPEC 10.9, mockups 22 and 23): Update mode's confirm and its
// Update state, both on the System screen (a state of UI_SYSTEM, not a screen of its own). One full-screen child of
// System's screen object, drawn by its own callback and clickable while shown, so it owns every touch then (the dial
// beneath sees none). A small second hold-confirm after the counter's (ui_counter.c, UX-SPEC 8): the same disc, ring,
// 700 ms and 6 s, in amber; the counter's is not refactored.
// The hold completes -> the Update state is drawn and flushed (lv_refr_now), then power_request_download(); the button
// task runs it. Polled every 100 ms: aborted, or no reset within 3 s -> the request is cancelled if still pending and
// System comes back with "not available", until System is left.
#include <stdio.h>
#include "autodim.h"
#include "power.h"
#include "ui_internal.h"
#include "update_gate.h"

#define UPD_HOLD_MS   700
#define UPD_IDLE_MS   6000
#define UPD_CX        120   // the HOLD disc and its ring, as the counter's (DS_CONFIRM: CONF_HOLD at (120, 136) r 60)
#define UPD_CY        136
#define UPD_RING_R    61
#define UPD_RING_W    6
#define UPD_POLL_MS   100

typedef enum { UPD_UI_CLOSED, UPD_UI_CONFIRM, UPD_UI_ENTERING } upd_ui_t;
static upd_ui_t s_ui;
static lv_obj_t *s_obj;
static lv_timer_t *s_hold_timer, *s_poll_timer;
static bool s_holding, s_outside, s_failed;
static uint32_t s_hold_t0, s_req_t0;
static int s_prog;   // the ring, 0..1000

static void upd_hide(void)
{
    s_ui = UPD_UI_CLOSED;
    s_holding = false;
    s_outside = false;
    s_prog = 0;
    lv_timer_pause(s_hold_timer);
    lv_timer_pause(s_poll_timer);
    lv_obj_add_flag(s_obj, LV_OBJ_FLAG_HIDDEN);
    power_dim_block(DIMBLK_UPDATE, false);
}

void ui_update_open(void)
{
    s_ui = UPD_UI_CONFIRM;
    s_holding = false;
    s_outside = false;
    s_prog = 0;
    lv_disp_trig_activity(NULL);   // the 6 s timeout counts from here
    lv_obj_clear_flag(s_obj, LV_OBJ_FLAG_HIDDEN);
    lv_obj_invalidate(s_obj);
    lv_timer_resume(s_hold_timer);
}

void ui_update_close(void)
{
    if (s_ui != UPD_UI_CLOSED) {
        power_download_cancel();   // nothing pending in practice; never leave a request behind
        upd_hide();
    }
    s_failed = false;
}

bool ui_update_failed(void)
{
    return s_failed;
}

static void upd_give_up(void)
{
    power_download_cancel();   // REQUESTED -> IDLE; a request already taken is not stopped (it resets or aborts)
    upd_hide();
    s_failed = true;
    ui_set_last_input("update not available");
    ui_system_refresh();
}

static void upd_enter(void)
{
    s_ui = UPD_UI_ENTERING;
    s_holding = false;
    lv_timer_pause(s_hold_timer);
    power_dim_block(DIMBLK_UPDATE, true);
    lv_obj_invalidate(s_obj);
    lv_refr_now(NULL);   // the Update state is on the panel before the button task can reset
    ui_set_last_input("update enter");
    s_req_t0 = lv_tick_get();
    if (!power_request_download()) {
        upd_give_up();
        return;
    }
    lv_timer_resume(s_poll_timer);
}

// System left with the overlay up (devcmd screen, or anything else that loads another screen): it closes, and a
// pending request is cancelled, so neither the confirm nor the Update state outlives System.
static bool upd_left_system(void)
{
    if (ui_current() == UI_SYSTEM) {
        return false;
    }
    power_download_cancel();
    upd_hide();
    return true;
}

static void upd_hold_cb(lv_timer_t *t)
{
    if (s_ui != UPD_UI_CONFIRM) {
        lv_timer_pause(t);
        return;
    }
    if (upd_left_system()) {
        return;
    }
    if (s_holding) {
        uint32_t el = lv_tick_elaps(s_hold_t0);
        s_prog = (int)(el >= UPD_HOLD_MS ? 1000 : el * 1000 / UPD_HOLD_MS);
        lv_area_t a = { UPD_CX - UPD_RING_R - 1, UPD_CY - UPD_RING_R - 1, UPD_CX + UPD_RING_R, UPD_CY + UPD_RING_R };
        lv_obj_invalidate_area(s_obj, &a);
        if (el >= UPD_HOLD_MS) {
            upd_enter();
        }
    } else if (lv_disp_get_inactive_time(NULL) >= UPD_IDLE_MS) {
        upd_hide();
        ui_set_last_input("update timeout");
    }
}

static void upd_poll_cb(lv_timer_t *t)
{
    if (s_ui != UPD_UI_ENTERING) {
        lv_timer_pause(t);
        return;
    }
    if (upd_left_system()) {
        return;
    }
    if (upd_ui_give_up((upd_req_t)power_download_state(), lv_tick_elaps(s_req_t0))) {
        upd_give_up();
    }
}

static void upd_draw_cb(lv_event_t *e)
{
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    if (s_ui == UPD_UI_ENTERING) {   // the Update state: opaque, it stays on the panel through the reset
        th_rect(ctx, 0, 0, 240, 240, 0, TH_VOID, LV_OPA_COVER, 0, 0, 0);
        th_icon(ctx, IC_UPLOAD, 120, 76, TH_AMBER, LV_OPA_COVER);
        th_text(ctx, TH_STEP, TH_AMBER, LV_OPA_COVER, 120, 112, 0, 1, "UPDATE MODE");
        th_text(ctx, TH_LABEL, TH_TEXT, LV_OPA_COVER, 120, 140, 0, 0, "Connect USB and run");
        th_text(ctx, TH_LABEL, TH_TEXT, LV_OPA_COVER, 120, 158, 0, 0, "the update tool");
        th_text(ctx, TH_MICRO, TH_DIM, LV_OPA_COVER, 120, 186, 0, 0, "To leave: the tool's exit");
        return;
    }
    th_rect(ctx, 0, 0, 240, 240, 0, TH_VOID, 230, 0, 0, 0);   // the scrim, 90 %, as the counter's
    th_text(ctx, TH_STEP, TH_TEXT, LV_OPA_COVER, 120, 46, 0, 1, "UPDATE MODE?");
    th_text(ctx, TH_MICRO, TH_DIM, LV_OPA_COVER, 120, 64, 0, 0, "the puck stops and waits for the PC");
    th_disc(ctx, UPD_CX, UPD_CY, 50, TH_PANEL, LV_OPA_COVER, TH_AMBER, 2, 128);
    if (s_prog > 0) {
        th_arc_at(ctx, UPD_CX, UPD_CY, UPD_RING_R, UPD_RING_W, 0, s_prog >= 1000 ? 360 : s_prog * 360 / 1000, TH_AMBER,
                  LV_OPA_COVER, true);
    }
    th_icon(ctx, IC_UPLOAD, 120, 124, TH_AMBER, LV_OPA_COVER);
    th_text(ctx, TH_LABEL_B, TH_TEXT, LV_OPA_COVER, 120, 154, 0, 2, "HOLD");
    th_text(ctx, TH_MICRO, TH_DIM, LV_OPA_COVER, 120, 214, 0, 0, "tap outside to cancel");
}

static void upd_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (s_ui != UPD_UI_CONFIRM) {
        return;   // the Update state swallows every touch
    }
    lv_point_t p = { 0, 0 };
    lv_indev_t *in = lv_indev_get_act();
    if (in) {
        lv_indev_get_point(in, &p);
    }
    switch (code) {
    case LV_EVENT_PRESSED: {
        lv_disp_trig_activity(NULL);
        const hit_t *t;
        int n = dial_targets(DS_CONFIRM, &t);
        int i = dial_target_at(t, n, p.x, p.y, NULL, NULL);
        s_outside = !(i >= 0 && t[i].id == CONF_HOLD);
        if (!s_outside) {
            s_holding = true;
            s_hold_t0 = lv_tick_get();
            s_prog = 0;
        }
        break;
    }
    case LV_EVENT_RELEASED:
    case LV_EVENT_PRESS_LOST:
        if (s_holding) {
            s_holding = false;   // released early: nothing happens
            s_prog = 0;
            lv_obj_invalidate(s_obj);
            ui_set_last_input("update released early");
        } else if (s_outside && code == LV_EVENT_RELEASED) {
            upd_hide();
            ui_set_last_input("update cancel");
        }
        s_outside = false;
        break;
    default:
        break;
    }
}

void ui_update_create(lv_obj_t *scr)
{
    s_obj = lv_obj_create(scr);   // after the dial's canvas, so it is drawn over it
    lv_obj_remove_style_all(s_obj);
    lv_obj_set_size(s_obj, 240, 240);
    lv_obj_clear_flag(s_obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_GESTURE_BUBBLE | LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_add_flag(s_obj, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(s_obj, upd_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(s_obj, upd_event_cb, LV_EVENT_ALL, NULL);
    s_hold_timer = lv_timer_create(upd_hold_cb, 30, NULL);
    lv_timer_pause(s_hold_timer);
    s_poll_timer = lv_timer_create(upd_poll_cb, UPD_POLL_MS, NULL);
    lv_timer_pause(s_poll_timer);
}

#if CONFIG_LIFEPUCK_DEV_BUILD
// devcmd ui-boxes on System while the overlay is shown: its targets instead of the dial's, since it owns every touch
// (the confirm's two, DS_CONFIRM, as the counter's confirm reports them; none in the Update state). 0 (nothing written)
// while it is closed.
int devcmd_ui_update_targets(char *buf, size_t len)
{
    if (s_ui == UPD_UI_ENTERING) {
        return snprintf(buf, len, "\"targets\":[]");
    }
    if (s_ui != UPD_UI_CONFIRM) {
        return 0;
    }
    const hit_t *t;
    int n = dial_targets(DS_CONFIRM, &t);
    int k = snprintf(buf, len, "\"targets\":[");
    for (int i = 0; i < n; i++) {   // by kind, from dial_geom.c's table: the HOLD disc and the cancel background
        double cx, cy;
        bool core = dial_core(&t[i], &cx, &cy);
        if (t[i].kind == HIT_DISC) {
            k += snprintf(buf + k, k < (int)len ? len - k : 0, "%s{\"id\":%d,\"kind\":\"disc\",\"c\":[%.1f,%.1f],"
                          "\"r\":%d", i ? "," : "", t[i].id, (double)t[i].cx, (double)t[i].cy, t[i].r1);
        } else {
            k += snprintf(buf + k, k < (int)len ? len - k : 0, "%s{\"id\":%d,\"kind\":\"rect\","
                          "\"box\":[%d,%d,%d,%d]", i ? "," : "", t[i].id, t[i].x, t[i].y, t[i].w, t[i].h);
        }
        if (core) {
            k += snprintf(buf + k, k < (int)len ? len - k : 0, ",\"core\":[%.1f,%.1f,30]", cx, cy);
        }
        k += snprintf(buf + k, k < (int)len ? len - k : 0, ",\"flags\":\"%s\",\"live\":true}",
                      t[i].id == CONF_HOLD ? "hold" : "bg");
    }
    k += snprintf(buf + k, k < (int)len ? len - k : 0, "]");
    return k;
}

// The "update" key on System: what the item offers, the overlay's state, whether the last attempt gave up, the ring.
int devcmd_ui_update_json(char *buf, size_t len)
{
    static const char *const names[] = { "closed", "confirm", "entering" };
    return snprintf(buf, len, ",\"update\":{\"offer\":\"%s\",\"state\":\"%s\",\"failed\":%s,"
                    "\"hold_progress\":%d}", upd_state_text((upd_state_t)power_update_offer()), names[s_ui],
                    s_failed ? "true" : "false", s_prog);
}
#endif
