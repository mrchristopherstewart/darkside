// Phase 2b host tests: game logic, counter input, settings, blob formats, save throttling, auto-off, the stock
// import mapping. Also the import tool's helper modes (host_tests.exe --import-stock / --blob-decode), so the PC
// import image is built and checked with the firmware's own blob code.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "autooff.h"
#include "bl_gamma.h"
#include "counter_input.h"
#include "game.h"
#include "import_stock.h"
#include "persist.h"
#include "savepol.h"
#include "settings.h"
#include "test_phase2b.h"

extern int host_check(int cond, const char *file, int line, const char *fmt, ...);
#define CHECK(cond, ...) host_check((cond) ? 1 : 0, __FILE__, __LINE__, __VA_ARGS__)

static game_t s_g;   // big (history), so not on the stack

// ---------- the 6/9 underline (PLAN D5 table) ----------
static void test_underline(void)
{
    static const int yes[] = { 6, 9, -6, -9 };
    static const int no[] = { 0, 1, 8, 16, 19, 60, 66, 69, 90, 96, 99, 106, 30, -1, -16, -60, -66 };
    for (size_t i = 0; i < sizeof(yes) / sizeof(yes[0]); i++) {
        CHECK(game_life_underlined(yes[i]), "%d must be underlined", yes[i]);
    }
    for (size_t i = 0; i < sizeof(no) / sizeof(no[0]); i++) {
        CHECK(!game_life_underlined(no[i]), "%d must not be underlined", no[i]);
    }
    int n = 0;
    for (int v = GAME_LIFE_MIN; v <= GAME_LIFE_MAX; v++) {
        n += game_life_underlined(v);
    }
    CHECK(n == 4, "exactly 4 underlined values in -999..999, got %d", n);
}

// ---------- tap zones ----------
static void test_zones(void)
{
    static const int xs[] = { 0, 60, 119, 120, 180, 239 };
    for (size_t i = 0; i < sizeof(xs) / sizeof(xs[0]); i++) {
        game_zone_t z = game_zone(1, xs[i], 0);
        CHECK(z.player == 0 && z.sign == 1, "1P (%d,0): P%d %+d", xs[i], z.player + 1, z.sign);
        z = game_zone(1, xs[i], 119);
        CHECK(z.player == 0 && z.sign == 1, "1P (%d,119) top", xs[i]);
        z = game_zone(1, xs[i], 120);
        CHECK(z.player == 0 && z.sign == -1, "1P (%d,120) bottom", xs[i]);
        z = game_zone(1, xs[i], 239);
        CHECK(z.player == 0 && z.sign == -1, "1P (%d,239) bottom", xs[i]);
        int want_p = xs[i] < 120 ? 0 : 1;
        z = game_zone(2, xs[i], 10);
        CHECK(z.player == want_p && z.sign == 1, "2P (%d,10): P%d %+d", xs[i], z.player + 1, z.sign);
        z = game_zone(2, xs[i], 230);
        CHECK(z.player == want_p && z.sign == -1, "2P (%d,230): P%d %+d", xs[i], z.player + 1, z.sign);
    }
    game_defaults(&s_g);
    CHECK(game_tap(&s_g, 200, 40) && s_g.life[0] == 1 && s_g.life[1] == 0, "1P tap right-top is P1 +1");
    CHECK(game_tap(&s_g, 30, 200) && s_g.life[0] == 0, "1P tap left-bottom is P1 -1");
    s_g.players = 2;
    CHECK(game_tap(&s_g, 60, 60) && s_g.life[0] == 1 && s_g.life[1] == 0, "2P left-top: P1 +1");
    CHECK(game_tap(&s_g, 60, 180) && s_g.life[0] == 0, "2P left-bottom: P1 -1");
    CHECK(game_tap(&s_g, 180, 60) && s_g.life[1] == 1 && s_g.life[0] == 0, "2P right-top: P2 +1");
    CHECK(game_tap(&s_g, 180, 180) && s_g.life[1] == 0, "2P right-bottom: P2 -1");
    s_g.players = 1;
    s_g.life[1] = 7;
    CHECK(!game_change(&s_g, 1, 1) && s_g.life[1] == 7, "1P never changes P2");
}

