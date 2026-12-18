// esptool-js 0.7.1 is vendored (js/vendor/esptool-js/README.md): no CDN at run time.
import {
  ESPLoader,
  Transport,
} from "./vendor/esptool-js/bundle.js";
import { guardWrite } from "./guard.js";
// Browser gate shared with install.html. The updater refuses a missing Web Serial, phones and tablets,
// and browsers not yet tested on a real puck (Firefox and other non-Chromium browsers). Chromium on
// macOS is allowed here (unlike the installer): every write is checked against an MD5 the chip
// computes before the puck is restarted, so a corrupted transfer is caught while the puck is still in
// Update mode. Mac is untested, so it gets a note.
import { BLOCKED_EVENTS, checkSupport } from "./install/support.js";
// Open the port with a 1 MiB receive buffer (Chrome overflows with the 255-byte default).
const SERIAL_BUFFER_SIZE = 1048576;
const gate = checkSupport();
const support = gate.reason === "mac-chromium" ? { ...gate, ok: true } : gate;
if (!support.ok) try { window.darksideAnalytics?.event(BLOCKED_EVENTS[support.reason]); } catch {}
const MAC_NOTE = "Updating from a Mac has not been tested yet. If a transfer goes wrong, the updater's check should stop " +
  "it before the puck restarts. The puck should stay in Update mode, so you can run the update again. Please report how it went " +
  "(Copy diagnostics).";

export { guardWrite };

const byId = (id) => document.getElementById(id);
const logEl = byId("log");
const progress = byId("progress");
const connect = byId("connect");
let lines = [];
// As on install.html: Connect stays off until firmware/manifest.json names a published release.
let releaseReady = false;

function log(message) {
  lines.push(`[${new Date().toLocaleTimeString()}] ${message}`);
  logEl.textContent = lines.join("\n");
  logEl.scrollTop = logEl.scrollHeight;
}

function setProgress(value) {
  progress.value = Math.max(0, Math.min(100, value));
  byId("progress-label").textContent = `${Math.round(progress.value)}%`;
}

async function digest(name, data) {
  const bytes = await crypto.subtle.digest(name, data);
  return [...new Uint8Array(bytes)]
    .map((value) => value.toString(16).padStart(2, "0"))
    .join("");
}

// Compact MD5 implementation for local read-back verification; no data leaves the browser.
function md5(data) {
  const bitLength = data.length * 8;
  const paddedLength = ((data.length + 9 + 63) >> 6) << 6;
  const padded = new Uint8Array(paddedLength);
  padded.set(data);
  padded[data.length] = 128;
  new DataView(padded.buffer).setUint32(paddedLength - 8, bitLength >>> 0, true);

  const view = new DataView(padded.buffer);
  let a0 = 0x67452301;
  let b0 = 0xefcdab89;
  let c0 = 0x98badcfe;
  let d0 = 0x10325476;
  const shifts = [7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21];
  const constants = Array.from(
    { length: 64 },
    (_, index) => Math.floor(Math.abs(Math.sin(index + 1)) * 2 ** 32) >>> 0,
  );

  for (let offset = 0; offset < paddedLength; offset += 64) {
    let a = a0;
    let b = b0;
    let c = c0;
    let d = d0;

    for (let index = 0; index < 64; index += 1) {
      let f;
      let word;
      if (index < 16) {
        f = (b & c) | (~b & d);
        word = index;
      } else if (index < 32) {
        f = (d & b) | (~d & c);
        word = (5 * index + 1) % 16;
      } else if (index < 48) {
        f = b ^ c ^ d;
        word = (3 * index + 5) % 16;
      } else {
        f = c ^ (b | ~d);
        word = (7 * index) % 16;
      }

      const previousD = d;
      d = c;
      c = b;
      const sum = (a + f + constants[index] + view.getUint32(offset + word * 4, true)) >>> 0;
      const shift = shifts[(index >> 4) * 4 + (index % 4)];
      b = (b + ((sum << shift) | (sum >>> (32 - shift)))) >>> 0;
      a = previousD;
    }

    a0 = (a0 + a) >>> 0;
    b0 = (b0 + b) >>> 0;
    c0 = (c0 + c) >>> 0;
    d0 = (d0 + d) >>> 0;
  }

  return [a0, b0, c0, d0]
    .map((value) => [value & 255, (value >>> 8) & 255, (value >>> 16) & 255, (value >>> 24) & 255]
      .map((byte) => byte.toString(16).padStart(2, "0"))
      .join(""))
    .join("");
}

/** Why the manifest is not a published release ("" when it is). The placeholder has size 0 and no SHA-256. */
export function releaseProblem(manifest) {
  const file = Array.isArray(manifest?.files) && manifest.files.length === 1 ? manifest.files[0] : null;
  if (!file) return "The release manifest is invalid, so the updater is not available.";
  if (!Number.isInteger(file.size) || file.size <= 0 || !/^[0-9a-f]{64}$/i.test(String(file.sha256))) {
    return "No DARKSIDE release has been published here yet, so the updater is not available.";
  }
  return "";
}

