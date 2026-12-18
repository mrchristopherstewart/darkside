// G1 (Dwight, Phase 2b gate): store_flush() must return within bounded lock waits, so every off path that flushes
// first goes on. store.c is compiled here against stub IDF headers (test/host/stubs); the stubs below decide whether
// each lock take succeeds and record the wait each one asked for. That the off paths ignore the result and go on is
// checked on the real binaries by tools\test_phase2b.ps1 (no branch between the store_flush call and the next step).
#include <setjmp.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_lvgl_port.h"
#include "esp_timer.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "persist.h"
#include "store.h"

#pragma GCC diagnostic ignored "-Wunused-parameter"   // the stubs take the IDF signatures

extern int host_check(int cond, const char *file, int line, const char *fmt, ...);
#define CHECK(cond, ...) host_check((cond) ? 1 : 0, __FILE__, __LINE__, __VA_ARGS__)

// ---------- stubs ----------
static bool s_lvgl_ok = true, s_sem_ok = true;
static int s_lvgl_depth, s_sem_held, s_sets, s_commits, s_set_err;
static uint32_t s_lvgl_wait, s_sem_wait;
static int64_t s_now_us;

static int s_lvgl_ok_calls = -1;   // >= 0: that many more lock takes succeed, then they time out (G-F)
// Batch 5.6 rev 3.2 (test_power.c T10): the next n takes fail (whatever s_lvgl_ok says), and every take's timeout is
// logged in order while the log is on.
static int s_lvgl_fail_next;
static uint32_t s_lvgl_wait_log[16];
static int s_lvgl_wait_n = -1;   // -1: not logging
bool lvgl_port_lock(uint32_t timeout_ms)
{
    s_lvgl_wait = timeout_ms;
    if (s_lvgl_wait_n >= 0 && s_lvgl_wait_n < 16) {
        s_lvgl_wait_log[s_lvgl_wait_n++] = timeout_ms;
    }
    if (s_lvgl_fail_next > 0) {
        s_lvgl_fail_next--;
        return false;
    }
    if (s_lvgl_ok_calls >= 0 && s_lvgl_ok_calls-- == 0) {
        s_lvgl_ok_calls = 0;
        return false;
    }
    if (!s_lvgl_ok) {
        return false;   // as xSemaphoreTakeRecursive timing out
    }
    s_lvgl_depth++;
    return true;
}
void lvgl_port_unlock(void) { s_lvgl_depth--; }
int64_t esp_timer_get_time(void) { return s_now_us; }
void host_set_now_us(int64_t us) { s_now_us = us; }   // the clock, for test_power.c
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *buf) { buf->taken = 0; return buf; }
BaseType_t xSemaphoreTake(SemaphoreHandle_t h, TickType_t ticks)
{
    s_sem_wait = ticks;
    if (!s_sem_ok) {
        return pdFALSE;
    }
    h->taken++;
    s_sem_held++;
    return pdTRUE;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t h) { h->taken--; s_sem_held--; return pdTRUE; }
