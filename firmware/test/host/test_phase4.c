// Phase 4 host tests: the slot format (imgslot.c), the upload / rename / delete state machine (imgupload.c) over a
// fake flash that records every operation, fuzzed lengths, indexes and chunkings, and the settings blob v2 (persist.c).
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "imgslot.h"
#include "imgupload.h"
#include "persist.h"
#include "settings.h"

extern int host_check(int cond, const char *file, int line, const char *fmt, ...);
#define CHECK(cond, ...) host_check((cond) ? 1 : 0, __FILE__, __LINE__, __VA_ARGS__)
#pragma GCC diagnostic ignored "-Wunused-parameter"   // the fake flash takes the imgup_flash_t signatures

// ---------- a fake images partition ----------
static uint8_t *s_fl;                 // IMGSLOT_PART_SIZE bytes
static long s_ops, s_bad_ops, s_erases;
static uint32_t s_lo = 0xFFFFFFFF, s_hi;   // the lowest and highest byte any operation touched
static int s_fail_at = -1;            // the Nth operation fails (-1: none)

static int op(uint32_t off, uint32_t len)
{
    s_ops++;
    if (off >= IMGSLOT_PART_SIZE || len > IMGSLOT_PART_SIZE - off) {
        s_bad_ops++;
        return -1;
    }
    if (off < s_lo) {
        s_lo = off;
    }
    if (off + len > s_hi) {
        s_hi = off + len;
    }
    if (s_fail_at >= 0 && s_fail_at-- == 0) {
        return -1;
    }
    return 0;
}
static int f_erase(void *ctx, uint32_t off, uint32_t len)
{
    if (op(off, len)) {
        return -1;
    }
    s_erases++;
    memset(s_fl + off, 0xFF, len);
    return 0;
}
static int f_write(void *ctx, uint32_t off, const void *src, uint32_t len)
{
    if (op(off, len)) {
        return -1;
    }
    for (uint32_t i = 0; i < len; i++) {
        s_fl[off + i] &= ((const uint8_t *)src)[i];   // NOR: a write can only clear bits
    }
    return 0;
}
static int f_read(void *ctx, uint32_t off, void *dst, uint32_t len)
{
    if (op(off, len)) {
        return -1;
    }
    memcpy(dst, s_fl + off, len);
    return 0;
}
static const imgup_flash_t s_ops_tab = { f_erase, f_write, f_read, NULL };

static void track_reset(void)
{
    s_ops = s_bad_ops = s_erases = 0;
    s_lo = 0xFFFFFFFF;
    s_hi = 0;
    s_fail_at = -1;
}

static uint8_t s_body[IMGSLOT_UPLOAD_LEN];

static void make_body(uint8_t *b, unsigned seed, const char *name)
{
    for (int i = 0; i < IMGSLOT_PIX_LEN; i++) {
        seed = seed * 1103515245u + 12345u;
        b[IMGSLOT_HDR_LEN + i] = (uint8_t)(seed >> 16);
    }
    imgslot_hdr_t h = { IMGSLOT_BAND_Y0, IMGSLOT_BAND_Y1, 0, 0x05070D, imgslot_crc32(0, b + IMGSLOT_HDR_LEN, IMGSLOT_PIX_LEN),
                        { 0 } };
    snprintf(h.name, sizeof(h.name), "%s", name);
    imgslot_encode(&h, b);
}

static imgup_err_t upload(int slot, const uint8_t *b, uint32_t total, uint32_t feed_len, const uint32_t *chunks, int nchunks)
{
    static imgupload_t u;
    static uint8_t buf[4096];
    imgupload_init(&u, &s_ops_tab);
    imgup_err_t e = imgupload_begin(&u, slot, total);
    uint32_t pos = 0;
    for (int k = 0; e == IMGUP_OK && pos < feed_len; k++) {
        uint32_t n = chunks ? chunks[k % nchunks] : 4096;
        n = n > feed_len - pos ? feed_len - pos : n;
        e = imgupload_feed(&u, b + pos, n);
        pos += n;
    }
    if (e == IMGUP_OK) {
        e = imgupload_finish(&u, buf, sizeof(buf));
    }
    return e;
}

