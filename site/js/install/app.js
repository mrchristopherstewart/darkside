// install.html page glue: DOM only, no protocol logic (that is in flow.js).
// The sound/speech cues are adapted from OpenPuck installer/js/ui.js (createCues)
// (https://github.com/wavemoran/openpuck). OpenPuck: Copyright 2026 David Moran and contributors.
// Licensed under the Apache License, Version 2.0 (see js/install/README.md, THIRD_PARTY).
// Modified by the DARKSIDE contributors.
import { USB_FILTERS } from "./constants.js";
import { checkReleaseManifest, defaultDeps, fetchReleaseManifest, runInstall, runRecovery, runRestore } from "./flow.js";
import { sha256Hex } from "./md5.js";
import { createLog, reportUrl } from "./report.js";
import { checkSupport } from "./support.js";

const $ = (id) => document.getElementById(id);
const logBox = $("log");
const log = createLog((lines) => {
  logBox.textContent = lines.join("\n");
  logBox.scrollTop = logBox.scrollHeight;
  $("report").href = reportUrl(lines.join("\n"), { userAgent: navigator.userAgent, page: "install" });
});

// ---- Sound and speech cues: off until the user ticks the box ----
const cues = (() => {
  let ctx = null;
  const TONES = { hold: [[660, 0, 0.18], [660, 0.28, 0.18]], release: [[1040, 0, 0.12], [1040, 0.18, 0.12], [1040, 0.36, 0.12]] };
  const SPEECH = { hold: "Press and hold the power button", release: "Release now" };
  const on = () => $("sound").checked;
  return {
    unlock() {
      if (!on()) return;
      try { ctx ||= new (window.AudioContext || window.webkitAudioContext)(); ctx.resume(); } catch (_) { /* no audio */ }
    },
    play(name) {
      if (!on()) return;
      try {
        for (const [freq, start, len] of TONES[name] ?? []) {
          if (!ctx) break;
          const osc = ctx.createOscillator();
          const gain = ctx.createGain();
          const t = ctx.currentTime + start;
          osc.frequency.value = freq;
          gain.gain.setValueAtTime(0.0001, t);
          gain.gain.exponentialRampToValueAtTime(0.25, t + 0.02);
          gain.gain.exponentialRampToValueAtTime(0.0001, t + len);
          osc.connect(gain).connect(ctx.destination);
          osc.start(t);
          osc.stop(t + len + 0.05);
        }
        if (SPEECH[name] && "speechSynthesis" in window) {
          speechSynthesis.cancel();
          speechSynthesis.speak(new SpeechSynthesisUtterance(SPEECH[name]));
        }
      } catch (_) { /* cues are optional */ }
    },
  };
})();

// ---- Leaving the page mid-run ----
let busy = false;
window.addEventListener("beforeunload", (e) => { if (busy) { e.preventDefault(); e.returnValue = ""; } });

// ---- Step indicator and the "Now" panel ----
const ORDER = ["connect", "hold", "release", "backup", "save", "writing", "done"];
const LIST_STEP = { firmware: "connect", connecting: "hold", finishing: "writing" };
function markStep(id) {
  const at = ORDER.indexOf(LIST_STEP[id] ?? id);
  if (at < 0) return;
  for (const li of $("steps").querySelectorAll("li")) {
    const i = ORDER.indexOf(li.dataset.step);
    li.classList.toggle("done", i < at);
    li.classList.toggle("current", i === at);
  }
}

function setNow(title, text) {
  $("now-title").textContent = title;
  $("now-text").textContent = text;
  $("now-title").focus({ preventScroll: false });
}

function hideActions() {
  for (const id of ["holding-btn", "save-btn", "verify-label", "confirm-btn", "stop-btn", "retry-btn", "recover-btn"]) $(id).hidden = true;
}

function showFacts(pairs) {
  const dl = $("facts");
  dl.replaceChildren();
  for (const [k, v] of pairs) {
    const dt = document.createElement("dt");
    dt.textContent = k;
    const dd = document.createElement("dd");
    dd.textContent = v;
    dl.append(dt, dd);
  }
  dl.hidden = pairs.length === 0;
}

function setProgress(done, total, label) {
  const pct = total ? Math.min(100, Math.floor((done / total) * 100)) : 0;
  $("progress").value = pct;
  $("progress-label").textContent = `${pct}%`;
  if (label) $("progress-text").textContent = label;
}

function clickOnce(button) {
  return new Promise((resolve) => {
    button.hidden = false;
    button.disabled = false;
    button.addEventListener("click", () => { button.disabled = true; resolve(); }, { once: true });
  });
}

function download(name, bytes, type) {
  const url = URL.createObjectURL(new Blob([bytes], { type }));
  const a = document.createElement("a");
  a.href = url;
  a.download = name;
  a.hidden = true;
  document.body.append(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 60000);
}

