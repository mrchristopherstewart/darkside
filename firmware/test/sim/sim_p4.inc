// Phase 4 simulator checks (included by sim_main.c after its helpers). The real images.c, imgslot.c and imgupload.c
// run over sim_flash.c's RAM `images` partition; Wi-Fi mode is sim_wifi.c (no radio). Every check name starts "P4 ".
// LP_SIM_IMAGES=<dir>: slotNN.bin files (tools/make_slot_image.py) are loaded first; each loaded slot gets preview
// dumps "p4-owner-slotNN-*" (1P 30, 2P 30/30 with the same image, 2P with slot 2 on the right).
#include "imgupload.h"
#include "images.h"
#include "sim_flash.h"
#include "sim_wifi.h"
#include "src/extra/libs/qrcode/qrcodegen.h"
#include "display.h"    // DISPLAY_LOWMEM_LINES (Phase 4.1)
#include "drawbuf.h"

#define P4_SLOT 9        // slot index 9 = "IMAGE 10": the simulator's own test image
#define P4_SLOT_B 10     // a second one (2P with two images)

static uint8_t s_p4_body[IMGSLOT_UPLOAD_LEN], s_p4_body_b[IMGSLOT_UPLOAD_LEN];
static int s_p4_owner;

static void p4_boot_load(void)   // before ui_start: the slot files, as if written to flash before the boot
{
    const char *dir = getenv("LP_SIM_IMAGES");
    if (dir) {
        s_p4_owner = sim_flash_load_dir(dir);
        printf("P4: %d slot files loaded from %s\n", s_p4_owner, dir);
    }
}

static uint16_t p4_img_px(const uint8_t *pix, int x, int y)
{
    return (uint16_t)(pix[(y * 240 + x) * 2] << 8 | pix[(y * 240 + x) * 2 + 1]);
}

// A test image as the phone page would make it: bars and a grid, rows 24..215 darkened to the band (by halving),
// band_rgb void, black outside the circle. Not the page's exact band (tools/test_web_convert.py checks that); the
// firmware only needs a valid slot with known pixels.
static void p4_make_body(uint8_t *body, int variant, const char *name)
{
    uint8_t *pix = body + IMGSLOT_HDR_LEN;
    for (int y = 0; y < 240; y++) {
        for (int x = 0; x < 240; x++) {
            int r = variant ? (x * 31 / 239) : ((x / 40) & 1 ? 31 : 6), g = variant ? 20 : (y * 63 / 239);
            int b = variant ? (31 - x * 31 / 239) : ((y / 40) & 1 ? 28 : 4);
            if (x % 40 == 0 || y % 40 == 0) {
                r = 31; g = 63; b = 31;   // white grid lines (outside the band they stay white)
            }
            if (y >= IMGSLOT_BAND_Y0 && y <= IMGSLOT_BAND_Y1) {
                r /= 4; g /= 4; b /= 4;
            }
            int dx = 2 * x + 1 - 240, dy = 2 * y + 1 - 240;
            uint16_t v = dx * dx + dy * dy > 240 * 240 ? 0 : (uint16_t)(r << 11 | g << 5 | b);
            pix[(y * 240 + x) * 2] = (uint8_t)(v >> 8);
            pix[(y * 240 + x) * 2 + 1] = (uint8_t)v;
        }
    }
    imgslot_hdr_t h = { IMGSLOT_BAND_Y0, IMGSLOT_BAND_Y1, (uint16_t)(variant ? 0 : IMGSLOT_FLAG_SHADOW), 0x05070D, imgslot_crc32(0, pix, IMGSLOT_PIX_LEN), { 0 } };
    snprintf(h.name, sizeof(h.name), "%s", name);
    imgslot_encode(&h, body);
}

// Upload a body through the firmware's own path (imgupload over images_flash_ops), in chunks of 1,000 bytes.
static imgup_err_t p4_upload(int slot, const uint8_t *body, uint32_t len)
{
    const imgup_flash_t *fl = images_flash_ops();
    if (fl == NULL || !images_write_begin(slot)) {
        return IMGUP_ERR_STATE;
    }
    static imgupload_t u;
    static uint8_t buf[4096];
    imgupload_init(&u, fl);
    imgup_err_t e = imgupload_begin(&u, slot, len);
    for (uint32_t pos = 0; e == IMGUP_OK && pos < len; pos += 1000) {
        e = imgupload_feed(&u, body + pos, len - pos < 1000 ? len - pos : 1000);
    }
    if (e == IMGUP_OK) {
        e = imgupload_finish(&u, buf, sizeof(buf));
    }
    images_write_end(slot);
    return e;
}

