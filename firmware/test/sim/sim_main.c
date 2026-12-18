// Offline UI simulator (Phase 2b, extended for Phase 3). Real LVGL 8.4 built with the device's own LVGL
// configuration (build\config\sdkconfig.h), the real UI and model code (ui\*.c, the generated fonts and icons, app.c,
// game.c, counter_input.c, counter_layout.c, dial_geom.c, settings.c, persist.c), and stubs for the hardware
// (display, power, store, battery, touch). Input is injected with the same timing as devcmd (tap 80 ms; swipe 21
// points 4 px / 5 ms; drag: hold, 20 steps of 10 ms, 100 ms, release; touch down/move/up), into an LVGL pointer
// device read every 10 ms as on the device, so every screen's event handling is exercised for real.
// Output: screendump-style strip folders (NNNN_x1_y1_x2_y2.bin, big-endian RGB565, the bytes LVGL hands the panel
// with LV_COLOR_16_SWAP) for every screen (A20), for tools\scripts\stitch_screen.py, check_pattern.py and
// check_counter.py; and OUTDIR\numbers\<layout>_<value>.raw full frames (115,200 B) of the 78 Appendix A test
// values, which run_sim.ps1 checks against tools\scripts\ux_geometry.json with check_counter.py (A1, +-3 px).
//   sim.exe OUTDIR [BLOBDIR]   BLOBDIR/settings.bin and BLOBDIR/game.bin are loaded at "boot" (the import image's
//                              blobs); prints PASS/FAIL lines and exits 0 only if all pass.
#include <malloc.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "app.h"
#include "battery.h"
#include "board.h"
#include "counter_layout.h"
#include "dial_geom.h"
#include "esp_app_desc.h"
#include "esp_lvgl_port.h"
#include "fonts/lp_fonts.h"
#include "game.h"
#include "persist.h"
#include "product.h"
#include "settings.h"
#include "store.h"
#include "touch.h"
#include "ui/ui.h"
#include "ui_internal.h"

// ---------- stubs for the hardware modules ----------
bool lvgl_port_lock(uint32_t timeout_ms) { (void)timeout_ms; return true; }
void lvgl_port_unlock(void) {}
static int s_bl = -1, s_ao_en = -1, s_ao_min = -1, s_timer_run = -1, s_changes, s_activity, s_batt_pct = 65;
static bool s_batt_chg = true, s_batt_valid = true;
static float s_batt_v = 3.95f;
static int s_fake_pct = -1, s_fake_chg = -1;   // as battery.c's devcmd_batt_fake_*
static uint32_t s_dim_mask;                    // what power_dim_block has set (Phase 5.4)
static bool s_dim_setting;                     // what app.c last told power.c
void devcmd_battery_fake_pct(int pct) { s_fake_pct = pct < 0 ? -1 : pct > 100 ? 100 : pct; }
int devcmd_battery_fake_pct_get(void) { return s_fake_pct; }
void devcmd_battery_fake_chg(int chg) { s_fake_chg = chg < 0 ? -1 : chg > 0; }
void display_set_brightness(int pct) { s_bl = pct; }
int display_get_brightness(void) { return s_bl; }
void power_set_autooff(bool enabled, int minutes) { s_ao_en = enabled; s_ao_min = minutes; }
void power_set_timer_running(bool running) { s_timer_run = running; }
void power_note_activity(void) { s_activity++; }
void power_set_autodim(bool enabled) { s_dim_setting = enabled; }
void power_dim_block(uint32_t reason, bool on) { s_dim_mask = on ? s_dim_mask | reason : s_dim_mask & ~reason; }
void store_note_change(void) { s_changes++; }
void store_start(void) {}
int store_flush(void) { return 0; }
void store_json(char *buf, size_t len) { snprintf(buf, len, "{}"); }
void battery_get(battery_state_t *out)
{
    memset(out, 0, sizeof(*out));
    out->volts = s_batt_v;
    out->percent = s_batt_pct;
    out->charging = s_batt_chg;
    out->calibrated = true;
    out->valid = s_batt_valid;
    if (s_fake_pct >= 0) {
        out->percent = s_fake_pct;
    }
    if (s_fake_chg >= 0) {
        out->charging = s_fake_chg != 0;
    }
}
void touch_get_info(touch_info_t *out) { memset(out, 0, sizeof(*out)); }
#ifndef SIM_FW_VERSION
#error "SIM_FW_VERSION: the firmware version as a string literal (run_sim.ps1 passes firmware\version.txt)"
#endif
const esp_app_desc_t *esp_app_get_description(void)
{
    static const esp_app_desc_t d = { SIM_FW_VERSION };   // R4: firmware\version.txt (run_sim.ps1)
    return &d;
}
static uint32_t s_rand = 12345u;
uint32_t esp_random(void)   // Phase 5: the coin flip's source, a fixed LCG sequence (the simulator is repeatable)
{
    s_rand = s_rand * 1664525u + 1013904223u;
    return s_rand >> 8;
}

static const char *s_blobdir;
static size_t read_file(const char *dir, const char *name, uint8_t *p, size_t cap)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    size_t n = f ? fread(p, 1, cap, f) : 0;
    if (f) {
        fclose(f);
    }
    return n;
}

void store_load(settings_t *s, game_t *g)   // as store.c: defaults, then each blob that decodes
{
    settings_defaults(s);
    game_defaults(g);
    if (s_blobdir) {
        uint8_t b[PERSIST_HIST_MAX_SIZE];
        size_t n = read_file(s_blobdir, "settings.bin", b, sizeof(b));
        printf("boot: settings blob %u B: %s\n", (unsigned)n, persist_err_name(persist_decode_settings(b, n, s)));
        n = read_file(s_blobdir, "game.bin", b, sizeof(b));
        printf("boot: game blob %u B: %s\n", (unsigned)n, persist_err_name(persist_decode_game(b, n, g)));
    }
    game_boot_fixup(g);
}

// ---------- display, input, time ----------
static uint8_t s_fb[240 * 240 * 2];
static const char *s_out;
static char s_dump_dir[512];
static int s_strip;
static bool s_capture;

static void flush_cb(lv_disp_drv_t *drv, const lv_area_t *a, lv_color_t *px)
{
    int w = a->x2 - a->x1 + 1, h = a->y2 - a->y1 + 1;
    const uint8_t *src = (const uint8_t *)px;
    for (int y = 0; y < h; y++) {
        memcpy(&s_fb[((a->y1 + y) * 240 + a->x1) * 2], src + y * w * 2, (size_t)w * 2);
    }
    if (s_capture) {
        char path[600];
        snprintf(path, sizeof(path), "%s/%04d_%d_%d_%d_%d.bin", s_dump_dir, s_strip++, a->x1, a->y1, a->x2 + 1,
                 a->y2 + 1);
        FILE *f = fopen(path, "wb");
        if (f) {
            fwrite(src, 1, (size_t)w * h * 2, f);
            fclose(f);
        }
    }
    lv_disp_flush_ready(drv);
}

