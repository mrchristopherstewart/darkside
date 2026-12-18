#include "imgupload.h"

#include <string.h>

const char *imgupload_err_name(imgup_err_t e)
{
    switch (e) {
    case IMGUP_OK:         return "ok";
    case IMGUP_ERR_STATE:  return "state";
    case IMGUP_ERR_SLOT:   return "slot";
    case IMGUP_ERR_LENGTH: return "length";
    case IMGUP_ERR_HEADER: return "header";
    case IMGUP_ERR_CRC:    return "crc";
    case IMGUP_ERR_RANGE:  return "range";
    case IMGUP_ERR_FLASH:  return "flash";
    case IMGUP_ERR_VERIFY: return "verify";
    case IMGUP_ERR_NAME:   return "name";
    default:               return "?";
    }
}

// The only way to the flash: every operation must lie wholly inside the slot.
static imgup_err_t f_erase(const imgup_flash_t *fl, int slot, uint32_t off, uint32_t len)
{
    if (!imgslot_range_ok(slot, off, len) || (off % IMGSLOT_SECTOR) || (len % IMGSLOT_SECTOR)) {
        return IMGUP_ERR_RANGE;
    }
    return fl->erase(fl->ctx, off, len) == 0 ? IMGUP_OK : IMGUP_ERR_FLASH;
}

static imgup_err_t f_write(const imgup_flash_t *fl, int slot, uint32_t off, const void *src, uint32_t len)
{
    if (!imgslot_range_ok(slot, off, len)) {
        return IMGUP_ERR_RANGE;
    }
    return fl->write(fl->ctx, off, src, len) == 0 ? IMGUP_OK : IMGUP_ERR_FLASH;
}

static imgup_err_t f_read(const imgup_flash_t *fl, int slot, uint32_t off, void *dst, uint32_t len)
{
    if (!imgslot_range_ok(slot, off, len)) {
        return IMGUP_ERR_RANGE;
    }
    return fl->read(fl->ctx, off, dst, len) == 0 ? IMGUP_OK : IMGUP_ERR_FLASH;
}

static imgup_err_t fail(imgupload_t *u, imgup_err_t e)
{
    if (u->err == IMGUP_OK) {
        u->err = e;
    }
    u->state = IMGUP_FAILED;
    return e;
}

void imgupload_init(imgupload_t *u, const imgup_flash_t *fl)
{
    memset(u, 0, sizeof(*u));
    u->fl = *fl;
    u->state = IMGUP_IDLE;
    u->slot = -1;
}

imgup_err_t imgupload_begin(imgupload_t *u, int slot, uint32_t total)
{
    if (u->state == IMGUP_HEADER || u->state == IMGUP_PIXELS) {
        return IMGUP_ERR_STATE;   // one upload at a time; the one in progress is left alone
    }
    imgup_flash_t fl = u->fl;
    imgupload_init(u, &fl);
    if (slot < 0 || slot >= IMGSLOT_COUNT) {
        return fail(u, IMGUP_ERR_SLOT);
    }
    if (total != IMGSLOT_UPLOAD_LEN) {
        return fail(u, IMGUP_ERR_LENGTH);
    }
    u->slot = slot;
    u->total = total;
    u->state = IMGUP_HEADER;
    return IMGUP_OK;
}

imgup_err_t imgupload_feed(imgupload_t *u, const uint8_t *p, uint32_t n)
{
    if (u->state != IMGUP_HEADER && u->state != IMGUP_PIXELS) {
        return IMGUP_ERR_STATE;
    }
    if (n > u->total - u->received) {
        return fail(u, IMGUP_ERR_LENGTH);
    }
    uint32_t base = imgslot_offset(u->slot);
    while (n > 0) {
        if (u->state == IMGUP_HEADER) {
            uint32_t k = IMGSLOT_HDR_LEN - u->received;
            k = k < n ? k : n;
            memcpy(u->hdr_buf + u->received, p, k);
            u->received += k;
            p += k;
            n -= k;
            if (u->received < IMGSLOT_HDR_LEN) {
                continue;
            }
            u->hdr_err = imgslot_decode(u->hdr_buf, IMGSLOT_HDR_LEN, &u->hdr);
            if (u->hdr_err != IMGSLOT_OK) {
                return fail(u, IMGUP_ERR_HEADER);   // nothing erased: the slot keeps what it had
            }
            imgup_err_t e = f_erase(&u->fl, u->slot, base, IMGSLOT_STRIDE);
            u->erased = true;   // even a failed erase may have erased part of it
            if (e != IMGUP_OK) {
                return fail(u, e);
            }
            u->state = IMGUP_PIXELS;
        } else {
            uint32_t pos = u->received - IMGSLOT_HDR_LEN;   // 0 .. IMGSLOT_PIX_LEN - 1
            imgup_err_t e = f_write(&u->fl, u->slot, base + IMGSLOT_PIX_OFFSET + pos, p, n);
            if (e != IMGUP_OK) {
                return fail(u, e);
            }
            u->crc = imgslot_crc32(u->crc, p, n);
            u->received += n;
            n = 0;
        }
    }
    return IMGUP_OK;
}

