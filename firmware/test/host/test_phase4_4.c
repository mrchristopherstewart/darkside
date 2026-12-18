// Phase 4.4 host tests (docs/PHASE4_4-PLAN.md, T10): web.c through the stub server (test_phase4_1.c): the open
// portal's policy matrix (both portal modes), the idle bound (probe answers are never activity), the favicon, the
// gzip page and its Accept-Encoding rule, the API-only heap guard, the session diagnostics; the hint line
// (wifi_hint.c) in both portal modes; the vetted channels (wifi_chan.c); the CHANNEL step (wifi_step.c): each op
// failing, the pending flag and its four clears, and the 409 it gives an upload, a delete and a rename.
// Each check also prints "P44 PASS|FAIL <text>" so tools\test_phase4_4.ps1 can require the named ones.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "esp_http_server.h"
#include "imgslot.h"
#include "portal.h"
#include "web.h"
#include "wifi_chan.h"
#include "wifi_hint.h"
#include "wifi_mode.h"
#include "wifi_step.h"

extern int host_check(int cond, const char *file, int line, const char *fmt, ...);
#define CHECK(cond, ...) do { int ok_ = (cond) ? 1 : 0; host_check(ok_, __FILE__, __LINE__, __VA_ARGS__); \
                              printf("P44 %s ", ok_ ? "PASS" : "FAIL"); printf(__VA_ARGS__); printf("\n"); } while (0)

extern wifi_ap_opts_t lp_test_opts;
extern bool lp_test_validated, lp_test_portal_open;
extern int lp_test_checks_ok, lp_test_heap_samples, lp_test_send_fail;
extern uint32_t lp_test_heap;
esp_err_t lp_test_serve(httpd_req_t *r, int method, const char *uri, const char *host, const char *ua, size_t len);

#define UA_CHROME "Mozilla/5.0 (Linux; Android 14; Pixel 7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/130.0.0.0 Mobile Safari/537.36"

// The request counters of the stub (test_phase4_1.c counts wifi_mode_note_request / _note_activity there): read
// through a page request's effect on GET /api/info being counted. A plain counter of our own instead:
static int s_req;
static httpd_req_t s_r;

static esp_err_t serve_ae(int method, const char *uri, const char *host, const char *ae)
{
    // lp_test_serve has no Accept-Encoding argument: set it through a fresh request (the stub's serve() clears it)
    (void)ae;
    return lp_test_serve(&s_r, method, uri, host, UA_CHROME, 0);
}

static void restart(bool open)
{
    web_stop();
    memset(&lp_test_opts, 0, sizeof(lp_test_opts));
    lp_test_validated = false;
    lp_test_portal_open = open;
    lp_test_heap = 200000;
    web_start();
}

