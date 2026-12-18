// The menu screens (docs/UX-SPEC.md rev 2, sections 9 and 10): the Menu hub, Set Life, the colour roller, Timer,
// History, the Settings hub, Brightness, Auto-off and System. Every one is a dial (ui_dial.c): six wedges around a
// centre disc, hit-tested by dial_geom.c. Phase 4/5 items keep their places, dimmed and inert (UX-SPEC 10).
// Back rules (UX-SPEC 9): on a hub the centre goes back; on a leaf the top wedge (0 degrees) goes back.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app.h"
#include "counter_layout.h"
#include "esp_app_desc.h"
#include "game.h"
#include "images.h"
#include "power.h"
#include "product.h"
#include "settings.h"
#include "ui_internal.h"
#include "update_gate.h"
#include "wifi_mode.h"

static void fmt_signed(char *buf, size_t len, int v, bool plus)   // "+10", "-3" with the true minus, "30"
{
    snprintf(buf, len, "%s%d", v < 0 ? TH_MINUS : plus && v > 0 ? "+" : "", abs(v));
}

static void item(ui_dial_t *d, int k, th_icon_t icon, const char *label, const char *sub, uint32_t accent, bool dim)
{
    ui_dial_item_t *it = &d->item[k];
    it->angle = (int16_t)(k * 60);
    it->tid = (int8_t)k;
    it->icon = icon;
    it->label = label;
    it->label_font = NULL;
    it->label_ls = 1;
    snprintf(it->sub, sizeof(it->sub), "%s", sub ? sub : "");
    it->sub_ls = 0;
    it->big[0] = '\0';
    it->accent = accent;
    it->dim = dim;
}

// A label too wide for its wedge at letter spacing 1 (it ran into the 4 px gap, under the next wedge, or under the
// edge arc: Phase 3.1, Karen's device run; the simulator's dial check finds them): spacing 0, and a narrower font
// (font != NULL) where even that is too wide.
static void narrow(ui_dial_t *d, int k, const lv_font_t *font)
{
    d->item[k].label_ls = 0;
    d->item[k].label_font = font;
}

static void step(ui_dial_t *d, int k, const char *big, const char *sub, uint32_t accent)
{
    item(d, k, IC_NONE, NULL, sub, accent, false);
    snprintf(d->item[k].big, sizeof(d->item[k].big), "%s", big);
}

static void none_items(ui_dial_t *d)
{
    for (int k = 0; k < 6; k++) {
        d->item[k].angle = -1;
    }
}

// ---------- Undo (Phase 5, docs/PHASE5-PLAN.md batch 5.1): Menu 300 degrees and History 180 degrees ----------
// The wedge says what a tap would undo ("-3 P2"; "-3" in 1P: the newest burst, negated), or "nothing" (dimmed, inert:
// no history, or the lives no longer match the newest record, e.g. after a Set Life). A tap acts in place (UX-SPEC 9):
// the sub-label says "undone" in lime for 1.2 s, then the next burst or "nothing". (This replaces UX-SPEC 10.10's
// "UNDO" chip over the player: the counter is not on screen here.)
#define UI_UNDONE_MS 1200
static lv_timer_t *s_undone;   // running for UI_UNDONE_MS after an undo

static void undone_end_cb(lv_timer_t *t)
{
    s_undone = NULL;   // a one-shot timer: LVGL deletes it after this call
    if (ui_current() == UI_MENU) {
        ui_menu_refresh(~0u);
    } else if (ui_current() == UI_HISTORY) {
        ui_history_refresh(~0u);
    }
}

static void undo_item(ui_dial_t *d, int k)
{
    const game_t *g = app_game();
    char sub[24];
    int p = 0, sum = 0;
    bool avail = game_undo_available(g) && game_burst_newest(g, &p, &sum) > 0;
    if (s_undone) {
        strcpy(sub, "undone");
    } else if (avail) {
        char v[12];
        fmt_signed(v, sizeof(v), -sum, true);
        if (g->players == 2) {
            snprintf(sub, sizeof(sub), "%s P%c", v, p ? '2' : '1');
        } else {
            snprintf(sub, sizeof(sub), "%s", v);
        }
    } else {
        strcpy(sub, "nothing");
    }
    item(d, k, IC_UNDO, "UNDO", sub, s_undone ? TH_LIME : 0, !avail && !s_undone);
}

static void undo_act(void)
{
    if (!game_undo_available(app_game())) {
        return;   // only while "undone" shows with nothing left: the wedge stays live for those 1.2 s
    }
    if (s_undone) {
        lv_timer_reset(s_undone);
    } else {
        s_undone = lv_timer_create(undone_end_cb, UI_UNDONE_MS, NULL);
        lv_timer_set_repeat_count(s_undone, 1);
    }
    app_undo();   // its change redraws the screen on show, with "undone"
}

// ---------- the Menu hub (UX-SPEC 10.1) ----------
static ui_dial_t s_menu;

