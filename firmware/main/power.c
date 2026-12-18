#include "power.h"

#include "autodim.h"
#include "autooff.h"
#include "board.h"
#include "display.h"
#include "store.h"
#include "touch.h"
#include "update_gate.h"
#include "wifi_mode.h"
#include "ui_poweroff.h"
#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "esp_lvgl_port.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "riscv/rv_utils.h"
#include "soc/rtc_cntl_reg.h"
#include "soc/timer_group_reg.h"
#if CONFIG_LIFEPUCK_DEV_BUILD
#include <stdlib.h>
#include "esp_attr.h"
#include "soc/rtc.h"
#endif

static const char *TAG = "power";

// Watchdog write keys: TIMG_WDT_WKEY_VALUE (soc/wdt_periph.h; the RTC WDT key has the same value, rtc_cntl_reg.h
// RTC_CNTL_WDT_WKEY default) and RTC_CNTL_SWD_WKEY_VALUE (hal/rwdt_ll.h; not included, because it includes a header
// on the R1 never-include list). Both builds since batch 5.5 (dl, and Update mode's power_enter_download).
#define DEVCMD_WDT_WKEY 0x50D83AA1u
#define DEVCMD_SWD_WKEY 0x8F1D312Au

#if CONFIG_LIFEPUCK_DEV_BUILD
#define POWER_BUILD_KIND "DEV"
#else
#define POWER_BUILD_KIND "RELEASE"
#endif

// Batch 5.6 rev 3 (the owner's design): a short press toggles standby, a long press is the real power-off (both builds).
#define POWER_LONG_PRESS_MS   2000                 // held this long: the real off
#define POWER_CUE_MS          500                  // the "POWERING OFF" cue stays up this long before the cut
#define POWER_CUE_LOCK_MS     100                  // the cue's LVGL lock wait: bounded, so the cut never waits on the UI
#define POWER_STANDBY_OFF_MS  (30 * 60 * 1000)     // standby this long: the real off (dev builds: not while on USB)
#define POWER_USB_SEEN_MS     (60 * 60 * 1000)     // dev builds: the standby-off waits this long after a sign of USB

static volatile bool s_soft_off;
// Batch 5.6: set once by power_off_release(), never cleared. Checked at the top of each button-task poll and in
// power_wake(), and a second off caller parks instead of saving and writing GPIO7 again.
static volatile bool s_powering_off;

// Auto-off state. The idle time is an int64 shared by the LVGL task (touches) and the button task (the poll), so it
// is only touched inside this spinlock.
static portMUX_TYPE s_ao_lock = portMUX_INITIALIZER_UNLOCKED;
static autooff_t s_ao;
static volatile bool s_ao_enabled = true;
static volatile int s_ao_minutes = 8;
static volatile bool s_timer_running;
static volatile int s_ao_test_s;   // dev only (devcmd autooff-test); stays 0 in release builds
// Phase 5.4, auto-dim. Its own idle clock, inside s_ao_lock: s_ao cannot serve, because autooff_poll holds it at zero
// while auto-off is disabled, and a puck with auto-off off must still dim after 60 s without a touch. A touch stamps
// both; a blocker holds this one at zero, as a running timer holds s_ao.
static autooff_t s_dim_idle;
static volatile uint32_t s_dim_block;   // the DIMBLK_ bits power_dim_block sets (the timer's and Wi-Fi's are read in the poll)
static volatile bool s_dim_enabled = true;
static volatile int s_dim_test_s;  // dev only (devcmd dim-test): AUTODIM_OVERRIDE_*, or seconds; stays 0 in release builds
static bool s_dim_fired;           // autodim_step's, on the button task only
// Standby (soft-off) and wake can be asked for by the button task and, in dev builds, by devcmd. Both builds since
// batch 5.6 rev 3 (the short press and the auto-standby).
static SemaphoreHandle_t s_soft_lock;
static StaticSemaphore_t s_soft_lock_buf;
#if CONFIG_LIFEPUCK_DEV_BUILD
// dl's store_flush result, kept in RTC fast memory (.rtc_noinit, not cleared by the CPU reset) for the next boot to
// report: devcmd status "dl_flush". The magic marks it valid; boot reads and clears it.
#define DEVCMD_DL_FLUSH_MAGIC 0x444C464Cu   // "DLFL"
static RTC_NOINIT_ATTR uint32_t devcmd_dl_flush_magic;
static RTC_NOINIT_ATTR int32_t devcmd_dl_flush_rtc;
static int devcmd_dl_flush_seen = -99;   // -99: no dl before this boot (or the RTC copy didn't survive)
static volatile int s_usb_override = -1;  // devcmd set usb (batch 5.5): -1 = the real USB test; 0 / 1: the offer's
#endif
// Batch 5.5, Update mode: the request (update_gate.h), handed from the UI to the button task; inside s_ao_lock.
static upd_req_t s_upd_req;