// The store task itself (carry-forward 27): xTaskCreate keeps its function, and run_store_task() runs that real loop
// for a number of polls. vTaskDelay advances the clock by the delay and, between polls, asks lock_held_at() whether
// a screendump is holding the LVGL lock at that moment; after the last poll it jumps back out of the loop.
static TaskFunction_t s_store_task;
static jmp_buf s_task_jmp;
static int s_polls_left = -1;   // -1: not running the task
static bool (*s_lock_held_at)(int64_t ms);
BaseType_t xTaskCreate(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, int prio, void *handle)
{
    if (strcmp(name, "store") == 0) {
        s_store_task = fn;
    }
    return pdPASS;
}
void vTaskDelay(TickType_t ticks)
{
    if (s_polls_left < 0) {
        return;
    }
    if (s_polls_left == 0) {
        longjmp(s_task_jmp, 1);   // the loop holds no lock here (the delay is at the top of each pass)
    }
    s_polls_left--;
    s_now_us += (int64_t)ticks * 1000;
    s_lvgl_ok = !(s_lock_held_at && s_lock_held_at(s_now_us / 1000));
}
static void run_store_task(int polls)
{
    s_polls_left = polls;
    if (setjmp(s_task_jmp) == 0) {
        s_store_task(NULL);
    }
    s_polls_left = -1;
    s_lvgl_ok = true;
}
// Phase 5.3 (test_phase5_3.c): the same runner for another task's real loop, and the way out of it.
void host_run_task(TaskFunction_t fn, int polls)
{
    s_polls_left = polls;
    if (setjmp(s_task_jmp) == 0) {
        fn(NULL);
    }
    s_polls_left = -1;
    s_lvgl_ok = true;
}
void host_task_exit(void)
{
    longjmp(s_task_jmp, 1);
}
// What NVS holds for "qol", and the last blob written to it (Phase 5.3); the other keys read as not found.
static uint8_t s_nvs_qol[16];
static size_t s_nvs_qol_len;
static int s_qol_sets;
esp_err_t nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *h) { *h = 1; return ESP_OK; }
// R2: while s_r2_nvs is on, all four keys ("qol" too) are held in s_r2_blob, read as the real NVS reads them
// (a blob larger than the caller's buffer is ESP_ERR_NVS_INVALID_LENGTH), and writes to them are kept.
static bool s_r2_nvs;
static const char *const s_r2_keys[4] = { "settings", "game", "hist", "qol" };
static uint8_t s_r2_blob[4][PERSIST_HIST_MAX_SIZE + 16];
static size_t s_r2_len[4];
static int s_r2_sets[4];
static int r2_key(const char *key)
{
    for (int k = 0; s_r2_nvs && k < 4; k++) {
        if (strcmp(key, s_r2_keys[k]) == 0) {
            return k;
        }
    }
    return -1;
}
esp_err_t nvs_get_blob(nvs_handle_t h, const char *key, void *out, size_t *len)
{
    int k = r2_key(key);
    if (k >= 0) {
        if (s_r2_len[k] == 0) {
            return ESP_ERR_NVS_NOT_FOUND;
        }
        if (s_r2_len[k] > *len) {
            return ESP_ERR_NVS_INVALID_LENGTH;
        }
        memcpy(out, s_r2_blob[k], s_r2_len[k]);
        *len = s_r2_len[k];
        return ESP_OK;
    }
    if (strcmp(key, "qol") == 0 && s_nvs_qol_len > 0) {
        memcpy(out, s_nvs_qol, s_nvs_qol_len);
        *len = s_nvs_qol_len;
        return ESP_OK;
    }
    return ESP_ERR_NVS_NOT_FOUND;
}
esp_err_t nvs_set_blob(nvs_handle_t h, const char *key, const void *value, size_t len)
{
    if (s_set_err) {
        return ESP_FAIL;
    }
    s_sets++;
    int k = r2_key(key);
    if (k >= 0 && len <= sizeof(s_r2_blob[0])) {
        memcpy(s_r2_blob[k], value, len);
        s_r2_len[k] = len;
        s_r2_sets[k]++;
    }
    if (k < 0 && strcmp(key, "qol") == 0 && len <= sizeof(s_nvs_qol)) {
        memcpy(s_nvs_qol, value, len);
        s_nvs_qol_len = len;
        s_qol_sets++;
    }
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t h) { s_commits++; return ESP_OK; }
const char *esp_err_to_name(esp_err_t e) { return e == ESP_OK ? "ESP_OK" : "ESP_FAIL"; }

// ---------- tests ----------
static settings_t s_set;
static game_t s_game;

static bool json_has(const char *needle)
{
    char buf[512];
    store_json(buf, sizeof(buf));
    return strstr(buf, needle) != NULL;
}

static unsigned long json_u(const char *key)
{
    char buf[512], pat[40];
    store_json(buf, sizeof(buf));
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    const char *p = strstr(buf, pat);
    return p ? strtoul(p + strlen(pat), NULL, 10) : 999999;
}

// A screendump holds the LVGL lock for about 1.5 s (Phase 2b, carry-forward 27). Dumps here: 1.5 s every 3 s.
static int64_t s_dump_t0;
static bool dump_holds_lock(int64_t ms)
{
    return ms >= s_dump_t0 && (ms - s_dump_t0) % 3000 < 1500;
}

