// Release plan R2, "looks right for every choice" (docs/RELEASE-PLAN.md R2 "Colour" and "First boot"; the owner,
// 2026-12-11: "Go ahead and test for that then too. Everything should look good and right."). Included by sim_main.c
// after sim_p55.inc. Check names start "R2 " and dumps "r2-"; a failing spot dumps its first failing frame as
// r2-fail-<spot> (run_sim.ps1 stitches it to r2-fail-<spot>.png).
//
// Where a player colour reaches the screen (every `color[` in main/ui/*.c, 2026-12-11):
//   ui_counter.c:754  ui_counter_refresh -> ui_field_show: the digits and the 6/9 bar on the colour (cl_digit_colour);
//                     over the colour the delta chip, the timer pill and the battery plate (void at 88 %,
//                     TH_PLATE_OPA), the radial's 88 % and the confirm's 90 % scrims, and the timer-end alert's rim ring
//   ui_coin.c:53, 116 the 2P result: the tint (35 %) under GOES FIRST, the disc under P1 / P2
//   ui_screens.c:330, 349  the colour roller: its live-preview field under the plates (DONE, the arrows, the name, the
//                     P1 / P2 line), and the rim dots and the 2P edit outline drawn on the colour itself
//   ui_screens.c:650  History: each row's player dot (on void)
//   ui_counter.c:1191 the ui-boxes reply's digit-contrast reference (devcmd; nothing drawn)
// Every other screen and overlay must not change by one pixel with the colours (the invariance checks), so their text
// sits on void or panel only, and the token check covers it.
// Contrast (WCAG 2.x): text 24 px or larger 3:1, smaller text 4.5:1 (the brief's rule; Bold 22 is held to 4.5:1 as in
// P5's GOES FIRST); icons and non-text indicators 3:1 (WCAG 1.4.11). Dimmed controls (38 %, inert) are inactive
// components, exempt (WCAG 1.4.3). The ink is the token the code draws, and some pixels of exactly that colour must be
// on the screen there; the background is the pixel the panel gets beside the text, so a plate's blend over the colour
// is measured, not assumed.
// Fits: the A6 rules of tools/scripts/check_ui.py (chip, pill and plate inside r 112, 4 px clear of every number's
// worst-case ink, not overlapping, a 2P chip on its own side) plus each plate's text inside its plate; dial wedge texts
// as dial_text_fit; every other text by its glyph pixels against a zone (inside the glass or a disc, off the wedges),
// with no character missing from its font.

static const uint32_t s_r2_extra[] = {
    0x000000u,                // SETTINGS_COLOR_DEFAULT: first boot
    0xFFFFFFu, 0x777777u,     // white, mid grey (the worst case for white-or-ink digits)
    0x070A14u, 0x10FF00u,     // the owner's P1 / P2 (adjacent: 2P pairs colour i with i + 1)
    0xFF0000u, 0x0000FFu, 0xFFFF00u, 0x00FF00u, 0xFF00FFu, 0x00FFFFu, 0xFF8000u, 0x8000FFu,   // saturated customs
};
#define R2_NCOL (CL_PALETTE_COUNT + (int)(sizeof(s_r2_extra) / sizeof(s_r2_extra[0])))

static uint32_t r2_col(int i)
{
    i %= R2_NCOL;
    return i < CL_PALETTE_COUNT ? cl_palette[i].rgb : s_r2_extra[i - CL_PALETTE_COUNT];
}

// 1P: colour i. 2P: P1 colour i, P2 colour i + 1, so every colour is drawn on each half once in a sweep.
static void r2_colours(int players, int i)
{
    app_set_color(0, r2_col(i));
    app_set_color(1, r2_col(players == 2 ? i + 1 : i));
}

static void r2_players(int n)
{
    if (G()->players != n) {
        app_toggle_players();
    }
}

static uint32_t r2_rgb(uint16_t v)   // an RGB565 panel pixel as 0xRRGGBB
{
    return (uint32_t)(((v >> 11) & 31) * 255 / 31) << 16 | (uint32_t)(((v >> 5) & 63) * 255 / 63) << 8 |
           (uint32_t)((v & 31) * 255 / 31);
}

static uint32_t r2_at(int x, int y)
{
    return r2_rgb(px(x, y));
}

static double r2_cr(uint32_t ink, uint32_t bg)   // the token as the panel shows it, against a panel pixel
{
    return cl_contrast(r2_rgb(rgb565(ink)), bg);
}

// The worse of two background samples (a plate over the 2P seam has P1's colour on one side, P2's on the other).
static double r2_cr2(uint32_t ink, int x1, int y1, int x2, int y2)
{
    double a = r2_cr(ink, r2_at(x1, y1)), b = r2_cr(ink, r2_at(x2, y2));
    return a < b ? a : b;
}

// ---------- the contrast accumulator: one spot over every render ----------
typedef struct {
    const char *tag;   // r2-fail-<tag>
    double need, worst;
    int n, bad;
    char fails[300];
} r2_acc_t;

static void r2_acc_init(r2_acc_t *a, const char *tag, double need)
{
    memset(a, 0, sizeof(*a));
    a->tag = tag;
    a->need = need;
    a->worst = 99.0;
}

// One render of a spot: drawn = its ink is on the screen there; c = its contrast against what is under it.
static void r2_acc(r2_acc_t *a, bool drawn, double c, const char *fmt, ...)
{
    a->n++;
    a->worst = c < a->worst ? c : a->worst;
    if (drawn && c >= a->need) {
        return;
    }
    if (a->bad++ == 0) {
        char nm[64];
        snprintf(nm, sizeof(nm), "r2-fail-%s", a->tag);
        dump(nm);
    }
    size_t l = strlen(a->fails);
    if (a->bad <= 8 && l + 60 < sizeof(a->fails)) {
        va_list ap;
        va_start(ap, fmt);
        l += (size_t)snprintf(a->fails + l, sizeof(a->fails) - l, "%s", a->bad > 1 ? "; " : "");
        vsnprintf(a->fails + l, sizeof(a->fails) - l, fmt, ap);
        va_end(ap);
        l = strlen(a->fails);
        snprintf(a->fails + l, sizeof(a->fails) - l, " %.2f%s", c, drawn ? "" : " (ink not drawn)");
    }
}

static void r2_acc_check(const r2_acc_t *a, const char *what)
{
    check(a->bad == 0 && a->n > 0, "R2 %s: %d renders, worst %.2f:1 (needs %.1f:1)%s%s%s", what, a->n, a->worst, a->need,
          a->bad ? "; FAILS: " : "", a->fails, a->bad > 8 ? " ..." : "");
}

// ---------- fits: glyph pixels against a zone ----------
typedef struct {
    double rmin, rmax;        // inked pixels at rmin..rmax from the glass centre (119.5, 119.5)
    int a0, a1;               // and at compass a0..a1 (a0 == a1: any angle)
    int xmin, xmax, ymin, ymax;
    int avoid[6], navoid;     // and off these dial wedges (r 44..112, +-30 degrees)
    double hx, hy, hr;        // and outside this disc (hr 0: none)
} r2_zone_t;

static r2_zone_t r2_zone(double rmax)
{
    r2_zone_t z = { 0, rmax, 0, 0, 0, 239, 0, 239, { 0 }, 0, 0, 0, 0 };
    return z;
}

static bool r2_in_zone(const r2_zone_t *z, int x, int y)
{
    double dx = x - 119.5, dy = y - 119.5, r = sqrt(dx * dx + dy * dy);
    if (r < z->rmin || r > z->rmax || x < z->xmin || x > z->xmax || y < z->ymin || y > z->ymax) {
        return false;
    }
    if (z->a0 == z->a1 && z->navoid == 0) {
        return !(z->hr > 0 && hypot(x - z->hx, y - z->hy) < z->hr);
    }
    double th = fmod(atan2(dx, -dy) * 180 / M_PI + 360.0, 360.0);
    if (z->a0 != z->a1 && !(z->a0 <= z->a1 ? th >= z->a0 && th <= z->a1 : th >= z->a0 || th <= z->a1)) {
        return false;
    }
    for (int k = 0; k < z->navoid; k++) {
        double d = fabs(fmod(th - z->avoid[k] + 540.0, 360.0) - 180.0);
        if (r >= 44 && r <= 112 && d <= 30) {
            return false;
        }
    }
    return !(z->hr > 0 && hypot(x - z->hx, y - z->hy) < z->hr);
}

static int s_r2_min_alpha;   // glyph pixels below this alpha (0..255) are not ink (0: any; check_counter.py: 32)

// The glyphs of txt placed as th_text places them (align -1: left edge at x, 0: centred on x, 1: right edge at x;
// baseline y). box: their inked bounding box (x0, y0, x1, y1; x0 > x1: nothing inked). Returns the inked pixels outside
// the zone; *missing: characters the font has no glyph for.
static int r2_text(const lv_font_t *f, int ls, int x, int baseline, int align, const char *txt, const r2_zone_t *z,
                   int box[4], int *missing)
{
    int w = th_text_width(f, ls, txt);
    int pen = align < 0 ? x : align > 0 ? x - w : x - w / 2, out = 0;
    box[0] = box[1] = 9999;
    box[2] = box[3] = -9999;
    *missing = 0;
    uint32_t i = 0;
    while (txt[i]) {
        uint32_t letter = _lv_txt_encoded_next(txt, &i);
        uint32_t j = i, next = txt[i] ? _lv_txt_encoded_next(txt, &j) : 0;
        lv_font_glyph_dsc_t g;
        if (!lv_font_get_glyph_dsc(f, &g, letter, next) || g.resolved_font == NULL) {
            (*missing)++;
        } else if (g.box_w > 0) {
            const uint8_t *bm = lv_font_get_glyph_bitmap(g.resolved_font, letter);
            int gx = pen + g.ofs_x, gy = baseline - g.box_h - g.ofs_y, bpp = g.bpp;
            for (int r = 0; r < g.box_h; r++) {
                for (int c = 0; c < g.box_w; c++) {
                    int bit = (r * g.box_w + c) * bpp, al = (bm[bit >> 3] >> (8 - bpp - (bit & 7))) & ((1 << bpp) - 1);
                    if (al == 0 || al * 255 / ((1 << bpp) - 1) < s_r2_min_alpha) {
                        continue;
                    }
                    int X = gx + c, Y = gy + r;
                    box[0] = X < box[0] ? X : box[0];
                    box[1] = Y < box[1] ? Y : box[1];
                    box[2] = X > box[2] ? X : box[2];
                    box[3] = Y > box[3] ? Y : box[3];
                    out += !r2_in_zone(z, X, Y);
                }
            }
        }
        pen += lv_font_get_glyph_width(f, letter, next) + ls;
    }
    return out;
}

typedef struct {
    int n, bad;
    char fails[400];
} r2_fit_t;

static void r2_fit_fail(r2_fit_t *a, const char *fmt, ...)
{
    a->bad++;
    size_t l = strlen(a->fails);
    if (a->bad <= 6 && l + 80 < sizeof(a->fails)) {
        va_list ap;
        va_start(ap, fmt);
        l += (size_t)snprintf(a->fails + l, sizeof(a->fails) - l, "%s", a->bad > 1 ? "; " : "");
        vsnprintf(a->fails + l, sizeof(a->fails) - l, fmt, ap);
        va_end(ap);
    }
}

// One text: every inked pixel in the zone and every character in the font.
static void r2_fit(r2_fit_t *a, const lv_font_t *f, int ls, int x, int baseline, int align, const char *txt,
                   const r2_zone_t *z, int box[4])
{
    int miss, out = r2_text(f, ls, x, baseline, align, txt, z, box, &miss);
    a->n++;
    if (out || miss) {
        r2_fit_fail(a, "'%s' %d px outside, %d glyphs missing", txt, out, miss);
    }
}

static void r2_fit_check(const r2_fit_t *a, const char *what)
{
    check(a->bad == 0 && a->n > 0, "R2 %s: %d texts / rules, each must fit%s%s%s", what, a->n, a->bad ? "; FAILS: " : "",
          a->fails, a->bad > 6 ? " ..." : "");
}

// dial_text_fit's rule for the screen on show (every wedge text wholly on its wedge), and its glyphs in their fonts.
static void r2_dial_fit(r2_fit_t *a, const char *screen)
{
    ui_show_screen(screen);
    run_ms(30);
    const ui_dial_t *d = devcmd_ui_dial_of(ui_current());
    if (d == NULL || !d->draw_wedges) {
        r2_fit_fail(a, "%s: no wedges", screen);
        return;
    }
    r2_zone_t any = r2_zone(999);
    for (int k = 0; k < 6; k++) {
        const ui_dial_item_t *it = &d->item[k];
        if (it->angle < 0) {
            continue;
        }
        int lx, ly, box[4], miss;
        th_pt(77, it->angle, &lx, &ly);
        bool icon = it->icon != IC_NONE;
        const struct { const lv_font_t *f; int ls, y; const char *t; } tx[3] = {
            { it->label_font ? it->label_font : TH_LABEL, it->label_ls, ly + (icon ? 14 : 5), it->label },
            { TH_MICRO, it->sub_ls, ly + (icon ? 26 : it->big[0] ? 20 : 18), it->sub[0] ? it->sub : NULL },
            { TH_STEP, 0, ly + 7, it->big[0] ? it->big : NULL } };
        for (int j = 0; j < 3; j++) {
            if (!tx[j].t) {
                continue;
            }
            double worst = 0;
            int n = text_outside(tx[j].f, tx[j].ls, lx, tx[j].y, tx[j].t, it->angle, &worst);
            r2_text(tx[j].f, tx[j].ls, lx, tx[j].y, 0, tx[j].t, &any, box, &miss);
            a->n++;
            if (n || miss) {
                if (!a->bad) {
                    char nm[48];
                    snprintf(nm, sizeof(nm), "r2-fail-dial-%s", screen);
                    dump(nm);
                }
                r2_fit_fail(a, "%s '%s' %d px off its wedge (%.1f px), %d glyphs missing", screen, tx[j].t, n, worst, miss);
            }
        }
    }
}

// Pixels of exactly `ink` in the annulus r0..r1 around the glass centre: a centre text that spills over its disc.
static int r2_ring_px(double r0, double r1, uint32_t ink)
{
    uint16_t c = rgb565(ink);
    int n = 0;
    for (int y = 0; y < 240; y++) {
        for (int x = 0; x < 240; x++) {
            double r = hypot(x - 119.5, y - 119.5);
            n += r >= r0 && r <= r1 && px(x, y) == c;
        }
    }
    return n;
}

// ---------- the counter's ui-boxes (devcmd JSON) ----------
static bool r2_el(const char *bj, const char *key, int b[4], char *text, size_t tl)
{
    char k[40];
    snprintf(k, sizeof(k), "\"%s\":{\"visible\":", key);
    const char *s = strstr(bj, k);
    b[0] = b[1] = b[2] = b[3] = 0;
    if (text) {
        text[0] = '\0';
    }
    if (!s) {
        return false;
    }
    s += strlen(k);
    bool vis = strncmp(s, "true", 4) == 0;
    const char *e = strchr(s, '}'), *t = strstr(s, "\"text\":\""), *bx = strstr(s, "\"box\":[");
    if (text && t && e && t < e) {
        t += 8;
        size_t n = 0;
        while (t[n] && t[n] != '"' && n + 1 < tl) {
            text[n] = t[n];
            n++;
        }
        text[n] = '\0';
    }
    if (bx && e && bx < e) {
        sscanf(bx + 7, "%d,%d,%d,%d", &b[0], &b[1], &b[2], &b[3]);
    }
    return vis;
}