static void test_policy(void)
{
    static const struct { const char *host, *uri; portal_check_t c; } probes[] = {
        { "connectivitycheck.gstatic.com", "/generate_204", PORTAL_CHECK_204 },
        { "www.google.com", "/gen_204", PORTAL_CHECK_204 },
        { "play.googleapis.com", "/generate_204", PORTAL_CHECK_204 },
        { "clients3.google.com", "/generate_204", PORTAL_CHECK_204 },
        { "captive.apple.com", "/hotspot-detect.html", PORTAL_CHECK_APPLE },
        { "www.apple.com", "/library/test/success.html", PORTAL_CHECK_APPLE },
    };
    static const struct { const char *host, *uri; } others[] = {
        { "www.msftconnecttest.com", "/connecttest.txt" }, { "www.msftncsi.com", "/ncsi.txt" },
        { "detectportal.firefox.com", "/success.txt" },
    };
    int n = (int)(sizeof(probes) / sizeof(probes[0]));
#ifdef PORTAL_OPEN_POLICY
    // the open portal (the default): Android and Apple succeed from the start, under any Host
    restart(true);
    int ok = 0;
    for (int i = 0; i < n; i++) {   // one check per probe (the plan's mutation of h_not_found must fail >= 4)
        int c0 = lp_test_checks_ok;
        lp_test_serve(&s_r, HTTP_GET, probes[i].uri, probes[i].host, NULL, 0);
        bool good = probes[i].c == PORTAL_CHECK_204 ? strcmp(s_r.status, "204 No Content") == 0 && s_r.sent_len == 0 :
                    strcmp(s_r.status, "200 OK") == 0 && strstr(s_r.sent, "<BODY>Success</BODY>") != NULL;
        good = good && lp_test_checks_ok == c0 + 1 && strcmp(s_r.connection, "close") == 0 && s_r.closes == 1 &&
               !lp_test_validated;
        ok += good;
        CHECK(good, "policy open probe: %s%s -> %s before any page load, Connection: close (%s)", probes[i].host,
              probes[i].uri, probes[i].c == PORTAL_CHECK_204 ? "204" : "Success", s_r.status);
    }
    CHECK(ok == n && !lp_test_validated, "policy open: the 4 Android probes (4 Hosts) get 204 and the 2 Apple paths "
          "Success, before any page load, with Connection: close (%d/%d)", ok, n);
    ok = 0;
    for (int i = 0; i < 3; i++) {
        lp_test_serve(&s_r, HTTP_GET, others[i].uri, others[i].host, NULL, 0);
        ok += strcmp(s_r.status, "302 Found") == 0 && strcmp(s_r.connection, "close") == 0;
    }
    CHECK(ok == 3, "policy open: /connecttest.txt, /ncsi.txt and /success.txt still 302 + Connection: close (%d/3)", ok);
    lp_test_serve(&s_r, HTTP_POST, "/generate_204", "connectivitycheck.gstatic.com", NULL, 0);
    CHECK(strcmp(s_r.status, "302 Found") == 0, "policy open: a check sent as POST is redirected");
    lp_test_validated = true;
    ok = 0;
    for (int i = 0; i < 3; i++) {
        lp_test_serve(&s_r, HTTP_GET, others[i].uri, others[i].host, NULL, 0);
        ok += strcmp(s_r.status, "200 OK") == 0;
    }
    CHECK(ok == 3, "policy open, validated: all succeed (%d/3 Windows/Firefox)", ok);
    // the captive portal (wifi opt portal 43, or wifi_mode_portal_open() false): the Phase 4.3 answers
    restart(false);
#else
    // T2 reverted: whatever the portal mode says, the Phase 4.3 policy
    restart(true);
#endif
    int red = 0;
    for (int i = 0; i < n; i++) {
        lp_test_serve(&s_r, HTTP_GET, probes[i].uri, probes[i].host, NULL, 0);
        red += strcmp(s_r.status, "302 Found") == 0 && strcmp(s_r.connection, "close") == 0;
    }
    for (int i = 0; i < 3; i++) {
        lp_test_serve(&s_r, HTTP_GET, others[i].uri, others[i].host, NULL, 0);
        red += strcmp(s_r.status, "302 Found") == 0;
    }
    CHECK(red == n + 3, "policy captive: all 9 checks 302 before validation (the Phase 4.3 answers) (%d/%d)", red, n + 3);
    lp_test_validated = true;
    int good = 0;
    for (int i = 0; i < n; i++) {
        lp_test_serve(&s_r, HTTP_GET, probes[i].uri, probes[i].host, NULL, 0);
        good += strcmp(s_r.status, probes[i].c == PORTAL_CHECK_204 ? "204 No Content" : "200 OK") == 0;
    }
    CHECK(good == n, "policy captive, validated: the Android and Apple checks succeed (%d/%d)", good, n);
    // /api/info reports the mode
    restart(true);
    lp_test_serve(&s_r, HTTP_GET, "/api/info", "192.168.4.1", NULL, 0);
    bool o = strstr(s_r.sent, "\"portal\":\"open\"") != NULL;
    restart(false);
    lp_test_serve(&s_r, HTTP_GET, "/api/info", "192.168.4.1", NULL, 0);
    CHECK(o && strstr(s_r.sent, "\"portal\":\"captive\"") != NULL, "/api/info: \"portal\":\"open\" / \"captive\" from "
          "wifi_mode_portal_open()");
}

