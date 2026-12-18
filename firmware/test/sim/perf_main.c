// Offline redraw profiler for UX-SPEC A13 (Phase 3.1). Real LVGL 8.4 with the device's LVGL configuration, the real
// UI code and fonts, the hardware stubbed as in sim_main.c. For each A13 window it repeats the window's life change,
// times every refresh on the host and splits it into: letters (draw_letter, with their blends), rectangles
// (draw_rect, with their blends), other draw calls, and the rest (object walk, styles, events, the refresh loop).
// It also reports what LVGL redrew: monitor_cb's px, the areas and the strips (flush calls). Host times are only
// relative costs: the device's are much larger and differ per component (docs/PHASE3_1-BUILD.md). Last, a random
// walk of 3000 changes checks that every partial redraw leaves exactly the frame a full redraw gives (exit 1 if not).
//   perf.exe [N] [FRAMEDIR]   N repetitions per window (default 400); FRAMEDIR: write one full frame per window
// Environment: PERF_LINES (draw buffer lines, default BOARD_LCD_DRAW_LINES), PERF_SWEEP (walk steps), PERF_TREE (print
// the counter's objects and each invalidated area), PERF_STRIPS (with run_perf.ps1 -Trace: functions per strip).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "app.h"
#include "battery.h"
#include "board.h"
#include "esp_app_desc.h"
#include "esp_lvgl_port.h"
#include "game.h"
#include "settings.h"
#include "src/draw/sw/lv_draw_sw.h"
#include "store.h"
#include "touch.h"
#include "ui/ui.h"
#ifdef PERF_IMAGES
#include "imgslot.h"
#include "images.h"
#include "sim_flash.h"
#endif

// ---------- stubs for the hardware modules (as sim_main.c) ----------
bool lvgl_port_lock(uint32_t timeout_ms) { (void)timeout_ms; return true; }
void lvgl_port_unlock(void) {}
static int s_bl = -1;
void display_set_brightness(int pct) { s_bl = pct; }
int display_get_brightness(void) { return s_bl; }
void power_set_autooff(bool enabled, int minutes) { (void)enabled; (void)minutes; }
void power_set_timer_running(bool running) { (void)running; }
void power_note_activity(void) {}
void power_set_autodim(bool enabled) { (void)enabled; }
void power_dim_block(uint32_t reason, bool on) { (void)reason; (void)on; }
// Batch 5.5, Update mode (ui_screens.c, ui_update.c): offered as UPD_OK (0, "USB ready"), never requested here.
int power_update_offer(void) { return 0; }
bool power_request_download(void) { return false; }
int power_download_state(void) { return 0; }
void power_download_cancel(void) {}
void store_note_change(void) {}
void store_start(void) {}
int store_flush(void) { return 0; }
void store_json(char *buf, size_t len) { snprintf(buf, len, "{}"); }
void store_load(settings_t *s, game_t *g)
{
    settings_defaults(s);
    game_defaults(g);
    game_boot_fixup(g);
}
void battery_get(battery_state_t *out)
{
    memset(out, 0, sizeof(*out));
    out->volts = 3.95f;
    out->percent = 65;
    out->charging = false;
    out->calibrated = true;
    out->valid = true;
}
int devcmd_battery_fake_pct_get(void) { return -1; }
void touch_get_info(touch_info_t *out) { memset(out, 0, sizeof(*out)); }
const esp_app_desc_t *esp_app_get_description(void)
{
    static const esp_app_desc_t d = { "perf" };
    return &d;
}
uint32_t esp_random(void) { return 0; }   // Phase 5: the coin flip's source (the profiler never flips)