static bool r2_inside(const int b[4], double r)
{
    for (int i = 0; i < 4; i++) {
        double x = b[0] + (i & 1 ? b[2] : 0), y = b[1] + (i & 2 ? b[3] : 0);
        if (hypot(x - 120.0, y - 120.0) > r + 1e-9) {
            return false;
        }
    }
    return true;
}

// The timer pill's font as draw_timer picks it for text t in a pill w wide: SemiBold 12 for the compact "1h40", and
// for "10h".."100h" and "TIME" where SemiBold 15 does not fit (clear of the bars from x 13, 3 px inside the right end).
static const lv_font_t *r2_pill_font(const char *t, int w)
{
    const char *h = strchr(t, 'h');
    int tw = th_text_width(TH_LABEL, 0, t), l = w / 2 + 5 - tw / 2;
    bool fits = l >= 13 && l + tw <= w - 3;
    return (h && (h[1] || !fits)) || (strcmp(t, "TIME") == 0 && !fits) ? TH_MICRO : TH_LABEL;
}

// The label under o that shows txt (NULL: none): what the firmware actually drew it with.
static lv_obj_t *r2_label(lv_obj_t *o, const char *txt)
{
    if (lv_obj_check_type(o, &lv_label_class) && strcmp(lv_label_get_text(o), txt) == 0) {
        return o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) {
        lv_obj_t *l = r2_label(lv_obj_get_child(o, (int32_t)i), txt);
        if (l) {
            return l;
        }
    }
    return NULL;
}

static int r2_label_ls(const char *txt)   // -99: no label shows txt
{
    lv_obj_t *l = r2_label(lv_scr_act(), txt);
    return l ? lv_obj_get_style_text_letter_space(l, LV_PART_MAIN) : -99;
}

// The A6 rules on the counter on show (check_ui.py a6), and each shown plate's text inside its plate.
static void r2_a6(r2_fit_t *a, const char *label)
{
    const char *bj = boxes();
    int ink[2][4], ni = 0, players = strstr(bj, "\"players\":2") ? 2 : 1;
    for (const char *s = strstr(bj, "\"number\":["); s && ni < 2 && (s = strstr(s, "\"ink\":[")) != NULL; s += 7) {
        sscanf(s + 7, "%d,%d,%d,%d", &ink[ni][0], &ink[ni][1], &ink[ni][2], &ink[ni][3]);
        ni++;
    }
    static const char *const keys[3] = { "chip", "timer", "battery" };
    int b[3][4];
    bool vis[3];
    char t[3][16];
    bool small = strstr(bj, "\"chip_small\":true") != NULL, p2chip = strstr(bj, "\"chip_player\":2") != NULL;
    bool bars = G()->timer.state == GAME_TIMER_PAUSED && G()->timer.remaining_s > 0;
    for (int k = 0; k < 3; k++) {
        vis[k] = r2_el(bj, keys[k], b[k], t[k], sizeof(t[k]));
        if (!vis[k]) {
            continue;
        }
        a->n++;
        bool in = r2_inside(b[k], 112), apart = true, side = true, fit = true;
        for (int i = 0; i < ni; i++) {
            apart &= b[k][0] + b[k][2] - 1 + 4 < ink[i][0] || b[k][0] > ink[i][2] + 4 ||
                     b[k][1] + b[k][3] - 1 + 4 < ink[i][1] || b[k][1] > ink[i][3] + 4;
        }
        int tw = 0, l = 0;
        if (k == 0) {   // the chip's label, centred in its 1 px border: 1 px of air each side at least
            side = players == 1 || (p2chip ? b[0][0] >= 122 : b[0][0] + b[0][2] <= 118);
            // R2: letter spacing -1 only where 0 does not fit, as drawn (the label found on the screen by its text)
            const lv_font_t *f = small ? TH_LABEL_B : TH_STEP;
            tw = th_text_width(f, 0, t[0]);
            int want = tw + 4 <= b[0][2] ? 0 : -1, ls = r2_label_ls(t[0]);
            fit = ls == want && th_text_width(f, want, t[0]) + 4 <= b[0][2];
            tw = th_text_width(f, want, t[0]);
        } else if (k == 1) {   // the pill's label at w / 2 + 5 - tw / 2: clear of the pause bars (x 6..11) when shown
            const lv_font_t *f = r2_pill_font(t[1], b[1][2]);
            lv_obj_t *pl = r2_label(lv_scr_act(), t[1]);   // and drawn in that font
            tw = th_text_width(f, 0, t[1]);
            l = b[1][2] / 2 + 5 - tw / 2;
            fit = l >= (bars ? 13 : 3) && l + tw <= b[1][2] - 3 && pl &&
                  lv_obj_get_style_text_font(pl, LV_PART_MAIN) == f;
        } else if (t[2][0]) {   // % mode: centred on x 116, inside the plate's inner columns 101..131 (the bolt 132)
            tw = th_text_width(TH_MICRO, 0, t[2]);
            l = 116 - tw / 2;
            fit = l >= 101 && l + tw <= 131;
        }
        if (!(in && apart && side && fit)) {
            if (!a->bad) {
                dump("r2-fail-a6");
            }
            r2_fit_fail(a, "%s %s [%d,%d,%d,%d] '%s': inside r 112 %d, 4 px from the ink %d, own side %d, text %d px fits %d",
                        label, keys[k], b[k][0], b[k][1], b[k][2], b[k][3], t[k], in, apart, side, tw, fit);
        }
    }
    for (int i = 0; i < 3; i++) {
        for (int j = i + 1; j < 3; j++) {
            if (vis[i] && vis[j] && b[i][0] < b[j][0] + b[j][2] && b[j][0] < b[i][0] + b[i][2] &&
                    b[i][1] < b[j][1] + b[j][3] && b[j][1] < b[i][1] + b[i][3]) {
                r2_fit_fail(a, "%s %s and %s overlap", label, keys[i], keys[j]);
            }
        }
    }
}

// =====================================================================================================================
// 1. Colour: the counter
// =====================================================================================================================
static const char *r2_lab(int players, int p)   // "1P 00E5FF" / "2P P2 00E5FF"
{
    static char b[4][32];
    static int k;
    k = (k + 1) & 3;
    if (players == 2) {
        snprintf(b[k], sizeof(b[k]), "2P P%d %06lX", p + 1, (unsigned long)S()->color[p]);
    } else {
        snprintf(b[k], sizeof(b[k]), "1P %06lX", (unsigned long)S()->color[0]);
    }
    return b[k];
}

static void r2_counter_chip(void)
{
    r2_acc_t dig, plus, minus;
    r2_acc_init(&dig, "digits", 3.0);
    r2_acc_init(&plus, "chip-plus", 4.5);
    r2_acc_init(&minus, "chip-minus", 4.5);
    app_set_battery_mode(0);
    app_timer_enable(false);
    ui_show_screen("counter");
    for (int players = 1; players <= 2; players++) {
        r2_players(players);
        for (int i = 0; i < R2_NCOL; i++) {
            r2_colours(players, i);
            set_life_direct(0, 20);
            set_life_direct(1, 20);
            run_ms(1600);
            frame();
            for (int p = 0; p < players; p++) {
                const cl_geom_t *g = cl_geom(players == 2 ? (p ? CL_2P_RIGHT : CL_2P_LEFT) : CL_1P, CL_DD);
                uint32_t d = cl_digit_colour(S()->color[p]);
                int n = count(g->ink[0], g->ink[2], g->ink[1], g->ink[3], d);
                r2_acc(&dig, n > 400, r2_cr(d, r2_at(players == 2 ? (p ? 200 : 40) : 120, 14)), "%s",
                       r2_lab(players, p));
            }
            for (int p = 0; p < players; p++) {
                for (int s = 0; s < 2; s++) {
                    tap(players == 2 ? (p ? 180 : 60) : 120, s ? 180 : 60);   // +1 / -1: the chip over this half
                    int b[4];
                    char t[16];
                    bool vis = r2_el(boxes(), "chip", b, t, sizeof(t));
                    uint32_t ink = s ? TH_MAGENTA : TH_CYAN;
                    frame();
                    int n = vis ? count(b[0] + 8, b[0] + b[2] - 9, b[1] + 3, b[1] + b[3] - 4, ink) : 0;
                    r2_acc(s ? &minus : &plus, n >= 8, r2_cr(ink, r2_at(b[0] + 4, b[1] + b[3] / 2)), "%s",
                           r2_lab(players, p));
                    run_ms(1600);
                }
            }
        }
    }
    r2_acc_check(&dig, "counter digits (lp_digits, 98 px and up) in cl_digit_colour on every colour");
    r2_acc_check(&plus, "counter chip '+1' (TH_CYAN, Bold 22) on its plate over every colour");
    r2_acc_check(&minus, "counter chip '-1' (TH_MAGENTA, Bold 22) on its plate over every colour");
}

// The timer pill and the battery plate: three passes (running TH_TEXT with 85 % lime; running <= 60 s amber with 25 %
// amber; paused TH_DIM with its bars, and 9 % red), each over every colour; in % mode (the text) and bar mode (the
// segments).
static void r2_counter_plates(void)
{
    static const struct { int pct; uint32_t bcol; uint32_t tcol; const char *n; } ps[3] = {
        { 85, TH_LIME, TH_TEXT, "running" }, { 25, TH_AMBER, TH_AMBER, "last minute" }, { 9, TH_RED, TH_DIM, "paused" } };
    r2_acc_t tt[3], bt[3], sg[3], bars;
    static const char *const ttag[3] = { "pill-text", "pill-amber", "pill-dim" };
    static const char *const btag[3] = { "batt-lime", "batt-amber", "batt-red" };
    static const char *const stag[3] = { "seg-lime", "seg-amber", "seg-red" };
    for (int k = 0; k < 3; k++) {
        r2_acc_init(&tt[k], ttag[k], 4.5);
        r2_acc_init(&bt[k], btag[k], 4.5);
        r2_acc_init(&sg[k], stag[k], 3.0);
    }
    r2_acc_init(&bars, "pill-bars", 3.0);
    ui_show_screen("counter");
    for (int players = 1; players <= 2; players++) {
        r2_players(players);
        set_life_direct(0, 20);
        set_life_direct(1, 20);
        for (int k = 0; k < 3; k++) {
            app_set_battery_mode(2);
            p53_pct(ps[k].pct, 12000);   // the plate shows the average
            if (p53_up()) {
                tap(120, 60);            // the 10 % warning (pass 3): dismissed, the tap swallowed
            }
            if (k == 0) {
                app_timer_enable(true);
                app_timer_set_duration(3600);
                app_timer_toggle();
            } else if (k == 1) {
                app_timer_set_duration(50);   // pauses it
                app_timer_toggle();
            } else {
                app_timer_toggle();           // paused part-way: TH_DIM and the bars
            }
            run_ms(1100);
            for (int i = 0; i < R2_NCOL; i++) {
                r2_colours(players, i);
                app_set_battery_mode(2);
                frame();
                int b[4];
                char t[16];
                bool tv = r2_el(boxes(), "timer", b, t, sizeof(t));
                int n = tv ? count(b[0] + 16, b[0] + b[2] - 4, b[1] + 2, b[1] + b[3] - 3, ps[k].tcol) : 0;
                double c = r2_cr2(ps[k].tcol, b[0] + 3, b[1] + 9, b[0] + b[2] - 5, b[1] + 9);
                r2_acc(&tt[k], n >= 8, c, "%s '%s'", r2_lab(players, 0), t);
                if (k == 2) {
                    int nb = count(b[0] + 6, b[0] + 13, b[1] + 5, b[1] + 14, TH_DIM);
                    r2_acc(&bars, nb >= 16, r2_cr(TH_DIM, r2_at(b[0] + 3, b[1] + 9)), "%s", r2_lab(players, 0));
                }
                n = count(101, 130, 220, 227, ps[k].bcol);
                r2_acc(&bt[k], n >= 4, r2_cr2(ps[k].bcol, 102, 224, 137, 224), "%s", r2_lab(players, 0));
                app_set_battery_mode(1);
                frame();
                n = count(104, 131, 221, 227, ps[k].bcol);
                r2_acc(&sg[k], n >= 20, r2_cr2(ps[k].bcol, 102, 224, 137, 224), "%s", r2_lab(players, 0));
            }
        }
        app_timer_enable(false);
    }
    app_set_battery_mode(0);
    devcmd_battery_fake_pct(-1);
    for (int k = 0; k < 3; k++) {
        char w[120];
        snprintf(w, sizeof(w), "counter timer pill text %s (%s, SemiBold 15) on its plate over every colour", ps[k].n,
                 k == 0 ? "TH_TEXT" : k == 1 ? "TH_AMBER" : "TH_DIM");
        r2_acc_check(&tt[k], w);
    }
    r2_acc_check(&bars, "counter timer pill pause bars (TH_DIM, icon) on their plate over every colour");
    for (int k = 0; k < 3; k++) {
        char w[120];
        snprintf(w, sizeof(w), "counter battery %% text %d%% (%s, SemiBold 12) on its plate over every colour", ps[k].pct,
                 k == 0 ? "lime" : k == 1 ? "amber" : "red");
        r2_acc_check(&bt[k], w);
        snprintf(w, sizeof(w), "counter battery bar segments at %d%% (%s, non-text) on their plate over every colour",
                 ps[k].pct, k == 0 ? "lime" : k == 1 ? "amber" : "red");
        r2_acc_check(&sg[k], w);
    }
}

// The timer-end alert: its rim ring (non-text) on the colour, and the pill's red TIME on its plate.
static void r2_counter_alert(void)
{
    r2_acc_t ring, time;
    r2_acc_init(&ring, "alert-ring", 3.0);
    r2_acc_init(&time, "pill-time", 4.5);
    ui_show_screen("counter");
    for (int players = 1; players <= 2; players++) {
        r2_players(players);
        for (int i = 0; i < R2_NCOL; i++) {
            r2_colours(players, i);
            set_life_direct(0, 20);
            set_life_direct(1, 20);
            app_timer_enable(true);
            app_timer_set_duration(2);
            app_timer_toggle();
            uint16_t red = rgb565(TH_RED);
            for (int ms = 0; ms < 4000 && !(px(62, 20) == red && px(177, 20) == red); ms += 10) {
                run_ms(10);
                frame();
            }
            // the ring at r 115 (330 and 30 degrees) against what is beside it at r 109 (its keyline, r 108..110; the
            // colour itself where there is none)
            bool on = px(62, 20) == red && px(177, 20) == red;
            double c1 = r2_cr(TH_RED, r2_at(65, 25)), c2 = r2_cr(TH_RED, r2_at(174, 25));
            r2_acc(&ring, on, c1 < c2 ? c1 : c2, "%s", r2_lab(players, c1 <= c2 ? 0 : 1));
            int b[4];
            char t[16];
            bool tv = r2_el(boxes(), "timer", b, t, sizeof(t));
            int n = tv ? count(b[0] + 16, b[0] + b[2] - 4, b[1] + 2, b[1] + b[3] - 3, TH_RED) : 0;
            r2_acc(&time, n >= 8 && strcmp(t, "TIME") == 0, r2_cr2(TH_RED, b[0] + 3, b[1] + 9, b[0] + b[2] - 5, b[1] + 9),
                   "%s", r2_lab(players, 0));
            tap(120, 60);   // the dismissing touch (swallowed)
            app_timer_enable(false);
        }
    }
    r2_acc_check(&ring, "timer-end alert rim ring (TH_RED, non-text) against every colour");
    r2_acc_check(&time, "timer-end pill TIME (TH_RED, SemiBold 15) on its plate over every colour");
}