// ---------- swipes and the trailing click (carry-forward 3) ----------
static void test_swipe(void)
{
    game_defaults(&s_g);
    CHECK(game_swipe(&s_g, true, 120, 200) && s_g.life[0] == 5, "1P swipe up +5 (from the bottom half too)");
    CHECK(game_swipe(&s_g, false, 10, 10) && s_g.life[0] == 0, "1P swipe down -5 (from the top half too)");
    s_g.players = 2;
    CHECK(game_swipe(&s_g, true, 119, 200) && s_g.life[0] == 5 && s_g.life[1] == 0, "2P up from x=119: P1 +5");
    CHECK(game_swipe(&s_g, false, 120, 20) && s_g.life[1] == -5 && s_g.life[0] == 5, "2P down from x=120: P2 -5");
    CHECK(s_g.last.player == 1 && s_g.last.delta == -5, "popup: P2 -5");

    // One press as LVGL 8.4 delivers it: PRESSED, GESTURE, RELEASED, SHORT_CLICKED (lv_indev.c).
    game_defaults(&s_g);
    cin_t c;
    cin_pressed(&c, 120, 200);
    cin_gesture(&c);
    game_swipe(&s_g, true, c.start_x, c.start_y);   // the UI's GESTURE handler (dir TOP)
    if (cin_click_allowed(&c)) {                     // the UI's SHORT_CLICKED handler
        game_tap(&s_g, 120, 140);
    }
    CHECK(s_g.life[0] == 5 && game_hist_count(&s_g) == 1, "swipe up = exactly +5 (got %d, %d records)", s_g.life[0],
          game_hist_count(&s_g));
    cin_pressed(&c, 120, 60);   // the next press is a plain tap again
    CHECK(cin_click_allowed(&c), "a new press clears the gesture");
    cin_pressed(&c, 120, 60);
    cin_gesture(&c);
    CHECK(!cin_click_allowed(&c), "click after a gesture in the same press is dropped");
    cin_pressed(&c, 30, 40);
    CHECK(c.start_x == 30 && c.start_y == 40, "press start recorded");
}

// ---------- the radial menu ----------
static void test_radial(void)
{
    CHECK(radial_pick(120, 120) == RADIAL_NONE, "centre is none");
    CHECK(radial_pick(120, 70) == RADIAL_NONE && radial_pick(170, 120) == RADIAL_NONE, "r = 50 is none");
    CHECK(radial_pick(120, 69) == RADIAL_TOGGLE, "r = 51 straight up, x = 120: top-right");
    CHECK(radial_pick(40, 40) == RADIAL_MENU, "top-left: menu");
    CHECK(radial_pick(200, 40) == RADIAL_TOGGLE, "top-right: toggle");
    CHECK(radial_pick(200, 200) == RADIAL_HISTORY, "bottom-right: history");
    CHECK(radial_pick(40, 200) == RADIAL_RESET, "bottom-left: reset");
    CHECK(radial_pick(119, 0) == RADIAL_MENU && radial_pick(120, 0) == RADIAL_TOGGLE, "x split at 120");
    CHECK(radial_pick(0, 119) == RADIAL_MENU && radial_pick(0, 120) == RADIAL_RESET, "y split at 120");
    CHECK(strcmp(radial_name(RADIAL_HISTORY), "history") == 0 && strcmp(radial_name(RADIAL_NONE), "none") == 0,
          "names");
}

// ---------- clamping, Set Life, reset, toggle ----------
static void test_clamp_reset(void)
{
    game_defaults(&s_g);
    game_set_life(&s_g, 0, 997);
    CHECK(game_change(&s_g, 0, 5) && s_g.life[0] == 999, "997 + 5 clamps to 999");
    const game_hist_rec_t *r = game_hist_get(&s_g, 0);
    CHECK(r && r->delta == 2, "history records the applied +2");
    CHECK(!game_change(&s_g, 0, 1) && game_hist_count(&s_g) == 1, "999 + 1: no change, no record");
    game_set_life(&s_g, 0, -999);
    CHECK(!game_change(&s_g, 0, -5) && s_g.life[0] == -999, "-999 - 5 stays");
    game_set_life(&s_g, 0, 5000);
    CHECK(s_g.life[0] == 999, "set 5000 clamps to 999");
    game_set_life(&s_g, 1, -5000);
    CHECK(s_g.life[1] == -999, "set -5000 clamps to -999");
    CHECK(!game_change(&s_g, 0, 0), "a zero change is no change");

    game_defaults(&s_g);
    game_set_start_life(&s_g, 0, 20);
    game_set_start_life(&s_g, 1, 30);
    CHECK(s_g.life[0] == 20 && s_g.start_life[0] == 20 && s_g.life[1] == 30, "Set Life sets start and current");
    CHECK(game_hist_count(&s_g) == 0, "Set Life adds no record");
    game_tap(&s_g, 120, 30);
    game_advance(&s_g, 5000);
    game_timer_enable(&s_g, true);
    game_timer_toggle(&s_g);
    game_advance(&s_g, 3000);
    game_reset(&s_g);
    CHECK(s_g.life[0] == 20 && s_g.life[1] == 30 && game_hist_count(&s_g) == 0 && s_g.clock_s == 0,
          "reset: lives to start, history cleared, clock 0");
    CHECK(s_g.timer.state == GAME_TIMER_PAUSED && s_g.timer.remaining_s == GAME_TIMER_DEFAULT_S,
          "reset: timer paused at its duration");
    CHECK(s_g.players == 1, "reset keeps the mode");
    game_tap(&s_g, 120, 30);
    game_toggle_players(&s_g);
    CHECK(s_g.players == 2 && game_hist_count(&s_g) == 0 && s_g.life[0] == 20, "toggle: reset then 2P");
    game_toggle_players(&s_g);
    CHECK(s_g.players == 1, "toggle back to 1P");
    game_timer_enable(&s_g, false);
    game_reset(&s_g);
    CHECK(s_g.timer.state == GAME_TIMER_OFF, "reset leaves an off timer off");
}

