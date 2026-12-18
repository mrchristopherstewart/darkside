#include "game.h"

#include <stdio.h>
#include <string.h>

static int clamp_life(int v)
{
    return v < GAME_LIFE_MIN ? GAME_LIFE_MIN : v > GAME_LIFE_MAX ? GAME_LIFE_MAX : v;
}

static int player_ok(const game_t *g, int player)
{
    return player == 0 || (player == 1 && g->players == 2);
}

void game_defaults(game_t *g)
{
    memset(g, 0, sizeof(*g));
    g->players = 1;
    g->timer.state = GAME_TIMER_OFF;
    g->timer.duration_s = GAME_TIMER_DEFAULT_S;
    g->timer.remaining_s = GAME_TIMER_DEFAULT_S;
}

bool game_life_underlined(int life)
{
    return life == 6 || life == 9 || life == -6 || life == -9;
}

game_zone_t game_zone(int players, int x, int y)
{
    game_zone_t z;
    z.player = (players == 2 && x >= GAME_SCREEN_MID) ? 1 : 0;
    z.sign = y < GAME_SCREEN_MID ? 1 : -1;
    return z;
}

bool game_change(game_t *g, int player, int delta)
{
    if (!player_ok(g, player) || delta == 0) {
        return false;
    }
    int before = g->life[player];
    int after = clamp_life(before + delta);
    if (after == before) {
        return false;
    }
    g->life[player] = (int16_t)after;
    game_hist_rec_t r;
    r.ts_s = g->clock_s;
    r.delta = (int16_t)(after - before);
    r.player = (uint8_t)player;
    r.life[0] = g->life[0];
    r.life[1] = g->life[1];
    const game_hist_rec_t *prev = game_hist_get(g, g->hist_count - 1);
    bool cont = g->prev_valid && prev != NULL && prev->player == player &&
                g->now_ms - g->prev_change_ms < GAME_BURST_MS;
    game_hist_push(g, &r);
    g->hist[(g->hist_head + g->hist_count - 1) % GAME_HIST_MAX].cont = cont ? 1 : 0;
    g->prev_change_ms = g->now_ms;
    g->prev_valid = true;
    g->last.seq++;
    g->last.player = (uint8_t)player;
    g->last.delta = r.delta;
    return true;
}

bool game_tap(game_t *g, int x, int y)
{
    game_zone_t z = game_zone(g->players, x, y);
    return game_change(g, z.player, z.sign);
}

bool game_swipe(game_t *g, bool up, int x0, int y0)
{
    game_zone_t z = game_zone(g->players, x0, y0);
    return game_change(g, z.player, up ? 5 : -5);
}

void game_set_life(game_t *g, int player, int life)
{
    if (player == 0 || player == 1) {
        g->life[player] = (int16_t)clamp_life(life);
        g->prev_valid = false;   // Phase 5: a change after a set never joins a burst from before it
    }
}

void game_set_start_life(game_t *g, int player, int life)
{
    if (player == 0 || player == 1) {
        g->start_life[player] = (int16_t)clamp_life(life);
        g->life[player] = g->start_life[player];
        g->prev_valid = false;
    }
}

void game_reset(game_t *g)
{
    g->life[0] = g->start_life[0];
    g->life[1] = g->start_life[1];
    game_hist_clear(g);
    g->clock_s = 0;
    g->clock_ms = 0;
    game_timer_reset(g);
    g->prev_valid = false;
}

void game_toggle_players(game_t *g)
{
    game_reset(g);
    g->players = g->players == 2 ? 1 : 2;
}

void game_timer_enable(game_t *g, bool on)
{
    if (on) {
        if (g->timer.state == GAME_TIMER_OFF) {
            g->timer.state = GAME_TIMER_PAUSED;
            g->timer.remaining_s = g->timer.duration_s;
            g->timer.ms = 0;
        }
    } else {
        g->timer.state = GAME_TIMER_OFF;
        g->timer.ms = 0;
    }
}

