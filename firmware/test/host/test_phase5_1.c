// Phase 5 batch 5.1 host tests (docs/PHASE5-PLAN.md rev 3.1, batch 5.1 "Tests"): the burst marks on a fake clock,
// undo (the clamp, the 250-record drop, the guard, finding 11's exact case), the History rows, the history blob
// (cont is never saved) and coin_pick. Each check also prints "P51 PASS|FAIL <text>" so tools\test_phase5_1.ps1 can
// require the named ones and its mutations can find their failures.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "coin.h"
#include "counter_layout.h"
#include "game.h"
#include "persist.h"

extern int host_check(int cond, const char *file, int line, const char *fmt, ...);
#define CHECK(cond, ...) do { int ok_ = (cond) ? 1 : 0; host_check(ok_, __FILE__, __LINE__, __VA_ARGS__); \
                              printf("P51 %s ", ok_ ? "PASS" : "FAIL"); printf(__VA_ARGS__); printf("\n"); } while (0)

_Static_assert(sizeof(game_hist_rec_t) == 12, "game_hist_rec_t must stay 12 B (cont sits in the padding byte)");

static game_t s_g;

static void fresh(int players, int life0, int life1)
{
    game_defaults(&s_g);
    if (players == 2) {
        game_toggle_players(&s_g);
    }
    game_set_start_life(&s_g, 0, life0);
    game_set_start_life(&s_g, 1, life1);
}

// a change at t ms (the game clock follows, as app.c's tick does)
static bool at_ms(uint32_t t, int player, int delta)
{
    if (t > s_g.now_ms) {
        game_advance(&s_g, t - s_g.now_ms);
    }
    game_set_now_ms(&s_g, t);
    return game_change(&s_g, player, delta);
}

static int cont_of(int i)
{
    const game_hist_rec_t *r = game_hist_get(&s_g, i);
    return r ? r->cont : -1;
}

static void test_struct(void)
{
    CHECK(sizeof(game_hist_rec_t) == 12, "struct: game_hist_rec_t is %u B (want 12)", (unsigned)sizeof(game_hist_rec_t));
    CHECK(GAME_BURST_MS == CL_CHIP_MS, "window: GAME_BURST_MS %u = CL_CHIP_MS %u (the delta chip's)",
          (unsigned)GAME_BURST_MS, (unsigned)CL_CHIP_MS);
}

static void test_bursts(void)
{
    int p, sum;
    fresh(1, 20, 0);
    at_ms(0, 0, 1);
    at_ms(500, 0, 1);
    at_ms(1000, 0, 1);
    CHECK(game_hist_count(&s_g) == 3 && cont_of(0) == 0 && cont_of(1) == 1 && cont_of(2) == 1 &&
          game_burst_newest(&s_g, &p, &sum) == 3 && sum == 3 && p == 0 && game_hist_rows(&s_g) == 1,
          "bursts: changes at 0 / 500 / 1,000 ms are one burst of +3 (cont %d %d %d, rows %d)", cont_of(0), cont_of(1),
          cont_of(2), game_hist_rows(&s_g));
    fresh(1, 20, 0);
    at_ms(0, 0, 1);
    at_ms(1199, 0, 1);
    bool in = cont_of(1) == 1;
    fresh(1, 20, 0);
    at_ms(0, 0, 1);
    at_ms(1200, 0, 1);
    CHECK(in && cont_of(1) == 0 && game_hist_rows(&s_g) == 2, "window: 1,199 ms joins the burst, 1,200 ms starts a new "
          "one (cont %d)", cont_of(1));
    fresh(2, 20, 20);
    at_ms(0, 0, 1);
    at_ms(100, 1, 1);
    at_ms(200, 0, 1);
    CHECK(cont_of(0) == 0 && cont_of(1) == 0 && cont_of(2) == 0 && game_hist_rows(&s_g) == 3,
          "bursts: alternating players 100 ms apart are three bursts");
    fresh(2, 20, 20);
    at_ms(0, 1, -1);
    at_ms(300, 1, -1);
    at_ms(600, 1, 5);   // a swipe joins the taps' burst
    CHECK(game_burst_newest(&s_g, &p, &sum) == 3 && p == 1 && sum == 3 && s_g.life[1] == 23,
          "bursts: 2P, P2 -1 -1 +5 in 600 ms is one burst of +3 (records %d, sum %d)", game_burst_newest(&s_g, &p, &sum),
          sum);
}

