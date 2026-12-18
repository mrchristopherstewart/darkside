// Auto power-off idle logic (owner goal 2, PLAN D5 item 2). PURE C, host-tested. power.c polls it; what happens at
// the timeout (dev: soft-off; release: the real power-off) is decided in ONE place, power.c power_auto_off().
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int64_t last_activity_ms;
} autooff_t;

void autooff_init(autooff_t *a, int64_t now_ms);

// A touch (real or injected) or a wake: the idle countdown starts again.
void autooff_activity(autooff_t *a, int64_t now_ms);

// The timeout in ms: 0 = never. test_s > 0 (a dev-only devcmd) replaces the minutes, but not the on/off switch.
uint32_t autooff_timeout_ms(bool enabled, int minutes, int test_s);

// Call regularly. A running game timer counts as activity, as in stock (it keeps zeroing the idle counter), so the
// full timeout starts again once the timer stops. Returns true once idle for timeout_ms (never when timeout_ms = 0).
bool autooff_poll(autooff_t *a, int64_t now_ms, uint32_t timeout_ms, bool timer_running);

// Milliseconds idle so far.
int64_t autooff_idle_ms(const autooff_t *a, int64_t now_ms);

// Release plan R1.3 (dev builds' standby-off guard): "on USB", inferred. This board has no VBUS pin, and
// usb_serial_jtag_is_connected() reads false while the host has the port suspended (no SOF packets), so power.c keeps
// the last time any sign of USB was seen (host traffic, the charge pin low, a devcmd line; -1 = never). True while that
// is under window_ms ago.
bool autooff_usb_recent(int64_t last_seen_ms, int64_t now_ms, int64_t window_ms);