static void p4_counter(int players, int img1, int img2, int life1, int life2)
{
    if (G()->players != players) {
        app_toggle_players();
    }
    app_set_image(0, img1);
    app_set_image(1, img2);
    set_life_direct(0, life1);
    set_life_direct(1, life2);
    ui_show_screen("counter");
    run_ms(1600);   // no chip
    frame();
}

// The digit-coloured pixels (exactly the digit colour) inside a box: the same set over an image as over a colour
// means the number's fully covered pixels are untouched by the image (only its anti-aliased edges blend).
static int p4_digit_mask_diff(const uint8_t *a, const uint8_t *b, const int16_t *ink, uint16_t digit)
{
    int diff = 0;
    for (int y = ink[1]; y <= ink[3]; y++) {
        for (int x = ink[0]; x <= ink[2]; x++) {
            uint16_t va = (uint16_t)(a[(y * 240 + x) * 2] << 8 | a[(y * 240 + x) * 2 + 1]);
            uint16_t vb = (uint16_t)(b[(y * 240 + x) * 2] << 8 | b[(y * 240 + x) * 2 + 1]);
            diff += (va == digit) != (vb == digit);
        }
    }
    return diff;
}

// The QR modules on the screen against qrcodegen's own encoding of the expected text.
static int p4_qr_mismatch(const char *text, int *size)
{
    static uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(6)], tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(6)];
    if (!qrcodegen_encodeText(text, tmp, qr, qrcodegen_Ecc_LOW, 1, 6, qrcodegen_Mask_AUTO, true)) {
        return -1;
    }
    int n = qrcodegen_getSize(qr), plate = (n + 4) * 3, x0 = 120 - plate / 2, y0 = 36 + (99 - plate) / 2, bad = 0;
    *size = n;
    frame();
    for (int y = 0; y < n; y++) {
        for (int x = 0; x < n; x++) {
            uint16_t v = px(x0 + 6 + x * 3 + 1, y0 + 6 + y * 3 + 1);   // the module's middle pixel
            bool dark = v == rgb565(TH_INK);
            bad += dark != qrcodegen_getModule(qr, x, y);
        }
    }
    for (int k = 0; k < plate; k++) {   // the quiet zone's outer ring is white
        bad += px(x0 + k, y0) != 0xFFFF;
        bad += px(x0, y0 + k) != 0xFFFF;
    }
    return bad;
}

// ---------- Phase 4.1, D7.1: Wi-Fi mode's small draw buffer (drawbuf.c, as display_lowmem() swaps it on the device) ----------
static void *s_db_mine[8];   // the buffers this file allocated (the boot pair is main()'s static arrays: never freed)
static bool s_db_fail;       // the next allocation fails
static void *p4_db_alloc(size_t n)
{
    void *p = s_db_fail ? NULL : malloc(n);
    for (int i = 0; p && i < 8; i++) {
        if (!s_db_mine[i]) {
            s_db_mine[i] = p;
            break;
        }
    }
    return p;
}
static void p4_db_release(void *p)
{
    for (int i = 0; i < 8; i++) {
        if (s_db_mine[i] == p) {
            s_db_mine[i] = NULL;
            free(p);
        }
    }
}
static const drawbuf_mem_t s_db_mem = { p4_db_alloc, p4_db_release };

static int p4_frame_diff(const uint8_t *ref)
{
    frame();
    int d = 0;
    for (size_t i = 0; i < sizeof(s_fb); i += 2) {
        d += memcmp(s_fb + i, ref + i, 2) != 0;
    }
    return d;
}

