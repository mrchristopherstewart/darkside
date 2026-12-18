// Release plan R2 (docs/RELEASE-PLAN.md "R2: test hardening") host tests. Each check also prints "R2 PASS|FAIL <text>".
//   Persistence: the settings, game, history and qol blobs exactly as the older firmware wrote them (the goldens
//     below were made by the encoders of commit c325e95, Phase 2b, and of 2bc8a76, Phase 4: the only two settings
//     layouts ever written; game and hist are still v1; qol v1 by b7f7494, Phase 5.3, bit 0 only, and by 5332b36,
//     Phase 5.4, which added bit 1) decode to the values they were made from, and today's encoders write them
//     back byte for byte, so an install never rewrites or wipes them. Every one-bit change and every truncation of
//     each is refused with the output untouched (the caller then keeps that key's defaults: test_store.c checks the
//     key-by-key fallback through the real store.c), and a field out of range under a good CRC is clamped, not wiped.
//   Battery maths over the full range: batt_volts_from_adc_mv, batt_percent, batt_low_update, batt_ui_input and
//     batt_ui_sample: monotonic, clamped, no division edge (test_phase5_3.c runs the same through the real battery.c).
//   Upload: test_phase4_1.c (web.c's PUT /api/slot over a RAM flash: interrupted, oversize, a second client).
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "batt_ui.h"
#include "battery_math.h"
#include "game.h"
#include "persist.h"
#include "settings.h"

extern int host_check(int cond, const char *file, int line, const char *fmt, ...);
#define CHECK(cond, ...) do { int ok_ = (cond) ? 1 : 0; host_check(ok_, __FILE__, __LINE__, __VA_ARGS__); \
                              printf("R2 %s ", ok_ ? "PASS" : "FAIL"); printf(__VA_ARGS__); printf("\n"); } while (0)

void test_store_r2_all(void);        // test_store.c: the key-by-key fallback through the real store.c
void test_r2_upload_web(void);       // test_phase4_1.c: web.c's upload handler

// ---------- the goldens ----------
// settings v1 (c325e95): brightness 35, battery shown, auto-off off at 15 min, colours #123456 / #ABCDEF.
const uint8_t r2_gold_settings_v1[20] = { 0x53, 0x01, 0x0C, 0x00, 0x23, 0x01, 0x00, 0x0F, 0x56, 0x34, 0x12, 0x00, 0xEF,
                                          0xCD, 0xAB, 0x00, 0xD0, 0x8D, 0x5F, 0x34 };
// settings v2 (2bc8a76): the same, with image 3 on P1.
const uint8_t r2_gold_settings_v2[22] = { 0x53, 0x02, 0x0E, 0x00, 0x23, 0x01, 0x00, 0x0F, 0x56, 0x34, 0x12, 0x00, 0xEF,
                                          0xCD, 0xAB, 0x00, 0x03, 0x00, 0x06, 0x31, 0xFF, 0xAC };
// game v1 (c325e95): 2P, lives 24 / 45, start 20 / 40, timer paused, 1500 s with 777 left, clock 4000 s.
const uint8_t r2_gold_game_v1[30] = { 0x47, 0x01, 0x16, 0x00, 0x02, 0x01, 0x18, 0x00, 0x2D, 0x00, 0x14, 0x00, 0x28, 0x00,
                                      0xDC, 0x05, 0x00, 0x00, 0x09, 0x03, 0x00, 0x00, 0xA0, 0x0F, 0x00, 0x00, 0x50, 0xC0,
                                      0x08, 0x37 };
// hist v1 (c325e95): 3 records: 100 s P1 -3 (17 / 40), 200 s P2 +5 (17 / 45), 300 s P1 +7 (24 / 45).
const uint8_t r2_gold_hist_v1[46] = { 0x48, 0x01, 0x26, 0x00, 0x03, 0x00, 0x64, 0x00, 0x00, 0x00, 0xFD, 0xFF, 0x00, 0x00,
                                      0x11, 0x00, 0x28, 0x00, 0xC8, 0x00, 0x00, 0x00, 0x05, 0x00, 0x01, 0x00, 0x11, 0x00,
                                      0x2D, 0x00, 0x2C, 0x01, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00, 0x18, 0x00, 0x2D, 0x00,
                                      0x64, 0x20, 0x83, 0xE1 };
