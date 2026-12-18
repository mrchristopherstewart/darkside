// Shared by the screen files. Layout and look live in the screen files only (and counter_layout.c / dial_geom.c
// for the geometry), so the UI never touches app.c's or game.c's logic.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "dial_geom.h"
#include "lvgl.h"
#include "sdkconfig.h"
#include "ui_theme.h"

typedef enum {
    UI_COUNTER,
    UI_MENU,
    UI_SETLIFE,
    UI_COLOURS,
    UI_TIMER,
    UI_HISTORY,
    UI_SETTINGS,
    UI_BRIGHTNESS,
    UI_AUTOOFF,
    UI_SYSTEM,
    UI_COIN,       // Phase 5: the coin flip (before the bring-up screens, so it has the 20 s menu timeout)
    UI_PATTERN,    // bring-up screens (Phase 1), reached by devcmd screen
    UI_TOUCH,
    UI_BATTERY,
    UI_WIFI,       // Phase 4: Wi-Fi mode (after the bring-up screens, so it has no 20 s menu timeout: its own)
    UI_SCREEN_COUNT
} ui_screen_t;

#define UI_MENU_IDLE_MS 20000   // every menu screen returns to the counter after 20 s without a touch (UX-SPEC 9)

void ui_go(ui_screen_t s);   // load that screen and refresh it (caller holds the LVGL lock)
ui_screen_t ui_current(void);
void ui_set_last_input(const char *text);

// Helpers.
lv_obj_t *ui_new_screen(void);
void ui_passive(lv_obj_t *obj);   // decoration: never takes input; presses and gestures go to the parent
lv_obj_t *ui_text(lv_obj_t *parent, const lv_font_t *font, lv_align_t align, int x, int y, const char *text);
lv_obj_t *ui_rect(lv_obj_t *parent, int x, int y, int w, int h, uint32_t rgb);

// The counter's colour field and life numbers (UX-SPEC 5 and 7.1): the counter screen and the colour roller's live
// preview draw it the same way. Each half draws its player's number and 6/9 bar in its own LV_EVENT_DRAW_MAIN, after
// its colour (UX-SPEC 4.4 fallback 1: no lv_label, so no line_height / 4 extra draw area), and a change invalidates
// only the old and the new ink boxes (A13).
// Phase 4: a half can show an image slot instead of its colour (images.h). The half then draws the image's pixels
// itself, straight from the flash map into the draw buffer (no LVGL image decoder, no RAM copy), and reports that it
// covers its area (LV_EVENT_COVER_CHECK), so nothing under it is drawn. The digits take their auto-contrast colour
// from the image's baked band (its band_rgb), and are drawn opaque as on a colour (UX-SPEC 4.1, Phase 4 amendment).
typedef struct {
    const lv_font_t *font;   // NULL: nothing drawn
    char txt[8];
    lv_color_t col;
    lv_area_t box;           // where the Phase 3 lv_label was: pen x, baseline - (line_height - base_line), text width
    lv_area_t ink;           // every pixel the glyphs and the bar can set
    lv_area_t bar;           // the 6/9 bar; x2 < x1: none
    const uint8_t *img;      // the half's image pixels (240 x 240, RGB565 BE), or NULL: its colour
    int16_t img_dx;          // image column = screen column + img_dx (2P with two different images: 60 / -60)
    int8_t shadow;           // the drop shadow's offset down-right in px (images with IMGSLOT_FLAG_SHADOW), 0: none
    lv_color_t shadow_col;   // void under white digits, white under ink digits (the other one, by contrast)
} ui_num_t;
typedef struct {
    lv_obj_t *half[2], *seam;
    ui_num_t num[2];
    int shown_players, shown_life[2];
    uint32_t shown_bg[2];
    int shown_img[2];        // image slot shown, -1: none
    uint32_t shown_img_gen;  // images_generation() when laid out
    int shown_shadow_px;     // the shadow offset setting when laid out
    bool valid;
} ui_field_t;
void ui_field_create(ui_field_t *f, lv_obj_t *parent);
// bg: each player's colour; img: each player's image slot (0..17) or -1. A slot that isn't valid shows the colour.
void ui_field_show(ui_field_t *f, int players, const int life[2], const uint32_t bg[2], const int img[2]);
bool ui_field_has_image(const ui_field_t *f);   // a half on show draws an image
// The image slot each player shows from the settings (-1: the colour), for ui_field_show.
void ui_settings_images(int img[2]);
const lv_font_t *ui_digits_font(int cl_font);