void power_early(void)
{
    // Write the output level before enabling the output, so the pin never drives low.
    // gpio_reset_pin() is not used: it disables the output first.
    gpio_set_level(BOARD_PIN_POWER_HOLD, 1);
    const gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << BOARD_PIN_POWER_HOLD,
        .mode = GPIO_MODE_INPUT_OUTPUT,   // output, with input enabled so the level can be read back
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&cfg);
    gpio_set_level(BOARD_PIN_POWER_HOLD, 1);
#if CONFIG_LIFEPUCK_DEV_BUILD
    gpio_hold_en(BOARD_PIN_POWER_HOLD);       // DEV: the keep-alive
#else
    gpio_hold_dis(BOARD_PIN_POWER_HOLD);      // RELEASE: always clear any hold (PLAN D2)
#endif
}

void power_button_init(void)
{
    const gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << BOARD_PIN_BUTTON,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&cfg);
    ESP_LOGI(TAG, "boot: %s build, hold=%d, gpio7=%d, button=%d",
             POWER_BUILD_KIND, power_hold_is_set(),
             power_hold_pin_level(), gpio_get_level(BOARD_PIN_BUTTON));
}

bool power_hold_is_set(void)
{
    return (REG_READ(RTC_CNTL_DIG_PAD_HOLD_REG) & BIT(BOARD_PIN_POWER_HOLD)) != 0;
}

int power_hold_pin_level(void)
{
    return gpio_get_level(BOARD_PIN_POWER_HOLD);
}

bool power_is_soft_off(void)
{
    return s_soft_off;
}

static int64_t power_now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

void power_note_activity(void)
{
    int64_t now = power_now_ms();
    portENTER_CRITICAL_SAFE(&s_ao_lock);
    autooff_activity(&s_ao, now);
    autooff_activity(&s_dim_idle, now);
    portEXIT_CRITICAL_SAFE(&s_ao_lock);
}

void power_dim_block(uint32_t reason, bool on)
{
    portENTER_CRITICAL_SAFE(&s_ao_lock);
    s_dim_block = on ? s_dim_block | reason : s_dim_block & ~reason;
    portEXIT_CRITICAL_SAFE(&s_ao_lock);
}

void power_set_autodim(bool enabled)
{
    s_dim_enabled = enabled;
}

void power_set_autooff(bool enabled, int minutes)
{
    s_ao_enabled = enabled;
    s_ao_minutes = minutes;
}

void power_set_timer_running(bool running)
{
    s_timer_running = running;
}

uint32_t power_autooff_timeout_ms(void)
{
    return autooff_timeout_ms(s_ao_enabled, s_ao_minutes, s_ao_test_s);
}

int64_t power_idle_ms(void)
{
    int64_t now = power_now_ms();
    portENTER_CRITICAL_SAFE(&s_ao_lock);
    int64_t idle = autooff_idle_ms(&s_ao, now);
    portEXIT_CRITICAL_SAFE(&s_ao_lock);
    return idle;
}

// Every off path saves first (carry-forward 5): power_off_release(), power_off_dryrun(), dl, and soft-off. The
// result never stops the off path: store_flush() returns within its bounded lock waits (G1) and the caller goes on.
static int power_save_now(void)
{
    return store_flush();
}

// Standby: the screen off (backlight, LVGL, panel), the hold untouched; a touch or a short press wakes it.
void power_soft_off(void)
{
    if (!s_soft_off) {
        power_save_now();   // before the LVGL pause; the hold is untouched
    }
    xSemaphoreTake(s_soft_lock, portMAX_DELAY);
    if (!s_soft_off) {
        ESP_LOGI(TAG, "soft-off");
        display_sleep(true);
        s_soft_off = true;
    }
    xSemaphoreGive(s_soft_lock);
}

