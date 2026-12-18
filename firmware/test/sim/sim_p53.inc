// Phase 5 batch 5.3 simulator checks (docs/PHASE5-PLAN.md rev 3.1, batch 5.3 "Tests"): the BATTERY cycle, the % plate's
// text inside its box, its A6 matrix, the tap path staying off the plate, and the 10 % warning on lv_layer_top(): the
// fake reaching it through the battery_get stub path (D1), the swallowed tap, the 8 s close, the re-arm, charging, and
// the overlay against the alert's swallow, the radial, a held press and the dial screens.
// Included by sim_main.c after sim_p52.inc. Check names start "P53 "; dumps "p5-" and ui-boxes files "p5a6-" (the plan's
// naming rule), so no earlier suite's name, dump or file-count check counts them.

#include "batt_ui.h"

static bool p53_up(void)
{
    return strstr(boxes(), "\"lowbatt\":\"shown\"") != NULL;
}

static int p53_int(const char *key)
{
    char k[32];
    snprintf(k, sizeof(k), "\"%s\":", key);
    const char *p = strstr(boxes(), "\"batt_ui\":");
    p = p ? strstr(p, k) : NULL;
    return p ? atoi(p + strlen(k)) : -999;
}

static bool p53_alert_is(const char *state)
{
    char key[24];
    snprintf(key, sizeof(key), "\"alert\":\"%s\"", state);
    return strstr(boxes(), key) != NULL;
}

// The real path: the fake set through the stub's devcmd_battery_fake_*, then the 1 s sample reads battery_get().
static void p53_pct(int pct, int ms)
{
    devcmd_battery_fake_pct(pct);
    run_ms(ms);
}

// Fired or not, ready for the next firing: the average above 15, overlay closed.
static void p53_rearm(void)
{
    p53_pct(20, 12000);
    if (p53_up()) {
        run_ms(8100);
    }
}

// The warning's firing, with nothing else going on: returns the ms it took.
static int p53_fire(int pct)
{
    devcmd_battery_fake_pct(pct);
    for (int ms = 1; ms <= 30000; ms++) {
        run_ms(1);
        if (p53_up()) {
            return ms;
        }
    }
    return -1;
}

// Set the fake, then run until the next sample would fire it: 4 of the 5 low samples done.
static bool p53_one_sample_before(int pct)
{
    devcmd_battery_fake_pct(pct);
    for (int ms = 1; ms <= 30000; ms++) {
        run_ms(1);
        if (p53_int("low_run") == BATT_UI_WARN_SAMPLES - 1) {
            return true;
        }
    }
    return false;
}

static void p53_counter(int life)
{
    app_reset();
    if (G()->players != 1) {
        app_toggle_players();
    }
    app_set_start_life(0, life);
    app_timer_enable(false);
    ui_show_screen("counter");
    run_ms(1600);
}

// ---------- the BATTERY cycle ----------
static void p53_cycle_tests(void)
{
    app_set_battery_mode(0);
    ui_show_screen("settings");
    run_ms(30);
    const ui_dial_t *d = devcmd_ui_dial_of(UI_SETTINGS);
    bool hidden0 = strcmp(d->item[1].sub, "hidden") == 0 && app_battery_mode() == 0;
    tap(180, 85);
    bool bar = strcmp(d->item[1].sub, "bar") == 0 && app_battery_mode() == 1 && S()->show_battery && !S()->battery_pct;
    dump("p5-settings-battery-bar");
    tap(180, 85);
    bool pct = strcmp(d->item[1].sub, "%") == 0 && app_battery_mode() == 2 && S()->show_battery && S()->battery_pct;
    dump("p5-settings-battery-pct");
    tap(180, 85);
    bool hidden1 = strcmp(d->item[1].sub, "hidden") == 0 && app_battery_mode() == 0 && !S()->show_battery && !S()->battery_pct;
    check(hidden0 && bar && pct && hidden1, "P53 cycle: BATTERY goes hidden -> bar -> %% -> hidden, the sub-label and the fields with it");
    // the rollback state, as the store would load it
    app_set_battery_mode(2);
    app_set_show_battery(false);
    run_ms(30);
    check(app_battery_mode() == 0 && strcmp(d->item[1].sub, "hidden") == 0, "P53 cycle: the rollback state reads as hidden");
    tap(180, 85);
    check(app_battery_mode() == 1 && !S()->battery_pct && strcmp(d->item[1].sub, "bar") == 0, "P53 cycle: its next tap goes to the bar");
    app_set_battery_mode(0);
}

