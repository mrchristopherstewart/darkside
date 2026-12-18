// Wi-Fi mode (PLAN D7, Phase 4): the puck's own access point (SoftAP) and the phone page (web.c), for uploading
// image backgrounds. Started ONLY by an explicit user action: Settings -> Wi-Fi (ui_screens.c), or `devcmd wifi on`
// in development builds. Never at boot, and nothing about it is ever stored in NVS (PHASE4-CARRYFORWARDS item 21):
// the Wi-Fi driver runs with nvs_enable = 0 and WIFI_STORAGE_RAM, and no setting holds a Wi-Fi mode. (The PHY's
// calibration data, namespace "phy", is the one thing the radio stores; accepted, as wifi-smoke showed.)
//
// The network: SSID "Darkside-XXXX" (the AP MAC's last two bytes), WPA2-PSK with a password made from the hardware
// RNG while the radio is on, fresh for every session and kept in RAM only (cleared when Wi-Fi mode ends). The page
// is served at http://192.168.4.1/ (the IDF's default SoftAP address and DHCP server).
// Phase 4.1 (docs/PHASE4_1-BUILD.md; the link drops of session 20261025-083429): while the AP is still hidden, the
// STA side scans once (it never associates; esp_wifi_connect is not linked) and the AP goes up on the quietest of
// channels 1, 6 and 11 (wifi_chan.c), at 20 MHz only, with A-MPDU receive off and the driver's dynamic buffers
// capped (WIFI_RX_BUFS / WIFI_TX_BUFS). The display draws through one small buffer while Wi-Fi mode is on
// (display_lowmem, D7.1), and a captive-portal DNS (captive.c) answers every name with 192.168.4.1.
// Wi-Fi mode ends on DONE, after WIFI_IDLE_MS without a touch on its screen or an HTTP request, at a battery of
// 10 % or less, at a dev soft-off, or on `devcmd wifi off`; ending stops the server and fully de-initialises the
// Wi-Fi driver, its netif and the default event loop. While it is on, the auto-off countdown is held (D7: an upload
// is never cut off part-way). The design leaves room for a home-network (STA) mode later: nothing here assumes the
// AP beyond wifi_task's bring-up and the QR text; no STA association code is built.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define WIFI_IDLE_MS        (10u * 60u * 1000u)   // D7: 10 min without a touch or a request
#define WIFI_MIN_HEAP       110000u               // refuse to start below this much free heap (Dwight finding 3;
                                                  // docs/PHASE4-BUILD.md "Heap budget")
#define WIFI_LOW_BATT_PCT   10
#define WIFI_AP_IP          "192.168.4.1"

typedef enum { WIFI_OFF, WIFI_STARTING, WIFI_ON, WIFI_STOPPING, WIFI_FAILED } wifi_state_t;

