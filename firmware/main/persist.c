#include "persist.h"

#include <stdbool.h>
#include <string.h>

#define MAGIC_SETTINGS 'S'
#define MAGIC_GAME     'G'
#define MAGIC_HIST     'H'
#define MAGIC_QOL      'Q'
#define HDR 4
#define TAIL 4

const char *persist_err_name(persist_err_t e)
{
    switch (e) {
    case PERSIST_OK:
        return "ok";
    case PERSIST_ERR_SIZE:
        return "size";
    case PERSIST_ERR_MAGIC:
        return "magic";
    case PERSIST_ERR_VERSION:
        return "version";
    case PERSIST_ERR_CRC:
        return "crc";
    default:
        return "format";
    }
}

uint32_t persist_crc32(uint32_t crc, const uint8_t *p, size_t n)
{
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, (uint16_t)v);
    put16(p + 2, (uint16_t)(v >> 16));
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)get16(p) | ((uint32_t)get16(p + 2) << 16);
}

// Header and CRC around a payload already written at buf + HDR. Returns the blob size. Always inlined, as GCC chose
// to in Phase 3 (the settings v2 call would otherwise make it a call, changing the game and history encoders' code).
static inline __attribute__((always_inline)) size_t seal(uint8_t *buf, uint8_t magic, uint8_t version, size_t payload)
{
    buf[0] = magic;
    buf[1] = version;
    put16(buf + 2, (uint16_t)payload);
    put32(buf + HDR + payload, persist_crc32(0, buf, HDR + payload));
    return HDR + payload + TAIL;
}

// Checks the envelope. On success *payload points at the payload and *plen is its length.
static persist_err_t open_blob(const uint8_t *buf, size_t len, uint8_t magic, uint8_t version,
                               const uint8_t **payload, size_t *plen)
{
    if (buf == NULL || len < HDR + TAIL || get16(buf + 2) != len - HDR - TAIL) {
        return PERSIST_ERR_SIZE;
    }
    if (buf[0] != magic) {
        return PERSIST_ERR_MAGIC;
    }
    if (buf[1] != version) {
        return PERSIST_ERR_VERSION;
    }
    if (get32(buf + len - TAIL) != persist_crc32(0, buf, len - TAIL)) {
        return PERSIST_ERR_CRC;
    }
    *payload = buf + HDR;
    *plen = len - HDR - TAIL;
    return PERSIST_OK;
}

// The settings blob's envelope: version 1 or 2 (Phase 4). A copy of open_blob with a version range, kept apart so
// the game and history decoders stay the Phase 3 machine code.
static persist_err_t open_settings(const uint8_t *buf, size_t len, const uint8_t **payload, size_t *plen)
{
    if (buf == NULL || len < HDR + TAIL || get16(buf + 2) != len - HDR - TAIL) {
        return PERSIST_ERR_SIZE;
    }
    if (buf[0] != MAGIC_SETTINGS) {
        return PERSIST_ERR_MAGIC;
    }
    if (buf[1] != PERSIST_SETTINGS_VERSION && buf[1] != 2) {
        return PERSIST_ERR_VERSION;
    }
    if (get32(buf + len - TAIL) != persist_crc32(0, buf, len - TAIL)) {
        return PERSIST_ERR_CRC;
    }
    *payload = buf + HDR;
    *plen = len - HDR - TAIL;
    return PERSIST_OK;
}

size_t persist_encode_settings(const settings_t *s, uint8_t *buf, size_t cap)
{
    bool v2 = s->image[0] != 0 || s->image[1] != 0;   // v1 while no image is chosen (persist.h)
    if (cap < (v2 ? PERSIST_SETTINGS_MAX_SIZE : PERSIST_SETTINGS_SIZE)) {
        return 0;
    }
    uint8_t *p = buf + HDR;
    p[0] = s->brightness;
    p[1] = s->show_battery ? 1 : 0;
    p[2] = s->autooff_enabled ? 1 : 0;
    p[3] = s->autooff_min;
    put32(p + 4, s->color[0]);
    put32(p + 8, s->color[1]);
    if (v2) {
        p[12] = s->image[0];
        p[13] = s->image[1];
    }
    return seal(buf, MAGIC_SETTINGS, v2 ? 2 : PERSIST_SETTINGS_VERSION, v2 ? 14 : 12);
}

persist_err_t persist_decode_settings(const uint8_t *buf, size_t len, settings_t *out)
{
    const uint8_t *p;
    size_t n;
    persist_err_t e = open_settings(buf, len, &p, &n);
    if (e != PERSIST_OK) {
        return e;
    }
    if (n != (buf[1] == 2 ? 14u : 12u)) {
        return PERSIST_ERR_FORMAT;
    }
    out->brightness = p[0];
    out->show_battery = p[1] != 0;
    out->autooff_enabled = p[2] != 0;
    out->autooff_min = p[3];
    out->color[0] = get32(p + 4);
    out->color[1] = get32(p + 8);
    out->image[0] = n == 14 ? p[12] : 0;
    out->image[1] = n == 14 ? p[13] : 0;
    settings_validate(out);
    return PERSIST_OK;
}

