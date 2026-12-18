// DARKSIDE installer write guards.
// Once identify() has locked the loader, every flash write and every register write the installer
// makes goes through this file, and the loader refuses every serial command except READ_REG,
// READ_FLASH and SPI_FLASH_MD5 (see lockLoader). The one exception comes before the lock:
// esptool-js's own main() at connect time (device.js openLoader) uploads its stub into RAM and reads
// the flash ID with SPI1 controller register writes. It sends no flash write or erase command.
// js/guard.js (the updater's guard) still checks every app write; this file adds the install and
// restore ranges, which never go below 0x8000.
import { guardWrite, FACTORY_START, FACTORY_LENGTH } from "../guard.js";
import {
  FLASH_SIZE, GPIO_ENABLE_W1TS, GPIO_FUNC7_OUT_SEL, GPIO_OUT_W1TS, IO_MUX_GPIO7, LATCH_BIT, MCU_SEL_GPIO,
  MCU_SEL_MASK, OUT_SEL_SIMPLE_GPIO, PAD_HOLD_REG, RTC_SWD_AUTO_FEED_EN, RTC_SWD_CONF, RTC_SWD_WKEY,
  RTC_SWD_WPROTECT, RTC_WDT_CONFIG0, RTC_WDT_WKEY, RTC_WDT_WPROTECT, SPI1_START,
} from "./constants.js";

export { FACTORY_START, FACTORY_LENGTH };
/** Nothing is ever written below this address: the bootloader lives there. */
export const MIN_WRITE_OFFSET = 0x8000;
export const PARTITION_TABLE_OFFSET = 0x8000;
export const PARTITION_TABLE_SECTOR = 0x1000;
export const NVS_OFFSET = 0x9000;
export const NVS_SIZE = 0x20000;
const SECTOR = 0x1000;

/**
 * Check one flash write. Throws RangeError unless it is allowed.
 * @param {"table"|"nvs"|"app"|"restore"} kind what the write is for
 * @param {number} offset
 * @param {number} length
 * @returns {true}
 */
export function guardFlashWrite(kind, offset, length) {
  if (!Number.isInteger(offset) || !Number.isInteger(length) || offset < 0 || length <= 0) {
    throw new RangeError("Offset and length must be integers, and the length must be positive.");
  }
  if (offset < MIN_WRITE_OFFSET) {
    throw new RangeError("Refusing to write below 0x8000 (the bootloader is never touched).");
  }
  if (offset % SECTOR !== 0) {
    throw new RangeError("Offset must be 4 KB aligned.");
  }
  if (offset + length > FLASH_SIZE) {
    throw new RangeError("Write runs past the end of the 4 MB flash.");
  }
  switch (kind) {
    case "table":
      if (offset !== PARTITION_TABLE_OFFSET || length > PARTITION_TABLE_SECTOR) {
        throw new RangeError("The partition table write must be one sector at 0x8000.");
      }
      return true;
    case "nvs":
      if (offset !== NVS_OFFSET || length !== NVS_SIZE) {
        throw new RangeError("The settings (NVS) write must cover exactly 0x9000-0x28FFF.");
      }
      return true;
    case "app":
      return guardWrite(offset, length); // js/guard.js: factory partition only
    case "restore":
      if (offset !== MIN_WRITE_OFFSET || length !== FLASH_SIZE - MIN_WRITE_OFFSET) {
        throw new RangeError("A restore write must cover exactly 0x8000-0x3FFFFF.");
      }
      return true;
    default:
      throw new RangeError(`Unknown write kind ${JSON.stringify(kind)}.`);
  }
}

const FULL = 0xffffffff;
const any = () => true;
const exactly = (want) => (v) => v === want;
/**
 * Every register write the installer may make: address, mask, and which values are allowed.
 * Latch (RUNLIST-BH BH3), hold clear (RUNLIST-BX), and Python esptool's disable_watchdogs()
 * (esptool/targets/esp32c3.py:228-244). Nothing else.
 */
