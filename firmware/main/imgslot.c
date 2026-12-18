#include "imgslot.h"

#include <string.h>

static const uint8_t MAGIC[4] = { 'L', 'P', 'I', 'M' };

const char *imgslot_err_name(imgslot_err_t e)
{
    switch (e) {
    case IMGSLOT_OK:          return "ok";
    case IMGSLOT_ERR_LEN:     return "length";
    case IMGSLOT_ERR_EMPTY:   return "empty";
    case IMGSLOT_ERR_MAGIC:   return "magic";
    case IMGSLOT_ERR_VERSION: return "version";
    case IMGSLOT_ERR_FORMAT:  return "format";
    case IMGSLOT_ERR_BAND:    return "band";
    case IMGSLOT_ERR_NAME:    return "name";
    case IMGSLOT_ERR_HDR_CRC: return "header crc";
    case IMGSLOT_ERR_PIX_CRC: return "pixel crc";
    default:                  return "?";
    }
}

// The reflected IEEE polynomial, one table lookup per byte (the pixel CRC runs over 115,200 B at boot or on first use).
// The table is built on the first call; on the device that is images_init() at boot, before any other task can call
// it (Dwight's gate, finding 18: no build race between the UI and the HTTP task).
static uint32_t s_tab[256];
static bool s_tab_ok;

uint32_t imgslot_crc32(uint32_t crc, const uint8_t *p, size_t n)
{
    if (!s_tab_ok) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) {
                c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
            }
            s_tab[i] = c;
        }
        s_tab_ok = true;   // a race here only computes the same table twice
    }
    crc = ~crc;
    while (n--) {
        crc = s_tab[(crc ^ *p++) & 0xFFu] ^ (crc >> 8);
    }
    return ~crc;
}

uint32_t imgslot_offset(int i)
{
    return IMGSLOT_FIRST + (uint32_t)i * IMGSLOT_STRIDE;
}

bool imgslot_range_ok(int i, uint32_t off, uint32_t len)
{
    if (i < 0 || i >= IMGSLOT_COUNT || len == 0) {
        return false;
    }
    uint32_t s = imgslot_offset(i);
    // no overflow: off and len are compared against bounds below 2^22 before any addition
    return off >= s && off < s + IMGSLOT_STRIDE && len <= IMGSLOT_STRIDE && off - s <= IMGSLOT_STRIDE - len &&
           s + IMGSLOT_STRIDE <= IMGSLOT_PART_SIZE;
}

int imgslot_parse_number(const char *s)
{
    if (s == NULL || s[0] < '1' || s[0] > '9') {
        return -1;
    }
    int v = s[0] - '0';
    if (s[1] != '\0') {
        if (s[1] < '0' || s[1] > '9' || s[2] != '\0') {
            return -1;
        }
        v = v * 10 + (s[1] - '0');
    }
    return v >= 1 && v <= IMGSLOT_COUNT ? v - 1 : -1;
}

bool imgslot_name_ok(const char *name, size_t len)
{
    if (name == NULL || len >= IMGSLOT_NAME_LEN) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20 || c > 0x7E || c == '"' || c == '\\' || c == '<' || c == '>' || c == '&') {
            return false;
        }
    }
    return true;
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

static size_t blen(const char *s, size_t cap)   // strnlen, which -std=c11 doesn't declare
{
    size_t n = 0;
    while (n < cap && s[n]) {
        n++;
    }
    return n;
}

static bool band_ok(uint16_t y0, uint16_t y1)
{
    return (y0 == IMGSLOT_NO_BAND && y1 == IMGSLOT_NO_BAND) || (y0 <= y1 && y1 < IMGSLOT_H);
}

bool imgslot_encode(const imgslot_hdr_t *h, uint8_t buf[IMGSLOT_HDR_LEN])
{
    size_t nlen = blen(h->name, IMGSLOT_NAME_LEN);
    if (!band_ok(h->band_y0, h->band_y1) || h->band_rgb > 0xFFFFFFu || (h->flags & ~IMGSLOT_FLAG_SHADOW) ||
            !imgslot_name_ok(h->name, nlen)) {
        return false;
    }
    memset(buf, 0, IMGSLOT_HDR_LEN);
    memcpy(buf, MAGIC, 4);
    buf[4] = IMGSLOT_VERSION;
    buf[5] = IMGSLOT_FORMAT_RGB565BE;
    put16(buf + 6, IMGSLOT_W);
    put16(buf + 8, IMGSLOT_H);
    put16(buf + 10, h->band_y0);
    put16(buf + 12, h->band_y1);
    put16(buf + 14, h->flags);
    put32(buf + 16, h->band_rgb);
    put32(buf + 20, IMGSLOT_PIX_LEN);
    put32(buf + 24, h->pixel_crc);
    memcpy(buf + 28, h->name, nlen);
    put32(buf + 60, imgslot_crc32(0, buf, 60));
    return true;
}

