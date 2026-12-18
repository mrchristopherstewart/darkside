// The captive portal's DNS server (captive.h). Every lwIP call runs in the TCP/IP task: start and stop hand their
// work to it with tcpip_callback and wait for it on a semaphore (this sdkconfig has no lwIP core locking).
#include "captive.h"

#include <stdlib.h>
#include <string.h>
#include "dns_reply.h"
#include "portal.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/pbuf.h"
#include "lwip/tcpip.h"
#include "lwip/udp.h"

#define DNS_PORT 53

static const uint8_t s_ip[4] = { 192, 168, 4, 1 };   // WIFI_AP_IP
static struct udp_pcb *s_pcb;        // touched only in the TCP/IP task
static uint8_t *s_buf;               // the query, then the reply: DNS_QUERY_MAX + DNS_REPLY_MAX
static volatile uint32_t s_queries, s_answers, s_denied;
static SemaphoreHandle_t s_done;
static StaticSemaphore_t s_done_mem;
static esp_err_t s_result;

static void on_query(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
    s_queries++;
    uint16_t n = p->tot_len;
    if (s_buf != NULL && n <= DNS_QUERY_MAX && port != 0 && pbuf_copy_partial(p, s_buf, n, 0) == n) {
        // Phase 4.3: only the connectivity check hosts get 192.168.4.1; every other name is REFUSED (portal.h)
        bool refused = false;
        size_t m = dns_reply_build_policy(s_buf, n, s_buf + DNS_QUERY_MAX, DNS_REPLY_MAX, s_ip, portal_dns_host,
                                          &refused);
        if (m > 0) {
            struct pbuf *r = pbuf_alloc(PBUF_TRANSPORT, (u16_t)m, PBUF_RAM);
            if (r != NULL) {
                memcpy(r->payload, s_buf + DNS_QUERY_MAX, m);   // PBUF_RAM: one contiguous pbuf
                if (udp_sendto(pcb, r, addr, port) == ERR_OK) {
                    if (refused) {
                        s_denied++;
                    } else {
                        s_answers++;
                    }
                }
                pbuf_free(r);
            }
        }
    }
    pbuf_free(p);
}

static void do_start(void *arg)
{
    s_result = ESP_FAIL;
    s_pcb = udp_new();
    if (s_pcb != NULL) {
        if (udp_bind(s_pcb, IP4_ADDR_ANY, DNS_PORT) == ERR_OK) {
            udp_recv(s_pcb, on_query, NULL);
            s_result = ESP_OK;
        } else {
            udp_remove(s_pcb);
            s_pcb = NULL;
        }
    }
    xSemaphoreGive(s_done);
}

static void do_stop(void *arg)
{
    if (s_pcb != NULL) {
        udp_remove(s_pcb);   // no callback can run after this: it would run in this same task
        s_pcb = NULL;
    }
    xSemaphoreGive(s_done);
}

static bool in_tcpip(tcpip_callback_fn fn)
{
    if (s_done == NULL) {
        s_done = xSemaphoreCreateBinaryStatic(&s_done_mem);
    }
    if (tcpip_callback(fn, NULL) != ERR_OK) {
        return false;
    }
    xSemaphoreTake(s_done, portMAX_DELAY);
    return true;
}

esp_err_t captive_start(void)
{
    if (s_buf != NULL) {
        return ESP_OK;
    }
    s_buf = malloc(DNS_QUERY_MAX + DNS_REPLY_MAX);
    if (s_buf == NULL) {
        return ESP_ERR_NO_MEM;
    }
    s_queries = s_answers = s_denied = 0;
    if (!in_tcpip(do_start) || s_result != ESP_OK) {
        free(s_buf);
        s_buf = NULL;
        return ESP_FAIL;
    }
    return ESP_OK;
}

void captive_stop(void)
{
    if (s_buf == NULL) {
        return;
    }
    // The pcb must be gone before the buffer it uses is freed. If lwIP's queue stays full, the buffer is kept
    // (a 0.8 KB leak) rather than freed under a live pcb.
    for (int i = 0; i < 20; i++) {
        if (in_tcpip(do_stop)) {
            free(s_buf);
            s_buf = NULL;
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

uint32_t captive_queries(void)
{
    return s_queries;
}

uint32_t captive_answers(void)
{
    return s_answers;
}

uint32_t captive_denied(void)
{
    return s_denied;
}
