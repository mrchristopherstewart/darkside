// Line framing for the dev-only serial screen dump. Pure C (no IDF includes), host-tested. See screendump_fmt.h.
#include "screendump_fmt.h"

#include <stdarg.h>
#include <stdio.h>

uint32_t devcmd_sd_crc32(uint32_t crc, const uint8_t *p, size_t n)
{
    crc = ~crc;
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int k = 0; k < 8; k++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

size_t devcmd_sd_b64(char *out, const uint8_t *in, size_t n)
{
    static const char devcmd_sd_alpha[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1 < n) {
            v |= (uint32_t)in[i + 1] << 8;
        }
        if (i + 2 < n) {
            v |= in[i + 2];
        }
        out[o++] = devcmd_sd_alpha[(v >> 18) & 63];
        out[o++] = devcmd_sd_alpha[(v >> 12) & 63];
        out[o++] = i + 1 < n ? devcmd_sd_alpha[(v >> 6) & 63] : '=';
        out[o++] = i + 2 < n ? devcmd_sd_alpha[v & 63] : '=';
    }
    out[o] = '\0';
    return o;
}

// Appends " *<crc>\n" to the len-character body in buf.
static int devcmd_sd_seal(char *buf, size_t cap, int len)
{
    if (len < 0 || (size_t)len + 12 > cap) {   // " *" + 8 hex + "\n" + NUL
        return -1;
    }
    uint32_t crc = devcmd_sd_crc32(0, (const uint8_t *)buf, (size_t)len);
    return len + snprintf(buf + len, cap - (size_t)len, " *%08lx\n", (unsigned long)crc);
}

static int devcmd_sd_line(char *buf, size_t cap, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static int devcmd_sd_line(char *buf, size_t cap, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int len = vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
    if (len < 0 || (size_t)len >= cap) {
        return -1;
    }
    return devcmd_sd_seal(buf, cap, len);
}

int devcmd_sd_begin(char *buf, size_t cap, int w, int h)
{
    return devcmd_sd_line(buf, cap, "@SD BEGIN %d %d RGB565BE", w, h);
}

int devcmd_sd_strip(char *buf, size_t cap, int n, int x1, int y1, int x2, int y2)
{
    return devcmd_sd_line(buf, cap, "@SD S %d %d %d %d %d", n, x1, y1, x2, y2);
}

int devcmd_sd_data(char *buf, size_t cap, int n, size_t off, const uint8_t *p, size_t len)
{
    if (len == 0 || len > DEVCMD_SD_CHUNK) {
        return -1;
    }
    int head = snprintf(buf, cap, "@SD D %d %lu ", n, (unsigned long)off);
    if (head < 0 || (size_t)head + 4 * ((len + 2) / 3) + 12 > cap) {   // base64, seal and NUL must fit
        return -1;
    }
    int b = (int)devcmd_sd_b64(buf + head, p, len);
    return devcmd_sd_seal(buf, cap, head + b);
}

int devcmd_sd_strip_end(char *buf, size_t cap, int n, size_t len, uint32_t crc)
{
    return devcmd_sd_line(buf, cap, "@SD E %d %lu %08lx", n, (unsigned long)len, (unsigned long)crc);
}

int devcmd_sd_end(char *buf, size_t cap, int strips, size_t bytes)
{
    return devcmd_sd_line(buf, cap, "@SD END %d %lu", strips, (unsigned long)bytes);
}

long devcmd_sd_dump_strip(char *buf, size_t cap, int n, int x1, int y1, int x2, int y2, const uint8_t *p,
                          devcmd_sd_emit_fn emit, void *ctx)
{
    if (x2 <= x1 || y2 <= y1) {
        return -1;
    }
    const size_t len = (size_t)(x2 - x1) * (size_t)(y2 - y1) * 2;
    int k = devcmd_sd_strip(buf, cap, n, x1, y1, x2, y2);
    if (k < 0) {
        return -1;
    }
    emit(buf, k, ctx);
    uint32_t crc = 0;
    for (size_t off = 0; off < len; off += DEVCMD_SD_CHUNK) {
        size_t m = len - off < DEVCMD_SD_CHUNK ? len - off : DEVCMD_SD_CHUNK;
        crc = devcmd_sd_crc32(crc, p + off, m);
        k = devcmd_sd_data(buf, cap, n, off, p + off, m);
        if (k < 0) {
            return -1;
        }
        emit(buf, k, ctx);
    }
    k = devcmd_sd_strip_end(buf, cap, n, len, crc);
    if (k < 0) {
        return -1;
    }
    emit(buf, k, ctx);
    return (long)len;
}
