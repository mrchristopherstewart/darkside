#include "counter_layout.h"

#include <math.h>
#include <stddef.h>

const int cl_font_px[LPF_COUNT] = { 253, 206, 190, 172, 151, 127, 118, 98, 76, 70, 56 };

// UX-SPEC 5.2 (adopted table; tools/scripts/ux_geometry.json "classes" holds the same numbers and the test values).
static const cl_geom_t s_geom[CL_LAYOUT_COUNT][CL_COUNT] = {
    [CL_1P] = {
        [CL_D]    = { LPF_253, 54, 192, { 58, 27, 181, 212 }, 11, 10 },
        [CL_DD]   = { LPF_190, 20, 181, { 23, 57, 215, 182 }, 0, 0 },
        [CL_DDD]  = { LPF_151, 0, 168, { 2, 70, 236, 169 }, 0, 0 },
        [CL_MD]   = { LPF_206, 30, 178, { 38, 44, 201, 195 }, 9, 9 },
        [CL_MDD]  = { LPF_151, 14, 168, { 20, 70, 220, 169 }, 0, 0 },
        [CL_MDDD] = { LPF_127, -2, 160, { 3, 77, 237, 161 }, 0, 0 },
    },
    [CL_2P_LEFT] = {
        [CL_D]    = { LPF_172, 25, 168, { 28, 56, 111, 182 }, 8, 7 },
        [CL_DD]   = { LPF_98, 10, 152, { 11, 88, 111, 152 }, 0, 0 },
        [CL_DDD]  = { LPF_70, 2, 142, { 3, 96, 111, 142 }, 0, 0 },
        [CL_MD]   = { LPF_118, 13, 154, { 18, 77, 111, 163 }, 5, 5 },
        [CL_MDD]  = { LPF_76, 8, 144, { 11, 94, 111, 144 }, 0, 0 },
        [CL_MDDD] = { LPF_56, 4, 138, { 6, 101, 111, 138 }, 0, 0 },
    },
    [CL_2P_RIGHT] = {
        [CL_D]    = { LPF_172, 125, 168, { 128, 56, 211, 182 }, 8, 7 },
        [CL_DD]   = { LPF_98, 127, 152, { 128, 88, 228, 152 }, 0, 0 },
        [CL_DDD]  = { LPF_70, 127, 142, { 128, 96, 236, 142 }, 0, 0 },
        [CL_MD]   = { LPF_118, 123, 154, { 128, 77, 221, 163 }, 5, 5 },
        [CL_MDD]  = { LPF_76, 125, 144, { 128, 94, 228, 144 }, 0, 0 },
        [CL_MDDD] = { LPF_56, 126, 138, { 128, 101, 233, 138 }, 0, 0 },
    },
};

cl_class_t cl_class_of(int life)
{
    int a = life < 0 ? -life : life;
    int digits = a >= 100 ? 3 : a >= 10 ? 2 : 1;
    return (cl_class_t)((life < 0 ? 3 : 0) + digits - 1);
}

const cl_geom_t *cl_geom(cl_layout_t layout, cl_class_t cls)
{
    return &s_geom[layout][cls];
}

const char *cl_class_name(cl_class_t cls)
{
    static const char *const n[CL_COUNT] = { "d", "dd", "ddd", "-d", "-dd", "-ddd" };
    return n[cls];
}

const char *cl_layout_name(cl_layout_t layout)
{
    static const char *const n[CL_LAYOUT_COUNT] = { "1P", "2P", "2P-R" };
    return n[layout];
}

bool cl_underline_box(const cl_geom_t *g, int first_left, int last_right, cl_box_t *out)
{
    if (g->ul_thick == 0) {
        return false;
    }
    out->x = (int16_t)(g->pen_x + first_left);
    out->w = (int16_t)(last_right - first_left);
    out->y = (int16_t)(g->baseline + g->ul_gap);
    out->h = g->ul_thick;
    return true;
}

bool cl_box_inside(const cl_box_t *b, double r)
{
    const double xs[2] = { b->x, b->x + b->w }, ys[2] = { b->y, b->y + b->h };
    for (int i = 0; i < 2; i++) {
        for (int j = 0; j < 2; j++) {
            if (hypot(xs[i] - 120.0, ys[j] - 120.0) > r + 1e-9) {
                return false;
            }
        }
    }
    return true;
}

static int js_round(double v)   // Math.round: halves go up
{
    return (int)floor(v + 0.5);
}

// Above the number (the mockup's chipBox); false if no position fits.
static bool chip_above(bool two, int player, const int16_t *wi, int w, cl_box_t *b)
{
    b->w = (int16_t)w;
    b->h = 24;
    b->y = (int16_t)(wi[1] - 4 - 24);
    double cx = (wi[0] + wi[2] + 1) / 2.0;
    for (int k = 0; k <= 90; k++) {
        double shift = cx < 120 ? k : cx > 120 ? -k : 0;
        b->x = (int16_t)js_round(cx + shift - w / 2.0);
        bool div_ok = !two || (player == 0 ? b->x + w <= 118 : b->x >= 122);
        if (cl_box_inside(b, 112) && div_ok) {
            return true;
        }
        if (cx == 120) {
            break;
        }
    }
    b->x = (int16_t)js_round(cx - w / 2.0);
    return false;
}

