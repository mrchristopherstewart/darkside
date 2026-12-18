// Backup manifests, restore checks and the install plan. Pure functions; no I/O.
import { FLASH_SIZE } from "./constants.js";
import { FACTORY_LENGTH, FACTORY_START, MIN_WRITE_OFFSET, NVS_OFFSET, NVS_SIZE, PARTITION_TABLE_OFFSET } from "./guard-install.js";
import { sha256Hex, toHex } from "./md5.js";
import { checkPartitionTable, hasDarksideLayout, partitionTableSector } from "./partitions.js";

export const MANIFEST_SCHEMA = 1;
export const MANIFEST_KIND = "darkside-puck-backup";

/** "02:00:00:00:1A:2B" or "020000001a2b" -> "02:00:00:00:1a:2b"; null if it isn't a MAC. */
export function normalizeMac(mac) {
  const h = String(mac ?? "").toLowerCase().replace(/[^0-9a-f]/g, "");
  return h.length === 12 ? h.match(/../g).join(":") : null;
}

const pad2 = (n) => String(n).padStart(2, "0");
const utcStamp = (d) => `${d.getUTCFullYear()}${pad2(d.getUTCMonth() + 1)}${pad2(d.getUTCDate())}` +
  `T${pad2(d.getUTCHours())}${pad2(d.getUTCMinutes())}${pad2(d.getUTCSeconds())}Z`;

/** darkside-backup-<mac>-<utc>.bin and the matching .json. */
export function backupFileNames(mac, date = new Date()) {
  const base = `darkside-backup-${(normalizeMac(mac) ?? "unknown").replace(/:/g, "")}-${utcStamp(date)}`;
  return { bin: `${base}.bin`, json: `${base}.json` };
}

const u32 = (d, i) => (d[i] | (d[i + 1] << 8) | (d[i + 2] << 16) | (d[i + 3] << 24)) >>> 0;
const ESP_IMAGE_MAGIC = 0xe9;
const ESP_IMAGE_MAX_SEGMENTS = 16;

/**
 * Check an ESP app image the way the ESP-IDF bootloader does: 0xE9 magic, walk the segments,
 * the XOR checksum (seed 0xEF) at the next 16-byte boundary, and, when hash_appended (header byte 23)
 * is 1, the SHA-256 of everything up to the checksum, stored right after it.
 * @param {Uint8Array} image a full flash image
 * @param {number} [base] where the app starts
 * @param {number} [maxLen] the partition size
 * @returns {Promise<{ok: boolean, problem: string, length?: number}>}
 */
export async function checkAppImage(image, base = FACTORY_START, maxLen = FACTORY_LENGTH) {
  const end = Math.min(image.length, base + maxLen);
  const bad = (problem) => ({ ok: false, problem });
  if (image[base] !== ESP_IMAGE_MAGIC) return bad(`no app image at 0x${base.toString(16)} (first byte 0x${(image[base] ?? 0).toString(16)})`);
  const count = image[base + 1];
  if (count === 0 || count > ESP_IMAGE_MAX_SEGMENTS) return bad(`the app header lists ${count} segments`);
  let p = base + 24;
  let checksum = 0xef;
  for (let s = 0; s < count; s++) {
    if (p + 8 > end) return bad("the app runs past its partition");
    const len = u32(image, p + 4);
    p += 8;
    if (len > end - p) return bad(`app segment ${s} runs past its partition`);
    for (let i = p; i < p + len; i++) checksum ^= image[i];
    p += len;
  }
  p += 15 - ((p - base) % 16);
  if (p >= end) return bad("the app checksum is missing");
  if (image[p] !== checksum) return bad("the app checksum does not match");
  p += 1;
  const hashAppended = image[base + 23] === 1;
  if (hashAppended) {
    if (p + 32 > end) return bad("the app SHA-256 is missing");
    if ((await sha256Hex(image.subarray(base, p))) !== toHex(image.subarray(p, p + 32))) return bad("the app SHA-256 does not match");
  }
  return { ok: true, problem: "", length: p - base + (hashAppended ? 32 : 0) };
}

/**
 * Does this image look like an earlier write stopped half way? Checks the partition table's MD5
 * row, and on the DARKSIDE layout the app at 0x30000.
 * @param {Uint8Array} image a 4 MB backup
 * @returns {Promise<{state: "complete"|"partial", problems: string[]}>}
 */
export async function assessImage(image) {
  const problems = [];
  const table = checkPartitionTable(image);
  if (!table.ok) problems.push(table.problem);
  if (hasDarksideLayout(image)) {
    const app = await checkAppImage(image);
    if (!app.ok) problems.push(`DARKSIDE app: ${app.problem}`);
  }
  return { state: problems.length ? "partial" : "complete", problems };
}

/** The bytes of the manifest file as saved. */
export function manifestBytes(manifest) {
  return new TextEncoder().encode(`${JSON.stringify(manifest, null, 2)}\n`);
}

/** Do two images carry the same bootloader (0x0-0x7FFF, which a restore never writes)? */
export function sameBootloader(a, b) {
  if (a.length < MIN_WRITE_OFFSET || b.length < MIN_WRITE_OFFSET) return false;
  for (let i = 0; i < MIN_WRITE_OFFSET; i++) if (a[i] !== b[i]) return false;
  return true;
}

/**
 * Build the manifest saved next to a backup.
 * @param {{image: Uint8Array, mac: string, chip: string, chipRevision?: number|null, flashId: number, date?: Date}} o
 * @returns {Promise<object>}
 */