static void test_undo(void)
{
    int p, sum;
    fresh(1, 20, 0);
    at_ms(0, 0, 1);
    at_ms(3000, 0, 1);
    at_ms(3300, 0, 1);
    at_ms(3600, 0, 1);   // records: +1 | +1 +1 +1
    uint32_t seq = s_g.last.seq;
    bool u = game_undo(&s_g);
    CHECK(u && s_g.life[0] == 21 && game_hist_count(&s_g) == 1 && s_g.last.seq == seq && game_hist_rows(&s_g) == 1,
          "undo: restores the life (21) and removes exactly the burst (records %d), adds no record, last.seq unchanged",
          game_hist_count(&s_g));
    u = game_undo(&s_g);
    bool u2 = game_undo(&s_g);
    CHECK(u && !u2 && s_g.life[0] == 20 && game_hist_count(&s_g) == 0 && !game_undo_available(&s_g) &&
          game_burst_newest(&s_g, &p, &sum) == 0, "undo: repeated to empty (life %d), then nothing to undo", s_g.life[0]);
    fresh(1, 998, 0);
    at_ms(0, 0, 5);
    const game_hist_rec_t *r = game_hist_get(&s_g, 0);
    bool rec1 = r && r->delta == 1 && s_g.life[0] == 999;
    game_undo(&s_g);
    CHECK(rec1 && s_g.life[0] == 998, "undo: the clamped case: 998 +5 -> 999 recorded +1, undone to %d", s_g.life[0]);
    fresh(2, 20, 20);
    at_ms(0, 0, 2);
    at_ms(2000, 1, -1);
    at_ms(2300, 1, -1);
    game_undo(&s_g);
    CHECK(s_g.life[0] == 22 && s_g.life[1] == 20 && game_hist_count(&s_g) == 1, "undo: 2P, P2's burst undone, P1's "
          "record and life kept (%d / %d)", s_g.life[0], s_g.life[1]);
    // a burst longer than the ring: 260 changes 10 ms apart, the first 10 dropped; undo stops at the oldest held record
    fresh(1, 0, 0);
    for (int i = 0; i < 260; i++) {
        at_ms((uint32_t)i * 10, 0, 1);
    }
    bool full = game_hist_count(&s_g) == GAME_HIST_MAX && cont_of(0) == 1 && game_hist_rows(&s_g) == 1;
    game_undo(&s_g);
    CHECK(full && s_g.life[0] == 10 && game_hist_count(&s_g) == 0, "undo: a burst cut by the 250-record drop: all 250 "
          "held records removed, life back to %d (before the oldest held record)", s_g.life[0]);
    // finding 11's exact case
    fresh(2, 20, 20);
    at_ms(0, 0, 1);
    at_ms(1000, 1, 1);
    at_ms(1900, 1, 1);
    game_set_now_ms(&s_g, 2000);
    game_undo(&s_g);
    at_ms(2100, 0, 1);
    CHECK(game_hist_count(&s_g) == 2 && cont_of(1) == 0 && game_hist_rows(&s_g) == 2, "finding 11: P1 at 0, P2 at "
          "1,000 and 1,900, undo at 2,000, P1 at 2,100: the new record has cont %d and is its own row (rows %d)",
          cont_of(1), game_hist_rows(&s_g));
}

static void test_guard(void)
{
    fresh(1, 20, 0);
    at_ms(0, 0, 1);
    game_set_start_life(&s_g, 0, 40);
    bool a = !game_undo_available(&s_g) && !game_undo(&s_g) && s_g.life[0] == 40 && game_hist_count(&s_g) == 1;
    fresh(1, 20, 0);
    at_ms(0, 0, 1);
    game_set_life(&s_g, 0, 7);
    bool b = !game_undo_available(&s_g) && !game_undo(&s_g) && s_g.life[0] == 7;
    fresh(1, 20, 0);
    at_ms(0, 0, 1);
    game_reset(&s_g);
    bool c = !game_undo_available(&s_g) && !game_undo(&s_g) && s_g.life[0] == 20;
    CHECK(a && b && c, "guard: nothing to undo after game_set_start_life (%d), game_set_life (%d) and game_reset (%d)",
          a, b, c);
    fresh(1, 20, 0);
    at_ms(0, 0, 1);
    game_set_start_life(&s_g, 0, 30);
    at_ms(100, 0, 1);
    game_undo(&s_g);
    CHECK(cont_of(1) == -1 && s_g.life[0] == 30 && game_hist_count(&s_g) == 1, "guard: a change 100 ms after a Set Life "
          "starts a new burst, so undo never reaches back across the set (life %d)", s_g.life[0]);
}

