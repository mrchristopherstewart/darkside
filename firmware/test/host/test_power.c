// Carry-forward 26 (the wake race, dev soft-off): power_wake() must restart the auto-off countdown BEFORE it clears
// s_soft_off. The button task polls the idle time whenever s_soft_off is false; with the old order (note activity
// after the unlock) it could read the idle time from before the soft-off and soft-off again within a millisecond
// (seen once on the device, Phase 2b D7). power.c is compiled here as the dev build (stubs/sdkconfig.h) by including
// it, so the test can run the button task's own poll (autooff_poll on s_ao) at the first point after the flag clears
// that the stubs can see: display_sleep(false). store.c is the real one (test_store.c's stubs).
#pragma GCC diagnostic ignored "-Wunused-parameter"   // power.c's task functions take the FreeRTOS signature
#define asm __asm__   // -std=c11 has no plain asm keyword (power_dryrun_point)
#include "../../main/power.c"
#include <stdio.h>
#include <string.h>

extern int host_check(int cond, const char *file, int line, const char *fmt, ...);
#define CHECK(cond, ...) host_check((cond) ? 1 : 0, __FILE__, __LINE__, __VA_ARGS__)
void host_set_now_us(int64_t us);   // test_store.c's clock

// ---------- stubs: GPIO, display, touch ----------
// Batch 5.6: GPIO10 (the button) reads 1 inside a scripted time window (default none, so the earlier tests see 0), the
// touch can be scripted pressed, and the GPIO7 / hold / display / dim / backlight-tick calls go to one event log with
// the NVS write count at each event (test_store.c's real store.c).
int host_store_sets(void);
void host_store_change(void);
void host_task_exit(void);
void host_run_task(TaskFunction_t fn, int polls);   // test_store.c
void host_lvgl_fail_next(int n);                    // test_store.c (rev 3.2)
void host_lvgl_wait_log_start(void);
int host_lvgl_wait_count(void);
uint32_t host_lvgl_wait_at(int i);
void host_lvgl_wait_log_stop(void);
void host_set_usb(int on);                          // test_phase5_3.c: the shared usb_serial_jtag_is_connected stub
void host_set_usb_until(int64_t ms);                // likewise: connected until this time (R1.3)
static int64_t s_btn_from_ms = -1, s_btn_to_ms = -1;
static int64_t s_touch_from_ms = -1, s_touch_to_ms = -1;
static int64_t s_chg_from_ms = -1, s_chg_to_ms = -1;   // R1.3: GPIO20 (charging, active low) reads 0 in this window
static bool s_log_on;
static char s_log[256];
static int s_log_sets[64], s_log_n;
static int64_t s_log_ms[64];   // the test clock at each event (rev 3.1 m6)
static int s_log_ticks;      // backlight ticks while logging
static void log_ev(const char *ev)
{
    if (!s_log_on || s_log_n >= 64) {
        return;
    }
    s_log_ms[s_log_n] = esp_timer_get_time() / 1000;
    s_log_sets[s_log_n++] = host_store_sets();
    if (s_log[0]) {
        strcat(s_log, " ");
    }
    strcat(s_log, ev);
}
esp_err_t gpio_config(const gpio_config_t *cfg) { return ESP_OK; }
esp_err_t gpio_set_level(int gpio, uint32_t level)
{
    if (gpio == BOARD_PIN_POWER_HOLD) {
        log_ev(level ? "L1" : "L0");
    }
    return ESP_OK;
}
int gpio_get_level(int gpio)
{
    int64_t ms = esp_timer_get_time() / 1000;
    if (gpio == BOARD_PIN_CHARGING) {
        return !(ms >= s_chg_from_ms && ms < s_chg_to_ms);
    }
    return gpio == BOARD_PIN_BUTTON && ms >= s_btn_from_ms && ms < s_btn_to_ms;
}
esp_err_t gpio_hold_en(int gpio) { log_ev("E"); return ESP_OK; }
esp_err_t gpio_hold_dis(int gpio) { log_ev("D"); return ESP_OK; }
bool touch_any_pressed(void)
{
    int64_t ms = esp_timer_get_time() / 1000;
    return ms >= s_touch_from_ms && ms < s_touch_to_ms;
}
void ui_poweroff_cue_locked(void) { log_ev("C"); }   // rev 3: the long press's cue (the real one only draws)
static int s_fake_disp;
static bool s_t_no_disp;   // T5: display_init failed at boot
lv_disp_t *display_lv_disp(void) { return s_t_no_disp ? NULL : (lv_disp_t *)&s_fake_disp; }
void touch_swallow_until_release(void) {}
// Phase 5.4: the dim's poll runs here too, in the real power.c. A model of the display: dimmed follows display_dim.
static bool s_t_wifi, s_t_dimmed;
static int s_t_dims, s_t_undims;
bool wifi_mode_active(void) { return s_t_wifi; }
static bool s_t_wifi_ran;   // batch 5.5: Wi-Fi ran earlier in this boot (Update mode's gate)
bool wifi_mode_ran(void) { return s_t_wifi_ran; }
void display_dim(bool dim)
{
    log_ev("M");
    if (dim) {
        s_t_dims++;
    } else {
        s_t_undims++;
    }
    s_t_dimmed = dim;
}
// Backlight ticks are counted, not logged: one per poll would fill the log.
void display_bl_tick(void)
{
    if (s_log_on) {
        s_log_ticks++;
    }
}
bool display_is_dimmed(void) { return s_t_dimmed; }

// ---------- batch 5.5a: the register model (stubs/soc/rtc_cntl_reg.h) ----------
// A register reads what was last written (0 before), REG_SET_BIT ORs. Writes and set-bits go to one log while it is on
// ("ADDR=VALUE", "ADDR|BITS", hex). A CPU reset (OPTIONS0 SW_PROCPU_RST) is counted and leaves the task through
// host_task_exit(), so the reset paths' final loop is never reached.
#define HOST_REGS 32
static uint32_t s_reg_addr[HOST_REGS], s_reg_val[HOST_REGS];
static int s_reg_n, s_resets;
static bool s_reg_log_on;
static char s_reg_log[1024];
static uint32_t s_slow_hz = 136000;
static uint32_t *reg_slot(uint32_t a)
{
    for (int i = 0; i < s_reg_n; i++) {
        if (s_reg_addr[i] == a) {
            return &s_reg_val[i];
        }
    }
    if (s_reg_n >= HOST_REGS) {
        return NULL;
    }
    s_reg_addr[s_reg_n] = a;
    s_reg_val[s_reg_n] = 0;
    return &s_reg_val[s_reg_n++];
}
static void reg_log(uint32_t a, char op, uint32_t v)
{
    if (s_reg_log_on && strlen(s_reg_log) + 24 < sizeof(s_reg_log)) {
        char e[24];
        snprintf(e, sizeof(e), "%s%08X%c%08X", s_reg_log[0] ? " " : "", (unsigned)a, op, (unsigned)v);
        strcat(s_reg_log, e);
    }
}
uint32_t host_reg_read(uint32_t a)
{
    uint32_t *r = reg_slot(a);
    return r ? *r : 0;
}
void host_reg_write(uint32_t a, uint32_t v)
{
    uint32_t *r = reg_slot(a);
    if (r) {
        *r = v;
    }
    reg_log(a, '=', v);
}
void host_reg_set_bit(uint32_t a, uint32_t b)
{
    uint32_t *r = reg_slot(a);
    if (r) {
        *r |= b;
    }
    reg_log(a, '|', b);
    if (a == RTC_CNTL_OPTIONS0_REG && (b & RTC_CNTL_SW_PROCPU_RST)) {
        s_resets++;
        host_task_exit();   // the CPU reset: out of the task (host_run_task)
    }
}
uint32_t rtc_clk_slow_freq_get_hz(void) { return s_slow_hz; }