void game_timer_set_duration(game_t *g, uint32_t secs)
{
    if (secs > GAME_TIMER_MAX_S) {
        secs = GAME_TIMER_MAX_S;
    }
    g->timer.duration_s = secs;
    g->timer.remaining_s = secs;
    g->timer.ms = 0;
    if (g->timer.state == GAME_TIMER_RUNNING) {
        g->timer.state = GAME_TIMER_PAUSED;
    }
}

bool game_timer_toggle(game_t *g)
{
    if (g->timer.state == GAME_TIMER_RUNNING) {
        g->timer.state = GAME_TIMER_PAUSED;
        return true;
    }
    if (g->timer.state == GAME_TIMER_PAUSED && g->timer.remaining_s > 0) {
        g->timer.state = GAME_TIMER_RUNNING;
        return true;
    }
    return false;
}

void game_timer_reset(game_t *g)
{
    if (g->timer.state != GAME_TIMER_OFF) {
        g->timer.state = GAME_TIMER_PAUSED;
        g->timer.remaining_s = g->timer.duration_s;
        g->timer.ms = 0;
    }
}

bool game_timer_running(const game_t *g)
{
    return g->timer.state == GAME_TIMER_RUNNING;
}

bool game_timer_steppable(const game_t *g)
{
    return g->timer.state == GAME_TIMER_OFF ||
           (g->timer.state == GAME_TIMER_PAUSED && g->timer.remaining_s == g->timer.duration_s);
}

bool game_timer_step(game_t *g, int minutes)
{
    if (!game_timer_steppable(g)) {
        return false;
    }
    int64_t d = (int64_t)g->timer.duration_s + (int64_t)minutes * 60;
    d = d < 60 ? 60 : d > (int64_t)GAME_TIMER_MAX_S ? (int64_t)GAME_TIMER_MAX_S : d;
    bool was_off = g->timer.state == GAME_TIMER_OFF;
    game_timer_set_duration(g, (uint32_t)d);   // remaining = duration; OFF stays OFF
    if (was_off) {
        game_timer_enable(g, true);            // READY
    }
    return true;
}

unsigned game_advance(game_t *g, uint32_t delta_ms)
{
    unsigned flags = 0;
    uint32_t ms = g->clock_ms + delta_ms;
    g->clock_s += ms / 1000;
    g->clock_ms = ms % 1000;
    if (g->timer.state == GAME_TIMER_RUNNING) {
        uint32_t t = g->timer.ms + delta_ms;
        uint32_t secs = t / 1000;
        g->timer.ms = t % 1000;
        if (secs > 0) {
            flags |= GAME_ADV_TIMER;
            if (secs >= g->timer.remaining_s) {
                g->timer.remaining_s = 0;
                g->timer.ms = 0;
                g->timer.state = GAME_TIMER_PAUSED;
                flags |= GAME_ADV_TIMER_END;
            } else {
                g->timer.remaining_s -= secs;
            }
        }
    }
    return flags;
}

void game_boot_fixup(game_t *g)
{
    if (g->timer.state == GAME_TIMER_RUNNING) {
        g->timer.state = GAME_TIMER_PAUSED;
    }
    if (g->timer.remaining_s == 0) {
        g->timer.remaining_s = g->timer.duration_s;
    }
    g->timer.ms = 0;
}

void game_validate(game_t *g)
{
    if (g->players != 1 && g->players != 2) {
        g->players = 1;
    }
    for (int p = 0; p < 2; p++) {
        g->life[p] = (int16_t)clamp_life(g->life[p]);
        g->start_life[p] = (int16_t)clamp_life(g->start_life[p]);
    }
    if (g->timer.state > GAME_TIMER_RUNNING) {
        g->timer.state = GAME_TIMER_OFF;
    }
    if (g->timer.duration_s > GAME_TIMER_MAX_S) {
        g->timer.duration_s = GAME_TIMER_MAX_S;
    }
    if (g->timer.remaining_s > g->timer.duration_s) {
        g->timer.remaining_s = g->timer.duration_s;
    }
    if (g->hist_count > GAME_HIST_MAX || g->hist_head >= GAME_HIST_MAX) {
        g->hist_count = 0;
        g->hist_head = 0;
    }
}

int game_hist_count(const game_t *g)
{
    return g->hist_count;
}

