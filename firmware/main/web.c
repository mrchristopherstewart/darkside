// The phone page's HTTP server (web.h). The handlers run one at a time on the server's task, so they share one
// working buffer (allocated at web_start, freed at web_stop: no RAM while Wi-Fi mode is off).
#include "web.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sdkconfig.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "imgslot.h"
#include "imgupload.h"
#include "images.h"
#include "lwip/sockets.h"
#include "portal.h"
#include "wifi_mode.h"

static const char *TAG = "web";

#define WEB_BUF_LEN      (IMAGES_THUMB_LEN)   // 7,200 B: the thumbnail, the 4 KB upload chunks, the rename sector
#define WEB_CHUNK        4096
#define WEB_RECV_RETRIES 3                   // receive timeouts (5 s each) in a row before an upload is dropped

extern const char web_page_start[] asm("_binary_upload_html_start");
extern const char web_page_end[] asm("_binary_upload_html_end");
// Phase 4.4 (docs/PHASE4_4-PLAN.md item 3): the same page gzip-compressed at build time (main/CMakeLists.txt), sent to
// a browser that accepts gzip: about a third of the bytes on a slow phone link, so fewer sockets hold unacknowledged
// page data at once.
extern const char web_gz_start[] asm("_binary_upload_html_gz_start");
extern const char web_gz_end[] asm("_binary_upload_html_gz_end");
// Phase 4.4: below this much free heap /api/slots and /api/thumb answer 503 with Retry-After: 1 (the page retries);
// the page, uploads, deletes and renames never get a 503 for heap. Phase 5.0: G = 50,000 + T (T = 16,796 B, session
// 20261027-014232, ring 115-), rounded up to 1 KiB; any change is a one-constant commit under the full gate.
#define WEB_HEAP_GUARD   67584u
#define WEB_AE_MAX       96                  // the Accept-Encoding bytes read; longer is cut

static httpd_handle_t s_srv;
static uint8_t *s_buf;
// Phase 4.3: the server's sessions (open_fn / close_fn run on the server's task only), for `wifi status`
static volatile int s_open, s_peak;
static volatile uint32_t s_opened;
static bool s_old;   // wifi_ap_opts_t.http_old for this session: the Phase 4.2 server settings
static bool s_portal43;   // Phase 4.4: wifi opt portal 43 for this session (portal.h): the Phase 4.3 captive answers

// ---------- Phase 4.4 (docs/PHASE4_4-PLAN.md item 3): the session's diagnostics ----------
// Every response send's result is counted (a failure ends the connection mid-body: the browser sees a broken
// request). Each open session is remembered (open_fn / close_fn and the handlers all run on the server's task) so a
// session closed with nothing sent on it is counted too. Development builds keep the last WEB_CONNS page and API
// requests (`wifi conns`): when each started and ended, what it sent and the lowest free heap while it ran.
#define WEB_FDS 8   // more than WEB_SESSIONS: a session the server is closing can still be listed
enum { WK_PAGE, WK_INFO, WK_SLOTS, WK_THUMB, WK_UPLOAD, WK_DELETE, WK_RENAME, WK_CONTINUE };
static web_diag_t s_diag;
static int64_t s_t0_us;
static struct {
    int fd;           // 0: free
    uint32_t t_open;
    bool served;
} s_fds[WEB_FDS];
#if CONFIG_LIFEPUCK_DEV_BUILD
static web_conn_t s_conns[WEB_CONNS];
static uint32_t s_conn_n;               // requests recorded in this session
static web_conn_t *volatile s_cur;      // the request being served, or NULL
#endif

static uint32_t ms_now(void)
{
    return (uint32_t)((esp_timer_get_time() - s_t0_us) / 1000);
}

static int fd_slot(int fd)
{
    for (int i = 0; i < WEB_FDS; i++) {
        if (s_fds[i].fd == fd) {
            return i;
        }
    }
    return -1;
}

// The request being recorded ends (result: the HTTP status sent, negative if the send failed; 0: nothing sent).
static void rec_end(int result, size_t len)
{
#if CONFIG_LIFEPUCK_DEV_BUILD
    web_conn_t *c = s_cur;
    if (c) {
        uint32_t f = esp_get_free_heap_size();
        c->t_end = ms_now();
        c->bytes = (uint32_t)len;
        c->result = (int16_t)result;
        c->heap_min_during = f < c->heap_min_during ? f : c->heap_min_during;
        s_cur = NULL;
    }
#else
    (void)result;
    (void)len;
#endif
}

