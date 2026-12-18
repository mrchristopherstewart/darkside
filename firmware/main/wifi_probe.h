// The softAP's probe-request counters (Phase 5.0, docs/PHASE5_0-PLAN.md item 3: the W-DISMISS diagnostics). Pure C,
// no ESP-IDF: host-tested (test/host/test_phase5_0.c). DEVELOPMENT BUILDS ONLY: everything here is inside
// CONFIG_LIFEPUCK_DEV_BUILD, so a release object is empty. wifi_mode.c feeds it from WIFI_EVENT_AP_PROBEREQRECVED,
// which the Wi-Fi driver delivers only in a session started after `wifi opt probes 1` (the IDF masks it by default).
//
// It tells whether the phone's scan probes reach the puck while the phone reports the puck "not found". No MAC is
// kept or printed: Android randomises its scan probes' MAC, and a MAC is personal data. A probe is never activity
// (wifi_mode.c: a neighbour's probes must not hold Wi-Fi mode on past its idle timeout).
#pragma once
#include <stdint.h>
#include "sdkconfig.h"

#if CONFIG_LIFEPUCK_DEV_BUILD
#define WIFI_PROBE_NEAR_DBM   (-70)   // a probe at least this strong counts as near (a phone within a foot: -40..-68)

typedef struct {
    uint32_t rx;            // probe requests heard this session
    uint32_t near;          // of them at WIFI_PROBE_NEAR_DBM or stronger
    int64_t near_ms;        // when the last near one came (valid while near > 0)
    int64_t near_ago_ms;    // filled by the getter (wifi_mode_probe_get): ms since the last near one, -1 none
    int max_rssi;           // the strongest this session (0 while rx is 0)
    uint32_t mask;          // the Wi-Fi event mask read back at this session's bring-up (UINT32_MAX: not read)
} wifi_probe_t;

// One probe request at rssi (dBm), at now_ms.
void wifi_probe_note(wifi_probe_t *p, int rssi, int64_t now_ms);
#endif
