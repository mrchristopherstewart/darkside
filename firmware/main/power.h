// Power latch (GPIO7), keep-alive hold, power button (GPIO10), soft-off and real power-off.
// Behaviour per PLAN D2 "Power behaviour of our builds (one definition)".
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "sdkconfig.h"

// Very first call in app_main: GPIO7 high, then the hold rule
// (dev: gpio_hold_en(7); release: gpio_hold_dis(7), always).
void power_early(void);

// GPIO10 as an input (no pulls). Call early in boot.
void power_button_init(void);

// Start the button task. It first waits for the press that powered the puck on to be released.
void power_start(void);

// Real power-off: runs once (a second caller parks); save (store_flush), gpio_hold_dis(7), GPIO7 low, then the screen
// off (display_sleep), wait forever. Batch 5.6 rev 3: the long press (2 s) and a standby of 30 min call it (both
// builds; dev: the standby one not while on USB).
void power_off_release(void) __attribute__((noreturn));

// Low-battery cut-off (both builds): logs and calls power_off_release().
void power_low_battery_off(float volts) __attribute__((noreturn));

bool power_hold_is_set(void);   // RTC_CNTL_DIG_PAD_HOLD_REG bit 7
int  power_hold_pin_level(void);  // GPIO7 pad level as read back
bool power_is_soft_off(void);

// Auto power-off (owner goal 2, PLAN D5 item 2; logic in autooff.c). Touches restart the idle countdown and a
// running game timer holds it, as in stock. At the timeout: standby in both builds (batch 5.6 rev 3; power.c
// power_auto_off(), the one place that decides); a standby of 30 min then ends in the real off.
void power_note_activity(void);                       // a real or injected touch (touch.c's read callback)
void power_set_autooff(bool enabled, int minutes);    // from the settings (app.c)
void power_set_autodim(bool enabled);                 // Phase 5.4: likewise
void power_set_timer_running(bool running);           // from the game (app.c)
uint32_t power_autooff_timeout_ms(void);              // 0 = never
int64_t power_idle_ms(void);

// Phase 5.4, auto-dim (autodim.h has the rule and the bits): set or clear one DIMBLK_ reason; clearing one leaves the
// others. A blocker arriving on a dimmed screen undims it within one 20 ms poll.
void power_dim_block(uint32_t reason, bool on);

// Standby (soft-off): the screen off, the hold untouched; a touch or a short press wakes it. Both builds (batch 5.6
// rev 3: the short press and the auto-standby).
void power_soft_off(void);
void power_wake(void);

// Batch 5.5, Update mode (docs/PHASE5-PLAN.md "Batch 5.5"; update_gate.h has the states). Both builds.
// What System's UPDATE MODE item offers now (an upd_state_t): USB, no Wi-Fi in this boot, and (dev builds) the hold.
int power_update_offer(void);
// The UI, once the hold-confirm completes: IDLE or ABORTED -> REQUESTED (false if one is pending or running). The
// button task takes it and runs power_enter_download(): the gates again, the hold, a save, then dl's reset into ROM
// download mode (the RTC watchdog disabled as dl does: no watchdog arm in this batch). If a gate fails, ABORTED.
bool power_request_download(void);
int power_download_state(void);     // an upd_req_t
void power_download_cancel(void);   // REQUESTED -> IDLE only; a request already taken is not stopped

#if CONFIG_LIFEPUCK_DEV_BUILD
// power_off_release() with the GPIO7-low write replaced by power_dryrun_point(),
// then the hold is set again and the result logged (PLAN D2 hands-off test).
void power_off_dryrun(void);

// The no-op where a JTAG breakpoint is set during the dry run.
void power_dryrun_point(void) __attribute__((noinline, used));

// devcmd autooff-test (dev only, RAM only): seconds > 0 replace the auto-off minutes, so a run list can test
// auto-off within seconds; 0 goes back to the setting. The on/off setting still applies.
void devcmd_power_autooff_test(int seconds);
int devcmd_power_autooff_test_s(void);

// Release plan R1.3: devcmd calls this for every non-empty line it reads, a sign of USB for the standby-off guard
// (power.c).
void power_note_usb(void);

// devcmd dim-test (dev only, RAM only; a reboot clears it, and the setting and NVS never change): AUTODIM_OVERRIDE_OFF
// disables dimming whatever the setting; seconds > 0 replace the 60 s, with the setting still applying; 0 goes back to
// the setting. Any of them restarts the idle time, so a new timeout counts from now.
void devcmd_power_dim_test(int value);
int devcmd_power_dim_test_get(void);

// devcmd dl (PLAN D8): reboot into ROM download mode, keeping the hold. Returns at once, doing nothing, if the
// hold isn't set; otherwise saves (power_save_now: store_flush), turns the watchdogs off, sets FORCE_DOWNLOAD_BOOT
// (RTC_CNTL_OPTION1_REG bit 0) and does a CPU reset (RTC_CNTL_OPTIONS0_REG SW_PROCPU_RST), and never returns.
void devcmd_power_reboot_to_download(void);

// What the store_flush() of the dl that ended the previous boot returned (keys written, 0, or -1), read from RTC
// memory at boot; -99 if this boot didn't follow a dl (or the RTC copy didn't survive download mode).
int devcmd_power_dl_flush_result(void);

// devcmd dlwdt S (batch 5.5a, PLAN Phase 0 step 3.5: the watchdog-timeout test). The gate: hold set, no Wi-Fi in this
// boot (active or ran), then S in DLWDT_MIN_S..DLWDT_MAX_S (decimal, nothing after it); *secs is set only on DLWDT_OK.
#define DLWDT_MIN_S 30
#define DLWDT_MAX_S 300
enum { DLWDT_OK = 0, DLWDT_DENY_HOLD, DLWDT_DENY_WIFI, DLWDT_USAGE };
int devcmd_power_dlwdt_gate(bool hold, bool wifi_ran, const char *arg, int *secs);

// Arms the RTC watchdog: stage 0 = a core reset after secs, stages 1-3 off. Reads WDTCONFIG0 and WDTCONFIG1 back into
// *cfg0 and *cfg1 and returns the slow clock (Hz) the ticks were computed from.
uint32_t devcmd_power_arm_rtc_wdt(int secs, uint32_t *cfg0, uint32_t *cfg1);

// devcmd_power_reboot_to_download() without its RTC watchdog disable, so an armed watchdog stays armed in download
// mode. If the hold isn't set it disarms the RTC watchdog instead (dl's three writes) and returns WDTCONFIG0 read back;
// otherwise it never returns.
uint32_t devcmd_power_reboot_to_download_wdt(void);

// RTC_CNTL_OPTION1_REG bit 0 (FORCE_DOWNLOAD_BOOT), read only: devcmd status "force_dl".
int devcmd_power_force_dl(void);

// devcmd set usb -1|0|1 (batch 5.5, RAM only): what power_update_offer() takes as the USB test (-1 = the real one).
// power_enter_download() always re-checks the real USB.
void devcmd_power_set_usb(int v);
#endif