// A page or API request starts (after the Host rule): counted as activity, and recorded.
static void note(httpd_req_t *req, int kind)
{
    wifi_mode_note_request();
#if CONFIG_LIFEPUCK_DEV_BUILD
    rec_end(0, 0);   // one handler at a time: an earlier request that sent nothing ends here
    web_conn_t *c = &s_conns[s_conn_n++ % WEB_CONNS];
    int k = fd_slot(httpd_req_to_sockfd(req));
    memset(c, 0, sizeof(*c));
    c->kind = (uint8_t)kind;
    c->t_open = k >= 0 ? s_fds[k].t_open : 0;
    c->t_start = ms_now();
    c->heap_at_start = c->heap_min_during = esp_get_free_heap_size();
    s_cur = c;
#else
    (void)req;
    (void)kind;
#endif
}

// Any response's send result (the portal's answers as well): a failure counted, the session marked as answered.
static esp_err_t counted(httpd_req_t *req, esp_err_t e)
{
    int k = fd_slot(httpd_req_to_sockfd(req));
    if (k >= 0) {
        s_fds[k].served = true;
    }
    if (e != ESP_OK) {
        s_diag.send_fail++;
        s_diag.send_errno = errno;
    }
    return e;
}

// A page or API response was sent (code: its HTTP status, len: its body): counted, and the request's record closed.
static esp_err_t sent(httpd_req_t *req, int code, esp_err_t e, size_t len)
{
    counted(req, e);
    rec_end(e == ESP_OK ? code : -code, len);
    return e;
}

void web_note_heap(uint32_t free_now)
{
#if CONFIG_LIFEPUCK_DEV_BUILD
    web_conn_t *c = s_cur;   // read once: the server's task may close it meanwhile (a missed sample at worst)
    if (c && free_now < c->heap_min_during) {
        c->heap_min_during = free_now;
    }
#else
    (void)free_now;
#endif
}

void web_diag(web_diag_t *out)
{
    *out = s_diag;
}

int web_conns(web_conn_t *out, int max)
{
#if CONFIG_LIFEPUCK_DEV_BUILD
    uint32_t n = s_conn_n < WEB_CONNS ? s_conn_n : WEB_CONNS;
    int k = 0;
    for (uint32_t i = s_conn_n - n; i < s_conn_n && k < max; i++) {
        out[k++] = s_conns[i % WEB_CONNS];
    }
    return k;
#else
    (void)out;
    (void)max;
    return 0;
#endif
}

const char *web_conn_kind(int kind)
{
    static const char *const n[] = { "page", "info", "slots", "thumb", "upload", "delete", "rename", "continue" };
    return kind >= 0 && kind < (int)(sizeof(n) / sizeof(n[0])) ? n[kind] : "?";
}

// ---------- Phase 4.1: the captive portal (captive.c answers every DNS name with 192.168.4.1) ----------
// Every request the puck did not ask for goes to the page: a phone's connectivity check (Android /generate_204 and
// /gen_204, Apple /hotspot-detect.html, Windows /connecttest.txt and /ncsi.txt, Firefox /success.txt), any other
// unknown path (the 404 handler), and "/" asked for under any other host name. A redirect, not the page itself, so
// the phone sees a portal and the page always runs at the origin http://192.168.4.1. The API answers only to that
// host (or to a request with no Host header, which no browser sends): a page from another origin that a phone
// resolves to 192.168.4.1 (DNS rebinding) cannot reach it. Redirects and refusals are not activity (wifi_mode.h).
#define WEB_HOST_MAX 64
#define WEB_PORTAL   "http://" WIFI_AP_IP "/"
#define WEB_UA_MAX   200             // the User-Agent bytes read for the sign-in window test (portal.h); longer is cut
#define WEB_SESSIONS 7               // Phase 4.3: CONFIG_LWIP_MAX_SOCKETS (10) less the server's own 3
#define WEB_SESSIONS_OLD 4           // Phase 4.2's

// Phase 4.3: a response after which the connection is closed (Connection: close, then the server closes it once
// the handler returns): the portal's redirects and the checks' answers, so a phone's probes and its sign-in window
// do not keep idle sessions open.
static void close_after(httpd_req_t *req)
{
    if (s_old) {
        return;
    }
    httpd_resp_set_hdr(req, "Connection", "close");
}