// qol v1 (b7f7494, Phase 5.3): the battery as % (bit 0). qol v1 (5332b36, Phase 5.4): bit 0 and auto-dim off (bit 1).
const uint8_t r2_gold_qol_v1_53[9] = { 0x51, 0x01, 0x01, 0x00, 0x01, 0xA2, 0x2C, 0x28, 0x0D };
const uint8_t r2_gold_qol_v1_54[9] = { 0x51, 0x01, 0x01, 0x00, 0x03, 0x8E, 0x4D, 0x26, 0xE3 };

// A blob with a fresh CRC (for the hostile-but-sealed cases).
static void reseal(uint8_t *b, size_t len)
{
    uint32_t c = persist_crc32(0, b, len - 4);
    b[len - 4] = (uint8_t)c;
    b[len - 3] = (uint8_t)(c >> 8);
    b[len - 2] = (uint8_t)(c >> 16);
    b[len - 1] = (uint8_t)(c >> 24);
}

static void test_layouts(void)
{
    settings_t s;
    game_t g;
    uint8_t buf[PERSIST_HIST_MAX_SIZE];
    settings_defaults(&s);
    bool a = persist_decode_settings(r2_gold_settings_v1, 20, &s) == PERSIST_OK && s.brightness == 35 && s.show_battery &&
             !s.autooff_enabled && s.autooff_min == 15 && s.color[0] == 0x123456 && s.color[1] == 0xABCDEF &&
             s.image[0] == 0 && s.image[1] == 0;
    CHECK(a && persist_encode_settings(&s, buf, sizeof(buf)) == 20 && memcmp(buf, r2_gold_settings_v1, 20) == 0,
          "layouts: the Phase 2b settings v1 blob decodes, and today's encoder writes it back byte for byte");
    settings_defaults(&s);
    a = persist_decode_settings(r2_gold_settings_v2, 22, &s) == PERSIST_OK && s.brightness == 35 && s.image[0] == 3 &&
        s.image[1] == 0;
    CHECK(a && persist_encode_settings(&s, buf, sizeof(buf)) == 22 && memcmp(buf, r2_gold_settings_v2, 22) == 0,
          "layouts: the Phase 4 settings v2 blob decodes (image 3), and is written back byte for byte");
    settings_defaults(&s);
    a = persist_decode_qol(r2_gold_qol_v1_53, 9, &s) == PERSIST_OK && s.battery_pct && s.autodim;
    CHECK(a && persist_encode_qol(&s, buf, sizeof(buf)) == 9 && memcmp(buf, r2_gold_qol_v1_53, 9) == 0,
          "layouts: the Phase 5.3 qol v1 blob decodes (battery %%, auto-dim still on), and is written back byte for byte");
    settings_defaults(&s);
    a = persist_decode_qol(r2_gold_qol_v1_54, 9, &s) == PERSIST_OK && s.battery_pct && !s.autodim;
    CHECK(a && persist_encode_qol(&s, buf, sizeof(buf)) == 9 && memcmp(buf, r2_gold_qol_v1_54, 9) == 0,
          "layouts: the Phase 5.4 qol v1 blob decodes (battery %%, auto-dim off), and is written back byte for byte");
    game_defaults(&g);
    a = persist_decode_game(r2_gold_game_v1, 30, &g) == PERSIST_OK && persist_decode_hist(r2_gold_hist_v1, 46, &g) ==
        PERSIST_OK && g.players == 2 && g.life[0] == 24 && g.life[1] == 45 && g.start_life[0] == 20 &&
        g.start_life[1] == 40 && g.timer.state == GAME_TIMER_PAUSED && g.timer.duration_s == 1500 &&
        g.timer.remaining_s == 777 && g.clock_s == 4000 && game_hist_count(&g) == 3;
    const game_hist_rec_t *r1 = game_hist_get(&g, 1);
    a = a && r1 && r1->ts_s == 200 && r1->delta == 5 && r1->player == 1 && r1->life[0] == 17 && r1->life[1] == 45;
    bool b = persist_encode_game(&g, buf, sizeof(buf)) == 30 && memcmp(buf, r2_gold_game_v1, 30) == 0;
    b = b && persist_encode_hist(&g, buf, sizeof(buf)) == 46 && memcmp(buf, r2_gold_hist_v1, 46) == 0;
    CHECK(a && b, "layouts: the Phase 2b game and history blobs decode to their values and are written back byte for byte");
    int rows = game_hist_rows(&g);
    CHECK(rows == 3 && game_undo_available(&g) && game_undo(&g) && g.life[0] == 17 && g.life[1] == 45 &&
          game_hist_count(&g) == 2, "layouts: loaded records are one burst each; undo takes P1 back from 24 to 17");
}

