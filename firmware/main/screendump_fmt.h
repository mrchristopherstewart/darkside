// Line framing for the dev-only serial screen dump (devcmd screendump; PLAN D8). Pure C, host-tested.
// Every line is "@SD <body> *<crc>\n", where <crc> is 8 lower-case hex digits of the CRC-32 (zlib/IEEE) of the
// bytes from "@SD" up to, not including, the space before '*'. Line types, in frame order:
//   @SD BEGIN <w> <h> RGB565BE                 one per frame
//   @SD S <n> <x1> <y1> <x2> <y2>              strip n starts; the draw_bitmap area, x2/y2 exclusive
//   @SD D <n> <off> <base64>                   bytes [off, off + len) of strip n, at most DEVCMD_SD_CHUNK bytes
//   @SD E <n> <len> <crc32>                    strip n ends: total bytes and the CRC-32 of all of them
//   @SD END <strips> <bytes>                   one per frame
// The strip bytes are exactly what was sent to the panel (RGB565 with LV_COLOR_16_SWAP: big-endian on the wire),
// the same layout capture_screen.tcl dumped. tools/puck.py verifies and writes them as NNNN_x1_y1_x2_y2.bin.
// Dev builds only: every symbol is prefixed devcmd_ (flash.ps1 refuses a release image that contains one).
#pragma once
#include <stddef.h>
#include <stdint.h>

#define DEVCMD_SD_CHUNK     480   // data bytes per D line (one 240 px row): 640 base64 characters
#define DEVCMD_SD_LINE_MAX  720   // longest line, NUL included

// CRC-32 (IEEE 802.3, reflected, as zlib.crc32): start with crc = 0 and chain calls.
uint32_t devcmd_sd_crc32(uint32_t crc, const uint8_t *p, size_t n);

// Standard base64 with '=' padding. Writes 4 * ceil(n / 3) characters and a NUL; returns the character count.
size_t devcmd_sd_b64(char *out, const uint8_t *in, size_t n);

// Each builder writes one sealed line (with "\n" and a NUL) into buf and returns its length without the NUL,
// or -1 if it doesn't fit in cap.
int devcmd_sd_begin(char *buf, size_t cap, int w, int h);
int devcmd_sd_strip(char *buf, size_t cap, int n, int x1, int y1, int x2, int y2);
int devcmd_sd_data(char *buf, size_t cap, int n, size_t off, const uint8_t *p, size_t len);
int devcmd_sd_strip_end(char *buf, size_t cap, int n, size_t len, uint32_t crc);
int devcmd_sd_end(char *buf, size_t cap, int strips, size_t bytes);

// One whole strip: the S line, D lines of at most DEVCMD_SD_CHUNK bytes in order, then the E line, each passed to
// emit as it is built in buf (cap >= DEVCMD_SD_LINE_MAX). The strip is (x2 - x1) * (y2 - y1) * 2 bytes at p.
// Returns that byte count, or -1 (after emitting nothing more) if a line didn't fit.
typedef void (*devcmd_sd_emit_fn)(const char *line, int len, void *ctx);
long devcmd_sd_dump_strip(char *buf, size_t cap, int n, int x1, int y1, int x2, int y2, const uint8_t *p,
                          devcmd_sd_emit_fn emit, void *ctx);