static void close_now(httpd_req_t *req)
{
    if (!s_old) {
        httpd_sess_trigger_close(req->handle, httpd_req_to_sockfd(req));
    }
}

// The Host header: true if it is absent or names the puck (192.168.4.1, optionally :80), exactly as sent.
// A Host longer than WEB_HOST_MAX - 1 is not ours.
static bool host_is_ours(httpd_req_t *req)
{
    char h[WEB_HOST_MAX];
    size_t n = httpd_req_get_hdr_value_len(req, "Host");
    if (n == 0) {
        return true;
    }
    if (n >= sizeof(h) || httpd_req_get_hdr_value_str(req, "Host", h, sizeof(h)) != ESP_OK) {
        return false;
    }
    return strcmp(h, WIFI_AP_IP) == 0 || strcmp(h, WIFI_AP_IP ":80") == 0;
}

static esp_err_t send_redirect(httpd_req_t *req)
{
    wifi_mode_note_redirect();
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", WEB_PORTAL);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    close_after(req);
    httpd_resp_set_type(req, "text/html");
    counted(req, httpd_resp_sendstr(req, "<a href=\"" WEB_PORTAL "\">" WEB_PORTAL "</a>"));
    if (req->content_len > 0) {
        return ESP_FAIL;   // a body is never read: close instead
    }
    close_now(req);
    return ESP_OK;
}

// Phase 4.3 (portal.h): once validated, a connectivity check gets the answer its system expects.
static esp_err_t send_check_ok(httpd_req_t *req, portal_check_t c)
{
    wifi_mode_note_check_ok();
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    close_after(req);
    if (c == PORTAL_CHECK_204) {
        httpd_resp_set_status(req, "204 No Content");
        counted(req, httpd_resp_send(req, NULL, 0));
    } else {
        httpd_resp_set_status(req, "200 OK");
        httpd_resp_set_type(req, portal_check_type(c));
        counted(req, httpd_resp_sendstr(req, portal_check_body(c)));
    }
    if (req->content_len > 0) {
        return ESP_FAIL;
    }
    close_now(req);
    return ESP_OK;
}

// HTTPD_404_NOT_FOUND: no handler for this path (any method).
static esp_err_t h_not_found(httpd_req_t *req, httpd_err_code_t err)
{
    (void)err;
    // Phase 4.4: the browser's /favicon.ico under our host gets a plain 404 (a redirect made Chrome fetch the whole
    // page a second time as the icon); under any other name it is redirected as before.
    if (req->method == HTTP_GET && strncmp(req->uri, "/favicon.ico", 12) == 0 && (req->uri[12] == '\0' ||
            req->uri[12] == '?') && host_is_ours(req)) {
        httpd_resp_set_status(req, "404 Not Found");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        close_after(req);
        counted(req, httpd_resp_send(req, NULL, 0));
        if (req->content_len > 0) {
            return ESP_FAIL;
        }
        close_now(req);
        return ESP_OK;
    }
    portal_check_t c = portal_check_path(req->uri);
    if (c != PORTAL_CHECK_NONE && req->method == HTTP_GET &&
            ((portal_check_always_ok(c) && !s_portal43) || wifi_mode_validated())) {   // Phase 4.4: the open portal
        return send_check_ok(req, c);
    }
    return send_redirect(req);
}

// For each API handler, first: a foreign Host is refused (403), and its body (if any) is never read.
static bool api_host_ok(httpd_req_t *req)
{
    if (host_is_ours(req)) {
        return true;
    }
    wifi_mode_note_wrong_host();
    httpd_resp_set_status(req, "403 Forbidden");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    counted(req, httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"wrong host\"}"));
    return false;
}
#define API_HOST_CHECK(req) do { if (!api_host_ok(req)) { return (req)->content_len > 0 ? ESP_FAIL : ESP_OK; } } while (0)

static esp_err_t send_json(httpd_req_t *req, const char *status, const char *json)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return sent(req, atoi(status), httpd_resp_sendstr(req, json), strlen(json));
}

static esp_err_t send_error(httpd_req_t *req, const char *status, const char *why)
{
    char j[96];
    snprintf(j, sizeof(j), "{\"ok\":false,\"error\":\"%s\"}", why);
    send_json(req, status, j);
    return ESP_OK;
}