// ---------- the % plate ----------
// In % mode against the bar: no row outside 220..227 and no column right of 130 changes, inside and around the plate.
static void p53_plate_check(int pct, uint32_t colour, const char *text, bool chg, const char *dumpname)
{
    devcmd_battery_fake_chg(chg ? 1 : 0);
    p53_pct(pct, 12000);
    app_set_battery_mode(1);
    run_ms(1100);
    frame();
    static uint8_t bar[sizeof(s_fb)];
    memcpy(bar, s_fb, sizeof(bar));
    app_set_battery_mode(2);
    run_ms(50);
    frame();
    int out = 0, ink = 0, full = 0;
    uint16_t plate = px(103, 224);
    for (int y = 214; y <= 234; y++) {
        for (int x = 95; x <= 144; x++) {
            bool inner = y >= 220 && y <= 227 && x >= 101 && x <= 130;
            if (!inner && memcmp(&s_fb[(y * 240 + x) * 2], &bar[(y * 240 + x) * 2], 2) != 0) {
                out++;
            }
            if (inner && px(x, y) != plate) {
                ink++;
                full += px(x, y) == rgb565(colour);
            }
        }
    }
    char want[64];
    snprintf(want, sizeof(want), "\"mode\":2,\"text\":\"%s\"", text);
    check(strstr(boxes(), want) != NULL && out == 0 && ink >= 12 && full >= 4,
          "P53 plate %s: the text in its threshold colour, inside rows 220..227 and columns 101..130 (%d px outside, %d text, %d full colour)",
          text, out, ink, full);
    dump(dumpname);
}

static void p53_plate_tests(void)
{
    p53_counter(30);
    p53_plate_check(85, TH_LIME, "85%", false, "p5-batt-pct-85");
    p53_plate_check(31, TH_LIME, "31%", false, "p5-batt-pct-31");
    p53_plate_check(30, TH_AMBER, "30%", false, "p5-batt-pct-30");
    p53_plate_check(25, TH_AMBER, "25%", false, "p5-batt-pct-25");
    p53_plate_check(11, TH_AMBER, "11%", false, "p5-batt-pct-11");
    p53_plate_check(10, TH_RED, "10%", false, "p5-batt-pct-10");
    if (p53_up()) {
        tap(120, 60);
    }
    p53_plate_check(9, TH_RED, "9%", false, "p5-batt-pct-9");
    if (p53_up()) {
        tap(120, 60);
    }
    p53_rearm();
    p53_plate_check(100, TH_LIME, "100%", true, "p5-batt-pct-100-chg");
    // the bolt is clear of the longest text: columns 129..131 bare
    uint16_t plate = px(103, 224);
    int gap = 0, bolt = 0;
    for (int y = 220; y <= 227; y++) {
        for (int x = 129; x <= 131; x++) {
            gap += px(x, y) != plate;
        }
        for (int x = 132; x <= 135; x++) {
            bolt += px(x, y) != plate;
        }
    }
    check(gap == 0 && bolt >= 5, "P53 plate: 100%% charging: 3 columns bare between the text and the bolt (%d not bare), the bolt drawn (%d px)", gap, bolt);
    // the moving average, not this second's value, is what shows
    devcmd_battery_fake_chg(0);
    p53_pct(50, 11000);
    devcmd_battery_fake_pct(49);
    run_ms(1100);
    check(strstr(boxes(), "\"text\":\"50%\"") != NULL, "P53 plate: one sample at 49 leaves the plate at 50 (the average)");
    run_ms(10500);
    check(strstr(boxes(), "\"text\":\"49%\"") != NULL, "P53 plate: and it follows within the window");
    // over an image: the plate stays opaque, the text on void
    p4_counter(1, P4_SLOT + 1, 0, 30, 0);
    run_ms(1100);
    frame();
    uint16_t v = rgb565(TH_VOID);
    check(px(103, 224) == v && count(101, 130, 220, 227, TH_LIME) >= 4, "P53 plate over an image: opaque void, the text on it");
    dump("p5-batt-pct-image");
    app_set_image(0, 0);
    devcmd_battery_fake_pct(-1);
    devcmd_battery_fake_chg(-1);
    app_set_battery_mode(1);
    run_ms(1100);
    check(strstr(boxes(), "\"mode\":1,\"text\":\"\"") != NULL && strstr(boxes(), "\"segments\":") != NULL,
          "P53 plate: back on the bar: no text, segments");
    app_set_battery_mode(0);
    run_ms(50);
}

