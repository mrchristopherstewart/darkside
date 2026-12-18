// Phase 5 batch 5.2 simulator checks (docs/PHASE5-PLAN.md rev 3.1, batch 5.2 "Tests"): the timer-end alert's
// flash and pending rule (UX-SPEC 10.10): the rim ring while the flash plays, the band-only redraw (5.1-A13's
// finding, 5.2-BUILD deviation 2), the swallowed first touch (UX-SPEC 3.3), a Timer action leaving 0:00, the
// anchor at the counter's return when the end lands on a menu, and pending surviving a menu visit.
// Included by sim_main.c after sim_p5.inc. Check names start "P52 " and dumps "p5-alert-", so no earlier suite's
// name or dump regex counts them (the plan's naming rule).

static bool p52_alert_is(const char *state)
{
    char key[24];
    snprintf(key, sizeof(key), "\"alert\":\"%s\"", state);
    return strstr(boxes(), key) != NULL;
}

// 1P, life 20, a 2 s timer running, the counter on show: the end lands ~2 s after this returns.
static void p52_timer_end(void)
{
    app_reset();
    if (G()->players != 1) {
        app_toggle_players();
    }
    app_set_start_life(0, 20);
    app_timer_enable(true);
    app_timer_set_duration(2);
    app_timer_toggle();
    ui_show_screen("counter");
    run_ms(50);
}

// The flushed px while a flash phase turns (sim_main.c's flush_cb wrapped): the sum is the redrawn px; the glass
// centre (120, 120) sits in the band's hole, so it must never be touched.
static void (*s_p52_flush_prev)(lv_disp_drv_t *, const lv_area_t *, lv_color_t *);
static int s_p52_px, s_p52_flushes;
static bool s_p52_center;
static void p52_flush(lv_disp_drv_t *drv, const lv_area_t *a, lv_color_t *px)
{
    s_p52_px += (a->x2 - a->x1 + 1) * (a->y2 - a->y1 + 1);
    s_p52_flushes++;
    if (a->x1 <= 120 && 120 <= a->x2 && a->y1 <= 120 && 120 <= a->y2) {
        s_p52_center = true;
    }
    s_p52_flush_prev(drv, a, px);
}

static void p52_flash_tests(void)
{
    p52_timer_end();
    run_ms(1500);   // at most 1,700 ms charged (the first tick can pre-charge 200 ms): not ended yet
    check(G()->timer.remaining_s == 1 && p52_alert_is("none"), "P52 before: at 1.5 s the timer has 1 s left and no "
          "alert (%u s, alert %s)", (unsigned)G()->timer.remaining_s, p52_alert_is("none") ? "none" : "set");
    run_ms(650);    // the end lands in here (by 2.2 s at the latest): the flash anchors, the ring is on
    check(p52_alert_is("flashing") && G()->timer.remaining_s == 0 &&
          strstr(boxes(), "\"timer\":{\"visible\":true,\"text\":\"TIME\"") != NULL,
          "P52 flash: the end flashes the rim ring and the pill reads TIME (%s)", boxes());
    dump("p5-alert-flash-on");
    // the on -> off turn at 450 ms redraws the band only (a full screen would be 57,600 px, 37-48 ms)
    lv_disp_t *disp = lv_disp_get_default();
    s_p52_flush_prev = disp->driver->flush_cb;
    disp->driver->flush_cb = p52_flush;
    s_p52_px = 0;
    s_p52_flushes = 0;
    s_p52_center = false;
    run_ms(500);
    disp->driver->flush_cb = s_p52_flush_prev;
    check(s_p52_flushes > 0 && s_p52_px < 25000 && !s_p52_center, "P52 band: the phase turn redraws the band only "
          "(%d flushes, %d px, the centre untouched: %d)", s_p52_flushes, s_p52_px, s_p52_center);
    run_ms(2600);   // past the 2.7 s: the flash is done, the alert still pending
    check(p52_alert_is("pending") && strstr(boxes(), "\"text\":\"TIME\"") != NULL && G()->life[0] == 20,
          "P52 pending: after the flash the pill's TIME stays and the alert is pending (%s)",
          p52_alert_is("pending") ? "pending" : "gone");
    dump("p5-alert-pending");
    // the first counter touch dismisses it and is swallowed whole: no +1, no record, only the clear
    tap(120, 60);
    check(p52_alert_is("none") && G()->life[0] == 20 && game_hist_count(G()) == 0 && strcmp(last(), "alert clear") == 0,
          "P52 swallow: the first touch clears the alert and changes nothing (life %d, records %d, '%s')",
          G()->life[0], game_hist_count(G()), last());
    check(strstr(boxes(), "\"timer\":{\"visible\":true,\"text\":\"TIME\"") != NULL,
          "P52 swallow: after the clear the TIME pill stays (draw_timer)");
    tap(120, 60);   // the next touch counts again
    check(G()->life[0] == 21 && game_hist_count(G()) == 1, "P52 swallow: the next tap counts again (+1: life %d, "
          "%d records)", G()->life[0], game_hist_count(G()));
    // a second end flashes again; the Timer screen's RESET (leaving 0:00) clears it
    app_timer_reset();
    app_timer_toggle();
    run_ms(2300);
    check(p52_alert_is("flashing"), "P52 reflash: a second end flashes again (%s)", p52_alert_is("flashing") ?
          "flashing" : "not");
    run_ms(2800);
    app_timer_reset();   // what the Timer screen's RESET wedge calls
    run_ms(30);
    check(p52_alert_is("none") && strstr(boxes(), "\"text\":\"TIME\"") == NULL, "P52 clear: a Timer reset leaving "
          "0:00 clears the alert and the TIME pill");
    app_timer_enable(false);
    run_ms(30);
    check(p52_alert_is("none") && strstr(boxes(), "\"timer\":{\"visible\":false") != NULL, "P52 clear: disabling "
          "the timer hides the pill (alert %s)", p52_alert_is("none") ? "none" : "not none");
}

static void p52_menu_tests(void)
{
    // the end lands with the menu on show: no key on the menu, the flash anchors at the counter's return
    p52_timer_end();
    ui_show_screen("menu");
    run_ms(50);
    run_ms(2300);   // the end happens here, with the menu on show
    check(screen_is("menu") && strstr(boxes(), "\"alert\"") == NULL, "P52 menu: the menu's ui-boxes has no alert "
          "key while the counter is away");
    ui_show_screen("counter");
    run_ms(50);
    check(p52_alert_is("flashing") && strstr(boxes(), "\"text\":\"TIME\"") != NULL, "P52 menu: back on the counter "
          "the flash starts, anchored at the return");
    run_ms(2800);   // flash done; pending survives a menu visit without re-flashing
    ui_show_screen("menu");
    run_ms(100);
    ui_show_screen("counter");
    run_ms(50);
    check(p52_alert_is("pending"), "P52 menu: pending survives a menu visit with no second flash (%s)",
          p52_alert_is("pending") ? "pending" : "not");
}

static void p52_tests(void)
{
    p52_flash_tests();
    p52_menu_tests();
    app_timer_enable(false);
    app_reset();
    ui_show_screen("counter");
    run_ms(1600);
}