export const REGISTER_WRITES = Object.freeze([
  { addr: IO_MUX_GPIO7, mask: MCU_SEL_MASK, value: exactly(MCU_SEL_GPIO), why: "latch: GPIO7 as GPIO" },
  { addr: GPIO_FUNC7_OUT_SEL, mask: FULL, value: exactly(OUT_SEL_SIMPLE_GPIO), why: "latch: simple output" },
  { addr: GPIO_OUT_W1TS, mask: FULL, value: exactly(LATCH_BIT), why: "latch: drive high" },
  { addr: GPIO_ENABLE_W1TS, mask: FULL, value: exactly(LATCH_BIT), why: "latch: enable output" },
  { addr: PAD_HOLD_REG, mask: LATCH_BIT, value: (v) => v === LATCH_BIT || v === 0, why: "pad hold on/off" },
  { addr: RTC_WDT_WPROTECT, mask: FULL, value: (v) => v === RTC_WDT_WKEY || v === 0, why: "RTC WDT unlock/lock" },
  { addr: RTC_WDT_CONFIG0, mask: FULL, value: exactly(0), why: "RTC WDT off" },
  { addr: RTC_SWD_WPROTECT, mask: FULL, value: (v) => v === RTC_SWD_WKEY || v === 0, why: "SWD unlock/lock" },
  { addr: RTC_SWD_CONF, mask: FULL, value: (v) => (v & RTC_SWD_AUTO_FEED_EN) !== 0, why: "SWD auto-feed on" },
]);
export const WRITABLE_REGISTERS = Object.freeze([...new Set(REGISTER_WRITES.map((r) => r.addr))]);
const EFUSE_START = 0x60008800;
const EFUSE_END = 0x60008c00;

/**
 * Check one register write. eFuses are refused by name; anything not in REGISTER_WRITES (address,
 * mask and value together) is refused too.
 * @param {number} addr
 * @param {number} value
 * @param {number} [mask]
 * @returns {true}
 */
export function guardRegWrite(addr, value, mask = FULL) {
  if (!Number.isInteger(addr) || !Number.isInteger(value) || !Number.isInteger(mask)) {
    throw new RangeError("Register address, value and mask must be integers.");
  }
  const a = addr >>> 0;
  if (a >= EFUSE_START && a < EFUSE_END) throw new RangeError("Refusing to touch eFuses.");
  const v = value >>> 0;
  const m = mask >>> 0;
  if (!REGISTER_WRITES.some((r) => r.addr === a && r.mask === m && r.value(v))) {
    throw new RangeError(`Register write 0x${a.toString(16)} = 0x${v.toString(16)} (mask 0x${m.toString(16)}) is not on the installer's write list.`);
  }
  return true;
}

// ---- Loader lock ----
// esptool-js opcodes (esploader.js 0.7.1).
export const OP = Object.freeze({
  WRITE_REG: 0x09, READ_REG: 0x0a, FLASH_DEFL_BEGIN: 0x10, FLASH_DEFL_DATA: 0x11, FLASH_DEFL_END: 0x12,
  SPI_FLASH_MD5: 0x13, READ_FLASH: 0xd2,
});
/**
 * The only commands a locked loader sends. READ_REG: every register read (latch read-back, button,
 * touch, watchdog read-back, liveness). READ_FLASH: the backup read (flashio.js readFlashVerified; its
 * per-packet acks go straight to transport.write and are not commands). SPI_FLASH_MD5: the second
 * check of every backup chunk and of every write.
 */
export const LOCKED_ALLOWED_OPS = Object.freeze([OP.READ_REG, OP.READ_FLASH, OP.SPI_FLASH_MD5]);
/** Methods that write flash, RAM or registers; each becomes a throwing stub when locked. */
export const LOCKED = Object.freeze([
  "writeFlash", "eraseFlash", "eraseRegion", "writeReg", "flashBegin", "flashDeflBegin", "flashBlock", "flashDeflBlock",
  "flashFinish", "flashDeflFinish", "memBegin", "memBlock", "memFinish", "runSpiflashCommand",
]);

const locks = new WeakMap();
const u32 = (d, i) => (d[i] | (d[i + 1] << 8) | (d[i + 2] << 16) | (d[i + 3] << 24)) >>> 0;
const hx = (n) => `0x${(n >>> 0).toString(16)}`;

