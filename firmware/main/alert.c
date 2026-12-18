// Phase 5.2: the timer-end alert's flash phase (docs/PHASE5-PLAN.md batch 5.2, UX-SPEC 10.10). PURE C, no LVGL,
// host-tested: given the ms since the flash began, is the rim ring on? The pending rule itself lives in
// app.c's end sequence number and ui_counter.c (a Timer action off 0:00 or a swallowed touch clears it).
#include "alert.h"

bool alert_flash_on(uint32_t since_start)
{
    if (since_start >= ALERT_TOTAL_MS) {
        return false;   // past the 2.7 s: still pending (the pill's TIME), but no ring
    }
    return since_start / ALERT_FLASH_MS % 2u == 0u;   // on in [0,450) [900,1350) [1800,2250)
}
