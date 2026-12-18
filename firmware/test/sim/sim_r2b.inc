// Release plan R2 (docs/RELEASE-PLAN.md "R2: test hardening"): the touch fuzz and soak. Included by sim_main.c after
// the other checks, in the dev and the release build alike (it uses no dev hook). A seeded random run of touch actions
// (taps, swipes, long presses, drags, idle time, and now and then a jump to a screen so no screen can trap the run)
// through LVGL's input path, with the game's invariants checked after every action:
//   - lives and start lives in -999..999, 1 or 2 players, the history at most GAME_HIST_MAX records, every record's
//     player in play, its totals in range and its delta non-zero; the History rows account for every record;
//   - the timer: a known state, the duration at most GAME_TIMER_MAX_S, the remaining time at most the duration;
//   - undo consistency: when the history shrinks, it was either a reset (no records, lives back to the start values)
//     or an undo of exactly the newest burst (its records gone, that player's life back by the burst's sum, the
//     other player's unchanged);
//   - an allocation bound: the heap in use (LV_MEM_CUSTOM: LVGL allocates from the C heap, so mallinfo counts it),
//     sampled on the counter screen once the screen has settled, must not drift from the first sample, and the peak
//     after any action must stay under a fixed bound over it.
// The seed is printed; LP_SOAK_SEED=<n> repeats a run, LP_SOAK=<n> sets the action count (run_sim.ps1 -Soak / -Seed).
// The default run uses a fixed seed; -Soak without -Seed seeds from the clock.
// Check names start "R2 soak".
#include <time.h>

#define SOAK_DEFAULT_ACTIONS 12000   // about 15 s; run_sim.ps1 -Soak 200000 is the long run (several minutes)
#define SOAK_DEFAULT_SEED    0x5EED2026u   // the default run's fixed seed; -Soak without -Seed takes one from the clock
#define SOAK_SETTLE_EVERY    250        // actions between heap samples on the settled counter
#define SOAK_DRIFT_MAX       (8 * 1024)    // settled heap: at most this far above the first sample (a leak shows here)
#define SOAK_PEAK_MAX        (64 * 1024)   // heap after any action: at most this far above the first sample

static uint32_t s_soak_rng;
static uint32_t soak_rand(void)   // xorshift32: the run depends only on the seed
{
    uint32_t x = s_soak_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s_soak_rng = x;
    return x;
}

static int soak_in(int lo, int hi)   // lo..hi inclusive
{
    return lo + (int)(soak_rand() % (uint32_t)(hi - lo + 1));
}

static long soak_heap(void)
{
    struct mallinfo m = mallinfo();
    return (long)m.uordblks;
}

typedef struct {
    int16_t life[2];
    int count, burst_n, burst_player, burst_sum;
} soak_snap_t;

static void soak_snap(soak_snap_t *s)
{
    const game_t *g = G();
    s->life[0] = g->life[0];
    s->life[1] = g->life[1];
    s->count = game_hist_count(g);
    s->burst_n = game_burst_newest(g, &s->burst_player, &s->burst_sum);
}

// The invariants; returns NULL when they hold, else what broke (in a static buffer).
static const char *soak_invariants(const soak_snap_t *before)
{
    static char why[160];
    const game_t *g = G();
    if (g->players != 1 && g->players != 2) {
        snprintf(why, sizeof(why), "players %d", g->players);
        return why;
    }
    for (int p = 0; p < 2; p++) {
        if (g->life[p] < GAME_LIFE_MIN || g->life[p] > GAME_LIFE_MAX || g->start_life[p] < GAME_LIFE_MIN ||
            g->start_life[p] > GAME_LIFE_MAX) {
            snprintf(why, sizeof(why), "P%d life %d start %d out of range", p + 1, g->life[p], g->start_life[p]);
            return why;
        }
    }
    int n = game_hist_count(g);
    if (n < 0 || n > GAME_HIST_MAX || g->hist_head >= GAME_HIST_MAX) {
        snprintf(why, sizeof(why), "history count %d head %d", n, g->hist_head);
        return why;
    }
    for (int i = 0; i < n; i++) {
        const game_hist_rec_t *r = game_hist_get(g, i);
        if (r == NULL || r->player >= g->players || r->delta == 0 || r->life[0] < GAME_LIFE_MIN ||
            r->life[0] > GAME_LIFE_MAX || r->life[1] < GAME_LIFE_MIN || r->life[1] > GAME_LIFE_MAX) {
            snprintf(why, sizeof(why), "history record %d/%d: player %d delta %d totals %d/%d", i, n,
                     r ? r->player : -1, r ? r->delta : 0, r ? r->life[0] : 0, r ? r->life[1] : 0);
            return why;
        }
    }
    int rows = game_hist_rows(g), recs = 0;
    for (int k = 0; k < rows; k++) {
        game_hist_row_t row;
        if (!game_hist_row(g, k, &row) || row.records < 1) {
            snprintf(why, sizeof(why), "History row %d of %d unreadable", k, rows);
            return why;
        }
        recs += row.records;
    }
    if (recs != n) {
        snprintf(why, sizeof(why), "History rows hold %d records, the history %d", recs, n);
        return why;
    }
    if (g->timer.state > GAME_TIMER_RUNNING || g->timer.duration_s > GAME_TIMER_MAX_S ||
        g->timer.remaining_s > g->timer.duration_s) {
        snprintf(why, sizeof(why), "timer state %d duration %lu remaining %lu", g->timer.state,
                 (unsigned long)g->timer.duration_s, (unsigned long)g->timer.remaining_s);
        return why;
    }
    if (n < before->count) {
        bool reset = n == 0 && g->life[0] == g->start_life[0] && g->life[1] == g->start_life[1];
        int p = before->burst_player;
        bool undo = before->burst_n > 0 && n == before->count - before->burst_n &&
                    g->life[p] == before->life[p] - before->burst_sum && g->life[!p] == before->life[!p];
        if (!reset && !undo) {
            snprintf(why, sizeof(why), "history %d -> %d is neither a reset nor an undo of the newest burst (%d records, "
                     "P%d %+d; lives %d/%d -> %d/%d)", before->count, n, before->burst_n, p + 1, before->burst_sum,
                     before->life[0], before->life[1], g->life[0], g->life[1]);
            return why;
        }
    }
    return NULL;
}

