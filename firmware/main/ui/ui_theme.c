#include "ui_theme.h"

#include <math.h>
#include <string.h>
#include "ui_icons.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

lv_color_t th_c(uint32_t rgb)
{
    return lv_color_hex(rgb);
}

void th_pt(double r, double a, int *x, int *y)
{
    double t = a * M_PI / 180.0;
    *x = (int)floor(120.0 + r * sin(t) + 0.5);
    *y = (int)floor(120.0 - r * cos(t) + 0.5);
}

int th_text_width(const lv_font_t *f, int letter_space, const char *txt)
{
    return lv_txt_get_width(txt, (uint32_t)strlen(txt), f, (lv_coord_t)letter_space, LV_TEXT_FLAG_NONE);
}

void th_text(lv_draw_ctx_t *ctx, const lv_font_t *f, uint32_t rgb, lv_opa_t opa, int x, int baseline, int align,
             int letter_space, const char *txt)
{
    if (txt == NULL || txt[0] == '\0') {
        return;
    }
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font = f;
    d.color = th_c(rgb);
    d.opa = opa;
    d.letter_space = (lv_coord_t)letter_space;
    d.flag = LV_TEXT_FLAG_EXPAND;
    int w = th_text_width(f, letter_space, txt);
    lv_area_t a;
    a.x1 = (lv_coord_t)(align < 0 ? x : align > 0 ? x - w : x - w / 2);
    a.x2 = (lv_coord_t)(a.x1 + w + 1);
    a.y1 = (lv_coord_t)(baseline - (f->line_height - f->base_line));
    a.y2 = (lv_coord_t)(a.y1 + f->line_height - 1);
    lv_draw_label(ctx, &d, &a, txt, NULL);
}

static const char *const s_sym[IC_COUNT] = {
    [IC_BACK] = LV_SYMBOL_LEFT, [IC_CLOSE] = LV_SYMBOL_CLOSE, [IC_PLAY] = LV_SYMBOL_PLAY,
    [IC_PAUSE] = LV_SYMBOL_PAUSE, [IC_OK] = LV_SYMBOL_OK, [IC_SWAP] = LV_SYMBOL_SHUFFLE, [IC_LIST] = LV_SYMBOL_LIST,
    [IC_RESET] = LV_SYMBOL_REFRESH, [IC_GEAR] = LV_SYMBOL_SETTINGS, [IC_PALETTE] = LV_SYMBOL_TINT,
    [IC_BATTERY] = LV_SYMBOL_BATTERY_3, [IC_CHARGE] = LV_SYMBOL_CHARGE, [IC_POWER] = LV_SYMBOL_POWER,
    [IC_WIFI] = LV_SYMBOL_WIFI, [IC_UPLOAD] = LV_SYMBOL_UPLOAD, [IC_LEFT] = LV_SYMBOL_LEFT,
    [IC_RIGHT] = LV_SYMBOL_RIGHT,
};

static const lv_img_dsc_t *icon_img(th_icon_t ic)
{
    switch (ic) {
    case IC_MENU:  return &ui_icon_menu;
    case IC_HEART: return &ui_icon_heart;
    case IC_COIN:  return &ui_icon_coin;
    case IC_UNDO:  return &ui_icon_undo;
    case IC_SUN:   return &ui_icon_sun;
    case IC_MOON:  return &ui_icon_moon;
    case IC_CHIP:  return &ui_icon_chip;
    case IC_TIMER: return &ui_icon_timer;
    default:       return NULL;
    }
}

void th_icon(lv_draw_ctx_t *ctx, th_icon_t ic, int cx, int cy, uint32_t rgb, lv_opa_t opa)
{
    if (ic == IC_NONE || ic >= IC_COUNT) {
        return;
    }
    const lv_img_dsc_t *img = icon_img(ic);
    if (img) {
        lv_draw_img_dsc_t d;
        lv_draw_img_dsc_init(&d);
        d.recolor = th_c(rgb);   // alpha-only images take this colour
        d.opa = opa;
        lv_area_t a = { (lv_coord_t)(cx - 12), (lv_coord_t)(cy - 12), (lv_coord_t)(cx + 11), (lv_coord_t)(cy + 11) };
        lv_draw_img(ctx, &d, &a, img);
        return;
    }
    const lv_font_t *f = TH_ICONS;
    th_text(ctx, f, rgb, opa, cx, cy + (f->line_height / 2 - f->base_line) + 1, 0, 0, s_sym[ic]);
}

void th_arc(lv_draw_ctx_t *ctx, int r, int width, int a0, int a1, uint32_t rgb, lv_opa_t opa, bool rounded)
{
    th_arc_at(ctx, 120, 120, r, width, a0, a1, rgb, opa, rounded);
}

