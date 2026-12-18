// Adapted in part from OpenPuck installer/js/flashio.js (https://github.com/wavemoran/openpuck).
// OpenPuck: Copyright 2026 David Moran and contributors. Licensed under the Apache License,
// Version 2.0 (see js/install/README.md, THIRD_PARTY). Modified by the DARKSIDE contributors:
// each chunk is checked twice (the READ_FLASH trailing digest and a separate FLASH_MD5 command),
// and writes go through the install guard and the backup gate.
//
// Verified flash reads and writes on top of an esptool-js loader running the stub.
import {
  READ_CHUNK, READ_IN_FLIGHT, READ_PACKET, READ_PACKET_TIMEOUT_MS, READ_RETRIES, WRITE_ATTEMPTS,
} from "./constants.js";
import { guardFlashWrite, guardedFlashWrite } from "./guard-install.js";
import { md5Hex, toHex } from "./md5.js";
import { sleep } from "./transport.js";

const u32le = (n) => new Uint8Array([n & 0xff, (n >>> 8) & 0xff, (n >>> 16) & 0xff, (n >>> 24) & 0xff]);
const hx = (n) => `0x${(n >>> 0).toString(16)}`;

/**
 * The stub answers FLASH_MD5 with 16 raw bytes (32 hex chars); the ROM with 32 ASCII hex chars.
 * @param {string} res
 * @returns {string} 32 lowercase hex characters
 */
export function normalizeMd5(res) {
  const s = String(res).toLowerCase();
  if (s.length !== 64) return s;
  let ascii = "";
  for (let i = 0; i < 64; i += 2) ascii += String.fromCharCode(parseInt(s.slice(i, i + 2), 16));
  return ascii;
}

async function drain(transport) {
  if (typeof transport.drainInput === "function") await transport.drainInput(300, 3000);
  else { await sleep(300); transport.flushInput?.(); }
}

/**
 * Read flash in chunks. Each chunk must match two MD5s computed on the chip: the digest the stub
 * sends after READ_FLASH, and a separate FLASH_MD5 command over the same range. A failed chunk is
 * read again, up to `retries` more times; then the whole read fails. Never writes.
 * @param {object} loader esptool-js loader with the stub running
 * @param {number} addr
 * @param {number} size
 * @param {{chunkSize?: number, retries?: number, onProgress?: Function, log?: Function}} [options]
 * @returns {Promise<{data: Uint8Array, retried: number}>}
 */
