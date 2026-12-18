// Phase 5 batch 5.3 host tests (docs/PHASE5-PLAN.md rev 3.1, batch 5.3 "Tests"): the qol blob, the settings blob's
// identity, the derived BATTERY mode, batt_ui.c (the average, the shown value, the charging debounce, the warning), and
// the fakes, through the REAL battery.c (compiled here by including it, as test_power.c does power.c, against stub ADC
// and GPIO headers): `set batt-pct` must reach the average (D1) and neither fake may reach batt_low_update's inputs.
// Each check also prints "P53 PASS|FAIL <text>" so tools\test_phase5_3.ps1 can require the named ones and its mutations
// can find their failures.
#pragma GCC diagnostic ignored "-Wunused-parameter"   // the task functions and stubs take the IDF signatures
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "batt_ui.h"
#include "persist.h"
#include "settings.h"

const char *esp_err_to_name(int e);   // test_store.c's stub; the real one comes through esp_log.h's headers
// The real battery.c, with the cut-off and the charge pin observed.
#define power_low_battery_off test53_cutoff_spy
#define gpio_get_level test53_gpio_get_level
#include "../../main/battery.c"
#undef power_low_battery_off
#undef gpio_get_level

extern int host_check(int cond, const char *file, int line, const char *fmt, ...);
#define CHECK(cond, ...) do { int ok_ = (cond) ? 1 : 0; host_check(ok_, __FILE__, __LINE__, __VA_ARGS__); \
                              printf("P53 %s ", ok_ ? "PASS" : "FAIL"); printf(__VA_ARGS__); printf("\n"); } while (0)

void host_run_task(TaskFunction_t fn, int polls);   // test_store.c: the real task loop, for that many vTaskDelays
void host_task_exit(void) __attribute__((noreturn));   // test_store.c: out of the loop (the spy below has to leave)
void test_store_qol_all(void);                      // test_store.c

// ---------- stubs for battery.c ----------
static int s53_adc_mv = 1062;      // (1.062 + 0.02) x 4 = 4.328 V, a reading on USB
static int s53_gpio20 = 1;         // high: not charging
static int s53_cutoffs;
static float s53_cutoff_v;
static bool s53_usb;

void test53_cutoff_spy(float volts)
{
    s53_cutoffs++;
    s53_cutoff_v = volts;
    host_task_exit();    // the real one powers off and never returns
}
int test53_gpio_get_level(int gpio) { return s53_gpio20; }
void gpio_dump_io_configuration(FILE *f, uint64_t mask) {}
int64_t esp_timer_get_time(void);   // test_store.c's clock
static int64_t s53_usb_until_ms = -1;   // release plan R1.3 (test_power.c T9b d): host traffic stops at this time
bool usb_serial_jtag_is_connected(void)
{
    return s53_usb && (s53_usb_until_ms < 0 || esp_timer_get_time() / 1000 < s53_usb_until_ms);
}
void host_set_usb(int on) { s53_usb = on; s53_usb_until_ms = -1; }   // batch 5.6 rev 3 (test_power.c T9): the one shared USB stub
void host_set_usb_until(int64_t ms) { s53_usb = 1; s53_usb_until_ms = ms; }
esp_err_t adc_oneshot_new_unit(const adc_oneshot_unit_init_cfg_t *c, adc_oneshot_unit_handle_t *h) { *h = (void *)1; return ESP_OK; }
esp_err_t adc_oneshot_config_channel(adc_oneshot_unit_handle_t h, int ch, const adc_oneshot_chan_cfg_t *c) { return ESP_OK; }
// R2: every read can fail (s53_read_fail), the calibration can be missing (s53_cal_fail), and the raw value is s53_raw.
static int s53_read_fail, s53_cal_fail, s53_raw = 1000;
esp_err_t adc_oneshot_read(adc_oneshot_unit_handle_t h, int ch, int *raw) { *raw = s53_raw; return s53_read_fail ? ESP_FAIL : ESP_OK; }
esp_err_t adc_cali_create_scheme_curve_fitting(const adc_cali_curve_fitting_config_t *c, adc_cali_handle_t *h)
{
    *h = s53_cal_fail ? NULL : (void *)1;
    return s53_cal_fail ? ESP_FAIL : ESP_OK;
}
esp_err_t adc_cali_raw_to_voltage(adc_cali_handle_t h, int raw, int *mv) { *mv = s53_adc_mv; return ESP_OK; }