imgup_err_t imgupload_finish(imgupload_t *u, uint8_t *buf, uint32_t buf_len)
{
    if (u->state != IMGUP_PIXELS && u->state != IMGUP_HEADER) {
        return IMGUP_ERR_STATE;
    }
    if (u->received != u->total || u->state != IMGUP_PIXELS) {
        return fail(u, IMGUP_ERR_LENGTH);
    }
    if (u->crc != u->hdr.pixel_crc) {
        return fail(u, IMGUP_ERR_CRC);
    }
    if (buf == NULL || buf_len < 256) {
        return fail(u, IMGUP_ERR_STATE);
    }
    uint32_t base = imgslot_offset(u->slot), crc = 0;
    for (uint32_t pos = 0; pos < IMGSLOT_PIX_LEN;) {
        uint32_t k = IMGSLOT_PIX_LEN - pos < buf_len ? IMGSLOT_PIX_LEN - pos : buf_len;
        imgup_err_t e = f_read(&u->fl, u->slot, base + IMGSLOT_PIX_OFFSET + pos, buf, k);
        if (e != IMGUP_OK) {
            return fail(u, e);
        }
        crc = imgslot_crc32(crc, buf, k);
        pos += k;
    }
    if (crc != u->hdr.pixel_crc) {
        return fail(u, IMGUP_ERR_VERIFY);
    }
    imgup_err_t e = f_write(&u->fl, u->slot, base, u->hdr_buf, IMGSLOT_HDR_LEN);   // the header last
    if (e != IMGUP_OK) {
        return fail(u, e);
    }
    e = f_read(&u->fl, u->slot, base, buf, IMGSLOT_HDR_LEN);
    if (e != IMGUP_OK) {
        return fail(u, e);
    }
    if (memcmp(buf, u->hdr_buf, IMGSLOT_HDR_LEN) != 0) {
        return fail(u, IMGUP_ERR_VERIFY);
    }
    u->state = IMGUP_DONE;
    return IMGUP_OK;
}

void imgupload_abort(imgupload_t *u)
{
    if (u->state == IMGUP_HEADER || u->state == IMGUP_PIXELS) {
        fail(u, IMGUP_ERR_LENGTH);
    }
}

imgup_err_t imgslot_rename(const imgup_flash_t *fl, int slot, const char *name, size_t len, uint8_t *sector)
{
    if (slot < 0 || slot >= IMGSLOT_COUNT) {
        return IMGUP_ERR_SLOT;
    }
    if (!imgslot_name_ok(name, len)) {
        return IMGUP_ERR_NAME;
    }
    uint32_t base = imgslot_offset(slot);
    imgup_err_t e = f_read(fl, slot, base, sector, IMGSLOT_SECTOR);
    if (e != IMGUP_OK) {
        return e;
    }
    imgslot_hdr_t h;
    if (imgslot_decode(sector, IMGSLOT_HDR_LEN, &h) != IMGSLOT_OK) {
        return IMGUP_ERR_HEADER;   // only a valid slot can be renamed
    }
    memset(h.name, 0, sizeof(h.name));
    memcpy(h.name, name, len);
    uint8_t hb[IMGSLOT_HDR_LEN];
    if (!imgslot_encode(&h, hb)) {
        return IMGUP_ERR_NAME;
    }
    e = f_erase(fl, slot, base, IMGSLOT_SECTOR);
    if (e == IMGUP_OK) {
        e = f_write(fl, slot, base, hb, IMGSLOT_HDR_LEN);
    }
    if (e == IMGUP_OK) {
        e = f_read(fl, slot, base, sector, IMGSLOT_HDR_LEN);
    }
    if (e == IMGUP_OK && memcmp(sector, hb, IMGSLOT_HDR_LEN) != 0) {
        e = IMGUP_ERR_VERIFY;
    }
    return e;
}

imgup_err_t imgslot_delete(const imgup_flash_t *fl, int slot)
{
    if (slot < 0 || slot >= IMGSLOT_COUNT) {
        return IMGUP_ERR_SLOT;
    }
    uint32_t base = imgslot_offset(slot);
    imgup_err_t e = f_erase(fl, slot, base, IMGSLOT_SECTOR);
    if (e != IMGUP_OK) {
        return e;
    }
    uint8_t b[IMGSLOT_HDR_LEN];
    e = f_read(fl, slot, base, b, sizeof(b));
    if (e != IMGUP_OK) {
        return e;
    }
    for (size_t i = 0; i < sizeof(b); i++) {
        if (b[i] != 0xFF) {
            return IMGUP_ERR_VERIFY;
        }
    }
    return IMGUP_OK;
}
