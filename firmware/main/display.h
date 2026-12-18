// SPI2 + GC9A01 panel + LEDC backlight (10-bit, gamma) + LVGL via esp_lvgl_port.
#pragma once
#include <stdbool.h>
#include "esp_err.h"
#include "lvgl.h"
#include "sdkconfig.h"

#define DISPLAY_DEFAULT_BRIGHTNESS 60   // perceived %, about the stock default duty (30 % linear)

// Panel, backlight (off) and LVGL. Call once in boot.
esp_err_t display_init(void);

lv_disp_t *display_lv_disp(void);
// Draws the first frame and only then turns the panel on (display_init leaves it off). Once, after ui_start().
void display_show_first_frame(void);

// Perceived brightness 5..100 % through the gamma table; 0 turns the backlight off.
void display_set_brightness(int pct);
int display_get_brightness(void);

// Soft-off support: true = backlight 0, panel off, LVGL paused; false = the reverse.
void display_sleep(bool sleep);

// Phase 5.4, auto-dim (bl_ctl.c): true starts the 300 ms ramp down, false restores the set brightness at once. A soft-off
// wins over both. display_bl_tick() runs the ramp, every 20 ms (power.c's button task). display_is_dimmed() is true while
// ramping too. display_set_brightness() also clears a dim.
void display_dim(bool dim);
void display_bl_tick(void);
bool display_is_dimmed(void);

// Wi-Fi mode's memory (PLAN D7.1, Phase 4.1): true = draw through one DISPLAY_LOWMEM_LINES-line buffer (4,800 B)
// instead of the two 40-line ones (38,400 B), handing 33,600 B to the radio; false = the two 40-line buffers again.
// Takes the LVGL lock and waits (at most 200 ms) for a flush in flight. False if it could not (the buffers in use
// are unchanged and still work); display_lowmem_on() says which are in use.
#define DISPLAY_LOWMEM_LINES 10
bool display_lowmem(bool on);
bool display_lowmem_on(void);

#if CONFIG_LIFEPUCK_DEV_BUILD
// devcmd status: the duty the backlight channel holds now (Phase 5.4).
uint32_t devcmd_display_bl_duty(void);

// devcmd screendump: force a full-frame redraw and write every strip sent to the panel to the console as
// framed, CRC-sealed lines (screendump_fmt.h). Blocks up to timeout_ms; LVGL must be running (not soft-off).
// Returns NULL with the strip and byte counts, or an error text.
const char *devcmd_display_screendump(int timeout_ms, int *strips, int *bytes);

// devcmd perf (A13): one JSON line with the refresh times since the last reset (reset = true clears them and
// writes "ok perf reset"). Takes the LVGL lock.
#include <stddef.h>
int devcmd_display_perf_json(char *buf, size_t len, bool reset);
#endif
