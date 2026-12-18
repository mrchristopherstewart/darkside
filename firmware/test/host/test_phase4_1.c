// Phase 4.1 host tests: the captive portal's DNS answer (dns_reply.c: well-formed queries, every truncation,
// compression pointers, reserved label types, over-long names, header refusals, a fuzz), the AP's channel pick
// (wifi_chan.c), and web.c's handlers through a stub esp_http_server (stubs/esp_http_server.h): the redirect of
// connectivity checks and unknown paths, the Host rule for "/" and the API, and that a refused upload's body is
// never read.
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dns_reply.h"
#include "esp_http_server.h"
#include "images.h"
#include "imgupload.h"
#include "web.h"
#include "wifi_chan.h"
#include "wifi_mode.h"
#include "wifi_step.h"

extern int host_check(int cond, const char *file, int line, const char *fmt, ...);
#define CHECK(cond, ...) host_check((cond) ? 1 : 0, __FILE__, __LINE__, __VA_ARGS__)

static const uint8_t IP[4] = { 192, 168, 4, 1 };

// ---------- DNS ----------
// A query for name (dotted) with qtype, class IN, RD set, id 0xBEEF. Returns its length.
static size_t mk_query(uint8_t *q, const char *name, uint16_t qtype)
{
    static const uint8_t hdr[12] = { 0xBE, 0xEF, 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0 };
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
    q[i++] = 1;   // IN
    return i;
}

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

static void test_dns_good(void)
{
    uint8_t q[600], r[DNS_REPLY_MAX];
    size_t n = mk_query(q, "connectivitycheck.gstatic.com", 1);
    size_t m = dns_reply_build(q, n, r, sizeof(r), IP);
    CHECK(m == n + 16, "dns A: reply %zu B = query %zu + 16", m, n);
    CHECK(rd16(r) == 0xBEEF, "dns A: the id is echoed");
    CHECK(rd16(r + 2) == 0x8500, "dns A: flags QR AA RD, NOERROR (0x%04X)", rd16(r + 2));
    CHECK(rd16(r + 4) == 1 && rd16(r + 6) == 1 && rd16(r + 8) == 0 && rd16(r + 10) == 0, "dns A: QD 1 AN 1 NS 0 AR 0");
    CHECK(memcmp(r + 12, q + 12, n - 12) == 0, "dns A: the question copied back byte for byte");
    static const uint8_t ans[16] = { 0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, DNS_REPLY_TTL_S, 0, 4, 192, 168, 4, 1 };
    CHECK(memcmp(r + n, ans, 16) == 0, "dns A: one A record 192.168.4.1, TTL %d, name = pointer to offset 12",
          DNS_REPLY_TTL_S);
    // RD clear stays clear
    q[2] = 0;
    m = dns_reply_build(q, n, r, sizeof(r), IP);
    CHECK(m == n + 16 && rd16(r + 2) == 0x8400, "dns A without RD: flags 0x8400 (0x%04X)", rd16(r + 2));
    // ANY is answered like A
    n = mk_query(q, "captive.apple.com", 255);
    CHECK(dns_reply_build(q, n, r, sizeof(r), IP) == n + 16 && rd16(r + 6) == 1, "dns ANY: answered with the A record");
    // AAAA, HTTPS (65), MX: NOERROR with no answer (NODATA), the question only
    static const uint16_t nodata[] = { 28, 65, 15, 16 };
    for (size_t k = 0; k < sizeof(nodata) / sizeof(nodata[0]); k++) {
        n = mk_query(q, "www.msftconnecttest.com", nodata[k]);
        m = dns_reply_build(q, n, r, sizeof(r), IP);
        CHECK(m == n && rd16(r + 6) == 0 && (rd16(r + 2) & 0x800F) == 0x8000, "dns type %u: NODATA (%zu B, AN %u)",
              nodata[k], m, rd16(r + 6));
    }
    // The root name (a single 0 byte)
    n = mk_query(q, "", 1);
    CHECK(n == 17 && dns_reply_build(q, n, r, sizeof(r), IP) == 33, "dns: the root name is answered");
    // EDNS: ARCOUNT 1 and an OPT record after the question are accepted and not echoed
    n = mk_query(q, "detectportal.firefox.com", 1);
    static const uint8_t opt[11] = { 0, 0, 41, 0x10, 0, 0, 0, 0, 0, 0, 0 };
    memcpy(q + n, opt, sizeof(opt));
    q[11] = 1;
    m = dns_reply_build(q, n + sizeof(opt), r, sizeof(r), IP);
    CHECK(m == n + 16 && rd16(r + 10) == 0, "dns EDNS: answered, the OPT record not echoed (AR %u)", rd16(r + 10));
}

