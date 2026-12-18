// Phase 5 batch 5.5 simulator checks (docs/PHASE5-PLAN.md "Batch 5.5", Tests: Sim): Update mode's item on System, its
// confirm and its Update state, drawn by the real ui_screens.c and ui_update.c. power.c is a stub here: the offer is
// s_p55_offer, and the request machine is the real update_gate.c, answered by a stand-in for the button task
// (s_p55_answer). Included by sim_main.c after sim_p54.inc (the stubs must come before sim_main.c's System section,
// which uses them). Check names start "P55 "; dumps "p5-", ui-boxes "p5a7-" (the plan's naming rule).

#include "power.h"
#include "update_gate.h"

enum { P55_ANS_NONE, P55_ANS_ABORT, P55_ANS_RUN };   // the stand-in's answer: leave it pending, abort it, or take it
static int s_p55_offer = UPD_OK;                     // the sim has USB
static int s_p55_answer = P55_ANS_NONE;
static upd_req_t s_p55_req;
static int s_p55_requests, s_p55_cancels;

int power_update_offer(void) { return s_p55_offer; }
bool power_request_download(void)
{
    s_p55_requests++;
    if (!upd_req_request(&s_p55_req)) {
        return false;
    }
    if (s_p55_answer != P55_ANS_NONE) {
        upd_req_take(&s_p55_req);
        if (s_p55_answer == P55_ANS_ABORT) {
            upd_req_abort(&s_p55_req);
        }
    }
    return true;
}
int power_download_state(void) { return s_p55_req; }
void power_download_cancel(void)
{
    s_p55_cancels++;
    upd_req_cancel(&s_p55_req);
}

static const char *p55_state(void)   // "closed", "confirm" or "entering", from ui-boxes
{
    const char *b = boxes();
    return strstr(b, "\"state\":\"confirm\"") ? "confirm" : strstr(b, "\"state\":\"entering\"") ? "entering" :
           strstr(b, "\"state\":\"closed\"") ? "closed" : "?";
}

static bool p55_item(const char *sub, bool live)   // System's UPDATE MODE item: its sub-label, and live or dimmed
{
    const ui_dial_t *d = devcmd_ui_dial_of(UI_SYSTEM);
    return strcmp(d->item[3].sub, sub) == 0 && d->item[3].dim == !live;
}

static void p55_reset(int offer, int answer)
{
    s_p55_offer = offer;
    s_p55_answer = answer;
    s_p55_req = UPD_REQ_IDLE;
    s_p55_requests = s_p55_cancels = 0;
    ui_show_screen("system");
    run_ms(50);
}

