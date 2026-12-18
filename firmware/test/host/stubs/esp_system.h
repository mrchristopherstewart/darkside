// Host stub (Phase 4.4): the free heap web.c reads (its diagnostics and the API's heap guard). The function is in
// test_phase4_1.c and returns lp_test_heap, so a test can inject a low heap (test_phase4_4.c).
#pragma once
#include <stdint.h>
uint32_t esp_get_free_heap_size(void);