static void test_dns_bad(void)
{
    uint8_t q[700], r[DNS_REPLY_MAX];
    size_t n = mk_query(q, "connectivitycheck.gstatic.com", 1);
    // every truncation of a good query is dropped
    int bad = 0;
    for (size_t k = 0; k < n; k++) {
        bad += dns_reply_build(q, k, r, sizeof(r), IP) != 0;
    }
    CHECK(bad == 0, "dns: all %zu truncations (0..%zu B) dropped (%d answered)", n, n - 1, bad);
    // header refusals
    struct { int off; uint8_t val; const char *what; } hb[] = {
        { 2, 0x81, "QR set (a response)" }, { 2, 0x09, "opcode 1 (IQUERY)" }, { 2, 0x11, "opcode 2 (STATUS)" },
        { 2, 0x21, "opcode 4 (NOTIFY)" }, { 2, 0x29, "opcode 5 (UPDATE)" }, { 5, 0, "QDCOUNT 0" }, { 5, 2, "QDCOUNT 2" },
        { 4, 1, "QDCOUNT 257" }, { 7, 1, "ANCOUNT 1" }, { 9, 1, "NSCOUNT 1" },
    };
    for (size_t k = 0; k < sizeof(hb) / sizeof(hb[0]); k++) {
        uint8_t c[600];
        memcpy(c, q, n);
        c[hb[k].off] = hb[k].val;
        CHECK(dns_reply_build(c, n, r, sizeof(r), IP) == 0, "dns: %s dropped", hb[k].what);
    }
    // class CH, class ANY
    uint8_t c[700];
    memcpy(c, q, n);
    c[n - 1] = 3;
    CHECK(dns_reply_build(c, n, r, sizeof(r), IP) == 0, "dns: class CH dropped");
    c[n - 1] = 255;
    CHECK(dns_reply_build(c, n, r, sizeof(r), IP) == 0, "dns: class ANY dropped");
    // compression pointers and the reserved label types, first and in the middle of the name
    static const uint8_t lt[] = { 0xC0, 0x80, 0x40 };
    for (size_t k = 0; k < sizeof(lt); k++) {
        memcpy(c, q, 12);
        size_t i = 12;
        c[i++] = lt[k];
        c[i++] = 0x0C;
        c[i++] = 0; c[i++] = 1; c[i++] = 0; c[i++] = 1;
        CHECK(dns_reply_build(c, i, r, sizeof(r), IP) == 0, "dns: a first label 0x%02X (pointer / reserved) dropped",
              lt[k]);
        i = 12;
        c[i++] = 3; memcpy(c + i, "www", 3); i += 3;
        c[i++] = (uint8_t)(lt[k] | 0x00);
        c[i++] = 12;
        c[i++] = 0; c[i++] = 1; c[i++] = 0; c[i++] = 1;
        CHECK(dns_reply_build(c, i, r, sizeof(r), IP) == 0, "dns: a pointer / reserved label 0x%02X after www dropped",
              lt[k]);
    }
    // the same bytes with enough after them that, read as a plain length, they would parse: still dropped
    for (size_t k = 0; k < sizeof(lt); k++) {
        memcpy(c, q, 12);
        size_t i = 12;
        int l = lt[k];
        c[i++] = (uint8_t)l;
        memset(c + i, 'p', (size_t)l);
        i += (size_t)l;
        c[i++] = 0; c[i++] = 0; c[i++] = 1; c[i++] = 0; c[i++] = 1;
        CHECK(i <= DNS_QUERY_MAX && dns_reply_build(c, i, r, sizeof(r), IP) == 0,
              "dns: a 0x%02X byte followed by %d bytes (a valid name if it were a length) dropped", lt[k], l);
    }
    // a pointer to itself (a loop if it were followed)
    memcpy(c, q, 12);
    c[12] = 0xC0; c[13] = 12; c[14] = 0; c[15] = 1; c[16] = 0; c[17] = 1;
    CHECK(dns_reply_build(c, 18, r, sizeof(r), IP) == 0, "dns: a self-pointing pointer dropped");
    // a label longer than what is left
    memcpy(c, q, 12);
    c[12] = 63; memset(c + 13, 'a', 10);
    CHECK(dns_reply_build(c, 23, r, sizeof(r), IP) == 0, "dns: a 63-byte label in a 23-byte packet dropped");
    // no terminating 0 before the end
    memcpy(c, q, n);
    CHECK(dns_reply_build(c, 12 + 1 + 17, r, sizeof(r), IP) == 0, "dns: a name with no final 0 dropped");
    // the longest name (255 bytes encoded) is answered; one byte more is dropped
    for (int extra = 0; extra < 2; extra++) {
        memcpy(c, q, 12);
        size_t i = 12;
        int left = 255 - 1 + extra;   // bytes before the final 0
        while (left > 0) {
            int l = left - 1 > 63 ? 63 : left - 1;
            if (l < 1) {
                l = 1;
            }
            c[i++] = (uint8_t)l;
            memset(c + i, 'x', (size_t)l);
            i += (size_t)l;
            left -= l + 1;
        }
        c[i++] = 0;
        size_t nlen = i - 12;
        c[i++] = 0; c[i++] = 1; c[i++] = 0; c[i++] = 1;
        size_t m = dns_reply_build(c, i, r, sizeof(r), IP);
        if (extra == 0) {
            CHECK(nlen == 255 && m == i + 16 && m <= DNS_REPLY_MAX, "dns: a 255-byte name answered (%zu B)", m);
        } else {
            CHECK(nlen == 256 && m == 0, "dns: a 256-byte name dropped (name %zu, reply %zu)", nlen, m);
        }
    }
    // a 63-byte label is fine, a 64-byte one is a reserved type (0x40)
    memcpy(c, q, 12);
    c[12] = 63; memset(c + 13, 'y', 63); c[76] = 0; c[77] = 0; c[78] = 1; c[79] = 0; c[80] = 1;
    CHECK(dns_reply_build(c, 81, r, sizeof(r), IP) == 81 + 16, "dns: a 63-byte label answered");
    c[12] = 64;
    CHECK(dns_reply_build(c, 81, r, sizeof(r), IP) == 0, "dns: a 64-byte label dropped");
    // sizes and arguments
    memcpy(c, q, n);
    memset(c + n, 0, sizeof(c) - n);
    CHECK(dns_reply_build(c, DNS_QUERY_MAX, r, sizeof(r), IP) == n + 16, "dns: a %d-byte datagram (padding) answered",
          DNS_QUERY_MAX);
    CHECK(dns_reply_build(c, DNS_QUERY_MAX + 1, r, sizeof(r), IP) == 0, "dns: %d bytes dropped", DNS_QUERY_MAX + 1);
    CHECK(dns_reply_build(q, n, r, n + 16, IP) == n + 16, "dns: a reply buffer of exactly the reply's size");
    CHECK(dns_reply_build(q, n, r, n + 15, IP) == 0, "dns: one byte short of the reply: dropped, nothing written past");
    CHECK(dns_reply_build(NULL, n, r, sizeof(r), IP) == 0 && dns_reply_build(q, n, NULL, sizeof(r), IP) == 0 &&
          dns_reply_build(q, n, r, sizeof(r), NULL) == 0, "dns: NULL arguments dropped");
}

