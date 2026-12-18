#include "savepol.h"

void savepol_init(savepol_t *p, int64_t now_ms)
{
    p->dirty = false;
    p->first_change_ms = now_ms;
    p->last_change_ms = now_ms;
    p->last_save_ms = now_ms;
}

void savepol_change(savepol_t *p, int64_t now_ms)
{
    if (!p->dirty) {
        p->dirty = true;
        p->first_change_ms = now_ms;
    }
    p->last_change_ms = now_ms;
}

bool savepol_due(const savepol_t *p, int64_t now_ms, bool timer_running)
{
    if (p->dirty) {
        return now_ms - p->last_change_ms >= SAVEPOL_DEBOUNCE_MS || now_ms - p->first_change_ms >= SAVEPOL_MAX_DELAY_MS;
    }
    return timer_running && now_ms - p->last_save_ms >= SAVEPOL_TIMER_PERIOD_MS;
}

void savepol_saved(savepol_t *p, int64_t now_ms)
{
    p->dirty = false;
    p->last_save_ms = now_ms;
}
