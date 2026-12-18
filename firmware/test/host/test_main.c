// Host unit tests for the pure logic: backlight gamma table, battery maths, the screen-dump line framing, and (in
// test_phase2b.c) the Phase 2b game, input, settings, blob, save, auto-off and import code.
// Build and run with run.ps1 (Cygwin gcc).
//   host_tests.exe                         run the tests
//   host_tests.exe --sd-encode IN OUT      encode a raw 240x240 RGB565BE frame (115200 B) as the firmware's dump
//                                          lines (12 strips of 240x20, as LVGL flushes a full frame), for
//                                          tools/test_screendump.py
//   host_tests.exe --import-stock GS DIR   map a stock game_state blob (72 B) to our settings.bin and game.bin in
//                                          DIR, with the firmware's blob code (tools/make_nvs_import.py)
//   host_tests.exe --blob-decode KIND F    decode one of our blobs (settings|game|hist|qol) with the firmware's code
//   host_tests.exe --brightness-table      print the stock -> perceived brightness mapping
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "bl_gamma.h"
#include "battery_math.h"
#include "screendump_fmt.h"
#include "test_phase2b.h"

void test_store_all(void);   // test_store.c (G1: bounded lock waits in store_flush)
void test_power_all(void);   // test_power.c (carry-forward 26: the wake race)
void test_phase3_all(void);  // test_phase3.c (counter geometry, colours, touch targets, Timer steppers)
void test_phase4_all(void);  // test_phase4.c (image slots, the upload state machine, settings v2)
void test_phase4_1_all(void); // test_phase4_1.c (the captive DNS answer, the AP channel, web.c's redirect and Host rule)
void test_phase4_3_all(void); // test_phase4_3.c (the portal's hybrid validation, the DNS policy, the server's sessions)
void test_phase4_4_all(void); // test_phase4_4.c (the open portal, the gz page, the heap guard, the hint, the CHANNEL step)
void test_phase5_1_all(void); // test_phase5_1.c (bursts, undo, the History rows, the coin)
void test_phase5_0_all(void); // test_phase5_0.c (the heap guard at 67,584, the probe counters, the Set Life burst)
void test_phase5_2_all(void); // test_phase5_2.c (the timer-end alert's flash phase, the one-shot end, the boot fixup)
void test_phase5_3_all(void); // test_phase5_3.c (the qol blob, the derived mode, batt_ui, the fakes and the cut-off)
void test_phase5_4_all(void); // test_phase5_4.c (the percent fix, autodim, bl_ctl, the qol bit, the touch swallow)
void test_r2_all(void);       // test_r2.c (R2: the blob layouts and damage, battery maths over the range, uploads)
int host_slot_check(const char *path);

static int s_fail, s_pass;

// The same counting as CHECK, for the other test files (test_phase2b.c).
int host_check(int cond, const char *file, int line, const char *fmt, ...)
{
    if (cond) {
        s_pass++;
        return 1;
    }
    s_fail++;
    printf("FAIL %s:%d: ", file, line);
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    return 0;
}

#define CHECK(cond, ...) do { \
        if (cond) { s_pass++; } else { s_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__); printf("\n"); } \
    } while (0)

static void test_gamma(void)
{
    // Every entry equals round(1023 * (p/100)^2.2).
    for (int p = BL_GAMMA_MIN_PCT; p <= BL_GAMMA_MAX_PCT; p++) {
        int want = (int)lround(1023.0 * pow(p / 100.0, 2.2));
        CHECK(bl_gamma_duty(p) == want, "gamma %d%%: got %u want %d", p, bl_gamma_duty(p), want);
    }
    // Strictly increasing over 5..100.
    for (int p = BL_GAMMA_MIN_PCT + 1; p <= BL_GAMMA_MAX_PCT; p++) {
        CHECK(bl_gamma_duty(p) > bl_gamma_duty(p - 1), "gamma not increasing at %d%%", p);
    }
    CHECK(bl_gamma_duty(100) == BL_DUTY_MAX, "100%% must be full duty");
    CHECK(bl_gamma_duty(5) >= 1, "5%% must not be off");
    // Clamping.
    CHECK(bl_gamma_duty(0) == bl_gamma_duty(5), "0%% clamps to 5%%");
    CHECK(bl_gamma_duty(-20) == bl_gamma_duty(5), "negative clamps to 5%%");
    CHECK(bl_gamma_duty(150) == BL_DUTY_MAX, "150%% clamps to 100%%");
}

static int near(float a, float b)
{
    return fabsf(a - b) < 0.0005f;
}