// ---------- history bounds and eviction ----------
static void test_history(void)
{
    game_defaults(&s_g);
    s_g.players = 2;
    for (int i = 0; i < GAME_HIST_MAX + 10; i++) {
        game_advance(&s_g, 1000);
        game_change(&s_g, i % 2, (i % 4 < 2) ? 1 : -1);
    }
    CHECK(game_hist_count(&s_g) == GAME_HIST_MAX, "count capped at 250 (got %d)", game_hist_count(&s_g));
    const game_hist_rec_t *oldest = game_hist_get(&s_g, 0), *newest = game_hist_get(&s_g, GAME_HIST_MAX - 1);
    CHECK(oldest && oldest->ts_s == 11, "oldest kept is the 11th change (ts %u)", oldest ? (unsigned)oldest->ts_s : 0);
    CHECK(newest && newest->ts_s == GAME_HIST_MAX + 10, "newest is the last change");
    CHECK(game_hist_get(&s_g, GAME_HIST_MAX) == NULL && game_hist_get(&s_g, -1) == NULL, "out of range is NULL");
    CHECK(newest->life[0] == s_g.life[0] && newest->life[1] == s_g.life[1], "record holds both totals after");
    int ok = 1;
    for (int i = 1; i < GAME_HIST_MAX; i++) {
        ok &= game_hist_get(&s_g, i)->ts_s == game_hist_get(&s_g, i - 1)->ts_s + 1;
    }
    CHECK(ok, "records stay in order across the ring wrap");
    game_hist_clear(&s_g);
    CHECK(game_hist_count(&s_g) == 0, "cleared");
    game_hist_rec_t r = { 7, 1, 0, 0, { 1, 0 } };   // Phase 5: cont (0) before life
    game_hist_push(&s_g, &r);
    CHECK(game_hist_count(&s_g) == 1 && game_hist_get(&s_g, 0)->ts_s == 7, "push after clear");
}

// ---------- the timer ----------
static void test_timer(void)
{
    game_defaults(&s_g);
    CHECK(s_g.timer.state == GAME_TIMER_OFF && s_g.timer.duration_s == 310, "default: off, 310 s");
    CHECK(!game_timer_toggle(&s_g) && !game_timer_running(&s_g), "an off timer can't run");
    game_timer_enable(&s_g, true);
    CHECK(s_g.timer.state == GAME_TIMER_PAUSED && s_g.timer.remaining_s == 310, "enabled: paused at 310");
    CHECK(game_timer_toggle(&s_g) && game_timer_running(&s_g), "tap: runs");
    unsigned f = game_advance(&s_g, 999);
    CHECK(f == 0 && s_g.timer.remaining_s == 310, "999 ms: no tick yet");
    f = game_advance(&s_g, 1);
    CHECK(f == GAME_ADV_TIMER && s_g.timer.remaining_s == 309, "1000 ms: 309");
    game_advance(&s_g, 2500);
    CHECK(s_g.timer.remaining_s == 307 && s_g.timer.ms == 500, "+2500 ms: 307 and 500 ms");
    CHECK(game_timer_toggle(&s_g) && s_g.timer.state == GAME_TIMER_PAUSED, "tap: pauses");
    game_advance(&s_g, 10000);
    CHECK(s_g.timer.remaining_s == 307, "paused: no countdown");
    game_timer_toggle(&s_g);
    f = game_advance(&s_g, 400000);
    CHECK((f & GAME_ADV_TIMER_END) && s_g.timer.remaining_s == 0 && s_g.timer.state == GAME_TIMER_PAUSED,
          "reaches 0 and pauses");
    CHECK(!game_timer_toggle(&s_g), "at 0 a tap does nothing (stock: only if remaining > 0)");
    game_timer_reset(&s_g);
    CHECK(s_g.timer.remaining_s == 310 && s_g.timer.state == GAME_TIMER_PAUSED, "long press: reset to 310");
    game_timer_toggle(&s_g);
    game_timer_set_duration(&s_g, 3725);
    CHECK(s_g.timer.duration_s == 3725 && s_g.timer.remaining_s == 3725 && s_g.timer.state == GAME_TIMER_PAUSED,
          "new duration pauses and refills");
    game_timer_set_duration(&s_g, 400000);
    CHECK(s_g.timer.duration_s == GAME_TIMER_MAX_S, "duration clamps to 99:59:59");
    game_timer_toggle(&s_g);
    game_boot_fixup(&s_g);
    CHECK(s_g.timer.state == GAME_TIMER_PAUSED, "boot: running becomes paused");
    s_g.timer.remaining_s = 0;
    game_boot_fixup(&s_g);
    CHECK(s_g.timer.remaining_s == s_g.timer.duration_s, "boot: 0 goes back to the duration");
    game_timer_enable(&s_g, false);
    CHECK(s_g.timer.state == GAME_TIMER_OFF, "disable");
    game_defaults(&s_g);
    game_advance(&s_g, 61500);
    CHECK(s_g.clock_s == 61 && s_g.clock_ms == 500, "game clock 61.5 s");
    char b[16];
    game_format_hms(0, b, sizeof(b));
    CHECK(strcmp(b, "0:00") == 0, "hms 0: %s", b);
    game_format_hms(310, b, sizeof(b));
    CHECK(strcmp(b, "5:10") == 0, "hms 310: %s", b);
    game_format_hms(3725, b, sizeof(b));
    CHECK(strcmp(b, "1:02:05") == 0, "hms 3725: %s", b);
    game_format_hms(GAME_TIMER_MAX_S, b, sizeof(b));
    CHECK(strcmp(b, "99:59:59") == 0, "hms max: %s", b);
    game_format_delta(1, b, sizeof(b));
    CHECK(strcmp(b, "+1") == 0, "delta +1: %s", b);
    game_format_delta(-5, b, sizeof(b));
    CHECK(strcmp(b, "-5") == 0, "delta -5: %s", b);
}

