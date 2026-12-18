// Phase 4.3 host tests (docs/PHASE4_3-BUILD.md): the captive portal's hybrid validation (portal.c: the check paths
// and their answers, the check hosts, the sign-in window test), the DNS policy (dns_reply_build_policy: check hosts
// answered, every other name REFUSED, the malformed still dropped), and web.c through the stub server
// (test_phase4_1.c): redirects before the user continues, POST /api/continue under the Host rule, the success answers
// after it, a page load in a real browser, Connection: close on redirects and answers, 7 sessions with the hooks,
// and the Phase 4.2 settings when wifi opt http old is set.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "dns_reply.h"
#include "esp_http_server.h"
#include "imgslot.h"
#include "portal.h"
#include "web.h"
#include "wifi_mode.h"

extern int host_check(int cond, const char *file, int line, const char *fmt, ...);
#define CHECK(cond, ...) host_check((cond) ? 1 : 0, __FILE__, __LINE__, __VA_ARGS__)

extern wifi_ap_opts_t lp_test_opts;
extern bool lp_test_validated;
extern int lp_test_checks_ok, lp_test_last_cfg_sockets, lp_test_last_cfg_hooks;
esp_err_t lp_test_serve(httpd_req_t *r, int method, const char *uri, const char *host, const char *ua, size_t len);

static const uint8_t IP[4] = { 192, 168, 4, 1 };
#define UA_CHROME  "Mozilla/5.0 (Linux; Android 14; Pixel 7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/130.0.0.0 Mobile Safari/537.36"
#define UA_WEBVIEW "Mozilla/5.0 (Linux; Android 14; Pixel 7 Build/AP2A; wv) AppleWebKit/537.36 (KHTML, like Gecko) Version/4.0 Chrome/130.0.0.0 Mobile Safari/537.36"
#define UA_IOS_CNA "Mozilla/5.0 (iPhone; CPU iPhone OS 17_5 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Mobile/15E148"
#define UA_SAFARI  "Mozilla/5.0 (iPhone; CPU iPhone OS 17_5 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.5 Mobile/15E148 Safari/604.1"

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

static size_t mk_query(uint8_t *q, const char *name, uint16_t qtype)
{
    static const uint8_t hdr[12] = { 0x12, 0x34, 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0 };
    memcpy(q, hdr, 12);
    size_t i = 12;
    const char *p = name;
    while (*p) {
        const char *dot = strchr(p, '.');
        size_t l = dot ? (size_t)(dot - p) : strlen(p);
        q[i++] = (uint8_t)l;
        memcpy(q + i, p, l);
        i += l;
        p += l + (dot ? 1 : 0);
    }
    q[i++] = 0;
    q[i++] = (uint8_t)(qtype >> 8);
    q[i++] = (uint8_t)qtype;
    q[i++] = 0;
    q[i++] = 1;
    return i;
}