// The A6 matrix in % mode (sim_main.c's, with the % plate on): the plate keeps its box. Files p5a6-*, the naming rule.
static void p53_a6_tests(void)
{
    static const int a6v[CL_COUNT] = { 5, 50, 500, -5, -50, -500 };
    size_t longest = 0;
    int a6files = 0;
    app_set_battery_mode(2);
    app_timer_enable(true);
    for (int players = 1; players <= 2; players++) {
        if (G()->players != players) {
            app_toggle_players();
        }
        app_timer_enable(true);
        ui_show_screen("counter");
        for (int c = 0; c < CL_COUNT; c++) {
            for (int p = 0; p < players; p++) {
                set_life_direct(0, a6v[c]);
                set_life_direct(1, a6v[c]);
                run_ms(1600);
                tap(p ? 180 : 60, 60);
                char name[48];
                snprintf(name, sizeof(name), "p5a6-%dp-pct-class%d-p%d", players, c, p + 1);
                save_boxes(name);
                a6files++;
                size_t n = strlen(boxes());
                longest = n > longest ? n : longest;
            }
        }
    }
    if (G()->players != 1) {
        app_toggle_players();
    }
    app_timer_enable(false);
    app_set_battery_mode(0);
    check(a6files == 18, "P53 a6: the %% mode's ui-boxes files written (p5a6-*: %d, 18 wanted)", a6files);
    check(longest < 2560 - 256, "P53 a6: the longest ui-boxes reply on the counter in %% mode is %u B, inside devcmd's 2,560 B buffer with room (923 B is the longest on any screen, a7-confirm: PHASE5_3-KAREN)", (unsigned)longest);
}

// ---------- the tap path: a life tap never redraws the plate ----------
static void (*s_p53_flush_prev)(lv_disp_drv_t *, const lv_area_t *, lv_color_t *);
static int s_p53_plate_hits, s_p53_flushes;
static void p53_flush(lv_disp_drv_t *drv, const lv_area_t *a, lv_color_t *pxs)
{
    s_p53_flushes++;
    if (a->y2 >= 219 && a->y1 <= 228 && a->x2 >= 100 && a->x1 <= 139) {
        s_p53_plate_hits++;
    }
    s_p53_flush_prev(drv, a, pxs);
}