static void test_persist(void)
{
    fresh(2, 20, 20);
    at_ms(0, 0, 1);
    at_ms(300, 0, 1);
    at_ms(600, 1, -3);
    at_ms(900, 1, -1);
    static uint8_t a[PERSIST_HIST_MAX_SIZE], b[PERSIST_HIST_MAX_SIZE];
    size_t na = persist_encode_hist(&s_g, a, sizeof(a));
    int marked = 0;
    for (int i = 0; i < game_hist_count(&s_g); i++) {
        marked += cont_of(i);
    }
    game_t plain = s_g;
    for (int i = 0; i < GAME_HIST_MAX; i++) {
        plain.hist[i].cont = 0;
    }
    size_t nb = persist_encode_hist(&plain, b, sizeof(b));
    CHECK(marked == 2 && na > 0 && na == nb && memcmp(a, b, na) == 0, "persist: the hist blob with cont set (%d marks) "
          "has the same %u bytes as without (byte 7 of each record stays 0)", marked, (unsigned)na);
    game_t d;
    game_defaults(&d);
    persist_err_t e = persist_decode_hist(a, na, &d);
    int dm = 0;
    for (int i = 0; i < game_hist_count(&d); i++) {
        dm += game_hist_get(&d, i)->cont;
    }
    CHECK(e == PERSIST_OK && game_hist_count(&d) == 4 && dm == 0 && game_hist_rows(&d) == 4, "persist: decoding gives "
          "cont 0 for every record, so after a restart each record is its own row (rows %d)", game_hist_rows(&d));
}

static void test_rows(void)
{
    fresh(2, 20, 20);
    at_ms(0, 0, 1);
    at_ms(400, 0, 1);       // row 2: P1 +2, ts 0
    at_ms(5000, 1, -5);     // row 1: P2 -5, ts 5
    at_ms(65000, 0, -1);
    at_ms(65200, 0, -1);
    at_ms(65400, 0, 5);     // row 0: P1 +3, ts 65
    game_hist_row_t r0, r1, r2, r3;
    bool g0 = game_hist_row(&s_g, 0, &r0), g1 = game_hist_row(&s_g, 1, &r1), g2 = game_hist_row(&s_g, 2, &r2);
    bool g3 = game_hist_row(&s_g, 3, &r3) || game_hist_row(&s_g, -1, &r3);
    CHECK(game_hist_rows(&s_g) == 3 && g0 && g1 && g2 && !g3 &&
          r0.player == 0 && r0.sum == 3 && r0.life[0] == 25 && r0.life[1] == 15 && r0.ts_s == 65 && r0.records == 3 &&
          r1.player == 1 && r1.sum == -5 && r1.life[0] == 22 && r1.life[1] == 15 && r1.ts_s == 5 && r1.records == 1 &&
          r2.player == 0 && r2.sum == 2 && r2.life[0] == 22 && r2.life[1] == 20 && r2.ts_s == 0 && r2.records == 2,
          "rows: 3 rows newest first, with their sums (%d, %d, %d), totals after, clocks (%u, %u, %u) and record counts",
          r0.sum, r1.sum, r2.sum, (unsigned)r0.ts_s, (unsigned)r1.ts_s, (unsigned)r2.ts_s);
}

static uint32_t s_fake = 7;
static uint32_t fake_rnd(void)
{
    return s_fake;
}

static void test_coin(void)
{
    int n[4] = { 0 };
    for (uint32_t r = 0; r < 10000; r++) {
        n[coin_pick(r, 1)]++;
        n[coin_pick(r, 2)]++;
    }
    CHECK(n[COIN_HEADS] == 5000 && n[COIN_TAILS] == 5000 && n[COIN_P1] == 5000 && n[COIN_P2] == 5000,
          "coin: exactly 50/50 over 0..9,999: heads %d tails %d, P1 %d P2 %d", n[0], n[1], n[2], n[3]);
    bool map = coin_flip(fake_rnd, 1) == COIN_TAILS && coin_flip(fake_rnd, 2) == COIN_P2;
    s_fake = 8;
    map = map && coin_flip(fake_rnd, 1) == COIN_HEADS && coin_flip(fake_rnd, 2) == COIN_P1;
    CHECK(map && strcmp(coin_name(COIN_P2), "p2") == 0 && strcmp(coin_name(COIN_HEADS), "heads") == 0,
          "coin: the injected source maps odd -> tails / P2, even -> heads / P1; names heads|tails|p1|p2");
}