void power_wake(void)
{
    xSemaphoreTake(s_soft_lock, portMAX_DELAY);
    if (s_soft_off && !s_powering_off) {   // batch 5.6: never wake once the real off has started
        ESP_LOGI(TAG, "wake");
        touch_swallow_until_release();   // the tap that wakes the puck must not also count as a life tap
        // Waking restarts the auto-off countdown, BEFORE the flag clears (carry-forward 26): the button task polls
        // the idle time whenever s_soft_off is false, and with the old order (note after unlock) it could read the
        // stale idle time from before the soft-off and soft-off again at once.
        power_note_activity();
        s_soft_off = false;
        display_sleep(false);
    }
    xSemaphoreGive(s_soft_lock);
}

static void __attribute__((noreturn)) power_off_park(void)
{
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

// Batch 5.6: runs once (the test-and-set below; a second caller parks). The cut comes first (hold off, GPIO7 low), so it
// never waits on the display locks (only on store_flush's, bounded at 500 ms each); then the screen goes dark, so if
// the rail stays up (an external supply) the puck shows a dark screen with LVGL stopped, not a frozen UI. Recovery then
// is to unplug (GPIO7 is low and the hold is off, so the rail drops), and a press boots.
void power_off_release(void)
{
    portENTER_CRITICAL_SAFE(&s_ao_lock);
    bool already = s_powering_off;
    s_powering_off = true;
    portEXIT_CRITICAL_SAFE(&s_ao_lock);
    if (already) {
        power_off_park();
    }
    ESP_LOGW(TAG, "power_off_release: releasing hold and driving GPIO7 low");
    power_save_now();
    gpio_hold_dis(BOARD_PIN_POWER_HOLD);
    gpio_set_level(BOARD_PIN_POWER_HOLD, 0);
    // Both builds (rev 3: standby exists in release too, so s_soft_off can be true there): the display is slept once.
    xSemaphoreTake(s_soft_lock, portMAX_DELAY);
    if (!s_soft_off) {
        if (display_lv_disp() != NULL) {   // set last by display_init: the panel and LVGL port exist
            display_sleep(true);
        }
        s_soft_off = true;   // so a later soft-off does nothing
    }
    xSemaphoreGive(s_soft_lock);
    power_off_park();
}

void power_low_battery_off(float volts)
{
    ESP_LOGW(TAG, "low battery (%.2f V): powering off", volts);
    power_off_release();
}

#if CONFIG_LIFEPUCK_DEV_BUILD
void power_dryrun_point(void)
{
    asm volatile("");
}

void power_off_dryrun(void)
{
    ESP_LOGW(TAG, "poweroff-dryrun: start (hold=%d, gpio7=%d)", power_hold_is_set(), power_hold_pin_level());
    power_save_now();
    gpio_hold_dis(BOARD_PIN_POWER_HOLD);
    int hold_at_point = power_hold_is_set();
    power_dryrun_point();                       // instead of gpio_set_level(7, 0)
    gpio_hold_en(BOARD_PIN_POWER_HOLD);         // restore the keep-alive
    ESP_LOGW(TAG, "poweroff-dryrun: hold at point=%d, hold after=%d, gpio7=%d",
             hold_at_point, power_hold_is_set(), power_hold_pin_level());
}

void devcmd_power_autooff_test(int seconds)
{
    s_ao_test_s = seconds > 0 ? seconds : 0;
    power_note_activity();   // the new timeout counts from now
}

int devcmd_power_autooff_test_s(void)
{
    return s_ao_test_s;
}

void devcmd_power_dim_test(int value)
{
    s_dim_test_s = value;
    power_note_activity();   // the new timeout counts from now
}

int devcmd_power_dim_test_get(void)
{
    return s_dim_test_s;
}

int devcmd_power_dl_flush_result(void)
{
    return devcmd_dl_flush_seen;
}

void devcmd_power_reboot_to_download(void)
{
    if (!power_hold_is_set()) {
        return;   // a reset without the hold would drop power
    }
    devcmd_dl_flush_rtc = power_save_now();
    devcmd_dl_flush_magic = DEVCMD_DL_FLUSH_MAGIC;
    rv_utils_intr_global_disable();   // as esp_restart_noos(); nothing else runs from here on
    // Watchdogs off, as OpenOCD's halted handler (esp32c3.cfg esp32c3_wdt_disable) left them for every Route A
    // enter. A CPU reset doesn't reset them, and in ROM download mode nothing feeds them. esp_restart_noos() is
    // not used: it arms the RTC watchdog (1 s per stage: a core reset, then an RTC reset, which clears the hold),
    // and in download mode nothing disarms it until esptool connects.
    REG_WRITE(TIMG_WDTWPROTECT_REG(0), DEVCMD_WDT_WKEY);
    REG_WRITE(TIMG_WDTCONFIG0_REG(0), 0);
    REG_WRITE(TIMG_WDTWPROTECT_REG(0), 0);
    REG_WRITE(TIMG_WDTWPROTECT_REG(1), DEVCMD_WDT_WKEY);
    REG_WRITE(TIMG_WDTCONFIG0_REG(1), 0);
    REG_WRITE(TIMG_WDTWPROTECT_REG(1), 0);
    REG_WRITE(RTC_CNTL_WDTWPROTECT_REG, DEVCMD_WDT_WKEY);
    REG_WRITE(RTC_CNTL_WDTCONFIG0_REG, 0);
    REG_WRITE(RTC_CNTL_WDTWPROTECT_REG, 0);
    REG_WRITE(RTC_CNTL_SWD_WPROTECT_REG, DEVCMD_SWD_WKEY);   // super watchdog: auto-feed, as the bootloader sets it
    REG_SET_BIT(RTC_CNTL_SWD_CONF_REG, RTC_CNTL_SWD_AUTO_FEED_EN);
    REG_WRITE(RTC_CNTL_SWD_WPROTECT_REG, 0);
    // Then the same two writes route_a.tcl enter makes: OPTION1 bit 0 (force download), OPTIONS0 bit 5 (CPU reset).
    REG_SET_BIT(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);
    REG_SET_BIT(RTC_CNTL_OPTIONS0_REG, RTC_CNTL_SW_PROCPU_RST);
    for (;;) {
    }
}

// Batch 5.5a (devcmd dlwdt; docs/PHASE5-PLAN.md "Batch 5.5a", PLAN Phase 0 step 3.5): the RTC watchdog armed with a
// core reset, then dl's CPU reset into ROM download mode without dl's RTC watchdog disable, to learn whether the core
// reset brings the app back. The values (ESP32-C3 TRM, RTC watchdog; soc/rtc_cntl_reg.h):
//   WDTCONFIG0: WDT_EN (bit 31); STG0 (bits 30:28) = RTC_WDT_STG_SEL_RESET_SYSTEM (3), the TRM's core reset (the
//     digital core, not the RTC domain; esp_restart_noos's stage 0; reset cause 0x09, RTC watchdog core reset); the CPU
//     and system reset pulse lengths (bits 18:16 and 15:13) = 7, 3.2 us (hal/wdt_types.h WDT_RESET_SIG_LENGTH_3_2us, as
//     wdt_hal_init sets them; not included). Stages 1-3 off; no flash-boot mode.
//   WDTCONFIG1: stage 0's timeout. The hardware applies an implicit multiplier of 2 << WDT_DELAY_SEL to it
//     (hal/rwdt_ll.h rwdt_ll_config_stage, not included: it reads that field). The field is assumed 0, its default,
//     so the register holds secs x slow_hz / 2, as esp_restart_noos computes it.
#define DLWDT_RESET_LEN_3200NS 7u
#define DLWDT_CFG0 (RTC_CNTL_WDT_EN | ((uint32_t)RTC_WDT_STG_SEL_RESET_SYSTEM << RTC_CNTL_WDT_STG0_S) | \
                    (DLWDT_RESET_LEN_3200NS << RTC_CNTL_WDT_CPU_RESET_LENGTH_S) | \
                    (DLWDT_RESET_LEN_3200NS << RTC_CNTL_WDT_SYS_RESET_LENGTH_S))