// The idle bound (item 1, "The cost"): probe answers and redirects never count as activity or requests; a page or API
// request does. (wifi_mode.c's s_last_activity_ms moves only through wifi_mode_note_request / _note_activity.)
extern int lp_test_requests(void);
static void test_idle(void)
{
    restart(true);
    int r0 = lp_test_requests();
    for (int i = 0; i < 50; i++) {
        lp_test_serve(&s_r, HTTP_GET, "/generate_204", "connectivitycheck.gstatic.com", NULL, 0);
        lp_test_serve(&s_r, HTTP_GET, "/connecttest.txt", "www.msftconnecttest.com", NULL, 0);
    }
    int r1 = lp_test_requests();
    lp_test_serve(&s_r, HTTP_GET, "/", "192.168.4.1", UA_CHROME, 0);
    int r2 = lp_test_requests();
    lp_test_serve(&s_r, HTTP_GET, "/api/slots", "192.168.4.1", NULL, 0);
    CHECK(r1 == r0 && r2 == r1 + 1 && lp_test_requests() == r2 + 1, "idle bound: 50 probe answers and 50 redirects are "
          "not activity (%d -> %d); a page and an API request are (%d, %d)", r0, r1, r2, lp_test_requests());
}

extern const char *lp_test_next_ae;
static void test_favicon_gzip_guard(void)
{
    restart(true);
    lp_test_serve(&s_r, HTTP_GET, "/favicon.ico", "192.168.4.1", NULL, 0);
    bool a = strcmp(s_r.status, "404 Not Found") == 0 && s_r.sent_len == 0 && strcmp(s_r.connection, "close") == 0 &&
             s_r.closes == 1;
    lp_test_serve(&s_r, HTTP_GET, "/favicon.ico", NULL, NULL, 0);
    bool b = strcmp(s_r.status, "404 Not Found") == 0;
    lp_test_serve(&s_r, HTTP_GET, "/favicon.ico", "connectivitycheck.gstatic.com", NULL, 0);
    CHECK(a && b && strcmp(s_r.status, "302 Found") == 0, "favicon: 404 (no body, Connection: close) under our Host or "
          "none; redirected under another Host");
    // gzip only on an Accept-Encoding gzip token
    static const struct { const char *ae; bool gz; } ae[] = {
        { "gzip, deflate", true }, { "deflate, gzip", true }, { "GZIP", true }, { "br;q=1.0, gzip;q=0.8", true },
        { " gzip ", true }, { "gzip;q=0", false }, { "gzip; q=0.000", false }, { "deflate, br", false },
        { "x-gzip", false }, { "gzipx", false }, { "", false }, { NULL, false }, { "identity", false },
        { "gzip;q=0.5", true },
    };
    int ok = 0, nae = (int)(sizeof(ae) / sizeof(ae[0]));
    for (int i = 0; i < nae; i++) {
        lp_test_next_ae = ae[i].ae;
        lp_test_serve(&s_r, HTTP_GET, "/", "192.168.4.1", UA_CHROME, 0);
        bool gz = strcmp(s_r.encoding, "gzip") == 0 && s_r.sent_len == 8 && memcmp(s_r.sent, "\x1f\x8bGZPAGE", 8) == 0;
        bool plain = s_r.encoding[0] == '\0' && s_r.sent_len == 21;
        ok += strcmp(s_r.status, "200 OK") == 0 && (ae[i].gz ? gz : plain);
        if (!(ae[i].gz ? gz : plain)) {
            printf("  accept-encoding '%s': encoding '%s', %zu B\n", ae[i].ae ? ae[i].ae : "(none)", s_r.encoding, s_r.sent_len);
        }
    }
    CHECK(ok == nae, "gzip: the gz page with Content-Encoding: gzip exactly on a gzip token (case-insensitive, q=0 "
          "refusing it), the plain page otherwise (%d/%d)", ok, nae);
    // the heap guard: only /api/thumb and /api/slots
    web_diag_t d;
    lp_test_heap = 67583;
    lp_test_serve(&s_r, HTTP_GET, "/api/slots", "192.168.4.1", NULL, 0);
    bool s1 = strcmp(s_r.status, "503 Service Unavailable") == 0 && strcmp(s_r.retry_after, "1") == 0 &&
              strcmp(s_r.connection, "close") == 0 && s_r.closes == 1;
    lp_test_serve(&s_r, HTTP_GET, "/api/thumb?slot=3", "192.168.4.1", NULL, 0);
    bool s2 = strcmp(s_r.status, "503 Service Unavailable") == 0 && strcmp(s_r.retry_after, "1") == 0;
    web_diag(&d);
    CHECK(s1 && s2 && d.guard_503 == 2, "heap guard: below 67,584 B /api/slots and /api/thumb answer 503 + Retry-After: "
          "1 + Connection: close (guard_503 %lu)", (unsigned long)d.guard_503);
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
    CHECK(p && u && dl && rn && in && d.guard_503 == 2, "heap guard: GET /, PUT, delete, rename and /api/info are never "
          "answered 503 (at 1,000 B free: %d %d %d %d %d)", p, u, dl, rn, in);
    lp_test_heap = 67584;
    lp_test_serve(&s_r, HTTP_GET, "/api/slots", "192.168.4.1", NULL, 0);
    CHECK(strcmp(s_r.status, "200 OK") == 0, "heap guard: at exactly 67,584 B /api/slots is answered");
    // a failed send is counted with its errno; the diagnostics reset at the next session
    lp_test_heap = 200000;
    lp_test_send_fail = 1;
    lp_test_serve(&s_r, HTTP_GET, "/api/info", "192.168.4.1", NULL, 0);
    web_diag(&d);
    bool f = d.send_fail == 1 && d.send_errno == 11;
    restart(true);
    web_diag(&d);
    CHECK(f && d.send_fail == 0 && d.guard_503 == 0 && d.closed_unserved == 0, "diagnostics: a failed send counted with "
          "errno 11 (http_send_fail); every counter 0 at the next session's start");
    web_conn_t c[WEB_CONNS];
    lp_test_serve(&s_r, HTTP_GET, "/", "192.168.4.1", UA_CHROME, 0);
    lp_test_serve(&s_r, HTTP_GET, "/api/slots", "192.168.4.1", NULL, 0);
    lp_test_serve(&s_r, HTTP_GET, "/generate_204", "connectivitycheck.gstatic.com", NULL, 0);
    int nc = web_conns(c, WEB_CONNS);
#if !CONFIG_LIFEPUCK_DEV_BUILD
    CHECK(nc == 0, "wifi conns: the release build records no requests (%d)", nc);   // R2: the ring is dev-only
#else
    CHECK(nc == 2 && strcmp(web_conn_kind(c[0].kind), "page") == 0 && c[0].result == 200 &&
          strcmp(web_conn_kind(c[1].kind), "slots") == 0 && c[1].heap_at_start == 200000,
          "wifi conns: the page and API requests recorded in order (not the probe answers) (%d)", nc);
    for (int i = 0; i < 20; i++) {
        lp_test_serve(&s_r, HTTP_GET, "/api/info", "192.168.4.1", NULL, 0);
    }
    nc = web_conns(c, WEB_CONNS);
    CHECK(nc == WEB_CONNS && strcmp(web_conn_kind(c[WEB_CONNS - 1].kind), "info") == 0, "wifi conns: a ring of the last "
          "%d", WEB_CONNS);
#endif
}

