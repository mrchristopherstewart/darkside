// LVGL's assert handler (Phase 4, Dwight's gate finding 3). sdkconfig.defaults points CONFIG_LV_ASSERT_HANDLER_INCLUDE
// here, relative to managed_components/lvgl__lvgl/src/misc/lv_assert.h, which includes it after lv_conf_internal.h has
// set LVGL's default handler, `while(1);`. A spin would freeze the UI with the hold set and Wi-Fi possibly on; abort()
// panics instead: the panic handler prints and reboots (CONFIG_ESP_SYSTEM_PANIC_PRINT_REBOOT), a CPU reset that keeps
// the dev build's GPIO7 hold [verified, Phase 1 P1a]; a release build then boots and clears the hold, as for any crash.
// LV_USE_ASSERT_MALLOC and LV_USE_ASSERT_NULL are on, so a failed LVGL allocation lands here.
#pragma once
#include <assert.h>
#include <stdlib.h>
#undef LV_ASSERT_HANDLER
#define LV_ASSERT_HANDLER abort();
