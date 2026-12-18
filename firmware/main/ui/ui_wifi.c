// The Wi-Fi mode screen (docs/UX-SPEC.md 10.10, png/29-wifi-P4.png; Phase 4). A leaf dial with one wedge, 180 degrees
// ✓ DONE, which ends Wi-Fi mode and goes back to Settings. Above it: the state, a QR code (3 px modules, a 2-module
// light quiet zone on a white plate), and two lines of text:
//   - waiting for a phone: the join QR (the Wi-Fi QR format, WIFI:T:WPA;S:<ssid>;P:<password>;;), the SSID and
//     the session password (for typing it in by hand);
//   - a phone joined: a second QR with the page's address, http://192.168.4.1/, and that address as text;
//   - an upload: its progress in the title; afterwards its result.
// The QR is made on the device with LVGL's bundled qrcodegen (Project Nayuki, MIT; managed_components/lvgl__lvgl/
// src/extra/libs/qrcode) into two static 212-byte buffers (qrcodegen_BUFFER_LEN_FOR_VERSION(6)). Wi-Fi mode has its own idle timeout
// (wifi_mode.h), so this screen is exempt from the 20 s menu timeout; any touch on it counts as activity.
// Phase 4.4 (docs/PHASE4_4-PLAN.md item 2): a CHANNEL wedge at 270 degrees ("Can't see LifePuck? Change channel")
// steps the AP to the next vetted channel (wifi_chan.h); it shows only while Wi-Fi mode is on, with more than one
// vetted channel, and no upload or slot write open (wifi_mode.c checks again before it acts).
#include <stdio.h>
#include <string.h>
#include "src/extra/libs/qrcode/qrcodegen.h"
#include "images.h"
#include "ui_internal.h"
#include "wifi_chan.h"
#include "wifi_hint.h"
#include "wifi_mode.h"

#define WF_QR_MODULE   3
#define WF_QR_QUIET    2      // modules of light margin on each side
#define WF_QR_TOP      36     // the QR area: y 36..134 (99 px: a version 3 code)
#define WF_QR_AREA     99
#define WF_QR_MAXVER   6
#define WF_TICK_MS     250
#define WF_CHANNEL     4      // the CHANNEL wedge's id (dial_geom.c s_wifi)

static ui_dial_t s_wf;
static uint8_t s_qr[qrcodegen_BUFFER_LEN_FOR_VERSION(WF_QR_MAXVER)];
static uint8_t s_qr_tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(WF_QR_MAXVER)];
static bool s_qr_ok;
static char s_qr_text[96];
static wifi_status_t s_st;      // the status shown
static uint32_t s_shown_gen = ~0u, s_settings_gen = ~0u;
static char s_hint[48];         // Phase 4.4: the second line as last drawn
static bool s_was_active, s_done;

static bool active(wifi_state_t st)
{
    return st == WIFI_STARTING || st == WIFI_ON || st == WIFI_STOPPING;
}

// What the QR says now: the join code until a phone joins, then the page's address; nothing when not on.
static void qr_update(void)
{
    char t[96] = "";
    if (s_st.state == WIFI_ON && s_st.clients > 0) {
        snprintf(t, sizeof(t), "http://%s/", WIFI_AP_IP);
    } else if (s_st.state == WIFI_ON && s_st.ssid[0] && s_st.password[0]) {
        // The SSID and password use only characters the format needn't escape (A-Z a-z 0-9 '-').
        snprintf(t, sizeof(t), "WIFI:T:WPA;S:%s;P:%s;;", s_st.ssid, s_st.password);
    }
    if (strcmp(t, s_qr_text) == 0) {
        return;
    }
    strlcpy(s_qr_text, t, sizeof(s_qr_text));
    s_qr_ok = t[0] && qrcodegen_encodeText(t, s_qr_tmp, s_qr, qrcodegen_Ecc_LOW, 1, WF_QR_MAXVER,
                                           qrcodegen_Mask_AUTO, true);
    memset(s_qr_tmp, 0, sizeof(s_qr_tmp));   // it held the password
}