void ui_menu_refresh(unsigned what)
{
    const game_t *g = app_game();
    char sub[24];
    if (g->timer.state == GAME_TIMER_OFF) {
        strcpy(sub, "off");
    } else {
        game_format_hms(g->timer.remaining_s, sub, sizeof(sub));
    }
    if (what == APP_CHANGED_TIMER && strcmp(sub, s_menu.item[0].sub) == 0) {
        return;   // a timer tick that changed nothing shown
    }
    th_icon_t ic = g->timer.state == GAME_TIMER_RUNNING ? IC_PAUSE : IC_PLAY;
    if (what == APP_CHANGED_TIMER) {   // only the TIMER wedge's time left: redraw that wedge alone
        item(&s_menu, 0, ic, "TIMER", sub, 0, false);
        ui_dial_invalidate_item(&s_menu, 0);
        return;
    }
    item(&s_menu, 0, ic, "TIMER", sub, 0, false);
    char sl[24];
    if (g->players == 2) {
        char a[8], b[8];
        fmt_signed(a, sizeof(a), g->start_life[0], false);
        fmt_signed(b, sizeof(b), g->start_life[1], false);
        snprintf(sl, sizeof(sl), "%s / %s", a, b);
    } else {
        fmt_signed(sl, sizeof(sl), g->start_life[0], false);
    }
    item(&s_menu, 1, IC_HEART, "SET LIFE", sl, 0, false);
    ui_dial_fit_sub(&s_menu, 1);   // letter spacing -1 where "-100 / -100" and wider leave the wedge (R2)
    item(&s_menu, 2, IC_PALETTE, "COLOURS", NULL, 0, false);
    narrow(&s_menu, 2, NULL);
    item(&s_menu, 3, IC_GEAR, "SETTINGS", NULL, 0, false);
    item(&s_menu, 4, IC_COIN, "COIN FLIP", NULL, 0, false);       // Phase 5: live
    narrow(&s_menu, 4, NULL);
    undo_item(&s_menu, 5);                                          // Phase 5: live
    ui_dial_invalidate(&s_menu);
}

static void menu_act(ui_dial_t *d, int id)
{
    static const ui_screen_t to[4] = { UI_TIMER, UI_SETLIFE, UI_COLOURS, UI_SETTINGS };
    if (id >= 0 && id < 4) {
        ui_go(to[id]);
    } else if (id == 4) {
        ui_go(UI_COIN);
    } else if (id == 5) {
        undo_act();
    } else if (id == DIAL_CENTRE) {
        ui_go(UI_COUNTER);
    }
}

static void menu_draw(ui_dial_t *d, lv_draw_ctx_t *ctx)
{
    th_icon(ctx, IC_CLOSE, 120, 116, TH_DIM, LV_OPA_COVER);
    th_text(ctx, TH_MICRO, TH_DIM, LV_OPA_COVER, 120, 138, 0, 1, "CLOSE");
}

lv_obj_t *ui_menu_create(void)
{
    s_menu.centre_r = 36;
    s_menu.centre_live = true;
    s_menu.act = menu_act;
    s_menu.draw = menu_draw;
    lv_obj_t *scr = ui_dial_create(&s_menu, DS_MENU);
    ui_menu_refresh(~0u);
    return scr;
}

// ---------- Set Life (UX-SPEC 10.2) ----------
static ui_dial_t s_sl;
static int s_sl_p, s_sl_v[2];

void ui_setlife_show(void)
{
    const game_t *g = app_game();
    s_sl_p = 0;
    s_sl_v[0] = g->start_life[0];
    s_sl_v[1] = g->start_life[1];
    s_sl.centre_live = g->players == 2;   // 2P: tap the value to switch player
    ui_dial_invalidate(&s_sl);
}

static void sl_act(ui_dial_t *d, int id)
{
    static const int steps[6] = { 0, 10, -10, 0, -1, 1 };   // by wedge: 60 +10, 120 -10, 240 -1, 300 +1
    const game_t *g = app_game();
    if (id == 0) {
        ui_go(UI_MENU);   // cancel
    } else if (id == 3) {
        for (int p = 0; p < g->players; p++) {
            app_set_start_life(p, s_sl_v[p]);   // start life and current life; history kept, no entry (stock)
        }
        ui_go(UI_COUNTER);
    } else if (id == DIAL_CENTRE) {
        s_sl_p = g->players == 2 ? !s_sl_p : 0;
    } else if (id > 0 && id < 6) {
        int v = s_sl_v[s_sl_p] + steps[id];
        s_sl_v[s_sl_p] = v < GAME_LIFE_MIN ? GAME_LIFE_MIN : v > GAME_LIFE_MAX ? GAME_LIFE_MAX : v;
    }
    ui_dial_invalidate(d);
}

static void sl_draw(ui_dial_t *d, lv_draw_ctx_t *ctx)
{
    int v = s_sl_v[s_sl_p];
    char t[12];
    snprintf(t, sizeof(t), "%d", v);
    if (strlen(t) <= 2) {
        th_text(ctx, &lp_digits_56, TH_TEXT, LV_OPA_COVER, 120, 138, 0, 0, t);   // 1-2 characters: lp_digits 56
    } else {
        fmt_signed(t, sizeof(t), v, false);
        th_text(ctx, TH_VALUE, TH_TEXT, LV_OPA_COVER, 120, 133, 0, 0, t);         // 3-4 characters: Bold 34
    }
    bool two = app_game()->players == 2;
    char lab[24];
    if (two) {
        snprintf(lab, sizeof(lab), "P%d \xC2\xB7 TAP", s_sl_p + 1);
    }
    th_text(ctx, TH_MICRO, two ? TH_CYAN : TH_DIM, LV_OPA_COVER, 120, 97, 0, 1, two ? lab : "START");
}

lv_obj_t *ui_setlife_create(void)
{
    item(&s_sl, 0, IC_BACK, "MENU", NULL, 0, false);
    step(&s_sl, 5, "+1", NULL, 0);
    step(&s_sl, 1, "+10", NULL, 0);
    step(&s_sl, 4, TH_MINUS "1", NULL, TH_MAGENTA);
    step(&s_sl, 2, TH_MINUS "10", NULL, TH_MAGENTA);
    item(&s_sl, 3, IC_OK, "SET", NULL, TH_LIME, false);
    s_sl.centre_r = 40;
    s_sl.act = sl_act;
    s_sl.draw = sl_draw;
    return ui_dial_create(&s_sl, DS_SETLIFE);
}

