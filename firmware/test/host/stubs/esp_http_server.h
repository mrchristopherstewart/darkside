// Host stub (test_phase4_1.c): the part of ESP-IDF's esp_http_server API that web.c uses, over a fake request the
// test fills in (its Host header, query, body) and reads back (status, headers, body sent). The functions are in
// test_phase4_1.c; httpd_start records the server, and the registered URI and error handlers are kept so the test
// can call them as the server would.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include "esp_err.h"

typedef void *httpd_handle_t;
typedef enum { HTTP_GET = 1, HTTP_POST = 3, HTTP_PUT = 4 } httpd_method_t;
typedef enum { HTTPD_404_NOT_FOUND = 404, HTTPD_ERR_CODE_MAX = 999 } httpd_err_code_t;

#define HTTPD_SOCK_ERR_FAIL    -1
#define HTTPD_SOCK_ERR_TIMEOUT -3
#define ESP_ERR_HTTPD_RESULT_TRUNC 0xb006

typedef struct httpd_req {
    httpd_handle_t handle;
    int method;
    char uri[128];
    size_t content_len;
    void *user_ctx;
    // the fake request (test side)
    const char *host;          // NULL: no Host header
    const char *ua;            // NULL: no User-Agent header (Phase 4.3)
    const char *ae;            // NULL: no Accept-Encoding header (Phase 4.4)
    const char *query;         // NULL: no query string
    const uint8_t *body;
    size_t body_off;
    int recv_calls;
    size_t cut_at;             // R2: the connection drops once this many body bytes were read (0: never)
    int timeouts;              // R2: the next this many receives time out (5 s each on the device)
    void (*on_recv)(struct httpd_req *r);   // R2: called before each receive (a second client's request)
    // what the handler sent back
    char status[48];
    char type[64];
    char location[96];
    char cache[32];
    char connection[16];       // the Connection header sent (Phase 4.3)
    char encoding[16];         // the Content-Encoding header sent (Phase 4.4)
    char retry_after[8];       // the Retry-After header sent (Phase 4.4)
    int closes;                // httpd_sess_trigger_close calls for this request (Phase 4.3)
    char sent[256];            // the first bytes of the body
    size_t sent_len;
    int sends;
} httpd_req_t;

typedef struct {
    const char *uri;
    httpd_method_t method;
    esp_err_t (*handler)(httpd_req_t *r);
    void *user_ctx;
} httpd_uri_t;

typedef esp_err_t (*httpd_err_handler_func_t)(httpd_req_t *req, httpd_err_code_t error);

typedef esp_err_t (*httpd_open_func_t)(httpd_handle_t hd, int sockfd);
typedef void (*httpd_close_func_t)(httpd_handle_t hd, int sockfd);
typedef struct {
    int max_open_sockets;
    bool lru_purge_enable;
    int max_uri_handlers;
    httpd_open_func_t open_fn;
    httpd_close_func_t close_fn;
} httpd_config_t;
#define HTTPD_DEFAULT_CONFIG() { .max_open_sockets = 7, .lru_purge_enable = false, .max_uri_handlers = 8, \
                                 .open_fn = NULL, .close_fn = NULL }

esp_err_t httpd_start(httpd_handle_t *handle, const httpd_config_t *config);
esp_err_t httpd_stop(httpd_handle_t handle);
esp_err_t httpd_register_uri_handler(httpd_handle_t handle, const httpd_uri_t *uri_handler);
esp_err_t httpd_register_err_handler(httpd_handle_t handle, httpd_err_code_t error, httpd_err_handler_func_t fn);
esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *status);
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *type);
esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *field, const char *value);
esp_err_t httpd_resp_send(httpd_req_t *r, const char *buf, ssize_t buf_len);
esp_err_t httpd_resp_sendstr(httpd_req_t *r, const char *str);
size_t httpd_req_get_url_query_len(httpd_req_t *r);
esp_err_t httpd_req_get_url_query_str(httpd_req_t *r, char *buf, size_t buf_len);
esp_err_t httpd_query_key_value(const char *qry, const char *key, char *val, size_t val_size);
size_t httpd_req_get_hdr_value_len(httpd_req_t *r, const char *field);
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *r, const char *field, char *val, size_t val_size);
int httpd_req_recv(httpd_req_t *r, char *buf, size_t buf_len);
int httpd_req_to_sockfd(httpd_req_t *r);
esp_err_t httpd_sess_trigger_close(httpd_handle_t handle, int sockfd);
