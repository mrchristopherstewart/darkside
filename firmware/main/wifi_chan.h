// The SoftAP's channel (Phase 4.1; docs/PHASE4_1-BUILD.md "Root cause"). Pure C, host-tested (test_phase4_1.c).
// wifi_mode.c scans once while the AP is still hidden, then calls this with what the radio heard (its own AP left
// out), and the AP goes up on the returned channel at 20 MHz.
//
// Candidates are the three non-overlapping 2.4 GHz channels 1, 6 and 11. Each network heard adds to a candidate's
// score when its 20 MHz channel overlaps the candidate's: weight (5 - d) for a channel distance d of 0..4 (5 MHz per
// channel step, so d = 4 only touches), times its signal above -100 dBm (clamped to 0..70). The lowest score wins;
// a tie keeps the earlier of 6, 1, 11 (6 was the Phase 4 channel). With nothing heard, 6.
//
// Phase 4.4 (docs/PHASE4_4-PLAN.md item 2, the owner's Q6b): the AP no longer goes up on the scan's pick (it chose
// channel 1, which neither the owner's phone nor this PC could use). It starts on the first of a short list of
// channels vetted on the device with both a phone and a PC, and the Wi-Fi screen's CHANNEL item steps the running
// AP to the next one ("Can't see LifePuck? Change channel"). The scan still runs, for aps_heard only.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t channel;   // 1..14 (anything else is ignored)
    int8_t rssi;       // dBm
} wifi_chan_seen_t;

#define WIFI_CHAN_DEFAULT 6

int wifi_chan_pick(const wifi_chan_seen_t *seen, int n);
// The score of one candidate (for the tests and the status line).
uint32_t wifi_chan_score(const wifi_chan_seen_t *seen, int n, int channel);

// The vetted channels, the first one the start. One entry hides the CHANNEL item (the fixed-11 fallback).
#define WIFI_CHAN_VETTED_LIST { 11, 6 }
extern const uint8_t WIFI_CHAN_VETTED[];
extern const int WIFI_CHAN_VETTED_N;
// The channel after cur in the list (wrapping); the first one if cur is not in the list.
int wifi_chan_next(int cur);
// Whether a CHANNEL step may run now: never while an upload is being received or any slot write is open (it would
// cut it), and only with more than one vetted channel.
bool wifi_chan_step_allowed(bool upload_active, bool write_open, int list_len);