// Every single-bit change and every truncation or extension of each golden is refused, and the output is untouched.
static void test_damage(void)
{
    static const struct { const uint8_t *b; size_t n; int kind; const char *name; } gold[] = {
        { r2_gold_settings_v1, 20, 0, "settings v1" }, { r2_gold_settings_v2, 22, 0, "settings v2" },
        { r2_gold_game_v1, 30, 1, "game" }, { r2_gold_hist_v1, 46, 2, "hist" }, { r2_gold_qol_v1_53, 9, 3, "qol 5.3" },
        { r2_gold_qol_v1_54, 9, 3, "qol 5.4" } };
    static game_t g0, g1;
    settings_t s0, s1;
    uint8_t b[64];
    int tried = 0, wrong = 0;
    for (size_t k = 0; k < sizeof(gold) / sizeof(gold[0]); k++) {
        for (int len = -1; len <= (int)gold[k].n + 8; len++) {
            for (int bit = 0; bit < (len < 0 ? (int)gold[k].n * 8 : 1); bit++) {
                size_t n = len < 0 ? gold[k].n : (size_t)len;
                if (n == gold[k].n && len >= 0) {
                    continue;   // the good blob itself
                }
                memset(b, 0, sizeof(b));
                memcpy(b, gold[k].b, gold[k].n < n ? gold[k].n : n);
                if (len < 0) {
                    b[bit / 8] ^= (uint8_t)(1u << (bit % 8));
                }
                memset(&s0, 0xA5, sizeof(s0));
                memcpy(&s1, &s0, sizeof(s0));
                memset(&g0, 0xA5, sizeof(g0));
                memcpy(&g1, &g0, sizeof(g0));
                persist_err_t e = gold[k].kind == 0 ? persist_decode_settings(b, n, &s1) :
                                  gold[k].kind == 1 ? persist_decode_game(b, n, &g1) :
                                  gold[k].kind == 2 ? persist_decode_hist(b, n, &g1) : persist_decode_qol(b, n, &s1);
                tried++;
                if (e == PERSIST_OK || memcmp(&s0, &s1, sizeof(s0)) != 0 || memcmp(&g0, &g1, sizeof(g0)) != 0) {
                    if (wrong++ < 5) {
                        printf("  damage %s: len %u bit %d -> %s, output %s\n", gold[k].name, (unsigned)n, bit,
                               persist_err_name(e), e == PERSIST_OK ? "written" : "touched");
                    }
                }
            }
        }
    }
    CHECK(wrong == 0 && tried > 1000, "damage: %d damaged blobs (every bit flipped, every length 0..n+8) refused, the "
          "output untouched (%d wrong)", tried, wrong);
}

