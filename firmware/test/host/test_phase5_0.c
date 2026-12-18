// Phase 5 batch 5.0 host tests (docs/PHASE5_0-PLAN.md rev 1.1, T5): the heap guard at its new boundary (67,584 B,
// through the stub server of test_phase4_1.c), the probe-request counters (wifi_probe.c), wifi_ap_opts_t's size with
// the probes byte, and Karen's 5.1 G3 case (game_set_life clears the burst continuation: PHASE5_1-RUNLIST amendment).
// Each check also prints "P50 PASS|FAIL <text>" so tools\test_phase5_0.ps1 can require the named ones and its
// mutations can find their failures.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "esp_http_server.h"
#include "game.h"
#include "imgslot.h"
#include "web.h"
#include "wifi_mode.h"
#include "wifi_probe.h"

extern int host_check(int cond, const char *file, int line, const char *fmt, ...);
#define CHECK(cond, ...) do { int ok_ = (cond) ? 1 : 0; host_check(ok_, __FILE__, __LINE__, __VA_ARGS__); \
                              printf("P50 %s ", ok_ ? "PASS" : "FAIL"); printf(__VA_ARGS__); printf("\n"); } while (0)

_Static_assert(sizeof(wifi_ap_opts_t) == 14, "wifi_ap_opts_t must stay 14 B (probes sits in the tail padding byte)");

extern wifi_ap_opts_t lp_test_opts;
extern bool lp_test_validated, lp_test_portal_open;
extern uint32_t lp_test_heap;
esp_err_t lp_test_serve(httpd_req_t *r, int method, const char *uri, const char *host, const char *ua, size_t len);

#define UA_CHROME "Mozilla/5.0 (Linux; Android 14; Pixel 7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/130.0.0.0 Mobile Safari/537.36"

static httpd_req_t s_r;

static void test_guard(void)
{
    web_stop();
    memset(&lp_test_opts, 0, sizeof(lp_test_opts));
    lp_test_validated = false;
    lp_test_portal_open = true;
    lp_test_heap = 200000;
    web_start();   // a fresh session: guard_503 0
    web_diag_t d;
    lp_test_heap = 67583;
    lp_test_serve(&s_r, HTTP_GET, "/api/slots", "192.168.4.1", NULL, 0);
    bool s1 = strcmp(s_r.status, "503 Service Unavailable") == 0 && strcmp(s_r.retry_after, "1") == 0 &&
              strcmp(s_r.connection, "close") == 0 && s_r.closes == 1;
    lp_test_serve(&s_r, HTTP_GET, "/api/thumb?slot=3", "192.168.4.1", NULL, 0);
    bool s2 = strcmp(s_r.status, "503 Service Unavailable") == 0 && strcmp(s_r.retry_after, "1") == 0 &&
              strcmp(s_r.connection, "close") == 0;
    web_diag(&d);
    CHECK(s1 && s2 && d.guard_503 == 2, "heap guard: below 67,584 B (at 67,583) /api/slots and /api/thumb answer 503 + "
          "Retry-After: 1 + Connection: close (guard_503 %lu)", (unsigned long)d.guard_503);
    lp_test_heap = 67584;
    lp_test_serve(&s_r, HTTP_GET, "/api/slots", "192.168.4.1", NULL, 0);
    bool a1 = strcmp(s_r.status, "200 OK") == 0;
    lp_test_serve(&s_r, HTTP_GET, "/api/thumb?slot=3", "192.168.4.1", NULL, 0);
    bool a2 = strcmp(s_r.status, "503 Service Unavailable") != 0;
    web_diag(&d);
    CHECK(a1 && a2 && d.guard_503 == 2, "heap guard: at exactly 67,584 B /api/slots is answered 200 and /api/thumb is "
          "not 503 (guard_503 still %lu)", (unsigned long)d.guard_503);
    lp_test_heap = 1000;
    lp_test_serve(&s_r, HTTP_GET, "/", "192.168.4.1", UA_CHROME, 0);
    bool p = strcmp(s_r.status, "200 OK") == 0;
    esp_err_t e = lp_test_serve(&s_r, HTTP_PUT, "/api/slot?slot=9", "192.168.4.1", NULL, IMGSLOT_UPLOAD_LEN);
    bool u = strcmp(s_r.status, "409 Conflict") == 0 && e == ESP_FAIL;   // past the guard: the stub's flash check
    lp_test_serve(&s_r, HTTP_POST, "/api/delete?slot=9", "192.168.4.1", NULL, 0);
    bool dl = strcmp(s_r.status, "409 Conflict") == 0;
    lp_test_serve(&s_r, HTTP_POST, "/api/rename?slot=9", "192.168.4.1", NULL, 0);
    bool rn = strcmp(s_r.status, "409 Conflict") == 0;
    lp_test_serve(&s_r, HTTP_GET, "/api/info", "192.168.4.1", NULL, 0);
    bool in = strcmp(s_r.status, "200 OK") == 0;
    web_diag(&d);
    CHECK(p && u && dl && rn && in && d.guard_503 == 2, "heap guard: never 503 for GET /, PUT, delete, rename and "
          "/api/info (at 1,000 B free: %d %d %d %d %d)", p, u, dl, rn, in);
    lp_test_heap = 200000;
    web_stop();
}