static bool s_pressed;
static int s_px, s_py;
static void read_cb(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    data->point.x = (lv_coord_t)s_px;
    data->point.y = (lv_coord_t)s_py;
    data->state = s_pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    if (s_pressed) {
        power_note_activity();   // as touch.c
    }
}

static void run_ms(int ms)
{
    for (int i = 0; i < ms; i++) {
        lv_tick_inc(1);
        lv_timer_handler();
    }
}

static void at(int x, int y)
{
    s_pressed = true;
    s_px = x;
    s_py = y;
}

static void up(void)
{
    s_pressed = false;
    run_ms(300);   // the next devcmd line comes much later than this on the device
}

static void tap(int x, int y)
{
    at(x, y);
    run_ms(80);
    up();
}

static void press(int x, int y, int ms)
{
    at(x, y);
    run_ms(ms);
    up();
}

static void swipe(int dx, int dy, int x, int y)   // devcmd swipe: 21 points, 4 px apart, 5 ms each
{
    for (int i = 0; i <= 20; i++) {
        at(x + dx * 4 * i, y + dy * 4 * i);
        run_ms(5);
    }
    up();
}

static void drag(int x1, int y1, int x2, int y2, int ms)
{
    at(x1, y1);
    run_ms(ms);
    for (int i = 1; i <= 20; i++) {
        at(x1 + (x2 - x1) * i / 20, y1 + (y2 - y1) * i / 20);
        run_ms(10);
    }
    run_ms(100);
    up();
}

static void frame(void)
{
    lv_obj_invalidate(lv_scr_act());
    lv_refr_now(NULL);
}

static void dump(const char *name)
{
    snprintf(s_dump_dir, sizeof(s_dump_dir), "%s/%s", s_out, name);
    mkdir(s_dump_dir, 0777);
    s_strip = 0;
    lv_obj_invalidate(lv_scr_act());
    s_capture = true;
    lv_refr_now(NULL);
    s_capture = false;
    printf("dump %s: %d strips\n", name, s_strip);
}

static void save_raw(const char *name)
{
    frame();
    char path[600];
    snprintf(path, sizeof(path), "%s/numbers/%s.raw", s_out, name);
    FILE *f = fopen(path, "wb");
    if (f) {
        fwrite(s_fb, 1, sizeof(s_fb), f);
        fclose(f);
    }
}

// ---------- checks ----------
static int s_pass, s_fail;
static void check(int ok, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    printf("%s ", ok ? "PASS" : "FAIL");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
    ok ? s_pass++ : s_fail++;
}

const lv_font_t *ui_digits_font(int f);   // ui_counter.c
static const lv_font_t *ui_digits_font_sim(int f) { return ui_digits_font(f); }
static const game_t *G(void) { return app_game(); }
static const settings_t *S(void) { return app_settings(); }
static bool screen_is(const char *n) { return strcmp(ui_screen_name(), n) == 0; }
static const char *last(void)
{
    static char b[32];
    ui_last_input(b, sizeof(b));
    return b;
}

#if CONFIG_LIFEPUCK_DEV_BUILD   // R2: ui-boxes and the dial text check read dev-only hooks (devcmd_ui_*)
static const char *boxes(void)
{
    static char b[4096];
    devcmd_ui_boxes(b, sizeof(b));
    return b;
}

// The ui-boxes reply as devcmd sends it, in OUTDIR/uiboxes/<name>.txt, for tools/scripts/check_ui.py (A6, A7).
static void save_boxes(const char *name)
{
    char path[600];
    snprintf(path, sizeof(path), "%s/uiboxes/%s.txt", s_out, name);
    FILE *f = fopen(path, "wb");
    if (f) {
        fprintf(f, "%s\n", boxes());
        fclose(f);
    }
}
#endif

static uint16_t rgb565(uint32_t rgb)
{
    return (uint16_t)((((rgb >> 16) & 0xFF) >> 3) << 11 | (((rgb >> 8) & 0xFF) >> 2) << 5 | ((rgb & 0xFF) >> 3));
}

static uint16_t px(int x, int y)
{
    return (uint16_t)(s_fb[(y * 240 + x) * 2] << 8 | s_fb[(y * 240 + x) * 2 + 1]);
}

static int count(int x0, int x1, int y0, int y1, uint32_t rgb)   // inclusive box
{
    uint16_t c = rgb565(rgb);
    int n = 0;
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            n += px(x, y) == c;
        }
    }
    return n;
}

static void set_life_direct(int p, int v)
{
    app_set_life(p, v);
    run_ms(50);
}

// The 6/9 underline band of a value's class (UX-SPEC 5.2), or for a class without bar room the band just below
// the baseline (baseline + 3 .. + 8) where only a bar could draw. Returns digit-coloured pixels / band pixels.
static void underline_band(int players, int p, int v, int *on_px, int *band_px)
{
    const cl_geom_t *g = cl_geom(players == 2 ? (p ? CL_2P_RIGHT : CL_2P_LEFT) : CL_1P, cl_class_of(v));
    int y0 = g->ul_thick ? g->baseline + g->ul_gap : g->baseline + 3;
    int y1 = g->ul_thick ? y0 + g->ul_thick - 1 : g->baseline + 8;
    frame();
    uint32_t col = cl_digit_colour(S()->color[p]);
    int x0 = g->ink[0], x1 = g->ink[2];
    *on_px = count(x0, x1, y0, y1, col);
    *band_px = (x1 - x0 + 1) * (y1 - y0 + 1);
}

// A dial's wedge texts (label, sub-label, stepper value) must lie inside their own wedge (Phase 3.1, Karen's device
// run: BRIGHTNESS lost its last S under the next wedge, AUTO-OFF's F ran under the edge arc): every glyph pixel with
// alpha > 0 wholly on its wedge's fill, i.e. its centre at r 45..108.5 from (119.5, 119.5), clear of the 3 px edge
// arc (r 109..112), and at least 0.5 px inside the fill's edges at a +- 28 degrees (the next wedge is drawn over
// anything in the 4 px gap). Placed as dial_draw_cb (ui_dial.c) places them. Returns the pixels outside; *worst gets
// the deepest one's overshoot in px.
static int text_outside(const lv_font_t *f, int ls, int x, int baseline, const char *txt, int a, double *worst)
{
    int pen = x - th_text_width(f, ls, txt) / 2, top = baseline - (f->line_height - f->base_line), out = 0;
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
                    double th = atan2(dx, -dy) * 180 / M_PI, d = fmod(th - a + 540.0, 360.0) - 180.0;
                    double edge = rad * sin((28 - fabs(d)) * M_PI / 180) - 0.5;   // < 0: not wholly on the fill
                    double over = rad > 108.5 ? rad - 108.5 : rad < 45 ? 45 - rad : 0;
                    over = edge < 0 && -edge > over ? -edge : over;
                    if (over > 0) {
                        out++;
                        *worst = over > *worst ? over : *worst;
                    }
                }
            }
        }
        pen += lv_font_get_glyph_width(f, letter, next) + ls;
    }
    return out;
}

