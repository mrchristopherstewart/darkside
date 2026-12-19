// Node tests for the browser installer (no browser, no device). Run: node --test tests/install.test.mjs
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { existsSync, readFileSync, readdirSync } from "node:fs";
import { dirname, join } from "node:path";
import { test as nodeTest } from "node:test";
import { fileURLToPath } from "node:url";

import {
  assessImage, buildManifest, checkAppImage, checkBackupFile, checkRestoreTarget, normalizeMac, planInstall, planRestore,
} from "../js/install/backup.js";
import * as C from "../js/install/constants.js";
import {
  checkFlashId, disableWatchdogs, exitInstall, exitRestore, identify, latchPower, pulseReset, recoverFromRom, waitForRelease,
} from "../js/install/device.js";
import { assertBackupSaved, readFlashVerified, verifiedWrite } from "../js/install/flashio.js";
import { checkReleaseManifest, loadFirmware, runInstall, runRecovery, runRestore } from "../js/install/flow.js";
import {
  guardFlashWrite, guardRegWrite, guardedFlashIdRead, guardedFlashWrite, guardedRegWrite, LOCKED, LOCKED_ALLOWED_OPS,
  lockLoader, WRITABLE_REGISTERS,
} from "../js/install/guard-install.js";
import { md5Hex, sha256Hex } from "../js/install/md5.js";
import {
  buildPartitionTable, checkPartitionTable, DARKSIDE_PARTITIONS, hasDarksideLayout, partitionTableSector,
} from "../js/install/partitions.js";
import { MAX_URL, redact, reportUrl } from "../js/install/report.js";
import { BLOCKED_EVENTS, MAC_UPDATE_NOTE, checkSupport, checkUpdaterSupport } from "../js/install/support.js";
import { FastTransport } from "../js/install/transport.js";
import { ESPLoader } from "../js/vendor/esptool-js/bundle.js";

const here = dirname(fileURLToPath(import.meta.url));
const web = join(here, "..");
// The firmware build sits at ../../firmware in the project layout and at ../firmware in the public repo.
const fwBuild = [join(web, "..", "..", "firmware"), join(web, "..", "firmware")]
  .map((d) => join(d, "build-release")).find((d) => existsSync(d)) ?? join(web, "..", "..", "firmware", "build-release");
const builtApp = join(fwBuild, "lifepuck.bin");
const MAC = "02:00:00:00:1a:2b";
const noSleep = async () => {};
const FULL = 0xffffffff;

// Every test has a time limit, so a fake whose I/O never settles fails that test instead of hanging the run.
const TEST_TIMEOUT_MS = 60000;
const test = (name, opts, fn) => (typeof opts === "function"
  ? nodeTest(name, { timeout: TEST_TIMEOUT_MS }, opts)
  : nodeTest(name, { timeout: TEST_TIMEOUT_MS, ...opts }, fn));

// ---------- fakes ----------

const u32le = (n) => [n & 0xff, (n >>> 8) & 0xff, (n >>> 16) & 0xff, (n >>> 24) & 0xff];
const pack = (...words) => Uint8Array.from(words.flatMap(u32le));
const rd32 = (d, i) => (d[i] | (d[i + 1] << 8) | (d[i + 2] << 16) | (d[i + 3] << 24)) >>> 0;

function rng(seed) {
  let x = seed >>> 0 || 1;
  return () => { x ^= x << 13; x >>>= 0; x ^= x >>> 17; x ^= x << 5; x >>>= 0; return x; };
}

/** A valid ESP app image: header, segments, XOR checksum at a 16-byte boundary, optional SHA-256. */
function makeApp({ hash = true, segs = [0x1000, 0x2344], seed = 5 } = {}) {
  const next = rng(seed);
  const out = [0xe9, segs.length, 0x02, 0x20, ...u32le(0x40380000)];
  const ext = new Array(16).fill(0);
  ext[15] = hash ? 1 : 0; // header byte 23: hash_appended
  out.push(...ext);
  let ck = 0xef;
  segs.forEach((len, i) => {
    out.push(...u32le(0x3c000000 + i * 0x10000), ...u32le(len));
    for (let j = 0; j < len; j++) { const b = next() & 0xff; ck ^= b; out.push(b); }
  });
  while (out.length % 16 !== 15) out.push(0);
  out.push(ck);
  if (hash) out.push(...createHash("sha256").update(Uint8Array.from(out)).digest());
  return Uint8Array.from(out);
}

const STOCK_PARTITIONS = [
  { label: "phy_init", type: 0x01, subtype: 0x01, offset: 0x9000, size: 0x1000 },
  { label: "factory", type: 0x00, subtype: 0x00, offset: 0x10000, size: 0x300000 },
  { label: "nvs", type: 0x01, subtype: 0x02, offset: 0x310000, size: 0x6000 },
];

/** A pseudo-random 4 MB image with a fixed bootloader and a valid partition table (stock or DARKSIDE). */
function makeImage({ darkside = false, seed = 1, app = makeApp() } = {}) {
  const img = new Uint8Array(C.FLASH_SIZE);
  const next = rng(seed);
  for (let i = 0; i < img.length; i += 4) img.set(u32le(next()), i);
  for (let i = 0; i < 0x8000; i++) img[i] = (i * 7) & 0xff; // the same bootloader whatever the seed
  img[0] = 0xe9;
  img.fill(0xff, 0x8000, 0x9000);
  if (darkside) {
    img.set(partitionTableSector(), 0x8000);
    img.set(app, 0x30000);
  } else {
    img.set(buildPartitionTable(STOCK_PARTITIONS), 0x8000);
  }
  return img;
}

/**
 * The chip in ROM behind an esptool-js-shaped loader. Every read, register write, flash write and
 * MD5 goes through loader.command / loader.checkCommand with the real opcodes, so the lock's opcode
 * filter sees exactly what a real loader would send.
 */
function fakeChip(opts = {}) {
  const {
    image = makeImage(), mac = MAC, flashId = 0x164020, chip = "ESP32-C3", events = [], md5Glitches = 0,
    pulseFailAt = null, ignoreMask = false, watchdogs = "armed", wdtStuck = false, swdStuck = false, hold = 0,
    swdNoise = false, dropOnHoldClear = null,
  } = opts;
  const flash = opts.flash ?? image.slice();
  const regs = opts.regs ?? new Map([
    [C.IO_MUX_GPIO7, 0xa00], [C.GPIO_IN, C.TOUCH_BIT], [C.PAD_HOLD_REG, hold],
    [C.RTC_WDT_CONFIG0, watchdogs === "armed" ? 0x80001234 : 0], [C.RTC_SWD_CONF, watchdogs === "armed" ? 0x04b00000 : 0x84b00000],
  ]);
  let glitches = md5Glitches;
  let swdReads = 0;
  let lost = false; // the puck switched off: every later command fails
  const ops = [];
  const masked = (addr) => ignoreMask === true || (Array.isArray(ignoreMask) && ignoreMask.includes(addr));
  function applyReg(addr, value, mask) {
    events.push({ reg: addr, value, mask });
    if (addr === C.GPIO_OUT_W1TS) regs.set(C.GPIO_OUT_REG, (regs.get(C.GPIO_OUT_REG) ?? 0) | value);
    else if (addr === C.GPIO_ENABLE_W1TS) regs.set(C.GPIO_ENABLE_REG, (regs.get(C.GPIO_ENABLE_REG) ?? 0) | value);
    else if (addr === C.RTC_WDT_CONFIG0 && (wdtStuck || regs.get(C.RTC_WDT_WPROTECT) !== C.RTC_WDT_WKEY)) { /* write-protected */ }
    else if (addr === C.RTC_SWD_CONF && (swdStuck || regs.get(C.RTC_SWD_WPROTECT) !== C.RTC_SWD_WKEY)) { /* write-protected */ }
    else regs.set(addr, masked(addr) ? value >>> 0 : (((regs.get(addr) ?? 0) & ~mask) | (value & mask)) >>> 0);
  }
  const ok = [0, new Uint8Array(2)];
  const fail = () => { const e = new Error("Failed to set control signals."); e.name = "NetworkError"; throw e; };
  const transport = {
    disconnect: async () => { events.push("disconnect"); },
    drainInput: async () => {}, flushInput() {},
    setDTR: async (v) => { if (pulseFailAt === "dtr-low" && v === false) fail(); events.push({ signal: "DTR", v }); },
    setRTS: async (v) => {
      if ((pulseFailAt === "rts-high" && v === true) || (pulseFailAt === "rts-low" && v === false)) fail();
      events.push({ signal: "RTS", v });
    },
  };
  const loader = {
    transport,
    chip: { CHIP_NAME: chip, readMac: async () => mac, getChipRevision: async () => 4 },
    async command(op, data = new Uint8Array(0)) {
      ops.push(op);
      if (lost) { const e = new Error("The device has been lost."); e.name = "NetworkError"; throw e; }
      switch (op) {
        case 0x0a: {
          const addr = rd32(data, 0);
          let v = regs.get(addr) ?? 0;
          // SWD_CONF bits 0-1 (status) change by themselves; bits 28-29 (write-only) read back as anything.
          if (swdNoise && addr === C.RTC_SWD_CONF && swdReads++ % 2 === 1) v = (v ^ 0x30000003) >>> 0;
          return [v, new Uint8Array(2)];
        }
        case 0x09:
          for (let i = 0; i < data.length; i += 16) {
            const [addr, value, mask] = [rd32(data, i), rd32(data, i + 4), rd32(data, i + 8)];
            applyReg(addr, value, mask);
            // Without the hold, a puck whose GPIO7 is not driven loses power: the port vanishes.
            if (dropOnHoldClear && addr === C.PAD_HOLD_REG && (mask & C.LATCH_BIT) && !(value & C.LATCH_BIT)) {
              lost = true;
              if (dropOnHoldClear === "write") { const e = new Error("The device has been lost."); e.name = "NetworkError"; throw e; }
            }
          }
          return ok;
        case 0x10: case 0x11: case 0x12: case 0x13: case 0xd0: return ok;
        default: throw new Error(`fake chip: unexpected op 0x${op.toString(16)}`);
      }
    },
    async checkCommand(_desc, op, data) { return (await loader.command(op, data))[0]; },
    readReg: async (addr) => (await loader.command(0x0a, pack(addr)))[0],
    writeReg: async (addr, value, mask = FULL) => { await loader.checkCommand("write reg", 0x09, pack(addr, value, mask, 0)); },
    // esptool-js readFlashId -> runSpiflashCommand: SPI1 register writes, then a read of W0.
    readFlashId: async () => loader.runSpiflashCommand(0x9f, new Uint8Array(0), 24),
    async runSpiflashCommand() {
      const usr = await loader.readReg(0x60002018);
      const usr2 = await loader.readReg(0x60002020);
      for (const [off, v] of [[0x28, 23], [0x18, 0x90000000], [0x20, 0x7000009f], [0x58, 0], [0x00, 1 << 18]]) {
        await loader.writeReg(0x60002000 + off, v);
      }
      await loader.readReg(0x60002000);
      await loader.writeReg(0x60002018, usr);
      await loader.writeReg(0x60002020, usr2);
      return flashId;
    },
    flashDeflBegin: async (size, comp, offset) => loader.checkCommand("begin", 0x10, pack(size, 1, 0x4000, offset)),
    flashDeflBlock: async (data, seq) => loader.checkCommand("data", 0x11, pack(data.length, seq, 0, 0)),
    flashDeflFinish: async () => loader.checkCommand("end", 0x12, pack(1)),
    writeFlash: async ({ fileArray }) => {
      for (const { address, data } of fileArray) {
        // esptool-js 0.7.1 writeFlash pads each image to a multiple of 4 with 0xFF (padTo(image, 4)).
        const padded = new Uint8Array(Math.ceil(data.length / 4) * 4).fill(0xff);
        padded.set(data);
        await loader.flashDeflBegin(padded.length, padded.length, address);
        await loader.flashDeflBlock(padded, 0);
        await loader.flashDeflFinish(false);
        events.push({ write: address, length: data.length });
        flash.set(padded, address);
      }
    },
    eraseFlash: async () => { await loader.checkCommand("erase", 0xd0); events.push("ERASE-ALL"); flash.fill(0xff); },
    flashMd5sum: async (addr, len) => {
      await loader.checkCommand("md5", 0x13, pack(addr, len, 0, 0));
      if (glitches > 0) { glitches--; return "0".repeat(32); }
      return md5Hex(flash.subarray(addr, addr + len));
    },
  };
  // The same puck, reached again over a new connection (for example after a reset that left it in ROM).
  const again = (o = {}) => fakeChip({ mac, flashId, chip, events, regs, flash, ...o });
  return { loader, transport, regs, flash, events, ops, again };
}

const signals = (events) => events.filter((e) => e && e.signal).map((e) => `${e.signal}${e.v ? 1 : 0}`);
const PULSE = ["DTR0", "RTS1", "RTS0"];

function fakeUi({ readBack, jsonReadBack, confirm = true } = {}) {
  const ui = {
    steps: [], logs: [], cues: [], confirms: [], events: null,
    step(id, d) { ui.steps.push({ id, d }); },
    progress() {}, cue(n) { ui.cues.push(n); }, touch() {},
    log(m) { ui.logs.push(m); },
    waitHolding: async () => {},
    saveBackup: async ({ image, json }) => {
      ui.events?.push("save");
      return { readBack: readBack ? readBack(image) : image.slice(), jsonReadBack: jsonReadBack ? jsonReadBack(json) : json.slice() };
    },
    confirm: async (kind, d) => { ui.confirms.push({ kind, d }); ui.events?.push(`confirm:${kind}`); return confirm; },
  };
  return ui;
}

function fakeDeps(chipFake, overrides = {}) {
  const calls = { openLoader: 0 };
  const deps = {
    requestPort: async () => ({ fake: "port" }),
    loadFirmware: async () => ({ version: "1.0.0", app: new Uint8Array(0x123457).fill(0x5a), sha256: "x" }),
    openLoader: async () => { calls.openLoader++; return { loader: chipFake.loader, transport: chipFake.transport }; },
    identify,
    disableWatchdogs,
    latchPower,
    waitForRelease: (l, o) => waitForRelease(l, { ...o, sleep: noSleep }),
    readFlashVerified: async () => ({ data: chipFake.flash.slice(), retried: 0 }),
    verifiedWrite,
    exitInstall: (c, o) => exitInstall(c, { ...o, sleep: noSleep }),
    exitRestore: (c, o) => exitRestore(c, { ...o, sleep: noSleep }),
    recoverFromRom: (p, o) => recoverFromRom(p, { ...o, sleep: noSleep }),
    safeDisconnect: async () => {},
    now: () => new Date(Date.UTC(2026, 11, 14, 12, 0, 0)),
    ...overrides,
  };
  return { deps, calls };
}