export async function readFlashVerified(loader, addr, size, options = {}) {
  const { chunkSize = READ_CHUNK, retries = READ_RETRIES, onProgress, log = () => {} } = options;
  const transport = loader.transport;
  const out = new Uint8Array(size);
  let retried = 0;

  async function attempt(caddr, len, dest) {
    const errorsBefore = transport.serialErrors ?? 0;
    let received = 0;
    try {
      const pkt = new Uint8Array(16);
      pkt.set(u32le(caddr), 0); pkt.set(u32le(len), 4);
      pkt.set(u32le(READ_PACKET), 8); pkt.set(u32le(READ_IN_FLIGHT), 12);
      const res = await loader.checkCommand("read flash", loader.ESP_READ_FLASH, pkt);
      if (res != 0) throw new Error(`read command refused (${res})`);
      let empties = 0;
      while (received < len) {
        const p = await transport.read(READ_PACKET_TIMEOUT_MS);
        if (p.length === 0) { if (++empties > 100) throw new Error("too many empty frames"); continue; }
        if (received + p.length > len) throw new Error(`packet of ${p.length} bytes overruns the chunk`);
        if (received + p.length < len && p.length !== READ_PACKET) throw new Error(`short packet (${p.length} bytes)`);
        dest.set(p, received);
        received += p.length;
        await transport.write(u32le(received)); // acknowledge
      }
      const digest = await transport.read(READ_PACKET_TIMEOUT_MS);
      if (digest.length !== 16) throw new Error(`expected a 16-byte digest, got ${digest.length} bytes`);
      const host = md5Hex(dest);
      if (toHex(digest) !== host) throw new Error(`stream digest ${toHex(digest)} != host ${host}`);
      const flash = normalizeMd5(await loader.flashMd5sum(caddr, len));
      if (flash !== host) throw new Error(`FLASH_MD5 ${flash} != host ${host}`);
    } catch (e) {
      return { failure: `${e?.message ?? e} (received ${received}/${len})`, received };
    }
    const delta = (transport.serialErrors ?? 0) - errorsBefore;
    return { failure: delta > 0 ? `${delta} serial error(s) during the chunk` : null, received };
  }

  for (let done = 0; done < size; done += chunkSize) {
    const caddr = addr + done;
    const len = Math.min(chunkSize, size - done);
    const dest = out.subarray(done, done + len);
    let ok = false;
    for (let n = 0; n <= retries; n++) {
      const { failure, received } = await attempt(caddr, len, dest);
      if (!failure) { ok = true; break; }
      log(`backup chunk ${hx(caddr)} try ${n + 1}/${retries + 1} failed: ${failure}`);
      if (n < retries) {
        retried++;
        if (received < len) { try { await transport.write(u32le(len)); } catch (_) { /* let the stub finish */ } }
        await drain(transport);
      }
    }
    if (!ok) throw new Error(`Reading the puck failed at ${hx(caddr)} after ${retries + 1} tries. Nothing was written.`);
    onProgress?.(done + len, size);
  }
  return { data: out, retried };
}

function padTo4(data) {
  if (data.length % 4 === 0) return data;
  const out = new Uint8Array(data.length + (4 - (data.length % 4))).fill(0xff);
  out.set(data);
  return out;
}

/**
 * Throws unless this session's backup was saved to disk and its SHA-256 re-read and matched.
 * @param {{backup?: {sha256: string, savedSha256?: string}}} session
 */
export function assertBackupSaved(session) {
  const b = session?.backup;
  if (!b || typeof b.sha256 !== "string" || !/^[0-9a-f]{64}$/.test(b.sha256) || b.savedSha256 !== b.sha256) {
    throw new Error("Refusing to write: the backup has not been saved and checked yet.");
  }
}

/**
 * Write one region and check it with the chip's FLASH_MD5. A mismatch is rewritten, up to
 * WRITE_ATTEMPTS in all. Every call checks the backup gate and the guard first.
 * @param {object} session must hold a saved, checked backup
 * @param {object} loader locked loader
 * @param {{kind: string, address: number, data: Uint8Array, label?: string}} step
 * @param {{onProgress?: Function, log?: Function}} [options]
 */
export async function verifiedWrite(session, loader, step, options = {}) {
  const { onProgress, log = () => {} } = options;
  assertBackupSaved(session);
  guardFlashWrite(step.kind, step.address, step.data.length);
  const expected = md5Hex(padTo4(step.data));
  let last = "";
  for (let n = 1; n <= WRITE_ATTEMPTS; n++) {
    session.writeStarted = true;
    await guardedFlashWrite(loader, step.kind, step.address, step.data, onProgress);
    let got = "";
    try { got = normalizeMd5(await loader.flashMd5sum(step.address, padTo4(step.data).length)); } catch (e) { last = e?.message ?? String(e); }
    if (got === expected) {
      log(`verified ${step.label ?? step.kind} at ${hx(step.address)} (${step.data.length} bytes, md5 ${expected})`);
      return;
    }
    if (got) last = `chip md5 ${got}, expected ${expected}`;
    log(`verify ${step.label ?? step.kind} at ${hx(step.address)} try ${n}/${WRITE_ATTEMPTS} failed: ${last}`);
    await drain(loader.transport);
  }
  throw new Error(`Writing ${step.label ?? step.kind} at ${hx(step.address)} could not be verified (${last}).`);
}
