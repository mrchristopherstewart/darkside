// Phase 3 host tests (docs/UX-SPEC.md rev 2): the counter geometry and colour rules (counter_layout.c), the menu
// screens' touch targets (dial_geom.c, A7 offline), the chip's burst total, and the Timer steppers' guard (game.c,
// the gate ruling of 2026-10-24 17:20:29).
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "counter_layout.h"
#include "dial_geom.h"
#include "game.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

extern int host_check(int cond, const char *file, int line, const char *fmt, ...);
#define CHECK(cond, ...) host_check((cond) ? 1 : 0, __FILE__, __LINE__, __VA_ARGS__)

static game_t s_g;

static void test_classes(void)
{
    static const struct { int v; cl_class_t c; } t[] = {
        { 0, CL_D }, { 9, CL_D }, { 10, CL_DD }, { 99, CL_DD }, { 100, CL_DDD }, { 999, CL_DDD }, { -1, CL_MD },
        { -9, CL_MD }, { -10, CL_MDD }, { -99, CL_MDD }, { -100, CL_MDDD }, { -999, CL_MDDD } };
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        CHECK(cl_class_of(t[i].v) == t[i].c, "class of %d: %s", t[i].v, cl_class_name(cl_class_of(t[i].v)));
    }
    // UX-SPEC 5.2 / A4: 2P ink keeps 8 px from the divider (P1 x <= 111, P2 x >= 128); fonts as section 6.
    for (int c = 0; c < CL_COUNT; c++) {
        CHECK(cl_geom(CL_2P_LEFT, c)->ink[2] == 111 && cl_geom(CL_2P_RIGHT, c)->ink[0] == 128,
              "2P %s: divider gap", cl_class_name(c));
        CHECK(cl_geom(CL_2P_LEFT, c)->font == cl_geom(CL_2P_RIGHT, c)->font, "2P %s: one font for both halves",
              cl_class_name(c));
    }
    CHECK(cl_font_px[cl_geom(CL_1P, CL_DDD)->font] == 151 && cl_geom(CL_1P, CL_MDD)->font == cl_geom(CL_1P, CL_DDD)->font,
          "1P -dd shares ddd's 151 px font");
    // The underline bars of UX-SPEC 12 item 1.
    static const struct { cl_layout_t l; cl_class_t c; int y0, y1; } ul[] = {
        { CL_1P, CL_D, 203, 212 }, { CL_1P, CL_MD, 187, 195 }, { CL_2P_LEFT, CL_D, 176, 182 }, { CL_2P_LEFT, CL_MD, 159, 163 } };
    for (size_t i = 0; i < 4; i++) {
        cl_box_t b;
        bool ok = cl_underline_box(cl_geom(ul[i].l, ul[i].c), 10, 20, &b);
        CHECK(ok && b.y == ul[i].y0 && b.y + b.h - 1 == ul[i].y1, "%s %s underline rows %d..%d (want %d..%d)",
              cl_layout_name(ul[i].l), cl_class_name(ul[i].c), b.y, b.y + b.h - 1, ul[i].y0, ul[i].y1);
    }
    cl_box_t b;
    CHECK(!cl_underline_box(cl_geom(CL_1P, CL_DD), 0, 10, &b), "1P dd: no underline room");
}

static bool apart(const cl_box_t *b, const int16_t *ink, int gap)   // b at least gap px outside the inclusive box
{
    return b->x + b->w - 1 + gap < ink[0] || b->x > ink[2] + gap || b->y + b->h - 1 + gap < ink[1] || b->y > ink[3] + gap;
}

static bool overlap(const cl_box_t *a, const cl_box_t *b)
{
    return a->x < b->x + b->w && b->x < a->x + a->w && a->y < b->y + b->h && b->y < a->y + a->h;
}