// Random packets and random mutations of good ones: a reply is either nothing or well formed, never longer than
// the buffer, and never depends on bytes past the packet's length (changed below, the result must not change).
static uint32_t s_rnd = 12345;
static uint32_t rnd(void)
{
    s_rnd = s_rnd * 1103515245u + 12345u;
    return (s_rnd >> 16) & 0x7FFF;
}

static void test_dns_fuzz(void)
{
    uint8_t q[800], q2[800], r[DNS_REPLY_MAX + 8], r2[DNS_REPLY_MAX + 8];
    long answered = 0, bad = 0, deps = 0;
    static const char *names[] = { "a", "connectivitycheck.gstatic.com", "x.y.z", "captive.apple.com" };
    for (int it = 0; it < 200000; it++) {
        size_t n;
        if (it & 1) {
            n = rnd() % 600;
            for (size_t k = 0; k < n; k++) {
                q[k] = (uint8_t)rnd();
            }
            if (n >= 12 && (it & 2)) {     // make the header plausible half the time
                q[2] &= 0x01; q[3] = 0; q[4] = 0; q[5] = 1; q[6] = q[7] = q[8] = q[9] = 0;
            }
        } else {
            const char *nm = names[rnd() % 4];
            n = mk_query(q, nm, (uint16_t)(rnd() % 3 == 0 ? 28 : 1));
            int flips = 1 + rnd() % 4;
            for (int f = 0; f < flips; f++) {
                size_t at = rnd() % n;
                q[at] ^= (uint8_t)(1u << (rnd() % 8));
            }
            if (rnd() % 4 == 0) {
                n = rnd() % (n + 1);
            }
        }
        memset(r + DNS_REPLY_MAX, 0xA5, 8);
        size_t m = dns_reply_build(q, n, r, DNS_REPLY_MAX, IP);
        int canary = r[DNS_REPLY_MAX] == 0xA5 && r[DNS_REPLY_MAX + 7] == 0xA5;
        if (m) {
            answered++;
            if (m > DNS_REPLY_MAX || m < 12 + 5 || rd16(r) != rd16(q) || !(r[2] & 0x80) || rd16(r + 4) != 1 ||
                    rd16(r + 8) != 0 || rd16(r + 10) != 0 || m > n + 16) {
                bad++;
            }
        }
        if (!canary) {
            bad++;
        }
        memcpy(q2, q, n);
        for (size_t k = n; k < sizeof(q2); k++) {
            q2[k] = (uint8_t)rnd();
        }
        size_t m2 = dns_reply_build(q2, n, r2, DNS_REPLY_MAX, IP);
        if (m2 != m || (m && memcmp(r, r2, m) != 0)) {
            deps++;
        }
    }
    CHECK(bad == 0 && deps == 0 && answered > 1000, "dns fuzz: 200,000 packets, %ld answered, %ld malformed replies, "
          "%ld results that depended on bytes past the packet", answered, bad, deps);
}

// ---------- the channel ----------
static void test_channel(void)
{
    CHECK(wifi_chan_pick(NULL, 0) == 6, "channel: nothing heard -> 6");
    // Session 20261025-085300's PC scan (Windows signal % -> dBm about % / 2 - 100): ch 7 x4 (99, 88, 99, 88 %),
    // ch 4 (91 %), ch 6 (72 %). Channel 6 sits between them; 1 is the quietest.
    wifi_chan_seen_t s1[] = { { 7, -50 }, { 7, -56 }, { 7, -50 }, { 7, -56 }, { 4, -55 }, { 6, -64 } };
    uint32_t c1 = wifi_chan_score(s1, 6, 1), c6 = wifi_chan_score(s1, 6, 6), c11 = wifi_chan_score(s1, 6, 11);
    CHECK(wifi_chan_pick(s1, 6) == 1 && c1 < c11 && c11 < c6, "channel: the session's band -> 1 (scores 1:%u 6:%u 11:%u)",
          c1, c6, c11);
    wifi_chan_seen_t s2[] = { { 6, -40 } };
    CHECK(wifi_chan_pick(s2, 1) == 1, "channel: one network on 6 -> 1 (the tie with 11 goes to 1)");
    wifi_chan_seen_t s3[] = { { 1, -30 }, { 2, -40 } };
    CHECK(wifi_chan_pick(s3, 2) == 11 && wifi_chan_score(s3, 2, 6) == 60 && wifi_chan_score(s3, 2, 11) == 0,
          "channel: networks on 1 and 2 -> 11 (2 touches 6: 6 scores %u, 11 scores %u)", wifi_chan_score(s3, 2, 6),
          wifi_chan_score(s3, 2, 11));
    wifi_chan_seen_t s4[] = { { 1, -30 }, { 6, -30 }, { 11, -90 } };
    CHECK(wifi_chan_pick(s4, 3) == 11, "channel: strong on 1 and 6, weak on 11 -> 11");
    wifi_chan_seen_t d[] = { { 2, -30 } };
    CHECK(wifi_chan_score(d, 1, 6) == 70 && wifi_chan_score(d, 1, 7) == 0 && wifi_chan_score(d, 1, 1) == 280,
          "channel: weights by distance 4 / 5 / 1 = 1 / 0 / 4 (x70): %u %u %u", wifi_chan_score(d, 1, 6),
          wifi_chan_score(d, 1, 7), wifi_chan_score(d, 1, 1));
    wifi_chan_seen_t far[] = { { 1, -30 } };
    CHECK(wifi_chan_score(far, 1, 6) == 0, "channel: distance 5 adds nothing");
    wifi_chan_seen_t clamp[] = { { 6, 10 }, { 6, -127 }, { 0, -20 }, { 15, -20 }, { 200, -20 } };
    CHECK(wifi_chan_score(clamp, 5, 6) == 5 * 70, "channel: signal clamped to 0..70, channels 0 / 15 / 200 ignored (%u)",
          wifi_chan_score(clamp, 5, 6));
    wifi_chan_seen_t many[64];
    for (int i = 0; i < 64; i++) {
        many[i] = (wifi_chan_seen_t){ (uint8_t)(1 + i % 13), (int8_t)(-30 - i) };
    }
    int p = wifi_chan_pick(many, 64);
    CHECK(p == 1 || p == 6 || p == 11, "channel: always one of 1, 6, 11 (%d)", p);
}

