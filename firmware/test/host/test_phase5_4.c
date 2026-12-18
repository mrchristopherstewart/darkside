// Phase 5 batch 5.4 host tests (docs/PHASE5-PLAN.md rev 3.1, batch 5.4 "Tests"). Each check also prints
// "P54 PASS|FAIL <text>" so tools\test_phase5_4.ps1 can require the named ones and its mutations can find their failures.
#pragma GCC diagnostic ignored "-Wunused-parameter"   // the stubs and touch.c's callback take the IDF signatures
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "autodim.h"
#include "batt_ui.h"
#include "bl_ctl.h"
#include "bl_gamma.h"
#include "persist.h"
#include "settings.h"

const char *esp_err_to_name(int e);   // test_store.c's stub; the real one comes through esp_log.h's headers
// The real touch.c, over a real bl_ctl: its read callback is what swallows the touch on a dimmed screen. Its public names
// are renamed here, because test_power.c stubs some of them.
#define touch_init test54_touch_init
#define touch_inject_press test54_inject_press
#define touch_inject_release test54_inject_release
#define touch_any_pressed test54_any_pressed
#define touch_get_info test54_get_info
#define touch_int_level test54_int_level
#define touch_swallow_until_release test54_swallow
#define devcmd_touch_last_change_us test54_last_change
#define display_is_dimmed test54_is_dimmed
#define display_dim test54_dim
#define power_note_activity test54_note
#include "../../main/touch.c"

extern int host_check(int cond, const char *file, int line, const char *fmt, ...);
#define CHECK(cond, ...) do { int ok_ = (cond) ? 1 : 0; host_check(ok_, __FILE__, __LINE__, __VA_ARGS__); \
                              printf("P54 %s ", ok_ ? "PASS" : "FAIL"); printf(__VA_ARGS__); printf("\n"); } while (0)

// ---------- the percent fix (carry-forwards item 15, PHASE5_3-KAREN finding 1) ----------
static batt_ui_t s_u;

static void fill(float pct)
{
    batt_ui_init(&s_u);
    for (int i = 0; i < BATT_UI_WINDOW; i++) {
        batt_ui_sample(&s_u, pct, false);
    }
}

static int settle_on(float from, float to)
{
    fill(from);
    for (int i = 0; i < 2 * BATT_UI_WINDOW; i++) {
        batt_ui_sample(&s_u, to, false);
    }
    return s_u.shown;
}

// The warning's firing sample from a full window of `from`, counted from the first sample at `to`; 0 = never in 40. The
// reference reads the average only, as batt_ui_sample's warning does: it holds no shown value, so a change to how
// shown moves cannot change the reference.
static int fire_ref(float from, float to)
{
    float win[BATT_UI_WINDOW];
    for (int i = 0; i < BATT_UI_WINDOW; i++) {
        win[i] = from;
    }
    int low = from < BATT_UI_WARN_BELOW ? BATT_UI_WARN_SAMPLES : 0, next = 0;
    bool armed = from <= BATT_UI_REARM_ABOVE ? false : true;
    for (int s = 1; s <= 40; s++) {
        win[next] = to;
        next = (next + 1) % BATT_UI_WINDOW;
        float sum = 0.0f;
        for (int i = 0; i < BATT_UI_WINDOW; i++) {
            sum += win[i];
        }
        float avg = sum / (float)BATT_UI_WINDOW;
        armed = armed || avg > BATT_UI_REARM_ABOVE;
        low = avg < BATT_UI_WARN_BELOW ? (low < BATT_UI_WARN_SAMPLES ? low + 1 : low) : 0;
        if (armed && low >= BATT_UI_WARN_SAMPLES) {
            return s;
        }
    }
    return 0;
}

static int fire_real(float from, float to)
{
    fill(from);
    if (from > BATT_UI_REARM_ABOVE) {
        s_u.armed = true;
    }
    for (int s = 1; s <= 40; s++) {
        if (batt_ui_sample(&s_u, to, false)) {
            return s;
        }
    }
    return 0;
}

