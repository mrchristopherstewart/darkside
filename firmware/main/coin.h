// The coin flip's result (docs/PHASE5-PLAN.md batch 5.1; UX-SPEC 10.10). PURE C (no IDF, no LVGL), host-tested.
// The random number comes from the caller (the UI passes esp_random()), so the mapping is testable on its own.
#pragma once
#include <stdint.h>

typedef enum { COIN_HEADS, COIN_TAILS, COIN_P1, COIN_P2 } coin_result_t;

// 1P: HEADS or TAILS; 2P: P1 or P2 (who goes first). The lowest bit of r decides: exactly 50/50 over any run of
// consecutive values (0 .. 9,999 included).
coin_result_t coin_pick(uint32_t r, int players);
// The same with the random source injected (the UI: esp_random; the host test: a fake).
coin_result_t coin_flip(uint32_t (*rnd)(void), int players);
// Release plan R1.2: one flip's random word. With the radio off, esp_random() is pseudo-random only (esp_random.h),
// so the tap's time in microseconds (human timing jitter) and the previous flip's state are mixed in with it through
// the splitmix64 finalizer; *state carries over between flips (RAM). The result feeds coin_pick.
uint32_t coin_mix(uint64_t *state, uint32_t hw, uint64_t t_us);
// "heads", "tails", "p1", "p2" (devcmd's names).
const char *coin_name(coin_result_t c);