// ---------- function trace (run_perf.ps1 -Trace: LVGL built with -finstrument-functions) ----------
// Records every function entered during one refresh per window, with its call count, so the device's code working
// set per refresh can be summed from the device ELF's symbol sizes (the 16 KB flash cache).
#ifdef PERF_TRACE
#define TRACE_MAX 4096
static void *s_fn[TRACE_MAX];
static long s_fn_calls[TRACE_MAX];
static int s_nfn;
static int s_tracing;
__attribute__((no_instrument_function)) void __cyg_profile_func_enter(void *fn, void *site)
{
    (void)site;
    if (!s_tracing) {
        return;
    }
    for (int i = 0; i < s_nfn; i++) {
        if (s_fn[i] == fn) {
            s_fn_calls[i]++;
            return;
        }
    }
    if (s_nfn < TRACE_MAX) {
        s_fn[s_nfn] = fn;
        s_fn_calls[s_nfn++] = 1;
    }
}
__attribute__((no_instrument_function)) void __cyg_profile_func_exit(void *fn, void *site)
{
    (void)fn;
    (void)site;
}
#endif

// ---------- timing ----------
static double now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e6 + t.tv_nsec / 1e3;
}

typedef struct {
    double letter_us, rect_us, other_us, blend_us;
    long letters, rects, others, blends, letter_px, blend_px, blend_mask_px, strips, flush_px, mon_px;
} acc_t;
static acc_t A;

static void (*o_letter)(lv_draw_ctx_t *, const lv_draw_label_dsc_t *, const lv_point_t *, uint32_t);
static void (*o_rect)(lv_draw_ctx_t *, const lv_draw_rect_dsc_t *, const lv_area_t *);
static void (*o_arc)(lv_draw_ctx_t *, const lv_draw_arc_dsc_t *, const lv_point_t *, uint16_t, uint16_t, uint16_t);
static void (*o_line)(lv_draw_ctx_t *, const lv_draw_line_dsc_t *, const lv_point_t *, const lv_point_t *);
static void (*o_img)(lv_draw_ctx_t *, const lv_draw_img_dsc_t *, const lv_area_t *, const uint8_t *, lv_img_cf_t);
static void (*o_blend)(lv_draw_ctx_t *, const lv_draw_sw_blend_dsc_t *);

static void w_letter(lv_draw_ctx_t *c, const lv_draw_label_dsc_t *d, const lv_point_t *p, uint32_t l)
{
    lv_font_glyph_dsc_t g;
    if (lv_font_get_glyph_dsc(d->font, &g, l, 0)) {
        lv_area_t a = { (lv_coord_t)(p->x + g.ofs_x), 0, (lv_coord_t)(p->x + g.ofs_x + g.box_w - 1), 0 };
        a.y1 = (lv_coord_t)(p->y + (d->font->line_height - d->font->base_line) - g.box_h - g.ofs_y);
        a.y2 = (lv_coord_t)(a.y1 + g.box_h - 1);
        lv_area_t r;
        if (_lv_area_intersect(&r, &a, c->clip_area)) {
            A.letter_px += lv_area_get_size(&r);
        }
    }
    double t = now_us();
    o_letter(c, d, p, l);
    A.letter_us += now_us() - t;
    A.letters++;
}
static void w_rect(lv_draw_ctx_t *c, const lv_draw_rect_dsc_t *d, const lv_area_t *a)
{
    double t = now_us();
    o_rect(c, d, a);
    A.rect_us += now_us() - t;
    A.rects++;
}
static void w_arc(lv_draw_ctx_t *c, const lv_draw_arc_dsc_t *d, const lv_point_t *p, uint16_t r, uint16_t s, uint16_t e)
{
    double t = now_us();
    o_arc(c, d, p, r, s, e);
    A.other_us += now_us() - t;
    A.others++;
}
static void w_line(lv_draw_ctx_t *c, const lv_draw_line_dsc_t *d, const lv_point_t *p1, const lv_point_t *p2)
{
    double t = now_us();
    o_line(c, d, p1, p2);
    A.other_us += now_us() - t;
    A.others++;
}
static void w_img(lv_draw_ctx_t *c, const lv_draw_img_dsc_t *d, const lv_area_t *a, const uint8_t *map,
                  lv_img_cf_t cf)
{
    double t = now_us();
    o_img(c, d, a, map, cf);
    A.other_us += now_us() - t;
    A.others++;
}
static void w_blend(lv_draw_ctx_t *c, const lv_draw_sw_blend_dsc_t *d)
{
    lv_area_t r;
    if (_lv_area_intersect(&r, d->blend_area, c->clip_area)) {
        A.blend_px += lv_area_get_size(&r);
        if (d->mask_buf && d->mask_res != LV_DRAW_MASK_RES_FULL_COVER) {
            A.blend_mask_px += lv_area_get_size(&r);
        }
    }
    double t = now_us();
    o_blend(c, d);
    A.blend_us += now_us() - t;
    A.blends++;
}

