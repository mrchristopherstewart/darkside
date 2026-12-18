// Install and restore flows. Structure (injected deps and ui, resumable write steps, a
// "nothing was written" exit before any write) adapted from OpenPuck installer/js/flow.js
// (https://github.com/wavemoran/openpuck). OpenPuck: Copyright 2026 David Moran and contributors.
// Licensed under the Apache License, Version 2.0 (see js/install/README.md, THIRD_PARTY).
// Modified by the DARKSIDE contributors.
//
// ui interface:
//   ui.step(id, details)   ids: firmware, connect, hold, connecting, release, backup, save, writing,
//                          finishing, done, error
//   ui.progress(done, total, label)
//   ui.cue("hold" | "release" | "done" | "error")
//   ui.log(message)
//   ui.touch(touching)     the touch line (GPIO9) reads low: "don't touch the screen"
//   await ui.waitHolding()                       the user says they are holding the power button
//   await ui.saveBackup({image, json, manifest, names}) -> {readBack: Uint8Array, jsonReadBack: Uint8Array}
//                          writes both files to disk and returns both as read back from disk
//   await ui.confirm(kind, details) -> boolean   a blocking warning; false means stop
//                          kinds: "partial-backup", "restore-partial", "bootloader"
import { FLASH_SIZE } from "./constants.js";
import {
  assessImage, backupFileNames, buildManifest, checkBackupFile, checkRestoreTarget, manifestBytes, parseManifest,
  planInstall, planRestore, sameBootloader,
} from "./backup.js";
import {
  disableWatchdogs, exitInstall, exitRestore, identify, latchPower, openLoader, recoverFromRom, safeDisconnect, waitForRelease,
} from "./device.js";
import { readFlashVerified, verifiedWrite } from "./flashio.js";
import { guardFlashWrite } from "./guard-install.js";
import { sha256Hex } from "./md5.js";

/**
 * Check firmware/manifest.json (the same file the updater uses). Throws with a message for the page.
 * @param {unknown} manifest parsed JSON
 * @returns {{name: string, offset: number, size: number, sha256: string}} the one app file
 */
export function checkReleaseManifest(manifest) {
  const file = Array.isArray(manifest?.files) && manifest.files.length === 1 ? manifest.files[0] : null;
  if (!file) throw new Error("The release manifest is invalid.");
  const offset = Number.parseInt(file.offset, 16);
  if (file.offset !== "0x30000" || offset !== 0x30000) throw new Error("The release app must be at 0x30000.");
  if (!Number.isInteger(file.size) || file.size <= 0 || !/^[0-9a-f]{64}$/i.test(String(file.sha256))) {
    throw new Error("No DARKSIDE release has been published here yet, so Install is not available. Restore still works.");
  }
  guardFlashWrite("app", offset, file.size);
  return { name: String(file.name), offset, size: file.size, sha256: String(file.sha256) };
}

/** Fetch and parse firmware/manifest.json. */
export async function fetchReleaseManifest(fetchFn = globalThis.fetch?.bind(globalThis)) {
  const res = await fetchFn("firmware/manifest.json", { cache: "no-store" });
  if (!res.ok) throw new Error("Could not load the release manifest.");
  return res.json();
}

/**
 * Load and check the release app.
 * @param {Function} fetchFn
 * @returns {Promise<{version: string, app: Uint8Array, sha256: string}>}
 */
export async function loadFirmware(fetchFn = globalThis.fetch?.bind(globalThis)) {
  const manifest = await fetchReleaseManifest(fetchFn);
  const file = checkReleaseManifest(manifest);
  const bin = await fetchFn(`firmware/${file.name}`, { cache: "no-store" });
  if (!bin.ok) throw new Error("Could not load the firmware file.");
  const app = new Uint8Array(await bin.arrayBuffer());
  if (app.length !== file.size) throw new Error("The firmware size does not match its manifest.");
  const sha256 = await sha256Hex(app);
  if (sha256 !== String(file.sha256).toLowerCase()) throw new Error("The firmware SHA-256 does not match its manifest.");
  return { version: String(manifest.version), app, sha256 };
}

