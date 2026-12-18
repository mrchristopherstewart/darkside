// Adapted in part from OpenPuck installer/js/device.js (https://github.com/wavemoran/openpuck).
// OpenPuck: Copyright 2026 David Moran and contributors. Licensed under the Apache License,
// Version 2.0 (see js/install/README.md, THIRD_PARTY). Modified by the DARKSIDE contributors:
// the latch uses DARKSIDE's register sequence (RUNLIST-BH BH3, run on the owner's puck with Python
// esptool), the button is polled with a debounce and a liveness check, the two exits follow
// RUNLIST-BX, the RTC watchdogs are switched as Python esptool does, and a puck left in the loader
// can be reached again (recoverFromRom).
//
// Talking to the puck: connect into ROM, identify, latch power, wait for release, exit.
import { ESPLoader } from "../vendor/esptool-js/bundle.js";
import {
  BAUD_RATE, BUTTON_BIT, FLASH_CAPACITY_4MB, GPIO_ENABLE_REG, GPIO_ENABLE_W1TS, GPIO_FUNC7_OUT_SEL, GPIO_IN,
  GPIO_OUT_REG, GPIO_OUT_W1TS, IO_MUX_GPIO7, LATCH_BIT, MCU_SEL_GPIO, MCU_SEL_MASK, OUT_SEL_SIMPLE_GPIO,
  PAD_HOLD_REG, POLL_MS, RELEASE_DEBOUNCE_READS, RELEASE_SETTLE_MS, RELEASE_TIMEOUT_MS, RESET_PULSE_MS,
  RTC_SWD_AUTO_FEED_EN, RTC_SWD_CONF, RTC_SWD_WKEY, RTC_SWD_WPROTECT, RTC_WDT_CONFIG0, RTC_WDT_WKEY,
  RTC_WDT_WPROTECT, SERIAL_BUFFER_SIZE, TOUCH_BIT, TOUCH_WAIT_MS, DISCONNECT_TIMEOUT_MS,
} from "./constants.js";
import { guardedFlashIdRead, guardedRegWrite, lockLoader } from "./guard-install.js";
import { FastTransport, sleep as realSleep, withTimeout } from "./transport.js";

const hex = (n) => `0x${(n >>> 0).toString(16).padStart(8, "0")}`;
const msg = (e) => e?.message ?? String(e);
/** An error from the install guard (guard-install.js) or a bad argument, as opposed to the port going away. */
const isGuardOrCodeError = (e) => e instanceof RangeError || /^Blocked|must be locked|Another guarded/.test(msg(e));
const SIGNAL_TIMEOUT_MS = 3000;
/** SWD_CONF bits compared on read-back: 17-27, 30 and 31. Bits 0-1 are read-only status, 28-29 write-only; 2-16 are left out too. */
const SWD_CONF_COMPARED = 0xcffe0000;

/**
 * Open the port (1 MiB buffer), connect to the ROM loader and start the stub.
 * "default_reset" resets into ROM (the user must already be holding the power button);
 * "no_reset" talks to a puck that is already sitting in the loader (recoverFromRom).
 * @param {object} port Web Serial port
 * @param {{log?: (m: string) => void, mode?: "default_reset"|"no_reset"}} [options]
 * @returns {Promise<{loader: object, transport: object}>}
 */
export async function openLoader(port, { log, mode = "default_reset" } = {}) {
  const transport = new FastTransport(port, false);
  const loader = new ESPLoader({
    transport,
    baudrate: BAUD_RATE,
    romBaudrate: BAUD_RATE,
    serialOptions: { bufferSize: SERIAL_BUFFER_SIZE },
    terminal: { clean() {}, writeLine: (m) => log?.(`esptool: ${m}`), write: (m) => log?.(`esptool: ${m}`) },
  });
  try {
    // On 303A:1001 esptool-js picks UsbJtagSerialReset for default_reset (esptool's usb-reset).
    // main() writes the stub into RAM and reads the flash ID before identify() locks the loader.
    await loader.main(mode);
  } catch (e) {
    await safeDisconnect(transport);
    throw e;
  }
  return { loader, transport };
}