static void test_portal_tables(void)
{
    static const struct { const char *uri; portal_check_t want; } paths[] = {
        { "/generate_204", PORTAL_CHECK_204 }, { "/gen_204", PORTAL_CHECK_204 }, { "/generate_204?x=1", PORTAL_CHECK_204 },
        { "/hotspot-detect.html", PORTAL_CHECK_APPLE }, { "/library/test/success.html", PORTAL_CHECK_APPLE },
        { "/connecttest.txt", PORTAL_CHECK_MSFT_CONNECT }, { "/ncsi.txt", PORTAL_CHECK_MSFT_NCSI },
        { "/success.txt", PORTAL_CHECK_FIREFOX }, { "/", PORTAL_CHECK_NONE }, { "/generate_2040", PORTAL_CHECK_NONE },
        { "/GENERATE_204", PORTAL_CHECK_NONE }, { "/generate_20", PORTAL_CHECK_NONE }, { "", PORTAL_CHECK_NONE },
        { "/api/info", PORTAL_CHECK_NONE }, { "/x/generate_204", PORTAL_CHECK_NONE },
    };
    int ok = 0, n = (int)(sizeof(paths) / sizeof(paths[0]));
    for (int i = 0; i < n; i++) {
        ok += portal_check_path(paths[i].uri) == paths[i].want;
    }
    CHECK(ok == n && portal_check_path(NULL) == PORTAL_CHECK_NONE, "portal: check paths classified (%d/%d)", ok, n);
    CHECK(portal_check_body(PORTAL_CHECK_204) == NULL && portal_check_body(PORTAL_CHECK_NONE) == NULL &&
          strcmp(portal_check_body(PORTAL_CHECK_MSFT_CONNECT), "Microsoft Connect Test") == 0 &&
          strcmp(portal_check_body(PORTAL_CHECK_MSFT_NCSI), "Microsoft NCSI") == 0 &&
          strcmp(portal_check_body(PORTAL_CHECK_FIREFOX), "success\n") == 0 &&
          strstr(portal_check_body(PORTAL_CHECK_APPLE), "<TITLE>Success</TITLE>") != NULL &&
          strcmp(portal_check_type(PORTAL_CHECK_APPLE), "text/html") == 0 &&
          strcmp(portal_check_type(PORTAL_CHECK_MSFT_NCSI), "text/plain") == 0,
          "portal: the success bodies and types each system expects");
    static const struct { const char *name; bool want; } hosts[] = {
        { "connectivitycheck.gstatic.com", true }, { "ConnectivityCheck.GStatic.COM", true }, { "www.google.com", true },
        { "captive.apple.com", true }, { "www.msftconnecttest.com", true }, { "detectportal.firefox.com", true },
        { "clients3.google.com", true }, { "example.com", false }, { "api.anthropic.com", false },
        { "www.microsoft.com", false }, { "connectivitycheck.gstatic.com.evil.example", false },
        { "xconnectivitycheck.gstatic.com", false }, { "connectivitycheck.gstatic.co", false }, { "", false },
        { "dns.msftncsi.com", false },
    };
    ok = 0;
    n = (int)(sizeof(hosts) / sizeof(hosts[0]));
    for (int i = 0; i < n; i++) {
        ok += portal_dns_host(hosts[i].name, strlen(hosts[i].name)) == hosts[i].want;
    }
    CHECK(ok == n && !portal_dns_host(NULL, 3), "portal: the check hosts, case-insensitive, exact names only (%d/%d)", ok, n);
    CHECK(portal_dns_host("www.google.comXYZ", 14) && !portal_dns_host("www.google.com", 13),
          "portal: the host test uses the given length, not a NUL");
    CHECK(portal_ua_is_signin_window(UA_WEBVIEW) && portal_ua_is_signin_window(UA_IOS_CNA) &&
          !portal_ua_is_signin_window(UA_CHROME) && !portal_ua_is_signin_window(UA_SAFARI) &&
          !portal_ua_is_signin_window(NULL) && !portal_ua_is_signin_window("python-urllib/3.12"),
          "portal: sign-in windows (Android WebView, iOS captive sheet) told from browsers");
}

static bool allow_all(const char *name, size_t len)
{
    (void)name;
    (void)len;
    return true;
}