// The radial (88 % scrim) and the hold-to-confirm (90 % scrim) over the colour.
static void r2_counter_overlays(void)
{
    r2_acc_t can, ttl, sub, hint;
    r2_acc_init(&can, "radial-cancel", 4.5);
    r2_acc_init(&ttl, "confirm-title", 4.5);
    r2_acc_init(&sub, "confirm-sub", 4.5);
    r2_acc_init(&hint, "confirm-hint", 4.5);
    ui_show_screen("counter");
    for (int players = 1; players <= 2; players++) {
        r2_players(players);
        for (int i = 0; i < R2_NCOL; i++) {
            app_reset();
            r2_colours(players, i);
            run_ms(50);
            at(120, 120);
            run_ms(500);
            frame();
            bool open = ui_radial_open();
            int n = count(96, 144, 127, 140, TH_TEXT);
            r2_acc(&can, open && n >= 10, r2_cr2(TH_TEXT, 96, 132, 144, 132), "%s", r2_lab(players, 0));
            at(120, 120);
            run_ms(60);
            up();   // released in the centre: nothing
            tap(players == 2 ? 60 : 120, 60);   // something to lose
            drag(120, 120, 60, 180, 600);       // RESET: the confirm
            frame();
            bool conf = strcmp(ui_confirm_state(), "reset") == 0;
            n = count(40, 200, 28, 48, TH_TEXT);
            r2_acc(&ttl, conf && n >= 30, r2_cr2(TH_TEXT, 45, 45, 195, 45), "%s", r2_lab(players, 0));
            n = count(20, 220, 55, 67, TH_DIM);
            r2_acc(&sub, conf && n >= 10, r2_cr2(TH_DIM, 24, 60, 215, 60), "%s", r2_lab(players, 0));
            n = count(50, 190, 205, 217, TH_DIM);
            r2_acc(&hint, conf && n >= 10, r2_cr2(TH_DIM, 50, 205, 190, 205), "%s", r2_lab(players, 0));
            tap(120, 20);   // outside: cancelled
        }
    }
    app_reset();
    r2_acc_check(&can, "radial CANCEL (TH_TEXT, SemiBold 12) on its disc over the 88 % scrim over every colour");
    r2_acc_check(&ttl, "confirm title (TH_TEXT, Bold 22) on the 90 % scrim over every colour");
    r2_acc_check(&sub, "confirm sub-line (TH_DIM, SemiBold 12) on the 90 % scrim over every colour");
    r2_acc_check(&hint, "confirm 'tap outside to cancel' (TH_DIM, SemiBold 12) on the 90 % scrim over every colour");
}

// =====================================================================================================================
// 1. Colour: the colour roller, History's dots, the coin
// =====================================================================================================================
static void r2_colours_screen(void)
{
    r2_acc_t done, ok, arrow, name, sub, dot, outl;
    r2_acc_init(&done, "roller-done", 4.5);
    r2_acc_init(&ok, "roller-ok-icon", 3.0);
    r2_acc_init(&arrow, "roller-arrows", 3.0);
    r2_acc_init(&name, "roller-name", 4.5);
    r2_acc_init(&sub, "roller-player-line", 4.5);
    r2_acc_init(&dot, "roller-dot", 3.0);
    r2_acc_init(&outl, "roller-outline", 3.0);
    r2_acc_t spl;
    r2_acc_init(&spl, "roller-name-spill", 4.5);
    int nimg = 0;
    for (int k = 0; k < IMGSLOT_COUNT; k++) {
        nimg += images_state(k) == IMG_VALID;
    }
    for (int players = 1; players <= 2; players++) {
        r2_players(players);
        for (int i = 0; i < R2_NCOL; i++) {
            r2_colours(players, i);
            ui_show_screen("colours");
            run_ms(30);
            for (int ed = 0; ed < players; ed++) {
                if (ed) {
                    tap(120, 190);   // the player switch: P2's roller
                }
                frame();
                const char *lab = r2_lab(players, ed);
                int n = count(105, 155, 30, 46, TH_TEXT);
                r2_acc(&done, n >= 10, r2_cr2(TH_TEXT, 100, 22, 140, 22), "%s", lab);
                n = count(88, 108, 28, 48, TH_LIME);
                r2_acc(&ok, n >= 5, r2_cr(TH_LIME, r2_at(100, 22)), "%s", lab);
                n = count(22, 42, 110, 130, TH_TEXT);
                int n2 = count(198, 218, 110, 130, TH_TEXT);
                double c1 = r2_cr(TH_TEXT, r2_at(14, 120)), c2 = r2_cr(TH_TEXT, r2_at(226, 120));
                r2_acc(&arrow, n >= 5 && n2 >= 5, c1 < c2 ? c1 : c2, "%s", lab);
                int y0 = players == 2 ? 189 : 196, y1 = players == 2 ? 204 : 211;
                n = count(66, 174, y0, y1, TH_TEXT);
                r2_acc(&name, n >= 10, r2_cr2(TH_TEXT, 100, 189, 140, 189), "%s", lab);
                // name ink past the plate's ends (x 64..175) sits on the colour itself
                int spill = count(40, 63, y0, y1, TH_TEXT) + count(176, 199, y0, y1, TH_TEXT);
                double cs = r2_cr(TH_TEXT, r2_rgb(rgb565(S()->color[ed])));   // the bare colour (no image here)
                r2_acc(&spl, true, spill ? cs : 99.0, "%s (%d px)", lab, spill);
                if (players == 2) {
                    n = count(66, 174, 205, 217, TH_CYAN);
                    r2_acc(&sub, n >= 10, r2_cr2(TH_CYAN, 100, 189, 140, 189), "%s", lab);
                    // the 3 px edit outline on the edited half's inner edge, against the pixel beside it inside the
                    // half (its keyline; the half's colour where there is none)
                    int ox = ed ? 122 : 117, bx = ed ? 124 : 115;
                    r2_acc(&outl, px(ox, 60) == rgb565(TH_CYAN), r2_cr(TH_CYAN, r2_at(bx, 60)), "%s", lab);
                }
                // the selected rim dot (ui_screens.c col_draw): CUSTOM first when the colour is not in the palette
                uint32_t c = S()->color[ed];
                int k = cl_palette_index(c), nr = CL_PALETTE_COUNT + (k < 0) + nimg, sel = k < 0 ? 0 : k, x, y;
                double step = nr > 15 ? 98.0 / (nr - 1) : 7.0;
                th_pt(108, 180 + (sel - (nr - 1) / 2.0) * step, &x, &y);
                r2_acc(&dot, px(x - 1, y - 1) == rgb565(TH_CYAN), r2_cr(TH_CYAN, r2_at(x - 1, y + 4)), "%s", lab);
            }
        }
    }
    ui_show_screen("counter");
    r2_acc_check(&done, "roller DONE (TH_TEXT, Bold 15) on its plate over the preview");
    r2_acc_check(&ok, "roller OK icon (TH_LIME) on its plate over the preview");
    r2_acc_check(&arrow, "roller arrows (TH_TEXT icons) on their plates over the preview");
    r2_acc_check(&name, "roller colour name (TH_TEXT, Bold 15) on its plate over the preview");
    r2_acc_check(&spl, "roller colour name ink past its plate's ends (on the bare colour) still legible");
    r2_acc_check(&sub, "roller 2P 'P1 / P2 . tap to switch' (TH_CYAN, SemiBold 12) on its plate over the preview");
    r2_acc_check(&dot, "roller selected rim dot (TH_CYAN, non-text) on the player colour");
    r2_acc_check(&outl, "roller 2P edit outline (TH_CYAN, non-text) on the edited half's colour");
}

static void r2_history_dots(void)
{
    r2_acc_t dots;
    r2_acc_init(&dots, "history-dot", 3.0);
    uint32_t v = r2_rgb(rgb565(TH_VOID));
    for (int players = 1; players <= 2; players++) {
        r2_players(players);
        app_reset();
        app_set_start_life(0, 20);
        app_set_start_life(1, 20);
        ui_show_screen("counter");
        run_ms(50);
        tap(60, 60);
        run_ms(1300);
        tap(players == 2 ? 180 : 60, 60);
        run_ms(1300);
        tap(60, 180);
        run_ms(1300);
        ui_show_screen("history");
        run_ms(30);
        for (int i = 0; i < R2_NCOL; i++) {
            r2_colours(players, i);
            frame();
            for (int r = 0; r < 3; r++) {
                game_hist_row_t row;
                if (!game_hist_row(G(), r, &row)) {
                    continue;
                }
                int cy = 114 + r * 21 - 6, vis = 0;
                double best = 1.0;
                for (int y = cy - 6; y <= cy + 5; y++) {
                    for (int x = 38; x <= 49; x++) {
                        double c = cl_contrast(r2_at(x, y), v);
                        vis += c >= 3.0;
                        best = c > best ? c : best;
                    }
                }
                r2_acc(&dots, vis >= 8, best, "%s", r2_lab(players, row.player));
            }
        }
    }
    app_reset();
    ui_show_screen("counter");
    r2_acc_check(&dots, "History row dots (player colour, TH_TEXT 50 % rim) stand out from void, every colour");
}

static void r2_coin(void)
{
    r2_acc_t txt, goes;
    r2_acc_init(&txt, "coin-p", 3.0);
    r2_acc_init(&goes, "coin-goes-first", 4.5);
    r2_players(2);
    ui_show_screen("coin");
    run_ms(50);
    for (int i = 0; i < R2_NCOL; i++) {
        for (int p = 0; p < 2; p++) {
            app_set_color(p, r2_col(i));
            app_set_color(!p, r2_col(i + 1));
            devcmd_ui_coin_next(p);
            tap(120, 120);
            run_ms(1000);
            frame();
            uint32_t c = r2_col(i), ink = cl_digit_colour(c);
            int n = count(95, 145, 100, 140, ink);
            r2_acc(&txt, n > 40 && px(86, 120) == rgb565(c), r2_cr(ink, r2_at(86, 120)), "%s", r2_lab(2, p));
            n = count(55, 119, 168, 192, TH_TEXT) + count(120, 185, 168, 192, TH_TEXT);
            r2_acc(&goes, n > 60, r2_cr2(TH_TEXT, 40, 200, 200, 200), "%s", r2_lab(2, p));
        }
    }
    devcmd_ui_coin_next(-1);
    ui_show_screen("counter");
    r2_acc_check(&txt, "coin 2P P1 / P2 (Bold 34, auto-contrast) on the winner's disc, every colour");
    r2_acc_check(&goes, "coin 2P GOES FIRST (TH_TEXT, Bold 22) on the tint and on void, every colour");
}

// =====================================================================================================================
// 1. Colour: everything else must not change with the colours
// =====================================================================================================================
static void r2_inv(const char *what, int players, int mx0, int mx1, int my0, int my1)   // mask: pixels not compared
{
    static uint8_t ref[sizeof(s_fb)];
    r2_colours(players, 0);
    frame();
    memcpy(ref, s_fb, sizeof(ref));
    int bad = 0, worst = 0;
    for (int i = 1; i < R2_NCOL; i++) {
        r2_colours(players, i);
        frame();
        int d = 0;
        for (int y = 0; y < 240; y++) {
            for (int x = 0; x < 240; x++) {
                if (x >= mx0 && x <= mx1 && y >= my0 && y <= my1) {
                    continue;
                }
                d += memcmp(&s_fb[(y * 240 + x) * 2], &ref[(y * 240 + x) * 2], 2) != 0;
            }
        }
        if (d && !bad++) {
            char nm[64];
            snprintf(nm, sizeof(nm), "r2-fail-inv-%s-%dp", what, players);
            dump(nm);
        }
        worst = d > worst ? d : worst;
    }
    check(bad == 0, "R2 invariant %s %dP: %d other colours change no pixel (%d changed, up to %d px)", what, players,
          R2_NCOL - 1, bad, worst);
}

static void r2_invariance(void)
{
    static const char *const dials[] = { "menu", "setlife", "timer", "settings", "brightness", "autooff", "system",
                                         "coin", "wifi" };
    for (int players = 1; players <= 2; players++) {
        r2_players(players);
        for (size_t s = 0; s < sizeof(dials) / sizeof(dials[0]); s++) {
            ui_show_screen(dials[s]);
            run_ms(30);
            r2_inv(dials[s], players, -1, -1, -1, -1);
        }
        // History: everything but the dots' column
        app_reset();
        ui_show_screen("counter");
        run_ms(50);
        tap(60, 60);
        run_ms(1300);
        tap(players == 2 ? 180 : 60, 180);
        ui_show_screen("history");
        run_ms(30);
        r2_inv("history-but-dots", players, 37, 50, 100, 165);
        // 1P coin result (2P's is the colour itself: r2_coin)
        if (players == 1) {
            ui_show_screen("coin");
            run_ms(30);
            devcmd_ui_coin_next(0);
            tap(120, 120);
            run_ms(1000);
            r2_inv("coin-heads", 1, -1, -1, -1, -1);
            devcmd_ui_coin_next(-1);
        }
        // Wi-Fi mode on (the join QR)
        ui_show_screen("settings");
        run_ms(30);
        tap(59, 154);
        sim_wifi_set(WIFI_ON, 0, 0, 0, NULL);
        run_ms(300);
        r2_inv("wifi-join", players, -1, -1, -1, -1);
        sim_wifi_set(WIFI_OFF, 0, 0, 0, "DONE");
        run_ms(300);
        // Update mode's confirm and Update state over System
        p55_reset(UPD_OK, P55_ANS_NONE);
        tap(120, 190);
        run_ms(30);
        r2_inv("update-confirm", players, -1, -1, -1, -1);
        tap(120, 20);
        tap(120, 190);
        press(120, 136, 900);
        run_ms(30);
        r2_inv("update-entering", players, -1, -1, -1, -1);
        run_ms(3100);   // no reset in the sim: it gives up, back to System
        // the 10 % warning over the counter
        ui_show_screen("counter");
        devcmd_battery_fake_chg(0);   // the warning never fires while charging (batt_ui.c)
        p53_rearm();
        check(p53_fire(9) > 0 && p53_up(), "R2 invariant lowbatt %dP: the 10 %% warning is up over the counter", players);
        r2_inv("lowbatt", players, -1, -1, -1, -1);
        tap(120, 60);
        devcmd_battery_fake_pct(-1);
        devcmd_battery_fake_chg(-1);
        // the power-off cue (hidden again after, as sim_p56.inc)
        ui_poweroff_cue_locked();
        run_ms(30);
        r2_inv("poweroff", players, -1, -1, -1, -1);
        lv_obj_t *top = lv_layer_top();
        for (uint32_t i = 0; i < lv_obj_get_child_cnt(top); i++) {
            lv_obj_add_flag(lv_obj_get_child(top, i), LV_OBJ_FLAG_HIDDEN);
        }
        run_ms(30);
    }
    app_reset();
    ui_show_screen("counter");
    run_ms(30);
}