/** JEDEC flash ID check: any vendor, 4 MB capacity. */
export function checkFlashId(flashId) {
  const id = flashId >>> 0;
  const capacity = (id >>> 16) & 0xff;
  const manufacturer = id & 0xff;
  if (id === 0 || id === 0xffffff || manufacturer === 0x00 || manufacturer === 0xff) {
    return { ok: false, message: `The flash chip did not answer properly (ID ${hex(id)}).` };
  }
  if (capacity !== FLASH_CAPACITY_4MB) {
    return { ok: false, message: `This puck's flash is not 4 MB (ID ${hex(id)}, capacity byte 0x${capacity.toString(16)}).` };
  }
  return { ok: true, message: "" };
}

/**
 * Identify the chip and lock the loader. The flash-ID read runs on the locked loader, with register
 * writes allowed in the SPI1 controller only (guardedFlashIdRead).
 * @param {object} loader esptool-js loader after main()
 * @returns {Promise<{chip: string, chipRevision: (number|null), mac: string, flashId: number}>}
 */
export async function identify(loader) {
  const chip = String(loader.chip?.CHIP_NAME ?? "");
  if (chip !== "ESP32-C3") throw new Error(`This is not a Life Puck (found ${chip || "an unknown chip"}, need ESP32-C3). Nothing was written.`);
  lockLoader(loader);
  const mac = String(await loader.chip.readMac(loader)).toLowerCase();
  let chipRevision = null;
  try { chipRevision = loader.chip.getChipRevision ? await loader.chip.getChipRevision(loader) : null; } catch (_) { /* optional */ }
  const flashId = (await guardedFlashIdRead(loader)) >>> 0;
  const check = checkFlashId(flashId);
  if (!check.ok) throw new Error(`${check.message} Nothing was written.`);
  return { chip, chipRevision, mac, flashId };
}

/**
 * Switch the RTC watchdogs the way Python esptool does at every USB-Serial/JTAG connection
 * (esptool 5.6.0 esptool/targets/esp32c3.py: disable_watchdogs() at 228-244, called from
 * _post_connect() at 246-250), because otherwise they can reset the chip mid-flash. esptool-js 0.7.1
 * does not do this. The six writes are esptool's, in its order, every time. esptool does not read
 * anything back; here the two registers it configures are read back: WDTCONFIG0 must read 0, and
 * SWD_CONF must hold what was written in its read/write bits, with AUTO_FEED_EN set. In SWD_CONF,
 * bits 0-1 are read-only status and bits 28-29 write-only (ESP-IDF v5.4.4 rtc_cntl_reg.h:1707-1755),
 * so those are not compared. The write-protect registers are not read back.
 * @param {object} loader locked loader
 * @param {(m: string) => void} [log]
 * @returns {Promise<{wdtConfig0: number, swdConf: number}>} the values written
 */
export async function disableWatchdogs(loader, log = () => {}) {
  await guardedRegWrite(loader, RTC_WDT_WPROTECT, RTC_WDT_WKEY); // esp32c3.py:233
  await guardedRegWrite(loader, RTC_WDT_CONFIG0, 0); // :234
  await guardedRegWrite(loader, RTC_WDT_WPROTECT, 0); // :235
  await guardedRegWrite(loader, RTC_SWD_WPROTECT, RTC_SWD_WKEY); // :238
  const swdConf = ((await loader.readReg(RTC_SWD_CONF)) | RTC_SWD_AUTO_FEED_EN) >>> 0;
  await guardedRegWrite(loader, RTC_SWD_CONF, swdConf); // :239-243
  await guardedRegWrite(loader, RTC_SWD_WPROTECT, 0); // :244
  const wdt = (await loader.readReg(RTC_WDT_CONFIG0)) >>> 0;
  const swd = (await loader.readReg(RTC_SWD_CONF)) >>> 0;
  log(`watchdogs after esptool's disable sequence: WDTCONFIG0 ${hex(wdt)} (wrote 0), SWD_CONF ${hex(swd)} (wrote ${hex(swdConf)})`);
  if (wdt !== 0 || ((swd & SWD_CONF_COMPARED) >>> 0) !== ((swdConf & SWD_CONF_COMPARED) >>> 0) || !(swd & RTC_SWD_AUTO_FEED_EN)) {
    throw new Error("The puck's watchdog settings did not read back as written, so it might restart mid-write. Nothing was written.");
  }
  return { wdtConfig0: 0, swdConf };
}