const sameBytes = (a, b) => a.length === b.length && a.every((x, i) => x === b[i]);

// Save both files and hand both back as read from disk (flow.js checks them). With the File System
// Access API the page writes into a folder you choose and reads both files back; otherwise it
// downloads both files and asks you to select both saved files, which it then checks.
async function saveBackup({ image, json, manifest, names }) {
  if (typeof window.showDirectoryPicker === "function") {
    for (;;) {
      await clickOnce($("save-btn"));
      try {
        const dir = await window.showDirectoryPicker({ id: "darkside-backups", mode: "readwrite" });
        for (const [name, bytes] of [[names.bin, image], [names.json, json]]) {
          const handle = await dir.getFileHandle(name, { create: true });
          const w = await handle.createWritable();
          await w.write(bytes);
          await w.close();
        }
        const readFile = async (name) => new Uint8Array(await (await (await dir.getFileHandle(name)).getFile()).arrayBuffer());
        const readBack = await readFile(names.bin);
        const jsonReadBack = await readFile(names.json);
        log.add(`saved ${names.bin} and ${names.json} to the chosen folder; read back ${readBack.length} + ${jsonReadBack.length} bytes`);
        return { readBack, jsonReadBack };
      } catch (e) {
        log.add(`saving did not finish (${e?.name ?? ""} ${e?.message ?? e}); choose a folder again`);
        $("now-text").textContent = "Saving did not finish. Click Save backup and choose a folder you can write to.";
      }
    }
  }
  await clickOnce($("save-btn"));
  download(names.bin, image, "application/octet-stream");
  download(names.json, json, "application/json");
  $("now-text").textContent = `Your browser saved ${names.bin} and ${names.json} (usually in Downloads). ` +
    "Now select both saved files below (hold Ctrl or Cmd to pick two) so the page can check them.";
  $("verify-label").hidden = false;
  for (;;) {
    const files = await new Promise((resolve) => {
      $("verify-file").addEventListener("change", (e) => resolve([...(e.target.files ?? [])]), { once: true });
    });
    const bin = files.find((f) => /\.bin$/i.test(f.name));
    const jsonFile = files.find((f) => /\.json$/i.test(f.name));
    let problem = "";
    if (!bin || !jsonFile) problem = "Select both files: the .bin and the .json.";
    else {
      const readBack = new Uint8Array(await bin.arrayBuffer());
      const jsonReadBack = new Uint8Array(await jsonFile.arrayBuffer());
      if ((await sha256Hex(readBack)) !== manifest.sha256) problem = "That .bin does not match the backup that was just read.";
      else if (!sameBytes(jsonReadBack, json)) problem = "That .json is not the manifest that was just saved.";
      else return { readBack, jsonReadBack };
    }
    log.add(`selected files do not match the backup (${files.map((f) => f.name).join(", ") || "none"})`);
    $("now-text").textContent = `${problem} Select the two files you just saved.`;
    $("verify-file").value = "";
  }
}

const CONFIRM = {
  "partial-backup": (d) => ["This puck looks half-written",
    `The backup just saved shows that an earlier write did not finish (${d.problems.join("; ")}). ` +
    "Keep your FIRST backup, the one made before anything was written: it is the one that puts the original software back. " +
    "This new backup is not a good restore point. Continue only if you still have the first one."],
  "restore-partial": (d) => ["This backup is of a half-written puck",
    `The backup you picked was taken after a write that did not finish (${d.problems.join("; ") || "its manifest says so"}). ` +
    "Restoring it puts back a half-written puck. If you have an earlier backup (your FIRST one), stop and restore that instead."],
  bootloader: () => ["The bootloader is different",
    "The puck's bootloader (below 0x8000) is not the one in this backup. A restore never writes there, so the puck would keep its " +
    "current bootloader with the backed-up software. That may not start. Stop unless you know this is fine."],
};

// A blocking warning: resolves true for Continue, false for Stop.
function confirmWarning(kind, d = {}) {
  const [title, text] = CONFIRM[kind](d);
  hideActions();
  $("live").classList.add("alert");
  setNow(title, text);
  cues.play("hold");
  return new Promise((resolve) => {
    const pick = (answer) => () => {
      $("confirm-btn").disabled = true;
      $("stop-btn").disabled = true;
      $("live").classList.remove("alert");
      log.add(`warning ${kind}: ${answer ? "continue" : "stop"}`);
      resolve(answer);
    };
    for (const [id, answer] of [["confirm-btn", true], ["stop-btn", false]]) {
      $(id).hidden = false;
      $(id).disabled = false;
      $(id).addEventListener("click", pick(answer), { once: true });
    }
  });
}