static void test_battery_volts(void)
{
    // Stock: (mV/1000 + 0.02) * 4.
    CHECK(near(batt_volts_from_adc_mv(0), 0.08f), "0 mV -> %.4f", batt_volts_from_adc_mv(0));
    CHECK(near(batt_volts_from_adc_mv(805), 3.30f), "805 mV -> %.4f", batt_volts_from_adc_mv(805));
    CHECK(near(batt_volts_from_adc_mv(1000), 4.08f), "1000 mV -> %.4f", batt_volts_from_adc_mv(1000));
    CHECK(near(batt_volts_from_adc_mv(1055), 4.30f), "1055 mV -> %.4f", batt_volts_from_adc_mv(1055));
}

static void test_battery_percent(void)
{
    CHECK(batt_percent(3.30f) == 0, "3.30 V -> %d", batt_percent(3.30f));
    CHECK(batt_percent(3.0f) == 0, "below empty clamps to 0");
    CHECK(batt_percent(4.30f) >= 99, "4.30 V -> %d", batt_percent(4.30f));   // float edge: 99 or 100
    CHECK(batt_percent(4.31f) == 100, "4.31 V -> %d", batt_percent(4.31f));
    CHECK(batt_percent(5.0f) == 100, "above full clamps to 100");
    CHECK(batt_percent(3.80f) == 50 || batt_percent(3.80f) == 49, "3.80 V -> %d", batt_percent(3.80f));
    CHECK(batt_percent(3.95f) == 65 || batt_percent(3.95f) == 64, "3.95 V -> %d", batt_percent(3.95f));
    // Monotonic over the range.
    int prev = -1;
    for (int mv = 3000; mv <= 4500; mv += 5) {
        int p = batt_percent(mv / 1000.0f);
        CHECK(p >= prev, "percent not monotonic at %d mV", mv);
        prev = p;
    }
}

static void test_low_battery(void)
{
    batt_low_t st = { 0 };
    // Four low samples are not enough; the fifth trips.
    for (int i = 0; i < BATT_LOW_SAMPLES - 1; i++) {
        CHECK(!batt_low_update(&st, 3.25f, false), "tripped early at sample %d", i + 1);
    }
    CHECK(batt_low_update(&st, 3.25f, false), "did not trip after %d samples", BATT_LOW_SAMPLES);

    // Exactly 3.30 V counts as low.
    st.low_count = 0;
    for (int i = 0; i < BATT_LOW_SAMPLES - 1; i++) {
        batt_low_update(&st, 3.30f, false);
    }
    CHECK(batt_low_update(&st, 3.30f, false), "3.30 V should count as low");

    // One good sample resets the count.
    st.low_count = 0;
    for (int i = 0; i < BATT_LOW_SAMPLES - 1; i++) {
        batt_low_update(&st, 3.20f, false);
    }
    CHECK(!batt_low_update(&st, 3.40f, false), "good sample must not trip");
    CHECK(st.low_count == 0, "good sample must reset the count");

    // Charging never trips.
    st.low_count = 0;
    for (int i = 0; i < 3 * BATT_LOW_SAMPLES; i++) {
        CHECK(!batt_low_update(&st, 3.10f, true), "tripped while charging");
    }

    // Implausible readings (sensor fault) never trip and reset the count.
    st.low_count = 0;
    for (int i = 0; i < 3 * BATT_LOW_SAMPLES; i++) {
        CHECK(!batt_low_update(&st, 0.08f, false), "tripped on an implausible reading");
    }
    CHECK(!batt_low_update(&st, 2.49f, false), "2.49 V is implausible");
    st.low_count = 0;
    for (int i = 0; i < BATT_LOW_SAMPLES - 1; i++) {
        batt_low_update(&st, 2.50f, false);
    }
    CHECK(batt_low_update(&st, 2.50f, false), "2.50 V is plausible and low");
}