/**
 * Drive GPIO7 high from ROM and hold the pad, in the BH3 order, then read every register back as a
 * whole value: the IO_MUX keeps all bits but MCU_SEL, and the hold register keeps all bits but bit 7.
 * @param {object} loader locked loader
 * @param {(m: string) => void} [log]
 */
export async function latchPower(loader, log = () => {}) {
  const before = (await loader.readReg(IO_MUX_GPIO7)) >>> 0;
  const holdBefore = (await loader.readReg(PAD_HOLD_REG)) >>> 0;
  log(`IO_MUX GPIO7 before: ${hex(before)}, HOLD before: ${hex(holdBefore)}`);
  await guardedRegWrite(loader, IO_MUX_GPIO7, MCU_SEL_GPIO, MCU_SEL_MASK);
  await guardedRegWrite(loader, GPIO_FUNC7_OUT_SEL, OUT_SEL_SIMPLE_GPIO);
  await guardedRegWrite(loader, GPIO_OUT_W1TS, LATCH_BIT);
  await guardedRegWrite(loader, GPIO_ENABLE_W1TS, LATCH_BIT);
  await guardedRegWrite(loader, PAD_HOLD_REG, LATCH_BIT, LATCH_BIT);
  const iomux = (await loader.readReg(IO_MUX_GPIO7)) >>> 0;
  const out = (await loader.readReg(GPIO_OUT_REG)) >>> 0;
  const en = (await loader.readReg(GPIO_ENABLE_REG)) >>> 0;
  const hold = (await loader.readReg(PAD_HOLD_REG)) >>> 0;
  log(`latch read-back: IO_MUX ${hex(iomux)}, OUT ${hex(out)}, ENABLE ${hex(en)}, HOLD ${hex(hold)}`);
  const wantIomux = ((before & ~MCU_SEL_MASK) | MCU_SEL_GPIO) >>> 0;
  const wantHold = (holdBefore | LATCH_BIT) >>> 0;
  if (iomux !== wantIomux || hold !== wantHold || !(out & LATCH_BIT) || !(en & LATCH_BIT)) {
    throw new Error(`The power latch did not read back as expected (IO_MUX ${hex(iomux)}, want ${hex(wantIomux)}; ` +
      `HOLD ${hex(hold)}, want ${hex(wantHold)}). Keep holding the button; nothing was written.`);
  }
}

/**
 * Poll GPIO10 until the button has been let go (several low reads in a row), then check the chip
 * still answers a moment later: that proves the latch carries the power.
 * @param {object} loader
 * @param {{timeoutMs?: number, pollMs?: number, sleep?: Function, now?: () => number,
 *   onTouch?: (touching: boolean) => void, log?: (m: string) => void}} [options]
 * @returns {Promise<{sawPressed: boolean}>}
 */
export async function waitForRelease(loader, options = {}) {
  const { timeoutMs = RELEASE_TIMEOUT_MS, pollMs = POLL_MS, onTouch, log = () => {} } = options;
  const sleep = options.sleep ?? realSleep;
  const now = options.now ?? Date.now;
  const end = now() + timeoutMs;
  let lowReads = 0;
  let sawPressed = false;
  let touching = false;
  while (lowReads < RELEASE_DEBOUNCE_READS) {
    const gpio = (await loader.readReg(GPIO_IN)) >>> 0;
    const pressed = (gpio & BUTTON_BIT) !== 0;
    const touchNow = (gpio & TOUCH_BIT) === 0;
    if (touchNow !== touching) { touching = touchNow; onTouch?.(touching); }
    if (pressed) { sawPressed = true; lowReads = 0; } else lowReads++;
    if (lowReads >= RELEASE_DEBOUNCE_READS) break;
    if (now() > end) throw new Error(`The power button still reads as held after ${Math.round(timeoutMs / 1000)} s.`);
    await sleep(pollMs);
  }
  if (!sawPressed) log("note: the button never read as pressed (GPIO10 bit 10 stayed 0)");
  await sleep(RELEASE_SETTLE_MS);
  try {
    const hold = (await loader.readReg(PAD_HOLD_REG)) >>> 0;
    log(`after release: chip answers, HOLD ${hex(hold)}`);
  } catch (e) {
    throw new Error("The puck stopped answering after you let go, so the power latch did not hold. Nothing was written. " +
      "Press the power button to turn it back on.");
  }
  return { sawPressed };
}