// Out-of-range fields under a good CRC: clamped, never wiped; and what the history can then do.
static void test_hostile_sealed(void)
{
    settings_t s;
    uint8_t b[64];
    memcpy(b, r2_gold_settings_v2, 22);
    b[4] = 0;      // brightness 0
    b[7] = 7;      // auto-off 7 min (not a step)
    b[11] = 0xFF;  // colour P1 high byte
    b[16] = 200;   // image 200
    reseal(b, 22);
    settings_defaults(&s);
    CHECK(persist_decode_settings(b, 22, &s) == PERSIST_OK && s.brightness == SETTINGS_BRIGHTNESS_MIN &&
          s.autooff_min == SETTINGS_AUTOOFF_DEFAULT_MIN && s.color[0] == 0x123456 && s.image[0] == 0 &&
          s.color[1] == 0xABCDEF, "sealed: brightness 0, auto-off 7, a colour's top byte, image 200: clamped, the rest kept "
          "(%d, %d, %06lX, %d)", s.brightness, s.autooff_min, (unsigned long)s.color[0], s.image[0]);

    static game_t g;
    memcpy(b, r2_gold_game_v1, 30);
    b[4] = 3;                  // players 3
    b[5] = 9;                  // timer state 9
    b[6] = 0x30; b[7] = 0x75;  // life P1 30000
    b[16] = 0xFF; b[17] = 0xFF; b[18] = 0xFF; b[19] = 0xFF;   // duration 2^32 - 1
    reseal(b, 30);
    game_defaults(&g);
    CHECK(persist_decode_game(b, 30, &g) == PERSIST_OK && g.players == 1 && g.timer.state == GAME_TIMER_OFF &&
          g.life[0] == GAME_LIFE_MAX && g.life[1] == 45 && g.timer.duration_s == GAME_TIMER_MAX_S &&
          g.timer.remaining_s <= g.timer.duration_s, "sealed: players 3, timer state 9, life 30000, duration 2^32-1: "
          "clamped (%d players, state %d, life %d, %lu s)", g.players, g.timer.state, g.life[0],
          (unsigned long)g.timer.duration_s);

    // A history claiming more than 250 records, or a length that disagrees with its count: refused whole.
    static uint8_t h[PERSIST_HIST_MAX_SIZE + 12];
    memcpy(h, r2_gold_hist_v1, 46);
    h[4] = 251;
    reseal(h, 46);
    game_defaults(&g);
    CHECK(persist_decode_hist(h, 46, &g) == PERSIST_ERR_FORMAT && game_hist_count(&g) == 0,
          "sealed: a history count that disagrees with its length is refused");
    // A record's totals out of range are clamped; its player byte 7 reads as P2.
    memcpy(h, r2_gold_hist_v1, 46);
    h[6 + 12 * 2 + 8] = 0x88; h[6 + 12 * 2 + 9] = 0x13;   // record 3, life P1 5000
    h[6 + 6] = 7;                                          // record 1, player 7
    reseal(h, 46);
    game_defaults(&g);
    g.players = 2;
    CHECK(persist_decode_hist(h, 46, &g) == PERSIST_OK && game_hist_get(&g, 2)->life[0] == GAME_LIFE_MAX &&
          game_hist_get(&g, 0)->player == 1, "sealed: a record's total 5000 is clamped to 999, player 7 reads as P2");

    // R2 finding: undo after a sealed record whose delta does not fit its totals (here: P1 at 999 after "-5", so 1004
    // before). Undo must still leave the life in range.
    memcpy(h, r2_gold_hist_v1, 46);
    h[6 + 12 * 2 + 4] = 0xFB; h[6 + 12 * 2 + 5] = 0xFF;   // record 3: delta -5
    h[6 + 12 * 2 + 8] = 0xE7; h[6 + 12 * 2 + 9] = 0x03;   // record 3: life P1 999
    reseal(h, 46);
    game_defaults(&g);
    g.players = 2;
    g.life[0] = 999;
    g.life[1] = 45;
    bool loaded = persist_decode_hist(h, 46, &g) == PERSIST_OK && game_undo_available(&g);
    bool undone = game_undo(&g);
    CHECK(loaded && undone && g.life[0] >= GAME_LIFE_MIN && g.life[0] <= GAME_LIFE_MAX,
          "sealed: undo of a loaded record whose delta overshoots the range leaves the life in range (%d)", g.life[0]);
    // And a sealed delta of 32767 the other way.
    memcpy(h, r2_gold_hist_v1, 46);
    h[6 + 12 * 2 + 4] = 0xFF; h[6 + 12 * 2 + 5] = 0x7F;   // record 3: delta +32767, life P1 24
    reseal(h, 46);
    game_defaults(&g);
    g.players = 2;
    g.life[0] = 24;
    g.life[1] = 45;
    loaded = persist_decode_hist(h, 46, &g) == PERSIST_OK;
    undone = game_undo(&g);
    CHECK(loaded && undone && g.life[0] >= GAME_LIFE_MIN && g.life[0] <= GAME_LIFE_MAX,
          "sealed: undo of a loaded record with delta +32767 leaves the life in range (%d)", g.life[0]);
}