int devcmd_power_dlwdt_gate(bool hold, bool wifi_ran, const char *arg, int *secs)
{
    if (!hold) {
        return DLWDT_DENY_HOLD;
    }
    if (wifi_ran) {
        return DLWDT_DENY_WIFI;
    }
    char *end = NULL;
    long v = arg ? strtol(arg, &end, 10) : 0;
    if (arg == NULL || end == arg || *end != '\0' || v < DLWDT_MIN_S || v > DLWDT_MAX_S) {
        return DLWDT_USAGE;
    }
    *secs = (int)v;
    return DLWDT_OK;
}

uint32_t devcmd_power_arm_rtc_wdt(int secs, uint32_t *cfg0, uint32_t *cfg1)
{
    uint32_t slow_hz = rtc_clk_slow_freq_get_hz();
    uint32_t ticks = (uint32_t)(((uint64_t)secs * slow_hz) >> 1);
    REG_WRITE(RTC_CNTL_WDTWPROTECT_REG, DEVCMD_WDT_WKEY);
    REG_WRITE(RTC_CNTL_WDTCONFIG0_REG, 0);                  // off while stage 0 is set
    REG_WRITE(RTC_CNTL_WDTCONFIG1_REG, ticks);
    REG_WRITE(RTC_CNTL_WDTFEED_REG, RTC_CNTL_WDT_FEED);     // the count starts from 0
    REG_WRITE(RTC_CNTL_WDTCONFIG0_REG, DLWDT_CFG0);
    REG_WRITE(RTC_CNTL_WDTWPROTECT_REG, 0);
    *cfg0 = REG_READ(RTC_CNTL_WDTCONFIG0_REG);
    *cfg1 = REG_READ(RTC_CNTL_WDTCONFIG1_REG);
    return slow_hz;
}