typedef struct {
    wifi_state_t state;
    char ssid[24];
    char password[16];        // empty unless WIFI_ON
    int clients;              // stations joined now
    int upload_slot;          // 1..18 while an upload is being received, else 0
    int upload_pct;
    uint32_t uploads_ok, uploads_failed, requests;
    char msg[48];             // the last result or why it stopped / failed, for the screen
    uint32_t idle_ms;         // since the last activity (WIFI_ON)
    uint32_t idle_limit_ms;
    uint32_t heap_free, heap_min;   // now, and the lowest since boot (esp_get_minimum_free_heap_size)
    uint32_t heap_at_start;   // free heap just before the last start
    uint32_t gen;             // bumped on every change the screen shows
    // Phase 4.1 (docs/PHASE4_1-BUILD.md), for this session (cleared at each start):
    int channel;              // the AP's channel (wifi_chan.c's pick), 0 until on
    int aps_heard;            // networks the bring-up scan heard (-1: the scan failed, channel 6 kept)
    int bw;                   // the AP's bandwidth as the driver reports it: 20 or 40 (0 unknown)
    uint32_t joins, leaves;   // stations joined / left (each WIFI_EVENT_AP_STA(DIS)CONNECTED)
    int leave_reason;         // the last leave's 802.11 reason code (wifi_err_reason_t), 0 = none yet
    uint32_t redirects;       // HTTP requests answered with a redirect to http://192.168.4.1/ (connectivity checks)
    uint32_t wrong_host;      // API requests refused for a foreign Host header
    bool dns_on;              // the captive DNS (captive.c) is answering
    // Phase 4.3: the AP link settings this session runs with, as the driver reports them after the start
    int proto;                // WIFI_PROTOCOL_11B / 11G / 11N bitmap (esp_wifi_get_protocol), 0 unknown
    int txpwr;                // esp_wifi_get_max_tx_power, 0.25 dBm units (80 = 20 dBm), 0 unknown
    int beacon_tu, dtim;      // the AP config's beacon interval (TU) and DTIM period as set (0 = the IDF default)
    int inactive_s;           // esp_wifi_get_inactive_time(AP), 0 unknown
    int auth;                 // the AP's wifi_auth_mode_t
    bool ampdu_tx;            // A-MPDU transmit (AP to station) enabled at init
    bool validated;           // Phase 4.3: the connectivity checks get their success answers (portal.h)
    uint32_t checks_ok;       // checks answered with success
    // Phase 4.4 (docs/PHASE4_4-PLAN.md item 3), for this session (set at each start; heap_min stays boot-wide):
    uint32_t session;         // this boot's Wi-Fi session number (1, 2, ...)
    uint32_t requests_session;   // page and API requests in this session (requests counts the whole boot)
    uint32_t heap_min_session;   // the lowest free heap seen in this session (the 250 ms loop and each new connection)
    uint32_t largest_min_session;   // the smallest largest-free-block seen the same way
    // Phase 4.4 (item 2): the CHANNEL item's steps in this session, and the requests dropped (an upload or write open)
    uint32_t channel_steps, channel_denied;
    // Phase 4.4 (item 1): for the Wi-Fi screen's hint (wifi_hint.h), this session
    uint32_t uploads_session;    // uploads finished (saved or not)
    uint32_t since_join_ms;      // since the latest station join (UINT32_MAX before any)
    uint32_t since_dns_ms;       // since the captive DNS last answered or refused a query (UINT32_MAX before any)
} wifi_status_t;

// Phase 4.3 (docs/PHASE4_3-BUILD.md): the AP link settings for the PC link tests. RAM only (never NVS: item 21),
// read at the next wifi_mode_start; a field at 0 keeps the default below. Only devcmd (dev builds) changes them.
typedef struct {
    uint8_t proto;            // 0: the IDF default (802.11b/g/n); else a WIFI_PROTOCOL_11B | 11G | 11N bitmap
    int8_t txpwr;             // 0: the PHY default (CONFIG_ESP_PHY_MAX_WIFI_TX_POWER); else 8..84 (0.25 dBm)
    uint16_t beacon_tu;       // 0: the IDF default (100 TU); else 100..1000
    uint8_t dtim;             // 0: the IDF default (1); else 1..10
    uint16_t inactive_s;      // 0: the IDF default (300 s); else 10..600
    uint8_t auth;             // 0: WPA2-PSK; 1: WPA2/WPA3-PSK (transition)
    uint8_t ampdu_tx;         // 0: the sdkconfig's (on); 1 off; 2 on
    uint8_t http_old;         // 1: the phone page's server as in Phase 4.2 (4 sessions, keep-alive redirects), for
                              // the before / after test of docs/PHASE4_3-BUILD.md; 0: Phase 4.3's
    uint8_t channel;          // 0: wifi_chan.c's pick from the bring-up scan; else this channel (1..11)
    uint8_t portal43;         // Phase 4.4: 1 = the Phase 4.3 captive portal (portal.h), for the design-2 fallback test
    uint8_t probes;           // Phase 5.0 (dev): 1 = the probe-request event unmasked, counted (wifi_probe.h)
} wifi_ap_opts_t;
void wifi_mode_set_opts(const wifi_ap_opts_t *o);
void wifi_mode_get_opts(wifi_ap_opts_t *o);

