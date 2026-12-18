// Wi-Fi mode on the device (wifi_mode.h). One task per session: it brings the AP up, runs the session's checks every
// 250 ms, and tears everything down again. The UI and devcmd only call start/stop/get.
#include "wifi_mode.h"

#include <stdio.h>
#include <string.h>
#include "sdkconfig.h"
#include "battery.h"
#include "captive.h"
#include "display.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "images.h"
#include "power.h"
#include "web.h"
#include "wifi_chan.h"
#include "wifi_step.h"

static const char *TAG = "wifi_mode";

#define WIFI_MAX_STA     2      // the phone, and this PC for the hands-off test
#define WIFI_POLL_MS     250
#define WIFI_TASK_STACK  4096
// Phase 4.1: the driver's dynamic buffers, capped below the sdkconfig's 32 / 32 (wifi_init_config_t at run time, so
// the sdkconfig is unchanged). Session 20261025-085300 saw heap_min 9,848 B from Wi-Fi and lwIP buffers alone while
// a station re-joined; each buffer holds up to about 1.6 KB. An upload keeps at most a 5,760 B TCP window (4 MSS)
// in flight, so 12 each leave room for it and for a phone's burst of broadcasts at join.
#define WIFI_RX_BUFS     12
#define WIFI_TX_BUFS     12
#define WIFI_SCAN_MAX    48     // networks counted by the bring-up scan (more are dropped from the count)

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static wifi_status_t s_st;                  // under s_lock
static wifi_ap_opts_t s_opts;               // under s_lock; all 0 = the defaults (wifi_mode.h)
static volatile bool s_stop_req;
static volatile bool s_step_req;            // Phase 4.4: the CHANNEL item asked for a step (wifi_task does it)
static volatile bool s_portal43;            // Phase 4.4: wifi_ap_opts_t.portal43 as this session started
static volatile int64_t s_last_activity_ms;
static volatile int64_t s_join_ms, s_dns_ms;   // Phase 4.4: the latest station join and DNS query (0: none yet)
static bool s_ran, s_smoke_ran, s_netif_ready;
static char s_stop_why[40];

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

const char *wifi_state_name(wifi_state_t s)
{
    switch (s) {
    case WIFI_OFF:      return "off";
    case WIFI_STARTING: return "starting";
    case WIFI_ON:       return "on";
    case WIFI_STOPPING: return "stopping";
    case WIFI_FAILED:   return "failed";
    default:            return "?";
    }
}

static void set_state(wifi_state_t st, const char *msg)
{
    portENTER_CRITICAL(&s_lock);
    s_st.state = st;
    if (msg) {
        strlcpy(s_st.msg, msg, sizeof(s_st.msg));
    }
    if (st != WIFI_ON) {
        memset(s_st.password, 0, sizeof(s_st.password));   // RAM only, and only while on
        s_st.clients = 0;
        s_st.upload_slot = 0;
        s_st.dns_on = false;
        s_st.validated = false;   // Phase 4.3: every session starts with the portal's redirects
    }
    s_st.gen++;
    portEXIT_CRITICAL(&s_lock);
}

void wifi_mode_get(wifi_status_t *out)
{
    portENTER_CRITICAL(&s_lock);
    *out = s_st;
    portEXIT_CRITICAL(&s_lock);
    int64_t idle = now_ms() - s_last_activity_ms;
    out->idle_ms = out->state == WIFI_ON && idle > 0 ? (uint32_t)idle : 0;
    int64_t j = s_join_ms, d = s_dns_ms, t = now_ms();   // Phase 4.4
    out->since_join_ms = j ? (uint32_t)(t - j) : UINT32_MAX;
    out->since_dns_ms = d ? (uint32_t)(t - d) : UINT32_MAX;
    out->heap_free = esp_get_free_heap_size();
    out->heap_min = esp_get_minimum_free_heap_size();
}

