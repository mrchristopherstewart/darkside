#include "dial_geom.h"

#include <math.h>
#include <stddef.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// A standard wedge (UX-SPEC 11.1): hit r 40..121 over +-30 degrees around its axis; core: a 60 px disc at r 70.
#define S70 60.6217783f   // 70 * sin 60
#define WEDGE(id_, a_, cxv, cyv, fl) { (id_), HIT_SECTOR, (fl), (int16_t)((a_) - 30 < 0 ? (a_) + 330 : (a_) - 30), \
                                       (int16_t)(((a_) + 30) % 360), 40, 121, (cxv), (cyv), 0, 0, 0, 0 }
#define W0(id, fl)   WEDGE(id, 0, 120.0f, 50.0f, fl)
#define W60(id, fl)  WEDGE(id, 60, 120.0f + S70, 85.0f, fl)
#define W120(id, fl) WEDGE(id, 120, 120.0f + S70, 155.0f, fl)
#define W180(id, fl) WEDGE(id, 180, 120.0f, 190.0f, fl)
#define W240(id, fl) WEDGE(id, 240, 120.0f - S70, 155.0f, fl)
#define W300(id, fl) WEDGE(id, 300, 120.0f - S70, 85.0f, fl)
#define CENTRE       { DIAL_CENTRE, HIT_DISC, 0, 0, 0, 0, 40, 120.0f, 120.0f, 0, 0, 0, 0 }

static const hit_t s_menu[] = { W0(0, 0), W60(1, 0), W120(2, 0), W180(3, 0), W240(4, 0), W300(5, 0), CENTRE };
static const hit_t s_setlife[] = { W0(0, 0), W60(1, HIT_F_REPEAT), W120(2, HIT_F_REPEAT), W180(3, 0),
                                   W240(4, HIT_F_REPEAT), W300(5, HIT_F_REPEAT), CENTRE };
static const hit_t s_timer[] = { W0(0, 0), W60(1, HIT_F_REPEAT), W120(2, HIT_F_REPEAT), W180(3, 0),
                                 W240(4, HIT_F_REPEAT), W300(5, HIT_F_REPEAT), CENTRE };
static const hit_t s_history[] = { W0(0, 0), W180(3, 0) };
static const hit_t s_settings[] = { W0(0, 0), W60(1, 0), W120(2, 0), W180(3, 0), W240(4, 0), W300(5, 0), CENTRE };
static const hit_t s_autooff[] = { W0(0, 0), W60(1, 0), W120(2, 0), W180(3, 0), W240(4, 0), W300(5, 0), CENTRE };
static const hit_t s_system[] = { W0(0, 0), W180(3, 0) };
// Wi-Fi mode (UX-SPEC 10.10): 180 degrees DONE; Phase 4.4: the CHANNEL wedge at 270 degrees (left of the QR), its core
// at r 70 like the standard wedges' (the screen disables it while it is hidden)
static const hit_t s_wifi[] = { W180(3, 0), WEDGE(4, 270, 50.0f, 120.0f, 0) };
// The coin flip (Phase 5, UX-SPEC 10.10): 0 degrees MENU, the centre (r < 40) FLIP
static const hit_t s_coin[] = { W0(0, 0), CENTRE };
// Brightness (UX-SPEC 10.7): centre r < 40 (DONE), the -1 / +1 wedges r 40..121 over 180..240 / 120..180, and the
// arc slider r 62..121 over 240 -> 120 through the top.
static const hit_t s_brightness[] = {
    { BR_MINUS, HIT_SECTOR, HIT_F_REPEAT, 180, 240, 40, 121, 85.0f, 120.0f + S70, 0, 0, 0, 0 },
    { BR_PLUS, HIT_SECTOR, HIT_F_REPEAT, 120, 180, 40, 121, 155.0f, 120.0f + S70, 0, 0, 0, 0 },
    { BR_ARC, HIT_SECTOR, HIT_F_DRAG, 240, 120, 62, 121, 0.0f, 0.0f, 0, 0, 0, 0 },
    CENTRE,
};
// Colours (UX-SPEC 10.3): top DONE 330..30, right next 30..150, bottom player 150..210 (2P), left previous 210..330.
static const hit_t s_colours_2p[] = {
    { COL_DONE, HIT_SECTOR, 0, 330, 30, 40, 121, 120.0f, 50.0f, 0, 0, 0, 0 },
    { COL_NEXT, HIT_SECTOR, 0, 30, 150, 40, 121, 190.0f, 120.0f, 0, 0, 0, 0 },
    { COL_PREV, HIT_SECTOR, 0, 210, 330, 40, 121, 50.0f, 120.0f, 0, 0, 0, 0 },
    { COL_PLAYER, HIT_SECTOR, 0, 150, 210, 40, 121, 120.0f, 190.0f, 0, 0, 0, 0 },
};
// Hold-to-confirm (UX-SPEC 8): the HOLD disc r < 60 at (120, 136); a tap anywhere else cancels.
static const hit_t s_confirm[] = {
    { CONF_HOLD, HIT_DISC, HIT_F_HOLD, 0, 0, 0, 60, 120.0f, 136.0f, 0, 0, 0, 0 },
    { CONF_CANCEL, HIT_RECT, HIT_F_BG, 0, 0, 0, 0, 0.0f, 0.0f, 0, 0, 240, 240 },
};