static bool slot_ok(int slot, const uint8_t *b)
{
    const uint8_t *s = s_fl + imgslot_offset(slot);
    imgslot_hdr_t h;
    return imgslot_decode(s, IMGSLOT_HDR_LEN, &h) == IMGSLOT_OK &&
           imgslot_check_pixels(&h, s + IMGSLOT_PIX_OFFSET, IMGSLOT_PIX_LEN) == IMGSLOT_OK &&
           memcmp(s, b, IMGSLOT_HDR_LEN) == 0 && memcmp(s + IMGSLOT_PIX_OFFSET, b + IMGSLOT_HDR_LEN, IMGSLOT_PIX_LEN) == 0;
}

static void test_format(void)
{
    CHECK(imgslot_crc32(0, (const uint8_t *)"123456789", 9) == 0xCBF43926u, "imgslot crc32 check value");
    CHECK(imgslot_offset(0) == 0x1000 && imgslot_offset(17) == 0x1000 + 17 * 0x1E000 &&
          imgslot_offset(17) + IMGSLOT_STRIDE <= IMGSLOT_PART_SIZE && IMGSLOT_PIX_OFFSET + IMGSLOT_PIX_LEN <= IMGSLOT_STRIDE,
          "layout: 18 slots of 0x1E000 after the index sector fit the 0x220000 partition (end 0x%X)",
          imgslot_offset(17) + IMGSLOT_STRIDE);
    CHECK(IMGSLOT_UPLOAD_LEN == 115264 && IMGSLOT_PIX_LEN == 115200, "sizes: upload 115,264 B, pixels 115,200 B");
    // slot ranges: every byte of a slot is ok, nothing outside, no overflow
    int bad = 0;
    for (int i = -2; i < IMGSLOT_COUNT + 2; i++) {
        uint32_t s = (i >= 0 && i < IMGSLOT_COUNT) ? imgslot_offset(i) : 0;
        bool live = i >= 0 && i < IMGSLOT_COUNT;
        bad += imgslot_range_ok(i, s, IMGSLOT_STRIDE) != live;
        bad += live && imgslot_range_ok(i, s - 1, 2);
        bad += live && imgslot_range_ok(i, s + IMGSLOT_STRIDE - 1, 2);
        bad += live && imgslot_range_ok(i, s, IMGSLOT_STRIDE + 1);
        bad += live && imgslot_range_ok(i, s + 1, 0xFFFFFFFFu);
        bad += live && imgslot_range_ok(i, 0xFFFFFFF0u, 0x20);
        bad += live && imgslot_range_ok(i, s, 0);
        bad += live && !imgslot_range_ok(i, s + IMGSLOT_STRIDE - 1, 1);
    }
    CHECK(bad == 0, "imgslot_range_ok: exactly the slot's bytes, for every index (-2..19), no wrap (%d wrong)", bad);
    // slot numbers
    static const struct { const char *s; int v; } nums[] = { { "1", 0 }, { "9", 8 }, { "10", 9 }, { "18", 17 },
        { "0", -1 }, { "19", -1 }, { "01", -1 }, { "-1", -1 }, { "+1", -1 }, { "1 ", -1 }, { " 1", -1 }, { "", -1 },
        { "100", -1 }, { "1a", -1 }, { "a", -1 }, { "99", -1 }, { "18\n", -1 } };
    bad = 0;
    for (size_t i = 0; i < sizeof(nums) / sizeof(nums[0]); i++) {
        bad += imgslot_parse_number(nums[i].s) != nums[i].v;
    }
    CHECK(bad == 0 && imgslot_parse_number(NULL) == -1, "imgslot_parse_number: 1..18 only, strictly (%d wrong)", bad);
    // names
    CHECK(imgslot_name_ok("", 0) && imgslot_name_ok("P.I.E. logo #2 (red)!", 21) && imgslot_name_ok("12345678901234567890123", 23),
          "names: empty, punctuation, 23 characters ok");
    CHECK(!imgslot_name_ok("123456789012345678901234", 24) && !imgslot_name_ok("a\"b", 3) && !imgslot_name_ok("a\\b", 3) &&
          !imgslot_name_ok("<b>", 3) && !imgslot_name_ok("a&b", 3) && !imgslot_name_ok("caf\xC3\xA9", 5) &&
          !imgslot_name_ok("a\nb", 3) && !imgslot_name_ok("a\x7F", 2) && !imgslot_name_ok(NULL, 0),
          "names: 24 characters, quotes, backslash, < > &, UTF-8, control characters refused");
    // header round trip and every rejection
    make_body(s_body, 1, "Test");
    imgslot_hdr_t h;
    CHECK(imgslot_decode(s_body, IMGSLOT_HDR_LEN, &h) == IMGSLOT_OK && h.band_y0 == 24 && h.band_y1 == 215 &&
          h.band_rgb == 0x05070D && strcmp(h.name, "Test") == 0 &&
          imgslot_check_pixels(&h, s_body + IMGSLOT_HDR_LEN, IMGSLOT_PIX_LEN) == IMGSLOT_OK, "header round trip");
    CHECK(s_body[0] == 'L' && s_body[1] == 'P' && s_body[2] == 'I' && s_body[3] == 'M' && s_body[4] == 1 && s_body[5] == 1 &&
          s_body[6] == 240 && s_body[7] == 0 && s_body[10] == 24 && s_body[12] == 215 && s_body[20] == 0x00 &&
          s_body[21] == 0xC2 && s_body[22] == 0x01, "header bytes: magic, version, format, 240, band 24/215, 115200 LE");
    uint8_t hb[IMGSLOT_HDR_LEN];
    struct { int off; uint8_t val; imgslot_err_t want; const char *what; } muts[] = {
        { 0, 'X', IMGSLOT_ERR_MAGIC, "magic" }, { 4, 2, IMGSLOT_ERR_VERSION, "version" },
        { 5, 2, IMGSLOT_ERR_FORMAT, "format" }, { 6, 239, IMGSLOT_ERR_FORMAT, "width" }, { 8, 1, IMGSLOT_ERR_FORMAT, "height" },
        { 14, 2, IMGSLOT_ERR_FORMAT, "an unknown flag" }, { 15, 1, IMGSLOT_ERR_FORMAT, "flag bit 8" }, { 21, 0xC3, IMGSLOT_ERR_FORMAT, "pixel_len" }, { 55, 1, IMGSLOT_ERR_FORMAT, "reserved" },
        { 12, 240, IMGSLOT_ERR_BAND, "band y1 240" }, { 10, 216, IMGSLOT_ERR_BAND, "band y0 > y1" },
        { 19, 1, IMGSLOT_ERR_BAND, "band_rgb > 0xFFFFFF" }, { 28, '"', IMGSLOT_ERR_NAME, "name with a quote" },
        { 33, 'x', IMGSLOT_ERR_NAME, "a byte after the name's NUL" } };
    bad = 0;
    for (size_t i = 0; i < sizeof(muts) / sizeof(muts[0]); i++) {
        memcpy(hb, s_body, sizeof(hb));
        hb[muts[i].off] = muts[i].val;
        uint32_t c = imgslot_crc32(0, hb, 60);   // a correct header CRC around the bad field
        hb[60] = (uint8_t)c; hb[61] = (uint8_t)(c >> 8); hb[62] = (uint8_t)(c >> 16); hb[63] = (uint8_t)(c >> 24);
        imgslot_err_t e = imgslot_decode(hb, sizeof(hb), &h);
        if (e != muts[i].want) {
            bad++;
            printf("  header %s: %s (want %s)\n", muts[i].what, imgslot_err_name(e), imgslot_err_name(muts[i].want));
        }
    }
    CHECK(bad == 0, "header: each of 14 bad fields (with a good header CRC) refused with its reason");
    memcpy(hb, s_body, sizeof(hb));
    hb[14] = 1;   // the shadow flag: valid
    {
        uint32_t c1 = imgslot_crc32(0, hb, 60);
        hb[60] = (uint8_t)c1; hb[61] = (uint8_t)(c1 >> 8); hb[62] = (uint8_t)(c1 >> 16); hb[63] = (uint8_t)(c1 >> 24);
    }
    CHECK(imgslot_decode(hb, sizeof(hb), &h) == IMGSLOT_OK && h.flags == IMGSLOT_FLAG_SHADOW, "header: the shadow flag reads back");
    imgslot_hdr_t fh = { 24, 215, 3, 0x05070D, 0, "x" };
    CHECK(!imgslot_encode(&fh, hb), "encode refuses an unknown flag");
    memcpy(hb, s_body, sizeof(hb));
    hb[40] ^= 1;
    CHECK(imgslot_decode(hb, sizeof(hb), &h) == IMGSLOT_ERR_HDR_CRC, "header: a flipped bit -> header crc");
    memset(hb, 0xFF, sizeof(hb));
    CHECK(imgslot_decode(hb, sizeof(hb), &h) == IMGSLOT_ERR_EMPTY && imgslot_decode(hb, 63, &h) == IMGSLOT_ERR_LEN &&
          imgslot_decode(NULL, 64, &h) == IMGSLOT_ERR_LEN, "header: erased -> empty; wrong length, NULL -> length");
    memcpy(hb, s_body, sizeof(hb));
    hb[10] = hb[11] = hb[12] = hb[13] = 0xFF;
    uint32_t c = imgslot_crc32(0, hb, 60);
    hb[60] = (uint8_t)c; hb[61] = (uint8_t)(c >> 8); hb[62] = (uint8_t)(c >> 16); hb[63] = (uint8_t)(c >> 24);
    CHECK(imgslot_decode(hb, sizeof(hb), &h) == IMGSLOT_OK && h.band_y0 == IMGSLOT_NO_BAND, "header: no band (both 0xFFFF) ok");
    s_body[IMGSLOT_HDR_LEN + 777] ^= 0x40;
    imgslot_decode(s_body, IMGSLOT_HDR_LEN, &h);
    CHECK(imgslot_check_pixels(&h, s_body + IMGSLOT_HDR_LEN, IMGSLOT_PIX_LEN) == IMGSLOT_ERR_PIX_CRC, "pixels: one flipped bit -> pixel crc");
    imgslot_hdr_t eh = { 0, 239, 0, 0x1000000, 0, "x" };
    CHECK(!imgslot_encode(&eh, hb), "encode refuses a band_rgb above 0xFFFFFF");
    // the thumbnail: a 4 x 4 block of one colour gives that colour; a mix gives the rounded mean
    static uint8_t pix[IMGSLOT_PIX_LEN], th[IMGSLOT_THUMB_W * IMGSLOT_THUMB_W * 2];
    for (int i = 0; i < 240 * 240; i++) {
        int x = i % 240;
        uint16_t v = x < 4 ? 0xF800 : x < 8 ? (uint16_t)((x & 1) ? 0x001F : 0x0000) : 0x07E0;
        pix[2 * i] = (uint8_t)(v >> 8);
        pix[2 * i + 1] = (uint8_t)v;
    }
    imgslot_thumb(pix, th);
    CHECK(th[0] == 0xF8 && th[1] == 0x00 && th[2] == 0x00 && th[3] == 0x10 && th[4] == 0x07 && th[5] == 0xE0,
          "thumbnail: 4 x 4 box means (red; half blue -> blue 16; green)");
}