void wifi_mode_set_opts(const wifi_ap_opts_t *o)
{
    portENTER_CRITICAL(&s_lock);
    s_opts = *o;
    portEXIT_CRITICAL(&s_lock);
}

void wifi_mode_get_opts(wifi_ap_opts_t *o)
{
    portENTER_CRITICAL(&s_lock);
    *o = s_opts;
    portEXIT_CRITICAL(&s_lock);
}

bool wifi_mode_active(void)
{
    portENTER_CRITICAL(&s_lock);
    wifi_state_t st = s_st.state;
    portEXIT_CRITICAL(&s_lock);
    return st == WIFI_STARTING || st == WIFI_ON || st == WIFI_STOPPING;
}

bool wifi_mode_ran(void)
{
    return s_ran || s_smoke_ran;
}

void wifi_mode_note_activity(void)
{
    s_last_activity_ms = now_ms();
}

void wifi_mode_note_request(void)
{
    s_last_activity_ms = now_ms();
    portENTER_CRITICAL(&s_lock);
    s_st.requests++;
    s_st.requests_session++;   // Phase 4.4
    portEXIT_CRITICAL(&s_lock);
}

// Phase 4.4: the free heap and the largest free block now, into this session's minima (and the open request's, web.c).
void wifi_mode_sample_heap(void)
{
    uint32_t f = esp_get_free_heap_size(), l = heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT);
    portENTER_CRITICAL(&s_lock);
    if (f < s_st.heap_min_session) {
        s_st.heap_min_session = f;
    }
    if (l < s_st.largest_min_session) {
        s_st.largest_min_session = l;
    }
    portEXIT_CRITICAL(&s_lock);
    web_note_heap(f);
}

void wifi_mode_request_channel_step(void)
{
    s_step_req = true;
}

#if CONFIG_LIFEPUCK_DEV_BUILD
static volatile bool s_kick_req;   // Phase 4.4 (T9): devcmd wifi kick

void wifi_mode_request_kick(void)
{
    s_kick_req = true;
}

static wifi_probe_t s_probe;   // Phase 5.0 (T3): this session's probe requests and event mask, under s_lock

void wifi_mode_probe_get(wifi_probe_t *out)
{
    int64_t t = now_ms();
    portENTER_CRITICAL(&s_lock);
    *out = s_probe;
    portEXIT_CRITICAL(&s_lock);
    out->near_ago_ms = out->near ? t - out->near_ms : -1;
}
#endif

bool wifi_mode_portal_open(void)
{
    return !s_portal43;   // Phase 4.4 T2: the open portal, unless wifi opt portal 43 was set for this session
}

void wifi_mode_note_smoke(void)
{
    s_smoke_ran = true;
}

bool wifi_mode_smoke_conflict(void)
{
    return s_ran;
}

bool wifi_mode_stopping(void)
{
    return s_stop_req;
}

void wifi_mode_note_redirect(void)
{
    portENTER_CRITICAL(&s_lock);
    s_st.redirects++;
    portEXIT_CRITICAL(&s_lock);
}

void wifi_mode_note_wrong_host(void)
{
    portENTER_CRITICAL(&s_lock);
    s_st.wrong_host++;
    portEXIT_CRITICAL(&s_lock);
}

void wifi_mode_set_validated(void)
{
    portENTER_CRITICAL(&s_lock);
    bool was = s_st.validated;
    s_st.validated = s_st.state == WIFI_ON;
    portEXIT_CRITICAL(&s_lock);
    if (!was) {
        ESP_LOGI(TAG, "portal: the connectivity checks now get their success answers");
    }
}

bool wifi_mode_validated(void)
{
    portENTER_CRITICAL(&s_lock);
    bool v = s_st.validated;
    portEXIT_CRITICAL(&s_lock);
    return v;
}

void wifi_mode_note_check_ok(void)
{
    portENTER_CRITICAL(&s_lock);
    s_st.checks_ok++;
    portEXIT_CRITICAL(&s_lock);
}