// ---------- settings and the blob formats ----------
static void test_settings(void)
{
    settings_t s;
    settings_defaults(&s);
    CHECK(s.brightness == 60 && !s.show_battery && s.autooff_enabled && s.autooff_min == 8 && s.color[0] == 0,
          "defaults");
    s.brightness = 0;
    s.autooff_min = 7;
    s.color[1] = 0xFF123456u;
    settings_validate(&s);
    CHECK(s.brightness == SETTINGS_BRIGHTNESS_MIN && s.autooff_min == 8 && s.color[1] == 0x123456u,
          "validate: brightness 0 -> 5, 7 min -> 8, colour 24-bit");
    s.brightness = 101;
    settings_validate(&s);
    CHECK(s.brightness == 100, "brightness 101 -> 100");
    s.brightness = 17;
    settings_validate(&s);
    CHECK(s.brightness == 17, "17 stays 17 (no stock wipe threshold)");
    static const int steps[] = { 5, 8, 10, 15, 30 };
    for (int i = 0; i < 5; i++) {
        CHECK(settings_autooff_is_step(steps[i]) && settings_autooff_next(steps[i], 1) == steps[(i + 1) % 5] &&
              settings_autooff_next(steps[i], -1) == steps[(i + 4) % 5], "step %d next/prev", steps[i]);
    }
    CHECK(!settings_autooff_is_step(2) && !settings_autooff_is_step(60), "2 and 60 are not steps");
}

