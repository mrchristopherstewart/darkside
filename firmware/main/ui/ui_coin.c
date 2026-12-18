// The coin flip (docs/UX-SPEC.md 10.10, png/24-coin-2p-P5.png; docs/PHASE5-PLAN.md batch 5.1). A leaf dial: 0 degrees
// < MENU; the centre (hit r < 40) is FLIP, and a tap there again re-flips. A flip plays a 900 ms squash of an 80 px
// coin inside the 96 x 96 box (72..167, 72..167), redrawing only that box; then the result replaces the coin:
//   - 1P: "HEADS" or "TAILS", one line in Rajdhani Bold 34, centred on y 130;
//   - 2P: a disc in that player's colour (the coin's 80 px, a 3 px cyan rim) with "P1" / "P2" (Bold 34) inside in
//     its auto-contrast colour (cl_digit_colour, as the counter's digits), "GOES FIRST" (Bold 22) in TH_TEXT below,
//     and that player's half tinted in its colour at 35 % over void (a menu screen: opacity is allowed, UX-SPEC 4.3).
//     The player colour is a BACKGROUND colour (settings.h), so it is never used as a text colour.
// The random source is esp_random(), mixed with the tap's time in us and the last flip's state (coin_mix, coin.c).
// The result is not stored and is not in the history. The screen has the 20 s menu timeout (UI_COIN comes before
// UI_PATTERN).
#include <stdio.h>
#include <string.h>
#include "app.h"
#include "coin.h"
#include "counter_layout.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "ui_internal.h"

#define COIN_FLIP_MS 900
#define COIN_TICK_MS 30
#define COIN_R       40      // the 80 px coin
#define COIN_TURNS   5       // half turns in one flip

typedef enum { CS_IDLE, CS_FLIPPING, CS_SHOWN } coin_state_t;

static ui_dial_t s_cn;
static lv_obj_t *s_tint;          // the 2P result's half, under the dial's canvas
static lv_timer_t *s_tick;
static coin_state_t s_state;
static coin_result_t s_result;
static uint64_t s_mix;           // coin_mix's state, carried between flips (RAM)
static uint32_t s_t0;
#if CONFIG_LIFEPUCK_DEV_BUILD
static int s_forced = -1;         // devcmd set coin-next: -1 the mixed source, else the r every flip gives coin_pick (RAM)
#endif

static void coin_box_invalidate(void)
{
    lv_area_t a = { 77, 77, 162, 162 };   // LVGL 8.4 adds 5 px each side (lv_obj_get_transformed_area): 72..167 redrawn
    lv_obj_invalidate_area(s_cn.canvas, &a);
}

static void coin_tick_cb(lv_timer_t *t)
{
    if (lv_tick_elaps(s_t0) >= COIN_FLIP_MS) {
        s_state = CS_SHOWN;
        lv_timer_pause(s_tick);
        if (s_result == COIN_P1 || s_result == COIN_P2) {
            int p = s_result == COIN_P2;
            lv_obj_set_x(s_tint, p ? 120 : 0);
            lv_obj_set_style_bg_color(s_tint, th_c(app_settings()->color[p]), 0);
            lv_obj_clear_flag(s_tint, LV_OBJ_FLAG_HIDDEN);
        }
        ui_dial_invalidate(&s_cn);   // the result is wider than the coin's box
    } else {
        coin_box_invalidate();
    }
}

static uint32_t coin_random(void)
{
#if CONFIG_LIFEPUCK_DEV_BUILD
    if (s_forced >= 0) {
        return (uint32_t)s_forced;
    }
#endif
    return coin_mix(&s_mix, esp_random(), (uint64_t)esp_timer_get_time());
}

static void coin_start(void)
{
    s_result = coin_flip(coin_random, app_game()->players);
    s_state = CS_FLIPPING;
    s_t0 = lv_tick_get();
    lv_obj_add_flag(s_tint, LV_OBJ_FLAG_HIDDEN);
    lv_timer_resume(s_tick);
    ui_dial_invalidate(&s_cn);   // a re-flip clears the last result (and its tint)
}

