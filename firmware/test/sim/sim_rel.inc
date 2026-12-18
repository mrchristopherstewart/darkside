// Release plan R2 ("Release build in the test harness"): what the simulator runs when it is compiled without
// CONFIG_LIFEPUCK_DEV_BUILD (run_sim.ps1 -Release, the release build's own sdkconfig.h). The dev run's checks read the
// dev-only hooks (devcmd ui-boxes, the dial and coin accessors, the image shadow and plate), so they are not compiled
// here; instead this runs the release UI through LVGL's input path: the A1 number frames (check_counter.py checks
// them, as in the dev run), the touch targets of the dials whose live set does not depend on the game (A7, which needs
// no hook) and a dump of every screen. sim_r2b.inc's soak follows (it reaches the coin flip on the release source).
// Check names start "REL ".
#include "images.h"
#include "power.h"
#include "sim_flash.h"
#include "update_gate.h"

static void p4_boot_load(void)   // as sim_p4.inc: LP_SIM_IMAGES slot files, as if written to flash before the boot
{
    const char *dir = getenv("LP_SIM_IMAGES");
    if (dir) {
        printf("REL: %d slot files loaded from %s\n", sim_flash_load_dir(dir), dir);
    }
}

// power.c's Update mode calls, as sim_p55.inc's stubs (the sim has USB; nobody takes the request).
static upd_req_t s_rel_req;
int power_update_offer(void) { return UPD_OK; }
bool power_request_download(void) { return upd_req_request(&s_rel_req); }
int power_download_state(void) { return s_rel_req; }
void power_download_cancel(void) { upd_req_cancel(&s_rel_req); }

static void rel_tests(void)
{
    // A1: the 78 Appendix A values as frames, as the dev run makes them (run_sim.ps1 runs check_counter.py on both).
    app_set_color(0, 0x070A14);
    app_set_color(1, 0x070A14);
    run_ms(1600);
    static const int tests[CL_COUNT][6] = { { 0, 1, 4, 6, 8, 9 }, { 10, 20, 30, 44, 88, 0 }, { 100, 444, 888, 999, 0, 0 },
                                            { -1, -6, -8, -9, 0, 0 }, { -10, -44, -88, 0, 0, 0 },
                                            { -100, -444, -888, -999, 0, 0 } };
    static const int ntests[CL_COUNT] = { 6, 5, 4, 4, 3, 4 };
    int frames = 0;
    for (int players = 1; players <= 2; players++) {
        if (G()->players != players) {
            app_toggle_players();
        }
        for (int c = 0; c < CL_COUNT; c++) {
            for (int k = 0; k < ntests[c]; k++) {
                char name[32];
                set_life_direct(0, tests[c][k]);
                set_life_direct(1, tests[c][k]);
                snprintf(name, sizeof(name), "%s_%d", players == 1 ? "1P" : "2P", tests[c][k]);
                save_raw(name);
                frames++;
            }
        }
    }
    check(frames == 52, "REL A1 frames: %d (26 values in 1P, 26 in 2P)", frames);
    app_reset();
    set_life_direct(0, 20);
    set_life_direct(1, 20);

    // A7 on the dials whose live targets do not depend on the game (2P, no history, timer off).
    static const int sl_live[] = { 0, 1, 2, 3, 4, 5, DIAL_CENTRE };
    a7_screen("setlife", DS_SETLIFE, sl_live, 7);
    static const int col_live2[] = { COL_DONE, COL_NEXT, COL_PREV, COL_PLAYER };
    a7_screen("colours", DS_COLOURS_2P, col_live2, 4);
    static const int st_live[] = { 0, 1, 2, 3, 5, DIAL_CENTRE };
    a7_screen("settings", DS_SETTINGS, st_live, 6);
    static const int br_live[] = { BR_MINUS, BR_PLUS, DIAL_CENTRE };
    a7_screen("brightness", DS_BRIGHTNESS, br_live, 3);
    static const int ao_live[] = { 0, 1, 2, 3, 4, 5, DIAL_CENTRE };
    a7_screen("autooff", DS_AUTOOFF, ao_live, 7);
    app_set_brightness(60);
    app_set_autooff(true, 8);
    if (G()->timer.state != GAME_TIMER_OFF) {
        app_timer_enable(false);
    }

    // Every screen the user can reach draws and stays shown (the stitched dumps are kept for a look).
    static const char *const scr[] = { "counter", "menu", "setlife", "colours", "timer", "history", "settings",
                                       "brightness", "autooff", "system", "coin", "wifi" };
    int shown = 0;
    for (size_t i = 0; i < sizeof(scr) / sizeof(scr[0]); i++) {
        ui_show_screen(scr[i]);
        run_ms(400);
        char name[48];
        snprintf(name, sizeof(name), "rel-%02d-%s", (int)i, scr[i]);
        dump(name);
        shown += screen_is(scr[i]);
    }
    check(shown == (int)(sizeof(scr) / sizeof(scr[0])), "REL every screen shows (%d of %d)", shown,
          (int)(sizeof(scr) / sizeof(scr[0])));
    ui_show_screen("counter");
    run_ms(300);
}