// ---------- the qol blob ----------
static void test_qol_blob(void)
{
    settings_t s;
    uint8_t b[PERSIST_QOL_SIZE + 4];
    settings_defaults(&s);
    s.battery_pct = true;
    size_t n = persist_encode_qol(&s, b, sizeof(b));
    uint32_t crc = persist_crc32(0, b, 5);
    CHECK(n == 9 && b[0] == 'Q' && b[1] == 1 && b[2] == 1 && b[3] == 0 && b[4] == 1 && b[5] == (uint8_t)crc &&
          b[8] == (uint8_t)(crc >> 24), "qol: the blob is 9 B: magic Q, version 1, length 1, flags 1, CRC-32 (%u B)", (unsigned)n);
    CHECK(persist_encode_qol(&s, b, 8) == 0, "qol: an 8 B buffer is refused (0)");
    settings_t r;
    settings_defaults(&r);
    persist_encode_qol(&s, b, sizeof(b));
    CHECK(persist_decode_qol(b, 9, &r) == PERSIST_OK && r.battery_pct, "qol: round trip, flags 1");
    s.battery_pct = false;
    persist_encode_qol(&s, b, sizeof(b));
    r.battery_pct = true;
    CHECK(persist_decode_qol(b, 9, &r) == PERSIST_OK && !r.battery_pct && b[4] == 0, "qol: round trip, flags 0");

    // Bad blobs: the right error, and *out untouched
    struct { const char *name; size_t len; int at; uint8_t val; persist_err_t want; } bad[] = {
        { "short", 8, -1, 0, PERSIST_ERR_SIZE }, { "long", 10, -1, 0, PERSIST_ERR_SIZE },
        { "magic", 9, 0, 'S', PERSIST_ERR_MAGIC }, { "version", 9, 1, 2, PERSIST_ERR_VERSION },
        { "crc", 9, 8, 0xA5, PERSIST_ERR_CRC }, { "flag bit without its crc", 9, 4, 1, PERSIST_ERR_CRC },
    };
    int bad_ok = 0;
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        s.battery_pct = false;
        memset(b, 0, sizeof(b));
        persist_encode_qol(&s, b, sizeof(b));
        if (bad[i].at >= 0) {
            b[bad[i].at] = bad[i].val;
        }
        r.battery_pct = true;
        bad_ok += persist_decode_qol(b, bad[i].len, &r) == bad[i].want && r.battery_pct;
    }
    CHECK(bad_ok == 6, "qol: bad blobs (short, long, magic, version, CRC, a flipped flag) rejected, out untouched (%d of 6)", bad_ok);
    uint8_t two[10] = { 'Q', 1, 2, 0, 1, 0 };   // payload 2: a good envelope of the wrong shape
    uint32_t c2 = persist_crc32(0, two, 6);
    for (int i = 0; i < 4; i++) {
        two[6 + i] = (uint8_t)(c2 >> (8 * i));
    }
    r.battery_pct = false;
    CHECK(persist_decode_qol(two, 10, &r) == PERSIST_ERR_FORMAT && !r.battery_pct, "qol: payload length 2 is a format error");
    uint8_t high[9] = { 'Q', 1, 1, 0, 0xFE };   // every other bit set, bit 0 clear
    uint32_t c3 = persist_crc32(0, high, 5);
    for (int i = 0; i < 4; i++) {
        high[5 + i] = (uint8_t)(c3 >> (8 * i));
    }
    r.battery_pct = true;
    CHECK(persist_decode_qol(high, 9, &r) == PERSIST_OK && !r.battery_pct, "qol: the other flag bits are ignored on read");
    persist_encode_qol(&r, b, sizeof(b));
    CHECK(b[4] == PERSIST_QOL_AUTODIM_OFF, "qol: the other flag bits are written as 0 (bit 1 is Phase 5.4's: 0x%02X)", b[4]);
}