static int s_sleeps, s_wakes, s_race_seen;
static int64_t s_idle_at_wake = -1;
static int64_t s_now_ms;

// What the button task does on its next 20 ms poll when s_soft_off is false (power.c power_button_task).
static bool button_task_poll_would_soft_off(void)
{
    if (s_soft_off) {
        return false;
    }
    return autooff_poll(&s_ao, s_now_ms, power_autooff_timeout_ms(), s_timer_running);
}

void display_sleep(bool sleep)
{
    log_ev(sleep ? "S1" : "S0");
    if (sleep) {
        s_sleeps++;
        return;
    }
    s_wakes++;
    // Called by power_wake() right after s_soft_off = false: the button task could run here.
    s_idle_at_wake = power_idle_ms();
    if (button_task_poll_would_soft_off()) {
        s_race_seen++;
    }
}

static void at_ms(int64_t ms)
{
    s_now_ms = ms;
    host_set_now_us(ms * 1000);
}

#if CONFIG_LIFEPUCK_DEV_BUILD   // R2: the dim, off-button, dlwdt and update tests drive dev-only hooks (devcmd_*)
#define P54(cond, ...) do { int ok_ = (cond) ? 1 : 0; host_check(ok_, __FILE__, __LINE__, __VA_ARGS__); \
                            printf("P54 %s ", ok_ ? "PASS" : "FAIL"); printf(__VA_ARGS__); printf("\n"); } while (0)

// What the button task does each 20 ms while awake: the auto-off poll, then the dim's.
static void dim_run(int ms)
{
    for (int t = 0; t < ms; t += 20) {
        at_ms(s_now_ms + 20);
        (void)autooff_poll(&s_ao, s_now_ms, power_autooff_timeout_ms(), s_timer_running);
        power_dim_poll(s_now_ms);
    }
}

static void dim_reset(void)
{
    power_set_autodim(true);
    power_set_autooff(true, 30);
    power_set_timer_running(false);
    s_t_wifi = false;
    s_dim_block = 0;
    s_t_dimmed = false;
    s_t_dims = s_t_undims = 0;
    devcmd_power_dim_test(AUTODIM_OVERRIDE_NONE);
    dim_run(20);
}

static void test_power_dim(void)
{
    dim_reset();
    dim_run(59900);
    P54(s_t_dims == 0, "poll: no dim before 60 s without a touch (%d)", s_t_dims);
    dim_run(200);
    int d1 = s_t_dims;
    dim_run(5000);
    P54(d1 == 1 && s_t_dims == 1 && s_t_dimmed, "poll: at 60 s it dims, and asks once (%d, %d)", d1, s_t_dims);
    power_note_activity();
    dim_run(20);
    P54(s_t_undims == 1 && !s_t_dimmed, "poll: a touch, and a dimmed screen is back within one poll (%d)", s_t_undims);
    dim_run(59900);
    P54(s_t_dims == 1, "poll: a touch restarts the full 60 s (%d)", s_t_dims);

    // Auto-off off: autooff_poll holds s_ao at zero, so power_idle_ms() reads 0; the dim has its own clock.
    dim_reset();
    power_set_autooff(false, 8);
    dim_run(30000);
    int64_t idle_ao = power_idle_ms();
    dim_run(30200);
    P54(idle_ao == 0 && s_t_dims == 1, "poll: with auto-off off it still dims after 60 s (auto-off's idle reads %lld, dims %d)", (long long)idle_ao, s_t_dims);

    // Every reason, with the dim due: no dim while it holds, a full 60 s after it clears
    static const uint32_t bits[] = { DIMBLK_TIMER, DIMBLK_WIFI, DIMBLK_LOWBATT, DIMBLK_ALERT, DIMBLK_UPDATE };
    int held = 0, cleared = 0, arrive = 0;
    for (unsigned i = 0; i < sizeof(bits) / sizeof(bits[0]); i++) {
        for (int pass = 0; pass < 2; pass++) {
            dim_reset();
            if (pass == 1) {   // pass 1 arrives on a dimmed screen
                dim_run(60200);
                arrive += s_t_dimmed ? 0 : 100;
            }
            if (bits[i] == DIMBLK_TIMER) {
                power_set_timer_running(true);
            } else if (bits[i] == DIMBLK_WIFI) {
                s_t_wifi = true;
            } else {
                power_dim_block(bits[i], true);
            }
            dim_run(20);
            arrive += pass == 1 && !s_t_dimmed && s_t_undims == 1;
            int dims = s_t_dims;
            dim_run(120000);
            held += s_t_dims == dims && !s_t_dimmed;
            if (bits[i] == DIMBLK_TIMER) {
                power_set_timer_running(false);
            } else if (bits[i] == DIMBLK_WIFI) {
                s_t_wifi = false;
            } else {
                power_dim_block(bits[i], false);
            }
            dim_run(59900);
            int early = s_t_dims;
            dim_run(200);
            cleared += early == dims && s_t_dims == dims + 1;
        }
    }
    P54(held == 10, "poll: each of the 5 reasons holds the dim off, past its time, on an awake and on a dimmed screen (%d of 10)", held);
    P54(arrive == 5, "poll: each of the 5 reasons arriving on a dimmed screen undims it within one poll (%d of 5)", arrive);
    P54(cleared == 10, "poll: clearing the reason gives a full 60 s, then the dim (%d of 10)", cleared);

    // Finding 6: two blockers, one cleared
    dim_reset();
    power_dim_block(DIMBLK_LOWBATT, true);
    power_dim_block(DIMBLK_ALERT, true);
    dim_run(70000);
    power_dim_block(DIMBLK_LOWBATT, false);
    dim_run(70000);
    int still = s_t_dims;
    power_dim_block(DIMBLK_ALERT, false);
    dim_run(60200);
    P54(still == 0 && s_t_dims == 1, "poll: two blockers, one cleared: still blocked; both cleared: it dims (%d, %d)", still, s_t_dims);

    // The setting, and the override's three states
    dim_reset();
    power_set_autodim(false);
    dim_run(70000);
    P54(s_t_dims == 0, "poll: the setting off: no dim (%d)", s_t_dims);
    dim_reset();
    devcmd_power_dim_test(AUTODIM_OVERRIDE_OFF);
    dim_run(70000);
    P54(s_t_dims == 0 && s_dim_enabled, "poll: dim-test off: no dim whatever the setting, and the setting is not touched");
    dim_reset();
    devcmd_power_dim_test(5);
    dim_run(4900);
    int early = s_t_dims;
    dim_run(200);
    P54(early == 0 && s_t_dims == 1, "poll: dim-test 5: replaces the 60 s (%d, %d)", early, s_t_dims);
    devcmd_power_dim_test(AUTODIM_OVERRIDE_OFF);
    dim_run(20);
    P54(!s_t_dimmed && s_t_undims == 1, "poll: dim-test off on a dimmed screen undims it");
    dim_reset();
    power_set_autodim(false);
    devcmd_power_dim_test(5);
    dim_run(10000);
    P54(s_t_dims == 0, "poll: dim-test 5 with the setting off: the setting still applies");
    dim_reset();
    devcmd_power_dim_test(5);
    devcmd_power_dim_test(AUTODIM_OVERRIDE_NONE);
    dim_run(59900);
    early = s_t_dims;
    dim_run(200);
    P54(early == 0 && s_t_dims == 1 && devcmd_power_dim_test_get() == 0, "poll: dim-test 0: back to the setting's 60 s");

    // A brightness change on a dimmed screen clears the dim (display_set_brightness) and it stays cleared until a touch
    dim_reset();
    dim_run(60200);
    s_t_dimmed = false;   // what display_set_brightness does
    dim_run(30000);
    P54(s_t_dims == 1 && !s_t_dimmed, "poll: a brightness change on a dimmed screen is not dimmed again at once (%d)", s_t_dims);

    // The wake: the dim's clock restarts with auto-off's, and a soft-off puck is not polled
    dim_reset();
    dim_run(60200);
    power_soft_off();
    s_t_dimmed = false;   // display_sleep(true) clears a dim
    at_ms(s_now_ms + 600000);
    power_wake();
    dim_run(20);
    int64_t dim_idle = autooff_idle_ms(&s_dim_idle, s_now_ms);
    int wake_dims = s_t_dims;
    dim_run(59000);
    P54(dim_idle <= 20 && s_t_dims == wake_dims, "poll: a wake restarts the dim's clock too: no dim for the next 60 s (idle %lld)", (long long)dim_idle);
    dim_reset();
}

