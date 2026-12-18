// The Wi-Fi screen's second line (wifi_hint.h).
#include "wifi_hint.h"

#include <stdio.h>

static wifi_hint_kind_t turn(const wifi_hint_in_t *in, const wifi_hint_kind_t *k, unsigned n)
{
    return k[(in->now_ms / WIFI_HINT_TURN_MS) % n];
}

static wifi_hint_kind_t pick(const wifi_hint_in_t *in)
{
    if (in->clients <= 0) {
        static const wifi_hint_kind_t left[] = { WIFI_HINT_PASSWORD, WIFI_HINT_REJOIN };
        return in->leaves > 0 ? turn(in, left, 2) : WIFI_HINT_PASSWORD;
    }
    if (in->requests > 0) {
        static const wifi_hint_kind_t done[] = { WIFI_HINT_RESULT, WIFI_HINT_DONE };
        return in->uploads > 0 ? turn(in, done, 2) : WIFI_HINT_SSID;
    }
    if (in->since_join_ms < WIFI_HINT_JOIN_MS) {
        return WIFI_HINT_SSID;
    }
    if (!in->portal_open) {
        static const wifi_hint_kind_t captive[] = { WIFI_HINT_SIGNIN, WIFI_HINT_MOBILE_DATA };
        return turn(in, captive, 2);
    }
    static const wifi_hint_kind_t open[] = { WIFI_HINT_LIMITED, WIFI_HINT_MOBILE_DATA, WIFI_HINT_NEARBY };
    bool nearby = in->checks_ok >= 1 && in->since_dns_ms < WIFI_HINT_DNS_MS && in->since_join_ms >= WIFI_HINT_NEARBY_MS;
    return turn(in, open, nearby ? 3 : 2);
}

wifi_hint_kind_t wifi_hint(const wifi_hint_in_t *in, char *out, size_t len)
{
    wifi_hint_kind_t k = pick(in);
    const char *ssid = in->ssid ? in->ssid : "", *pw = in->password ? in->password : "";
    switch (k) {
    case WIFI_HINT_PASSWORD:    snprintf(out, len, "pw %s", pw); break;
    case WIFI_HINT_REJOIN:      snprintf(out, len, "rejoin: phone Wi-Fi settings"); break;
    case WIFI_HINT_SSID:        snprintf(out, len, "on %s", ssid); break;
    case WIFI_HINT_LIMITED:     snprintf(out, len, "phone: tap 'limited' -> Yes"); break;
    case WIFI_HINT_MOBILE_DATA: snprintf(out, len, "or turn mobile data off"); break;
    case WIFI_HINT_NEARBY:      snprintf(out, len, "Chrome: allow Nearby devices"); break;
    case WIFI_HINT_SIGNIN:      snprintf(out, len, "sign-in: 3 dots > use as is"); break;
    case WIFI_HINT_RESULT:      snprintf(out, len, "%s", in->result ? in->result : ""); break;
    default:                    snprintf(out, len, "tap DONE when finished"); break;
    }
    return k;
}
