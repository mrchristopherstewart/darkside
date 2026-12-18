// Host stub (test_power.c): watchdog register addresses (only named on the dl path, which the tests never run).
#pragma once
#define TIMG_WDTWPROTECT_REG(i) (0x6001F064u + (i) * 0x1000u)
#define TIMG_WDTCONFIG0_REG(i) (0x6001F048u + (i) * 0x1000u)
