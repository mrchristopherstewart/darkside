// The life counter, 1P and 2P (docs/UX-SPEC.md rev 2, sections 5, 7 and 8): the colour field and the big
// lp_digits number in the size table's font for its value class, auto-dark digits, the 6/9 underline, the delta chip
// with burst totals, the display-only timer pill, the battery plate, the long-press radial menu and the
// hold-to-confirm overlay. The stock gestures are unchanged (game.c, counter_input.c).
// Redraw budget (UX-SPEC 4.3, 4.4): the counter has no rim, no shadow, no gradient; the chip, timer pill and battery
// are separate small objects, so their own changes invalidate only themselves.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "alert.h"
#include "autodim.h"
#include "power.h"
#include "app.h"
#include "battery.h"
#include "counter_input.h"
#include "counter_layout.h"
#include "game.h"
#include "images.h"
#include "ui_internal.h"

#define CONFIRM_HOLD_MS   700
#define CONFIRM_IDLE_MS   6000
#define CONFIRM_CX        120   // the HOLD disc and its ring: th_disc / th_arc_at centre (119.5, 135.5)
#define CONFIRM_CY        136
#define CONFIRM_RING_R    61    // the ring's outer radius; 6 px wide, so r 55..61 around the r 50 disc
#define CONFIRM_RING_W    6
#define CHIP_TICK_MS      30
// Phase 5.2: the timer-end alert's rim band (UX-SPEC 10.10): a 10 px annulus r 110..120 around the glass centre,
// flashed 3 x 450 ms (alert.c holds the phase). The band invalidates as ALERT_STEP-tall strips hugging the rim,
// 18 rects ~14k px, where the whole screen would be 57.6k (5.2-BUILD deviation 2).
#define ALERT_R_IN        110
#define ALERT_R_KEY       108   // R2: a 2 px void keyline r 108..110 inside the ring (3:1 on red and magenta colours)
#define ALERT_R_OUT       120
#define ALERT_STEP        24

// ---------- the field (shared with the colour roller) ----------
const lv_font_t *ui_digits_font(int f)
{
    static const lv_font_t *const fonts[LPF_COUNT] = {
        &lp_digits_253, &lp_digits_206, &lp_digits_190, &lp_digits_172, &lp_digits_151, &lp_digits_127,
        &lp_digits_118, &lp_digits_98, &lp_digits_76, &lp_digits_70, &lp_digits_56 };
    return fonts[f >= 0 && f < LPF_COUNT ? f : LPF_56];
}

// Phase 4: a half's image, copied row by row from the flash map straight into this strip's draw buffer (the slot's
// bytes are lv_color_t with LV_COLOR_16_SWAP, so it is a plain copy: no decoder, no blend, no RAM copy of the image).
// PLAN Phase 4's first A13 fallback, "an opaque plate", ready for a measurement on the device without a rebuild:
// with it on (dev builds: `devcmd set imgplate 1`, RAM only; off by default), the number's own ink box is filled
// with void instead of the image, so those pixels need no flash fetch. The ink box is exactly what every change
// invalidates (old and new), so partial redraws stay exact.
static bool s_img_plate;

// The owner's drop shadow (Phase 4 rulings, 2026-10-24 23:23:38): over an image whose header asks for it
// (IMGSLOT_FLAG_SHADOW), the digits and the 6/9 bar are drawn first as an opaque copy in the shadow colour, offset
// down and right by this many px, then the digits themselves. The same lp_digits font (no flash cost); the ink box
// grows by the offset, so the invalidation still covers every pixel drawn. Dev builds can change it (RAM only,
// `devcmd set imgshadow 0..6`, 0 = off) for the A13 measurement.
// Phase 4.4 (docs/PHASE4_4-PLAN.md item 7): 0 by default. The shadow failed A13 (31.3-31.8 ms, Karen's Phase 4 run)
// and the owner's fallback, the baked 3:1 band, is what the page now makes (flags 0); an image that still carries
// the flag draws without a shadow, its digits white or ink by contrast as on any image. `set imgshadow N` stays.
#define UI_SHADOW_PX 0
static int s_shadow_px = UI_SHADOW_PX;

static void field_blit(lv_draw_ctx_t *ctx, const lv_obj_t *half, const ui_num_t *n)
{
    lv_area_t a;
    if (!_lv_area_intersect(&a, ctx->clip_area, &half->coords)) {
        return;
    }
    int bw = lv_area_get_width(ctx->buf_area);
    lv_color_t *buf = ctx->buf;
    bool plate = s_img_plate && n->font != NULL;
    lv_color_t v = th_c(TH_VOID);
    for (int y = a.y1; y <= a.y2; y++) {
        lv_color_t *row = buf + (y - ctx->buf_area->y1) * bw;   // row[x - ox] is screen column x
        int ox = ctx->buf_area->x1;
        const uint8_t *src = n->img + ((size_t)y * IMGSLOT_W + (size_t)n->img_dx) * 2;  // src[2 * x]: column x
        int x1 = a.x1, x2 = a.x2;
        if (plate && y >= n->ink.y1 && y <= n->ink.y2 && n->ink.x1 <= x2 && n->ink.x2 >= x1) {
            int p1 = n->ink.x1 > x1 ? n->ink.x1 : x1, p2 = n->ink.x2 < x2 ? n->ink.x2 : x2;
            if (p1 > x1) {
                memcpy(row + (x1 - ox), src + (size_t)x1 * 2, (size_t)(p1 - x1) * 2);
            }
            for (int x = p1; x <= p2; x++) {
                row[x - ox] = v;
            }
            x1 = p2 + 1;
        }
        if (x2 >= x1) {
            memcpy(row + (x1 - ox), src + (size_t)x1 * 2, (size_t)(x2 - x1 + 1) * 2);
        }
    }
}

// A half with an image covers its whole area itself (its own style is transparent), so LVGL draws nothing below it.
static void field_cover_cb(lv_event_t *e)
{
    const ui_num_t *n = lv_event_get_user_data(e);
    lv_cover_check_info_t *info = lv_event_get_param(e);
    lv_obj_t *half = lv_event_get_target(e);
    if (n->img && info->res != LV_COVER_RES_MASKED && _lv_area_is_in(info->area, &half->coords, 0)) {
        info->res = LV_COVER_RES_COVER;
    }
}

// A half's number, drawn after its colour (or its image). The glyphs go through lv_draw_label with the box and flags
// the Phase 3 lv_label used (lv_label.c draw_main for an LV_SIZE_CONTENT label: LV_TEXT_FLAG_FIT, opa cover), so they
// come out pixel for pixel the same; the bar is an opaque rectangle, as its lv_obj was.
static void field_draw_cb(lv_event_t *e)
{
    const ui_num_t *n = lv_event_get_user_data(e);
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    if (n->img) {
        field_blit(ctx, lv_event_get_target(e), n);
    }
    lv_area_t a;
    if (n->font == NULL || !_lv_area_intersect(&a, ctx->clip_area, &n->ink)) {
        return;   // none of the number in this strip
    }
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font = n->font;
    if (n->shadow > 0) {   // the shadow first: the same glyphs and bar, offset, in the shadow colour (opaque)
        lv_area_t sb = n->box;
        lv_area_move(&sb, n->shadow, n->shadow);
        d.color = n->shadow_col;
        d.flag = LV_TEXT_FLAG_FIT;
        lv_draw_label(ctx, &d, &sb, n->txt, NULL);
        if (n->bar.x2 >= n->bar.x1) {
            lv_area_t bs = n->bar;
            lv_area_move(&bs, n->shadow, n->shadow);
            lv_draw_rect_dsc_t r;
            lv_draw_rect_dsc_init(&r);
            r.bg_color = n->shadow_col;
            r.bg_opa = LV_OPA_COVER;
            lv_draw_rect(ctx, &r, &bs);
        }
    }
    d.color = n->col;
    d.flag = LV_TEXT_FLAG_FIT;
    lv_draw_label(ctx, &d, &n->box, n->txt, NULL);
    if (n->bar.x2 >= n->bar.x1) {
        lv_draw_rect_dsc_t r;
        lv_draw_rect_dsc_init(&r);
        r.bg_color = n->col;
        r.bg_opa = LV_OPA_COVER;
        lv_draw_rect(ctx, &r, &n->bar);
    }
}