/** Real dependencies; tests replace any of them. */
export function defaultDeps({ requestPort, fetchFn } = {}) {
  return {
    requestPort,
    loadFirmware: () => loadFirmware(fetchFn),
    openLoader, identify, disableWatchdogs, latchPower, waitForRelease, readFlashVerified, verifiedWrite,
    exitInstall, exitRestore, recoverFromRom, safeDisconnect,
    now: () => new Date(),
  };
}

export function createSession() {
  return { conn: null, info: null, backup: null, writeStarted: false, nextStep: 0 };
}

const hex6 = (n) => `0x${(n >>> 0).toString(16).padStart(6, "0")}`;

// Hold the button, reset into ROM, identify, switch the watchdogs as esptool does, latch, release.
async function connectAndLatch(port, { session, ui, deps }) {
  ui.step("hold");
  ui.cue("hold");
  await ui.waitHolding();
  ui.step("connecting");
  session.conn = await deps.openLoader(port, { log: ui.log });
  const info = await deps.identify(session.conn.loader);
  session.info = info;
  ui.log(`chip ${info.chip} rev ${info.chipRevision ?? "?"}, MAC ${info.mac}, flash ID ${hex6(info.flashId)}`);
  await deps.disableWatchdogs(session.conn.loader, ui.log);
  await deps.latchPower(session.conn.loader, ui.log);
  ui.step("release");
  ui.cue("release");
  await deps.waitForRelease(session.conn.loader, { onTouch: ui.touch, log: ui.log });
  ui.log("button released; power is held by the latch");
  return info;
}

const sameBytes = (a, b) => a instanceof Uint8Array && a.length === b.length && a.every((x, i) => x === b[i]);

// Read all 4 MB, save it, and only accept it once the saved .bin re-hashes to the same SHA-256 and the
// saved .json reads back byte for byte. A puck that looks half-written gets a blocking warning.
async function backupAndSave({ session, ui, deps }) {
  ui.step("backup");
  const { data: image, retried } = await deps.readFlashVerified(session.conn.loader, 0, FLASH_SIZE, {
    onProgress: (done, total) => ui.progress(done, total, "Reading backup"),
    log: ui.log,
  });
  if (!(image instanceof Uint8Array) || image.length !== FLASH_SIZE) throw new Error("The backup read was incomplete. Nothing was written.");
  ui.log(`backup read: ${image.length} bytes, ${retried} chunk retr${retried === 1 ? "y" : "ies"}`);
  const date = deps.now();
  const manifest = await buildManifest({ image, ...session.info, date });
  const names = backupFileNames(session.info.mac, date);
  session.backup = { sha256: manifest.sha256, savedSha256: null, names, layout: manifest.layout, state: manifest.state };
  ui.log(`backup sha256 ${manifest.sha256} (layout: ${manifest.layout}, state: ${manifest.state})`);
  for (const p of manifest.state_problems) ui.log(`backup check: ${p}`);
  ui.step("save", { names, sha256: manifest.sha256 });
  const json = manifestBytes(manifest);
  const { readBack, jsonReadBack } = await ui.saveBackup({ image, json, manifest, names });
  const savedSha = readBack instanceof Uint8Array ? await sha256Hex(readBack) : "";
  if (savedSha !== manifest.sha256) {
    throw new Error("The saved backup file does not match what was read from the puck. Nothing was written.");
  }
  let savedManifest = null;
  try { savedManifest = parseManifest(JSON.parse(new TextDecoder().decode(jsonReadBack))); } catch (_) { /* reported below */ }
  if (!sameBytes(jsonReadBack, json) || savedManifest?.sha256 !== manifest.sha256) {
    throw new Error("The saved manifest (.json) does not match the backup. Nothing was written.");
  }
  session.backup.savedSha256 = savedSha;
  ui.log(`backup saved and re-checked from disk: ${names.bin} and ${names.json}`);
  if (manifest.state === "partial") {
    const go = await ui.confirm("partial-backup", { problems: manifest.state_problems, names });
    if (!go) throw new Error("Stopped at your request. Nothing was written.");
    ui.log("partial-backup warning acknowledged");
  }
  return { image, manifest };
}