// ---------- batch 5.6: the button's true power-off ----------
#define P56(cond, ...) do { int ok_ = (cond) ? 1 : 0; host_check(ok_, __FILE__, __LINE__, __VA_ARGS__); \
                            printf("P56 %s ", ok_ ? "PASS" : "FAIL"); printf(__VA_ARGS__); printf("\n"); } while (0)

static void p56_reset(void)
{
    s_powering_off = false;   // one-shot on the device; the test resets it between cases (power.c is included)
    s_soft_off = false;
    s_btn_from_ms = s_btn_to_ms = -1;
    s_touch_from_ms = s_touch_to_ms = -1;
    s_chg_from_ms = s_chg_to_ms = -1;
    s_usb_note = false;
    s_t_no_disp = false;
    s_t_dimmed = false;
    host_set_usb(0);
    host_lvgl_fail_next(0);
    host_lvgl_wait_log_stop();
    devcmd_power_autooff_test(0);
    power_set_autooff(true, 8);
    power_note_activity();    // no auto-off or dim due during a case
    s_log[0] = 0;
    s_log_n = 0;
    s_log_ticks = 0;
    s_log_on = true;
}

static int64_t p56_now(void)
{
    return esp_timer_get_time() / 1000;
}

static void p56_clear_log(void)
{
    s_log[0] = 0;
    s_log_n = 0;
}

// A press of the button from `at` ms from now, held for `ms`.
static void p56_press(int64_t at, int64_t ms)
{
    s_btn_from_ms = p56_now() + at;
    s_btn_to_ms = s_btn_from_ms + ms;
}

// The log without the backlight ticks and dims (the button task ticks every poll).
static const char *p56_core(void)
{
    static char out[256];
    out[0] = 0;
    char tmp[256];
    strcpy(tmp, s_log);
    for (char *tok = strtok(tmp, " "); tok; tok = strtok(NULL, " ")) {
        if (strcmp(tok, "T") == 0 || strcmp(tok, "M") == 0) {
            continue;
        }
        if (out[0]) {
            strcat(out, " ");
        }
        strcat(out, tok);
    }
    return out;
}

// The index of event ev in the log (-1 if absent).
static int p56_index(const char *ev)
{
    char tmp[256];
    strcpy(tmp, s_log);
    int i = 0;
    for (char *tok = strtok(tmp, " "); tok; tok = strtok(NULL, " "), i++) {
        if (strcmp(tok, ev) == 0) {
            return i;
        }
    }
    return -1;
}

static void p56_lowbatt_task(void *arg)
{
    power_low_battery_off(3.20f);   // noreturn: leaves through host_run_task's budget
}

#define P56_MIN (60 * 1000 / 20)   // button-task polls per minute (20 ms each while nothing else runs)