// A dial screen (UX-SPEC 10, 11.1): one screen object for input and one full-screen child drawn in
// LV_EVENT_DRAW_MAIN on top of everything else on the screen. Targets come from dial_geom.c.
typedef struct ui_dial ui_dial_t;
typedef struct {
    int16_t angle;          // the wedge axis (compass degrees); -1: no wedge
    int8_t tid;             // the dial_geom target it draws (its pressed highlight); the wedge id k by default
    th_icon_t icon;
    const char *label;      // SemiBold 15, upper case
    const lv_font_t *label_font;   // NULL: SemiBold 15; a narrower font where even letter spacing 0 is too wide
    int8_t label_ls;        // the label's letter spacing: 1, or 0 where 1 would cross the wedge's edges
    char sub[24];           // SemiBold 12, in the accent colour
    int8_t sub_ls;          // the sub-label's letter spacing: 0, or -1 where 0 would leave the wedge (ui_dial_fit_sub)
    char big[12];           // Bold 22, in the accent colour (steppers)
    uint32_t accent;        // 0: cyan
    bool dim;               // a Phase 4/5 preview or a locked control: 38 %, and no hit region
} ui_dial_item_t;
struct ui_dial {
    lv_obj_t *scr, *canvas;
    dial_screen_t geom;
    ui_dial_item_t item[6];      // by wedge id (k * 60 degrees)
    bool draw_wedges;            // false: the screen draws its own chrome (colours)
    int centre_r;                // visual radius of the centre disc; 0 = none
    uint32_t centre_accent;      // 0: cyan
    bool centre_live;            // the centre has an action
    int pressed;                 // the target id under the finger, -1 if none
    bool gesture_seen, repeated;
    int press_target;            // index into the target table, -1
    lv_timer_t *rep;
    void (*draw)(ui_dial_t *d, lv_draw_ctx_t *ctx);   // the centre's content and anything else
    void (*act)(ui_dial_t *d, int id);
    void (*drag)(ui_dial_t *d, int id, int x, int y);
    void (*gesture)(ui_dial_t *d, lv_dir_t dir);
    bool (*enabled)(int id, void *ctx);               // NULL: wedges by item[].dim, the centre by centre_live
};
lv_obj_t *ui_dial_create(ui_dial_t *d, dial_screen_t geom);
void ui_dial_invalidate(ui_dial_t *d);
void ui_dial_invalidate_item(ui_dial_t *d, int k);   // one wedge's area (and the centre disc)
void ui_dial_fit_sub(ui_dial_t *d, int k);            // item k's sub_ls: -1 only where spacing 0 leaves its wedge
bool ui_dial_enabled(int id, void *ctx);
bool ui_dial_all_enabled(int id, void *ctx);          // for screens whose targets are all live