static const char *const s_soak_screens[] = { "counter", "menu", "setlife", "colours", "timer", "history", "settings",
                                              "brightness", "autooff", "system", "coin" };

// One random action; its text goes to buf (for the failure report).
static int s_soak_undos, s_soak_resets, s_soak_full;
static void soak_action(char *buf, size_t len)
{
    int k = soak_in(0, 99);
    int x = soak_in(0, 239), y = soak_in(0, 239);
    if (k < 40) {                                   // a tap, released after 20..400 ms (bursts and separate changes)
        int hold = soak_in(20, 120), gap = soak_in(20, 400);
        snprintf(buf, len, "tap %d,%d hold %d gap %d", x, y, hold, gap);
        at(x, y);
        run_ms(hold);
        s_pressed = false;
        run_ms(gap);
    } else if (k < 55) {                            // a swipe in one of 8 directions
        int dx = soak_in(-1, 1), dy = soak_in(-1, 1);
        snprintf(buf, len, "swipe %d,%d at %d,%d", dx, dy, x, y);
        swipe(dx, dy, x, y);
    } else if (k < 63) {                            // a long press (the hold-to-confirm overlays, the menu)
        int ms = soak_in(400, 2600);
        snprintf(buf, len, "press %d,%d %d ms", x, y, ms);
        press(x, y, ms);
    } else if (k < 66) {                            // a drag (the colour roller, the image pan)
        int x2 = soak_in(0, 239), y2 = soak_in(0, 239), ms = soak_in(0, 600);
        snprintf(buf, len, "drag %d,%d -> %d,%d after %d ms", x, y, x2, y2, ms);
        drag(x, y, x2, y2, ms);
    } else if (k < 70) {                            // the counter's radial (RESET, TO 1P/2P), then maybe a hold on HOLD
        int qx = soak_in(0, 1) ? 180 : 60, qy = soak_in(0, 1) ? 180 : 60, hold = soak_in(0, 1) ? soak_in(200, 1400) : 0;
        snprintf(buf, len, "counter, radial to %d,%d, hold %d ms", qx, qy, hold);
        ui_show_screen("counter");
        run_ms(30);
        drag(120, 120, qx + soak_in(-20, 20), qy + soak_in(-20, 20), soak_in(450, 900));
        if (hold) {
            press(120 + soak_in(-15, 15), 136 + soak_in(-15, 15), hold);
        }
    } else if (k < 76) {                            // idle: chips end, the timer runs, overlays time out
        int ms = soak_in(100, 6000);
        snprintf(buf, len, "idle %d ms", ms);
        run_ms(ms);
    } else if (k < 82) {                            // a run of quick taps on the counter: long histories, the 250 cap
        int taps = soak_in(10, 80);
        snprintf(buf, len, "counter, %d quick taps", taps);
        ui_show_screen("counter");
        run_ms(30);
        for (int i = 0; i < taps; i++) {
            at(soak_in(20, 219), soak_in(20, 219));
            run_ms(soak_in(30, 90));
            s_pressed = false;
            run_ms(soak_in(30, 1500));
        }
    } else if (k < 90) {                            // to a screen at random (so no screen traps the run)
        const char *s = s_soak_screens[soak_in(0, (int)(sizeof(s_soak_screens) / sizeof(s_soak_screens[0])) - 1)];
        snprintf(buf, len, "show %s", s);
        ui_show_screen(s);
        run_ms(30);
    } else {                                        // a tap on History's or the menu's UNDO area, from that screen
        bool hist = soak_in(0, 1);
        snprintf(buf, len, "%s, tap %d,%d", hist ? "history" : "menu", x, y);
        ui_show_screen(hist ? "history" : "menu");
        run_ms(30);
        tap(x, y);
    }
}