// Golden lines, computed independently with Python (zlib.crc32, base64); tools/test_screendump.py checks the same.
static void test_screendump_lines(void)
{
    uint8_t buf[DEVCMD_SD_CHUNK + 1];
    for (int i = 0; i < (int)sizeof(buf); i++) {
        buf[i] = (uint8_t)i;
    }
    char line[DEVCMD_SD_LINE_MAX];
    CHECK(devcmd_sd_crc32(0, (const uint8_t *)"123456789", 9) == 0xCBF43926u, "crc32 check value");
    CHECK(devcmd_sd_crc32(devcmd_sd_crc32(0, buf, 100), buf + 100, 380) == devcmd_sd_crc32(0, buf, 480),
          "crc32 chains");
    CHECK(devcmd_sd_crc32(0, buf, 480) == 0x11ec33eau, "crc32 of 0..479");
    static const char *const b64[][2] = { { "", "" }, { "f", "Zg==" }, { "fo", "Zm8=" }, { "foo", "Zm9v" },
                                          { "foob", "Zm9vYg==" }, { "fooba", "Zm9vYmE=" }, { "foobar", "Zm9vYmFy" } };
    for (size_t i = 0; i < sizeof(b64) / sizeof(b64[0]); i++) {
        size_t n = devcmd_sd_b64(line, (const uint8_t *)b64[i][0], strlen(b64[i][0]));
        CHECK(n == strlen(b64[i][1]) && strcmp(line, b64[i][1]) == 0, "base64 '%s' -> '%s'", b64[i][0], line);
    }
    static const char *const want_begin = "@SD BEGIN 240 240 RGB565BE *8b79bcf9\n";
    int n = devcmd_sd_begin(line, sizeof(line), 240, 240);
    CHECK(n == (int)strlen(want_begin) && strcmp(line, want_begin) == 0, "begin: %s", line);
    static const char *const want_strip = "@SD S 3 0 20 240 40 *45dd4e12\n";
    n = devcmd_sd_strip(line, sizeof(line), 3, 0, 20, 240, 40);
    CHECK(n == (int)strlen(want_strip) && strcmp(line, want_strip) == 0, "strip: %s", line);
    static const char *const want_data[] = { "@SD D 3 480 AAECAwQFBgcICQ== *7282c382\n",
                                             "@SD D 3 480 AAECAwQFBgcICQo= *fa0ffc54\n",
                                             "@SD D 3 480 AAECAwQFBgcICQoL *dd0dbdfe\n" };
    for (int i = 0; i < 3; i++) {
        n = devcmd_sd_data(line, sizeof(line), 3, 480, buf, (size_t)(10 + i));
        CHECK(n == (int)strlen(want_data[i]) && strcmp(line, want_data[i]) == 0, "data %d B: %s", 10 + i, line);
    }
    n = devcmd_sd_strip_end(line, sizeof(line), 3, 9600, 0x11ec33eau);
    CHECK(n > 0 && strcmp(line, "@SD E 3 9600 11ec33ea *06f94573\n") == 0, "strip end: %s", line);
    n = devcmd_sd_end(line, sizeof(line), 12, 115200);
    CHECK(n > 0 && strcmp(line, "@SD END 12 115200 *d31a62f3\n") == 0, "end: %s", line);
    // A full chunk with the largest numbers fits the line buffer; anything bigger is refused, never truncated.
    n = devcmd_sd_data(line, sizeof(line), 99999, 999999, buf, DEVCMD_SD_CHUNK);
    CHECK(n == (int)strlen("@SD D 99999 999999 ") + 640 + 11 && n < DEVCMD_SD_LINE_MAX, "full chunk: %d chars", n);
    CHECK(devcmd_sd_data(line, sizeof(line), 3, 0, buf, DEVCMD_SD_CHUNK + 1) == -1, "chunk + 1 refused");
    CHECK(devcmd_sd_data(line, sizeof(line), 3, 0, buf, 0) == -1, "empty chunk refused");
    CHECK(devcmd_sd_data(line, 600, 3, 0, buf, DEVCMD_SD_CHUNK) == -1, "small buffer refused (data)");
    CHECK(devcmd_sd_begin(line, 20, 240, 240) == -1, "small buffer refused (begin)");
    CHECK(devcmd_sd_end(line, 28, 12, 115200) == -1 && devcmd_sd_end(line, 29, 12, 115200) == 28,
          "end line needs its length + 1");
}

// devcmd_sd_dump_strip: S, then D lines covering every byte in order, then E with the strip's CRC.
static char s_lines[64][DEVCMD_SD_LINE_MAX];
static int s_nlines;
static void collect(const char *line, int len, void *ctx)
{
    (void)ctx;
    if (s_nlines < 64 && len < DEVCMD_SD_LINE_MAX) {
        memcpy(s_lines[s_nlines], line, (size_t)len + 1);
    }
    s_nlines++;
}