cl_box_t cl_chip_box(int players, int player, int life_p1, int life_p2, int nchars, int w22, int w15, bool *small,
                     bool *rail)
{
    bool two = players == 2;
    int life = player ? life_p2 : life_p1;
    cl_layout_t lay = two ? (player ? CL_2P_RIGHT : CL_2P_LEFT) : CL_1P;
    cl_class_t cls = cl_class_of(life);
    const int16_t *wi = s_geom[lay][cls].ink;
    cl_box_t b = { 0, 0, 40, 24 };
    *rail = false;
    *small = false;
    if (!two && cls == CL_D) {
        *rail = true;
        *small = nchars >= 3;
        b.x = 186;
        b.y = 108;
        return b;   // the clamp: always 40 wide
    }
    if (chip_above(two, player, wi, w22 + 16 < 40 ? 40 : w22 + 16, &b)) {
        return b;
    }
    *small = true;
    if (chip_above(two, player, wi, w15 + 16 < 40 ? 40 : w15 + 16, &b)) {
        return b;
    }
    b.y = (int16_t)(wi[1] + 4);   // no room above: an overlay (no total in -999..999 gets here, host test)
    return b;
}

cl_box_t cl_timer_box(int players, int life_p1, int life_p2, int text_w, bool *compact)
{
    int w = text_w + 26;
    cl_box_t b = { 0, 0, (int16_t)w, 18 };
    *compact = false;
    if (players != 2 && cl_class_of(life_p1) == CL_D) {
        *compact = true;
        b.x = 10;
        b.y = 111;
        b.w = 44;
        return b;
    }
    int bottom = s_geom[players == 2 ? CL_2P_LEFT : CL_1P][cl_class_of(life_p1)].ink[3];
    if (players == 2) {
        int r = s_geom[CL_2P_RIGHT][cl_class_of(life_p2)].ink[3];
        bottom = r > bottom ? r : bottom;
    }
    b.x = (int16_t)js_round(120 - w / 2.0);
    b.y = (int16_t)(bottom + 1 + 4);
    return b;
}

cl_box_t cl_battery_box(void)
{
    cl_box_t b = { 100, 219, 40, 10 };
    return b;
}

static double lin(int c8)
{
    double v = c8 / 255.0;
    return v <= 0.03928 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
}

static double lum(uint32_t rgb)
{
    return 0.2126 * lin((rgb >> 16) & 0xFF) + 0.7152 * lin((rgb >> 8) & 0xFF) + 0.0722 * lin(rgb & 0xFF);
}

double cl_contrast(uint32_t a, uint32_t b)
{
    double x = lum(a), y = lum(b);
    return ((x > y ? x : y) + 0.05) / ((x > y ? y : x) + 0.05);
}

uint32_t cl_digit_colour(uint32_t bg)
{
    return cl_contrast(CL_WHITE, bg) >= cl_contrast(CL_INK, bg) ? CL_WHITE : CL_INK;
}

uint32_t cl_blend(uint32_t fg, uint32_t bg, int opa)
{
    uint32_t out = 0;
    for (int s = 0; s <= 16; s += 8) {
        int f = (int)((fg >> s) & 0xFF), k = (int)((bg >> s) & 0xFF);
        out |= (uint32_t)((f * opa + k * (255 - opa) + 127) / 255) << s;
    }
    return out;
}

const cl_swatch_t cl_palette[CL_PALETTE_COUNT] = {
    { "VOID", 0x070A14 }, { "BONE", 0xE8E2D0 }, { "COBALT", 0x1F4BFF }, { "TOXIC", 0x10FF00 },
    { "CRIMSON", 0xD0153A }, { "AMBER", 0xFFB000 }, { "VIOLET", 0xAC00FF }, { "CYAN", 0x00E5FF },
    { "MAGENTA", 0xFF2BD6 }, { "STEEL", 0x3A4556 },
};

int cl_palette_index(uint32_t rgb)
{
    for (int i = 0; i < CL_PALETTE_COUNT; i++) {
        if (cl_palette[i].rgb == (rgb & 0xFFFFFFu)) {
            return i;
        }
    }
    return -1;
}

void cl_chip_note(cl_chip_t *c, int player, int delta, int64_t now_ms)
{
    if (c->on && c->player == player && now_ms - c->last_ms < CL_CHIP_MS) {
        c->sum += delta;
    } else {
        c->on = true;
        c->player = player;
        c->sum = delta;
    }
    c->last_ms = now_ms;
}

int cl_chip_opa(cl_chip_t *c, int64_t now_ms)
{
    if (!c->on) {
        return 0;
    }
    int64_t t = now_ms - c->last_ms;
    if (t < CL_CHIP_MS) {
        return 255;
    }
    if (t < CL_CHIP_MS + CL_CHIP_FADE_MS) {
        return (int)(255 * (CL_CHIP_MS + CL_CHIP_FADE_MS - t) / CL_CHIP_FADE_MS);
    }
    c->on = false;
    return 0;
}

void cl_chip_clear(cl_chip_t *c)
{
    c->on = false;
    c->sum = 0;
}
