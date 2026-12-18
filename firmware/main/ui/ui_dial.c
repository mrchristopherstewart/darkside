// The dial screens' shared input and drawing (docs/UX-SPEC.md rev 2, sections 4.3, 4.4, 10 and 11). Input: the
// screen object takes every touch (its children are passive) and finds the target with dial_geom.c, so the hit
// regions are exactly the ones the host test checks. A tap acts on release, on the target it pressed; HIT_F_REPEAT
// targets act once at the 400 ms long press and then every 110 ms (stock repeat) until release; HIT_F_DRAG targets
// act on press and while moving. A press that became a gesture does not act on release (carry-forward 3).
// Drawing: one full-screen child object, drawn in LV_EVENT_DRAW_MAIN: no shadows or gradients (UX-SPEC 4.3).
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "ui_internal.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define DIAL_REPEAT_MS 110

static lv_point_t point_now(void)
{
    lv_point_t p = { 0, 0 };
    lv_indev_t *indev = lv_indev_get_act();
    if (indev) {
        lv_indev_get_point(indev, &p);
    }
    return p;
}

bool ui_dial_enabled(int id, void *ctx)
{
    const ui_dial_t *d = ctx;
    if (d->enabled && d->enabled != ui_dial_enabled) {
        return d->enabled(id, ctx);
    }
    if (id == DIAL_CENTRE) {
        return d->centre_live;
    }
    if (id >= 0 && id < 6) {
        return d->item[id].angle >= 0 && !d->item[id].dim;
    }
    return true;
}

static const hit_t *targets(const ui_dial_t *d, int *n)
{
    const hit_t *t;
    *n = dial_targets(d->geom, &t);
    return t;
}

static void invalidate_target(ui_dial_t *d, int idx)
{
    int n;
    const hit_t *t = targets(d, &n);
    if (idx < 0 || idx >= n) {
        return;
    }
    lv_area_t a;
    if (t[idx].kind == HIT_SECTOR) {
        th_sector_area(t[idx].a0, t[idx].a1, t[idx].r0, t[idx].r1 > 114 ? 114 : t[idx].r1, &a);
    } else {
        lv_obj_invalidate(d->canvas);
        return;
    }
    lv_obj_invalidate_area(d->canvas, &a);
    lv_area_t c = { 78, 78, 162, 162 };   // the centre disc and its value
    lv_obj_invalidate_area(d->canvas, &c);
}

void ui_dial_invalidate(ui_dial_t *d)
{
    lv_obj_invalidate(d->canvas);
}

void ui_dial_invalidate_item(ui_dial_t *d, int k)
{
    if (k < 0 || k >= 6 || d->item[k].angle < 0) {
        return;
    }
    lv_area_t a;
    th_sector_area(d->item[k].angle - 30, d->item[k].angle + 30, 40, 114, &a);
    lv_obj_invalidate_area(d->canvas, &a);
}

// The simulator's wedge rule (test/sim/sim_main.c text_outside): every inked pixel of txt, centred on x with its
// baseline at y, wholly on wedge a's fill: its centre at r 45..108.5 from (119.5, 119.5), and 0.5 px inside both
// edges at a +- 28 degrees (the distance to each edge's line through the centre).
static bool text_on_wedge(const lv_font_t *f, int ls, int x, int baseline, int a, const char *txt)
{
    double e1 = (a - 28) * M_PI / 180, e2 = (a + 28) * M_PI / 180;
    double c1 = cos(e1), s1 = sin(e1), c2 = cos(e2), s2 = sin(e2);
    int pen = x - th_text_width(f, ls, txt) / 2;
    uint32_t i = 0;
    while (txt[i]) {
        uint32_t letter = _lv_txt_encoded_next(txt, &i);
        uint32_t j = i, next = txt[i] ? _lv_txt_encoded_next(txt, &j) : 0;
        lv_font_glyph_dsc_t g;
        if (lv_font_get_glyph_dsc(f, &g, letter, next) && g.box_w > 0) {
            const uint8_t *bm = lv_font_get_glyph_bitmap(g.resolved_font, letter);
            int gx = pen + g.ofs_x, gy = baseline - g.box_h - g.ofs_y;
            for (int r = 0; r < g.box_h; r++) {
                for (int c = 0; c < g.box_w; c++) {
                    int bit = (r * g.box_w + c) * g.bpp;
                    if (((bm[bit >> 3] >> (8 - g.bpp - (bit & 7))) & ((1 << g.bpp) - 1)) == 0) {
                        continue;
                    }
                    double dx = gx + c - 119.5, dy = gy + r - 119.5, r2 = dx * dx + dy * dy;
                    if (r2 > 108.5 * 108.5 || r2 < 45.0 * 45.0 || dx * c1 + dy * s1 < 0.5 ||
                        -(dx * c2 + dy * s2) < 0.5) {
                        return false;
                    }
                }
            }
        }
        pen += lv_font_get_glyph_width(f, letter, next) + ls;
    }
    return true;
}

