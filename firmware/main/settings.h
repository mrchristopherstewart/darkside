// User settings: struct, defaults, validation. PURE C, host-tested. Persisted by store.c through persist.h.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define SETTINGS_BRIGHTNESS_MIN      5     // perceived %, the PLAN D5 floor (= BL_GAMMA_MIN_PCT): never fully dark
#define SETTINGS_BRIGHTNESS_MAX      100
#define SETTINGS_BRIGHTNESS_DEFAULT  60    // about the stock default (30 % linear duty); Phase 1's boot value
#define SETTINGS_AUTOOFF_DEFAULT_MIN 8     // stock: a fixed 480 s
#define SETTINGS_COLOR_DEFAULT       0x000000u   // stock default colour 0 (black)

typedef struct {
    uint8_t brightness;       // perceived %, SETTINGS_BRIGHTNESS_MIN..100 (1 % steps; the bl_gamma table)
    bool show_battery;        // Show Battery Level (stock default off)
    bool autooff_enabled;     // owner goal 2 (PLAN D5): on/off ...
    uint8_t autooff_min;      // ... and one of settings_autooff_steps[]
    uint32_t color[2];        // background per player, 0x00RRGGBB
    uint8_t image[2];         // Phase 4: the player's image background, 1..SETTINGS_IMAGE_MAX (an image slot + 1),
                              // or 0 = the colour. A slot that isn't valid when drawn shows the colour instead.
    bool battery_pct;         // Phase 5.3: the plate shows a number. RAM here; stored only in "qol" (persist.h), so
                              // the "settings" blob stays byte for byte what older firmware reads.
    bool autodim;             // Phase 5.4: auto-dim (default on). RAM here, stored only in "qol" too (bit 1, 1 = off).
} settings_t;

#define SETTINGS_IMAGE_MAX 18 // = IMGSLOT_COUNT (imgslot.h); settings.c stays free of the image code

// The auto-off choices, in minutes (PLAN D5 item 2, an owner decision: 5 / 8 / 10 / 15 / 30).
extern const uint8_t settings_autooff_steps[];
extern const int settings_autooff_step_count;

void settings_defaults(settings_t *s);

// Clamp every field into range. Never wipes: brightness clamps to 5..100, an auto-off time that isn't a step
// becomes the default, colours keep their low 24 bits, an image number above SETTINGS_IMAGE_MAX becomes 0.
void settings_validate(settings_t *s);

// The next / previous auto-off step from minutes (wrapping), for the settings screen's < > buttons.
int settings_autooff_next(int minutes, int dir);
bool settings_autooff_is_step(int minutes);

// Phase 5.3: the BATTERY setting, 0 hidden, 1 bar, 2 %. The mode is derived, never stored: a rollback that hid the
// battery leaves show_battery false with qol's bit set, and that reads as mode 0 (the plan's finding 17).
int settings_battery_mode(const settings_t *s);
void settings_set_battery_mode(settings_t *s, int mode);