static void test_percent_fix(void)
{
    int a = settle_on(9.0f, 20.0f);
    CHECK(a == 20 && s_u.avg > 19.99f && s_u.avg < 20.01f, "percent: 9 -> 20 settles at the steady reading (%d)", a);
    a = settle_on(85.0f, 100.0f);
    CHECK(a == 100, "percent: 85 -> 100 settles at the steady reading (%d)", a);
    a = settle_on(20.0f, 30.0f);
    CHECK(a == 30, "percent: 20 -> 30 settles at the steady reading (%d)", a);
    fill(100.0f);
    batt_ui_sample(&s_u, 99.0f, false);
    for (int i = 0; i < 2 * BATT_UI_WINDOW; i++) {
        batt_ui_sample(&s_u, 100.0f, false);
    }
    CHECK(s_u.shown == 100, "percent: 100, one 99, then 100 settles at 100 (%d)", s_u.shown);
    fill(99.0f);
    for (int i = 0; i < BATT_UI_WINDOW; i++) {
        batt_ui_sample(&s_u, 100.0f, false);
    }
    CHECK(s_u.shown == 100, "percent: a real 99 then a real 100 reads 100 once the window has it (%d)", s_u.shown);

    // a fall is unchanged, and an alternating reading does not flicker under the narrower band
    a = settle_on(30.0f, 20.0f);
    CHECK(a == 20, "percent: 30 -> 20 falls to the reading, as before (%d)", a);
    static const float alt[][2] = { { 11.0f, 10.0f }, { 10.9f, 10.1f }, { 12.0f, 10.0f }, { 98.0f, 97.0f }, { 99.0f, 97.0f } };
    int worst = 0;
    for (unsigned k = 0; k < sizeof(alt) / sizeof(alt[0]); k++) {
        batt_ui_init(&s_u);
        int moved = 0, prev = -1;
        for (int i = 0; i < 200; i++) {
            batt_ui_sample(&s_u, (i & 1) ? alt[k][1] : alt[k][0], false);
            moved += i > BATT_UI_WINDOW && s_u.shown != prev;
            prev = s_u.shown;
        }
        worst = moved > worst ? moved : worst;
    }
    CHECK(worst == 0, "percent: alternating 11 / 10, 10.9 / 10.1, 12 / 10, 98 / 97 and 99 / 97 readings do not flicker (%d moves)", worst);

    // The warning reads the average, so its timing is unchanged: the same firing sample as a reference with no shown.
    static const float v[] = { 100.0f, 85.0f, 60.0f, 30.0f, 25.0f, 20.0f, 16.0f, 12.0f, 10.0f, 9.0f, 5.0f, 0.0f };
    const int nv = (int)(sizeof(v) / sizeof(v[0]));
    int bad = 0, pairs = 0, fired = 0;
    for (int f = 0; f < nv; f++) {
        for (int t = 0; t < nv; t++) {
            if (v[f] <= BATT_UI_REARM_ABOVE) {
                continue;   // the window starts above the re-arm line, as a discharge does
            }
            int real = fire_real(v[f], v[t]), ref = fire_ref(v[f], v[t]);
            pairs++;
            bad += real != ref;
            fired += real > 0;
        }
    }
    CHECK(pairs > 60 && fired > 20 && bad == 0, "percent: the warning fires on the same sample as an average-only reference over %d from/to pairs (%d fire, %d differ)", pairs, fired, bad);
    int f1 = fire_real(25.0f, 9.0f), f2 = fire_real(20.0f, 9.0f), f3 = fire_real(20.0f, 0.0f), f4 = fire_real(100.0f, 9.0f);
    CHECK(f1 == 13 && f2 == 13 && f3 == 9 && f4 == 14, "percent: the firing samples PHASE5_3-KAREN measured: 25->9 at 13 (%d), 20->9 at 13 (%d), 20->0 at 9 (%d), 100->9 at 14 (%d)", f1, f2, f3, f4);
}

