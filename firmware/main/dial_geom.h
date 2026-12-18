// Touch targets of the menu screens (docs/UX-SPEC.md rev 2, sections 10 and 11). PURE C (no LVGL), host-tested:
// every tap target holds a 60 px core disc inside r <= 100, and no two foreground hit regions overlap (A7).
// Coordinates: a touch at pixel index (x, y) is the point (x + 0.5, y + 0.5) in the mockup's units, where the glass
// centre is (120, 120). Angles are compass degrees: 0 at 12 o'clock, clockwise.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum { HIT_SECTOR, HIT_DISC, HIT_RECT } hit_kind_t;

#define HIT_F_BG     1u   // "tap outside": tested after every foreground target, and may overlap them
#define HIT_F_REPEAT 2u   // one step per tap, repeats every 110 ms after a 400 ms hold
#define HIT_F_HOLD   4u   // acts after a 700 ms hold (hold-to-confirm)
#define HIT_F_DRAG   8u   // a slider: acts on press and while dragging (exempt from the core rule, UX-SPEC 11.2)

typedef struct {
    uint8_t id;            // the screen's own target id
    uint8_t kind;          // hit_kind_t
    uint8_t flags;         // HIT_F_*
    int16_t a0, a1;        // sector: [a0, a1) clockwise, compass degrees (a0 > a1 wraps through 0)
    int16_t r0, r1;        // sector: r0 <= r < r1; disc: r < r1
    float cx, cy;          // disc: the centre; sector: its 60 px core's centre (UX-SPEC 11.1)
    int16_t x, y, w, h;    // rect
} hit_t;

// The screens with dial targets.
typedef enum {
    DS_MENU, DS_SETLIFE, DS_COLOURS_1P, DS_COLOURS_2P, DS_TIMER, DS_HISTORY, DS_SETTINGS, DS_BRIGHTNESS,
    DS_AUTOOFF, DS_SYSTEM, DS_CONFIRM, DS_WIFI,   // DS_WIFI: Phase 4 (180 degree DONE; 4.4: 270 CHANNEL)
    DS_COIN, DS_COUNT                             // DS_COIN: Phase 5 (0 degree MENU, the centre FLIP)
} dial_screen_t;

// Standard dial target ids: the wedge at k * 60 degrees is id k (0..5); the centre disc is DIAL_CENTRE.
#define DIAL_CENTRE 6
// Brightness: the arc slider and the two step wedges. Colours: the four regions. Confirm: the hold disc and the
// background.
#define BR_ARC      7
#define BR_MINUS    8
#define BR_PLUS     9
#define COL_DONE    0
#define COL_NEXT    1
#define COL_PLAYER  2
#define COL_PREV    3
#define CONF_HOLD   0
#define CONF_CANCEL 1

// The targets a screen has (all of them; a screen leaves disabled ones out when it hit-tests).
int dial_targets(dial_screen_t s, const hit_t **out);
const char *dial_screen_name(dial_screen_t s);

void dial_polar(int px, int py, double cx, double cy, double *r, double *a);   // from a pixel index
bool dial_hit(const hit_t *t, int px, int py);
// The target under the pixel: foreground targets first (they never overlap), the background last. enabled (may be
// NULL) says which ids are live. Returns the index into t[], or -1.
int dial_target_at(const hit_t *t, int n, int px, int py, bool (*enabled)(int id, void *ctx), void *ctx);
// The 60 px core disc of a tap target: centre (x, y) in the mockup's units. False for drag and background targets.
bool dial_core(const hit_t *t, double *x, double *y);

// Brightness slider (UX-SPEC 10.7): 5 % at 240 degrees, clockwise over the top to 100 % at 120 degrees; a finger
// past an end, in the gap, clamps to the nearer end.
int dial_brightness_from_angle(double a);
double dial_angle_from_brightness(int pct);