// Text on void and panel (all screens but the ones above): every text token against both.
static void r2_tokens(void)
{
    static const uint32_t ink[] = { TH_TEXT, TH_DIM, TH_CYAN, TH_MAGENTA, TH_AMBER, TH_RED, TH_LIME };
    static const uint32_t bg[] = { TH_VOID, TH_PANEL };
    double worst = 99;
    uint32_t wi = 0, wb = 0;
    for (size_t i = 0; i < sizeof(ink) / sizeof(ink[0]); i++) {
        for (size_t j = 0; j < sizeof(bg) / sizeof(bg[0]); j++) {
            double c = r2_cr(ink[i], r2_rgb(rgb565(bg[j])));
            if (c < worst) {
                worst = c;
                wi = ink[i];
                wb = bg[j];
            }
        }
    }
    check(worst >= 4.5, "R2 tokens: every text colour on void and on panel >= 4.5:1 (worst %.2f:1, %06lX on %06lX)",
          worst, (unsigned long)wi, (unsigned long)wb);
}

// =====================================================================================================================
// 3. Fits at the extremes
// =====================================================================================================================
// Every life -999..999 in each layout, by its glyphs: inside the glass margin, inside its 2P half (the seam
// x 119..120), inside its worst-case ink box (what the plates keep 4 px from), every glyph in the font. The margin is
// check_counter.py's "margin" rule (ink alpha >= 32, a pixel's centre distance + 0.71 <= the limit + 0.5): r 112 (8 px
// to the glass) for every class that fits, and where the font floor wins, UX-SPEC 5.2's accepted figures (owner
// decision 2: 1P ddd 124.7 and -ddd 123.1, a slight rim touch; 2P ddd 118.4 [117.7], -ddd 114.4 [114.6]).
static double r2_digit_limit(int lay, cl_class_t c)
{
    if (c == CL_DDD) {
        return lay == CL_1P ? 124.7 : lay == CL_2P_LEFT ? 118.4 : 117.7;
    }
    if (c == CL_MDDD) {
        return lay == CL_1P ? 123.1 : lay == CL_2P_LEFT ? 114.4 : 114.6;
    }
    return 112.0;
}

static void r2_fits_digits_all(void)
{
    s_r2_min_alpha = 32;
    for (int lay = 0; lay < CL_LAYOUT_COUNT; lay++) {
        int bad = 0, nbad = 0;
        char first[120] = "";
        for (int v = GAME_LIFE_MIN; v <= GAME_LIFE_MAX; v++) {
            const cl_geom_t *g = cl_geom((cl_layout_t)lay, cl_class_of(v));
            char t[8];
            snprintf(t, sizeof(t), "%d", v);
            r2_zone_t z = r2_zone(r2_digit_limit(lay, cl_class_of(v)) + 0.5 - 0.71);
            z.xmin = lay == CL_2P_RIGHT ? 121 : 0;
            z.xmax = lay == CL_2P_LEFT ? 118 : 239;
            int box[4], miss, out = r2_text(ui_digits_font(g->font), 0, g->pen_x, g->baseline, -1, t, &z, box, &miss);
            bool in_ink = box[0] >= g->ink[0] && box[1] >= g->ink[1] && box[2] <= g->ink[2] && box[3] <= g->ink[3];
            if (out || miss || !in_ink) {
                if (!nbad++) {
                    snprintf(first, sizeof(first), "first %d: %d px outside, %d missing, glyphs [%d,%d,%d,%d] in ink "
                             "[%d,%d,%d,%d] %d", v, out, miss, box[0], box[1], box[2], box[3], g->ink[0], g->ink[1],
                             g->ink[2], g->ink[3], in_ink);
                }
                bad += out;
            }
        }
        check(nbad == 0, "R2 fits digits %s: every life -999..999 inside its glass margin (UX-SPEC 5.2), its half and "
              "its worst-case ink box (%d values bad, %d px out%s%s)", cl_layout_name((cl_layout_t)lay), nbad, bad,
              nbad ? "; " : "", first);
    }
    s_r2_min_alpha = 0;
}

// The same on the screen: no digit pixel outside the ink box or the glass margin (black colour: white digits; ink is a
// red channel >= 4 of 31, alpha 32).
static void r2_fits_digits_frame(void)
{
    static const int vals[] = { 999, -999, 888, -888, 444, -444, 777, -777, -997, 555, 99, -99, 77, -77, 9, -9, 7, -7, 6,
                                -6, 0, 100, -100 };
    int bad = 0, n = 0;
    char first[120] = "";
    app_set_battery_mode(0);
    app_timer_enable(false);
    ui_show_screen("counter");
    for (int players = 1; players <= 2; players++) {
        r2_players(players);
        app_set_color(0, 0x000000u);
        app_set_color(1, 0x000000u);
        for (size_t i = 0; i < sizeof(vals) / sizeof(vals[0]); i++) {
            set_life_direct(0, vals[i]);
            set_life_direct(1, -vals[i]);
            frame();
            for (int p = 0; p < players; p++) {
                const cl_geom_t *g = cl_geom(players == 2 ? (p ? CL_2P_RIGHT : CL_2P_LEFT) : CL_1P,
                                             cl_class_of(G()->life[p]));
                int x0 = players == 2 && p ? 121 : 0, x1 = players == 2 && !p ? 118 : 239, stray = 0, clip = 0;
                for (int y = 0; y < 240; y++) {
                    for (int x = x0; x <= x1; x++) {
                        if ((px(x, y) >> 11) < 4) {
                            continue;   // the black colour, or ink under alpha 32
                        }
                        stray += x < g->ink[0] || x > g->ink[2] || y < g->ink[1] || y > g->ink[3];
                        clip += hypot(x - 119.5, y - 119.5) + 0.71 >
                                r2_digit_limit(players == 2 ? (p ? CL_2P_RIGHT : CL_2P_LEFT) : CL_1P,
                                               cl_class_of(G()->life[p])) + 0.5;
                    }
                }
                n++;
                if (stray || clip) {
                    if (!bad++) {
                        snprintf(first, sizeof(first), "; first %dP P%d %d: %d px outside the ink box, %d outside the "
                                 "margin", players, p + 1, G()->life[p], stray, clip);
                        dump("r2-fail-digits-frame");
                    }
                }
            }
        }
    }
    check(bad == 0, "R2 fits digits on screen: %d numbers (1P, 2P halves, the extremes), every pixel inside its ink box "
          "and its glass margin (%d bad%s)", n, bad, first);
}

static uint32_t r2_widest(const lv_font_t *f, uint32_t lo, uint32_t hi)   // the duration whose m:ss / h:mm:ss is widest
{
    uint32_t best = lo;
    int bw = -1;
    char t[16];
    for (uint32_t s = lo; s <= hi; s++) {
        game_format_hms(s, t, sizeof(t));
        int w = th_text_width(f, 0, t);
        if (w > bw) {
            bw = w;
            best = s;
        }
    }
    return best;
}

// The counter at every class with the chip, the widest timer pill and the % plate on (A6), then the widest chips.
static void r2_fits_counter(void)
{
    r2_fit_t a6 = { 0 };
    static const int base[CL_COUNT] = { 8, 98, 998, -8, -98, -998 };   // +1 keeps the class
    uint32_t wl = r2_widest(TH_LABEL, 0, GAME_TIMER_MAX_S);
    ui_show_screen("counter");
    app_set_battery_mode(2);
    p53_pct(100, 12000);
    for (int players = 1; players <= 2; players++) {
        r2_players(players);
        app_set_color(0, 0x000000u);
        app_set_color(1, 0x000000u);
        for (int st = 0; st < 3; st++) {   // the pill READY (bars), running, and the longest compact text
            app_timer_enable(true);
            app_timer_set_duration(st == 2 ? GAME_TIMER_MAX_S : wl);
            if (st) {
                app_timer_toggle();
            }
            for (int c = 0; c < CL_COUNT; c++) {
                for (int p = 0; p < players; p++) {
                    set_life_direct(0, base[c]);
                    set_life_direct(1, base[c]);
                    run_ms(1600);
                    tap(players == 2 ? (p ? 180 : 60) : 120, 60);
                    char lab[48];
                    snprintf(lab, sizeof(lab), "%dP P%d %d timer %s", players, p + 1, G()->life[p],
                             st == 0 ? "ready" : st == 1 ? "running" : "max");
                    r2_a6(&a6, lab);
                }
            }
            app_timer_enable(false);
        }
        // the pill's TIME at the end, in every class (the 1P single digit: the 44 px rail)
        for (int c = 0; c < CL_COUNT; c++) {
            set_life_direct(0, base[c]);
            set_life_direct(1, base[c]);
            app_timer_enable(true);
            app_timer_set_duration(1);
            app_timer_toggle();
            run_ms(1600);
            char lab[48];
            snprintf(lab, sizeof(lab), "%dP %d timer TIME", players, G()->life[0]);
            r2_a6(&a6, lab);
            if (players == 1 && c == CL_D) {
                dump("r2-pill-time-1p-rail");
            }
            app_timer_enable(false);
        }
    }
    // the widest chips: a burst from -999 up to 9 ("+1008": the 1P rail, a 2P single digit) and from 999 down to -999
    // ("-1998"), each swipe +-5 well inside the chip's 1.2 s
    static const struct { int players, p, from, to; } bu[] = { { 1, 0, -999, 9 }, { 2, 0, 999, -999 }, { 2, 1, -999, 9 },
                                                               { 1, 0, 999, -999 } };
    for (size_t k = 0; k < sizeof(bu) / sizeof(bu[0]); k++) {
        r2_players(bu[k].players);
        app_timer_enable(true);
        app_timer_set_duration(wl);
        set_life_direct(0, bu[k].from);
        set_life_direct(1, bu[k].from);
        run_ms(1600);
        int x = bu[k].players == 2 ? (bu[k].p ? 180 : 60) : 120;
        while (G()->life[bu[k].p] != bu[k].to) {
            int left = bu[k].to - G()->life[bu[k].p];
            if (left >= 5 || left <= -5) {
                app_swipe(left > 0, x, 120);
            } else {
                app_tap(x, left > 0 ? 60 : 180);
            }
            run_ms(20);
        }
        char lab[80], t[16];
        int b[4];
        r2_el(boxes(), "chip", b, t, sizeof(t));
        snprintf(lab, sizeof(lab), "%dP P%d burst '%s' at %d", bu[k].players, bu[k].p + 1, t, bu[k].to);
        r2_a6(&a6, lab);
        char nm[48];
        snprintf(nm, sizeof(nm), "r2-chip-burst-%zu", k);
        dump(nm);
        app_timer_enable(false);
        run_ms(1600);
    }
    app_set_battery_mode(0);
    devcmd_battery_fake_pct(-1);
    app_reset();
    r2_fit_check(&a6, "fits counter A6 (chip, pill, plate inside r 112, 4 px off the ink, apart, chip on its side, "
                 "each text inside its plate) at every class, widest timer, 100%, widest chips");
}

// The 1P single-digit pill (cl_timer_box: fixed at 10, 111, 44 x 18, "compact"): every text draw_timer can put in it
// ("1s".."59s", "1m".."99m", "1h40".."9h59" and "10h".."100h" for 100 minutes on (R2), "TIME"), in its font, by r2_a6's
// rule (text from w / 2 + 5 - tw / 2, 13 px clear of the pause bars when they show, 3 px inside the right end).
static void r2_fits_pill_compact(void)
{
    int nbad = 0, n = 0;
    char first[64] = "", last[16] = "";
    for (unsigned long v = 1; v <= GAME_TIMER_MAX_S / 60 + 1 + 60; v++) {   // the last: TIME (once never reached)
        char t[16];
        unsigned long m = v - 59;
        if (v <= 59) {
            snprintf(t, sizeof(t), "%lus", v);
        } else if (m < 100) {
            snprintf(t, sizeof(t), "%lum", m);
        } else if (m < 600) {
            snprintf(t, sizeof(t), "%luh%02lu", m / 60, m % 60);
        } else if (m <= GAME_TIMER_MAX_S / 60 + 1) {
            snprintf(t, sizeof(t), "%luh", (m + 59) / 60);
        } else {
            strcpy(t, "TIME");
        }
        int tw = th_text_width(r2_pill_font(t, 44), 0, t), l = 44 / 2 + 5 - tw / 2;
        bool bars = strcmp(t, "TIME") != 0;   // READY and paused show the bars; TIME never
        n++;
        if (l < (bars ? 13 : 3) || l + tw > 44 - 3) {
            if (!nbad++) {
                snprintf(first, sizeof(first), "; first '%s' (%d px wide, %d..%d of 44)", t, tw, l, l + tw);
            }
            snprintf(last, sizeof(last), "%s", t);
        }
    }
    check(nbad == 0, "R2 fits counter 1P single-digit timer pill: all %d compact texts inside the 44 px pill (%d do not%s"
          "%s%s)", n, nbad, first, nbad ? ", last " : "", last);
    if (nbad) {
        r2_players(1);
        set_life_direct(0, 7);
        app_timer_enable(true);
        app_timer_set_duration(GAME_TIMER_MAX_S);
        ui_show_screen("counter");
        run_ms(50);
        dump("r2-fail-pill-compact-6000m");
        app_timer_enable(false);
    }
}

// A burst on player p from life `from` to `to` (swipes of 5 well inside the chip's 1.2 s, then taps), the chip on show.
static void r2_chip_burst(int players, int p, int from, int to)
{
    set_life_direct(0, from);
    set_life_direct(1, from);
    run_ms(1600);
    int x = players == 2 ? (p ? 180 : 60) : 120;
    while (G()->life[p] != to) {
        int left = to - G()->life[p];
        if (left >= 5 || left <= -5) {
            app_swipe(left > 0, x, 120);
        } else {
            app_tap(x, left > 0 ? 60 : 180);
        }
        run_ms(20);
    }
}