static void p53_tap_path_tests(void)
{
    p53_counter(30);
    app_set_battery_mode(2);
    run_ms(1100);
    lv_disp_t *disp = lv_disp_get_default();
    s_p53_flush_prev = disp->driver->flush_cb;
    disp->driver->flush_cb = p53_flush;
    static const int starts[4] = { 9, -10, 99, -1 };   // the A13 windows' class changes
    int hits = 0, flushes = 0;
    for (int w = 0; w < 4; w++) {
        set_life_direct(0, starts[w]);
        run_ms(1600);
        s_p53_plate_hits = 0;
        s_p53_flushes = 0;
        for (int i = 0; i < 20; i++) {
            tap(120, (i & 1) ? 180 : 60);
        }
        hits += s_p53_plate_hits;
        flushes += s_p53_flushes;
    }
    check(flushes > 100 && hits == 0, "P53 tap path: 80 life taps over the 4 A13 windows redraw the %% plate never (%d of %d flushes touch it)", hits, flushes);
    // the same, with the timer running: its 1 s pill redraw grows 5 px a side and clips the plate's top rows, in bar
    // mode too. Recorded: this is the one thing the windows' timer chip brings to the plate, and no tap causes it.
    app_timer_enable(true);
    app_timer_set_duration(3600);
    app_timer_toggle();
    run_ms(1100);
    s_p53_plate_hits = 0;
    s_p53_flushes = 0;
    run_ms(5000);
    int timer_hits_pct = s_p53_plate_hits;
    app_set_battery_mode(1);
    run_ms(1100);
    s_p53_plate_hits = 0;
    run_ms(5000);
    int timer_hits_bar = s_p53_plate_hits;
    disp->driver->flush_cb = s_p53_flush_prev;
    check(timer_hits_pct == timer_hits_bar, "P53 tap path: the timer pill's own tick touches the plate the same in %% mode and bar mode (%d, %d flushes in 5 s)", timer_hits_pct, timer_hits_bar);
    app_timer_enable(false);
    app_set_battery_mode(0);
    run_ms(50);
}

// ---------- the warning ----------
static void p53_warning_tests(void)
{
    // The fake chain (D1): from a real 3.95 V reading, through battery_get and the 1 s sample
    p53_counter(30);
    s_batt_chg = false;   // the stub's GPIO: not charging, nothing faked yet
    run_ms(11000);
    check(!p53_up() && p53_int("shown") == 65, "P53 fake: with no fake the input is the volts: 3.95 V shows 65 (%d)", p53_int("shown"));
    devcmd_battery_fake_pct(100);
    run_ms(11000);
    check(p53_int("shown") == 100, "P53 fake: set batt-pct 100 reaches the average (%d)", p53_int("shown"));
    int t = p53_fire(9);
    check(t >= 13000 && t <= 16000, "P53 fake: set batt-pct 9 against the same reading fires the warning (%d ms, sample 14: 13-16 s with the serial link)", t);
    // on the counter, hidden battery: Q8
    check(!S()->show_battery, "P53 fake: and the battery display is hidden: it shows anyway (Q8)");
    frame();
    int rim = count(116, 124, 4, 7, TH_RED) + count(4, 7, 116, 124, TH_RED);
    int title = count(40, 200, 106, 124, TH_RED), body = count(40, 200, 134, 146, TH_TEXT), hint = count(40, 200, 160, 170, TH_DIM);
    check(rim > 30 && px(30, 120) == rgb565(TH_VOID) && px(120, 200) == rgb565(TH_VOID) && title > 50 && body > 50 && hint > 10,
          "P53 overlay: opaque void, the red rim, the title, the body and the hint (rim %d, %d, %d, %d)", rim, title, body, hint);
    int icon = count(100, 140, 70, 92, TH_RED);
    check(icon > 10, "P53 overlay: the battery icon (%d px)", icon);
    dump("p5-lowbatt");

    // The tap is swallowed whole, and the next one counts
    int l0 = G()->life[0], r0 = game_hist_count(G());
    tap(120, 60);
    check(!p53_up() && G()->life[0] == l0 && game_hist_count(G()) == r0, "P53 swallow: the tap dismisses the overlay and changes nothing (life %d, %d records)", G()->life[0], game_hist_count(G()));
    tap(120, 60);
    check(G()->life[0] == l0 + 1, "P53 swallow: the next tap counts (+1: %d)", G()->life[0]);
    run_ms(10000);
    check(!p53_up(), "P53 once: shown once: no second overlay while it stays low");

    // A second reading lower: not again
    p53_pct(8, 25000);
    check(!p53_up(), "P53 once: not at 8 either");
    // Re-armed at 20; shown at 9; closes by itself at 8 s
    p53_pct(20, 25000);
    check(strstr(boxes(), "\"armed\":true") != NULL, "P53 rearm: an average above 15 re-arms");
    t = p53_fire(9);
    check(t >= 12000 && t <= 15000, "P53 rearm: from 20 it fires again (%d ms, sample 13)", t);
    run_ms(7900);
    check(p53_up(), "P53 close: still up at 7.9 s");
    run_ms(300);
    check(!p53_up(), "P53 close: closed by itself at 8 s");

    // Charging: debounced, no overlay, and it re-arms
    p53_rearm();
    devcmd_battery_fake_chg(1);
    run_ms(6000);
    check(strstr(boxes(), "\"charging\":true,\"armed\":true") != NULL, "P53 charging: set batt-chg 1 for 6 s is debounced charging");
    p53_pct(9, 25000);
    check(!p53_up(), "P53 charging: no overlay at 9 while charging");
    // unplugged at 9: it fires, because charging re-armed it
    devcmd_battery_fake_chg(0);
    run_ms(5100);
    check(p53_up(), "P53 charging: unplugged at 9 it fires after 5 samples");
    run_ms(8200);

    // A flicker does not count
    p53_rearm();
    devcmd_battery_fake_chg(0);
    devcmd_battery_fake_pct(9);
    run_ms(11000);
    devcmd_battery_fake_chg(1);
    run_ms(1000);
    devcmd_battery_fake_chg(0);
    run_ms(6000);
    check(p53_up() || !strstr(boxes(), "\"armed\":true"), "P53 charging: one flickered sample does not suppress the warning");
    run_ms(8200);
}