// ---------- the colour roller (UX-SPEC 10.3) ----------
// Order: CUSTOM (if there is one), the 10 palette colours, then the valid image slots (Phase 4: "Invalid image slots
// are skipped", D4), each player separately. Choosing a colour clears that player's image; choosing an image keeps
// the colour underneath (it shows again if the slot is deleted).
static ui_dial_t s_col;
static ui_field_t s_col_field;
static int s_col_p;
static int s_col_i[2];          // index in the roller
static uint32_t s_col_custom[2];
static bool s_col_has_custom[2];
static int s_col_img[IMGSLOT_COUNT], s_col_nimg;   // the valid slots when the roller opened

static int roller_colours(int p)
{
    return CL_PALETTE_COUNT + (s_col_has_custom[p] ? 1 : 0);
}

static int roller_len(int p)
{
    return roller_colours(p) + s_col_nimg;
}

static int roller_image(int p, int i)   // the slot an entry shows, or -1 for a colour
{
    return i >= roller_colours(p) ? s_col_img[i - roller_colours(p)] : -1;
}

static uint32_t roller_rgb(int p, int i)
{
    if (s_col_has_custom[p]) {
        return i == 0 ? s_col_custom[p] : cl_palette[i - 1].rgb;
    }
    return cl_palette[i].rgb;
}

static void roller_name(int p, int i, char *buf, size_t len)
{
    int slot = roller_image(p, i);
    img_info_t inf;
    if (slot >= 0) {
        if (images_info(slot, &inf) && inf.hdr.name[0]) {
            snprintf(buf, len, "%s", inf.hdr.name);
            size_t n = strlen(buf);
            while (n > 3 && th_text_width(TH_LABEL_B, 1, buf) > 104) {   // keep it inside the 112 px name plate
                buf[--n] = '\0';
                buf[n - 1] = '.';
                buf[n - 2] = '.';
            }
        } else {
            snprintf(buf, len, "IMAGE %d", slot + 1);
        }
    } else if (s_col_has_custom[p] && i == 0) {
        snprintf(buf, len, "CUSTOM #%06lX", (unsigned long)s_col_custom[p]);
        if (th_text_width(TH_LABEL_B, 1, buf) > 104) {   // as an image name: inside the plate ("#000000" alone)
            snprintf(buf, len, "#%06lX", (unsigned long)s_col_custom[p]);
        }
    } else {
        snprintf(buf, len, "%s", cl_palette[i - (s_col_has_custom[p] ? 1 : 0)].name);
    }
}

void ui_colours_show(void)
{
    const settings_t *s = app_settings();
    s_col_p = 0;
    s_col_nimg = 0;
    for (int k = 0; k < IMGSLOT_COUNT; k++) {
        if (images_state(k) == IMG_VALID) {
            s_col_img[s_col_nimg++] = k;
        }
    }
    int img[2];
    ui_settings_images(img);
    for (int p = 0; p < 2; p++) {
        int k = cl_palette_index(s->color[p]);
        s_col_has_custom[p] = k < 0;   // a colour outside the palette (e.g. imported) stays selectable, first
        s_col_custom[p] = s->color[p];
        s_col_i[p] = k < 0 ? 0 : k;
        for (int j = 0; j < s_col_nimg; j++) {
            if (img[p] == s_col_img[j]) {
                s_col_i[p] = roller_colours(p) + j;   // the player's image, if it is valid
            }
        }
    }
    s_col.geom = app_game()->players == 2 ? DS_COLOURS_2P : DS_COLOURS_1P;
    ui_colours_refresh(~0u);
}

void ui_colours_refresh(unsigned what)
{
    const game_t *g = app_game();
    const settings_t *s = app_settings();
    int life[2] = { g->life[0], g->life[1] };
    uint32_t bg[2] = { s->color[0], s->color[1] };
    int img[2];
    ui_settings_images(img);
    ui_field_show(&s_col_field, g->players, life, bg, img);   // the live preview: the real number and digit colour
    ui_dial_invalidate(&s_col);
}

static void col_apply(void)
{
    int slot = roller_image(s_col_p, s_col_i[s_col_p]);
    if (slot >= 0) {
        app_set_image(s_col_p, slot + 1);   // applied at once (saved after the debounce)
    } else {
        app_set_image(s_col_p, 0);
        app_set_color(s_col_p, roller_rgb(s_col_p, s_col_i[s_col_p]));
    }
}

static void col_act(ui_dial_t *d, int id)
{
    int n = roller_len(s_col_p);
    if (id == COL_DONE) {
        ui_go(UI_MENU);
        return;
    }
    if (id == COL_NEXT || id == COL_PREV) {
        s_col_i[s_col_p] = (s_col_i[s_col_p] + (id == COL_NEXT ? 1 : n - 1)) % n;
        col_apply();
    } else if (id == COL_PLAYER && app_game()->players == 2) {
        s_col_p = !s_col_p;
    }
    ui_dial_invalidate(d);
}

static void col_gesture(ui_dial_t *d, lv_dir_t dir)
{
    if (dir == LV_DIR_LEFT || dir == LV_DIR_RIGHT) {
        col_act(d, dir == LV_DIR_LEFT ? COL_NEXT : COL_PREV);   // left = next, right = previous
    }
}

static void plate_at(lv_draw_ctx_t *ctx, int x, int y, int w, int h)
{
    // opaque over an image, as on the counter (UX-SPEC 4.1, Phase 4 amendment)
    th_rect(ctx, x, y, w, h, h / 2, TH_VOID, ui_field_has_image(&s_col_field) ? LV_OPA_COVER : TH_PLATE_OPA, 0, 0, 0);
}

