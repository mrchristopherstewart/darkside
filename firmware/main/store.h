// NVS persistence of the settings and the game: namespace "puck", keys "settings", "game", "hist" (persist.h has
// the formats). Saves follow savepol.h (a 2 s debounce, at most 10 s; a running timer every 60 s), and
// store_flush() saves at once before any off path (power.c power_save_now()).
// The model (app.c's settings_t and game_t) is guarded by the LVGL port lock; store.c takes it only to encode the
// blobs, and never holds it while writing flash. Lock order: LVGL lock, then the store's write lock.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "game.h"
#include "settings.h"

// Boot, before LVGL starts (single-threaded): open the namespace and load each blob into *s and *g. A missing or
// rejected blob (wrong version, CRC, size) leaves that part at its defaults, and the reason is logged.
void store_load(settings_t *s, game_t *g);

// Start the save task. After store_load().
void store_start(void);

// Call (under the LVGL lock) after any change to the settings or game. Starts the debounce.
void store_note_change(void);

// Save everything that differs from what NVS holds, now. Safe from any task (it takes the LVGL lock itself; the
// lock is recursive). Every lock wait is bounded (500 ms each): a lock not taken means nothing is saved and -1 is
// returned, so a caller on an off path always goes on. Returns the number of keys written, 0 if nothing differed,
// -1 on an NVS error, a lock timeout, or before store_load().
int store_flush(void);

// One JSON object (no newline) with the load results and save counters, for devcmd: {"load":{...},"saves":N,...}.
// STORE_JSON_MAX: the longest reply can need, so a caller's buffer never truncates it (test_phase5_3.c holds this up).
#define STORE_JSON_MAX 320
void store_json(char *buf, size_t len);