static void test_blobs(void)
{
    CHECK(persist_crc32(0, (const uint8_t *)"123456789", 9) == 0xCBF43926u, "crc32 check value");
    uint8_t b[PERSIST_HIST_MAX_SIZE];
    settings_t s, s2;
    settings_defaults(&s);
    s.brightness = 58;
    s.show_battery = true;
    s.autooff_enabled = false;
    s.autooff_min = 15;
    s.color[0] = 0xAC00FF;
    s.color[1] = 0x10FF00;
    size_t n = persist_encode_settings(&s, b, sizeof(b));
    CHECK(n == PERSIST_SETTINGS_SIZE && b[0] == 'S' && b[1] == 1 && b[2] == 12 && b[3] == 0 && b[4] == 58 &&
          b[5] == 1 && b[6] == 0 && b[7] == 15 && b[8] == 0xFF && b[9] == 0x00 && b[10] == 0xAC && b[11] == 0,
          "settings layout");
    memset(&s2, 0, sizeof(s2));
    s2.autodim = s.autodim;   // Phase 5.4: qol's field, not this blob's (true by default, so a zeroed struct differs)
    CHECK(persist_decode_settings(b, n, &s2) == PERSIST_OK && memcmp(&s, &s2, sizeof(s)) == 0, "settings round trip");
    CHECK(persist_encode_settings(&s, b, PERSIST_SETTINGS_SIZE - 1) == 0, "settings: small buffer refused");
    n = persist_encode_settings(&s, b, sizeof(b));
    b[1] = 3;   // a different version: rejected, the caller uses defaults (Phase 4: was 2, which is now the v2 blob)
    CHECK(persist_decode_settings(b, n, &s2) == PERSIST_ERR_VERSION, "version mismatch rejected");
    b[1] = 1;
    b[4] ^= 1;
    CHECK(persist_decode_settings(b, n, &s2) == PERSIST_ERR_CRC, "corrupt byte: CRC");
    b[4] ^= 1;
    b[0] = 'G';
    CHECK(persist_decode_settings(b, n, &s2) == PERSIST_ERR_MAGIC, "wrong magic");
    b[0] = 'S';
    CHECK(persist_decode_settings(b, n - 1, &s2) == PERSIST_ERR_SIZE, "short blob");
    CHECK(persist_decode_settings(b, 3, &s2) == PERSIST_ERR_SIZE && persist_decode_settings(NULL, 0, &s2) ==
          PERSIST_ERR_SIZE, "tiny or missing blob");
    // A good CRC around an out-of-range value: clamped, never wiped.
    s.brightness = 0;
    n = persist_encode_settings(&s, b, sizeof(b));
    CHECK(persist_decode_settings(b, n, &s2) == PERSIST_OK && s2.brightness == SETTINGS_BRIGHTNESS_MIN &&
          s2.color[0] == 0xAC00FF, "out-of-range brightness clamps, the rest kept");

    game_defaults(&s_g);
    s_g.players = 2;
    game_set_start_life(&s_g, 0, 20);
    game_set_life(&s_g, 0, -6);
    game_set_life(&s_g, 1, 999);
    game_timer_set_duration(&s_g, 3725);
    game_timer_enable(&s_g, true);
    s_g.timer.remaining_s = 100;
    s_g.timer.state = GAME_TIMER_RUNNING;
    s_g.clock_s = 123456;
    n = persist_encode_game(&s_g, b, sizeof(b));
    CHECK(n == PERSIST_GAME_SIZE && b[0] == 'G' && b[4] == 2 && b[5] == GAME_TIMER_RUNNING && b[6] == 0xFA &&
          b[7] == 0xFF, "game layout (life -6 = FA FF)");
    static game_t g2;
    game_defaults(&g2);
    CHECK(persist_decode_game(b, n, &g2) == PERSIST_OK && g2.players == 2 && g2.life[0] == -6 && g2.life[1] == 999 &&
          g2.start_life[0] == 20 && g2.timer.duration_s == 3725 && g2.timer.remaining_s == 100 &&
          g2.timer.state == GAME_TIMER_RUNNING && g2.clock_s == 123456, "game round trip");
    b[1] = 9;
    CHECK(persist_decode_game(b, n, &g2) == PERSIST_ERR_VERSION, "game version mismatch rejected");

    game_defaults(&s_g);
    s_g.players = 2;
    for (int i = 0; i < 300; i++) {
        game_advance(&s_g, 1000);
        game_change(&s_g, i & 1, (i % 3) ? 1 : -5);
    }
    n = persist_encode_hist(&s_g, b, sizeof(b));
    CHECK(n == PERSIST_HIST_MAX_SIZE && b[0] == 'H', "full history blob is %u B", (unsigned)n);
    game_defaults(&g2);
    CHECK(persist_decode_hist(b, n, &g2) == PERSIST_OK && game_hist_count(&g2) == GAME_HIST_MAX, "hist round trip");
    int same = 1;
    for (int i = 0; i < GAME_HIST_MAX; i++) {   // field by field (the struct has a padding byte)
        const game_hist_rec_t *x = game_hist_get(&g2, i), *y = game_hist_get(&s_g, i);
        same &= x->ts_s == y->ts_s && x->delta == y->delta && x->player == y->player && x->life[0] == y->life[0] &&
                x->life[1] == y->life[1];
    }
    CHECK(same, "every record identical after the round trip");
    CHECK(persist_encode_hist(&s_g, b, PERSIST_HIST_MAX_SIZE - 1) == 0, "hist: small buffer refused");
    game_hist_clear(&s_g);
    n = persist_encode_hist(&s_g, b, sizeof(b));
    CHECK(n == 10 && persist_decode_hist(b, n, &g2) == PERSIST_OK && game_hist_count(&g2) == 0, "empty history");

    // The stock wipe bug (re-notes Q3: brightness <= 19 reset game_state at boot) is not carried over: the blobs are
    // independent, and a low brightness loads with the game intact.
    settings_defaults(&s);
    s.brightness = 10;
    game_defaults(&s_g);
    game_set_life(&s_g, 0, 7);
    uint8_t sb[PERSIST_SETTINGS_SIZE], gb[PERSIST_GAME_SIZE];
    size_t sn = persist_encode_settings(&s, sb, sizeof(sb)), gn = persist_encode_game(&s_g, gb, sizeof(gb));
    settings_defaults(&s2);
    game_defaults(&g2);
    persist_decode_settings(sb, sn, &s2);
    persist_decode_game(gb, gn, &g2);
    game_boot_fixup(&g2);
    CHECK(s2.brightness == 10 && g2.life[0] == 7, "brightness 10 keeps the game (life %d)", g2.life[0]);
}