#if CONFIG_LIFEPUCK_DEV_BUILD   // R2: wifi_probe.c is dev-only (empty in a release build)
static void test_probe(void)
{
    wifi_probe_t p;
    memset(&p, 0, sizeof(p));
    wifi_probe_note(&p, -80, 100);
    bool a = p.rx == 1 && p.near == 0 && p.max_rssi == -80;
    wifi_probe_note(&p, -70, 200);    // exactly WIFI_PROBE_NEAR_DBM: near
    bool b = p.rx == 2 && p.near == 1 && p.near_ms == 200 && p.max_rssi == -70;
    wifi_probe_note(&p, -71, 300);    // one weaker: not near; the last near time stays
    bool c = p.rx == 3 && p.near == 1 && p.near_ms == 200 && p.max_rssi == -70;
    wifi_probe_note(&p, -45, 400);
    bool d = p.rx == 4 && p.near == 2 && p.near_ms == 400 && p.max_rssi == -45;
    wifi_probe_note(&p, -90, 500);
    bool e = p.rx == 5 && p.near == 2 && p.near_ms == 400 && p.max_rssi == -45;
    CHECK(WIFI_PROBE_NEAR_DBM == -70 && a && b && c && d && e, "probe: wifi_probe_note counts every probe, near at "
          "-70 dBm or stronger (-70 yes, -71 no), the last near time and the strongest RSSI (%d %d %d %d %d)",
          a, b, c, d, e);
    memset(&p, 0, sizeof(p));
    wifi_probe_note(&p, -95, 7);
    CHECK(p.rx == 1 && p.max_rssi == -95 && p.near == 0, "probe: the first probe sets the maximum even when weak "
          "(max_rssi %d, not 0)", p.max_rssi);
}
#endif

static void test_opts(void)
{
    CHECK(sizeof(wifi_ap_opts_t) == 14 && offsetof(wifi_ap_opts_t, probes) == 13, "opts: wifi_ap_opts_t is %u B with "
          "probes at offset %u (want 14 and 13: the tail padding byte)", (unsigned)sizeof(wifi_ap_opts_t),
          (unsigned)offsetof(wifi_ap_opts_t, probes));
}

// Karen's 5.1 gate, G3 (PHASE5_1-BUILD "T8 Karen"): deleting game_set_life's continuation clear (game.c) was not
// caught. A change 100 ms after a direct Set Life must start a new burst, so undo stops at the set value.
static void test_set_life_burst(void)
{
    game_t g;
    game_defaults(&g);
    game_set_start_life(&g, 0, 20);
    game_set_now_ms(&g, 0);
    game_change(&g, 0, 1);            // 21
    game_set_life(&g, 0, 30);         // the dev path: devcmd set life
    game_advance(&g, 100);
    game_set_now_ms(&g, 100);
    game_change(&g, 0, 1);            // 31, 100 ms later: within the burst window
    const game_hist_rec_t *r = game_hist_get(&g, game_hist_count(&g) - 1);
    int cont = r ? r->cont : -1;
    game_undo(&g);
    CHECK(cont == 0 && g.life[0] == 30 && game_hist_count(&g) == 1, "G3 set life: a change 100 ms after a direct Set Life "
          "starts a new burst (cont %d), so undo stops at the set value (life %d, records %d; want 30, 1)",
          cont, g.life[0], game_hist_count(&g));
}

void test_phase5_0_all(void)
{
    test_guard();
#if CONFIG_LIFEPUCK_DEV_BUILD
    test_probe();
#endif
    test_opts();
    test_set_life_burst();
}