// Every chip the counter can show: a burst's sum beside its player's life (life - sum inside -999..999) in each class,
// 1P and 2P, boxed by cl_chip_box as chip_place boxes it: inside r 112, on its own side in 2P, and its text with 1 px
// of air inside the border at letter spacing 0 or, where chip_place uses it, -1 (R2).
static void r2_fits_chip_values(void)
{
    static const int lo[CL_COUNT] = { 0, 10, 100, -9, -99, -999 }, hi[CL_COUNT] = { 9, 99, 999, -1, -10, -100 };
    int n = 0, bad = 0, tight = 0;
    char first[96] = "", list[400] = "";
    static struct { int players, p, c, sum; } fl[32];
    for (int players = 1; players <= 2; players++) {
        for (int p = 0; p < players; p++) {
            for (int c = 0; c < CL_COUNT; c++) {
                for (int sum = lo[c] - 999; sum <= hi[c] + 999; sum++) {
                    char t[16];
                    int v = abs(sum);
                    snprintf(t, sizeof(t), "%s%d", sum > 0 ? "+" : TH_MINUS, v);
                    int nchars = 1 + (v >= 100 ? 3 : v >= 10 ? 2 : 1);
                    bool small, rail;
                    cl_box_t b = cl_chip_box(players, p, lo[c], lo[c], nchars, th_text_width(TH_STEP, 0, t),
                                             th_text_width(TH_LABEL_B, 0, t), &small, &rail);
                    const lv_font_t *f = small ? TH_LABEL_B : TH_STEP;
                    bool fit0 = th_text_width(f, 0, t) + 4 <= b.w, fit = fit0 || th_text_width(f, -1, t) + 4 <= b.w;
                    bool side = players == 1 || (p ? b.x >= 122 : b.x + b.w <= 118);
                    n++;
                    if (!fit0 && tight < 32) {   // the -1 set: exactly these must draw at -1
                        fl[tight].players = players;
                        fl[tight].p = p;
                        fl[tight].c = c;
                        fl[tight].sum = sum;
                        size_t l = strlen(list);
                        snprintf(list + l, sizeof(list) - l, "%s%dP P%d %s '%s'", tight ? ", " : "", players, p + 1,
                                 cl_class_name((cl_class_t)c), t);
                    }
                    tight += !fit0;
                    if (!fit || !side || !cl_box_inside(&b, 112)) {
                        if (!bad++) {
                            snprintf(first, sizeof(first), "; first %dP P%d %s '%s' [%d,%d,%d,%d]", players, p + 1,
                                     cl_class_name((cl_class_t)c), t, b.x, b.y, b.w, b.h);
                        }
                    }
                }
            }
        }
    }
    check(bad == 0, "R2 fits every chip value (each class, 1P and 2P, sums its lives can reach): %d chips inside "
          "r 112, on their side, text 1 px inside the border (%d at letter spacing -1), %d do not%s", n, tight, bad,
          first);
    // the firmware's choice, by play: each value that fails at 0 and its neighbours (the sums 2 either side in the
    // same class that fit at 0) burst on the counter; the drawn chip label's letter spacing is -1 for exactly the first
    int nplay = 0, wrong = 0;
    char wl[160] = "";
    ui_show_screen("counter");
    for (int k = 0; k < tight && k < 32; k++) {
        for (int ds = -2; ds <= 2; ds++) {
            int sum = fl[k].sum + ds, c = fl[k].c, life = lo[c] > sum - 999 ? lo[c] : sum - 999;
            bool in_f = false;
            for (int q = 0; q < tight && q < 32; q++) {
                in_f |= fl[q].players == fl[k].players && fl[q].p == fl[k].p && fl[q].c == c && fl[q].sum == sum;
            }
            if ((ds && in_f) || sum == 0 || life > hi[c] || life - sum < -999 || life - sum > 999) {
                continue;   // a value of the set is played as itself; out-of-class or unreachable sums are not played
            }
            r2_players(fl[k].players);
            r2_chip_burst(fl[k].players, fl[k].p, life - sum, life);
            char t[16];
            snprintf(t, sizeof(t), "%s%d", sum > 0 ? "+" : TH_MINUS, abs(sum));
            int ls = r2_label_ls(t);
            nplay++;
            if (ls != (in_f ? -1 : 0) && wrong++ < 3) {
                size_t l = strlen(wl);
                snprintf(wl + l, sizeof(wl) - l, "%s'%s' at %d drawn at %d", wrong > 1 ? "; " : "", t, life, ls);
            }
            run_ms(1600);
        }
    }
    app_reset();
    check(tight > 0 && tight <= 32 && wrong == 0, "R2 chip letter spacing -1 exactly where 0 does not fit: the set is "
          "%s; played with their neighbours, %d chips drawn, %d at the wrong spacing%s%s", list, nplay, wrong,
          wrong ? ": " : "", wl);
}

static void r2_setlife_sub(void);   // below, beside the History sweep's helpers

// The centre texts that change with the values: inside their discs, by the pixels (nothing in the TH_TEXT ink at
// r 38..44: the disc's border and the void before the wedges); and the wedge texts at the extremes.
static void r2_fits_dials(void)
{
    r2_fit_t cen = { 0 }, dial = { 0 };
    uint32_t wv = r2_widest(TH_STEP, 0, 3599), ws = r2_widest(TH_LABEL_B, 3600, GAME_TIMER_MAX_S);
    uint32_t wm = r2_widest(TH_MICRO, 0, GAME_TIMER_MAX_S);
    char t[16];
    for (int players = 1; players <= 2; players++) {
        r2_players(players);
        // Timer: the widest m:ss (Bold 22), the widest h:mm:ss (Bold 15), the longest, and 0:00 at the end (red)
        const uint32_t durs[] = { wv, ws, GAME_TIMER_MAX_S };
        for (size_t k = 0; k < sizeof(durs) / sizeof(durs[0]); k++) {
            app_timer_enable(true);
            app_timer_set_duration(durs[k]);
            ui_show_screen("timer");
            run_ms(30);
            frame();
            int n = r2_ring_px(38, 44, TH_TEXT);
            game_format_hms(durs[k], t, sizeof(t));
            cen.n++;
            if (n) {
                char nm[48];
                snprintf(nm, sizeof(nm), "r2-fail-timer-centre-%dp-%zu", players, k);
                r2_fit_fail(&cen, "%dP timer '%s' %d px on the disc's edge (%s)", players, t, n, nm);
                dump(nm);
            }
        }
        if (players == 1) {   // an everyday value, for the eye
            app_timer_set_duration(300);
            ui_show_screen("timer");
            run_ms(30);
            dump("r2-timer-centre-5m00");
        }
        // the menu's TIMER sub at its widest (SemiBold 12), and the Timer screen's RESET "to 6000 min"
        app_timer_set_duration(wm);
        r2_dial_fit(&dial, "menu");
        app_timer_set_duration(GAME_TIMER_MAX_S);
        app_timer_toggle();
        run_ms(1100);
        app_timer_toggle();
        r2_dial_fit(&dial, "timer");
        app_timer_enable(false);
        // Set Life at the extremes (and the menu's SET LIFE "-999 / -999")
        static const int sl[] = { -999, 999, -99, 99, -9, 88, 0 };
        for (size_t k = 0; k < sizeof(sl) / sizeof(sl[0]); k++) {
            app_set_start_life(0, sl[k]);
            app_set_start_life(1, sl[k]);
            ui_show_screen("setlife");
            run_ms(30);
            frame();
            int n = r2_ring_px(38, 44, TH_TEXT);
            cen.n++;
            if (n) {
                r2_fit_fail(&cen, "%dP setlife %d: %d px on the disc's edge", players, sl[k], n);
                dump("r2-fail-setlife-centre");
            }
        }
        if (players == 2) {   // the menu's SET LIFE "a / b" (ui_screens.c: fmt_signed, "%s / %s"), set by Set Life
            r2_setlife_sub();
        }
        app_set_start_life(0, -999);
        app_set_start_life(1, -999);
        r2_dial_fit(&dial, "menu");
        r2_dial_fit(&dial, "setlife");
        app_set_start_life(0, 0);
        app_set_start_life(1, 0);
        // Brightness 100 % and 5 %; Auto-off; System; the coin; Settings at its longest
        static const int br[] = { 100, 5 };
        for (int k = 0; k < 2; k++) {
            app_set_brightness(br[k]);
            ui_show_screen("brightness");
            run_ms(30);
            frame();
            int n = r2_ring_px(38, 44, TH_TEXT);
            cen.n++;
            if (n) {
                r2_fit_fail(&cen, "%dP brightness %d%%: %d px on the disc's edge", players, br[k], n);
            }
        }
        app_set_brightness(58);
        app_set_autooff(false, 30);
        r2_dial_fit(&dial, "autooff");
        r2_dial_fit(&dial, "settings");
        app_set_autooff(true, 30);
        r2_dial_fit(&dial, "autooff");
        r2_dial_fit(&dial, "settings");
        app_set_autooff(true, 8);
        r2_dial_fit(&dial, "system");
        r2_dial_fit(&dial, "coin");
        ui_show_screen("system");
        run_ms(30);
        frame();
        cen.n++;
        if (r2_ring_px(38, 44, TH_TEXT) + r2_ring_px(38, 44, TH_DIM) + r2_ring_px(38, 44, TH_AMBER)) {   // R4: DEV BUILD
            r2_fit_fail(&cen, "%dP system centre spills", players);
        }
    }
    // every duration the Timer centre can show, as tm_draw places it (ui_screens.c: Bold 22 for m:ss, Bold 15 for
    // h:mm:ss, centred on 120, baseline 110), its ink (alpha >= 32) inside the border's inner edge (r 38)
    {
        // fully inked glyph pixels (the rendered check above counts exactly these: TH_TEXT itself), centres at r <= 38;
        // and how many reach a whole pixel into the 2 px border (r > 39)
        r2_zone_t zt = r2_zone(38), z1 = r2_zone(39);
        int nbad = 0, nms = 0, deep = 0, bx[4], miss;
        uint32_t first = 0, firsth = 0;
        s_r2_min_alpha = 255;
        for (uint32_t s = 0; s <= GAME_TIMER_MAX_S; s++) {
            game_format_hms(s, t, sizeof(t));
            const lv_font_t *f = strlen(t) > 5 ? TH_LABEL_B : TH_STEP;
            if (r2_text(f, 0, 120, 110, 0, t, &zt, bx, &miss)) {
                first = nbad++ ? first : s;
                nms += s < 3600;
                firsth = firsth || s < 3600 ? firsth : s;
                deep += r2_text(f, 0, 120, 110, 0, t, &z1, bx, &miss) > 0;
            }
        }
        s_r2_min_alpha = 0;
        char f1[16], f2[16];
        game_format_hms(first, f1, sizeof(f1));
        game_format_hms(firsth, f2, sizeof(f2));
        check(nbad == 0, "R2 fits Timer centre: all %lu durations inside the centre disc's border (r 38): %d do not, %d "
              "of them a whole pixel into it (%d of 3600 m:ss in Bold 22, the first %s; %d h:mm:ss in Bold 15, the "
              "first %s)", (unsigned long)GAME_TIMER_MAX_S + 1, nbad, deep, nms, f1, nbad - nms, f2);
    }
    // System's version line (R4: PROJECT_VER from firmware\version.txt) as it shows now, and the widest plausible one:
    // r4_widest_version's "D.DD.DD-rcDD" with D the digit of the widest ink (glyph box_w) in TH_MICRO; the product
    // name (product.h); and the third line in both builds' texts; each inside the centre disc (r 40, its 2 px border)
    r2_zone_t z = r2_zone(38);
    int box[4];
    char wide[24];
    r4_widest_version(wide, sizeof(wide));
    r2_fit(&cen, TH_MICRO, 0, 120, 128, 0, ui_system_version(), &z, box);
    r2_fit(&cen, TH_MICRO, 0, 120, 128, 0, wide, &z, box);
    r2_fit(&cen, TH_LABEL_B, 1, 120, 112, 0, FW_PRODUCT_NAME, &z, box);
    r2_fit(&cen, TH_MICRO, 0, 120, 142, 0, "OFL fonts", &z, box);
    r2_fit(&cen, TH_MICRO, 0, 120, 142, 0, "DEV BUILD", &z, box);
    ui_show_screen("counter");
    r2_fit_check(&cen, "fits centre texts (Timer m:ss / h:mm:ss at their widest, Set Life +-999, Brightness 100%, "
                 "System's version) inside their discs");
    r2_fit_check(&dial, "fits wedge texts at the extremes (menu: widest timer, SET LIFE -999 / -999; Timer RESET "
                 "'to 6000 min'; Set Life; Auto-off; Settings; System; coin), 1P and 2P");
}

// History's rows: inside the rim's ticks (r 114..118), off the COUNTER and UNDO wedges (+-30 degrees).
static r2_zone_t r2_hist_zone(void)
{
    r2_zone_t z = r2_zone(113);
    z.avoid[0] = 0;
    z.avoid[1] = 180;
    z.navoid = 2;
    return z;
}

// One History row laid out by ui_history_fit (what hi_draw draws), at each of the three scroll places: inside the
// zone, every glyph in its font, 4 px of ink between the change, the totals and the time and the change clear of the
// dot (x 39..48), and at the first place under the header (its ink bottom hb). Returns the cascade's step.
static int r2_hist_row(r2_fit_t *a, const char *label, int row, const char *dv, const char *tot, uint32_t ts, int hb)
{
    r2_zone_t z = r2_hist_zone();
    char tm[16];
    const lv_font_t *cf, *tf;
    int right, step = ui_history_fit(dv, tot, ts, tm, sizeof(tm), &cf, &tf, &right);
    for (int r = 0; r < 3; r++) {   // a row can be scrolled to any of the three places
        int y = 114 + r * 21, b1[4], b2[4], b3[4], m1, m2, m3;
        int o = r2_text(cf, 0, 54, cf == TH_STEP ? y + 2 : y, -1, dv, &z, b1, &m1) +
                r2_text(tf, 0, right, y, 1, tot, &z, b2, &m2) + r2_text(TH_LABEL, 0, 200, y, 1, tm, &z, b3, &m3);
        bool apart = b1[0] >= 50 && b1[2] + 5 <= b2[0] && b2[2] + 5 <= b3[0];
        bool below = b1[1] > hb && b2[1] > hb && b3[1] > hb;
        a->n++;
        if (o || m1 || m2 || m3 || !apart || (r == 0 && !below)) {
            r2_fit_fail(a, "%s row %d at %d (step %d): '%s' '%s' '%s' %d px out, %d missing, gaps %d | %d, under the "
                        "header %d", label, row, r, step, dv, tot, tm, o, m1 + m2 + m3, b2[0] - b1[2] - 1,
                        b3[0] - b2[2] - 1, r == 0 ? below : 1);
            break;
        }
    }
    return step;
}

// History full (250 records) at the extremes: each row by r2_hist_row; the header above the rows at every scroll
// place. Rows placed as hi_draw places them (y 114 + r * 21).
static void r2_hist_rows(r2_fit_t *a, const char *label)
{
    const game_t *g = G();
    int n = game_hist_rows(g);
    char t[64];
    r2_zone_t z = r2_hist_zone();
    int hb[4];
    for (int top = 0; top <= (n > 3 ? n - 3 : 0); top++) {   // the header for every scroll position
        if (n > 3) {
            snprintf(t, sizeof(t), "HISTORY \xC2\xB7 %d\xE2\x80\x93%d of %d", top + 1, top + 3, n);
        } else {
            strcpy(t, "HISTORY");
        }
        int miss, out = r2_text(TH_MICRO, 1, 120, 97, 0, t, &z, hb, &miss);
        if (out || miss) {
            r2_fit_fail(a, "%s header '%s' %d px out, %d missing", label, t, out, miss);
        }
    }
    a->n++;
    for (int row = 0; row < n; row++) {
        game_hist_row_t h;
        game_hist_row(g, row, &h);
        char dv[16], la[16], lb[16], tot[40];
        snprintf(dv, sizeof(dv), "%s%d", h.sum < 0 ? TH_MINUS : h.sum > 0 ? "+" : "", abs(h.sum));
        snprintf(la, sizeof(la), "%s%d", h.life[0] < 0 ? TH_MINUS : "", abs(h.life[0]));
        snprintf(lb, sizeof(lb), "%s%d", h.life[1] < 0 ? TH_MINUS : "", abs(h.life[1]));
        if (g->players == 2) {
            snprintf(tot, sizeof(tot), "%s | %s", la, lb);
        } else {
            snprintf(tot, sizeof(tot), "%s", la);
        }
        r2_hist_row(a, label, row, dv, tot, h.ts_s, hb[3]);
    }
}

