// The captive portal's DNS server (Phase 4.1): while Wi-Fi mode is on, every A query that reaches UDP 53 on the
// puck is answered with 192.168.4.1 (dns_reply.c builds the answer). Phase 4.3: only for the connectivity check
// hosts (portal.h); any other name gets REFUSED. Phones then send their connectivity checks
// (Android /generate_204, Apple /hotspot-detect.html, Windows /connecttest.txt) to the puck, web.c redirects them to
// http://192.168.4.1/, and the phone shows its "sign in to network" page instead of dropping a network with no
// internet. The DHCP server already names 192.168.4.1 as the DNS server (CONFIG_LWIP_DHCPS_ADD_DNS, IDF dhcpserver.c).
//
// A raw lwIP UDP pcb, run in lwIP's own TCP/IP task: no task or stack of its own. Heap while on: one pcb and one
// DNS_QUERY_MAX + DNS_REPLY_MAX buffer (about 0.9 KB), allocated at start and freed at stop; each reply is one pbuf,
// freed as soon as it is sent. Nothing is logged per query (an untrusted sender could flood the console).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

esp_err_t captive_start(void);   // after esp_netif_init and the AP netif; ESP_ERR_NO_MEM or ESP_FAIL on failure
void captive_stop(void);         // safe to call when not started
uint32_t captive_queries(void);  // queries received since the last start
uint32_t captive_answers(void);  // replies sent with the puck's address (or NODATA for a check host)
uint32_t captive_denied(void);  // Phase 4.3: REFUSED replies sent (a name that is not a check host, portal.h)