// The slot from "?slot=N" (1..18), as an index 0..17, or -1.
static int query_slot(httpd_req_t *req)
{
    char q[32], v[8];
    if (httpd_req_get_url_query_len(req) >= sizeof(q) || httpd_req_get_url_query_str(req, q, sizeof(q)) != ESP_OK ||
            httpd_query_key_value(q, "slot", v, sizeof(v)) != ESP_OK) {
        return -1;
    }
    return imgslot_parse_number(v);
}

// Phase 4.3: the page loaded in a real browser (not a sign-in window, portal.h) also validates the network.
static void page_validates(httpd_req_t *req)
{
    char ua[WEB_UA_MAX];
    size_t n = httpd_req_get_hdr_value_len(req, "User-Agent");
    bool have = false;
    if (n > 0) {
        esp_err_t e = httpd_req_get_hdr_value_str(req, "User-Agent", ua, sizeof(ua));   // cut at WEB_UA_MAX - 1
        have = e == ESP_OK || e == ESP_ERR_HTTPD_RESULT_TRUNC;
    }
    if (!portal_ua_is_signin_window(have ? ua : NULL)) {
        wifi_mode_set_validated();
    }
}

// A parameter at p (after a ';', up to end): true for q=0 (also 0., 0.0, 0.00, 0.000), the "not acceptable" weight.
static bool q_zero(const char *p, const char *end)
{
    p += strspn(p, " \t");
    if (end - p < 3 || (p[0] != 'q' && p[0] != 'Q') || p[1] != '=' || p[2] != '0') {
        return false;
    }
    p += 3;
    if (p < end && *p == '.') {
        p++;
        while (p < end && *p == '0') {
            p++;
        }
    }
    while (p < end && (*p == ' ' || *p == '\t')) {
        p++;
    }
    return p >= end || *p == ';';
}

// Phase 4.4: true if the Accept-Encoding header lists the gzip token (case-insensitive; "gzip;q=0" is not
// acceptable). Anything else, or no header, gets the plain page.
static bool accepts_gzip(httpd_req_t *req)
{
    char ae[WEB_AE_MAX];
    size_t n = httpd_req_get_hdr_value_len(req, "Accept-Encoding");
    if (n == 0) {
        return false;
    }
    esp_err_t e = httpd_req_get_hdr_value_str(req, "Accept-Encoding", ae, sizeof(ae));
    if (e != ESP_OK && e != ESP_ERR_HTTPD_RESULT_TRUNC) {
        return false;
    }
    for (const char *p = ae; *p;) {   // each comma-separated element: token [; param]...
        p += strspn(p, " \t,");
        const char *end = p + strcspn(p, ",");
        size_t tl = strcspn(p, " \t,;");
        bool gz = tl == 4 && (p[0] | 0x20) == 'g' && (p[1] | 0x20) == 'z' && (p[2] | 0x20) == 'i' && (p[3] | 0x20) == 'p';
        for (const char *q = p + tl; gz && q < end; q++) {
            if (*q == ';' && q_zero(q + 1, end)) {
                gz = false;
            }
        }
        if (gz) {
            return true;
        }
        p = end;
    }
    return false;
}

static esp_err_t h_page(httpd_req_t *req)
{
    if (!host_is_ours(req)) {
        return send_redirect(req);   // "/" under another host name (a portal check, a typed address)
    }
    note(req, WK_PAGE);
    page_validates(req);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (accepts_gzip(req)) {   // Phase 4.4
        httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
        size_t g = (size_t)(web_gz_end - web_gz_start);   // EMBED_FILES: no NUL added
        return sent(req, 200, httpd_resp_send(req, web_gz_start, (ssize_t)g), g);
    }
    size_t n = (size_t)(web_page_end - web_page_start - 1);   // EMBED_TXTFILES adds a NUL
    return sent(req, 200, httpd_resp_send(req, web_page_start, (ssize_t)n), n);
}

// POST /api/continue (Phase 4.3), no body: the page's "Continue in Chrome" button. From now on the connectivity
// checks get their success answers (portal.h), so the phone keeps the network and Chrome uses it.
static esp_err_t h_continue(httpd_req_t *req)
{
    API_HOST_CHECK(req);
    note(req, WK_CONTINUE);
    if (req->content_len != 0) {
        send_error(req, "400 Bad Request", "no body");
        return ESP_FAIL;
    }
    wifi_mode_set_validated();
    return send_json(req, "200 OK", "{\"ok\":true,\"validated\":true}");
}

