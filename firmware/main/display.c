#include "display.h"

#include "board.h"
#include "bl_ctl.h"
#include "bl_gamma.h"
#include "drawbuf.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_lcd_gc9a01.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "sdkconfig.h"
#if CONFIG_LIFEPUCK_DEV_BUILD
#include <stdio.h>
#include <stdlib.h>
#include "esp_lcd_panel_interface.h"
#include "esp_timer.h"
#include "touch.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "screendump_fmt.h"
#endif

static const char *TAG = "display";

#define LCD_HOST     SPI2_HOST
#define BL_MODE      LEDC_LOW_SPEED_MODE
#define BL_TIMER     LEDC_TIMER_0
#define BL_CHANNEL   LEDC_CHANNEL_0

static esp_lcd_panel_io_handle_t s_io;
static esp_lcd_panel_handle_t s_panel;
static lv_disp_t *s_disp;
static int s_brightness;          // last requested perceived %, kept across soft-off

// Phase 5.4: each bl_ctl decision and its LEDC write happen together under this mutex (the writers are the button, LVGL
// and devcmd tasks), so a ramp write can never land after display_sleep(true)'s 0. Lock order (the plan's L3): it is the
// innermost lock. A task may take it holding the LVGL lock (touch.c's read callback does), but no lock of any kind is
// taken while it is held, and nothing inside it logs or calls back: only bl_ctl_* and LEDC calls (a suite scan checks).
static SemaphoreHandle_t s_bl_lock;
static StaticSemaphore_t s_bl_lock_buf;
static bl_ctl_t s_bl;

#if CONFIG_LIFEPUCK_DEV_BUILD
uint32_t devcmd_display_bl_duty(void)
{
    return ledc_get_duty(BL_MODE, BL_CHANNEL);
}

// Serial screen dump (devcmd screendump; PLAN D8: replaces capture_screen.tcl's JTAG breakpoint). The panel's
// draw_bitmap is wrapped, so each strip is dumped with exactly the area and bytes the GC9A01 is sent: the call
// capture_screen.tcl breakpointed (panel_gc9a01_draw_bitmap, args x1 y1 x2 y2 with x2/y2 exclusive, color_data).
// Armed under the LVGL lock together with a full-screen invalidate, so the next refresh is the dumped frame; the
// flag clears itself on that refresh's last flush. Lines go to stdout (the USB-Serial-JTAG console), one fwrite per
// line, so other tasks' log lines can only fall between lines. RAM: one line buffer, no framebuffer copy.
enum { DEVCMD_SD_IDLE, DEVCMD_SD_ARMED, DEVCMD_SD_CAPTURING, DEVCMD_SD_DONE };
static volatile int devcmd_sd_state;
static int devcmd_sd_strips;
static size_t devcmd_sd_bytes;
static char devcmd_sd_buf[DEVCMD_SD_LINE_MAX];
static esp_err_t (*devcmd_sd_draw_orig)(esp_lcd_panel_t *panel, int x_start, int y_start, int x_end, int y_end,
                                        const void *color_data);

static void devcmd_sd_emit(const char *line, int len, void *ctx)
{
    if (len > 0) {
        fwrite(line, 1, (size_t)len, stdout);
    }
}

// Runs in the LVGL task, inside the port's flush callback.
static esp_err_t devcmd_sd_draw(esp_lcd_panel_t *panel, int x_start, int y_start, int x_end, int y_end,
                                const void *color_data)
{
    if (devcmd_sd_state == DEVCMD_SD_ARMED) {
        devcmd_sd_strips = 0;
        devcmd_sd_bytes = 0;
        devcmd_sd_state = DEVCMD_SD_CAPTURING;
        int k = devcmd_sd_begin(devcmd_sd_buf, sizeof(devcmd_sd_buf), BOARD_LCD_H_RES, BOARD_LCD_V_RES);
        devcmd_sd_emit(devcmd_sd_buf, k, NULL);
    }
    if (devcmd_sd_state == DEVCMD_SD_CAPTURING) {
        // Before the DMA starts. Only an empty area fails, before any line (the line sizes are host-tested).
        long len = devcmd_sd_dump_strip(devcmd_sd_buf, sizeof(devcmd_sd_buf), devcmd_sd_strips, x_start, y_start,
                                        x_end, y_end, color_data, devcmd_sd_emit, NULL);
        if (len > 0) {
            devcmd_sd_strips++;
            devcmd_sd_bytes += (size_t)len;
        }
    }
    esp_err_t err = devcmd_sd_draw_orig(panel, x_start, y_start, x_end, y_end, color_data);
    if (devcmd_sd_state == DEVCMD_SD_CAPTURING && lv_disp_flush_is_last(s_disp->driver)) {
        int k = devcmd_sd_end(devcmd_sd_buf, sizeof(devcmd_sd_buf), devcmd_sd_strips, devcmd_sd_bytes);
        devcmd_sd_emit(devcmd_sd_buf, k, NULL);
        fflush(stdout);
        devcmd_sd_state = DEVCMD_SD_DONE;
    }
    return err;
}