static void soak_tests(void)
{
    const char *es = getenv("LP_SOAK"), *ss = getenv("LP_SOAK_SEED");
    bool asked = es && atoi(es) > 0;   // run_sim.ps1 -Soak
    int actions = asked ? atoi(es) : SOAK_DEFAULT_ACTIONS;
    // The default run always walks the same path (SOAK_DEFAULT_SEED), so a plain run is repeatable; only an asked-for
    // -Soak run without -Seed takes a new seed from the clock.
    uint32_t seed = ss && *ss ? (uint32_t)strtoul(ss, NULL, 0) :
                    asked ? (uint32_t)time(NULL) * 2654435761u : SOAK_DEFAULT_SEED;
    if (seed == 0) {
        seed = 1;   // xorshift's one fixed point
    }
    s_soak_rng = seed;
    printf("R2 soak: seed %lu, %d actions (repeat: run_sim.ps1 -Seed %lu -Soak %d)\n", (unsigned long)seed, actions,
           (unsigned long)seed, actions);
    fflush(stdout);
    ui_show_screen("counter");
    run_ms(2000);
    long base = soak_heap(), drift = 0, peak = 0;
    char act[96], hist[8][160];
    int bad = 0, done = 0, max_count = 0;
    memset(hist, 0, sizeof(hist));
    for (int i = 0; i < actions && !bad; i++) {
        soak_snap_t before;
        soak_snap(&before);
        soak_action(act, sizeof(act));
        snprintf(hist[i % 8], sizeof(hist[0]), "%d: %s (%s)", i, act, ui_screen_name());
        const char *why = soak_invariants(&before);
        int n = game_hist_count(G());
        if (n < before.count) {
            n == 0 ? s_soak_resets++ : s_soak_undos++;
        }
        max_count = n > max_count ? n : max_count;
        s_soak_full += n == GAME_HIST_MAX;
        long h = soak_heap() - base;
        peak = h > peak ? h : peak;
        if (why == NULL && h > SOAK_PEAK_MAX) {
            why = "heap peak over the bound";
        }
        if (why == NULL && (i + 1) % SOAK_SETTLE_EVERY == 0) {
            ui_show_screen("counter");
            run_ms(2000);
            long d = soak_heap() - base;
            drift = d > drift ? d : drift;
            if (d > SOAK_DRIFT_MAX) {
                why = "settled heap drifted over the bound";
            }
            printf("R2 soak: %d actions, settled heap %+ld B, peak %+ld B, history %d\n", i + 1, d, peak, n);
        }
        if (why) {
            bad = 1;
            printf("R2 soak: FAILED at action %d (seed %lu): %s; heap %+ld B. The last actions:\n", i, (unsigned long)seed,
                   why, h);
            for (int k = 7; k >= 0; k--) {
                if (i - k >= 0) {
                    printf("  %s\n", hist[(i - k) % 8]);
                }
            }
        }
        done = i + 1;
    }
    check(!bad && done == actions, "R2 soak: %d of %d random actions (seed %lu) kept every game invariant and the "
          "undo rule (%d undos, %d resets)", done, actions, (unsigned long)seed, s_soak_undos, s_soak_resets);
    check(!bad && drift <= SOAK_DRIFT_MAX && peak <= SOAK_PEAK_MAX, "R2 soak: allocation bound: settled heap drift "
          "%+ld B (max %d), peak %+ld B over the first sample (max %d)", drift, SOAK_DRIFT_MAX, peak, SOAK_PEAK_MAX);
    // The coverage gate needs 1000 actions to reach the cap; a shorter run is allowed only when asked for (-Soak), and
    // then says SKIP. A short default would fail here.
    if (actions < 1000 && asked) {
        printf("R2 SKIP soak: coverage: %d actions (under 1000, asked for with -Soak): max history %d, undos %d, "
               "resets %d\n", actions, max_count, s_soak_undos, s_soak_resets);
    } else {
        check(actions >= 1000 && max_count == GAME_HIST_MAX && s_soak_undos > 0 && s_soak_resets > 0,
              "R2 soak: coverage: %d actions; the history reached its %d-record cap (max %d, %d actions at it), "
              "undos %d, resets %d", actions, GAME_HIST_MAX, max_count, s_soak_full, s_soak_undos, s_soak_resets);
    }
    ui_show_screen("counter");
    run_ms(100);
}
