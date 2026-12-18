// Writing one image slot (an upload from the phone, a rename, a delete). PURE C, host-tested with a fake flash:
// everything from the phone is untrusted. The state machine checks the slot index and the total length before it
// touches anything, validates the header before it erases anything, and every flash operation it issues goes
// through imgslot_range_ok() for that slot (an operation outside it is refused and never reaches the flash).
//
// Upload: imgupload_begin(slot, total) -> imgupload_feed(bytes...) -> imgupload_finish()
//   1. begin: slot 0..17, total == IMGSLOT_UPLOAD_LEN exactly, else refused (nothing done).
//   2. feed: the first 64 bytes are the header, held in RAM; when complete it must decode (imgslot_decode). Only then
//      is the whole slot erased (30 sectors), and the pixel bytes written at +0x1000 as they arrive, with a running
//      CRC. More bytes than total: refused.
//   3. finish: every byte arrived; the received pixels' CRC equals the header's; the pixels read back from flash
//      give the same CRC; only then is the header written (last, so a torn upload leaves no valid header) and read
//      back. The slot is valid only after this returns IMGUP_OK.
//   Any error after the erase leaves the slot erased (empty): the old image is gone, never half-replaced.
// Rename: the header sector is read, the name replaced, the sector erased and rewritten, read back.
// Delete: the header sector is erased (the pixels stay, unreachable), read back as 0xFF.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "imgslot.h"

// Flash access, partition-relative offsets. Return 0 on success.
typedef struct {
    int (*erase)(void *ctx, uint32_t off, uint32_t len);               // len: whole 4 KB sectors
    int (*write)(void *ctx, uint32_t off, const void *src, uint32_t len);
    int (*read)(void *ctx, uint32_t off, void *dst, uint32_t len);
    void *ctx;
} imgup_flash_t;

typedef enum {
    IMGUP_OK = 0,
    IMGUP_ERR_STATE,     // a call out of order
    IMGUP_ERR_SLOT,      // slot index out of range
    IMGUP_ERR_LENGTH,    // total length not IMGSLOT_UPLOAD_LEN, or more bytes than total, or finish too early
    IMGUP_ERR_HEADER,    // the header doesn't decode (detail: imgupload_t.hdr_err)
    IMGUP_ERR_CRC,       // the received pixels don't match the header's CRC
    IMGUP_ERR_RANGE,     // an operation outside the slot (a bug guard; never reaches the flash)
    IMGUP_ERR_FLASH,     // erase, write or read failed
    IMGUP_ERR_VERIFY,    // the read-back doesn't match
    IMGUP_ERR_NAME,      // rename: an invalid name
} imgup_err_t;

typedef enum { IMGUP_IDLE, IMGUP_HEADER, IMGUP_PIXELS, IMGUP_DONE, IMGUP_FAILED } imgup_state_t;

typedef struct {
    imgup_flash_t fl;
    imgup_state_t state;
    int slot;
    uint32_t total, received;
    uint8_t hdr_buf[IMGSLOT_HDR_LEN];
    imgslot_hdr_t hdr;
    imgslot_err_t hdr_err;
    uint32_t crc;          // running CRC of the pixels received
    bool erased;           // the slot has been erased (an error from here on leaves it empty)
    imgup_err_t err;       // the first error
} imgupload_t;

const char *imgupload_err_name(imgup_err_t e);

void imgupload_init(imgupload_t *u, const imgup_flash_t *fl);
imgup_err_t imgupload_begin(imgupload_t *u, int slot, uint32_t total);
imgup_err_t imgupload_feed(imgupload_t *u, const uint8_t *p, uint32_t n);
// buf: scratch for the read-back (at least 256 B; larger is faster).
imgup_err_t imgupload_finish(imgupload_t *u, uint8_t *buf, uint32_t buf_len);
// Abandon an upload (e.g. the connection dropped): the state machine goes back to idle. The slot keeps whatever
// the error rule above says (erased once the header was accepted; untouched before).
void imgupload_abort(imgupload_t *u);

// Rename (sector: a 4 KB scratch buffer) and delete. Neither touches the pixels.
imgup_err_t imgslot_rename(const imgup_flash_t *fl, int slot, const char *name, size_t len, uint8_t *sector);
imgup_err_t imgslot_delete(const imgup_flash_t *fl, int slot);