// ---------- save throttling (fake clock) ----------
static void test_savepol(void)
{
    savepol_t p;
    savepol_init(&p, 0);
    CHECK(!savepol_due(&p, 100000, false), "clean, timer stopped: never due");
    savepol_change(&p, 1000);
    CHECK(!savepol_due(&p, 2999, false), "1999 ms after a change: not yet");
    CHECK(savepol_due(&p, 3000, false), "2000 ms after: due");
    savepol_saved(&p, 3000);
    CHECK(!savepol_due(&p, 3001, false), "saved: clean");
    for (int t = 10000; t < 19000; t += 1000) {   // a change every second
        savepol_change(&p, t);
        CHECK(!savepol_due(&p, t + 999, false), "steady changes, t=%d: not due", t + 999);
    }
    savepol_change(&p, 19000);
    CHECK(savepol_due(&p, 20000, false), "10 s after the first unsaved change: due anyway");
    savepol_saved(&p, 20000);
    CHECK(!savepol_due(&p, 79999, true), "timer running, 59.999 s after a save: not due");
    CHECK(savepol_due(&p, 80000, true), "timer running, 60 s after a save: due");
    CHECK(!savepol_due(&p, 80000, false), "timer stopped: not due");
    // Wear bound: a timer running for an hour saves 60 times, not 3600 (stock: once a second).
    savepol_init(&p, 0);
    int saves = 0;
    for (int64_t t = 0; t <= 3600000; t += 200) {   // the store task polls every 200 ms
        if (savepol_due(&p, t, true)) {
            saves++;
            savepol_saved(&p, t);
        }
    }
    CHECK(saves == 60, "1 h of running timer: %d saves (want 60)", saves);
}

// ---------- auto-off idle logic ----------
static void test_autooff(void)
{
    CHECK(autooff_timeout_ms(true, 8, 0) == 480000, "8 min = 480000 ms");
    CHECK(autooff_timeout_ms(false, 8, 0) == 0, "off = never");
    CHECK(autooff_timeout_ms(true, 8, 5) == 5000, "test override 5 s");
    CHECK(autooff_timeout_ms(false, 8, 5) == 0, "the override doesn't switch it on");
    autooff_t a;
    autooff_init(&a, 0);
    CHECK(!autooff_poll(&a, 479999, 480000, false), "idle 479.999 s: not yet");
    CHECK(autooff_poll(&a, 480000, 480000, false), "idle 480 s: off");
    autooff_init(&a, 0);
    autooff_activity(&a, 300000);   // a touch
    CHECK(!autooff_poll(&a, 480000, 480000, false), "a touch at 300 s restarts the countdown");
    CHECK(autooff_poll(&a, 780000, 480000, false) && autooff_idle_ms(&a, 780000) == 480000, "off at 780 s");
    autooff_init(&a, 0);
    for (int64_t t = 0; t <= 2000000; t += 20) {   // the button task polls every 20 ms
        if (t % 10000 == 0) {
            CHECK(!autooff_poll(&a, t, 480000, true), "running timer blocks auto-off, t=%lld", (long long)t);
        } else {
            autooff_poll(&a, t, 480000, true);
        }
    }
    CHECK(!autooff_poll(&a, 2000000 + 479999, 480000, false), "timer stopped at 2000 s: full countdown again");
    CHECK(autooff_poll(&a, 2000000 + 480000, 480000, false), "... and off 480 s after it stopped");
    autooff_init(&a, 0);
    CHECK(!autooff_poll(&a, 10000000, 0, false), "disabled: never");
    CHECK(!autooff_poll(&a, 10004999, 5000, false) && autooff_poll(&a, 10005000, 5000, false),
          "enabling starts a full countdown");
}

