// Phase 5 batch 5.2 host tests (docs/PHASE5-PLAN.md rev 3.1, batch 5.2 "Tests"): the timer-end alert's flash
// phase (alert.c, UX-SPEC 10.10), the one-shot end flag the end sequence rides on (app.c's bump would loop a
// re-flash if it refired), and the boot fixup that leaves nothing pending after a reboot. The pending rule
// itself (the swallowed touch, the Timer actions) is UI state: the simulator covers it (sim_p52.inc).
// Each check also prints "P52 PASS|FAIL <text>" so tools\test_phase5_2.ps1 can require the named ones and its
// mutations can find their failures.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "alert.h"
#include "game.h"

extern int host_check(int cond, const char *file, int line, const char *fmt, ...);
#define CHECK(cond, ...) do { int ok_ = (cond) ? 1 : 0; host_check(ok_, __FILE__, __LINE__, __VA_ARGS__); \
                              printf("P52 %s ", ok_ ? "PASS" : "FAIL"); printf(__VA_ARGS__); printf("\n"); } while (0)

static game_t s_g;

static void test_alert_consts(void)
{
    CHECK(ALERT_FLASH_MS == 450u && ALERT_FLASHES == 3u && ALERT_TOTAL_MS == 2700u,
          "phase: 3 x (450 + 450) ms = %u (got %u x %u)", (unsigned)ALERT_TOTAL_MS, (unsigned)ALERT_FLASH_MS,
          (unsigned)ALERT_FLASHES);
}

static void test_alert_flash_phase(void)
{
    static const uint32_t on[] = { 0, 449, 900, 1349, 1800, 2249 };
    static const uint32_t off[] = { 450, 899, 1350, 1799, 2250, 2699, 2700, 60000 };
    int ok_on = 1, ok_off = 1;
    for (size_t i = 0; i < sizeof(on) / sizeof(on[0]); i++) {
        ok_on &= alert_flash_on(on[i]);
    }
    for (size_t i = 0; i < sizeof(off) / sizeof(off[0]); i++) {
        ok_off &= !alert_flash_on(off[i]);
    }
    CHECK(ok_on, "phase: the ring is on at 0, 449, 900, 1,349, 1,800, 2,249 (three 450 ms ons)");
    CHECK(ok_off, "phase: off at 450, 899, 1,350, 1,799, 2,250, 2,699, and from 2,700 on");
}

static void test_end_once(void)
{
    game_defaults(&s_g);
    game_timer_enable(&s_g, true);
    game_timer_toggle(&s_g);
    unsigned f = game_advance(&s_g, 400000);
    bool once = (f & GAME_ADV_TIMER_END) && s_g.timer.remaining_s == 0 && s_g.timer.state == GAME_TIMER_PAUSED;
    f = game_advance(&s_g, 5000) | game_advance(&s_g, 100000);   // it sits at 0: no second END
    CHECK(once && !(f & GAME_ADV_TIMER_END), "end: GAME_ADV_TIMER_END fires once, not again while it sits at 0");
}

static void test_boot_fixup(void)
{
    game_defaults(&s_g);
    game_timer_enable(&s_g, true);
    game_timer_toggle(&s_g);
    game_advance(&s_g, 400000);   // ends: PAUSED at 0, the alert's pending moment
    game_boot_fixup(&s_g);        // the reboot path: RUNNING -> PAUSED, 0 refilled
    CHECK(s_g.timer.state == GAME_TIMER_PAUSED && s_g.timer.remaining_s == s_g.timer.duration_s &&
          s_g.timer.remaining_s > 0,
          "boot: a fixup refills the ended timer, so nothing is pending after a reboot (UX-SPEC 10.10)");
}

void test_phase5_2_all(void)
{
    test_alert_consts();
    test_alert_flash_phase();
    test_end_once();
    test_boot_fixup();
}