// ---------- the settings blob's identity: battery_pct never reaches it ----------
static void test_settings_identity(void)
{
    static const uint8_t golden_payload[12] = { 58, 0, 1, 8, 0xFF, 0x00, 0xAC, 0x00, 0x00, 0xFF, 0x10, 0x00 };
    settings_t s;
    settings_defaults(&s);
    s.brightness = 58;
    s.color[0] = 0xAC00FF;
    s.color[1] = 0x10FF00;
    uint8_t a[PERSIST_SETTINGS_MAX_SIZE], b[PERSIST_SETTINGS_MAX_SIZE];
    size_t na = persist_encode_settings(&s, a, sizeof(a));
    s.battery_pct = true;
    size_t nb = persist_encode_settings(&s, b, sizeof(b));
    CHECK(na == 20 && nb == 20 && memcmp(a, b, 20) == 0 && a[0] == 'S' && a[1] == 1 && memcmp(a + 4, golden_payload, 12) == 0,
          "settings: the v1 blob is byte-identical with battery_pct on and off, and equals O-SET's known payload");
    s.image[0] = 5;
    na = persist_encode_settings(&s, a, sizeof(a));
    s.battery_pct = false;
    nb = persist_encode_settings(&s, b, sizeof(b));
    CHECK(na == 22 && nb == 22 && memcmp(a, b, 22) == 0, "settings: the v2 blob is byte-identical too");
    settings_t r;
    settings_defaults(&r);
    r.battery_pct = true;
    CHECK(persist_decode_settings(a, na, &r) == PERSIST_OK && r.battery_pct, "settings: decoding leaves battery_pct as it was");
    settings_defaults(&r);
    CHECK(!r.battery_pct, "settings: the default is not %% mode");
    CHECK(sizeof(settings_t) == 16 && offsetof(settings_t, image) == 12, "settings: battery_pct sits in the old padding (16 B)");
}

// ---------- the derived mode ----------
static void test_mode(void)
{
    settings_t s;
    settings_defaults(&s);
    CHECK(settings_battery_mode(&s) == 0, "mode: the default is hidden");
    settings_set_battery_mode(&s, (settings_battery_mode(&s) + 1) % 3);
    CHECK(settings_battery_mode(&s) == 1 && s.show_battery && !s.battery_pct, "mode: hidden -> bar clears battery_pct");
    settings_set_battery_mode(&s, (settings_battery_mode(&s) + 1) % 3);
    CHECK(settings_battery_mode(&s) == 2 && s.show_battery && s.battery_pct, "mode: bar -> %% sets it");
    settings_set_battery_mode(&s, (settings_battery_mode(&s) + 1) % 3);
    CHECK(settings_battery_mode(&s) == 0 && !s.show_battery && !s.battery_pct, "mode: %% -> hidden clears both");
    // The rollback state: hidden on an older build while qol's bit stays set
    s.show_battery = false;
    s.battery_pct = true;
    CHECK(settings_battery_mode(&s) == 0, "mode: the rollback state (show_battery false, qol bit set) reads as hidden");
    settings_set_battery_mode(&s, (settings_battery_mode(&s) + 1) % 3);
    CHECK(settings_battery_mode(&s) == 1 && !s.battery_pct, "mode: the next tap from the rollback state goes to the bar");
    s.show_battery = true;
    s.battery_pct = true;
    CHECK(settings_battery_mode(&s) == 2, "mode: shown again on an older build with the bit still set reads as %%");
}

// ---------- batt_ui: the input ----------
static void test_input(void)
{
    CHECK(batt_ui_input(4.33f, 9) == 9.0f && batt_ui_input(3.3f, 100) == 100.0f && batt_ui_input(4.33f, 0) == 0.0f,
          "input: a fake's percent wins over the volts");
    float v = batt_ui_input(3.95f, -1);
    CHECK(v > 64.9f && v < 65.1f, "input: with no fake, (V - 3.30) x 100 (3.95 V: %.2f)", (double)v);
    CHECK(batt_ui_input(3.0f, -1) == 0.0f && batt_ui_input(4.33f, -1) == 100.0f, "input: clamped to 0..100");
}