static void test_upload(void)
{
    s_fl = malloc(IMGSLOT_PART_SIZE);
    memset(s_fl, 0xFF, IMGSLOT_PART_SIZE);
    make_body(s_body, 7, "Seven");
    track_reset();
    CHECK(upload(3, s_body, IMGSLOT_UPLOAD_LEN, IMGSLOT_UPLOAD_LEN, NULL, 0) == IMGUP_OK && slot_ok(3, s_body) &&
          s_lo == imgslot_offset(3) && s_hi <= imgslot_offset(3) + IMGSLOT_STRIDE && s_erases == 1 && s_bad_ops == 0,
          "upload: slot 4 written and verified, every operation inside it (0x%X..0x%X), one erase", s_lo, s_hi);
    // the header is written last: stop just before finish -> no valid header
    {
        static imgupload_t u;
        make_body(s_body, 8, "Eight");
        imgupload_init(&u, &s_ops_tab);
        imgupload_begin(&u, 5, IMGSLOT_UPLOAD_LEN);
        imgupload_feed(&u, s_body, IMGSLOT_UPLOAD_LEN);
        imgslot_hdr_t h;
        CHECK(imgslot_decode(s_fl + imgslot_offset(5), IMGSLOT_HDR_LEN, &h) == IMGSLOT_ERR_EMPTY,
              "upload: every byte received but not finished -> the header sector is still erased (no valid slot)");
        imgupload_abort(&u);
        CHECK(u.state == IMGUP_FAILED && imgupload_feed(&u, s_body, 1) == IMGUP_ERR_STATE, "abort: no more bytes taken");
    }
    // refusals that touch nothing
    make_body(s_body, 9, "Nine");
    memcpy(s_fl + imgslot_offset(6), "keep", 4);   // a marker: nothing may erase slot 7 below
    static const int bad_slots[] = { -1000, -1, 18, 19, 255, 1 << 20 };
    int touched = 0;
    for (size_t i = 0; i < sizeof(bad_slots) / sizeof(bad_slots[0]); i++) {
        track_reset();
        touched += upload(bad_slots[i], s_body, IMGSLOT_UPLOAD_LEN, IMGSLOT_UPLOAD_LEN, NULL, 0) != IMGUP_ERR_SLOT || s_ops;
    }
    CHECK(touched == 0, "upload: slot indexes -1000, -1, 18, 19, 255, 2^20 refused, no flash operation");
    static const uint32_t bad_lens[] = { 0, 1, 63, 64, 115199, 115263, 115265, 122880, 0x7FFFFFFF, 0xFFFFFFFF };
    touched = 0;
    for (size_t i = 0; i < sizeof(bad_lens) / sizeof(bad_lens[0]); i++) {
        track_reset();
        static imgupload_t u;
        imgupload_init(&u, &s_ops_tab);
        touched += imgupload_begin(&u, 6, bad_lens[i]) != IMGUP_ERR_LENGTH || s_ops;
    }
    CHECK(touched == 0 && memcmp(s_fl + imgslot_offset(6), "keep", 4) == 0,
          "upload: total lengths 0, 1, 63, 64, 115199, 115263, 115265, 122880, 2^31-1, 2^32-1 refused, nothing touched");
    // more bytes than announced
    {
        static imgupload_t u;
        imgupload_init(&u, &s_ops_tab);
        imgupload_begin(&u, 6, IMGSLOT_UPLOAD_LEN);
        CHECK(imgupload_feed(&u, s_body, IMGSLOT_UPLOAD_LEN - 10) == IMGUP_OK &&
              imgupload_feed(&u, s_body, 11) == IMGUP_ERR_LENGTH && u.state == IMGUP_FAILED,
              "upload: one byte more than the total is refused");
        imgupload_init(&u, &s_ops_tab);
        imgupload_begin(&u, 6, IMGSLOT_UPLOAD_LEN);
        imgupload_feed(&u, s_body, 1000);
        static uint8_t buf[4096];
        CHECK(imgupload_finish(&u, buf, sizeof(buf)) == IMGUP_ERR_LENGTH, "upload: finish before every byte -> length");
        CHECK(imgupload_begin(&u, 7, IMGSLOT_UPLOAD_LEN) == IMGUP_OK, "upload: a new begin after a failure is accepted");
    }
    // a bad header: nothing erased, the old image stays
    memset(s_fl + imgslot_offset(8), 0xFF, IMGSLOT_STRIDE);
    make_body(s_body, 10, "Ten");
    upload(8, s_body, IMGSLOT_UPLOAD_LEN, IMGSLOT_UPLOAD_LEN, NULL, 0);
    static uint8_t junk[IMGSLOT_UPLOAD_LEN];
    memcpy(junk, s_body, sizeof(junk));
    junk[4] = 9;
    track_reset();
    CHECK(upload(8, junk, IMGSLOT_UPLOAD_LEN, IMGSLOT_UPLOAD_LEN, NULL, 0) == IMGUP_ERR_HEADER && s_erases == 0 &&
          slot_ok(8, s_body), "upload: a bad header -> refused before the erase; the slot keeps its image");
    // a pixel CRC mismatch: erased, header never written -> empty
    memcpy(junk, s_body, sizeof(junk));
    junk[IMGSLOT_HDR_LEN + 100000] ^= 1;
    imgslot_hdr_t h;
    CHECK(upload(8, junk, IMGSLOT_UPLOAD_LEN, IMGSLOT_UPLOAD_LEN, NULL, 0) == IMGUP_ERR_CRC &&
          imgslot_decode(s_fl + imgslot_offset(8), IMGSLOT_HDR_LEN, &h) == IMGSLOT_ERR_EMPTY,
          "upload: a pixel CRC mismatch -> the slot is left empty (erased, no header)");
    // flash failures at every step leave no valid slot and stay inside the slot
    int fbad = 0;
    for (int n = 0; n < 40; n++) {
        track_reset();
        s_fail_at = n;
        imgup_err_t e = upload(9, s_body, IMGSLOT_UPLOAD_LEN, IMGSLOT_UPLOAD_LEN, NULL, 0);
        bool valid = imgslot_decode(s_fl + imgslot_offset(9), IMGSLOT_HDR_LEN, &h) == IMGSLOT_OK;
        fbad += e == IMGUP_OK;                                   // about 60 operations: the nth always fails it
        fbad += e != IMGUP_ERR_FLASH && e != IMGUP_ERR_VERIFY;
        fbad += valid;                                           // and never leaves a valid header
        fbad += s_lo < imgslot_offset(9) || s_hi > imgslot_offset(9) + IMGSLOT_STRIDE || s_bad_ops;
        memset(s_fl + imgslot_offset(9), 0xFF, IMGSLOT_HDR_LEN);
    }
    s_fail_at = -1;
    CHECK(fbad == 0, "upload: a flash error at each of the first 40 operations -> flash/verify error, no valid header, "
          "all inside slot 10 (%d wrong)", fbad);
    // fuzz: random slots, totals, chunkings and corruptions; every operation inside its slot; valid only when good
    unsigned seed = 99;
    int fz = 0, goods = 0;
    for (int t = 0; t < 400; t++) {
        seed = seed * 1103515245u + 12345u;
        int slot = (int)((seed >> 8) % 24) - 3;   // -3..20
        seed = seed * 1103515245u + 12345u;
        unsigned kind = (seed >> 10) % 6;
        uint32_t total = kind == 0 ? (seed >> 4) % 200000 : IMGSLOT_UPLOAD_LEN;
        uint32_t feed = kind == 1 ? (seed >> 4) % IMGSLOT_UPLOAD_LEN : total;
        static uint8_t b[IMGSLOT_UPLOAD_LEN + 200000];
        make_body(b, seed, "Fuzz");
        if (kind == 2) {
            b[(seed >> 3) % IMGSLOT_HDR_LEN] ^= (uint8_t)(1 + (seed >> 20) % 255);   // header damage
        } else if (kind == 3) {
            b[IMGSLOT_HDR_LEN + (seed >> 3) % IMGSLOT_PIX_LEN] ^= 0x80;               // pixel damage
        }
        uint32_t chunks[5];
        for (int k = 0; k < 5; k++) {
            seed = seed * 1103515245u + 12345u;
            chunks[k] = 1 + (seed >> 9) % 9000;
        }
        track_reset();
        imgup_err_t e = upload(slot, b, total, feed, chunks, 5);
        bool in_range = slot >= 0 && slot < IMGSLOT_COUNT;
        bool should = in_range && kind >= 4;
        bool fine = (e == IMGUP_OK) == should && s_bad_ops == 0 &&
                    (s_ops == 0 || (in_range && s_lo >= imgslot_offset(slot) && s_hi <= imgslot_offset(slot) + IMGSLOT_STRIDE));
        if (should && e == IMGUP_OK) {
            fine = fine && slot_ok(slot, b);
            goods++;
        }
        if (!fine) {
            fz++;
            printf("  fuzz %d: slot %d kind %u total %u feed %u -> %s ops %ld range 0x%X..0x%X\n", t, slot, kind,
                   (unsigned)total, (unsigned)feed, imgupload_err_name(e), s_ops, s_lo, s_hi);
        }
    }
    CHECK(fz == 0 && goods > 20, "upload fuzz: 400 random slots (-3..20), lengths, chunkings and damage: good only when "
          "everything is good (%d), every operation inside its slot, %d wrong", goods, fz);
    // rename and delete
    make_body(s_body, 11, "Old name");
    upload(2, s_body, IMGSLOT_UPLOAD_LEN, IMGSLOT_UPLOAD_LEN, NULL, 0);
    static uint8_t sector[IMGSLOT_SECTOR];
    track_reset();
    CHECK(imgslot_rename(&s_ops_tab, 2, "New name", 8, sector) == IMGUP_OK &&
          imgslot_decode(s_fl + imgslot_offset(2), IMGSLOT_HDR_LEN, &h) == IMGSLOT_OK && strcmp(h.name, "New name") == 0 &&
          imgslot_check_pixels(&h, s_fl + imgslot_offset(2) + IMGSLOT_PIX_OFFSET, IMGSLOT_PIX_LEN) == IMGSLOT_OK &&
          s_lo == imgslot_offset(2) && s_hi <= imgslot_offset(2) + IMGSLOT_SECTOR,
          "rename: the header sector only (0x%X..0x%X); the pixels untouched and still valid", s_lo, s_hi);
    CHECK(imgslot_rename(&s_ops_tab, 2, "a<b", 3, sector) == IMGUP_ERR_NAME && imgslot_rename(&s_ops_tab, 18, "x", 1, sector) ==
          IMGUP_ERR_SLOT && imgslot_rename(&s_ops_tab, 12, "x", 1, sector) == IMGUP_ERR_HEADER &&
          imgslot_rename(&s_ops_tab, 2, "123456789012345678901234", 24, sector) == IMGUP_ERR_NAME,
          "rename: bad names, slot 19 and an empty slot refused");
    track_reset();
    CHECK(imgslot_delete(&s_ops_tab, 2) == IMGUP_OK && imgslot_decode(s_fl + imgslot_offset(2), IMGSLOT_HDR_LEN, &h) ==
          IMGSLOT_ERR_EMPTY && s_lo == imgslot_offset(2) && s_hi <= imgslot_offset(2) + IMGSLOT_SECTOR &&
          imgslot_delete(&s_ops_tab, -1) == IMGUP_ERR_SLOT && imgslot_delete(&s_ops_tab, 18) == IMGUP_ERR_SLOT,
          "delete: the header sector erased (slot empty), nothing else; bad indexes refused");
    free(s_fl);
}

