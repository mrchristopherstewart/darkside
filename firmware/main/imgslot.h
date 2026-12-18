// The image slots in the `images` partition (PLAN D3/D4, docs/PHASE4-BUILD.md "Slot format"). PURE C (no IDF),
// host-tested: the firmware, the phone page (web/upload.html), tools/make_slot_image.py and the host tests all use
// this one layout.
//
// Partition (0x1E0000, 0x220000 B, data subtype 0x40):
//   0x000000 .. 0x000FFF   reserved index sector (D3's "4 KB index"; never written by Phase 4)
//   0x001000 + i * 0x1E000 slot i (i = 0..17), 30 sectors (0x1E000 = 122,880 B) each:
//       + 0x00000           header sector: the 64 B header, the rest 0xFF
//       + 0x01000           pixels: 240 x 240 RGB565, big-endian (high byte first: LV_COLOR_16_SWAP order, the
//                           bytes the panel gets), row by row, 115,200 B; the rest of the last sector 0xFF
//   0x21D000 .. 0x21FFFF   unused (12 KB)
// The header sector is separate so a rename or a delete erases and rewrites 4 KB without touching the pixels.
//
// Header (64 B, little-endian):
//    0 magic "LPIM"        4 version 1            5 format 1 (RGB565 BE)   6 width 240 (u16)   8 height 240 (u16)
//   10 band_y0 (u16)      12 band_y1 (u16): the baked readability band's rows, y0 <= y1 <= 239, or both 0xFFFF
//   14 flags (u16): bit 0 = draw the life number with a drop shadow (IMGSLOT_FLAG_SHADOW); the other bits 0
//                         16 band_rgb (u32, 0x00RRGGBB): the band's colour; the digits' auto-contrast uses it
//   20 pixel_len (u32) = 115,200                   24 pixel_crc (u32): CRC-32 (zlib) of the 115,200 pixel bytes
//   28 name[24]: printable ASCII 0x20..0x7E without " \ < > &, at most 23 bytes, NUL-padded (all bytes after the
//      first NUL are 0)
//   52 reserved[8] = 0    60 header_crc (u32): CRC-32 of bytes 0..59
//
// Upload body (PUT /api/slot, web.c) and tools/make_slot_image.py's .lpim file: the 64 B header, then the 115,200
// pixel bytes (115,264 B). The flash image for tools\flash.ps1 -Kind data (.bin) is the 0x1E000 B slot as laid out
// above, written at IMGSLOT_PART_OFFSET + imgslot_offset(i).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define IMGSLOT_PART_OFFSET   0x1E0000u   // the images partition (partitions.csv; PLAN D3)
#define IMGSLOT_PART_SIZE     0x220000u
#define IMGSLOT_COUNT         18
#define IMGSLOT_FIRST         0x1000u     // after the reserved index sector
#define IMGSLOT_STRIDE        0x1E000u    // 30 sectors per slot
#define IMGSLOT_SECTOR        0x1000u
#define IMGSLOT_PIX_OFFSET    0x1000u     // pixels start in the slot's second sector
#define IMGSLOT_W             240
#define IMGSLOT_H             240
#define IMGSLOT_PIX_LEN       (IMGSLOT_W * IMGSLOT_H * 2)   // 115,200
#define IMGSLOT_HDR_LEN       64
#define IMGSLOT_UPLOAD_LEN    (IMGSLOT_HDR_LEN + IMGSLOT_PIX_LEN)   // 115,264
#define IMGSLOT_NAME_LEN      24          // bytes in the header; at most 23 characters
#define IMGSLOT_VERSION       1
#define IMGSLOT_FORMAT_RGB565BE 1
#define IMGSLOT_NO_BAND       0xFFFFu
// The default band (the phone page's): every class's worst-case ink rows in 1P and 2P (UX-SPEC 5.2: 27..212) +- 3.
#define IMGSLOT_BAND_Y0       24
#define IMGSLOT_BAND_Y1       215
#define IMGSLOT_FLAG_SHADOW   0x0001u   // the owner's idea (Phase 4 rulings): a shadow under the number, no band needed

typedef struct {
    uint16_t band_y0, band_y1;   // IMGSLOT_NO_BAND for both: no band
    uint16_t flags;              // IMGSLOT_FLAG_*
    uint32_t band_rgb;           // 0x00RRGGBB
    uint32_t pixel_crc;
    char name[IMGSLOT_NAME_LEN]; // NUL-terminated (at most 23 characters)
} imgslot_hdr_t;

typedef enum {
    IMGSLOT_OK = 0,
    IMGSLOT_ERR_LEN,        // not 64 bytes (or a NULL buffer)
    IMGSLOT_ERR_EMPTY,      // erased flash (all 0xFF): no image
    IMGSLOT_ERR_MAGIC,
    IMGSLOT_ERR_VERSION,
    IMGSLOT_ERR_FORMAT,     // format, size, pixel_len, unknown flags or reserved bytes
    IMGSLOT_ERR_BAND,
    IMGSLOT_ERR_NAME,
    IMGSLOT_ERR_HDR_CRC,
    IMGSLOT_ERR_PIX_CRC,    // imgslot_check_pixels only
} imgslot_err_t;

const char *imgslot_err_name(imgslot_err_t e);

uint32_t imgslot_crc32(uint32_t crc, const uint8_t *p, size_t n);   // zlib.crc32 compatible (start with 0); table

// Slot i's offset inside the partition (i = 0..IMGSLOT_COUNT-1), and whether [off, off + len) lies wholly inside
// slot i (the only flash range anything may touch for that slot).
uint32_t imgslot_offset(int i);
bool imgslot_range_ok(int i, uint32_t off, uint32_t len);

// A slot number as the phone page and devcmd write it ("1".."18": one or two digits, no sign, no leading zero,
// nothing else), as a slot index 0..17; -1 for anything else (NULL included).
int imgslot_parse_number(const char *s);

// A name the header may carry (see above); len counts the characters (no NUL).
bool imgslot_name_ok(const char *name, size_t len);

// Encode a header (64 B) from h; name is copied up to its NUL. Returns false (buf untouched) if h is invalid.
bool imgslot_encode(const imgslot_hdr_t *h, uint8_t buf[IMGSLOT_HDR_LEN]);
// Decode and validate a header; *out is filled only on IMGSLOT_OK.
imgslot_err_t imgslot_decode(const uint8_t *buf, size_t len, imgslot_hdr_t *out);
// The pixels' CRC against a decoded header.
imgslot_err_t imgslot_check_pixels(const imgslot_hdr_t *h, const uint8_t *pix, size_t len);

// A 60 x 60 preview: each output pixel is the rounded mean of a 4 x 4 block of the slot's pixels, per channel in
// RGB565 units. pix: IMGSLOT_PIX_LEN bytes; out: 7,200 bytes, RGB565 big-endian like the slot.
#define IMGSLOT_THUMB_W 60
void imgslot_thumb(const uint8_t *pix, uint8_t *out);
