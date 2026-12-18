// Phase 1 bring-up screens: test pattern, touch dots, battery readout. Reached by devcmd screen pattern|touch|battery;
// swipe left/right moves between these three (ui.c owns the screen list).
#include <stdio.h>
#include <string.h>
#include "battery.h"
#include "board.h"
#include "lvgl.h"
#include "sdkconfig.h"
#include "touch.h"
#include "ui.h"
#include "ui_internal.h"

#define DOT_COUNT 24
#define DOT_SIZE  10

static lv_obj_t *s_pattern_batt;
static lv_obj_t *s_touch_info;
static lv_obj_t *s_dots[DOT_COUNT];
static int s_dot_next;
static lv_point_t s_dot_last = { -100, -100 };
static lv_obj_t *s_batt_v, *s_batt_pct, *s_batt_detail;

static lv_obj_t *bu_rect(lv_obj_t *parent, int x, int y, int w, int h, lv_color_t color)
{
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_remove_style_all(r);
    lv_obj_set_pos(r, x, y);
    lv_obj_set_size(r, w, h);
    lv_obj_set_style_bg_color(r, color, 0);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
    ui_passive(r);
    return r;
}

static lv_obj_t *ui_label(lv_obj_t *parent, const lv_font_t *font, lv_align_t align, int x, int y, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_white(), 0);
    lv_label_set_text(l, text);
    lv_obj_align(l, align, x, y);
    ui_passive(l);
    return l;
}

static void ui_show_index(int i)
{
    ui_go((ui_screen_t)(UI_PATTERN + (i + 3) % 3));   // i: 0 pattern, 1 touch, 2 battery (wrapping)
}

static void ui_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_get_act();
    lv_point_t p = { 0, 0 };
    if (indev) {
        lv_indev_get_point(indev, &p);
    }
    char text[32];
    switch (code) {
    case LV_EVENT_GESTURE: {
        lv_dir_t dir = indev ? lv_indev_get_gesture_dir(indev) : LV_DIR_NONE;
        const char *name = dir == LV_DIR_LEFT ? "left" : dir == LV_DIR_RIGHT ? "right" :
                           dir == LV_DIR_TOP ? "up" : dir == LV_DIR_BOTTOM ? "down" : "none";
        snprintf(text, sizeof(text), "swipe %s", name);
        ui_set_last_input(text);
        if (dir == LV_DIR_LEFT) {
            ui_show_index(ui_current() - UI_PATTERN + 1);
        } else if (dir == LV_DIR_RIGHT) {
            ui_show_index(ui_current() - UI_PATTERN - 1);
        }
        break;
    }
    case LV_EVENT_SHORT_CLICKED:
        snprintf(text, sizeof(text), "tap %d,%d", p.x, p.y);
        ui_set_last_input(text);
        break;
    case LV_EVENT_LONG_PRESSED:
        snprintf(text, sizeof(text), "long %d,%d", p.x, p.y);
        ui_set_last_input(text);
        break;
    case LV_EVENT_PRESSED:
    case LV_EVENT_PRESSING:
        if (ui_current() == UI_TOUCH && (LV_ABS(p.x - s_dot_last.x) >= 3 || LV_ABS(p.y - s_dot_last.y) >= 3)) {
            lv_obj_t *d = s_dots[s_dot_next];
            s_dot_next = (s_dot_next + 1) % DOT_COUNT;
            lv_obj_set_pos(d, p.x - DOT_SIZE / 2, p.y - DOT_SIZE / 2);
            lv_obj_clear_flag(d, LV_OBJ_FLAG_HIDDEN);
            s_dot_last = p;
        }
        break;
    default:
        break;
    }
}