// ---------- autodim: the truth table ----------
static void test_autodim(void)
{
    const int64_t past = 60000, before = 59999;
    CHECK(autodim_should_dim(true, past, AUTODIM_TIMEOUT_MS, 0) && !autodim_should_dim(true, before, AUTODIM_TIMEOUT_MS, 0),
          "autodim: on, unblocked: dims at exactly 60 s, not a ms before");
    CHECK(!autodim_should_dim(false, past * 10, AUTODIM_TIMEOUT_MS, 0), "autodim: the setting off: never");
    static const uint32_t bits[] = { DIMBLK_TIMER, DIMBLK_WIFI, DIMBLK_LOWBATT, DIMBLK_ALERT, DIMBLK_UPDATE };
    int blocked = 0;
    uint32_t all = 0;
    for (unsigned i = 0; i < sizeof(bits) / sizeof(bits[0]); i++) {
        blocked += !autodim_should_dim(true, past * 10, AUTODIM_TIMEOUT_MS, bits[i]);
        all |= bits[i];
    }
    CHECK(blocked == 5 && all == 0x1Fu, "autodim: each of the 5 block bits alone stops it, and they are distinct (%d)", blocked);
    int any = 0;
    for (uint32_t m = 1; m <= all; m++) {
        any += !autodim_should_dim(true, past * 10, AUTODIM_TIMEOUT_MS, m);
    }
    CHECK(any == 31, "autodim: every combination of block bits stops it (finding 6: %d of 31)", any);

    bool en = true;
    uint32_t to = AUTODIM_TIMEOUT_MS;
    autodim_apply_override(AUTODIM_OVERRIDE_NONE, &en, &to);
    CHECK(en && to == 60000u, "override: 0, none: the setting and the 60 s");
    autodim_apply_override(AUTODIM_OVERRIDE_OFF, &en, &to);
    CHECK(!en && to == 60000u, "override: off: disabled, whatever the setting");
    en = true;
    autodim_apply_override(5, &en, &to);
    CHECK(en && to == 5000u, "override: 5: replaces the 60 s, the setting still applies");
    en = false;
    autodim_apply_override(5, &en, &to);
    CHECK(!en, "override: 5 with the setting off: stays off");

    bool fired = false;
    autodim_action_t a1 = autodim_step(&fired, true, false), a2 = autodim_step(&fired, true, true), a3 = autodim_step(&fired, true, false);
    CHECK(a1 == AUTODIM_DIM && a2 == AUTODIM_NONE && a3 == AUTODIM_NONE, "step: a dim is asked for once per idle stretch, even if it is cleared underneath");
    CHECK(autodim_step(&fired, false, true) == AUTODIM_UNDIM && !fired, "step: a dimmed screen that should not be dimmed undims");
    CHECK(autodim_step(&fired, false, false) == AUTODIM_NONE && autodim_step(&fired, true, false) == AUTODIM_DIM, "step: and the next idle stretch can dim again");
}

