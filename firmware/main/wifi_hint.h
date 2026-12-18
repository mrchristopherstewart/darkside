// The Wi-Fi screen's second line (Phase 4.4, docs/PHASE4_4-PLAN.md item 1): what the phone's user should do next,
// picked from this session's counters and the portal mode (wifi_mode_portal_open). Pure C, no ESP-IDF: host-tested
// (test/host/test_phase4_4.c) and drawn by ui_wifi.c. A page cannot load while the phone routes 192.168.4.1 over its
// mobile data, so the puck's own screen carries the first hint.
//   - no phone joined: "pw <password>"; after a phone has left (it pressed No, closed the prompt, or dropped):
//     taking turns with "rejoin: phone Wi-Fi settings";
//   - a phone joined, no page or API request yet: its SSID for the first 20 s; then, in open mode,
//     "phone: tap 'limited' -> Yes" taking turns with "or turn mobile data off" (and, once the phone's checks have
//     reached the puck and its DNS keeps coming but still no page after 30 s, "Chrome: allow Nearby devices"); in
//     captive mode (wifi opt portal 43, or the T2 commit reverted) "sign-in: 3 dots > use as is" with "or turn mobile
//     data off" instead;
//   - once a page has loaded: "on <SSID>"; after an upload in this session, its result taking turns with
//     "tap DONE when finished".
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WIFI_HINT_JOIN_MS   20000u   // no request this long after a join: the prompt hint
#define WIFI_HINT_NEARBY_MS 30000u   // ... and this long, with the checks answered and DNS arriving: Nearby devices
#define WIFI_HINT_DNS_MS    10000u   // "DNS keeps arriving": a query within this long
#define WIFI_HINT_TURN_MS   2500u    // lines that take turns change this often

typedef struct {
    bool portal_open;
    int clients;
    uint32_t leaves, requests, checks_ok, uploads;   // this session (uploads: finished, saved or not)
    uint32_t since_join_ms, since_dns_ms;            // since the latest join, the latest DNS query
    uint32_t now_ms;                                 // any clock: the turns
    const char *ssid, *password, *result;            // result: the last upload's message
} wifi_hint_in_t;

typedef enum {
    WIFI_HINT_PASSWORD, WIFI_HINT_REJOIN, WIFI_HINT_SSID, WIFI_HINT_LIMITED, WIFI_HINT_MOBILE_DATA, WIFI_HINT_NEARBY,
    WIFI_HINT_SIGNIN, WIFI_HINT_RESULT, WIFI_HINT_DONE,
} wifi_hint_kind_t;

// The line (at most len - 1 bytes) into out, and which one it is.
wifi_hint_kind_t wifi_hint(const wifi_hint_in_t *in, char *out, size_t len);