static void col_draw(ui_dial_t *d, lv_draw_ctx_t *ctx)
{
    bool two = app_game()->players == 2;
    if (two) {   // the half being edited gets a 3 px cyan outline, a 2 px void keyline inside it (3:1 on any colour)
        th_rect(ctx, s_col_p ? 121 : 0, 0, 119, 240, 0, 0, LV_OPA_TRANSP, TH_VOID, 5, LV_OPA_COVER);
        th_rect(ctx, s_col_p ? 121 : 0, 0, 119, 240, 0, 0, LV_OPA_TRANSP, TH_CYAN, 3, LV_OPA_COVER);
    }
    plate_at(ctx, 80, 18, 80, 40);
    th_icon(ctx, IC_OK, 98, 38, TH_LIME, LV_OPA_COVER);
    th_text(ctx, TH_LABEL_B, TH_TEXT, LV_OPA_COVER, 130, 43, 0, 1, "DONE");
    plate_at(ctx, 10, 100, 44, 40);
    th_icon(ctx, IC_LEFT, 32, 120, TH_TEXT, LV_OPA_COVER);
    plate_at(ctx, 186, 100, 44, 40);
    th_icon(ctx, IC_RIGHT, 208, 120, TH_TEXT, LV_OPA_COVER);
    plate_at(ctx, 64, 186, 112, 34);
    char name[24];
    roller_name(s_col_p, s_col_i[s_col_p], name, sizeof(name));
    th_text(ctx, TH_LABEL_B, TH_TEXT, LV_OPA_COVER, 120, two ? 201 : 208, 0, 1, name);
    if (two) {
        char sub[32];
        snprintf(sub, sizeof(sub), "P%d \xC2\xB7 tap to switch", s_col_p + 1);
        th_text(ctx, TH_MICRO, TH_CYAN, LV_OPA_COVER, 120, 214, 0, 0, sub);
    }
    int n = roller_len(s_col_p);   // rim dots along the bottom arc: the position in the roller
    double step = n > 15 ? 98.0 / (n - 1) : 7.0;   // with image slots the row stays within 131..229 degrees
    for (int i = 0; i < n; i++) {
        int x, y;
        th_pt(108, 180 + (i - (n - 1) / 2.0) * step, &x, &y);
        bool on = i == s_col_i[s_col_p];   // the selected one: r 3 inside a 2 px void keyline (3:1 on any colour)
        th_disc(ctx, x, y, on ? 5 : 2, on ? TH_CYAN : TH_TEXT, on ? LV_OPA_COVER : 115, TH_VOID, on ? 2 : 0,
                LV_OPA_COVER);
    }
}

lv_obj_t *ui_colours_create(void)
{
    none_items(&s_col);
    s_col.scr = ui_new_screen();
    ui_field_create(&s_col_field, s_col.scr);
    s_col.draw_wedges = false;
    s_col.act = col_act;
    s_col.gesture = col_gesture;
    s_col.draw = col_draw;
    s_col.enabled = ui_dial_all_enabled;
    lv_obj_t *scr = ui_dial_create(&s_col, DS_COLOURS_1P);
    return scr;
}

// ---------- Timer (UX-SPEC 10.4 and the ruling: steppers only in OFF or READY) ----------
static ui_dial_t s_tm;

static int s_tm_mode = -1;

void ui_timer_refresh(unsigned what)
{
    const game_t *g = app_game();
    bool lock = !game_timer_steppable(g);   // running, paused part-way or ended: dimmed
    int mode = g->timer.state * 2 + lock;
    if (what == APP_CHANGED_TIMER && mode == s_tm_mode) {
        lv_area_t c = { 78, 78, 162, 162 };   // a tick: the time left in the centre only
        lv_obj_invalidate_area(s_tm.canvas, &c);
        return;
    }
    s_tm_mode = mode;
    for (int k = 1; k < 6; k++) {
        if (k != 3) {
            s_tm.item[k].dim = lock;
        }
    }
    bool ready = g->timer.state == GAME_TIMER_PAUSED && g->timer.remaining_s == g->timer.duration_s;
    char sub[24];
    if (g->timer.state == GAME_TIMER_OFF) {
        item(&s_tm, 3, IC_RESET, "SHOW", "timer on", 0, false);
    } else if (ready) {
        item(&s_tm, 3, IC_CLOSE, "HIDE", "timer off", 0, false);
    } else {
        snprintf(sub, sizeof(sub), "to %lu min", (unsigned long)((g->timer.duration_s + 30) / 60));
        item(&s_tm, 3, IC_RESET, "RESET", sub, 0, false);
    }
    ui_dial_invalidate(&s_tm);
}

static void tm_act(ui_dial_t *d, int id)
{
    static const int mins[6] = { 0, 5, -5, 0, -1, 1 };   // 60 +5, 120 -5, 240 -1, 300 +1
    const game_t *g = app_game();
    if (id == 0) {
        ui_go(UI_MENU);
    } else if (id == 3) {
        bool ready = g->timer.state == GAME_TIMER_PAUSED && g->timer.remaining_s == g->timer.duration_s;
        if (g->timer.state == GAME_TIMER_OFF) {
            app_timer_enable(true);           // SHOW: READY
        } else if (ready) {
            app_timer_enable(false);          // HIDE
        } else {
            app_timer_reset();                // RESET: back to the full duration (READY)
        }
    } else if (id == DIAL_CENTRE) {
        if (g->timer.state == GAME_TIMER_OFF) {
            app_timer_enable(true);           // starting also turns it on
        }
        if (g->timer.remaining_s == 0) {
            app_timer_reset();                // ended: refill first
        }
        app_timer_toggle();                   // start or pause
    } else if (id > 0 && id < 6) {
        app_timer_step(mins[id]);             // refused (no change) unless OFF or READY
    }
    ui_timer_refresh(~0u);
}