// Each screen: create (once, at boot), show (on entry) and refresh (from the model; what = APP_CHANGED_* bits).
lv_obj_t *ui_counter_create(void);
void ui_counter_show(void);
void ui_counter_refresh(unsigned what);
bool ui_counter_radial_open(void);
const char *ui_counter_radial_selection(void);
const char *ui_counter_confirm(void);
lv_obj_t *ui_menu_create(void);
void ui_menu_refresh(unsigned what);
lv_obj_t *ui_setlife_create(void);
void ui_setlife_show(void);
lv_obj_t *ui_colours_create(void);
void ui_colours_show(void);
void ui_colours_refresh(unsigned what);
lv_obj_t *ui_timer_create(void);
void ui_timer_refresh(unsigned what);
lv_obj_t *ui_history_create(void);
void ui_history_show(void);
void ui_history_refresh(unsigned what);
// A History row's layout (R2): the first step of the cascade that leaves 4 px of ink between the change (left edge 54),
// the totals and the time (right edge 200): 0 as drawn before, 1 the time without its seconds ("12m", "1h05"), 2 and
// the change in SemiBold 12, 3 and the totals in SemiBold 12 (drawn as 3 even if it does not fit). Writes the time as
// shown to tm (from 100 h hours only at every step, "123h", and "999h+" from 1000 h); *cf, *tf: the change's and the
// totals' fonts; *right: the totals' right edge.
int ui_history_fit(const char *dv, const char *tot, uint32_t ts_s, char *tm, size_t len, const lv_font_t **cf,
                   const lv_font_t **tf, int *right);
lv_obj_t *ui_settings_create(void);
void ui_settings_refresh(unsigned what);
lv_obj_t *ui_brightness_create(void);
void ui_brightness_refresh(unsigned what);
lv_obj_t *ui_autooff_create(void);
void ui_autooff_refresh(unsigned what);
lv_obj_t *ui_system_create(void);
void ui_system_show(void);       // Phase 5 batch 5.5: the overlay closed, the sticky "not available" cleared
void ui_system_refresh(void);    // the UPDATE MODE item from power_update_offer(); redraws only on a change
#if CONFIG_LIFEPUCK_DEV_BUILD
const char *ui_system_version(void);   // R4: the version line System shows (PROJECT_VER, in both builds)
const char *ui_system_about(uint32_t *ink);   // R4: its third line and ink (dev: DEV BUILD, amber; release: OFL fonts)
#endif
lv_obj_t *ui_coin_create(void);
void ui_coin_show(void);
lv_obj_t *ui_wifi_create(void);
void ui_wifi_show(void);
void ui_bringup_create(lv_obj_t *pattern, lv_obj_t *touch, lv_obj_t *battery);
void ui_lowbatt_create(void);    // Phase 5.3: the 1 s battery sample, on every screen
int ui_lowbatt_shown(void);      // the percent the plate shows (batt_ui.c); -1 before the first sample
void ui_splash_create(void);     // ui_start, under its lock: the boot splash, if ui_splash_request came first
// Phase 5 batch 5.5: Update mode's confirm and Update state over System (ui_update.c).
void ui_update_create(lv_obj_t *system_scr);
void ui_update_open(void);       // the confirm (System's UPDATE MODE item, when it offers "USB ready")
void ui_update_close(void);      // System shown: no overlay, and the sticky "not available" cleared
bool ui_update_failed(void);     // the last attempt gave up: the item says "not available" until System is left

#if CONFIG_LIFEPUCK_DEV_BUILD
// devcmd ui-boxes: one JSON object for the screen on show (UX-SPEC 12 item 6, A6 / A7 / A12).
int devcmd_ui_counter_boxes(char *buf, size_t len);
int devcmd_ui_dial_boxes(const ui_dial_t *d, char *buf, size_t len);
const ui_dial_t *devcmd_ui_dial_of(ui_screen_t s);
const ui_dial_t *devcmd_ui_wifi_dial(void);
const ui_dial_t *devcmd_ui_coin_dial(void);
const char *devcmd_ui_coin_state(void);   // "idle", "flipping", or the result shown: "heads", "tails", "p1", "p2"
int devcmd_ui_lowbatt_json(char *buf, size_t len);   // Phase 5.3: ui-boxes' battery keys, on every screen
int devcmd_ui_update_targets(char *buf, size_t len);  // Phase 5.5: the overlay's targets on System; 0 while closed
int devcmd_ui_update_json(char *buf, size_t len);     // Phase 5.5: ui-boxes' "update" key on System
#endif