// ---------- web.c through the stub server ----------
// The embedded page (EMBED_TXTFILES adds a NUL; web.c sends the bytes before it).
const char lp_test_page[] __asm__("_binary_upload_html_start") = "<html>the page</html>";
__asm__(".globl _binary_upload_html_end\n.set _binary_upload_html_end, _binary_upload_html_start + 22\n");
// Phase 4.4: the gzip-compressed page (EMBED_FILES: no NUL; here 8 stand-in bytes, the gzip magic first)
const char lp_test_page_gz[] __asm__("_binary_upload_html_gz_start") = "\x1f\x8bGZPAGE";
__asm__(".globl _binary_upload_html_gz_end\n.set _binary_upload_html_gz_end, _binary_upload_html_gz_start + 8\n");

static int s_requests, s_redirects, s_wrong_host, s_activity;
void wifi_mode_note_request(void) { s_requests++; }
void wifi_mode_note_activity(void) { s_activity++; }
void wifi_mode_note_redirect(void) { s_redirects++; }
void wifi_mode_note_wrong_host(void) { s_wrong_host++; }
void wifi_mode_upload_progress(int slot, int pct) { (void)slot; (void)pct; }
void wifi_mode_upload_done(int slot, bool ok, const char *msg) { (void)slot; (void)ok; (void)msg; }
bool wifi_mode_stopping(void) { return false; }
// Phase 4.3 (test_phase4_3.c reads and sets these through lp_test_*)
extern int lp_test_closes;
wifi_ap_opts_t lp_test_opts;
bool lp_test_validated;
int lp_test_checks_ok, lp_test_last_cfg_sockets, lp_test_last_cfg_hooks;
void wifi_mode_get_opts(wifi_ap_opts_t *o) { *o = lp_test_opts; }
void wifi_mode_set_validated(void) { lp_test_validated = true; }
bool wifi_mode_validated(void) { return lp_test_validated; }
void wifi_mode_note_check_ok(void) { lp_test_checks_ok++; }
// Phase 4.4 (test_phase4_4.c reads and sets these)
uint32_t lp_test_heap = 200000;
bool lp_test_portal_open;
int lp_test_heap_samples;
uint32_t esp_get_free_heap_size(void) { return lp_test_heap; }
void wifi_mode_sample_heap(void) { lp_test_heap_samples++; }
bool wifi_mode_portal_open(void) { return lp_test_portal_open; }
int images_json(char *buf, size_t len) { return snprintf(buf, len, "[]"); }
bool images_thumb(int slot, uint8_t *out, size_t len) { (void)slot; (void)out; (void)len; return false; }
// R2: while s_r2_fl is set, the images partition is that RAM copy (the upload tests), a slot is busy from begin to
// end as in images.c (a second begin is refused), and images_state reads the slot's header. Otherwise as before.
static uint8_t *s_r2_fl;
static bool s_r2_busy[IMGSLOT_COUNT];
static int s_r2_begins, s_r2_ends;
static int r2_erase(void *ctx, uint32_t off, uint32_t len)
{
    (void)ctx;
    if (off + len > IMGSLOT_PART_SIZE) {
        return -1;
    }
    memset(s_r2_fl + off, 0xFF, len);
    return 0;
}
static int r2_write(void *ctx, uint32_t off, const void *src, uint32_t len)
{
    (void)ctx;
    if (off + len > IMGSLOT_PART_SIZE) {
        return -1;
    }
    memcpy(s_r2_fl + off, src, len);
    return 0;
}
static int r2_read(void *ctx, uint32_t off, void *dst, uint32_t len)
{
    (void)ctx;
    if (off + len > IMGSLOT_PART_SIZE) {
        return -1;
    }
    memcpy(dst, s_r2_fl + off, len);
    return 0;
}
static const imgup_flash_t s_r2_ops = { r2_erase, r2_write, r2_read, NULL };
const void *images_flash_ops(void) { return s_r2_fl ? &s_r2_ops : NULL; }   // NULL: 409 "no images partition"
bool images_write_begin(int slot)   // Phase 4.4: as images.c (E3)
{
    if (!s_r2_fl) {
        return !wifi_step_pending();
    }
    if (slot < 0 || slot >= IMGSLOT_COUNT || s_r2_busy[slot] || wifi_step_pending()) {
        return false;
    }
    s_r2_busy[slot] = true;
    s_r2_begins++;
    return true;
}
void images_write_end(int slot)
{
    if (s_r2_fl && slot >= 0 && slot < IMGSLOT_COUNT && s_r2_busy[slot]) {
        s_r2_busy[slot] = false;
        s_r2_ends++;
    }
}
img_state_t images_state(int slot)
{
    imgslot_hdr_t h;
    if (!s_r2_fl || slot < 0 || slot >= IMGSLOT_COUNT) {
        return IMG_EMPTY;
    }
    const uint8_t *s = s_r2_fl + imgslot_offset(slot);
    return imgslot_decode(s, IMGSLOT_HDR_LEN, &h) == IMGSLOT_OK &&
           imgslot_check_pixels(&h, s + IMGSLOT_PIX_OFFSET, IMGSLOT_PIX_LEN) == IMGSLOT_OK ? IMG_VALID : IMG_EMPTY;
}