function refreshConnect() {
  connect.disabled = !support.ok || !releaseReady;
}

// Show the gate's reason instead of the fixed Web Serial text.
function showUnsupported() {
  const box = byId("unsupported");
  box.hidden = false;
  box.textContent = support.message;
  connect.disabled = true;
}

async function run() {
  if (!support.ok) {
    showUnsupported();
    return;
  }

  connect.disabled = true;
  setProgress(2);
  let port;

  try {
    log("Choose the DARKSIDE puck in Update mode.");
    port = await navigator.serial.requestPort({
      filters: [{ usbVendorId: 0x303a, usbProductId: 0x1001 }],
    });
    const transport = new Transport(port, true);
    const loader = new ESPLoader({
      transport,
      baudrate: 115200,
      serialOptions: { bufferSize: SERIAL_BUFFER_SIZE },
      terminal: { clean() {}, writeLine: log, write: log },
    });

    log("Connecting without reset…");
    await loader.main("no_reset");
    setProgress(10);

    const chip = String(loader.chip.CHIP_NAME || "");
    if (!chip.includes("ESP32-C3")) {
      throw new Error(`This updater only supports ESP32-C3 (found ${chip || "unknown"}).`);
    }

    const flashSize = await loader.detectFlashSize();
    if (flashSize !== "4MB") {
      throw new Error(`This updater requires 4 MB flash (found ${flashSize || "unknown"}).`);
    }
    log("ESP32-C3 with 4 MB flash confirmed.");

    const manifest = await fetch("firmware/manifest.json", { cache: "no-store" }).then((response) => {
      if (!response.ok) {
        throw new Error("Could not load release manifest.");
      }
      return response.json();
    });
    if (!Array.isArray(manifest.files) || manifest.files.length !== 1) {
      throw new Error("Release manifest is invalid.");
    }

    const file = manifest.files[0];
    const offset = Number.parseInt(file.offset, 0);
    if (!Number.isInteger(file.size) || typeof file.sha256 !== "string") {
      throw new Error("Release manifest is incomplete.");
    }
    guardWrite(offset, file.size);

    const firmware = new Uint8Array(await fetch(`firmware/${file.name}`, { cache: "no-store" }).then((response) => {
      if (!response.ok) {
        throw new Error("Could not load firmware file.");
      }
      return response.arrayBuffer();
    }));
    if (firmware.byteLength !== file.size) {
      throw new Error("Firmware size does not match its manifest.");
    }

    const sha = await digest("SHA-256", firmware);
    if (sha.toLowerCase() !== file.sha256.toLowerCase()) {
      throw new Error("Firmware SHA-256 does not match its manifest.");
    }

    log(`Release ${manifest.version}: checksum confirmed. Writing…`);
    setProgress(15);
    await loader.writeFlash({
      fileArray: [{ data: firmware, address: offset }],
      flashMode: "keep",
      flashFreq: "keep",
      flashSize: "keep",
      eraseAll: false,
      compress: true,
      reportProgress: (_fileIndex, written, total) => {
        setProgress(15 + (written / total) * 70);
      },
    });

    const localMd5 = md5(firmware);
    const deviceMd5 = String(await loader.flashMd5sum(offset, firmware.byteLength)).toLowerCase();
    if (deviceMd5 !== localMd5) {
      throw new Error("Read-back MD5 verification failed. Staying in Update mode; retry the updater.");
    }

    setProgress(90);
    log("Read-back verified. Leaving Update mode…");
    await loader.writeReg(0x600080f4, 0, 0x1);
    try {
      await loader.writeReg(0x60008000, 0x20, 0x20);
    } catch (error) {
      log("The connection closed, which is expected if the puck is restarting.");
    }
    setProgress(100);
    try { window.darksideAnalytics?.event("update_verified"); } catch {}
    log("Update written and verified. The puck should be restarting now. Please watch it, and if anything goes differently, report it (Copy diagnostics).");
  } catch (error) {
    log(`Stopped: ${error.message || error}`);
    setProgress(0);
  } finally {
    refreshConnect();
    try {
      await port?.close();
    } catch (error) {
      // The updater can disconnect before this close attempt.
    }
  }
}

connect.addEventListener("click", run);
byId("copy").addEventListener("click", async () => {
  await navigator.clipboard.writeText(lines.join("\n"));
  log("Diagnostics copied to your clipboard.");
});

if (!support.ok) {
  showUnsupported();
} else if (gate.reason === "mac-chromium") {
  byId("unsupported").hidden = false;
  byId("unsupported").textContent = MAC_NOTE;
}
refreshConnect();

fetch("firmware/manifest.json", { cache: "no-store" })
  .then((response) => {
    if (!response.ok) throw new Error("Could not load the release manifest, so the updater is not available.");
    return response.json();
  })
  .then((manifest) => releaseProblem(manifest))
  .catch((error) => error.message || String(error))
  .then((problem) => {
    releaseReady = problem === "";
    byId("release-note").hidden = releaseReady || !support.ok;
    byId("release-note").textContent = problem;
    if (problem) log(problem);
    refreshConnect();
  });