// Carry-forward 27: the save task takes the LVGL lock (and counts a timeout) only on passes where a save is due.
static void test_store_lock_noise(void)
{
    store_start();
    CHECK(s_store_task != NULL, "store_start creates the store task");
    unsigned long t0 = json_u("lock_timeouts"), saves0 = json_u("saves");
    CHECK(json_has("\"dirty\":false"), "nothing dirty before the dumps");
    // 20 dumps with nothing dirty and the timer off: 60 s of 200 ms polls = 300 passes, 150 of them during a dump.
    s_dump_t0 = s_now_us / 1000 + 100;
    s_lock_held_at = dump_holds_lock;
    run_store_task(300);
    CHECK(json_u("lock_timeouts") == t0 && json_u("saves") == saves0,
          "20 dumps (1.5 s each) with nothing dirty: lock_timeouts %lu -> %lu (want unchanged), saves %lu -> %lu",
          t0, json_u("lock_timeouts"), saves0, json_u("saves"));
    // A change made just before a dump: its save falls due 2 s later, inside the dump (1..2.5 s), so those due
    // passes (2.0, 2.2, 2.4 s) time out and are counted, and the save happens on the first pass after the dump.
    s_dump_t0 = s_now_us / 1000 + 1000;
    s_set.brightness = 33;
    store_note_change();
    unsigned long before = json_u("lock_timeouts");
    run_store_task(15);
    CHECK(json_u("lock_timeouts") == before + 3 && json_u("saves") == saves0 + 1 && json_has("\"dirty\":false"),
          "a change due during a dump: 3 due passes counted (%lu), then saved after it (saves %lu)",
          json_u("lock_timeouts") - before, json_u("saves") - saves0);
    // A forced flush while a dump holds the lock still times out and is counted (a real flush failure).
    s_set.brightness = 34;
    before = json_u("lock_timeouts");
    s_lvgl_ok = false;
    CHECK(store_flush() == -1 && json_u("lock_timeouts") == before + 1, "a forced flush during a dump: -1, counted");
    s_lvgl_ok = true;
    CHECK(store_flush() == 1, "then saved");
    // A running timer's 60 s save while a dump holds the lock: due, so counted; nothing due otherwise.
    s_game.timer.state = GAME_TIMER_RUNNING;
    s_lock_held_at = NULL;
    run_store_task(299);  // 59.8 s since the last save: not due yet
    CHECK(json_u("lock_timeouts") == before + 1, "running timer, 59.8 s: no lock taken, nothing counted");
    s_dump_t0 = s_now_us / 1000;   // the next pass (60 s) falls in a dump
    s_lock_held_at = dump_holds_lock;
    run_store_task(1);
    CHECK(json_u("lock_timeouts") == before + 2, "running timer, 60 s, during a dump: the due pass is counted (%lu)",
          json_u("lock_timeouts"));
    s_lock_held_at = NULL;
    s_game.timer.state = GAME_TIMER_OFF;
    store_flush();
}