// A copy of devcmd_power_reboot_to_download (which stays unchanged) without its three RTC watchdog writes.
uint32_t devcmd_power_reboot_to_download_wdt(void)
{
    if (!power_hold_is_set()) {
        // A reset without the hold would drop power. Never return to a running app with the watchdog armed: dl's
        // three writes disarm it, and the read-back goes into the reply.
        REG_WRITE(RTC_CNTL_WDTWPROTECT_REG, DEVCMD_WDT_WKEY);
        REG_WRITE(RTC_CNTL_WDTCONFIG0_REG, 0);
        REG_WRITE(RTC_CNTL_WDTWPROTECT_REG, 0);
        return REG_READ(RTC_CNTL_WDTCONFIG0_REG);
    }
    devcmd_dl_flush_rtc = power_save_now();
    devcmd_dl_flush_magic = DEVCMD_DL_FLUSH_MAGIC;
    rv_utils_intr_global_disable();   // as esp_restart_noos(); nothing else runs from here on
    // The main watchdogs off, as dl; the RTC watchdog stays as devcmd_power_arm_rtc_wdt set it.
    REG_WRITE(TIMG_WDTWPROTECT_REG(0), DEVCMD_WDT_WKEY);
    REG_WRITE(TIMG_WDTCONFIG0_REG(0), 0);
    REG_WRITE(TIMG_WDTWPROTECT_REG(0), 0);
    REG_WRITE(TIMG_WDTWPROTECT_REG(1), DEVCMD_WDT_WKEY);
    REG_WRITE(TIMG_WDTCONFIG0_REG(1), 0);
    REG_WRITE(TIMG_WDTWPROTECT_REG(1), 0);
    REG_WRITE(RTC_CNTL_SWD_WPROTECT_REG, DEVCMD_SWD_WKEY);   // super watchdog: auto-feed, as the bootloader sets it
    REG_SET_BIT(RTC_CNTL_SWD_CONF_REG, RTC_CNTL_SWD_AUTO_FEED_EN);
    REG_WRITE(RTC_CNTL_SWD_WPROTECT_REG, 0);
    REG_SET_BIT(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);
    REG_SET_BIT(RTC_CNTL_OPTIONS0_REG, RTC_CNTL_SW_PROCPU_RST);
    for (;;) {
    }
}

int devcmd_power_force_dl(void)
{
    return (REG_READ(RTC_CNTL_OPTION1_REG) & RTC_CNTL_FORCE_DOWNLOAD_BOOT) ? 1 : 0;
}

void devcmd_power_set_usb(int v)
{
    s_usb_override = v < 0 ? -1 : v > 0;
}
#endif