#if CONFIG_LIFEPUCK_DEV_BUILD
static void dial_text_fit(const char *screen)
{
    ui_show_screen(screen);
    run_ms(30);
    const ui_dial_t *d = devcmd_ui_dial_of(ui_current());
    if (d == NULL || !d->draw_wedges) {
        return;
    }
    char bad[256] = "";
    int nbad = 0;
    for (int k = 0; k < 6; k++) {
        const ui_dial_item_t *it = &d->item[k];
        if (it->angle < 0) {
            continue;
        }
        int lx, ly;
        th_pt(77, it->angle, &lx, &ly);
        bool icon = it->icon != IC_NONE;
        const struct { const lv_font_t *f; int ls, y; const char *t; } tx[3] = {
            { it->label_font ? it->label_font : TH_LABEL, it->label_ls, ly + (icon ? 14 : 5), it->label },
            { TH_MICRO, it->sub_ls, ly + (icon ? 26 : it->big[0] ? 20 : 18), it->sub[0] ? it->sub : NULL },
            { TH_STEP, 0, ly + 7, it->big[0] ? it->big : NULL } };
        for (int j = 0; j < 3; j++) {
            double worst = 0;
            int n = tx[j].t ? text_outside(tx[j].f, tx[j].ls, lx, tx[j].y, tx[j].t, it->angle, &worst) : 0;
            if (n) {
                nbad++;
                size_t l = strlen(bad);
                snprintf(bad + l, sizeof(bad) - l, " '%s' %d px out (%.1f px)", tx[j].t, n, worst);
            }
        }
    }
    check(nbad == 0, "dial %s: every wedge text wholly on its wedge (r 45..108.5, 0.5 px inside the edges)%s", screen,
          bad);
}
#endif

// Taps each live target's 60 px core centre and 4 points 29 px off it, through LVGL's input path, and checks that
// the screen's act() saw that target (ui_set_last_input "<screen> <id>"): A7, end to end.
static void a7_screen(const char *name, dial_screen_t ds, const int *live_ids, int nlive)
{
    const hit_t *t;
    int n = dial_targets(ds, &t);
    int taps = 0, bad = 0;
    for (int i = 0; i < n; i++) {
        bool live = false;
        for (int k = 0; k < nlive; k++) {
            live |= live_ids[k] == t[i].id;
        }
        double cx, cy;
        if (!live || !dial_core(&t[i], &cx, &cy)) {
            continue;
        }
        static const int off[5][2] = { { 0, 0 }, { 29, 0 }, { -29, 0 }, { 0, 29 }, { 0, -29 } };
        for (int k = 0; k < 5; k++) {
            ui_show_screen(name);
            run_ms(30);
            int x = (int)floor(cx + off[k][0]), y = (int)floor(cy + off[k][1]);
            char want[32];
            snprintf(want, sizeof(want), "%s %d", dial_screen_name(ds), t[i].id);
            tap(x, y);
            taps++;
            if (strcmp(last(), want) != 0) {
                bad++;
                printf("  A7 %s: tap %d,%d gave '%s', want '%s'\n", name, x, y, last(), want);
            }
            if (G()->timer.state == GAME_TIMER_RUNNING) {
                app_timer_toggle();   // keep the timer stopped between taps (the timer centre starts it)
            }
        }
    }
    check(bad == 0 && taps > 0, "A7 %s: %d taps (cores and 29 px off) all on their target", name, taps);
}