static esp_err_t h_info(httpd_req_t *req)
{
    API_HOST_CHECK(req);
    note(req, WK_INFO);
    char j[192];
    snprintf(j, sizeof(j), "{\"slots\":%d,\"w\":%d,\"h\":%d,\"upload_len\":%d,\"band\":[%d,%d],\"name_max\":%d,"
             "\"thumb_w\":%d,\"format\":\"RGB565BE\",\"magic\":\"LPIM\",\"version\":%d,\"portal\":\"%s\"}", IMGSLOT_COUNT,
             IMGSLOT_W, IMGSLOT_H, IMGSLOT_UPLOAD_LEN, IMGSLOT_BAND_Y0, IMGSLOT_BAND_Y1, IMGSLOT_NAME_LEN - 1,
             IMAGES_THUMB_W, IMGSLOT_VERSION, wifi_mode_portal_open() ? "open" : "captive");   // Phase 4.4 (D2)
    return send_json(req, "200 OK", j);
}

// Phase 4.4: the API heap guard (WEB_HEAP_GUARD), for /api/slots and /api/thumb only: below it, 503 with
// Retry-After: 1 and the connection closed (the page tries again). True if it answered.
static bool heap_guarded(httpd_req_t *req)
{
    if (esp_get_free_heap_size() >= WEB_HEAP_GUARD) {
        return false;
    }
    s_diag.guard_503++;
    httpd_resp_set_hdr(req, "Retry-After", "1");
    close_after(req);
    send_json(req, "503 Service Unavailable", "{\"ok\":false,\"error\":\"low memory, try again\"}");
    close_now(req);
    return true;
}

static esp_err_t h_slots(httpd_req_t *req)
{
    API_HOST_CHECK(req);
    note(req, WK_SLOTS);
    if (heap_guarded(req)) {
        return ESP_OK;
    }
    images_json((char *)s_buf, WEB_BUF_LEN);
    return send_json(req, "200 OK", (const char *)s_buf);
}

static esp_err_t h_thumb(httpd_req_t *req)
{
    API_HOST_CHECK(req);
    note(req, WK_THUMB);
    if (heap_guarded(req)) {
        return ESP_OK;
    }
    int slot = query_slot(req);
    if (slot < 0) {
        return send_error(req, "400 Bad Request", "slot must be 1..18");
    }
    if (!images_thumb(slot, s_buf, WEB_BUF_LEN)) {
        return send_error(req, "404 Not Found", "no valid image in that slot");
    }
    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return sent(req, 200, httpd_resp_send(req, (const char *)s_buf, IMAGES_THUMB_LEN), IMAGES_THUMB_LEN);
}