static int s_srv_up, s_n_uris;
int lp_test_closes;
static httpd_uri_t s_uris[16];
static httpd_err_handler_func_t s_404;
esp_err_t httpd_start(httpd_handle_t *handle, const httpd_config_t *config)
{
    lp_test_last_cfg_sockets = config->max_open_sockets;
    lp_test_last_cfg_hooks = config->open_fn != NULL && config->close_fn != NULL && config->lru_purge_enable;
    s_srv_up = 1;
    s_n_uris = 0;
    s_404 = NULL;
    *handle = &s_srv_up;
    return ESP_OK;
}
esp_err_t httpd_stop(httpd_handle_t handle) { (void)handle; s_srv_up = 0; return ESP_OK; }
esp_err_t httpd_register_uri_handler(httpd_handle_t handle, const httpd_uri_t *u)
{
    (void)handle;
    if (s_n_uris >= 16) {
        return ESP_FAIL;
    }
    s_uris[s_n_uris++] = *u;
    return ESP_OK;
}
esp_err_t httpd_register_err_handler(httpd_handle_t handle, httpd_err_code_t error, httpd_err_handler_func_t fn)
{
    (void)handle;
    if (error == HTTPD_404_NOT_FOUND) {
        s_404 = fn;
    }
    return ESP_OK;
}
esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *status) { snprintf(r->status, sizeof(r->status), "%s", status); return ESP_OK; }
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *type) { snprintf(r->type, sizeof(r->type), "%s", type); return ESP_OK; }
esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *field, const char *value)
{
    if (strcmp(field, "Location") == 0) {
        snprintf(r->location, sizeof(r->location), "%s", value);
    } else if (strcmp(field, "Cache-Control") == 0) {
        snprintf(r->cache, sizeof(r->cache), "%s", value);
    } else if (strcmp(field, "Connection") == 0) {
        snprintf(r->connection, sizeof(r->connection), "%s", value);
    } else if (strcmp(field, "Content-Encoding") == 0) {
        snprintf(r->encoding, sizeof(r->encoding), "%s", value);
    } else if (strcmp(field, "Retry-After") == 0) {
        snprintf(r->retry_after, sizeof(r->retry_after), "%s", value);
    }
    return ESP_OK;
}
int lp_test_send_fail;   // Phase 4.4: the next sends fail as a 5 s send timeout does (errno 11)
esp_err_t httpd_resp_send(httpd_req_t *r, const char *buf, ssize_t len)
{
    if (lp_test_send_fail > 0) {
        lp_test_send_fail--;
        errno = 11;
        r->sends++;
        return ESP_FAIL;
    }
    if (!r->status[0]) {
        strcpy(r->status, "200 OK");
    }
    size_t n = (size_t)len < sizeof(r->sent) ? (size_t)len : sizeof(r->sent);
    if (n) {
        memcpy(r->sent, buf, n);
    }
    r->sent_len = (size_t)len;
    r->sends++;
    return ESP_OK;
}
esp_err_t httpd_resp_sendstr(httpd_req_t *r, const char *str) { return httpd_resp_send(r, str, (ssize_t)strlen(str)); }
size_t httpd_req_get_url_query_len(httpd_req_t *r) { return r->query ? strlen(r->query) : 0; }
esp_err_t httpd_req_get_url_query_str(httpd_req_t *r, char *buf, size_t n)
{
    if (!r->query || strlen(r->query) >= n) {
        return ESP_FAIL;
    }
    strcpy(buf, r->query);
    return ESP_OK;
}
esp_err_t httpd_query_key_value(const char *qry, const char *key, char *val, size_t n)
{
    size_t kl = strlen(key);
    if (strncmp(qry, key, kl) != 0 || qry[kl] != '=' || strlen(qry + kl + 1) >= n) {
        return ESP_FAIL;
    }
    strcpy(val, qry + kl + 1);
    return ESP_OK;
}
static const char *req_hdr(httpd_req_t *r, const char *field)
{
    return strcmp(field, "Host") == 0 ? r->host : strcmp(field, "User-Agent") == 0 ? r->ua :
           strcmp(field, "Accept-Encoding") == 0 ? r->ae : NULL;
}
size_t httpd_req_get_hdr_value_len(httpd_req_t *r, const char *field)
{
    const char *v = req_hdr(r, field);
    return v ? strlen(v) : 0;
}
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *r, const char *field, char *val, size_t n)
{
    const char *v = req_hdr(r, field);
    if (!v || n == 0) {
        return ESP_FAIL;
    }
    snprintf(val, n, "%s", v);   // as the IDF: cut to the buffer, and say so
    return strlen(v) >= n ? ESP_ERR_HTTPD_RESULT_TRUNC : ESP_OK;
}
int httpd_req_to_sockfd(httpd_req_t *r) { (void)r; return 54; }
esp_err_t httpd_sess_trigger_close(httpd_handle_t handle, int sockfd)
{
    (void)handle;
    (void)sockfd;
    lp_test_closes++;
    return ESP_OK;
}
int httpd_req_recv(httpd_req_t *r, char *buf, size_t n)
{
    r->recv_calls++;
    if (r->on_recv) {
        r->on_recv(r);
    }
    if (r->timeouts > 0) {
        r->timeouts--;
        return HTTPD_SOCK_ERR_TIMEOUT;
    }
    size_t left = r->content_len - r->body_off;
    size_t k = left < n ? left : n;
    if (r->cut_at && r->body_off + k > r->cut_at) {
        k = r->cut_at - r->body_off;   // R2: what arrived before the connection dropped
    }
    if (k == 0 || !r->body) {
        return HTTPD_SOCK_ERR_FAIL;
    }
    memcpy(buf, r->body + r->body_off, k);
    r->body_off += k;
    return (int)k;
}

// Phase 4.3: serve() with a User-Agent, for test_phase4_3.c
esp_err_t lp_test_serve(httpd_req_t *r, int method, const char *uri, const char *host, const char *ua, size_t len);

static const httpd_uri_t *find_uri(const char *uri, int method)
{
    for (int i = 0; i < s_n_uris; i++) {
        if (strcmp(s_uris[i].uri, uri) == 0 && (int)s_uris[i].method == method) {
            return &s_uris[i];
        }
    }
    return NULL;
}