static batt_ui_t s_u;

static void fill(float pct)
{
    batt_ui_init(&s_u);
    for (int i = 0; i < BATT_UI_WINDOW; i++) {
        batt_ui_sample(&s_u, pct, false);
    }
}

// ---------- batt_ui: the average and the shown value (finding 9, M4) ----------
static void test_shown(void)
{
    batt_ui_init(&s_u);
    CHECK(s_u.shown == -1 && s_u.armed, "shown: -1 and armed before the first sample");
    batt_ui_sample(&s_u, 42.6f, false);
    CHECK(s_u.shown == 43 && s_u.n == 1, "shown: the first sample is the average of one, rounded (%d)", s_u.shown);

    // an alternating 10.9 / 10.1: settled after the window fills, then it never moves
    batt_ui_init(&s_u);
    for (int i = 0; i < BATT_UI_WINDOW; i++) {
        batt_ui_sample(&s_u, (i & 1) ? 10.1f : 10.9f, false);
    }
    int settled = s_u.shown, moved = 0;
    float lo = 1000.0f, hi = -1000.0f;
    for (int i = 0; i < 200; i++) {
        batt_ui_sample(&s_u, (i & 1) ? 10.1f : 10.9f, false);
        moved += s_u.shown != settled;
        lo = s_u.avg < lo ? s_u.avg : lo;
        hi = s_u.avg > hi ? s_u.avg : hi;
    }
    CHECK(moved == 0 && hi - lo < 0.01f && (settled == 10 || settled == 11),
          "average: an alternating 10.9 / 10.1 is stable (shown %d, moved %d, average %.2f..%.2f)", settled, moved, (double)lo, (double)hi);
    // and it neither stalls: an 11 / 10 reading sits between two values without a flicker
    batt_ui_init(&s_u);
    moved = 0;
    int prev = -1;
    for (int i = 0; i < 200; i++) {
        batt_ui_sample(&s_u, (i & 1) ? 10.0f : 11.0f, false);
        moved += i > BATT_UI_WINDOW && s_u.shown != prev;
        prev = s_u.shown;
    }
    CHECK(moved == 0, "average: an alternating 11 / 10 reading does not flicker (%d moves)", moved);

    // a 0.1 %/s drift: it moves within 10 samples, and it keeps up
    fill(50.0f);
    int first = 0;
    for (int i = 1; i <= 20 && !first; i++) {
        batt_ui_sample(&s_u, 50.0f - 0.1f * (float)i, false);
        if (s_u.shown != 50) {
            first = i;
        }
    }
    CHECK(first >= 1 && first <= 10, "average: a 0.1 %%/s fall moves shown within 10 samples (at sample %d)", first);
    fill(50.0f);
    float worst = 0.0f;
    for (int i = 1; i <= 300; i++) {
        float in = 50.0f - 0.1f * (float)i;
        batt_ui_sample(&s_u, in, false);
        float d = (float)s_u.shown - in;
        worst = d > worst ? d : worst;
    }
    CHECK(worst < 1.5f, "average: over 30 points of that fall shown trails the input by under 1.5 (%.2f)", (double)worst);
    fill(50.0f);
    first = 0;
    for (int i = 1; i <= 40 && !first; i++) {
        batt_ui_sample(&s_u, 50.0f + 0.1f * (float)i, false);
        if (s_u.shown != 50) {
            first = i;
        }
    }
    CHECK(first >= 1 && first <= 20, "average: a 0.1 %%/s rise moves shown too (at sample %d)", first);

    // the step response (M4)
    fill(100.0f);
    int at = 0;
    for (int i = 1; i <= 11 && !at; i++) {
        batt_ui_sample(&s_u, 25.0f, false);
        if (s_u.shown == 25) {
            at = i;
        }
    }
    CHECK(at >= 1 && at <= 11, "step: 100 -> 25 gives shown 25 within 11 samples (at %d)", at);
    CHECK(at == 10, "step: exactly when the window has refilled, sample 10 (%d)", at);
    fill(25.0f);
    at = 0;
    for (int i = 1; i <= 11 && !at; i++) {
        batt_ui_sample(&s_u, 85.0f, false);
        if (s_u.shown == 85) {
            at = i;
        }
    }
    CHECK(at >= 1 && at <= 11, "step: 25 -> 85 the same (at %d)", at);
}