// Start Wi-Fi mode (returns at once; a task brings it up). False if refused: already in use by wifi-smoke this boot,
// a battery at 10 % or less, less than WIFI_MIN_HEAP free, or the task couldn't start (status.msg says which).
// Starting while it is already on does nothing and returns true. idle_limit_ms 0 = WIFI_IDLE_MS.
bool wifi_mode_start(uint32_t idle_limit_ms);
// Ask it to end (returns at once; the task tears down). why: shown as status.msg.
void wifi_mode_stop(const char *why);
void wifi_mode_get(wifi_status_t *out);
const char *wifi_state_name(wifi_state_t s);
bool wifi_mode_active(void);        // starting, on or stopping
bool wifi_mode_ran(void);           // the radio has been used in this boot (Wi-Fi mode or wifi-smoke): no dl
void wifi_mode_note_activity(void); // a touch on the Wi-Fi screen
void wifi_mode_note_request(void);  // an HTTP request: activity, and counted in status.requests
void wifi_mode_note_smoke(void);    // devcmd wifi-smoke used the radio (its netif stays): Wi-Fi mode refuses
bool wifi_mode_smoke_conflict(void);// Wi-Fi mode has run in this boot: wifi-smoke refuses

// For web.c: an upload's progress and result, and whether the mode is ending (an upload in progress stops).
void wifi_mode_upload_progress(int slot, int pct);
void wifi_mode_upload_done(int slot, bool ok, const char *msg);
bool wifi_mode_stopping(void);
// For web.c (Phase 4.1): a connectivity check or unknown URL redirected, and an API request refused for its Host.
// Neither counts as activity (a phone's background checks must not hold Wi-Fi mode on past its idle timeout).
void wifi_mode_note_redirect(void);
void wifi_mode_note_wrong_host(void);
// Phase 4.3 (portal.h): from now on (until Wi-Fi mode ends) the connectivity checks get their success answers.
void wifi_mode_set_validated(void);
bool wifi_mode_validated(void);
void wifi_mode_note_check_ok(void);
// Phase 4.4: the session's heap minima (wifi_status_t) are sampled now as well (web.c, at each new connection).
void wifi_mode_sample_heap(void);
// Phase 4.4 (docs/PHASE4_4-PLAN.md item 1, D2): true when the phones' connectivity checks are answered with success
// from the start (the open portal), false for the Phase 4.3 captive behaviour. /api/info reports it ("portal"), and
// the puck's hint and the page's help texts follow it.
bool wifi_mode_portal_open(void);
// Phase 4.4 (item 2): the Wi-Fi screen's CHANNEL item asks for the next vetted channel (wifi_chan.h). wifi_task does
// it within 250 ms (wifi_step.h): the AP restarts with the same SSID and password, or the request is dropped while
// an upload or slot write is open; a failed step ends Wi-Fi mode as WIFI_FAILED.
void wifi_mode_request_channel_step(void);
// Phase 4.4 (item 1, W-DROP), development builds only (`devcmd wifi kick`): wifi_task deauthenticates every station
// within 250 ms, the puck's side of a dropped link (the phone is never touched).
void wifi_mode_request_kick(void);

#include "sdkconfig.h"
#if CONFIG_LIFEPUCK_DEV_BUILD
#include "wifi_probe.h"
// Phase 5.0 (docs/PHASE5_0-PLAN.md item 3), development builds only: this session's probe-request counters and the
// event mask its bring-up read back (`wifi status`: probe_rx, probe_near, probe_near_ago_ms, probe_max_rssi,
// event_mask). Reset at each start; counted only in a session started after `wifi opt probes 1`.
void wifi_mode_probe_get(wifi_probe_t *out);
#endif
