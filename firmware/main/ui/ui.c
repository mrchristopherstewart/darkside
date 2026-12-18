#include "ui.h"

#include <stdio.h>
#include <string.h>
#include "app.h"
#include "esp_lvgl_port.h"
#include "freertos/FreeRTOS.h"
#include "images.h"
#include "ui_internal.h"
#include "ui_poweroff.h"

static const char *const s_names[UI_SCREEN_COUNT] = {
    "counter", "menu", "setlife", "colours", "timer", "history", "settings", "brightness", "autooff", "system",
    "coin", "pattern", "touch", "battery", "wifi",
};
static lv_obj_t *s_scr[UI_SCREEN_COUNT];
static volatile ui_screen_t s_cur;

static portMUX_TYPE s_input_lock = portMUX_INITIALIZER_UNLOCKED;
static char s_last_input[32] = "none";

void ui_set_last_input(const char *text)
{
    portENTER_CRITICAL(&s_input_lock);
    strlcpy(s_last_input, text, sizeof(s_last_input));
    portEXIT_CRITICAL(&s_input_lock);
}

void ui_last_input(char *buf, size_t len)
{
    portENTER_CRITICAL(&s_input_lock);
    strlcpy(buf, s_last_input, len);
    portEXIT_CRITICAL(&s_input_lock);
}

void ui_passive(lv_obj_t *obj)
{
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(obj, LV_OBJ_FLAG_EVENT_BUBBLE | LV_OBJ_FLAG_GESTURE_BUBBLE);
}

lv_obj_t *ui_new_screen(void)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, th_c(TH_VOID), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    return scr;
}

lv_obj_t *ui_text(lv_obj_t *parent, const lv_font_t *font, lv_align_t align, int x, int y, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_white(), 0);
    lv_label_set_text(l, text);
    lv_obj_align(l, align, x, y);
    ui_passive(l);
    return l;
}

lv_obj_t *ui_rect(lv_obj_t *parent, int x, int y, int w, int h, uint32_t rgb)
{
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_remove_style_all(r);
    lv_obj_set_pos(r, x, y);
    lv_obj_set_size(r, w, h);
    lv_obj_set_style_bg_color(r, th_c(rgb), 0);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
    ui_passive(r);
    return r;
}

static void refresh(ui_screen_t s, unsigned what)
{
    switch (s) {
    case UI_COUNTER:    ui_counter_refresh(what); break;
    case UI_MENU:       ui_menu_refresh(what); break;
    case UI_COLOURS:    ui_colours_refresh(what); break;
    case UI_TIMER:      ui_timer_refresh(what); break;
    case UI_HISTORY:    ui_history_refresh(what); break;
    case UI_SETTINGS:   ui_settings_refresh(what); break;
    case UI_BRIGHTNESS: ui_brightness_refresh(what); break;
    case UI_AUTOOFF:    ui_autooff_refresh(what); break;
    case UI_SYSTEM:     ui_system_refresh(); break;   // Phase 5 batch 5.5: the UPDATE MODE item
    default:            break;
    }
}

void ui_go(ui_screen_t s)
{
    if (s >= UI_SCREEN_COUNT) {
        return;
    }
    switch (s) {
    case UI_COUNTER: ui_counter_show(); break;
    case UI_SETLIFE: ui_setlife_show(); break;
    case UI_COLOURS: ui_colours_show(); break;
    case UI_HISTORY: ui_history_show(); break;
    case UI_SYSTEM:  ui_system_show(); break;
    case UI_COIN:    ui_coin_show(); break;
    case UI_WIFI:    ui_wifi_show(); break;
    default:         break;
    }
    refresh(s, ~0u);
    s_cur = s;
    lv_disp_trig_activity(NULL);   // the 20 s menu timeout counts from here
    lv_scr_load(s_scr[s]);
}

ui_screen_t ui_current(void)
{
    return s_cur;
}

// The model changed: redraw whatever is on screen (the others refresh when shown).
static void ui_on_change(unsigned what)
{
    refresh(s_cur, what);
}

// Every menu screen returns to the counter after 20 s without a touch (UX-SPEC 9); unsaved Set Life edits go.
static void menu_idle_cb(lv_timer_t *t)
{
    ui_screen_t s = s_cur;
    if (s != UI_COUNTER && s < UI_PATTERN && lv_disp_get_inactive_time(NULL) >= UI_MENU_IDLE_MS) {
        ui_set_last_input("menu timeout");
        ui_go(UI_COUNTER);
    }
}

