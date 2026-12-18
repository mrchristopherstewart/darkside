// The simulator's Wi-Fi mode (sim_wifi.c).
#pragma once
#include "wifi_mode.h"
extern int sim_wifi_starts, sim_wifi_stops, sim_wifi_step_requests;
extern bool sim_wifi_portal_open;
wifi_status_t *sim_wifi_status(void);
void sim_wifi_set(wifi_state_t st, int clients, int upload_slot, int upload_pct, const char *msg);