// THE auto-off action (PLAN D2 "one definition"; owner goal 2). Batch 5.6 rev 3 (the owner's design): auto-STANDBY in
// both builds (release was the real off). A standby that lasts POWER_STANDBY_OFF_MS ends in the real off (the button
// task). noinline so the suites can check it in both ELFs' disassembly.
static void __attribute__((noinline)) power_auto_off(void)
{
    ESP_LOGW(TAG, "auto-off: idle %lld ms, timeout %lu ms", (long long)power_idle_ms(),
             (unsigned long)power_autooff_timeout_ms());
    power_soft_off();
}

// Batch 5.6 rev 3: a short press (released before POWER_LONG_PRESS_MS) toggles standby.
static void __attribute__((noinline)) power_on_short_press(void)
{
    if (s_soft_off) {
        power_wake();
    } else {
        power_soft_off();
    }
}

// Batch 5.6 rev 3: the long press, acted on while still held: the cue (awake only; the lock is bounded and a busy one
// skips it, so the cut never waits on the UI; the LVGL task draws the cue during the pause), then the real off. In
// standby, or with no display (display_init failed), no cue.
static void __attribute__((noinline)) power_on_long_press(void)
{
    ESP_LOGW(TAG, "long press: powering off");
    if (!s_soft_off && display_lv_disp() != NULL && lvgl_port_lock(POWER_CUE_LOCK_MS)) {
        if (display_is_dimmed()) {
            display_dim(false);   // a dimmed screen shows the cue at full brightness (L3: s_bl_lock under the LVGL lock)
        }
        ui_poweroff_cue_locked();
        lvgl_port_unlock();
        vTaskDelay(pdMS_TO_TICKS(POWER_CUE_MS));
    }
    power_off_release();
}

// Batch 5.6 rev 3: may a long standby end in the real off now? Dev builds: not while on USB (the bench under the
// keep-alive). Release plan R1.3: "on USB" is any sign of it within POWER_USB_SEEN_MS (usb_seen_ms, kept by the
// button task): usb_serial_jtag_is_connected() alone read false on a host-suspended port, and the off fired on USB.
static bool power_standby_off_allowed(int64_t usb_seen_ms, int64_t now)
{
#if CONFIG_LIFEPUCK_DEV_BUILD
    return !autooff_usb_recent(usb_seen_ms, now, POWER_USB_SEEN_MS);
#else
    (void)usb_seen_ms;
    (void)now;
    return true;
#endif
}

#if CONFIG_LIFEPUCK_DEV_BUILD
static volatile bool s_usb_note;   // a devcmd line arrived; the button task takes it (its clock, its variable)

void power_note_usb(void)
{
    s_usb_note = true;
}
#endif

// The dim's poll: dims after the idle time, and a dimmed screen with a blocker now up (or the setting off) comes back.
static void power_dim_poll(int64_t now)
{
    uint32_t block = (s_timer_running ? DIMBLK_TIMER : 0u) | (wifi_mode_active() ? DIMBLK_WIFI : 0u);
    portENTER_CRITICAL(&s_ao_lock);
    block |= s_dim_block;
    if (block) {
        autooff_activity(&s_dim_idle, now);
    }
    int64_t idle = autooff_idle_ms(&s_dim_idle, now);
    portEXIT_CRITICAL(&s_ao_lock);
    bool enabled = s_dim_enabled;
    uint32_t timeout = AUTODIM_TIMEOUT_MS;
    autodim_apply_override(s_dim_test_s, &enabled, &timeout);
    autodim_action_t act = autodim_step(&s_dim_fired, autodim_should_dim(enabled, idle, timeout, block), display_is_dimmed());
    if (act != AUTODIM_NONE) {
        display_dim(act == AUTODIM_DIM);
    }
}

// ---------- Batch 5.5: Update mode (docs/PHASE5-PLAN.md "Batch 5.5"; PLAN D2 "Update mode") ----------
// Entering ROM download mode from the puck's own menu: the hold, a save (NVS only, through store.c), then dl's reset.
// Offered only on USB with no Wi-Fi in this boot; the button task re-checks both before it acts.
static bool power_update_hold_ok(void)
{
#if CONFIG_LIFEPUCK_DEV_BUILD
    return power_hold_is_set();   // set at every boot (power_early); a reset without it would drop power
#else
    return true;                  // release sets the hold itself (power_enter_download); the next boot clears it
#endif
}

