#include "store.h"

#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "persist.h"
#include "savepol.h"

static const char *TAG = "store";

#define STORE_NS        "puck"
#define STORE_POLL_MS   200
// G1 (Dwight, Phase 2b gate): every lock store_flush() takes is bounded, so an off path that flushes first (release
// button and auto-off, the low-battery cut-off, dl, poweroff-dryrun) always goes on, even if a lock is never given.
// The NVS library's own internal lock is not ours to bound; only store.c's writers take it in this firmware.
#define STORE_LOCK_MS   500

enum { K_SETTINGS, K_GAME, K_HIST, K_QOL, K_COUNT };
static const char *const s_keys[K_COUNT] = { "settings", "game", "hist", "qol" };

static settings_t *s_set;
static game_t *s_game;
static nvs_handle_t s_nvs;
static bool s_nvs_ok;
static SemaphoreHandle_t s_write_lock;   // one writer at a time: the save task or a store_flush() caller
static StaticSemaphore_t s_write_lock_buf;
static savepol_t s_pol;                  // under s_pol_lock
// Carry-forward 27: the save policy has its own spinlock (was: the LVGL lock), so the save task can see whether a
// save is due without the LVGL lock. A screendump holds that lock for about 1.5 s, and a lock wait on every 200 ms
// poll counted dozens of timeouts per dump with nothing to save, hiding real flush failures.
static portMUX_TYPE s_pol_lock = portMUX_INITIALIZER_UNLOCKED;

// What NVS holds now (the last blob written or loaded per key), and the blobs being written. Under s_write_lock.
static uint8_t s_held_set[PERSIST_SETTINGS_MAX_SIZE], s_held_game[PERSIST_GAME_SIZE], s_held_hist[PERSIST_HIST_MAX_SIZE];
static uint8_t s_out_set[PERSIST_SETTINGS_MAX_SIZE], s_out_game[PERSIST_GAME_SIZE], s_out_hist[PERSIST_HIST_MAX_SIZE];
static uint8_t s_held_qol[PERSIST_QOL_SIZE], s_out_qol[PERSIST_QOL_SIZE];
static uint8_t *const s_held[K_COUNT] = { s_held_set, s_held_game, s_held_hist, s_held_qol };
static uint8_t *const s_out[K_COUNT] = { s_out_set, s_out_game, s_out_hist, s_out_qol };
static const size_t s_cap[K_COUNT] = { PERSIST_SETTINGS_MAX_SIZE, PERSIST_GAME_SIZE, PERSIST_HIST_MAX_SIZE, PERSIST_QOL_SIZE };
static size_t s_held_len[K_COUNT];
static size_t s_out_len[K_COUNT];

// For devcmd (written under s_write_lock, read without it: counters only).
static const char *s_load[K_COUNT] = { "not loaded", "not loaded", "not loaded", "not loaded" };
static volatile uint32_t s_saves, s_key_writes[K_COUNT], s_errors, s_lock_timeouts;
static volatile int64_t s_last_save_ms = -1;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static persist_err_t decode(int k, const uint8_t *b, size_t n)
{
    switch (k) {
    case K_SETTINGS:
        return persist_decode_settings(b, n, s_set);
    case K_GAME:
        return persist_decode_game(b, n, s_game);
    case K_QOL:
        return persist_decode_qol(b, n, s_set);
    default:
        return persist_decode_hist(b, n, s_game);
    }
}