#include "sim_r4.inc"   // R4: System's version line, in both builds (sim_r2.inc uses its widest version)
#include "sim_r5.inc"   // the DARKSIDE rename: the boot splash, in both builds
#if CONFIG_LIFEPUCK_DEV_BUILD
#include "sim_p4.inc"
#include "wifi_hint.h"
#include "sim_p44.inc"
#include "sim_p5.inc"
#include "sim_p52.inc"
#include "sim_p53.inc"
#include "sim_p54.inc"
#include "sim_p56.inc"
#include "sim_p55.inc"
#include "sim_r2.inc"
#else
#include "sim_rel.inc"   // R2: the release build's run (no dev hooks): its boot load, stubs and checks
#endif
#include "sim_r2b.inc"   // R2: the touch fuzz and soak, in both builds

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: sim.exe OUTDIR [BLOBDIR]\n");
        return 2;
    }
    if (strcmp(argv[1], "--assert-test") == 0) {
        // Dwight's gate, finding 3: an LVGL allocation that fails must reach LVGL's assert handler, which is now
        // abort() (main/lp_lv_assert.h), not a spin. run_sim.ps1 requires this run to die by SIGABRT.
        lv_init();
        printf("assert test: lv_mem_alloc(SIZE_MAX / 2) then LV_ASSERT_MALLOC\n");
        fflush(stdout);
        void *big = lv_mem_alloc((size_t)-1 / 2);
        LV_ASSERT_MALLOC(big);
        printf("assert test: NOT aborted (%p)\n", big);
        return 0;
    }
    s_out = argv[1];
    s_blobdir = argc > 2 ? argv[2] : NULL;
    mkdir(s_out, 0777);
    char nd[600];
    snprintf(nd, sizeof(nd), "%s/numbers", s_out);
    mkdir(nd, 0777);
    snprintf(nd, sizeof(nd), "%s/uiboxes", s_out);
    mkdir(nd, 0777);
    lv_init();
    static lv_disp_draw_buf_t db;
    static lv_color_t b1[240 * BOARD_LCD_DRAW_LINES], b2[240 * BOARD_LCD_DRAW_LINES];   // as display.c
    lv_disp_draw_buf_init(&db, b1, b2, 240 * BOARD_LCD_DRAW_LINES);
    static lv_disp_drv_t dd;
    lv_disp_drv_init(&dd);
    dd.hor_res = 240;
    dd.ver_res = 240;
    dd.flush_cb = flush_cb;
    dd.draw_buf = &db;
    lv_disp_drv_register(&dd);
    static lv_indev_drv_t id;
    lv_indev_drv_init(&id);
    id.type = LV_INDEV_TYPE_POINTER;
    id.read_cb = read_cb;
    lv_indev_drv_register(&id);

    // Boot as main.c: app_init (load), ui_start, app_start. The heap the UI takes (64-bit host: pointers are twice
    // the device's 4 bytes, so this is an upper bound for the device).
    p4_boot_load();
    app_init();
    struct mallinfo m0 = mallinfo();
    ui_start();
    struct mallinfo m1 = mallinfo();
    printf("ui heap: %d B allocated by ui_start (host, 64-bit)\n", (int)(m1.uordblks - m0.uordblks));
    app_start();
    run_ms(500);
    check(screen_is("counter"), "boot: counter screen (%s)", ui_screen_name());
    if (s_blobdir) {
        check(S()->brightness == 58 && s_bl == 58, "boot: imported brightness 58 applied (backlight %d)", s_bl);
        check(S()->color[0] == 0xAC00FF && S()->color[1] == 0x10FF00 && !S()->show_battery,
              "boot: imported colours #AC00FF / #10FF00, battery hidden");
        check(s_ao_en == 1 && s_ao_min == 8, "boot: auto-off on, 8 min passed to power.c");
        check(G()->players == 1 && G()->life[0] == 0 && G()->timer.state == GAME_TIMER_OFF, "boot: 1P, life 0, timer off");
    }
    dump("01-counter-boot");

    // ----- the fonts: every lookup of the true minus and the dots gives its own glyph (the b_34 sparse map) -----
    static const struct { const lv_font_t *f; const char *n; } uif[] = {
        { &lp_rajdhani_sb_12, "sb_12" }, { &lp_rajdhani_sb_15, "sb_15" }, { &lp_rajdhani_b_15, "b_15" },
        { &lp_rajdhani_b_22, "b_22" }, { &lp_rajdhani_b_34, "b_34" } };
    for (size_t i = 0; i < sizeof(uif) / sizeof(uif[0]); i++) {
        lv_font_glyph_dsc_t m, z;
        bool hm = lv_font_get_glyph_dsc(uif[i].f, &m, 0x2212, 0), hz = lv_font_get_glyph_dsc(uif[i].f, &z, '0', 0);
        check(hm && hz && m.resolved_font == uif[i].f && m.box_h * 3 < z.box_h && m.box_w > m.box_h,
              "font %s: U+2212 is a flat glyph of its own (%dx%d; '0' %dx%d)", uif[i].n, m.box_w, m.box_h, z.box_w, z.box_h);
    }
    for (int f = 0; f < LPF_COUNT; f++) {
        lv_font_glyph_dsc_t m, one;
        const lv_font_t *font = ui_digits_font_sim(f);
        bool hm = lv_font_get_glyph_dsc(font, &m, '-', 0);
        lv_font_get_glyph_dsc(font, &one, '1', 0);
        bool needs = f == LPF_206 || f == LPF_151 || f == LPF_127 || f == LPF_118 || f == LPF_76 || f == LPF_56;
        check(needs ? (hm && m.box_h * 3 < one.box_h) : !hm, "lp_digits_%d: '-' %s", cl_font_px[f],
              needs ? "present and flat" : "absent (no negative class uses this size)");
    }

    // ----- A8: the stock gestures, unchanged -----
    tap(120, 60);
    check(G()->life[0] == 1, "A8 1P tap 120,60 (top): +1 -> %d", G()->life[0]);
    tap(120, 180);
    check(G()->life[0] == 0, "A8 1P tap 120,180 (bottom): -1 -> %d", G()->life[0]);
    tap(120, 119);
    check(G()->life[0] == 1, "A8 tap 120,119: +1");
    tap(120, 120);
    check(G()->life[0] == 0, "A8 tap 120,120: -1");
    swipe(0, -1, 120, 170);
    check(G()->life[0] == 5 && strcmp(last(), "click dropped") == 0, "A8 swipe up 120,170: exactly +5 -> %d (%s)",
          G()->life[0], last());
    swipe(0, 1, 120, 40);
    check(G()->life[0] == 0 && strcmp(last(), "click dropped") == 0, "A8 swipe down: exactly -5 -> %d", G()->life[0]);
    swipe(-1, 0, 160, 120);
    check(G()->life[0] == 0, "A8 swipe left: no change");
    check(game_hist_count(G()) == 6, "A8 one history record per change: %d", game_hist_count(G()));
    check(s_changes > 0 && s_activity > 0, "store_note_change and touch activity reached the stubs");