static void test_power_off_button(void)
{
    // T1: awake, a 2.5 s press: at 2 s the cue, 500 ms later the save, the hold off, GPIO7 low, then the screen off.
    p56_reset();
    host_store_change();
    int sets0 = host_store_sets();
    host_lvgl_wait_log_start();
    p56_press(100, 2500);
    int64_t from = s_btn_from_ms;
    host_run_task(power_button_task, 160);
    int d = p56_index("D");
    int64_t dt = d >= 0 ? s_log_ms[d] - from : -1;
    P56(strcmp(p56_core(), "C D L0 S1") == 0 && d >= 0 && s_log_sets[d] == sets0 + 1 && dt >= 2500 && dt <= 2600 &&
        host_lvgl_wait_at(0) == 100 && s_powering_off,
        "T1 long press, awake: cue, then (store written) hold off, GPIO7 low, screen off (log '%s', cut at %lld ms, "
        "sets %d -> %d, cue lock wait %lu ms)", p56_core(), (long long)dt, sets0, d >= 0 ? s_log_sets[d] : -1,
        (unsigned long)host_lvgl_wait_at(0));

    // T1b: the same from a dimmed screen: undimmed before the cue.
    p56_reset();
    s_t_dimmed = true;
    p56_press(100, 2500);
    host_run_task(power_button_task, 160);
    int m = p56_index("M"), c = p56_index("C");
    P56(m >= 0 && c > m && strcmp(p56_core(), "C D L0 S1") == 0,
        "T1b long press on a dimmed screen: undimmed, then the cue (log '%s')", s_log);

    // T2: short presses toggle standby: no cut, no cue.
    p56_reset();
    p56_press(100, 300);
    host_run_task(power_button_task, 40);
    const char *first = p56_core();
    char first_copy[64];
    snprintf(first_copy, sizeof(first_copy), "%s", first);
    bool standby = power_is_soft_off();
    p56_clear_log();
    p56_press(100, 300);
    host_run_task(power_button_task, 40);
    P56(strcmp(first_copy, "S1") == 0 && standby && strcmp(p56_core(), "S0") == 0 && !power_is_soft_off() &&
        !s_powering_off, "T2 short press: standby ('%s'), short press again: awake ('%s')", first_copy, p56_core());

    // T6: a long press in standby: the cut, no cue, no second sleep.
    p56_reset();
    power_soft_off();
    p56_clear_log();
    p56_press(100, 2500);
    host_run_task(power_button_task, 160);
    P56(strcmp(p56_core(), "D L0") == 0, "T6 long press in standby: the cut, no cue (log '%s')", p56_core());

    // T7: either side of the 2 s threshold.
    p56_reset();
    p56_press(100, 1900);
    host_run_task(power_button_task, 160);
    char under[64];
    snprintf(under, sizeof(under), "%s", p56_core());
    p56_reset();
    p56_press(100, 2100);
    host_run_task(power_button_task, 160);
    P56(strcmp(under, "S1") == 0 && strcmp(p56_core(), "C D L0 S1") == 0,
        "T7 threshold: 1.9 s -> standby ('%s'), 2.1 s -> off ('%s')", under, p56_core());

    // T8: idle past the auto-off timeout: standby, not the cut.
    p56_reset();
    devcmd_power_autooff_test(2);
    host_run_task(power_button_task, 200);
    P56(strcmp(p56_core(), "S1") == 0 && power_is_soft_off() && !s_powering_off,
        "T8 auto-off: standby (log '%s')", p56_core());

    // T9: standby -> the real off at 30 min (off USB); not at 29:58; not on USB in a dev build; a wake restarts it.
    p56_reset();
    power_soft_off();   // as devcmd soft-off: the button task sees standby on its first poll
    p56_clear_log();
    int64_t t0 = p56_now();
    host_run_task(power_button_task, 30 * P56_MIN - 100);
    char early[64];
    snprintf(early, sizeof(early), "%s", p56_core());
    p56_reset();
    power_soft_off();
    p56_clear_log();
    t0 = p56_now();
    host_run_task(power_button_task, 30 * P56_MIN + 100);
    d = p56_index("D");
    int64_t at = d >= 0 ? s_log_ms[d] - t0 : -1;
    char ontime[64];
    snprintf(ontime, sizeof(ontime), "%s", p56_core());
    p56_reset();
    host_set_usb(1);
    power_soft_off();
    p56_clear_log();
    host_run_task(power_button_task, 60 * P56_MIN);
    char usb[64];
    snprintf(usb, sizeof(usb), "%s", p56_core());
    p56_reset();
    power_set_autooff(true, 30);   // so the woken puck does not go back to standby by itself during the check
    power_soft_off();
    p56_clear_log();
    t0 = p56_now();
    s_touch_from_ms = t0 + 20 * 60 * 1000;   // a touch at 20 min wakes it
    s_touch_to_ms = s_touch_from_ms + 200;
    p56_press(21 * 60 * 1000, 300);          // a short press at 21 min: standby again
    int64_t again = s_btn_to_ms - t0;        // the standby restarts at the release
    host_run_task(power_button_task, 52 * P56_MIN);
    d = p56_index("D");
    int64_t at2 = d >= 0 ? s_log_ms[d] - t0 : -1;
    P56(strcmp(early, "") == 0 && strcmp(ontime, "D L0") == 0 && at >= 30 * 60 * 1000 && at < 30 * 60 * 1000 + 100 &&
        strcmp(usb, "") == 0 && strcmp(p56_core(), "S0 S1 D L0") == 0 && at2 >= again + 30 * 60 * 1000 &&
        at2 < again + 30 * 60 * 1000 + 100,
        "T9 standby off: 29:58 '%s'; 30:02 '%s' at %lld ms; on USB 60 min '%s'; woken at 20 min, standby again at "
        "%lld ms: '%s', the off at %lld ms (a wake restarts the 30 min)",
        early, ontime, (long long)at, usb, (long long)again, p56_core(), (long long)at2);

    // T9b (release plan R1.3): the dev guard reads any sign of USB in the last 60 min, since the port can be
    // host-suspended (no SOF: usb_serial_jtag_is_connected() false) while the puck is still on USB power.
    // (a) suspended port, charging for the first 10 min, then the charge pin high: no off at 30 min; the off at 70 min.
    p56_reset();
    power_soft_off();
    p56_clear_log();
    t0 = p56_now();
    s_chg_from_ms = t0;
    s_chg_to_ms = t0 + 10 * 60 * 1000;
    host_run_task(power_button_task, 72 * P56_MIN);
    d = p56_index("D");
    int64_t at_a = d >= 0 ? s_log_ms[d] - t0 : -1;
    bool a_ok = strcmp(p56_core(), "D L0") == 0 && at_a >= 70 * 60 * 1000 - 40 && at_a < 70 * 60 * 1000 + 100;   // the last low sample is one poll before 10 min
    // (b) suspended port, the charge pin low throughout (the bench, the battery held at full by the load): no off in 2 h.
    p56_reset();
    power_soft_off();
    p56_clear_log();
    s_chg_from_ms = p56_now();
    s_chg_to_ms = s_chg_from_ms + 3 * 60 * 60 * 1000;
    host_run_task(power_button_task, 120 * P56_MIN);
    char bench[64];
    snprintf(bench, sizeof(bench), "%s", p56_core());
    // (c) a devcmd line just before (power_note_usb), then nothing: the off at 60 min, not 30.
    p56_reset();
    power_note_usb();
    power_soft_off();
    p56_clear_log();
    t0 = p56_now();
    host_run_task(power_button_task, 62 * P56_MIN);
    d = p56_index("D");
    int64_t at_c = d >= 0 ? s_log_ms[d] - t0 : -1;
    bool c_ok = strcmp(p56_core(), "D L0") == 0 && at_c >= 60 * 60 * 1000 && at_c < 60 * 60 * 1000 + 100;
    // (d) host traffic (an unsuspended port) for the first 10 min, then none, the charge pin high: the off at 70 min.
    p56_reset();
    power_soft_off();
    p56_clear_log();
    t0 = p56_now();
    host_set_usb_until(t0 + 10 * 60 * 1000);
    host_run_task(power_button_task, 72 * P56_MIN);
    d = p56_index("D");
    int64_t at_d = d >= 0 ? s_log_ms[d] - t0 : -1;
    bool d_ok = strcmp(p56_core(), "D L0") == 0 && at_d >= 70 * 60 * 1000 - 40 && at_d < 70 * 60 * 1000 + 100;
    host_set_usb(0);
    P56(a_ok && strcmp(bench, "") == 0 && c_ok && d_ok,
        "T9b USB guard: suspended port, charging to 10 min: '%s', the off at %lld ms (70 min); the charge pin low for 2 h: "
        "'%s' (no off); a devcmd line then silence: the off at %lld ms (60 min); host traffic to 10 min: the off at %lld ms "
        "(70 min)", a_ok ? "D L0" : "?", (long long)at_a, bench, (long long)at_c, (long long)at_d);
    CHECK(!autooff_usb_recent(-1, 0, 1000) && autooff_usb_recent(0, 999, 1000) && !autooff_usb_recent(0, 1000, 1000) &&
          autooff_usb_recent(5000, 5000, 1000), "autooff_usb_recent: never seen = false; inside the window true, at "
          "its end false");

    // T3: low battery while in standby: the cut, no second sleep.
    p56_reset();
    power_soft_off();
    p56_clear_log();
    host_run_task(p56_lowbatt_task, 3);
    P56(strcmp(p56_core(), "D L0") == 0 && s_powering_off, "T3 low battery in standby: no second sleep (log '%s')",
        p56_core());

    // T4: re-entry. An off running on another task (the battery's), then a long press, a touch, an auto-off due, a
    // wake, a soft-off and a second off: exactly one sequence, and nothing after it (no wake, sleep, dim, tick, cue).
    p56_reset();
    host_store_change();
    host_run_task(p56_lowbatt_task, 3);
    int sets_off = host_store_sets();
    devcmd_power_autooff_test(1);
    at_ms(p56_now() + 5000);   // auto-off (1 s) due
    p56_press(100, 2500);
    s_touch_from_ms = p56_now();
    s_touch_to_ms = p56_now() + 60000;
    host_run_task(power_button_task, 200);
    power_wake();
    power_soft_off();
    host_store_change();
    host_run_task(p56_lowbatt_task, 3);
    P56(strcmp(s_log, "D L0 S1") == 0 && s_log_ticks == 0 && host_store_sets() == sets_off,
        "T4 re-entry: one sequence, nothing after it (log '%s', %d ticks; sets %d after the off, %d at the end)", s_log,
        s_log_ticks, sets_off, host_store_sets());

    // T5: display_init failed at boot: the off still cuts (hold off, GPIO7 low) and never touches the display.
    p56_reset();
    s_t_no_disp = true;
    host_run_task(p56_lowbatt_task, 3);
    P56(strcmp(p56_core(), "D L0") == 0 && power_is_soft_off(), "T5 no display: the cut, no display call (log '%s')",
        p56_core());

    // T10: the cue's LVGL lock is bounded (100 ms): a busy lock skips the cue and the pause, and the cut goes on at
    // 2 s; store_flush's own take (500 ms) then succeeds, so the store is still written.
    p56_reset();
    host_store_change();
    sets0 = host_store_sets();
    host_lvgl_fail_next(1);
    host_lvgl_wait_log_start();
    p56_press(100, 2500);
    from = s_btn_from_ms;
    host_run_task(power_button_task, 160);
    d = p56_index("D");
    dt = d >= 0 ? s_log_ms[d] - from : -1;
    P56(strcmp(p56_core(), "D L0 S1") == 0 && host_lvgl_wait_at(0) == 100 && host_lvgl_wait_count() >= 2 &&
        host_lvgl_wait_at(1) == 500 && d >= 0 && s_log_sets[d] == sets0 + 1 && dt >= 2000 && dt <= 2100,
        "T10 busy LVGL lock: no cue, the cut at %lld ms (log '%s'; waits %lu, %lu ms; sets %d -> %d)", (long long)dt,
        p56_core(), (unsigned long)host_lvgl_wait_at(0), (unsigned long)host_lvgl_wait_at(1), sets0,
        d >= 0 ? s_log_sets[d] : -1);

    p56_reset();
    host_lvgl_wait_log_stop();
    s_log_on = false;
}

