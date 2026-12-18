// DARKSIDE browser installer: hardware constants and timings.
// The latch register sequence and the 100 ms RTS exit pulse were first run on a real puck with Python
// esptool, then through this page (esptool-js in Chrome on Windows) on a real puck: install, restore and
// update, 2026-12-18.

/** USB ids of the ESP32-C3 built-in USB-Serial/JTAG port. */
export const USB_VID = 0x303a;
export const USB_PID = 0x1001;
export const USB_FILTERS = [{ usbVendorId: USB_VID, usbProductId: USB_PID }];

/** Web Serial receive buffer. Chrome overflows with the 255-byte default. */
export const SERIAL_BUFFER_SIZE = 1048576;
export const BAUD_RATE = 115200;

/** The puck has 4 MB of flash. A backup is always all of it. */
export const FLASH_SIZE = 0x400000;
/** JEDEC capacity byte for 4 MB (2^22). Any vendor is accepted. */
export const FLASH_CAPACITY_4MB = 0x16;

/** GPIO7 drives the power latch; GPIO10 is the power button (1 while pressed); GPIO9 is touch INT / BOOT strap. */
export const LATCH_BIT = 1 << 7;
export const BUTTON_BIT = 1 << 10;
export const TOUCH_BIT = 1 << 9;

export const IO_MUX_GPIO7 = 0x60009020; // MCU_SEL bits 14:12
export const MCU_SEL_GPIO = 0x1000;
export const MCU_SEL_MASK = 0x7000;
export const GPIO_FUNC7_OUT_SEL = 0x60004570;
export const OUT_SEL_SIMPLE_GPIO = 0x80;
export const GPIO_OUT_REG = 0x60004004;
export const GPIO_OUT_W1TS = 0x60004008;
export const GPIO_ENABLE_REG = 0x60004020;
export const GPIO_ENABLE_W1TS = 0x60004024;
export const GPIO_IN = 0x6000403c;
/** RTC_CNTL_DIG_PAD_HOLD_REG: bit 7 keeps GPIO7 driven through a core reset. */
export const PAD_HOLD_REG = 0x600080d4;

/**
 * Leave ROM and boot the app: DTR low, RTS high, wait, RTS low (device.js pulseReset). OpenPuck uses
 * 200 ms; the Python run on the owner's puck used 100 ms. Not esptool-js after("hard_reset"): in
 * 0.7.1 that never raises RTS (RUNLIST-BX).
 */
export const RESET_PULSE_MS = 200;

/**
 * RTC watchdogs. Addresses and keys from Python esptool 5.6.0 esptool/targets/esp32c3.py:80-89; the
 * disable sequence is its disable_watchdogs() (lines 228-244), which esptool runs on every
 * USB-Serial/JTAG connection (_post_connect, lines 246-250). esptool-js 0.7.1 does not do this.
 */
export const RTC_WDT_CONFIG0 = 0x60008090;
export const RTC_WDT_WPROTECT = 0x600080a8;
export const RTC_WDT_WKEY = 0x50d83aa1;
export const RTC_SWD_CONF = 0x600080ac;
export const RTC_SWD_WPROTECT = 0x600080b0;
export const RTC_SWD_WKEY = 0x8f1d312a;
export const RTC_SWD_AUTO_FEED_EN = 0x80000000;

/** The SPI1 (flash) controller. Only identify()'s flash-ID read may write here. */
export const SPI1_START = 0x60002000;

/** Backup read: 64 KB chunks, each checked by MD5, up to 10 retries per chunk. */
export const READ_CHUNK = 0x10000;
export const READ_RETRIES = 10;
export const READ_PACKET = 0x1000;
export const READ_IN_FLIGHT = 16;
export const READ_PACKET_TIMEOUT_MS = 5000;

/** Write verification: total write attempts per region when the read-back MD5 differs. */
export const WRITE_ATTEMPTS = 3;

/** Timing (milliseconds). */
export const RELEASE_TIMEOUT_MS = 60000;
export const POLL_MS = 100;
export const RELEASE_DEBOUNCE_READS = 3;
export const RELEASE_SETTLE_MS = 1000;
export const TOUCH_WAIT_MS = 10000;
export const DISCONNECT_TIMEOUT_MS = 5000;