// ---------- display ----------
static uint8_t s_fb[240 * 240 * 2];
#define MAX_STRIPS 512
static lv_area_t s_strip[MAX_STRIPS];
static int s_nstrip;
static void flush_cb(lv_disp_drv_t *drv, const lv_area_t *a, lv_color_t *px)
{
    int w = a->x2 - a->x1 + 1, h = a->y2 - a->y1 + 1;
    const uint8_t *src = (const uint8_t *)px;
    for (int y = 0; y < h; y++) {
        memcpy(&s_fb[((a->y1 + y) * 240 + a->x1) * 2], src + y * w * 2, (size_t)w * 2);
    }
    if (s_nstrip < MAX_STRIPS) {
        s_strip[s_nstrip++] = *a;
    }
#ifdef PERF_TRACE
    if (s_tracing && getenv("PERF_STRIPS")) {   // the functions this strip's render entered
        s_tracing = 0;
        printf("    strip %d..%d x %d..%d\n", a->x1, a->x2, a->y1, a->y2);
        for (int i = 0; i < s_nfn; i++) {
            printf("    fn %p %ld\n", s_fn[i], s_fn_calls[i]);
        }
        s_nfn = 0;
        s_tracing = 1;
    }
#endif
    A.strips++;
    A.flush_px += (long)w * h;
    lv_disp_flush_ready(drv);
}
static void monitor_cb(lv_disp_drv_t *drv, uint32_t ms, uint32_t px)
{
    (void)drv;
    (void)ms;
    A.mon_px += px;
}

static bool s_trace_inv;
static void rounder_cb(lv_disp_drv_t *drv, lv_area_t *a)   // only traces what is invalidated (changes nothing)
{
    (void)drv;
    if (s_trace_inv) {
        printf("    inv %d..%d x %d..%d\n", a->x1, a->x2, a->y1, a->y2);
    }
}

static void run_ms(int ms)
{
    for (int i = 0; i < ms; i++) {
        lv_tick_inc(1);
        lv_timer_handler();
    }
}