// ---------- battery maths over the full range ----------
static void test_battery_range(void)
{
    // batt_volts_from_adc_mv: every 12-bit-calibrated millivolt (0..3300) and the int extremes: monotonic, finite.
    int bad = 0;
    float pv = -INFINITY;
    for (int mv = 0; mv <= 3300; mv++) {
        float v = batt_volts_from_adc_mv(mv);
        bad += !(v > pv) || !isfinite(v);
        pv = v;
    }
    bad += !isfinite(batt_volts_from_adc_mv(-2147483647 - 1)) || !isfinite(batt_volts_from_adc_mv(2147483647));
    CHECK(bad == 0, "battery: volts from 0..3300 mV strictly rising and finite, and finite at the int extremes (%d)", bad);

    // batt_percent from -10 V to +10 V in 1 mV steps, and +-infinity: monotonic, 0..100, 0 at and below 3.30 V,
    // 100 above 4.30 V, and each percent step 10 mV wide (never a skipped value).
    bad = 0;
    int pp = -1, first[101];
    for (int i = 0; i <= 100; i++) {
        first[i] = 0;
    }
    for (int mv = -10000; mv <= 10000; mv++) {
        int p = batt_percent(mv / 1000.0f);
        bad += p < 0 || p > 100 || p < pp || (pp >= 0 && p > pp + 1);
        if (p >= 0 && p <= 100 && first[p] == 0) {
            first[p] = mv;
        }
        pp = p;
    }
    int widths = 0;
    for (int i = 1; i < 100; i++) {
        int w = first[i + 1] - first[i];
        widths += w < 9 || w > 11;
    }
    bad += batt_percent(-INFINITY) != 0 || batt_percent(INFINITY) != 100 || batt_percent(3.30f) != 0 ||
           batt_percent(4.31f) != 100 || batt_percent(3.2999f) != 0;
    CHECK(bad == 0 && widths == 0, "battery: percent over -10..10 V (1 mV) and +-inf: 0..100, never down, never a "
          "skipped value, each step 9..11 mV (%d wrong, %d widths)", bad, widths);

    // batt_low_update: across the whole range, only a plausible, not-charging reading at or under 3.30 V counts, and
    // only BATT_LOW_SAMPLES in a row trip it; infinity and NaN never trip it.
    bad = 0;
    for (int mv = -1000; mv <= 6000; mv += 5) {
        float v = mv / 1000.0f;
        for (int chg = 0; chg < 2; chg++) {
            batt_low_t st = { 0 };
            int at = 0;
            for (int i = 1; i <= 2 * BATT_LOW_SAMPLES && !at; i++) {
                at = batt_low_update(&st, v, chg) ? i : 0;
            }
            bool want = !chg && v >= BATT_PLAUSIBLE_MIN_V && v <= BATT_EMPTY_V;
            bad += want ? at != BATT_LOW_SAMPLES : at != 0;
        }
    }
    batt_low_t st = { 0 };
    for (int i = 0; i < 20; i++) {
        bad += batt_low_update(&st, NAN, false) + batt_low_update(&st, INFINITY, false) +
               batt_low_update(&st, -INFINITY, false);
    }
    CHECK(bad == 0, "battery: the cut-off debounce over -1..6 V, charging or not, and inf / NaN: trips exactly on the "
          "5th plausible low sample, never otherwise (%d wrong)", bad);

    // batt_ui_input: 0..100 over -1..6 V, monotonic; a fake wins and passes through.
    bad = 0;
    float pi = -1.0f;
    for (int mv = -1000; mv <= 6000; mv++) {
        float x = batt_ui_input(mv / 1000.0f, -1);
        bad += x < 0.0f || x > 100.0f || x < pi;
        pi = x;
    }
    bad += batt_ui_input(3.9f, 0) != 0.0f || batt_ui_input(3.9f, 100) != 100.0f || batt_ui_input(INFINITY, -1) != 100.0f ||
           batt_ui_input(-INFINITY, -1) != 0.0f;
    CHECK(bad == 0, "battery: the plate's input is 0..100 and never falls as the volts rise, over -1..6 V (%d)", bad);

    // batt_ui_sample: from every shown value 0..100 to every steady input 0..100 (quarter steps): the shown value
    // stays 0..100, moves only toward the input (never past it), and settles within one of it in 2 windows.
    bad = 0;
    int checked = 0;
    for (int from = 0; from <= 100; from += 1) {
        for (int q = 0; q <= 400; q++) {
            float to = q / 4.0f;
            batt_ui_t u;
            batt_ui_init(&u);
            for (int i = 0; i < BATT_UI_WINDOW; i++) {
                batt_ui_sample(&u, (float)from, false);
            }
            int lo = from < to ? from : (int)floorf(to), hi = from < to ? (int)ceilf(to) : from;
            bool ok = u.shown == from;
            for (int i = 0; i < 2 * BATT_UI_WINDOW; i++) {
                batt_ui_sample(&u, to, false);
                ok = ok && u.shown >= 0 && u.shown <= 100 && u.shown >= lo && u.shown <= hi;
            }
            ok = ok && fabsf((float)u.shown - to) <= 1.0f;
            bad += !ok;
            checked++;
        }
    }
    CHECK(bad == 0, "battery: the shown value, from each of 0..100 to each steady input 0..100 in quarter steps (%d "
          "pairs): stays 0..100, never overshoots, settles within 1 (%d wrong)", checked, bad);

    // The warning over whole discharges: falling 100 -> 0 fires once; hovering at 10.9 / 11.1 fires no more; a rise
    // over 15 re-arms it; on charge it never fires.
    batt_ui_t u;
    batt_ui_init(&u);
    int fires = 0;
    for (int p = 100; p >= 0; p--) {
        for (int i = 0; i < 30; i++) {
            fires += batt_ui_sample(&u, (float)p, false);
        }
    }
    int fall1 = fires;
    for (int i = 0; i < 500; i++) {
        fires += batt_ui_sample(&u, i & 1 ? 10.9f : 11.1f, false);
    }
    int hover = fires - fall1;
    for (int i = 0; i < 30; i++) {
        batt_ui_sample(&u, 16.0f, false);
    }
    for (int i = 0; i < 30; i++) {
        fires += batt_ui_sample(&u, 5.0f, false);
    }
    int again = fires - fall1 - hover;
    batt_ui_init(&u);
    int chg = 0;
    for (int p = 100; p >= 0; p--) {
        for (int i = 0; i < 30; i++) {
            chg += batt_ui_sample(&u, (float)p, true);
        }
    }
    CHECK(fall1 == 1 && hover == 0 && again == 1 && chg == 0, "battery: the 10 %% warning: one per discharge (%d), none "
          "while hovering at 11 (%d), re-armed over 15 (%d), never on charge (%d)", fall1, hover, again, chg);
}

void test_r2_all(void)
{
    test_layouts();
    test_damage();
    test_hostile_sealed();
    test_store_r2_all();
    test_battery_range();
    test_r2_upload_web();
}
