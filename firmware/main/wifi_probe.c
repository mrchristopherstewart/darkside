// The softAP's probe-request counters (wifi_probe.h). Development builds only: the whole body is inside the dev #if.
#include "wifi_probe.h"

#if CONFIG_LIFEPUCK_DEV_BUILD
void wifi_probe_note(wifi_probe_t *p, int rssi, int64_t now_ms)
{
    if (p->rx == 0 || rssi > p->max_rssi) {
        p->max_rssi = rssi;
    }
    p->rx++;
    if (rssi >= WIFI_PROBE_NEAR_DBM) {
        p->near++;
        p->near_ms = now_ms;
    }
}
#endif
