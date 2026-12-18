// DARKSIDE partition table, built byte for byte the way ESP-IDF's gen_esp32part.py builds it.
// Must match firmware/partitions.csv (tests/install.test.mjs checks it against the built
// firmware/build-release/partition_table/partition-table.bin when that file is present).
import { md5 } from "./md5.js";
import { PARTITION_TABLE_OFFSET, PARTITION_TABLE_SECTOR } from "./guard-install.js";

export const TABLE_MAX_LEN = 0xc00;
const ENTRY = 32;

/** firmware/partitions.csv */
export const DARKSIDE_PARTITIONS = Object.freeze([
  { label: "nvs", type: 0x01, subtype: 0x02, offset: 0x9000, size: 0x20000 },
  { label: "phy_init", type: 0x01, subtype: 0x01, offset: 0x29000, size: 0x1000 },
  { label: "factory", type: 0x00, subtype: 0x00, offset: 0x30000, size: 0x1b0000 },
  { label: "images", type: 0x01, subtype: 0x40, offset: 0x1e0000, size: 0x220000 },
]);

/**
 * Build a partition table image (0xC00 bytes, 0xFF padded, with the MD5 entry).
 * @param {readonly {label: string, type: number, subtype: number, offset: number, size: number}[]} parts
 * @returns {Uint8Array}
 */
export function buildPartitionTable(parts = DARKSIDE_PARTITIONS) {
  const out = new Uint8Array(TABLE_MAX_LEN).fill(0xff);
  const dv = new DataView(out.buffer);
  parts.forEach((p, i) => {
    const at = i * ENTRY;
    out[at] = 0xaa;
    out[at + 1] = 0x50;
    out[at + 2] = p.type;
    out[at + 3] = p.subtype;
    dv.setUint32(at + 4, p.offset, true);
    dv.setUint32(at + 8, p.size, true);
    out.fill(0, at + 12, at + 28);
    for (let j = 0; j < p.label.length && j < 16; j++) out[at + 12 + j] = p.label.charCodeAt(j);
    dv.setUint32(at + 28, 0, true); // flags
  });
  const end = parts.length * ENTRY;
  out[end] = 0xeb;
  out[end + 1] = 0xeb;
  out.set(md5(out.subarray(0, end)), end + 16);
  return out;
}

/** The table as written: one 4 KB sector at 0x8000, padded with 0xFF. */
export function partitionTableSector() {
  const sector = new Uint8Array(PARTITION_TABLE_SECTOR).fill(0xff);
  sector.set(buildPartitionTable());
  return sector;
}

/**
 * Does a full flash image already carry the DARKSIDE partition table?
 * @param {Uint8Array} image a 4 MB backup
 * @returns {boolean}
 */
export function hasDarksideLayout(image) {
  const want = buildPartitionTable();
  const have = image.subarray(PARTITION_TABLE_OFFSET, PARTITION_TABLE_OFFSET + TABLE_MAX_LEN);
  if (have.length !== want.length) return false;
  for (let i = 0; i < want.length; i++) if (have[i] !== want[i]) return false;
  return true;
}

/**
 * List the entries of a partition table image.
 * @param {Uint8Array} table
 * @returns {{label: string, type: number, subtype: number, offset: number, size: number}[]}
 */
export function parsePartitionTable(table) {
  const entries = [];
  const dv = new DataView(table.buffer, table.byteOffset, table.byteLength);
  for (let i = 0; i + ENTRY <= Math.min(table.length, TABLE_MAX_LEN); i += ENTRY) {
    if (table[i] !== 0xaa || table[i + 1] !== 0x50) break;
    let label = "";
    for (let j = i + 12; j < i + 28 && table[j] !== 0; j++) label += String.fromCharCode(table[j]);
    entries.push({ label, type: table[i + 2], subtype: table[i + 3], offset: dv.getUint32(i + 4, true), size: dv.getUint32(i + 8, true) });
  }
  return entries;
}

/**
 * Check the partition table in a full flash image: entries at 0x8000, then the 0xEBEB row whose MD5
 * covers them (gen_esp32part.py writes it by default, and DARKSIDE's table has it).
 * - No table at all, or an MD5 row that does not match: an earlier write did not finish (problem).
 * - No MD5 row: a problem only when the entries are the start of DARKSIDE's table, which always has
 *   the row. Whether the original firmware's table has one has not been checked yet (its dump is not
 *   on this machine), so a table without the row is otherwise accepted and only noted.
 * @param {Uint8Array} image a 4 MB backup
 * @returns {{ok: boolean, problem: string, note: string, entries: object[]}}
 */
export function checkPartitionTable(image) {
  const table = image.subarray(PARTITION_TABLE_OFFSET, PARTITION_TABLE_OFFSET + TABLE_MAX_LEN);
  const entries = parsePartitionTable(table);
  if (entries.length === 0) return { ok: false, problem: "no partition table at 0x8000", note: "", entries };
  const end = entries.length * ENTRY;
  if (end + ENTRY > table.length || table[end] !== 0xeb || table[end + 1] !== 0xeb) {
    return looksLikeDarkside(entries)
      ? { ok: false, problem: "the partition table has no MD5 row", note: "", entries }
      : { ok: true, problem: "", note: "the partition table has no MD5 row, so it was not checked", entries };
  }
  const want = md5(table.subarray(0, end));
  for (let i = 0; i < 16; i++) {
    if (table[end + 16 + i] !== want[i]) return { ok: false, problem: "the partition table MD5 does not match", note: "", entries };
  }
  return { ok: true, problem: "", note: "", entries };
}

/** Are these entries DARKSIDE's table, or the first entries of it? */
function looksLikeDarkside(entries) {
  return entries.length <= DARKSIDE_PARTITIONS.length && entries.every((e, i) => {
    const d = DARKSIDE_PARTITIONS[i];
    return e.label === d.label && e.type === d.type && e.subtype === d.subtype && e.offset === d.offset && e.size === d.size;
  });
}