void test_store_all(void)
{
    store_load(&s_set, &s_game);
    CHECK(json_has("\"settings\":\"missing\"") && s_set.brightness == 60 && s_game.players == 1,
          "load with empty NVS: defaults, \"missing\"");

    int r = store_flush();
    CHECK(r == 3 && s_sets == 3 && s_commits == 1, "flush: 3 keys written (%d)", r);
    CHECK(s_lvgl_wait == 500 && s_sem_wait == 500, "flush waits are bounded: LVGL lock %u ms, write lock %u ticks",
          (unsigned)s_lvgl_wait, (unsigned)s_sem_wait);
    CHECK(s_lvgl_depth == 0 && s_sem_held == 0, "locks balanced after a good flush");
    CHECK(store_flush() == 0 && s_sets == 3, "nothing changed: 0 keys");

    // The LVGL lock is never given (held elsewhere): flush returns -1 at once, writes nothing, holds nothing.
    s_set.brightness = 70;
    s_lvgl_ok = false;
    s_sets = 0;
    r = store_flush();
    CHECK(r == -1 && s_sets == 0 && s_lvgl_depth == 0 && s_sem_held == 0 && s_lvgl_wait == 500,
          "LVGL lock timeout: -1, nothing written, no lock held (%d)", r);
    CHECK(json_has("\"lock_timeouts\":1"), "the timeout is counted");

    // The write lock is never given: -1, and the LVGL lock taken first is released again.
    s_lvgl_ok = true;
    s_sem_ok = false;
    r = store_flush();
    CHECK(r == -1 && s_sets == 0 && s_lvgl_depth == 0 && s_sem_held == 0 && s_sem_wait == 500,
          "write lock timeout: -1, nothing written, LVGL lock released (%d)", r);
    CHECK(json_has("\"lock_timeouts\":2"), "both timeouts counted");

    // An off path's sequence, as power_off_release() runs it: flush (times out), then the next step still runs.
    s_lvgl_ok = false;
    int steps = 0;
    store_flush();
    steps++;   // stands for gpio_hold_dis / the dl reset: reached because store_flush returned
    CHECK(steps == 1, "after a timed-out flush the caller goes on");

    // Locks free again: the pending change is saved.
    s_lvgl_ok = true;
    s_sem_ok = true;
    r = store_flush();
    CHECK(r == 1 && s_sets == 1, "after the timeouts, the next flush saves the change (%d)", r);

    // An NVS write error: -1, the debounce re-armed (dirty), locks balanced.
    s_set.brightness = 80;
    s_set_err = 1;
    s_now_us = 10 * 1000000LL;
    r = store_flush();
    CHECK(r == -1 && json_has("\"dirty\":true") && s_lvgl_depth == 0 && s_sem_held == 0,
          "NVS error: -1, retried later (dirty), locks balanced");
    s_set_err = 0;
    CHECK(store_flush() == 1, "the retry saves it");

    // G-F (Phase 4 carry-forward 6): an NVS write error, and the LVGL lock then not taken again: the policy is
    // re-armed anyway (under its own spinlock), so the change is retried after the debounce, not only at the next
    // change or flush. Phase 3's store.c re-armed it only if that relock succeeded.
    s_set.brightness = 81;
    s_set_err = 1;
    s_lvgl_ok_calls = 1;   // the pass's own lock succeeds; the relock after the failed write times out
    r = store_flush();
    s_lvgl_ok_calls = -1;
    CHECK(r == -1 && json_has("\"dirty\":true") && s_lvgl_depth == 0 && s_sem_held == 0,
          "G-F: write error, relock timed out: -1, still dirty (re-armed), locks balanced");
    s_set_err = 0;
    s_now_us += 2100 * 1000LL;   // past the 2 s debounce: the save task's next pass saves it, no flush needed
    store_start();
    run_store_task(1);
    CHECK(json_has("\"dirty\":false") && s_sets == 3, "G-F: the store task's next due pass retries and saves (%d sets)",
          s_sets);

    test_store_lock_noise();
}

// ---------- Phase 5 batch 5.3: the "qol" key through the real store.c ----------
#define QCHECK(cond, ...) do { int ok_ = (cond) ? 1 : 0; host_check(ok_, __FILE__, __LINE__, __VA_ARGS__); \
                               printf("P53 %s ", ok_ ? "PASS" : "FAIL"); printf(__VA_ARGS__); printf("\n"); } while (0)

// The longest store_json can write: this reply with every value at its widest, 4 load strings ("read error"), 7 u32
// counters, one signed 64-bit time and "false".
static int store_json_worst(void)
{
    char b[1024];
    store_json(b, sizeof(b));
    int literal = 0;
    bool in_value = false, in_string = false;
    for (const char *p = b; *p; p++) {
        if (in_value) {
            // a value's characters are not literals: it ends at the next , or } outside a string
            if (*p == '"') {
                in_string = !in_string;
                literal++;
            } else if (!in_string && (*p == ',' || *p == '}')) {
                in_value = false;
                literal++;
            }
            continue;
        }
        literal++;
        if (*p == ':' && p[1] != '{') {
            in_value = true;
        }
    }
    return literal + 4 * 10 + 7 * 10 + 20 + 5;
}

// Phase 5.4: qol's bit 1 (1 = auto-dim off), over the same fake NVS. The default never writes the key.
#define Q54(cond, ...) do { int ok_ = (cond) ? 1 : 0; host_check(ok_, __FILE__, __LINE__, __VA_ARGS__); \
                            printf("P54 %s ", ok_ ? "PASS" : "FAIL"); printf(__VA_ARGS__); printf("\n"); } while (0)

