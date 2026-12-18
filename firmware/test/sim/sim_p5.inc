// Phase 5 batch 5.1 simulator checks (docs/PHASE5-PLAN.md rev 3.1, batch 5.1 "Tests"): undo from Menu and History,
// the History rows (one per burst), the coin screen. Included by sim_main.c after sim_p44.inc. Check names start
// "P5 " and dumps "p5-", so no earlier suite's name or dump regex counts them (the plan's naming rule).

static bool p5_chip_visible(void)
{
    return strstr(boxes(), "\"chip\":{\"visible\":true") != NULL;
}

static void p5_undo_tests(void)
{
    app_reset();
    if (G()->players != 1) {
        app_toggle_players();
    }
    app_set_start_life(0, 30);
    ui_show_screen("counter");
    run_ms(50);
    // a burst: three taps 380 ms apart (tap 80 ms + 300 ms), less than GAME_BURST_MS after each other
    tap(120, 60);
    tap(120, 60);
    tap(120, 60);
    int pl = -1, sum = 0;
    int n = game_burst_newest(G(), &pl, &sum);
    check(G()->life[0] == 33 && game_hist_count(G()) == 3 && game_hist_rows(G()) == 1 && n == 3 && sum == 3 &&
          game_undo_available(G()), "P5 burst: three taps 380 ms apart are one burst of +3 (records %d, rows %d, "
          "burst %d records sum %d)", game_hist_count(G()), game_hist_rows(G()), n, sum);
    run_ms(1700);   // the chip gone
    ui_show_screen("menu");
    run_ms(50);
    const ui_dial_t *m = devcmd_ui_dial_of(UI_MENU);
    check(m && !m->item[5].dim && strcmp(m->item[5].sub, "\xE2\x88\x92" "3") == 0, "P5 menu: UNDO live, sub-label "
          "'\xE2\x88\x92" "3' (%s, dim %d)", m ? m->item[5].sub : "?", m ? m->item[5].dim : -1);
    dump("p5-menu-undo-1p");
    uint32_t seq = G()->last.seq;
    tap(59, 85);   // UNDO (300 degrees)
    check(screen_is("menu") && G()->life[0] == 30 && game_hist_count(G()) == 0 && G()->last.seq == seq &&
          strcmp(m->item[5].sub, "undone") == 0 && m->item[5].accent == TH_LIME, "P5 menu: UNDO in place: life 30, "
          "records 0, last.seq unchanged, 'undone' in lime (%s)", m->item[5].sub);
    run_ms(1300);
    check(strcmp(m->item[5].sub, "nothing") == 0 && m->item[5].dim, "P5 menu: after 1.2 s the wedge says 'nothing', "
          "dimmed (%s)", m->item[5].sub);
    ui_set_last_input("none");
    tap(59, 85);
    check(screen_is("menu") && strcmp(last(), "menu 5") != 0 && G()->life[0] == 30, "P5 menu: UNDO with nothing to "
          "undo is inert (%s)", last());

    // the guard: after a Set Life or a direct set, nothing to undo (and no burst joins across the set)
    ui_show_screen("counter");
    run_ms(50);
    tap(120, 60);
    app_set_start_life(0, 20);
    run_ms(50);
    check(!game_undo_available(G()), "P5 guard: after a Set Life, undo offers nothing");
    tap(120, 60);
    check(game_undo_available(G()) && game_burst_newest(G(), &pl, &sum) == 1, "P5 guard: a tap right after a Set Life "
          "starts a new burst (%d records in it)", game_burst_newest(G(), &pl, &sum));
    set_life_direct(0, 25);
    check(!game_undo_available(G()), "P5 guard: after a direct set, undo offers nothing");

    // after an undo the counter shows no chip, also when older records stay
    app_reset();
    app_set_start_life(0, 30);
    ui_show_screen("counter");
    run_ms(50);
    tap(120, 60);
    run_ms(1700);
    tap(120, 60);
    tap(120, 60);
    tap(120, 60);
    bool chip_before = p5_chip_visible();
    app_undo();   // devcmd act undo with the counter on show
    run_ms(30);
    check(chip_before && !p5_chip_visible() && G()->life[0] == 31 && game_hist_count(G()) == 1, "P5 counter: after an "
          "undo with a record left the chip is hidden (before %d, after %d; life %d, records %d)", chip_before,
          p5_chip_visible(), G()->life[0], game_hist_count(G()));
    app_reset();
    ui_show_screen("counter");
    run_ms(50);
    tap(120, 60);
    tap(120, 60);
    app_undo();
    run_ms(30);
    check(!p5_chip_visible() && game_hist_count(G()) == 0, "P5 counter: after an undo of the only burst the chip is "
          "hidden");
}