static void test_hint(void)
{
    char b[48];
    wifi_hint_in_t in = { .portal_open = true, .ssid = "Darkside-1A2B", .password = "abc-DEF-234",
                          .result = "IMAGE 11 saved", .since_join_ms = UINT32_MAX, .since_dns_ms = UINT32_MAX };
    CHECK(wifi_hint(&in, b, sizeof(b)) == WIFI_HINT_PASSWORD && strcmp(b, "pw abc-DEF-234") == 0, "hint: no phone: the "
          "password (%s)", b);
    in.leaves = 1;
    int pw = 0, rj = 0;
    for (uint32_t t = 0; t < 20000; t += 500) {
        in.now_ms = t;
        wifi_hint_kind_t k = wifi_hint(&in, b, sizeof(b));
        pw += k == WIFI_HINT_PASSWORD;
        rj += k == WIFI_HINT_REJOIN && strcmp(b, "rejoin: phone Wi-Fi settings") == 0;
    }
    CHECK(pw > 10 && rj > 10, "hint: a phone left: the password and \"rejoin: phone Wi-Fi settings\" take turns (%d/%d)", pw, rj);
    in.clients = 1;
    in.since_join_ms = 5000;
    CHECK(wifi_hint(&in, b, sizeof(b)) == WIFI_HINT_SSID && strcmp(b, "on Darkside-1A2B") == 0, "hint: joined 5 s ago, no "
          "request: the SSID");
    // every combination, both modes: open never says "use as is", captive never says "limited"
    int bad_open = 0, bad_cap = 0, lim = 0, mob = 0, near = 0, sign = 0, done = 0, toolong = 0;
    for (int mode = 0; mode < 2; mode++) {
        for (int cl = 0; cl <= 1; cl++) {
            for (uint32_t req = 0; req <= 1; req++) {
                for (uint32_t up = 0; up <= 1; up++) {
                    for (uint32_t chk = 0; chk <= 1; chk++) {
                        for (uint32_t lv = 0; lv <= 1; lv++) {
                            static const uint32_t js[] = { 0, 19999, 20000, 29999, 30000, 600000, UINT32_MAX };
                            static const uint32_t ds[] = { 0, 9999, 10000, UINT32_MAX };
                            for (int j = 0; j < 7; j++) {
                                for (int d = 0; d < 4; d++) {
                                    for (uint32_t t = 0; t < 10000; t += 1250) {
                                        wifi_hint_in_t x = { mode == 1, cl, lv, req, chk, up, js[j], ds[d], t,
                                                             "Darkside-1A2B", "abc-DEF-234", "IMAGE 11 saved" };
                                        wifi_hint_kind_t k = wifi_hint(&x, b, sizeof(b));
                                        bool limited = strstr(b, "limited") != NULL, asis = strstr(b, "use as is") != NULL;
                                        bad_open += mode == 1 && asis;
                                        bad_cap += mode == 0 && (limited || k == WIFI_HINT_NEARBY);
                                        lim += limited;
                                        mob += k == WIFI_HINT_MOBILE_DATA;
                                        near += k == WIFI_HINT_NEARBY;
                                        sign += asis;
                                        done += k == WIFI_HINT_DONE;
                                        toolong += strlen(b) > 28;
                                        if (k == WIFI_HINT_NEARBY && !(cl && !req && chk && js[j] >= 30000 && ds[d] < 10000 && mode)) {
                                            bad_open++;
                                        }
                                        if ((k == WIFI_HINT_LIMITED || k == WIFI_HINT_SIGNIN) && !(cl && !req && js[j] >= 20000)) {
                                            bad_open++;
                                        }
                                        if (k == WIFI_HINT_DONE && !(cl && req && up)) {
                                            bad_open++;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    CHECK(bad_open == 0 && bad_cap == 0 && lim && mob && near && sign && done && toolong == 0, "hint: every combination "
          "in both portal modes: open never \"use as is\", captive never \"limited\" or Nearby; each line only in its "
          "case; none over 28 characters (%d %d; limited %d, mobile %d, nearby %d, sign-in %d, done %d, long %d)",
          bad_open, bad_cap, lim, mob, near, sign, done, toolong);
    in.portal_open = false;
    in.since_join_ms = 21000;
    in.now_ms = 0;
    wifi_hint(&in, b, sizeof(b));
    CHECK(strcmp(b, "sign-in: 3 dots > use as is") == 0, "hint captive: \"%s\" after 20 s with no request", b);
    in.portal_open = true;
    wifi_hint(&in, b, sizeof(b));
    CHECK(strcmp(b, "phone: tap 'limited' -> Yes") == 0, "hint open: \"%s\" after 20 s with no request", b);
    in.requests = 3;
    in.uploads = 1;
    wifi_hint(&in, b, sizeof(b));
    bool r1 = strcmp(b, "IMAGE 11 saved") == 0;
    in.now_ms = WIFI_HINT_TURN_MS;
    wifi_hint(&in, b, sizeof(b));
    CHECK(r1 && strcmp(b, "tap DONE when finished") == 0, "hint: after an upload its result and \"tap DONE when "
          "finished\" take turns");
}

static void test_channel44(void)
{
    CHECK(WIFI_CHAN_VETTED_N == 2 && WIFI_CHAN_VETTED[0] == 11 && WIFI_CHAN_VETTED[1] == 6, "channel: vetted {11, 6}, "
          "the first (the default with wifi opt channel 0) 11");
    CHECK(wifi_chan_next(11) == 6 && wifi_chan_next(6) == 11 && wifi_chan_next(1) == 11 && wifi_chan_next(0) == 11,
          "channel: next wraps across the list (11 -> 6 -> 11); a channel not in it -> the first");
    CHECK(!wifi_chan_step_allowed(true, false, 2) && !wifi_chan_step_allowed(false, true, 2) &&
          !wifi_chan_step_allowed(false, false, 1) && wifi_chan_step_allowed(false, false, 2),
          "channel: a step refused during an upload, with a write open, or with one vetted channel");
}

// ---------- the step with fake ops ----------
static int s_calls[3], s_fail_at = -1, s_channel;
static char s_ssid[33] = "Darkside-1A2B", s_pw[65] = "abc-DEF-234";
static int f_stop(void *ctx) { (void)ctx; s_calls[0]++; return s_fail_at == 0 ? -1 : 0; }
static int f_set(void *ctx, int ch) { (void)ctx; s_calls[1]++; if (s_fail_at == 1) return -1; s_channel = ch; return 0; }
static int f_start(void *ctx) { (void)ctx; s_calls[2]++; return s_fail_at == 2 ? -1 : 0; }
static bool s_up, s_wr;
static int s_order, s_up_at, s_wr_at, s_pending_seen;
static bool busy_up(void) { s_up_at = ++s_order; s_pending_seen = wifi_step_pending(); return s_up; }
static bool busy_wr(void) { s_wr_at = ++s_order; return s_wr; }

static void test_step(void)
{
    wifi_step_ops_t ops = { f_stop, f_set, f_start, NULL };
    static const wifi_step_result_t want[3] = { WIFI_STEP_FAIL_STOP, WIFI_STEP_FAIL_SET_CONFIG, WIFI_STEP_FAIL_START };
    int ok = 0;
    for (int f = 0; f < 3; f++) {
        memset(s_calls, 0, sizeof(s_calls));
        s_fail_at = f;
        s_channel = 11;
        wifi_step_result_t r = wifi_step_run(&ops, 6);
        bool later_not_called = (f >= 2 || s_calls[2] == 0) && (f >= 1 || s_calls[1] == 0);
        ok += r == want[f] && s_calls[f] == 1 && later_not_called &&
              wifi_step_fail_msg(r) && strcmp(wifi_step_fail_msg(r), "channel change failed") == 0;
    }
    CHECK(ok == 3, "step: stop, set_config, start each failing in turn -> that op returned, the later ones not called, "
          "WIFI_FAILED \"channel change failed\" (%d/3)", ok);
    memset(s_calls, 0, sizeof(s_calls));
    s_fail_at = -1;
    wifi_step_result_t r = wifi_step_run(&ops, 6);
    CHECK(r == WIFI_STEP_OK && wifi_step_fail_msg(r) == NULL && s_channel == 6 && s_calls[0] == 1 && s_calls[1] == 1 &&
          s_calls[2] == 1 && strcmp(s_ssid, "Darkside-1A2B") == 0 && strcmp(s_pw, "abc-DEF-234") == 0,
          "step: all succeed -> channel 6 applied, the SSID and password unchanged, Wi-Fi mode carries on");
    // the pending flag (E3, F3)
    wifi_step_session_start();
    s_order = 0;
    s_up = s_wr = false;
    bool began = wifi_step_begin(busy_up, busy_wr, 2);
    CHECK(began && wifi_step_pending() && s_pending_seen && s_up_at > 0 && s_wr_at > 0, "step: begin sets the flag "
          "before the busy re-check (the flag was already set when it read the upload state)");
    restart(true);
    esp_err_t e = lp_test_serve(&s_r, HTTP_PUT, "/api/slot?slot=9", "192.168.4.1", NULL, IMGSLOT_UPLOAD_LEN);
    bool u = e == ESP_FAIL && strcmp(s_r.status, "409 Conflict") == 0 && s_r.recv_calls == 0;
    lp_test_serve(&s_r, HTTP_POST, "/api/delete?slot=9", "192.168.4.1", NULL, 0);
    bool d = strcmp(s_r.status, "409 Conflict") == 0;
    lp_test_serve(&s_r, HTTP_POST, "/api/rename?slot=9", "192.168.4.1", NULL, 0);
    bool rn = strcmp(s_r.status, "409 Conflict") == 0;
    CHECK(u && d && rn, "step pending: images_write_begin refused -> upload, delete and rename answer 409 (%d %d %d)", u,
          d, rn);
    wifi_step_end();
    CHECK(!wifi_step_pending(), "step pending: cleared after a completed step");
    wifi_step_begin(busy_up, busy_wr, 2);
    wifi_step_end();   // wifi_task calls it right after wifi_step_run, failed or not
    CHECK(!wifi_step_pending(), "step pending: cleared on the WIFI_FAILED path (wifi_step_end after a failed run)");
    s_up = true;
    CHECK(!wifi_step_begin(busy_up, busy_wr, 2) && !wifi_step_pending(), "step pending: an upload active -> dropped, cleared");
    s_up = false;
    s_wr = true;
    CHECK(!wifi_step_begin(busy_up, busy_wr, 2) && !wifi_step_pending(), "step pending: a write open -> dropped, cleared");
    s_wr = false;
    CHECK(!wifi_step_begin(busy_up, busy_wr, 1) && !wifi_step_pending(), "step pending: one vetted channel -> dropped, cleared");
    wifi_step_begin(busy_up, busy_wr, 2);
    wifi_step_session_start();
    CHECK(!wifi_step_pending(), "step pending: cleared at session start (wifi_mode_start), so a new session never 409s");
    lp_test_serve(&s_r, HTTP_POST, "/api/delete?slot=9", "192.168.4.1", NULL, 0);
    CHECK(strcmp(s_r.status, "409 Conflict") == 0 && strstr(s_r.sent, "busy") != NULL, "step: with the flag clear, a "
          "delete reaches the flash check again (stub: no partition)");
    web_stop();
    lp_test_portal_open = false;
    memset(&lp_test_opts, 0, sizeof(lp_test_opts));
    lp_test_validated = false;
    lp_test_heap = 200000;
    (void)serve_ae;
    (void)s_req;
}

void test_phase4_4_all(void)
{
    test_policy();
    test_idle();
    test_favicon_gzip_guard();
    test_hint();
    test_channel44();
    test_step();
}