static int cmp_d(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

// One refresh after a change, timed. Returns the host time in us.
static double timed_refresh(void)
{
    s_nstrip = 0;
    double t = now_us();
    lv_refr_now(NULL);
    return now_us() - t;
}

// Areas from the strips of one refresh: consecutive strips with the same x range and touching rows.
static void print_areas(void)
{
    int i = 0;
    printf("    areas:");
    while (i < s_nstrip) {
        lv_area_t a = s_strip[i];
        int n = 1;
        while (i + n < s_nstrip && s_strip[i + n].x1 == a.x1 && s_strip[i + n].x2 == a.x2 &&
               s_strip[i + n].y1 == a.y2 + 1) {
            a.y2 = s_strip[i + n].y2;
            n++;
        }
        printf(" [%d..%d x %d..%d = %dx%d, %d strips]", a.x1, a.x2, a.y1, a.y2, a.x2 - a.x1 + 1, a.y2 - a.y1 + 1, n);
        i += n;
    }
    printf("\n");
}

static const char *s_framedir;
static void save_frame(const char *name)
{
    if (!s_framedir) {
        return;
    }
    lv_obj_invalidate(lv_scr_act());
    lv_refr_now(NULL);
    char path[600];
    snprintf(path, sizeof(path), "%s/%s.raw", s_framedir, name);
    FILE *f = fopen(path, "wb");
    if (f) {
        fwrite(s_fb, 1, sizeof(s_fb), f);
        fclose(f);
    }
}

typedef struct {
    const char *name;
    int players, a1, a2;          // life values toggled (P1 in 1P; in 2P each tap changes one player)
    int tx[4], ty[4], ntaps;      // taps cycled
} window_t;

static void window(const window_t *w, int reps)
{
    app_set_life(0, w->a1);
    if (w->players == 2) {
        app_set_life(1, w->a2);
    }
    run_ms(1700);   // the chip goes, as after the run list's 1.6 s wait
    for (int i = 0; i < 4; i++) {   // warm-up: the chip appears, the pill and the plate settle
        app_tap(w->tx[i % w->ntaps], w->ty[i % w->ntaps]);
        lv_refr_now(NULL);
        run_ms(2);
    }
    double *t = malloc(sizeof(double) * (size_t)reps);
    memset(&A, 0, sizeof(A));
    for (int i = 0; i < reps; i++) {
        app_tap(w->tx[i % w->ntaps], w->ty[i % w->ntaps]);
        t[i] = timed_refresh();
        lv_tick_inc(2);   // the chip burst continues (taps < 1.2 s apart), the timer pill does not change
    }
    qsort(t, (size_t)reps, sizeof(double), cmp_d);
    double sum = 0;
    for (int i = 0; i < reps; i++) {
        sum += t[i];
    }
    double tot = sum / reps;
    double rest = tot - (A.letter_us + A.rect_us + A.other_us) / reps;
    printf("%-22s host median %7.1f us, mean %7.1f | letters %6.1f us (%ld calls, %ld glyph px) | rects %6.1f us "
           "(%ld) | other %5.1f | blend %6.1f us (%ld calls, %ld px, %ld masked px) | rest %6.1f us | px %ld | strips %ld\n",
           w->name, t[reps / 2], tot, A.letter_us / reps, A.letters / reps, A.letter_px / reps, A.rect_us / reps,
           A.rects / reps, A.other_us / reps, A.blend_us / reps, A.blends / reps, A.blend_px / reps,
           A.blend_mask_px / reps, rest, A.mon_px / reps, A.strips / reps);
    if (getenv("PERF_TREE")) {   // the counter's objects: coords and extra draw size
        lv_obj_t *scr = lv_scr_act();
        for (uint32_t i = 0; i < lv_obj_get_child_cnt(scr); i++) {
            lv_obj_t *o = lv_obj_get_child(scr, (int32_t)i);
            if (!lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) {
                printf("    obj %u: %d..%d x %d..%d ext %d\n", (unsigned)i, o->coords.x1, o->coords.x2, o->coords.y1,
                       o->coords.y2, _lv_obj_get_ext_draw_size(o));
            }
        }
    }
    // the last two refreshes' areas (one of each value)
    s_trace_inv = getenv("PERF_TREE") != NULL;
    app_tap(w->tx[0], w->ty[0]);
    s_trace_inv = false;
#ifdef PERF_TRACE
    s_nfn = 0;
    s_tracing = 1;
#endif
    timed_refresh();
#ifdef PERF_TRACE
    s_tracing = 0;
    for (int i = 0; i < s_nfn; i++) {
        printf("    fn %p %ld\n", s_fn[i], s_fn_calls[i]);
    }
#endif
    print_areas();
    app_tap(w->tx[1 % w->ntaps], w->ty[1 % w->ntaps]);
    timed_refresh();
    print_areas();
    free(t);
    char fn[64];
    snprintf(fn, sizeof(fn), "%s", w->name);
    for (char *c = fn; *c; c++) {
        if (*c == ' ' || *c == '/') {
            *c = '_';
        }
    }
    save_frame(fn);
}

// Partial redraws must leave exactly the frame a full redraw gives (the ink-box invalidation, A13 fix): a random walk
// of life changes (every class and class change, both layouts, direct sets and taps, colour changes, the chip and the
// timer pill moving), each followed by its partial refresh, then the framebuffer is compared with a full redraw.
static uint8_t s_fb_partial[sizeof(s_fb)];
static int consistency_sweep(int steps, int images)
{
    static const int vals[] = { 0, 1, 5, 6, 8, 9, 10, 11, 66, 69, 96, 99, 100, 101, 444, 888, 999, -1, -5, -6, -9, -10,
                                -11, -66, -99, -100, -101, -444, -888, -999 };
    static const uint32_t cols[] = { 0xAC00FF, 0x10FF00, 0xFFFFFF, 0x000000, 0xFF2D55 };
    const int nv = (int)(sizeof(vals) / sizeof(vals[0]));
    unsigned seed = images ? 54321 : 12345;
    int bad = 0;
    for (int i = 0; i < steps; i++) {
        seed = seed * 1103515245u + 12345u;
        unsigned r = (seed >> 8) % 100;
        int p = app_game()->players == 2 ? (int)((seed >> 4) & 1) : 0;
        if (r < 40) {
            app_set_life(p, vals[(seed >> 12) % (unsigned)nv]);
        } else if (r < 85) {
            app_tap(p ? 180 : (app_game()->players == 2 ? 60 : 120), (seed >> 3) & 1 ? 60 : 180);
        } else if (r < 92) {
#ifdef PERF_IMAGES
            if (images) {   // Phase 4: images on and off, two slots, an empty slot (shows the colour); the shadow
                unsigned k = (seed >> 12) % 6;   // offset changing (0..4) as well
                if (k == 5) {
                    devcmd_ui_set_img_shadow((int)((seed >> 16) % 5));
                } else {
                    app_set_image(p, k == 0 ? 0 : k == 1 ? 10 : k == 2 ? 11 : 15);
                }
            } else
#endif
            app_set_color(p, cols[(seed >> 12) % 5]);
        } else if (r < 95) {
            app_toggle_players();
            app_timer_enable(true);
        } else {
            lv_tick_inc(1300);   // the chip fades and goes
        }
        run_ms(40);   // the chip's fade timer and the refresh timer run (20 ms period)
        lv_refr_now(NULL);
        memcpy(s_fb_partial, s_fb, sizeof(s_fb));
        lv_obj_invalidate(lv_scr_act());
        lv_refr_now(NULL);
        if (memcmp(s_fb_partial, s_fb, sizeof(s_fb)) != 0) {
            int n = 0, x0 = 240, y0 = 240, x1 = -1, y1 = -1;
            for (int k = 0; k < 240 * 240; k++) {
                if (s_fb_partial[2 * k] != s_fb[2 * k] || s_fb_partial[2 * k + 1] != s_fb[2 * k + 1]) {
                    n++;
                    x0 = k % 240 < x0 ? k % 240 : x0;
                    x1 = k % 240 > x1 ? k % 240 : x1;
                    y0 = k / 240 < y0 ? k / 240 : y0;
                    y1 = k / 240 > y1 ? k / 240 : y1;
                }
            }
            if (bad < 10) {
                printf("  consistency step %d: %d px differ in %d..%d x %d..%d (players %d, life %d/%d)\n", i, n, x0, x1,
                       y0, y1, app_game()->players, app_game()->life[0], app_game()->life[1]);
            }
            bad++;
        }
    }
    printf("%s consistency%s: %d steps, partial redraw == full redraw in %d\n", bad ? "FAIL" : "PASS",
           images ? " (images)" : "", steps, steps - bad);
    return bad;
}

int main(int argc, char **argv)
{
    int reps = argc > 1 ? atoi(argv[1]) : 400;
    s_framedir = argc > 2 ? argv[2] : NULL;
    if (s_framedir) {
        mkdir(s_framedir, 0777);
    }
    lv_init();
    static lv_disp_draw_buf_t db;
    // as display.c (BOARD_LCD_DRAW_LINES of -Src's board.h); PERF_LINES overrides it for what-if runs
    static lv_color_t b1[240 * 80], b2[240 * 80];
    int lines = getenv("PERF_LINES") ? atoi(getenv("PERF_LINES")) : BOARD_LCD_DRAW_LINES;
    lines = lines < 1 ? 1 : lines > 80 ? 80 : lines;
    printf("draw buffer: 2 x 240 x %d lines\n", lines);
    lv_disp_draw_buf_init(&db, b1, b2, (uint32_t)(240 * lines));
    static lv_disp_drv_t dd;
    lv_disp_drv_init(&dd);
    dd.hor_res = 240;
    dd.ver_res = 240;
    dd.flush_cb = flush_cb;
    dd.monitor_cb = monitor_cb;
    dd.rounder_cb = rounder_cb;
    dd.draw_buf = &db;
    lv_disp_t *disp = lv_disp_drv_register(&dd);
    lv_draw_ctx_t *ctx = disp->driver->draw_ctx;
    o_letter = ctx->draw_letter;
    ctx->draw_letter = w_letter;
    o_rect = ctx->draw_rect;
    ctx->draw_rect = w_rect;
    o_arc = ctx->draw_arc;
    ctx->draw_arc = w_arc;
    o_line = ctx->draw_line;
    ctx->draw_line = w_line;
    o_img = ctx->draw_img_decoded;
    ctx->draw_img_decoded = w_img;
    o_blend = ((lv_draw_sw_ctx_t *)ctx)->blend;
    ((lv_draw_sw_ctx_t *)ctx)->blend = w_blend;

    app_init();
    ui_start();
    app_start();
    run_ms(500);
    // The device's A13 setup (PHASE3-RUNLIST C13): the owner's colours, battery shown, timer 60:00 running.
    app_set_color(0, 0xAC00FF);
    app_set_color(1, 0x10FF00);
    app_set_show_battery(true);
    app_timer_set_duration(3600);
    app_timer_enable(true);
    app_timer_toggle();
    run_ms(100);
    printf("timer state %d, battery %d, players %d\n", app_game()->timer.state, app_settings()->show_battery,
           app_game()->players);

    static const window_t w1[] = {
        { "1P d 5<->6", 1, 5, 0, { 120, 120 }, { 60, 180 }, 2 },
        { "1P dd 50<->51", 1, 50, 0, { 120, 120 }, { 60, 180 }, 2 },
        { "1P ddd 500<->501", 1, 500, 0, { 120, 120 }, { 60, 180 }, 2 },
        { "1P class 9<->10", 1, 9, 0, { 120, 120 }, { 60, 180 }, 2 },
        { "1P -d -5<->-6", 1, -5, 0, { 120, 120 }, { 60, 180 }, 2 },
        { "1P class -10<->-9", 1, -10, 0, { 120, 120 }, { 60, 180 }, 2 },
    };
    for (size_t i = 0; i < sizeof(w1) / sizeof(w1[0]); i++) {
        window(&w1[i], reps);
    }
    app_toggle_players();
    run_ms(100);
    app_timer_enable(true);
    if (app_game()->timer.state != GAME_TIMER_RUNNING) {
        app_timer_toggle();
    }
    run_ms(100);
    static const window_t w2[] = {
        { "2P d 5/5", 2, 5, 5, { 60, 60, 180, 180 }, { 60, 180, 60, 180 }, 4 },
        { "2P dd 50/50", 2, 50, 50, { 60, 60, 180, 180 }, { 60, 180, 60, 180 }, 4 },
        { "2P class 9<->10", 2, 9, 9, { 60, 60 }, { 60, 180 }, 2 },
    };
    for (size_t i = 0; i < sizeof(w2) / sizeof(w2[0]); i++) {
        window(&w2[i], reps);
    }
#ifdef PERF_IMAGES
    // Phase 4: the same windows over an image background (slot 10: full-screen pixels from the flash map; the
    // number is drawn opaque over the baked band). Areas and strips should be the colour windows'; what the host
    // cannot show is the flash fetch of the image's pixels, which the run list measures (docs/PHASE4-BUILD.md).
    {
        static uint8_t body[IMGSLOT_UPLOAD_LEN];
        for (int k = 0; k < 2; k++) {
            uint8_t *pix = body + IMGSLOT_HDR_LEN;
            for (int i = 0; i < 240 * 240; i++) {
                uint16_t v = (uint16_t)((i * 37 + k * 999) & 0xFFFF) & 0x39E7;   // darkish, varied
                pix[2 * i] = (uint8_t)(v >> 8);
                pix[2 * i + 1] = (uint8_t)v;
            }
            imgslot_hdr_t h = { IMGSLOT_NO_BAND, IMGSLOT_NO_BAND, (uint16_t)(k == 0 ? IMGSLOT_FLAG_SHADOW : 0), 0x05070D, imgslot_crc32(0, pix, IMGSLOT_PIX_LEN), "perf" };
            imgslot_encode(&h, body);
            sim_flash_put_slot(9 + k, body, sizeof(body));
        }
        app_toggle_players();   // back to 1P (a reset)
        run_ms(100);
        app_set_image(0, 10);
        app_set_image(1, 10);
        app_timer_enable(true);
        if (app_game()->timer.state != GAME_TIMER_RUNNING) {
            app_timer_toggle();
        }
        run_ms(100);
        devcmd_ui_set_img_shadow(3);   // Phase 4.4: the default is 0 (C2-FALLBACK); these windows measure the shadow
        static const window_t wi1[] = {
            { "img 1P d 5<->6", 1, 5, 0, { 120, 120 }, { 60, 180 }, 2 },
            { "img 1P dd 50<->51", 1, 50, 0, { 120, 120 }, { 60, 180 }, 2 },
            { "img 1P ddd 500<->501", 1, 500, 0, { 120, 120 }, { 60, 180 }, 2 },
            { "img 1P class 9<->10", 1, 9, 0, { 120, 120 }, { 60, 180 }, 2 },
            { "img 1P class -10<->-9", 1, -10, 0, { 120, 120 }, { 60, 180 }, 2 },
            { "img 1P class 99<->100", 1, 99, 0, { 120, 120 }, { 60, 180 }, 2 },
            { "img 1P class -1<->0", 1, -1, 0, { 120, 120 }, { 60, 180 }, 2 },
        };
        for (size_t i = 0; i < sizeof(wi1) / sizeof(wi1[0]); i++) {
            window(&wi1[i], reps);   // the slots carry IMGSLOT_FLAG_SHADOW: the drop shadow (3 px) is on
        }
        // the same windows without the shadow (devcmd set imgshadow 0): the shadow's own cost
        devcmd_ui_set_img_shadow(0);
        static const window_t wn1[] = {
            { "imgns 1P d 5<->6", 1, 5, 0, { 120, 120 }, { 60, 180 }, 2 },
            { "imgns 1P class 9<->10", 1, 9, 0, { 120, 120 }, { 60, 180 }, 2 },
            { "imgns 1P class -1<->0", 1, -1, 0, { 120, 120 }, { 60, 180 }, 2 },
        };
        for (size_t i = 0; i < sizeof(wn1) / sizeof(wn1[0]); i++) {
            window(&wn1[i], reps);
        }
        devcmd_ui_set_img_shadow(3);
        app_toggle_players();
        run_ms(100);
        app_timer_enable(true);
        if (app_game()->timer.state != GAME_TIMER_RUNNING) {
            app_timer_toggle();
        }
        run_ms(100);
        static const window_t wi2[] = {
            { "img 2P d 5/5", 2, 5, 5, { 60, 60, 180, 180 }, { 60, 180, 60, 180 }, 4 },
            { "img 2P dd 50/50", 2, 50, 50, { 60, 60, 180, 180 }, { 60, 180, 60, 180 }, 4 },
            { "img 2P class 9<->10", 2, 9, 9, { 60, 60 }, { 60, 180 }, 2 },
        };
        for (size_t i = 0; i < sizeof(wi2) / sizeof(wi2[0]); i++) {
            window(&wi2[i], reps);
        }
        app_set_image(0, 0);
        app_set_image(1, 0);
        app_toggle_players();
        run_ms(100);
    }
    int bad_img = consistency_sweep(getenv("PERF_SWEEP") ? atoi(getenv("PERF_SWEEP")) : 3000, 1);
#else
    int bad_img = 0;
#endif
    return consistency_sweep(getenv("PERF_SWEEP") ? atoi(getenv("PERF_SWEEP")) : 3000, 0) || bad_img ? 1 : 0;
}