// ---------- batt_ui: the warning and the charging debounce ----------
static void test_warning(void)
{
    static const float avgs[] = { 16.0f, 15.0f, 11.0f, 10.9f, 10.0f };
    int table_ok = 0;
    for (size_t a = 0; a < sizeof(avgs) / sizeof(avgs[0]); a++) {
        for (int chg = 0; chg < 2; chg++) {
            batt_ui_init(&s_u);
            int fires = 0, at = 0;
            for (int i = 1; i <= 40; i++) {
                if (batt_ui_sample(&s_u, avgs[a], chg != 0)) {
                    fires++;
                    at = i;
                }
            }
            bool want = avgs[a] < 11.0f && !chg;
            table_ok += want ? (fires == 1 && at == BATT_UI_WARN_SAMPLES) : fires == 0;
        }
    }
    CHECK(table_ok == 10, "warning: the table, averages 16, 15, 11, 10.9, 10 x charging: only 10.9 and 10 not charging fire, once, on sample 5 (%d of 10)", table_ok);

    // the timing the plan derives: 9 from a full window of 100
    fill(100.0f);
    int below = 0, fired = 0;
    for (int i = 1; i <= 30 && !fired; i++) {
        bool f = batt_ui_sample(&s_u, 9.0f, false);
        if (!below && s_u.avg < BATT_UI_WARN_BELOW) {
            below = i;
        }
        fired = f ? i : 0;
    }
    CHECK(below == 10 && fired == 14, "warning: 100 -> 9: the average is under 11.0 at sample 10 and it fires at sample 14 (%d, %d)", below, fired);
    fill(20.0f);
    below = fired = 0;
    for (int i = 1; i <= 30 && !fired; i++) {
        bool f = batt_ui_sample(&s_u, 9.0f, false);
        if (!below && s_u.avg < BATT_UI_WARN_BELOW) {
            below = i;
        }
        fired = f ? i : 0;
    }
    CHECK(below == 9 && fired == 13, "warning: 20 -> 9 (Part B's re-armed steps): sample 9, then fires at sample 13 (%d, %d)", below, fired);

    // once, and re-arming (a steady input fills the window; the re-arm reads the average)
    fill(9.0f);
    int again = 0;
    for (int i = 0; i < 100; i++) {
        again += batt_ui_sample(&s_u, 8.0f, false);
    }
    CHECK(again == 0 && !s_u.armed, "warning: shown once: no second firing at 8 (%d)", again);
    for (int i = 0; i < 40; i++) {
        batt_ui_sample(&s_u, 15.0f, false);
    }
    CHECK(!s_u.armed, "warning: an average of exactly 15.0 does not re-arm");
    for (int i = 0; i < 40; i++) {
        batt_ui_sample(&s_u, 16.0f, false);
    }
    CHECK(s_u.armed, "warning: above 15.0 re-arms");
    again = 0;
    for (int i = 0; i < 40; i++) {
        again += batt_ui_sample(&s_u, 9.0f, false);
    }
    CHECK(again == 1, "warning: after the re-arm, it fires once more (%d)", again);

    // the charging debounce
    fill(9.0f);
    CHECK(!s_u.armed, "debounce: (fired and disarmed)");
    batt_ui_sample(&s_u, 9.0f, true);
    CHECK(!s_u.charging && !s_u.armed, "debounce: one flicker does not count as charging and does not re-arm");
    fill(9.0f);
    for (int i = 0; i < 4; i++) {
        batt_ui_sample(&s_u, 9.0f, true);
    }
    CHECK(!s_u.charging && !s_u.armed, "debounce: nor do 4 samples");
    batt_ui_sample(&s_u, 9.0f, true);
    CHECK(s_u.charging && s_u.armed, "debounce: 5 in a row are charging, and re-arm");
    batt_ui_sample(&s_u, 9.0f, false);
    CHECK(!s_u.charging, "debounce: one sample high ends it");
    // a flicker in the middle of the low run: the run goes on, so it cannot suppress the warning
    batt_ui_init(&s_u);
    int fires = 0, at = 0;
    for (int i = 1; i <= 8; i++) {
        if (batt_ui_sample(&s_u, 9.0f, i == 3)) {
            fires++;
            at = i;
        }
    }
    CHECK(fires == 1 && at == 5, "debounce: a one-sample flicker does not suppress the warning (fires at sample %d)", at);
    // charged for a while: nothing while charging, then it fires after unplugging (re-armed), on a fresh low run
    batt_ui_init(&s_u);
    fires = 0;
    for (int i = 0; i < 20; i++) {
        fires += batt_ui_sample(&s_u, 9.0f, true);
    }
    CHECK(fires == 0, "debounce: at 9 while charging: nothing");
    at = 0;
    for (int i = 1; i <= 8 && !at; i++) {
        at = batt_ui_sample(&s_u, 9.0f, false) ? i : 0;
    }
    CHECK(at == BATT_UI_WARN_SAMPLES, "debounce: unplugged at 9: it fires 5 samples later (%d)", at);
}