void th_arc_at(lv_draw_ctx_t *ctx, int cx, int cy, int r, int width, int a0, int a1, uint32_t rgb, lv_opa_t opa,
               bool rounded)
{
    lv_draw_arc_dsc_t d;
    lv_draw_arc_dsc_init(&d);
    d.color = th_c(rgb);
    d.width = (lv_coord_t)width;
    d.opa = opa;
    d.rounded = rounded ? 1 : 0;
    lv_point_t c = { (lv_coord_t)cx, (lv_coord_t)cy };
    // LVGL counts from 3 o'clock, clockwise: compass a is LVGL a - 90.
    uint16_t s = (uint16_t)(((a0 + 270) % 360 + 360) % 360), e = (uint16_t)(((a1 + 270) % 360 + 360) % 360);
    if (a1 - a0 >= 360) {
        s = 0;
        e = 360;
    }
    lv_draw_arc(ctx, &d, &c, (uint16_t)r, s, e);
}

void th_rect(lv_draw_ctx_t *ctx, int x, int y, int w, int h, int radius, uint32_t fill, lv_opa_t fill_opa,
             uint32_t border, int bw, lv_opa_t border_opa)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = (lv_coord_t)radius;
    d.bg_color = th_c(fill);
    d.bg_opa = fill_opa;
    d.border_color = th_c(border);
    d.border_width = (lv_coord_t)bw;
    d.border_opa = bw ? border_opa : LV_OPA_TRANSP;
    lv_area_t a = { (lv_coord_t)x, (lv_coord_t)y, (lv_coord_t)(x + w - 1), (lv_coord_t)(y + h - 1) };
    lv_draw_rect(ctx, &d, &a);
}

void th_disc(lv_draw_ctx_t *ctx, int cx, int cy, int r, uint32_t fill, lv_opa_t fill_opa, uint32_t border, int bw,
             lv_opa_t border_opa)
{
    th_rect(ctx, cx - r, cy - r, 2 * r, 2 * r, LV_RADIUS_CIRCLE, fill, fill_opa, border, bw, border_opa);
}

void th_dial_rim(lv_draw_ctx_t *ctx)
{
    th_arc(ctx, 118, 1, 0, 360, TH_CYAN, 89, false);
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = th_c(TH_CYAN);
    d.opa = 128;
    d.width = 1;
    for (int a = 0; a < 360; a += 30) {
        int x0, y0, x1, y1;
        th_pt(114, a, &x0, &y0);
        th_pt(118, a, &x1, &y1);
        lv_point_t p0 = { (lv_coord_t)x0, (lv_coord_t)y0 }, p1 = { (lv_coord_t)x1, (lv_coord_t)y1 };
        lv_draw_line(ctx, &d, &p0, &p1);
    }
}

void th_wedge(lv_draw_ctx_t *ctx, int a, uint32_t accent, bool pressed, bool dim)
{
    lv_opa_t k = dim ? TH_DIM_OPA : LV_OPA_COVER;
    // 4 px gaps: 2 degrees each side at the wedge's mid radius (78).
    if (pressed) {
        th_arc(ctx, 112, 68, a - 28, a + 28, TH_MAGENTA, TH_PRESS_OPA, false);
    } else {
        th_arc(ctx, 112, 68, a - 28, a + 28, TH_PANEL, k, false);
    }
    th_arc(ctx, 112, 3, a - 27, a + 27, pressed ? TH_MAGENTA : accent, dim ? TH_DIM_OPA : 230, false);
}

void th_sector_area(int a0, int a1, int r0, int r1, lv_area_t *out)
{
    int span = ((a1 - a0) % 360 + 360) % 360;
    if (span == 0) {
        span = 360;
    }
    int x0 = 240, y0 = 240, x1 = 0, y1 = 0;
    for (int s = 0;; s += 5) {
        if (s > span) {
            s = span;
        }
        const int rs[2] = { r0, r1 };
        for (int k = 0; k < 2; k++) {
            int x, y;
            th_pt(rs[k], a0 + s, &x, &y);
            x0 = x < x0 ? x : x0;
            y0 = y < y0 ? y : y0;
            x1 = x > x1 ? x : x1;
            y1 = y > y1 ? y : y1;
        }
        if (s == span) {
            break;
        }
    }
    out->x1 = (lv_coord_t)(x0 - 3 < 0 ? 0 : x0 - 3);
    out->y1 = (lv_coord_t)(y0 - 3 < 0 ? 0 : y0 - 3);
    out->x2 = (lv_coord_t)(x1 + 3 > 239 ? 239 : x1 + 3);
    out->y2 = (lv_coord_t)(y1 + 3 > 239 ? 239 : y1 + 3);
}