void ui_field_create(ui_field_t *f, lv_obj_t *parent)
{
    memset(f, 0, sizeof(*f));
    f->half[0] = ui_rect(parent, 0, 0, 240, 240, TH_INK);
    f->half[1] = ui_rect(parent, 120, 0, 120, 240, TH_INK);
    f->seam = ui_rect(parent, 119, 0, 2, 240, TH_VOID);   // the 2P seam, x 119..120 (UX-SPEC 7.1)
    for (int p = 0; p < 2; p++) {
        f->num[p].bar.x2 = -1;
        f->shown_img[p] = -1;
        lv_obj_add_event_cb(f->half[p], field_draw_cb, LV_EVENT_DRAW_MAIN, &f->num[p]);
        lv_obj_add_event_cb(f->half[p], field_cover_cb, LV_EVENT_COVER_CHECK, &f->num[p]);
    }
}

void ui_settings_images(int img[2])
{
    const settings_t *s = app_settings();
    for (int p = 0; p < 2; p++) {
        img[p] = s->image[p] > 0 && s->image[p] <= IMGSLOT_COUNT ? s->image[p] - 1 : -1;
    }
}

#if CONFIG_LIFEPUCK_DEV_BUILD
void devcmd_ui_set_img_shadow(int px)
{
    s_shadow_px = px < 0 ? 0 : px > 6 ? 6 : px;
    ui_go(ui_current());   // lay the numbers out again (the ink boxes change with the offset)
}

int devcmd_ui_img_shadow(void)
{
    return s_shadow_px;
}

void devcmd_ui_set_img_plate(bool on)
{
    s_img_plate = on;
    lv_obj_invalidate(lv_scr_act());
}

bool devcmd_ui_img_plate(void)
{
    return s_img_plate;
}
#endif

bool ui_field_has_image(const ui_field_t *f)
{
    return f->valid && (f->num[0].img != NULL || (f->shown_players == 2 && f->num[1].img != NULL));
}

// Invalidate exactly this area of a half (lv_obj_invalidate_area would add 5 px all round, lv_obj_pos.c:831), if the
// half is on show.
static void field_inv(lv_obj_t *half, const lv_area_t *a)
{
    lv_area_t c, t;
    if (!_lv_area_intersect(&c, a, &half->coords)) {
        return;
    }
    t = c;
    if (lv_obj_area_is_visible(half, &t)) {   // its screen is on show and it isn't hidden (this grows t, not c)
        _lv_inv_area(lv_obj_get_disp(half), &c);
    }
}

// The number's text, box, ink and the bar under 6, 9, -6 and -9 (game.c's rule; the bar from the drawn glyph boxes,
// UX-SPEC 5.2). The glyphs are placed as lv_draw_label and lv_draw_sw_letter place them.
static void field_layout(ui_num_t *n, const cl_geom_t *g, const lv_font_t *font, int life, uint32_t col)
{
    n->font = font;
    n->col = th_c(col);
    snprintf(n->txt, sizeof(n->txt), "%d", life);
    int top = g->baseline - (font->line_height - font->base_line);
    int w = lv_txt_get_width(n->txt, (uint32_t)strlen(n->txt), font, 0, LV_TEXT_FLAG_NONE);
    n->box = (lv_area_t){ (lv_coord_t)g->pen_x, (lv_coord_t)top, (lv_coord_t)(g->pen_x + w - 1),
                          (lv_coord_t)(top + font->line_height - 1) };
    n->ink = (lv_area_t){ LV_COORD_MAX, LV_COORD_MAX, LV_COORD_MIN, LV_COORD_MIN };
    lv_font_glyph_dsc_t gd;
    int pen = 0, first_left = 0, last_right = 0;
    for (const char *c = n->txt; *c; c++) {
        lv_font_get_glyph_dsc(font, &gd, (uint32_t)(unsigned char)*c, (uint32_t)(unsigned char)c[1]);
        if (c == n->txt) {
            first_left = gd.ofs_x;
        }
        last_right = pen + gd.ofs_x + gd.box_w;
        if (gd.box_w > 0 && gd.box_h > 0) {
            lv_area_t b;
            b.x1 = (lv_coord_t)(g->pen_x + pen + gd.ofs_x);
            b.x2 = (lv_coord_t)(b.x1 + gd.box_w - 1);
            b.y1 = (lv_coord_t)(top + (font->line_height - font->base_line) - gd.box_h - gd.ofs_y);
            b.y2 = (lv_coord_t)(b.y1 + gd.box_h - 1);
            _lv_area_join(&n->ink, &n->ink, &b);
        }
        pen += gd.adv_w;
    }
    cl_box_t b;
    n->bar.x2 = -1;
    if (game_life_underlined(life) && cl_underline_box(g, first_left, last_right, &b)) {
        n->bar = (lv_area_t){ b.x, b.y, (lv_coord_t)(b.x + b.w - 1), (lv_coord_t)(b.y + b.h - 1) };
        _lv_area_join(&n->ink, &n->ink, &n->bar);
    }
}