void ui_start(void)
{
    images_init();   // find and map the images partition once, before any screen asks for a slot (read-only)
    lvgl_port_lock(0);
    s_scr[UI_COUNTER] = ui_counter_create();
    s_scr[UI_MENU] = ui_menu_create();
    s_scr[UI_SETLIFE] = ui_setlife_create();
    s_scr[UI_COLOURS] = ui_colours_create();
    s_scr[UI_TIMER] = ui_timer_create();
    s_scr[UI_HISTORY] = ui_history_create();
    s_scr[UI_SETTINGS] = ui_settings_create();
    s_scr[UI_BRIGHTNESS] = ui_brightness_create();
    s_scr[UI_AUTOOFF] = ui_autooff_create();
    s_scr[UI_SYSTEM] = ui_system_create();
    s_scr[UI_COIN] = ui_coin_create();
    for (int i = UI_PATTERN; i <= UI_BATTERY; i++) {
        s_scr[i] = ui_new_screen();
        lv_obj_set_style_bg_color(s_scr[i], lv_color_black(), 0);   // the Phase 1 bring-up screens, unchanged
    }
    ui_bringup_create(s_scr[UI_PATTERN], s_scr[UI_TOUCH], s_scr[UI_BATTERY]);
    s_scr[UI_WIFI] = ui_wifi_create();
    ui_lowbatt_create();
    ui_splash_create();     // the boot splash (cold boots only): above the low-battery overlay, under the cue
    ui_poweroff_create();   // batch 5.6 rev 3: the long press's cue, above everything
    app_set_listener(ui_on_change);
    lv_timer_create(menu_idle_cb, 500, NULL);
    ui_go(UI_COUNTER);
    lvgl_port_unlock();
}

bool ui_show_screen(const char *name)
{
    for (int i = 0; i < UI_SCREEN_COUNT; i++) {
        if (strcmp(name, s_names[i]) == 0) {
            lvgl_port_lock(0);
            ui_go((ui_screen_t)i);
            lvgl_port_unlock();
            return true;
        }
    }
    return false;
}

const char *ui_screen_name(void)
{
    return s_names[s_cur];
}

const char *ui_screen_names(void)
{
    return "counter|menu|setlife|colours|timer|history|settings|brightness|autooff|system|coin|pattern|touch|battery|"
           "wifi";
}

void ui_redraw(void)
{
    lvgl_port_lock(0);
    lv_obj_invalidate(lv_scr_act());
    lvgl_port_unlock();
}

bool ui_radial_open(void)
{
    return ui_counter_radial_open();
}

const char *ui_radial_selection(void)
{
    return ui_counter_radial_selection();
}

const char *ui_confirm_state(void)
{
    return ui_counter_confirm();
}

#if CONFIG_LIFEPUCK_DEV_BUILD
int devcmd_ui_boxes(char *buf, size_t len)
{
    lvgl_port_lock(0);
    ui_screen_t s = s_cur;
    int k = snprintf(buf, len, "{\"ui\":{\"screen\":\"%s\",", s_names[s]);
    if (s == UI_COUNTER) {
        k += devcmd_ui_counter_boxes(buf + k, k < (int)len ? len - k : 0);
    } else if (devcmd_ui_dial_of(s)) {
        int u = s == UI_SYSTEM ? devcmd_ui_update_targets(buf + k, k < (int)len ? len - k : 0) : 0;
        k += u ? u : devcmd_ui_dial_boxes(devcmd_ui_dial_of(s), buf + k, k < (int)len ? len - k : 0);
        if (s == UI_COIN) {   // Phase 5: the coin's state (key added)
            k += snprintf(buf + k, k < (int)len ? len - k : 0, ",\"coin\":\"%s\"", devcmd_ui_coin_state());
        }
        if (s == UI_SYSTEM) {   // Phase 5 batch 5.5: Update mode (key added; the overlay's targets above while shown)
            k += devcmd_ui_update_json(buf + k, k < (int)len ? len - k : 0);
        }
    } else {
        k += snprintf(buf + k, k < (int)len ? len - k : 0, "\"targets\":[]");
    }
    k += devcmd_ui_lowbatt_json(buf + k, k < (int)len ? len - k : 0);   // Phase 5.3: every screen (keys added)
    k += snprintf(buf + k, k < (int)len ? len - k : 0, "}}");
    lvgl_port_unlock();
    return k;
}
#endif