// What the server would do: the exact URI's handler, else the 404 handler. Returns the handler's result.
static const char *s_next_ua;   // Phase 4.3: the User-Agent for the next serve() (lp_test_serve)
const char *lp_test_next_ae;    // Phase 4.4: the Accept-Encoding for the next serve() (test_phase4_4.c)
int lp_test_requests(void) { return s_requests + s_activity; }   // Phase 4.4: activity of either kind
static esp_err_t serve(httpd_req_t *r, int method, const char *uri, const char *host, size_t content_len)
{
    memset(r, 0, sizeof(*r));
    r->ua = s_next_ua;
    s_next_ua = NULL;
    r->ae = lp_test_next_ae;
    lp_test_next_ae = NULL;
    r->method = method;
    snprintf(r->uri, sizeof(r->uri), "%s", uri);
    r->host = host;
    r->content_len = content_len;
    char path[128];
    snprintf(path, sizeof(path), "%s", uri);
    char *qm = strchr(path, '?');
    if (qm) {
        *qm = '\0';
        r->query = strchr(uri, '?') + 1;
    }
    const httpd_uri_t *u = find_uri(path, method);
    lp_test_closes = 0;
    esp_err_t e = u ? u->handler(r) : s_404 ? s_404(r, HTTPD_404_NOT_FOUND) : ESP_FAIL;
    r->closes = lp_test_closes;
    return e;
}

esp_err_t lp_test_serve(httpd_req_t *r, int method, const char *uri, const char *host, const char *ua, size_t len)
{
    s_next_ua = ua;
    return serve(r, method, uri, host, len);
}

static void test_web(void)
{
    CHECK(web_start() == ESP_OK && s_srv_up && s_n_uris == 8 && s_404 != NULL,
          "web: 8 URI handlers (Phase 4.3: /api/continue) and the 404 handler registered (%d)", s_n_uris);
    httpd_req_t r;
    // connectivity checks and unknown paths: 302 to http://192.168.4.1/, counted as redirects, not as requests
    static const struct { const char *host, *uri; } checks[] = {
        { "connectivitycheck.gstatic.com", "/generate_204" }, { "clients3.google.com", "/generate_204" },
        { "www.google.com", "/gen_204" }, { "captive.apple.com", "/hotspot-detect.html" },
        { "www.apple.com", "/library/test/success.html" }, { "www.msftconnecttest.com", "/connecttest.txt" },
        { "www.msftncsi.com", "/ncsi.txt" }, { "detectportal.firefox.com", "/success.txt" },
        { "example.com", "/favicon.ico" }, { "192.168.4.1", "/api/slots/../../x" }, { NULL, "/nothing" },
        { "192.168.4.1", "/API/INFO" }, { "example.com", "/index.html?a=b" },
    };
    int ok = 0, n = (int)(sizeof(checks) / sizeof(checks[0]));
    for (int i = 0; i < n; i++) {
        int req0 = s_requests, red0 = s_redirects;
        esp_err_t e = serve(&r, HTTP_GET, checks[i].uri, checks[i].host, 0);
        bool good = e == ESP_OK && strcmp(r.status, "302 Found") == 0 && strcmp(r.location, "http://192.168.4.1/") == 0 &&
                    strcmp(r.cache, "no-store") == 0 && s_requests == req0 && s_redirects == red0 + 1;
        ok += good;
        if (!good) {
            printf("  web redirect %s%s: %s -> %s\n", checks[i].host ? checks[i].host : "", checks[i].uri, r.status,
                   r.location);
        }
    }
    CHECK(ok == n, "web: %d of %d connectivity checks and unknown paths redirected to http://192.168.4.1/", ok, n);
    // an unknown path with a body: redirected and the connection closed (the body is never read)
    esp_err_t e = serve(&r, HTTP_POST, "/upload.php", "192.168.4.1", 5000);
    CHECK(e == ESP_FAIL && strcmp(r.status, "302 Found") == 0 && r.recv_calls == 0,
          "web: POST to an unknown path with a body: redirect, connection closed, body unread");
    // "/": the page for our host (or none), a redirect for any other name
    static const struct { const char *host; bool page; } pg[] = {
        { "192.168.4.1", true }, { "192.168.4.1:80", true }, { NULL, true }, { "connectivitycheck.gstatic.com", false },
        { "192.168.4.10", false }, { "192.168.4.1.evil.example", false }, { "192.168.4.1:8080", false },
        { " 192.168.4.1", false }, { "", true },
        { "a-host-name-that-is-longer-than-the-sixty-three-bytes-that-fit.example.com", false },
    };
    ok = 0;
    n = (int)(sizeof(pg) / sizeof(pg[0]));
    for (int i = 0; i < n; i++) {
        int req0 = s_requests, red0 = s_redirects;
        serve(&r, HTTP_GET, "/", pg[i].host, 0);
        bool page = strcmp(r.status, "200 OK") == 0 && r.sent_len == 21 && memcmp(r.sent, "<html>the page</html>", 21) == 0;
        bool red = strcmp(r.status, "302 Found") == 0 && strcmp(r.location, "http://192.168.4.1/") == 0;
        bool good = pg[i].page ? page && s_requests == req0 + 1 && s_redirects == red0
                               : red && s_requests == req0 && s_redirects == red0 + 1;
        ok += good;
        if (!good) {
            printf("  web / host '%s': %s (%zu B)\n", pg[i].host ? pg[i].host : "(none)", r.status, r.sent_len);
        }
    }
    CHECK(ok == n, "web: GET / serves the page for 192.168.4.1[:80] or no Host, redirects every other name (%d/%d)", ok, n);
    // the API: our host answers, a foreign one gets 403 and is not activity
    int req0 = s_requests, wh0 = s_wrong_host;
    serve(&r, HTTP_GET, "/api/info", "192.168.4.1", 0);
    CHECK(strcmp(r.status, "200 OK") == 0 && strstr(r.sent, "\"slots\":18") && s_requests == req0 + 1,
          "web: /api/info from 192.168.4.1 answered (%s)", r.status);
    static const char *api[] = { "/api/info", "/api/slots", "/api/thumb?slot=1" };
    ok = 0;
    for (int i = 0; i < 3; i++) {
        serve(&r, HTTP_GET, api[i], "rebind.example.com", 0);
        ok += strcmp(r.status, "403 Forbidden") == 0 && strstr(r.sent, "wrong host") != NULL;
    }
    CHECK(ok == 3 && s_requests == req0 + 1 && s_wrong_host == wh0 + 3,
          "web: GET API with a foreign Host: 403 wrong host x%d, not counted as requests", ok);
    e = serve(&r, HTTP_PUT, "/api/slot?slot=9", "evil.example", IMGSLOT_UPLOAD_LEN);
    CHECK(e == ESP_FAIL && strcmp(r.status, "403 Forbidden") == 0 && r.recv_calls == 0,
          "web: PUT /api/slot with a foreign Host: 403, connection closed, body never read (%d recv)", r.recv_calls);
    e = serve(&r, HTTP_POST, "/api/rename?slot=9", "evil.example", 4);
    CHECK(e == ESP_FAIL && strcmp(r.status, "403 Forbidden") == 0 && r.recv_calls == 0,
          "web: POST /api/rename with a foreign Host: 403, body never read");
    e = serve(&r, HTTP_POST, "/api/delete?slot=9", "evil.example", 0);
    CHECK(e == ESP_OK && strcmp(r.status, "403 Forbidden") == 0, "web: POST /api/delete with a foreign Host: 403");
    // our host: the Phase 4 checks still apply (exact slot numbers, exact upload length)
    e = serve(&r, HTTP_PUT, "/api/slot?slot=19", "192.168.4.1", IMGSLOT_UPLOAD_LEN);
    CHECK(e == ESP_FAIL && strcmp(r.status, "400 Bad Request") == 0 && r.recv_calls == 0,
          "web: PUT slot=19 from 192.168.4.1: 400, body unread");
    e = serve(&r, HTTP_PUT, "/api/slot?slot=9", "192.168.4.1", 1000);
    CHECK(e == ESP_FAIL && strcmp(r.status, "400 Bad Request") == 0, "web: PUT of 1000 B: 400 (exact length)");
    e = serve(&r, HTTP_PUT, "/api/slot?slot=9", "192.168.4.1", IMGSLOT_UPLOAD_LEN);
    CHECK(e == ESP_FAIL && strcmp(r.status, "409 Conflict") == 0 && r.recv_calls == 0,
          "web: a good PUT reaches the flash check (stub: no partition -> 409)");
    CHECK(s_activity == 0, "web: no redirect or refusal counted as activity (%d)", s_activity);
    web_stop();
    CHECK(!s_srv_up, "web: stopped");
}