void ui_coin_show(void)
{
    s_state = CS_IDLE;
    lv_timer_pause(s_tick);
    lv_obj_add_flag(s_tint, LV_OBJ_FLAG_HIDDEN);
    ui_dial_invalidate(&s_cn);
}

static void cn_act(ui_dial_t *d, int id)
{
    if (id == 0) {
        ui_go(UI_MENU);
    } else if (id == DIAL_CENTRE) {
        coin_start();
    }
}

static void cn_draw(ui_dial_t *d, lv_draw_ctx_t *ctx)
{
    if (s_state == CS_IDLE) {
        th_disc(ctx, 120, 120, COIN_R, TH_PANEL, LV_OPA_COVER, TH_AMBER, 3, LV_OPA_COVER);
        th_text(ctx, TH_STEP, TH_AMBER, LV_OPA_COVER, 120, 128, 0, 1, "FLIP");
    } else if (s_state == CS_FLIPPING) {
        // the squash: the coin seen edge-on and back, COIN_TURNS half turns; the face alternates amber / panel
        float ph = (float)lv_tick_elaps(s_t0) / COIN_FLIP_MS * COIN_TURNS;
        float c = (float)lv_trigo_cos((int16_t)(ph * 180.0f)) / LV_TRIGO_SIN_MAX;
        int w = (int)(2 * COIN_R * (c < 0 ? -c : c) + 0.5f);
        w = w < 4 ? 4 : w;
        th_rect(ctx, 120 - w / 2, 120 - COIN_R, w, 2 * COIN_R, w / 2, c < 0 ? TH_PANEL : TH_AMBER, LV_OPA_COVER,
                TH_AMBER, 2, LV_OPA_COVER);
    } else if (s_result == COIN_HEADS || s_result == COIN_TAILS) {
        th_text(ctx, TH_VALUE, TH_TEXT, LV_OPA_COVER, 120, 140, 0, 0, s_result == COIN_HEADS ? "HEADS" : "TAILS");
    } else {
        int p = s_result == COIN_P2;
        uint32_t col = app_settings()->color[p];
        th_disc(ctx, 120, 120, COIN_R, col, LV_OPA_COVER, TH_CYAN, 3, LV_OPA_COVER);
        th_text(ctx, TH_VALUE, cl_digit_colour(col), LV_OPA_COVER, 120, 132, 0, 0, p ? "P2" : "P1");
        th_text(ctx, TH_STEP, TH_TEXT, LV_OPA_COVER, 120, 188, 0, 0, "GOES FIRST");
    }
}

lv_obj_t *ui_coin_create(void)
{
    s_cn.scr = ui_new_screen();   // made here so the tint sits under the dial's canvas (wedge and rim drawn over it)
    s_cn.draw_wedges = true;
    s_tint = ui_rect(s_cn.scr, 0, 0, 120, 240, TH_VOID);
    lv_obj_set_style_bg_opa(s_tint, TH_PRESS_OPA, 0);   // 35 %
    lv_obj_add_flag(s_tint, LV_OBJ_FLAG_HIDDEN);
    for (int k = 0; k < 6; k++) {
        s_cn.item[k].angle = -1;
    }
    s_cn.item[0] = (ui_dial_item_t){ .angle = 0, .tid = 0, .icon = IC_BACK, .label = "MENU", .label_ls = 1 };
    s_cn.centre_r = 0;            // the coin is the centre
    s_cn.centre_live = true;
    s_cn.act = cn_act;
    s_cn.draw = cn_draw;
    lv_obj_t *scr = ui_dial_create(&s_cn, DS_COIN);
    s_tick = lv_timer_create(coin_tick_cb, COIN_TICK_MS, NULL);
    lv_timer_pause(s_tick);
    return scr;
}

#if CONFIG_LIFEPUCK_DEV_BUILD
const ui_dial_t *devcmd_ui_coin_dial(void)
{
    return &s_cn;
}

void devcmd_ui_coin_next(int r)
{
    s_forced = r < 0 ? -1 : (r & 1);
}

const char *devcmd_ui_coin_state(void)
{
    return s_state == CS_IDLE ? "idle" : s_state == CS_FLIPPING ? "flipping" : coin_name(s_result);
}
#endif
