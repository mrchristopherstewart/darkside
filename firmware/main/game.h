// Life counter game logic. PURE C (no IDF, no LVGL), host-tested. Stock behaviour per docs/firmware-re-notes.md
// Q4/Q5; the owner's goal 1 (the 6/9 underline) per PLAN D5. The UI only calls these functions and draws the result,
// so a later restyle (Phase 3) needs no change here.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GAME_LIFE_MIN     (-999)
#define GAME_LIFE_MAX     999
#define GAME_HIST_MAX     250       // stock keeps at most 250 records (re-notes Q5)
#define GAME_TIMER_MAX_S  359999u   // 99:59:59, the stock hh/mm/ss entry limit
#define GAME_TIMER_DEFAULT_S 310u   // stock default (5:10)
#define GAME_SCREEN_MID   120       // tap zones split at 120 (stock: x <= 119 is P1, y <= 119 is the top half)

typedef enum { GAME_TIMER_OFF = 0, GAME_TIMER_PAUSED = 1, GAME_TIMER_RUNNING = 2 } game_timer_state_t;

typedef struct {
    uint32_t ts_s;      // game clock (seconds since the game started) when the change was made
    int16_t delta;      // the change actually applied (after clamping)
    uint8_t player;     // 0 = P1, 1 = P2
    uint8_t cont;       // Phase 5: 1 = continues the previous record's burst (RAM only: never saved, loads as 0)
    int16_t life[2];    // both totals after the change
} game_hist_rec_t;

// Phase 5 (docs/PHASE5-PLAN.md batch 5.1): a burst is consecutive records for one player, each less than
// GAME_BURST_MS after the previous change: what the counter's delta chip showed (CL_CHIP_MS). Undo removes the newest
// burst; History shows one row per burst. The marks live in RAM only, so after a restart each record is its own burst.
#define GAME_BURST_MS 1200u

typedef struct {
    uint8_t players;            // 1 or 2
    int16_t life[2];
    int16_t start_life[2];      // the value a reset goes back to (set by Set Life)
    uint32_t clock_s;           // seconds since the game started (history timestamps)
    uint32_t clock_ms;          // sub-second remainder of clock_s
    struct {
        uint8_t state;          // game_timer_state_t
        uint32_t duration_s;    // 0..GAME_TIMER_MAX_S
        uint32_t remaining_s;   // 0..duration_s; counts down while running
        uint32_t ms;            // sub-second remainder while running
    } timer;
    uint16_t hist_count;        // records held, 0..GAME_HIST_MAX
    uint16_t hist_head;         // index of the oldest record in hist[]
    game_hist_rec_t hist[GAME_HIST_MAX];
    struct {                    // the last change, for the "+1/-5" popup
        uint32_t seq;           // increments on every change; 0 = none yet
        uint8_t player;
        int16_t delta;
    } last;
    // Phase 5 (RAM only; persist.c encodes field by field, so no blob changes): the clock of the change being made
    // (game_set_now_ms) and of the previous one, for the burst marks.
    uint32_t now_ms, prev_change_ms;
    bool prev_valid;            // false: the next change starts a new burst (after a load, reset, undo or set)
} game_t;

// Defaults: 1P, life 0, start life 0, timer off at 310 s, no history. (Stock creates its struct with the same
// values: current life 0 and reset copies 0; re-notes Q5 "Defaults".)
void game_defaults(game_t *g);

// Owner goal 1 (PLAN D5): underline a life total that is exactly 6, 9, -6 or -9. Nothing else (66, 99, 16, 19 ...).
bool game_life_underlined(int life);

// Tap zones. 1P: the whole screen is P1. 2P: x < 120 is P1, x >= 120 is P2. y < 120 is +1 (top), y >= 120 is -1.
typedef struct {
    int player;   // 0 or 1
    int sign;     // +1 or -1
} game_zone_t;
game_zone_t game_zone(int players, int x, int y);

// Apply delta to a player's life, clamped to -999..999. If the total changes, a history record is added (the oldest
// is dropped when 250 are held) and the popup's last change is set. Returns true if the total changed.
bool game_change(game_t *g, int player, int delta);

// Tap at x, y: +1 or -1 by zone. Swipe up/down: +5/-5 for the zone the swipe STARTED in (x0, y0; only x0 matters).
bool game_tap(game_t *g, int x, int y);
bool game_swipe(game_t *g, bool up, int x0, int y0);