void ui_field_show(ui_field_t *f, int players, const int life[2], const uint32_t bg[2], const int img[2])
{
    bool two = players == 2;
    bool layout_changed = !f->valid || players != f->shown_players;
    // Each half's image (a valid slot) and the colour its digits contrast with: the image's band colour, or the
    // half's colour. 2P: one image across both halves when both show the same slot (D4), otherwise each half shows
    // the middle 120 columns of its own image (x 60..179), so a centred logo stays whole in either half.
    const uint8_t *pix[2] = { NULL, NULL };
    uint32_t ref[2] = { bg[0], bg[1] };
    bool shadow[2] = { false, false };
    for (int p = 0; p < 2; p++) {
        img_info_t inf;
        if (img[p] >= 0 && images_info(img[p], &inf)) {
            pix[p] = images_pixels(img[p]);
            ref[p] = pix[p] ? inf.hdr.band_rgb : bg[p];
            shadow[p] = pix[p] && (inf.hdr.flags & IMGSLOT_FLAG_SHADOW) && s_shadow_px > 0;
        }
    }
    bool shadow_changed = f->valid && f->shown_shadow_px != s_shadow_px;
    int16_t dx[2] = { 0, 0 };
    if (two && !(pix[0] && pix[1] && img[0] == img[1])) {
        dx[0] = 60;
        dx[1] = -60;
    }
    uint32_t gen = images_generation();
    if (layout_changed) {
        lv_obj_set_size(f->half[0], two ? 120 : 240, 240);
        if (two) {
            lv_obj_clear_flag(f->half[1], LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(f->seam, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(f->half[1], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(f->seam, LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_invalidate(f->half[0]);   // the layout's numbers move: the whole field redraws
    }
    for (int p = 0; p < (two ? 2 : 1); p++) {
        ui_num_t *n = &f->num[p];
        const uint8_t *want = pix[p];
        int16_t want_dx = want ? dx[p] : 0;
        bool img_changed = n->img != want || n->img_dx != want_dx || img[p] != f->shown_img[p] ||
                           (want != NULL && (gen != f->shown_img_gen || shadow_changed));
        if (!layout_changed && !img_changed && life[p] == f->shown_life[p] && bg[p] == f->shown_bg[p]) {
            continue;
        }
        if (n->img != want || n->img_dx != want_dx || (want != NULL && (gen != f->shown_img_gen || shadow_changed))) {
            // To, from or between images: the half's style, then the whole half redraws.
            n->img = want;
            n->img_dx = want_dx;
            lv_obj_set_style_bg_opa(f->half[p], want ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(f->half[p], th_c(bg[p]), 0);
            lv_obj_invalidate(f->half[p]);
        } else if (layout_changed || bg[p] != f->shown_bg[p]) {
            lv_obj_set_style_bg_color(f->half[p], th_c(bg[p]), 0);
        }
        const cl_geom_t *g = cl_geom(two ? (p ? CL_2P_RIGHT : CL_2P_LEFT) : CL_1P, cl_class_of(life[p]));
        lv_area_t old = n->ink;
        bool had = n->font != NULL;
        uint32_t dcol = cl_digit_colour(ref[p]);
        field_layout(n, g, ui_digits_font(g->font), life[p], dcol);
        n->shadow = (int8_t)(shadow[p] ? s_shadow_px : 0);
        n->shadow_col = th_c(dcol == CL_WHITE ? TH_VOID : CL_WHITE);
        if (n->shadow) {   // the shadow's pixels belong to the ink box (its invalidation and the strip test)
            n->ink.x2 = (lv_coord_t)(n->ink.x2 + n->shadow);
            n->ink.y2 = (lv_coord_t)(n->ink.y2 + n->shadow);
        }
        if (had) {
            field_inv(f->half[p], &old);   // the old ink goes
        }
        field_inv(f->half[p], &n->ink);    // and the new comes (LVGL joins the two when that is smaller)
        f->shown_life[p] = life[p];
        f->shown_bg[p] = bg[p];
        f->shown_img[p] = img[p];
    }
    if (!two && f->num[1].img != NULL) {
        f->num[1].img = NULL;   // the hidden right half: its colour again (set up afresh when 2P comes back)
        f->num[1].img_dx = 0;
        f->shown_img[1] = -1;
        lv_obj_set_style_bg_opa(f->half[1], LV_OPA_COVER, 0);
    }
    f->shown_img_gen = gen;
    f->shown_shadow_px = s_shadow_px;
    f->shown_players = players;
    f->valid = true;
}

// ---------- the counter screen ----------
static lv_obj_t *s_scr, *s_chip, *s_chip_lbl, *s_timer, *s_timer_lbl, *s_timer_bar[2], *s_batt, *s_seg[4];
static lv_obj_t *s_bolt, *s_radial, *s_confirm_obj;
static ui_field_t s_field;
static cl_chip_t s_chipm;
static lv_timer_t *s_chip_timer, *s_hold_timer;
static uint32_t s_seen_seq;
static int s_seen_hist;   // Phase 5: the record count last drawn (an undo lowers it without a new change)
static cin_t s_cin;
static bool s_radial_open;
static radial_t s_radial_sel;
static char s_chip_text[16], s_timer_text[24];
static cl_box_t s_chip_box, s_timer_box;
static bool s_chip_small;
static int s_batt_pct = -1, s_batt_n = -1;
static bool s_batt_chg, s_batt_as_pct;
static uint32_t s_batt_col;
static char s_batt_text[12];   // Phase 5.3: "100%"; empty in bar mode (and until the first sample)
// Over an image the chip, timer and battery plates are opaque void (UX-SPEC 4.1, Phase 4 amendment: no opa < 255
// over an image), and the chip goes without its fade.
static bool s_plates_opaque;

static lv_opa_t plate_bg_opa(void)
{
    return s_plates_opaque ? LV_OPA_COVER : TH_PLATE_OPA;
}

typedef enum { CONF_NONE, CONF_RESET_GAME, CONF_TOGGLE } confirm_t;
static confirm_t s_confirm;
static bool s_holding, s_hold_consumed, s_outside;
static uint32_t s_hold_t0;
static int s_hold_prog;   // 0..1000

// Phase 5.2: the timer-end alert (UX-SPEC 10.10). s_alert_seen is the end sequence already dismissed; a fresh end
// anchors one 2.7 s flash (s_alert_flashed / s_alert_ms); s_alert_swallow eats the whole dismissing touch.
static lv_obj_t *s_alert;
static lv_timer_t *s_alert_timer;
static unsigned s_alert_seen, s_alert_flashed;
static uint32_t s_alert_ms;
static bool s_alert_on, s_alert_swallow;
static lv_area_t s_alert_band[2 * ((2 * ALERT_R_OUT + ALERT_STEP - 1) / ALERT_STEP)];
static int s_alert_band_n;

bool ui_counter_radial_open(void)
{
    return s_radial_open;
}

const char *ui_counter_radial_selection(void)
{
    return radial_name(s_radial_open ? s_radial_sel : RADIAL_NONE);
}

const char *ui_counter_confirm(void)
{
    return s_confirm == CONF_RESET_GAME ? "reset" : s_confirm == CONF_TOGGLE ? "toggle" : "none";
}

static lv_point_t point_now(void)
{
    lv_point_t p = { 0, 0 };
    lv_indev_t *indev = lv_indev_get_act();
    if (indev) {
        lv_indev_get_point(indev, &p);
    }
    return p;
}

static lv_obj_t *plate(lv_obj_t *parent, int radius, uint32_t border, lv_opa_t border_opa)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_style_bg_color(o, th_c(TH_VOID), 0);
    lv_obj_set_style_bg_opa(o, TH_PLATE_OPA, 0);
    lv_obj_set_style_border_width(o, 1, 0);
    lv_obj_set_style_border_color(o, th_c(border), 0);
    lv_obj_set_style_border_opa(o, border_opa, 0);
    ui_passive(o);
    return o;
}

// ----- the delta chip -----
static void chip_style_opa(int opa)
{
    lv_obj_set_style_bg_opa(s_chip, (lv_opa_t)(plate_bg_opa() * opa / 255), 0);
    lv_obj_set_style_border_opa(s_chip, (lv_opa_t)opa, 0);
    lv_obj_set_style_text_opa(s_chip_lbl, (lv_opa_t)opa, 0);
}

static void chip_place(void)
{
    const game_t *g = app_game();
    int v = abs(s_chipm.sum);
    snprintf(s_chip_text, sizeof(s_chip_text), "%s%d", s_chipm.sum > 0 ? "+" : TH_MINUS, v);
    int nchars = 1 + (v >= 100 ? 3 : v >= 10 ? 2 : 1);
    int w22 = th_text_width(TH_STEP, 0, s_chip_text), w15 = th_text_width(TH_LABEL_B, 0, s_chip_text);
    bool rail;
    s_chip_box = cl_chip_box(g->players, s_chipm.player, g->life[0], g->life[1], nchars, w22, w15, &s_chip_small, &rail);
    uint32_t col = s_chipm.sum > 0 ? TH_CYAN : TH_MAGENTA;
    lv_obj_set_pos(s_chip, s_chip_box.x, s_chip_box.y);
    lv_obj_set_size(s_chip, s_chip_box.w, s_chip_box.h);
    lv_obj_set_style_border_color(s_chip, th_c(col), 0);
    const lv_font_t *f = s_chip_small ? TH_LABEL_B : TH_STEP;
    lv_obj_set_style_text_font(s_chip_lbl, f, 0);
    // R2: letter spacing -1 only where the text at 0 leaves under 1 px of air inside the 1 px border ("+1000".."+1008"
    // on the 40 px rail)
    lv_obj_set_style_text_letter_space(s_chip_lbl, th_text_width(f, 0, s_chip_text) + 4 <= s_chip_box.w ? 0 : -1, 0);
    lv_obj_set_style_text_color(s_chip_lbl, th_c(col), 0);
    lv_label_set_text(s_chip_lbl, s_chip_text);
    lv_obj_center(s_chip_lbl);
    chip_style_opa(255);
    lv_obj_clear_flag(s_chip, LV_OBJ_FLAG_HIDDEN);
    lv_timer_resume(s_chip_timer);
}

static void chip_hide(void)
{
    cl_chip_clear(&s_chipm);
    lv_obj_add_flag(s_chip, LV_OBJ_FLAG_HIDDEN);
    lv_timer_pause(s_chip_timer);
}

static void chip_tick_cb(lv_timer_t *t)
{
    int opa = cl_chip_opa(&s_chipm, lv_tick_get());
    if (opa == 0 || (opa < 255 && s_plates_opaque)) {
        chip_hide();   // over an image: gone at once, no fade (no opa < 255 over an image)
    } else if (opa < 255) {
        chip_style_opa(opa);   // the 150 ms fade (UX-SPEC 4.4)
    }
}

// ----- the timer pill (display-only, UX-SPEC 7.2/7.3) -----
// A label tw wide inside a pill w wide, placed as draw_timer places it: clear of the pause bars (x 6..11, so from
// x 13) and 3 px inside the right end.
static bool pill_fits(int w, int tw)
{
    int l = w / 2 + 5 - tw / 2;
    return l >= 13 && l + tw <= w - 3;
}

static void draw_timer(const game_t *g)
{
    if (g->timer.state == GAME_TIMER_OFF) {
        lv_obj_add_flag(s_timer, LV_OBJ_FLAG_HIDDEN);
        s_timer_text[0] = '\0';
        return;
    }
    uint32_t rem = g->timer.remaining_s;
    bool running = g->timer.state == GAME_TIMER_RUNNING, end = rem == 0;
    char full[24], text[24];
    game_format_hms(rem, full, sizeof(full));
    bool compact;
    cl_box_t box = cl_timer_box(g->players, g->life[0], g->life[1], th_text_width(TH_LABEL, 0, full), &compact);
    const lv_font_t *font = TH_LABEL;
    if (end) {
        strcpy(text, "TIME");
        // R2: SemiBold 15 "TIME" (29 px) ends 1 px past the 44 px pill's 3 px margin; SemiBold 12 there
        font = pill_fits(box.w, th_text_width(TH_LABEL, 0, text)) ? TH_LABEL : TH_MICRO;
    } else if (compact) {
        unsigned long m = (rem + 59) / 60;   // minutes left, rounded up
        if (m < 100) {
            snprintf(text, sizeof(text), rem < 60 ? "%lus" : "%lum",
                     (unsigned long)(rem < 60 ? rem : (rem + 59) / 60));   // "42s" in the last minute, else "48m"
        } else if (m < 600) {   // R2: "100m" and up ran out of the 44 px pill
            snprintf(text, sizeof(text), "%luh%02lu", m / 60, m % 60);   // "1h40", SemiBold 12 (15 is too wide)
            font = TH_MICRO;
        } else {
            snprintf(text, sizeof(text), "%luh", (m + 59) / 60);   // "10h".."100h", hours rounded up
            font = pill_fits(box.w, th_text_width(TH_LABEL, 0, text)) ? TH_LABEL : TH_MICRO;
        }
    } else {
        strcpy(text, full);
    }
    uint32_t col = end ? TH_RED : running ? (rem <= 60 ? TH_AMBER : TH_TEXT) : TH_DIM;
    static uint32_t s_timer_col;
    static bool s_timer_bars;
    bool bars = !running && !end;
    if (!lv_obj_has_flag(s_timer, LV_OBJ_FLAG_HIDDEN) && strcmp(text, s_timer_text) == 0 && col == s_timer_col &&
            bars == s_timer_bars && memcmp(&box, &s_timer_box, sizeof(box)) == 0) {
        return;   // nothing shown changed: no redraw (a life change elsewhere must not invalidate the pill)
    }
    strcpy(s_timer_text, text);
    s_timer_box = box;
    s_timer_col = col;
    s_timer_bars = bars;
    lv_obj_set_pos(s_timer, s_timer_box.x, s_timer_box.y);
    lv_obj_set_size(s_timer, s_timer_box.w, s_timer_box.h);
    lv_obj_set_style_border_color(s_timer, th_c(end ? TH_RED : TH_CYAN), 0);
    lv_obj_set_style_border_opa(s_timer, end ? LV_OPA_COVER : 89, 0);
    lv_label_set_text(s_timer_lbl, s_timer_text);
    lv_obj_set_style_text_color(s_timer_lbl, th_c(col), 0);
    lv_obj_set_style_text_font(s_timer_lbl, font, 0);
    int tw = th_text_width(font, 0, s_timer_text);
    // text centred 5 px right of the pill's centre (room for the pause icon), baseline 14 px down (the mockup)
    lv_obj_set_pos(s_timer_lbl, s_timer_box.w / 2 + 5 - tw / 2, 14 - (font->line_height - font->base_line));
    for (int i = 0; i < 2; i++) {
        lv_obj_set_style_bg_color(s_timer_bar[i], th_c(col), 0);
        if (running || end) {
            lv_obj_add_flag(s_timer_bar[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_clear_flag(s_timer_bar[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
    lv_obj_clear_flag(s_timer, LV_OBJ_FLAG_HIDDEN);
}

// ----- the battery plate (UX-SPEC 7.3; carry-forward 29) -----
// Phase 5.3: % mode's number, drawn by the plate itself (no lv_label, so no line_height / 4 extra draw area, UX-SPEC
// 4.4 fallback 1). Digits are 8 rows from the baseline up, so baseline 228 fills the plate's inner rows 220..227.
// Centred on x 116 whether or not the bolt shows, so it never moves: "100%" is 25 px, x 104..128, the bolt x 132..135.
static void batt_text_draw_cb(lv_event_t *e)
{
    th_text(lv_event_get_draw_ctx(e), TH_MICRO, s_batt_col, LV_OPA_COVER, 116, 228, 0, 0, s_batt_text);
}

static void draw_battery(bool force)
{
    if (!app_settings()->show_battery) {
        lv_obj_add_flag(s_batt, LV_OBJ_FLAG_HIDDEN);
        s_batt_pct = -1;
        return;
    }
    battery_state_t b;
    battery_get(&b);
    bool as_pct = app_settings()->battery_pct;   // the shown value (batt_ui.c), not this second's reading
    int pct = as_pct ? ui_lowbatt_shown() : b.percent < 0 ? 0 : b.percent > 100 ? 100 : b.percent;
    // Stock thresholds: <= 10 % red, <= 30 % amber, else lime. Charging bolt while GPIO20 reads low [probable].
    uint32_t col = pct <= 10 ? TH_RED : pct <= 30 ? TH_AMBER : TH_LIME;
    int n = as_pct ? 0 : pct > 0 ? (pct + 24) / 25 : 0;
    n = n < 1 && pct > 0 && !as_pct ? 1 : n;
    if (!force && pct == s_batt_pct && n == s_batt_n && b.charging == s_batt_chg && col == s_batt_col &&
            as_pct == s_batt_as_pct && !lv_obj_has_flag(s_batt, LV_OBJ_FLAG_HIDDEN)) {
        return;   // nothing changed: no redraw
    }
    s_batt_as_pct = as_pct;
    s_batt_text[0] = '\0';
    if (as_pct && pct >= 0) {
        snprintf(s_batt_text, sizeof(s_batt_text), "%d%%", pct);
    }
    for (int i = 0; i < 4; i++) {
        if (as_pct) {
            lv_obj_add_flag(s_seg[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_clear_flag(s_seg[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_color(s_seg[i], th_c(i < n ? col : TH_TEXT), 0);
        lv_obj_set_style_bg_opa(s_seg[i], i < n ? LV_OPA_COVER : 46, 0);
    }
    if (as_pct) {
        lv_obj_invalidate(s_batt);   // no child changes in this mode: the number is the plate's own
    }
    if (b.charging) {
        lv_obj_clear_flag(s_bolt, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_bolt, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_clear_flag(s_batt, LV_OBJ_FLAG_HIDDEN);
    s_batt_pct = pct;
    s_batt_n = n;
    s_batt_chg = b.charging;
    s_batt_col = col;
}

static void batt_tick_cb(lv_timer_t *t)
{
    if (ui_current() == UI_COUNTER) {
        draw_battery(false);
    }
}

static void plates_update(void)
{
    bool opaque = ui_field_has_image(&s_field);
    if (opaque == s_plates_opaque) {
        return;
    }
    s_plates_opaque = opaque;
    lv_obj_set_style_bg_opa(s_timer, plate_bg_opa(), 0);
    lv_obj_set_style_bg_opa(s_batt, plate_bg_opa(), 0);
    if (!lv_obj_has_flag(s_chip, LV_OBJ_FLAG_HIDDEN)) {
        chip_style_opa(255);
    }
}

// ----- the timer-end alert (UX-SPEC 10.10, Phase 5.2) -----
// Pending from a timer end until the first counter touch (swallowed whole, UX-SPEC 3.3) or a Timer action that
// leaves 0:00. One sequence compare and two timer fields — no history walks (PHASE5_1-A13 rule).
static bool alert_pending(void)
{
    const game_t *g = app_game();
    return app_timer_end_seq() != s_alert_seen && g->timer.state != GAME_TIMER_OFF && g->timer.remaining_s == 0;
}

static int alert_isqrt(int v)
{
    int r = 0;
    while ((r + 1) * (r + 1) <= v) {
        r++;
    }
    return r;
}

// The band's strips, computed once at create: per ALERT_STEP rows the annulus' union there is one rect (over the
// top and bottom, where the hole closes) or two hugging the rim's sides. The +1 keeps the rects covering, never
// cutting, a pixel of the arc; _lv_inv_area clips anything past the glass.
static void alert_band_init(void)
{
    const int c = 120;   // the glass centre
    s_alert_band_n = 0;
    for (int y0 = c - ALERT_R_OUT; y0 < c + ALERT_R_OUT; y0 += ALERT_STEP) {
        int y1 = y0 + ALERT_STEP - 1;
        if (y1 >= c + ALERT_R_OUT) {
            y1 = c + ALERT_R_OUT - 1;
        }
        int d0 = y0 < c ? c - y0 : y0 - c;
        int d1 = y1 < c ? c - y1 : y1 - c;
        int near = d0 < d1 ? d0 : d1;   // the strip's row closest to the centre: the rim's widest reach
        int far = d0 > d1 ? d0 : d1;    // its farthest: where the hole is narrowest
        int xo = alert_isqrt(ALERT_R_OUT * ALERT_R_OUT - near * near) + 1;
        int xi = far <= ALERT_R_KEY ? alert_isqrt(ALERT_R_KEY * ALERT_R_KEY - far * far) : 0;   // with the keyline
        if (xi == 0) {
            s_alert_band[s_alert_band_n++] = (lv_area_t){ (lv_coord_t)(c - xo), (lv_coord_t)y0,
                                                          (lv_coord_t)(c + xo), (lv_coord_t)y1 };
        } else {
            s_alert_band[s_alert_band_n++] = (lv_area_t){ (lv_coord_t)(c - xo), (lv_coord_t)y0,
                                                          (lv_coord_t)(c - xi), (lv_coord_t)y1 };
            s_alert_band[s_alert_band_n++] = (lv_area_t){ (lv_coord_t)(c + xi), (lv_coord_t)y0,
                                                          (lv_coord_t)(c + xo), (lv_coord_t)y1 };
        }
    }
}

// Exactly the strips (not lv_obj_invalidate_area: that grows 5 px a side, lv_obj_pos.c:831 — field_inv's trick),
// and only while the counter is on show: a screen load invalidates everything itself.
static void alert_band_invalidate(void)
{
    if (lv_scr_act() != s_scr) {
        return;
    }
    for (int i = 0; i < s_alert_band_n; i++) {
        _lv_inv_area(lv_obj_get_disp(s_scr), &s_alert_band[i]);
    }
}

static void alert_draw_cb(lv_event_t *e)
{
    if (!s_alert_on) {
        return;   // the ring is off: nothing draws, and the band's strips redraw the field under it
    }
    th_arc_at(lv_event_get_draw_ctx(e), 120, 120, ALERT_R_OUT, ALERT_R_OUT - ALERT_R_KEY, 0, 360, TH_VOID,
              LV_OPA_COVER, false);   // the keyline, under the ring (no seam between them)
    th_arc_at(lv_event_get_draw_ctx(e), 120, 120, ALERT_R_OUT, ALERT_R_OUT - ALERT_R_IN, 0, 360, TH_RED,
              LV_OPA_COVER, false);
}

// The ring shows and hides by what its draw cb draws, never by LV_OBJ_FLAG_HIDDEN: that flip would make LVGL
// invalidate the whole 240 x 240 object (57,600 px), defeating the band-only redraw (found by the simulator's
// px proof, sim_p52.inc). Only the band's strips are ever invalidated.
static void alert_ring_show(bool on)
{
    s_alert_on = on;
    alert_band_invalidate();
}

// The 30 ms tick, resumed only while the 2.7 s flash is live (alert_update drives that).
static void alert_tick_cb(lv_timer_t *t)
{
    if (ui_current() != UI_COUNTER) {
        return;   // the ring lives on the counter screen; alert_update resyncs it on the way back in
    }
    uint32_t el = lv_tick_elaps(s_alert_ms);
    bool on = alert_flash_on(el);
    if (on != s_alert_on) {
        alert_ring_show(on);
    }
    if (el >= ALERT_TOTAL_MS) {
        lv_timer_pause(s_alert_timer);   // the flash is done; the pill's red TIME stays until dismissed
    }
}

// Every refresh (so also on each entry, via ui_go's refresh): a fresh end anchors the flash at the counter's own
// clock, and the ring's phase always resyncs to that clock — a menu visit or a mid-flash timer reset simply
// lands on the right state.
static void alert_update(void)
{
    bool on = false, live = false, pending = alert_pending();
    power_dim_block(DIMBLK_ALERT, pending);   // Phase 5.4: pending keeps the screen lit, and a fresh end undims it
    if (pending) {
        unsigned seq = app_timer_end_seq();
        if (seq != s_alert_flashed) {
            s_alert_flashed = seq;
            s_alert_ms = lv_tick_get();
        }
        uint32_t el = lv_tick_elaps(s_alert_ms);
        on = alert_flash_on(el);
        live = el < ALERT_TOTAL_MS;
    }
    if (live) {
        lv_timer_resume(s_alert_timer);
    } else {
        lv_timer_pause(s_alert_timer);
    }
    if (on != s_alert_on) {
        alert_ring_show(on);
    }
}

void ui_counter_refresh(unsigned what)
{
    const game_t *g = app_game();
    const settings_t *s = app_settings();
    int life[2] = { g->life[0], g->life[1] };
    uint32_t bg[2] = { s->color[0], s->color[1] };
    int img[2];
    ui_settings_images(img);
    ui_field_show(&s_field, g->players, life, bg, img);
    plates_update();
    if (g->last.seq != s_seen_seq) {   // a new change: that player's running total (UX-SPEC 7.3)
        s_seen_seq = g->last.seq;
        cl_chip_note(&s_chipm, g->players == 2 ? g->last.player : 0, g->last.delta, lv_tick_get());
        chip_place();
    } else if ((game_hist_count(g) == 0 || game_hist_count(g) < s_seen_hist) && s_chipm.on) {
        chip_hide();                     // reset or 1P/2P: history and chip cleared; Phase 5: an undo
    } else if (s_chipm.on && (what & APP_CHANGED_GAME)) {
        chip_place();                    // a direct set moved the number: keep the chip clear of it
    }
    s_seen_hist = game_hist_count(g);
    draw_timer(g);
    alert_update();   // Phase 5.2: the timer-end alert follows the model (anchors or ends the flash)
    if (what & APP_CHANGED_SETTINGS) {
        draw_battery(true);
    }
}

// ----- the radial menu (UX-SPEC 8) -----
static void radial_draw_cb(lv_event_t *e)
{
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    th_rect(ctx, 0, 0, 240, 240, 0, TH_VOID, 224, 0, 0, 0);   // the scrim, 88 %
    static const struct { radial_t q; int a0; th_icon_t icon; } Q[4] = {
        { RADIAL_MENU, 270, IC_MENU }, { RADIAL_TOGGLE, 0, IC_SWAP }, { RADIAL_HISTORY, 90, IC_LIST },
        { RADIAL_RESET, 180, IC_RESET } };
    for (int i = 0; i < 4; i++) {
        bool on = s_radial_sel == Q[i].q;
        uint32_t acc = Q[i].q == RADIAL_RESET ? TH_RED : TH_CYAN;
        if (on) {
            th_arc(ctx, 114, 60, Q[i].a0 + 2, Q[i].a0 + 88, TH_MAGENTA, 115, false);
        } else {
            th_arc(ctx, 114, 60, Q[i].a0 + 2, Q[i].a0 + 88, TH_PANEL, LV_OPA_COVER, false);
        }
        th_arc(ctx, 113, 3, Q[i].a0 + 3, Q[i].a0 + 87, on ? TH_MAGENTA : acc, LV_OPA_COVER, false);
        int lx, ly;
        th_pt(84, Q[i].a0 + 45, &lx, &ly);
        const char *label = Q[i].q == RADIAL_MENU ? "MENU" : Q[i].q == RADIAL_HISTORY ? "HISTORY" :
                            Q[i].q == RADIAL_RESET ? "RESET" : app_game()->players == 1 ? "TO 2P" : "TO 1P";
        th_icon(ctx, Q[i].icon, lx, ly - 8, on ? 0xFFFFFFu : acc, LV_OPA_COVER);
        th_text(ctx, TH_LABEL_B, on ? 0xFFFFFFu : TH_TEXT, LV_OPA_COVER, lx, ly + 16, 0, 1, label);
    }
    bool none = s_radial_sel == RADIAL_NONE;
    th_disc(ctx, 120, 120, 46, none ? TH_CYAN : TH_VOID, none ? 31 : LV_OPA_COVER, TH_CYAN, 2, LV_OPA_COVER);
    th_icon(ctx, IC_CLOSE, 120, 114, TH_DIM, LV_OPA_COVER);
    th_text(ctx, TH_MICRO, TH_TEXT, LV_OPA_COVER, 120, 137, 0, 1, "CANCEL");   // TH_DIM was 3.96:1 on the disc (R2)
}

static void radial_show(bool on)
{
    s_radial_open = on;
    s_radial_sel = RADIAL_NONE;
    if (on) {
        lv_obj_clear_flag(s_radial, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_radial, LV_OBJ_FLAG_HIDDEN);
    }
}

static void radial_highlight(radial_t sel)
{
    if (sel != s_radial_sel) {
        s_radial_sel = sel;
        lv_obj_invalidate(s_radial);
    }
}

// ----- hold-to-confirm (UX-SPEC 8) -----
static bool pristine(const game_t *g)
{
    return game_hist_count(g) == 0 && g->life[0] == g->start_life[0] &&
           (g->players == 1 || g->life[1] == g->start_life[1]);
}

static void confirm_close(void)
{
    s_confirm = CONF_NONE;
    s_holding = false;
    s_hold_prog = 0;
    lv_timer_pause(s_hold_timer);
    lv_obj_add_flag(s_confirm_obj, LV_OBJ_FLAG_HIDDEN);
}

static void confirm_open(confirm_t k)
{
    s_confirm = k;
    s_holding = false;
    s_outside = false;
    s_hold_prog = 0;
    lv_disp_trig_activity(NULL);   // the 6 s timeout counts from here
    lv_obj_clear_flag(s_confirm_obj, LV_OBJ_FLAG_HIDDEN);
    lv_obj_invalidate(s_confirm_obj);
    lv_timer_resume(s_hold_timer);
    ui_set_last_input(k == CONF_RESET_GAME ? "confirm reset" : "confirm toggle");
}

static void confirm_do(void)
{
    confirm_t k = s_confirm;
    confirm_close();
    chip_hide();
    if (k == CONF_RESET_GAME) {
        app_reset();
        ui_set_last_input("confirm done reset");
    } else if (k == CONF_TOGGLE) {
        app_toggle_players();
        ui_set_last_input("confirm done toggle");
    }
}

static void hold_tick_cb(lv_timer_t *t)
{
    if (s_confirm == CONF_NONE) {
        lv_timer_pause(t);
        return;
    }
    if (s_holding) {
        uint32_t el = lv_tick_elaps(s_hold_t0);
        s_hold_prog = (int)(el >= CONFIRM_HOLD_MS ? 1000 : el * 1000 / CONFIRM_HOLD_MS);
        // the ring's own box (th_arc_at draws it in x, y = centre - r .. centre + r - 1), 1 px more for its edge
        lv_area_t a = { CONFIRM_CX - CONFIRM_RING_R - 1, CONFIRM_CY - CONFIRM_RING_R - 1, CONFIRM_CX + CONFIRM_RING_R,
                        CONFIRM_CY + CONFIRM_RING_R };
        lv_obj_invalidate_area(s_confirm_obj, &a);
        if (el >= CONFIRM_HOLD_MS) {
            s_holding = false;
            s_hold_consumed = true;   // the rest of this press does nothing
            confirm_do();
        }
    } else if (lv_disp_get_inactive_time(NULL) >= CONFIRM_IDLE_MS) {
        confirm_close();
        ui_set_last_input("confirm timeout");
    }
}

static void confirm_draw_cb(lv_event_t *e)
{
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    const game_t *g = app_game();
    th_rect(ctx, 0, 0, 240, 240, 0, TH_VOID, 230, 0, 0, 0);   // the scrim, 90 %
    char sub[48];
    const char *title;
    if (s_confirm == CONF_RESET_GAME) {
        title = "RESET GAME?";
        if (g->players == 2) {
            snprintf(sub, sizeof(sub), "life back to %d / %d \xC2\xB7 history cleared", g->start_life[0], g->start_life[1]);
        } else {
            snprintf(sub, sizeof(sub), "life back to %d \xC2\xB7 history cleared", g->start_life[0]);
        }
    } else {
        title = g->players == 1 ? "SWITCH TO 2P?" : "SWITCH TO 1P?";
        strcpy(sub, "starts a new game");
    }
    th_text(ctx, TH_STEP, TH_TEXT, LV_OPA_COVER, 120, 46, 0, 1, title);
    th_text(ctx, TH_MICRO, TH_DIM, LV_OPA_COVER, 120, 64, 0, 0, sub);
    th_disc(ctx, CONFIRM_CX, CONFIRM_CY, 50, TH_PANEL, LV_OPA_COVER, TH_RED, 2, 128);
    if (s_hold_prog > 0) {
        th_arc_at(ctx, CONFIRM_CX, CONFIRM_CY, CONFIRM_RING_R, CONFIRM_RING_W, 0,
                  s_hold_prog >= 1000 ? 360 : s_hold_prog * 360 / 1000, TH_RED, LV_OPA_COVER, true);
    }
    th_icon(ctx, s_confirm == CONF_RESET_GAME ? IC_RESET : IC_SWAP, 120, 124, TH_RED, LV_OPA_COVER);
    th_text(ctx, TH_LABEL_B, TH_TEXT, LV_OPA_COVER, 120, 154, 0, 2, "HOLD");
    th_text(ctx, TH_MICRO, TH_DIM, LV_OPA_COVER, 120, 214, 0, 0, "tap outside to cancel");
}

static void confirm_event(lv_event_code_t code, lv_point_t p)
{
    const hit_t *t;
    int n = dial_targets(DS_CONFIRM, &t);
    switch (code) {
    case LV_EVENT_PRESSED: {
        lv_disp_trig_activity(NULL);
        if (s_confirm == CONF_NONE) {
            break;
        }
        s_outside = false;
        int i = dial_target_at(t, n, p.x, p.y, NULL, NULL);
        if (i >= 0 && t[i].id == CONF_HOLD) {
            s_holding = true;
            s_hold_t0 = lv_tick_get();
            s_hold_prog = 0;
        } else {
            s_outside = true;
        }
        break;
    }
    case LV_EVENT_RELEASED:
    case LV_EVENT_PRESS_LOST:
        if (s_holding) {
            s_holding = false;   // released early: nothing happens
            s_hold_prog = 0;
            lv_obj_invalidate(s_confirm_obj);
            ui_set_last_input("confirm released early");
        } else if (s_outside && code == LV_EVENT_RELEASED && s_confirm != CONF_NONE) {
            confirm_close();
            ui_set_last_input("confirm cancel");
        }
        s_outside = false;
        s_hold_consumed = false;
        break;
    default:
        break;
    }
}

static void radial_act(radial_t sel)
{
    char text[32];
    snprintf(text, sizeof(text), "radial %s", radial_name(sel));
    ui_set_last_input(text);
    const game_t *g = app_game();
    switch (sel) {
    case RADIAL_MENU:
        ui_go(UI_MENU);
        break;
    case RADIAL_TOGGLE:
        if (pristine(g)) {
            chip_hide();
            app_toggle_players();   // nothing to lose: at once, as stock
        } else {
            confirm_open(CONF_TOGGLE);
        }
        break;
    case RADIAL_HISTORY:
        ui_go(UI_HISTORY);
        break;
    case RADIAL_RESET:
        if (pristine(g)) {
            chip_hide();
            app_reset();
        } else {
            confirm_open(CONF_RESET_GAME);
        }
        break;
    default:
        break;   // released in the centre: cancel
    }
}

// The whole screen is one touch target (the children are passive), so taps, swipes and long presses all land here.
static void counter_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    // Phase 5.2: while the timer-end alert is pending, the first touch dismisses it and is swallowed whole
    // (UX-SPEC 3.3): no +/-1, no swipe, no radial. LVGL ends a touch with CLICKED (which follows even a swipe,
    // carry-forward 3) or PRESS_LOST - only then does the swallow end, so the trailing SHORT_CLICKED of a short
    // tap is eaten too.
    if (s_alert_swallow) {
        if (code == LV_EVENT_CLICKED || code == LV_EVENT_PRESS_LOST) {
            s_alert_swallow = false;   // the dismissing touch is over
        }
        return;
    }
    if (code == LV_EVENT_PRESSED && alert_pending()) {
        s_alert_seen = app_timer_end_seq();
        s_alert_swallow = true;
        alert_update();   // the ring hides at once, its band only
        ui_set_last_input("alert clear");
        return;
    }
    lv_point_t p = point_now();
    char text[32];
    if (s_confirm != CONF_NONE || s_hold_consumed) {
        confirm_event(code, p);   // the overlay owns every touch while it is open, and the press that confirmed
        return;
    }
    switch (code) {
    case LV_EVENT_PRESSED:
        cin_pressed(&s_cin, p.x, p.y);
        break;
    case LV_EVENT_GESTURE: {
        cin_gesture(&s_cin);   // carry-forward 3: the click LVGL sends on release must not count
        if (s_radial_open) {
            break;             // stock: no swipes while the radial menu is open
        }
        lv_indev_t *indev = lv_indev_get_act();
        lv_dir_t dir = indev ? lv_indev_get_gesture_dir(indev) : LV_DIR_NONE;
        if (dir == LV_DIR_TOP || dir == LV_DIR_BOTTOM) {
            app_swipe(dir == LV_DIR_TOP, s_cin.start_x, s_cin.start_y);
        }
        snprintf(text, sizeof(text), "swipe %s", dir == LV_DIR_TOP ? "up" : dir == LV_DIR_BOTTOM ? "down" :
                 dir == LV_DIR_LEFT ? "left" : dir == LV_DIR_RIGHT ? "right" : "none");
        ui_set_last_input(text);
        break;
    }
    case LV_EVENT_SHORT_CLICKED:
        if (s_radial_open) {
            break;
        }
        if (!cin_click_allowed(&s_cin)) {
            ui_set_last_input("click dropped");   // the trailing click after a swipe
            break;
        }
        app_tap(p.x, p.y);
        snprintf(text, sizeof(text), "tap %d,%d", p.x, p.y);
        ui_set_last_input(text);
        break;
    case LV_EVENT_LONG_PRESSED:
        radial_show(true);
        radial_highlight(radial_pick(p.x, p.y));
        lv_obj_invalidate(s_radial);
        ui_set_last_input("radial open");
        break;
    case LV_EVENT_PRESSING:
        if (s_radial_open) {
            radial_highlight(radial_pick(p.x, p.y));
        }
        break;
    case LV_EVENT_RELEASED:
        if (s_radial_open) {
            radial_t sel = radial_pick(p.x, p.y);   // act on release, at the release point (stock)
            radial_show(false);
            radial_act(sel);
        }
        break;
    case LV_EVENT_PRESS_LOST:
        if (s_radial_open) {
            radial_show(false);
        }
        break;
    default:
        break;
    }
}

void ui_counter_show(void)
{
    if (s_confirm != CONF_NONE) {
        confirm_close();
    }
    radial_show(false);
    draw_battery(true);
}

lv_obj_t *ui_counter_create(void)
{
    s_scr = ui_new_screen();
    lv_obj_add_flag(s_scr, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_add_event_cb(s_scr, counter_event_cb, LV_EVENT_ALL, NULL);
    ui_field_create(&s_field, s_scr);

    s_timer = plate(s_scr, 9, TH_CYAN, 89);
    s_timer_lbl = ui_text(s_timer, TH_LABEL, LV_ALIGN_TOP_LEFT, 0, 0, "");
    for (int i = 0; i < 2; i++) {
        s_timer_bar[i] = ui_rect(s_timer, 6 + i * 4, 5, 2, 8, TH_DIM);   // the pause icon
    }
    lv_obj_add_flag(s_timer, LV_OBJ_FLAG_HIDDEN);

    cl_box_t bb = cl_battery_box();
    s_batt = plate(s_scr, 5, TH_TEXT, 64);
    lv_obj_set_pos(s_batt, bb.x, bb.y);
    lv_obj_set_size(s_batt, bb.w, bb.h);
    lv_obj_add_event_cb(s_batt, batt_text_draw_cb, LV_EVENT_DRAW_MAIN, NULL);   // Phase 5.3: % mode's number
    // Children sit inside the plate's 1 px border (content x 101.., y 220..). Segments x 105, 112, 118, 125 (the
    // mockup's 105 + 6.5 i), y 222..226; the bolt x 132..135, y 221..227: 2 px clear of the 4th segment (Phase 3 had
    // them 1 px apart, the bolt's anti-aliasing touching it) and inside the border's rows.
    for (int i = 0; i < 4; i++) {
        s_seg[i] = ui_rect(s_batt, 4 + (i * 13 + 1) / 2, 2, 5, 5, TH_LIME);
        lv_obj_set_style_radius(s_seg[i], 1, 0);
    }
    static lv_point_t bolt_pts[] = { { 3, 0 }, { 0, 3 }, { 3, 3 }, { 1, 6 } };   // the charge bolt
    s_bolt = lv_line_create(s_batt);
    lv_line_set_points(s_bolt, bolt_pts, 4);
    lv_obj_set_pos(s_bolt, 31, 1);
    lv_obj_set_style_line_color(s_bolt, th_c(TH_AMBER), 0);
    lv_obj_set_style_line_width(s_bolt, 1, 0);
    ui_passive(s_bolt);
    lv_obj_add_flag(s_batt, LV_OBJ_FLAG_HIDDEN);

    s_chip = plate(s_scr, 12, TH_CYAN, LV_OPA_COVER);
    s_chip_lbl = ui_text(s_chip, TH_STEP, LV_ALIGN_CENTER, 0, 0, "");
    lv_obj_add_flag(s_chip, LV_OBJ_FLAG_HIDDEN);
    s_chip_timer = lv_timer_create(chip_tick_cb, CHIP_TICK_MS, NULL);
    lv_timer_pause(s_chip_timer);
    s_seen_seq = app_game()->last.seq;
    s_seen_hist = game_hist_count(app_game());

    s_radial = lv_obj_create(s_scr);
    lv_obj_remove_style_all(s_radial);
    lv_obj_set_size(s_radial, 240, 240);
    ui_passive(s_radial);
    lv_obj_add_event_cb(s_radial, radial_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_flag(s_radial, LV_OBJ_FLAG_HIDDEN);

    s_confirm_obj = lv_obj_create(s_scr);
    lv_obj_remove_style_all(s_confirm_obj);
    lv_obj_set_size(s_confirm_obj, 240, 240);
    ui_passive(s_confirm_obj);
    lv_obj_add_event_cb(s_confirm_obj, confirm_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_flag(s_confirm_obj, LV_OBJ_FLAG_HIDDEN);
    s_hold_timer = lv_timer_create(hold_tick_cb, 30, NULL);
    lv_timer_pause(s_hold_timer);

    // Phase 5.2: the alert's rim ring, topmost (over the radial and confirm scrims), always "visible" but
    // drawing nothing while the ring is off (alert_draw_cb); its tick starts paused and alert_update resumes it
    // while a flash is live.
    s_alert = lv_obj_create(s_scr);
    lv_obj_remove_style_all(s_alert);
    lv_obj_set_size(s_alert, 240, 240);
    ui_passive(s_alert);
    lv_obj_add_event_cb(s_alert, alert_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    s_alert_timer = lv_timer_create(alert_tick_cb, 30, NULL);
    lv_timer_pause(s_alert_timer);
    alert_band_init();

    lv_timer_create(batt_tick_cb, 1000, NULL);
    return s_scr;
}

#if CONFIG_LIFEPUCK_DEV_BUILD
static int box_json(char *buf, size_t len, const char *key, bool visible, const char *text, const cl_box_t *b)
{
    return snprintf(buf, len, "\"%s\":{\"visible\":%s,\"text\":\"%s\",\"box\":[%d,%d,%d,%d]}", key,
                    visible ? "true" : "false", visible ? text : "", b->x, b->y, b->w, b->h);
}

// Phase 5.2: the alert's state for ui-boxes: the flash is live, or its end is still waiting for a touch.
static const char *alert_state(void)
{
    if (!alert_pending()) {
        return "none";
    }
    return lv_tick_elaps(s_alert_ms) < ALERT_TOTAL_MS ? "flashing" : "pending";
}

int devcmd_ui_counter_boxes(char *buf, size_t len)
{
    const game_t *g = app_game();
    int k = snprintf(buf, len, "\"players\":%d,\"number\":[", g->players);
    for (int p = 0; p < g->players && k < (int)len; p++) {
        const cl_geom_t *ge = cl_geom(g->players == 2 ? (p ? CL_2P_RIGHT : CL_2P_LEFT) : CL_1P, cl_class_of(g->life[p]));
        const lv_area_t a = s_field.num[p].box, u = s_field.num[p].bar;
        bool ul = u.x2 >= u.x1;
        char ubuf[32] = "null";
        uint32_t dref = app_settings()->color[p];   // what the digits contrast with: the colour, or the image's band
        img_info_t inf;
        if (s_field.num[p].img && images_info(s_field.shown_img[p], &inf)) {
            dref = inf.hdr.band_rgb;
        }
        if (ul) {
            snprintf(ubuf, sizeof(ubuf), "[%d,%d,%d,%d]", u.x1, u.y1, u.x2 - u.x1 + 1, u.y2 - u.y1 + 1);
        }
        k += snprintf(buf + k, len - k, "%s{\"player\":%d,\"life\":%d,\"class\":\"%s\",\"font_px\":%d,"
                      "\"label\":[%d,%d,%d,%d],\"pen\":[%d,%d],\"ink\":[%d,%d,%d,%d],\"digit\":\"%06lX\","
                      "\"underline\":%s}", p ? "," : "", p + 1, g->life[p], cl_class_name(cl_class_of(g->life[p])),
                      cl_font_px[ge->font], a.x1, a.y1, a.x2 - a.x1 + 1, a.y2 - a.y1 + 1, ge->pen_x, ge->baseline,
                      ge->ink[0], ge->ink[1], ge->ink[2], ge->ink[3],
                      (unsigned long)cl_digit_colour(dref), ubuf);
    }
    k += snprintf(buf + k, k < (int)len ? len - k : 0, "],");
    bool chip = !lv_obj_has_flag(s_chip, LV_OBJ_FLAG_HIDDEN);
    k += box_json(buf + k, k < (int)len ? len - k : 0, "chip", chip, s_chip_text, &s_chip_box);
    if (chip) {
        k += snprintf(buf + k, k < (int)len ? len - k : 0, ",\"chip_player\":%d,\"chip_small\":%s", s_chipm.player + 1,
                      s_chip_small ? "true" : "false");
    }
    k += snprintf(buf + k, k < (int)len ? len - k : 0, ",");
    k += box_json(buf + k, k < (int)len ? len - k : 0, "timer", !lv_obj_has_flag(s_timer, LV_OBJ_FLAG_HIDDEN),
                  s_timer_text, &s_timer_box);
    cl_box_t bb = cl_battery_box();
    k += snprintf(buf + k, k < (int)len ? len - k : 0, ",\"battery\":{\"visible\":%s,\"box\":[%d,%d,%d,%d],"
                  "\"pct\":%d,\"segments\":%d,\"colour\":\"%06lX\",\"charging\":%s,\"mode\":%d,\"text\":\"%s\"}",
                  lv_obj_has_flag(s_batt, LV_OBJ_FLAG_HIDDEN) ? "false" : "true", bb.x, bb.y, bb.w, bb.h, s_batt_pct,
                  s_batt_n, (unsigned long)s_batt_col, s_batt_chg ? "true" : "false", app_battery_mode(), s_batt_text);
    if (ui_field_has_image(&s_field)) {   // Phase 4, only when an image shows (colour replies are unchanged)
        k += snprintf(buf + k, k < (int)len ? len - k : 0, ",\"image\":[%d,%d],\"plates_opaque\":%s,\"img_plate\":%s,"
                      "\"shadow\":[%d,%d]", s_field.num[0].img ? s_field.shown_img[0] + 1 : 0,
                      g->players == 2 && s_field.num[1].img ? s_field.shown_img[1] + 1 : 0,
                      s_plates_opaque ? "true" : "false", s_img_plate ? "true" : "false", s_field.num[0].shadow,
                      g->players == 2 ? s_field.num[1].shadow : 0);
    }
    k += snprintf(buf + k, k < (int)len ? len - k : 0, ",\"radial\":\"%s\",\"confirm\":\"%s\",\"alert\":\"%s\"",
                  s_radial_open ? radial_name(s_radial_sel) : "closed", ui_counter_confirm(), alert_state());
    if (s_confirm != CONF_NONE) {
        k += snprintf(buf + k, k < (int)len ? len - k : 0, ",\"hold_progress\":%d,", s_hold_prog);
        const hit_t *t;
        int n = dial_targets(DS_CONFIRM, &t);
        (void)n;
        k += snprintf(buf + k, k < (int)len ? len - k : 0, "\"targets\":[{\"id\":%d,\"kind\":\"disc\",\"c\":[%.1f,%.1f],"
                      "\"r\":%d,\"core\":[%.1f,%.1f,30],\"flags\":\"hold\",\"live\":true},{\"id\":%d,\"kind\":\"rect\","
                      "\"box\":[0,0,240,240],\"flags\":\"bg\",\"live\":true}]", t[0].id, (double)t[0].cx, (double)t[0].cy,
                      t[0].r1, (double)t[0].cx, (double)t[0].cy, t[1].id);
    }
    return k;
}
#endif