// A6 offline: every class and class pair, every text width the chip and timer can have; Appendix B's boxes.
static void test_secondary(void)
{
    static const int reps[CL_COUNT] = { 8, 88, 888, -8, -88, -888 };
    int bad = 0, cases = 0;
    cl_box_t batt = cl_battery_box();
    for (int players = 1; players <= 2; players++) {
        for (int c1 = 0; c1 < CL_COUNT; c1++) {
            for (int c2 = 0; c2 < (players == 2 ? CL_COUNT : 1); c2++) {
                int l1 = reps[c1], l2 = reps[c2];
                const int16_t *ink1 = cl_geom(players == 2 ? CL_2P_LEFT : CL_1P, c1)->ink;
                const int16_t *ink2 = players == 2 ? cl_geom(CL_2P_RIGHT, c2)->ink : NULL;
                for (int tw = 20; tw <= 56; tw += 2) {        // timer text (SemiBold 15): "5:10" 23 .. "99:59:59" 52
                    bool compact;
                    cl_box_t t = cl_timer_box(players, l1, l2, tw, &compact);
                    for (int p = 0; p < players; p++) {
                        // chip texts (Rajdhani Bold 22 / 15 widths, make_lp_digits metrics): "+1" 19/13, "+12" 30/20,
                        // "+99" 36/24, "+100" 43/29, "-999" 48/32; a margin of +-3 px around each
                        static const int cw[][3] = { { 2, 16, 11 }, { 2, 23, 15 }, { 3, 27, 18 }, { 3, 39, 27 },
                                                     { 4, 40, 26 }, { 4, 51, 35 } };
                        for (size_t k = 0; k < sizeof(cw) / sizeof(cw[0]); k++) {
                            bool rail, small;
                            cl_box_t ch = cl_chip_box(players, p, l1, l2, cw[k][0], cw[k][1], cw[k][2], &small, &rail);
                            cases++;
                            bool ok = apart(&ch, ink1, 4) && (!ink2 || apart(&ch, ink2, 4)) && apart(&t, ink1, 4) &&
                                      (!ink2 || apart(&t, ink2, 4)) && apart(&batt, ink1, 4) &&
                                      (!ink2 || apart(&batt, ink2, 4)) && cl_box_inside(&ch, 112) &&
                                      cl_box_inside(&t, 112) && cl_box_inside(&batt, 112) && !overlap(&ch, &t) &&
                                      !overlap(&ch, &batt) && !overlap(&t, &batt) &&
                                      (players == 1 || (p == 0 ? ch.x + ch.w <= 118 : ch.x >= 122));
                            if (!ok && bad++ < 5) {
                                printf("  A6: %dP %s/%s P%d chip %d,%d %dx%d timer %d,%d %dx%d\n", players,
                                       cl_class_name(c1), cl_class_name(c2), p + 1, ch.x, ch.y, ch.w, ch.h, t.x, t.y,
                                       t.w, t.h);
                            }
                        }
                    }
                }
            }
        }
    }
    CHECK(bad == 0, "A6 offline: chip, timer pill and battery plate >= 4 px outside every worst-case ink box, inside "
          "r <= 112, not overlapping each other: %d of %d cases fail", bad, cases);
    // Appendix B: chip "+12" (w 47: text 31) and timer "59:59" (w 64: text 38).
    static const struct { int players, p, l1, l2, x, y, w; } chips[] = {
        { 1, 0, 8, 0, 186, 108, 40 }, { 1, 0, 30, 0, 96, 29, 47 }, { 1, 0, 444, 0, 96, 42, 47 },
        { 1, 0, -8, 0, 97, 16, 47 }, { 1, 0, -44, 0, 97, 42, 47 }, { 1, 0, -444, 0, 97, 49, 47 },
        { 2, 0, 8, 8, 57, 28, 47 }, { 2, 1, 8, 8, 136, 28, 47 }, { 2, 0, 88, 88, 38, 60, 47 }, { 2, 1, 88, 88, 155, 60, 47 },
        { 2, 0, 888, 888, 34, 68, 47 }, { 2, 1, 888, 888, 159, 68, 47 }, { 2, 0, -8, -8, 42, 49, 47 },
        { 2, 1, -8, -8, 152, 49, 47 }, { 2, 0, -88, -88, 38, 66, 47 }, { 2, 1, -88, -88, 155, 66, 47 },
        { 2, 0, -888, -888, 36, 73, 47 }, { 2, 1, -888, -888, 158, 73, 47 } };
    for (size_t i = 0; i < sizeof(chips) / sizeof(chips[0]); i++) {
        bool rail, small;
        cl_box_t b = cl_chip_box(chips[i].players, chips[i].p, chips[i].l1, chips[i].l2, 3, 31, 21, &small, &rail);
        CHECK(b.x == chips[i].x && b.y == chips[i].y && b.w == chips[i].w && b.h == 24,
              "Appendix B chip %dP P%d (%d, %d): %d,%d %dx%d (want %d,%d %dx24)", chips[i].players, chips[i].p + 1,
              chips[i].l1, chips[i].l2, b.x, b.y, b.w, b.h, chips[i].x, chips[i].y, chips[i].w);
    }
    static const struct { int players, l1, l2, x, y, w; } timers[] = {
        { 1, 8, 0, 10, 111, 44 }, { 1, 30, 0, 88, 187, 64 }, { 1, 444, 0, 88, 174, 64 }, { 1, -8, 0, 88, 200, 64 },
        { 1, -44, 0, 88, 174, 64 }, { 1, -444, 0, 88, 166, 64 }, { 2, 8, 8, 88, 187, 64 }, { 2, 88, 88, 88, 157, 64 },
        { 2, 888, 888, 88, 147, 64 }, { 2, -8, -8, 88, 168, 64 }, { 2, -88, -88, 88, 149, 64 },
        { 2, -888, -888, 88, 143, 64 } };
    for (size_t i = 0; i < sizeof(timers) / sizeof(timers[0]); i++) {
        bool compact;
        cl_box_t b = cl_timer_box(timers[i].players, timers[i].l1, timers[i].l2, 38, &compact);
        CHECK(b.x == timers[i].x && b.y == timers[i].y && b.w == timers[i].w && b.h == 18,
              "Appendix B timer %dP (%d, %d): %d,%d %dx%d (want %d,%d %dx18)", timers[i].players, timers[i].l1,
              timers[i].l2, b.x, b.y, b.w, b.h, timers[i].x, timers[i].y, timers[i].w);
    }
    CHECK(batt.x == 100 && batt.y == 219 && batt.w == 40 && batt.h == 10, "battery plate 100,219 40x10");
}

