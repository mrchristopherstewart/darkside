// The counter's geometry and colour rules (docs/UX-SPEC.md rev 2, sections 4.1, 5.2 and 7.3). PURE C (no LVGL),
// host-tested; ui_counter.c draws what these functions say. Coordinates are pixel indices 0..239; boxes are
// {x, y, w, h} with x..x+w-1 the pixels covered.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// The six value classes (UX-SPEC 5.1) and the three layouts.
typedef enum { CL_D, CL_DD, CL_DDD, CL_MD, CL_MDD, CL_MDDD, CL_COUNT } cl_class_t;
typedef enum { CL_1P, CL_2P_LEFT, CL_2P_RIGHT, CL_LAYOUT_COUNT } cl_layout_t;

// The 11 lp_digits sizes (UX-SPEC 6), in this order; ui_counter.c maps each to its lv_font_t.
typedef enum { LPF_253, LPF_206, LPF_190, LPF_172, LPF_151, LPF_127, LPF_118, LPF_98, LPF_76, LPF_70, LPF_56,
               LPF_COUNT } cl_font_t;
extern const int cl_font_px[LPF_COUNT];

typedef struct {
    cl_font_t font;
    int16_t pen_x, baseline;        // the label's glyph origin (UX-SPEC 5.2 "Pen x, baseline")
    int16_t ink[4];                 // worst-case ink box, inclusive: x0, y0, x1, y1
    uint8_t ul_gap, ul_thick;       // 6/9 underline below the baseline (0, 0: the class has none)
} cl_geom_t;

typedef struct {
    int16_t x, y, w, h;
} cl_box_t;

cl_class_t cl_class_of(int life);                                 // 0..9 d, 10..99 dd, ... -100..-999 -ddd
const cl_geom_t *cl_geom(cl_layout_t layout, cl_class_t cls);
const char *cl_class_name(cl_class_t cls);                         // "d", "dd", "ddd", "-d", "-dd", "-ddd"
const char *cl_layout_name(cl_layout_t layout);                    // "1P", "2P", "2P-R" (as ux_geometry.json)

// The 6/9 underline bar from the drawn glyph boxes (UX-SPEC 5.2): x from the first glyph's box left to the last
// glyph's box right, rows baseline + gap .. baseline + gap + thick - 1. first_left / last_right are the pen
// offsets of those box edges from pen_x. Returns false if the class has no bar room.
bool cl_underline_box(const cl_geom_t *g, int first_left, int last_right, cl_box_t *out);

// Secondary elements (UX-SPEC 7.3, Appendix B; the mockup's placement code ported). Text widths are in px.
// Delta chip: 24 high, width text + 16 (at least 40), text in Rajdhani Bold 22 (w22). 1P class d: the right rail,
// always 40 wide, with Bold 15 (w15) for 3 or more characters (UX-SPEC 7.3 clamp). Otherwise above the number,
// centred on its worst ink, moved toward the centre until the corners are inside r <= 112 (and, in 2P, it stays on
// its own side of x 118/122). A total too wide to fit there in Bold 22 (a 3- or 4-character burst over a 2P single
// digit) uses Bold 15, as the rail does. *small: draw the text in Bold 15. *rail: the 1P right rail.
cl_box_t cl_chip_box(int players, int player, int life_p1, int life_p2, int nchars, int w22, int w15, bool *small,
                     bool *rail);
// Timer pill: 18 high, width text + 26. 1P class d: the left rail, compact (*compact = true: "48m" / "42s"),
// 10..53 x 111..128. Otherwise centred at x 120, top = the lower worst-ink bottom + 5.
cl_box_t cl_timer_box(int players, int life_p1, int life_p2, int text_w, bool *compact);
// Battery plate: fixed, 100..139 x 219..228.
cl_box_t cl_battery_box(void);
// True if all four corners are within r of the glass centre (120, 120 in the mockup's units).
bool cl_box_inside(const cl_box_t *b, double r);

// Colours (UX-SPEC 4.1). The digit colour is white or ink, whichever has the higher WCAG contrast on the background.
#define CL_WHITE 0xFFFFFFu
#define CL_INK   0x070A14u
uint32_t cl_digit_colour(uint32_t bg_rgb);
double cl_contrast(uint32_t a_rgb, uint32_t b_rgb);               // WCAG 2 contrast ratio
uint32_t cl_blend(uint32_t fg_rgb, uint32_t bg_rgb, int opa);       // fg over bg at opa/255
#define CL_PALETTE_COUNT 10
typedef struct {
    const char *name;
    uint32_t rgb;
} cl_swatch_t;
extern const cl_swatch_t cl_palette[CL_PALETTE_COUNT];
int cl_palette_index(uint32_t rgb);                                // -1 if not in the palette ("CUSTOM")

// The delta chip's burst total (UX-SPEC 7.3): changes to the same player while the chip shows (and isn't fading)
// add up; the chip stays CL_CHIP_MS after the last change, then fades over CL_CHIP_FADE_MS.
#define CL_CHIP_MS      1200
#define CL_CHIP_FADE_MS 150
typedef struct {
    bool on;
    int player;
    int sum;
    int64_t last_ms;
} cl_chip_t;
void cl_chip_note(cl_chip_t *c, int player, int delta, int64_t now_ms);
// 255 while shown, falling to 0 over the fade; 0 = hidden (and c->on cleared).
int cl_chip_opa(cl_chip_t *c, int64_t now_ms);
void cl_chip_clear(cl_chip_t *c);