void store_load(settings_t *s, game_t *g)
{
    s_set = s;
    s_game = g;
    s_write_lock = xSemaphoreCreateMutexStatic(&s_write_lock_buf);
    settings_defaults(s);
    game_defaults(g);
    esp_err_t err = nvs_open(STORE_NS, NVS_READWRITE, &s_nvs);
    s_nvs_ok = err == ESP_OK;
    if (!s_nvs_ok) {
        ESP_LOGE(TAG, "nvs_open(%s): %s; running on defaults, nothing will be saved", STORE_NS, esp_err_to_name(err));
    }
    for (int k = 0; k < K_COUNT; k++) {
        size_t n = s_cap[k];
        s_held_len[k] = 0;
        err = s_nvs_ok ? nvs_get_blob(s_nvs, s_keys[k], s_held[k], &n) : ESP_ERR_NVS_NOT_FOUND;
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            s_load[k] = "missing";
        } else if (err != ESP_OK) {
            s_load[k] = "read error";   // includes ESP_ERR_NVS_INVALID_LENGTH (bigger than any of our blobs)
            ESP_LOGW(TAG, "%s: nvs_get_blob %s", s_keys[k], esp_err_to_name(err));
        } else {
            s_held_len[k] = n;   // what NVS holds, valid or not: a later save rewrites it only if it differs
            persist_err_t pe = decode(k, s_held[k], n);
            s_load[k] = pe == PERSIST_OK ? "ok" : persist_err_name(pe);
        }
        // A rejected blob leaves its part at the defaults set above (the decoders write nothing unless the whole blob
        // is good) and doesn't touch the other keys. Nothing is ever erased here (the stock wipe bug is not kept).
        if (strcmp(s_load[k], "ok") == 0) {
            ESP_LOGI(TAG, "%s: ok (%u B)", s_keys[k], (unsigned)n);
        } else {
            ESP_LOGW(TAG, "%s: %s; using its defaults", s_keys[k], s_load[k]);
        }
    }
    game_boot_fixup(g);   // a running timer becomes paused (stock); a timer at 0 refills
    savepol_init(&s_pol, now_ms());
}

// Encode the model into s_out. Caller holds s_write_lock and the LVGL lock.
static void encode_all(void)
{
    s_out_len[K_SETTINGS] = persist_encode_settings(s_set, s_out[K_SETTINGS], s_cap[K_SETTINGS]);
    s_out_len[K_GAME] = persist_encode_game(s_game, s_out[K_GAME], s_cap[K_GAME]);
    s_out_len[K_HIST] = persist_encode_hist(s_game, s_out[K_HIST], s_cap[K_HIST]);
    // Phase 5.3: "qol" only when needed. While its flags are 0 and the key is missing, length 0 makes write_changed
    // skip it, so an install leaves NVS byte-identical until the owner chooses % (or, 5.4, turns auto-dim off).
    bool qol_needed = s_set->battery_pct || !s_set->autodim || s_held_len[K_QOL] != 0;
    s_out_len[K_QOL] = qol_needed ? persist_encode_qol(s_set, s_out[K_QOL], s_cap[K_QOL]) : 0;
}

// Write every key whose blob differs from what NVS holds, then commit. Caller holds s_write_lock (not the LVGL lock).
static int write_changed(void)
{
    int written = 0;
    bool failed = false;
    for (int k = 0; k < K_COUNT; k++) {
        if (s_out_len[k] == 0 || (s_out_len[k] == s_held_len[k] && memcmp(s_out[k], s_held[k], s_out_len[k]) == 0)) {
            continue;
        }
        esp_err_t err = nvs_set_blob(s_nvs, s_keys[k], s_out[k], s_out_len[k]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "%s: nvs_set_blob %s", s_keys[k], esp_err_to_name(err));
            failed = true;
            continue;
        }
        memcpy(s_held[k], s_out[k], s_out_len[k]);
        s_held_len[k] = s_out_len[k];
        s_key_writes[k]++;
        written++;
    }
    if (written > 0) {
        esp_err_t err = nvs_commit(s_nvs);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "nvs_commit %s", esp_err_to_name(err));
            failed = true;
        }
        s_saves++;
        s_last_save_ms = now_ms();
    }
    if (failed) {
        s_errors++;
    }
    return failed ? -1 : written;
}

static bool pol_due(int64_t t)
{
    // The timer state is one byte of the model, read here without the LVGL lock (a stale value only moves the
    // 60 s timer save by one poll); the decision is taken again under the lock before anything is written.
    bool running = game_timer_running(s_game);
    portENTER_CRITICAL(&s_pol_lock);
    bool due = savepol_due(&s_pol, t, running);
    portEXIT_CRITICAL(&s_pol_lock);
    return due;
}