// devcmd perf (UX-SPEC 4.4 and A13): every refresh's time, from LVGL's refresh start to the last flush_ready of that
// refresh (the draw buffer's flushing flag clears; with double buffering the last strip can still be on the SPI bus
// when monitor_cb runs), the pixels LVGL redrew, and the wait from the last touch state change to the refresh start.
// A ring of the last DEVCMD_PERF_N refreshes. The refresh start is esp_timer's time (1 us) when the display's refresh
// timer callback begins (devcmd_perf_refr_timer wraps LVGL's _lv_disp_refr_timer). Phase 3 took it as monitor_cb's
// time minus its elaps, which counts lv_tick: esp_lvgl_port advances that by 5 ms every 5 ms (timer_period_ms 5,
// esp_lvgl_port.h:72), so every Phase 3 render time was a multiple of 5 ms. A refresh the timer did not start (none
// on the device) falls back to that and is counted in "t0_fallback".
#define DEVCMD_PERF_N 64
typedef struct {
    int64_t t0_us, tmon_us, t1_us, wait_us;
    uint32_t px;
} devcmd_perf_rec_t;
static devcmd_perf_rec_t devcmd_perf_ring[DEVCMD_PERF_N];
static volatile int devcmd_perf_n;   // records since the last reset (the ring keeps the newest)
static int devcmd_perf_fallback;     // records since the reset whose start came from elaps (5 ms steps)
static int64_t devcmd_perf_prev_t0;
static int64_t devcmd_perf_t0 = -1;  // the running refresh's start, -1 outside the refresh timer

static void devcmd_perf_refr_timer(lv_timer_t *t)
{
    devcmd_perf_t0 = esp_timer_get_time();
    _lv_disp_refr_timer(t);   // monitor_cb runs inside, after the last area is rendered
    devcmd_perf_t0 = -1;
}

static void devcmd_perf_monitor_cb(lv_disp_drv_t *drv, uint32_t elaps_ms, uint32_t px)
{
    int64_t now = esp_timer_get_time();
    while (drv->draw_buf->flushing && esp_timer_get_time() - now < 5000) {
        // the last strip is still being sent: its flush_ready (from the SPI-done ISR) ends this refresh
    }
    int64_t t0 = devcmd_perf_t0;
    if (t0 < 0) {
        t0 = now - (int64_t)elaps_ms * 1000;
        devcmd_perf_fallback++;
    }
    devcmd_perf_rec_t r = { .t0_us = t0, .tmon_us = now, .t1_us = esp_timer_get_time(), .wait_us = -1, .px = px };
    int64_t tc = devcmd_touch_last_change_us();
    if (tc > devcmd_perf_prev_t0 && tc <= r.t0_us) {
        r.wait_us = r.t0_us - tc;
    }
    devcmd_perf_prev_t0 = r.t0_us;
    devcmd_perf_ring[devcmd_perf_n % DEVCMD_PERF_N] = r;
    devcmd_perf_n++;
}

static int devcmd_cmp_i64(const void *a, const void *b)
{
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return x < y ? -1 : x > y;
}