static void tm_draw(ui_dial_t *d, lv_draw_ctx_t *ctx)
{
    const game_t *g = app_game();
    char t[16];
    if (g->timer.state == GAME_TIMER_OFF) {
        strcpy(t, "OFF");
    } else {
        game_format_hms(g->timer.remaining_s, t, sizeof(t));
    }
    // h:mm:ss in Bold 15, m:ss in Bold 22: the largest that keep every value 2 px inside the disc's border (r 38;
    // Bold 34 crossed it even at "5:00", R2)
    bool hms = strlen(t) > 5;
    th_text(ctx, hms ? TH_LABEL_B : TH_STEP, g->timer.remaining_s == 0 && g->timer.state != GAME_TIMER_OFF ? TH_RED :
            TH_TEXT, LV_OPA_COVER, 120, 110, 0, 0, t);
    bool run = g->timer.state == GAME_TIMER_RUNNING;
    th_icon(ctx, run ? IC_PAUSE : IC_PLAY, 120, 136, run ? TH_AMBER : TH_LIME, LV_OPA_COVER);
}

lv_obj_t *ui_timer_create(void)
{
    item(&s_tm, 0, IC_BACK, "MENU", NULL, 0, false);
    step(&s_tm, 5, "+1", "min", 0);
    step(&s_tm, 1, "+5", "min", 0);
    step(&s_tm, 4, TH_MINUS "1", "min", TH_MAGENTA);
    step(&s_tm, 2, TH_MINUS "5", "min", TH_MAGENTA);
    s_tm.centre_r = 40;
    s_tm.centre_live = true;
    s_tm.act = tm_act;
    s_tm.draw = tm_draw;
    lv_obj_t *scr = ui_dial_create(&s_tm, DS_TIMER);
    ui_timer_refresh(~0u);
    return scr;
}

// ---------- History (UX-SPEC 10.5; Phase 5: one row per burst, and undo) ----------
static ui_dial_t s_hi;
static int s_hi_top;

void ui_history_show(void)
{
    s_hi_top = 0;
}

void ui_history_refresh(unsigned what)
{
    int n = game_hist_rows(app_game());
    int max = n > 3 ? n - 3 : 0;
    s_hi_top = s_hi_top > max ? max : s_hi_top;
    undo_item(&s_hi, 3);
    ui_dial_invalidate(&s_hi);
}

static void hi_act(ui_dial_t *d, int id)
{
    if (id == 0) {
        ui_go(UI_COUNTER);
    } else if (id == 3) {
        undo_act();
    }
}

static void hi_gesture(ui_dial_t *d, lv_dir_t dir)
{
    if (dir == LV_DIR_TOP || dir == LV_DIR_BOTTOM) {
        s_hi_top += dir == LV_DIR_TOP ? 1 : -1;   // swipe up: one row further back
        s_hi_top = s_hi_top < 0 ? 0 : s_hi_top;
        ui_history_refresh(~0u);
    }
}

// The inked columns of txt in f (its glyph boxes), as offsets from its pen start.
static void hi_ink(const lv_font_t *f, const char *txt, int *l, int *r)
{
    int pen = 0;
    uint32_t i = 0;
    *l = 9999;
    *r = -9999;
    while (txt[i]) {
        uint32_t letter = _lv_txt_encoded_next(txt, &i);
        uint32_t j = i, next = txt[i] ? _lv_txt_encoded_next(txt, &j) : 0;
        lv_font_glyph_dsc_t g;
        if (lv_font_get_glyph_dsc(f, &g, letter, next) && g.box_w > 0) {
            *l = pen + g.ofs_x < *l ? pen + g.ofs_x : *l;
            *r = pen + g.ofs_x + g.box_w - 1 > *r ? pen + g.ofs_x + g.box_w - 1 : *r;
        }
        pen += lv_font_get_glyph_width(f, letter, next);
    }
}

int ui_history_fit(const char *dv, const char *tot, uint32_t ts_s, char *tm, size_t len, const lv_font_t **cf,
                   const lv_font_t **tf, int *right)
{
    int step = 0;
    for (; step < 4; step++) {
        if (ts_s >= 1000u * 3600) {   // the clock is an unbounded u32: hours only from 100 h, capped at "999h+"
            snprintf(tm, len, "999h+");
        } else if (ts_s >= 100u * 3600) {
            snprintf(tm, len, "%uh", (unsigned)(ts_s / 3600));
        } else if (step == 0) {
            game_format_hms(ts_s, tm, len);
        } else if (ts_s < 3600) {   // the time without its seconds: "12m", "1h05" (as the timer pill writes hours)
            snprintf(tm, len, "%um", (unsigned)(ts_s / 60));
        } else {
            snprintf(tm, len, "%uh%02u", (unsigned)(ts_s / 3600), (unsigned)(ts_s % 3600 / 60));
        }
        *cf = step >= 2 ? TH_MICRO : TH_STEP;
        *tf = step >= 3 ? TH_MICRO : TH_LABEL;
        // the totals centred on 140, but their right edge 6 px clear of the time's left edge
        int tl = 200 - th_text_width(TH_LABEL, 0, tm) - 6, w = th_text_width(*tf, 0, tot);
        *right = 140 - w / 2 + w < tl ? 140 - w / 2 + w : tl;
        int cl, cr, al, ar, ml, mr;
        hi_ink(*cf, dv, &cl, &cr);
        hi_ink(*tf, tot, &al, &ar);
        hi_ink(TH_LABEL, tm, &ml, &mr);
        if (*right - w + al - (54 + cr) - 1 >= 4 && tl + 6 + ml - (*right - w + ar) - 1 >= 4) {
            break;
        }
    }
    return step < 4 ? step : 3;
}