// ---------- batch 5.5a: devcmd dlwdt (the gate, the arm, the copy of dl's reset without the RTC watchdog disable) ----------
#define P55A(cond, ...) do { int ok_ = (cond) ? 1 : 0; host_check(ok_, __FILE__, __LINE__, __VA_ARGS__); \
                             printf("P55A %s ", ok_ ? "PASS" : "FAIL"); printf(__VA_ARGS__); printf("\n"); } while (0)

// dl's 14 register operations (devcmd_power_reboot_to_download), and the RTC watchdog's three among them.
#define P55A_TIMG "6001F064=50D83AA1 6001F048=00000000 6001F064=00000000 60020064=50D83AA1 60020048=00000000 60020064=00000000"
#define P55A_RWDT_OFF "600080A8=50D83AA1 60008090=00000000 600080A8=00000000"
#define P55A_TAIL "600080B0=8F1D312A 600080AC|80000000 600080B0=00000000 600080F4|00000001 60008000|00000020"
static const char *const p55a_dl = P55A_TIMG " " P55A_RWDT_OFF " " P55A_TAIL;
static const char *const p55a_copy = P55A_TIMG " " P55A_TAIL;

static void p55a_regs_reset(bool hold)
{
    s_reg_n = 0;
    s_resets = 0;
    s_reg_log[0] = 0;
    s_reg_log_on = true;
    s_slow_hz = 136000;
    host_reg_write(RTC_CNTL_DIG_PAD_HOLD_REG, hold ? BIT(BOARD_PIN_POWER_HOLD) : 0);
    s_reg_log[0] = 0;
    devcmd_dl_flush_magic = 0;
}

static uint32_t s_p55a_ret;
static bool s_p55a_returned;
static void p55a_copy_task(void *arg)
{
    s_p55a_ret = devcmd_power_reboot_to_download_wdt();
    s_p55a_returned = true;
}
static void p55a_dl_task(void *arg)
{
    devcmd_power_reboot_to_download();
    s_p55a_returned = true;
}

// The dispatcher, modelled: devcmd.c devcmd_handle's tokenizer line (tools\test_phase5_5a.ps1 checks that it is there
// verbatim) and its branch order (dl's strcmp first, then dlwdt's).
#define DEVCMD_ARGS_MAX 8
static const char *p55a_dispatch(const char *text)
{
    char line[96];
    snprintf(line, sizeof(line), "%s", text);
    char *argv[DEVCMD_ARGS_MAX] = { 0 };
    int argc = 0;
    for (char *tok = strtok(line, " \t"); tok && argc < DEVCMD_ARGS_MAX; tok = strtok(NULL, " \t")) {
        argv[argc++] = tok;
    }
    if (argc == 0) {
        return "none";
    }
    const char *cmd = argv[0];
    if (strcmp(cmd, "dl") == 0) {
        return "dl";
    } else if (strcmp(cmd, "dlwdt") == 0) {
        return "dlwdt";
    }
    return "other";
}