// Called for every command a locked loader sends, whichever method sends it.
function checkOp(state, op, data) {
  if (!state.ops.has(op)) throw new Error(`Blocked: command ${op == null ? "(none)" : hx(op)} is not allowed on a locked loader.`);
  const d = data instanceof Uint8Array ? data : new Uint8Array(0);
  if (op === OP.WRITE_REG) {
    // Each register write in the packet is 16 bytes: address, value, mask, delay.
    if (d.length === 0 || d.length % 16 !== 0 || !state.regCheck) throw new Error("Blocked: unexpected register write.");
    for (let i = 0; i < d.length; i += 16) state.regCheck(u32(d, i), u32(d, i + 4), u32(d, i + 8));
  }
  if (op === OP.FLASH_DEFL_BEGIN) {
    // Stub packet: uncompressed size, blocks, block size, offset. The range on the wire is re-checked.
    if (d.length < 16 || !state.flashCheck) throw new Error("Blocked: unexpected flash write.");
    state.flashCheck(u32(d, 12), u32(d, 0));
  }
}

/**
 * Lock an esptool-js loader. After this, every method in LOCKED throws, and command/checkCommand
 * refuse every opcode outside LOCKED_ALLOWED_OPS. Only the guarded calls below lift the lock, and
 * only for the methods and opcodes their one call needs.
 * @param {object} loader
 */
export function lockLoader(loader) {
  if (locks.has(loader)) return;
  const state = { saved: {}, ops: new Set(LOCKED_ALLOWED_OPS), regCheck: null, flashCheck: null, busy: false, checked: new WeakMap() };
  for (const name of LOCKED) {
    if (typeof loader[name] !== "function") continue;
    state.saved[name] = loader[name].bind(loader);
    loader[name] = () => {
      throw new Error(`Blocked: ${name} must go through the installer's guard.`);
    };
  }
  const command = loader.command.bind(loader);
  const checkCommand = loader.checkCommand.bind(loader);
  // esptool-js checkCommand sends its packet through command: each packet is checked once, there, so a
  // check that follows a sequence (the flash-ID read) sees each write once. The mark is for that packet
  // with that opcode only, is used at most once, and is removed when checkCommand ends however it ends.
  const isPacket = (data) => data !== null && typeof data === "object";
  loader.command = async (op, data, ...rest) => {
    if (isPacket(data) && state.checked.get(data) === op) state.checked.delete(data);
    else checkOp(state, op, data);
    return command(op, data, ...rest);
  };
  loader.checkCommand = async (desc, op, data, ...rest) => {
    checkOp(state, op, data);
    if (isPacket(data)) state.checked.set(data, op);
    try {
      return await checkCommand(desc, op, data, ...rest);
    } finally {
      if (isPacket(data)) state.checked.delete(data);
    }
  };
  locks.set(loader, state);
}

/** @returns {boolean} whether lockLoader has run on this loader */
export function isLocked(loader) {
  return locks.has(loader);
}

// Lift the lock for one call: only `methods` are real again, only `ops` are added, and every
// register write or flash-write start is checked by regCheck / flashCheck. Restored afterwards.
async function withGrant(loader, { methods, ops, regCheck = null, flashCheck = null }, fn) {
  const state = locks.get(loader);
  if (!state) throw new Error("The loader must be locked before writing.");
  if (state.busy) throw new Error("Another guarded write is still running.");
  state.busy = true;
  const stubs = {};
  const added = ops.filter((op) => !state.ops.has(op));
  try {
    for (const name of methods) {
      if (!state.saved[name]) throw new Error(`The loader has no ${name}.`);
      stubs[name] = loader[name];
      loader[name] = state.saved[name];
    }
    for (const op of added) state.ops.add(op);
    state.regCheck = regCheck;
    state.flashCheck = flashCheck;
    return await fn(state.saved);
  } finally {
    Object.assign(loader, stubs);
    for (const op of added) state.ops.delete(op);
    state.regCheck = null;
    state.flashCheck = null;
    state.busy = false;
  }
}

/**
 * The only path to the loader's writeReg. The write must be on REGISTER_WRITES, and the packet that
 * goes out must carry exactly this address, value and mask.
 * @param {object} loader locked loader
 * @param {number} addr
 * @param {number} value
 * @param {number} [mask]
 */
export async function guardedRegWrite(loader, addr, value, mask = FULL) {
  guardRegWrite(addr, value, mask);
  const want = [addr >>> 0, value >>> 0, mask >>> 0];
  const regCheck = (a, v, m) => {
    if (a !== want[0] || v !== want[1] || m !== want[2]) throw new Error(`Blocked: register write ${hx(a)} differs from the guarded one.`);
  };
  await withGrant(loader, { methods: ["writeReg"], ops: [OP.WRITE_REG], regCheck }, (real) => real.writeReg(want[0], want[1], want[2]));
}