// ---------- bl_ctl ----------
static void test_bl_ctl(void)
{
    bl_ctl_t b;
    bl_ctl_init(&b);
    // The run list's numbers, derived from bl_gamma.c, not copied
    int full = bl_ctl_set_brightness(&b, 58);
    CHECK(full == 309 && full == (int)bl_gamma_duty(58), "bl: brightness 58 is duty %d (309)", full);
    CHECK(bl_ctl_dim_pct(58) == 12 && (int)bl_gamma_duty(12) == 10, "bl: its dim level is 12 %%, duty %d (10)", (int)bl_gamma_duty(bl_ctl_dim_pct(58)));
    int wrong = 0;
    for (int p = 5; p <= 100; p++) {
        double want = floor(0.2 * p + 0.5);
        wrong += bl_ctl_dim_pct(p) != (want < 5.0 ? 5 : (int)want);
    }
    CHECK(wrong == 0, "bl: the dim level is max(5, round(0.2 x b)) at every brightness 5..100 (%d wrong)", wrong);

    // The ramp in 15 ticks
    CHECK(!bl_ctl_is_dimmed(&b) && bl_ctl_tick(&b) == BL_CTL_NO_WRITE, "bl: awake: a tick writes nothing");
    int first = bl_ctl_dim(&b);
    bool ramp_flag = bl_ctl_is_dimmed(&b);
    int writes = 0, prev = full, rises = 0, last = -2;
    for (int i = 0; i < BL_CTL_RAMP_STEPS; i++) {
        int d = bl_ctl_tick(&b);
        writes += d != BL_CTL_NO_WRITE;
        rises += d > prev;
        prev = d;
        last = d;
    }
    CHECK(first == BL_CTL_NO_WRITE && ramp_flag && writes == 15 && rises == 0 && last == 10 && b.state == BL_CTL_DIMMED, "bl: the ramp: 15 ticks, 15 writes, never rising, ending at duty %d", last);
    CHECK(bl_ctl_tick(&b) == BL_CTL_NO_WRITE && bl_ctl_is_dimmed(&b), "bl: dimmed: holds, no more writes");
    CHECK(bl_ctl_dim(&b) == BL_CTL_NO_WRITE && b.state == BL_CTL_DIMMED, "bl: a second dim does nothing");

    // Undim during the ramp, and when dimmed
    int u = bl_ctl_undim(&b);
    CHECK(u == 309 && !bl_ctl_is_dimmed(&b), "bl: undim: the set brightness at once (%d)", u);
    CHECK(bl_ctl_undim(&b) == BL_CTL_NO_WRITE, "bl: undim while awake writes nothing");
    bl_ctl_dim(&b);
    for (int i = 0; i < 7; i++) {
        bl_ctl_tick(&b);
    }
    CHECK(bl_ctl_is_dimmed(&b), "bl: is_dimmed is true during the ramp (finding 28)");
    u = bl_ctl_undim(&b);
    CHECK(u == 309 && bl_ctl_tick(&b) == BL_CTL_NO_WRITE, "bl: undim during the ramp stops it, at the set brightness (%d)", u);

    // Sleep during the ramp: decision and write atomic in display.c; the model must leave nothing to write
    bl_ctl_dim(&b);
    for (int i = 0; i < 7; i++) {
        bl_ctl_tick(&b);
    }
    int s0 = bl_ctl_sleep(&b, true);
    int after = 0;
    for (int i = 0; i < 30; i++) {
        after += bl_ctl_tick(&b) != BL_CTL_NO_WRITE;
    }
    CHECK(s0 == 0 && after == 0 && !bl_ctl_is_dimmed(&b), "bl: sleep during the ramp: 0, and no ramp write after it (%d)", after);
    CHECK(bl_ctl_dim(&b) == BL_CTL_NO_WRITE && b.state == BL_CTL_ASLEEP && bl_ctl_undim(&b) == BL_CTL_NO_WRITE, "bl: asleep wins over dim and undim");
    CHECK(bl_ctl_set_brightness(&b, 40) == BL_CTL_NO_WRITE && b.state == BL_CTL_ASLEEP, "bl: asleep: a brightness is remembered, not written");
    int w0 = bl_ctl_sleep(&b, false);
    int w1 = bl_ctl_set_brightness(&b, 58);
    CHECK(w0 == BL_CTL_NO_WRITE && b.state == BL_CTL_AWAKE && w1 == 309, "bl: the wake: awake, and display_sleep's set_brightness restores it (%d)", w1);

    // Brightness while dimmed
    bl_ctl_dim(&b);
    for (int i = 0; i < 15; i++) {
        bl_ctl_tick(&b);
    }
    int br = bl_ctl_set_brightness(&b, 80);
    CHECK(br == (int)bl_gamma_duty(80) && !bl_ctl_is_dimmed(&b), "bl: a brightness change while dimmed sets the duty and clears the dim (%d)", br);

    // The floor: at 5 % there is nothing to dim to, so nothing dims and the next touch is not swallowed
    bl_ctl_set_brightness(&b, 5);
    bl_ctl_dim(&b);
    CHECK(!bl_ctl_is_dimmed(&b) && b.state == BL_CTL_AWAKE, "bl: brightness 5: no dim, so no swallowed touch");
    bl_ctl_set_brightness(&b, 6);
    bl_ctl_dim(&b);
    int l6 = -1;
    for (int i = 0; i < 15; i++) {
        l6 = bl_ctl_tick(&b);
    }
    CHECK(l6 == (int)bl_gamma_duty(5) && b.state == BL_CTL_DIMMED, "bl: brightness 6 dims to the 5 %% floor (%d)", l6);
    bl_ctl_set_brightness(&b, 0);
    bl_ctl_dim(&b);
    CHECK(b.state == BL_CTL_AWAKE, "bl: brightness 0, off: no dim");

    // Any order of calls: asleep never writes but the sleep's 0; every duty is one the set brightness allows
    uint32_t r = 54321u;
    bl_ctl_init(&b);
    bl_ctl_set_brightness(&b, 58);
    int bad_asleep = 0, bad_range = 0, bad_flag = 0;
    for (int i = 0; i < 200000; i++) {
        r = r * 1103515245u + 12345u;
        int op = (int)((r >> 16) % 6), d = BL_CTL_NO_WRITE;
        bool asleep0 = b.state == BL_CTL_ASLEEP;
        switch (op) {
        case 0: d = bl_ctl_dim(&b); break;
        case 1: d = bl_ctl_undim(&b); break;
        case 2: case 3: d = bl_ctl_tick(&b); break;
        case 4: d = bl_ctl_sleep(&b, true); bad_asleep += d != 0; d = BL_CTL_NO_WRITE; break;
        default: d = bl_ctl_sleep(&b, false); break;
        }
        bad_asleep += asleep0 && d != BL_CTL_NO_WRITE;
        bad_range += d != BL_CTL_NO_WRITE && (d < 10 || d > 309);
        bad_flag += bl_ctl_is_dimmed(&b) != (b.state == BL_CTL_RAMPING || b.state == BL_CTL_DIMMED);
    }
    CHECK(bad_asleep == 0 && bad_range == 0 && bad_flag == 0, "bl: 200,000 random calls: nothing but the 0 written asleep, duties within 10..309 (%d, %d, %d)", bad_asleep, bad_range, bad_flag);
}