void ui_dial_fit_sub(ui_dial_t *d, int k)
{
    ui_dial_item_t *it = &d->item[k];
    int lx, ly;
    th_pt(77, it->angle, &lx, &ly);   // the sub-label as dial_draw_cb places it
    int y = ly + (it->icon != IC_NONE ? 26 : it->big[0] ? 20 : 18);
    it->sub_ls = text_on_wedge(TH_MICRO, 0, lx, y, it->angle, it->sub) ? 0 : -1;
}

bool ui_dial_all_enabled(int id, void *ctx)
{
    (void)id;
    (void)ctx;
    return true;
}

static void act(ui_dial_t *d, int idx)
{
    int n;
    const hit_t *t = targets(d, &n);
    if (idx >= 0 && idx < n && d->act) {
        char text[32];
        snprintf(text, sizeof(text), "%s %d", dial_screen_name(d->geom), t[idx].id);
        ui_set_last_input(text);
        d->act(d, t[idx].id);
    }
}

static void repeat_cb(lv_timer_t *tm)
{
    ui_dial_t *d = tm->user_data;
    act(d, d->press_target);
    invalidate_target(d, d->press_target);
}

static void stop_repeat(ui_dial_t *d)
{
    if (d->rep) {
        lv_timer_del(d->rep);
        d->rep = NULL;
    }
}

static void press_end(ui_dial_t *d)
{
    stop_repeat(d);
    int was = d->press_target;
    d->press_target = -1;
    d->pressed = -1;
    invalidate_target(d, was);
}

static void dial_event_cb(lv_event_t *e)
{
    ui_dial_t *d = lv_event_get_user_data(e);
    lv_event_code_t code = lv_event_get_code(e);
    lv_point_t p = point_now();
    int n;
    const hit_t *t = targets(d, &n);
    switch (code) {
    case LV_EVENT_PRESSED: {
        lv_disp_trig_activity(NULL);
        stop_repeat(d);
        d->gesture_seen = false;
        d->repeated = false;
        int i = dial_target_at(t, n, p.x, p.y, ui_dial_enabled, d);
        d->press_target = i;
        d->pressed = i >= 0 ? t[i].id : -1;
        if (i >= 0 && (t[i].flags & HIT_F_DRAG) && d->drag) {
            d->drag(d, t[i].id, p.x, p.y);
        }
        invalidate_target(d, i);
        break;
    }
    case LV_EVENT_PRESSING:
        if (d->press_target >= 0 && (t[d->press_target].flags & HIT_F_DRAG) && d->drag) {
            d->drag(d, t[d->press_target].id, p.x, p.y);
        }
        break;
    case LV_EVENT_LONG_PRESSED:
        if (d->press_target >= 0 && (t[d->press_target].flags & HIT_F_REPEAT) && !d->gesture_seen) {
            d->repeated = true;
            act(d, d->press_target);
            invalidate_target(d, d->press_target);
            d->rep = lv_timer_create(repeat_cb, DIAL_REPEAT_MS, d);
        }
        break;
    case LV_EVENT_GESTURE: {
        bool drag = d->press_target >= 0 && (t[d->press_target].flags & HIT_F_DRAG);
        if (drag) {
            break;   // a fast slider drag is not a swipe
        }
        d->gesture_seen = true;
        stop_repeat(d);
        lv_indev_t *indev = lv_indev_get_act();
        lv_dir_t dir = indev ? lv_indev_get_gesture_dir(indev) : LV_DIR_NONE;
        if (d->gesture) {
            d->gesture(d, dir);
        }
        char text[32];
        snprintf(text, sizeof(text), "%s swipe %s", dial_screen_name(d->geom), dir == LV_DIR_TOP ? "up" :
                 dir == LV_DIR_BOTTOM ? "down" : dir == LV_DIR_LEFT ? "left" : dir == LV_DIR_RIGHT ? "right" : "none");
        ui_set_last_input(text);
        break;
    }
    case LV_EVENT_RELEASED: {
        int i = d->press_target;
        bool plain = i >= 0 && !(t[i].flags & (HIT_F_DRAG | HIT_F_HOLD));
        if (plain && !d->gesture_seen && !d->repeated &&
                dial_target_at(t, n, p.x, p.y, ui_dial_enabled, d) == i) {
            act(d, i);
        }
        press_end(d);   // (the act may have shown another screen; this only redraws this one's target)
        break;
    }
    case LV_EVENT_PRESS_LOST:
        press_end(d);
        break;
    default:
        break;
    }
}