void test_store_autodim_all(void)
{
    s_lvgl_ok = true;
    s_sem_ok = true;
    s_set_err = 0;
    s_nvs_qol_len = 0;
    s_qol_sets = 0;
    store_load(&s_set, &s_game);
    Q54(s_set.autodim && json_has("\"qol\":\"missing\""), "store: a missing qol reads as auto-dim on");
    store_flush();
    Q54(s_qol_sets == 0, "store: auto-dim on, the default: no qol write (%d)", s_qol_sets);
    s_set.autodim = false;
    int r = store_flush();
    Q54(r == 1 && s_qol_sets == 1 && s_nvs_qol_len == PERSIST_QOL_SIZE && s_nvs_qol[4] == PERSIST_QOL_AUTODIM_OFF, "store: auto-dim off writes qol alone, flags 2 (%d keys, flags %d)", r, s_nvs_qol[4]);
    Q54(store_flush() == 0 && s_qol_sets == 1, "store: nothing changed: no second write");
    store_load(&s_set, &s_game);
    Q54(!s_set.autodim && !s_set.battery_pct && json_has("\"qol\":\"ok\""), "store: flags 2 read back after a restart: auto-dim off, the bar");
    s_set.battery_pct = true;
    store_flush();
    store_load(&s_set, &s_game);
    Q54(!s_set.autodim && s_set.battery_pct && s_nvs_qol[4] == (PERSIST_QOL_AUTODIM_OFF | PERSIST_QOL_BATTERY_PCT), "store: both bits, flags 3, read back");
    s_set.battery_pct = false;
    s_set.autodim = true;
    store_flush();
    Q54(s_nvs_qol_len == PERSIST_QOL_SIZE && s_nvs_qol[4] == 0, "store: back to the defaults: the key exists, so flags 0 are written");
    s_nvs_qol_len = 0;
}

void test_store_qol_all(void)
{
    s_lvgl_ok = true;
    s_sem_ok = true;
    s_set_err = 0;

    // Empty NVS: the default state never writes the key, however often it saves.
    s_nvs_qol_len = 0;
    s_qol_sets = 0;
    store_load(&s_set, &s_game);
    QCHECK(json_has("\"qol\":\"missing\"") && !s_set.battery_pct, "store: a missing qol reads as flags 0, load \"missing\"");
    s_sets = 0;
    int r = store_flush();
    QCHECK(r == 3 && s_sets == 3 && s_qol_sets == 0, "store: no qol write while default and missing (flush wrote %d keys, %d of them qol)", r, s_qol_sets);
    s_set.brightness = 41;
    r = store_flush();
    QCHECK(r == 1 && s_qol_sets == 0 && json_has("\"writes\":{\"settings\":") && json_has(",\"qol\":0}"),
           "store: a later settings change still writes no qol (%d key, writes.qol 0)", r);

    // Choosing %: exactly that key, 9 B; a second flush writes nothing.
    s_set.battery_pct = true;
    s_sets = 0;
    r = store_flush();
    settings_t q;
    settings_defaults(&q);
    QCHECK(r == 1 && s_sets == 1 && s_qol_sets == 1 && s_nvs_qol_len == PERSIST_QOL_SIZE &&
           persist_decode_qol(s_nvs_qol, s_nvs_qol_len, &q) == PERSIST_OK && q.battery_pct && json_has(",\"qol\":1}"),
           "store: choosing %% writes qol alone, 9 B, flags 1 (writes.qol 1)");
    QCHECK(store_flush() == 0 && s_sets == 1, "store: nothing changed: no second qol write");
    uint8_t held[9];
    memcpy(held, s_nvs_qol, 9);

    // Back to the bar: the key now exists, so flags 0 are written (a rollforward must not read a stale bit).
    s_set.battery_pct = false;
    r = store_flush();
    QCHECK(r == 1 && s_qol_sets == 2 && s_nvs_qol[4] == 0, "store: leaving %% rewrites qol with flags 0");
    QCHECK(store_flush() == 0 && s_qol_sets == 2, "store: and only once");

    // Loading: good, and bad blobs (each falls back to 0, and leaves the other settings alone).
    memcpy(s_nvs_qol, held, 9);
    s_nvs_qol_len = 9;
    store_load(&s_set, &s_game);
    QCHECK(s_set.battery_pct && json_has("\"qol\":\"ok\""), "store: a good qol loads flags 1, load \"ok\"");
    QCHECK(json_has("\"settings\":\"missing\""), "store: the other keys' load results are their own");
    s_nvs_qol[8] ^= 0xFF;
    store_load(&s_set, &s_game);
    QCHECK(!s_set.battery_pct && json_has("\"qol\":\"crc\"") && s_set.brightness == 60,
           "store: a bad qol reads as flags 0, load \"crc\", nothing else moved");
    int sets_before = s_sets;
    r = store_flush();
    QCHECK(s_nvs_qol_len == 9 && s_nvs_qol[4] == 0 && s_sets > sets_before, "store: a save replaces the bad blob with a good one (flags 0)");
    s_nvs_qol_len = 0;

    // An NVS error on the qol key alone: the store's error path, retried
    store_load(&s_set, &s_game);
    store_flush();
    s_set.battery_pct = true;
    s_set_err = 1;
    r = store_flush();
    QCHECK(r == -1 && json_has("\"dirty\":true"), "store: a failed qol write: -1, retried later (dirty)");
    s_set_err = 0;
    r = store_flush();
    QCHECK(r == 1 && s_nvs_qol_len == 9, "store: the retry writes it");

    // The JSON fits devcmd's buffer at its widest (the plan's truncation test).
    int worst = store_json_worst();
    QCHECK(worst == 295, "json: the worst case is 295 B (%d)", worst);
    QCHECK(worst < STORE_JSON_MAX, "json: STORE_JSON_MAX %d holds it, so devcmd's settings reply never truncates (%d)", STORE_JSON_MAX, worst);
    char b[STORE_JSON_MAX];
    store_json(b, sizeof(b));
    size_t n = strlen(b);
    int depth = 0;
    for (size_t i = 0; i < n; i++) {
        depth += b[i] == '{' ? 1 : b[i] == '}' ? -1 : 0;
    }
    QCHECK(n > 100 && b[n - 1] == '}' && depth == 0, "json: the reply closes every brace (%u B)", (unsigned)n);
}