static void test_dns_policy(void)
{
    uint8_t q[600], r[DNS_REPLY_MAX];
    bool refused = true;
    size_t n = mk_query(q, "connectivitycheck.gstatic.com", 1);
    size_t m = dns_reply_build_policy(q, n, r, sizeof(r), IP, portal_dns_host, &refused);
    CHECK(m == n + 16 && !refused && rd16(r + 2) == 0x8500 && rd16(r + 6) == 1 && memcmp(r + m - 4, IP, 4) == 0,
          "dns policy: a check host gets the A record (%zu B, flags 0x%04X)", m, rd16(r + 2));
    n = mk_query(q, "CAPTIVE.apple.com", 1);
    m = dns_reply_build_policy(q, n, r, sizeof(r), IP, portal_dns_host, &refused);
    CHECK(m == n + 16 && !refused, "dns policy: case does not matter");
    n = mk_query(q, "captive.apple.com", 28);
    m = dns_reply_build_policy(q, n, r, sizeof(r), IP, portal_dns_host, &refused);
    CHECK(m == n && !refused && rd16(r + 2) == 0x8500 && rd16(r + 6) == 0, "dns policy: AAAA of a check host: NODATA");
    static const char *other[] = { "example.com", "api.anthropic.com", "mtalk.google.com", "a.b.c.d.e.f",
                                   "connectivitycheck.gstatic.com.local", "" };
    int ok = 0;
    for (int i = 0; i < 6; i++) {
        n = mk_query(q, other[i], 1);
        refused = false;
        m = dns_reply_build_policy(q, n, r, sizeof(r), IP, portal_dns_host, &refused);
        ok += m == n && refused && rd16(r) == 0x1234 && rd16(r + 2) == (0x8000 | 0x0100 | DNS_RCODE_REFUSED) &&
              rd16(r + 4) == 1 && rd16(r + 6) == 0 && rd16(r + 8) == 0 && rd16(r + 10) == 0 && memcmp(r + 12, q + 12, n - 12) == 0;
    }
    CHECK(ok == 6, "dns policy: every other name REFUSED (RCODE 5, RD echoed, the question echoed, no records) (%d/6)", ok);
    // a label holding a '.' (so its dotted form would spell a check host) is not one
    uint8_t s[64];
    static const uint8_t hdr[12] = { 0x12, 0x34, 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0 };
    memcpy(s, hdr, 12);
    size_t k = 12;
    s[k++] = 17;
    memcpy(s + k, "captive.apple.com", 17);
    k += 17;
    s[k++] = 0;
    s[k++] = 0;
    s[k++] = 1;
    s[k++] = 0;
    s[k++] = 1;
    m = dns_reply_build_policy(s, k, r, sizeof(r), IP, portal_dns_host, &refused);
    CHECK(m == k && refused, "dns policy: one label 'captive.apple.com' (dots inside) is REFUSED");
    // the malformed are still dropped, not refused
    n = mk_query(q, "example.com", 1);
    CHECK(dns_reply_build_policy(q, n - 1, r, sizeof(r), IP, portal_dns_host, &refused) == 0,
          "dns policy: a truncated query is dropped");
    q[2] |= 0x80;
    CHECK(dns_reply_build_policy(q, n, r, sizeof(r), IP, portal_dns_host, &refused) == 0, "dns policy: a response is dropped");
    n = mk_query(q, "example.com", 1);
    CHECK(dns_reply_build_policy(q, n, r, n - 1, IP, portal_dns_host, &refused) == 0,
          "dns policy: a REFUSED that would not fit is dropped");
    // policy NULL = dns_reply_build (every name answered), and an allow-all policy the same
    uint8_t r2[DNS_REPLY_MAX];
    m = dns_reply_build_policy(q, n, r, sizeof(r), IP, NULL, NULL);
    size_t m2 = dns_reply_build(q, n, r2, sizeof(r2), IP);
    size_t m3 = dns_reply_build_policy(q, n, r2, sizeof(r2), IP, allow_all, &refused);
    CHECK(m == n + 16 && m2 == m && m3 == m && !refused && memcmp(r, r2, m) == 0,
          "dns policy: NULL policy = dns_reply_build = allow-all");
    // a fuzz: random bytes after a valid header never write past the reply buffer, refused or not
    uint32_t x = 0x43u;
    int bad = 0;
    for (int it = 0; it < 20000; it++) {
        size_t len = 12 + (x % 300);
        memcpy(q, hdr, 12);
        for (size_t i = 12; i < len; i++) {
            x = x * 1103515245u + 12345u;
            q[i] = (uint8_t)(x >> 16);
        }
        uint8_t big[DNS_REPLY_MAX + 8];
        memset(big, 0xA5, sizeof(big));
        size_t mm = dns_reply_build_policy(q, len, big, DNS_REPLY_MAX, IP, portal_dns_host, &refused);
        bad += mm > DNS_REPLY_MAX || big[DNS_REPLY_MAX] != 0xA5 || (mm && refused && mm > len);
    }
    CHECK(bad == 0, "dns policy: 20,000 random questions, no write past the reply, no reply longer than allowed (%d bad)", bad);
}