int devcmd_display_perf_json(char *buf, size_t len, bool reset)
{
    lvgl_port_lock(0);
    if (reset) {
        devcmd_perf_n = 0;
        devcmd_perf_fallback = 0;
        lvgl_port_unlock();
        return snprintf(buf, len, "ok perf reset");
    }
    int n = devcmd_perf_n < DEVCMD_PERF_N ? devcmd_perf_n : DEVCMD_PERF_N;
    static int64_t tot[DEVCMD_PERF_N], wt[DEVCMD_PERF_N];
    int nw = 0;
    int64_t render_max = 0, tail_max = 0;
    uint32_t px_max = 0, px_at_max = 0;
    int64_t tmax = -1;
    for (int i = 0; i < n; i++) {
        const devcmd_perf_rec_t *r = &devcmd_perf_ring[i];
        tot[i] = r->t1_us - r->t0_us;
        if (tot[i] > tmax) {
            tmax = tot[i];
            px_at_max = r->px;
        }
        render_max = r->tmon_us - r->t0_us > render_max ? r->tmon_us - r->t0_us : render_max;
        tail_max = r->t1_us - r->tmon_us > tail_max ? r->t1_us - r->tmon_us : tail_max;
        px_max = r->px > px_max ? r->px : px_max;
        if (r->wait_us >= 0) {
            wt[nw++] = r->wait_us;
        }
    }
    const devcmd_perf_rec_t *last = devcmd_perf_n ? &devcmd_perf_ring[(devcmd_perf_n - 1) % DEVCMD_PERF_N] : NULL;
    qsort(tot, (size_t)n, sizeof(tot[0]), devcmd_cmp_i64);
    qsort(wt, (size_t)nw, sizeof(wt[0]), devcmd_cmp_i64);
    int k = snprintf(buf, len, "{\"perf\":{\"n\":%d,\"kept\":%d,\"clock\":\"esp_timer\",\"t0_fallback\":%d,"
                     "\"total_ms\":{\"median\":%.1f,\"max\":%.1f},"
                     "\"render_ms_max\":%.1f,\"flush_tail_ms_max\":%.1f,\"px_max\":%lu,\"px_at_max\":%lu,"
                     "\"wait_ms\":{\"n\":%d,\"median\":%.1f,\"max\":%.1f}", devcmd_perf_n, n, devcmd_perf_fallback,
                     n ? tot[n / 2] / 1000.0 : 0.0, n ? tot[n - 1] / 1000.0 : 0.0, render_max / 1000.0, tail_max / 1000.0,
                     (unsigned long)px_max, (unsigned long)px_at_max, nw, nw ? wt[nw / 2] / 1000.0 : 0.0,
                     nw ? wt[nw - 1] / 1000.0 : 0.0);
    if (last) {
        k += snprintf(buf + k, k < (int)len ? len - k : 0, ",\"last\":{\"px\":%lu,\"render_ms\":%.1f,\"flush_ms\":%.1f,"
                      "\"total_ms\":%.1f,\"wait_ms\":%.1f}", (unsigned long)last->px, (last->tmon_us - last->t0_us) / 1000.0,
                      (last->t1_us - last->tmon_us) / 1000.0, (last->t1_us - last->t0_us) / 1000.0,
                      last->wait_us >= 0 ? last->wait_us / 1000.0 : -1.0);
    }
    k += snprintf(buf + k, k < (int)len ? len - k : 0, "}}");
    lvgl_port_unlock();
    return k;
}

const char *devcmd_display_screendump(int timeout_ms, int *strips, int *bytes)
{
    if (s_disp == NULL || devcmd_sd_draw_orig == NULL) {
        return "display not ready";
    }
    lvgl_port_lock(0);
    devcmd_sd_state = DEVCMD_SD_ARMED;
    lv_obj_invalidate(lv_scr_act());   // the next refresh is a full frame
    lvgl_port_unlock();
    const TickType_t t0 = xTaskGetTickCount();
    while (devcmd_sd_state != DEVCMD_SD_DONE && xTaskGetTickCount() - t0 < pdMS_TO_TICKS(timeout_ms)) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    // A refresh runs entirely under the LVGL lock, so here the frame is either complete or not started.
    lvgl_port_lock(0);
    bool done = devcmd_sd_state == DEVCMD_SD_DONE;
    devcmd_sd_state = DEVCMD_SD_IDLE;
    lvgl_port_unlock();
    if (!done) {
        return "timeout (no frame was drawn)";
    }
    *strips = devcmd_sd_strips;
    *bytes = (int)devcmd_sd_bytes;
    return NULL;
}
#endif

static esp_err_t backlight_init(void)
{
    const ledc_timer_config_t timer = {
        .speed_mode = BL_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = BL_TIMER,
        .freq_hz = BOARD_BL_FREQ_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "ledc timer");
    const ledc_channel_config_t ch = {
        .gpio_num = BOARD_PIN_BACKLIGHT,
        .speed_mode = BL_MODE,
        .channel = BL_CHANNEL,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = BL_TIMER,
        .duty = 0,
        .hpoint = 0,
    };
    return ledc_channel_config(&ch);
}