/**
 * Wait (up to TOUCH_WAIT_MS) for the touch line (GPIO9, also the BOOT strap) to read high.
 * @returns {Promise<boolean>} true if it reads high
 */
async function waitNoTouch(loader, { sleep, onTouch, log }) {
  const deadline = Date.now() + TOUCH_WAIT_MS;
  let warned = false;
  for (;;) {
    let gpio;
    try { gpio = (await loader.readReg(GPIO_IN)) >>> 0; } catch (_) { return true; }
    if (gpio & TOUCH_BIT) { if (warned) onTouch?.(false); return true; }
    if (!warned) { warned = true; onTouch?.(true); log("screen touch detected before the final reset; waiting"); }
    if (Date.now() > deadline) { log("touch line still low; resetting anyway"); return false; }
    await sleep(POLL_MS);
  }
}

/** The reset pulse, one step at a time. A step that fails before "rts-high" means no reset happened. */
export const PULSE_STEPS = Object.freeze(["dtr-low", "rts-high", "wait", "rts-low"]);

/**
 * Leave ROM: DTR low, RTS high, wait RESET_PULSE_MS, RTS low. Records the step that failed, if any.
 * @param {object} transport esptool-js Transport (setDTR / setRTS)
 * @param {{sleep?: Function}} [options]
 * @returns {Promise<{failedStep: (string|null), error: string}>}
 */
export async function pulseReset(transport, options = {}) {
  const sleep = options.sleep ?? realSleep;
  const actions = {
    "dtr-low": () => withTimeout(transport.setDTR(false), SIGNAL_TIMEOUT_MS, "DTR low"),
    "rts-high": () => withTimeout(transport.setRTS(true), SIGNAL_TIMEOUT_MS, "RTS high"),
    wait: () => sleep(RESET_PULSE_MS),
    "rts-low": () => withTimeout(transport.setRTS(false), SIGNAL_TIMEOUT_MS, "RTS low"),
  };
  for (const step of PULSE_STEPS) {
    try {
      await actions[step]();
    } catch (e) {
      return { failedStep: step, error: msg(e) };
    }
  }
  return { failedStep: null, error: "" };
}

/** "done": the pulse finished; "probably": it failed at or after the RTS rise; "not": it failed before. */
function resetOutcome(pulse) {
  if (pulse.failedStep === null) return "done";
  return PULSE_STEPS.indexOf(pulse.failedStep) >= PULSE_STEPS.indexOf("rts-high") ? "probably" : "not";
}

/**
 * Install exit (RUNLIST-BX BX1): the pad hold stays ON so the new app keeps power, then the pulse.
 * Not yet run in a browser on a puck.
 * @param {{loader: object, transport: object}} conn
 * @param {{sleep?: Function, onTouch?: Function, log?: Function}} [options]
 * @returns {Promise<{notes: string[], reset: "done"|"probably"|"not", failedStep: (string|null)}>}
 */
export async function exitInstall(conn, options = {}) {
  const { log = () => {}, onTouch } = options;
  const sleep = options.sleep ?? realSleep;
  const notes = [];
  const hold = (await conn.loader.readReg(PAD_HOLD_REG)) >>> 0;
  if (!(hold & LATCH_BIT)) {
    await guardedRegWrite(conn.loader, PAD_HOLD_REG, LATCH_BIT, LATCH_BIT);
    log("hold was off before the install exit; set it again");
  }
  await waitNoTouch(conn.loader, { sleep, onTouch, log });
  const pulse = await pulseReset(conn.transport, { sleep });
  const reset = resetOutcome(pulse);
  if (reset === "not") {
    notes.push(`the puck was not restarted (${pulse.failedStep} failed: ${pulse.error}); it is still in its loader with power held on`);
  } else if (reset === "probably") {
    notes.push(`the port went away during the restart (${pulse.failedStep}: ${pulse.error}); the puck has probably restarted`);
  }
  await safeDisconnect(conn.transport);
  return { notes, reset, failedStep: pulse.failedStep };
}

/**
 * Restore exit: CLEAR the pad hold first so the restored firmware controls power again, then the
 * same pulse. The puck usually powers off here, so a pulse that fails at or after the RTS rise
 * counts as success. Also used to leave a puck alone after a failure before anything was written.
 * Not yet run in a browser on a puck.
 * @param {{loader: object, transport: object}} conn
 * @param {{sleep?: Function, onTouch?: Function, log?: Function}} [options]
 * The link can also drop at the hold-clear itself: after a reset that left the puck in ROM, the GPIO
 * matrix no longer drives GPIO7, so releasing the hold cuts the power at once. That is reported as
 * reset "off" (powered off), not as a failure.
 * @returns {Promise<{notes: string[], poweredOff: boolean, reset: "done"|"probably"|"not"|"off", failedStep: (string|null)}>}
 */