// Set a player's current life directly (clamped; no history). Used by tests and devcmd setup.
void game_set_life(game_t *g, int player, int life);
// Set Life: the player's start value and current value both become life (clamped; no history).
void game_set_start_life(game_t *g, int player, int life);

// Reset: lives back to their start values, history cleared, game clock 0, timer back to its duration (paused,
// unless it is off). Toggle: a reset, then 1P <-> 2P (the stock radial menu's top-right quadrant).
void game_reset(game_t *g);
void game_toggle_players(game_t *g);

// Timer (stock: tap the timer to run/pause, long-press to reset; the Timer screen sets it on/off and the duration).
void game_timer_enable(game_t *g, bool on);              // on: paused at the full duration; off: stopped
void game_timer_set_duration(game_t *g, uint32_t secs);  // clamped; remaining = duration; a running timer pauses
bool game_timer_toggle(game_t *g);                       // run <-> pause; only when on and remaining > 0
void game_timer_reset(game_t *g);                        // paused, remaining = duration (no-op when off)
bool game_timer_running(const game_t *g);
// The Timer screen's minute steppers (docs/UX-SPEC.md 10.4 and the gate ruling of 2026-10-24 17:20:29) may change
// the duration only when the timer is OFF or READY (paused at its full duration): never a part-used or running one.
bool game_timer_steppable(const game_t *g);
// One step of `minutes` (+-1, +-5): the duration moves by whole minutes (its seconds kept), clamped to
// 1 min .. GAME_TIMER_MAX_S; remaining = duration; a step in OFF turns the timer on (READY). False (nothing changed)
// when not steppable.
bool game_timer_step(game_t *g, int minutes);

// Advance the game clock and a running timer by delta_ms. Returns GAME_ADV_* flags. A timer that reaches 0 pauses
// there (stock kept "running" at 0, which blocked auto-off for good; see docs/PHASE2B-BUILD.md).
#define GAME_ADV_TIMER     1u   // timer remaining changed
#define GAME_ADV_TIMER_END 2u   // timer reached 0 and paused
unsigned game_advance(game_t *g, uint32_t delta_ms);

// At boot (stock parity): a running timer becomes paused; a timer at 0 goes back to its full duration.
void game_boot_fixup(game_t *g);

// Clamp every field into range (used after loading). Never wipes a valid game.
void game_validate(game_t *g);

// History, oldest first: i = 0 .. game_hist_count() - 1. Returns NULL out of range.
int game_hist_count(const game_t *g);
const game_hist_rec_t *game_hist_get(const game_t *g, int i);
void game_hist_clear(game_t *g);
// Append a record as it was (used when loading saved history); drops the oldest when full.
void game_hist_push(game_t *g, const game_hist_rec_t *r);

// Phase 5: bursts, undo and the History rows.
// The clock (ms, any monotonic source: the UI passes lv_tick_get()) of the change about to be made.
void game_set_now_ms(game_t *g, uint32_t now_ms);
// Undo is offered only while the newest record's totals equal the current lives (so never across a Set Life or a
// direct set, and the same after a reboot).
bool game_undo_available(const game_t *g);
// The newest burst: its player and the sum of its deltas. Returns its record count (0: no history).
int game_burst_newest(const game_t *g, int *player, int *sum);
// Undo the newest burst: that player's life goes back to its value before the burst, the burst's records leave the
// history, no record is added and last.seq is unchanged; the next change starts a new burst. False if not available.
bool game_undo(game_t *g);
// History rows, one per burst, newest first: row 0 .. game_hist_rows() - 1. A row has the burst's player, the sum
// of its deltas, the totals after it and the game clock of its last change. False out of range.
typedef struct {
    uint8_t player;
    int sum;
    int16_t life[2];
    uint32_t ts_s;
    int records;
} game_hist_row_t;
int game_hist_rows(const game_t *g);
bool game_hist_row(const game_t *g, int row, game_hist_row_t *out);

// Text helpers: "+1", "-5", "0"; and "m:ss" below an hour, else "h:mm:ss". Return the length written.
int game_format_delta(int delta, char *buf, size_t len);
int game_format_hms(uint32_t secs, char *buf, size_t len);