// ---------- the overlay against everything else that takes a touch ----------
static void p53_alert_combo_tests(void)
{
    // The alert and the overlay up together: each is its own dismissal, none of them a life change.
    p53_rearm();
    p53_counter(20);
    devcmd_battery_fake_chg(0);
    devcmd_battery_fake_pct(9);
    run_ms(9000);
    app_timer_enable(true);
    app_timer_set_duration(2);
    app_timer_toggle();
    for (int ms = 0; ms < 8000 && !p53_up(); ms++) {
        run_ms(1);
    }
    bool alert_on = p53_alert_is("flashing") || p53_alert_is("pending");
    check(p53_up() && alert_on, "P53 alert: the end's alert and the overlay are up together (%d, %d)", p53_up(), alert_on);
    frame();
    int leak = count(116, 124, 0, 3, TH_RED);
    dump("p5-lowbatt-over-alert");
    int l0 = G()->life[0], r0 = game_hist_count(G());
    tap(120, 60);
    check(!p53_up() && (p53_alert_is("flashing") || p53_alert_is("pending")) && G()->life[0] == l0 && game_hist_count(G()) == r0,
          "P53 alert: the first tap closes the overlay only; the alert stays (rim outside: %d px); no life change", leak);
    tap(120, 60);
    check(p53_alert_is("none") && G()->life[0] == l0 && game_hist_count(G()) == r0, "P53 alert: the second tap dismisses the alert; no life change");
    tap(120, 60);
    check(G()->life[0] == l0 + 1, "P53 alert: the third tap counts");

    // The alert's swallow still open when the overlay arrives: that press stays the counter's and ends it.
    p53_rearm();
    p53_counter(20);
    app_timer_enable(true);
    app_timer_set_duration(2);
    app_timer_toggle();
    run_ms(5500);
    check(p53_alert_is("pending"), "P53 alert: pending again");
    bool ready = p53_one_sample_before(9);
    at(120, 60);                       // dismisses the alert: s_alert_swallow is set
    run_ms(80);
    bool dismissed = p53_alert_is("none");
    for (int ms = 0; ms < 2000 && !p53_up(); ms++) {
        run_ms(1);
    }
    bool up_mid = p53_up();
    up();
    check(ready && dismissed && up_mid && p53_up() && G()->life[0] == 20 && game_hist_count(G()) == 0,
          "P53 alert: the overlay arriving during the alert's swallowed press: no life change, the overlay stays (%d, %d, %d)", ready, dismissed, up_mid);
    tap(120, 60);
    check(!p53_up() && G()->life[0] == 20, "P53 alert: the next tap closes the overlay");
    tap(120, 60);
    check(G()->life[0] == 21, "P53 alert: and the swallow has ended: the next tap counts");
    app_timer_enable(false);
}

