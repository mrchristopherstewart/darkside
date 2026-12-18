// The captive portal's hybrid validation (portal.h).
#include "portal.h"

#include <string.h>

// The hosts that Android (AOSP and the common OEM builds), iOS / macOS, Windows, Firefox and the Linux desktops use
// for their connectivity checks. www.google.com is Android's HTTP fallback probe (/gen_204); its HTTPS probe to
// the same name then meets a closed port 443 (an immediate reset).
static const char *const s_hosts[] = {
    "connectivitycheck.gstatic.com", "www.gstatic.com", "connectivitycheck.android.com", "clients1.google.com",
    "clients3.google.com", "www.google.com", "play.googleapis.com", "connect.rom.miui.com",
    "connectivitycheck.platform.hicloud.com", "captive.apple.com", "www.apple.com", "www.appleiphonecell.com",
    "www.itools.info", "www.ibook.info", "www.airport.us", "www.thinkdifferent.us", "www.msftconnecttest.com",
    "ipv6.msftconnecttest.com", "www.msftncsi.com", "detectportal.firefox.com", "nmcheck.gnome.org",
    "connectivity-check.ubuntu.com",
};

static const struct {
    const char *path;
    portal_check_t kind;
} s_paths[] = {
    { "/generate_204", PORTAL_CHECK_204 },
    { "/gen_204", PORTAL_CHECK_204 },
    { "/hotspot-detect.html", PORTAL_CHECK_APPLE },
    { "/library/test/success.html", PORTAL_CHECK_APPLE },
    { "/connecttest.txt", PORTAL_CHECK_MSFT_CONNECT },
    { "/ncsi.txt", PORTAL_CHECK_MSFT_NCSI },
    { "/success.txt", PORTAL_CHECK_FIREFOX },
};

portal_check_t portal_check_path(const char *uri)
{
    if (uri == NULL) {
        return PORTAL_CHECK_NONE;
    }
    size_t n = strcspn(uri, "?");
    for (size_t i = 0; i < sizeof(s_paths) / sizeof(s_paths[0]); i++) {
        if (strlen(s_paths[i].path) == n && memcmp(s_paths[i].path, uri, n) == 0) {
            return s_paths[i].kind;
        }
    }
    return PORTAL_CHECK_NONE;
}

bool portal_check_always_ok(portal_check_t c)
{
    return c == PORTAL_CHECK_204 || c == PORTAL_CHECK_APPLE;
}

const char *portal_check_body(portal_check_t c)
{
    switch (c) {
    case PORTAL_CHECK_APPLE:        return "<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>";
    case PORTAL_CHECK_MSFT_CONNECT: return "Microsoft Connect Test";
    case PORTAL_CHECK_MSFT_NCSI:    return "Microsoft NCSI";
    case PORTAL_CHECK_FIREFOX:      return "success\n";
    default:                        return NULL;
    }
}

const char *portal_check_type(portal_check_t c)
{
    return c == PORTAL_CHECK_APPLE ? "text/html" : "text/plain";
}

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

bool portal_dns_host(const char *name, size_t len)
{
    if (name == NULL) {
        return false;
    }
    for (size_t i = 0; i < sizeof(s_hosts) / sizeof(s_hosts[0]); i++) {
        const char *h = s_hosts[i];
        if (strlen(h) != len) {
            continue;
        }
        size_t k = 0;
        while (k < len && lower(name[k]) == h[k]) {
            k++;
        }
        if (k == len) {
            return true;
        }
    }
    return false;
}

bool portal_ua_is_signin_window(const char *ua)
{
    if (ua == NULL) {
        return false;
    }
    if (strstr(ua, "; wv)") != NULL) {
        return true;   // an Android WebView (the "Sign in to network" window)
    }
    bool ios = strstr(ua, "iPhone") != NULL || strstr(ua, "iPad") != NULL || strstr(ua, "iPod") != NULL;
    return ios && strstr(ua, "Safari/") == NULL;   // iOS's captive sheet (Safari's UA has "Safari/")
}