// Batch 5.6 (test_power.c): the NVS write counter, and a settings change for an off path's save to write (a bare
// store_note_change() writes nothing: write_changed() skips keys whose bytes did not change).
int host_store_sets(void)
{
    return s_sets;
}
void host_store_change(void)
{
    s_set.brightness = s_set.brightness == 45 ? 46 : 45;
    store_note_change();
}

// Batch 5.6 rev 3.2 (test_power.c T10): fail the next n LVGL lock takes; log every take's timeout.
void host_lvgl_fail_next(int n)
{
    s_lvgl_fail_next = n;
}
void host_lvgl_wait_log_start(void)
{
    s_lvgl_wait_n = 0;
}
int host_lvgl_wait_count(void)
{
    return s_lvgl_wait_n;
}
uint32_t host_lvgl_wait_at(int i)
{
    return i >= 0 && i < s_lvgl_wait_n ? s_lvgl_wait_log[i] : 0xFFFFFFFFu;
}
void host_lvgl_wait_log_stop(void)
{
    s_lvgl_wait_n = -1;
}

// ---------- R2: older layouts load without a wipe; a bad blob falls back key by key (the real store.c) ----------
// The blobs as the Phase 2b firmware (c325e95), the Phase 4 firmware (2bc8a76) and the Phase 5.3 / 5.4 firmware
// (b7f7494, 5332b36: qol) wrote them: test_r2.c.
extern const uint8_t r2_gold_settings_v1[20], r2_gold_settings_v2[22], r2_gold_game_v1[30], r2_gold_hist_v1[46];
extern const uint8_t r2_gold_qol_v1_53[9], r2_gold_qol_v1_54[9];
#define R2S(cond, ...) do { int ok_ = (cond) ? 1 : 0; host_check(ok_, __FILE__, __LINE__, __VA_ARGS__); \
                            printf("R2 %s ", ok_ ? "PASS" : "FAIL"); printf(__VA_ARGS__); printf("\n"); } while (0)

static void r2_put(int k, const uint8_t *blob, size_t len)
{
    memcpy(s_r2_blob[k], blob, len);
    s_r2_len[k] = len;
}

