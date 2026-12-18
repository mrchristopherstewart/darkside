// LVGL's draw buffers, swapped at run time (PLAN D7.1, Phase 4.1): Wi-Fi mode draws through one small buffer and
// gives the rest of the draw-buffer RAM to the radio; leaving it puts the normal pair back. display.c calls this
// on the device (DMA-capable memory, under the LVGL lock, with no flush in flight); the simulator calls it with
// malloc/free to prove the screens still draw the same pixels (test/sim/sim_p4.inc). LVGL 8.4.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "lvgl.h"

typedef struct {
    void *(*alloc)(size_t bytes);
    void (*release)(void *p);
} drawbuf_mem_t;

// Replaces drv's draw buffers with new ones of px pixels each (two if dbl). The new ones are allocated first: on
// any failure nothing changes and false is returned. On success the old buffers are released through mem.
// The caller guarantees that LVGL is not rendering and no flush is in flight (draw_buf->flushing == 0).
bool drawbuf_swap(lv_disp_drv_t *drv, uint32_t px, bool dbl, const drawbuf_mem_t *mem);