static void dial_draw_cb(lv_event_t *e)
{
    ui_dial_t *d = lv_event_get_user_data(e);
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    if (d->draw_wedges) {
        th_dial_rim(ctx);
        for (int k = 0; k < 6; k++) {
            const ui_dial_item_t *it = &d->item[k];
            if (it->angle < 0) {
                continue;
            }
            uint32_t acc = it->accent ? it->accent : TH_CYAN;
            bool sel = d->pressed >= 0 && d->pressed == it->tid;
            th_wedge(ctx, it->angle, acc, sel, it->dim);
            lv_opa_t op = it->dim ? TH_DIM_OPA : LV_OPA_COVER;
            int lx, ly;
            th_pt(77, it->angle, &lx, &ly);
            bool icon = it->icon != IC_NONE;
            if (icon) {
                th_icon(ctx, it->icon, lx, ly - (it->label ? 9 : 0), sel ? 0xFFFFFFu : acc, op);
            }
            if (it->big[0]) {
                th_text(ctx, TH_STEP, sel ? 0xFFFFFFu : acc, op, lx, ly + 7, 0, 0, it->big);
            }
            if (it->label) {
                th_text(ctx, it->label_font ? it->label_font : TH_LABEL, TH_TEXT, op, lx, ly + (icon ? 14 : 5), 0,
                        it->label_ls, it->label);
            }
            if (it->sub[0]) {
                th_text(ctx, TH_MICRO, acc, op, lx, ly + (icon ? 26 : it->big[0] ? 20 : 18), 0, it->sub_ls, it->sub);
            }
        }
        if (d->centre_r > 0) {
            bool sel = d->pressed == DIAL_CENTRE;
            uint32_t acc = d->centre_accent ? d->centre_accent : TH_CYAN;
            th_disc(ctx, 120, 120, d->centre_r, sel ? TH_MAGENTA : TH_PANEL, sel ? TH_PRESS_OPA : LV_OPA_COVER,
                    sel ? TH_MAGENTA : acc, 2, LV_OPA_COVER);
        }
    }
    if (d->draw) {
        d->draw(d, ctx);
    }
}

lv_obj_t *ui_dial_create(ui_dial_t *d, dial_screen_t geom)
{
    d->geom = geom;
    d->pressed = -1;
    d->press_target = -1;
    if (d->scr == NULL) {
        d->scr = ui_new_screen();
        d->draw_wedges = true;
    }
    lv_obj_set_style_bg_color(d->scr, th_c(TH_VOID), 0);
    lv_obj_add_flag(d->scr, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_add_event_cb(d->scr, dial_event_cb, LV_EVENT_ALL, d);
    d->canvas = lv_obj_create(d->scr);
    lv_obj_remove_style_all(d->canvas);
    lv_obj_set_pos(d->canvas, 0, 0);
    lv_obj_set_size(d->canvas, 240, 240);
    ui_passive(d->canvas);
    lv_obj_add_event_cb(d->canvas, dial_draw_cb, LV_EVENT_DRAW_MAIN, d);
    return d->scr;
}

#if CONFIG_LIFEPUCK_DEV_BUILD
// {"screen":..,"targets":[{"id":..,"kind":"sector","a":[a0,a1],"r":[r0,r1],"core":[x,y,30],"live":true,
//  "flags":"repeat"},...]}: the hit regions and their 60 px cores, for a tap at each core (A7).
int devcmd_ui_dial_boxes(const ui_dial_t *d, char *buf, size_t len)
{
    int n;
    const hit_t *t = targets(d, &n);
    int k = snprintf(buf, len, "\"targets\":[");
    for (int i = 0; i < n && k < (int)len; i++) {
        double cx, cy;
        bool core = dial_core(&t[i], &cx, &cy);
        bool live = ui_dial_enabled(t[i].id, (void *)d);
        const char *fl = (t[i].flags & HIT_F_REPEAT) ? "repeat" : (t[i].flags & HIT_F_DRAG) ? "drag" :
                         (t[i].flags & HIT_F_HOLD) ? "hold" : (t[i].flags & HIT_F_BG) ? "bg" : "tap";
        if (t[i].kind == HIT_SECTOR) {
            k += snprintf(buf + k, len - k, "%s{\"id\":%d,\"kind\":\"sector\",\"a\":[%d,%d],\"r\":[%d,%d]", i ? "," : "",
                          t[i].id, t[i].a0, t[i].a1, t[i].r0, t[i].r1);
        } else if (t[i].kind == HIT_DISC) {
            k += snprintf(buf + k, len - k, "%s{\"id\":%d,\"kind\":\"disc\",\"c\":[%.1f,%.1f],\"r\":%d", i ? "," : "",
                          t[i].id, (double)t[i].cx, (double)t[i].cy, t[i].r1);
        } else {
            k += snprintf(buf + k, len - k, "%s{\"id\":%d,\"kind\":\"rect\",\"box\":[%d,%d,%d,%d]", i ? "," : "",
                          t[i].id, t[i].x, t[i].y, t[i].w, t[i].h);
        }
        if (core) {
            k += snprintf(buf + k, len - k, ",\"core\":[%.1f,%.1f,30]", cx, cy);
        }
        k += snprintf(buf + k, len - k, ",\"flags\":\"%s\",\"live\":%s}", fl, live ? "true" : "false");
    }
    k += snprintf(buf + k, k < (int)len ? len - k : 0, "]");
    return k;
}
#endif