static esp_err_t h_upload(httpd_req_t *req)
{
    API_HOST_CHECK(req);
    note(req, WK_UPLOAD);
    int slot = query_slot(req);
    if (slot < 0) {
        send_error(req, "400 Bad Request", "slot must be 1..18");
        return ESP_FAIL;   // the body is unread: close the connection
    }
    if (req->content_len != IMGSLOT_UPLOAD_LEN) {
        send_error(req, "400 Bad Request", "the body must be exactly 115264 bytes");
        return ESP_FAIL;
    }
    const imgup_flash_t *fl = images_flash_ops();
    if (fl == NULL || !images_write_begin(slot)) {
        send_error(req, "409 Conflict", fl ? "that slot is busy" : "no images partition");
        return ESP_FAIL;
    }
    static imgupload_t u;   // 148 B on the C3; one upload at a time (one handler at a time)
    imgupload_init(&u, fl);
    imgup_err_t e = imgupload_begin(&u, slot, req->content_len);
    size_t left = req->content_len;
    int timeouts = 0;
    bool conn_lost = false;
    while (left > 0 && e == IMGUP_OK) {
        if (wifi_mode_stopping()) {
            e = IMGUP_ERR_STATE;
            break;
        }
        int r = httpd_req_recv(req, (char *)s_buf, left < WEB_CHUNK ? left : WEB_CHUNK);
        if (r == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < WEB_RECV_RETRIES) {
            continue;
        }
        if (r <= 0) {
            conn_lost = true;
            e = IMGUP_ERR_LENGTH;
            break;
        }
        timeouts = 0;
        e = imgupload_feed(&u, s_buf, (uint32_t)r);
        left -= (size_t)r;
        wifi_mode_note_activity();
        wifi_mode_upload_progress(slot + 1, (int)((req->content_len - left) * 100 / req->content_len));
    }
    if (e == IMGUP_OK) {
        e = imgupload_finish(&u, s_buf, WEB_BUF_LEN);
    } else {
        imgupload_abort(&u);
    }
    bool erased = u.erased;
    images_write_end(slot);
    bool ok = e == IMGUP_OK && images_state(slot) == IMG_VALID;   // and once more through the map
    const char *why = e == IMGUP_ERR_HEADER ? imgslot_err_name(u.hdr_err) : e == IMGUP_OK ? "map check" :
                      imgupload_err_name(e);
    char msg[48];
    if (ok) {
        snprintf(msg, sizeof(msg), "IMAGE %d saved", slot + 1);
    } else {
        snprintf(msg, sizeof(msg), "IMAGE %d failed: %s", slot + 1, why);
    }
    wifi_mode_upload_done(slot + 1, ok, msg);
    ESP_LOGI(TAG, "%s (erased %d)", msg, erased);
    if (conn_lost) {
        return ESP_FAIL;
    }
    char j[128];
    if (ok) {
        snprintf(j, sizeof(j), "{\"ok\":true,\"slot\":%d,\"crc\":\"%08lX\"}", slot + 1, (unsigned long)u.hdr.pixel_crc);
        send_json(req, "200 OK", j);
        return ESP_OK;
    }
    snprintf(j, sizeof(j), "{\"ok\":false,\"slot\":%d,\"error\":\"%s\",\"erased\":%s}", slot + 1, why,
             erased ? "true" : "false");
    send_json(req, e == IMGUP_ERR_FLASH || e == IMGUP_ERR_VERIFY ? "500 Internal Server Error" : "400 Bad Request", j);
    return left > 0 ? ESP_FAIL : ESP_OK;
}

static esp_err_t h_delete(httpd_req_t *req)
{
    API_HOST_CHECK(req);
    note(req, WK_DELETE);
    int slot = query_slot(req);
    if (slot < 0 || req->content_len != 0) {
        send_error(req, "400 Bad Request", "slot must be 1..18, no body");
        return req->content_len ? ESP_FAIL : ESP_OK;
    }
    const imgup_flash_t *fl = images_flash_ops();
    if (fl == NULL || !images_write_begin(slot)) {
        return send_error(req, "409 Conflict", "that slot is busy");
    }
    imgup_err_t e = imgslot_delete(fl, slot);
    images_write_end(slot);
    if (e != IMGUP_OK) {
        return send_error(req, "500 Internal Server Error", imgupload_err_name(e));
    }
    char j[48];
    snprintf(j, sizeof(j), "{\"ok\":true,\"slot\":%d}", slot + 1);
    return send_json(req, "200 OK", j);
}

static esp_err_t h_rename(httpd_req_t *req)
{
    API_HOST_CHECK(req);
    note(req, WK_RENAME);
    int slot = query_slot(req);
    if (slot < 0 || req->content_len > IMGSLOT_NAME_LEN - 1) {
        send_error(req, "400 Bad Request", "slot must be 1..18, the name at most 23 bytes");
        return req->content_len ? ESP_FAIL : ESP_OK;
    }
    char name[IMGSLOT_NAME_LEN] = { 0 };
    size_t got = 0;
    while (got < req->content_len) {
        int r = httpd_req_recv(req, name + got, req->content_len - got);
        if (r <= 0) {
            return ESP_FAIL;
        }
        got += (size_t)r;
    }
    if (!imgslot_name_ok(name, got)) {
        return send_error(req, "400 Bad Request", "name: printable ASCII without \\\" \\\\ < > &");
    }
    const imgup_flash_t *fl = images_flash_ops();
    if (fl == NULL || !images_write_begin(slot)) {
        return send_error(req, "409 Conflict", "that slot is busy");
    }
    imgup_err_t e = imgslot_rename(fl, slot, name, got, s_buf);   // s_buf: the 4 KB header sector
    images_write_end(slot);
    if (e != IMGUP_OK) {
        return send_error(req, e == IMGUP_ERR_HEADER ? "404 Not Found" : "500 Internal Server Error",
                          imgupload_err_name(e));
    }
    char j[48];
    snprintf(j, sizeof(j), "{\"ok\":true,\"slot\":%d}", slot + 1);
    return send_json(req, "200 OK", j);
}