// ---------- brightness and the stock import ----------
static void test_import(void)
{
    // Stock 30 % (duty 76/255 = 0.298) -> perceived 58 (duty 309/1023 = 0.302); 57 would be 0.290.
    CHECK(import_brightness_from_stock(30) == 58, "stock 30 -> %d (want 58)", import_brightness_from_stock(30));
    CHECK(import_brightness_from_stock(10) == import_brightness_from_stock(20), "below 20 is raised to 20");
    CHECK(import_brightness_from_stock(-1) == -1 && import_brightness_from_stock(101) == -1, "out of range: -1");
    int prev = 0;
    for (int b = 20; b <= 100; b++) {
        int p = import_brightness_from_stock(b);
        long d8 = b * 255 / 100;
        long err = labs((long)bl_gamma_duty(p) * 255 - d8 * 1023);
        long lo = p > 5 ? labs((long)bl_gamma_duty(p - 1) * 255 - d8 * 1023) : err + 1;
        long hi = p < 100 ? labs((long)bl_gamma_duty(p + 1) * 255 - d8 * 1023) : err + 1;
        CHECK(p >= prev && err <= lo && err <= hi, "stock %d -> %d: monotonic and nearest", b, p);
        prev = p;
    }
    CHECK(import_brightness_from_stock(100) == 100, "stock 100 -> 100");
    CHECK(import_color_from_stock(0x1fa8) == 0xAC00FF && import_color_from_stock(0xe017) == 0x10FF00,
          "stock colours (decode_game_state.py): #AC00FF, #10FF00");
    CHECK(import_color_from_stock(0x0000) == 0 && import_color_from_stock(0xFFFF) == 0xFFFFFF, "black, white");

    // The two real stock dumps' game_state blobs (tools/scripts/decode_game_state.py on backup\nvs\*\nvs.bin).
    static const char *const dumps[2] = {
        // pre-firstwrite (D811657D...), the latest
        "9e0400000000000000000000a81f00000000000017e0000000000000a81f00000000000017e000000000000032000000360100003601"
        "000032000000320000001e00000000000000",
        // pre-phase0 (43A970F5...): history counter 10, 2 records
        "aa0400000a00000002000000a81f00000000000017e0000000000000a81f00000000000017e000000000000032000000360100003601"
        "000032000000320000001e00000000000000",
    };
    for (int k = 0; k < 2; k++) {
        uint8_t gs[IMPORT_STOCK_SIZE];
        for (int i = 0; i < IMPORT_STOCK_SIZE; i++) {
            unsigned v;
            sscanf(dumps[k] + 2 * i, "%2x", &v);
            gs[i] = (uint8_t)v;
        }
        settings_t s;
        import_report_t rep;
        CHECK(import_stock(gs, sizeof(gs), &s, &s_g, &rep) == 0 && rep.checksum_ok, "dump %d: checksum ok", k);
        CHECK(s.brightness == 58 && !s.show_battery && s.autooff_enabled && s.autooff_min == 8 &&
              s.color[0] == 0xAC00FF && s.color[1] == 0x10FF00, "dump %d: settings", k);
        CHECK(s_g.players == 1 && s_g.life[0] == 0 && s_g.life[1] == 0 && s_g.start_life[0] == 0 &&
              s_g.start_life[1] == 0 && s_g.timer.state == GAME_TIMER_OFF && s_g.timer.duration_s == 310 &&
              s_g.timer.remaining_s == 310 && s_g.clock_s == 0 && game_hist_count(&s_g) == 0, "dump %d: game", k);
        CHECK(rep.defaulted == 0 && rep.clamped == 0 && rep.stock_brightness == 30, "dump %d: nothing defaulted", k);
        gs[10] ^= 1;   // breaks the stock checksum
        import_stock(gs, sizeof(gs), &s, &s_g, &rep);
        CHECK(!rep.checksum_ok && s.brightness == 60 && s.color[0] == 0, "dump %d: bad checksum -> defaults", k);
    }
    // Out-of-range stock fields take our defaults; brightness 15 is raised to 20.
    uint8_t gs[IMPORT_STOCK_SIZE] = { 0 };
    gs[32] = 0x10;   // life P1 = 0x2710 = 10000: out of range
    gs[33] = 0x27;
    gs[52] = 0x36;   // duration 310
    gs[53] = 0x01;
    gs[48] = 0xFF;   // remaining 0xFFFF > duration
    gs[49] = 0xFF;
    gs[64] = 15;
    gs[66] = 1;      // running -> paused
    gs[67] = 7;      // not 0/1
    gs[68] = 1;      // 2P
    uint32_t sum = 0;
    for (int i = 4; i < IMPORT_STOCK_SIZE; i++) {
        sum += gs[i];
    }
    gs[0] = (uint8_t)sum;
    gs[1] = (uint8_t)(sum >> 8);
    settings_t s;
    import_report_t rep;
    import_stock(gs, sizeof(gs), &s, &s_g, &rep);
    CHECK(rep.checksum_ok && s_g.life[0] == 0 && s_g.timer.remaining_s == 310 && s_g.timer.state ==
          GAME_TIMER_PAUSED && !s.show_battery && s_g.players == 2 && rep.defaulted == 3 && rep.clamped == 1 &&
          s.brightness == import_brightness_from_stock(20), "out-of-range fields: %d defaulted, %d clamped",
          rep.defaulted, rep.clamped);
    CHECK(import_stock(gs, 71, &s, &s_g, &rep) == -1, "wrong size refused");
}

void test_phase2b_all(void)
{
    test_underline();
    test_zones();
    test_swipe();
    test_radial();
    test_clamp_reset();
    test_history();
    test_timer();
    test_settings();
    test_blobs();
    test_savepol();
    test_autooff();
    test_import();
}

// ---------- tool modes ----------
static int write_file(const char *path, const uint8_t *p, size_t n)
{
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(p, 1, n, f) != n) {
        if (f) {
            fclose(f);
        }
        printf("cannot write %s\n", path);
        return -1;
    }
    fclose(f);
    return 0;
}

static size_t read_file(const char *path, uint8_t *p, size_t cap)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return 0;
    }
    size_t n = fread(p, 1, cap, f);
    fclose(f);
    return n;
}

static const char *timer_name(int st)
{
    return st == GAME_TIMER_RUNNING ? "running" : st == GAME_TIMER_PAUSED ? "paused" : "off";
}

static void print_settings(const settings_t *s)
{
    printf("\"settings\":{\"brightness\":%d,\"show_battery\":%s,\"autooff_enabled\":%s,\"autooff_min\":%d,"
           "\"color\":[\"%06lX\",\"%06lX\"]}", s->brightness, s->show_battery ? "true" : "false",
           s->autooff_enabled ? "true" : "false", s->autooff_min, (unsigned long)s->color[0],
           (unsigned long)s->color[1]);
}