static void test_power_dlwdt(void)
{
    // A1: the gate. The hold first, then Wi-Fi, then S (30..300, decimal, nothing after it).
    static const struct { bool hold, wifi; const char *arg; int want, secs; } g[] = {
        { false, false, "60", DLWDT_DENY_HOLD, -1 }, { false, true, "60", DLWDT_DENY_HOLD, -1 },
        { false, false, "5", DLWDT_DENY_HOLD, -1 }, { true, true, "60", DLWDT_DENY_WIFI, -1 },
        { true, true, "abc", DLWDT_DENY_WIFI, -1 }, { true, false, NULL, DLWDT_USAGE, -1 },
        { true, false, "29", DLWDT_USAGE, -1 }, { true, false, "301", DLWDT_USAGE, -1 },
        { true, false, "60s", DLWDT_USAGE, -1 }, { true, false, "", DLWDT_USAGE, -1 },
        { true, false, "-60", DLWDT_USAGE, -1 }, { true, false, "30", DLWDT_OK, 30 },
        { true, false, "300", DLWDT_OK, 300 }, { true, false, "60", DLWDT_OK, 60 },
    };
    int gate_ok = 0;
    for (unsigned i = 0; i < sizeof(g) / sizeof(g[0]); i++) {
        int secs = -1;
        int r = devcmd_power_dlwdt_gate(g[i].hold, g[i].wifi, g[i].arg, &secs);
        gate_ok += r == g[i].want && secs == g[i].secs;
    }
    P55A(gate_ok == (int)(sizeof(g) / sizeof(g[0])), "A1 gate: hold, then Wi-Fi, then S 30..300 (%d of %d cases)", gate_ok,
         (int)(sizeof(g) / sizeof(g[0])));

    // A2: the arm. Off, stage 0's ticks (S x slow_hz / 2), a feed, then enable + stage 0 = core reset + 3.2 us pulses;
    // both read back.
    p55a_regs_reset(true);
    uint32_t c0 = 0, c1 = 0;
    uint32_t hz = devcmd_power_arm_rtc_wdt(60, &c0, &c1);
    char arm[sizeof(s_reg_log)];
    snprintf(arm, sizeof(arm), "%s", s_reg_log);
    s_slow_hz = 150000;
    uint32_t c0b = 0, c1b = 0;
    devcmd_power_arm_rtc_wdt(300, &c0b, &c1b);
    P55A(strcmp(arm, "600080A8=50D83AA1 60008090=00000000 60008094=003E4180 600080A4=80000000 60008090=B007E000 "
                     "600080A8=00000000") == 0 && c0 == 0xB007E000u && c1 == 0x003E4180u && hz == 136000 &&
         c0b == 0xB007E000u && c1b == 22500000u,
         "A2 arm 60 s at 136 kHz: '%s'; read back cfg0 0x%08X cfg1 0x%08X (%u ticks), slow_hz %u; 300 s at 150 kHz: cfg1 %u",
         arm, (unsigned)c0, (unsigned)c1, (unsigned)c1, (unsigned)hz, (unsigned)c1b);

    // A3: hold set, armed: the copy saves, then dl's register operations without the RTC watchdog's three, and the CPU
    // reset; the watchdog is still armed at the reset.
    p55a_regs_reset(true);
    devcmd_power_arm_rtc_wdt(60, &c0, &c1);
    s_reg_log[0] = 0;
    host_store_change();
    int sets0 = host_store_sets();
    s_p55a_returned = false;
    host_run_task(p55a_copy_task, 50);
    P55A(strcmp(s_reg_log, p55a_copy) == 0 && s_resets == 1 && !s_p55a_returned && host_store_sets() == sets0 + 1 &&
         devcmd_dl_flush_magic == DEVCMD_DL_FLUSH_MAGIC && host_reg_read(RTC_CNTL_WDTCONFIG0_REG) == 0xB007E000u &&
         devcmd_power_force_dl() == 1,
         "A3 copy, hold 1: saved (sets %d -> %d), '%s', reset %d, cfg0 at the reset 0x%08X (armed), force_dl %d",
         sets0, host_store_sets(), s_reg_log, s_resets, (unsigned)host_reg_read(RTC_CNTL_WDTCONFIG0_REG),
         devcmd_power_force_dl());

    // A4: the hold dropped after the arm: the copy disarms (dl's three writes), reads back 0 and returns; no save, no
    // reset, no force-download bit.
    p55a_regs_reset(false);
    devcmd_power_arm_rtc_wdt(60, &c0, &c1);
    s_reg_log[0] = 0;
    host_store_change();
    sets0 = host_store_sets();
    s_p55a_returned = false;
    s_p55a_ret = 0xFFFFFFFFu;
    host_run_task(p55a_copy_task, 50);
    P55A(strcmp(s_reg_log, P55A_RWDT_OFF) == 0 && s_p55a_returned && s_p55a_ret == 0 && s_resets == 0 &&
         host_store_sets() == sets0 && devcmd_power_force_dl() == 0 && devcmd_dl_flush_magic == 0,
         "A4 copy, hold 0 after the arm: disarmed '%s', returned cfg0 0x%08X, reset %d, sets %d -> %d, force_dl %d",
         s_reg_log, (unsigned)s_p55a_ret, s_resets, sets0, host_store_sets(), devcmd_power_force_dl());

    // A5: dl itself (unchanged): its 14 operations, the RTC watchdog disabled; the copy's are exactly these without the
    // RTC watchdog's three.
    p55a_regs_reset(true);
    devcmd_power_arm_rtc_wdt(60, &c0, &c1);
    s_reg_log[0] = 0;
    s_p55a_returned = false;
    host_run_task(p55a_dl_task, 50);
    char minus[512];
    snprintf(minus, sizeof(minus), "%s", s_reg_log);
    char *cut = strstr(minus, " " P55A_RWDT_OFF);
    if (cut) {
        memmove(cut, cut + strlen(" " P55A_RWDT_OFF), strlen(cut + strlen(" " P55A_RWDT_OFF)) + 1);
    }
    P55A(strcmp(s_reg_log, p55a_dl) == 0 && s_resets == 1 && host_reg_read(RTC_CNTL_WDTCONFIG0_REG) == 0 &&
         strcmp(minus, p55a_copy) == 0,
         "A5 dl: '%s' (cfg0 at the reset 0x%08X: disarmed); without the RTC watchdog's three it is the copy's",
         s_reg_log, (unsigned)host_reg_read(RTC_CNTL_WDTCONFIG0_REG));

    // A6: the dispatcher: "dl wdt 60" (two words) is a plain dl; only the one word dlwdt reaches the new branch.
    P55A(strcmp(p55a_dispatch("dl wdt 60"), "dl") == 0 && strcmp(p55a_dispatch("dlwdt 60"), "dlwdt") == 0 &&
         strcmp(p55a_dispatch("dlwdt"), "dlwdt") == 0 && strcmp(p55a_dispatch("dl"), "dl") == 0 &&
         strcmp(p55a_dispatch("dlwdt60"), "other") == 0,
         "A6 dispatch: 'dl wdt 60' -> %s, 'dlwdt 60' -> %s, 'dlwdt60' -> %s", p55a_dispatch("dl wdt 60"),
         p55a_dispatch("dlwdt 60"), p55a_dispatch("dlwdt60"));

    p55a_regs_reset(false);
    s_reg_log_on = false;
}

