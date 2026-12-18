// The image slots on the device (images.h). The partition is mapped once (data bus, read-only); the IDF's flash
// driver invalidates the cache lines of any mapped page it erases or writes (spi_flash_check_and_flush_cache,
// memspi_host_driver.c), so the map always shows what the flash holds. Writes go through esp_partition_* on the
// `images` partition only, and imgupload.c checks every range against the slot first.
#include "images.h"

#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "imgupload.h"
#include "wifi_step.h"

static const char *TAG = "images";

#define IMAGES_SUBTYPE 0x40

static const esp_partition_t *s_part;
static const uint8_t *s_map;
static esp_partition_mmap_handle_t s_map_handle;
static bool s_tried;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static img_info_t s_info[IMGSLOT_COUNT];      // state IMG_UNKNOWN (0) until first use
static uint32_t s_slot_gen[IMGSLOT_COUNT];
static volatile uint32_t s_gen;

bool images_init(void)
{
    imgslot_crc32(0, NULL, 0);   // builds the CRC table now, at boot (ui_start), single-threaded
    portENTER_CRITICAL(&s_lock);
    bool tried = s_tried;
    s_tried = true;
    portEXIT_CRITICAL(&s_lock);
    if (tried) {
        return s_map != NULL;
    }
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, IMAGES_SUBTYPE, "images");
    if (p == NULL || p->address != IMGSLOT_PART_OFFSET || p->size != IMGSLOT_PART_SIZE) {
        ESP_LOGE(TAG, "no images partition at 0x%lX/0x%lX (found %s)", (unsigned long)IMGSLOT_PART_OFFSET,
                 (unsigned long)IMGSLOT_PART_SIZE, p ? "another place" : "none");
        return false;
    }
    const void *ptr = NULL;
    esp_err_t err = esp_partition_mmap(p, 0, p->size, ESP_PARTITION_MMAP_DATA, &ptr, &s_map_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "mmap: %s", esp_err_to_name(err));
        return false;
    }
    s_part = p;
    s_map = ptr;
    ESP_LOGI(TAG, "images partition 0x%lX, 0x%lX B, mapped at %p", (unsigned long)p->address, (unsigned long)p->size,
             ptr);
    return true;
}

static void validate(int slot, img_info_t *inf)
{
    memset(inf, 0, sizeof(*inf));
    const uint8_t *base = s_map + imgslot_offset(slot);
    inf->err = imgslot_decode(base, IMGSLOT_HDR_LEN, &inf->hdr);
    if (inf->err == IMGSLOT_OK) {
        inf->err = imgslot_check_pixels(&inf->hdr, base + IMGSLOT_PIX_OFFSET, IMGSLOT_PIX_LEN);
    }
    inf->state = inf->err == IMGSLOT_OK ? IMG_VALID : inf->err == IMGSLOT_ERR_EMPTY ? IMG_EMPTY : IMG_INVALID;
}

static img_state_t get(int slot, img_info_t *out)
{
    if (slot < 0 || slot >= IMGSLOT_COUNT || !images_init()) {
        if (out) {
            memset(out, 0, sizeof(*out));
            out->state = IMG_INVALID;
        }
        return IMG_INVALID;
    }
    portENTER_CRITICAL(&s_lock);
    img_info_t cur = s_info[slot];
    uint32_t g = s_slot_gen[slot];
    portEXIT_CRITICAL(&s_lock);
    if (cur.state == IMG_UNKNOWN) {
        img_info_t inf;
        validate(slot, &inf);   // outside the lock: a header and a 115,200 B CRC through the map
        portENTER_CRITICAL(&s_lock);
        if (s_slot_gen[slot] == g && s_info[slot].state == IMG_UNKNOWN) {
            s_info[slot] = inf;   // unless a write started meanwhile
        }
        cur = s_info[slot];
        portEXIT_CRITICAL(&s_lock);
        if (cur.state == IMG_UNKNOWN) {
            cur.state = IMG_BUSY;   // written meanwhile: not usable now
        }
    }
    if (out) {
        *out = cur;
    }
    return cur.state;
}

img_state_t images_state(int slot)
{
    return get(slot, NULL);
}

bool images_info(int slot, img_info_t *out)
{
    return get(slot, out) == IMG_VALID;
}

const uint8_t *images_pixels(int slot)
{
    return get(slot, NULL) == IMG_VALID ? s_map + imgslot_offset(slot) + IMGSLOT_PIX_OFFSET : NULL;
}