void wifi_mode_upload_progress(int slot, int pct)
{
    portENTER_CRITICAL(&s_lock);
    if (s_st.upload_slot != slot || s_st.upload_pct / 5 != pct / 5) {
        s_st.gen++;   // the screen redraws every 5 %
    }
    s_st.upload_slot = slot;
    s_st.upload_pct = pct;
    portEXIT_CRITICAL(&s_lock);
}

void wifi_mode_upload_done(int slot, bool ok, const char *msg)
{
    portENTER_CRITICAL(&s_lock);
    s_st.upload_slot = 0;
    s_st.upload_pct = 0;
    if (ok) {
        s_st.uploads_ok++;
    } else {
        s_st.uploads_failed++;
    }
    s_st.uploads_session++;   // Phase 4.4
    strlcpy(s_st.msg, msg, sizeof(s_st.msg));
    s_st.gen++;
    portEXIT_CRITICAL(&s_lock);
}

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
#if CONFIG_LIFEPUCK_DEV_BUILD
    if (id == WIFI_EVENT_AP_PROBEREQRECVED) {   // Phase 5.0 (T3): counted only; never activity, never a screen change
        int rssi = data ? ((const wifi_event_ap_probe_req_rx_t *)data)->rssi : -128;
        int64_t t = now_ms();
        portENTER_CRITICAL(&s_lock);
        wifi_probe_note(&s_probe, rssi, t);
        portEXIT_CRITICAL(&s_lock);
        return;   // before s_st.gen and s_last_activity_ms: a neighbour's probes must not hold Wi-Fi mode on (D7)
    }
#endif
    portENTER_CRITICAL(&s_lock);
    if (id == WIFI_EVENT_AP_STACONNECTED) {
        s_st.clients++;
        s_st.joins++;
        s_join_ms = now_ms();   // Phase 4.4 (wifi_hint.h)
    } else if (id == WIFI_EVENT_AP_STADISCONNECTED) {
        if (s_st.clients > 0) {
            s_st.clients--;
        }
        s_st.leaves++;
        s_st.leave_reason = data ? ((const wifi_event_ap_stadisconnected_t *)data)->reason : -1;
    }
    s_st.gen++;
    portEXIT_CRITICAL(&s_lock);
    s_last_activity_ms = now_ms();
}

// The session password: 3 groups of 3 from 56 unambiguous characters (about 52 bits), drawn from the hardware RNG
// while the radio is on (it is then a true RNG; esp_random.h), with rejection sampling (no modulo bias).
static void make_password(char *out, size_t len)
{
    static const char alpha[] = "abcdefghijkmnpqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    const unsigned n = sizeof(alpha) - 1, lim = 256 - 256 % n;
    size_t k = 0;
    for (int i = 0; i < 9 && k + 2 < len; i++) {
        unsigned b;
        do {
            b = esp_random() & 0xFF;
        } while (b >= lim);
        out[k++] = alpha[b % n];
        if (i == 2 || i == 5) {
            out[k++] = '-';
        }
    }
    out[k] = '\0';
}

static esp_netif_t *s_netif;
static esp_event_handler_instance_t s_evt;
static bool s_wifi_inited, s_loop_created;

static void tear_down(void)
{
    if (s_wifi_inited) {
        esp_wifi_stop();
        esp_wifi_deinit();
        s_wifi_inited = false;
    }
    if (s_evt) {
        esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, s_evt);
        s_evt = NULL;
    }
    if (s_netif) {
        esp_netif_destroy_default_wifi(s_netif);
        s_netif = NULL;
    }
    if (s_loop_created) {
        esp_event_loop_delete_default();
        s_loop_created = false;
    }
}

