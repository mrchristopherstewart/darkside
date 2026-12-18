// Release plan R4 (docs/RELEASE-PLAN.md "R4: product polish"): System's centre lines, in the dev and the release build
// alike. Included by sim_main.c before the dev and release checks (sim_r2.inc's centre fit uses r4_widest_version).
// The version line is PROJECT_VER in both builds (firmware\version.txt; run_sim.ps1 passes it to the
// esp_app_get_description stub). The third line is "DEV BUILD" in amber in a dev build and "OFL fonts" in a release
// build. Both are read from the frame itself (r4_shows), so the release build needs no hook; the dev build also checks
// ui_system_version / ui_system_about. Check names start "R4 "; the dump is r4-system.

#if CONFIG_LIFEPUCK_DEV_BUILD
#define R4_DEV 1
#define R4_ABOUT "DEV BUILD"
#define R4_ABOUT_INK TH_AMBER
#else
#define R4_DEV 0
#define R4_ABOUT "OFL fonts"
#define R4_ABOUT_INK TH_DIM
#endif

// The widest plausible version line in TH_MICRO: "D.DD.DD-rcDD" with D the digit whose glyph has the widest ink (its
// box_w; the first such digit from '0' on a tie).
static void r4_widest_version(char *out, size_t len)
{
    char w = '0';
    int wbox = -1;
    for (char d = '0'; d <= '9'; d++) {
        lv_font_glyph_dsc_t g;
        if (lv_font_get_glyph_dsc(TH_MICRO, &g, (uint32_t)d, 0) && g.box_w > wbox) {
            wbox = g.box_w;
            w = d;
        }
    }
    snprintf(out, len, "%c.%c%c.%c%c-rc%c%c", w, w, w, w, w, w, w);
}

// Ink width a TH_MICRO line centred on x 120 at this baseline may have and stay inside r 38 of (119.5, 119.5): the
// chord at the glyph row farthest from the centre (the line's top or bottom).
static int r4_max_width(int baseline)
{
    const lv_font_t *f = TH_MICRO;
    double top = baseline - (f->line_height - f->base_line), bot = baseline + f->base_line;
    double dy = fabs(top - 119.5) > fabs(bot - 119.5) ? fabs(top - 119.5) : fabs(bot - 119.5);
    return (int)(2 * sqrt(38.0 * 38.0 - dy * dy));
}

static uint32_t r4_rgb(uint16_t v)   // an RGB565 panel pixel as 0xRRGGBB
{
    return (uint32_t)(((v >> 11) & 31) * 255 / 31) << 16 | (uint32_t)(((v >> 5) & 63) * 255 / 63) << 8 |
           (uint32_t)((v & 31) * 255 / 31);
}

// Does the frame show txt in TH_MICRO, centred on x 120 at this baseline, in this ink on the disc? The glyphs are
// placed as th_text places them; every fully inked glyph pixel must be the ink, and every pixel of the line's box that
// no glyph touches must be the disc (TH_PANEL), within r 36 (clear of the border's antialiasing at r 38..40). Returns
// the pixels that disagree.
static uint8_t s_r4_alpha[240 * 240];
static int s_r4_bx = -1, s_r4_by = -1, s_r4_ba;   // the first pixel that disagreed, and its alpha
static int r4_shows(int baseline, const char *txt, uint32_t ink)
{
    const lv_font_t *f = TH_MICRO;
    int w = th_text_width(f, 0, txt), pen = 120 - w / 2, x0 = pen - 2, x1 = pen + w + 2, bad = 0;
    int y0 = baseline - (f->line_height - f->base_line), y1 = baseline + f->base_line;
    memset(s_r4_alpha, 0, sizeof(s_r4_alpha));
    s_r4_bx = s_r4_by = -1;
    uint32_t i = 0;
    while (txt[i]) {
        uint32_t letter = _lv_txt_encoded_next(txt, &i);
        uint32_t j = i, next = txt[i] ? _lv_txt_encoded_next(txt, &j) : 0;
        lv_font_glyph_dsc_t g;
        if (lv_font_get_glyph_dsc(f, &g, letter, next) && g.box_w > 0) {
            const uint8_t *bm = lv_font_get_glyph_bitmap(g.resolved_font, letter);
            int gx = pen + g.ofs_x, gy = baseline - g.box_h - g.ofs_y, bpp = g.bpp;
            for (int r = 0; r < g.box_h; r++) {
                for (int c = 0; c < g.box_w; c++) {
                    int bit = (r * g.box_w + c) * bpp, al = (bm[bit >> 3] >> (8 - bpp - (bit & 7))) & ((1 << bpp) - 1);
                    int X = gx + c, Y = gy + r;
                    if (X >= 0 && X < 240 && Y >= 0 && Y < 240 && al > s_r4_alpha[Y * 240 + X]) {
                        s_r4_alpha[Y * 240 + X] = (uint8_t)(al == (1 << bpp) - 1 ? 255 : al);
                    }
                }
            }
        }
        pen += lv_font_get_glyph_width(f, letter, next);
    }
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            uint8_t a = s_r4_alpha[y * 240 + x];
            if ((a == 255 && px(x, y) != rgb565(ink)) || (a == 0 && hypot(x - 119.5, y - 119.5) <= 36 && px(x, y) != rgb565(TH_PANEL))) {
                if (!bad++) {
                    s_r4_bx = x;
                    s_r4_by = y;
                    s_r4_ba = a;
                }
            }
        }
    }
    return bad;
}