// One save pass. force: store_flush (save whatever differs); otherwise only when the save policy says so.
// Returns the keys written, 0, or -1 (NVS error, or a lock not taken within STORE_LOCK_MS: nothing written).
// The LVGL lock is taken, and a timeout counted, only when a save is due or forced (carry-forward 27).
static int save_pass(bool force)
{
    if (!s_nvs_ok) {
        return -1;
    }
    if (!force && !pol_due(now_ms())) {
        return 0;                                   // nothing due: no lock taken, nothing counted
    }
    if (!lvgl_port_lock(STORE_LOCK_MS)) {           // lock order: LVGL, then the write lock
        s_lock_timeouts++;
        ESP_LOGE(TAG, "save: LVGL lock not taken in %d ms; nothing saved", STORE_LOCK_MS);
        return -1;
    }
    int64_t t = now_ms();
    bool due = force || pol_due(t);                 // again, under the lock: the model can't change now
    if (!due) {
        lvgl_port_unlock();
        return 0;
    }
    if (xSemaphoreTake(s_write_lock, pdMS_TO_TICKS(STORE_LOCK_MS)) != pdTRUE) {
        lvgl_port_unlock();
        s_lock_timeouts++;
        ESP_LOGE(TAG, "save: write lock not taken in %d ms; nothing saved", STORE_LOCK_MS);
        return -1;
    }
    encode_all();
    portENTER_CRITICAL(&s_pol_lock);
    savepol_saved(&s_pol, t);                       // a change after this point starts a new debounce
    portEXIT_CRITICAL(&s_pol_lock);
    lvgl_port_unlock();
    int r = write_changed();                        // flash writes with the LVGL lock released
    xSemaphoreGive(s_write_lock);
    if (r < 0) {
        // Try again after the debounce. Under the policy's own spinlock only: no LVGL lock is needed for it since
        // carry-forward 27, and a relock that timed out used to leave the policy "saved" (G-F, Phase 4 CF 6).
        portENTER_CRITICAL(&s_pol_lock);
        savepol_change(&s_pol, now_ms());
        portEXIT_CRITICAL(&s_pol_lock);
    }
    return r;
}

static void store_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(STORE_POLL_MS));
        save_pass(false);
    }
}

void store_start(void)
{
    // 4 KB: nvs_set_blob runs on this task.
    xTaskCreate(store_task, "store", 4096, NULL, 4, NULL);
}

void store_note_change(void)
{
    int64_t t = now_ms();
    portENTER_CRITICAL(&s_pol_lock);
    savepol_change(&s_pol, t);
    portEXIT_CRITICAL(&s_pol_lock);
}

int store_flush(void)
{
    if (s_set == NULL) {
        return -1;
    }
    int r = save_pass(true);
    ESP_LOGI(TAG, "flush: %d key(s) written", r);
    return r;
}

void store_json(char *buf, size_t len)
{
    portENTER_CRITICAL(&s_pol_lock);
    bool dirty = s_pol.dirty;
    portEXIT_CRITICAL(&s_pol_lock);
    snprintf(buf, len, "{\"load\":{\"settings\":\"%s\",\"game\":\"%s\",\"hist\":\"%s\",\"qol\":\"%s\"},\"saves\":%lu,"
             "\"writes\":{\"settings\":%lu,\"game\":%lu,\"hist\":%lu,\"qol\":%lu},\"errors\":%lu,\"lock_timeouts\":%lu,"
             "\"last_save_ms\":%lld,\"dirty\":%s}", s_load[K_SETTINGS], s_load[K_GAME], s_load[K_HIST], s_load[K_QOL],
             (unsigned long)s_saves, (unsigned long)s_key_writes[K_SETTINGS], (unsigned long)s_key_writes[K_GAME],
             (unsigned long)s_key_writes[K_HIST], (unsigned long)s_key_writes[K_QOL], (unsigned long)s_errors,
             (unsigned long)s_lock_timeouts,
             (long long)s_last_save_ms, dirty ? "true" : "false");
}