// One active scan on the STA side (the hidden AP is up, so the radio is on), then wifi_chan.c's pick. The AP's own
// BSSID (ap_mac) is left out. Any failure keeps WIFI_CHAN_DEFAULT and sets *heard to -1. The records are read one
// at a time (esp_wifi_scan_get_ap_record frees each), and the rest of the list is cleared.
static int pick_channel(const uint8_t ap_mac[6], int *heard)
{
    static wifi_chan_seen_t seen[WIFI_SCAN_MAX];
    wifi_scan_config_t sc = { 0 };
    sc.show_hidden = true;           // a hidden network's traffic is still interference
    sc.scan_type = WIFI_SCAN_TYPE_ACTIVE;
    *heard = -1;
    if (esp_wifi_scan_start(&sc, true) != ESP_OK) {
        return WIFI_CHAN_DEFAULT;
    }
    int n = 0;
    static wifi_ap_record_t r;   // about 100 B: off the task's stack
    while (esp_wifi_scan_get_ap_record(&r) == ESP_OK) {
        if (n < WIFI_SCAN_MAX && memcmp(r.bssid, ap_mac, 6) != 0) {
            seen[n].channel = r.primary;
            seen[n].rssi = r.rssi;
            n++;
        }
    }
    esp_wifi_clear_ap_list();
    *heard = n;
    return wifi_chan_pick(seen, n);
}