// ---------- D1: the fake reaches the average, through the real battery.c ----------
static void reset_battery(void)
{
#if CONFIG_LIFEPUCK_DEV_BUILD
    devcmd_battery_fake_pct(-1);
    devcmd_battery_fake_chg(-1);
#endif
    s53_read_fail = 0;
    s53_cal_fail = 0;
    s53_raw = 1000;
    s53_adc_mv = 1062;
    s53_gpio20 = 1;
    s53_usb = false;
    s53_cutoffs = 0;
    battery_init();
    battery_sample(&s_state);
}

#if CONFIG_LIFEPUCK_DEV_BUILD   // R2: the fakes are dev-only (devcmd set batt-pct / batt-chg)
// One tick of what ui_lowbatt.c does: battery_get(), the fake getter, batt_ui.
static bool tick(void)
{
    battery_state_t b;
    battery_get(&b);
    return batt_ui_sample(&s_u, batt_ui_input(b.volts, devcmd_battery_fake_pct_get()), b.charging);
}

static void test_fake_chain(void)
{
    reset_battery();
    battery_state_t b;
    battery_get(&b);
    CHECK(b.valid && b.calibrated && b.volts > 4.32f && b.volts < 4.34f && b.percent == 100 && !b.charging,
          "fake: a real reading of %.3f V, 100 %%, not charging, through battery_get", (double)b.volts);

    batt_ui_init(&s_u);
    for (int i = 0; i < BATT_UI_WINDOW; i++) {
        tick();
    }
    CHECK(s_u.shown == 100, "fake: with the fake off the input is the volts: shown 100 (%d)", s_u.shown);
    int fires = 0;
    for (int i = 0; i < 30; i++) {
        fires += tick();
    }
    CHECK(fires == 0 && s_u.shown == 100, "fake: with the fake off nothing fires at 4.33 V");

    devcmd_battery_fake_pct(9);
    CHECK(devcmd_battery_fake_pct_get() == 9, "fake: the getter returns the fake");
    battery_get(&b);
    CHECK(b.percent == 9 && b.volts > 4.32f, "fake: battery_get reports the percent faked and the volts real");
    int below = 0, fired = 0;
    for (int i = 1; i <= 20 && !fired; i++) {
        bool f = tick();
        if (!below && s_u.avg < BATT_UI_WARN_BELOW) {
            below = i;
        }
        fired = f ? i : 0;
    }
    CHECK(below >= 1 && below <= 10, "fake: set batt-pct 9 against a real 4.33 V takes the average under 11.0 within 10 samples (%d)", below);
    CHECK(fired >= 1 && fired <= 15, "fake: and fires the warning by sample 15 (%d)", fired);
    CHECK(s_u.shown == 9, "fake: and the shown value is the fake's (%d)", s_u.shown);
    devcmd_battery_fake_pct(-1);
    CHECK(devcmd_battery_fake_pct_get() == -1, "fake: -1 clears it");
    battery_get(&b);
    CHECK(b.percent == 100, "fake: and battery_get reports the measured percent again");
    devcmd_battery_fake_pct(250);
    CHECK(devcmd_battery_fake_pct_get() == 100, "fake: the percent clamps at 100");
    devcmd_battery_fake_pct(-1);

    // set batt-chg
    battery_get(&b);
    bool raw = b.charging;
    devcmd_battery_fake_chg(1);
    battery_get(&b);
    bool on = b.charging;
    s53_gpio20 = 0;
    battery_sample(&s_state);
    devcmd_battery_fake_chg(0);
    battery_get(&b);
    bool off = !b.charging;
    devcmd_battery_fake_chg(-1);
    battery_get(&b);
    CHECK(!raw && on && off && b.charging, "fake: set batt-chg 1, 0 and -1 reach what battery_get reports");
    reset_battery();
}