export async function exitRestore(conn, options = {}) {
  const { log = () => {}, onTouch } = options;
  const sleep = options.sleep ?? realSleep;
  const notes = [];
  // After a normal session GPIO7 is still driven high by the GPIO matrix here, so clearing the hold
  // does not cut power yet. A hold that reads back as still set is a real failure: the restored
  // firmware could not switch itself off.
  let hold;
  try {
    await guardedRegWrite(conn.loader, PAD_HOLD_REG, 0, LATCH_BIT);
    hold = (await conn.loader.readReg(PAD_HOLD_REG)) >>> 0;
  } catch (e) {
    // The guard's own refusals and bad arguments are bugs, not a lost link: the puck is still on.
    if (isGuardOrCodeError(e)) throw e;
    notes.push(`the link dropped as the power hold was cleared (${msg(e)}); the puck switched off`);
    await safeDisconnect(conn.transport);
    return { notes, poweredOff: true, reset: "off", failedStep: "hold-clear" };
  }
  if (hold & LATCH_BIT) {
    throw new Error(`The power hold did not clear (read ${hex(hold)}), so the puck cannot switch itself off yet. It is still connected.`);
  }
  log("pad hold cleared");
  await waitNoTouch(conn.loader, { sleep, onTouch, log });
  const pulse = await pulseReset(conn.transport, { sleep });
  const reset = resetOutcome(pulse);
  const poweredOff = reset === "probably";
  if (reset === "not") {
    notes.push(`the puck was not restarted (${pulse.failedStep} failed: ${pulse.error}); it is still in its loader`);
  } else if (poweredOff) {
    // Without the hold, the puck drops power during the pulse and the port vanishes mid-call.
    notes.push(`the puck switched off during the final reset (${pulse.failedStep}: ${pulse.error}); this is expected`);
  }
  await safeDisconnect(conn.transport);
  return { notes, poweredOff, reset, failedStep: pulse.failedStep };
}

/**
 * The screen stayed dark after the exit: the puck may still be in its ROM loader with the power hold
 * on, where unplugging may not switch it off. Reconnect WITHOUT a reset, check it is the same puck,
 * and run the same exit again. Returns recovered: false (with the reason) when the puck is not in the
 * loader; the page then asks the user to run Install (or Restore) again.
 * @param {object} port Web Serial port chosen again by the user
 * @param {{mode: "install"|"restore", expectMac?: string, log?: Function, onTouch?: Function,
 *   sleep?: Function, open?: Function, identify?: Function}} options
 * @returns {Promise<{recovered: boolean, reason?: string, notes?: string[], reset?: string}>}
 */
export async function recoverFromRom(port, options) {
  const { mode, expectMac, log = () => {}, onTouch, sleep } = options;
  const open = options.open ?? openLoader;
  const ident = options.identify ?? identify;
  let conn;
  try {
    conn = await open(port, { log, mode: "no_reset" });
  } catch (e) {
    return { recovered: false, reason: `the puck is not waiting in its loader (${msg(e)})` };
  }
  try {
    const info = await ident(conn.loader);
    if (expectMac && String(info.mac).toLowerCase() !== String(expectMac).toLowerCase()) {
      throw new Error(`this is a different puck (${info.mac})`);
    }
    log(`recovery: reached the loader again (${info.chip})`);
    const exit = mode === "restore" ? exitRestore : exitInstall;
    const result = await exit(conn, { log, onTouch, sleep });
    return { recovered: result.reset !== "not", ...result };
  } catch (e) {
    await safeDisconnect(conn.transport);
    return { recovered: false, reason: msg(e) };
  }
}

/**
 * Close the port, ignoring errors and never hanging.
 * @param {object} transport
 */
export async function safeDisconnect(transport, timeoutMs = DISCONNECT_TIMEOUT_MS) {
  try {
    await withTimeout(transport.disconnect(), timeoutMs, "disconnect");
  } catch (_) { /* already closed or unplugged */ }
}
