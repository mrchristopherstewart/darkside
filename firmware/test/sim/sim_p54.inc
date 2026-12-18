// Phase 5 batch 5.4 simulator checks (docs/PHASE5-PLAN.md rev 3.1, batch 5.4 "Tests"): the Settings toggle, what the
// real ui_lowbatt.c and ui_counter.c tell power.c (the block bits), and the percent fix on the real plate. Power, display
// and touch are stubs here (sim_main.c), so no dim happens: the dim itself lives in the host tests. Included by sim_main.c
// after sim_p53.inc. Check names start "P54 "; dumps "p5-" (the plan's naming rule).

#include "autodim.h"

static void p54_toggle_tests(void)
{
    check(s_dim_setting && S()->autodim, "P54 toggle: on, as boot's default and every check before this one left it (Q9)");
    ui_show_screen("settings");
    run_ms(30);
    const ui_dial_t *d = devcmd_ui_dial_of(UI_SETTINGS);
    bool on0 = strcmp(d->item[5].sub, "on") == 0 && !d->item[5].dim;
    dump("p5-settings-autodim-on");
    tap(59, 84);
    bool off = strcmp(d->item[5].sub, "off") == 0 && !S()->autodim && !s_dim_setting && screen_is("settings");
    dump("p5-settings-autodim-off");
    tap(59, 84);
    bool on1 = strcmp(d->item[5].sub, "on") == 0 && S()->autodim && s_dim_setting;
    check(on0 && off && on1, "P54 toggle: the 300 degree wedge shows on, off, on, and tells power.c each time");
    ui_show_screen("counter");
    run_ms(30);
}

static void p54_overlay_tests(void)
{
    s_batt_chg = false;
    p53_rearm();
    p53_counter(20);
    check((s_dim_mask & DIMBLK_LOWBATT) == 0, "P54 overlay: no bit before it fires");
    p53_fire(9);
    check(p53_up() && (s_dim_mask & DIMBLK_LOWBATT) != 0, "P54 overlay: firing sets DIMBLK_LOWBATT, so a dimmed screen undims");
    tap(120, 60);
    check(!p53_up() && (s_dim_mask & DIMBLK_LOWBATT) == 0, "P54 overlay: a tap clears it");
    p53_rearm();
    p53_fire(9);
    bool set = (s_dim_mask & DIMBLK_LOWBATT) != 0;
    run_ms(7900);
    bool still = p53_up() && (s_dim_mask & DIMBLK_LOWBATT) != 0;
    run_ms(1200);
    check(set && still && !p53_up() && (s_dim_mask & DIMBLK_LOWBATT) == 0, "P54 overlay: its 8 s close clears it, and it holds until then");
    p53_rearm();
    devcmd_battery_fake_pct(-1);
}

static void p54_alert_tests(void)
{
    p53_counter(20);
    check((s_dim_mask & DIMBLK_ALERT) == 0, "P54 alert: no bit before a timer ends");
    p52_timer_end();
    run_ms(2200);   // the end lands by 2.2 s at the latest (sim_p52.inc)
    check(p52_alert_is("flashing") && (s_dim_mask & DIMBLK_ALERT) != 0, "P54 alert: the end sets DIMBLK_ALERT");
    run_ms(3000);
    check(p52_alert_is("pending") && (s_dim_mask & DIMBLK_ALERT) != 0, "P54 alert: it holds while the alert is pending, after the flash");
    tap(120, 60);
    check(p52_alert_is("none") && (s_dim_mask & DIMBLK_ALERT) == 0 && G()->life[0] == 20, "P54 alert: the dismissing touch clears it, and changes no life");
    // a Timer action that leaves 0:00
    app_timer_reset();
    p52_timer_end();
    run_ms(2200);
    bool set = (s_dim_mask & DIMBLK_ALERT) != 0;
    app_timer_reset();
    run_ms(30);
    check(set && (s_dim_mask & DIMBLK_ALERT) == 0, "P54 alert: a Timer reset clears it");
    app_timer_enable(false);
    run_ms(30);
    // the end while in a menu: pending, and the bit follows on the way back (a menu's own 20 s timeout is shorter than the dim's 60 s)
    p53_counter(20);
    app_timer_enable(true);
    app_timer_set_duration(2);
    app_timer_toggle();
    ui_show_screen("menu");
    run_ms(2500);
    bool off_counter = (s_dim_mask & DIMBLK_ALERT) == 0;
    ui_show_screen("counter");
    run_ms(30);
    check(off_counter && (s_dim_mask & DIMBLK_ALERT) != 0, "P54 alert: an end in a menu sets it on the way back to the counter (the plan's Q5)");
    tap(120, 60);
    check((s_dim_mask & DIMBLK_ALERT) == 0, "P54 alert: and the first counter touch clears it");
    app_timer_reset();
    app_timer_enable(false);
    run_ms(30);
}

// Both up: separate bits, separate dismissals
static void p54_both_tests(void)
{
    p53_rearm();
    p53_counter(20);
    p52_timer_end();
    p53_fire(9);
    bool both = (s_dim_mask & DIMBLK_ALERT) != 0 && (s_dim_mask & DIMBLK_LOWBATT) != 0;
    tap(120, 60);
    bool one = (s_dim_mask & DIMBLK_ALERT) != 0 && (s_dim_mask & DIMBLK_LOWBATT) == 0;
    tap(120, 60);
    check(both && one && s_dim_mask == 0 && G()->life[0] == 20, "P54 both: the overlay's tap clears its bit only; the next tap clears the alert's; no life changes (mask %u)", (unsigned)s_dim_mask);
    app_timer_reset();
    app_timer_enable(false);
    devcmd_battery_fake_pct(-1);
    run_ms(30);
}

// The percent fix on the real plate (carry-forwards item 15)
static bool p54_plate_says(const char *text)
{
    char key[24];
    snprintf(key, sizeof(key), "\"text\":\"%s\"", text);
    return strstr(boxes(), key) != NULL;
}

static void p54_percent_tests(void)
{
    p53_counter(20);
    app_set_battery_mode(2);
    p53_pct(9, 12000);
    if (p53_up()) {
        tap(120, 60);
    }
    p53_pct(20, 30000);
    check(p54_plate_says("20%") && p53_int("shown") == 20, "P54 percent: 9 -> 20 reads 20%% on the plate, the steady reading (shown %d)", p53_int("shown"));
    p53_pct(85, 12000);
    p53_pct(100, 30000);
    check(p54_plate_says("100%") && p53_int("shown") == 100, "P54 percent: 85 -> 100 reads 100%% (shown %d)", p53_int("shown"));
    app_set_battery_mode(0);
    devcmd_battery_fake_pct(-1);
    run_ms(11000);
}

static void p54_tests(void)
{
    bool chg0 = s_batt_chg;
    p54_toggle_tests();
    p54_overlay_tests();
    p54_alert_tests();
    p54_both_tests();
    p54_percent_tests();
    s_batt_chg = chg0;
    check(s_dim_mask == 0, "P54 end: no block bit left set");
    app_reset();
    ui_show_screen("counter");
    run_ms(1600);
}