static void print_game(const game_t *g)
{
    printf("\"game\":{\"players\":%d,\"life\":[%d,%d],\"start\":[%d,%d],\"timer\":{\"state\":\"%s\",\"duration_s\":%lu,"
           "\"remaining_s\":%lu},\"clock_s\":%lu,\"hist_count\":%d}", g->players, g->life[0], g->life[1],
           g->start_life[0], g->start_life[1], timer_name(g->timer.state), (unsigned long)g->timer.duration_s,
           (unsigned long)g->timer.remaining_s, (unsigned long)g->clock_s, game_hist_count(g));
}

// --import-stock GS OUTDIR: map a stock game_state blob, write OUTDIR/settings.bin and OUTDIR/game.bin (no history
// blob), print one JSON line. Exit 0, or 2 on a bad file.
int phase2b_import_stock(const char *gs_path, const char *outdir)
{
    uint8_t gs[IMPORT_STOCK_SIZE + 1];
    size_t n = read_file(gs_path, gs, sizeof(gs));
    settings_t s;
    import_report_t rep;
    if (import_stock(gs, n, &s, &s_g, &rep) != 0) {
        printf("import-stock: %s must be exactly %d bytes (got %u)\n", gs_path, IMPORT_STOCK_SIZE, (unsigned)n);
        return 2;
    }
    uint8_t sb[PERSIST_SETTINGS_SIZE], gb[PERSIST_GAME_SIZE];
    size_t sn = persist_encode_settings(&s, sb, sizeof(sb)), gn = persist_encode_game(&s_g, gb, sizeof(gb));
    char path[1024];
    snprintf(path, sizeof(path), "%s/settings.bin", outdir);
    if (sn != PERSIST_SETTINGS_SIZE || write_file(path, sb, sn)) {
        return 2;
    }
    snprintf(path, sizeof(path), "%s/game.bin", outdir);
    if (gn != PERSIST_GAME_SIZE || write_file(path, gb, gn)) {
        return 2;
    }
    printf("{\"checksum_ok\":%s,\"stock_brightness\":%d,\"defaulted\":%d,\"clamped\":%d,", rep.checksum_ok ? "true" :
           "false", rep.stock_brightness, rep.defaulted, rep.clamped);
    print_settings(&s);
    printf(",");
    print_game(&s_g);
    printf("}\n");
    return 0;
}

// --blob-decode settings|game|hist FILE: decode with the firmware's persist.c, print one JSON line. Exit 0, 1 if
// the blob is rejected, 2 on a bad argument.
int phase2b_blob_decode(const char *kind, const char *path)
{
    static uint8_t b[PERSIST_HIST_MAX_SIZE + 1];
    size_t n = read_file(path, b, sizeof(b));
    persist_err_t e;
    game_defaults(&s_g);
    if (strcmp(kind, "settings") == 0) {
        settings_t s;
        settings_defaults(&s);
        e = persist_decode_settings(b, n, &s);
        if (e == PERSIST_OK) {
            printf("{\"blob\":\"settings\",\"bytes\":%u,", (unsigned)n);
            print_settings(&s);
            printf("}\n");
        }
    } else if (strcmp(kind, "game") == 0) {
        e = persist_decode_game(b, n, &s_g);
        if (e == PERSIST_OK) {
            printf("{\"blob\":\"game\",\"bytes\":%u,", (unsigned)n);
            print_game(&s_g);
            printf("}\n");
        }
    } else if (strcmp(kind, "hist") == 0) {
        e = persist_decode_hist(b, n, &s_g);
        if (e == PERSIST_OK) {
            printf("{\"blob\":\"hist\",\"bytes\":%u,\"count\":%d}\n", (unsigned)n, game_hist_count(&s_g));
        }
    } else if (strcmp(kind, "qol") == 0) {   // Phase 5.3
        settings_t s;
        settings_defaults(&s);
        e = persist_decode_qol(b, n, &s);
        if (e == PERSIST_OK) {
            printf("{\"blob\":\"qol\",\"bytes\":%u,\"battery_pct\":%s%s}\n", (unsigned)n, s.battery_pct ? "true" : "false",
                   s.autodim ? "" : ",\"autodim_off\":true");   // Phase 5.4: bit 1, named only when set
        }
    } else {
        printf("blob-decode: kind must be settings, game, hist or qol\n");
        return 2;
    }
    if (e != PERSIST_OK) {
        printf("{\"blob\":\"%s\",\"bytes\":%u,\"error\":\"%s\"}\n", kind, (unsigned)n, persist_err_name(e));
        return 1;
    }
    return 0;
}

// --brightness-table: the stock -> perceived mapping, for docs/PHASE2B-BUILD.md.
int phase2b_brightness_table(void)
{
    for (int b = 0; b <= 100; b++) {
        int p = import_brightness_from_stock(b);
        printf("%d %d %d %u\n", b, p, b * 255 / 100, p > 0 ? bl_gamma_duty(p) : 0);
    }
    return 0;
}
