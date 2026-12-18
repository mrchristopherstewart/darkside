// The DARKSIDE rename: the boot splash (ui_splash.c), in the dev and the release build alike. Included by sim_main.c
// after sim_r4.inc. The simulator boots as a warm boot (sim_main.c never calls ui_splash_request), so its ui_start
// made no splash; the check first shows that, then asks for it and makes it as ui_start does on a cold boot. It
// checks: the frame is the picture on black (tools\scripts\check_splash.py, run by run_sim.ps1, compares the dump
// "r5-splash" with firmware\assets\splash240.png pixel by pixel); its ink is centred across and inside the round
// glass; the long press's cue, shown during it, is drawn over it; taps during it, and a press still down when it ends,
// reach nothing beneath; it goes after 1200 ms, not before, and the screen beneath (the counter) is then shown as it
// was. Check names start "R5 ".
#include "ui_poweroff.h"
#include "ui_splash_img.h"

static uint8_t s_r5_before[sizeof(s_fb)];
static uint16_t s_r5_want[240][240];   // the splash frame: black, and the runs through the palette

static int r5_off(void)   // pixels of the frame that are not the splash's
{
    int off = 0;
    for (int y = 0; y < 240; y++) {
        for (int x = 0; x < 240; x++) {
            off += px(x, y) != s_r5_want[y][x];
        }
    }
    return off;
}

static void r5_tests(void)
{
    ui_show_screen("counter");
    run_ms(1600);   // the chip and anything else time-bound settles
    frame();
    memcpy(s_r5_before, s_fb, sizeof(s_fb));
    lv_obj_t *top = lv_layer_top();
    uint32_t n0 = lv_obj_get_child_cnt(top);
    ui_splash_create();   // not asked for: a warm boot
    check(lv_obj_get_child_cnt(top) == n0, "R5 warm boot: no splash unless ui_splash_request came first (top layer %lu "
          "-> %lu objects)", (unsigned long)n0, (unsigned long)lv_obj_get_child_cnt(top));
    ui_splash_request();
    ui_splash_create();   // as ui_start on a cold boot (power-on reset), under its lock
    lv_obj_t *sp = lv_obj_get_child_cnt(top) == n0 + 1 ? lv_obj_get_child(top, -1) : NULL;
    // made last, above the cue (the worst order): ui_poweroff_cue_locked must still bring the cue to the front
    int life = G()->life[0], el = 0;
    dump("r5-splash");
    // the frame: the runs' pixels (ui_splash_img.c) through the palette, black everywhere else
    memset(s_r5_want, 0, sizeof(s_r5_want));
    const uint8_t *ix = ui_splash_ix;
    for (int i = 0; i < UI_SPLASH_RUNS; i++) {
        const ui_splash_run_t *r = &ui_splash_runs[i];
        for (int k = 0; k < r->len; k++) {
            const uint8_t *p = ui_splash_pal + 3 * ix[k];
            s_r5_want[r->y][r->x + k] = rgb565((uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]);
        }
        ix += r->len;
    }
    int off = r5_off(), x0 = 240, x1 = -1, y0 = 240, y1 = -1;
    double rmax = 0;
    for (int y = 0; y < 240; y++) {
        for (int x = 0; x < 240; x++) {
            if (px(x, y)) {
                x0 = x < x0 ? x : x0, x1 = x > x1 ? x : x1, y0 = y < y0 ? y : y0, y1 = y > y1 ? y : y1;
                double r = hypot(x - 119.5, y - 119.5);
                rmax = r > rmax ? r : rmax;
            }
        }
    }
    check(sp != NULL && off == 0, "R5 splash frame: %d runs through the palette on black, %d px off", UI_SPLASH_RUNS, off);
    double cx = (x0 + x1) / 2.0, cy = (y0 + y1) / 2.0;
    check(x1 >= 0 && fabs(cx - 119.5) <= 1.0 && rmax <= 119.0, "R5 splash place: ink x %d..%d, y %d..%d, centre (%.1f, "
          "%.1f) (across within 1 px of 119.5; up and down %+.1f px, as drawn), farthest ink r %.1f inside the glass (r 119)",
          x0, x1, y0, y1, cx, cy, cy - 119.5, rmax);
    // the long press during it: the cue is drawn over it (P56's frame), then hidden again (the device never does)
    uint32_t n1 = lv_obj_get_child_cnt(top);
    lv_obj_t *was[16] = { NULL };   // the objects hidden before the cue (by object: the cue may change the order)
    for (uint32_t i = 0; i < n1 && i < 16; i++) {
        lv_obj_t *c = lv_obj_get_child(top, i);
        was[i] = lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN) ? c : NULL;
    }
    ui_poweroff_cue_locked();
    frame();
    int voidpx = count(0, 239, 0, 90, TH_VOID) + count(0, 239, 170, 239, TH_VOID);
    int title = count(30, 210, 100, 130, TH_TEXT), hint = count(30, 210, 134, 160, TH_DIM);
    int stray = count(0, 239, 0, 90, TH_TEXT) + count(0, 239, 170, 239, TH_TEXT);
    lv_obj_t *cue = NULL;
    for (uint32_t i = 0; i < n1 && i < 16; i++) {
        if (was[i] != NULL && !lv_obj_has_flag(was[i], LV_OBJ_FLAG_HIDDEN)) {
            cue = was[i];
        }
    }
    check(cue != NULL && voidpx == 240 * 91 + 240 * 70 && title >= 80 && hint >= 40 && stray == 0,
          "R5 splash and cue: the cue (child %ld) over the splash (child %ld): void %d, title %d px, hint %d px, stray %d",
          cue ? (long)lv_obj_get_index(cue) : -1L, sp ? (long)lv_obj_get_index(sp) : -1L, voidpx, title, hint, stray);
    if (cue != NULL) {
        lv_obj_add_flag(cue, LV_OBJ_FLAG_HIDDEN);
    }
    frame();
    off = r5_off();
    check(off == 0, "R5 splash and cue: the splash again once the cue is hidden (%d px off)", off);
    // taps during it reach nothing beneath; it is still up at 1199 ms
    tap(120, 60);
    tap(120, 180);
    el += 2 * 380;
    run_ms(1099 - el);
    at(120, 60);   // a press that is still down when the splash goes
    run_ms(100);
    bool up1199 = sp && !lv_obj_has_flag(sp, LV_OBJ_FLAG_HIDDEN);
    run_ms(1);
    bool gone1200 = sp && lv_obj_has_flag(sp, LV_OBJ_FLAG_HIDDEN);
    run_ms(100);
    up();
    check(up1199 && gone1200, "R5 splash time: up at 1199 ms (%d), gone at 1200 ms (%d)", up1199, gone1200);
    check(G()->life[0] == life && screen_is("counter"), "R5 splash input: two taps and a press across its end reach "
          "nothing beneath (life %d -> %d, %s)", life, G()->life[0], ui_screen_name());
    // the next screen: the counter as it was before the splash
    frame();
    int diff = 0;
    for (size_t i = 0; i < sizeof(s_fb); i += 2) {
        diff += s_fb[i] != s_r5_before[i] || s_fb[i + 1] != s_r5_before[i + 1];
    }
    check(diff == 0, "R5 after the splash: the counter, as before it (%d px differ)", diff);
    dump("r5-after-splash");
}
