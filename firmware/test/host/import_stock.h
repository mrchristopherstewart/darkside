// PC-side settings import (PLAN D3): map the stock firmware's game_state blob (72 B, NVS namespace game_data) to our
// settings_t and game_t. Host only; the firmware never parses the stock format (FIRMWARE-DESIGN "Persistence").
// Stock field offsets: docs/firmware-re-notes.md Q5 and tools/scripts/decode_game_state.py.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "game.h"
#include "settings.h"

#define IMPORT_STOCK_SIZE 72

typedef struct {
    bool checksum_ok;        // u32 at +0 == sum of bytes 4..71; false: everything is our defaults (D3)
    int stock_brightness;    // +64 as stored (linear %, the stock slider spans 10..50)
    int defaulted;           // fields that were out of range and took our default (D3)
    int clamped;             // fields that were clamped (D3: brightness below 20 becomes 20)
} import_report_t;

// Stock linear brightness % -> our perceived %. The stock duty was pct * 255 / 100 (8-bit, integer); ours is
// bl_gamma_duty(p) of 1023. The result is the p in 5..100 whose duty is nearest the stock duty (ties: the lower p),
// so the owner's screen keeps its light output. Below 20 is first raised to 20 (D3/D5); above 100 -> -1 (invalid).
int import_brightness_from_stock(int stock_pct);

// Map a stock game_state blob. Always fills *s and *g (defaults where the stock data is unusable).
// History is not imported (Phase 2b decision: the only stock records were two test taps, and the latest dump has
// none), so g has no history. Returns 0, or -1 if len != 72 (then s and g are our defaults).
int import_stock(const uint8_t *gs, size_t len, settings_t *s, game_t *g, import_report_t *rep);

// RGB565 as stock stored it (byte-swapped, LV_COLOR_16_SWAP) -> 0x00RRGGBB, as decode_game_state.py's rgb().
uint32_t import_color_from_stock(uint16_t stored);