void test_phase4_1_all(void)
{
    test_dns_good();
    test_dns_bad();
    test_dns_fuzz();
    test_channel();
    test_web();
}

// ---------- R2: uploads through web.c's PUT /api/slot (interrupted, oversize, timeouts, a second client) ----------
#define R2W(cond, ...) do { int ok_ = (cond) ? 1 : 0; host_check(ok_, __FILE__, __LINE__, __VA_ARGS__); \
                            printf("R2 %s ", ok_ ? "PASS" : "FAIL"); printf(__VA_ARGS__); printf("\n"); } while (0)

static uint8_t s_r2_body[IMGSLOT_UPLOAD_LEN], s_r2_old[IMGSLOT_UPLOAD_LEN];

static void r2_body(uint8_t *b, unsigned seed, const char *name)   // a valid upload body, as test_phase4.c makes one
{
    for (int i = 0; i < IMGSLOT_PIX_LEN; i++) {
        seed = seed * 1103515245u + 12345u;
        b[IMGSLOT_HDR_LEN + i] = (uint8_t)(seed >> 16);
    }
    imgslot_hdr_t h = { IMGSLOT_BAND_Y0, IMGSLOT_BAND_Y1, 0, 0x05070D, imgslot_crc32(0, b + IMGSLOT_HDR_LEN, IMGSLOT_PIX_LEN),
                        { 0 } };
    snprintf(h.name, sizeof(h.name), "%s", name);
    imgslot_encode(&h, b);
}

static bool r2_slot_is(int slot, const uint8_t *b)   // the slot holds exactly this body, and decodes as valid
{
    const uint8_t *s = s_r2_fl + imgslot_offset(slot);
    return images_state(slot) == IMG_VALID && memcmp(s, b, IMGSLOT_HDR_LEN) == 0 &&
           memcmp(s + IMGSLOT_PIX_OFFSET, b + IMGSLOT_HDR_LEN, IMGSLOT_PIX_LEN) == 0;
}

// One PUT /api/slot?slot=<n> with content length len (the body, cut and timeouts as given).
static esp_err_t r2_put(httpd_req_t *r, int slot1, const uint8_t *body, size_t len, size_t cut, int timeouts,
                        void (*on_recv)(httpd_req_t *))
{
    char uri[48];
    snprintf(uri, sizeof(uri), "/api/slot?slot=%d", slot1);
    memset(r, 0, sizeof(*r));
    r->method = HTTP_PUT;
    snprintf(r->uri, sizeof(r->uri), "%s", uri);
    r->host = "192.168.4.1";
    r->query = strchr(r->uri, '?') + 1;
    r->content_len = len;
    r->body = body;
    r->cut_at = cut;
    r->timeouts = timeouts;
    r->on_recv = on_recv;
    const httpd_uri_t *u = find_uri("/api/slot", HTTP_PUT);
    lp_test_closes = 0;
    esp_err_t e = u ? u->handler(r) : ESP_FAIL;
    r->closes = lp_test_closes;
    return e;
}

// The second client: while the first upload is in its body, another PUT for the same slot arrives.
static httpd_req_t s_r2_second;
static esp_err_t s_r2_second_e;
static int s_r2_second_runs;
static void r2_second_client(httpd_req_t *first)
{
    (void)first;
    if (s_r2_second_runs++ != 5) {   // once, a few chunks into the first upload
        return;
    }
    s_r2_second_e = r2_put(&s_r2_second, 4, s_r2_old, IMGSLOT_UPLOAD_LEN, 0, 0, NULL);
}

