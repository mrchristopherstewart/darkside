#include "settings.h"

const uint8_t settings_autooff_steps[] = { 5, 8, 10, 15, 30 };
const int settings_autooff_step_count = (int)(sizeof(settings_autooff_steps) / sizeof(settings_autooff_steps[0]));

void settings_defaults(settings_t *s)
{
    s->brightness = SETTINGS_BRIGHTNESS_DEFAULT;
    s->show_battery = false;
    s->autooff_enabled = true;
    s->autooff_min = SETTINGS_AUTOOFF_DEFAULT_MIN;
    s->color[0] = SETTINGS_COLOR_DEFAULT;
    s->color[1] = SETTINGS_COLOR_DEFAULT;
    s->image[0] = 0;
    s->image[1] = 0;
    s->battery_pct = false;
    s->autodim = true;
}

bool settings_autooff_is_step(int minutes)
{
    for (int i = 0; i < settings_autooff_step_count; i++) {
        if (settings_autooff_steps[i] == minutes) {
            return true;
        }
    }
    return false;
}

void settings_validate(settings_t *s)
{
    if (s->brightness < SETTINGS_BRIGHTNESS_MIN) {
        s->brightness = SETTINGS_BRIGHTNESS_MIN;
    }
    if (s->brightness > SETTINGS_BRIGHTNESS_MAX) {
        s->brightness = SETTINGS_BRIGHTNESS_MAX;
    }
    if (!settings_autooff_is_step(s->autooff_min)) {
        s->autooff_min = SETTINGS_AUTOOFF_DEFAULT_MIN;
    }
    s->color[0] &= 0xFFFFFFu;
    s->color[1] &= 0xFFFFFFu;
    for (int p = 0; p < 2; p++) {
        if (s->image[p] > SETTINGS_IMAGE_MAX) {
            s->image[p] = 0;
        }
    }
}

int settings_autooff_next(int minutes, int dir)
{
    int i = 0;
    while (i < settings_autooff_step_count && settings_autooff_steps[i] != minutes) {
        i++;
    }
    if (i == settings_autooff_step_count) {
        return SETTINGS_AUTOOFF_DEFAULT_MIN;
    }
    i = (i + (dir < 0 ? settings_autooff_step_count - 1 : 1)) % settings_autooff_step_count;
    return settings_autooff_steps[i];
}

int settings_battery_mode(const settings_t *s)
{
    return s->show_battery ? (s->battery_pct ? 2 : 1) : 0;
}

void settings_set_battery_mode(settings_t *s, int mode)
{
    s->show_battery = mode != 0;
    s->battery_pct = mode == 2;
}
