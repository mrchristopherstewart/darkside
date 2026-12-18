// The SoftAP's channel (wifi_chan.h).
#include "wifi_chan.h"

#include <stddef.h>

uint32_t wifi_chan_score(const wifi_chan_seen_t *seen, int n, int channel)
{
    uint32_t s = 0;
    for (int i = 0; seen != NULL && i < n; i++) {
        int c = seen[i].channel;
        if (c < 1 || c > 14) {
            continue;
        }
        int d = c > channel ? c - channel : channel - c;
        if (d > 4) {
            continue;
        }
        int w = seen[i].rssi + 100;
        w = w < 0 ? 0 : w > 70 ? 70 : w;
        s += (uint32_t)((5 - d) * w);
    }
    return s;
}

int wifi_chan_pick(const wifi_chan_seen_t *seen, int n)
{
    static const int cand[] = { 6, 1, 11 };   // tie order: the Phase 4 channel first
    int best = cand[0];
    uint32_t best_s = wifi_chan_score(seen, n, best);
    for (size_t k = 1; k < sizeof(cand) / sizeof(cand[0]); k++) {
        uint32_t s = wifi_chan_score(seen, n, cand[k]);
        if (s < best_s) {
            best = cand[k];
            best_s = s;
        }
    }
    return best;
}

const uint8_t WIFI_CHAN_VETTED[] = WIFI_CHAN_VETTED_LIST;
const int WIFI_CHAN_VETTED_N = (int)sizeof(WIFI_CHAN_VETTED);

int wifi_chan_next(int cur)
{
    for (int i = 0; i < WIFI_CHAN_VETTED_N; i++) {
        if (WIFI_CHAN_VETTED[i] == cur) {
            return WIFI_CHAN_VETTED[(i + 1) % WIFI_CHAN_VETTED_N];
        }
    }
    return WIFI_CHAN_VETTED[0];
}

bool wifi_chan_step_allowed(bool upload_active, bool write_open, int list_len)
{
    return !upload_active && !write_open && list_len > 1;
}