// A14 and carry-forward 29: digit colours and the battery plate's contrast, from the shipped tables.
static void test_colours(void)
{
    static const struct { uint32_t rgb; uint32_t digit; double ratio; } want[CL_PALETTE_COUNT] = {
        { 0x070A14, CL_WHITE, 19.8 }, { 0xE8E2D0, CL_INK, 15.3 }, { 0x1F4BFF, CL_WHITE, 6.0 }, { 0x10FF00, CL_INK, 14.4 },
        { 0xD0153A, CL_WHITE, 5.5 }, { 0xFFB000, CL_INK, 10.8 }, { 0xAC00FF, CL_WHITE, 5.0 }, { 0x00E5FF, CL_INK, 12.9 },
        { 0xFF2BD6, CL_INK, 6.2 }, { 0x3A4556, CL_WHITE, 9.7 } };
    double worst = 99;
    for (int i = 0; i < CL_PALETTE_COUNT; i++) {
        uint32_t d = cl_digit_colour(cl_palette[i].rgb);
        double r = cl_contrast(d, cl_palette[i].rgb);
        CHECK(cl_palette[i].rgb == want[i].rgb && d == want[i].digit && fabs(r - want[i].ratio) < 0.06 && r >= 3.0,
              "%s #%06X: digits #%06X at %.2f:1 (spec %.1f)", cl_palette[i].name, (unsigned)cl_palette[i].rgb,
              (unsigned)d, r, want[i].ratio);
        // The battery segments over the 88 % void plate blended over this colour (UX-SPEC 7.3). 225 is TH_PLATE_OPA
        // (ui/ui_theme.h, which needs the real lvgl.h, so it is not included here).
        uint32_t plate = cl_blend(0x05070D, cl_palette[i].rgb, 225);
        static const uint32_t seg[3] = { 0x39FF88, 0xFFC400, 0xFF3B5C };
        for (int k = 0; k < 3; k++) {
            double c = cl_contrast(seg[k], plate);
            worst = c < worst ? c : worst;
            CHECK(c >= 3.0, "battery segment #%06X on the plate over %s: %.2f:1", (unsigned)seg[k], cl_palette[i].name, c);
        }
    }
    CHECK(worst >= 4.55 && worst < 4.7, "worst battery contrast %.2f:1 (spec: red over BONE, 4.6)", worst);
    CHECK(cl_contrast(CL_WHITE, 0x10FF00) < 1.5 && cl_digit_colour(0x10FF00) == CL_INK, "#10FF00: white would be %.1f:1",
          cl_contrast(CL_WHITE, 0x10FF00));
    CHECK(cl_palette_index(0xAC00FF) == 6 && cl_palette_index(0x10FF00) == 3 && cl_palette_index(0x123456) == -1,
          "palette lookup: the owner's VIOLET and TOXIC; a custom colour is -1");
}

