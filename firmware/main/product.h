// The product's name on the System screen only (R4). The owner named it DARKSIDE (one word; the emblem "Eclipse
// Duel", on the boot splash, ui_splash.c). FW_PRODUCT_NAME does not reach the other places the name appears; they were
// renamed with it: main/wifi_mode.c (the AP SSID "Darkside-XXXX"), main/web/upload.html (<title>, <h1> and the join
// help), main/ui/ui_bringup.c (the bring-up screen, dev and release) and main/devcmd.c (the dev-only smoke-test SSID
// "darkside-smoke"). Deliberately NOT renamed, because tooling and stored data depend on them: the CMake project name
// (project(lifepuck), so the image is still lifepuck.bin / .elf), the CONFIG_LIFEPUCK_* Kconfig symbols, file names,
// the NVS namespaces and keys, and every internal identifier.
#pragma once

#define FW_PRODUCT_NAME "DARKSIDE"