static void p4_lowmem_checks(void)
{
    lv_disp_drv_t *drv = lv_disp_get_default()->driver;
    static uint8_t ref[240 * 240 * 2];
    const uint32_t small = 240 * DISPLAY_LOWMEM_LINES, normal = 240 * BOARD_LCD_DRAW_LINES;
    // the boot pair (static) -> a malloc'd normal pair, so the heap can be measured
    check(drawbuf_swap(drv, normal, true, &s_db_mem) && drv->draw_buf->buf2 != NULL,
          "P4.1 lowmem: the normal pair (2 x %u px) allocated", (unsigned)normal);
    struct mallinfo m0 = mallinfo();
    static const struct { int clients, slot, pct; const char *qr, *name; } st[] = {
        { 0, 0, 0, "WIFI:T:WPA;S:Darkside-1A2B;P:abc-DEF-234;;", "p4-lowmem-wifi-join" },
        { 1, 0, 0, "http://192.168.4.1/", "p4-lowmem-wifi-url" },
        { 1, 10, 45, NULL, "p4-lowmem-wifi-receiving" },
    };
    wifi_mode_start(0);
    ui_show_screen("wifi");
    for (size_t k = 0; k < sizeof(st) / sizeof(st[0]); k++) {
        sim_wifi_set(WIFI_ON, st[k].clients, st[k].slot, st[k].pct, NULL);
        run_ms(300);
        frame();
        memcpy(ref, s_fb, sizeof(ref));   // the normal buffers' frame
        bool ok = drawbuf_swap(drv, small, false, &s_db_mem);
        struct mallinfo m1 = mallinfo();
        long freed = (long)m0.uordblks - (long)m1.uordblks;
        check(ok && drv->draw_buf->buf2 == NULL && drv->draw_buf->size == small && freed >= 33600 && freed < 33600 + 256,
              "P4.1 lowmem %s: one %u-px buffer; %ld B freed (2 x 19,200 - 4,800 = 33,600)", st[k].name,
              (unsigned)small, freed);
        int d = p4_frame_diff(ref);
        dump(st[k].name);
        check(d == 0 && s_strip == 240 / DISPLAY_LOWMEM_LINES, "P4.1 lowmem %s: the same pixels as with the normal "
              "buffers (%d px differ), in %d strips of %d lines", st[k].name, d, s_strip, DISPLAY_LOWMEM_LINES);
        if (st[k].qr) {
            int qn = 0, qb = p4_qr_mismatch(st[k].qr, &qn);
            check(qb == 0, "P4.1 lowmem %s: the QR reads right (%d px off)", st[k].name, qb);
        }
        check(drawbuf_swap(drv, normal, true, &s_db_mem) && drv->draw_buf->buf2 != NULL && p4_frame_diff(ref) == 0,
              "P4.1 lowmem %s: the normal pair back, the same pixels", st[k].name);
    }
    // a failed allocation changes nothing: the buffers in use stay and still draw
    lv_disp_draw_buf_t before = *drv->draw_buf;
    s_db_fail = true;
    bool ok = drawbuf_swap(drv, small, false, &s_db_mem);
    s_db_fail = false;
    check(!ok && drv->draw_buf->buf1 == before.buf1 && drv->draw_buf->buf2 == before.buf2 &&
          drv->draw_buf->size == before.size && p4_frame_diff(ref) == 0,
          "P4.1 lowmem: a failed allocation keeps the buffers in use (and they still draw)");
    check(!drawbuf_swap(drv, 239, false, &s_db_mem) && !drawbuf_swap(NULL, small, false, &s_db_mem),
          "P4.1 lowmem: refused for less than one row, or no driver");
    drv->draw_buf->flushing = 1;
    check(!drawbuf_swap(drv, small, false, &s_db_mem), "P4.1 lowmem: refused while a flush is in flight");
    drv->draw_buf->flushing = 0;
    // leaving Wi-Fi mode: the normal pair is in use, the counter draws as before
    sim_wifi_set(WIFI_OFF, 0, 0, 0, "DONE");
    run_ms(300);
    ui_show_screen("counter");
    run_ms(300);
    frame();
    memcpy(ref, s_fb, sizeof(ref));
    check(drawbuf_swap(drv, small, false, &s_db_mem) && p4_frame_diff(ref) == 0 &&
          drawbuf_swap(drv, normal, true, &s_db_mem) && p4_frame_diff(ref) == 0,
          "P4.1 lowmem: the counter draws the same through the small buffer and after the swap back");
    struct mallinfo m2 = mallinfo();
    check(m2.uordblks == m0.uordblks, "P4.1 lowmem: no leak after all the swaps (%d -> %d B)", (int)m0.uordblks,
          (int)m2.uordblks);
}

