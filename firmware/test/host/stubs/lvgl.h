// Host stub (test_power.c): display.h and touch.h name the LVGL display type; test_phase5_4.c compiles the real
// touch.c, so its read callback's types are here too.
#pragma once
#include <stdint.h>
typedef struct _lv_disp_t lv_disp_t;
typedef enum { LV_INDEV_STATE_RELEASED = 0, LV_INDEV_STATE_PRESSED } lv_indev_state_t;
typedef struct { struct { int16_t x, y; } point; lv_indev_state_t state; } lv_indev_data_t;
typedef struct _lv_indev_drv_t {
    int type;
    lv_disp_t *disp;
    void (*read_cb)(struct _lv_indev_drv_t *, lv_indev_data_t *);
} lv_indev_drv_t;
typedef struct _lv_indev_t lv_indev_t;
#define LV_INDEV_TYPE_POINTER 1
void lv_indev_drv_init(lv_indev_drv_t *drv);
lv_indev_t *lv_indev_drv_register(lv_indev_drv_t *drv);