static void r2_put_all(void)
{
    r2_put(0, r2_gold_settings_v1, 20);
    r2_put(1, r2_gold_game_v1, 30);
    r2_put(2, r2_gold_hist_v1, 46);
    r2_put(3, r2_gold_qol_v1_54, 9);
}

static bool r2_settings_gold(void)   // what the golden settings blob holds
{
    return s_set.brightness == 35 && s_set.show_battery && !s_set.autooff_enabled && s_set.autooff_min == 15 &&
           s_set.color[0] == 0x123456 && s_set.color[1] == 0xABCDEF;
}

static bool r2_game_gold(void)       // the golden game blob, after game_boot_fixup (a paused timer stays paused)
{
    return s_game.players == 2 && s_game.life[0] == 24 && s_game.life[1] == 45 && s_game.start_life[0] == 20 &&
           s_game.start_life[1] == 40 && s_game.timer.state == GAME_TIMER_PAUSED && s_game.timer.duration_s == 1500 &&
           s_game.timer.remaining_s == 777 && s_game.clock_s == 4000;
}

static bool r2_qol_gold(void)        // the Phase 5.4 qol blob: the battery as %, auto-dim off
{
    return s_set.battery_pct && !s_set.autodim;
}

static bool r2_hist_gold(void)
{
    const game_hist_rec_t *a = game_hist_get(&s_game, 0), *c = game_hist_get(&s_game, 2);
    return game_hist_count(&s_game) == 3 && a && c && a->ts_s == 100 && a->delta == -3 && a->player == 0 &&
           a->life[0] == 17 && a->life[1] == 40 && c->ts_s == 300 && c->delta == 7 && c->life[0] == 24 && c->life[1] == 45;
}

