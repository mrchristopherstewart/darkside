#include "update_gate.h"

upd_state_t upd_state(bool usb, bool wifi_ran, bool wifi_active, bool hold_ok)
{
    if (wifi_ran || wifi_active) {
        return UPD_RESTART;
    }
    if (!usb) {
        return UPD_NO_USB;
    }
    if (!hold_ok) {
        return UPD_NA;
    }
    return UPD_OK;
}

const char *upd_state_text(upd_state_t s)
{
    switch (s) {
    case UPD_OK:      return "USB ready";
    case UPD_NO_USB:  return "plug in USB";
    case UPD_RESTART: return "restart first";
    default:          return "not available";
    }
}

bool upd_req_request(upd_req_t *r)
{
    if (*r != UPD_REQ_IDLE && *r != UPD_REQ_ABORTED) {
        return false;
    }
    *r = UPD_REQ_REQUESTED;
    return true;
}

bool upd_req_cancel(upd_req_t *r)
{
    if (*r != UPD_REQ_REQUESTED) {
        return false;
    }
    *r = UPD_REQ_IDLE;
    return true;
}

bool upd_req_take(upd_req_t *r)
{
    if (*r != UPD_REQ_REQUESTED) {
        return false;
    }
    *r = UPD_REQ_RUNNING;
    return true;
}

void upd_req_abort(upd_req_t *r)
{
    if (*r == UPD_REQ_RUNNING) {
        *r = UPD_REQ_ABORTED;
    }
}

bool upd_ui_give_up(upd_req_t r, uint32_t elapsed_ms)
{
    return r == UPD_REQ_ABORTED || r == UPD_REQ_IDLE || elapsed_ms >= UPD_UI_GIVEUP_MS;
}