// ---------- qol bit 1 ----------
void test_store_autodim_all(void);   // test_store.c

static void test_qol_bit(void)
{
    settings_t s, r;
    settings_defaults(&s);
    CHECK(s.autodim, "qol: auto-dim defaults on (Q9)");
    uint8_t b[PERSIST_QOL_SIZE];
    static const struct { bool pct, dim; uint8_t flags; } c[4] = { { false, true, 0 }, { true, true, 1 }, { false, false, 2 }, { true, false, 3 } };
    int ok = 0;
    for (int i = 0; i < 4; i++) {
        s.battery_pct = c[i].pct;
        s.autodim = c[i].dim;
        size_t n = persist_encode_qol(&s, b, sizeof(b));
        settings_defaults(&r);
        r.autodim = !c[i].dim;
        r.battery_pct = !c[i].pct;
        ok += n == PERSIST_QOL_SIZE && b[4] == c[i].flags && persist_decode_qol(b, n, &r) == PERSIST_OK && r.autodim == c[i].dim && r.battery_pct == c[i].pct;
    }
    CHECK(ok == 4, "qol: round trip of all four flag values, bit 1 = off (%d of 4)", ok);

    // p5_3's own decode reads bit 0 only: a blob with bit 1 set reads as the bar (a rollback)
    s.battery_pct = false;
    s.autodim = false;
    persist_encode_qol(&s, b, sizeof(b));
    CHECK((b[4] & PERSIST_QOL_BATTERY_PCT) == 0 && b[4] == 2, "qol: auto-dim off alone leaves bit 0 clear, which is all p5_3 reads");

    // The settings blob never holds it
    uint8_t x[PERSIST_SETTINGS_MAX_SIZE], y[PERSIST_SETTINGS_MAX_SIZE];
    settings_defaults(&s);
    size_t nx = persist_encode_settings(&s, x, sizeof(x));
    s.autodim = false;
    size_t ny = persist_encode_settings(&s, y, sizeof(y));
    CHECK(nx == ny && memcmp(x, y, nx) == 0, "qol: the settings blob is byte-identical with auto-dim on and off");
    test_store_autodim_all();
}

// ---------- the touch swallow, in the real touch.c ----------
static bl_ctl_t s_tb;
static int s_notes, s_undims;
bool test54_is_dimmed(void) { return bl_ctl_is_dimmed(&s_tb); }
void test54_dim(bool dim)
{
    if (dim) {
        bl_ctl_dim(&s_tb);
    } else if (bl_ctl_undim(&s_tb) != BL_CTL_NO_WRITE) {
        s_undims++;
    }
}
void test54_note(void) { s_notes++; }
// What touch_init would link against; it is never called here (s_tp stays NULL, so only injected presses read)
esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t *cfg, i2c_master_bus_handle_t *out) { return ESP_OK; }
esp_err_t esp_lcd_panel_io_rx_param(esp_lcd_panel_io_handle_t io, int cmd, void *param, size_t size) { return ESP_OK; }
esp_err_t esp_lcd_new_panel_io_i2c(i2c_master_bus_handle_t bus, const esp_lcd_panel_io_i2c_config_t *cfg, esp_lcd_panel_io_handle_t *out) { return ESP_OK; }
esp_err_t esp_lcd_touch_new_i2c_cst816s(esp_lcd_panel_io_handle_t io, const esp_lcd_touch_config_t *cfg, esp_lcd_touch_handle_t *out) { return ESP_OK; }
esp_err_t esp_lcd_touch_read_data(esp_lcd_touch_handle_t tp) { return ESP_OK; }
esp_err_t esp_lcd_touch_get_data(esp_lcd_touch_handle_t tp, esp_lcd_touch_point_data_t *pt, uint8_t *cnt, uint8_t max) { return ESP_OK; }
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return NULL; }
void lv_indev_drv_init(lv_indev_drv_t *drv) {}
lv_indev_t *lv_indev_drv_register(lv_indev_drv_t *drv) { return NULL; }