// "Screen still dark?" needs the exit to run again (mode), the MAC, and what the user was doing (runMode).
let lastRun = null;
function offerRecovery(mode, mac, runMode = mode) {
  lastRun = { mode, mac, runMode };
  $("recover-btn").hidden = false;
  $("recover-btn").disabled = false;
}

const ui = {
  log: (m) => log.add(m),
  cue: (name) => { log.add(`cue: ${name}`); cues.play(name); },
  touch: (touching) => { $("touch-warning").hidden = !touching; if (touching) log.add("warning: the screen is being touched"); },
  progress: setProgress,
  waitHolding: () => clickOnce($("holding-btn")),
  saveBackup,
  confirm: confirmWarning,
  step(id, d = {}) {
    log.add(`step: ${id}`);
    markStep(id);
    hideActions();
    $("live").classList.toggle("alert", id === "error");
    switch (id) {
      case "firmware": setNow("Getting ready", "Checking the DARKSIDE release files."); break;
      case "connect": setNow("Puck chosen", d.version ? `DARKSIDE ${d.version} is ready to install.` : "Getting ready."); break;
      case "hold": setNow("Press and hold the power button",
        "Press the power button on the puck and keep holding it. The screen may go dark; keep holding. " +
        "Then click “I'm holding the button”. Don't let go until this page says so."); break;
      case "connecting": setNow("Connecting: keep holding", "Asking the puck to restart into its built-in loader. Keep holding the power button."); break;
      case "release": setNow("Release the button now", "Let go of the power button. Don't touch the screen."); break;
      case "backup": setProgress(0, 1, "Reading backup");
        setNow("Backing up", "Reading all 4 MB and checking every 64 KB piece. Keep the puck plugged in. This takes a minute or two."); break;
      case "save":
        showFacts([["Backup", d.names.bin], ["Manifest", d.names.json], ["SHA-256", d.sha256]]);
        setNow("Save your backup", "Click Save backup and choose where to keep it. Nothing is written to the puck until the saved file has been read back and checked.");
        break;
      case "writing": setProgress(0, 1, "Writing");
        setNow("Writing", "Don't unplug the puck. Writing and checking each part."); break;
      case "finishing": setNow("Restarting the puck", "Don't unplug the puck yet. Don't touch the screen."); break;
      case "done": {
        setProgress(1, 1, "Done");
        // Run from a browser on a real puck (Chrome, Windows); the dark-screen recovery has not been.
        const untested = "Please watch the puck. ";
        const notReset = d.reset === "not" ? "The page could not send the restart signal. " : "";
        if (d.mode === "restore" && d.reset === "off") {
          setNow("The puck is probably off",
            "The link dropped as the page released the puck's power hold, which most likely means the puck switched off. " +
            "Press the power button without touching the screen to start it. " + untested.trimEnd());
        } else if (d.mode === "restore") {
          setNow(d.recovered ? "Restart sent again" : "Your backup is written",
            `${notReset}The puck should switch off now. Then press the power button without touching the screen to start it. ` +
            `${untested}If the screen stays on but dark, click Screen still dark? before unplugging.`);
        } else {
          setNow(d.recovered ? "Restart sent again" : "DARKSIDE is written",
            `${notReset}The puck should now restart into DARKSIDE by itself. This first start should not show the boot splash; it only ` +
            `shows after a real power-on. ${untested}If the screen is still dark after about ten seconds, click Screen still dark? ` +
            "before you unplug anything: the puck may still be waiting with its power held on. Keep your backup file safe.");
          if (!d.recovered) try { window.darksideAnalytics?.event("install_verified"); } catch {}
          if (!d.recovered) showFacts([["Version", d.version ?? ""], ["Settings", d.settings === "kept" ? "kept" : "fresh (defaults)"], ["Backup", d.backup ?? ""]]);
        }
        if (d.reset !== "off") offerRecovery(d.mode, d.mac, d.recovered ? lastRun?.runMode : d.mode);
        break;
      }
      case "recovering":
        setNow("Reconnecting", "Pick the puck again. The page reconnects without restarting it, checks it is the same puck, and sends the restart again.");
        break;
      case "recover-failed": {
        const reason = String(d.message ?? "").replace(/[.\s]+$/, "");
        setNow("The page could not restart the puck",
          `What happened: ${reason}. If the puck is off, press the power button without touching the screen. ` +
          (lastRun?.runMode === "restore"
            ? "If it does not start normally, reload this page, then choose Restore again with the same backup."
            : "If it does not start normally, reload this page and run Install again from the start: it makes a fresh backup first. Keep your FIRST backup."));
        break;
      }
      case "error":
        if (d.writeStarted) {
          setNow("Something went wrong while writing",
            `${d.message} Don't unplug the puck: its power should still be held on and it should be waiting. ` +
            (d.canResume ? "Click Try again to write again. " : "") +
            "If this keeps failing, reload this page, then choose Restore with the backup you saved. Keep the first backup you saved.");
        } else {
          setNow("Stopped. Nothing was written.",
            `${d.message} Let go of the button if you are still holding it. ` +
            (d.canRecover
              ? "The puck may still be on in its loader; click Screen still dark? to restart it."
              : "If the puck is off, press the power button without touching the screen."));
          // Nothing was written, so a restart from here must hand the power back (restore exit).
          if (d.canRecover) offerRecovery(d.recoverMode ?? "restore", d.mac, d.mode);
        }
        break;
      default: setNow(id, "");
    }
  },
};