static void p5_history_tests(void)
{
    // 2P: P1 +2 (one burst), 2 s later P2 -1 -1 (one burst): History shows 2 rows; UNDO (180 degrees) takes P2's back
    app_reset();
    if (G()->players != 2) {
        app_toggle_players();
    }
    app_set_start_life(0, 20);
    app_set_start_life(1, 20);
    ui_show_screen("counter");
    run_ms(50);
    tap(60, 60);
    tap(60, 60);
    run_ms(2000);
    tap(180, 180);
    tap(180, 180);
    ui_show_screen("history");
    run_ms(50);
    const ui_dial_t *h = devcmd_ui_dial_of(UI_HISTORY);
    check(game_hist_count(G()) == 4 && game_hist_rows(G()) == 2 && h && !h->item[3].dim &&
          strcmp(h->item[3].sub, "+2 P2") == 0, "P5 history: 4 records in 2 rows (one per burst); UNDO live, '+2 P2' "
          "(%s)", h ? h->item[3].sub : "?");
    dump("p5-history-bursts-2p");
    tap(120, 190);   // UNDO (180 degrees)
    check(screen_is("history") && G()->life[1] == 20 && G()->life[0] == 22 && game_hist_count(G()) == 2 &&
          game_hist_rows(G()) == 1 && strcmp(h->item[3].sub, "undone") == 0, "P5 history: UNDO in place: P2 back by 2 "
          "(%d), P1's 2 records kept (%d records, %d row)", G()->life[1], game_hist_count(G()), game_hist_rows(G()));
    run_ms(1300);
    check(strcmp(h->item[3].sub, TH_MINUS "2 P1") == 0 && !h->item[3].dim, "P5 history: after 1.2 s the next burst "
          "('%s')", h->item[3].sub);
    // many rows: one per burst
    app_reset();
    ui_show_screen("counter");
    run_ms(50);
    for (int i = 0; i < 5; i++) {
        tap(60, 60);
        run_ms(1300);
    }
    tap(180, 60);
    tap(180, 60);
    check(game_hist_count(G()) == 7 && game_hist_rows(G()) == 6, "P5 history: 5 separate P1 taps and a P2 burst of 2: "
          "7 records, %d rows", game_hist_rows(G()));
    app_reset();
    app_toggle_players();
    app_set_start_life(0, 0);
    app_set_start_life(1, 0);
}

// The flushed areas while a squash plays (sim_main.c's flush_cb wrapped)
static void (*s_p5_flush_prev)(lv_disp_drv_t *, const lv_area_t *, lv_color_t *);
static lv_area_t s_p5_union;
static int s_p5_flushes;
static void p5_flush(lv_disp_drv_t *drv, const lv_area_t *a, lv_color_t *px)
{
    if (s_p5_flushes++ == 0) {
        s_p5_union = *a;
    } else {
        _lv_area_join(&s_p5_union, &s_p5_union, a);
    }
    s_p5_flush_prev(drv, a, px);
}

// The coin's result text (placed as th_text places it): pixels outside r <= 100 or on the 0 degree wedge (r 44..112,
// +-30 degrees). Returns the count.
static int p5_result_bad(const lv_font_t *f, int x, int baseline, const char *txt)
{
    int pen = x - th_text_width(f, 0, txt) / 2, top = baseline - (f->line_height - f->base_line), bad = 0;
    uint32_t i = 0;
    while (txt[i]) {
        uint32_t letter = _lv_txt_encoded_next(txt, &i);
        uint32_t j = i, next = txt[i] ? _lv_txt_encoded_next(txt, &j) : 0;
        lv_font_glyph_dsc_t g;
        if (lv_font_get_glyph_dsc(f, &g, letter, next) && g.box_w > 0) {
            const uint8_t *bm = lv_font_get_glyph_bitmap(g.resolved_font, letter);
            int gx = pen + g.ofs_x, gy = top + (f->line_height - f->base_line) - g.box_h - g.ofs_y, bpp = g.bpp;
            for (int r = 0; r < g.box_h; r++) {
                for (int c = 0; c < g.box_w; c++) {
                    int bit = (r * g.box_w + c) * bpp;
                    if (((bm[bit >> 3] >> (8 - bpp - (bit & 7))) & ((1 << bpp) - 1)) == 0) {
                        continue;
                    }
                    double dx = gx + c - 119.5, dy = gy + r - 119.5, rad = sqrt(dx * dx + dy * dy);
                    double th = atan2(dx, -dy) * 180 / M_PI;
                    bad += rad > 100 || (rad >= 44 && rad <= 112 && fabs(th) <= 30);
                }
            }
        }
        pen += lv_font_get_glyph_width(f, letter, next);
    }
    return bad;
}