static void test_chip(void)
{
    cl_chip_t c;
    memset(&c, 0, sizeof(c));
    cl_chip_note(&c, 0, 1, 1000);
    cl_chip_note(&c, 0, 1, 1500);
    cl_chip_note(&c, 0, 1, 2600);   // 1.1 s after the last: still the same burst
    CHECK(c.on && c.player == 0 && c.sum == 3 && cl_chip_opa(&c, 2700) == 255, "burst: +1 +1 +1 -> +3");
    CHECK(cl_chip_opa(&c, 3800) == 255 && cl_chip_opa(&c, 3875) > 0 && cl_chip_opa(&c, 3875) < 255,
          "shown 1.2 s after the last change, then fading");
    CHECK(cl_chip_opa(&c, 3950) == 0 && !c.on, "gone 150 ms later");
    cl_chip_note(&c, 0, -5, 5000);
    cl_chip_note(&c, 1, 1, 5100);   // the other player: a new chip
    CHECK(c.player == 1 && c.sum == 1, "another player's change starts a new chip");
    cl_chip_note(&c, 1, 1, 6400);   // 1.3 s later: fading, so a new burst
    CHECK(c.sum == 1, "a change during the fade starts a new burst");
    cl_chip_clear(&c);
    CHECK(!c.on && cl_chip_opa(&c, 6500) == 0, "reset clears the chip");
}

static bool all_on(int id, void *ctx)
{
    (void)id;
    (void)ctx;
    return true;
}

// A7 offline (UX-SPEC 11.2): cores inside r <= 100, five taps per core land on their target, no overlaps.
static void test_targets(void)
{
    for (int s = 0; s < DS_COUNT; s++) {
        const hit_t *t;
        int n = dial_targets((dial_screen_t)s, &t);
        int bad_core = 0, bad_tap = 0, cores = 0;
        for (int i = 0; i < n; i++) {
            double x, y;
            if (!dial_core(&t[i], &x, &y)) {
                continue;
            }
            cores++;
            if (hypot(x - 120.0, y - 120.0) + 30.0 > 100.0 + 1e-3) {
                bad_core++;
            }
            static const int off[5][2] = { { 0, 0 }, { 29, 0 }, { -29, 0 }, { 0, 29 }, { 0, -29 } };
            for (int k = 0; k < 5; k++) {
                // the tap's pixel index: the point x + dx sits at pixel centre (px + 0.5)
                int px = (int)floor(x + off[k][0]), py = (int)floor(y + off[k][1]);
                int hit = dial_target_at(t, n, px, py, all_on, NULL);
                if (hit != i) {
                    bad_tap++;
                    printf("  %s target %d: tap %d,%d hit index %d\n", dial_screen_name(s), t[i].id, px, py, hit);
                }
            }
        }
        int both = 0;
        for (int py = 0; py < 240; py++) {
            for (int px = 0; px < 240; px++) {
                int k = 0;
                for (int i = 0; i < n; i++) {
                    k += !(t[i].flags & HIT_F_BG) && dial_hit(&t[i], px, py);
                }
                both += k > 1;
            }
        }
        CHECK(n > 0 && bad_core == 0 && bad_tap == 0 && both == 0, "A7 %s%s: %d targets, %d cores inside r <= 100 "
              "(%d outside), 5 taps each on target (%d misses), %d pixels in two foreground regions", dial_screen_name(s),
              s == DS_COLOURS_2P ? " 2P" : s == DS_COLOURS_1P ? " 1P" : "", n, cores, bad_core, bad_tap, both);
        for (int i = 0; i < n; i++) {
            if (t[i].id == DIAL_CENTRE) {
                CHECK(t[i].kind == HIT_DISC && t[i].r1 == 40 && t[i].cx == 120.0f && t[i].cy == 120.0f,
                      "%s: centre hit r < 40", dial_screen_name(s));
            }
        }
    }
    // Brightness (UX-SPEC 10.7, A19): taps at r 49..55 on the -1 side are -1, never DONE; r 39 is DONE.
    const hit_t *t;
    int n = dial_targets(DS_BRIGHTNESS, &t);
    for (int r = 41; r <= 55; r++) {
        int px = (int)floor(120.0 - r * sin(30.0 * M_PI / 180.0)), py = (int)floor(120.0 + r * cos(30.0 * M_PI / 180.0));
        int i = dial_target_at(t, n, px, py, all_on, NULL);
        CHECK(i >= 0 && t[i].id == BR_MINUS, "brightness: a tap at r %d on the -1 side (%d,%d) is -1", r, px, py);
    }
    int i = dial_target_at(t, n, 120, 120 + 38, all_on, NULL);
    CHECK(i >= 0 && t[i].id == DIAL_CENTRE, "brightness: r 38 is DONE");
    i = dial_target_at(t, n, 120, 120 - 80, all_on, NULL);
    CHECK(i >= 0 && t[i].id == BR_ARC, "brightness: the top of the band is the arc");
    CHECK(dial_brightness_from_angle(240) == 5 && dial_brightness_from_angle(120) == 100 &&
          dial_brightness_from_angle(0) == 53 && dial_brightness_from_angle(170) == 100 &&
          dial_brightness_from_angle(200) == 5, "arc: 240 deg 5 %%, 0 deg 53 %% (52.5 rounds up), 120 deg 100 %%; the gap clamps to the "
          "nearer end (%d %d %d %d %d)", dial_brightness_from_angle(240), dial_brightness_from_angle(120),
          dial_brightness_from_angle(0), dial_brightness_from_angle(170), dial_brightness_from_angle(200));
    int mono = 1;
    for (int v = 5; v <= 100; v++) {
        mono &= dial_brightness_from_angle(dial_angle_from_brightness(v)) == v;
    }
    CHECK(mono, "arc: every 1 %% step 5..100 round-trips through its angle");
    // Confirm: the hold disc r < 60 at (120, 136); everything else is the background.
    n = dial_targets(DS_CONFIRM, &t);
    i = dial_target_at(t, n, 120, 136, all_on, NULL);
    int j = dial_target_at(t, n, 120, 20, all_on, NULL);
    CHECK(i >= 0 && t[i].id == CONF_HOLD && j >= 0 && t[j].id == CONF_CANCEL, "confirm: 120,136 holds; 120,20 cancels");
}

