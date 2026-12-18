// Update mode (docs/PHASE5-PLAN.md batch 5.5; PLAN D2 "Update mode"): whether it is offered, the request handed from
// the UI to the button task, and when the UI gives up. PURE C, host-tested. power.c holds the request under its lock
// and runs it (power_enter_download); ui_update.c shows it.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// What System's UPDATE MODE item says. The first that applies wins: Wi-Fi ran or is on in this boot ("restart first";
// a restart is the only way back), no USB ("plug in USB"), the hold can't be had ("not available"), else "USB ready".
typedef enum { UPD_OK = 0, UPD_NO_USB, UPD_RESTART, UPD_NA } upd_state_t;
upd_state_t upd_state(bool usb, bool wifi_ran, bool wifi_active, bool hold_ok);
const char *upd_state_text(upd_state_t s);

// The request: IDLE -> REQUESTED (the UI) -> RUNNING (the button task takes it) -> a reset, or ABORTED (a gate failed).
// The UI's cancel only undoes a request not yet taken; once RUNNING, the reset follows in under 1 s (store_flush's lock
// waits are bounded at 500 ms each) or the button task aborts.
typedef enum { UPD_REQ_IDLE = 0, UPD_REQ_REQUESTED, UPD_REQ_RUNNING, UPD_REQ_ABORTED } upd_req_t;
bool upd_req_request(upd_req_t *r);   // IDLE or ABORTED -> REQUESTED; false otherwise (one already pending or running)
bool upd_req_cancel(upd_req_t *r);    // REQUESTED -> IDLE; false otherwise
bool upd_req_take(upd_req_t *r);      // REQUESTED -> RUNNING; false otherwise
void upd_req_abort(upd_req_t *r);     // RUNNING -> ABORTED; nothing otherwise

// The UI's poll (every 100 ms after the request): true = give up and go back to System ("not available"). On ABORTED,
// on IDLE (nothing pending: cancelled elsewhere), or after UPD_UI_GIVEUP_MS with no reset.
#define UPD_UI_GIVEUP_MS 3000
bool upd_ui_give_up(upd_req_t r, uint32_t elapsed_ms);