static void hi_draw(ui_dial_t *d, lv_draw_ctx_t *ctx)
{
    const game_t *g = app_game();
    const settings_t *s = app_settings();
    int n = game_hist_rows(g);   // Phase 5: one row per burst (its sum, the totals after it, its last change's clock)
    char t[64];
    if (n > 3) {
        snprintf(t, sizeof(t), "HISTORY \xC2\xB7 %d\xE2\x80\x93%d of %d", s_hi_top + 1, s_hi_top + 3, n);
    } else {
        strcpy(t, "HISTORY");
    }
    th_text(ctx, TH_MICRO, TH_DIM, LV_OPA_COVER, 120, 97, 0, 1, t);
    if (n == 0) {
        th_text(ctx, TH_LABEL, TH_DIM, LV_OPA_COVER, 120, 132, 0, 0, "No changes yet");
        return;
    }
    for (int r = 0; r < 3; r++) {
        game_hist_row_t row, *h = &row;
        if (!game_hist_row(g, s_hi_top + r, h)) {   // newest first
            break;
        }
        int y = 114 + r * 21;   // R2: 3 px up, so the third row clears the UNDO wedge's inner corner
        th_disc(ctx, 44, y - 6, 5, s->color[h->player], LV_OPA_COVER, TH_TEXT, 1, 128);
        char dv[12];
        fmt_signed(dv, sizeof(dv), h->sum, true);
        char a[8], b[8], tm[16];
        fmt_signed(a, sizeof(a), h->life[0], false);
        if (g->players == 2) {
            fmt_signed(b, sizeof(b), h->life[1], false);
            snprintf(t, sizeof(t), "%s | %s", a, b);
        } else {
            snprintf(t, sizeof(t), "%s", a);
        }
        // R2: "-999 | -999" ran into "10:04:11"; ui_history_fit's cascade keeps 4 px between the three
        const lv_font_t *cf, *f;
        int right;
        ui_history_fit(dv, t, h->ts_s, tm, sizeof(tm), &cf, &f, &right);
        th_text(ctx, cf, h->sum > 0 ? TH_CYAN : TH_MAGENTA, LV_OPA_COVER, 54, cf == TH_STEP ? y + 2 : y, -1, 0, dv);
        th_text(ctx, f, TH_TEXT, LV_OPA_COVER, right, y, 1, 0, t);
        th_text(ctx, TH_LABEL, TH_DIM, LV_OPA_COVER, 200, y, 1, 0, tm);
    }
}

lv_obj_t *ui_history_create(void)
{
    none_items(&s_hi);
    item(&s_hi, 0, IC_BACK, "COUNTER", NULL, 0, false);
    undo_item(&s_hi, 3);   // Phase 5: live
    s_hi.act = hi_act;
    s_hi.gesture = hi_gesture;
    s_hi.draw = hi_draw;
    return ui_dial_create(&s_hi, DS_HISTORY);
}

// ---------- the Settings hub (UX-SPEC 10.6) ----------
static ui_dial_t s_st;

void ui_settings_refresh(unsigned what)
{
    const settings_t *s = app_settings();
    char sub[24];
    snprintf(sub, sizeof(sub), "%d %%", s->brightness);
    item(&s_st, 0, IC_SUN, "BRIGHTNESS", sub, 0, false);
    narrow(&s_st, 0, TH_MICRO);   // the top wedge narrows towards the centre: 63 px at SemiBold 12 (85 px before)
    static const char *const batt_modes[3] = { "hidden", "bar", "%" };   // Phase 5.3
    item(&s_st, 1, IC_BATTERY, "BATTERY", batt_modes[app_battery_mode()], 0, false);
    if (s->autooff_enabled) {
        snprintf(sub, sizeof(sub), "%d min", s->autooff_min);
    } else {
        strcpy(sub, "off");
    }
    item(&s_st, 2, IC_POWER, "AUTO-OFF", sub, 0, false);
    narrow(&s_st, 2, NULL);
    item(&s_st, 3, IC_CHIP, "SYSTEM", "update, about", 0, false);
    wifi_status_t ws;
    wifi_mode_get(&ws);
    item(&s_st, 4, IC_WIFI, "WI-FI", ws.state == WIFI_ON || ws.state == WIFI_STARTING ? "on" :
         ws.state == WIFI_STOPPING ? "ending" : "upload", 0, false);   // Phase 4: live
    item(&s_st, 5, IC_MOON, "AUTO-DIM", s->autodim ? "on" : "off", 0, false);   // Phase 5.4: live
    narrow(&s_st, 5, NULL);
    ui_dial_invalidate(&s_st);
}

static void st_act(ui_dial_t *d, int id)
{
    if (id == 0) {
        ui_go(UI_BRIGHTNESS);
    } else if (id == 1) {
        app_set_battery_mode((app_battery_mode() + 1) % 3);   // shown at once, saved after the 2 s debounce
    } else if (id == 2) {
        ui_go(UI_AUTOOFF);
    } else if (id == 3) {
        ui_go(UI_SYSTEM);
    } else if (id == 4) {
        wifi_mode_start(0);   // the user's explicit action (never at boot: PHASE4-CARRYFORWARDS item 21)
        ui_go(UI_WIFI);
    } else if (id == 5) {
        app_set_autodim(!app_autodim());   // shown at once, saved after the 2 s debounce
    } else if (id == DIAL_CENTRE) {
        ui_go(UI_MENU);
    }
}