static esp_err_t bring_up(char *ssid, size_t ssid_len, char *pw, size_t pw_len)
{
    esp_err_t err = ESP_OK;
    wifi_ap_opts_t o;
    wifi_mode_get_opts(&o);   // Phase 4.3: this session's AP link settings (0 = the default)
    if (!s_netif_ready) {   // lwIP and esp_netif: once per boot (esp_netif has no deinit)
        err = esp_netif_init();
        if (err != ESP_OK) {
            return err;
        }
        s_netif_ready = true;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK) {
        return err;
    }
    s_loop_created = true;
    s_netif = esp_netif_create_default_wifi_ap();
    if (s_netif == NULL) {
        return ESP_FAIL;
    }
    err = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL, &s_evt);
    if (err != ESP_OK) {
        return err;
    }
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    init.nvs_enable = 0;   // item 21: the driver stores nothing (no mode, no SSID, no password) in NVS
    // Phase 4.1: no A-MPDU receive (in session 20261025-085300 the PC went silent 0.4-2.3 s after each block-ack
    // session it opened, with a 64-frame window; a reorder queue also holds RX buffers), and capped dynamic buffers.
    init.ampdu_rx_enable = 0;
    init.dynamic_rx_buf_num = WIFI_RX_BUFS;
    init.dynamic_tx_buf_num = WIFI_TX_BUFS;
    if (o.ampdu_tx) {
        init.ampdu_tx_enable = o.ampdu_tx == 2;
    }
    bool ampdu_tx = init.ampdu_tx_enable != 0;
    err = esp_wifi_init(&init);
    if (err != ESP_OK) {
        return err;
    }
    s_wifi_inited = true;
    err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err == ESP_OK) {
        err = esp_wifi_set_mode(WIFI_MODE_APSTA);   // the STA side only scans (below); it never associates
    }
    uint8_t mac[6] = { 0 };
    if (err == ESP_OK) {
        err = esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    }
    snprintf(ssid, ssid_len, "Darkside-%02X%02X", mac[4], mac[5]);
    // First a hidden AP with a throwaway password: that turns the radio on, so the RNG is a true RNG for the real
    // password, and the radio scans for the quietest channel. Then the AP goes up visible, with the session password.
    wifi_config_t ap = { 0 };
    strlcpy((char *)ap.ap.ssid, ssid, sizeof(ap.ap.ssid));
    ap.ap.ssid_len = (uint8_t)strlen(ssid);
    ap.ap.channel = WIFI_CHAN_DEFAULT;
    ap.ap.max_connection = WIFI_MAX_STA;
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap.ap.ssid_hidden = 1;
    make_password((char *)ap.ap.password, sizeof(ap.ap.password));
    if (err == ESP_OK) {
        err = esp_wifi_set_config(WIFI_IF_AP, &ap);
    }
    if (err == ESP_OK) {
        err = esp_wifi_start();
    }
    int heard = -1;
    if (err == ESP_OK) {
        make_password(pw, pw_len);   // the radio is on now
        pick_channel(mac, &heard);   // Phase 4.4: telemetry only (aps_heard); the AP starts on the first vetted channel
        ap.ap.channel = o.channel ? o.channel : WIFI_CHAN_VETTED[0];   // Phase 4.3: or a set channel
        err = esp_wifi_stop();
    }
    if (err == ESP_OK) {
        err = esp_wifi_set_mode(WIFI_MODE_AP);
    }
    if (err == ESP_OK && o.proto) {
        err = esp_wifi_set_protocol(WIFI_IF_AP, o.proto);   // Phase 4.3: e.g. 802.11b/g only (no HT)
    }
    if (err == ESP_OK) {
        memset(ap.ap.password, 0, sizeof(ap.ap.password));
        strlcpy((char *)ap.ap.password, pw, sizeof(ap.ap.password));
        ap.ap.ssid_hidden = 0;
        if (o.beacon_tu) {
            ap.ap.beacon_interval = o.beacon_tu;
        }
        if (o.dtim) {
            ap.ap.dtim_period = o.dtim;
        }
        if (o.auth == 1) {
            ap.ap.authmode = WIFI_AUTH_WPA2_WPA3_PSK;   // PMF stays optional (pmf_cfg.required false)
        }
        err = esp_wifi_set_config(WIFI_IF_AP, &ap);
    }
    if (err == ESP_OK && (o.proto == 0 || (o.proto & WIFI_PROTOCOL_11N))) {
        // 20 MHz only: at 40 MHz the AP re-joined each station at 20 MHz a few seconds in (the PC reports the band
        // 40 MHz intolerant) and the wider channel overlaps more of a crowded 2.4 GHz band. (Without 11n the AP is
        // 20 MHz anyway.)
        err = esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT20);
    }
    int ch = ap.ap.channel;
    int auth = ap.ap.authmode, beacon = ap.ap.beacon_interval, dtim = ap.ap.dtim_period;
    memset(&ap, 0, sizeof(ap));
    if (err == ESP_OK) {
        err = esp_wifi_start();
    }
    // Phase 4.3: only after the start (esp_wifi.h). The PHY keeps a set value across sessions (seen: a later
    // session with the default still ran at the earlier value), so after any change the default is set back.
    static bool txpwr_changed;
    if (err == ESP_OK && (o.txpwr || txpwr_changed)) {
        err = esp_wifi_set_max_tx_power(o.txpwr ? o.txpwr : (int8_t)(CONFIG_ESP_PHY_MAX_WIFI_TX_POWER * 4));
        txpwr_changed = o.txpwr != 0;
    }
    if (err == ESP_OK && o.inactive_s) {
        err = esp_wifi_set_inactive_time(WIFI_IF_AP, o.inactive_s);
    }
#if CONFIG_LIFEPUCK_DEV_BUILD
    // Phase 5.0 (T3): the probe-request event, unmasked only for `wifi opt probes 1`. Set at every bring-up (whether
    // esp_wifi_init restores the IDF default mask is not documented), then read back for `wifi status` (event_mask).
    if (err == ESP_OK) {
        uint32_t m = UINT32_MAX;
        esp_wifi_set_event_mask(o.probes ? WIFI_EVENT_MASK_NONE : WIFI_EVENT_MASK_AP_PROBEREQRECVED);
        if (esp_wifi_get_event_mask(&m) != ESP_OK) {
            m = UINT32_MAX;
        }
        portENTER_CRITICAL(&s_lock);
        s_probe.mask = m;
        portEXIT_CRITICAL(&s_lock);
    }