// ---------- batch 5.5: Update mode (update_gate.c, and power.c's request and power_enter_download, dev build) ----------
#define P55(cond, ...) do { int ok_ = (cond) ? 1 : 0; host_check(ok_, __FILE__, __LINE__, __VA_ARGS__); \
                            printf("P55 %s ", ok_ ? "PASS" : "FAIL"); printf(__VA_ARGS__); printf("\n"); } while (0)

// One case of power_enter_download through the button task: the gates set, a request made, a few polls.
static void p55_run(bool hold, bool usb, bool wifi_ran, bool wifi_on, int usb_override)
{
    p56_reset();
    s_log_on = false;
    p55a_regs_reset(hold);
    host_set_usb(usb);
    s_t_wifi_ran = wifi_ran;
    s_t_wifi = wifi_on;
    devcmd_power_set_usb(usb_override);
    s_upd_req = UPD_REQ_IDLE;
    host_store_change();
    s_p55a_returned = false;
}

static void test_power_update(void)
{
    // U1: the offer. Wi-Fi (ran or on) first ("restart first"), then no USB, then no hold, else "USB ready".
    int st_ok = 0;
    for (int m = 0; m < 16; m++) {
        bool usb = m & 1, ran = m & 2, on = m & 4, hold = m & 8;
        upd_state_t want = (ran || on) ? UPD_RESTART : !usb ? UPD_NO_USB : !hold ? UPD_NA : UPD_OK;
        st_ok += upd_state(usb, ran, on, hold) == want;
    }
    P55(st_ok == 16 && strcmp(upd_state_text(UPD_OK), "USB ready") == 0 &&
        strcmp(upd_state_text(UPD_NO_USB), "plug in USB") == 0 && strcmp(upd_state_text(UPD_RESTART), "restart first") == 0 &&
        strcmp(upd_state_text(UPD_NA), "not available") == 0,
        "U1 offer: restart first > plug in USB > not available > USB ready (%d of 16)", st_ok);

    // U2: the request machine. The UI's cancel only from REQUESTED; the button task takes REQUESTED only; abort only
    // from RUNNING; a new request from IDLE or ABORTED only.
    upd_req_t r = UPD_REQ_IDLE;
    int m_ok = 0;
    m_ok += !upd_req_cancel(&r) && r == UPD_REQ_IDLE;
    m_ok += !upd_req_take(&r) && r == UPD_REQ_IDLE;
    upd_req_abort(&r);
    m_ok += r == UPD_REQ_IDLE;
    m_ok += upd_req_request(&r) && r == UPD_REQ_REQUESTED;
    m_ok += !upd_req_request(&r) && r == UPD_REQ_REQUESTED;
    upd_req_abort(&r);
    m_ok += r == UPD_REQ_REQUESTED;
    m_ok += upd_req_cancel(&r) && r == UPD_REQ_IDLE;
    m_ok += upd_req_request(&r) && upd_req_take(&r) && r == UPD_REQ_RUNNING;
    m_ok += !upd_req_cancel(&r) && !upd_req_take(&r) && !upd_req_request(&r) && r == UPD_REQ_RUNNING;
    upd_req_abort(&r);
    m_ok += r == UPD_REQ_ABORTED;
    m_ok += !upd_req_cancel(&r) && !upd_req_take(&r) && r == UPD_REQ_ABORTED;
    m_ok += upd_req_request(&r) && r == UPD_REQ_REQUESTED;
    P55(m_ok == 12, "U2 request: IDLE -> REQUESTED -> RUNNING -> ABORTED; cancel from REQUESTED only (%d of 12)", m_ok);

    // U3: the UI gives up on ABORTED, on IDLE, or at 3 s; not before 3 s while REQUESTED or RUNNING.
    int g_ok = upd_ui_give_up(UPD_REQ_ABORTED, 0) + upd_ui_give_up(UPD_REQ_IDLE, 100) +
               !upd_ui_give_up(UPD_REQ_REQUESTED, 2999) + !upd_ui_give_up(UPD_REQ_RUNNING, 2999) +
               upd_ui_give_up(UPD_REQ_REQUESTED, 3000) + upd_ui_give_up(UPD_REQ_RUNNING, 3000);
    P55(g_ok == 6, "U3 give up: aborted, idle, or at 3000 ms (%d of 6)", g_ok);

    // U4: entered. The button task takes the request: a save, dl's 14 register operations (the RTC watchdog disabled:
    // no arm in this batch), the CPU reset; the RTC dl_flush record as dl's.
    p55_run(true, true, false, false, -1);
    int sets0 = host_store_sets();
    bool req = power_request_download();
    host_run_task(power_button_task, 20);
    P55(req && strcmp(s_reg_log, p55a_dl) == 0 && s_resets == 1 && host_store_sets() == sets0 + 1 &&
        devcmd_dl_flush_magic == DEVCMD_DL_FLUSH_MAGIC && power_download_state() == UPD_REQ_RUNNING &&
        devcmd_power_force_dl() == 1 && host_reg_read(RTC_CNTL_WDTCONFIG0_REG) == 0,
        "U4 entered: saved (sets %d -> %d), '%s', reset %d, state %d, force_dl %d", sets0, host_store_sets(), s_reg_log,
        s_resets, power_download_state(), devcmd_power_force_dl());

    // U5: aborted, each gate on its own: hold 0; no USB (even with set usb 1: the offer's test only); Wi-Fi ran; Wi-Fi
    // on. Nothing saved, no register write, no reset; the request ends ABORTED and the UI gives up at once.
    static const struct { bool hold, usb, ran, on; int ovr; const char *what; } ab[] = {
        { false, true, false, false, -1, "hold 0" }, { true, false, false, false, 1, "no USB, set usb 1" },
        { true, true, true, false, -1, "Wi-Fi ran" }, { true, true, false, true, -1, "Wi-Fi on" },
    };
    int ab_ok = 0;
    char ab_bad[96] = "";
    for (unsigned i = 0; i < sizeof(ab) / sizeof(ab[0]); i++) {
        p55_run(ab[i].hold, ab[i].usb, ab[i].ran, ab[i].on, ab[i].ovr);
        sets0 = host_store_sets();
        power_request_download();
        host_run_task(power_button_task, 20);
        bool ok = s_reg_log[0] == 0 && s_resets == 0 && host_store_sets() == sets0 &&
                  power_download_state() == UPD_REQ_ABORTED && devcmd_dl_flush_magic == 0 &&
                  upd_ui_give_up((upd_req_t)power_download_state(), 0);
        ab_ok += ok;
        if (!ok) {
            snprintf(ab_bad + strlen(ab_bad), sizeof(ab_bad) - strlen(ab_bad), " [%s: '%s' r%d s%d]", ab[i].what,
                     s_reg_log, s_resets, power_download_state());
        }
    }
    P55(ab_ok == 4, "U5 aborted: hold 0, no USB (set usb 1), Wi-Fi ran, Wi-Fi on: no save, no write, no reset (%d of 4)%s",
        ab_ok, ab_bad);

    // U6: cancelled before the button task took it: nothing happens; a cancel after it took it changes nothing.
    p55_run(true, true, false, false, -1);
    power_request_download();
    power_download_cancel();
    host_run_task(power_button_task, 20);
    bool c1 = s_reg_log[0] == 0 && s_resets == 0 && power_download_state() == UPD_REQ_IDLE;
    p55_run(true, true, false, false, -1);
    s_upd_req = UPD_REQ_RUNNING;
    power_download_cancel();
    P55(c1 && power_download_state() == UPD_REQ_RUNNING, "U6 cancel: before the take, nothing happens; once running it "
        "is not undone (state %d)", power_download_state());

    // U7: the offer through power.c: set usb 0 -> plug in USB; -1 -> the real USB; Wi-Fi -> restart first; hold 0 -> not
    // available.
    p55_run(true, true, false, false, 0);
    int o1 = power_update_offer();
    devcmd_power_set_usb(-1);
    int o2 = power_update_offer();
    host_set_usb(0);
    int o3 = power_update_offer();
    devcmd_power_set_usb(1);
    int o4 = power_update_offer();
    s_t_wifi_ran = true;
    int o5 = power_update_offer();
    s_t_wifi_ran = false;
    p55a_regs_reset(false);
    int o6 = power_update_offer();
    P55(o1 == UPD_NO_USB && o2 == UPD_OK && o3 == UPD_NO_USB && o4 == UPD_OK && o5 == UPD_RESTART && o6 == UPD_NA,
        "U7 offer in power.c: set usb 0 %d, -1 (USB) %d, -1 (none) %d, 1 %d, Wi-Fi ran %d, hold 0 %d", o1, o2, o3, o4, o5,
        o6);

    p55_run(false, false, false, false, -1);
    s_reg_log_on = false;
    s_log_on = false;
}
#else
// R2 (release build in the test harness): the branches only the release build has. power_early clears any hold and
// never sets one (PLAN D2); Update mode needs no hold at boot (release sets it itself); a long standby may end in
// the real off on USB too (the dev build's USB guard is not compiled).
static void test_power_release(void)
{
    s_log[0] = 0;
    s_log_n = 0;
    s_log_on = true;
    power_early();
    s_log_on = false;
    CHECK(strstr(s_log, "D") != NULL && strstr(s_log, "E") == NULL && strncmp(s_log, "L1", 2) == 0,
          "R2 release: power_early drives the hold pin high, clears the hold, never sets it (log '%s')", s_log);
    CHECK(power_update_hold_ok(), "R2 release: Update mode does not need a hold set at boot");
    int64_t now = 10LL * 60 * 60 * 1000;
    CHECK(power_standby_off_allowed(now, now) && power_standby_off_allowed(now - 1, now) &&
          power_standby_off_allowed(-1, now), "R2 release: the standby's real off is allowed with USB seen just now");
}
#endif

