// The phone page's HTTP server (esp_http_server), started and stopped by Wi-Fi mode only (wifi_mode.c), so it exists
// only while the puck's access point is up. Every request is untrusted: the slot index, the lengths and the bodies
// are checked before anything is done, request bodies are bounded (an upload is exactly IMGSLOT_UPLOAD_LEN, a
// rename at most 23 bytes, nothing else takes a body), and the only flash writes are slot writes through
// imgupload.c into the `images` partition (images.c). No file system.
//   GET  /                     the page (web/upload.html, embedded; all image conversion runs in the browser)
//   GET  /api/info             {"slots":18,"w":240,"h":240,"upload_len":115264,"band":[24,215],"name_max":23,...}
//   GET  /api/slots            the slots (images_json)
//   GET  /api/thumb?slot=N     a valid slot's 60 x 60 RGB565 big-endian preview (7,200 B)
//   PUT  /api/slot?slot=N      an upload: the 64 B header + 115,200 pixel bytes (imgslot.h)
//   POST /api/delete?slot=N    erase the slot's header sector
//   POST /api/rename?slot=N    body: the new name (0..23 bytes, imgslot_name_ok)
//   POST /api/continue         no body: the page's "Continue in Chrome" button (Phase 4.3, portal.h)
// N is 1..18.
#pragma once
#include <stdint.h>
#include "esp_err.h"

esp_err_t web_start(void);
void web_stop(void);
int web_open_sockets(void);                    // Phase 4.3: sessions open now, -1 when the server is off
void web_counts(uint32_t *opened, int *peak);  // sessions opened, and the most at once, in this session

// Phase 4.4 (docs/PHASE4_4-PLAN.md item 3), for this session: responses whose send failed (and the errno of the last
// one: 11 is the server's 5 s send timeout), sessions closed before anything was sent on them, and API answers
// refused for low heap (503).
typedef struct {
    uint32_t send_fail;
    int send_errno;
    uint32_t closed_unserved;
    uint32_t guard_503;
} web_diag_t;
void web_diag(web_diag_t *out);
void web_note_heap(uint32_t free_now);   // the free heap now (wifi_mode.c): the request being served keeps its lowest
// Development builds (`wifi conns`): the last WEB_CONNS page and API requests of this session, oldest first. Times are
// ms since the server started; t_open is when the request's connection opened (0 if not seen), result the HTTP
// status sent (negative: the send failed; 0: nothing was sent), bytes the response body's.
#define WEB_CONNS 16
typedef struct {
    uint32_t t_open, t_start, t_end;
    uint32_t bytes, heap_at_start, heap_min_during;
    int16_t result;
    uint8_t kind;
} web_conn_t;
int web_conns(web_conn_t *out, int max);
const char *web_conn_kind(int kind);
