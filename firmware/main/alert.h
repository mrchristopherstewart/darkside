// Phase 5.2: the timer-end alert's flash phase (UX-SPEC 10.10): 3 x (450 ms on, 450 ms off) = 2.7 s.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define ALERT_FLASH_MS 450u                                   // one phase, on then off
#define ALERT_FLASHES  3u
#define ALERT_TOTAL_MS (2u * ALERT_FLASHES * ALERT_FLASH_MS)   // 2,700: 3 x (450 on + 450 off)

// True while the rim ring shows (the "on" half of flash k). since_start = the ms since the flash began;
// a value at or past ALERT_TOTAL_MS is after the flash (pending, no ring).
bool alert_flash_on(uint32_t since_start);