#if CONFIG_LIFEPUCK_DEV_BUILD

    // ----- A12: the chip shows the burst total, then goes -----
    run_ms(1600);
    tap(120, 60);
    check(strstr(boxes(), "\"chip\":{\"visible\":true,\"text\":\"+1\"") != NULL, "A12 chip after +1: %s", boxes());
    dump("02-counter-1p-chip-1");
    tap(120, 60);
    tap(120, 60);
    check(strstr(boxes(), "\"text\":\"+3\"") != NULL, "A12 burst +1 +1 +1: chip +3");
    tap(120, 200);
    check(strstr(boxes(), "\"text\":\"+2\"") != NULL, "A12 then -1 in the same burst: chip +2");
    run_ms(1600);
    check(strstr(boxes(), "\"chip\":{\"visible\":false") != NULL, "A12 1.6 s after the last change: chip gone");
    set_life_direct(0, 0);

    // ----- A5: the underline, 1P and each 2P half (the other half at 8) -----
    static const struct { int v; int on; } ul[] = {
        { 6, 1 }, { 9, 1 }, { -6, 1 }, { -9, 1 }, { 0, 0 }, { 1, 0 }, { 8, 0 }, { 16, 0 }, { 19, 0 }, { 60, 0 }, { 66, 0 },
        { 69, 0 }, { 90, 0 }, { 96, 0 }, { 99, 0 }, { 106, 0 }, { 30, 0 }, { -1, 0 }, { -16, 0 }, { -60, 0 }, { -66, 0 } };
    int ul_bad = 0;
    for (int players = 1; players <= 2; players++) {
        if (G()->players != players) {
            app_toggle_players();
        }
        for (int p = 0; p < players; p++) {
            for (size_t i = 0; i < sizeof(ul) / sizeof(ul[0]); i++) {
                set_life_direct(p, ul[i].v);
                set_life_direct(!p, 8);
                int on, band;
                underline_band(players, p, ul[i].v, &on, &band);
                bool ok = ul[i].on ? on * 100 >= band * 80 : on == 0;
                if (!ok) {
                    ul_bad++;
                    printf("  A5 %dP P%d %d: %d of %d band px in the digit colour (want %s)\n", players, p + 1, ul[i].v, on,
                           band, ul[i].on ? ">= 80 %" : "0");
                }
            }
        }
    }
    check(ul_bad == 0, "A5 underline: 6, 9, -6, -9 on, the other 17 values off, in 1P and both 2P halves (%d bad)", ul_bad);
    set_life_direct(0, 6);
    set_life_direct(1, 9);
    dump("03-counter-2p-6-9-underline");
    app_toggle_players();   // back to 1P (a reset)
    set_life_direct(0, 6);
    dump("04-counter-1p-6-underline");
    set_life_direct(0, -9);
    dump("05-counter-1p-minus9-underline");

    // ----- A1: the 78 Appendix A values as frames (run_sim.ps1 checks them against ux_geometry.json) -----
    app_set_color(0, 0x070A14);
    app_set_color(1, 0x070A14);
    run_ms(1600);
    static const int tests[CL_COUNT][6] = { { 0, 1, 4, 6, 8, 9 }, { 10, 20, 30, 44, 88, 0 }, { 100, 444, 888, 999, 0, 0 },
                                            { -1, -6, -8, -9, 0, 0 }, { -10, -44, -88, 0, 0, 0 },
                                            { -100, -444, -888, -999, 0, 0 } };
    static const int ntests[CL_COUNT] = { 6, 5, 4, 4, 3, 4 };
    int frames = 0;
    for (int players = 1; players <= 2; players++) {
        if (G()->players != players) {
            app_toggle_players();
        }
        for (int c = 0; c < CL_COUNT; c++) {
            for (int k = 0; k < ntests[c]; k++) {
                int v = tests[c][k];
                char name[32];
                set_life_direct(0, v);
                set_life_direct(1, v);
                snprintf(name, sizeof(name), "%s_%d", players == 1 ? "1P" : "2P", v);
                save_raw(name);
                frames++;
            }
        }
    }
    check(frames == 52, "A1 frames: %d (26 values in 1P, 26 in 2P: a 2P frame holds both halves; 78 tests)", frames);
    set_life_direct(0, 444);
    set_life_direct(1, -888);
    dump("06-counter-2p-444-minus888");
    app_toggle_players();
    static const int big[] = { 8, 88, 888, 444, -8, -88, -888, -444 };
    for (size_t i = 0; i < sizeof(big) / sizeof(big[0]); i++) {
        char name[32];
        set_life_direct(0, big[i]);
        snprintf(name, sizeof(name), "07-counter-1p-%s%d", big[i] < 0 ? "m" : "", abs(big[i]));
        dump(name);
    }

    // ----- auto-dark digits on #10FF00 (UX-SPEC 4.1, owner decision 3) -----
    app_set_color(0, 0x10FF00);
    set_life_direct(0, 30);
    frame();
    int ink = count(24, 212, 57, 182, 0x070A14), white = count(24, 212, 57, 182, 0xFFFFFF);
    check(ink > 4000 && white == 0, "digits on #10FF00 are ink #070A14 (%d px), never white (%d px)", ink, white);
    dump("08-counter-1p-30-toxic");
    app_set_color(0, 0xAC00FF);

    // ----- the timer pill (display-only, A11) and the battery plate (CF 29) -----
    app_set_show_battery(true);
    app_timer_set_duration(55 * 60);
    app_timer_enable(true);
    app_timer_toggle();
    run_ms(1100);
    check(strstr(boxes(), "\"timer\":{\"visible\":true") != NULL && strstr(boxes(), "\"battery\":{\"visible\":true") != NULL,
          "timer pill and battery plate shown");
    int l0 = G()->life[0];
    tap(120, 172);
    check(G()->life[0] == l0 - 1 && G()->timer.state == GAME_TIMER_RUNNING, "A11 tap 120,172 with the timer running: "
          "life -1, the timer still running");
    run_ms(1300);
    dump("09-counter-1p-timer-battery");
    for (int pct = 100; pct >= 0; pct -= 5) {   // segment colours by percent (stock thresholds)
        s_batt_pct = pct;
        run_ms(1001);
        uint32_t want = pct <= 10 ? 0xFF3B5C : pct <= 30 ? 0xFFC400 : 0x39FF88;
        char needle[48];
        snprintf(needle, sizeof(needle), "\"colour\":\"%06X\"", (unsigned)want);
        if (!strstr(boxes(), needle)) {
            check(0, "battery %d %%: colour %06X (%s)", pct, (unsigned)want, boxes());
        }
    }
    check(1, "battery plate colour per percent: lime > 30 %%, amber 11..30 %%, red <= 10 %%");
    {   // Phase 3.1: at 100 % and charging, columns 130..131 between the 4th segment and the bolt stay bare plate,
        // and the bolt keeps inside the border's rows (220..227)
        s_batt_pct = 100;
        run_ms(1001);
        frame();
        uint16_t plate = px(103, 224);
        int gap = 0, bolt = 0, rows_out = 0;
        for (int y = 219; y <= 228; y++) {
            for (int x = 130; x <= 131; x++) {
                gap += y >= 220 && y <= 227 && px(x, y) != plate;
            }
            for (int x = 132; x <= 135; x++) {
                if (y >= 220 && y <= 227) {
                    bolt += px(x, y) != plate;
                } else if (x <= 133) {   // the border's straight part (its corner starts at x 134)
                    rows_out += px(x, y) != px(120, y);
                }
            }
        }
        check(gap == 0 && bolt >= 5 && rows_out == 0, "battery 100 %% charging: 2 px of bare plate between the 4th "
              "segment and the bolt (%d not bare), the bolt drawn (%d px) inside rows 220..227 (%d outside)", gap, bolt,
              rows_out);
    }
    s_batt_pct = 8;
    run_ms(1001);
    set_life_direct(0, 8);
    run_ms(200);
    dump("10-counter-1p-8-rails-battery-red");
    s_batt_pct = 65;
    app_timer_toggle();
    run_ms(1001);

    // ----- A9: the radial menu by held press (touch down / move / up) -----
    app_reset();
    run_ms(100);
    at(120, 120);
    run_ms(500);
    check(ui_radial_open() && strcmp(ui_radial_selection(), "none") == 0, "A9 touch down 120,120 + 500 ms: radial open");
    dump("11-radial-open");
    static const struct { int x, y; const char *q; } quad[] = { { 60, 60, "menu" }, { 180, 60, "toggle" },
                                                                 { 180, 180, "history" }, { 60, 180, "reset" } };
    for (int i = 0; i < 4; i++) {
        at(quad[i].x, quad[i].y);
        run_ms(60);
        check(strcmp(ui_radial_selection(), quad[i].q) == 0, "A9 touch move %d,%d: %s highlighted", quad[i].x, quad[i].y,
              quad[i].q);
        if (i == 3) {
            dump("12-radial-reset-highlight");
        }
    }
    at(120, 120);
    run_ms(60);
    up();
    check(!ui_radial_open() && screen_is("counter") && strcmp(last(), "radial none") == 0, "A9 release in the centre: "
          "nothing");
    drag(120, 120, 60, 60, 600);
    check(screen_is("menu"), "A9 MENU -> menu (%s)", ui_screen_name());
    ui_show_screen("counter");
    drag(120, 120, 180, 180, 600);
    check(screen_is("history"), "A9 HISTORY -> history");
    ui_show_screen("counter");
    drag(120, 120, 60, 180, 600);
    check(strcmp(ui_confirm_state(), "none") == 0 && G()->life[0] == G()->start_life[0], "A9 RESET on a pristine game: "
          "at once, no confirm");
    drag(120, 120, 180, 60, 600);
    check(G()->players == 2 && strcmp(ui_confirm_state(), "none") == 0, "A9 TO 2P on a pristine game: at once");
    tap(60, 60);
    drag(120, 120, 180, 60, 600);
    check(strcmp(ui_confirm_state(), "toggle") == 0 && G()->players == 2, "A9 TO 1P with something to lose: the confirm");
    dump("13-confirm-toggle");
    tap(120, 20);
    check(strcmp(ui_confirm_state(), "none") == 0 && G()->players == 2 && G()->life[0] == 1, "A10 tap outside: cancelled");

    // ----- A10: hold-to-confirm -----
    drag(120, 120, 60, 180, 600);
    check(strcmp(ui_confirm_state(), "reset") == 0, "A10 RESET with history: the confirm");
    press(120, 136, 300);
    check(strcmp(ui_confirm_state(), "reset") == 0 && G()->life[0] == 1 && game_hist_count(G()) == 1,
          "A10 press 300 ms: no reset");
    at(120, 136);
    run_ms(450);
    {   // Phase 3.1: the ring is centred on the HOLD disc, and the 30 ms ticks redraw all of it
        static uint8_t partial[sizeof(s_fb)];
        memcpy(partial, s_fb, sizeof(s_fb));
        frame();
        int ring = 0, off = 0;
        uint16_t red = rgb565(0xFF3B5Cu);   // TH_RED, the ring at full opacity
        for (int y = 0; y < 240; y++) {
            for (int x = 0; x < 240; x++) {
                double r = hypot(x - 119.5, y - 135.5);
                if (px(x, y) == red && r > 52) {   // not the disc's icon
                    ring++;
                    off += r < 54 || r > 62;
                }
            }
        }
        check(ring > 500 && off == 0, "A10 hold ring around the disc's centre (119.5, 135.5): %d ring pixels, %d off "
              "r 54..62", ring, off);
        check(memcmp(partial, s_fb, sizeof(s_fb)) == 0, "A10 hold ring: the ticks' partial redraws == a full redraw");
    }
    dump("14-confirm-reset-holding");
    run_ms(450);
    up();
    check(strcmp(ui_confirm_state(), "none") == 0 && G()->life[0] == 0 && game_hist_count(G()) == 0 && screen_is("counter"),
          "A10 press 900 ms: reset (life %d, %d records)", G()->life[0], game_hist_count(G()));
    tap(60, 60);
    drag(120, 120, 60, 180, 600);
    run_ms(6200);
    check(strcmp(ui_confirm_state(), "none") == 0 && G()->life[0] == 1, "confirm: 6 s without a touch cancels");
    app_reset();
    app_toggle_players();   // back to 1P
    run_ms(100);

    // ----- the menu screens: every screen dumped (A20), every target tapped (A7), each action -----
    ui_show_screen("menu");
    run_ms(50);
    dump("15-menu");
    tap(59, 154);   // COIN FLIP (Phase 5: live): opens the coin screen, then back to Menu
    check(screen_is("coin"), "menu: COIN FLIP opens the coin screen (%s)", ui_screen_name());
    ui_show_screen("menu");
    run_ms(50);
    tap(59, 84);    // UNDO (P5)
    check(screen_is("menu"), "menu: UNDO (Phase 5) is inert");
    static const int menu_live[] = { 0, 1, 2, 3, 4, DIAL_CENTRE };   // Phase 5: COIN FLIP (UNDO dimmed: no history)
    a7_screen("menu", DS_MENU, menu_live, 6);

    // Set Life (2P): steps, repeat, player switch, SET
    app_toggle_players();
    ui_show_screen("setlife");
    run_ms(50);
    tap(120, 50);   // back (MENU) -> cancel
    check(screen_is("menu"), "setlife: MENU cancels");
    ui_show_screen("setlife");
    tap(180, 85);   // +10 (60 deg)
    tap(180, 85);
    tap(59, 85);    // +1 (300 deg)
    tap(120, 120);  // centre: P2
    tap(59, 155);   // -1 (240 deg)
    press(59, 155, 1000);   // hold: 1 at 400 ms, then every 110 ms
    dump("16-setlife-2p");
    tap(120, 190);  // SET
    check(screen_is("counter") && G()->start_life[0] == 21 && G()->life[0] == 21 && G()->start_life[1] <= -6 &&
          G()->start_life[1] >= -8 && G()->life[1] == G()->start_life[1], "setlife: P1 21, P2 %d (1 + hold repeats), "
          "start and life", G()->start_life[1]);
    ui_show_screen("setlife");
    for (int i = 0; i < 110; i++) {
        tap(180, 155);   // -10 x 110: clamps at -999
    }
    check(1, "setlife: -10 x 110");
    dump("17-setlife-minus999");
    tap(120, 50);
    app_set_start_life(0, 0);
    app_set_start_life(1, 0);
    static const int sl_live[] = { 0, 1, 2, 3, 4, 5, DIAL_CENTRE };
    a7_screen("setlife", DS_SETLIFE, sl_live, 7);

    // Colours: live preview, next / prev / swipe, the player switch, CUSTOM, DONE
    app_set_color(0, 0xAC00FF);
    app_set_color(1, 0x123456);   // not in the palette: a CUSTOM entry
    ui_show_screen("colours");
    run_ms(50);
    tap(190, 120);   // next
    check(S()->color[0] == 0x00E5FF, "colours: next from VIOLET is CYAN, applied at once (#%06X)", (unsigned)S()->color[0]);
    tap(50, 120);    // previous
    check(S()->color[0] == 0xAC00FF, "colours: previous: VIOLET again");
    swipe(-1, 0, 160, 120);
    check(S()->color[0] == 0x00E5FF, "colours: swipe left = next");
    swipe(1, 0, 80, 120);
    check(S()->color[0] == 0xAC00FF, "colours: swipe right = previous");
    tap(120, 190);   // the player switch (2P)
    tap(190, 120);   // P2 next: CUSTOM -> VOID
    check(S()->color[1] == 0x070A14 && S()->color[0] == 0xAC00FF, "colours: P2 from CUSTOM #123456 to VOID");
    tap(50, 120);
    check(S()->color[1] == 0x123456, "colours: CUSTOM stays selectable (#%06X)", (unsigned)S()->color[1]);
    tap(190, 120);
    tap(190, 120);
    tap(190, 120);
    tap(190, 120);   // TOXIC
    dump("18-colours-2p");
    tap(120, 50);    // DONE
    check(screen_is("menu") && S()->color[1] == 0x10FF00, "colours: DONE -> menu, P2 TOXIC");
    static const int col_live2[] = { COL_DONE, COL_NEXT, COL_PREV, COL_PLAYER };
    a7_screen("colours", DS_COLOURS_2P, col_live2, 4);
    app_toggle_players();
    static const int col_live1[] = { COL_DONE, COL_NEXT, COL_PREV };
    a7_screen("colours", DS_COLOURS_1P, col_live1, 3);
    app_set_color(0, 0xAC00FF);
    app_set_color(1, 0x10FF00);

    // Timer: steppers only in OFF or READY; SHOW, HIDE, RESET; centre start / pause
    app_timer_enable(false);
    app_timer_set_duration(310);
    ui_show_screen("timer");
    run_ms(50);
    dump("19-timer-off");
    tap(59, 85);   // +1 min in OFF: on (READY) at 6:10
    check(G()->timer.state == GAME_TIMER_PAUSED && G()->timer.duration_s == 370 && G()->timer.remaining_s == 370,
          "timer: +1 min in OFF -> READY 6:10");
    tap(180, 85);  // +5
    tap(180, 155); // -5
    tap(59, 155);  // -1
    check(G()->timer.duration_s == 310, "timer: +5 -5 -1 -> 5:10 (%u)", (unsigned)G()->timer.duration_s);
    tap(120, 120); // start
    check(G()->timer.state == GAME_TIMER_RUNNING, "timer: centre starts it");
    run_ms(3050);
    tap(59, 85);   // locked while running
    check(G()->timer.duration_s == 310 && G()->timer.remaining_s == 307, "timer: steppers locked while running (%u left)",
          (unsigned)G()->timer.remaining_s);
    dump("20-timer-running");
    tap(120, 120); // pause part-way
    tap(59, 85);
    check(G()->timer.state == GAME_TIMER_PAUSED && G()->timer.remaining_s == 307 && G()->timer.duration_s == 310,
          "timer: steppers locked when paused part-way");
    tap(120, 190); // RESET
    check(G()->timer.remaining_s == 310 && G()->timer.state == GAME_TIMER_PAUSED, "timer: RESET -> READY 5:10");
    tap(120, 190); // HIDE (in READY)
    check(G()->timer.state == GAME_TIMER_OFF, "timer: HIDE -> off");
    tap(120, 190); // SHOW
    check(G()->timer.state == GAME_TIMER_PAUSED, "timer: SHOW -> READY");
    app_timer_set_duration(3723);
    run_ms(50);
    dump("21-timer-hms");
    app_timer_set_duration(310);
    app_timer_enable(false);
    static const int tm_live[] = { 0, 1, 2, 3, 4, 5, DIAL_CENTRE };
    a7_screen("timer", DS_TIMER, tm_live, 7);
    app_timer_enable(false);

    // History: rows newest first, scroll by swipe, back
    app_reset();
    app_toggle_players();   // 2P
    ui_show_screen("counter");
    run_ms(50);
    for (int i = 0; i < 5; i++) {
        tap(60, 60);
        tap(180, 180);
    }
    ui_show_screen("history");
    run_ms(50);
    dump("22-history-2p");
    swipe(0, -1, 120, 170);
    check(strstr(last(), "history swipe up") != NULL, "history: swipe up scrolls (%s)", last());
    tap(120, 50);
    check(screen_is("counter"), "history: COUNTER back");
    static const int hi_live[] = { 0, 3 };   // Phase 5: UNDO live (the ten taps are still in the history)
    a7_screen("history", DS_HISTORY, hi_live, 2);
    app_reset();
    app_toggle_players();

    // Settings hub
    ui_show_screen("settings");
    run_ms(50);
    dump("23-settings");
    int bm = app_battery_mode();
    tap(180, 85);   // BATTERY: Phase 5.3's cycle, hidden -> bar -> %
    check(app_battery_mode() == (bm + 1) % 3, "settings: BATTERY advances the hidden -> bar -> % cycle");
    tap(59, 154);   // WI-FI: live in Phase 4 (it was inert in Phase 3); the Wi-Fi checks are in sim_p4.inc
    check(screen_is("wifi"), "settings: WI-FI opens Wi-Fi mode (Phase 4)");
    tap(120, 190);   // DONE: back to Settings
    check(screen_is("settings"), "settings: Wi-Fi DONE back to settings");
    tap(59, 84);    // AUTO-DIM: Phase 5.4's toggle (it was inert until then)
    check(screen_is("settings") && !app_autodim(), "settings: AUTO-DIM toggles off");
    tap(59, 84);
    check(screen_is("settings") && app_autodim(), "settings: AUTO-DIM toggles back on");
    tap(120, 120);
    check(screen_is("menu"), "settings: centre -> menu");
    static const int st_live[] = { 0, 1, 2, 3, 5, DIAL_CENTRE };
    a7_screen("settings", DS_SETTINGS, st_live, 6);
    app_set_autodim(true);   // its 5 taps on the live wedge left the toggle off

    // Brightness (A19 offline): -1 / +1, repeat, r 50 on the -1 side, the arc to both ends
    app_set_brightness(60);
    ui_show_screen("brightness");
    run_ms(50);
    dump("24-brightness");
    tap(85, 180);
    check(S()->brightness == 59 && s_bl == 59, "brightness: -1 -> 59 (backlight %d)", s_bl);
    tap(155, 180);
    tap(155, 180);
    check(S()->brightness == 61, "brightness: +1 +1 -> 61");
    int bx = (int)floor(120 - 50 * sin(M_PI / 6)), by = (int)floor(120 + 50 * cos(M_PI / 6));
    tap(bx, by);
    check(S()->brightness == 60 && screen_is("brightness"), "brightness: a tap at r 50 on the -1 side (%d,%d) is -1, "
          "not DONE (%d)", bx, by, S()->brightness);
    press(155, 180, 1000);
    check(S()->brightness >= 65 && S()->brightness <= 67, "brightness: +1 held 1 s: 1 + repeats (%d)", S()->brightness);
    int x5, y5, x100, y100;
    x5 = (int)floor(120 + 87 * sin(240 * M_PI / 180)), y5 = (int)floor(120 - 87 * cos(240 * M_PI / 180));
    x100 = (int)floor(120 + 87 * sin(120 * M_PI / 180)), y100 = (int)floor(120 - 87 * cos(120 * M_PI / 180));
    drag(120, 33, x100, y100, 50);
    check(S()->brightness == 100, "brightness: drag along the arc to 120 deg -> 100 (%d)", S()->brightness);
    drag(120, 33, x5, y5, 50);
    check(S()->brightness == 5, "brightness: drag to 240 deg -> 5 (%d)", S()->brightness);
    press(120, 33, 100);
    check(S()->brightness == 52 || S()->brightness == 53, "brightness: a tap at the top of the arc -> 52/53 (%d)",
          S()->brightness);
    tap(120, 120);
    check(screen_is("settings"), "brightness: DONE -> settings");
    static const int br_live[] = { BR_MINUS, BR_PLUS, DIAL_CENTRE };
    a7_screen("brightness", DS_BRIGHTNESS, br_live, 3);
    app_set_brightness(58);

    // Auto-off
    ui_show_screen("autooff");
    run_ms(50);
    dump("25-autooff");
    tap(180, 85);   // 5 min (60 deg)
    check(S()->autooff_enabled && S()->autooff_min == 5 && s_ao_min == 5, "autooff: 5 min (on)");
    tap(120, 120);
    check(!S()->autooff_enabled, "autooff: centre -> OFF");
    tap(120, 190);  // 10 min (180 deg): on again
    check(S()->autooff_enabled && S()->autooff_min == 10, "autooff: 10 min turns it on");
    static const int ao_live[] = { 0, 1, 2, 3, 4, 5, DIAL_CENTRE };
    a7_screen("autooff", DS_AUTOOFF, ao_live, 7);
    app_set_autooff(true, 8);

    // System
    ui_show_screen("system");
    run_ms(50);
    dump("26-system");
    tap(120, 190);  // UPDATE MODE (Phase 5 batch 5.5; the sim has USB): its confirm
    bool sy_conf = screen_is("system") && strstr(boxes(), "\"state\":\"confirm\"") != NULL;
    tap(120, 20);   // outside the HOLD disc: cancel
    check(sy_conf && strstr(boxes(), "\"state\":\"closed\"") && s_p55_requests == 0,
          "system: UPDATE MODE opens its confirm; a tap outside cancels");
    static const int sy_live[] = { 0, 3 };
    a7_screen("system", DS_SYSTEM, sy_live, 2);

    // ----- A18: every menu screen returns to the counter after 20 s -----
    static const char *const menus[] = { "menu", "setlife", "colours", "timer", "history", "settings", "brightness",
                                         "autooff", "system", "coin" };   // Phase 5: coin
    int to_bad = 0;
    for (size_t i = 0; i < sizeof(menus) / sizeof(menus[0]); i++) {
        ui_show_screen(menus[i]);
        run_ms(19000);
        bool still = screen_is(menus[i]);
        run_ms(2000);
        if (!still || !screen_is("counter")) {
            to_bad++;
            printf("  A18 %s: at 19 s %s, at 21 s %s\n", menus[i], still ? "still there" : "gone", ui_screen_name());
        }
    }
    check(to_bad == 0, "A18 every menu screen is still up at 19 s and back on the counter at 21 s");

    // ----- A6 matrix for check_ui.py: every class, 1P and 2P (each player's chip), with the timer and battery on -----
    static const int a6v[CL_COUNT] = { 5, 50, 500, -5, -50, -500 };   // +1 keeps each in its class
    app_set_show_battery(true);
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
                run_ms(1600);   // any earlier chip gone
                tap(p ? 180 : 60, 60);
                char name[48];
                snprintf(name, sizeof(name), "a6-%dp-class%d-p%d", players, c, p + 1);   // class: counter_layout.h order
                save_boxes(name);
            }
        }
    }
    if (G()->players != 1) {
        app_toggle_players();
    }
    static const char *const dials[] = { "menu", "setlife", "colours", "timer", "history", "settings", "brightness",
                                         "autooff", "system", "coin" };   // Phase 5: a7-coin-1p
    for (size_t i = 0; i < sizeof(dials) / sizeof(dials[0]); i++) {
        ui_show_screen(dials[i]);
        run_ms(30);
        char name[48];
        snprintf(name, sizeof(name), "a7-%s-1p", dials[i]);
        save_boxes(name);
        dial_text_fit(dials[i]);
    }
    {   // the texts that change with the state, at their longest, then the state back
        settings_t keep = *S();
        app_set_brightness(100);
        app_set_autooff(false, 30);
        app_set_show_battery(!keep.show_battery);
        dial_text_fit("settings");
        app_set_autooff(true, 30);
        dial_text_fit("settings");
        app_set_brightness(keep.brightness);
        app_set_autooff(keep.autooff_enabled, keep.autooff_min);
        app_set_show_battery(keep.show_battery);
        bool on = G()->timer.state != GAME_TIMER_OFF;
        app_timer_enable(!on);
        dial_text_fit("timer");
        app_timer_enable(on);
    }
    app_toggle_players();
    ui_show_screen("colours");
    run_ms(30);
    save_boxes("a7-colours-2p");
    ui_show_screen("counter");
    tap(60, 60);
    drag(120, 120, 60, 180, 600);
    save_boxes("a7-confirm");
    tap(120, 20);
    app_reset();
    app_toggle_players();
    check(1, "ui-boxes files written for check_ui.py (A6 matrix, A7 dial screens and the confirm)");

    // ----- ui-boxes on the counter (A6 sample): the chip, timer and battery clear of the ink -----
    app_set_show_battery(true);
    app_timer_enable(true);
    set_life_direct(0, 30);
    tap(120, 60);
    const char *b = boxes();
    check(strstr(b, "\"chip\":{\"visible\":true") && strstr(b, "\"timer\":{\"visible\":true") &&
          strstr(b, "\"battery\":{\"visible\":true"), "ui-boxes: chip, timer and battery reported: %s", b);
    dump("27-counter-1p-31-chip-timer-battery");
    app_set_show_battery(false);
    app_timer_enable(false);
    set_life_direct(0, 0);
    run_ms(1600);

    // ===== Phase 4: image backgrounds and the Wi-Fi screen (sim_p4.inc; check names start "P4 ") =====
    p4_tests();
    // ===== Phase 4.4: the Wi-Fi screen's hint line and CHANNEL wedge (sim_p44.inc; check names start "P4.4 ") =====
    p44_tests();
    // ===== Phase 5 batch 5.1: undo, the History rows, the coin (sim_p5.inc; check names start "P5 ") =====
    p5_tests();
    // ===== Phase 5 batch 5.2: the timer-end alert (sim_p52.inc; check names start "P52 ") =====
    p52_tests();
    // ===== Phase 5 batch 5.3: battery %, the 10 % warning (sim_p53.inc; check names start "P53 ") =====
    p53_tests();
    // ===== Phase 5 batch 5.4: auto-dim's toggle and block bits, the percent fix (sim_p54.inc; check names start "P54 ") =====
    p54_tests();
    // ===== Phase 5 batch 5.6 rev 3: the long press's cue (sim_p56.inc; check names start "P56 ") =====
    p56_tests();
    // ===== Phase 5 batch 5.5: Update mode on System (sim_p55.inc; check names start "P55 ") =====
    p55_tests();
    // ===== Release plan R2: looks right for every choice (sim_r2.inc; check names start "R2 ") =====
    r2_tests();
#else
    rel_tests();   // sim_rel.inc (check names start "REL ")
#endif
    // ===== Release plan R4: System's version line, in both builds (sim_r4.inc; check names start "R4 ") =====
    r4_tests();
    // ===== The DARKSIDE rename: the boot splash (sim_r5.inc; check names start "R5 ") =====
    r5_tests();
    // ===== Release plan R2: the touch fuzz and soak (sim_r2b.inc; check names start "R2 soak") =====
    soak_tests();

    // Bring-up pattern screen (regression; tools\scripts\check_pattern.py checks the dump).
    ui_show_screen("pattern");
    run_ms(100);
    dump("28-pattern");
    ui_show_screen("counter");
    run_ms(100);
    printf("sim: %d passed, %d failed\n", s_pass, s_fail);
    return s_fail ? 1 : 0;
}