// The Timer steppers (UX-SPEC 10.4 and the ruling): only OFF or READY; OFF steps turn the timer on.
static void test_timer_steps(void)
{
    game_defaults(&s_g);   // off, 5:10
    CHECK(game_timer_steppable(&s_g) && game_timer_step(&s_g, 1) && s_g.timer.state == GAME_TIMER_PAUSED &&
          s_g.timer.duration_s == 370 && s_g.timer.remaining_s == 370, "OFF +1 min: READY at 6:10 (seconds kept)");
    CHECK(game_timer_step(&s_g, -5) && s_g.timer.duration_s == 70 && game_timer_step(&s_g, -1) &&
          s_g.timer.duration_s == 60 && game_timer_step(&s_g, -1) && s_g.timer.duration_s == 60,
          "READY -5, -1, -1: 1:10, 1:00, clamped at 1 min");
    s_g.timer.duration_s = GAME_TIMER_MAX_S - 30;
    s_g.timer.remaining_s = s_g.timer.duration_s;
    CHECK(game_timer_step(&s_g, 5) && s_g.timer.duration_s == GAME_TIMER_MAX_S, "clamped at 99:59:59");
    game_timer_set_duration(&s_g, 300);
    game_timer_toggle(&s_g);
    CHECK(!game_timer_steppable(&s_g) && !game_timer_step(&s_g, 1) && s_g.timer.duration_s == 300 &&
          s_g.timer.state == GAME_TIMER_RUNNING, "RUNNING: steps refused");
    game_advance(&s_g, 3000);
    game_timer_toggle(&s_g);
    CHECK(s_g.timer.state == GAME_TIMER_PAUSED && s_g.timer.remaining_s == 297 && !game_timer_step(&s_g, 1) &&
          s_g.timer.remaining_s == 297, "PAUSED part-way: steps refused, the time left kept");
    game_timer_reset(&s_g);
    CHECK(game_timer_step(&s_g, 1) && s_g.timer.duration_s == 360, "after RESET (READY): steps work again");
    game_timer_enable(&s_g, false);
    s_g.timer.remaining_s = 100;   // an imported OFF timer whose remaining is below its duration (the ruling)
    CHECK(game_timer_step(&s_g, 1) && s_g.timer.remaining_s == s_g.timer.duration_s && s_g.timer.duration_s == 420 &&
          s_g.timer.state == GAME_TIMER_PAUSED, "OFF with remaining < duration: allowed, remaining = duration");
}

void test_phase3_all(void)
{
    test_classes();
    test_secondary();
    test_colours();
    test_chip();
    test_targets();
    test_timer_steps();
}