static void p4_tests(void)
{
    static uint8_t ref[240 * 240 * 2];
    settings_t keep = *S();
    int owner = s_p4_owner;   // loaded at "boot" (main), as flash.ps1 preloads them before the app starts
    int shadow_default = devcmd_ui_img_shadow();   // Phase 4.4: UI_SHADOW_PX (0), restored after each shadow test
    check(images_init() && images_init(), "P4 images: the partition found at 0x1E0000 / 0x220000 and mapped");
    check(images_state(P4_SLOT) == IMG_EMPTY && images_pixels(P4_SLOT) == NULL, "P4 images: an erased slot is empty");

    // ----- the firmware's upload path into the RAM partition -----
    p4_make_body(s_p4_body, 0, "Test bars");
    p4_make_body(s_p4_body_b, 1, "Test ramp");
    {   // for tools\scripts\check_p4.py (tools	est_phase4.ps1 checks the dumps against it)
        char path[600];
        snprintf(path, sizeof(path), "%s/p4-slot10.lpim", s_out);
        FILE *f = fopen(path, "wb");
        if (f) {
            fwrite(s_p4_body, 1, sizeof(s_p4_body), f);
            fclose(f);
        }
    }
    uint32_t g0 = images_generation();
    long er0 = sim_flash_erases, oor0 = sim_flash_out_of_range;
    check(p4_upload(P4_SLOT, s_p4_body, IMGSLOT_UPLOAD_LEN) == IMGUP_OK && images_state(P4_SLOT) == IMG_VALID &&
          images_generation() != g0 && sim_flash_erases == er0 + 1,
          "P4 upload: a good body through imgupload -> valid slot 10, generation bumped, one erase (the slot)");
    check(p4_upload(P4_SLOT_B, s_p4_body_b, IMGSLOT_UPLOAD_LEN) == IMGUP_OK && images_state(P4_SLOT_B) == IMG_VALID,
          "P4 upload: a second image -> slot 11 valid");
    static uint8_t bad[IMGSLOT_UPLOAD_LEN];
    memcpy(bad, s_p4_body, sizeof(bad));
    bad[5] = 7;   // a bad header (format): refused before anything is erased
    er0 = sim_flash_erases;
    check(p4_upload(P4_SLOT, bad, IMGSLOT_UPLOAD_LEN) == IMGUP_ERR_HEADER && sim_flash_erases == er0 &&
          images_state(P4_SLOT) == IMG_VALID, "P4 upload: a bad header is refused and slot 10 keeps its image");
    memcpy(bad, s_p4_body, sizeof(bad));
    bad[IMGSLOT_HDR_LEN + 5000] ^= 0x10;   // a pixel that doesn't match the CRC: the slot ends empty, never half-new
    check(p4_upload(12, bad, IMGSLOT_UPLOAD_LEN) == IMGUP_ERR_CRC && images_state(12) == IMG_EMPTY,
          "P4 upload: a pixel CRC mismatch leaves the slot empty (header never written)");
    check(p4_upload(12, s_p4_body, IMGSLOT_UPLOAD_LEN - 1) == IMGUP_ERR_LENGTH && p4_upload(18, s_p4_body,
          IMGSLOT_UPLOAD_LEN) != IMGUP_OK && sim_flash_out_of_range == oor0,
          "P4 upload: a short body and slot index 18 are refused; nothing reached outside the partition");
    // a corrupt pixel in flash (a bit flip after a good write): the slot becomes invalid once revalidated
    sim_flash_raw()[imgslot_offset(13) + 0] = 0;
    images_write_end(13);   // the slot was validated (empty) by the colour roller earlier: forget that, as a write does
    check(images_state(13) == IMG_INVALID, "P4 images: a slot with garbage in its header is invalid");
    char js[2600];
    images_json(js, sizeof(js));
    check(strstr(js, "{\"slot\":10,\"state\":\"valid\",\"name\":\"Test bars\",\"band\":[24,215],\"band_rgb\":\"05070D\"") &&
          strstr(js, "{\"slot\":14,\"state\":\"invalid\",\"why\":\"magic\"}") && strstr(js, "{\"slot\":1,"),
          "P4 images json: valid, empty and invalid slots reported");

    // ----- 1P over an image: the image outside the ink, white digits (band void), plates opaque -----
    const uint8_t *pix = images_pixels(P4_SLOT);
    p4_counter(1, 0, 0, 30, 30);
    app_set_color(0, 0x070A14);
    frame();
    memcpy(ref, s_fb, sizeof(ref));   // 30 on VOID (the colour)
    p4_counter(1, P4_SLOT + 1, 0, 30, 30);
    check(px(120, 8) == p4_img_px(pix, 120, 8) && px(10, 120) == p4_img_px(pix, 10, 120) &&
          px(230, 200) == p4_img_px(pix, 230, 200), "P4 1P image: pixels outside the number are the image's");
    const cl_geom_t *g30 = cl_geom(CL_1P, CL_DD);
    int md = p4_digit_mask_diff(ref, s_fb, g30->ink, 0xFFFF);
    check(md == 0 && count(g30->ink[0], g30->ink[2], g30->ink[1], g30->ink[3], 0xFFFFFF) > 3000,
          "P4 1P image: the number's fully covered pixels are white and the same as over a colour (%d differ)", md);
    check(strstr(boxes(), "\"image\":[10,0],\"plates_opaque\":true") && strstr(boxes(), "\"digit\":\"FFFFFF\""),
          "P4 1P image: ui-boxes reports the image, opaque plates and white digits: %s", boxes());
    dump("p4-counter-1p-image-30");
    {   // the owner's drop shadow (slot 10 carries IMGSLOT_FLAG_SHADOW): void pixels (the shadow colour under white
        // digits; the test image has none) in the ink box grown by the offset; none with `set imgshadow 0`
        devcmd_ui_set_img_shadow(3);   // Phase 4.4: the default is 0 (C2-FALLBACK); the shadow code, when asked for
        frame();
        int sh = count(g30->ink[0], g30->ink[2] + 3, g30->ink[1], g30->ink[3] + 3, TH_VOID);
        bool rep3 = strstr(boxes(), "\"shadow\":[3,0]") != NULL;
        devcmd_ui_set_img_shadow(0);
        frame();
        int sh0 = count(g30->ink[0], g30->ink[2] + 3, g30->ink[1], g30->ink[3] + 3, TH_VOID);
        bool rep0 = strstr(boxes(), "\"shadow\":[0,0]") != NULL;
        devcmd_ui_set_img_shadow(3);
        frame();
        check(sh > 1000 && sh0 == 0 && rep3 && rep0 && p4_digit_mask_diff(ref, s_fb, g30->ink, 0xFFFF) == 0,
              "P4 shadow: %d void shadow pixels under the white 30 (0 with imgshadow 0: %d); the digits unchanged", sh, sh0);
        dump("p4-counter-1p-image-30-shadow");
        // the second test slot has no shadow flag: no shadow there
        p4_counter(1, P4_SLOT_B + 1, 0, 30, 30);
        check(count(g30->ink[0], g30->ink[2] + 3, g30->ink[1], g30->ink[3] + 3, TH_VOID) == 0 &&
              strstr(boxes(), "\"shadow\":[0,0]") != NULL, "P4 shadow: none on an image without the flag");
        // a light image (band colour bright): ink digits, and a white shadow (the other colour, by contrast)
        static uint8_t lb[IMGSLOT_UPLOAD_LEN];
        uint8_t *lp = lb + IMGSLOT_HDR_LEN;
        for (int i = 0; i < 240 * 240; i++) {
            uint16_t v = (uint16_t)(0xE71C | (i & 3));   // near-white, a little varied (never pure white)
            lp[2 * i] = (uint8_t)(v >> 8);
            lp[2 * i + 1] = (uint8_t)v;
        }
        imgslot_hdr_t lh = { IMGSLOT_NO_BAND, IMGSLOT_NO_BAND, IMGSLOT_FLAG_SHADOW, 0xE8E2D0,
                             imgslot_crc32(0, lp, IMGSLOT_PIX_LEN), "Light" };
        imgslot_encode(&lh, lb);
        check(p4_upload(15, lb, IMGSLOT_UPLOAD_LEN) == IMGUP_OK, "P4 shadow: a light test image in slot 16");
        p4_counter(1, 16, 0, 30, 30);
        int wsh = count(g30->ink[0], g30->ink[2] + 3, g30->ink[1], g30->ink[3] + 3, 0xFFFFFF);
        int ink = count(g30->ink[0], g30->ink[2], g30->ink[1], g30->ink[3], 0x070A14);
        check(wsh > 1000 && ink > 3000 && strstr(boxes(), "\"digit\":\"070A14\"") != NULL,
              "P4 shadow on a light image: ink digits (%d px) with a white shadow (%d px)", ink, wsh);
        dump("p4-counter-1p-light-image-ink-shadow");
        imgslot_delete(images_flash_ops(), 15);
        images_write_end(15);
        devcmd_ui_set_img_shadow(shadow_default);   // Phase 4.4: the default again
        p4_counter(1, P4_SLOT + 1, 0, 30, 30);
    }
    // the number-box check over the image, every class: the same digit pixels as over a colour
    static const int vals[] = { 6, 88, 444, -9, -44, -888 };
    int nbad = 0;
    for (size_t i = 0; i < sizeof(vals) / sizeof(vals[0]); i++) {
        p4_counter(1, 0, 0, vals[i], 0);
        frame();
        memcpy(ref, s_fb, sizeof(ref));
        p4_counter(1, P4_SLOT + 1, 0, vals[i], 0);
        const cl_geom_t *g = cl_geom(CL_1P, cl_class_of(vals[i]));
        int d = p4_digit_mask_diff(ref, s_fb, g->ink, 0xFFFF);
        if (d) {
            nbad++;
            printf("  P4 %d: %d digit pixels differ\n", vals[i], d);
        }
    }
    check(nbad == 0, "P4 number box over an image: 6 classes, digit pixels identical to the colour background");
    // the timer pill and the battery plate opaque over the image; the chip goes without a fade
    app_set_show_battery(true);
    app_timer_enable(true);
    tap(120, 60);
    frame();
    cl_box_t bb = cl_battery_box();
    int bpx = 0, bvoid = 0;
    for (int y = bb.y + 2; y < bb.y + bb.h - 2; y++) {
        for (int x = bb.x + 2; x < bb.x + bb.w - 2; x++) {
            bpx++;
            bvoid += px(x, y) == rgb565(TH_VOID);
        }
    }
    check(strstr(boxes(), "\"chip\":{\"visible\":true") && bvoid > 50,
          "P4 plates over an image: the battery plate's background is opaque void (%d of %d inner px; segments the rest)",
          bvoid, bpx);
    dump("p4-counter-1p-image-chip-timer-battery");
    run_ms(1250);   // past the chip's 1.2 s: over an image it goes at once
    check(strstr(boxes(), "\"chip\":{\"visible\":false") != NULL, "P4 chip over an image: hidden at 1.25 s (no fade)");
    app_set_show_battery(false);
    app_timer_enable(false);

    // ----- 2P: one image across both halves; different images: each half shows its image's middle -----
    p4_counter(2, P4_SLOT + 1, P4_SLOT + 1, 30, 30);
    check(px(60, 8) == p4_img_px(pix, 60, 8) && px(180, 8) == p4_img_px(pix, 180, 8) && px(119, 8) == rgb565(TH_VOID),
          "P4 2P same image: one image across both halves (and the seam)");
    dump("p4-counter-2p-image-30-30");
    const uint8_t *pixb = images_pixels(P4_SLOT_B);
    p4_counter(2, P4_SLOT + 1, P4_SLOT_B + 1, 30, 30);
    check(px(20, 30) == p4_img_px(pix, 80, 30) && px(200, 30) == p4_img_px(pixb, 140, 30),
          "P4 2P two images: P1 shows columns 60..179 of its image, P2 of its own");
    dump("p4-counter-2p-two-images");
    p4_counter(2, P4_SLOT + 1, 0, 30, 30);
    app_set_color(1, 0x10FF00);
    frame();
    check(px(20, 30) == p4_img_px(pix, 80, 30) && px(200, 30) == rgb565(0x10FF00) &&
          strstr(boxes(), "\"digit\":\"070A14\""), "P4 2P image and colour: P1 the image, P2 #10FF00 with ink digits");
    dump("p4-counter-2p-image-and-colour");

    // ----- partial redraw == full redraw with images (Phase 4 carry-forward 9) -----
    int pbad = 0;
    unsigned seed = 777;
    static const int pv[] = { 0, 5, 6, 9, 10, 66, 99, 100, 444, -1, -9, -10, -99, -100, -888 };
    static uint8_t part[240 * 240 * 2];
    for (int i = 0; i < 400; i++) {
        seed = seed * 1103515245u + 12345u;
        unsigned r = (seed >> 8) % 100;
        int p = G()->players == 2 ? (int)((seed >> 4) & 1) : 0;
        if (r < 40) {
            app_set_life(p, pv[(seed >> 12) % 15]);
        } else if (r < 80) {
            app_tap(p ? 180 : (G()->players == 2 ? 60 : 120), (seed >> 3) & 1 ? 60 : 180);
        } else if (r < 90) {
            int k = (seed >> 12) % 5;
            if (k == 4) {
                devcmd_ui_set_img_shadow((int)((seed >> 16) % 5));   // the shadow offset 0..4 changing too
            } else {
                app_set_image(p, k == 0 ? 0 : k == 1 ? P4_SLOT + 1 : k == 2 ? P4_SLOT_B + 1 : 14);   // 14: invalid
            }
        } else if (r < 95) {
            app_toggle_players();
        } else {
            lv_tick_inc(1300);
        }
        run_ms(40);
        lv_refr_now(NULL);
        memcpy(part, s_fb, sizeof(part));
        frame();
        if (memcmp(part, s_fb, sizeof(part)) != 0) {
            pbad++;
        }
    }
    devcmd_ui_set_img_shadow(shadow_default);   // Phase 4.4: the default (0), not 3
    check(pbad == 0, "P4 partial redraw == full redraw over images: 400 random changes (images on, off, swapped, "
          "an invalid slot, the shadow offset 0..4, 1P/2P), %d differ", pbad);
    // the A13 fallback "opaque plate" (devcmd set imgplate 1): void inside the number's ink box, the image outside;
    // partial redraws still exact
    p4_counter(1, P4_SLOT + 1, 0, 30, 30);
    devcmd_ui_set_img_plate(true);
    frame();
    int pv_void = px(25, 120) == rgb565(TH_VOID) && px(120, 8) == p4_img_px(pix, 120, 8);   // 1P dd ink x 23..215
    int pb2 = 0;
    for (int i = 0; i < 150; i++) {
        seed = seed * 1103515245u + 12345u;
        if ((seed >> 8) % 3 == 0) {
            app_toggle_players();
        }
        app_set_life((seed >> 4) & 1 && G()->players == 2 ? 1 : 0, pv[(seed >> 12) % 15]);
        app_set_image((seed >> 5) & 1, (seed >> 9) % 3 == 0 ? 0 : P4_SLOT + 1);
        run_ms(40);
        lv_refr_now(NULL);
        memcpy(part, s_fb, sizeof(part));
        frame();
        pb2 += memcmp(part, s_fb, sizeof(part)) != 0;
    }
    check(pv_void && pb2 == 0 && strstr(boxes(), "\"img_plate\":true") != NULL,
          "P4 opaque-plate fallback: void in the ink box, the image outside; 150 random changes, partial == full (%d differ)",
          pb2);
    p4_counter(1, P4_SLOT + 1, 0, 30, 30);
    dump("p4-counter-1p-image-plate-fallback");
    devcmd_ui_set_img_plate(false);
    app_set_image(0, 0);
    app_set_image(1, 0);
    if (G()->players != 1) {
        app_toggle_players();
    }

    // ----- the colour roller: image slots after the colours, the live preview, applied at once -----
    app_set_color(0, 0xAC00FF);
    ui_show_screen("colours");
    run_ms(30);
    tap(50, 120);   // previous from VIOLET (palette 7): ... go round backwards to the last entry
    int steps = 0;
    while (S()->image[0] == 0 && steps < 30) {
        tap(50, 120);
        steps++;
    }
    check(S()->image[0] == P4_SLOT_B + 1, "P4 roller: going back from the colours reaches the last image slot (11) "
          "(%d steps)", steps);
    tap(50, 120);
    check(S()->image[0] == P4_SLOT + 1, "P4 roller: then slot 10");
    dump("p4-colours-1p-image");
    check(strstr(boxes(), "\"screen\":\"colours\"") != NULL, "P4 roller: on the colour screen");
    tap(190, 120);
    tap(190, 120);   // forward past the last image: back to the first colour, image cleared
    check(S()->image[0] == 0 && cl_palette_index(S()->color[0]) == 0, "P4 roller: forward past the images wraps to the "
          "first colour and clears the image (#%06X)", (unsigned)S()->color[0]);
    tap(120, 50);   // DONE
    app_set_color(0, keep.color[0]);

    // ----- the Wi-Fi screen -----
    ui_show_screen("settings");
    run_ms(30);
    int st0 = sim_wifi_starts;
    tap(59, 154);   // WI-FI (240 degrees)
    run_ms(300);
    check(screen_is("wifi") && sim_wifi_starts == st0 + 1, "P4 settings: WI-FI starts Wi-Fi mode and opens its screen");
    int qn = 0;
    int qb = p4_qr_mismatch("WIFI:T:WPA;S:Darkside-1A2B;P:abc-DEF-234;;", &qn);
    check(qb == 0 && qn == 29, "P4 wifi: the join QR on screen is the Wi-Fi QR of the SSID and password (version %d, "
          "%d px off)", (qn - 17) / 4, qb);
    dump("p4-wifi-join");
    sim_wifi_set(WIFI_ON, 1, 0, 0, NULL);
    run_ms(300);
    qb = p4_qr_mismatch("http://192.168.4.1/", &qn);
    check(qb == 0, "P4 wifi: a phone joined -> the QR is the page's address (%d modules, %d px off)", qn, qb);
    dump("p4-wifi-url");
    sim_wifi_set(WIFI_ON, 1, 10, 45, NULL);
    run_ms(300);
    dump("p4-wifi-receiving");
    run_ms(21000);
    check(screen_is("wifi"), "P4 wifi: no 20 s menu timeout on the Wi-Fi screen (Wi-Fi mode has its own)");
    {   // the DONE wedge's text on its wedge (as the dial check, but named P4)
        double worst = 0;
        int lx, ly, out;
        th_pt(77, 180, &lx, &ly);
        out = text_outside(TH_LABEL, 1, lx, ly + 14, "DONE", 180, &worst);
        check(out == 0, "P4 wifi: DONE wholly on its wedge (%d px out)", out);
    }
    int sp0 = sim_wifi_stops;
    tap(120, 190);   // DONE
    run_ms(300);
    check(screen_is("settings") && sim_wifi_stops == sp0 + 1, "P4 wifi: DONE ends Wi-Fi mode and goes to Settings");
    tap(59, 154);
    run_ms(300);
    sim_wifi_set(WIFI_OFF, 0, 0, 0, "idle timeout");
    run_ms(300);
    check(screen_is("counter"), "P4 wifi: ended by itself (idle timeout) -> back to the counter");
    ui_show_screen("wifi");
    run_ms(300);
    dump("p4-wifi-off");
    check(screen_is("wifi") && sim_wifi_starts == st0 + 2, "P4 wifi: showing the screen does not start Wi-Fi");
    ui_show_screen("counter");
    p4_lowmem_checks();
    ui_show_screen("counter");

    // ----- the owner's slots (LP_SIM_IMAGES): previews as the puck shows them -----
    // Phase 4.4: drawn with the 3 px shadow asked for (slots 1-4 carry the flag; tools\test_phase4.ps1 checks it), then
    // the default again
    devcmd_ui_set_img_shadow(3);
    for (int s = 0; s < IMGSLOT_COUNT && owner; s++) {
        if (s == P4_SLOT || s == P4_SLOT_B || images_state(s) != IMG_VALID) {
            continue;
        }
        static const int pvals[] = { 30, 6, -9, 444 };   // the orchestrator's preview set
        for (int k = 0; k < 4; k++) {
            char nm[64], vs[16];
            snprintf(vs, sizeof(vs), "%s%d", pvals[k] < 0 ? "m" : "", abs(pvals[k]));
            p4_counter(1, s + 1, 0, pvals[k], pvals[k]);
            snprintf(nm, sizeof(nm), "p4-owner-slot%02d-1p-%s", s + 1, vs);
            dump(nm);
            p4_counter(2, s + 1, s + 1, pvals[k], pvals[k]);
            snprintf(nm, sizeof(nm), "p4-owner-slot%02d-2p-%s", s + 1, vs);
            dump(nm);
        }
    }
    devcmd_ui_set_img_shadow(shadow_default);
    // Phase 4.4 (D11, E4): at the end, a flagged slot (the owner's slot 1) in 1P at 30 with the default: no shadow
    // (tools\test_phase4_4.ps1 checks the dump with check_p4.py shadow ... on, which must fail)
    if (owner && images_state(0) == IMG_VALID) {
        p4_counter(1, 1, 0, 30, 30);
        check(shadow_default == 0 && strstr(boxes(), "\"shadow\":[0,0]") != NULL,
              "P4.4 shadow default: the flagged slot 1 draws without a shadow at the end of the run (default %d)",
              shadow_default);
        dump("p44-default-slot01-1p-30");
    }
    p4_counter(1, 0, 0, 0, 0);
    app_set_color(0, keep.color[0]);
    app_set_color(1, keep.color[1]);
    app_set_image(0, keep.image[0]);
    app_set_image(1, keep.image[1]);
    app_reset();
}
