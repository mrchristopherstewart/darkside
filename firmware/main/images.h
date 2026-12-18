// The image backgrounds (PLAN D4, Phase 4): the `images` partition's slots (imgslot.h), read through a memory map
// of the partition (esp_partition_mmap, 34 of the C3's 128 MMU pages), so the counter blits a slot's pixels straight
// from flash into the draw buffer with no RAM copy. Written only through imgupload.c's state machine, and only inside
// the `images` partition (esp_partition_* on that partition alone).
// The UI, devcmd and web.c use this interface; the simulator has its own implementation (test/sim/sim_images.c).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "imgslot.h"

typedef enum { IMG_UNKNOWN, IMG_EMPTY, IMG_INVALID, IMG_VALID, IMG_BUSY } img_state_t;

typedef struct {
    img_state_t state;
    imgslot_err_t err;       // why it isn't valid (IMGSLOT_ERR_EMPTY for an erased header)
    imgslot_hdr_t hdr;       // when IMG_VALID
} img_info_t;

// Find the partition and check its place (0x1E0000, 0x220000 B, subtype 0x40). Map it on first use. Safe to call
// more than once. False: no image backgrounds this boot (the counter shows colours).
bool images_init(void);

// A slot's state, validating it on first use (header, then the pixels' CRC through the map; cached until the slot
// is written). Slot 0..IMGSLOT_COUNT-1.
img_state_t images_state(int slot);
bool images_info(int slot, img_info_t *out);

// A valid slot's pixels (115,200 B, RGB565 big-endian = lv_color_t with LV_COLOR_16_SWAP), or NULL.
const uint8_t *images_pixels(int slot);

// Bumped whenever a slot is written, renamed or deleted (the UI re-reads what it shows).
uint32_t images_generation(void);

// Writes (web.c, devcmd). The slot is IMG_BUSY (no pixels handed out) from begin to end. Begin is refused while a
// slot is busy or a Wi-Fi CHANNEL step is pending (Phase 4.4, wifi_step.h).
bool images_write_begin(int slot);
void images_write_end(int slot);
bool images_writing(void);   // Phase 4.4: a write is open on any slot
// The flash access for imgupload.c: partition-relative offsets into the `images` partition only.
const void *images_flash_ops(void);   // const imgup_flash_t *

// One JSON array of the slots for devcmd and web.c: [{"slot":1,"state":"valid","name":"..","band":[y0,y1],
// "band_rgb":"05070D","crc":"..."},...]. Returns the length written.
int images_json(char *buf, size_t len);

// A 60 x 60 RGB565 big-endian preview (4 x 4 box average) of a valid slot into out (7,200 B). False if not valid.
bool images_thumb(int slot, uint8_t *out, size_t len);
#define IMAGES_THUMB_W   60
#define IMAGES_THUMB_LEN (IMAGES_THUMB_W * IMAGES_THUMB_W * 2)