void test_r2_upload_web(void)
{
    httpd_req_t r;
    memset(&lp_test_opts, 0, sizeof(lp_test_opts));
    s_r2_fl = malloc(IMGSLOT_PART_SIZE);
    R2W(s_r2_fl != NULL, "upload: the RAM flash (%u bytes) allocated", (unsigned)IMGSLOT_PART_SIZE);
    if (s_r2_fl == NULL) {
        return;
    }
    memset(s_r2_fl, 0xFF, IMGSLOT_PART_SIZE);
    memset(s_r2_busy, 0, sizeof(s_r2_busy));
    web_start();

    // A good upload, through the handler: 200, the slot valid, begin and end once each.
    r2_body(s_r2_old, 3, "Old");
    esp_err_t e = r2_put(&r, 4, s_r2_old, IMGSLOT_UPLOAD_LEN, 0, 0, NULL);
    R2W(e == ESP_OK && strcmp(r.status, "200 OK") == 0 && strstr(r.sent, "\"ok\":true") && r2_slot_is(3, s_r2_old) &&
        s_r2_begins == 1 && s_r2_ends == 1, "upload: a good PUT: 200, IMAGE 4 valid, the slot locked and released once");

    // Oversize, undersize and absurd lengths: 400 before anything is read or locked; the old image stays.
    static const size_t lens[] = { 0, 1, IMGSLOT_UPLOAD_LEN - 1, IMGSLOT_UPLOAD_LEN + 1, 2 * IMGSLOT_UPLOAD_LEN,
                                   (size_t)0xFFFFFFFFu, (size_t)-1 };
    int bad = 0;
    for (size_t i = 0; i < sizeof(lens) / sizeof(lens[0]); i++) {
        e = r2_put(&r, 4, s_r2_old, lens[i], 0, 0, NULL);
        bad += e != ESP_FAIL || strcmp(r.status, "400 Bad Request") != 0 || r.recv_calls != 0;
    }
    R2W(bad == 0 && s_r2_begins == 1 && r2_slot_is(3, s_r2_old), "upload: lengths 0, 1, 115263, 115265, 2x, 2^32-1, "
        "SIZE_MAX: 400 and ESP_FAIL, body unread, slot never locked, the old image kept (%d wrong)", bad);

    // Interrupted: the connection drops at each point. Before the header is complete nothing is erased (the old image
    // stays); after it, the slot is left empty, never half-replaced. Every time: no reply on the dead connection,
    // the slot released, and a second client's upload right after succeeds.
    static const size_t cuts[] = { 1, 63, 64, 65, 4096, 60000, IMGSLOT_UPLOAD_LEN - 1 };
    bad = 0;
    for (size_t i = 0; i < sizeof(cuts) / sizeof(cuts[0]); i++) {
        r2_body(s_r2_body, 100 + (unsigned)i, "New");
        int b0 = s_r2_begins, e0 = s_r2_ends;
        e = r2_put(&r, 4, s_r2_body, IMGSLOT_UPLOAD_LEN, cuts[i], 0, NULL);
        bool kept = r2_slot_is(3, s_r2_old), empty = images_state(3) == IMG_EMPTY;
        bool ok = e == ESP_FAIL && r.sends == 0 && s_r2_begins == b0 + 1 && s_r2_ends == e0 + 1 && !s_r2_busy[3] &&
                  (cuts[i] < IMGSLOT_HDR_LEN ? kept : empty);
        e = r2_put(&r, 4, s_r2_old, IMGSLOT_UPLOAD_LEN, 0, 0, NULL);   // the retry, as another client would
        ok = ok && e == ESP_OK && r2_slot_is(3, s_r2_old);
        if (!ok) {
            bad++;
            printf("  R2 upload cut at %u: kept %d empty %d busy %d sends %d\n", (unsigned)cuts[i], kept, empty,
                   s_r2_busy[3], r.sends);
        }
    }
    R2W(bad == 0, "upload: dropped at byte 1, 63, 64, 65, 4096, 60000, 115263: no reply, the slot released; kept "
        "before the header, empty after it; a retry then succeeds (%d wrong)", bad);

    // Receive timeouts: two in a row are waited out (the upload completes); three in a row drop it.
    r2_body(s_r2_body, 7, "Slow");
    e = r2_put(&r, 5, s_r2_body, IMGSLOT_UPLOAD_LEN, 0, 2, NULL);
    bool slow = e == ESP_OK && r2_slot_is(4, s_r2_body);
    e = r2_put(&r, 6, s_r2_body, IMGSLOT_UPLOAD_LEN, 0, 3, NULL);
    R2W(slow && e == ESP_FAIL && r.sends == 0 && !s_r2_busy[5] && images_state(5) == IMG_EMPTY,
        "upload: 2 receive timeouts are waited out (IMAGE 5 saved); 3 drop the upload, nothing saved, slot released");

    // A second client: its PUT for a slot that another upload holds is refused with 409 and its body unread; the
    // first upload is not disturbed. (The device's server runs one handler at a time, so this is the guard for a
    // writer outside the server: a delete or rename in flight, or the CHANNEL step.)
    r2_body(s_r2_body, 9, "First");
    s_r2_second_runs = 0;
    e = r2_put(&r, 4, s_r2_body, IMGSLOT_UPLOAD_LEN, 0, 0, r2_second_client);
    R2W(e == ESP_OK && r2_slot_is(3, s_r2_body) && s_r2_second_e == ESP_FAIL &&
        strcmp(s_r2_second.status, "409 Conflict") == 0 && s_r2_second.recv_calls == 0 && !s_r2_busy[3],
        "upload: a second client's PUT to the slot being written: 409, body unread; the first completes (IMAGE 4 new)");
    e = r2_put(&r, 4, s_r2_old, IMGSLOT_UPLOAD_LEN, 0, 0, NULL);
    R2W(e == ESP_OK && r2_slot_is(3, s_r2_old), "upload: and once it is done, the second client's retry succeeds");

    // Every request above locked and released in pairs.
    R2W(s_r2_begins == s_r2_ends, "upload: every lock released (%d begins, %d ends)", s_r2_begins, s_r2_ends);
    web_stop();
    free(s_r2_fl);
    s_r2_fl = NULL;
}