static void p53_press_combo_tests(void)
{
    // The radial open by a held press when the overlay arrives: the press stays the counter's. Released in the centre
    // it cancels, under the overlay.
    p53_rearm();
    p53_counter(20);
    bool ready = p53_one_sample_before(9);
    at(120, 120);
    run_ms(600);
    bool radial = strstr(boxes(), "\"radial\":\"closed\"") == NULL;
    for (int ms = 0; ms < 2000 && !p53_up(); ms++) {
        run_ms(1);
    }
    bool up_mid = p53_up();
    up();
    check(ready && radial && up_mid && p53_up() && strstr(boxes(), "\"radial\":\"closed\"") != NULL && screen_is("counter") && G()->life[0] == 20,
          "P53 radial: the overlay arriving over an open radial: released, it closes and nothing else happens (%d, %d, %d)", ready, radial, up_mid);
    frame();
    check(px(30, 120) == rgb565(TH_VOID), "P53 radial: the overlay is on top");
    // A long press on the overlay opens no radial
    press(120, 60, 700);
    check(!p53_up() && strstr(boxes(), "\"radial\":\"closed\"") != NULL && G()->life[0] == 20,
          "P53 radial: a long press on the overlay closes it and opens no radial");

    // A tap in progress when the overlay arrives keeps its own meaning (its finger was down first)
    p53_rearm();
    p53_counter(20);
    ready = p53_one_sample_before(9);
    at(120, 60);
    run_ms(80);
    up();
    check(ready && G()->life[0] == 21 && !p53_up(), "P53 press: a tap finished before the overlay counts as a tap");
    for (int ms = 0; ms < 2000 && !p53_up(); ms++) {
        run_ms(1);
    }
    check(p53_up() && G()->life[0] == 21, "P53 press: and the overlay still comes");
    // A swipe on the overlay: no life change
    swipe(0, -1, 120, 200);
    check(!p53_up() && G()->life[0] == 21, "P53 press: a swipe on the overlay closes it and changes no life (%d)", G()->life[0]);

    // The 8 s run out mid-press: the rest of that press is still the overlay's
    p53_rearm();
    p53_counter(20);
    p53_fire(9);
    run_ms(7000);
    int players0 = G()->players;
    at(120, 60);
    run_ms(1500);
    bool gone = !p53_up();
    bool held_closed = strstr(boxes(), "\"radial\":\"closed\"") != NULL;   // during the hold: a long press would open it here
    up();
    check(gone && held_closed && G()->life[0] == 20 && G()->players == players0 && game_hist_count(G()) == 0 && screen_is("counter") && strstr(boxes(), "\"radial\":\"closed\"") != NULL,
          "P53 press: closed by its 8 s under a finger: the press still changes nothing and opens nothing");
    tap(120, 60);
    check(G()->life[0] == 21, "P53 press: and the next tap counts");
}