// ---------- the fakes cannot reach the cut-off (the real battery_task) ----------
static void test_cutoff_isolation(void)
{
    // A real 3.20 V with the fakes saying 100 % and charging: the cut-off still fires, on its 5th sample.
    reset_battery();
    s53_adc_mv = 780;   // (0.780 + 0.02) x 4 = 3.20 V
    devcmd_battery_fake_pct(100);
    devcmd_battery_fake_chg(1);
    host_run_task(battery_task, 20);
    CHECK(s53_cutoffs == 1 && s53_cutoff_v > 3.19f && s53_cutoff_v < 3.21f,
          "cut-off: a real 3.20 V fires it with the fakes saying 100 %% and charging (%d, %.2f V)", s53_cutoffs, (double)s53_cutoff_v);

    // A real 4.33 V with the fakes saying 0 % and not charging: never.
    reset_battery();
    devcmd_battery_fake_pct(0);
    devcmd_battery_fake_chg(0);
    host_run_task(battery_task, 60);
    CHECK(s53_cutoffs == 0, "cut-off: a real 4.33 V never fires it with the fakes saying 0 %% (%d)", s53_cutoffs);

    // Real GPIO20 low still holds it off, and the fake cannot clear that.
    reset_battery();
    s53_adc_mv = 780;
    s53_gpio20 = 0;
    devcmd_battery_fake_chg(0);
    host_run_task(battery_task, 20);
    CHECK(s53_cutoffs == 0, "cut-off: real charging holds it off, and the fake 0 cannot clear that (%d)", s53_cutoffs);

    // batt_ui's warning state plays no part: it fires at a shown 9 % with a healthy reading, and no cut-off follows.
    reset_battery();
    batt_ui_init(&s_u);
    devcmd_battery_fake_pct(9);
    int fires = 0;
    for (int i = 0; i < 20; i++) {
        fires += tick();
    }
    host_run_task(battery_task, 20);
    CHECK(fires == 1 && s53_cutoffs == 0, "cut-off: the warning firing causes no cut-off (%d fired, %d cut-offs)", fires, s53_cutoffs);
    reset_battery();
}
#endif

