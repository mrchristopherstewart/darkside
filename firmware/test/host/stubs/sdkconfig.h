// Host stub (test_power.c): power.c is tested as the development build (soft-off and wake exist only there).
// R2: run.ps1 -Release passes -DLP_HOST_RELEASE, and the same sources are compiled and run as the release build.
#pragma once
#ifndef LP_HOST_RELEASE
#define CONFIG_LIFEPUCK_DEV_BUILD 1
#endif
