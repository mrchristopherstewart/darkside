// Phase 4.4 simulator checks (included by sim_main.c after sim_p4.inc). Screen-only: sim_wifi.c stands in for
// wifi_mode.h and does not run wifi_task, so these prove the Wi-Fi screen (the hint line, the CHANNEL wedge, the
// FAILED state); the step itself is host-tested (test/host/test_phase4_4.c). Every check name starts "P4.4 ".

// The second line's text as wf_draw computes it (wifi_hint.c with the stand-in's status), for the fit check.
static void p44_hint_text(char *out, size_t len)
{
    wifi_status_t *w = sim_wifi_status();
    wifi_hint_in_t in = { .portal_open = sim_wifi_portal_open, .clients = w->clients, .leaves = w->leaves,
                          .requests = w->requests_session, .checks_ok = w->checks_ok, .uploads = w->uploads_session,
                          .since_join_ms = w->since_join_ms, .since_dns_ms = w->since_dns_ms, .now_ms = lv_tick_get(),
                          .ssid = w->ssid, .password = w->password, .result = w->msg };
    wifi_hint(&in, out, len);
}

static void p44_tests(void)
{
    const ui_dial_t *dial = devcmd_ui_wifi_dial();
    wifi_mode_start(0);
    ui_show_screen("wifi");
    run_ms(300);
    wifi_status_t *w = sim_wifi_status();
    // ----- the hint line: each case, drawn and fitting the round screen (the line's row, baseline 163) -----
    static const struct {
        bool open;
        int clients;
        uint32_t leaves, requests, checks, uploads, since_join, since_dns;
        const char *want, *name;
    } hc[] = {
        { true, 0, 0, 0, 0, 0, UINT32_MAX, UINT32_MAX, "pw abc-DEF-234", "p44-hint-password" },
        { true, 0, 1, 0, 0, 0, 60000, UINT32_MAX, "rejoin: phone Wi-Fi settings", "p44-hint-rejoin" },
        { true, 1, 0, 0, 0, 0, 5000, UINT32_MAX, "on Darkside-1A2B", "p44-hint-joined" },
        { true, 1, 0, 0, 0, 0, 25000, UINT32_MAX, "phone: tap 'limited' -> Yes", "p44-hint-limited" },
        { true, 1, 0, 0, 0, 0, 25000, UINT32_MAX, "or turn mobile data off", "p44-hint-mobile-data" },
        { true, 1, 0, 0, 3, 0, 40000, 2000, "Chrome: allow Nearby devices", "p44-hint-nearby" },
        { false, 1, 0, 0, 0, 0, 25000, UINT32_MAX, "sign-in: 3 dots > use as is", "p44-hint-signin" },
        { true, 1, 0, 4, 1, 0, 90000, 2000, "on Darkside-1A2B", "p44-hint-page" },
        { true, 1, 0, 9, 1, 1, 90000, 2000, "tap DONE when finished", "p44-hint-done" },
    };
    int fit_bad = 0, text_bad = 0;
    for (size_t k = 0; k < sizeof(hc) / sizeof(hc[0]); k++) {
        sim_wifi_portal_open = hc[k].open;
        sim_wifi_set(WIFI_ON, hc[k].clients, 0, 0, "IMAGE 11 saved");
        w->leaves = hc[k].leaves;
        w->requests_session = hc[k].requests;
        w->checks_ok = hc[k].checks;
        w->uploads_session = hc[k].uploads;
        w->since_join_ms = hc[k].since_join;
        w->since_dns_ms = hc[k].since_dns;
        w->gen++;
        char t[48] = "";
        for (int tries = 0; tries < 60; tries++) {   // the turns (2.5 s each): wait for this case's line, early in its turn
            run_ms(250);
            p44_hint_text(t, sizeof(t));
            if (strcmp(t, hc[k].want) == 0 && lv_tick_get() % WIFI_HINT_TURN_MS < WIFI_HINT_TURN_MS - 800) {
                break;
            }
        }
        run_ms(300);   // the screen's 250 ms tick redraws it (still inside the same turn)
        p44_hint_text(t, sizeof(t));
        text_bad += strcmp(t, hc[k].want) != 0;
        int wpx = th_text_width(TH_LABEL, 0, t);
        int half = (int)sqrt(118.0 * 118.0 - 47.0 * 47.0);   // the circle's half chord at the line's lowest row (y 167)
        if (wpx / 2 + 1 > half) {
            fit_bad++;
            printf("  P4.4 hint '%s': %d px wide, %d allowed\n", t, wpx, 2 * half);
        }
        dump(hc[k].name);
    }
    check(text_bad == 0 && fit_bad == 0, "P4.4 hint: the 9 lines (password, rejoin, SSID, limited, mobile data, Nearby, "
          "sign-in, page, tap DONE) drawn in their cases and each inside the circle (%d wrong, %d too wide)", text_bad,
          fit_bad);
    sim_wifi_portal_open = false;
    // ----- the CHANNEL wedge (vetted {11, 6}) -----
    sim_wifi_set(WIFI_ON, 1, 0, 0, NULL);
    w->requests_session = 0;
    w->since_join_ms = 0;
    w->gen++;
    run_ms(300);
    bool shown = dial->item[4].angle == 270 && strcmp(dial->item[4].sub, "ch 11") == 0;
    dump("p44-wifi-channel");
    int st0 = sim_wifi_step_requests;
    tap(30, 120);   // the wedge's left part (r 90 at 270 degrees), clear of the QR
    run_ms(300);
    check(shown && sim_wifi_step_requests == st0 + 1 && screen_is("wifi"), "P4.4 channel: the CHANNEL wedge shows "
          "(ch 11) while on and idle, and a tap asks for one step (%d)", sim_wifi_step_requests - st0);
    sim_wifi_set(WIFI_ON, 1, 11, 40, NULL);   // an upload being received
    run_ms(300);
    bool hidden_up = dial->item[4].angle < 0;
    dump("p44-wifi-channel-busy");
    st0 = sim_wifi_step_requests;
    tap(30, 120);
    run_ms(300);
    check(hidden_up && sim_wifi_step_requests == st0, "P4.4 channel: hidden during an upload, and a tap there asks "
          "for nothing");
    sim_wifi_set(WIFI_ON, 1, 0, 0, NULL);
    bool wb = images_write_begin(4);   // a delete or rename in flight
    run_ms(300);
    bool hidden_wr = dial->item[4].angle < 0;
    images_write_end(4);
    run_ms(300);
    check(wb && hidden_wr && dial->item[4].angle == 270, "P4.4 channel: hidden while a slot write is open, back after it");
    // ----- a failed step: WIFI_FAILED, "WI-FI FAILED / tap DONE", no CHANNEL wedge -----
    sim_wifi_set(WIFI_FAILED, 0, 0, 0, "channel change failed");
    run_ms(300);
    int red = count(60, 180, 14, 34, TH_RED);
    dump("p44-wifi-failed");
    check(red > 50 && dial->item[4].angle < 0, "P4.4 channel failed: the screen says WI-FI FAILED (red title, %d px) with "
          "the reason and tap DONE; no CHANNEL wedge", red);
    tap(120, 190);   // DONE
    run_ms(300);
    check(screen_is("settings"), "P4.4 channel failed: DONE goes back to Settings");
    sim_wifi_set(WIFI_OFF, 0, 0, 0, "DONE");
    ui_show_screen("counter");
    run_ms(300);
}