static void st_draw(ui_dial_t *d, lv_draw_ctx_t *ctx)
{
    th_icon(ctx, IC_BACK, 120, 116, TH_DIM, LV_OPA_COVER);
    th_text(ctx, TH_MICRO, TH_DIM, LV_OPA_COVER, 120, 138, 0, 1, "MENU");
}

lv_obj_t *ui_settings_create(void)
{
    s_st.centre_r = 36;
    s_st.centre_live = true;
    s_st.act = st_act;
    s_st.draw = st_draw;
    lv_obj_t *scr = ui_dial_create(&s_st, DS_SETTINGS);
    ui_settings_refresh(~0u);
    return scr;
}

// ---------- Brightness (UX-SPEC 10.7): an arc 5..100 % and -1/+1 wedges with repeat ----------
static ui_dial_t s_br;

void ui_brightness_refresh(unsigned what)
{
    ui_dial_invalidate(&s_br);
}

static void br_set(int v)
{
    v = v < SETTINGS_BRIGHTNESS_MIN ? SETTINGS_BRIGHTNESS_MIN : v > SETTINGS_BRIGHTNESS_MAX ? SETTINGS_BRIGHTNESS_MAX : v;
    if (v != app_settings()->brightness) {
        app_set_brightness(v);   // the backlight follows at once; saved after the 2 s debounce
    }
    ui_dial_invalidate(&s_br);
}

static void br_act(ui_dial_t *d, int id)
{
    if (id == DIAL_CENTRE) {
        ui_go(UI_SETTINGS);
    } else if (id == BR_MINUS || id == BR_PLUS) {
        br_set(app_settings()->brightness + (id == BR_PLUS ? 1 : -1));
    }
}

static void br_drag(ui_dial_t *d, int id, int x, int y)
{
    double r, a;
    dial_polar(x, y, 120.0, 120.0, &r, &a);
    br_set(dial_brightness_from_angle(a));
}

static void br_draw(ui_dial_t *d, lv_draw_ctx_t *ctx)
{
    int v = app_settings()->brightness;
    int a = (int)(dial_angle_from_brightness(v) + 0.5);
    th_arc(ctx, 97, 20, 240, 480, TH_LINE, LV_OPA_COVER, true);   // the track, r 87, 20 px wide, 240 -> 120
    int end = a < 240 ? a + 360 : a;
    th_arc(ctx, 97, 20, 240, end > 240 ? end : 241, TH_CYAN, LV_OPA_COVER, true);
    int kx, ky;
    th_pt(87, a, &kx, &ky);
    th_disc(ctx, kx, ky, 13, TH_TEXT, LV_OPA_COVER, TH_CYAN, 3, LV_OPA_COVER);   // knob 26 px
    char t[8];
    snprintf(t, sizeof(t), "%d%%", v);
    th_text(ctx, TH_VALUE, TH_TEXT, LV_OPA_COVER, 120, 126, 0, 0, t);
    th_text(ctx, TH_MICRO, TH_DIM, LV_OPA_COVER, 120, 144, 0, 1, "DONE");
    th_text(ctx, TH_MICRO, TH_DIM, LV_OPA_COVER, 120, 66, 0, 1, "BRIGHTNESS");
}

lv_obj_t *ui_brightness_create(void)
{
    none_items(&s_br);
    // the -1 / +1 wedges sit in the arc's 120 degree gap at the bottom: 180..240 and 120..180
    s_br.item[0] = (ui_dial_item_t){ .angle = 210, .tid = BR_MINUS, .accent = TH_MAGENTA };
    snprintf(s_br.item[0].big, sizeof(s_br.item[0].big), TH_MINUS "1");
    s_br.item[1] = (ui_dial_item_t){ .angle = 150, .tid = BR_PLUS };
    snprintf(s_br.item[1].big, sizeof(s_br.item[1].big), "+1");
    s_br.centre_r = 40;
    s_br.centre_live = true;
    s_br.enabled = ui_dial_all_enabled;
    s_br.act = br_act;
    s_br.drag = br_drag;
    s_br.draw = br_draw;
    return ui_dial_create(&s_br, DS_BRIGHTNESS);
}

// ---------- Auto-off (UX-SPEC 10.8) ----------
static ui_dial_t s_ao;
static const int s_ao_mins[6] = { 0, 5, 8, 10, 15, 30 };   // by wedge: 60, 120, 180, 240, 300

void ui_autooff_refresh(unsigned what)
{
    const settings_t *s = app_settings();
    for (int k = 1; k < 6; k++) {
        char big[8];
        snprintf(big, sizeof(big), "%d", s_ao_mins[k]);
        step(&s_ao, k, big, "min", s->autooff_enabled && s->autooff_min == s_ao_mins[k] ? TH_LIME : 0);
    }
    s_ao.centre_accent = s->autooff_enabled ? TH_LIME : TH_DIM;
    ui_dial_invalidate(&s_ao);
}

static void ao_act(ui_dial_t *d, int id)
{
    const settings_t *s = app_settings();
    if (id == 0) {
        ui_go(UI_SETTINGS);
    } else if (id == DIAL_CENTRE) {
        app_set_autooff(!s->autooff_enabled, s->autooff_min);
    } else if (id > 0 && id < 6) {
        app_set_autooff(true, s_ao_mins[id]);   // choosing a time also turns auto-off on
    }
    ui_autooff_refresh(~0u);
}

