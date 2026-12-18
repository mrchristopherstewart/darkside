// Phase 3 theme (docs/UX-SPEC.md rev 2, section 4): colour tokens, the type scale, icons, and the drawing helpers
// the dial screens use in their LV_EVENT_DRAW_MAIN callbacks. Angles are compass degrees (0 at 12 o'clock,
// clockwise); the glass centre is (120, 120).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "fonts/lp_fonts.h"
#include "lvgl.h"

// Colour tokens (UX-SPEC 4.1), 0xRRGGBB.
#define TH_VOID    0x05070Du
#define TH_PANEL   0x0B1222u
#define TH_LINE    0x1B2A44u
#define TH_CYAN    0x00E5FFu
#define TH_MAGENTA 0xFF2BD6u
#define TH_AMBER   0xFFC400u
#define TH_RED     0xFF3B5Cu
#define TH_LIME    0x39FF88u
#define TH_TEXT    0xE6F7FFu
#define TH_DIM     0x7E9BB5u
#define TH_INK     0x070A14u
#define TH_PLATE_OPA 225                 // the dark glass plate: void at 88 % (R2: its small text 4.5:1 over white)
#define TH_DIM_OPA   97                  // Phase 4/5 previews and locked controls: 38 %
#define TH_PRESS_OPA 89                  // pressed: a magenta fill at 35 %

// The type scale (UX-SPEC 4.2): micro 12, label 15, chip/step 22, value 34; icons from Montserrat 14 (fallback).
#define TH_MICRO   (&lp_rajdhani_sb_12)
#define TH_LABEL   (&lp_rajdhani_sb_15)
#define TH_LABEL_B (&lp_rajdhani_b_15)
#define TH_STEP    (&lp_rajdhani_b_22)
#define TH_VALUE   (&lp_rajdhani_b_34)
#define TH_ICONS   (&lv_font_montserrat_14)

#define TH_MINUS "\xE2\x88\x92"          // U+2212, the true minus (chips, steppers, history)

// Icons: LV_SYMBOL_* glyphs, or the generated 24 x 24 stroke images (ui_icons.c) where LVGL has none.
typedef enum {
    IC_NONE, IC_BACK, IC_CLOSE, IC_PLAY, IC_PAUSE, IC_OK, IC_SWAP, IC_LIST, IC_RESET, IC_GEAR, IC_PALETTE,
    IC_BATTERY, IC_CHARGE, IC_POWER, IC_WIFI, IC_UPLOAD, IC_LEFT, IC_RIGHT,
    IC_MENU, IC_HEART, IC_COIN, IC_UNDO, IC_SUN, IC_MOON, IC_CHIP, IC_TIMER, IC_COUNT
} th_icon_t;

lv_color_t th_c(uint32_t rgb);
// Polar point at radius r, compass angle a, from (120, 120).
void th_pt(double r, double a, int *x, int *y);
// Text with its baseline at y; align: -1 left edge at x, 0 centred on x, 1 right edge at x.
void th_text(lv_draw_ctx_t *ctx, const lv_font_t *f, uint32_t rgb, lv_opa_t opa, int x, int baseline, int align,
             int letter_space, const char *txt);
int th_text_width(const lv_font_t *f, int letter_space, const char *txt);
void th_icon(lv_draw_ctx_t *ctx, th_icon_t ic, int cx, int cy, uint32_t rgb, lv_opa_t opa);
// An arc band between radius r - width and r over compass a0 -> a1 (clockwise), around (120, 120) or (cx, cy): the
// same centre as th_disc(cx, cy, ...), i.e. (cx - 0.5, cy - 0.5) in pixel centres.
void th_arc(lv_draw_ctx_t *ctx, int r, int width, int a0, int a1, uint32_t rgb, lv_opa_t opa, bool rounded);
void th_arc_at(lv_draw_ctx_t *ctx, int cx, int cy, int r, int width, int a0, int a1, uint32_t rgb, lv_opa_t opa,
               bool rounded);
void th_disc(lv_draw_ctx_t *ctx, int cx, int cy, int r, uint32_t fill, lv_opa_t fill_opa, uint32_t border, int bw,
             lv_opa_t border_opa);
void th_rect(lv_draw_ctx_t *ctx, int x, int y, int w, int h, int radius, uint32_t fill, lv_opa_t fill_opa,
             uint32_t border, int bw, lv_opa_t border_opa);
// The dial rim of every menu screen (UX-SPEC 4.3): a 1 px ring at r 117.5 (35 %) and 12 ticks at r 114..118.
void th_dial_rim(lv_draw_ctx_t *ctx);
// One dial wedge (UX-SPEC 11.1): an annulus r 44..112 over +-30 degrees (4 px gaps), a 3 px edge arc at r 110.5.
void th_wedge(lv_draw_ctx_t *ctx, int a, uint32_t accent, bool pressed, bool dim);
// The screen area a sector covers (for partial invalidation).
void th_sector_area(int a0, int a1, int r0, int r1, lv_area_t *out);