// Write the plan from session.nextStep on, then leave ROM the way `mode` needs.
async function writeAndFinish({ steps, mode, session, ui, deps, details }) {
  const total = steps.reduce((n, s) => n + s.data.length, 0);
  let base = steps.slice(0, session.nextStep).reduce((n, s) => n + s.data.length, 0);
  ui.step("writing", { total });
  while (session.nextStep < steps.length) {
    const step = steps[session.nextStep];
    await deps.verifiedWrite(session, session.conn.loader, step, {
      onProgress: (written, of) => ui.progress(base + Math.floor(step.data.length * (of ? written / of : 1)), total, `Writing ${step.label}`),
      log: ui.log,
    });
    base += step.data.length;
    session.nextStep++;
    ui.progress(base, total, `Wrote ${step.label}`);
  }
  ui.step("finishing");
  const exit = mode === "install" ? deps.exitInstall : deps.exitRestore;
  const result = await exit(session.conn, { onTouch: ui.touch, log: ui.log });
  session.conn = null;
  for (const n of result.notes ?? []) ui.log(`note: ${n}`);
  ui.log(`final reset: ${result.reset ?? "?"}${result.failedStep ? ` (failed at ${result.failedStep})` : ""}`);
  ui.cue("done");
  const mac = session.info?.mac ?? null;
  ui.step("done", { ...details, mode, mac, notes: result.notes ?? [], poweredOff: !!result.poweredOff, reset: result.reset ?? null });
  return { ok: true, mode, mac, reset: result.reset ?? null, ...details };
}

// Report a failure. Before any write, hand power control back (clear the hold) and disconnect.
// Before any write the puck still runs its own firmware, which must get the power back: so the exit
// here, and any "Screen still dark?" after it (recoverMode), is always the restore exit (hold cleared),
// whatever the run was.
async function fail(error, { session, ui, deps, resume, mode }) {
  const writeStarted = session.writeStarted;
  const recoverMode = writeStarted ? mode : "restore";
  let stuck = false; // the puck may still be in its loader with power on
  if (session.conn && !writeStarted) {
    try {
      const r = await deps.exitRestore(session.conn, { log: ui.log });
      stuck = r?.reset === "not"; // "off": the link dropped as the hold was cleared, so the puck is off
    } catch (_) {
      stuck = true;
      await deps.safeDisconnect(session.conn.transport);
    }
    session.conn = null;
  }
  const message = error?.message ?? String(error);
  const mac = session.info?.mac ?? null;
  ui.log(`stopped: ${message}`);
  ui.cue("error");
  ui.step("error", { message, writeStarted, mode, recoverMode, mac, canResume: !!(writeStarted && session.conn && resume), canRecover: stuck });
  return { ok: false, error, writeStarted, mode, recoverMode, mac, canRecover: stuck, resume: writeStarted && session.conn && resume ? resume : null };
}

/**
 * First install. Never throws; resolves with {ok, ...}.
 * @param {{ui: object, deps: object, keepSettings?: boolean}} o
 */
export async function runInstall({ ui, deps, keepSettings = true }) {
  const session = createSession();
  let steps = null;
  let details = null;
  const rest = async () => {
    try {
      return await writeAndFinish({ steps, mode: "install", session, ui, deps, details });
    } catch (e) {
      return fail(e, { session, ui, deps, resume: rest, mode: "install" });
    }
  };
  try {
    ui.step("firmware");
    const fw = await deps.loadFirmware();
    ui.log(`release ${fw.version}, app ${fw.app.length} bytes, sha256 ${fw.sha256}`);
    ui.step("connect", { version: fw.version });
    const port = await deps.requestPort();
    await connectAndLatch(port, { session, ui, deps });
    const { image } = await backupAndSave({ session, ui, deps });
    const plan = planInstall({ backup: image, app: fw.app, keepSettings });
    ui.log(`plan: layout ${plan.layout}, settings ${plan.settings}; writes ${plan.steps.map((s) => `${s.label}@0x${s.address.toString(16)}`).join(", ")}`);
    steps = plan.steps;
    details = { version: fw.version, backup: session.backup.names.bin, settings: plan.settings, layout: plan.layout };
    return await rest();
  } catch (e) {
    return fail(e, { session, ui, deps, resume: null, mode: "install" });
  }
}

