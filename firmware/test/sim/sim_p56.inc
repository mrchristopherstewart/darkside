// Phase 5 batch 5.6 rev 3 simulator checks (docs/PHASE5_6-POWEROFF-PLAN.md R3-4): the long press's "Powering off" cue,
// drawn by the real ui_poweroff.c over the counter. power.c is a stub here, so the check calls the cue directly, as
// power_on_long_press does under the LVGL lock. Included by sim_main.c after sim_p54.inc. Check names start "P56 ";
// dump "p5-poweroff". The cue is never hidden on the device (the rail drops); the check hides it again so the
// checks after it see the screen beneath.

#include "ui_poweroff.h"

static void p56_tests(void)
{
    p53_counter(20);
    run_ms(30);
    int l0 = G()->life[0];
    ui_poweroff_cue_locked();
    run_ms(30);
    dump("p5-poweroff");
    int voidpx = count(0, 239, 0, 90, TH_VOID) + count(0, 239, 170, 239, TH_VOID);
    int title = count(30, 210, 100, 130, TH_TEXT), hint = count(30, 210, 134, 160, TH_DIM);
    int stray = count(0, 239, 0, 90, TH_TEXT) + count(0, 239, 170, 239, TH_TEXT);
    check(voidpx == 240 * 91 + 240 * 70 && title >= 80 && hint >= 40 && stray == 0,
          "P56 cue: opaque void over the counter, the title and the hint on it (void %d, title %d px, hint %d px, stray %d)",
          voidpx, title, hint, stray);
    tap(120, 60);
    tap(120, 180);
    run_ms(30);
    check(G()->life[0] == l0 && screen_is("counter"), "P56 cue: taps during it reach nothing beneath (life %d -> %d)", l0,
          G()->life[0]);
    // Hide it again (the device never does): the cue is the one shown child of the top layer.
    lv_obj_t *top = lv_layer_top();
    int shown = 0;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(top); i++) {
        lv_obj_t *c = lv_obj_get_child(top, i);
        if (!lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);
            shown++;
        }
    }
    run_ms(30);
    check(shown == 1 && count(0, 239, 0, 239, TH_VOID) < 240 * 240, "P56 cue: hidden again for the checks after it (%d shown)",
          shown);
}