static void r4_tests(void)
{
    char wide[24];
    const char *ver = esp_app_get_description()->version;
    ui_show_screen("system");
    run_ms(30);
    frame();
    dump("r4-system");
    // the frame: the version line plain, and this build's third line in its ink (and not the other build's)
    int bv = r4_shows(128, ver, TH_DIM), ba = r4_shows(142, R4_ABOUT, R4_ABOUT_INK);
    int fx = s_r4_bx, fy = s_r4_by, fa = s_r4_ba;
    if (bv) {
        r4_shows(128, ver, TH_DIM);
        fx = s_r4_bx, fy = s_r4_by, fa = s_r4_ba;
    }
    int bo = r4_shows(142, R4_DEV ? "OFL fonts" : "DEV BUILD", R4_DEV ? TH_DIM : TH_AMBER);
    check(strcmp(ver, "") != 0 && bv == 0 && ba == 0 && bo > 0, "R4 frame (%s build): the version line shows "
          "PROJECT_VER '%s' plain (%d px off), the third line '%s' (%d px off; the other build's text %d px off)",
          R4_DEV ? "dev" : "release", ver, bv, R4_ABOUT, ba, bo);
    if (bv || ba) {
        printf("R4 frame: the first pixel off at (%d, %d), predicted alpha %d, shows 0x%04X\n", fx, fy, fa, px(fx, fy));
    }
#if CONFIG_LIFEPUCK_DEV_BUILD
    uint32_t ink = 0;
    const char *about = ui_system_about(&ink);
    check(strcmp(ui_system_version(), ver) == 0 && strcmp(about, R4_ABOUT) == 0 && ink == R4_ABOUT_INK,
          "R4 hooks: ui_system_version '%s', ui_system_about '%s' in 0x%06lX", ui_system_version(), about,
          (unsigned long)ink);
#endif
    // fits: the widest release version (the line, baseline 128) and both third lines (baseline 142)
    r4_widest_version(wide, sizeof(wide));
    int ww = th_text_width(TH_MICRO, 0, wide), wn = th_text_width(TH_MICRO, 0, ver);
    int wa = th_text_width(TH_MICRO, 0, "DEV BUILD"), wo = th_text_width(TH_MICRO, 0, "OFL fonts");
    int l1 = r4_max_width(128), l2 = r4_max_width(142);
    check(ww <= l1 && wn <= l1 && wa <= l2 && wo <= l2, "R4 fits: the widest version '%s' %d px and the shown '%s' %d px "
          "(at most %d px), DEV BUILD %d px and OFL fonts %d px (at most %d px): the centre disc's chord at each "
          "line's farthest row", wide, ww, ver, wn, l1, wa, wo, l2);
    // contrast: the third line's ink as the panel shows it against the disc beside it (below the text, r 32.5)
    uint32_t bg = r4_rgb(px(120, 152));
    double cr = cl_contrast(r4_rgb(rgb565(R4_ABOUT_INK)), bg);
    check(cr >= 4.5 && px(120, 152) == rgb565(TH_PANEL), "R4 contrast: '%s' 0x%06lX on the disc 0x%06lX: %.2f:1 "
          "(needs 4.5:1)", R4_ABOUT, (unsigned long)R4_ABOUT_INK, (unsigned long)bg, cr);
    ui_show_screen("counter");
    run_ms(30);
}