static void p53_screens_tests(void)
{
    // A dial screen under the overlay: no wedge fires
    p53_rearm();
    p53_counter(20);
    ui_show_screen("settings");
    run_ms(30);
    int bm = app_battery_mode();
    p53_fire(9);
    check(screen_is("settings") && p53_up(), "P53 screens: the overlay covers Settings");
    frame();
    check(px(30, 120) == rgb565(TH_VOID), "P53 screens: opaque there too");
    dump("p5-lowbatt-settings");
    tap(180, 85);   // the BATTERY wedge, under it
    check(!p53_up() && app_battery_mode() == bm && screen_is("settings"), "P53 screens: a tap on the BATTERY wedge's place only closes it");
    tap(180, 85);
    check(app_battery_mode() == (bm + 1) % 3, "P53 screens: then the wedge works");
    app_set_battery_mode(bm);

    // The menu: its centre, under the overlay
    p53_rearm();
    ui_show_screen("menu");
    run_ms(30);
    p53_fire(9);
    tap(120, 120);
    check(!p53_up() && screen_is("menu"), "P53 screens: a tap on the menu's centre only closes it");

    // A screen change under the overlay does not close it (the menu's own 20 s timeout)
    p53_rearm();
    ui_show_screen("menu");
    run_ms(30);
    p53_fire(9);
    ui_show_screen("counter");
    run_ms(100);
    check(p53_up() && screen_is("counter"), "P53 screens: the screen under it can change; the overlay stays");
    run_ms(8100);
    check(!p53_up(), "P53 screens: and still closes at 8 s");

    // Wi-Fi mode's screen: the same; its DONE is under the overlay
    p53_rearm();
    ui_show_screen("settings");
    run_ms(30);
    tap(59, 154);
    bool wifi = screen_is("wifi");
    p53_fire(9);
    tap(120, 190);
    check(wifi && screen_is("wifi") && !p53_up(), "P53 screens: a tap on Wi-Fi's DONE only closes it (%d)", wifi);
    tap(120, 190);
    check(screen_is("settings"), "P53 screens: then DONE works");
    ui_show_screen("counter");
    run_ms(50);
}

// The title's pixels, as a sum over its box (the overlay's "BATTERY N %": baseline y 124)
static uint32_t p53_title_sum(void)
{
    frame();
    uint32_t sum = 0;
    for (int y = 108; y < 134; y++) {
        for (int x = 60; x < 180; x++) {
            sum = sum * 31u + px(x, y);
        }
    }
    return sum;
}

// PHASE5_3-KAREN finding 3: two behaviours with no check until batch 5.4
static void p53_karen3_tests(void)
{
    float v0 = s_batt_v;
    bool chg0 = s_batt_chg;
    s_batt_chg = false;
    // deviation 13: a puck whose ADC never started has no reading to act on; a fake has its own
    p53_rearm();
    devcmd_battery_fake_pct(-1);
    s_batt_valid = false;
    s_batt_v = 0.0f;
    run_ms(40000);
    check(!p53_up() && p53_int("n") == 10 && p53_int("low_run") == 0, "P53 valid: no reading and no fake: 40 s, no sample and no firing");
    int t = p53_fire(9);
    check(t > 0, "P53 valid: no reading, but a fake still fires it (%d ms)", t);
    tap(120, 60);
    s_batt_valid = true;
    s_batt_v = v0;
    // deviation 10: "BATTERY N %" names the shown value, at most 10: an average under 11.0 can still be showing 11
    p53_rearm();
    devcmd_battery_fake_pct(-1);
    s_batt_v = 3.405f;
    for (int ms = 0; ms < 30000 && !p53_up(); ms++) {
        run_ms(1);
    }
    int shown11 = p53_int("shown");
    uint32_t at11 = p53_title_sum();
    tap(120, 60);
    s_batt_v = v0;
    p53_rearm();
    t = p53_fire(10);
    int shown10 = p53_int("shown");
    uint32_t at10 = p53_title_sum();
    check(p53_up() && t > 0 && shown11 == 11 && shown10 == 10 && at11 == at10, "P53 title: fired at shown 11 and at shown 10, the title's pixels are the same (shown %d, %d)", shown11, shown10);
    tap(120, 60);
    devcmd_battery_fake_pct(-1);
    s_batt_chg = chg0;
}

static void p53_tests(void)
{
    bool chg0 = s_batt_chg;
    p53_cycle_tests();
    p53_plate_tests();
    p53_a6_tests();
    p53_tap_path_tests();
    p53_warning_tests();
    p53_alert_combo_tests();
    p53_press_combo_tests();
    p53_screens_tests();
    p53_karen3_tests();
    // leave it as the checks after this one found it
    devcmd_battery_fake_pct(-1);
    devcmd_battery_fake_chg(-1);
    s_batt_chg = chg0;
    run_ms(11000);
    check(!p53_up() && strstr(boxes(), "\"lowbatt\":\"none\"") != NULL, "P53 end: nothing left up");
    app_timer_enable(false);
    app_reset();
    ui_show_screen("counter");
    run_ms(1600);
}