// ---------- R2: battery maths over the full range, through the real battery.c (both builds) ----------
static void test_r2_battery_task(void)
{
    // Every calibrated ADC reading 0..3300 mV (the 2.5 dB range tops out near 1.3 V; past it as well): the volts and
    // the percent never go down as the reading goes up, the percent stays 0..100, battery_get agrees with the sample.
    reset_battery();
    float pv = -1.0f;
    int pp = -1, bad = 0, first100 = -1, last0 = -1;
    for (int mv = 0; mv <= 3300; mv++) {
        s53_adc_mv = mv;
        battery_state_t st;
        battery_sample(&st);
        bool ok = st.valid && st.calibrated && st.adc_mv == mv && st.volts >= pv && st.percent >= pp &&
                  st.percent >= 0 && st.percent <= 100 && st.percent == batt_percent(st.volts);
        if (!ok && bad++ < 3) {
            printf("  battery %d mV: %.4f V %d %% (prev %.4f V %d %%)\n", mv, (double)st.volts, st.percent, (double)pv, pp);
        }
        last0 = st.percent == 0 ? mv : last0;
        first100 = st.percent == 100 && first100 < 0 ? mv : first100;
        pv = st.volts;
        pp = st.percent;
    }
    CHECK(bad == 0 && last0 >= 805 && last0 <= 808 && first100 >= 1055 && first100 <= 1056,
          "R2 battery: 0..3300 mV through battery_sample: volts and percent monotonic, 0..100, as batt_percent; 0 %% up to "
          "%d mV (3.30 V), 100 %% from %d mV (4.30 V) (%d wrong)", last0, first100, bad);

    // No calibration: the raw fallback (raw x 1000 / 4095) over every 12-bit raw value, never divided by zero, and
    // the low-battery cut-off disabled (a 0 V reading cannot power the puck off).
    reset_battery();
    s53_cal_fail = 1;
    battery_init();
    bad = 0;
    int pmv = -1;
    for (int raw = 0; raw <= 4095; raw++) {
        s53_raw = raw;
        battery_state_t st;
        battery_sample(&st);
        bad += !st.valid || st.calibrated || st.adc_mv != raw * 1000 / 4095 || st.adc_mv < pmv || st.percent < 0 ||
               st.percent > 100;
        pmv = st.adc_mv;
    }
    s53_raw = 3194;   // 3194 x 1000 / 4095 = 780 mV: (0.780 + 0.02) x 4 = 3.20 V, a reading that would cut power if trusted
    s53_cutoffs = 0;
    host_run_task(battery_task, 20);
    CHECK(bad == 0 && s53_cutoffs == 0, "R2 battery: no calibration: raw 0..4095 -> 0..1000 mV, monotonic, flagged "
          "uncalibrated, and an uncalibrated 3.20 V never cuts power (%d wrong, %d cut-offs)", bad, s53_cutoffs);

    // Every read failing: no division by the zero sample count, the sample invalid, and no cut-off even though the
    // calibration would turn the (meaningless) average into a low 3.20 V.
    reset_battery();
    s53_adc_mv = 780;
    s53_read_fail = 1;
    battery_state_t st;
    battery_sample(&st);
    s53_cutoffs = 0;
    host_run_task(battery_task, 20);
    CHECK(!st.valid && st.adc_mv == s53_adc_mv && s53_cutoffs == 0, "R2 battery: every ADC read failing: invalid, no "
          "cut-off (%d)", s53_cutoffs);

    // The real cut-off: 3.20 V, not charging, no USB fires on the 5th sample in both builds; on USB it fires only in
    // the release build (the dev build never cuts power while the host is connected).
    reset_battery();
    s53_adc_mv = 780;
    s53_cutoffs = 0;
    host_run_task(battery_task, 20);
    bool plain = s53_cutoffs == 1;
    reset_battery();
    s53_adc_mv = 780;
    s53_cutoffs = 0;
    host_set_usb(1);
    host_run_task(battery_task, 20);
    host_set_usb(0);
#if CONFIG_LIFEPUCK_DEV_BUILD
    const int want_usb = 0;
#else
    const int want_usb = 1;
#endif
    CHECK(plain && s53_cutoffs == want_usb, "R2 battery: 3.20 V not charging cuts power; on USB: %d cut-offs (want %d "
          "in this build)", s53_cutoffs, want_usb);
    reset_battery();
}

void test_phase5_3_all(void)
{
    test_qol_blob();
    test_settings_identity();
    test_mode();
    test_input();
    test_shown();
    test_warning();
#if CONFIG_LIFEPUCK_DEV_BUILD
    test_fake_chain();
    test_cutoff_isolation();
#endif
    test_r2_battery_task();
    test_store_qol_all();
}
