// The NVS blob formats (namespace "puck"; keys "settings", "game", "hist"). PURE C, host-tested; the same code
// decodes the PC-built settings import image (tools/make_nvs_import.py, through host_tests.exe --blob-decode).
//
// Every blob: magic (u8), version (u8), payload length (u16 LE), payload, CRC-32 (u32 LE, zlib/IEEE) of everything
// before it. All integers little-endian, written field by field (no struct memcpy). A blob with the wrong magic,
// version, length or CRC is rejected as a whole, and the caller falls back to that blob's defaults.
//   "settings" v1, magic 'S', payload 12 B: brightness u8, show_battery u8, autooff_enabled u8, autooff_min u8,
//              color P1 u32 (0x00RRGGBB), color P2 u32.                                      Blob: 20 B.
//              v2 (Phase 4), payload 14 B: v1's 12 B, then image P1 u8, image P2 u8 (0 = the colour,
//              1..18 = an image slot + 1).                                                   Blob: 22 B.
//              Written as v1, byte for byte as before, while both images are 0, so an install keeps the stored
//              blob and a rollback to a v1-only firmware loses nothing; v2 only while an image is chosen. Both
//              versions are read (v1: images 0).
//   "game"     v1, magic 'G', payload 22 B: players u8, timer_state u8, life P1 i16, life P2 i16, start P1 i16,
//              start P2 i16, timer duration_s u32, timer remaining_s u32, clock_s u32.        Blob: 30 B.
//   "hist"     v1, magic 'H', payload 2 + 12 n B: count u16, then n records oldest first: ts_s u32, delta i16,
//              player u8, 0 u8, life P1 i16, life P2 i16 (n <= 250).                          Blob: 10..3010 B.
//   "qol"      v1, magic 'Q', payload 1 B: flags u8, bit 0 = the battery as % (Phase 5.3), bit 1 = auto-dim off
//              (Phase 5.4); the other bits are ignored on read and written as 0.              Blob: 9 B.
//              A new key, not settings v3: older firmware ignores it and keeps its settings. Nothing writes it while
//              the flags are 0 and the key is missing (store.c).
// A field out of range after a good CRC is clamped (settings_validate / game_validate), never wiped.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "game.h"
#include "settings.h"

#define PERSIST_SETTINGS_VERSION 1      // and 2 (see above)
#define PERSIST_GAME_VERSION     1
#define PERSIST_HIST_VERSION     1
#define PERSIST_QOL_VERSION      1
#define PERSIST_SETTINGS_SIZE    20      // the v1 settings blob
#define PERSIST_SETTINGS_MAX_SIZE 22     // the largest settings blob (v2): store.c's buffers
#define PERSIST_GAME_SIZE        30
#define PERSIST_HIST_MAX_SIZE    (4 + 2 + 12 * GAME_HIST_MAX + 4)
#define PERSIST_QOL_SIZE         9
#define PERSIST_QOL_BATTERY_PCT  0x01u
#define PERSIST_QOL_AUTODIM_OFF  0x02u

typedef enum {
    PERSIST_OK = 0,
    PERSIST_ERR_SIZE,      // shorter than a header + CRC, or the length field disagrees with the blob size
    PERSIST_ERR_MAGIC,
    PERSIST_ERR_VERSION,   // a different version: defaults (no migration in Phase 2)
    PERSIST_ERR_CRC,
    PERSIST_ERR_FORMAT,    // the payload length doesn't fit this version
} persist_err_t;

const char *persist_err_name(persist_err_t e);

uint32_t persist_crc32(uint32_t crc, const uint8_t *p, size_t n);   // zlib.crc32 compatible; start with 0

// Encoders return the blob size written into buf (cap must be at least the size), or 0 if it doesn't fit.
size_t persist_encode_settings(const settings_t *s, uint8_t *buf, size_t cap);
size_t persist_encode_game(const game_t *g, uint8_t *buf, size_t cap);   // the game fields, not the history
size_t persist_encode_hist(const game_t *g, uint8_t *buf, size_t cap);
size_t persist_encode_qol(const settings_t *s, uint8_t *buf, size_t cap);   // settings_t's qol fields only

// Decoders fill *out only on PERSIST_OK (then validated). decode_game keeps out's history; decode_hist replaces it.
persist_err_t persist_decode_settings(const uint8_t *buf, size_t len, settings_t *out);
persist_err_t persist_decode_game(const uint8_t *buf, size_t len, game_t *out);
persist_err_t persist_decode_hist(const uint8_t *buf, size_t len, game_t *out);
persist_err_t persist_decode_qol(const uint8_t *buf, size_t len, settings_t *out);
