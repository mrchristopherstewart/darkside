// Host stand-in for Wi-Fi mode (wifi_mode.h): no radio. wifi_mode_start() goes straight to WIFI_ON with a fixed SSID
// and password, so the Wi-Fi screen (ui_wifi.c), the Settings wedge and the QR code can be drawn and checked;
// sim_wifi_set() moves it to any state (clients joined, an upload in progress, ended).
#include <string.h>
#include "sim_wifi.h"

static wifi_status_t s_st;
int sim_wifi_starts, sim_wifi_stops;
int sim_wifi_step_requests;   // Phase 4.4: the CHANNEL item's requests (the step itself is wifi_mode.c's: host-tested)

const char *wifi_state_name(wifi_state_t s)
{
    static const char *const n[] = { "off", "starting", "on", "stopping", "failed" };
    return (unsigned)s < 5 ? n[s] : "?";
}

bool wifi_mode_start(uint32_t idle_limit_ms)
{
    sim_wifi_starts++;
    if (s_st.state == WIFI_ON) {
        return true;
    }
    s_st.state = WIFI_ON;
    strcpy(s_st.ssid, "Darkside-1A2B");
    strcpy(s_st.password, "abc-DEF-234");
    strcpy(s_st.msg, "join, then open 192.168.4.1");
    s_st.channel = 11;   // Phase 4.4: the first vetted channel
    s_st.idle_limit_ms = idle_limit_ms ? idle_limit_ms : WIFI_IDLE_MS;
    s_st.gen++;
    return true;
}

void wifi_mode_stop(const char *why)
{
    sim_wifi_stops++;
    sim_wifi_set(WIFI_OFF, 0, 0, 0, why);
}

void wifi_mode_get(wifi_status_t *out) { *out = s_st; }
bool wifi_mode_active(void) { return s_st.state == WIFI_STARTING || s_st.state == WIFI_ON || s_st.state == WIFI_STOPPING; }
bool wifi_mode_ran(void) { return sim_wifi_starts > 0; }
void wifi_mode_note_activity(void) {}
void wifi_mode_note_request(void) { s_st.requests++; }
void wifi_mode_note_smoke(void) {}
bool wifi_mode_smoke_conflict(void) { return false; }
void wifi_mode_upload_progress(int slot, int pct) { s_st.upload_slot = slot; s_st.upload_pct = pct; s_st.gen++; }
void wifi_mode_upload_done(int slot, bool ok, const char *msg) { (void)slot; (void)ok; strcpy(s_st.msg, msg); s_st.gen++; }
bool wifi_mode_stopping(void) { return false; }
void wifi_mode_request_channel_step(void) { sim_wifi_step_requests++; }
bool sim_wifi_portal_open;   // Phase 4.4: the portal mode the hint follows (wifi_hint.h)
bool wifi_mode_portal_open(void) { return sim_wifi_portal_open; }
wifi_status_t *sim_wifi_status(void) { return &s_st; }   // Phase 4.4: the hint's counters, set directly

void sim_wifi_set(wifi_state_t st, int clients, int upload_slot, int upload_pct, const char *msg)
{
    s_st.state = st;
    s_st.clients = clients;
    s_st.upload_slot = upload_slot;
    s_st.upload_pct = upload_pct;
    if (st != WIFI_ON) {
        memset(s_st.password, 0, sizeof(s_st.password));
    }
    if (msg) {
        strncpy(s_st.msg, msg, sizeof(s_st.msg) - 1);
    }
    s_st.gen++;
}