int power_update_offer(void)
{
    bool usb = usb_serial_jtag_is_connected();
#if CONFIG_LIFEPUCK_DEV_BUILD
    if (s_usb_override >= 0) {
        usb = s_usb_override != 0;
    }
#endif
    return upd_state(usb, wifi_mode_ran(), wifi_mode_active(), power_update_hold_ok());
}

bool power_request_download(void)
{
    portENTER_CRITICAL_SAFE(&s_ao_lock);
    bool ok = upd_req_request(&s_upd_req);
    portEXIT_CRITICAL_SAFE(&s_ao_lock);
    return ok;
}

int power_download_state(void)
{
    portENTER_CRITICAL_SAFE(&s_ao_lock);
    upd_req_t r = s_upd_req;
    portEXIT_CRITICAL_SAFE(&s_ao_lock);
    return r;
}

void power_download_cancel(void)
{
    portENTER_CRITICAL_SAFE(&s_ao_lock);
    upd_req_cancel(&s_upd_req);
    portEXIT_CRITICAL_SAFE(&s_ao_lock);
}

static bool power_download_take(void)
{
    portENTER_CRITICAL(&s_ao_lock);
    bool take = upd_req_take(&s_upd_req);
    portEXIT_CRITICAL(&s_ao_lock);
    return take;
}

static void power_download_abort(const char *why)
{
    ESP_LOGW(TAG, "update mode: not entered (%s)", why);
    portENTER_CRITICAL(&s_ao_lock);
    upd_req_abort(&s_upd_req);
    portEXIT_CRITICAL(&s_ao_lock);
}

// Run by the button task for a request it took. Returns only if it aborted (the request is then ABORTED). Otherwise:
// the hold, a save, then a separate copy of dl's 14 register operations (devcmd_power_reboot_to_download, unchanged:
// the watchdogs off, the RTC one included, then FORCE_DOWNLOAD_BOOT and a CPU reset), and it never returns. noinline,
// as power_auto_off, so the suites find it in both ELFs.
static void __attribute__((noinline)) power_enter_download(void)
{
    if (!usb_serial_jtag_is_connected() || wifi_mode_ran() || wifi_mode_active()) {
        power_download_abort("no USB, or Wi-Fi in this boot");   // the real USB test (devcmd set usb is the offer's)
        return;
    }
#if CONFIG_LIFEPUCK_DEV_BUILD
    if (!power_hold_is_set()) {
        power_download_abort("hold=0");
        return;
    }
#else
    gpio_hold_en(BOARD_PIN_POWER_HOLD);   // the reset must not drop power; release's next boot clears it (power_early)
    if (!power_hold_is_set()) {
        power_download_abort("hold not set");
        return;
    }
#endif
    ESP_LOGW(TAG, "update mode: rebooting into ROM download mode");
#if CONFIG_LIFEPUCK_DEV_BUILD
    devcmd_dl_flush_rtc = power_save_now();   // as dl: devcmd status dl_flush after the next boot
    devcmd_dl_flush_magic = DEVCMD_DL_FLUSH_MAGIC;
#else
    power_save_now();
#endif
    rv_utils_intr_global_disable();
    REG_WRITE(TIMG_WDTWPROTECT_REG(0), DEVCMD_WDT_WKEY);
    REG_WRITE(TIMG_WDTCONFIG0_REG(0), 0);
    REG_WRITE(TIMG_WDTWPROTECT_REG(0), 0);
    REG_WRITE(TIMG_WDTWPROTECT_REG(1), DEVCMD_WDT_WKEY);
    REG_WRITE(TIMG_WDTCONFIG0_REG(1), 0);
    REG_WRITE(TIMG_WDTWPROTECT_REG(1), 0);
    REG_WRITE(RTC_CNTL_WDTWPROTECT_REG, DEVCMD_WDT_WKEY);
    REG_WRITE(RTC_CNTL_WDTCONFIG0_REG, 0);
    REG_WRITE(RTC_CNTL_WDTWPROTECT_REG, 0);
    REG_WRITE(RTC_CNTL_SWD_WPROTECT_REG, DEVCMD_SWD_WKEY);
    REG_SET_BIT(RTC_CNTL_SWD_CONF_REG, RTC_CNTL_SWD_AUTO_FEED_EN);
    REG_WRITE(RTC_CNTL_SWD_WPROTECT_REG, 0);
    REG_SET_BIT(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);
    REG_SET_BIT(RTC_CNTL_OPTIONS0_REG, RTC_CNTL_SW_PROCPU_RST);
    for (;;) {
    }
}

