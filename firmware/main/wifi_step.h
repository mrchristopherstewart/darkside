// The Wi-Fi screen's CHANNEL step (Phase 4.4, docs/PHASE4_4-PLAN.md item 2: E2, E3, F3). Pure C, no ESP-IDF:
// host-tested (test/host/test_phase4_4.c). wifi_task (wifi_mode.c) runs it with the real esp_wifi_stop /
// esp_wifi_set_config / esp_wifi_start behind three static wrappers, and maps a failure to WIFI_FAILED.
//
// The step stops the running AP, sets the same configuration (SSID, password, everything) with the new channel, and
// starts it again; joined stations drop and rejoin. It must never cut an upload or a slot write, so:
//   - a step request first sets the pending flag (wifi_step_begin), and only then checks whether an upload or a
//     write is open; while the flag is set, images_write_begin refuses (web.c answers 409 "busy" for an upload,
//     a delete or a rename), so no write can start between that check and the AP's stop;
//   - a request that meets a busy puck is dropped (the flag cleared, the caller counts channel_denied);
//   - the flag is cleared after every step, completed or failed, and at the start of every session.
#pragma once
#include <stdbool.h>

typedef enum {
    WIFI_STEP_OK = 0,
    WIFI_STEP_FAIL_STOP,          // the op that failed; the later ones were not called
    WIFI_STEP_FAIL_SET_CONFIG,
    WIFI_STEP_FAIL_START,
} wifi_step_result_t;

typedef struct {
    int (*stop)(void *ctx);                      // each returns 0 on success (ESP_OK)
    int (*set_config)(void *ctx, int channel);   // the AP's configuration as it runs, with this channel
    int (*start)(void *ctx);
    void *ctx;
} wifi_step_ops_t;

// stop -> set_config -> start, stopping at the first that fails.
wifi_step_result_t wifi_step_run(const wifi_step_ops_t *ops, int new_channel);
// What Wi-Fi mode does after the step: NULL to carry on, else the WIFI_FAILED reason ("channel change failed": the
// screen says WI-FI FAILED / tap DONE, never ON with no AP).
const char *wifi_step_fail_msg(wifi_step_result_t r);

// The pending flag. begin: set it, then check (in that order) upload_active() and write_open(); true = the step may
// run (the flag stays set until wifi_step_end), false = dropped (the flag cleared). list_len: the vetted channels.
bool wifi_step_begin(bool (*upload_active)(void), bool (*write_open)(void), int list_len);
void wifi_step_end(void);             // after the step, completed or failed
void wifi_step_session_start(void);   // wifi_mode_start: a new session never starts with the flag set
bool wifi_step_pending(void);         // images_write_begin refuses while true