// Pixels of the frame that differ from ref inside the 0 degree wedge's fill (r 46..106, +-26 degrees: drawn opaque; its
// anti-aliased edges let the 2P tint through)
static int p5_wedge_diff(const uint8_t *ref)
{
    int n = 0;
    for (int y = 0; y < 120; y++) {
        for (int x = 0; x < 240; x++) {
            double dx = x - 119.5, dy = y - 119.5, rad = sqrt(dx * dx + dy * dy), th = atan2(dx, -dy) * 180 / M_PI;
            if (rad >= 46 && rad <= 106 && fabs(th) <= 26) {
                n += memcmp(&s_fb[(y * 240 + x) * 2], &ref[(y * 240 + x) * 2], 2) != 0;
            }
        }
    }
    return n;
}

static void p5_coin_tests(void)
{
    static uint8_t idle[sizeof(s_fb)];
    app_reset();
    if (G()->players != 1) {
        app_toggle_players();
    }
    ui_show_screen("menu");
    run_ms(50);
    tap(59, 154);   // COIN FLIP (240 degrees)
    check(screen_is("coin") && strstr(boxes(), "\"coin\":\"idle\"") != NULL, "P5 coin: COIN FLIP opens the coin screen, "
          "idle: %s", boxes());
    frame();
    memcpy(idle, s_fb, sizeof(s_fb));
    // the squash redraws only the 96 x 96 box
    devcmd_ui_coin_next(0);
    lv_disp_t *disp = lv_disp_get_default();
    tap(120, 120);   // FLIP (80 ms down, 300 ms up)
    check(strstr(boxes(), "\"coin\":\"flipping\"") != NULL, "P5 coin: a tap on the centre flips (%s)", boxes());
    s_p5_flush_prev = disp->driver->flush_cb;
    disp->driver->flush_cb = p5_flush;
    s_p5_flushes = 0;
    run_ms(300);
    disp->driver->flush_cb = s_p5_flush_prev;
    check(s_p5_flushes > 0 && s_p5_union.x1 >= 72 && s_p5_union.y1 >= 72 && s_p5_union.x2 <= 167 &&
          s_p5_union.y2 <= 167, "P5 coin: the squash redraws only the 96 x 96 box (%d flushes, union %d,%d..%d,%d)",
          s_p5_flushes, s_p5_union.x1, s_p5_union.y1, s_p5_union.x2, s_p5_union.y2);
    run_ms(700);
    check(strstr(boxes(), "\"coin\":\"heads\"") != NULL, "P5 coin: 900 ms after the tap the result shows (%s)", boxes());
    // every result inside r <= 100 and clear of the 0 degree wedge (plan finding 16), in the glyphs and in the frame
    int b1 = p5_result_bad(TH_VALUE, 120, 140, "HEADS") + p5_result_bad(TH_VALUE, 120, 140, "TAILS");
    int b2 = p5_result_bad(TH_VALUE, 120, 118, "P1") + p5_result_bad(TH_VALUE, 120, 118, "P2") +
             p5_result_bad(TH_STEP, 120, 146, "GOES FIRST");
    frame();
    int wd1 = p5_wedge_diff(idle);
    int out1 = 0;
    for (int y = 0; y < 240; y++) {
        for (int x = 0; x < 240; x++) {
            double dx = x - 119.5, dy = y - 119.5;
            out1 += sqrt(dx * dx + dy * dy) > 100 && memcmp(&s_fb[(y * 240 + x) * 2], &idle[(y * 240 + x) * 2], 2);
        }
    }
    check(b1 == 0 && b2 == 0 && wd1 == 0 && out1 == 0, "P5 coin: the result fits: glyph pixels outside r <= 100 or on "
          "the 0 degree wedge: 1P %d, 2P %d; the 1P frame differs from idle on the wedge %d px, outside r 100 %d px",
          b1, b2, wd1, out1);
    dump("p5-coin-1p-heads");
    devcmd_ui_coin_next(1);
    tap(120, 120);
    run_ms(1000);
    check(strstr(boxes(), "\"coin\":\"tails\"") != NULL, "P5 coin: a second tap re-flips (tails)");
    // 2P: P2 goes first, its half tinted at 35 %, the 0 degree wedge's fill unchanged
    app_toggle_players();
    ui_show_screen("coin");
    run_ms(50);
    frame();
    memcpy(idle, s_fb, sizeof(s_fb));
    devcmd_ui_coin_next(1);
    tap(120, 120);
    run_ms(1000);
    frame();
    int wd2 = p5_wedge_diff(idle);
    uint16_t right = px(200, 200), left = px(40, 200);
    check(strstr(boxes(), "\"coin\":\"p2\"") != NULL && wd2 == 0 && right != rgb565(TH_VOID) &&
          left == rgb565(TH_VOID), "P5 coin: 2P P2 goes first: the right half tinted (%04X), the left void (%04X), the "
          "wedge's fill unchanged (%d px differ)", right, left, wd2);
    dump("p5-coin-2p-p2");
    // 2P legibility (release plan R1.1): the player colour is a background colour, so the result must read on any
    // choice: the palette, black (the default), white, mid grey and the owner's 070A14 / 10FF00, for P1 and for P2.
    // P1/P2 is 34 px bold (WCAG large text, 3:1); GOES FIRST is held to 4.5:1.
    {
        static const uint32_t extra[] = { 0x000000u, 0xFFFFFFu, 0x777777u, 0x808080u, 0x070A14u, 0x10FF00u,
                                          0xFF0000u, 0x0000FFu, 0xFFFF00u };
        uint32_t keep0 = app_settings()->color[0], keep1 = app_settings()->color[1];
        int n = 0, bad = 0;
        char first_bad[96] = "";
        for (int i = 0; i < CL_PALETTE_COUNT + (int)(sizeof(extra) / sizeof(extra[0])); i++) {
            uint32_t c = i < CL_PALETTE_COUNT ? cl_palette[i].rgb : extra[i - CL_PALETTE_COUNT];
            for (int p = 0; p < 2; p++) {
                app_set_color(p, c);
                app_set_color(!p, 0x404040u);
                devcmd_ui_coin_next(p);
                tap(120, 120);
                run_ms(1000);
                frame();
                if (c == 0x070A14u && p == 0) {
                    dump("p5-coin-2p-p1-dark");   // the owner's P1 colour
                }
                uint32_t ink = cl_digit_colour(c);
                uint16_t tp = px(p ? 200 : 40, 200);   // the tinted half, away from the text
                uint32_t tint = (uint32_t)(((tp >> 11) & 31) * 255 / 31) << 16 | (uint32_t)(((tp >> 5) & 63) * 255 / 63) << 8 |
                                (uint32_t)((tp & 31) * 255 / 31);
                bool fill = px(86, 120) == rgb565(c) && px(154, 120) == rgb565(c);
                bool rim = count(76, 164, 76, 164, TH_CYAN) > 150;
                bool txt = count(95, 145, 100, 140, ink) > 40 && cl_contrast(ink, c) >= 3.0;
                bool goes = count(55, 119, 168, 192, TH_TEXT) > 30 && count(120, 185, 168, 192, TH_TEXT) > 30 &&
                            cl_contrast(TH_TEXT, tint) >= 4.5 && cl_contrast(TH_TEXT, TH_VOID) >= 4.5;
                n++;
                if (!(fill && rim && txt && goes)) {
                    if (!bad++) {
                        snprintf(first_bad, sizeof(first_bad), "%06lX P%d fill %d rim %d text %d goes %d",
                                 (unsigned long)c, p + 1, fill, rim, txt, goes);
                    }
                }
            }
        }
        app_set_color(0, keep0);
        app_set_color(1, keep1);
        check(bad == 0, "P5 coin: 2P legible for every colour: the disc in the player's colour with a cyan rim, P1/P2 "
              "in its auto-contrast colour (>= 3:1, WCAG large text: no ink beats 4.5:1 on mid grey), GOES FIRST in TH_TEXT on void and on the tint (%d of %d bad%s%s)",
              bad, n, bad ? ", first " : "", first_bad);
        devcmd_ui_coin_next(1);
        tap(120, 120);
        run_ms(1000);
    }
    // 20 random flips (informative): both results come up
    devcmd_ui_coin_next(-1);
    int n1 = 0, n2 = 0;
    for (int i = 0; i < 20; i++) {
        tap(120, 120);
        run_ms(1000);
        n1 += strstr(boxes(), "\"coin\":\"p1\"") != NULL;
        n2 += strstr(boxes(), "\"coin\":\"p2\"") != NULL;
    }
    check(n1 + n2 == 20 && n1 > 0 && n2 > 0, "P5 coin: 20 random flips: P1 %d, P2 %d", n1, n2);
    tap(120, 50);   // < MENU
    check(screen_is("menu"), "P5 coin: MENU goes back to the menu");
    ui_show_screen("coin");
    run_ms(50);
    check(strstr(boxes(), "\"coin\":\"idle\"") != NULL, "P5 coin: shown again it is idle (the result is not kept)");
    app_reset();
    app_toggle_players();
}

static void p5_tests(void)
{
    p5_undo_tests();
    p5_history_tests();
    p5_coin_tests();
    app_reset();
    app_set_start_life(0, 0);
    ui_show_screen("counter");
    run_ms(1600);
}