#endif
    wifi_bandwidth_t bw = 0;
    int bw_mhz = esp_wifi_get_bandwidth(WIFI_IF_AP, &bw) != ESP_OK ? 0 : bw == WIFI_BW_HT20 ? 20 : 40;
    uint8_t proto = 0;
    int8_t txpwr = 0;
    uint16_t inactive = 0;
    if (esp_wifi_get_protocol(WIFI_IF_AP, &proto) != ESP_OK) {
        proto = 0;
    }
    if (esp_wifi_get_max_tx_power(&txpwr) != ESP_OK) {
        txpwr = 0;
    }
    if (esp_wifi_get_inactive_time(WIFI_IF_AP, &inactive) != ESP_OK) {
        inactive = 0;
    }
    portENTER_CRITICAL(&s_lock);
    s_st.channel = ch;
    s_st.aps_heard = heard;
    s_st.bw = bw_mhz;
    s_st.proto = proto;
    s_st.txpwr = txpwr;
    s_st.beacon_tu = beacon;
    s_st.dtim = dtim;
    s_st.inactive_s = inactive;
    s_st.auth = auth;
    s_st.ampdu_tx = ampdu_tx;
    portEXIT_CRITICAL(&s_lock);
    ESP_LOGI(TAG, "channel %d (%d networks heard), %d MHz, proto 0x%x, txpwr %d, beacon %d, dtim %d, inactive %u, "
             "auth %d, ampdu_tx %d", ch, heard, bw_mhz, proto, txpwr, beacon, dtim, inactive, auth, ampdu_tx);
    return err;
}

// Phase 4.4 (item 2, F2): the CHANNEL step's three driver calls, for wifi_step_run (wifi_step.h). Only wifi_task
// passes them. set_config keeps everything the AP runs with (SSID, password, auth, beacon) but the channel; the copy
// is cleared afterwards (it held the password).
static int step_op_stop(void *ctx)
{
    (void)ctx;
    return esp_wifi_stop();
}

static int step_op_set_config(void *ctx, int channel)
{
    (void)ctx;
    static wifi_config_t ap;   // off the task's stack
    esp_err_t err = esp_wifi_get_config(WIFI_IF_AP, &ap);
    if (err == ESP_OK) {
        ap.ap.channel = (uint8_t)channel;
        err = esp_wifi_set_config(WIFI_IF_AP, &ap);
    }
    memset(&ap, 0, sizeof(ap));
    return err;
}

static int step_op_start(void *ctx)
{
    (void)ctx;
    return esp_wifi_start();
}

static bool step_uploading(void)
{
    portENTER_CRITICAL(&s_lock);
    bool up = s_st.upload_slot != 0;
    portEXIT_CRITICAL(&s_lock);
    return up;
}

