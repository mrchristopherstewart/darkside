// Adapted from OpenPuck installer/js/support.js (https://github.com/wavemoran/openpuck).
// OpenPuck: Copyright 2026 David Moran and contributors. Licensed under the Apache License,
// Version 2.0 (see js/install/README.md, THIRD_PARTY). Modified by the DARKSIDE contributors.
//
// Browser gate for the installer and the updater. Pure: pass the environment in to test it.

const MOBILE_RE = /Android|iPhone|iPad|iPod/i;
const CHROMIUM_RE = /Chrome\/|Chromium\/|CriOS\/|Edg\/|EdgA\/|OPR\/|Vivaldi\/|Brave\//;

/** Analytics event sent when a page refuses the browser: one fixed name per reason, nothing else. */
export const BLOCKED_EVENTS = Object.freeze({
  "no-serial": "browser_no_serial",
  mobile: "browser_mobile",
  "mac-chromium": "browser_mac_chromium",
  "untested-browser": "browser_untested",
});

/**
 * Read the environment from the global navigator (browser only).
 * @returns {object} input for checkSupport
 */
export function detectEnvironment() {
  const nav = globalThis.navigator ?? {};
  return {
    userAgent: nav.userAgent ?? "",
    userAgentData: nav.userAgentData,
    platform: nav.platform ?? "",
    maxTouchPoints: nav.maxTouchPoints ?? 0,
    hasSerial: !!nav.serial,
  };
}

/**
 * Decide whether this browser may run the installer or updater.
 * @param {{userAgent?: string, userAgentData?: {mobile?: boolean, platform?: string, brands?: {brand: string}[]},
 *   platform?: string, maxTouchPoints?: number, hasSerial?: boolean}} [env]
 * @returns {{ok: boolean, reason: "ok"|"mobile"|"no-serial"|"mac-chromium"|"untested-browser", message: string}}
 */
export function checkSupport(env = detectEnvironment()) {
  const { userAgent = "", userAgentData, platform = "", maxTouchPoints = 0, hasSerial = false } = env;
  const isMac = /Mac/i.test(platform) || userAgentData?.platform === "macOS" || /Macintosh|Mac OS X/.test(userAgent);

  if (userAgentData?.mobile === true || MOBILE_RE.test(userAgent) || (isMac && maxTouchPoints > 1)) {
    return {
      ok: false,
      reason: "mobile",
      message: "Phones and tablets can't do this. Please use Chrome or Edge on a Windows, Linux or ChromeOS computer.",
    };
  }
  if (!hasSerial) {
    return {
      ok: false,
      reason: "no-serial",
      message: "This browser can't talk to USB serial devices (Web Serial is missing). Use Chrome or Edge on " +
        "Windows, Linux or ChromeOS.",
    };
  }
  const chromium = CHROMIUM_RE.test(userAgent) || !!userAgentData?.brands?.some((b) => /Chromium/i.test(b.brand));
  if (isMac && chromium) {
    return {
      ok: false,
      reason: "mac-chromium",
      message: "On a Mac, Chrome, Edge and other Chromium browsers have been reported to corrupt data read from " +
        "the puck (runs of 0xFF bytes), so a backup could be silently wrong. Please use a Windows, Linux or " +
        "ChromeOS computer. Mac support is in progress: see the FAQ to help test it.",
    };
  }
  // Firefox (151 and later) and other non-Chromium browsers may have Web Serial, but none has been tried with
  // the installer on a real puck yet (the updater has, in Firefox: see checkUpdaterSupport). Refuse them here.
  if (!chromium) {
    return {
      ok: false,
      reason: "untested-browser",
      message: "This browser has Web Serial, but DARKSIDE has not been tested with it on a real puck yet. " +
        "Please use Chrome or Edge on Windows, Linux or ChromeOS.",
    };
  }
  return { ok: true, reason: "ok", message: "" };
}

const FIREFOX_RE = /\bFirefox\/\d+/;
export const MAC_UPDATE_NOTE = "Updating from a Mac has not been tested yet. If a transfer goes wrong, the updater's check " +
  "should stop it before the puck restarts. The puck should stay in Update mode, so you can run the update again. Please " +
  "report how it went (Copy diagnostics).";

/**
 * The updater's gate: checkSupport, plus two exceptions. Chromium on a Mac is allowed with a note, because every
 * write is checked against an MD5 the chip computes before the puck restarts. Firefox is allowed: the updater was
 * run on a real puck in Firefox 152 on Windows (2026-12-19). Firefox on a Mac gets the same note as Chromium.
 * @returns {{ok: boolean, reason: string, message: string, note: string}}
 */
export function checkUpdaterSupport(env = detectEnvironment()) {
  const gate = checkSupport(env);
  const { userAgent = "", userAgentData, platform = "" } = env;
  const isMac = /Mac/i.test(platform) || userAgentData?.platform === "macOS" || /Macintosh|Mac OS X/.test(userAgent);
  if (gate.reason === "mac-chromium") return { ...gate, ok: true, note: MAC_UPDATE_NOTE };
  if (gate.reason === "untested-browser" && FIREFOX_RE.test(userAgent)) {
    return { ...gate, ok: true, note: isMac ? MAC_UPDATE_NOTE : "" };
  }
  return { ...gate, note: "" };
}