export async function buildManifest({ image, mac, chip, chipRevision = null, flashId, date = new Date() }) {
  if (!(image instanceof Uint8Array) || image.length !== FLASH_SIZE) throw new Error("A backup must be the full 4 MB.");
  const assessed = await assessImage(image);
  return {
    schema: MANIFEST_SCHEMA,
    kind: MANIFEST_KIND,
    mac: normalizeMac(mac),
    chip,
    chip_revision: chipRevision,
    flash_id: `0x${(flashId >>> 0).toString(16).padStart(6, "0")}`,
    size: image.length,
    sha256: await sha256Hex(image),
    sha256_8000_end: await sha256Hex(image.subarray(MIN_WRITE_OFFSET)),
    layout: hasDarksideLayout(image) ? "darkside" : "other",
    state: assessed.state,
    state_problems: assessed.problems,
    read_utc: date.toISOString(),
    read_method: "64 KB chunks, READ_FLASH digest + FLASH_MD5 per chunk",
    tool: "DARKSIDE browser installer",
  };
}

/**
 * Validate a manifest object read from a file.
 * @param {unknown} m
 * @returns {object} the manifest, with mac normalised
 */
export function parseManifest(m) {
  const bad = (why) => { throw new Error(`This is not a DARKSIDE backup manifest (${why}).`); };
  if (!m || typeof m !== "object" || Array.isArray(m)) bad("not an object");
  if (m.schema !== MANIFEST_SCHEMA || m.kind !== MANIFEST_KIND) bad("unknown schema");
  const mac = normalizeMac(m.mac);
  if (!mac) bad("no MAC address");
  if (m.size !== FLASH_SIZE) bad("size is not 4 MB");
  if (typeof m.sha256 !== "string" || !/^[0-9a-f]{64}$/.test(m.sha256)) bad("no SHA-256");
  if (m.state !== undefined && m.state !== "complete" && m.state !== "partial") bad("unknown state");
  return { ...m, mac };
}

/**
 * Check a backup file against its manifest before connecting. Throws on any mismatch.
 * @param {Uint8Array} image
 * @param {unknown} manifestJson
 * @returns {Promise<object>} the parsed manifest
 */
export async function checkBackupFile(image, manifestJson) {
  const manifest = parseManifest(manifestJson);
  if (!(image instanceof Uint8Array) || image.length !== FLASH_SIZE) {
    throw new Error(`The backup file is ${image?.length ?? 0} bytes; a full backup is ${FLASH_SIZE}. Nothing was written.`);
  }
  const sha = await sha256Hex(image);
  if (sha !== manifest.sha256) {
    throw new Error("The backup file's SHA-256 does not match its manifest. It may be damaged or the wrong file. Nothing was written.");
  }
  if (image[PARTITION_TABLE_OFFSET] !== 0xaa || image[PARTITION_TABLE_OFFSET + 1] !== 0x50) {
    throw new Error("The backup file has no partition table at 0x8000. Nothing was written.");
  }
  return manifest;
}

/**
 * The backup must come from this very puck.
 * @param {{mac: string}} manifest
 * @param {{mac: string}} info the connected chip
 */
export function checkRestoreTarget(manifest, info) {
  const want = normalizeMac(manifest.mac);
  const have = normalizeMac(info.mac);
  if (!want || !have || want !== have) {
    throw new Error(`This backup belongs to a different puck (backup ${want ?? "?"}, connected ${have ?? "?"}). Nothing was written.`);
  }
}

/**
 * What a first install writes, in order.
 * - partition table at 0x8000 (always);
 * - settings (NVS, 0x9000-0x28FFF): kept when the puck already has the DARKSIDE layout and the user
 *   keeps settings; otherwise written blank (0xFF), because on any other layout that range holds
 *   other data, not DARKSIDE settings;
 * - the app at 0x30000.
 * @param {{backup: Uint8Array, app: Uint8Array, keepSettings: boolean}} o
 * @returns {{layout: "darkside"|"other", settings: "kept"|"fresh", steps: {kind: string, label: string, address: number, data: Uint8Array}[]}}
 */
export function planInstall({ backup, app, keepSettings }) {
  if (!(backup instanceof Uint8Array) || backup.length !== FLASH_SIZE) throw new Error("A full backup is required first.");
  if (!(app instanceof Uint8Array) || app.length === 0) throw new Error("No firmware to install.");
  const layout = hasDarksideLayout(backup) ? "darkside" : "other";
  const keep = keepSettings && layout === "darkside";
  const steps = [{ kind: "table", label: "partition table", address: PARTITION_TABLE_OFFSET, data: partitionTableSector() }];
  if (!keep) steps.push({ kind: "nvs", label: "settings (blank)", address: NVS_OFFSET, data: new Uint8Array(NVS_SIZE).fill(0xff) });
  steps.push({ kind: "app", label: "DARKSIDE app", address: FACTORY_START, data: app });
  return { layout, settings: keep ? "kept" : "fresh", steps };
}

/**
 * What a restore writes: everything from 0x8000 to the end. The bootloader stays.
 * @param {Uint8Array} image checked backup
 */
export function planRestore(image) {
  if (!(image instanceof Uint8Array) || image.length !== FLASH_SIZE) throw new Error("A full backup is required.");
  return [{ kind: "restore", label: "backup 0x8000-0x3FFFFF", address: MIN_WRITE_OFFSET, data: image.subarray(MIN_WRITE_OFFSET) }];
}