// Phase 4.4: the second line while Wi-Fi mode is on (wifi_hint.h), and its colour: the password and the SSID dim as
// before, an upload's result lime or red, the advice amber.
static uint32_t hint_now(char *out, size_t len)
{
    wifi_hint_in_t in = { .portal_open = wifi_mode_portal_open(), .clients = s_st.clients, .leaves = s_st.leaves,
                          .requests = s_st.requests_session, .checks_ok = s_st.checks_ok,
                          .uploads = s_st.uploads_session, .since_join_ms = s_st.since_join_ms,
                          .since_dns_ms = s_st.since_dns_ms, .now_ms = lv_tick_get(), .ssid = s_st.ssid,
                          .password = s_st.password, .result = s_st.msg };
    wifi_hint_kind_t k = wifi_hint(&in, out, len);
    if (k == WIFI_HINT_PASSWORD || k == WIFI_HINT_SSID) {
        return TH_DIM;
    }
    if (k == WIFI_HINT_RESULT) {
        return strstr(out, "saved") ? TH_LIME : TH_RED;
    }
    return TH_AMBER;
}

// The CHANNEL wedge for the status shown: on (with the channel now) or hidden. True if that changed.
static bool chan_update(void)
{
    ui_dial_item_t *it = &s_wf.item[WF_CHANNEL];
    bool show = s_st.state == WIFI_ON &&
                wifi_chan_step_allowed(s_st.upload_slot != 0, images_writing(), WIFI_CHAN_VETTED_N);
    char sub[sizeof(it->sub)];
    snprintf(sub, sizeof(sub), "ch %d", s_st.channel);
    int16_t angle = show ? 270 : -1;
    bool changed = it->angle != angle || strcmp(it->sub, sub) != 0;
    it->angle = angle;
    strlcpy(it->sub, sub, sizeof(it->sub));
    return changed;
}

static void qr_draw(lv_draw_ctx_t *ctx)
{
    int n = qrcodegen_getSize(s_qr);
    int plate = (n + 2 * WF_QR_QUIET) * WF_QR_MODULE;
    int x0 = 120 - plate / 2, y0 = WF_QR_TOP + (WF_QR_AREA - plate) / 2;
    th_rect(ctx, x0, y0, plate, plate, 0, 0xFFFFFFu, LV_OPA_COVER, 0, 0, 0);
    int ox = x0 + WF_QR_QUIET * WF_QR_MODULE, oy = y0 + WF_QR_QUIET * WF_QR_MODULE;
    for (int y = 0; y < n; y++) {
        int ry = oy + y * WF_QR_MODULE;
        if (ry > ctx->clip_area->y2 || ry + WF_QR_MODULE - 1 < ctx->clip_area->y1) {
            continue;   // not in this strip
        }
        for (int x = 0; x < n;) {
            if (!qrcodegen_getModule(s_qr, x, y)) {
                x++;
                continue;
            }
            int x1 = x;
            while (x < n && qrcodegen_getModule(s_qr, x, y)) {
                x++;
            }
            th_rect(ctx, ox + x1 * WF_QR_MODULE, ry, (x - x1) * WF_QR_MODULE, WF_QR_MODULE, 0, TH_INK, LV_OPA_COVER, 0,
                    0, 0);
        }
    }
}

static void wf_draw(ui_dial_t *d, lv_draw_ctx_t *ctx)
{
    char title[32], l1[48], l2[48];
    uint32_t tcol = TH_CYAN, c1 = TH_TEXT, c2 = TH_DIM;
    l1[0] = l2[0] = '\0';
    switch (s_st.state) {
    case WIFI_STARTING:
        strcpy(title, "STARTING");
        strcpy(l1, "turning the radio on");
        break;
    case WIFI_ON:
        if (s_st.upload_slot) {
            snprintf(title, sizeof(title), "RECEIVING %d %%", s_st.upload_pct);
            tcol = TH_AMBER;
        } else {
            strcpy(title, "WI-FI UPLOAD");
        }
        if (s_st.clients > 0) {
            snprintf(l1, sizeof(l1), "open %s", WIFI_AP_IP);
        } else {
            strlcpy(l1, s_st.ssid, sizeof(l1));
        }
        c2 = hint_now(l2, sizeof(l2));   // Phase 4.4 (wifi_hint.h): the password, the SSID, or what to do next
        strlcpy(s_hint, l2, sizeof(s_hint));
        break;
    case WIFI_STOPPING:
        strcpy(title, "ENDING");
        strlcpy(l1, s_st.msg, sizeof(l1));
        break;
    case WIFI_FAILED:
        strcpy(title, "WI-FI FAILED");
        tcol = TH_RED;
        strlcpy(l1, s_st.msg, sizeof(l1));
        strcpy(l2, "tap DONE");
        break;
    default:
        strcpy(title, "WI-FI OFF");
        tcol = TH_DIM;
        strlcpy(l1, s_st.msg[0] ? s_st.msg : "radio off", sizeof(l1));
        strcpy(l2, "tap DONE");
        break;
    }
    th_text(ctx, TH_LABEL_B, tcol, LV_OPA_COVER, 120, 30, 0, 1, title);
    if (s_st.state == WIFI_ON && s_qr_ok) {
        qr_draw(ctx);
        th_text(ctx, TH_LABEL_B, c1, LV_OPA_COVER, 120, 149, 0, 0, l1);
        th_text(ctx, TH_LABEL, c2, LV_OPA_COVER, 120, 163, 0, 0, l2);
    } else {
        th_text(ctx, TH_LABEL, c1, LV_OPA_COVER, 120, 96, 0, 0, l1);
        th_text(ctx, TH_MICRO, c2, LV_OPA_COVER, 120, 116, 0, 0, l2);
    }
}

