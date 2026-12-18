#include "import_stock.h"

#include <stdlib.h>
#include "bl_gamma.h"

static uint32_t u32(const uint8_t *d, int o)
{
    return (uint32_t)d[o] | ((uint32_t)d[o + 1] << 8) | ((uint32_t)d[o + 2] << 16) | ((uint32_t)d[o + 3] << 24);
}

static int32_t i32(const uint8_t *d, int o)
{
    return (int32_t)u32(d, o);
}

static uint16_t u16(const uint8_t *d, int o)
{
    return (uint16_t)(d[o] | (d[o + 1] << 8));
}

int import_brightness_from_stock(int stock_pct)
{
    if (stock_pct < 0 || stock_pct > 100) {
        return -1;
    }
    if (stock_pct < 20) {
        stock_pct = 20;
    }
    long d8 = stock_pct * 255 / 100;   // the stock duty, of 255
    int best = BL_GAMMA_MIN_PCT;
    long best_err = -1;
    for (int p = BL_GAMMA_MIN_PCT; p <= BL_GAMMA_MAX_PCT; p++) {
        long err = labs((long)bl_gamma_duty(p) * 255 - d8 * BL_DUTY_MAX);   // |duty/1023 - d8/255|, scaled
        if (best_err < 0 || err < best_err) {
            best_err = err;
            best = p;
        }
    }
    return best;
}

uint32_t import_color_from_stock(uint16_t stored)
{
    uint16_t c = (uint16_t)((stored >> 8) | (stored << 8));
    uint32_t r = (uint32_t)(c >> 11) * 255 / 31, g = (uint32_t)((c >> 5) & 63) * 255 / 63, b = (uint32_t)(c & 31) * 255 / 31;
    return (r << 16) | (g << 8) | b;
}

static bool life_ok(int32_t v)
{
    return v >= GAME_LIFE_MIN && v <= GAME_LIFE_MAX;
}

int import_stock(const uint8_t *gs, size_t len, settings_t *s, game_t *g, import_report_t *rep)
{
    settings_defaults(s);
    game_defaults(g);
    rep->checksum_ok = false;
    rep->stock_brightness = -1;
    rep->defaulted = 0;
    rep->clamped = 0;
    if (gs == NULL || len != IMPORT_STOCK_SIZE) {
        return -1;
    }
    uint32_t sum = 0;
    for (int i = 4; i < IMPORT_STOCK_SIZE; i++) {
        sum += gs[i];
    }
    rep->checksum_ok = u32(gs, 0) == sum;
    rep->stock_brightness = u16(gs, 64);
    if (!rep->checksum_ok) {
        return 0;   // D3: a bad checksum falls back to defaults (stock itself would reset to its defaults)
    }

    // Settings: brightness (+64), Show Battery Level (+67), the current background colours (+28, +36).
    int b = import_brightness_from_stock(rep->stock_brightness);
    if (b < 0) {
        rep->defaulted++;
    } else {
        if (rep->stock_brightness < 20) {
            rep->clamped++;
        }
        s->brightness = (uint8_t)b;
    }
    if (gs[67] <= 1) {
        s->show_battery = gs[67] == 1;
    } else {
        rep->defaulted++;
    }
    s->color[0] = import_color_from_stock(u16(gs, 28));
    s->color[1] = import_color_from_stock(u16(gs, 36));
    // Auto-off: stock had a fixed 480 s, which is our default (on, 8 min).

    // Game: mode (+68), current lives (+32, +40), the reset copies (+16, +24) as the start lives.
    if (gs[68] <= 1) {
        g->players = gs[68] == 1 ? 2 : 1;
    } else {
        rep->defaulted++;
    }
    static const int life_off[2] = { 32, 40 }, start_off[2] = { 16, 24 };
    for (int p = 0; p < 2; p++) {
        int32_t v = i32(gs, life_off[p]);
        if (life_ok(v)) {
            g->life[p] = (int16_t)v;
        } else {
            rep->defaulted++;
        }
        v = i32(gs, start_off[p]);
        if (life_ok(v)) {
            g->start_life[p] = (int16_t)v;
        } else {
            rep->defaulted++;
        }
    }

    // Timer: duration (+52), remaining (+48), state (+66: 0 off, 1 running, 2 paused). Running becomes paused and a
    // remaining 0 becomes the full duration, as stock's own boot does.
    int32_t dur = i32(gs, 52), rem = i32(gs, 48);
    if (dur >= 0 && (uint32_t)dur <= GAME_TIMER_MAX_S) {
        g->timer.duration_s = (uint32_t)dur;
    } else {
        rep->defaulted++;
    }
    if (rem >= 0 && (uint32_t)rem <= g->timer.duration_s) {
        g->timer.remaining_s = (uint32_t)rem;
    } else {
        g->timer.remaining_s = g->timer.duration_s;
        rep->defaulted++;
    }
    if (gs[66] == 1 || gs[66] == 2) {
        g->timer.state = GAME_TIMER_PAUSED;
    } else if (gs[66] != 0) {
        rep->defaulted++;
    }
    game_boot_fixup(g);
    // Not imported: +44 (unknown Timer-screen number, dropped per D1), +56/+60 (the Set Life entry's prefill; our
    // Set Life starts from the start life), +4/+8 and mod_hist (history, see import_stock.h).
    return 0;
}