static void p55_tests(void)
{
    // The offer's four texts, each in its wedge (dial_text_fit), and live only for "USB ready".
    static const struct { int offer; const char *sub, *dump; } of[] = {
        { UPD_OK, "USB ready", "p5-system-usb" }, { UPD_NO_USB, "plug in USB", "p5-system-nousb" },
        { UPD_RESTART, "restart first", "p5-system-restart" }, { UPD_NA, "not available", NULL },
    };
    int of_ok = 0;
    for (unsigned i = 0; i < sizeof(of) / sizeof(of[0]); i++) {
        p55_reset(of[i].offer, P55_ANS_NONE);
        if (of[i].dump) {
            dump(of[i].dump);
        }
        bool item = p55_item(of[i].sub, of[i].offer == UPD_OK);
        dial_text_fit("system");
        tap(120, 190);
        bool opened = strcmp(p55_state(), "confirm") == 0;
        of_ok += item && opened == (of[i].offer == UPD_OK) && screen_is("system");
    }
    check(of_ok == 4, "P55 system: USB ready (live, opens the confirm), plug in USB, restart first, not available (dimmed, "
          "inert) (%d of 4)", of_ok);

    // It stays current: the 1 s refresh while System is shown.
    p55_reset(UPD_OK, P55_ANS_NONE);
    s_p55_offer = UPD_NO_USB;
    run_ms(1100);
    bool unplug = p55_item("plug in USB", false);
    s_p55_offer = UPD_OK;
    run_ms(1100);
    check(unplug && p55_item("USB ready", true), "P55 system: an unplug and a replug show within 1 s each");

    // The confirm: its look, its targets, 300 ms does nothing, a tap outside cancels, 6 s without a touch cancels.
    p55_reset(UPD_OK, P55_ANS_NONE);
    tap(120, 190);
    run_ms(30);
    dump("p5-update-confirm");
    save_boxes("p5a7-update-confirm");
    const char *b = boxes();
    bool look = strcmp(p55_state(), "confirm") == 0 && strstr(b, "\"targets\":[{\"id\":0,\"kind\":\"disc\",\"c\":[120.0,136.0]") &&
                count(95, 145, 111, 161, TH_AMBER) > 20 && count(0, 239, 36, 50, TH_TEXT) > 60;
    check(look, "P55 confirm: UPDATE MODE? over System, an amber HOLD disc at (120, 136), DS_CONFIRM's targets: %s", b);
    press(120, 136, 300);
    bool early = strcmp(p55_state(), "confirm") == 0 && s_p55_requests == 0 && strcmp(last(), "update released early") == 0;
    tap(120, 20);
    bool cancel = strcmp(p55_state(), "closed") == 0 && strcmp(last(), "update cancel") == 0 && s_p55_requests == 0;
    tap(120, 190);
    run_ms(6100);
    bool idle = strcmp(p55_state(), "closed") == 0 && strcmp(last(), "update timeout") == 0 && screen_is("system");
    check(early && cancel && idle, "P55 confirm: 300 ms does nothing (%d), a tap outside cancels (%d), 6 s idle cancels (%d)",
          early, cancel, idle);
    static const int sy_live[] = { 0, 3 };
    a7_screen("system", DS_SYSTEM, sy_live, 2);

    // 900 ms reaches power_request_download; the Update state is drawn opaque and blocks the dim. Left pending (no
    // reset in the sim), the UI gives up at 3 s: the request cancelled, System with "not available".
    p55_reset(UPD_OK, P55_ANS_NONE);
    tap(120, 190);
    press(120, 136, 900);
    run_ms(30);
    dump("p5-update-entering");
    int voidpx = count(0, 239, 0, 50, TH_VOID) + count(0, 239, 200, 239, TH_VOID);
    bool entering = strcmp(p55_state(), "entering") == 0 && s_p55_requests == 1 && s_p55_req == UPD_REQ_REQUESTED &&
                    strcmp(last(), "update enter") == 0 && (s_dim_mask & DIMBLK_UPDATE) &&
                    count(30, 210, 95, 115, TH_AMBER) > 60 && count(20, 220, 125, 162, TH_TEXT) > 100 &&
                    voidpx == 240 * 51 + 240 * 40;
    tap(120, 136);
    tap(120, 20);
    bool swallow = strcmp(p55_state(), "entering") == 0 && s_p55_requests == 1;
    run_ms(3000);
    bool back = strcmp(p55_state(), "closed") == 0 && s_p55_cancels >= 1 && s_p55_req == UPD_REQ_IDLE &&
                p55_item("not available", false) && !(s_dim_mask & DIMBLK_UPDATE) && screen_is("system") &&
                strcmp(last(), "update not available") == 0;
    check(entering && swallow && back, "P55 enter: 900 ms -> the request, the Update state opaque (void %d), the dim "
          "blocked, taps swallowed (%d); no reset in 3 s -> cancelled, back with not available (%d)", voidpx, swallow, back);

    // The stand-in aborts (a gate failed in the button task): back at the next 100 ms poll with "not available", and
    // it stays so (the 1 s refresh does not undo it) until System is left; then "USB ready" again.
    p55_reset(UPD_OK, P55_ANS_ABORT);
    tap(120, 190);
    press(120, 136, 900);
    bool ab = strcmp(p55_state(), "closed") == 0 && s_p55_requests == 1 && p55_item("not available", false);
    run_ms(1100);
    bool sticky = p55_item("not available", false);
    tap(120, 190);
    bool inert = strcmp(p55_state(), "closed") == 0;
    tap(120, 20);   // the top wedge: SETTINGS
    bool left = screen_is("settings");
    ui_show_screen("system");
    run_ms(50);
    check(ab && sticky && inert && left && p55_item("USB ready", true), "P55 abort: back with not available, sticky (%d) "
          "and inert (%d) until System is left (%d), then USB ready", sticky, inert, left);

    // Taken (RUNNING) but no reset in 3 s: the cancel changes nothing, the UI still goes back.
    p55_reset(UPD_OK, P55_ANS_RUN);
    tap(120, 190);
    press(120, 136, 900);
    run_ms(3000);
    check(strcmp(p55_state(), "closed") == 0 && s_p55_req == UPD_REQ_RUNNING && p55_item("not available", false),
          "P55 running, no reset in 3 s: back with not available; the request is not undone (state %d)", s_p55_req);

    // System left with the overlay up (devcmd screen): the confirm, and the Update state, close with it; a pending
    // request is cancelled.
    char uj[256];
    p55_reset(UPD_OK, P55_ANS_NONE);
    tap(120, 190);
    ui_show_screen("settings");
    run_ms(100);
    devcmd_ui_update_json(uj, sizeof(uj));
    bool gone1 = strstr(uj, "\"state\":\"closed\"") != NULL;
    ui_show_screen("system");
    run_ms(50);
    tap(120, 190);
    press(120, 136, 900);
    ui_show_screen("settings");
    run_ms(200);
    devcmd_ui_update_json(uj, sizeof(uj));
    bool gone2 = strstr(uj, "\"state\":\"closed\"") != NULL && s_p55_cancels >= 1 && s_p55_req == UPD_REQ_IDLE &&
                 !(s_dim_mask & DIMBLK_UPDATE);
    check(gone1 && gone2, "P55 left: System left with the confirm (%d) or the Update state (%d) up: it closes, the request "
          "cancelled", gone1, gone2);

    p55_reset(UPD_OK, P55_ANS_NONE);
    ui_show_screen("counter");
    run_ms(30);
}