static void test_screendump_strip(void)
{
    static uint8_t px[240 * 20 * 2];
    for (int i = 0; i < (int)sizeof(px); i++) {
        px[i] = (uint8_t)(i * 7 + 3);
    }
    char buf[DEVCMD_SD_LINE_MAX];
    s_nlines = 0;
    long len = devcmd_sd_dump_strip(buf, sizeof(buf), 5, 0, 100, 240, 120, px, collect, NULL);
    CHECK(len == 9600 && s_nlines == 22, "240x20 strip: len %ld, %d lines (want 9600, 22)", len, s_nlines);
    CHECK(strncmp(s_lines[0], "@SD S 5 0 100 240 120 *", 23) == 0, "first line: %s", s_lines[0]);
    char want[64];
    for (int i = 0; i < 20; i++) {
        snprintf(want, sizeof(want), "@SD D 5 %d ", i * 480);
        CHECK(strncmp(s_lines[1 + i], want, strlen(want)) == 0, "data line %d: %.24s", i, s_lines[1 + i]);
    }
    snprintf(want, sizeof(want), "@SD E 5 9600 %08lx *", (unsigned long)devcmd_sd_crc32(0, px, 9600));
    CHECK(strncmp(s_lines[21], want, strlen(want)) == 0, "end line: %s", s_lines[21]);
    // An odd-sized area: 7x3 px = 42 B, one short D line.
    s_nlines = 0;
    len = devcmd_sd_dump_strip(buf, sizeof(buf), 0, 10, 10, 17, 13, px, collect, NULL);
    CHECK(len == 42 && s_nlines == 3 && strncmp(s_lines[1], "@SD D 0 0 ", 10) == 0, "7x3 area: %ld B, %d lines",
          len, s_nlines);
    // 241 x 1 px = 482 B: one full chunk and a 2-byte remainder.
    s_nlines = 0;
    len = devcmd_sd_dump_strip(buf, sizeof(buf), 1, 0, 0, 241, 1, px, collect, NULL);
    CHECK(len == 482 && s_nlines == 4 && strncmp(s_lines[2], "@SD D 1 480 ", 12) == 0, "482 B: %d lines", s_nlines);
    // Empty or inverted areas are refused before any line.
    s_nlines = 0;
    CHECK(devcmd_sd_dump_strip(buf, sizeof(buf), 0, 10, 10, 10, 20, px, collect, NULL) == -1 && s_nlines == 0,
          "zero-width area refused");
    CHECK(devcmd_sd_dump_strip(buf, sizeof(buf), 0, 10, 20, 20, 10, px, collect, NULL) == -1 && s_nlines == 0,
          "inverted area refused");
}

static void file_emit(const char *line, int len, void *ctx)
{
    if (len > 0) {
        fwrite(line, 1, (size_t)len, (FILE *)ctx);
    }
}

static int sd_encode(const char *in, const char *out)
{
    static uint8_t frame[240 * 240 * 2 + 1];
    FILE *f = fopen(in, "rb");
    size_t got = f ? fread(frame, 1, sizeof(frame), f) : 0;
    if (f) {
        fclose(f);
    }
    if (got != 240 * 240 * 2) {
        printf("sd-encode: %s must be exactly 115200 bytes (got %u)\n", in, (unsigned)got);
        return 2;
    }
    FILE *o = fopen(out, "wb");
    if (!o) {
        printf("sd-encode: cannot write %s\n", out);
        return 2;
    }
    char buf[DEVCMD_SD_LINE_MAX];
    long total = 0;
    file_emit(buf, devcmd_sd_begin(buf, sizeof(buf), 240, 240), o);
    for (int k = 0; k < 12; k++) {
        total += devcmd_sd_dump_strip(buf, sizeof(buf), k, 0, 20 * k, 240, 20 * k + 20, frame + k * 9600, file_emit, o);
    }
    file_emit(buf, devcmd_sd_end(buf, sizeof(buf), 12, (size_t)total), o);
    fclose(o);
    printf("sd-encode: 12 strips, %ld bytes -> %s\n", total, out);
    return total == 240 * 240 * 2 ? 0 : 1;
}

int main(int argc, char **argv)
{
    if (argc == 4 && strcmp(argv[1], "--sd-encode") == 0) {
        return sd_encode(argv[2], argv[3]);
    }
    if (argc == 4 && strcmp(argv[1], "--import-stock") == 0) {
        return phase2b_import_stock(argv[2], argv[3]);
    }
    if (argc == 4 && strcmp(argv[1], "--blob-decode") == 0) {
        return phase2b_blob_decode(argv[2], argv[3]);
    }
    if (argc == 3 && strcmp(argv[1], "--slot-check") == 0) {
        return host_slot_check(argv[2]);
    }
    if (argc == 2 && strcmp(argv[1], "--brightness-table") == 0) {
        return phase2b_brightness_table();
    }
    test_gamma();
    test_battery_volts();
    test_battery_percent();
    test_low_battery();
    test_screendump_lines();
    test_screendump_strip();
    test_phase2b_all();
    test_store_all();
    test_power_all();
    test_phase3_all();
    test_phase4_all();
    test_phase4_1_all();
    test_phase4_3_all();
    test_phase4_4_all();
    test_phase5_1_all();
    test_phase5_0_all();
    test_phase5_2_all();
    test_phase5_3_all();
    test_phase5_4_all();
    test_r2_all();
    printf("host tests: %d passed, %d failed\n", s_pass, s_fail);
    return s_fail ? 1 : 0;
}