static void ao_draw(ui_dial_t *d, lv_draw_ctx_t *ctx)
{
    const settings_t *s = app_settings();
    th_text(ctx, TH_MICRO, TH_DIM, LV_OPA_COVER, 120, 114, 0, 1, "AUTO-OFF");
    th_text(ctx, TH_STEP, s->autooff_enabled ? TH_LIME : TH_DIM, LV_OPA_COVER, 120, 134, 0, 0,
            s->autooff_enabled ? "ON" : "OFF");
    for (int k = 1; k < 6; k++) {
        if (s->autooff_enabled && s->autooff_min == s_ao_mins[k]) {   // the chosen one's rim dot
            int x, y;
            th_pt(102, k * 60, &x, &y);
            th_disc(ctx, x, y, 3, TH_LIME, LV_OPA_COVER, 0, 0, 0);
        }
    }
}

lv_obj_t *ui_autooff_create(void)
{
    item(&s_ao, 0, IC_BACK, "SETTINGS", NULL, 0, false);
    s_ao.centre_r = 38;
    s_ao.centre_live = true;
    s_ao.act = ao_act;
    s_ao.draw = ao_draw;
    lv_obj_t *scr = ui_dial_create(&s_ao, DS_AUTOOFF);
    ui_autooff_refresh(~0u);
    return scr;
}

// ---------- System (UX-SPEC 10.9; Update mode: Phase 5 batch 5.5, ui_update.c) ----------
static ui_dial_t s_sy;
// R4: the version line is PROJECT_VER in both builds; the third line says DEV BUILD (amber) in a dev build and keeps
// D1's About line in a release build (the attribution itself is firmware\NOTICE)
#if CONFIG_LIFEPUCK_DEV_BUILD
#define SY_ABOUT     "DEV BUILD"
#define SY_ABOUT_INK TH_AMBER
#else
#define SY_ABOUT     "OFL fonts"
#define SY_ABOUT_INK TH_DIM
#endif
static char s_sy_ver[32];
static int s_sy_offer = -1;   // the upd_state_t the UPDATE MODE item shows; -1: draw it fresh at the next refresh

static void sy_act(ui_dial_t *d, int id)
{
    if (id == 0) {
        ui_go(UI_SETTINGS);
    } else if (id == 3) {
        ui_update_open();   // live only while the item offers "USB ready"
    }
}

// The UPDATE MODE item (180 degrees) from power_update_offer(), or "not available" after an attempt gave up (until
// System is left). Redrawn only when it changes. Dimmed, and so inert, unless it says "USB ready".
void ui_system_refresh(void)
{
    int offer = ui_update_failed() ? (int)UPD_NA : power_update_offer();
    if (offer == s_sy_offer) {
        return;
    }
    s_sy_offer = offer;
    snprintf(s_sy.item[3].sub, sizeof(s_sy.item[3].sub), "%s", upd_state_text((upd_state_t)offer));
    s_sy.item[3].dim = offer != UPD_OK;
    ui_dial_invalidate_item(&s_sy, 3);
}

static void sy_tick_cb(lv_timer_t *t)   // every 1 s while System is shown, so an unplug shows within 1 s
{
    if (ui_current() == UI_SYSTEM) {
        ui_system_refresh();
    }
}

void ui_system_show(void)
{
    ui_update_close();   // no overlay left from the last visit, and no sticky "not available"
    s_sy_offer = -1;
}

static void sy_draw(ui_dial_t *d, lv_draw_ctx_t *ctx)
{
    th_text(ctx, TH_LABEL_B, TH_TEXT, LV_OPA_COVER, 120, 112, 0, 1, FW_PRODUCT_NAME);
    th_text(ctx, TH_MICRO, TH_DIM, LV_OPA_COVER, 120, 128, 0, 0, s_sy_ver);
    th_text(ctx, TH_MICRO, SY_ABOUT_INK, LV_OPA_COVER, 120, 142, 0, 0, SY_ABOUT);
}

lv_obj_t *ui_system_create(void)
{
    none_items(&s_sy);
    item(&s_sy, 0, IC_BACK, "SETTINGS", NULL, 0, false);
    item(&s_sy, 3, IC_UPLOAD, "UPDATE MODE", NULL, TH_AMBER, true);   // its sub-label and dim: ui_system_refresh
    narrow(&s_sy, 3, NULL);
    snprintf(s_sy_ver, sizeof(s_sy_ver), "%s", esp_app_get_description()->version);
    s_sy.centre_r = 40;
    s_sy.act = sy_act;
    s_sy.draw = sy_draw;
    lv_obj_t *scr = ui_dial_create(&s_sy, DS_SYSTEM);
    ui_update_create(scr);
    lv_timer_create(sy_tick_cb, 1000, NULL);
    return scr;
}

#if CONFIG_LIFEPUCK_DEV_BUILD
const char *ui_system_version(void)
{
    return s_sy_ver;
}

const char *ui_system_about(uint32_t *ink)
{
    *ink = SY_ABOUT_INK;
    return SY_ABOUT;
}
#endif

#if CONFIG_LIFEPUCK_DEV_BUILD
const ui_dial_t *devcmd_ui_dial_of(ui_screen_t s)
{
    switch (s) {
    case UI_MENU:       return &s_menu;
    case UI_SETLIFE:    return &s_sl;
    case UI_COLOURS:    return &s_col;
    case UI_TIMER:      return &s_tm;
    case UI_HISTORY:    return &s_hi;
    case UI_SETTINGS:   return &s_st;
    case UI_BRIGHTNESS: return &s_br;
    case UI_AUTOOFF:    return &s_ao;
    case UI_SYSTEM:     return &s_sy;
    case UI_COIN:       return devcmd_ui_coin_dial();
    case UI_WIFI:       return devcmd_ui_wifi_dial();
    default:            return NULL;
    }
}
#endif