// Release plan R1.2: the coin's mixer. Worst cases for the hardware word: a constant (a stuck or fully predictable
// RNG) and the same sequence after every boot. The tap times are a regular ~1.5 s rhythm with a few ms of human
// jitter (an LCG), or exactly regular. 10^6 flips each: the share of tails, the longest run, the number of runs and a
// chi-square over consecutive pairs, all at about 5 sigma.
static uint32_t s_lcg = 12345;
static uint32_t lcg(void)
{
    s_lcg = s_lcg * 1664525u + 1013904223u;
    return s_lcg >> 8;
}

typedef struct {
    int n, ones, longest, runs;
    int pair[4];
} coin_stats_t;

static coin_stats_t coin_stats(uint32_t hw_const, bool jitter, uint64_t seed)
{
    coin_stats_t s = { 0 };
    uint64_t st = seed, t = 5000000;
    int prev = -1, run = 0;
    for (int i = 0; i < 1000000; i++) {
        t += 1500000 + (jitter ? lcg() % 4000 : 0);
        int bit = coin_pick(coin_mix(&st, hw_const, t), 1) == COIN_TAILS;
        s.ones += bit;
        if (bit == prev) {
            run++;
        } else {
            s.runs++;
            run = 1;
        }
        if (prev >= 0) {
            s.pair[prev * 2 + bit]++;
        }
        s.longest = run > s.longest ? run : s.longest;
        prev = bit;
        s.n++;
    }
    return s;
}

static bool coin_stats_ok(const coin_stats_t *s, double *chi)
{
    double e = (s->n - 1) / 4.0;
    *chi = 0;
    for (int k = 0; k < 4; k++) {
        *chi += (s->pair[k] - e) * (s->pair[k] - e) / e;
    }
    // tails share 0.5 +- 0.0025 (5 sigma); runs n/2 +- 2,500 (5 sigma); the longest run of 10^6 is about 20, so < 32;
    // chi-square with 3 degrees of freedom < 25 (p < 2e-5)
    return s->ones > 497500 && s->ones < 502500 && s->runs > 497500 && s->runs < 502500 && s->longest < 32 && *chi < 25;
}

static void test_coin_mix(void)
{
    double c1, c2, c3;
    coin_stats_t a = coin_stats(7, true, 0), b = coin_stats(0, false, 0), c = coin_stats(0xFFFFFFFFu, true, 99);
    bool ok1 = coin_stats_ok(&a, &c1), ok2 = coin_stats_ok(&b, &c2), ok3 = coin_stats_ok(&c, &c3);
    CHECK(ok1 && ok2 && ok3, "coin mix: a constant hardware word stays fair over 10^6 flips (jittered taps: tails %d, "
          "runs %d, longest %d, chi2 %.1f; regular taps: %d, %d, %d, %.1f; all-ones word: %d, %d, %d, %.1f)",
          a.ones, a.runs, a.longest, c1, b.ones, b.runs, b.longest, c2, c.ones, c.runs, c.longest, c3);

    // Two boots with the same hardware sequence (a repeating PRNG) and the state reset: the tap times differ by a few
    // ms of jitter, and the 64 flips then differ. The same times give the same flips (the mixer is deterministic).
    uint64_t s1 = 0, s2 = 0, s3 = 0;
    int differ = 0, same = 0;
    uint32_t hw = 1;
    for (int i = 0; i < 64; i++) {
        hw = hw * 69069u + 1u;
        uint64_t t = 3000000ull + (uint64_t)i * 1500000ull;
        int f1 = coin_pick(coin_mix(&s1, hw, t), 1), f2 = coin_pick(coin_mix(&s2, hw, t + 1 + i % 7), 1);
        int f3 = coin_pick(coin_mix(&s3, hw, t), 1);
        differ += f1 != f2;
        same += f1 == f3;
    }
    CHECK(differ >= 16 && same == 64, "coin mix: a repeated boot sequence with different tap times diverges (%d of 64 "
          "flips differ); the same inputs repeat exactly (%d of 64)", differ, same);

    // The forced dev path and the mapping are untouched: coin_pick still reads bit 0 of whatever it is given.
    CHECK(coin_pick(1, 1) == COIN_TAILS && coin_pick(0, 2) == COIN_P1, "coin mix: coin_pick's mapping is unchanged");
}

void test_phase5_1_all(void)
{
    test_struct();
    test_bursts();
    test_undo();
    test_guard();
    test_persist();
    test_rows();
    test_coin();
    test_coin_mix();
}
