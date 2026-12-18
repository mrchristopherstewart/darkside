// The boot splash: the DARKSIDE emblem and wordmark (ui_splash_img.c, tools/make_splash.py), on a cold boot only
// (main.c asks for it with ui_splash_request before ui_start). One full-screen object on lv_layer_top(), as the
// low-battery overlay and the power-off cue (ui_lowbatt.c, ui_poweroff.c), drawn opaque by its own callback: black,
// then the picture's non-black pixels, run by run, straight into the draw buffer (as ui_counter.c's field_blit), each
// through the palette with lv_color_make. It covers the first screen, which ui_start loads beneath it as
// on any boot, and hides itself after UI_SPLASH_MS on an LVGL timer: nothing waits on it, so the power latch, the
// button task and the boot after ui_start run as before. A touch during it is ignored: the object keeps LVGL's
// default PRESS_LOCK and has no click handler, as the cue, so a tap reaches nothing beneath it. It is hidden, not
// deleted, as the low-battery overlay: a press still down when the time runs out stays on it (deleting it would reset
// the input device, and the rest of that press would land on the screen beneath).
#include "ui_internal.h"
#include "ui_splash_img.h"

#define UI_SPLASH_MS 1200

static bool s_requested;
static lv_obj_t *s_splash;

void ui_splash_request(void)
{
    s_requested = true;
}

static void splash_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_DRAW_MAIN) {
        lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
        th_rect(ctx, 0, 0, 240, 240, 0, 0x000000u, LV_OPA_COVER, 0, 0, 0);   // the picture's black, not TH_VOID
        const lv_area_t *c = ctx->clip_area, *b = ctx->buf_area;
        int bw = lv_area_get_width(b);
        lv_color_t *buf = ctx->buf;
        const uint8_t *ix = ui_splash_ix;   // the indices of run i's pixels
        for (int i = 0; i < UI_SPLASH_RUNS; i++) {
            const ui_splash_run_t *r = &ui_splash_runs[i];
            int x1 = r->x > c->x1 ? r->x : c->x1, x2 = r->x + r->len - 1 < c->x2 ? r->x + r->len - 1 : c->x2;
            if (r->y >= c->y1 && r->y <= c->y2) {
                lv_color_t *row = buf + (r->y - b->y1) * bw;   // row[x - b->x1] is screen column x
                for (int x = x1; x <= x2; x++) {
                    const uint8_t *p = ui_splash_pal + 3 * ix[x - r->x];
                    row[x - b->x1] = lv_color_make(p[0], p[1], p[2]);
                }
            }
            ix += r->len;
        }
    }
}

static void splash_end_cb(lv_timer_t *t)
{
    lv_obj_add_flag(s_splash, LV_OBJ_FLAG_HIDDEN);   // LVGL redraws the screen beneath
}

void ui_splash_create(void)
{
    if (!s_requested) {
        return;
    }
    s_splash = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_splash);
    lv_obj_set_size(s_splash, 240, 240);
    lv_obj_clear_flag(s_splash, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(s_splash, splash_event_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_timer_t *t = lv_timer_create(splash_end_cb, UI_SPLASH_MS, NULL);
    lv_timer_set_repeat_count(t, 1);   // once; LVGL deletes the timer after it
}