static void ui_build_pattern(lv_obj_t *scr)
{
    // Round-edge check: a 2 px ring on the panel's edge.
    lv_obj_t *ring = lv_obj_create(scr);
    lv_obj_remove_style_all(ring);
    lv_obj_set_size(ring, BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_color(ring, lv_color_white(), 0);
    lv_obj_set_style_border_width(ring, 2, 0);
    ui_passive(ring);

    // Colour bars: red, green, blue, white, yellow, magenta (left to right).
    static const uint32_t bars[] = { 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFFFF, 0xFFFF00, 0xFF00FF };
    for (int i = 0; i < 6; i++) {
        bu_rect(scr, 21 + i * 33, 70, 33, 90, lv_color_hex(bars[i]));
    }
    ui_label(scr, &lv_font_montserrat_14, LV_ALIGN_TOP_LEFT, 30, 52, "R    G    B    W    Y    M");

    // Grey ramp, black (left) to white (right), in 16 steps.
    for (int i = 0; i < 16; i++) {
        uint8_t v = (uint8_t)(i * 17);
        bu_rect(scr, 40 + i * 10, 166, 10, 18, lv_color_make(v, v, v));
    }

    // Orientation: this text reads left-to-right and sits at the top if mirror/rotation are right.
#if CONFIG_LIFEPUCK_DEV_BUILD
    ui_label(scr, &lv_font_montserrat_14, LV_ALIGN_TOP_MID, 0, 24, "DARKSIDE  DEV  TOP");
#else
    ui_label(scr, &lv_font_montserrat_14, LV_ALIGN_TOP_MID, 0, 24, "DARKSIDE  TOP");
#endif
    s_pattern_batt = ui_label(scr, &lv_font_montserrat_14, LV_ALIGN_TOP_MID, 0, 192, "-.-- V");
}

static void ui_build_touch(lv_obj_t *scr)
{
    ui_label(scr, &lv_font_montserrat_14, LV_ALIGN_TOP_MID, 0, 24, "TOUCH");
    s_touch_info = ui_label(scr, &lv_font_montserrat_14, LV_ALIGN_BOTTOM_MID, 0, -30, "");
    lv_obj_set_style_text_align(s_touch_info, LV_TEXT_ALIGN_CENTER, 0);
    static const uint32_t colors[] = { 0xFF4040, 0x40FF40, 0x4080FF, 0xFFFF40 };
    for (int i = 0; i < DOT_COUNT; i++) {
        s_dots[i] = bu_rect(scr, 0, 0, DOT_SIZE, DOT_SIZE, lv_color_hex(colors[i % 4]));
        lv_obj_set_style_radius(s_dots[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_add_flag(s_dots[i], LV_OBJ_FLAG_HIDDEN);
    }
}

static void ui_build_battery(lv_obj_t *scr)
{
    ui_label(scr, &lv_font_montserrat_14, LV_ALIGN_TOP_MID, 0, 24, "BATTERY");
    s_batt_v = ui_label(scr, TH_STEP, LV_ALIGN_CENTER, 0, -40, "-.--- V");   // was Montserrat 28 (removed, Phase 3)
    s_batt_pct = ui_label(scr, TH_STEP, LV_ALIGN_CENTER, 0, 0, "-- %");
    s_batt_detail = ui_label(scr, &lv_font_montserrat_14, LV_ALIGN_CENTER, 0, 52, "");
    lv_obj_set_style_text_align(s_batt_detail, LV_TEXT_ALIGN_CENTER, 0);
}

static void ui_tick_cb(lv_timer_t *t)
{
    battery_state_t b;
    battery_get(&b);
    touch_info_t ti;
    touch_get_info(&ti);
    char buf[128];

    snprintf(buf, sizeof(buf), "%.2f V  %d %%%s", b.volts, b.percent, b.charging ? "  CHG" : "");
    lv_label_set_text(s_pattern_batt, buf);

    snprintf(buf, sizeof(buf), "%.3f V", b.volts);
    lv_label_set_text(s_batt_v, buf);
    snprintf(buf, sizeof(buf), "%d %%", b.percent);
    lv_label_set_text(s_batt_pct, buf);
    snprintf(buf, sizeof(buf), "%s\nadc %d mV  cal %s", b.charging ? "CHARGING" : "not charging",
             b.adc_mv, b.calibrated ? "yes" : "no");
    lv_label_set_text(s_batt_detail, buf);

    char last[32];
    ui_last_input(last, sizeof(last));
    snprintf(buf, sizeof(buf), "%d,%d  presses %lu\n%s\nid %d fw %d err %lu", ti.last_x, ti.last_y,
             (unsigned long)ti.presses, last, ti.chip_id, ti.fw_version, (unsigned long)ti.read_errors);
    lv_label_set_text(s_touch_info, buf);
}

void ui_bringup_create(lv_obj_t *pattern, lv_obj_t *touch, lv_obj_t *battery)
{
    lv_obj_add_event_cb(pattern, ui_event_cb, LV_EVENT_ALL, NULL);
    lv_obj_add_event_cb(touch, ui_event_cb, LV_EVENT_ALL, NULL);
    lv_obj_add_event_cb(battery, ui_event_cb, LV_EVENT_ALL, NULL);
    ui_build_pattern(pattern);
    ui_build_touch(touch);
    ui_build_battery(battery);
    ui_tick_cb(NULL);
    lv_timer_create(ui_tick_cb, 1000, NULL);
}