static void wifi_task(void *arg)
{
    char ssid[24], pw[16];
    display_lowmem(true);   // D7.1: the draw buffers' RAM goes to the radio first (false: the normal ones still work)
    esp_err_t err = bring_up(ssid, sizeof(ssid), pw, sizeof(pw));
    if (err == ESP_OK) {
        err = web_start();
    }
    if (err != ESP_OK) {
        char m[48];
        snprintf(m, sizeof(m), "start failed: %s", esp_err_to_name(err));
        ESP_LOGE(TAG, "%s", m);
        web_stop();
        tear_down();
        display_lowmem(false);
        memset(pw, 0, sizeof(pw));
        set_state(WIFI_FAILED, m);
        vTaskDelete(NULL);
        return;
    }
    // The captive portal's DNS: without it the page still works at 192.168.4.1, so a failure is shown, not fatal.
    esp_err_t derr = captive_start();
    if (derr != ESP_OK) {
        ESP_LOGW(TAG, "captive DNS not started: %s", esp_err_to_name(derr));
    }
    portENTER_CRITICAL(&s_lock);
    strlcpy(s_st.ssid, ssid, sizeof(s_st.ssid));
    strlcpy(s_st.password, pw, sizeof(s_st.password));
    s_st.dns_on = derr == ESP_OK;
    portEXIT_CRITICAL(&s_lock);
    memset(pw, 0, sizeof(pw));
    s_last_activity_ms = now_ms();
    set_state(WIFI_ON, "join, then open " WIFI_AP_IP);
    ESP_LOGI(TAG, "on: %s, heap %lu (min %lu)", ssid, (unsigned long)esp_get_free_heap_size(),
             (unsigned long)esp_get_minimum_free_heap_size());
    const char *why = NULL;
    bool failed = false;
    uint32_t dns_seen = 0;
    while (why == NULL) {
        vTaskDelay(pdMS_TO_TICKS(WIFI_POLL_MS));
        power_note_activity();   // auto-off is held while Wi-Fi mode is on (D7)
        wifi_mode_sample_heap();   // Phase 4.4: the session's heap minima
        uint32_t q = captive_queries();   // Phase 4.4: when a DNS query last came (wifi_hint.h)
        if (q != dns_seen) {
            dns_seen = q;
            s_dns_ms = now_ms();
        }
#if CONFIG_LIFEPUCK_DEV_BUILD
        if (s_kick_req) {   // Phase 4.4 (T9): every station deauthenticated (aid 0 = all), the puck's side of a drop
            s_kick_req = false;
            esp_err_t ke = esp_wifi_deauth_sta(0);
            ESP_LOGI(TAG, "wifi kick: every station deauthenticated: %s", esp_err_to_name(ke));
        }
#endif
        battery_state_t b;
        battery_get(&b);
        portENTER_CRITICAL(&s_lock);
        uint32_t limit = s_st.idle_limit_ms;
        portEXIT_CRITICAL(&s_lock);
        if (s_stop_req) {
            why = s_stop_why[0] ? s_stop_why : "stopped";
        } else if (now_ms() - s_last_activity_ms >= (int64_t)limit) {
            why = "idle timeout";
        } else if (power_is_soft_off()) {
            why = "soft-off";
        } else if (b.valid && b.percent <= WIFI_LOW_BATT_PCT) {
            why = "battery low";
        } else if (s_step_req) {   // Phase 4.4 (item 2): the CHANNEL item (wifi_step.h)
            s_step_req = false;
            if (!wifi_step_begin(step_uploading, images_writing, WIFI_CHAN_VETTED_N)) {
                portENTER_CRITICAL(&s_lock);
                s_st.channel_denied++;
                portEXIT_CRITICAL(&s_lock);
                ESP_LOGW(TAG, "channel step dropped: an upload or a slot write is open");
            } else {
                portENTER_CRITICAL(&s_lock);
                int next = wifi_chan_next(s_st.channel);
                portEXIT_CRITICAL(&s_lock);
                wifi_step_ops_t ops;   // set field by field: the wrappers' addresses are taken here only (F2)
                ops.stop = step_op_stop;
                ops.set_config = step_op_set_config;
                ops.start = step_op_start;
                ops.ctx = NULL;
                wifi_step_result_t r = wifi_step_run(&ops, next);
                why = wifi_step_fail_msg(r);
                wifi_step_end();
                if (why) {
                    failed = true;
                    ESP_LOGE(TAG, "channel step to %d failed at op %d", next, (int)r);
                } else {
                    portENTER_CRITICAL(&s_lock);
                    s_st.channel = next;
                    s_st.channel_steps++;
                    s_st.clients = 0;   // every station dropped with the AP; they rejoin
                    s_st.gen++;
                    portEXIT_CRITICAL(&s_lock);
                    ESP_LOGI(TAG, "channel step: now on %d", next);
                }
            }
        }
    }
    char m[48];
    snprintf(m, sizeof(m), "%s", why);
    set_state(WIFI_STOPPING, m);
    captive_stop();
    web_stop();
    tear_down();
    display_lowmem(false);   // the normal draw buffers again (false: the small one stays, and still works)
    power_note_activity();   // the auto-off countdown starts again from here
    ESP_LOGI(TAG, "off (%s): heap %lu, min %lu", m, (unsigned long)esp_get_free_heap_size(),
             (unsigned long)esp_get_minimum_free_heap_size());
    set_state(failed ? WIFI_FAILED : WIFI_OFF, m);   // Phase 4.4: a failed channel step shows WI-FI FAILED
    vTaskDelete(NULL);
}