void test_power_all(void)
{
    at_ms(1000);
    power_start();                    // mutex, auto-off state at t = 1 s
    power_set_autooff(true, 8);
    power_set_timer_running(false);
#if CONFIG_LIFEPUCK_DEV_BUILD
    devcmd_power_autooff_test(10);    // 10 s timeout from now, as the run list's autooff-test 10
    const int64_t idle_ms = 15000;
    const unsigned long want_ms = 10000;
#else
    power_set_autooff(true, 5);       // R2 release: no autooff-test; the shortest step (5 min), the same race
    const int64_t idle_ms = 400000;
    const unsigned long want_ms = 300000;
#endif
    CHECK(power_autooff_timeout_ms() == want_ms, "autooff timeout %lu ms (want %lu)", (unsigned long)power_autooff_timeout_ms(),
          want_ms);

    // The device done-test, offline: 10 runs of soft-off, wait past the timeout, wake (redraw / a tap).
    int64_t t = 1000;
    int ok_runs = 0;
    for (int run = 1; run <= 10; run++) {
        t += idle_ms;                 // past the timeout
        at_ms(t);
        CHECK(!power_is_soft_off() && button_task_poll_would_soft_off(), "run %d: idle past the timeout, auto-off due",
              run);
        power_soft_off();             // what power_auto_off() does in a dev build
        CHECK(power_is_soft_off(), "run %d: soft-off", run);
        t += idle_ms;                 // wait past the timeout again while off
        at_ms(t);
        int races = s_race_seen;
        power_wake();
        bool ok = !power_is_soft_off() && s_race_seen == races && s_idle_at_wake == 0 &&
                  !button_task_poll_would_soft_off();
        CHECK(ok, "run %d: wake: soft_off %d, idle when the flag cleared %lld ms, the button task's poll would "
              "soft-off again: %s", run, power_is_soft_off(), (long long)s_idle_at_wake,
              s_race_seen != races ? "yes (the race)" : "no");
        ok_runs += ok;
        at_ms(t + 1);                 // the next button-task poll, 1 ms later
        CHECK(!button_task_poll_would_soft_off() && !power_is_soft_off(), "run %d: 1 ms after the wake: awake", run);
    }
    CHECK(ok_runs == 10 && s_sleeps == 10 && s_wakes == 10, "10/10 runs awake after the wake (%d), %d sleeps, %d wakes",
          ok_runs, s_sleeps, s_wakes);
    power_wake();                     // already awake: nothing happens
    CHECK(s_wakes == 10 && !power_is_soft_off(), "power_wake while awake: no display call");
#if CONFIG_LIFEPUCK_DEV_BUILD
    devcmd_power_autooff_test(0);
    test_power_dim();
    test_power_off_button();
    test_power_dlwdt();
    test_power_update();
#else
    test_power_release();
#endif
}