static void backlight_duty(int duty)
{
    if (duty != BL_CTL_NO_WRITE) {
        ledc_set_duty(BL_MODE, BL_CHANNEL, (uint32_t)duty);
        ledc_update_duty(BL_MODE, BL_CHANNEL);
    }
}

void display_set_brightness(int pct)
{
    if (pct <= 0) {
        s_brightness = 0;
        xSemaphoreTake(s_bl_lock, portMAX_DELAY);
        backlight_duty(bl_ctl_set_brightness(&s_bl, 0));
        xSemaphoreGive(s_bl_lock);
        return;
    }
    if (pct > BL_GAMMA_MAX_PCT) {
        pct = BL_GAMMA_MAX_PCT;
    }
    if (pct < BL_GAMMA_MIN_PCT) {
        pct = BL_GAMMA_MIN_PCT;
    }
    s_brightness = pct;
    uint16_t duty = bl_gamma_duty(pct);
    xSemaphoreTake(s_bl_lock, portMAX_DELAY);
    backlight_duty(bl_ctl_set_brightness(&s_bl, pct));
    xSemaphoreGive(s_bl_lock);
    ESP_LOGI(TAG, "brightness %d %% -> duty %u/1023", pct, duty);
}

void display_dim(bool dim)
{
    xSemaphoreTake(s_bl_lock, portMAX_DELAY);
    backlight_duty(dim ? bl_ctl_dim(&s_bl) : bl_ctl_undim(&s_bl));
    xSemaphoreGive(s_bl_lock);
}

void display_bl_tick(void)
{
    xSemaphoreTake(s_bl_lock, portMAX_DELAY);
    backlight_duty(bl_ctl_tick(&s_bl));
    xSemaphoreGive(s_bl_lock);
}

bool display_is_dimmed(void)
{
    xSemaphoreTake(s_bl_lock, portMAX_DELAY);
    bool dimmed = bl_ctl_is_dimmed(&s_bl);
    xSemaphoreGive(s_bl_lock);
    return dimmed;
}

int display_get_brightness(void)
{
    return s_brightness;
}

esp_err_t display_init(void)
{
    s_bl_lock = xSemaphoreCreateMutexStatic(&s_bl_lock_buf);
    bl_ctl_init(&s_bl);
    ESP_RETURN_ON_ERROR(backlight_init(), TAG, "backlight");

    const spi_bus_config_t bus = {
        .mosi_io_num = BOARD_PIN_LCD_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = BOARD_PIN_LCD_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = BOARD_LCD_H_RES * BOARD_LCD_DRAW_LINES * 2,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(LCD_HOST, &bus, SPI_DMA_CH_AUTO), TAG, "spi bus");

    const esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num = BOARD_PIN_LCD_CS,
        .dc_gpio_num = BOARD_PIN_LCD_DC,
        .spi_mode = 0,
        .pclk_hz = BOARD_LCD_PCLK_HZ,
        .trans_queue_depth = 10,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST, &io_cfg, &s_io), TAG, "panel io");

    const esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = BOARD_PIN_LCD_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR,
        .bits_per_pixel = 16,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_gc9a01(s_io, &panel_cfg, &s_panel), TAG, "gc9a01");
#if CONFIG_LIFEPUCK_DEV_BUILD
    devcmd_sd_draw_orig = s_panel->draw_bitmap;   // the screen dump wraps the panel's draw call
    s_panel->draw_bitmap = devcmd_sd_draw;
#endif
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "init");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_invert_color(s_panel, true), TAG, "invert");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_mirror(s_panel, true, false), TAG, "mirror");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_swap_xy(s_panel, false), TAG, "swap");
    // The panel stays off here: its RAM holds random power-on contents (the boot static). display_show_first_frame()
    // turns it on once LVGL has drawn a whole frame over them.

    lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    port_cfg.task_priority = 2;
    port_cfg.task_stack = 12 * 1024;
    ESP_RETURN_ON_ERROR(lvgl_port_init(&port_cfg), TAG, "lvgl port");

    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle = s_io,
        .panel_handle = s_panel,
        .buffer_size = BOARD_LCD_H_RES * BOARD_LCD_DRAW_LINES,
        .double_buffer = true,
        .hres = BOARD_LCD_H_RES,
        .vres = BOARD_LCD_V_RES,
        .monochrome = false,
        // The port re-applies these at registration; same values as above.
        .rotation = { .swap_xy = false, .mirror_x = true, .mirror_y = false },
        .flags = { .buff_dma = true },
    };
    s_disp = lvgl_port_add_disp(&disp_cfg);
    ESP_RETURN_ON_FALSE(s_disp != NULL, ESP_FAIL, TAG, "lvgl add disp");
