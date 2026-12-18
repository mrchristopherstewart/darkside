// Host stand-in for the `images` partition (stubs/esp_partition.h): 0x220000 bytes of RAM, all 0xFF at start, so
// the real images.c, imgslot.c and imgupload.c run in the simulator and the profiler. sim_flash_load_dir() puts
// slot files (slotNN.bin, the 0x1E000 B flash images tools/make_slot_image.py writes) in place, as flash.ps1 would.
#include <stdio.h>
#include <string.h>
#include "esp_partition.h"
#include "imgslot.h"
#include "sim_flash.h"

static uint8_t s_flash[IMGSLOT_PART_SIZE];
static const esp_partition_t s_part = { IMGSLOT_PART_OFFSET, IMGSLOT_PART_SIZE };
static int s_init;
long sim_flash_erases, sim_flash_writes, sim_flash_out_of_range;

static void init(void)
{
    if (!s_init) {
        memset(s_flash, 0xFF, sizeof(s_flash));
        s_init = 1;
    }
}

const esp_partition_t *esp_partition_find_first(esp_partition_type_t type, int subtype, const char *label)
{
    init();
    return type == ESP_PARTITION_TYPE_DATA && subtype == 0x40 && strcmp(label, "images") == 0 ? &s_part : NULL;
}

esp_err_t esp_partition_mmap(const esp_partition_t *p, size_t offset, size_t size, esp_partition_mmap_memory_t memory,
                             const void **out_ptr, esp_partition_mmap_handle_t *out_handle)
{
    (void)memory;
    if (p != &s_part || offset + size > IMGSLOT_PART_SIZE) {
        return ESP_FAIL;
    }
    *out_ptr = s_flash + offset;
    *out_handle = 1;
    return ESP_OK;
}

static int ok(const esp_partition_t *p, size_t off, size_t n)
{
    if (p != &s_part || off > IMGSLOT_PART_SIZE || n > IMGSLOT_PART_SIZE - off) {
        sim_flash_out_of_range++;
        return 0;
    }
    return 1;
}

esp_err_t esp_partition_erase_range(const esp_partition_t *p, size_t off, size_t n)
{
    if (!ok(p, off, n) || off % 0x1000 || n % 0x1000) {
        return ESP_FAIL;
    }
    sim_flash_erases++;
    memset(s_flash + off, 0xFF, n);
    return ESP_OK;
}

esp_err_t esp_partition_write(const esp_partition_t *p, size_t off, const void *src, size_t n)
{
    if (!ok(p, off, n)) {
        return ESP_FAIL;
    }
    sim_flash_writes++;
    const uint8_t *s = src;
    for (size_t i = 0; i < n; i++) {
        s_flash[off + i] &= s[i];
    }
    return ESP_OK;
}

esp_err_t esp_partition_read(const esp_partition_t *p, size_t off, void *dst, size_t n)
{
    if (!ok(p, off, n)) {
        return ESP_FAIL;
    }
    memcpy(dst, s_flash + off, n);
    return ESP_OK;
}

const char *esp_err_to_name(esp_err_t e)
{
    return e == ESP_OK ? "ESP_OK" : "ESP_FAIL";
}

int sim_flash_put_slot(int slot, const uint8_t *body, size_t len)
{
    init();
    if (slot < 0 || slot >= IMGSLOT_COUNT || len != IMGSLOT_UPLOAD_LEN) {
        return -1;
    }
    uint8_t *s = s_flash + imgslot_offset(slot);
    memset(s, 0xFF, IMGSLOT_STRIDE);
    memcpy(s, body, IMGSLOT_HDR_LEN);
    memcpy(s + IMGSLOT_PIX_OFFSET, body + IMGSLOT_HDR_LEN, IMGSLOT_PIX_LEN);
    return 0;
}

int sim_flash_load_dir(const char *dir)
{
    init();
    int n = 0;
    for (int i = 0; i < IMGSLOT_COUNT; i++) {
        char path[600];
        snprintf(path, sizeof(path), "%s/slot%02d.bin", dir, i + 1);
        FILE *f = fopen(path, "rb");
        if (!f) {
            continue;
        }
        size_t got = fread(s_flash + imgslot_offset(i), 1, IMGSLOT_STRIDE, f);
        fclose(f);
        n += got == IMGSLOT_STRIDE;
    }
    return n;
}

uint8_t *sim_flash_raw(void)
{
    init();
    return s_flash;
}