uint32_t images_generation(void)
{
    return s_gen;
}

bool images_write_begin(int slot)
{
    if (slot < 0 || slot >= IMGSLOT_COUNT || !images_init()) {
        return false;
    }
    portENTER_CRITICAL(&s_lock);
    // Phase 4.4 (wifi_step.h, E3): no write starts while a CHANNEL step is pending (it would stop the AP mid-write)
    bool busy = s_info[slot].state == IMG_BUSY || wifi_step_pending();
    if (!busy) {
        s_info[slot].state = IMG_BUSY;
        s_slot_gen[slot]++;
        s_gen++;
    }
    portEXIT_CRITICAL(&s_lock);
    return !busy;
}

bool images_writing(void)
{
    bool any = false;
    portENTER_CRITICAL(&s_lock);
    for (int i = 0; i < IMGSLOT_COUNT; i++) {
        any = any || s_info[i].state == IMG_BUSY;
    }
    portEXIT_CRITICAL(&s_lock);
    return any;
}

void images_write_end(int slot)
{
    if (slot < 0 || slot >= IMGSLOT_COUNT) {
        return;
    }
    portENTER_CRITICAL(&s_lock);
    memset(&s_info[slot], 0, sizeof(s_info[slot]));   // IMG_UNKNOWN: validated again on next use
    s_slot_gen[slot]++;
    s_gen++;
    portEXIT_CRITICAL(&s_lock);
}

// imgupload.c's flash access: the `images` partition only (esp_partition_* refuses anything outside it as well).
static int fl_erase(void *ctx, uint32_t off, uint32_t len)
{
    return esp_partition_erase_range(s_part, off, len) == ESP_OK ? 0 : -1;
}

static int fl_write(void *ctx, uint32_t off, const void *src, uint32_t len)
{
    return esp_partition_write(s_part, off, src, len) == ESP_OK ? 0 : -1;
}

static int fl_read(void *ctx, uint32_t off, void *dst, uint32_t len)
{
    return esp_partition_read(s_part, off, dst, len) == ESP_OK ? 0 : -1;   // the SPI read, not the map
}

static const imgup_flash_t s_ops = { fl_erase, fl_write, fl_read, NULL };

const void *images_flash_ops(void)
{
    return images_init() ? &s_ops : NULL;
}

static const char *state_name(img_state_t s)
{
    switch (s) {
    case IMG_EMPTY:   return "empty";
    case IMG_INVALID: return "invalid";
    case IMG_VALID:   return "valid";
    case IMG_BUSY:    return "busy";
    default:          return "unknown";
    }
}

int images_json(char *buf, size_t len)
{
    int k = snprintf(buf, len, "[");
    for (int i = 0; i < IMGSLOT_COUNT && k < (int)len; i++) {
        img_info_t inf;
        get(i, &inf);
        k += snprintf(buf + k, len - k, "%s{\"slot\":%d,\"state\":\"%s\"", i ? "," : "", i + 1, state_name(inf.state));
        if (inf.state == IMG_VALID) {
            k += snprintf(buf + k, k < (int)len ? len - k : 0, ",\"name\":\"%s\",\"band\":[%d,%d],\"band_rgb\":\"%06lX\","
                          "\"crc\":\"%08lX\"", inf.hdr.name, inf.hdr.band_y0 == IMGSLOT_NO_BAND ? -1 : inf.hdr.band_y0,
                          inf.hdr.band_y1 == IMGSLOT_NO_BAND ? -1 : inf.hdr.band_y1, (unsigned long)inf.hdr.band_rgb,
                          (unsigned long)inf.hdr.pixel_crc);
        } else if (inf.state == IMG_INVALID) {
            k += snprintf(buf + k, k < (int)len ? len - k : 0, ",\"why\":\"%s\"", imgslot_err_name(inf.err));
        }
        k += snprintf(buf + k, k < (int)len ? len - k : 0, "}");
    }
    k += snprintf(buf + k, k < (int)len ? len - k : 0, "]");
    return k;
}

bool images_thumb(int slot, uint8_t *out, size_t len)
{
    const uint8_t *pix = images_pixels(slot);
    if (pix == NULL || len < IMAGES_THUMB_LEN) {
        return false;
    }
    imgslot_thumb(pix, out);
    return true;
}