bool wifi_mode_start(uint32_t idle_limit_ms)
{
    const char *refuse = NULL;
    battery_state_t b;
    battery_get(&b);
    portENTER_CRITICAL(&s_lock);
    wifi_state_t st = s_st.state;
    portEXIT_CRITICAL(&s_lock);
    if (st == WIFI_STARTING || st == WIFI_ON) {
        return true;
    }
    if (st == WIFI_STOPPING) {
        refuse = "still stopping";
    } else if (s_smoke_ran) {
        refuse = "wifi-smoke ran: reboot first";
    } else if (b.valid && b.percent <= WIFI_LOW_BATT_PCT) {
        refuse = "battery low";
    } else if (esp_get_free_heap_size() < WIFI_MIN_HEAP) {
        refuse = "low memory";
    }
    if (refuse) {
        set_state(st == WIFI_STOPPING ? st : WIFI_FAILED, refuse);
        return false;
    }
    uint32_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT);   // Phase 4.4
    portENTER_CRITICAL(&s_lock);
    s_st.idle_limit_ms = idle_limit_ms ? idle_limit_ms : WIFI_IDLE_MS;
    s_st.heap_at_start = esp_get_free_heap_size();
    s_st.ssid[0] = '\0';
    s_st.channel = s_st.aps_heard = s_st.bw = s_st.leave_reason = 0;   // Phase 4.1: this session's link record
    s_st.proto = s_st.txpwr = s_st.beacon_tu = s_st.dtim = s_st.inactive_s = s_st.auth = 0;   // Phase 4.3
    s_st.ampdu_tx = false;
    s_st.checks_ok = 0;
    s_st.joins = s_st.leaves = s_st.redirects = s_st.wrong_host = 0;
    s_st.dns_on = false;
    s_st.session++;   // Phase 4.4: this session's counters
    s_st.requests_session = 0;
    s_st.heap_min_session = s_st.heap_at_start;
    s_st.largest_min_session = largest;
    s_st.channel_steps = s_st.channel_denied = 0;
    s_st.uploads_session = 0;
    s_portal43 = s_opts.portal43 != 0;   // T2: fixed for the session (web.c reads it at its start too)
#if CONFIG_LIFEPUCK_DEV_BUILD
    memset(&s_probe, 0, sizeof(s_probe));   // Phase 5.0 (T3): this session's probe counters
    s_probe.mask = UINT32_MAX;              // until the bring-up reads it back
#endif
    portEXIT_CRITICAL(&s_lock);
    s_join_ms = s_dns_ms = 0;
    s_stop_req = false;
    s_stop_why[0] = '\0';
    s_step_req = false;   // Phase 4.4: no step carried over, and never a pending flag left from the last session
    wifi_step_session_start();
    s_ran = true;
    set_state(WIFI_STARTING, "starting");
    if (xTaskCreate(wifi_task, "wifi_mode", WIFI_TASK_STACK, NULL, 5, NULL) != pdPASS) {
        set_state(WIFI_FAILED, "no task");
        return false;
    }
    return true;
}

void wifi_mode_stop(const char *why)
{
    if (!wifi_mode_active()) {
        return;
    }
    strlcpy(s_stop_why, why ? why : "stopped", sizeof(s_stop_why));
    s_stop_req = true;
}