const writes = (events) => events.filter((e) => e && e.write !== undefined);
const regWrites = (events, addr) => events.filter((e) => e && e.reg === addr);
const lockedChip = (o) => { const c = fakeChip(o); lockLoader(c.loader); return c; };

/** A real esptool-js ESPLoader whose serial command layer is a fake (set before the lock). */
function realLoader(chip = { CHIP_NAME: "ESP32-C3", BOOTLOADER_FLASH_OFFSET: 0 }) {
  const loader = new ESPLoader({ transport: { flushInput() {}, getInfo: () => "", trace() {} }, baudrate: 115200, terminal: { clean() {}, writeLine() {}, write() {} } });
  loader.IS_STUB = true;
  loader.chip = chip;
  return loader;
}

// ---------- guard enforcement ----------

test("guard: nothing below 0x8000, for every kind", () => {
  for (const kind of ["table", "nvs", "app", "restore"]) {
    for (const off of [0, 0x1000, 0x7000]) {
      assert.throws(() => guardFlashWrite(kind, off, 0x1000), /below 0x8000/, `${kind}@${off.toString(16)}`);
    }
  }
  assert.throws(() => guardFlashWrite("restore", 0, C.FLASH_SIZE), /below 0x8000/);
});

test("guard: each kind is held to its own region; restore is exactly 0x8000+0x3F8000", () => {
  assert.equal(guardFlashWrite("table", 0x8000, 0x1000), true);
  assert.throws(() => guardFlashWrite("table", 0x8000, 0x1001));
  assert.throws(() => guardFlashWrite("table", 0x9000, 0x1000));
  assert.equal(guardFlashWrite("nvs", 0x9000, 0x20000), true);
  assert.throws(() => guardFlashWrite("nvs", 0x9000, 0x21000));
  assert.throws(() => guardFlashWrite("nvs", 0x8000, 0x20000));
  assert.equal(guardFlashWrite("app", 0x30000, 0x1b0000), true);
  assert.throws(() => guardFlashWrite("app", 0x8000, 0x1000), /factory/); // js/guard.js decides app writes
  assert.throws(() => guardFlashWrite("app", 0x30000, 0x1b0001), /factory/);
  assert.equal(guardFlashWrite("restore", 0x8000, 0x3f8000), true);
  assert.throws(() => guardFlashWrite("restore", 0x8000, C.FLASH_SIZE - 0x7000), /end of the 4 MB/);
  assert.throws(() => guardFlashWrite("restore", 0x8800, 0x1000), /aligned/);
  for (const [off, len] of [[0x8000, 0x1000], [0x9000, 0x3f7000], [0x30000, 0x1b0000], [0x8000, 0x3f7000]]) {
    assert.throws(() => guardFlashWrite("restore", off, len), /exactly 0x8000-0x3FFFFF/, `restore ${off.toString(16)}+${len.toString(16)}`);
  }
  assert.throws(() => guardFlashWrite("bootloader", 0x8000, 0x1000), /Unknown/);
  assert.throws(() => guardFlashWrite("restore", 0x8000, 0));
  assert.throws(() => guardFlashWrite("restore", "0x8000", 0x1000));
});

test("guard: register writes are allowlisted by address, mask and value; eFuses are refused", () => {
  const allowed = [
    [C.IO_MUX_GPIO7, 0x1000, 0x7000], [C.GPIO_FUNC7_OUT_SEL, 0x80, FULL], [C.GPIO_OUT_W1TS, 0x80, FULL],
    [C.GPIO_ENABLE_W1TS, 0x80, FULL], [C.PAD_HOLD_REG, 0x80, 0x80], [C.PAD_HOLD_REG, 0, 0x80],
    [0x600080a8, 0x50d83aa1, FULL], [0x600080a8, 0, FULL], [0x60008090, 0, FULL],
    [0x600080b0, 0x8f1d312a, FULL], [0x600080b0, 0, FULL], [0x600080ac, 0x84b00000, FULL],
  ];
  for (const [a, v, m] of allowed) assert.equal(guardRegWrite(a, v, m), true, a.toString(16));
  assert.deepEqual([...WRITABLE_REGISTERS].sort(), [0x60009020, 0x60004570, 0x60004008, 0x60004024, 0x600080d4,
    0x600080a8, 0x60008090, 0x600080b0, 0x600080ac].sort());
  for (const r of [0x60008800, 0x60008808, 0x6000882c, 0x60008bfc]) assert.throws(() => guardRegWrite(r, 0), /eFuses/);
  const refused = [
    [0x60008000, 0x20, 0x20], [0x600080f4, 0, FULL], [0x6000400c, 0x80, FULL], [0x0, 0, FULL],
    [C.IO_MUX_GPIO7, 0x1000, FULL], [C.IO_MUX_GPIO7, 0x2000, 0x7000], [C.PAD_HOLD_REG, 0x80, FULL], [C.PAD_HOLD_REG, 0x81, 0x80],
    [C.GPIO_OUT_W1TS, 0x100, FULL], [0x60008090, 1, FULL], [0x60008090, 0, 0x1], [0x600080a8, 0x1234, FULL],
    [0x600080b0, 0x50d83aa1, FULL], [0x600080ac, 0x04b00000, FULL],
  ];
  for (const [a, v, m] of refused) assert.throws(() => guardRegWrite(a, v, m), /write list/, `${a.toString(16)}=${v.toString(16)}/${m.toString(16)}`);
});

test("guard: a locked loader refuses direct writes; guarded paths check before calling through", async () => {
  const { loader, events, ops } = lockedChip();
  await assert.rejects(async () => loader.writeFlash({ fileArray: [] }), /Blocked/);
  await assert.rejects(async () => loader.writeReg(0x60008000, 0x20, 0x20), /Blocked/);
  await assert.rejects(async () => loader.eraseFlash(), /Blocked/);
  await assert.rejects(() => guardedFlashWrite(loader, "restore", 0x0, new Uint8Array(0x1000)), /below 0x8000/);
  await assert.rejects(() => guardedRegWrite(loader, 0x60008830, 1), /eFuses/);
  assert.equal(events.length, 0, "nothing reached the chip");
  assert.equal(ops.length, 0, "no command was sent");
  await guardedFlashWrite(loader, "table", 0x8000, new Uint8Array(0x1000));
  assert.deepEqual(writes(events), [{ write: 0x8000, length: 0x1000 }]);
  assert.deepEqual(ops, [0x10, 0x11, 0x12]);
});

test("lock: commands outside READ_REG/READ_FLASH/SPI_FLASH_MD5 are refused, whichever method sends them", async () => {
  assert.deepEqual([...LOCKED_ALLOWED_OPS].sort(), [0x0a, 0x13, 0xd2].sort());
  for (const m of ["flashBlock", "flashDeflBlock", "flashFinish", "flashDeflFinish", "memBegin", "memBlock", "memFinish", "runSpiflashCommand",
    "writeFlash", "eraseFlash", "eraseRegion", "writeReg", "flashBegin", "flashDeflBegin"]) assert.ok(LOCKED.includes(m), m);
  const sent = [];
  const loader = new ESPLoader({ transport: { flushInput() {}, getInfo: () => "", trace() {}, write: async (p) => { sent.push(p); }, read: async () => { throw new Error("no data"); } },
    baudrate: 115200, terminal: { clean() {}, writeLine() {}, write() {} } });
  loader.IS_STUB = true;
  loader.chip = { CHIP_NAME: "ESP32-C3" };
  lockLoader(loader);
  const W = pack(C.PAD_HOLD_REG, 0x80, 0x80, 0);
  await assert.rejects(() => loader.checkCommand("write", loader.ESP_WRITE_REG, W), /Blocked/, "ESP_WRITE_REG");
  await assert.rejects(() => loader.checkCommand("begin", loader.ESP_FLASH_BEGIN, pack(0x1000, 1, 0x4000, 0x8000)), /Blocked/, "FLASH_BEGIN");
  await assert.rejects(() => loader.checkCommand("erase", loader.ESP_ERASE_FLASH), /Blocked/, "ERASE_FLASH");
  await assert.rejects(() => loader.checkCommand("erase", loader.ESP_ERASE_REGION, pack(0x8000, 0x1000)), /Blocked/, "ERASE_REGION");
  for (const op of [0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x09, 0x0d, 0x0f, 0x10, 0x11, 0x12, 0xd0, 0xd1, 0xd3]) {
    await assert.rejects(() => loader.command(op, W), /Blocked/, `command 0x${op.toString(16)}`);
  }
  for (const name of LOCKED) {
    if (typeof loader[name] === "function") await assert.rejects(async () => loader[name](0, 0, 0), /Blocked/, name);
  }
  assert.equal(sent.length, 0, "nothing was sent to the port");
  await assert.rejects(() => loader.readReg(C.PAD_HOLD_REG)); // allowed out; the fake port then has no answer
  assert.equal(sent.length, 1);
  assert.equal(sent[0][1], 0x0a, "READ_REG went out");
});

test("guard: the real esptool-js writeFlash and writeReg work through the lock, only for their own call", async () => {
  const loader = realLoader();
  const ops = [];
  loader.checkCommand = async (_desc, op, pkt) => { ops.push([op, rd32(pkt, 0), rd32(pkt, 12)]); return 0; };
  lockLoader(loader);
  await guardedFlashWrite(loader, "table", 0x8000, partitionTableSector());
  const codes = ops.map(([op]) => op);
  assert.equal(codes[0], 0x10, "FLASH_DEFL_BEGIN");
  assert.ok(codes.includes(0x11) && codes.at(-1) === 0x12, "FLASH_DEFL_DATA ... FLASH_DEFL_END");
  assert.equal(ops[0][1], 0x1000, "uncompressed size 4 KB");
  assert.equal(ops[0][2], 0x8000, "offset");
  ops.length = 0;
  await guardedRegWrite(loader, C.PAD_HOLD_REG, C.LATCH_BIT, C.LATCH_BIT);
  assert.deepEqual(ops.map(([op, a]) => [op, a]), [[0x09, C.PAD_HOLD_REG]]);
  await assert.rejects(async () => loader.writeFlash({ fileArray: [] }), /Blocked/, "locked again after the call");
  await assert.rejects(async () => loader.flashDeflBegin(1, 1, 0), /Blocked/);
  await assert.rejects(async () => loader.flashDeflBlock(new Uint8Array(4), 0), /Blocked/);
  await assert.rejects(async () => loader.writeReg(C.PAD_HOLD_REG, 0), /Blocked/);
  await assert.rejects(() => loader.checkCommand("w", 0x09, pack(C.PAD_HOLD_REG, 0, 0x80, 0)), /Blocked/, "WRITE_REG opcode closed again");
  await assert.rejects(() => loader.checkCommand("b", 0x10, pack(0x1000, 1, 0x4000, 0x8000)), /Blocked/, "FLASH_DEFL_BEGIN closed again");
  for (const op of [0x09, 0x11, 0x12]) {
    await assert.rejects(() => loader.checkCommand("x", op, pack(0, 0, 0, 0)), /is not allowed on a locked loader/, `opcode 0x${op.toString(16)} taken back`);
  }
});

test("guard: a grant opens only the methods its own call needs", async () => {
  const c = fakeChip();
  const seen = [];
  const realWriteReg = c.loader.writeReg;
  let probing = false;
  c.loader.writeReg = async (...args) => {
    // A method opened by mistake may call writeReg itself; that inner call goes straight through.
    if (probing) return realWriteReg(...args);
    probing = true;
    try {
      // While the guarded register write runs, every other write method must still be a stub.
      for (const name of ["writeFlash", "eraseFlash", "flashDeflBegin", "runSpiflashCommand"]) {
        try { await c.loader[name](0, 0, 0); seen.push(`${name}: ran`); } catch (e) { seen.push(`${name}: ${/must go through the installer's guard/.test(e.message) ? "stub" : e.message}`); }
      }
    } finally {
      probing = false;
    }
    return realWriteReg(...args);
  };
  lockLoader(c.loader);
  await guardedRegWrite(c.loader, C.GPIO_OUT_W1TS, C.LATCH_BIT);
  assert.deepEqual(seen, ["writeFlash: stub", "eraseFlash: stub", "flashDeflBegin: stub", "runSpiflashCommand: stub"]);
});

test("guard: the FLASH_DEFL_BEGIN that goes out must match the guarded write", async () => {
  // A writeFlash that tries to start somewhere else than it was asked to.
  const evil = fakeChip();
  evil.loader.writeFlash = async () => evil.loader.flashDeflBegin(0x1000, 0x1000, 0x0); // ignores the address
  lockLoader(evil.loader);
  await assert.rejects(() => guardedFlashWrite(evil.loader, "table", 0x8000, new Uint8Array(0x1000)), /differs from the guarded one/);
  const big = fakeChip();
  big.loader.writeFlash = async () => big.loader.flashDeflBegin(0x3f8000, 1, 0x8000); // longer than asked
  lockLoader(big.loader);
  await assert.rejects(() => guardedFlashWrite(big.loader, "table", 0x8000, new Uint8Array(0x1000)), /differs from the guarded one/);
  assert.equal(writes(evil.events).length + writes(big.events).length, 0);
});

test("guard: a guarded register write must send exactly that register write", async () => {
  const c = fakeChip();
  c.loader.writeReg = async (addr, value) => c.loader.checkCommand("w", 0x09, pack(addr + 4, value, FULL, 0)); // sends a different address
  lockLoader(c.loader);
  await assert.rejects(() => guardedRegWrite(c.loader, C.GPIO_OUT_W1TS, C.LATCH_BIT), /differs from the guarded one/);
  assert.equal(c.events.length, 0);
  // Same register, but another value or another mask.
  for (const [what, send] of [
    ["value", (addr, value, mask) => [addr, value | 0x100, mask]],
    ["mask", (addr, value, mask) => [addr, value, mask === FULL ? 0xff : FULL]],
  ]) {
    const d = fakeChip();
    d.loader.writeReg = async (addr, value, mask = FULL) => d.loader.checkCommand("w", 0x09, pack(...send(addr, value, mask), 0));
    lockLoader(d.loader);
    await assert.rejects(() => guardedRegWrite(d.loader, C.GPIO_OUT_W1TS, C.LATCH_BIT), /differs from the guarded one/, what);
    await assert.rejects(() => guardedRegWrite(d.loader, C.PAD_HOLD_REG, C.LATCH_BIT, C.LATCH_BIT), /differs from the guarded one/, `${what}, masked write`);
    assert.equal(d.events.length, 0, what);
  }
});