static void power_button_task(void *arg)
{
    // Wait for the press that powered the puck on to be released (as stock).
    while (gpio_get_level(BOARD_PIN_BUTTON) == 1) {
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    ESP_LOGI(TAG, "button released; button logic armed");

    int high_count = 0;
    int64_t press_ms = -1;        // when the press debounced (two samples, 20 ms apart); -1: no press
    bool long_done = false;
    int64_t standby_ms = -1;      // when this task first saw the puck in standby (whatever put it there); -1: awake
    int64_t usb_seen_ms = -1;     // dev: the last sign of USB (host SOF traffic, the charge pin low, a devcmd line)
    for (;;) {
        if (s_powering_off) {   // batch 5.6: another task is powering off; do nothing until the rail drops
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        if (power_download_take()) {   // batch 5.5: Update mode, asked for by the UI
            power_enter_download();    // returns only if it aborted
        }
        if (gpio_get_level(BOARD_PIN_BUTTON) == 1) {
            if (high_count < 2) {
                high_count++;
            }
            if (high_count >= 2) {   // timed by the clock, not by polls (store_flush can stretch a poll)
                if (press_ms < 0) {
                    press_ms = power_now_ms();
                } else if (!long_done && power_now_ms() - press_ms >= POWER_LONG_PRESS_MS) {
                    long_done = true;
                    power_on_long_press();
                }
            }
        } else {
            if (press_ms >= 0 && !long_done) {
                power_on_short_press();   // acted on at the release
            }
            high_count = 0;
            press_ms = -1;
            long_done = false;
        }
        if (s_soft_off && touch_any_pressed()) {
            power_wake();
        }
#if CONFIG_LIFEPUCK_DEV_BUILD
        if (s_usb_note || usb_serial_jtag_is_connected() || gpio_get_level(BOARD_PIN_CHARGING) == 0) {
            s_usb_note = false;
            usb_seen_ms = power_now_ms();
        }
#endif
        if (s_soft_off) {
            int64_t now = power_now_ms();
            if (standby_ms < 0) {
                standby_ms = now;
            } else if (now - standby_ms >= POWER_STANDBY_OFF_MS && power_standby_off_allowed(usb_seen_ms, now)) {
                ESP_LOGW(TAG, "standby %lld ms: powering off", (long long)(now - standby_ms));
                power_off_release();
            }
        } else {
            standby_ms = -1;
        }
        if (!s_soft_off) {
            int64_t now = power_now_ms();
            uint32_t timeout = power_autooff_timeout_ms();
            portENTER_CRITICAL(&s_ao_lock);
            bool off = autooff_poll(&s_ao, now, timeout, s_timer_running);
            portEXIT_CRITICAL(&s_ao_lock);
            if (off) {
                power_auto_off();
            }
            power_dim_poll(now);
        }
        display_bl_tick();   // the ramp: 15 steps, 20 ms apart
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void power_start(void)
{
    s_soft_lock = xSemaphoreCreateMutexStatic(&s_soft_lock_buf);
#if CONFIG_LIFEPUCK_DEV_BUILD
    if (devcmd_dl_flush_magic == DEVCMD_DL_FLUSH_MAGIC) {   // the previous boot ended in dl
        devcmd_dl_flush_seen = devcmd_dl_flush_rtc;
        ESP_LOGI(TAG, "boot after dl: its store_flush returned %d", devcmd_dl_flush_seen);
    }
    devcmd_dl_flush_magic = 0;
#endif
    autooff_init(&s_ao, power_now_ms());
    autooff_init(&s_dim_idle, power_now_ms());
    // 4 KB (was 3 KB): the button and auto-off paths now reach store_flush() (NVS writes) on this task.
    xTaskCreate(power_button_task, "button", 4096, NULL, 10, NULL);
}
