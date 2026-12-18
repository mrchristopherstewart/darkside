// LVGL's draw buffers, swapped at run time (drawbuf.h).
#include "drawbuf.h"

bool drawbuf_swap(lv_disp_drv_t *drv, uint32_t px, bool dbl, const drawbuf_mem_t *mem)
{
    if (drv == NULL || drv->draw_buf == NULL || mem == NULL || px < (uint32_t)drv->hor_res || drv->draw_buf->flushing) {
        return false;   // at least one full row, and never under a flush
    }
    lv_disp_draw_buf_t *db = drv->draw_buf;
    void *n1 = mem->alloc(px * sizeof(lv_color_t));
    void *n2 = dbl && n1 ? mem->alloc(px * sizeof(lv_color_t)) : NULL;
    if (n1 == NULL || (dbl && n2 == NULL)) {
        if (n1) {
            mem->release(n1);
        }
        return false;
    }
    void *o1 = db->buf1, *o2 = db->buf2;
    lv_disp_draw_buf_init(db, n1, n2, px);   // buf_act = n1; LVGL reads the size and buffers at each refresh
    if (o1) {
        mem->release(o1);
    }
    if (o2) {
        mem->release(o2);
    }
    return true;
}