static void test_settings_v2(void)
{
    settings_t s, s2;
    settings_defaults(&s);
    s.brightness = 58;
    s.color[0] = 0xAC00FF;
    s.color[1] = 0x10FF00;
    uint8_t b[PERSIST_SETTINGS_MAX_SIZE], v1[PERSIST_SETTINGS_MAX_SIZE];
    size_t n1 = persist_encode_settings(&s, v1, sizeof(v1));
    CHECK(n1 == PERSIST_SETTINGS_SIZE && v1[1] == 1 && v1[2] == 12 && s.image[0] == 0 && s.image[1] == 0,
          "settings v2: with no image the blob is v1, 20 B (installs and rollbacks keep the stored blob)");
    s.image[0] = 3;
    s.image[1] = 18;
    size_t n = persist_encode_settings(&s, b, sizeof(b));
    CHECK(n == 22 && b[1] == 2 && b[2] == 14 && b[16] == 3 && b[17] == 18, "settings v2: with an image, v2, 22 B, images at 16/17");
    memset(&s2, 0, sizeof(s2));
    CHECK(persist_decode_settings(b, n, &s2) == PERSIST_OK && s2.image[0] == 3 && s2.image[1] == 18 &&
          s2.color[0] == 0xAC00FF && s2.brightness == 58, "settings v2: round trip");
    CHECK(persist_encode_settings(&s, b, 21) == 0, "settings v2: a 21 B buffer refused");
    memset(&s2, 0xAA, sizeof(s2));
    CHECK(persist_decode_settings(v1, n1, &s2) == PERSIST_OK && s2.image[0] == 0 && s2.image[1] == 0,
          "settings v2: a v1 blob reads with no images");
    s.image[0] = 19;
    n = persist_encode_settings(&s, b, sizeof(b));
    CHECK(persist_decode_settings(b, n, &s2) == PERSIST_OK && s2.image[0] == 0 && s2.image[1] == 18,
          "settings v2: an image number above 18 is clamped to 0 (the colour), never wiped");
    s.image[0] = 1;
    n = persist_encode_settings(&s, b, sizeof(b));
    b[1] = 1;   // v1 with a 14-byte payload: wrong format
    uint32_t c = persist_crc32(0, b, n - 4);
    b[n - 4] = (uint8_t)c; b[n - 3] = (uint8_t)(c >> 8); b[n - 2] = (uint8_t)(c >> 16); b[n - 1] = (uint8_t)(c >> 24);
    CHECK(persist_decode_settings(b, n, &s2) == PERSIST_ERR_FORMAT, "settings v2: a v1 header on a 14 B payload -> format");
    b[1] = 3;
    CHECK(persist_decode_settings(b, n, &s2) == PERSIST_ERR_VERSION, "settings v2: version 3 -> version (defaults)");
}

