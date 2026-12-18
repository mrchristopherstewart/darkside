// When to write NVS (flash wear, PLAN D3 "Flash wear"). PURE C, host-tested with a fake clock.
// Stock wrote NVS on every change and every second while its timer ran (re-notes Q5). Here:
//   - a change is saved SAVEPOL_DEBOUNCE_MS after the last change, or at most SAVEPOL_MAX_DELAY_MS after the
//     first unsaved one (so steady tapping still saves);
//   - while the game timer runs (ticks are not changes), the game is saved every SAVEPOL_TIMER_PERIOD_MS;
//   - store_flush() saves at once before any power-off, soft-off or dl (power_save_now()).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define SAVEPOL_DEBOUNCE_MS      2000
#define SAVEPOL_MAX_DELAY_MS     10000
#define SAVEPOL_TIMER_PERIOD_MS  60000

typedef struct {
    bool dirty;
    int64_t first_change_ms;   // first unsaved change
    int64_t last_change_ms;
    int64_t last_save_ms;
} savepol_t;

void savepol_init(savepol_t *p, int64_t now_ms);
void savepol_change(savepol_t *p, int64_t now_ms);
// True when a save should run now. timer_running: the game timer is counting down.
bool savepol_due(const savepol_t *p, int64_t now_ms, bool timer_running);
void savepol_saved(savepol_t *p, int64_t now_ms);