size_t persist_encode_game(const game_t *g, uint8_t *buf, size_t cap)
{
    if (cap < PERSIST_GAME_SIZE) {
        return 0;
    }
    uint8_t *p = buf + HDR;
    p[0] = g->players;
    p[1] = g->timer.state;
    put16(p + 2, (uint16_t)g->life[0]);
    put16(p + 4, (uint16_t)g->life[1]);
    put16(p + 6, (uint16_t)g->start_life[0]);
    put16(p + 8, (uint16_t)g->start_life[1]);
    put32(p + 10, g->timer.duration_s);
    put32(p + 14, g->timer.remaining_s);
    put32(p + 18, g->clock_s);
    return seal(buf, MAGIC_GAME, PERSIST_GAME_VERSION, 22);
}

persist_err_t persist_decode_game(const uint8_t *buf, size_t len, game_t *out)
{
    const uint8_t *p;
    size_t n;
    persist_err_t e = open_blob(buf, len, MAGIC_GAME, PERSIST_GAME_VERSION, &p, &n);
    if (e != PERSIST_OK) {
        return e;
    }
    if (n != 22) {
        return PERSIST_ERR_FORMAT;
    }
    out->players = p[0];
    out->timer.state = p[1];
    out->life[0] = (int16_t)get16(p + 2);
    out->life[1] = (int16_t)get16(p + 4);
    out->start_life[0] = (int16_t)get16(p + 6);
    out->start_life[1] = (int16_t)get16(p + 8);
    out->timer.duration_s = get32(p + 10);
    out->timer.remaining_s = get32(p + 14);
    out->timer.ms = 0;
    out->clock_s = get32(p + 18);
    out->clock_ms = 0;
    game_validate(out);
    return PERSIST_OK;
}

size_t persist_encode_hist(const game_t *g, uint8_t *buf, size_t cap)
{
    int n = game_hist_count(g);
    size_t payload = 2 + 12 * (size_t)n;
    if (cap < HDR + payload + TAIL) {
        return 0;
    }
    uint8_t *p = buf + HDR;
    put16(p, (uint16_t)n);
    p += 2;
    for (int i = 0; i < n; i++, p += 12) {
        const game_hist_rec_t *r = game_hist_get(g, i);
        put32(p, r->ts_s);
        put16(p + 4, (uint16_t)r->delta);
        p[6] = r->player;
        p[7] = 0;
        put16(p + 8, (uint16_t)r->life[0]);
        put16(p + 10, (uint16_t)r->life[1]);
    }
    return seal(buf, MAGIC_HIST, PERSIST_HIST_VERSION, payload);
}

static int16_t clamp16(int v)
{
    return (int16_t)(v < GAME_LIFE_MIN ? GAME_LIFE_MIN : v > GAME_LIFE_MAX ? GAME_LIFE_MAX : v);
}

persist_err_t persist_decode_hist(const uint8_t *buf, size_t len, game_t *out)
{
    const uint8_t *p;
    size_t n;
    persist_err_t e = open_blob(buf, len, MAGIC_HIST, PERSIST_HIST_VERSION, &p, &n);
    if (e != PERSIST_OK) {
        return e;
    }
    if (n < 2) {
        return PERSIST_ERR_FORMAT;
    }
    unsigned count = get16(p);
    if (count > GAME_HIST_MAX || n != 2 + 12 * (size_t)count) {
        return PERSIST_ERR_FORMAT;
    }
    game_hist_clear(out);
    p += 2;
    for (unsigned i = 0; i < count; i++, p += 12) {
        game_hist_rec_t r;
        r.ts_s = get32(p);
        r.delta = (int16_t)get16(p + 4);
        r.player = p[6] ? 1 : 0;
        r.life[0] = clamp16((int16_t)get16(p + 8));
        r.life[1] = clamp16((int16_t)get16(p + 10));
        game_hist_push(out, &r);
    }
    return PERSIST_OK;
}

size_t persist_encode_qol(const settings_t *s, uint8_t *buf, size_t cap)
{
    if (cap < PERSIST_QOL_SIZE) {
        return 0;
    }
    buf[HDR] = (s->battery_pct ? PERSIST_QOL_BATTERY_PCT : 0) | (s->autodim ? 0 : PERSIST_QOL_AUTODIM_OFF);
    return seal(buf, MAGIC_QOL, PERSIST_QOL_VERSION, 1);
}

persist_err_t persist_decode_qol(const uint8_t *buf, size_t len, settings_t *out)
{
    const uint8_t *p;
    size_t n;
    persist_err_t e = open_blob(buf, len, MAGIC_QOL, PERSIST_QOL_VERSION, &p, &n);
    if (e != PERSIST_OK) {
        return e;
    }
    if (n != 1) {
        return PERSIST_ERR_FORMAT;
    }
    out->battery_pct = (p[0] & PERSIST_QOL_BATTERY_PCT) != 0;
    out->autodim = (p[0] & PERSIST_QOL_AUTODIM_OFF) == 0;
    return PERSIST_OK;
}