void test_phase4_all(void)
{
    test_format();
    test_upload();
    test_settings_v2();
}

// host_tests.exe --slot-check FILE: the firmware's check of an upload body (115,264 B) or a slot image (0x1E000 B).
int host_slot_check(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        printf("{\"ok\":false,\"why\":\"open\"}\n");
        return 1;
    }
    static uint8_t b[IMGSLOT_STRIDE + 1];
    size_t n = fread(b, 1, sizeof(b), f);
    fclose(f);
    const uint8_t *pix;
    if (n == IMGSLOT_UPLOAD_LEN) {
        pix = b + IMGSLOT_HDR_LEN;
    } else if (n == IMGSLOT_STRIDE) {
        pix = b + IMGSLOT_PIX_OFFSET;
    } else {
        printf("{\"ok\":false,\"why\":\"length %u\"}\n", (unsigned)n);
        return 1;
    }
    imgslot_hdr_t h;
    imgslot_err_t e = imgslot_decode(b, IMGSLOT_HDR_LEN, &h);
    if (e == IMGSLOT_OK) {
        e = imgslot_check_pixels(&h, pix, IMGSLOT_PIX_LEN);
    }
    printf("{\"ok\":%s,\"why\":\"%s\"}\n", e == IMGSLOT_OK ? "true" : "false", imgslot_err_name(e));
    return e == IMGSLOT_OK ? 0 : 1;
}