imgslot_err_t imgslot_decode(const uint8_t *buf, size_t len, imgslot_hdr_t *out)
{
    if (buf == NULL || len != IMGSLOT_HDR_LEN) {
        return IMGSLOT_ERR_LEN;
    }
    bool erased = true;
    for (size_t i = 0; i < IMGSLOT_HDR_LEN && erased; i++) {
        erased = buf[i] == 0xFF;
    }
    if (erased) {
        return IMGSLOT_ERR_EMPTY;
    }
    if (memcmp(buf, MAGIC, 4) != 0) {
        return IMGSLOT_ERR_MAGIC;
    }
    if (buf[4] != IMGSLOT_VERSION) {
        return IMGSLOT_ERR_VERSION;
    }
    if (get32(buf + 60) != imgslot_crc32(0, buf, 60)) {
        return IMGSLOT_ERR_HDR_CRC;
    }
    bool zero = true;
    for (int i = 52; i < 60; i++) {
        zero = zero && buf[i] == 0;
    }
    if (buf[5] != IMGSLOT_FORMAT_RGB565BE || get16(buf + 6) != IMGSLOT_W || get16(buf + 8) != IMGSLOT_H ||
            (get16(buf + 14) & ~IMGSLOT_FLAG_SHADOW) || get32(buf + 20) != IMGSLOT_PIX_LEN || !zero) {
        return IMGSLOT_ERR_FORMAT;
    }
    uint16_t y0 = get16(buf + 10), y1 = get16(buf + 12);
    uint32_t rgb = get32(buf + 16);
    if (!band_ok(y0, y1) || rgb > 0xFFFFFFu) {
        return IMGSLOT_ERR_BAND;
    }
    const char *nm = (const char *)buf + 28;
    size_t nlen = blen(nm, IMGSLOT_NAME_LEN);
    if (!imgslot_name_ok(nm, nlen)) {
        return IMGSLOT_ERR_NAME;   // also 24 characters with no NUL
    }
    for (size_t i = nlen; i < IMGSLOT_NAME_LEN; i++) {
        if (nm[i] != 0) {
            return IMGSLOT_ERR_NAME;
        }
    }
    out->band_y0 = y0;
    out->band_y1 = y1;
    out->band_rgb = rgb;
    out->flags = get16(buf + 14);
    out->pixel_crc = get32(buf + 24);
    memset(out->name, 0, sizeof(out->name));
    memcpy(out->name, nm, nlen);
    return IMGSLOT_OK;
}

imgslot_err_t imgslot_check_pixels(const imgslot_hdr_t *h, const uint8_t *pix, size_t len)
{
    if (pix == NULL || len != IMGSLOT_PIX_LEN) {
        return IMGSLOT_ERR_LEN;
    }
    return imgslot_crc32(0, pix, len) == h->pixel_crc ? IMGSLOT_OK : IMGSLOT_ERR_PIX_CRC;
}

void imgslot_thumb(const uint8_t *pix, uint8_t *out)
{
    for (int ty = 0; ty < IMGSLOT_THUMB_W; ty++) {
        for (int tx = 0; tx < IMGSLOT_THUMB_W; tx++) {
            unsigned r = 0, g = 0, b = 0;
            for (int y = ty * 4; y < ty * 4 + 4; y++) {
                const uint8_t *row = pix + ((size_t)y * IMGSLOT_W + (size_t)tx * 4) * 2;
                for (int x = 0; x < 4; x++) {
                    unsigned v = (unsigned)(row[2 * x] << 8 | row[2 * x + 1]);
                    r += v >> 11;
                    g += (v >> 5) & 0x3F;
                    b += v & 0x1F;
                }
            }
            unsigned v = ((r + 8) / 16) << 11 | ((g + 8) / 16) << 5 | ((b + 8) / 16);
            out[(ty * IMGSLOT_THUMB_W + tx) * 2] = (uint8_t)(v >> 8);
            out[(ty * IMGSLOT_THUMB_W + tx) * 2 + 1] = (uint8_t)v;
        }
    }
}