#define N(a) ((int)(sizeof(a) / sizeof((a)[0])))

int dial_targets(dial_screen_t s, const hit_t **out)
{
    switch (s) {
    case DS_MENU:       *out = s_menu; return N(s_menu);
    case DS_SETLIFE:    *out = s_setlife; return N(s_setlife);
    case DS_COLOURS_1P: *out = s_colours_2p; return 3;   // the first three: no player switch in 1P
    case DS_COLOURS_2P: *out = s_colours_2p; return N(s_colours_2p);
    case DS_TIMER:      *out = s_timer; return N(s_timer);
    case DS_HISTORY:    *out = s_history; return N(s_history);
    case DS_SETTINGS:   *out = s_settings; return N(s_settings);
    case DS_BRIGHTNESS: *out = s_brightness; return N(s_brightness);
    case DS_AUTOOFF:    *out = s_autooff; return N(s_autooff);
    case DS_SYSTEM:     *out = s_system; return N(s_system);
    case DS_CONFIRM:    *out = s_confirm; return N(s_confirm);
    case DS_WIFI:       *out = s_wifi; return N(s_wifi);
    case DS_COIN:       *out = s_coin; return N(s_coin);
    default:            *out = NULL; return 0;
    }
}

const char *dial_screen_name(dial_screen_t s)
{
    static const char *const n[DS_COUNT] = { "menu", "setlife", "colours", "colours", "timer", "history", "settings",
                                             "brightness", "autooff", "system", "confirm", "wifi", "coin" };
    return s < DS_COUNT ? n[s] : "?";
}

void dial_polar(int px, int py, double cx, double cy, double *r, double *a)
{
    double dx = px + 0.5 - cx, dy = py + 0.5 - cy;
    *r = hypot(dx, dy);
    double deg = atan2(dx, -dy) * 180.0 / M_PI;
    *a = deg < 0 ? deg + 360.0 : deg;
}

static bool in_arc(double a, int a0, int a1)
{
    return a0 <= a1 ? (a >= a0 && a < a1) : (a >= a0 || a < a1);
}

bool dial_hit(const hit_t *t, int px, int py)
{
    double r, a;
    switch (t->kind) {
    case HIT_SECTOR:
        dial_polar(px, py, 120.0, 120.0, &r, &a);
        return r >= t->r0 && r < t->r1 && in_arc(a, t->a0, t->a1);
    case HIT_DISC:
        dial_polar(px, py, t->cx, t->cy, &r, &a);
        return r < t->r1;
    case HIT_RECT:
        return px >= t->x && px < t->x + t->w && py >= t->y && py < t->y + t->h;
    default:
        return false;
    }
}

int dial_target_at(const hit_t *t, int n, int px, int py, bool (*enabled)(int id, void *ctx), void *ctx)
{
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < n; i++) {
            bool bg = (t[i].flags & HIT_F_BG) != 0;
            if (bg != (pass == 1) || (enabled && !enabled(t[i].id, ctx))) {
                continue;
            }
            if (dial_hit(&t[i], px, py)) {
                return i;
            }
        }
    }
    return -1;
}

bool dial_core(const hit_t *t, double *x, double *y)
{
    if (t->flags & (HIT_F_DRAG | HIT_F_BG)) {
        return false;
    }
    *x = t->cx;
    *y = t->cy;
    return true;
}

int dial_brightness_from_angle(double a)
{
    double rel = fmod(a - 240.0 + 360.0, 360.0);   // 0 at the 5 % end, 240 at the 100 % end
    if (rel > 240.0) {
        rel = rel > 300.0 ? 0.0 : 240.0;            // in the gap: the nearer end
    }
    int v = (int)floor(5.0 + 95.0 * rel / 240.0 + 0.5);
    return v < 5 ? 5 : v > 100 ? 100 : v;
}

double dial_angle_from_brightness(int pct)
{
    if (pct < 5) {
        pct = 5;
    }
    if (pct > 100) {
        pct = 100;
    }
    return fmod(240.0 + (pct - 5) * 240.0 / 95.0, 360.0);
}