test("lock: identify's flash-ID read writes only SPI1 registers (real esptool-js runSpiflashCommand)", async () => {
  // ESP32-C3 SPI offsets from esptool-js 0.7.1 targets/esp32c3.js:15-21.
  const c3 = { CHIP_NAME: "ESP32-C3", SPI_REG_BASE: 0x60002000, SPI_USR_OFFS: 0x18, SPI_USR1_OFFS: 0x1c, SPI_USR2_OFFS: 0x20,
    SPI_MOSI_DLEN_OFFS: 0x24, SPI_MISO_DLEN_OFFS: 0x28, SPI_W0_OFFS: 0x58 };
  const run = async (chip) => {
    const loader = realLoader(chip);
    const sent = [];
    loader.command = async (op, data) => { sent.push([op, rd32(data, 0), op === 0x09 ? rd32(data, 4) : null]); return [op === 0x0a && rd32(data, 0) === chip.SPI_REG_BASE + 0x58 ? 0x164020 : 0, new Uint8Array(2)]; };
    lockLoader(loader);
    return { loader, sent };
  };
  const { loader, sent } = await run(c3);
  assert.equal(await guardedFlashIdRead(loader), 0x164020);
  const regw = sent.filter(([op]) => op === 0x09);
  // esptool-js 0.7.1 runSpiflashCommand(0x9f, [], 24): MISO_DLEN, USR, USR2, W0, CMD = SPI_USR, then USR and USR2 put back.
  assert.deepEqual(regw.map(([, a, v]) => [a, v]), [
    [0x60002028, 23], [0x60002018, 0x90000000], [0x60002020, 0x7000009f], [0x60002058, 0], [0x60002000, 1 << 18],
    [0x60002018, 0], [0x60002020, 0],
  ]);
  await assert.rejects(async () => loader.runSpiflashCommand(0x9f, new Uint8Array(0), 24), /Blocked/, "locked again");
  await assert.rejects(async () => loader.writeReg(0x60002000, 0), /Blocked/);
  await assert.rejects(() => loader.checkCommand("w", 0x09, pack(0x60002000, 0, FULL, 0)), /Blocked/);
  const off = await run({ ...c3, SPI_REG_BASE: 0x60003000 });
  await assert.rejects(() => guardedFlashIdRead(off.loader), /not esptool's next flash-ID write/);
  assert.equal(off.sent.filter(([op]) => op === 0x09).length, 0, "no write outside SPI1 went out");
});

test("lock: during the flash-ID grant, another writeReg (SPI_CMD erase bit, other SPI1 registers) is refused", async () => {
  const c = fakeChip();
  const attempts = [];
  const realRead = c.loader.readFlashId;
  c.loader.readFlashId = async () => {
    // Something else on the page calls writeReg while the grant is open.
    for (const [a, v, m] of [[0x60002000, 1 << 22, FULL], [0x60002000, 1 << 17, FULL], [0x60002004, 0, FULL], [0x60002024, 0, FULL],
      [0x60002018, 0x90000000, 0xff], [0x60002000, 1 << 18, FULL] /* esptool's own SPI_CMD write, out of turn */]) {
      attempts.push(await c.loader.writeReg(a, v, m).then(() => "ran", (e) => e.message));
    }
    return realRead();
  };
  lockLoader(c.loader);
  assert.equal(await guardedFlashIdRead(c.loader), 0x164020);
  assert.equal(attempts.length, 6);
  for (const a of attempts) assert.match(a, /Blocked: flash-ID read tried to write/);
  const cmd = regWrites(c.events, 0x60002000);
  assert.deepEqual(cmd.map((e) => e.value), [1 << 18], "SPI_CMD only ever got SPI_USR");
  assert.equal(regWrites(c.events, 0x60002004).length + regWrites(c.events, 0x60002024).length, 0);
});

test("lock: an erase set up by another caller during the flash-ID grant (USR2 = erase opcode, then SPI_CMD) is refused", async () => {
  // A probe against the real esptool-js runSpiflashCommand:
  // while esptool's first flash-ID write is on the wire, another caller tries sector erase, then chip erase.
  const c3 = { CHIP_NAME: "ESP32-C3", SPI_REG_BASE: 0x60002000, SPI_USR_OFFS: 0x18, SPI_USR1_OFFS: 0x1c, SPI_USR2_OFFS: 0x20,
    SPI_MOSI_DLEN_OFFS: 0x24, SPI_MISO_DLEN_OFFS: 0x28, SPI_W0_OFFS: 0x58 };
  const loader = realLoader(c3);
  const wire = [];
  const tried = [];
  let fired = false;
  const reads = { 0x60002058: 0x164020, 0x60002018: 0x80000000, 0x60002020: 0x70000003 };
  loader.command = async (op, data) => {
    if (op === 0x09) wire.push([rd32(data, 0), rd32(data, 4)]);
    if (op === 0x09 && !fired) {
      fired = true;
      for (const [a, v] of [[0x60002020, (7 << 28) | 0x06], [0x60002000, 1 << 18], [0x60002020, (7 << 28) | 0xc7], [0x60002000, 1 << 18]]) {
        tried.push(await loader.writeReg(a, v).then(() => "allowed", (e) => e.message));
      }
    }
    return [op === 0x0a ? (reads[rd32(data, 0)] ?? 0) : 0, new Uint8Array(2)];
  };
  lockLoader(loader);
  assert.equal(await guardedFlashIdRead(loader), 0x164020);
  assert.equal(tried.length, 4);
  for (const t of tried) assert.match(t, /not esptool's next flash-ID write/);
  assert.deepEqual(wire.map(([a, v]) => [a, v >>> 0]), [
    [0x60002028, 23], [0x60002018, 0x90000000], [0x60002020, 0x7000009f], [0x60002058, 0], [0x60002000, 1 << 18],
    [0x60002018, 0x80000000], [0x60002020, 0x70000003],
  ], "only esptool's own flash-ID writes went out, USR and USR2 put back as read");
});

test("lock: the flash-ID grant checks each value, not just the register", async () => {
  // A runSpiflashCommand that writes esptool's registers in esptool's order, but with the chip-erase opcode in USR2.
  const c = fakeChip();
  c.loader.runSpiflashCommand = async () => {
    for (const [off, v] of [[0x28, 23], [0x18, 0x90000000], [0x20, (7 << 28) | 0xc7], [0x58, 0], [0x00, 1 << 18]]) {
      await c.loader.writeReg(0x60002000 + off, v);
    }
    return 0x164020;
  };
  lockLoader(c.loader);
  await assert.rejects(() => guardedFlashIdRead(c.loader), /0x60002020 = 0x700000c7 .*not esptool's next flash-ID write/);
  assert.equal(regWrites(c.events, 0x60002000).length, 0, "SPI_CMD never written");
  assert.equal(regWrites(c.events, 0x60002020).length, 0, "the erase opcode never reached USR2");
});

test("lock: a packet's 'already checked' mark ends with its checkCommand, even when that throws early", async () => {
  // Inside a grant, the real checkCommand marks a WRITE_REG packet, then throws before command (debug throws).
  const loader = realLoader();
  const wire = [];
  loader.command = async (op, data) => { wire.push(op); return [0, new Uint8Array(2)]; };
  let packet = null;
  const realCheck = loader.checkCommand.bind(loader);
  loader.checkCommand = (desc, op, data, ...rest) => { if (op === 0x09) packet = data; return realCheck(desc, op, data, ...rest); };
  lockLoader(loader);
  loader.debug = () => { throw new Error("debug failed"); };
  await assert.rejects(() => guardedRegWrite(loader, C.GPIO_OUT_W1TS, C.LATCH_BIT), /debug failed/);
  loader.debug = () => {};
  assert.ok(packet instanceof Uint8Array, "the WRITE_REG packet was built");
  assert.deepEqual(wire, [], "nothing went out");
  // After the grant, that same packet sent straight to command is checked again, and refused.
  await assert.rejects(() => loader.command(0x09, packet), /Blocked/);
  assert.deepEqual(wire, [], "still nothing on the wire");
});

test("lock: the mark covers its own opcode only (a READ_REG packet cannot be sent as WRITE_REG)", async () => {
  // Code run between the mark and the inner command (a patched debug) reuses the marked packet.
  const loader = realLoader();
  const wire = [];
  loader.command = async (op) => { wire.push(op); return [0, new Uint8Array(2)]; };
  lockLoader(loader);
  const erase = pack(0x60002000, 1 << 22, FULL, 0);
  let sneaky = null;
  loader.debug = (m) => { if (m.includes("rr")) sneaky = loader.command(0x09, erase).then(() => "sent", (e) => e.message); };
  await loader.checkCommand("rr", 0x0a, erase);
  assert.match(await sneaky, /Blocked: command 0x9 is not allowed/);
  assert.deepEqual(wire, [0x0a], "only the READ_REG went out");
});

test("guard: an unlocked loader cannot be written through the guarded path", async () => {
  const { loader } = fakeChip();
  await assert.rejects(() => guardedFlashWrite(loader, "table", 0x8000, new Uint8Array(0x1000)), /locked/);
  await assert.rejects(() => guardedRegWrite(loader, C.PAD_HOLD_REG, 0x80, 0x80), /locked/);
});

test("backup gate: verifiedWrite refuses until the backup is saved and re-hashed", async () => {
  const { loader, events } = lockedChip();
  const step = { kind: "table", address: 0x8000, data: partitionTableSector() };
  const sha = "a".repeat(64);
  for (const session of [{}, { backup: null }, { backup: { sha256: sha } }, { backup: { sha256: sha, savedSha256: "b".repeat(64) } }]) {
    await assert.rejects(() => verifiedWrite(session, loader, step), /backup has not been saved/);
  }
  assert.equal(writes(events).length, 0);
  assert.throws(() => assertBackupSaved({ backup: { sha256: "short", savedSha256: "short" } }));
  await verifiedWrite({ backup: { sha256: sha, savedSha256: sha } }, loader, step);
  assert.equal(writes(events).length, 1);
});

test("write verify: a one-off MD5 mismatch is rewritten; a persistent one fails", async () => {
  const sha = "c".repeat(64);
  const okSession = () => ({ backup: { sha256: sha, savedSha256: sha } });
  const step = { kind: "table", address: 0x8000, data: partitionTableSector() };
  const once = lockedChip({ md5Glitches: 1 });
  await verifiedWrite(okSession(), once.loader, step);
  assert.equal(writes(once.events).length, 2);
  const always = lockedChip({ md5Glitches: 99 });
  await assert.rejects(() => verifiedWrite(okSession(), always.loader, step), /could not be verified/);
  assert.equal(writes(always.events).length, C.WRITE_ATTEMPTS);
});

test("static: only guard-install.js reaches the loader's write paths; no erase or eFuse calls anywhere", () => {
  const dir = join(web, "js", "install");
  const writePaths = /\.(writeFlash|writeReg|flashBegin|flashDeflBegin|flashBlock|flashDeflBlock|flashFinish|flashDeflFinish|memBegin|memBlock|memFinish|runSpiflashCommand|readFlashId|command)\s*\(/;
  for (const f of readdirSync(dir).filter((n) => n.endsWith(".js"))) {
    const src = readFileSync(join(dir, f), "utf8");
    if (f !== "guard-install.js") {
      assert.doesNotMatch(src, writePaths, `${f} calls a loader write path directly`);
      const cc = src.match(/\.checkCommand\s*\([^)]*\)/g) ?? [];
      if (f === "flashio.js") assert.deepEqual(cc.map((c) => /ESP_READ_FLASH/.test(c)), [true], "flashio only sends READ_FLASH");
      else assert.equal(cc.length, 0, `${f} sends raw commands`);
    }
    assert.doesNotMatch(src, /eraseFlash\s*\(|eraseRegion\s*\(|burn_?efuse|writeEfuse|ESP_ERASE/i, `${f}`);
    assert.doesNotMatch(src, /CustomReset|HardReset/, `${f}: the exits use the step-by-step pulse`);
  }
  const updater = readFileSync(join(web, "js", "updater.js"), "utf8");
  assert.doesNotMatch(updater, /https?:\/\/[^"']*esptool/, "updater must use the vendored esptool-js");
  assert.match(updater, /bufferSize/);
  assert.match(updater, /const support = checkUpdaterSupport\(\);/, "the updater uses its own gate (Mac Chromium and Firefox allowed)");
  const app = readFileSync(join(web, "js", "install", "app.js"), "utf8");
  assert.doesNotMatch(app, /checkUpdaterSupport/, "the installer never uses the updater's gate");
  assert.match(app, /const gate = checkSupport\(\);/, "the installer keeps the strict gate");
  for (const page of ["install.html", "update.html"]) {
    const html = readFileSync(join(web, page), "utf8");
    assert.match(html, /http-equiv="Content-Security-Policy"[^>]*script-src 'self'/, `${page} CSP`);
    const csp = html.match(/http-equiv="Content-Security-Policy" content="([^"]*)"/)[1];
    assert.equal(csp, EXPECTED_CSP, `${page}: CSP is exactly the agreed analytics policy`);
    assert.doesNotMatch(html, /unsafe-eval/, `${page}: no unsafe-eval`);
    assert.match(html, /http-equiv="Content-Security-Policy"[^>]*style-src 'self'; font-src 'self';/, `${page} CSP: styles and fonts from this site only`);
    assert.doesNotMatch(html, /googleapis|gstatic|unsafe-inline|style="/, `${page}: no remote fonts, no inline styles`);
    assert.match(html, /id="untested"[^>]*>\s*<strong>Tried on a real puck\.<\/strong>/, `${page} hardware-test notice`);
    assert.doesNotMatch(html, /Not yet tried on a puck|prerelease|Pre-release/, `${page}: no pre-release wording`);
    assert.match(html, /id="release-note"/, `${page} release note`);
    assert.doesNotMatch(html, /<script[^>]+src="https?:/, `${page} loads no remote script`);
  }
  for (const f of ["js/updater.js", "update.html", "install.html", ...readdirSync(dir).map((n) => `js/install/${n}`)]) {
    if (f.endsWith(".txt")) continue;
    assert.doesNotMatch(readFileSync(join(web, f), "utf8"), /\[install-page change\]/, `${f} still has a marker`);
  }
  // The OpenPuck NOTICE ships unchanged (hashed with LF line endings, so any checkout passes).
  const notice = readFileSync(join(dir, "OPENPUCK-NOTICE.txt"), "utf8").replace(/\r\n/g, "\n");
  assert.equal(createHash("sha256").update(notice).digest("hex"), "e945a90566a973e227e07202a66b5d39a510f0bb919ffc6f79b2fd1144c3812e");
  assert.match(readFileSync(join(dir, "README.md"), "utf8"), /OPENPUCK-NOTICE\.txt/);
});

test("static: page copy says the dark-screen recovery is untested on hardware and never says 'press the power button' for a dark screen", () => {
  const app = readFileSync(join(web, "js", "install", "app.js"), "utf8");
  const html = readFileSync(join(web, "install.html"), "utf8");
  assert.match(html, /\(Screen still dark\?\) have not yet been tried on a real puck/);
  assert.match(html, /When the restore finishes, the puck switches itself off\..*one short press of the power button starts the original software/s);
  for (const page of ["index.html", "guide.html"]) assert.doesNotMatch(readFileSync(join(web, page), "utf8"), /class="prerelease"|\(pre-release\)/, `${page}: pre-release banner gone`);
  for (const src of [app, html]) assert.doesNotMatch(src, /stays dark, press the power button/i);
  assert.match(app, /Screen still dark\?/);
  assert.match(app, /run Install again from the start/);
  assert.match(app, /reload this page, then choose Restore/);
  assert.match(app, /press the power button without touching the screen/);
  assert.match(html, /id="recover-btn"/);
  assert.match(html, /id="verify-file"[^>]*multiple/);
});

// ---------- full install flow: every write path, in order ----------

for (const [name, opts, expect] of [
  ["stock layout, keep settings", { darkside: false, keep: true }, [0x8000, 0x9000, 0x30000]],
  ["stock layout, start fresh", { darkside: false, keep: false }, [0x8000, 0x9000, 0x30000]],
  ["DARKSIDE layout, keep settings", { darkside: true, keep: true }, [0x8000, 0x30000]],
  ["DARKSIDE layout, start fresh", { darkside: true, keep: false }, [0x8000, 0x9000, 0x30000]],
]) {
  test(`install flow (${name}): backup saved first, only planned writes, all >= 0x8000, hold kept`, async () => {
    const chip = fakeChip({ image: makeImage({ darkside: opts.darkside }) });
    const ui = fakeUi();
    ui.events = chip.events;
    const { deps } = fakeDeps(chip);
    const r = await runInstall({ ui, deps, keepSettings: opts.keep });
    assert.equal(r.ok, true, JSON.stringify(ui.steps.at(-1)));
    const w = writes(chip.events);
    assert.deepEqual(w.map((e) => e.write), expect);
    for (const e of w) assert.ok(e.write >= 0x8000);
    assert.ok(chip.events.indexOf("save") < chip.events.indexOf(w[0]), "backup saved before the first write");
    assert.ok(!chip.events.includes("ERASE-ALL"));
    assert.deepEqual(ui.confirms, [], "a complete backup needs no warning");
    const holds = regWrites(chip.events, C.PAD_HOLD_REG);
    assert.ok(holds.length >= 1 && holds.every((h) => (h.value & C.LATCH_BIT) && (h.mask & C.LATCH_BIT)), "install never clears the hold");
    assert.equal(chip.regs.get(C.PAD_HOLD_REG) & C.LATCH_BIT, C.LATCH_BIT);
    assert.deepEqual(signals(chip.events), PULSE);
    assert.equal(ui.steps.at(-1).id, "done");
    assert.equal(ui.steps.at(-1).d.reset, "done");
    // esptool's watchdog sequence runs after identify and before the latch.
    const firstWdt = chip.events.findIndex((e) => e && e.reg === C.RTC_WDT_WPROTECT);
    const firstLatch = chip.events.findIndex((e) => e && e.reg === C.IO_MUX_GPIO7);
    assert.ok(firstWdt >= 0 && firstWdt < firstLatch, "watchdog sequence before the latch");
    // The flash now holds exactly what was planned.
    assert.deepEqual(chip.flash.subarray(0x8000, 0x9000), partitionTableSector());
    assert.equal(chip.flash[0x30000], 0x5a);
  });
}

test("install flow: a saved copy that doesn't match aborts with nothing written", async () => {
  const chip = fakeChip();
  const ui = fakeUi({ readBack: (img) => { const c = img.slice(); c[12345] ^= 1; return c; } });
  const { deps } = fakeDeps(chip);
  const r = await runInstall({ ui, deps });
  assert.equal(r.ok, false);
  assert.match(r.error.message, /saved backup file does not match/);
  assert.equal(writes(chip.events).length, 0);
  assert.equal(r.writeStarted, false);
  // Before any write, the exit hands power back (hold cleared).
  assert.ok(regWrites(chip.events, C.PAD_HOLD_REG).some((h) => (h.value & C.LATCH_BIT) === 0));
});

test("install flow: a saved .json that doesn't match (or doesn't parse) aborts with nothing written", async () => {
  for (const jsonReadBack of [(j) => { const c = j.slice(); c[20] ^= 1; return c; }, () => new Uint8Array(0), (j) => j.subarray(0, j.length - 2)]) {
    const chip = fakeChip();
    const { deps } = fakeDeps(chip);
    const r = await runInstall({ ui: fakeUi({ jsonReadBack }), deps });
    assert.equal(r.ok, false);
    assert.match(r.error.message, /saved manifest \(\.json\) does not match/);
    assert.equal(writes(chip.events).length, 0);
  }
});

test("install flow: no release published -> never connects", async () => {
  const chip = fakeChip();
  const { deps, calls } = fakeDeps(chip, { loadFirmware: () => loadFirmware(fakeFetch(placeholderManifest())) });
  const r = await runInstall({ ui: fakeUi(), deps });
  assert.equal(r.ok, false);
  assert.match(r.error.message, /No DARKSIDE release/);
  assert.equal(calls.openLoader, 0);
});

test("install flow: a failure after writing keeps the session and can resume", async () => {
  const chip = fakeChip();
  let fails = 1;
  const { deps } = fakeDeps(chip, {
    verifiedWrite: async (s, l, step, o) => {
      if (step.kind === "app" && fails-- > 0) { s.writeStarted = true; throw new Error("cable glitch"); }
      return verifiedWrite(s, l, step, o);
    },
  });
  const r = await runInstall({ ui: fakeUi(), deps });
  assert.equal(r.ok, false);
  assert.equal(r.writeStarted, true);
  assert.equal(typeof r.resume, "function");
  assert.deepEqual(signals(chip.events), [], "no reset while flash is half written");
  const r2 = await r.resume();
  assert.equal(r2.ok, true);
});

// ---------- R10: half-written puck ----------

test("half-written: partition-table MD5 row and the DARKSIDE app are checked", async () => {
  assert.equal(checkPartitionTable(makeImage()).ok, true);
  assert.equal(checkPartitionTable(makeImage({ darkside: true })).ok, true);
  // A stock table without an MD5 row is accepted (the original's table has not been checked yet).
  const noRow = makeImage(); noRow.fill(0xff, 0x8000 + STOCK_PARTITIONS.length * 32, 0x8c00);
  const stockNoRow = checkPartitionTable(noRow);
  assert.equal(stockNoRow.ok, true);
  assert.equal(stockNoRow.problem, "");
  assert.match(stockNoRow.note, /no MD5 row/);
  assert.deepEqual(await assessImage(noRow), { state: "complete", problems: [] });
  // DARKSIDE's table always has the row: without it, or cut short, it is a write that did not finish.
  for (const n of [DARKSIDE_PARTITIONS.length, 2, 1]) {
    const dsNoRow = makeImage({ darkside: true }); dsNoRow.fill(0xff, 0x8000 + n * 32, 0x8c00);
    assert.match(checkPartitionTable(dsNoRow).problem, /no MD5 row/, `${n} DARKSIDE entries`);
    assert.equal((await assessImage(dsNoRow)).state, "partial", `${n} DARKSIDE entries`);
  }
  // A wrong MD5 row is partial whichever table it is.
  const stockBadMd5 = makeImage(); stockBadMd5[0x8000 + STOCK_PARTITIONS.length * 32 + 16] ^= 1;
  assert.match(checkPartitionTable(stockBadMd5).problem, /MD5 does not match/);
  assert.equal((await assessImage(stockBadMd5)).state, "partial");
  const badMd5 = makeImage(); badMd5[0x8000 + 3 * 32 + 20] ^= 1;
  assert.match(checkPartitionTable(badMd5).problem, /MD5 does not match/);
  const badEntry = makeImage(); badEntry[0x8004] ^= 1;
  assert.match(checkPartitionTable(badEntry).problem, /MD5 does not match/);
  const erased = makeImage(); erased.fill(0xff, 0x8000, 0x9000);
  assert.match(checkPartitionTable(erased).problem, /no partition table/);

  assert.deepEqual(await assessImage(makeImage()), { state: "complete", problems: [] });
  assert.deepEqual(await assessImage(makeImage({ darkside: true })), { state: "complete", problems: [] });
  assert.equal((await assessImage(makeImage({ darkside: true, app: makeApp({ hash: false }) }))).state, "complete");
  const cases = [
    ["erased app", (img) => img.fill(0xff, 0x30000, 0x40000), /no app image/],
    ["segment byte", (img) => { img[0x30000 + 24 + 8 + 100] ^= 1; }, /checksum does not match/],
    ["checksum byte", (img) => { img[0x30000 + makeApp({ hash: false }).length - 1] ^= 1; }, /checksum does not match/],
    ["SHA-256 byte", (img) => { img[0x30000 + makeApp().length - 1] ^= 1; }, /SHA-256 does not match/],
    ["segment count", (img) => { img[0x30001] = 40; }, /segments/],
    ["segment too long", (img) => { img.set(u32le(0x1b0000), 0x30000 + 24 + 4); }, /past its partition/],
  ];
  for (const [what, damage, re] of cases) {
    const img = makeImage({ darkside: true });
    damage(img);
    const a = await assessImage(img);
    assert.equal(a.state, "partial", what);
    assert.match(a.problems.join(";"), re, what);
  }
  // On the stock layout only the table is checked (the app there is not DARKSIDE's).
  const stock = makeImage(); stock.fill(0xff, 0x30000, 0x40000);
  assert.equal((await assessImage(stock)).state, "complete");
  const m = await buildManifest({ image: makeImage({ darkside: true, app: new Uint8Array(16).fill(0xff) }), mac: MAC, chip: "ESP32-C3", flashId: 0x164020 });
  assert.equal(m.state, "partial");
  assert.ok(m.state_problems.length > 0);
});

test("half-written: the real DARKSIDE build passes the app check; one flipped byte fails it", { skip: !existsSync(builtApp) }, async () => {
  const app = new Uint8Array(readFileSync(builtApp));
  assert.deepEqual(await checkAppImage(app, 0, app.length), { ok: true, problem: "", length: app.length });
  const img = makeImage({ darkside: true, app });
  assert.equal((await assessImage(img)).state, "complete");
  img[0x30000 + 0x1000] ^= 0x10;
  assert.equal((await assessImage(img)).state, "partial");
});

test("install flow: a half-written puck gets the blocking 'keep your FIRST backup' warning after saving", async () => {
  const half = makeImage({ darkside: true, app: new Uint8Array(0x100).fill(0xff) });
  for (const answer of [false, true]) {
    const chip = fakeChip({ image: half });
    const ui = fakeUi({ confirm: answer });
    ui.events = chip.events;
    const { deps } = fakeDeps(chip);
    const r = await runInstall({ ui, deps });
    assert.deepEqual(ui.confirms.map((c) => c.kind), ["partial-backup"]);
    assert.ok(chip.events.indexOf("save") < chip.events.indexOf("confirm:partial-backup"), "warned after the save");
    if (!answer) {
      assert.equal(r.ok, false);
      assert.match(r.error.message, /Stopped at your request/);
      assert.equal(writes(chip.events).length, 0);
    } else {
      assert.equal(r.ok, true);
      assert.ok(chip.events.indexOf("confirm:partial-backup") < chip.events.indexOf(writes(chip.events)[0]), "warned before writing");
    }
  }
});

// ---------- backup verification ----------

function fakeStub(flashImage, { corruptStream = () => false, corruptAtStub = () => false } = {}) {
  const attempts = new Map();
  const queue = [];
  const transport = {
    serialErrors: 0,
    read: async () => { if (!queue.length) throw new Error("No serial data received."); return queue.shift(); },
    write: async () => {},
    drainInput: async () => { queue.length = 0; },
    flushInput() { queue.length = 0; },
  };
  const loader = {
    ESP_READ_FLASH: 0xd2,
    transport,
    checkCommand: async (_d, op, pkt) => {
      assert.equal(op, 0xd2);
      const dv = new DataView(pkt.buffer);
      const addr = dv.getUint32(0, true);
      const len = dv.getUint32(4, true);
      assert.equal(dv.getUint32(8, true), 0x1000);
      const n = (attempts.get(addr) ?? 0) + 1;
      attempts.set(addr, n);
      const data = flashImage.slice(addr, addr + len);
      const atStub = corruptAtStub(addr, n);
      if (atStub) data[len >> 1] ^= 0x40; // the stub itself read a bad byte: its digest agrees with it
      const digestOf = atStub ? data : flashImage.subarray(addr, addr + len);
      const sent = data.slice();
      if (corruptStream(addr, n)) sent[7] ^= 0xff; // damaged on the wire
      for (let o = 0; o < len; o += 0x1000) queue.push(sent.slice(o, o + 0x1000));
      queue.push(Uint8Array.from(Buffer.from(md5Hex(digestOf), "hex")));
      return 0;
    },
    flashMd5sum: async (addr, len) => md5Hex(flashImage.subarray(addr, addr + len)),
  };
  return { loader, attempts };
}

const SMALL = 0x40000;

test("backup read: clean read is exact, and works on a locked loader", async () => {
  const img = makeImage().subarray(0, SMALL);
  const { loader } = fakeStub(img);
  loader.command = async () => [0, new Uint8Array(2)];
  lockLoader(loader);
  const { data, retried } = await readFlashVerified(loader, 0, SMALL);
  assert.deepEqual(data, img);
  assert.equal(retried, 0);
});

test("backup read: a chunk damaged on the wire is retried and the result is exact", async () => {
  const img = makeImage().subarray(0, SMALL);
  const { loader, attempts } = fakeStub(img, { corruptStream: (addr, n) => addr === 0x20000 && n === 1 });
  const logs = [];
  const { data, retried } = await readFlashVerified(loader, 0, SMALL, { log: (m) => logs.push(m) });
  assert.deepEqual(data, img);
  assert.equal(retried, 1);
  assert.equal(attempts.get(0x20000), 2);
  assert.match(logs.join("\n"), /0x20000 try 1\/11 failed: stream digest/);
});

test("backup read: a bad read the stub's own digest agrees with is caught by FLASH_MD5", async () => {
  const img = makeImage().subarray(0, SMALL);
  const { loader, attempts } = fakeStub(img, { corruptAtStub: (addr, n) => addr === 0x10000 && n <= 2 });
  const logs = [];
  const { data, retried } = await readFlashVerified(loader, 0, SMALL, { log: (m) => logs.push(m) });
  assert.deepEqual(data, img);
  assert.equal(retried, 2);
  assert.equal(attempts.get(0x10000), 3);
  assert.match(logs.join("\n"), /FLASH_MD5/);
});

test("backup read: persistent corruption aborts after 11 tries (10 retries)", async () => {
  const img = makeImage().subarray(0, SMALL);
  const { loader, attempts } = fakeStub(img, { corruptStream: (addr) => addr === 0x30000 });
  await assert.rejects(() => readFlashVerified(loader, 0, SMALL), /0x30000 after 11 tries/);
  assert.equal(attempts.get(0x30000), 11);
});

test("backup read: through the flow, a failed backup writes nothing", async () => {
  const chip = fakeChip();
  const { deps } = fakeDeps(chip, { readFlashVerified: async () => { throw new Error("Reading the puck failed at 0x10000 after 11 tries."); } });
  const r = await runInstall({ ui: fakeUi(), deps });
  assert.equal(r.ok, false);
  assert.equal(writes(chip.events).length, 0);
});

// ---------- restore ----------

async function backupPair(image = makeImage({ darkside: false, seed: 7 }), mac = MAC) {
  const manifest = await buildManifest({ image, mac, chip: "ESP32-C3", chipRevision: 4, flashId: 0x164020, date: new Date(0) });
  return { image, manifest: JSON.parse(JSON.stringify(manifest)) };
}

test("restore: the file must match its manifest (size, SHA-256, schema)", async () => {
  const { image, manifest } = await backupPair();
  assert.equal((await checkBackupFile(image, manifest)).mac, MAC);
  const damaged = image.slice(); damaged[0x200000] ^= 1;
  await assert.rejects(() => checkBackupFile(damaged, manifest), /SHA-256 does not match/);
  await assert.rejects(() => checkBackupFile(image.subarray(0, 0x200000), manifest), /full backup/);
  await assert.rejects(() => checkBackupFile(image, { ...manifest, schema: 2 }), /manifest/);
  await assert.rejects(() => checkBackupFile(image, { ...manifest, state: "odd" }), /manifest/);
  await assert.rejects(() => checkBackupFile(image, { ...manifest, sha256: "0".repeat(64) }), /SHA-256 does not match/);
});

test("restore: the backup's MAC must be the connected puck's", async () => {
  const { manifest } = await backupPair();
  assert.doesNotThrow(() => checkRestoreTarget(manifest, { mac: "02:00:00:00:1A:2B" }));
  assert.doesNotThrow(() => checkRestoreTarget({ mac: "020000001a2b" }, { mac: MAC }));
  assert.throws(() => checkRestoreTarget(manifest, { mac: "02:00:00:00:1a:2c" }), /different puck/);
  assert.throws(() => checkRestoreTarget({ mac: "" }, { mac: MAC }), /different puck/);
  assert.equal(normalizeMac("nonsense"), null);
});

test("restore flow: MAC mismatch -> no writes, hold handed back", async () => {
  const { image, manifest } = await backupPair();
  const chip = fakeChip({ mac: "aa:bb:cc:dd:ee:ff" });
  const { deps } = fakeDeps(chip);
  const r = await runRestore({ ui: fakeUi(), deps, image, manifestJson: manifest });
  assert.equal(r.ok, false);
  assert.match(r.error.message, /different puck/);
  assert.equal(writes(chip.events).length, 0);
});

test("restore flow: SHA mismatch -> refused before connecting", async () => {
  const { image, manifest } = await backupPair();
  const bad = image.slice(); bad[0x100] ^= 1;
  const chip = fakeChip();
  const { deps, calls } = fakeDeps(chip);
  const r = await runRestore({ ui: fakeUi(), deps, image: bad, manifestJson: manifest });
  assert.equal(r.ok, false);
  assert.equal(calls.openLoader, 0);
  assert.equal(writes(chip.events).length, 0);
});

test("restore flow: backs up first, writes 0x8000..end only, clears the hold before the reset", async () => {
  const { image, manifest } = await backupPair();
  const chip = fakeChip({ image: makeImage({ darkside: true, seed: 3 }) });
  const ui = fakeUi();
  ui.events = chip.events;
  const { deps } = fakeDeps(chip);
  const r = await runRestore({ ui, deps, image, manifestJson: manifest });
  assert.equal(r.ok, true, JSON.stringify(ui.steps.at(-1)));
  assert.deepEqual(ui.confirms, [], "same bootloader, complete backups: no warning");
  const w = writes(chip.events);
  assert.deepEqual(w, [{ write: 0x8000, length: C.FLASH_SIZE - 0x8000 }]);
  assert.ok(chip.events.indexOf("save") < chip.events.indexOf(w[0]));
  assert.deepEqual(chip.flash.subarray(0x8000), image.subarray(0x8000));
  const holdWrites = regWrites(chip.events, C.PAD_HOLD_REG);
  const clear = holdWrites.at(-1);
  assert.equal(clear.value & C.LATCH_BIT, 0);
  assert.equal(clear.mask, C.LATCH_BIT);
  assert.equal(chip.regs.get(C.PAD_HOLD_REG) & C.LATCH_BIT, 0);
  assert.ok(chip.events.indexOf(clear) < chip.events.findIndex((e) => e && e.signal), "hold cleared before the pulse");
  assert.deepEqual(signals(chip.events), PULSE);
  const plan = planRestore(image);
  assert.equal(plan.length, 1);
  assert.equal(plan[0].address, 0x8000);
});

test("restore flow: a half-written backup file warns before connecting; Stop writes nothing", async () => {
  const half = makeImage({ darkside: true, app: new Uint8Array(0x100).fill(0xff) });
  const { image, manifest } = await backupPair(half);
  assert.equal(manifest.state, "partial");
  const chip = fakeChip();
  const { deps, calls } = fakeDeps(chip);
  const ui = fakeUi({ confirm: false });
  const r = await runRestore({ ui, deps, image, manifestJson: manifest });
  assert.equal(r.ok, false);
  assert.deepEqual(ui.confirms.map((c) => c.kind), ["restore-partial"]);
  assert.equal(calls.openLoader, 0);
  // An older manifest without a state is checked from the image itself.
  const { state: _s, state_problems: _p, ...old } = manifest;
  const ui2 = fakeUi({ confirm: false });
  await runRestore({ ui: ui2, deps, image, manifestJson: old });
  assert.deepEqual(ui2.confirms.map((c) => c.kind), ["restore-partial"]);
});

test("restore flow: a different bootloader on the puck warns after the fresh backup; Stop writes nothing", async () => {
  const { image, manifest } = await backupPair();
  const onPuck = makeImage({ seed: 9 });
  onPuck[0x100] ^= 0xff; // a different bootloader
  for (const answer of [false, true]) {
    const chip = fakeChip({ image: onPuck });
    const ui = fakeUi({ confirm: answer });
    ui.events = chip.events;
    const { deps } = fakeDeps(chip);
    const r = await runRestore({ ui, deps, image, manifestJson: manifest });
    assert.deepEqual(ui.confirms.map((c) => c.kind), ["bootloader"]);
    assert.ok(chip.events.indexOf("save") < chip.events.indexOf("confirm:bootloader"));
    assert.equal(r.ok, answer);
    assert.equal(writes(chip.events).length, answer ? 1 : 0);
  }
});

// ---------- R3: the reset pulse, step by step ----------

test("pulse: DTR low, RTS high, wait, RTS low; the failing step is recorded", async () => {
  const waits = [];
  for (const [failAt, want] of [[null, null], ["dtr-low", "dtr-low"], ["rts-high", "rts-high"], ["rts-low", "rts-low"]]) {
    const c = fakeChip({ pulseFailAt: failAt });
    const r = await pulseReset(c.transport, { sleep: async (ms) => { waits.push(ms); } });
    assert.equal(r.failedStep, want);
  }
  assert.ok(waits.every((ms) => ms === C.RESET_PULSE_MS));
  const c = fakeChip();
  const r = await pulseReset(c.transport, { sleep: async () => { throw new Error("timer"); } });
  assert.equal(r.failedStep, "wait");
  assert.deepEqual(signals(c.events), ["DTR0", "RTS1"]);
});

test("exit (install): a failure before the RTS rise is 'not reset'; at or after it, 'probably'", async () => {
  for (const [failAt, reset] of [[null, "done"], ["dtr-low", "not"], ["rts-high", "probably"], ["rts-low", "probably"]]) {
    const c = lockedChip({ pulseFailAt: failAt, hold: C.LATCH_BIT });
    const r = await exitInstall({ loader: c.loader, transport: c.transport }, { sleep: noSleep });
    assert.equal(r.reset, reset, String(failAt));
    assert.equal(r.failedStep, failAt);
    if (reset === "not") assert.match(r.notes.join(), /not restarted/);
    assert.equal(c.regs.get(C.PAD_HOLD_REG) & C.LATCH_BIT, C.LATCH_BIT, "hold stays on");
    assert.ok(c.events.includes("disconnect"));
  }
});

test("exit (restore): a failure at or after the RTS rise counts as success; before it, not reset", async () => {
  for (const [failAt, reset, poweredOff] of [[null, "done", false], ["dtr-low", "not", false], ["rts-high", "probably", true], ["rts-low", "probably", true]]) {
    const c = lockedChip({ pulseFailAt: failAt, hold: C.LATCH_BIT });
    const r = await exitRestore({ loader: c.loader, transport: c.transport }, { sleep: noSleep });
    assert.equal(r.reset, reset, String(failAt));
    assert.equal(r.poweredOff, poweredOff, String(failAt));
    assert.equal(c.regs.get(C.PAD_HOLD_REG) & C.LATCH_BIT, 0);
  }
});

test("restore flow: 'Failed to set control signals' at the RTS rise counts as success", async () => {
  const { image, manifest } = await backupPair();
  const chip = fakeChip({ pulseFailAt: "rts-high" });
  const ui = fakeUi();
  const { deps } = fakeDeps(chip);
  const r = await runRestore({ ui, deps, image, manifestJson: manifest });
  assert.equal(r.ok, true);
  const done = ui.steps.at(-1);
  assert.equal(done.id, "done");
  assert.equal(done.d.poweredOff, true);
  assert.equal(done.d.reset, "probably");
});

// ---------- exit sequences with the real esptool-js Transport ----------

function fakeSerialPort({ failOnRts = false, failOnDtr = false } = {}) {
  const signals = [];
  return {
    signals,
    readable: null, writable: null,
    getInfo: () => ({ usbVendorId: 0x303a, usbProductId: 0x1001 }),
    setSignals: async (s) => {
      if ((failOnRts && s.requestToSend === true) || (failOnDtr && s.dataTerminalReady === false)) {
        const e = new Error("Failed to set control signals."); e.name = "NetworkError"; throw e;
      }
      signals.push({ ...s, t: Date.now() });
    },
    close: async () => { signals.push("closed"); },
  };
}

test("exit (install, real Transport): hold stays on; DTR low, RTS high for >= 200 ms, RTS low", async () => {
  const chip = lockedChip({ hold: C.LATCH_BIT });
  const port = fakeSerialPort();
  const r = await exitInstall({ loader: chip.loader, transport: new FastTransport(port) });
  assert.deepEqual(r.notes, []);
  assert.equal(r.reset, "done");
  assert.equal(regWrites(chip.events, C.PAD_HOLD_REG).length, 0, "hold already on: untouched");
  const s = port.signals.filter((x) => x !== "closed");
  assert.deepEqual(s.map(({ t, ...rest }) => rest), [
    { dataTerminalReady: false },
    { requestToSend: true }, { dataTerminalReady: false },
    { requestToSend: false }, { dataTerminalReady: false },
  ]);
  assert.ok(s[3].t - s[1].t >= 195, `RTS pulse ${s[3].t - s[1].t} ms`);
  assert.equal(C.RESET_PULSE_MS, 200);
  assert.ok(port.signals.includes("closed"));
});

test("exit (install): if the hold reads off, it is set again before the reset", async () => {
  const chip = lockedChip();
  await exitInstall({ loader: chip.loader, transport: chip.transport }, { sleep: noSleep });
  const h = regWrites(chip.events, C.PAD_HOLD_REG);
  assert.equal(h.length, 1);
  assert.equal(h[0].value & C.LATCH_BIT, C.LATCH_BIT);
  assert.ok(chip.events.indexOf(h[0]) < chip.events.findIndex((e) => e && e.signal));
});

test("exit (restore, real Transport): hold cleared before any signal; RTS failure is success, DTR failure is not", async () => {
  const chip = lockedChip({ hold: C.LATCH_BIT });
  const order = [];
  const port = fakeSerialPort({ failOnRts: true });
  const origSet = port.setSignals;
  port.setSignals = async (s) => { order.push("signal"); return origSet(s); };
  const origWrite = chip.events.push.bind(chip.events);
  chip.events.push = (e) => { if (e && e.reg === C.PAD_HOLD_REG) order.push("hold-clear"); return origWrite(e); };
  const r = await exitRestore({ loader: chip.loader, transport: new FastTransport(port) });
  assert.equal(r.poweredOff, true);
  assert.equal(r.failedStep, "rts-high");
  assert.equal(order[0], "hold-clear");
  assert.ok(order.includes("signal"));
  assert.equal(chip.regs.get(C.PAD_HOLD_REG) & C.LATCH_BIT, 0);
  const chip2 = lockedChip({ hold: C.LATCH_BIT });
  const r2 = await exitRestore({ loader: chip2.loader, transport: new FastTransport(fakeSerialPort({ failOnDtr: true })) });
  assert.equal(r2.poweredOff, false);
  assert.equal(r2.reset, "not");
});

test("exit (restore): a hold that will not clear is a failure, and no reset is sent", async () => {
  const chip = lockedChip({ hold: C.LATCH_BIT });
  const real = chip.loader.readReg;
  chip.loader.readReg = async (a) => (a === C.PAD_HOLD_REG ? C.LATCH_BIT : real(a));
  await assert.rejects(() => exitRestore({ loader: chip.loader, transport: chip.transport }, { sleep: noSleep }), /did not clear/);
  assert.deepEqual(signals(chip.events), []);
});

// ---------- R2: a puck left in ROM with the hold on ----------

test("recovery: a puck that stays in ROM after the install exit is reached again (no_reset) and restarted", async () => {
  const chip = fakeChip({ pulseFailAt: "dtr-low" });
  const ui = fakeUi();
  const { deps } = fakeDeps(chip);
  const r = await runInstall({ ui, deps });
  assert.equal(r.ok, true);
  assert.equal(r.reset, "not");
  assert.equal(ui.steps.at(-1).d.reset, "not");
  assert.deepEqual(signals(chip.events), [], "no reset happened");
  assert.equal(chip.regs.get(C.PAD_HOLD_REG) & C.LATCH_BIT, C.LATCH_BIT, "still in ROM, hold on");
  const writesBefore = writes(chip.events).length;
  const opens = [];
  const again = chip.again();
  const { deps: deps2 } = fakeDeps(again, {
    recoverFromRom: (p, o) => recoverFromRom(p, { ...o, sleep: noSleep, open: async (_port, oo) => { opens.push(oo.mode); return { loader: again.loader, transport: again.transport }; } }),
  });
  const ui2 = fakeUi();
  const rr = await runRecovery({ ui: ui2, deps: deps2, mode: "install", mac: r.mac });
  assert.equal(rr.ok, true, JSON.stringify(ui2.steps.at(-1)));
  assert.deepEqual(opens, ["no_reset"]);
  assert.deepEqual(signals(chip.events), PULSE);
  assert.equal(chip.regs.get(C.PAD_HOLD_REG) & C.LATCH_BIT, C.LATCH_BIT, "install recovery keeps the hold");
  assert.equal(writes(chip.events).length, writesBefore, "recovery writes no flash");
  assert.deepEqual(ui2.steps.map((s) => s.id), ["recovering", "done"]);
  assert.equal(ui2.steps.at(-1).d.recovered, true);
});

test("recovery: restore mode clears the hold; a puck not in ROM or a different puck falls back to 'run it again'", async () => {
  const chip = fakeChip({ hold: C.LATCH_BIT });
  const viaOpen = (target, extra = {}) => fakeDeps(target, {
    recoverFromRom: (p, o) => recoverFromRom(p, { ...o, sleep: noSleep, open: async () => ({ loader: target.loader, transport: target.transport }), ...extra }),
  }).deps;
  const ok = await runRecovery({ ui: fakeUi(), deps: viaOpen(chip), mode: "restore", mac: MAC });
  assert.equal(ok.ok, true);
  assert.equal(chip.regs.get(C.PAD_HOLD_REG) & C.LATCH_BIT, 0);

  const gone = fakeChip();
  const ui = fakeUi();
  const notInRom = await runRecovery({ ui, deps: viaOpen(gone, { open: async () => { throw new Error("Failed to connect with the device"); } }), mode: "install", mac: MAC });
  assert.equal(notInRom.ok, false);
  assert.equal(ui.steps.at(-1).id, "recover-failed");
  assert.match(ui.steps.at(-1).d.message, /not waiting in its loader/);

  const other = fakeChip({ mac: "aa:bb:cc:dd:ee:ff", hold: C.LATCH_BIT });
  const ui3 = fakeUi();
  const wrong = await runRecovery({ ui: ui3, deps: viaOpen(other), mode: "install", mac: MAC });
  assert.equal(wrong.ok, false);
  assert.match(ui3.steps.at(-1).d.message, /different puck/);
  assert.deepEqual(signals(other.events), [], "a different puck is not touched");
  assert.equal(regWrites(other.events, C.PAD_HOLD_REG).length, 0);
});

test("recovery: a stop before writing whose exit could not reset offers Screen still dark?", async () => {
  const chip = fakeChip({ pulseFailAt: "dtr-low" });
  const ui = fakeUi({ readBack: (img) => img.subarray(1) });
  const { deps } = fakeDeps(chip);
  const r = await runInstall({ ui, deps });
  assert.equal(r.ok, false);
  assert.equal(r.writeStarted, false);
  assert.equal(r.canRecover, true);
  assert.equal(ui.steps.at(-1).d.canRecover, true);
  const clean = fakeChip();
  const r2 = await runInstall({ ui: fakeUi({ readBack: (img) => img.subarray(1) }), deps: fakeDeps(clean).deps });
  assert.equal(r2.canRecover, false);
});

test("recovery: after a stop before writing, Screen still dark? runs the restore exit and never sets the hold again", async () => {
  // The install stops at the backup check; its exit clears the hold, then the pulse fails at DTR low.
  const chip = fakeChip({ pulseFailAt: "dtr-low" });
  const ui = fakeUi({ readBack: (img) => img.subarray(1) });
  const r = await runInstall({ ui, deps: fakeDeps(chip).deps });
  assert.equal(r.ok, false);
  assert.equal(r.writeStarted, false);
  assert.equal(r.mode, "install");
  assert.equal(r.recoverMode, "restore", "nothing was written, so the hold must stay off");
  assert.equal(ui.steps.at(-1).d.recoverMode, "restore");
  assert.equal(r.canRecover, true);
  assert.equal(chip.regs.get(C.PAD_HOLD_REG) & C.LATCH_BIT, 0, "the stop already cleared the hold");
  assert.deepEqual(signals(chip.events), [], "the pulse failed before any signal changed");
  const holdWritesBefore = regWrites(chip.events, C.PAD_HOLD_REG).length;
  // "Screen still dark?": the page passes r.recoverMode on (app.js offerRecovery(d.recoverMode ...)).
  const again = chip.again();
  const { deps: deps2 } = fakeDeps(again, {
    recoverFromRom: (p, o) => recoverFromRom(p, { ...o, sleep: noSleep, open: async () => ({ loader: again.loader, transport: again.transport }) }),
  });
  const rr = await runRecovery({ ui: fakeUi(), deps: deps2, mode: r.recoverMode, mac: r.mac });
  assert.equal(rr.ok, true);
  const holdWrites = regWrites(chip.events, C.PAD_HOLD_REG).slice(holdWritesBefore);
  assert.ok(holdWrites.length > 0, "the recovery cleared the hold again");
  for (const w of holdWrites) assert.equal(w.value & w.mask & C.LATCH_BIT, 0, "no PAD_HOLD=0x80 write");
  assert.equal(chip.regs.get(C.PAD_HOLD_REG), 0, "final hold 0");
  assert.deepEqual(signals(chip.events), PULSE);
  assert.equal(writes(chip.events).length, 0);
});

test("recovery: a stop after writing started keeps the run's own mode for Screen still dark?", async () => {
  const chip = fakeChip({ md5Glitches: 99 });
  const r = await runInstall({ ui: fakeUi(), deps: fakeDeps(chip).deps });
  assert.equal(r.ok, false);
  assert.equal(r.writeStarted, true);
  assert.equal(r.recoverMode, "install");
});

// ---------- F6: the link drops as the restore exit clears the hold ----------

test("restore exit: a link lost at the hold-clear write or its read-back means the puck is off", async () => {
  for (const at of ["write", "read"]) {
    const chip = lockedChip({ hold: C.LATCH_BIT, dropOnHoldClear: at });
    const r = await exitRestore({ loader: chip.loader, transport: chip.transport }, { sleep: noSleep });
    assert.equal(r.reset, "off", at);
    assert.equal(r.poweredOff, true, at);
    assert.equal(r.failedStep, "hold-clear", at);
    assert.match(r.notes.join(" "), /switched off/, at);
    assert.deepEqual(signals(chip.events), [], `${at}: no pulse after the puck is gone`);
    assert.ok(chip.events.includes("disconnect"), at);
  }
});

test("restore exit: a guard refusal or code error at the hold clear is rethrown, not reported as 'off'", async () => {
  const cases = [
    ["unlocked loader", () => fakeChip({ hold: C.LATCH_BIT }), /must be locked/],
    ["write differs from the guarded one", () => {
      const c = fakeChip({ hold: C.LATCH_BIT });
      const real = c.loader.writeReg;
      c.loader.writeReg = async (a, v, m) => real(a, v, FULL); // sends a different mask
      lockLoader(c.loader);
      return c;
    }, /Blocked: register write .* differs/],
    ["guard busy", () => {
      const c = lockedChip({ hold: C.LATCH_BIT });
      c.loader.readReg = async () => { throw new Error("Another guarded write is still running."); };
      return c;
    }, /Another guarded/],
    ["bad argument", () => {
      const c = lockedChip({ hold: C.LATCH_BIT });
      c.loader.readReg = async () => { throw new RangeError("Register address, value and mask must be integers."); };
      return c;
    }, /must be integers/],
  ];
  for (const [what, make, re] of cases) {
    const c = make();
    await assert.rejects(() => exitRestore({ loader: c.loader, transport: c.transport }, { sleep: noSleep }), re, what);
    assert.deepEqual(signals(c.events), [], `${what}: no pulse`);
    assert.ok(!c.events.includes("disconnect"), `${what}: not treated as a lost link`);
  }
});

test("install flow: a stop whose exit reports the puck off does not offer Screen still dark?", async () => {
  const chip = fakeChip({ dropOnHoldClear: "write" });
  const ui = fakeUi({ readBack: (img) => img.subarray(1) });
  const r = await runInstall({ ui, deps: fakeDeps(chip).deps });
  assert.equal(r.ok, false);
  assert.equal(r.writeStarted, false);
  assert.equal(r.canRecover, false, "the puck is off, not waiting in its loader");
  assert.equal(ui.steps.at(-1).id, "error");
  assert.equal(ui.steps.at(-1).d.canRecover, false);
  assert.equal(writes(chip.events).length, 0);
});

test("recovery: in restore mode a link lost at the hold clear is reported as 'the puck is probably off'", async () => {
  const chip = fakeChip({ hold: C.LATCH_BIT, dropOnHoldClear: "write" });
  const ui = fakeUi();
  const deps = fakeDeps(chip, {
    recoverFromRom: (p, o) => recoverFromRom(p, { ...o, sleep: noSleep, open: async () => ({ loader: chip.loader, transport: chip.transport }) }),
  }).deps;
  const rr = await runRecovery({ ui, deps, mode: "restore", mac: MAC });
  assert.equal(rr.ok, true);
  assert.equal(rr.reset, "off");
  assert.equal(ui.steps.at(-1).id, "done");
  assert.equal(ui.steps.at(-1).d.reset, "off");
  const app = readFileSync(join(web, "js", "install", "app.js"), "utf8");
  assert.match(app, /The puck is probably off/);
  assert.match(app, /d\.mode === "restore" && d\.reset === "off"/);
});

test("static: hardware behaviour not yet seen from a browser is hedged, never stated as fact", () => {
  // Each phrase stated something as certain that has only been seen with fakes or the command line.
  const forbidden = {
    "install.html": [/The page takes over the power first, then tells you/, /history stay./, /original software starts DARKSIDE/,
      /DARKSIDE starts with its defaults/, /that is normal/, /This first start does not show the boot splash/, /The page reconnects and restarts it/],
    "update.html": [/never resets the puck/, /The puck stops and waits/],
    "js/install/app.js": [/The puck is now off/, /This first start does not show the boot splash/, /its power is held on and it is waiting/,
      /"Restarting the puck into its built-in loader/, /which means the puck switched off/],
    "js/updater.js": [/The puck stays in Update mode/, /is restarting now/, /as expected while the puck restarted/, /without resetting/],
  };
  for (const [f, phrases] of Object.entries(forbidden)) {
    const src = readFileSync(join(web, f), "utf8");
    for (const re of phrases) assert.doesNotMatch(src, re, `${f}: ${re}`);
  }
  const html = readFileSync(join(web, "install.html"), "utf8");
  assert.match(html, /The page should take over the power first, then tell you to release./);
  assert.match(html, /that is expected./);
  const app = readFileSync(join(web, "js", "install", "app.js"), "utf8");
  assert.match(app, /The puck is probably off/);
  assert.match(app, /its power should still be held on and it should be waiting/);
  assert.match(readFileSync(join(web, "js", "install", "support.js"), "utf8"), /The puck should stay in Update mode/);
});

test("static: update.html links to the installer and hedges what it has not seen", () => {
  const html = readFileSync(join(web, "update.html"), "utf8");
  const updater = readFileSync(join(web, "js", "updater.js"), "utf8");
  assert.doesNotMatch(html, /coming soon|First install unavailable/i);
  assert.match(html, /<a href="install\.html">\s*browser installer\s*<\/a>/);
  assert.match(html, /<div class="navlinks">\s*<a href="install\.html">\s*Install\s*<\/a>/);
  assert.doesNotMatch(html, /never resets the puck/);
  assert.match(html, /never pulses the reset line/);
  assert.match(html, /The puck should stop and wait\./);
  assert.doesNotMatch(updater, /is restarting now|as expected while the puck restarted|without resetting/);
  assert.match(updater, /should be restarting now/);
  const install = readFileSync(join(web, "install.html"), "utf8");
  assert.match(install, /should not show the boot splash/);
  assert.match(install, /should reconnect and restart it/);
  const app = readFileSync(join(web, "js", "install", "app.js"), "utf8");
  assert.match(app, /which most likely means the puck switched off\. " \+\s*"Press the power button without touching the screen to start it\. " \+ untested\.trimEnd\(\)/);
  // With the browser gate closed, the "Restore still works" release note is not shown.
  assert.match(app, /\$\("release-note"\)\.hidden = !gate\.ok \|\| /);
  const vendor = readFileSync(join(web, "js", "vendor", "esptool-js", "README.md"), "utf8");
  assert.doesNotMatch(vendor, /CustomReset\(/);
  assert.match(vendor, /pulseReset/);
});

test("updater: Connect stays off until the manifest names a published release", async () => {
  const placeholder = placeholderManifest();
  const published = { version: "1.0.0", files: [{ name: "darkside.bin", offset: "0x30000", size: 1234, sha256: "ab".repeat(32) }] };
  const load = async (fetchResult, n) => {
    const els = {};
    const el = (id) => (els[id] ??= { id, hidden: id === "release-note" || id === "unsupported", disabled: false, textContent: "", value: 0,
      scrollTop: 0, scrollHeight: 0, addEventListener() {} });
    const saved = { document: globalThis.document, fetch: globalThis.fetch, navigator: Object.getOwnPropertyDescriptor(globalThis, "navigator") };
    globalThis.document = { getElementById: el };
    globalThis.fetch = async () => fetchResult();
    Object.defineProperty(globalThis, "navigator", { configurable: true, value: { userAgent: "Mozilla/5.0 (Windows NT 10.0) Chrome/130.0", platform: "Win32", maxTouchPoints: 0, serial: {} } });
    try {
      await import(`../js/updater.js?case=${n}`);
      for (let i = 0; i < 20; i++) await new Promise((r) => setImmediate(r));
    } finally {
      globalThis.document = saved.document;
      globalThis.fetch = saved.fetch;
      if (saved.navigator) Object.defineProperty(globalThis, "navigator", saved.navigator); else delete globalThis.navigator;
    }
    return els;
  };
  const json = (m) => () => ({ ok: true, json: async () => m });
  const ph = await load(json(placeholder), 1);
  assert.equal(ph.connect.disabled, true, "placeholder manifest: Connect off");
  assert.equal(ph["release-note"].hidden, false);
  assert.match(ph["release-note"].textContent, /No DARKSIDE release has been published here yet/);
  const ok = await load(json(published), 2);
  assert.equal(ok.connect.disabled, false, "published release: Connect on");
  assert.equal(ok["release-note"].hidden, true);
  const missing = await load(() => ({ ok: false }), 3);
  assert.equal(missing.connect.disabled, true, "no manifest: Connect off");
  assert.match(missing["release-note"].textContent, /Could not load the release manifest/);
});

test("static: recovery copy names real buttons, shows the reason once, and passes the recovery mode on", () => {
  const app = readFileSync(join(web, "js", "install", "app.js"), "utf8");
  const device = readFileSync(join(web, "js", "install", "device.js"), "utf8");
  for (const src of [app, device]) assert.doesNotMatch(src, /try Finish again/);
  assert.doesNotMatch(app, /\$\{d\.message\}\./, "no doubled period after the reason");
  assert.match(app, /What happened: \$\{reason\}\./);
  assert.match(app, /offerRecovery\(d\.recoverMode \?\? "restore"/);
});

// ---------- R9: watchdogs ----------

test("watchdogs: esptool's disable_watchdogs() writes, in order, every time; then read back as written", async () => {
  const expected = (swdBefore) => [
    [0x600080a8, 0x50d83aa1, FULL], // esptool/targets/esp32c3.py:233
    [0x60008090, 0, FULL], // :234
    [0x600080a8, 0, FULL], // :235
    [0x600080b0, 0x8f1d312a, FULL], // :238
    [0x600080ac, (swdBefore | 0x80000000) >>> 0, FULL], // :239-243 read | AUTO_FEED_EN
    [0x600080b0, 0, FULL], // :244
  ];
  for (const [state, swdBefore] of [["armed", 0x04b00000], ["off", 0x84b00000]]) {
    const c = lockedChip({ watchdogs: state });
    const r = await disableWatchdogs(c.loader);
    assert.deepEqual(c.events.filter((e) => e && e.reg !== undefined).map((e) => [e.reg, e.value, e.mask]), expected(swdBefore), state);
    assert.deepEqual(r, { wdtConfig0: 0, swdConf: 0x84b00000 });
    assert.equal(c.regs.get(C.RTC_WDT_CONFIG0), 0);
    assert.equal(c.regs.get(C.RTC_SWD_CONF), 0x84b00000);
    const reads = c.ops.filter((op) => op === 0x0a).length;
    assert.equal(reads, 3, "SWD_CONF read for esptool's read-modify-write, then WDTCONFIG0 and SWD_CONF read back");
  }
  await assert.rejects(() => disableWatchdogs(lockedChip({ wdtStuck: true }).loader), /did not read back as written/, "WDTCONFIG0 kept its value");
  await assert.rejects(() => disableWatchdogs(lockedChip({ swdStuck: true }).loader), /did not read back as written/, "SWD_CONF kept its value");
});

test("watchdogs: SWD_CONF status bits (0-1) and write-only bits (28-29) may differ on read-back", async () => {
  const c = lockedChip({ swdNoise: true });
  const reads = [];
  const real = c.loader.readReg;
  c.loader.readReg = async (a) => { const v = await real(a); if (a === C.RTC_SWD_CONF) reads.push(v); return v; };
  const r = await disableWatchdogs(c.loader);
  assert.equal(r.swdConf, 0x84b00000);
  assert.equal(reads.length, 2);
  assert.equal((reads[1] ^ r.swdConf) >>> 0, 0x30000003, "FEED_INT and the others flipped between the read and the read-back");
  // AUTO_FEED_EN (bit 31) must read back set: a chip that drops it stops the run.
  const d = lockedChip({ watchdogs: "armed" });
  const realD = d.loader.readReg;
  d.loader.readReg = async (a) => { const v = await realD(a); return a === C.RTC_SWD_CONF ? (v & ~C.RTC_SWD_AUTO_FEED_EN) >>> 0 : v; };
  await assert.rejects(() => disableWatchdogs(d.loader), /did not read back as written/);
});

test("install flow: watchdog settings that do not read back stop the run before the latch", async () => {
  const chip = fakeChip({ wdtStuck: true });
  const { deps } = fakeDeps(chip);
  const r = await runInstall({ ui: fakeUi(), deps });
  assert.equal(r.ok, false);
  assert.match(r.error.message, /watchdog/);
  assert.equal(regWrites(chip.events, C.IO_MUX_GPIO7).length, 0);
  assert.equal(writes(chip.events).length, 0);
});

// ---------- latch, release, identity ----------

test("latch: reads IO_MUX first, then the five BH3 writes in order", async () => {
  const chip = lockedChip();
  const reads = [];
  const real = chip.loader.readReg;
  chip.loader.readReg = async (a) => { reads.push(a); chip.events.push({ read: a }); return real(a); };
  await latchPower(chip.loader);
  assert.equal(reads[0], C.IO_MUX_GPIO7);
  assert.deepEqual(chip.events.find((e) => e.read !== undefined), { read: 0x60009020 });
  assert.deepEqual(chip.events.filter((e) => e.reg !== undefined).map((e) => [e.reg, e.value, e.mask]), [
    [0x60009020, 0x1000, 0x7000],
    [0x60004570, 0x80, 0xffffffff],
    [0x60004008, 0x80, 0xffffffff],
    [0x60004024, 0x80, 0xffffffff],
    [0x600080d4, 0x80, 0x80],
  ]);
  assert.equal(chip.regs.get(C.IO_MUX_GPIO7), 0x1a00, "other IO_MUX bits kept (BH3: 0xa00 -> 0x1a00)");
});

test("latch: a register that doesn't read back stops the run", async () => {
  const chip = lockedChip();
  const real = chip.loader.readReg;
  let n = 0;
  chip.loader.readReg = async (a) => (a === C.PAD_HOLD_REG && n++ > 0 ? 0 : real(a));
  await assert.rejects(() => latchPower(chip.loader), /did not read back/);
});

test("latch: read-back is checked on whole values, so a stub that ignores the mask fails", async () => {
  await assert.rejects(() => latchPower(lockedChip({ ignoreMask: true }).loader), /did not read back/, "IO_MUX 0x1000 instead of 0x1a00");
  await assert.rejects(() => latchPower(lockedChip({ ignoreMask: [C.PAD_HOLD_REG], hold: 0x1 }).loader), /HOLD 0x00000080, want 0x00000081/);
  await latchPower(lockedChip({ hold: 0x1 }).loader); // a mask-honouring chip keeps the other hold bits
});

test("release: polls GPIO10 until let go, warns on a screen touch, then checks the chip still answers", async () => {
  const seq = [C.BUTTON_BIT | C.TOUCH_BIT, C.BUTTON_BIT, C.BUTTON_BIT | C.TOUCH_BIT, C.TOUCH_BIT, C.TOUCH_BIT, C.TOUCH_BIT];
  let i = 0;
  const touches = [];
  const loader = { readReg: async (a) => (a === C.GPIO_IN ? seq[Math.min(i++, seq.length - 1)] : C.LATCH_BIT) };
  const r = await waitForRelease(loader, { sleep: noSleep, onTouch: (t) => touches.push(t) });
  assert.equal(r.sawPressed, true);
  assert.equal(i, 6, "three low reads in a row after the last press");
  assert.deepEqual(touches, [true, false]);
  let alive = true;
  const dying = { readReg: async (a) => { if (a === C.GPIO_IN) return C.TOUCH_BIT; if (!alive) throw new Error("timeout"); return 0; } };
  alive = false;
  await assert.rejects(() => waitForRelease(dying, { sleep: noSleep }), /stopped answering/);
  let t = 0;
  const stuck = { readReg: async () => C.BUTTON_BIT | C.TOUCH_BIT };
  await assert.rejects(() => waitForRelease(stuck, { sleep: noSleep, now: () => (t += 1000), timeoutMs: 5000 }), /still reads as held/);
});

test("flash ID: any vendor with a 4 MB capacity byte; read on the locked loader", async () => {
  for (const id of [0x164020, 0x164046, 0x1640ef, 0x1660c8]) assert.equal(checkFlashId(id).ok, true, id.toString(16));
  for (const id of [0x154020, 0x174020, 0x184046, 0xffffff, 0, 0x1640ff, 0x164000]) assert.equal(checkFlashId(id).ok, false, id.toString(16));
  const chip = fakeChip({ flashId: 0x164046 });
  const info = await identify(chip.loader);
  assert.equal(info.flashId, 0x164046);
  assert.equal(info.mac, MAC);
  const spi = chip.events.filter((e) => e && e.reg !== undefined);
  assert.ok(spi.length > 0 && spi.every((e) => e.reg >= 0x60002000 && e.reg <= 0x60002fff), "flash-ID writes are SPI1 only");
  const { manifest } = await backupPair();
  assert.equal(manifest.flash_id, "0x164020");
  await assert.rejects(() => identify(fakeChip({ flashId: 0x174020 }).loader), /not 4 MB/);
  await assert.rejects(() => identify(fakeChip({ chip: "ESP32-S3" }).loader), /ESP32-C3/);
  const locked = fakeChip();
  await identify(locked.loader);
  await assert.rejects(async () => locked.loader.writeFlash({}), /Blocked/, "identify locks the loader");
  await assert.rejects(async () => locked.loader.runSpiflashCommand(), /Blocked/);
});

// ---------- browser gate ----------

test("browser gate", () => {
  const win = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36";
  const edgeWin = `${win} Edg/131.0.0.0`;
  const macChrome = "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36";
  const macFirefox = "Mozilla/5.0 (Macintosh; Intel Mac OS X 14.7; rv:140.0) Gecko/20100101 Firefox/140.0";
  const winFirefox = "Mozilla/5.0 (Windows NT 10.0; Win64; x64; rv:140.0) Gecko/20100101 Firefox/140.0";
  const android = "Mozilla/5.0 (Linux; Android 14; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Mobile Safari/537.36";
  const g = (env) => checkSupport(env).reason;
  assert.equal(g({ userAgent: win, platform: "Win32", hasSerial: true }), "ok");
  assert.equal(g({ userAgent: edgeWin, platform: "Win32", hasSerial: true }), "ok");
  assert.equal(g({ userAgent: win, platform: "Win32", hasSerial: false }), "no-serial");
  assert.equal(g({ userAgent: macChrome, platform: "MacIntel", hasSerial: true }), "mac-chromium");
  assert.equal(g({ userAgent: `${macChrome} Edg/131.0.0.0`, platform: "MacIntel", hasSerial: true }), "mac-chromium");
  assert.equal(g({ userAgent: "x", userAgentData: { platform: "macOS", brands: [{ brand: "Chromium" }] }, hasSerial: true }), "mac-chromium");
  assert.equal(g({ userAgent: macFirefox, platform: "MacIntel", hasSerial: true }), "untested-browser");
  assert.equal(g({ userAgent: macFirefox, platform: "MacIntel", hasSerial: false }), "no-serial");
  assert.equal(g({ userAgent: winFirefox, platform: "Win32", hasSerial: true }), "untested-browser");
  assert.equal(g({ userAgent: "x", userAgentData: { platform: "Windows", brands: [{ brand: "Chromium" }] }, hasSerial: true }), "ok");
  for (const env of [{ userAgent: android, hasSerial: true }, { userAgent: win, hasSerial: false },
    { userAgent: macChrome, platform: "MacIntel", hasSerial: true }, { userAgent: winFirefox, hasSerial: true }]) {
    assert.doesNotMatch(checkSupport(env).message, /Firefox/, "no gate message sends people to an untested browser");
  }
  assert.equal(g({ userAgent: android, platform: "Linux armv8l", hasSerial: true }), "mobile");
  assert.equal(g({ userAgent: macChrome, platform: "MacIntel", maxTouchPoints: 5, hasSerial: true }), "mobile");
  assert.match(checkSupport({ userAgent: macChrome, platform: "MacIntel", hasSerial: true }).message, /0xFF/);
  // The updater: Firefox allowed (tested on a puck), Mac with a note, everything else as the installer.
  const u = (env) => { const r = checkUpdaterSupport(env); return [r.ok, r.reason, r.note === MAC_UPDATE_NOTE]; };
  assert.deepEqual(u({ userAgent: winFirefox, platform: "Win32", hasSerial: true }), [true, "untested-browser", false]);
  assert.deepEqual(u({ userAgent: macFirefox, platform: "MacIntel", hasSerial: true }), [true, "untested-browser", true]);
  assert.deepEqual(u({ userAgent: macChrome, platform: "MacIntel", hasSerial: true }), [true, "mac-chromium", true]);
  assert.deepEqual(u({ userAgent: win, platform: "Win32", hasSerial: true }), [true, "ok", false]);
  const safariSerial = "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.0 Safari/605.1.15";
  assert.deepEqual(u({ userAgent: safariSerial, platform: "MacIntel", hasSerial: true }), [false, "untested-browser", false]);
  assert.deepEqual(u({ userAgent: winFirefox, platform: "Win32", hasSerial: false }), [false, "no-serial", false]);
  assert.deepEqual(u({ userAgent: android, hasSerial: true }), [false, "mobile", false]);
});

// ---------- plan, partition table, manifest, firmware, report ----------

test("partition table: generated bytes equal firmware/partitions.csv as built", { skip: !existsSync(join(fwBuild, "partition_table", "partition-table.bin")) }, () => {
  const built = readFileSync(join(fwBuild, "partition_table", "partition-table.bin"));
  assert.deepEqual(Buffer.from(buildPartitionTable()), built);
  const csv = readFileSync(join(fwBuild, "..", "partitions.csv"), "utf8");
  for (const off of ["0x9000", "0x29000", "0x30000", "0x1E0000"]) assert.match(csv, new RegExp(off));
});

test("plan: install writes table, settings (unless kept on a DARKSIDE layout) and the app, nothing else", () => {
  const app = new Uint8Array(0x10001).fill(1);
  const stock = planInstall({ backup: makeImage(), app, keepSettings: true });
  assert.equal(stock.layout, "other");
  assert.equal(stock.settings, "fresh");
  assert.deepEqual(stock.steps.map((s) => [s.kind, s.address, s.data.length]), [["table", 0x8000, 0x1000], ["nvs", 0x9000, 0x20000], ["app", 0x30000, 0x10001]]);
  assert.ok(stock.steps[1].data.every((b) => b === 0xff));
  const ds = planInstall({ backup: makeImage({ darkside: true }), app, keepSettings: true });
  assert.equal(ds.settings, "kept");
  assert.deepEqual(ds.steps.map((s) => s.kind), ["table", "app"]);
  assert.equal(hasDarksideLayout(makeImage({ darkside: true })), true);
  assert.equal(hasDarksideLayout(makeImage()), false);
});

test("manifest: MAC, flash ID, date, SHA-256 and state recorded", async () => {
  const image = makeImage();
  const m = await buildManifest({ image, mac: "02:00:00:00:1A:2B", chip: "ESP32-C3", chipRevision: 4, flashId: 0x164020, date: new Date(Date.UTC(2026, 11, 14)) });
  assert.equal(m.mac, MAC);
  assert.equal(m.flash_id, "0x164020");
  assert.equal(m.read_utc, "2026-12-14T00:00:00.000Z");
  assert.equal(m.sha256, await sha256Hex(image));
  assert.equal(m.size, 4194304);
  assert.equal(m.state, "complete");
  assert.deepEqual(m.state_problems, []);
  await assert.rejects(() => buildManifest({ image: image.subarray(1), mac: MAC, chip: "x", flashId: 1 }));
});

function placeholderManifest() {
  return { version: "0.0.0-placeholder", files: [{ name: "darkside.bin", offset: "0x30000", size: 0, sha256: "REPLACE_WITH_RELEASE_SHA256" }] };
}
function fakeFetch(manifest, bin = new Uint8Array(0)) {
  return async (url) => ({
    ok: true,
    json: async () => manifest,
    arrayBuffer: async () => (url.endsWith(".bin") ? bin.slice().buffer : new ArrayBuffer(0)),
  });
}

test("firmware: placeholder, wrong offset and wrong SHA are refused; a good release loads", async () => {
  const bin = new Uint8Array(0x2000).fill(7);
  const sha = await sha256Hex(bin);
  await assert.rejects(() => loadFirmware(fakeFetch(placeholderManifest())), /No DARKSIDE release/);
  assert.throws(() => checkReleaseManifest(placeholderManifest()), /No DARKSIDE release.*Restore still works/);
  // The shipped manifest names the published release: its size and SHA-256 are those of firmware/darkside.bin.
  const shipped = checkReleaseManifest(JSON.parse(readFileSync(join(web, "firmware", "manifest.json"), "utf8")));
  const shippedBin = new Uint8Array(readFileSync(join(web, "firmware", shipped.name)));
  assert.equal(shipped.size, shippedBin.length, "the shipped manifest size is darkside.bin's");
  assert.equal(shipped.sha256, await sha256Hex(shippedBin), "the shipped manifest SHA-256 is darkside.bin's");
  const good = { version: "1.2.3", files: [{ name: "darkside.bin", offset: "0x30000", size: bin.length, sha256: sha }] };
  assert.equal(checkReleaseManifest(good).size, 0x2000);
  await assert.rejects(() => loadFirmware(fakeFetch({ ...good, files: [{ ...good.files[0], offset: "0x10000" }] }, bin)), /0x30000/);
  await assert.rejects(() => loadFirmware(fakeFetch({ ...good, files: [{ ...good.files[0], sha256: "0".repeat(64) }] }, bin)), /SHA-256/);
  await assert.rejects(() => loadFirmware(fakeFetch({ ...good, files: [{ ...good.files[0], size: 0x1b0001 }] }, bin)), /factory/);
  const fw = await loadFirmware(fakeFetch(good, bin));
  assert.equal(fw.version, "1.2.3");
  assert.equal(fw.app.length, 0x2000);
});

test("report: MACs (any form), backup names and paths (with spaces) are masked; link capped and points to Copy log", () => {
  const text = [
    "[12:00] MAC 02:00:00:00:1a:2b",
    "[12:01] saved darkside-backup-020000001a2b-20261214T120000Z.bin",
    "C:\\Users\\Jane Q Public\\Downloads\\x.bin",
    "esptool: MAC: 02-00-00-00-1A-2B",
    "bare 020000001A2B here",
    "file C:/Users/Jane Q Public/Desktop/b.bin",
    "mac path /Users/Jane Q Public/Downloads/c.bin",
    "linux /home/jane q/d.bin",
    "sha256 9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08",
  ].join("\n");
  const r = redact(text);
  assert.doesNotMatch(r, /02:00:00:00:1a|020000001a2b|02-00-00-00-1a|Jane|Public|jane q/i);
  assert.match(r, /9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08/, "64-hex hashes are kept");
  const url = new URL(reportUrl(text, { userAgent: "UA" }));
  assert.equal(url.origin + url.pathname, "https://github.com/mrchristopherstewart/darkside/issues/new");
  const body = url.searchParams.get("body");
  assert.match(body, /xx:xx:xx:xx:xx:xx/);
  assert.doesNotMatch(body, /02:00:00:00:1a/i);
  assert.doesNotMatch(body, /Copy log/, "a short log is not cut");
  const long = Array.from({ length: 3000 }, (_, i) => `[12:00:00.000] line ${i} 02:00:00:00:1a:2b ÿ "quoted" & more`).join("\n");
  const longUrl = reportUrl(long, { userAgent: "UA" });
  assert.ok(longUrl.length <= MAX_URL && MAX_URL === 7000, `URL ${longUrl.length} chars`);
  const longBody = new URL(longUrl).searchParams.get("body");
  assert.match(longBody, /Copy log/);
  assert.match(longBody, /line 2999/, "the newest lines are kept");
});

// ---------- analytics (GA4 after consent, GoatCounter always; owner decision 2026-12-18) ----------
import vm from "node:vm";

const GC_HOST = "https://darkside.goatcounter.com";
const GTM = "https://www.googletagmanager.com";
const EXPECTED_CSP = "default-src 'none'; " +
  `script-src 'self' ${GTM} https://gc.zgo.at; style-src 'self'; font-src 'self'; ` +
  `img-src 'self' data: ${GTM} https://*.google-analytics.com ${GC_HOST}; ` +
  `connect-src 'self' ${GTM} https://*.google-analytics.com https://*.analytics.google.com ${GC_HOST}; ` +
  "base-uri 'none'; form-action 'none'; object-src 'none'";

function fakePage(stored, { throwingStorage = false } = {}) {
  const scripts = [];
  const nodes = [];
  const settings = [];
  const mk = (tag) => {
    const e = { tag, attrs: {}, children: [], listeners: {}, hidden: false,
      setAttribute(k, v) { this.attrs[k] = v; }, getAttribute(k) { return this.attrs[k] ?? null; },
      appendChild(c) { this.children.push(c); return c; },
      addEventListener(t, fn) { this.listeners[t] = fn; } };
    nodes.push(e);
    return e;
  };
  const store = new Map(stored ? [["darkside-analytics-consent", stored]] : []);
  const localStorage = throwingStorage
    ? { getItem() { throw new Error("blocked"); }, setItem() { throw new Error("blocked"); } }
    : { getItem: (k) => store.get(k) ?? null, setItem: (k, v) => store.set(k, String(v)) };
  const link = mk("a");
  settings.push(link);
  const document = {
    head: { appendChild(s) { scripts.push(s); } },
    body: mk("body"),
    createElement: mk,
    querySelectorAll: (q) => (q === "[data-cookie-settings]" ? settings : []),
  };
  const window = { document, localStorage, DARKSIDE_ANALYTICS: { gaMeasurementId: "G-TEST", goatCounterCode: "test" } };
  vm.runInNewContext(readFileSync(join(web, "js", "analytics.js"), "utf8"), { window, encodeURIComponent, Date });
  const google = () => scripts.filter((s) => /google/.test(s.src));
  const button = (cls) => nodes.find((n) => n.tag === "button" && n.className === cls);
  return { window, scripts, google, button, store, link, banner: () => nodes.find((n) => n.className === "consent") };
}

test("analytics: no request to Google before Accept; Decline never loads it; GoatCounter loads with SRI", () => {
  const p = fakePage(null);
  assert.equal(p.google().length, 0, "no gtag before a choice");
  assert.equal(p.window.dataLayer, undefined, "no dataLayer before a choice");
  assert.equal(p.banner().hidden, false, "banner shown on first visit");
  const gc = p.scripts.find((s) => /gc\.zgo\.at/.test(s.src));
  assert.equal(gc.src, "https://gc.zgo.at/count.v4.js");
  assert.match(gc.attrs.integrity, /^sha384-[A-Za-z0-9+/]{64}$/);
  assert.equal(gc.attrs.crossorigin, "anonymous");
  assert.equal(gc.attrs["data-goatcounter"], "https://test.goatcounter.com/count");
  p.button("consent-decline").listeners.click();
  assert.equal(p.google().length, 0, "decline: still no gtag");
  assert.equal(p.store.get("darkside-analytics-consent"), "denied");
  assert.equal(p.banner().hidden, true);
  p.link.listeners.click({ preventDefault() {} });
  assert.equal(p.banner().hidden, false, "Cookie settings reopens the banner");
  p.button("consent-accept").listeners.click();
  assert.equal(p.google().length, 1, "accept: gtag injected once");
  assert.equal(p.google()[0].src, `${GTM}/gtag/js?id=G-TEST`);
  const config = JSON.parse(JSON.stringify(Array.from(p.window.dataLayer.find((a) => a[0] === "config"))));
  assert.deepEqual(config, ["config", "G-TEST", { allow_google_signals: false, allow_ad_personalization_signals: false }]);
  assert.equal(fakePage("denied").google().length, 0, "a stored decline never loads gtag");
  assert.equal(fakePage("denied").banner(), undefined, "and shows no banner");
  assert.equal(fakePage("granted").google().length, 1, "a stored accept loads gtag without the banner");
  assert.equal(fakePage(null, { throwingStorage: true }).google().length, 0, "blocked storage: no gtag, page still runs");
});

test("analytics: event() never throws, sends only known names, and nothing but the name", () => {
  const p = fakePage("granted");
  const gcCalls = [];
  p.window.goatcounter.count = (o) => gcCalls.push(o);
  p.window.darksideAnalytics.event("install_verified");
  p.window.darksideAnalytics.event("not_an_event");
  for (const n of ["toString", "constructor", "__proto__", "hasOwnProperty"]) p.window.darksideAnalytics.event(n);
  assert.deepEqual(JSON.parse(JSON.stringify(gcCalls)), [{ path: "install_verified", title: "install_verified", event: true }]);
  assert.deepEqual(Array.from(p.window.dataLayer.at(-1)), ["event", "install_verified"]);
  const q = fakePage(null);
  q.window.goatcounter.count = () => { throw new Error("network"); };
  q.window.gtag = () => { throw new Error("boom"); };
  assert.doesNotThrow(() => q.window.darksideAnalytics.event("update_verified"));
  assert.equal(q.window.dataLayer, undefined, "no consent: no GA event");
  // browser_no_serial is sent at page load, possibly before count.v4.js: it is retried once on window load.
  const r = fakePage(null);
  const loads = [];
  r.window.document.readyState = "loading";
  r.window.addEventListener = (t, fn) => loads.push([t, fn]);
  const late = [];
  r.window.darksideAnalytics.event("browser_no_serial");
  assert.equal(loads.length, 1, "queued for window load");
  r.window.goatcounter.count = (o) => late.push(o);
  loads[0][1]();
  assert.deepEqual(JSON.parse(JSON.stringify(late)), [{ path: "browser_no_serial", title: "browser_no_serial", event: true }]);
  // Once the page has loaded, or when the first send works, nothing is queued.
  const c = fakePage(null);
  c.window.document.readyState = "complete";
  const cl = [];
  c.window.addEventListener = (t, fn) => cl.push(t);
  c.window.darksideAnalytics.event("browser_no_serial");
  c.window.goatcounter.count = () => {};
  c.window.darksideAnalytics.event("browser_no_serial");
  c.window.document.readyState = "loading";
  c.window.darksideAnalytics.event("browser_no_serial");
  assert.equal(cl.length, 0, "no load listener after load or after a successful send");
  delete q.window.darksideAnalytics.event; // the call sites tolerate a missing module too
  assert.doesNotThrow(() => { try { q.window.darksideAnalytics?.event?.("update_verified"); } catch {} });
});

test("analytics: accept, decline, then accept again re-enables GA without a second gtag", () => {
  const p = fakePage(null);
  p.button("consent-accept").listeners.click();
  assert.equal(p.google().length, 1);
  p.link.listeners.click({ preventDefault() {} });
  p.button("consent-decline").listeners.click();
  assert.equal(p.window["ga-disable-G-TEST"], true, "decline after accept disables GA");
  p.link.listeners.click({ preventDefault() {} });
  p.button("consent-accept").listeners.click();
  assert.equal(p.window["ga-disable-G-TEST"], false, "re-accept clears the disable flag");
  assert.equal(p.google().length, 1, "gtag still injected only once");
});

test("static: analytics wiring on every page, call sites carry no device data, placeholders in one file", () => {
  for (const page of ["index.html", "guide.html", "install.html", "update.html", "404.html"]) {
    const html = readFileSync(join(web, page), "utf8");
    assert.match(html, /<script src="\/?js\/analytics-config\.js"( defer)?><\/script>\s*<script src="\/?js\/analytics\.js"( defer)?><\/script>/, `${page} loads analytics`);
    assert.match(html, /data-cookie-settings/, `${page}: Cookie settings link`);
    assert.match(html, /#privacy"/, `${page}: privacy link`);
    assert.match(html, /href="https:\/\/github\.com\/mrchristopherstewart\/darkside\/issues\/new\/choose">Feedback</, `${page}: Feedback link`);
    assert.doesNotMatch(html, /<script[^>]+src="[^"]*(googletagmanager|gtag|zgo\.at)/, `${page}: gtag/GoatCounter never a <script src> in HTML`);
    assert.doesNotMatch(html, /G-ZPG3L0KNWV/, `${page}: GA id lives only in analytics-config.js`);
  }
  const lines = [
    ...readFileSync(join(web, "js", "install", "app.js"), "utf8").split("\n"),
    ...readFileSync(join(web, "js", "updater.js"), "utf8").split("\n"),
  ].filter((l) => /darksideAnalytics/.test(l));
  assert.deepEqual(lines.map((l) => l.match(/event\(([^)]*)\)/)[1]),
    ['"install_verified"', "BLOCKED_EVENTS[gate.reason]", "BLOCKED_EVENTS[support.reason]", '"update_verified"']);
  // Every refusal reason maps to one fixed event name that analytics.js accepts, and nothing else does.
  // Read the refusal reasons from support.js itself, so a new reason without an event fails here.
  const reasons = [...new Set([...readFileSync(join(web, "js", "install", "support.js"), "utf8")
    .matchAll(/reason: "([a-z-]+)"/g)].map((m) => m[1]))].filter((r) => r !== "ok");
  assert.deepEqual(Object.keys(BLOCKED_EVENTS).sort(), reasons.sort());
  const p = fakePage("granted");
  const sent = [];
  p.window.goatcounter.count = (o) => sent.push(o.path);
  for (const n of Object.values(BLOCKED_EVENTS)) p.window.darksideAnalytics.event(n);
  p.window.darksideAnalytics.event(undefined); // BLOCKED_EVENTS["ok"] on an allowed browser
  p.window.darksideAnalytics.event({ toString: () => "browser_mobile" });
  assert.deepEqual(sent, Object.values(BLOCKED_EVENTS));
  for (const l of lines) {
    assert.match(l, /try \{ window\.darksideAnalytics\?\.event\(("(install|update)_verified"|BLOCKED_EVENTS\[(gate|support)\.reason\])\); \} catch \{\}/);
    assert.doesNotMatch(l.slice(l.indexOf("try {")), /mac|\bd\.|version|sha|md5|name|log|file/i, "no device data in an analytics call");
  }
  const js = readFileSync(join(web, "js", "analytics.js"), "utf8");
  assert.doesNotMatch(js, /PLACEHOLDER/, "placeholders only in analytics-config.js");
  assert.match(readFileSync(join(web, "index.html"), "utf8"), /id="privacy"[\s\S]*Nothing about your puck is ever sent/);
});
