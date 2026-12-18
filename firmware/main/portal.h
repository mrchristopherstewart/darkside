// The captive portal's hybrid validation (Phase 4.3, docs/PHASE4_3-BUILD.md). Pure C, no ESP-IDF: host-tested
// (test/host/test_phase4_3.c).
//
// Before the phone's user has seen the page (Android's sign-in window, iOS's captive sheet), every connectivity
// check is redirected to http://192.168.4.1/ (Phase 4.1), so the phone shows "Sign in to network". Once the user
// taps "Continue in Chrome" on the page, or the page has loaded in a real browser (web.c), the puck answers the
// checks with the success each system expects: Android's /generate_204 and /gen_204 a 204, Apple's
// /hotspot-detect.html its "Success" page, Windows' /connecttest.txt and /ncsi.txt their bodies, Firefox's
// /success.txt "success". The phone then marks the network as working and keeps its traffic on it (Chrome
// included).
//
// DNS (captive.c): only the check hosts below get the puck's address; every other name is answered REFUSED, so a
// phone's other apps fail at once instead of waiting for a timeout, and a PC that asks the puck for a real name
// moves on to its other DNS servers. Names are compared without regard to case (some resolvers randomize it).
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef enum {
    PORTAL_CHECK_NONE = 0,     // not a connectivity check path
    PORTAL_CHECK_204,          // Android: /generate_204, /gen_204 -> 204 No Content
    PORTAL_CHECK_APPLE,        // Apple: /hotspot-detect.html, /library/test/success.html -> the Success page
    PORTAL_CHECK_MSFT_CONNECT, // Windows: /connecttest.txt -> "Microsoft Connect Test"
    PORTAL_CHECK_MSFT_NCSI,    // Windows (older): /ncsi.txt -> "Microsoft NCSI"
    PORTAL_CHECK_FIREFOX,      // Firefox: /success.txt -> "success\n"
} portal_check_t;

// The URI's path (up to a '?', the query is ignored), matched exactly and case-sensitively.
portal_check_t portal_check_path(const char *uri);

// Phase 4.4 (docs/PHASE4_4-PLAN.md item 1, task T2): the open portal. Android's and Apple's checks are answered
// with success from the start, under any Host (Android's fallback probes go to www.google.com and
// play.googleapis.com), so the phone never sees a captive network: Android then reports "limited connectivity"
// with its one-tap "Use anyway?" prompt, and Yes makes the puck's Wi-Fi the default network. Windows', Firefox's and
// Linux's checks keep the Phase 4.3 redirect until the page loads. web.c applies it unless `wifi opt portal 43`
// (wifi_mode_portal_open() false) keeps the Phase 4.3 captive behaviour.
#define PORTAL_OPEN_POLICY 1   // this build has the open portal (the host tests follow it)
bool portal_check_always_ok(portal_check_t c);
// The success body for a check (NULL for NONE and 204) and its Content-Type.
const char *portal_check_body(portal_check_t c);
const char *portal_check_type(portal_check_t c);
// name: a DNS name in dotted form (no trailing dot), len bytes. True if it is one of the connectivity check hosts.
bool portal_dns_host(const char *name, size_t len);
// A browser's User-Agent header (NULL if absent): true for the sign-in windows that cannot pick a photo (an Android
// WebView, "; wv)"; iOS's captive sheet, an iPhone / iPad / iPod UA without "Safari/"). A page load in anything else
// counts as "the page loaded in a real browser".
bool portal_ua_is_signin_window(const char *ua);
