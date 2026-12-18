#include "counter_input.h"

#define CIN_MID         120
#define CIN_DEAD_R2     2500   // 50 px radius, squared (stock)

void cin_pressed(cin_t *c, int x, int y)
{
    c->gesture_seen = false;
    c->start_x = x;
    c->start_y = y;
}

void cin_gesture(cin_t *c)
{
    c->gesture_seen = true;
}

bool cin_click_allowed(const cin_t *c)
{
    return !c->gesture_seen;
}

radial_t radial_pick(int x, int y)
{
    int dx = x - CIN_MID, dy = y - CIN_MID;
    if (dx * dx + dy * dy <= CIN_DEAD_R2) {
        return RADIAL_NONE;
    }
    if (y < CIN_MID) {
        return x < CIN_MID ? RADIAL_MENU : RADIAL_TOGGLE;
    }
    return x < CIN_MID ? RADIAL_RESET : RADIAL_HISTORY;
}

const char *radial_name(radial_t r)
{
    switch (r) {
    case RADIAL_MENU:
        return "menu";
    case RADIAL_TOGGLE:
        return "toggle";
    case RADIAL_HISTORY:
        return "history";
    case RADIAL_RESET:
        return "reset";
    default:
        return "none";
    }
}