// ---------- the History sweep: every row the game can make ----------
// A row's change is a burst's sum: each record is +-1 or +-5 (game.c) and a row holds at most GAME_HIST_MAX records,
// so -1250..1250, with the player's life before it (life - sum) inside -999..999. Its totals are any lives, 1P or
// 2P; its clock any u32. ui_history_fit (the code hi_draw runs) lays out one representative of each class of texts
// that measure alike (width and ink in each font they can take, and the glyphs that kern with " | "); the sweep
// measures the ink it gets and asserts the 4 px gaps. The extremes it reaches are then rendered against the zone.
typedef struct {
    int k[8];      // the measures that make a class
    char s[32];    // its representative
} r2_hcls_t;

typedef struct {
    r2_hcls_t *c;
    int n, cap;
    int *slot, nslot;   // open addressing over c
} r2_hset_t;

static int r2_hset_add(r2_hset_t *h, const int k[8], const char *s)
{
    unsigned u = 2166136261u;
    for (int i = 0; i < 8; i++) {
        u = (u ^ (unsigned)k[i]) * 16777619u;
    }
    for (unsigned i = u % (unsigned)h->nslot;; i = (i + 1) % (unsigned)h->nslot) {
        int id = h->slot[i];
        if (id < 0) {
            if (h->n == h->cap) {
                h->cap = h->cap ? h->cap * 2 : 256;
                h->c = realloc(h->c, (size_t)h->cap * sizeof(*h->c));
            }
            memcpy(h->c[h->n].k, k, sizeof(h->c[h->n].k));
            snprintf(h->c[h->n].s, sizeof(h->c[h->n].s), "%s", s);
            h->slot[i] = h->n;
            return h->n++;
        }
        if (memcmp(h->c[id].k, k, sizeof(h->c[id].k)) == 0) {
            return id;
        }
    }
}

static void r2_hset_init(r2_hset_t *h, int nslot)
{
    memset(h, 0, sizeof(*h));
    h->nslot = nslot;
    h->slot = malloc((size_t)nslot * sizeof(int));
    for (int i = 0; i < nslot; i++) {
        h->slot[i] = -1;
    }
}

static void r2_hset_free(r2_hset_t *h)
{
    free(h->c);
    free(h->slot);
}

// ink columns of txt in f from its pen start (x0 > x1: none)
static void r2_ink_cols(const lv_font_t *f, const char *txt, int *l, int *r)
{
    r2_zone_t any = r2_zone(9999);
    int b[4], m;
    r2_text(f, 0, 0, 100, -1, txt, &any, b, &m);
    *l = b[0];
    *r = b[2];
}

static uint32_t r2_utf8_first(const char *s)
{
    uint32_t i = 0;
    return _lv_txt_encoded_next(s, &i);
}

static uint32_t r2_utf8_last(const char *s)
{
    uint32_t i = 0, c = 0;
    while (s[i]) {
        c = _lv_txt_encoded_next(s, &i);
    }
    return c;
}

typedef struct {   // the extreme a text reached, for the zone render
    int x;         // its ink edge
    char s[32];
    const lv_font_t *f;
    int pos, align;   // where it was drawn (pen x / right edge) and how
} r2_hext_t;

static void r2_hext_note(r2_hext_t *e, bool lower, int x, const char *s, const lv_font_t *f, int pos, int align)
{
    if (e->f == NULL || (lower ? x < e->x : x > e->x)) {
        e->x = x;
        snprintf(e->s, sizeof(e->s), "%s", s);
        e->f = f;
        e->pos = pos;
        e->align = align;
    }
}

static void r2_hist_sweep(void)
{
    // lives: class by width and ink in SemiBold 15 and 12 and the glyphs that meet " | "
    static int life_cls[1999];
    r2_hset_t lc;
    r2_hset_init(&lc, 8192);
    for (int v = -999; v <= 999; v++) {
        char s[16];
        snprintf(s, sizeof(s), "%s%d", v < 0 ? TH_MINUS : "", abs(v));
        int k[8];
        k[0] = th_text_width(TH_LABEL, 0, s);
        k[1] = th_text_width(TH_MICRO, 0, s);
        r2_ink_cols(TH_LABEL, s, &k[2], &k[3]);
        r2_ink_cols(TH_MICRO, s, &k[4], &k[5]);
        k[6] = (int)r2_utf8_first(s);
        k[7] = (int)r2_utf8_last(s);
        life_cls[v + 999] = r2_hset_add(&lc, k, s);
    }
    // totals: class by width and ink in both fonts (the 1P life alone, or "a | b")
    r2_hset_t tc;
    r2_hset_init(&tc, 1 << 18);
    int nl = lc.n, *pair = malloc(sizeof(int) * (size_t)(nl * nl + nl));
    for (int i = 0; i < nl * nl + nl; i++) {
        char s[80];
        const r2_hcls_t *a = &lc.c[i < nl * nl ? i / nl : i - nl * nl], *b = &lc.c[i < nl * nl ? i % nl : 0];
        int k[8] = { 0 };
        if (i < nl * nl) {
            snprintf(s, sizeof(s), "%s | %s", a->s, b->s);
            k[0] = th_text_width(TH_LABEL, 0, s);
            k[1] = th_text_width(TH_MICRO, 0, s);
            k[2] = a->k[2];
            k[3] = k[0] - b->k[0] + b->k[3];   // b ends the text: its ink at the same place from the right edge
            k[4] = a->k[4];
            k[5] = k[1] - b->k[1] + b->k[5];
            k[6] = 1;   // 2P: never the same class as a 1P life
        } else {
            snprintf(s, sizeof(s), "%s", a->s);
            memcpy(k, a->k, 6 * sizeof(int));
        }
        pair[i] = r2_hset_add(&tc, k, s);
    }
    int nt = tc.n, words = (nt + 63) / 64;
    // changes: class by ink in Bold 22 and SemiBold 12 (left aligned at 54: their width does not place them)
    static int dv_cls[2501];
    r2_hset_t dc;
    r2_hset_init(&dc, 8192);
    for (int s = -1250; s <= 1250; s++) {
        char t[16];
        snprintf(t, sizeof(t), "%s%d", s < 0 ? TH_MINUS : s > 0 ? "+" : "", abs(s));
        int k[8] = { 0 };
        r2_ink_cols(TH_STEP, t, &k[0], &k[1]);
        r2_ink_cols(TH_MICRO, t, &k[2], &k[3]);
        dv_cls[s + 1250] = r2_hset_add(&dc, k, t);
    }
    int nd = dc.n;
    // the totals each change class can sit beside: P's life after the change any with life - sum in range, the other
    // player's any
    uint64_t *reach[2];
    for (int p = 0; p < 2; p++) {
        reach[p] = calloc((size_t)nd * (size_t)words, sizeof(uint64_t));
    }
    char *feas = calloc((size_t)nd * (size_t)nl, 1);
    for (int s = -1250; s <= 1250; s++) {
        for (int v = -999; v <= 999; v++) {
            if (v - s >= -999 && v - s <= 999) {
                feas[dv_cls[s + 1250] * nl + life_cls[v + 999]] = 1;
            }
        }
    }
    for (int d = 0; d < nd; d++) {
        for (int c = 0; c < nl; c++) {
            if (!feas[d * nl + c]) {
                continue;
            }
            int t1 = pair[nl * nl + c];
            reach[0][d * words + t1 / 64] |= 1ull << (t1 % 64);
            for (int o = 0; o < nl; o++) {   // P1 or P2 changed
                int ta = pair[c * nl + o], tb = pair[o * nl + c];
                reach[1][d * words + ta / 64] |= 1ull << (ta % 64);
                reach[1][d * words + tb / 64] |= 1ull << (tb % 64);
            }
        }
    }
    // clocks, the whole u32: every second to 100 h, every hour from 100 h ("NNNh"), 1000 h and 0xFFFFFFFF ("999h+").
    // Class by the width of the time and of its form without seconds, and the ink left of their first digit (the same
    // in both)
    r2_hset_t mc;
    r2_hset_init(&mc, 8192);
    int il0[10];
    for (int d = 0; d < 10; d++) {
        char c[2] = { (char)('0' + d), 0 };
        int r;
        r2_ink_cols(TH_LABEL, c, &il0[d], &r);
    }
    static uint32_t mc_ts[4096];
    static char mc_short[4096][16];
    static int mc_ink[4096][2];   // the ink's left column from the pen: full, without seconds
    for (uint32_t i = 0; i < 360000 + 900 + 2; i++) {
        uint32_t ts = i < 360000 ? i : i < 360900 ? (i - 360000 + 100) * 3600 : i == 360900 ? 3600000 : 0xFFFFFFFFu;
        char full[16], sh[16];
        game_format_hms(ts, full, sizeof(full));
        if (ts >= 3600000) {
            strcpy(full, "999h+");
            strcpy(sh, full);
        } else if (ts >= 360000) {
            snprintf(full, sizeof(full), "%uh", (unsigned)(ts / 3600));
            strcpy(sh, full);
        } else if (ts < 3600) {
            snprintf(sh, sizeof(sh), "%um", (unsigned)(ts / 60));
        } else {
            snprintf(sh, sizeof(sh), "%uh%02u", (unsigned)(ts / 3600), (unsigned)(ts % 3600 / 60));
        }
        int k[8] = { th_text_width(TH_LABEL, 0, full), th_text_width(TH_LABEL, 0, sh), il0[full[0] - '0'] };
        int had = mc.n, id = r2_hset_add(&mc, k, full);
        if (id < 4096 && mc.n > had) {   // a new class: ts is its representative
            mc_ts[id] = ts;
            snprintf(mc_short[id], sizeof(mc_short[id]), "%s", sh);
            int r;
            r2_ink_cols(TH_LABEL, full, &mc_ink[id][0], &r);
            r2_ink_cols(TH_LABEL, sh, &mc_ink[id][1], &r);
        }
    }
    // every class combination through ui_history_fit
    long n = 0, bad = 0, steps[4] = { 0 }, tmbad = 0;
    int g1min = 999, g2min = 999;
    char fails[400] = "";
    r2_hext_t ext[3][2] = { { { 0 } } };   // change / totals / time: [0] the leftmost ink, [1] the rightmost
    for (int p = 0; p < 2; p++) {
        for (int d = 0; d < nd; d++) {
            const r2_hcls_t *dvc = &dc.c[d];
            for (int t = 0; t < nt; t++) {
                if (!(reach[p][d * words + t / 64] >> (t % 64) & 1)) {
                    continue;
                }
                const r2_hcls_t *tot = &tc.c[t];
                for (int m = 0; m < mc.n && m < 4096; m++) {
                    char tm[16];
                    const lv_font_t *cf, *tf;
                    int right, step = ui_history_fit(dvc->s, tot->s, mc_ts[m], tm, sizeof(tm), &cf, &tf, &right);
                    bool sh = strcmp(tm, mc_short[m]) == 0;
                    n++;
                    steps[step]++;
                    if (!sh && strcmp(tm, mc.c[m].s) != 0) {
                        tmbad++;
                        continue;
                    }
                    bool c12 = cf == TH_MICRO, t12 = tf == TH_MICRO;
                    int w = tot->k[t12], wt = mc.c[m].k[sh];
                    int x0c = 54 + dvc->k[c12 ? 2 : 0], x1c = 54 + dvc->k[c12 ? 3 : 1];
                    int x0t = right - w + tot->k[t12 ? 4 : 2], x1t = right - w + tot->k[t12 ? 5 : 3];
                    int x0m = 200 - wt + mc_ink[m][sh];
                    int g1 = x0t - x1c - 1, g2 = x0m - x1t - 1;
                    g1min = g1 < g1min ? g1 : g1min;
                    g2min = g2 < g2min ? g2 : g2min;
                    if (x0c < 50 || g1 < 4 || g2 < 4) {
                        if (bad++ < 4) {
                            size_t l = strlen(fails);
                            snprintf(fails + l, sizeof(fails) - l, "%s%dP '%s' '%s' '%s' step %d gaps %d | %d",
                                     bad > 1 ? "; " : "", p + 1, dvc->s, tot->s, tm, step, g1, g2);
                        }
                    }
                    r2_hext_note(&ext[0][0], true, x0c, dvc->s, cf, 54, -1);
                    r2_hext_note(&ext[0][1], false, x1c, dvc->s, cf, 54, -1);
                    r2_hext_note(&ext[1][0], true, x0t, tot->s, tf, right, 1);
                    r2_hext_note(&ext[1][1], false, x1t, tot->s, tf, right, 1);
                    r2_hext_note(&ext[2][0], true, x0m, tm, TH_LABEL, 200, 1);
                }
            }
        }
    }
    check(bad == 0 && tmbad == 0 && mc.n <= 4096 && n > 0,
          "R2 fits History sweep: every reachable row (change -1250..1250, totals +-999 1P and 2P, clock 0..2^32-1 s; "
          "%ld layouts of %d change, %d totals and %d clock classes) has 4 px of ink between the change, the totals "
          "and the time (narrowest %d | %d px); steps 0..3: %ld %ld %ld %ld%s%s", n, nd, nt, mc.n, g1min, g2min,
          steps[0], steps[1], steps[2], steps[3], bad ? "; FAILS: " : "", fails);
    // the extremes, at each scroll place: inside the zone and the first place under the header ("HISTORY" is lowest)
    r2_fit_t a = { 0 };
    r2_zone_t z = r2_hist_zone();
    int hb[4], m;
    r2_text(TH_MICRO, 1, 120, 97, 0, "HISTORY \xC2\xB7 248\xE2\x80\x93" "250 of 250", &z, hb, &m);
    for (int e = 0; e < 3; e++) {
        for (int side = 0; side < 2; side++) {
            const r2_hext_t *x = &ext[e][side];
            if (x->f == NULL) {
                continue;
            }
            for (int r = 0; r < 3; r++) {
                int y = 114 + r * 21, b[4], miss;
                int o = r2_text(x->f, 0, x->pos, e == 0 && x->f == TH_STEP ? y + 2 : y, x->align, x->s, &z, b, &miss);
                a.n++;
                if (o || miss || (r == 0 && b[1] <= hb[3])) {
                    r2_fit_fail(&a, "'%s' at %d, place %d: %d px out, %d missing, top %d (header bottom %d)", x->s,
                                x->pos, r, o, miss, b[1], hb[3]);
                }
            }
        }
    }
    r2_fit_check(&a, "fits History sweep extremes (the leftmost and rightmost ink of each text the sweep reached) "
                 "inside the glass, off the wedges, under the header");
    for (int p = 0; p < 2; p++) {
        free(reach[p]);
    }
    free(feas);
    free(pair);
    r2_hset_free(&lc);
    r2_hset_free(&tc);
    r2_hset_free(&dc);
    r2_hset_free(&mc);
}