static esp_err_t on_open(httpd_handle_t hd, int sockfd)
{
    (void)hd;
    s_opened++;
    if (++s_open > s_peak) {
        s_peak = s_open;
    }
    int k = fd_slot(0);   // Phase 4.4: remembered until it closes (a full table: not counted)
    if (k >= 0 && sockfd != 0) {
        s_fds[k].fd = sockfd;
        s_fds[k].t_open = ms_now();
        s_fds[k].served = false;
    }
    wifi_mode_sample_heap();
    return ESP_OK;
}

static void on_close(httpd_handle_t hd, int sockfd)
{
    (void)hd;
    if (s_open > 0) {
        s_open--;
    }
    int k = fd_slot(sockfd);
    if (k >= 0 && sockfd != 0) {
        s_diag.closed_unserved += !s_fds[k].served;   // Phase 4.4: closed (an LRU purge, a timeout) with nothing sent
        s_fds[k].fd = 0;
    }
    close(sockfd);   // a close_fn closes the socket itself (esp_http_server.h)
}

int web_open_sockets(void)
{
    return s_srv ? s_open : -1;
}

void web_counts(uint32_t *opened, int *peak)
{
    *opened = s_opened;
    *peak = s_peak;
}

esp_err_t web_start(void)
{
    if (s_srv) {
        return ESP_OK;
    }
    s_buf = malloc(WEB_BUF_LEN);
    if (s_buf == NULL) {
        return ESP_ERR_NO_MEM;
    }
    wifi_ap_opts_t o;
    wifi_mode_get_opts(&o);
    s_old = o.http_old != 0;
    s_portal43 = !wifi_mode_portal_open();   // Phase 4.4: as the session's hint and page texts (wifi_mode.h)
    s_open = s_peak = 0;
    s_opened = 0;
    memset(&s_diag, 0, sizeof(s_diag));   // Phase 4.4: this session's diagnostics
    memset(s_fds, 0, sizeof(s_fds));
    s_t0_us = esp_timer_get_time();
#if CONFIG_LIFEPUCK_DEV_BUILD
    s_conn_n = 0;
    s_cur = NULL;
#endif
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    // Phase 4.3: 7 sessions (was 4): a phone's Chrome opens up to 6 connections to one host, and its sign-in window
    // may still hold some; with too few, each new connection purged one Chrome had just opened (docs/PHASE4_3-BUILD.md)
    cfg.max_open_sockets = s_old ? WEB_SESSIONS_OLD : WEB_SESSIONS;
    cfg.lru_purge_enable = true;     // a new connection closes the oldest instead of being refused
    cfg.max_uri_handlers = 8;
    cfg.open_fn = on_open;
    cfg.close_fn = on_close;
    esp_err_t err = httpd_start(&s_srv, &cfg);
    if (err != ESP_OK) {
        free(s_buf);
        s_buf = NULL;
        s_srv = NULL;
        return err;
    }
    static const httpd_uri_t uris[] = {
        { .uri = "/", .method = HTTP_GET, .handler = h_page },
        { .uri = "/api/info", .method = HTTP_GET, .handler = h_info },
        { .uri = "/api/slots", .method = HTTP_GET, .handler = h_slots },
        { .uri = "/api/thumb", .method = HTTP_GET, .handler = h_thumb },
        { .uri = "/api/slot", .method = HTTP_PUT, .handler = h_upload },
        { .uri = "/api/delete", .method = HTTP_POST, .handler = h_delete },
        { .uri = "/api/rename", .method = HTTP_POST, .handler = h_rename },
        { .uri = "/api/continue", .method = HTTP_POST, .handler = h_continue },
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]) && err == ESP_OK; i++) {
        err = httpd_register_uri_handler(s_srv, &uris[i]);
    }
    if (err == ESP_OK) {
        err = httpd_register_err_handler(s_srv, HTTPD_404_NOT_FOUND, h_not_found);   // Phase 4.1: the portal
    }
    if (err != ESP_OK) {
        web_stop();
    }
    return err;
}

void web_stop(void)
{
    if (s_srv) {
        httpd_stop(s_srv);   // waits for the server task (a running upload checks wifi_mode_stopping() per chunk)
        s_srv = NULL;
    }
    free(s_buf);
    s_buf = NULL;
}