static void test_web_validation(void)
{
    httpd_req_t r;
    memset(&lp_test_opts, 0, sizeof(lp_test_opts));
    lp_test_validated = false;
    CHECK(web_start() == ESP_OK && lp_test_last_cfg_sockets == 7 && lp_test_last_cfg_hooks,
          "web 4.3: 7 sessions, LRU purge, the open / close hooks (%d)", lp_test_last_cfg_sockets);
    CHECK(web_open_sockets() == 0, "web 4.3: no session open at the start");
    // before the user continues: every check is redirected, with Connection: close, and the session closed
    static const char *checks[][2] = {
        { "connectivitycheck.gstatic.com", "/generate_204" }, { "www.google.com", "/gen_204" },
        { "captive.apple.com", "/hotspot-detect.html" }, { "www.msftconnecttest.com", "/connecttest.txt" },
        { "www.msftncsi.com", "/ncsi.txt" }, { "detectportal.firefox.com", "/success.txt" },
    };
    int ok = 0;
    for (int i = 0; i < 6; i++) {
        lp_test_serve(&r, HTTP_GET, checks[i][1], checks[i][0], UA_CHROME, 0);
        ok += strcmp(r.status, "302 Found") == 0 && strcmp(r.connection, "close") == 0 && r.closes == 1;
    }
    CHECK(ok == 6 && !lp_test_validated, "web 4.3: before Continue, the 6 checks get 302 + Connection: close + a close (%d)", ok);
    // the sign-in windows' page loads do not validate; the API Host rule holds for /api/continue
    lp_test_serve(&r, HTTP_GET, "/", "192.168.4.1", UA_WEBVIEW, 0);
    bool p1 = strcmp(r.status, "200 OK") == 0 && !lp_test_validated;
    lp_test_serve(&r, HTTP_GET, "/", "192.168.4.1", UA_IOS_CNA, 0);
    CHECK(p1 && strcmp(r.status, "200 OK") == 0 && !lp_test_validated,
          "web 4.3: the page in Android's sign-in window or iOS's captive sheet does not validate");
    esp_err_t e = lp_test_serve(&r, HTTP_POST, "/api/continue", "evil.example", UA_WEBVIEW, 0);
    CHECK(e == ESP_OK && strcmp(r.status, "403 Forbidden") == 0 && !lp_test_validated,
          "web 4.3: POST /api/continue with a foreign Host: 403, not validated");
    e = lp_test_serve(&r, HTTP_POST, "/api/continue", "192.168.4.1", UA_WEBVIEW, 7);
    CHECK(e == ESP_FAIL && strcmp(r.status, "400 Bad Request") == 0 && r.recv_calls == 0 && !lp_test_validated,
          "web 4.3: POST /api/continue with a body: 400, body unread, connection closed, not validated");
    e = lp_test_serve(&r, HTTP_GET, "/api/continue", "192.168.4.1", UA_WEBVIEW, 0);
    CHECK(strcmp(r.status, "302 Found") == 0 && !lp_test_validated, "web 4.3: GET /api/continue is not the button (302)");
    e = lp_test_serve(&r, HTTP_POST, "/api/continue", "192.168.4.1", UA_WEBVIEW, 0);
    CHECK(e == ESP_OK && strcmp(r.status, "200 OK") == 0 && strstr(r.sent, "\"validated\":true") && lp_test_validated,
          "web 4.3: POST /api/continue from 192.168.4.1: 200, validated");
    // after: the checks get their success answers
    int c0 = lp_test_checks_ok;
    lp_test_serve(&r, HTTP_GET, "/generate_204", "connectivitycheck.gstatic.com", NULL, 0);
    bool a = strcmp(r.status, "204 No Content") == 0 && r.sent_len == 0 && strcmp(r.connection, "close") == 0 && r.closes == 1;
    lp_test_serve(&r, HTTP_GET, "/gen_204?a=1", "www.google.com", NULL, 0);
    bool b = strcmp(r.status, "204 No Content") == 0 && r.sent_len == 0;
    lp_test_serve(&r, HTTP_GET, "/hotspot-detect.html", "captive.apple.com", NULL, 0);
    bool c = strcmp(r.status, "200 OK") == 0 && strcmp(r.type, "text/html") == 0 && strstr(r.sent, "<BODY>Success</BODY>");
    lp_test_serve(&r, HTTP_GET, "/connecttest.txt", "www.msftconnecttest.com", NULL, 0);
    bool d = strcmp(r.status, "200 OK") == 0 && r.sent_len == 22 && memcmp(r.sent, "Microsoft Connect Test", 22) == 0;
    lp_test_serve(&r, HTTP_GET, "/ncsi.txt", "www.msftncsi.com", NULL, 0);
    bool f = strcmp(r.status, "200 OK") == 0 && r.sent_len == 14 && memcmp(r.sent, "Microsoft NCSI", 14) == 0;
    lp_test_serve(&r, HTTP_GET, "/success.txt", "detectportal.firefox.com", NULL, 0);
    bool g = strcmp(r.status, "200 OK") == 0 && r.sent_len == 8 && memcmp(r.sent, "success\n", 8) == 0;
    CHECK(a && b && c && d && f && g && lp_test_checks_ok == c0 + 6,
          "web 4.3: validated: 204, 204, Apple Success, Microsoft Connect Test, Microsoft NCSI, success (%d %d %d %d %d %d)",
          a, b, c, d, f, g);
    // still redirected: a check sent as POST, any other unknown path, "/" under another name
    lp_test_serve(&r, HTTP_POST, "/generate_204", "connectivitycheck.gstatic.com", NULL, 0);
    bool h = strcmp(r.status, "302 Found") == 0;
    lp_test_serve(&r, HTTP_GET, "/favicon.ico", "192.168.4.1", NULL, 0);
    bool i2 = strcmp(r.status, "404 Not Found") == 0;   // Phase 4.4 (T4): the favicon under our Host is a 404 now
    lp_test_serve(&r, HTTP_GET, "/", "www.apple.com", NULL, 0);
    CHECK(h && i2 && strcmp(r.status, "302 Found") == 0 && lp_test_checks_ok == c0 + 6,
          "web 4.3: validated, a POST check, an unknown path and \"/\" under another name are still redirected");
    // the API's Host rule and validations are untouched by validation
    lp_test_serve(&r, HTTP_GET, "/api/info", "rebind.example", NULL, 0);
    bool w1 = strcmp(r.status, "403 Forbidden") == 0;
    e = lp_test_serve(&r, HTTP_PUT, "/api/slot?slot=19", "192.168.4.1", NULL, IMGSLOT_UPLOAD_LEN);
    CHECK(w1 && e == ESP_FAIL && strcmp(r.status, "400 Bad Request") == 0 && r.recv_calls == 0,
          "web 4.3: validated, the API still refuses a foreign Host (403) and slot 19 (400, body unread)");
    // a real browser's page load validates by itself
    lp_test_validated = false;
    lp_test_serve(&r, HTTP_GET, "/", "192.168.4.1", UA_CHROME, 0);
    bool v1 = lp_test_validated && strcmp(r.status, "200 OK") == 0;
    lp_test_validated = false;
    lp_test_serve(&r, HTTP_GET, "/", "192.168.4.1", NULL, 0);
    bool v2 = lp_test_validated;
    lp_test_validated = false;
    lp_test_serve(&r, HTTP_GET, "/", "connectivitycheck.gstatic.com", UA_CHROME, 0);
    CHECK(v1 && v2 && !lp_test_validated && strcmp(r.status, "302 Found") == 0,
          "web 4.3: the page in Chrome (or with no User-Agent) validates; \"/\" under another name does not");
    // a User-Agent longer than the read buffer is cut, and "; wv)" early in it is still seen
    static char longua[600];
    memset(longua, 'x', sizeof(longua) - 1);
    memcpy(longua, "Mozilla/5.0 (Linux; Android 14; Pixel 7 Build/AP2A; wv) ", 57);
    longua[sizeof(longua) - 1] = '\0';
    lp_test_serve(&r, HTTP_GET, "/", "192.168.4.1", longua, 0);
    CHECK(!lp_test_validated && strcmp(r.status, "200 OK") == 0, "web 4.3: a 599 B WebView User-Agent: cut, still a sign-in window");
    web_stop();
    CHECK(web_open_sockets() == -1, "web 4.3: stopped: web_open_sockets -1");
    // wifi opt http old: the Phase 4.2 settings (4 sessions, no Connection: close, no close)
    lp_test_opts.http_old = 1;
    CHECK(web_start() == ESP_OK && lp_test_last_cfg_sockets == 4, "web 4.3: http old: 4 sessions (%d)", lp_test_last_cfg_sockets);
    lp_test_serve(&r, HTTP_GET, "/generate_204", "connectivitycheck.gstatic.com", NULL, 0);
    CHECK(strcmp(r.status, "302 Found") == 0 && r.connection[0] == '\0' && r.closes == 0,
          "web 4.3: http old: the redirect keeps the connection (as Phase 4.2)");
    web_stop();
    memset(&lp_test_opts, 0, sizeof(lp_test_opts));
    lp_test_validated = false;
}

void test_phase4_3_all(void)
{
    test_portal_tables();
    test_dns_policy();
    test_web_validation();
}