// The 2P menu's SET LIFE sub-line "a / b" and its letter spacing (ui_dial_fit_sub: -1 only where 0 leaves the wedge),
// set through Set Life so the menu formats and fits it itself. Two oracles, neither the firmware's text_on_wedge:
// - glyphs: sim_main.c's text_outside (dial_text_fit's rule from the font bitmaps) for a = b, every value, and for
//   a != b, every a against one b of each width class (its width at spacing 0 and -1 and its ink's ends) and back:
//   sub_ls is 0 wherever spacing 0 fits, else -1 and -1 fits;
// - the framebuffer: on a grid of the widest and narrowest of each sign and digit count, the pixels the sub-line
//   changes (against the same menu with the sub-line blanked) all lie on the wedge by the same geometry.
static void r2_setlife_sub(void)
{
    ui_show_screen("menu");
    run_ms(30);
    ui_dial_t *d = (ui_dial_t *)devcmd_ui_dial_of(ui_current());
    const ui_dial_item_t *it = &d->item[1];
    int lx, ly;
    th_pt(77, it->angle, &lx, &ly);
    // one b per width class
    static int bs[1999];
    int nb = 0;
    static int key[1999][6];
    for (int v = GAME_LIFE_MIN; v <= GAME_LIFE_MAX; v++) {
        char s[16];
        snprintf(s, sizeof(s), "%s%d", v < 0 ? TH_MINUS : "", abs(v));
        int k[6];
        k[0] = th_text_width(TH_MICRO, 0, s);
        k[1] = th_text_width(TH_MICRO, -1, s);
        r2_ink_cols(TH_MICRO, s, &k[2], &k[3]);
        k[4] = v < 0;
        k[5] = (int)r2_utf8_first(s);
        int i = 0;
        while (i < nb && memcmp(key[i], k, sizeof(k)) != 0) {
            i++;
        }
        if (i == nb) {
            memcpy(key[nb], k, sizeof(k));
            bs[nb++] = v;
        }
    }
    long n = 0, bad = 0, at1 = 0;
    char fails[200] = "";
    for (int pass = 0; pass < 3; pass++) {   // a = b; a any, b per class; a per class, b any
        for (int i = 0; i < 1999; i++) {
            for (int j = 0; j < (pass ? nb : 1); j++) {
                int a = GAME_LIFE_MIN + i, b = pass == 0 ? a : bs[j];
                if (pass == 2) {
                    b = a;
                    a = bs[j];
                }
                app_set_start_life(0, a);
                app_set_start_life(1, b);
                double worst = 0;
                bool fit0 = text_outside(TH_MICRO, 0, lx, ly + 26, it->sub, it->angle, &worst) == 0;
                bool ok = fit0 ? it->sub_ls == 0
                               : it->sub_ls == -1 && text_outside(TH_MICRO, -1, lx, ly + 26, it->sub, it->angle,
                                                                  &worst) == 0;
                n++;
                at1 += it->sub_ls == -1;
                if (!ok && bad++ < 3) {
                    size_t l = strlen(fails);
                    snprintf(fails + l, sizeof(fails) - l, "%s'%s' spacing %d", bad > 1 ? "; " : "", it->sub,
                             it->sub_ls);
                }
            }
        }
    }
    check(bad == 0 && n > 0, "R2 fits menu 2P SET LIFE sub 'a / b' (glyph oracle, dial_text_fit's rule): %ld values "
          "(every a = b; every a against %d width classes of b, and back), spacing 0 wherever it fits, else -1 and it "
          "fits (%ld at -1); %ld wrong%s%s", n, nb, at1, bad, bad ? ": " : "", fails);
    // the framebuffer: the sub-line's pixels against the menu with it blanked
    static uint8_t base[sizeof(s_fb)];
    d->item[1].sub[0] = '\0';
    frame();
    memcpy(base, s_fb, sizeof(base));
    static const int g[] = { 0, 1, 7, 8, 9, 10, 11, 77, 88, 99, 100, 111, 777, 888, 999 };
    int ng = (int)(sizeof(g) / sizeof(g[0])), fn = 0, fbad = 0, worst_px = 0;
    char ffail[120] = "";
    double e1 = (it->angle - 28) * M_PI / 180, e2 = (it->angle + 28) * M_PI / 180;
    for (int i = 0; i < 2 * ng; i++) {
        for (int j = 0; j < 2 * ng; j++) {
            int a = i < ng ? g[i] : -g[i - ng], b = j < ng ? g[j] : -g[j - ng];
            if ((i >= ng && a == 0) || (j >= ng && b == 0)) {
                continue;
            }
            app_set_start_life(0, a);
            app_set_start_life(1, b);
            frame();
            int changed = 0, out = 0;
            for (int y = 0; y < 240; y++) {
                for (int x = 0; x < 240; x++) {
                    if (memcmp(&s_fb[(y * 240 + x) * 2], &base[(y * 240 + x) * 2], 2) == 0) {
                        continue;
                    }
                    changed++;
                    double dx = x - 119.5, dy = y - 119.5, r2 = dx * dx + dy * dy;
                    out += r2 > 108.5 * 108.5 || r2 < 45.0 * 45.0 || dx * cos(e1) + dy * sin(e1) < 0.5 ||
                           -(dx * cos(e2) + dy * sin(e2)) < 0.5;
                }
            }
            fn++;
            worst_px = out > worst_px ? out : worst_px;
            if ((out || changed == 0) && fbad++ == 0) {
                snprintf(ffail, sizeof(ffail), "; first '%s' (spacing %d): %d of %d changed px off the wedge", it->sub,
                         it->sub_ls, out, changed);
                dump("r2-fail-menu-setlife-sub");
            }
        }
    }
    check(fbad == 0 && fn > 0, "R2 fits menu 2P SET LIFE sub 'a / b' (framebuffer oracle): %d pairs of the widest and "
          "narrowest lives of each sign and digit count, every pixel the sub-line draws on its wedge (%d bad%s)", fn,
          fbad, ffail);
    app_set_start_life(0, 0);
    app_set_start_life(1, 0);
}

static void r2_fits_history(void)
{
    r2_fit_t a = { 0 };
    game_t *gm = (game_t *)G();   // the test sets the game clock: a long game's timestamps (no API sets the clock)
    // 2P, 250 one-change rows at the life limits, the clock past 9:59:00
    r2_players(2);
    app_reset();
    app_set_start_life(0, -998);   // never clamped: every tap makes a record
    app_set_start_life(1, 998);
    gm->clock_s = 35940;
    for (int k = 0; k < GAME_HIST_MAX; k++) {
        int p = k & 1, up = (k >> 1) & 1;
        app_tap(p ? 180 : 60, (p ? !up : up) ? 60 : 180);   // P1 -999 / -998, P2 999 / 998
        run_ms(1250);
    }
    check(game_hist_count(G()) == GAME_HIST_MAX && game_hist_rows(G()) == GAME_HIST_MAX,
          "R2 history full: %d records in %d rows (2P at the life limits, 9:59:00 on)", game_hist_count(G()),
          game_hist_rows(G()));
    r2_hist_rows(&a, "2P full");
    ui_show_screen("history");
    run_ms(30);
    dump("r2-history-full-2p");
    r2_dial_fit(&a, "history");
    // a plain 2P game into its second hour: "19 | 20" beside "1:00:0x"
    app_reset();
    app_set_start_life(0, 20);
    app_set_start_life(1, 20);
    gm->clock_s = 3600;
    app_tap(60, 180);
    run_ms(1250);
    app_tap(180, 180);
    run_ms(1250);
    app_tap(60, 60);
    run_ms(1250);
    r2_hist_rows(&a, "2P 20 after 1 h");
    ui_show_screen("history");
    run_ms(30);
    dump("r2-history-2p-1h");
    // one 250-record burst: the widest change "-1250" (the history holds 250 records), its UNDO "+1250 P1"
    app_reset();
    app_set_start_life(0, 999);
    for (int k = 0; k < GAME_HIST_MAX; k++) {
        app_swipe(false, 60, 120);
        run_ms(20);
    }
    r2_hist_rows(&a, "2P burst");
    r2_dial_fit(&a, "history");
    r2_dial_fit(&a, "menu");
    dump("r2-history-burst-2p");
    // 1P: the same burst
    r2_players(1);
    app_set_start_life(0, 999);
    for (int k = 0; k < GAME_HIST_MAX; k++) {
        app_swipe(false, 120, 120);
        run_ms(20);
    }
    r2_hist_rows(&a, "1P burst");
    r2_dial_fit(&a, "history");
    // the rows that ran together before ui_history_fit (R2), made by play: P1's burst beside P2's life, the clock set
    static const struct { int from, swipes, other; uint32_t clock; const char *nm; } wp[] = {
        { -899, -20, -999, 3600, "r2-history-worst-100" },     // "-100" beside "-999 | -999" from 1:00:00
        { 749, 50, 999, 36000, "r2-history-worst-250" },       // "+250" beside "999 | 999" from 10:00:00
        { 251, -250, -999, 600, "r2-history-worst-1250" },     // "-1250" beside "-999 | -999" from 10:00
        { 251, -250, -999, 999u * 3600, "r2-history-999h" },  // and its clock past 100 h: hours only, "999h"
        { 251, -250, -999, 0xFFFFFF00u, "r2-history-max-clock" } };   // and near the u32's end: "999h+"
    r2_players(2);
    for (size_t k = 0; k < sizeof(wp) / sizeof(wp[0]); k++) {
        app_reset();
        app_set_start_life(0, wp[k].from);
        app_set_start_life(1, wp[k].other);
        gm->clock_s = wp[k].clock;
        for (int s = 0; s < abs(wp[k].swipes); s++) {
            app_swipe(wp[k].swipes > 0, 60, 120);
            run_ms(20);
        }
        game_hist_row_t h;
        game_hist_row(G(), 0, &h);
        check(game_hist_rows(G()) == 1 && h.sum == wp[k].swipes * 5 && h.life[1] == wp[k].other,
              "R2 history worst pair %zu made: one row, change %d, totals %d | %d at %u s", k, h.sum, h.life[0],
              h.life[1], (unsigned)h.ts_s);
        r2_hist_rows(&a, wp[k].nm);
        ui_show_screen("history");
        run_ms(30);
        dump(wp[k].nm);
    }
    app_reset();
    app_set_start_life(0, 0);
    app_set_start_life(1, 0);
    ui_show_screen("counter");
    r2_fit_check(&a, "fits History full and at its widest (header every scroll place, rows at the life limits, "
                 "'-1250', 10:0x:xx, the worst pairs, UNDO sub) 4 px apart, inside the glass and off the wedges");
    r2_hist_sweep();
}

// The roller's names inside the 112 px name plate (x 64..175, rows 186..219; 2P: the name and the P1 / P2 line apart).
static void r2_fits_roller_names(void)
{
    r2_fit_t a = { 0 };
    r2_zone_t z = r2_zone(120);
    z.xmin = 68;
    z.xmax = 171;
    z.ymin = 188;
    z.ymax = 217;
    char nm[32], wid = '0';
    for (const char *h = "0123456789ABCDEF"; *h; h++) {   // the widest hex digit, for the widest CUSTOM name
        char a1[2] = { *h, 0 }, a2[2] = { wid, 0 };
        wid = th_text_width(TH_LABEL_B, 1, a1) > th_text_width(TH_LABEL_B, 1, a2) ? *h : wid;
    }
    int box[4], sb[4];
    for (int k = 0; k < CL_PALETTE_COUNT + 2; k++) {
        if (k < CL_PALETTE_COUNT) {
            snprintf(nm, sizeof(nm), "%s", cl_palette[k].name);
        } else if (k == CL_PALETTE_COUNT) {
            snprintf(nm, sizeof(nm), "CUSTOM #%c%c%c%c%c%c", wid, wid, wid, wid, wid, wid);
            if (th_text_width(TH_LABEL_B, 1, nm) > 104) {   // as roller_name shortens it: "#RRGGBB" alone
                memmove(nm, nm + 7, strlen(nm + 7) + 1);
            }
        } else {
            snprintf(nm, sizeof(nm), "IMAGE 18");
        }
        for (int two = 0; two < 2; two++) {
            r2_fit(&a, TH_LABEL_B, 1, 120, two ? 201 : 208, 0, nm, &z, box);
            if (two) {
                r2_fit(&a, TH_MICRO, 0, 120, 214, 0, "P2 \xC2\xB7 tap to switch", &z, sb);
                if (box[3] >= sb[1]) {
                    r2_fit_fail(&a, "'%s' rows %d..%d over the P1 / P2 line's %d..%d", nm, box[1], box[3], sb[1], sb[3]);
                }
            }
        }
    }
    r2_fit_check(&a, "fits roller names (palette, the widest CUSTOM #hex, IMAGE 18) inside the name plate, 1P and 2P");
}