static void wf_act(ui_dial_t *d, int id)
{
    if (id == 3) {
        s_done = true;
        wifi_mode_stop("DONE");
        ui_go(UI_SETTINGS);
    } else if (id == WF_CHANNEL) {
        wifi_mode_request_channel_step();
    }
}

static void wf_press_cb(lv_event_t *e)
{
    wifi_mode_note_activity();   // any touch here keeps Wi-Fi mode up
}

void ui_wifi_show(void)
{
    s_done = false;
    wifi_mode_get(&s_st);
    s_was_active = active(s_st.state);
    s_shown_gen = s_st.gen;
    qr_update();
    chan_update();
    ui_dial_invalidate(&s_wf);
}

static void wf_tick_cb(lv_timer_t *t)
{
    wifi_status_t st;
    wifi_mode_get(&st);
    bool was = s_was_active;
    s_was_active = active(st.state);
    if (ui_current() == UI_WIFI) {
        if (st.gen != s_shown_gen) {
            s_shown_gen = st.gen;
            s_st = st;
            qr_update();
            chan_update();
            ui_dial_invalidate(&s_wf);
        } else {
            // Phase 4.4: what the hint and the CHANNEL wedge read that changes with no new status generation (requests,
            // checks, the times; a slot write opening or closing)
            s_st.requests_session = st.requests_session;
            s_st.checks_ok = st.checks_ok;
            s_st.since_join_ms = st.since_join_ms;
            s_st.since_dns_ms = st.since_dns_ms;
            bool redraw = chan_update();
            if (s_st.state == WIFI_ON) {
                char h[sizeof(s_hint)];
                hint_now(h, sizeof(h));
                redraw = redraw || strcmp(h, s_hint) != 0;
            }
            if (redraw) {
                ui_dial_invalidate(&s_wf);
            }
        }
        if (was && st.state == WIFI_OFF && !s_done) {
            ui_set_last_input("wifi ended");
            ui_go(UI_COUNTER);   // ended by itself (idle, battery, soft-off, devcmd): back to the counter
        }
    } else if (st.state != WIFI_ON && s_st.password[0]) {
        memset(&s_st, 0, sizeof(s_st));   // the screen's copy of the password goes with the session
        memset(s_hint, 0, sizeof(s_hint));
        s_qr_text[0] = '\0';
        s_qr_ok = false;
        memset(s_qr, 0, sizeof(s_qr));
    }
    if (ui_current() == UI_SETTINGS && st.gen != s_settings_gen) {
        s_settings_gen = st.gen;
        ui_settings_refresh(~0u);   // the WI-FI wedge's sub-label follows the state
    }
    memset(&st, 0, sizeof(st));
}

lv_obj_t *ui_wifi_create(void)
{
    for (int k = 0; k < 6; k++) {
        s_wf.item[k].angle = -1;
    }
    s_wf.item[3] = (ui_dial_item_t){ .angle = 180, .tid = 3, .icon = IC_OK, .label = "DONE", .label_ls = 1,
                                     .accent = TH_LIME };
    s_wf.item[WF_CHANNEL] = (ui_dial_item_t){ .angle = -1, .tid = WF_CHANNEL, .icon = IC_NONE, .label = "CHANNEL",
                                              .label_ls = 0, .accent = TH_AMBER };   // shown by chan_update
    s_wf.act = wf_act;
    s_wf.draw = wf_draw;
    lv_obj_t *scr = ui_dial_create(&s_wf, DS_WIFI);
    lv_obj_add_event_cb(scr, wf_press_cb, LV_EVENT_PRESSED, NULL);
    lv_timer_create(wf_tick_cb, WF_TICK_MS, NULL);
    return scr;
}

#if CONFIG_LIFEPUCK_DEV_BUILD
const ui_dial_t *devcmd_ui_wifi_dial(void)
{
    return &s_wf;
}
#endif