#if CONFIG_LIFEPUCK_DEV_BUILD
    lvgl_port_lock(0);
    s_disp->driver->monitor_cb = devcmd_perf_monitor_cb;   // devcmd perf (A13); the port sets no monitor_cb
    s_disp->refr_timer->timer_cb = devcmd_perf_refr_timer;  // its start time (lv_hal_disp.c creates this timer)
    lvgl_port_unlock();
#endif
    ESP_LOGI(TAG, "GC9A01 240x240 on SPI2 @ %d MHz, LVGL %d.%d.%d", BOARD_LCD_PCLK_HZ / 1000000,
             LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH);
    return ESP_OK;
}

void display_show_first_frame(void)
{
    if (s_disp == NULL) {
        return;
    }
    lvgl_port_lock(0);
    lv_refr_now(s_disp);   // the first screen was loaded (whole screen invalid): draw and flush all of it now
    esp_lcd_panel_disp_on_off(s_panel, true);   // queued on the same panel IO, after the frame's last strip
    lvgl_port_unlock();
}

lv_disp_t *display_lv_disp(void)
{
    return s_disp;
}

void display_sleep(bool sleep)
{
    if (sleep) {
        xSemaphoreTake(s_bl_lock, portMAX_DELAY);
        backlight_duty(bl_ctl_sleep(&s_bl, true));
        xSemaphoreGive(s_bl_lock);
        lvgl_port_lock(0);
        lvgl_port_stop();
        esp_lcd_panel_disp_on_off(s_panel, false);
        lvgl_port_unlock();
    } else {
        lvgl_port_lock(0);
        esp_lcd_panel_disp_on_off(s_panel, true);
        lvgl_port_resume();
        lv_obj_invalidate(lv_scr_act());
        lvgl_port_unlock();
        xSemaphoreTake(s_bl_lock, portMAX_DELAY);
        backlight_duty(bl_ctl_sleep(&s_bl, false));
        xSemaphoreGive(s_bl_lock);
        int pct = s_brightness;
        display_set_brightness(pct > 0 ? pct : DISPLAY_DEFAULT_BRIGHTNESS);
    }
}

// The draw buffers live in DMA-capable RAM, as esp_lvgl_port allocated them (flags.buff_dma).
static void *dma_alloc(size_t n)
{
    return heap_caps_malloc(n, MALLOC_CAP_DMA);
}

static const drawbuf_mem_t s_dma_mem = { .alloc = dma_alloc, .release = heap_caps_free };
static bool s_lowmem;

bool display_lowmem(bool on)
{
    if (s_disp == NULL) {
        return false;
    }
    lvgl_port_lock(0);
    bool ok = on == s_lowmem;
    if (!ok) {
        lv_disp_drv_t *drv = s_disp->driver;
        for (int i = 0; i < 200 && drv->draw_buf->flushing; i++) {
            vTaskDelay(pdMS_TO_TICKS(1));   // the last strip's DMA (lv_disp_flush_ready runs from its interrupt)
        }
        ok = on ? drawbuf_swap(drv, BOARD_LCD_H_RES * DISPLAY_LOWMEM_LINES, false, &s_dma_mem)
                : drawbuf_swap(drv, BOARD_LCD_H_RES * BOARD_LCD_DRAW_LINES, true, &s_dma_mem);
        if (ok) {
            s_lowmem = on;
            lv_obj_invalidate(lv_scr_act());
        }
    }
    lvgl_port_unlock();
    ESP_LOGI(TAG, "draw buffers: %s%s (heap %lu, largest DMA block %lu)", s_lowmem ? "1 x 10 lines" : "2 x 40 lines",
             ok ? "" : " (swap FAILED)", (unsigned long)esp_get_free_heap_size(),
             (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_DMA));
    return ok;
}

bool display_lowmem_on(void)
{
    return s_lowmem;
}