// The overlays' texts as their draw callbacks place them, with the widest values (Set Life -999 / -999 in the
// counter's confirm).
static void r2_fits_overlays(void)
{
    r2_fit_t a = { 0 };
    int box[4];
    r2_zone_t lb = r2_zone(112);   // the low-battery ring is r 113..116
    r2_fit(&a, TH_STEP, 0, 120, 124, 0, "BATTERY 10 %", &lb, box);
    r2_fit(&a, TH_LABEL, 0, 120, 146, 0, "Plug in soon. Shown once.", &lb, box);
    r2_fit(&a, TH_MICRO, 1, 120, 170, 0, "TAP TO DISMISS", &lb, box);
    r2_zone_t g = r2_zone(117);
    r2_fit(&a, TH_STEP, 0, 120, 124, 0, "POWERING OFF", &g, box);
    r2_fit(&a, TH_LABEL, 0, 120, 148, 0, "release the button", &g, box);
    r2_fit(&a, TH_STEP, 1, 120, 112, 0, "UPDATE MODE", &g, box);
    r2_fit(&a, TH_LABEL, 0, 120, 140, 0, "Connect USB and run", &g, box);
    r2_fit(&a, TH_LABEL, 0, 120, 158, 0, "the update tool", &g, box);
    r2_fit(&a, TH_MICRO, 0, 120, 186, 0, "To leave: the tool's exit", &g, box);
    // the hold-confirms (the counter's and Update's): title and sub-line clear of the HOLD ring (r 61 round (119.5,
    // 135.5)), HOLD inside its disc (r 50), the hint below the ring
    r2_zone_t c = r2_zone(117);
    c.hx = 119.5;
    c.hy = 135.5;
    c.hr = 62;
    char sub[64];
    const char *titles[] = { "RESET GAME?", "SWITCH TO 2P?", "SWITCH TO 1P?", "UPDATE MODE?" };
    for (int k = 0; k < 4; k++) {
        r2_fit(&a, TH_STEP, 1, 120, 46, 0, titles[k], &c, box);
    }
    snprintf(sub, sizeof(sub), "life back to %d / %d \xC2\xB7 history cleared", -999, -999);   // ui_counter.c's %d
    r2_fit(&a, TH_MICRO, 0, 120, 64, 0, sub, &c, box);
    snprintf(sub, sizeof(sub), "life back to %d \xC2\xB7 history cleared", -999);
    r2_fit(&a, TH_MICRO, 0, 120, 64, 0, sub, &c, box);
    r2_fit(&a, TH_MICRO, 0, 120, 64, 0, "starts a new game", &c, box);
    r2_fit(&a, TH_MICRO, 0, 120, 64, 0, "the puck stops and waits for the PC", &c, box);
    r2_fit(&a, TH_MICRO, 0, 120, 214, 0, "tap outside to cancel", &c, box);
    r2_zone_t in = r2_zone(999);
    in.ymin = 86;    // inside the HOLD disc: r <= 48 round (119.5, 135.5) is checked by its box below
    r2_fit(&a, TH_LABEL_B, 2, 120, 154, 0, "HOLD", &in, box);
    if (hypot(box[0] - 119.5, box[1] - 135.5) > 48 || hypot(box[2] - 119.5, box[3] - 135.5) > 48 ||
            hypot(box[0] - 119.5, box[3] - 135.5) > 48 || hypot(box[2] - 119.5, box[1] - 135.5) > 48) {
        r2_fit_fail(&a, "HOLD [%d,%d,%d,%d] not inside its disc", box[0], box[1], box[2], box[3]);
    }
    // the radial: each label inside its quadrant's band (r 54..114, a0 + 2 .. a0 + 88); CANCEL inside the r 46 disc
    static const struct { int a0; const char *l; } q[] = { { 270, "MENU" }, { 0, "TO 2P" }, { 0, "TO 1P" },
                                                            { 90, "HISTORY" }, { 180, "RESET" } };
    for (size_t k = 0; k < sizeof(q) / sizeof(q[0]); k++) {
        int lx, ly;
        th_pt(84, q[k].a0 + 45, &lx, &ly);
        r2_zone_t w = r2_zone(113);
        w.rmin = 55;
        w.a0 = q[k].a0 + 2;
        w.a1 = (q[k].a0 + 88) % 360;
        r2_fit(&a, TH_LABEL_B, 1, lx, ly + 16, 0, q[k].l, &w, box);
    }
    r2_zone_t cd = r2_zone(43);
    r2_fit(&a, TH_MICRO, 1, 120, 137, 0, "CANCEL", &cd, box);
    r2_fit_check(&a, "fits overlay texts (low battery, power-off, Update mode, the hold-confirms with -999 / -999, "
                 "the radial) inside their zones, every glyph in its font");
}

// =====================================================================================================================
// 4. First boot: every screen from settings_defaults() and game_defaults(), 1P and 2P
// =====================================================================================================================
static void r2_first_boot(void)
{
    settings_t ds;
    static game_t gd;
    settings_defaults(&ds);
    game_defaults(&gd);
    app_set_brightness(ds.brightness);
    app_set_battery_mode(settings_battery_mode(&ds));
    app_set_autooff(ds.autooff_enabled, ds.autooff_min);
    app_set_autodim(ds.autodim);
    app_set_image(0, ds.image[0]);
    app_set_image(1, ds.image[1]);
    app_set_color(0, ds.color[0]);
    app_set_color(1, ds.color[1]);
    r2_players(gd.players);
    app_timer_enable(false);
    app_timer_set_duration(gd.timer.duration_s);
    app_set_start_life(0, gd.start_life[0]);
    app_set_start_life(1, gd.start_life[1]);
    app_reset();
    const settings_t *s = S();
    const game_t *g = G();
    bool same = s->brightness == ds.brightness && s->show_battery == ds.show_battery &&
                s->autooff_enabled == ds.autooff_enabled && s->autooff_min == ds.autooff_min &&
                s->color[0] == ds.color[0] && s->color[1] == ds.color[1] && s->image[0] == ds.image[0] &&
                s->image[1] == ds.image[1] && s->battery_pct == ds.battery_pct && s->autodim == ds.autodim &&
                g->players == gd.players && g->life[0] == gd.life[0] && g->start_life[0] == gd.start_life[0] &&
                g->timer.state == gd.timer.state && g->timer.duration_s == gd.timer.duration_s && game_hist_count(g) == 0;
    check(same, "R2 first boot: the model is settings_defaults() and game_defaults() (colours %06lX / %06lX, "
          "brightness %d, battery mode %d, timer off at %u s)", (unsigned long)s->color[0], (unsigned long)s->color[1],
          s->brightness, app_battery_mode(), (unsigned)g->timer.duration_s);
    static const char *const scr[] = { "counter", "menu", "setlife", "colours", "timer", "history", "settings",
                                       "brightness", "autooff", "system", "coin", "wifi" };
    for (int players = 1; players <= 2; players++) {
        if (players == 2) {
            app_toggle_players();   // a 2P first game: the same defaults otherwise
        }
        r2_fit_t a = { 0 };
        int blank = 0;
        char bl[96] = "";
        for (size_t k = 0; k < sizeof(scr) / sizeof(scr[0]); k++) {
            ui_show_screen(scr[k]);
            run_ms(50);
            char nm[48];
            snprintf(nm, sizeof(nm), "r2-default-%dp-%s", players, scr[k]);
            dump(nm);
            uint16_t bg = px(120, 2);   // void, or the black field
            int ink = 0;
            for (int y = 0; y < 240; y++) {
                for (int x = 0; x < 240; x++) {
                    ink += cl_contrast(r2_at(x, y), r2_rgb(bg)) >= 3.0;
                }
            }
            if (ink < 300 || !screen_is(scr[k])) {
                blank++;
                size_t l = strlen(bl);
                snprintf(bl + l, sizeof(bl) - l, " %s (%d px)", scr[k], ink);
            }
            if (strcmp(scr[k], "counter") && strcmp(scr[k], "colours") && strcmp(scr[k], "wifi")) {
                r2_dial_fit(&a, scr[k]);
            }
        }
        ui_show_screen("counter");
        run_ms(50);
        frame();
        int w = 0;
        for (int p = 0; p < players; p++) {
            const cl_geom_t *ge = cl_geom(players == 2 ? (p ? CL_2P_RIGHT : CL_2P_LEFT) : CL_1P, CL_D);
            w += count(ge->ink[0], ge->ink[2], ge->ink[1], ge->ink[3], 0xFFFFFFu) > 300;
        }
        check(blank == 0 && a.bad == 0 && w == players && px(30, 120) == 0,
              "R2 first boot %dP: %d screens from the defaults (dumps r2-default-%dp-*), none blank (%d:%s), every wedge "
              "text fits (%d of %d%s%s), the 0 white on black in each half (%d)", players,
              (int)(sizeof(scr) / sizeof(scr[0])), players, blank, bl, a.n - a.bad, a.n, a.bad ? ": " : "", a.fails, w);
    }
    r2_players(1);
}

// =====================================================================================================================
// 5. Background images: the digits' auto-contrast against the band, both players, and the plates opaque
// =====================================================================================================================
static void r2_make_image(uint8_t *body, uint32_t band, const char *name)
{
    uint8_t *pix = body + IMGSLOT_HDR_LEN;
    uint16_t in = rgb565(band), out = rgb565(band ^ 0xFFFFFFu);   // outside the band: the opposite (never used)
    for (int y = 0; y < 240; y++) {
        for (int x = 0; x < 240; x++) {
            uint16_t v = y >= IMGSLOT_BAND_Y0 && y <= IMGSLOT_BAND_Y1 ? in : out;
            pix[(y * 240 + x) * 2] = (uint8_t)(v >> 8);
            pix[(y * 240 + x) * 2 + 1] = (uint8_t)v;
        }
    }
    imgslot_hdr_t h = { IMGSLOT_BAND_Y0, IMGSLOT_BAND_Y1, 0, band, imgslot_crc32(0, pix, IMGSLOT_PIX_LEN), { 0 } };
    snprintf(h.name, sizeof(h.name), "%s", name);
    imgslot_encode(&h, body);
}

static void r2_images(void)
{
    static const uint32_t bands[] = { 0x000000u, 0xFFFFFFu, 0x777777u, 0xFF0000u, 0x10FF00u, 0x1F4BFFu };
    enum { NB = sizeof(bands) / sizeof(bands[0]) };
    static uint8_t body[IMGSLOT_UPLOAD_LEN];
    int slot[NB + 1], ns = 0, up = 0;
    for (int k = 0; k < IMGSLOT_COUNT && ns < NB + 1; k++) {
        if (images_state(k) == IMG_EMPTY) {
            slot[ns++] = k;
        }
    }
    for (int i = 0; i < ns; i++) {
        char nm[24];
        if (i < NB) {
            snprintf(nm, sizeof(nm), "band %06lX", (unsigned long)bands[i]);
            r2_make_image(body, bands[i], nm);
        } else {
            r2_make_image(body, 0x404040u, "WWWWWWWWWWWWWWWWWWWWWWW");   // 23 characters: the longest name
        }
        up += p4_upload(slot[i], body, IMGSLOT_UPLOAD_LEN) == IMGUP_OK;
    }
    check(ns == NB + 1 && up == ns, "R2 images: %d test images with uniform bands (black, white, mid grey, red, #10FF00, "
          "cobalt) and a 23-character name uploaded through imgupload (%d ok)", ns, up);
    if (ns < NB + 1) {
        return;
    }
    r2_acc_t dig, plates;
    r2_acc_init(&dig, "image-digits", 3.0);
    r2_acc_init(&plates, "image-plates", 4.5);
    static const int vals[] = { 30, -888, 6 };
    app_set_battery_mode(2);
    for (int players = 1; players <= 2; players++) {
        for (int i = 0; i < NB; i++) {
            int i2 = (i + 1) % NB;
            for (size_t v = 0; v < sizeof(vals) / sizeof(vals[0]); v++) {
                p4_counter(players, slot[i] + 1, players == 2 ? slot[i2] + 1 : 0, vals[v], -vals[v]);
                for (int p = 0; p < players; p++) {
                    uint32_t band = bands[p ? i2 : i], d = cl_digit_colour(band);
                    const cl_geom_t *g = cl_geom(players == 2 ? (p ? CL_2P_RIGHT : CL_2P_LEFT) : CL_1P,
                                                 cl_class_of(G()->life[p]));
                    int n = count(g->ink[0], g->ink[2], g->ink[1], g->ink[3], d);
                    char want[32];
                    snprintf(want, sizeof(want), "\"digit\":\"%06lX\"", (unsigned long)d);
                    // the band beside the number, clear of every class's ink box (1P "6" covers x 58..181 from y 27)
                    uint32_t bg = players == 2 ? r2_at(p ? 200 : 40, 30) : r2_at(30, 40);
                    r2_acc(&dig, n > 200 && strstr(boxes(), want) != NULL, r2_cr(d, bg), "%dP P%d band %06lX %d",
                           players, p + 1, (unsigned long)band, G()->life[p]);
                }
            }
            // the plates over the images: opaque void under their text (UX-SPEC 4.1, Phase 4 amendment)
            set_life_direct(0, 20);
            set_life_direct(1, 20);
            app_timer_enable(true);
            app_timer_set_duration(3600);
            app_timer_toggle();
            run_ms(1100);
            tap(players == 2 ? 60 : 120, 60);
            frame();
            int b[4], cb[4];
            char t[16];
            bool tv = r2_el(boxes(), "timer", b, t, sizeof(t)), cv = r2_el(boxes(), "chip", cb, t, sizeof(t));
            uint16_t v = rgb565(TH_VOID);
            bool opaque = tv && cv && px(b[0] + 3, b[1] + 9) == v && px(b[0] + b[2] - 5, b[1] + 9) == v &&
                          px(102, 224) == v && px(137, 224) == v && px(cb[0] + 4, cb[1] + cb[3] / 2) == v;
            double c = r2_cr2(TH_TEXT, b[0] + 3, b[1] + 9, b[0] + b[2] - 5, b[1] + 9);
            double c2 = r2_cr2(TH_LIME, 102, 224, 137, 224), c3 = r2_cr(TH_CYAN, r2_at(cb[0] + 4, cb[1] + cb[3] / 2));
            c = c2 < c ? c2 : c;
            c = c3 < c ? c3 : c;
            r2_acc(&plates, opaque && count(b[0] + 16, b[0] + b[2] - 4, b[1] + 2, b[1] + b[3] - 3, TH_TEXT) >= 8, c,
                   "%dP band %06lX", players, (unsigned long)bands[i]);
            app_timer_enable(false);
            run_ms(1600);
        }
    }
    p4_counter(2, slot[2] + 1, slot[3] + 1, -888, 6);
    dump("r2-image-2p-grey-red");
    // the roller over an image: its plates opaque, and the 23-character name inside its plate (shortened by the code)
    r2_players(1);
    app_set_image(0, slot[NB] + 1);
    ui_show_screen("colours");
    run_ms(30);
    frame();
    uint16_t v = rgb565(TH_VOID);
    int spill = count(0, 63, 186, 219, TH_TEXT) + count(176, 239, 186, 219, TH_TEXT);
    check(px(100, 22) == v && px(140, 22) == v && px(100, 189) == v && spill == 0 && count(66, 174, 196, 211, TH_TEXT) > 30,
          "R2 images: the roller over an image: plates opaque void, the longest name inside its plate (%d px spill)", spill);
    dump("r2-image-roller-long-name");
    app_set_image(0, 0);
    app_set_image(1, 0);
    app_set_battery_mode(0);
    ui_show_screen("counter");
    r2_acc_check(&dig, "image digits in cl_digit_colour(band) on the band, 6 bands, 1P and 2P (both halves, two images)");
    r2_acc_check(&plates, "image plates (chip, pill, battery) opaque void under their text over every band, 1P and 2P");
    for (int i = 0; i < ns; i++) {
        imgslot_delete(images_flash_ops(), slot[i]);
        images_write_end(slot[i]);
    }
}

// =====================================================================================================================
static void r2_tests(void)
{
    settings_t keep = *S();
    // 1, 2: colour and legibility
    r2_counter_chip();
    r2_counter_plates();
    r2_counter_alert();
    r2_counter_overlays();
    r2_colours_screen();
    r2_history_dots();
    r2_coin();
    r2_invariance();
    r2_tokens();
    // 3: fits at the extremes
    r2_fits_digits_all();
    r2_fits_digits_frame();
    r2_fits_counter();
    r2_fits_chip_values();
    r2_fits_pill_compact();
    r2_fits_dials();
    r2_fits_history();
    r2_fits_roller_names();
    r2_fits_overlays();
    // 5: images (before first boot, so first boot leaves nothing behind)
    r2_images();
    // 4: first boot
    r2_first_boot();
    // as the checks after this found it
    app_set_brightness(keep.brightness);
    app_set_autooff(keep.autooff_enabled, keep.autooff_min);
    app_set_color(0, keep.color[0]);
    app_set_color(1, keep.color[1]);
    app_set_image(0, keep.image[0]);
    app_set_image(1, keep.image[1]);
    app_set_battery_mode(0);
    app_timer_enable(false);
    devcmd_battery_fake_pct(-1);
    r2_players(1);
    app_reset();
    ui_show_screen("counter");
    run_ms(1600);
}