/**
 * Restore a backup made by this installer. Never throws.
 * @param {{ui: object, deps: object, image: Uint8Array, manifestJson: unknown}} o
 */
export async function runRestore({ ui, deps, image, manifestJson }) {
  const session = createSession();
  let steps = null;
  let details = null;
  const rest = async () => {
    try {
      return await writeAndFinish({ steps, mode: "restore", session, ui, deps, details });
    } catch (e) {
      return fail(e, { session, ui, deps, resume: rest, mode: "restore" });
    }
  };
  try {
    const manifest = await checkBackupFile(image, manifestJson);
    ui.log(`restore file OK: MAC ${manifest.mac}, sha256 ${manifest.sha256}`);
    const assessed = await assessImage(image);
    for (const p of assessed.problems) ui.log(`restore file check: ${p}`);
    if (assessed.state === "partial" || manifest.state === "partial") {
      const go = await ui.confirm("restore-partial", { problems: assessed.problems });
      if (!go) throw new Error("Stopped at your request. Nothing was written.");
      ui.log("restore-partial warning acknowledged");
    }
    ui.step("connect", {});
    const port = await deps.requestPort();
    const info = await connectAndLatch(port, { session, ui, deps });
    checkRestoreTarget(manifest, info);
    ui.log("backup MAC matches the connected puck");
    const fresh = await backupAndSave({ session, ui, deps }); // a backup of the current state comes first, as for any write
    if (!sameBootloader(image, fresh.image)) {
      ui.log("the puck's bootloader (0x0-0x7FFF) differs from the one in the backup being restored");
      const go = await ui.confirm("bootloader", {});
      if (!go) throw new Error("Stopped at your request. Nothing was written.");
      ui.log("bootloader warning acknowledged");
    }
    steps = planRestore(image);
    details = { backup: session.backup.names.bin, restored: manifest.read_utc ?? "" };
    return await rest();
  } catch (e) {
    return fail(e, { session, ui, deps, resume: null, mode: "restore" });
  }
}

/**
 * "Screen still dark?" after an install or restore exit (or a stop that left the puck in its
 * loader): reconnect without a reset and run the exit again. Never throws.
 * @param {{ui: object, deps: object, mode: "install"|"restore", mac?: string}} o
 * @returns {Promise<{ok: boolean, mode: string, reason?: string}>}
 */
export async function runRecovery({ ui, deps, mode, mac }) {
  try {
    ui.step("recovering", { mode });
    const port = await deps.requestPort();
    const r = await deps.recoverFromRom(port, { mode, expectMac: mac, log: ui.log, onTouch: ui.touch });
    for (const n of r.notes ?? []) ui.log(`note: ${n}`);
    if (r.recovered) {
      ui.log(`recovery: final reset ${r.reset}`);
      ui.cue("done");
      ui.step("done", { mode, mac, recovered: true, notes: r.notes ?? [], poweredOff: !!r.poweredOff, reset: r.reset });
      return { ok: true, mode, mac, reset: r.reset };
    }
    ui.log(`recovery failed: ${r.reason}`);
    ui.cue("error");
    ui.step("recover-failed", { mode, message: r.reason });
    return { ok: false, mode, mac, reason: r.reason };
  } catch (e) {
    const reason = e?.message ?? String(e);
    ui.log(`recovery failed: ${reason}`);
    ui.step("recover-failed", { mode, message: reason });
    return { ok: false, mode, mac, reason };
  }
}
