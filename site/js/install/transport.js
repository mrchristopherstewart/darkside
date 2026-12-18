// Adapted from OpenPuck installer/js/transport.js (https://github.com/wavemoran/openpuck).
// OpenPuck: Copyright 2026 David Moran and contributors. Licensed under the Apache License,
// Version 2.0 (see js/install/README.md, THIRD_PARTY). Modified by the DARKSIDE contributors.
//
// esptool-js 0.7.1 Transport with a linear-time SLIP reader (upstream copies the packet once per
// byte, which makes a 4 MB backup crawl) and a count of recoverable serial errors.
import { Transport } from "../vendor/esptool-js/bundle.js";

export const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

/**
 * Reject if a promise takes longer than ms.
 * @template T
 * @param {Promise<T>} promise
 * @param {number} ms
 * @param {string} [label]
 * @returns {Promise<T>}
 */
export function withTimeout(promise, ms, label = "operation") {
  let timer;
  const timeout = new Promise((_, reject) => {
    timer = setTimeout(() => reject(new Error(`${label} timed out after ${ms} ms`)), ms);
  });
  return Promise.race([Promise.resolve(promise), timeout]).finally(() => clearTimeout(timer));
}

const NON_FATAL = ["BufferOverrunError", "FramingError", "BreakError", "ParityError"];

export class FastTransport extends Transport {
  constructor(device, tracing = false, enableSlipReader = true) {
    super(device, tracing, enableSlipReader);
    /** Recoverable serial errors seen (break, framing, overrun, parity). */
    this.serialErrors = 0;
  }

  /** Upstream logs every trace line to the console; only do so when tracing is on. */
  trace(message) {
    if (this.tracing) super.trace(message);
  }

  /** Read loop: one reader per readable stream; a new one only after a recoverable error. */
  async readLoop() {
    while (this.device.readable) {
      this.reader = this.device.readable.getReader();
      let again = false;
      try {
        for (;;) {
          const { value, done } = await this.reader.read();
          if (done) break;
          if (value && value.length) {
            this.buffer = this.buffer.length === 0 ? Uint8Array.from(value) : this.appendArray(this.buffer, value);
          }
        }
      } catch (error) {
        this.serialErrors++;
        again = error instanceof Error && NON_FATAL.includes(error.name);
        if (!again && typeof DOMException !== "undefined" && error instanceof DOMException) {
          this.onDeviceLostCallback?.();
        }
      } finally {
        try { this.reader.releaseLock(); } catch (_) { /* already released */ }
      }
      if (!again) break;
    }
  }

  /**
   * Read one SLIP frame in linear time.
   * @param {number} timeout milliseconds to wait for more data
   * @returns {Promise<Uint8Array>} the frame without delimiters
   */
  async read(timeout) {
    let packet = null;
    let plen = 0;
    let escaping = false;
    const push = (b) => {
      if (plen === packet.length) {
        const bigger = new Uint8Array(packet.length * 2);
        bigger.set(packet);
        packet = bigger;
      }
      packet[plen++] = b;
    };

    for (;;) {
      const start = Date.now();
      let bytes = new Uint8Array(0);
      while (Date.now() - start < timeout) {
        if (this.buffer.length > 0) {
          bytes = this.buffer;
          this.buffer = new Uint8Array(0);
          break;
        }
        await sleep(1);
      }
      if (bytes.length === 0) {
        throw new Error(packet === null
          ? "Serial data stream stopped: Possible serial noise or corruption."
          : "No serial data received.");
      }
      for (let i = 0; i < bytes.length; i++) {
        const byte = bytes[i];
        if (packet === null) {
          if (byte !== this.SLIP_END) {
            throw new Error(`Invalid head of packet (0x${byte.toString(16)}): Possible serial noise or corruption.`);
          }
          packet = new Uint8Array(256);
          plen = 0;
        } else if (escaping) {
          escaping = false;
          if (byte === this.SLIP_ESC_END) push(this.SLIP_END);
          else if (byte === this.SLIP_ESC_ESC) push(this.SLIP_ESC);
          else throw new Error(`Invalid SLIP escape (0xdb, 0x${byte.toString(16)})`);
        } else if (byte === this.SLIP_ESC) {
          escaping = true;
        } else if (byte === this.SLIP_END) {
          if (i + 1 < bytes.length) {
            const rest = bytes.subarray(i + 1);
            this.buffer = this.buffer.length === 0 ? rest : this.appendArray(rest, this.buffer);
          }
          return packet.slice(0, plen);
        } else {
          push(byte);
        }
      }
    }
  }
}