static lv_indev_state_t read_lv(void)
{
    lv_indev_data_t d;
    touch_lv_read_cb(NULL, &d);
    return d.state;
}

static void dim_it(int ticks)
{
    bl_ctl_dim(&s_tb);
    for (int i = 0; i < ticks; i++) {
        bl_ctl_tick(&s_tb);
    }
}

static void test_touch(void)
{
    bl_ctl_init(&s_tb);
    bl_ctl_set_brightness(&s_tb, 58);
    // Not dimmed: a press is a press
    test54_inject_press(120, 60);
    lv_indev_state_t a = read_lv();
    test54_inject_release();
    lv_indev_state_t b = read_lv();
    CHECK(a == LV_INDEV_STATE_PRESSED && b == LV_INDEV_STATE_RELEASED && s_undims == 0, "touch: awake: LVGL sees the press, and nothing undims");

    // Dimmed: restored at once, the whole press kept from LVGL, the idle clock restarted, the next press normal
    dim_it(15);
    s_notes = 0;
    test54_inject_press(120, 60);
    a = read_lv();
    bool lit = !bl_ctl_is_dimmed(&s_tb) && s_undims == 1;
    lv_indev_state_t held = read_lv();
    int notes = s_notes;
    test54_inject_release();
    b = read_lv();
    test54_inject_press(120, 60);
    lv_indev_state_t next = read_lv();
    test54_inject_release();
    read_lv();
    CHECK(a == LV_INDEV_STATE_RELEASED && held == LV_INDEV_STATE_RELEASED && lit && notes == 2, "touch: dimmed: restored on the press's first read; LVGL sees nothing of it; each read restarts the idle clock (%d)", notes);
    CHECK(b == LV_INDEV_STATE_RELEASED && next == LV_INDEV_STATE_PRESSED && s_undims == 1, "touch: and the next press is a normal one");

    // During the ramp (finding 28)
    s_undims = 0;
    dim_it(7);
    test54_inject_press(60, 180);
    a = read_lv();
    test54_inject_release();
    read_lv();
    CHECK(a == LV_INDEV_STATE_RELEASED && s_undims == 1 && !bl_ctl_is_dimmed(&s_tb), "touch: during the ramp: the same");

    // A press already held is not a new one (the dim's poll undims it; touch.c leaves it with LVGL)
    s_undims = 0;
    test54_inject_press(60, 180);
    read_lv();
    dim_it(3);
    a = read_lv();
    test54_inject_release();
    read_lv();
    CHECK(a == LV_INDEV_STATE_PRESSED && s_undims == 0, "touch: a press held from before the dim is not swallowed");
    bl_ctl_undim(&s_tb);

    // The wake path shares the flag: its touch restarts the idle clock too, though LVGL never sees it
    s_notes = 0;
    test54_swallow();
    test54_inject_press(120, 60);
    a = read_lv();
    notes = s_notes;
    test54_inject_release();
    b = read_lv();
    test54_inject_press(120, 60);
    next = read_lv();
    test54_inject_release();
    read_lv();
    CHECK(a == LV_INDEV_STATE_RELEASED && notes == 1 && b == LV_INDEV_STATE_RELEASED && next == LV_INDEV_STATE_PRESSED, "touch: a wake's swallow: kept from LVGL, the idle clock still restarts, the next press is normal");
}

void test_phase5_4_all(void)
{
    test_percent_fix();
    test_autodim();
    test_bl_ctl();
    test_qol_bit();
    test_touch();
}