// ---- Setup panel ----
const mode = () => document.querySelector('input[name="mode"]:checked').value;
// null until firmware/manifest.json has been fetched; then true, or the reason Install is off.
let release = null;
function refreshStart() {
  const restoreReady = mode() !== "restore" || ($("restore-bin").files.length === 1 && $("restore-json").files.length === 1);
  const installReady = mode() !== "install" || release === true;
  $("start").disabled = busy || !gate.ok || !$("risk").checked || !restoreReady || !installReady;
  // When the browser gate blocks everything, its notice says why; "Restore still works" would be wrong.
  $("release-note").hidden = !gate.ok || mode() !== "install" || release === true || release === null;
  if (typeof release === "string") $("release-note").textContent = release;
  $("settings-choice").hidden = mode() === "restore";
  $("restore-files").hidden = mode() !== "restore";
}
for (const el of document.querySelectorAll('input[name="mode"], #risk, #restore-bin, #restore-json')) {
  el.addEventListener("change", refreshStart);
}

const gate = checkSupport();
if (!gate.ok) {
  $("gate").hidden = false;
  $("gate-text").textContent = gate.message;
  log.add(`browser gate: ${gate.reason}`);
  if (gate.reason === "no-serial") try { window.darksideAnalytics?.event("browser_no_serial"); } catch {}
}
refreshStart();

fetchReleaseManifest()
  .then((m) => { checkReleaseManifest(m); release = true; log.add(`release ${m.version} available`); })
  .catch((e) => { release = e?.message ?? String(e); log.add(`release: ${release}`); })
  .finally(refreshStart);

async function readJsonFile(file) {
  try { return JSON.parse(await file.text()); } catch (_) { throw new Error("The manifest is not valid JSON."); }
}

$("start").addEventListener("click", async () => {
  cues.unlock();
  let port;
  try {
    port = await navigator.serial.requestPort({ filters: USB_FILTERS }); // inside the click: a user gesture
  } catch (e) {
    log.add(e?.name === "NotFoundError" ? "no puck chosen" : `port: ${e?.message ?? e}`);
    return;
  }
  busy = true;
  refreshStart();
  $("live").classList.add("busy");
  const deps = defaultDeps({ requestPort: async () => port });
  let result;
  try {
    if (mode() === "restore") {
      const image = new Uint8Array(await $("restore-bin").files[0].arrayBuffer());
      const manifestJson = await readJsonFile($("restore-json").files[0]);
      result = await runRestore({ ui, deps, image, manifestJson });
    } else {
      const keepSettings = document.querySelector('input[name="settings"]:checked').value === "keep";
      result = await runInstall({ ui, deps, keepSettings });
    }
    while (result && !result.ok && result.resume) {
      await clickOnce($("retry-btn"));
      result = await result.resume();
    }
  } catch (e) {
    ui.step("error", { message: e?.message ?? String(e), writeStarted: false });
  } finally {
    busy = false;
    $("live").classList.remove("busy");
    refreshStart();
  }
});

$("recover-btn").addEventListener("click", async () => {
  if (!lastRun) return;
  let port;
  try {
    port = await navigator.serial.requestPort({ filters: USB_FILTERS }); // inside the click: a user gesture
  } catch (e) {
    log.add(e?.name === "NotFoundError" ? "no puck chosen" : `port: ${e?.message ?? e}`);
    return;
  }
  busy = true;
  refreshStart();
  $("live").classList.add("busy");
  try {
    await runRecovery({ ui, deps: defaultDeps({ requestPort: async () => port }), mode: lastRun.mode, mac: lastRun.mac });
  } finally {
    busy = false;
    $("live").classList.remove("busy");
    refreshStart();
  }
});

$("copy").addEventListener("click", async () => {
  try {
    await navigator.clipboard.writeText(log.text());
    $("copy").textContent = "Copied";
  } catch (_) {
    $("copy").textContent = "Copy failed; select the log";
  }
  setTimeout(() => { $("copy").textContent = "Copy log"; }, 2500);
});

$("report").href = reportUrl(log.text(), { userAgent: navigator.userAgent, page: "install" });