// What esptool-js 0.7.1 runSpiflashCommand(0x9f, [], 24) (readFlashId) writes on an ESP32-C3, in
// order (bundle.js; ESP32C3ROM: SPI_REG_BASE 0x60002000, SPI_USR_OFFS 0x18, SPI_USR2_OFFS 0x20,
// SPI_MISO_DLEN_OFFS 0x28, SPI_W0_OFFS 0x58), each with the full mask:
//   MISO_DLEN = 24 - 1; USR = 1<<31 | 1<<28 (command phase, MISO phase); USR2 = 7<<28 | 0x9f (8-bit
//   command RDID); W0 = 0; SPI_CMD = SPI_USR (1<<18, starts it); then USR and USR2 put back as read.
const SPI1_CMD = SPI1_START;
const SPI1_USR = SPI1_START + 0x18;
const SPI1_USR2 = SPI1_START + 0x20;
const SPI1_MISO_DLEN = SPI1_START + 0x28;
const SPI1_W0 = SPI1_START + 0x58;
const SPI_CMD_USR = 1 << 18;
const FLASH_ID_WRITES = Object.freeze([
  [SPI1_MISO_DLEN, 24 - 1], [SPI1_USR, 0x90000000], [SPI1_USR2, 0x7000009f], [SPI1_W0, 0], [SPI1_CMD, SPI_CMD_USR],
]);

/**
 * Read the JEDEC flash ID on a locked loader. esptool-js does it with SPI1 register writes, so for
 * this one call writeReg may send exactly esptool's writes (FLASH_ID_WRITES, then USR and USR2 put
 * back), each address and value exactly, each once and in that order. Anything else is refused, so
 * no other caller can set up and start a different SPI command (an erase, for example) meanwhile.
 * @param {object} loader locked loader
 * @returns {Promise<number>}
 */
export async function guardedFlashIdRead(loader) {
  // esptool-js reads USR and USR2 before the command and writes them back after it; read them too.
  const usr = (await loader.readReg(SPI1_USR)) >>> 0;
  const usr2 = (await loader.readReg(SPI1_USR2)) >>> 0;
  const expected = [...FLASH_ID_WRITES, [SPI1_USR, usr], [SPI1_USR2, usr2]];
  let next = 0;
  const regCheck = (a, v, m) => {
    const want = expected[next];
    if (!want || m !== FULL || a !== want[0] || v !== want[1]) {
      throw new Error(`Blocked: flash-ID read tried to write ${hx(a)} = ${hx(v)} (mask ${hx(m)}), which is not esptool's next flash-ID write.`);
    }
    next++;
  };
  return withGrant(loader, { methods: ["runSpiflashCommand", "writeReg"], ops: [OP.WRITE_REG], regCheck },
    () => loader.readFlashId());
}

/**
 * The only path to the loader's writeFlash. The caller must already have checked the backup.
 * @param {object} loader locked loader
 * @param {"table"|"nvs"|"app"|"restore"} kind
 * @param {number} address
 * @param {Uint8Array} data
 * @param {(written: number, total: number) => void} [onProgress]
 */
export async function guardedFlashWrite(loader, kind, address, data, onProgress) {
  guardFlashWrite(kind, address, data.length);
  // esptool-js pads the data to 4 bytes; the FLASH_DEFL_BEGIN that goes out is checked again here.
  const flashCheck = (offset, size) => {
    if (offset !== address || size < data.length || size > data.length + 3) {
      throw new Error(`Blocked: flash write ${hx(offset)}+${hx(size)} differs from the guarded one.`);
    }
    guardFlashWrite(kind, offset, size);
  };
  await withGrant(loader, {
    methods: ["writeFlash", "flashDeflBegin", "flashDeflBlock", "flashDeflFinish"],
    ops: [OP.FLASH_DEFL_BEGIN, OP.FLASH_DEFL_DATA, OP.FLASH_DEFL_END],
    flashCheck,
  }, (real) => real.writeFlash({
    fileArray: [{ data, address }],
    flashMode: "keep",
    flashFreq: "keep",
    flashSize: "keep",
    eraseAll: false,
    compress: true,
    reportProgress: (_index, written, total) => onProgress?.(written, total),
  }));
}