const game_hist_rec_t *game_hist_get(const game_t *g, int i)
{
    if (i < 0 || i >= g->hist_count) {
        return NULL;
    }
    return &g->hist[(g->hist_head + i) % GAME_HIST_MAX];
}

void game_hist_clear(game_t *g)
{
    g->hist_count = 0;
    g->hist_head = 0;
}

void game_hist_push(game_t *g, const game_hist_rec_t *r)
{
    if (g->hist_count == GAME_HIST_MAX) {   // full: drop the oldest (stock drops it by memmove)
        g->hist_head = (uint16_t)((g->hist_head + 1) % GAME_HIST_MAX);
        g->hist_count--;
    }
    g->hist[(g->hist_head + g->hist_count) % GAME_HIST_MAX] = *r;
    g->hist[(g->hist_head + g->hist_count) % GAME_HIST_MAX].cont = 0;   // Phase 5: a loaded record starts its own burst
    g->hist_count++;
}

// ---------- Phase 5: bursts, undo, the History rows ----------
void game_set_now_ms(game_t *g, uint32_t now_ms)
{
    g->now_ms = now_ms;
}

bool game_undo_available(const game_t *g)
{
    const game_hist_rec_t *r = game_hist_get(g, g->hist_count - 1);
    return r != NULL && r->life[0] == g->life[0] && r->life[1] == g->life[1];
}

// The burst that ends at record `end` (its newest): its first record's index.
static int burst_start(const game_t *g, int end)
{
    int i = end;
    while (i > 0 && game_hist_get(g, i)->cont) {
        i--;
    }
    return i;
}

int game_burst_newest(const game_t *g, int *player, int *sum)
{
    int end = g->hist_count - 1;
    if (end < 0) {
        return 0;
    }
    int first = burst_start(g, end), s = 0;
    for (int i = first; i <= end; i++) {
        s += game_hist_get(g, i)->delta;
    }
    *player = game_hist_get(g, end)->player;
    *sum = s;
    return end - first + 1;
}

bool game_undo(game_t *g)
{
    if (!game_undo_available(g)) {
        return false;
    }
    int first = burst_start(g, g->hist_count - 1);
    const game_hist_rec_t *r = game_hist_get(g, first);
    // Exact for the records game_change makes (deltas are recorded after clamping); clamped for a loaded record whose
    // delta does not fit its totals (a blob sealed with a good CRC; R2 finding 18).
    g->life[r->player] = (int16_t)clamp_life(r->life[r->player] - r->delta);
    g->hist_count = (uint16_t)first;                                // the burst leaves the ring's tail
    g->prev_valid = false;                                          // the next change starts a new burst
    return true;
}

int game_hist_rows(const game_t *g)
{
    int rows = 0;
    for (int end = g->hist_count - 1; end >= 0; end = burst_start(g, end) - 1) {
        rows++;
    }
    return rows;
}

bool game_hist_row(const game_t *g, int row, game_hist_row_t *out)
{
    if (row < 0) {
        return false;
    }
    for (int end = g->hist_count - 1, k = 0; end >= 0; k++) {
        int first = burst_start(g, end);
        if (k == row) {
            const game_hist_rec_t *last = game_hist_get(g, end);
            out->player = last->player;
            out->sum = 0;
            for (int i = first; i <= end; i++) {
                out->sum += game_hist_get(g, i)->delta;
            }
            out->life[0] = last->life[0];
            out->life[1] = last->life[1];
            out->ts_s = last->ts_s;
            out->records = end - first + 1;
            return true;
        }
        end = first - 1;
    }
    return false;
}

int game_format_delta(int delta, char *buf, size_t len)
{
    return snprintf(buf, len, delta > 0 ? "+%d" : "%d", delta);
}

int game_format_hms(uint32_t secs, char *buf, size_t len)
{
    unsigned h = (unsigned)(secs / 3600), m = (unsigned)(secs % 3600 / 60), s = (unsigned)(secs % 60);
    if (h > 0) {
        return snprintf(buf, len, "%u:%02u:%02u", h, m, s);
    }
    return snprintf(buf, len, "%u:%02u", m, s);
}