void test_store_r2_all(void)
{
    s_lvgl_ok = true;
    s_sem_ok = true;
    s_set_err = 0;
    s_r2_nvs = true;

    // The Phase 2b blobs (settings v1, game v1, hist v1) and the Phase 5.4 qol v1 as that firmware left them: all
    // load, nothing is rewritten.
    r2_put_all();
    store_load(&s_set, &s_game);
    R2S(r2_settings_gold() && r2_game_gold() && r2_hist_gold() && r2_qol_gold() && json_has("\"settings\":\"ok\","
        "\"game\":\"ok\",\"hist\":\"ok\",\"qol\":\"ok\""), "store: the Phase 2b settings, game and history blobs and the "
        "Phase 5.4 qol blob load as they were (no wipe)");
    R2S(game_undo_available(&s_game), "store: after the load the newest record matches the lives, so undo is offered");
    memset(s_r2_sets, 0, sizeof(s_r2_sets));
    int r = store_flush();
    R2S(r == 0 && s_r2_sets[0] == 0 && s_r2_sets[1] == 0 && s_r2_sets[2] == 0 && s_r2_sets[3] == 0 &&
        memcmp(s_r2_blob[0], r2_gold_settings_v1, 20) == 0 && memcmp(s_r2_blob[3], r2_gold_qol_v1_54, 9) == 0,
        "store: an install over Phase 2b and 5.4 blobs writes nothing: NVS stays byte-identical (%d keys)", r);

    // The Phase 4 settings v2 (an image chosen) loads, and is kept as v2.
    r2_put(0, r2_gold_settings_v2, 22);
    store_load(&s_set, &s_game);
    R2S(r2_settings_gold() && s_set.image[0] == 3 && s_set.image[1] == 0 && store_flush() == 0,
        "store: the Phase 4 settings v2 blob loads (image 3 on P1) and is not rewritten");

    // The Phase 5.3 qol (bit 0 only, before auto-dim existed) loads with auto-dim on, and is not rewritten.
    r2_put(3, r2_gold_qol_v1_53, 9);
    store_load(&s_set, &s_game);
    memset(s_r2_sets, 0, sizeof(s_r2_sets));
    r = store_flush();
    R2S(s_set.battery_pct && s_set.autodim && r == 0 && s_r2_sets[3] == 0 && memcmp(s_r2_blob[3], r2_gold_qol_v1_53, 9) == 0,
        "store: the Phase 5.3 qol blob loads (battery %%, auto-dim on) and is not rewritten (%d keys)", r);

    // Each key damaged on its own, in every way: that key falls back to its defaults, the others load, and nothing is
    // erased; the next save rewrites only the damaged key.
    static const char *const how[] = { "crc", "magic", "version", "size", "truncated", "oversize", "empty payload" };
    const uint8_t *gold[4] = { r2_gold_settings_v1, r2_gold_game_v1, r2_gold_hist_v1, r2_gold_qol_v1_54 };
    const size_t glen[4] = { 20, 30, 46, 9 };
    int wrong = 0;
    for (int k = 0; k < 4; k++) {
        for (int m = 0; m < 7; m++) {
            r2_put_all();
            uint8_t *bl = s_r2_blob[k];
            switch (m) {
            case 0: bl[glen[k] - 1] ^= 0x5A; break;                       // the CRC
            case 1: bl[0] ^= 0x20; break;                                 // the magic
            case 2: bl[1] = 7; break;                                     // a version from the future
            case 3: bl[2] ^= 1; break;                                    // the length field
            case 4: s_r2_len[k] = glen[k] - 5; break;                     // cut short
            case 5: s_r2_len[k] = sizeof(s_r2_blob[0]); break;            // larger than the reader's buffer
            default: s_r2_len[k] = 3; break;                              // shorter than a header
            }
            store_load(&s_set, &s_game);
            bool set_ok = k == 0 ? s_set.brightness == 60 && s_set.autooff_min == 8 && s_set.color[0] == 0 : r2_settings_gold();
            bool game_ok = k == 1 ? s_game.players == 1 && s_game.life[0] == 0 && s_game.timer.state == GAME_TIMER_OFF :
                           r2_game_gold();
            bool hist_ok = k == 2 ? game_hist_count(&s_game) == 0 : r2_hist_gold();
            bool qol_ok = k == 3 ? !s_set.battery_pct && s_set.autodim : r2_qol_gold();
            bool json_ok = true;
            for (int o = 0; o < 4; o++) {
                char want[48];
                snprintf(want, sizeof(want), "\"%s\":\"ok\"", s_r2_keys[o]);
                json_ok = json_ok && json_has(want) == (o != k);
            }
            memset(s_r2_sets, 0, sizeof(s_r2_sets));
            store_flush();
            // A qol blob too big to read reads as no key, and qol at its defaults is written only when the key exists
            // (store.c's qol_needed): it stays, and every boot reads it as the same defaults.
            bool rewrite_ok = s_r2_sets[k] == (k == 3 && m == 5 ? 0 : 1);
            for (int o = 0; o < 4; o++) {
                rewrite_ok = rewrite_ok && (o == k || (s_r2_sets[o] == 0 && memcmp(s_r2_blob[o], gold[o], glen[o]) == 0));
            }
            if (!(set_ok && game_ok && hist_ok && qol_ok && json_ok && rewrite_ok)) {
                wrong++;
                printf("  R2 store: %s %s: settings %d game %d hist %d qol %d load-json %d rewrite %d (sets %d %d %d %d)\n",
                       s_r2_keys[k], how[m], set_ok, game_ok, hist_ok, qol_ok, json_ok, rewrite_ok, s_r2_sets[0],
                       s_r2_sets[1], s_r2_sets[2], s_r2_sets[3]);
            }
        }
    }
    R2S(wrong == 0, "store: 4 keys x 7 damages (crc, magic, version, length field, cut short, larger than the buffer, "
        "no payload): only that key falls back, the others load, and only it is rewritten (%d wrong)", wrong);

    // A good game with a damaged history (the commonest torn write: the bigger blob) keeps the game and offers no
    // undo; a good history over a damaged game keeps the records, and undo stays off (its totals do not match).
    r2_put_all();
    s_r2_blob[2][10] ^= 1;
    store_load(&s_set, &s_game);
    bool a = r2_game_gold() && game_hist_count(&s_game) == 0 && !game_undo_available(&s_game);
    r2_put_all();
    s_r2_blob[1][10] ^= 1;
    store_load(&s_set, &s_game);
    R2S(a && r2_hist_gold() && s_game.life[0] == 0 && !game_undo_available(&s_game),
        "store: game without its history, and history without its game: each loads alone, undo off");

    s_r2_nvs = false;
    memset(s_r2_len, 0, sizeof(s_r2_len));
}
