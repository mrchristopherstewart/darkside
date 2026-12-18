# Browser installer (install.html)

First install, backup and restore for DARKSIDE on a Life Puck (ESP32-C3, 4 MB), in the browser over Web Serial.

## Files

| File | Job |
|---|---|
| `constants.js` | Registers, offsets, the reset sequence, timings |
| `guard-install.js` | The write guards: flash ranges, the register-write allowlist (address, mask and value), and the loader lock. After `identify()` locks the loader, the only code that calls its write methods; the locked loader sends no command but READ_REG, READ_FLASH and SPI_FLASH_MD5 outside a guarded call. The one exception is before the lock: esptool-js's `main()` at connect time writes its stub into RAM and reads the flash ID with SPI1 register writes (no flash write or erase) |
| `device.js` | Connect into ROM, identify, switch the RTC watchdogs as Python esptool does, latch power, wait for the release, the two exits, and reaching a puck left in its loader again (`recoverFromRom`) |
| `flashio.js` | Verified chunked backup read; verified, guarded, backup-gated writes |
| `backup.js` | Backup manifest, half-written-puck checks (partition-table MD5, app image), restore checks, install and restore plans |
| `partitions.js` | The DARKSIDE partition table, built byte for byte (tested against the firmware build) |
| `flow.js` | The install and restore sequences; all I/O is injected |
| `report.js` | Timestamped log, redaction, the "Send report" link |
| `support.js` | Browser gate. The installer refuses phones, browsers without Web Serial, and Chromium on macOS (its backup read could be silently wrong). `js/updater.js` uses the same gate but lets Chromium on macOS through with an untested-on-Mac note, because every update write is checked against an MD5 the chip computes |
| `transport.js` | esptool-js Transport with a linear SLIP reader |
| `md5.js` | MD5 and SHA-256 helpers |
| `app.js` | Page glue (DOM only) |

Tests: `node --test tests/install.test.mjs` (from the site root).

Before release: run `checkPartitionTable` and `assessImage` (`partitions.js`, `backup.js`) on the original-firmware dump (a full read-back of an original puck, kept by the maintainer). Both must report it as complete. In particular, check whether its partition table has the 0xEBEB MD5 row: a table without one is accepted for now unless it looks like DARKSIDE's. **Checked 2026-12-15 (read-only, with an equivalent Python check, not these JS functions):** the dump's SHA-256 matches; the table has phy_init 0x9000/0x1000, factory 0x10000/0x300000, nvs 0x310000/0xF0000; the MD5 row is present and correct; and the factory app (6 segments, 2,480,336 B) passes the segment walk, checksum and appended SHA-256. **Done 2026-12-18:** the page itself read an original puck in Chrome and reported its layout as `other`, state complete, with the same SHA-256 as the dump.

## THIRD_PARTY

### OpenPuck

Parts of this directory are adapted from OpenPuck, https://github.com/wavemoran/openpuck (commit `0b857245ec787b0b1e90d28e44fdaaa3375ce867`). OpenPuck's NOTICE file is shipped here unchanged as `OPENPUCK-NOTICE.txt`; it begins:

> OpenPuck
> Copyright 2026 David Moran and contributors
>
> OpenPuck is licensed under the Apache License, Version 2.0 (see LICENSE).

The licence text is in `OPENPUCK-LICENSE.txt`. Every adapted file names its OpenPuck source and says it was modified by the DARKSIDE contributors.

| DARKSIDE file | Adapted from (OpenPuck `installer/js/`) | What changed |
|---|---|---|
| `md5.js` | `md5.js`, `hash.js` | Added `md5Hex`; merged `sha256Hex` in |
| `support.js` | `support.js` | DARKSIDE wording; the macOS message explains the 0xFF read corruption |
| `transport.js` | `transport.js` (`RobustTransport`) | Rebased on esptool-js 0.7.1; no abort signal |
| `flashio.js` | `flashio.js` (`readFlashVerified`, `normalizeMd5Response`) | Each chunk is also checked with a separate FLASH_MD5 command; writes go through the DARKSIDE guard and the backup gate, and retry on an MD5 mismatch |
| `device.js` | `device.js` (`resetToApp`, `waitForButtonRelease`, `flashSizeFromId`, `safeDisconnect`) | DARKSIDE's latch sequence (RUNLIST-BH, run on a puck with Python esptool) checked on whole read-back values, debounced release plus a liveness check, a step-by-step DTR/RTS pulse for the exits per RUNLIST-BX, Python esptool's watchdog handling, recovery of a puck left in its loader, and the restore exit fails if the hold will not clear |
| `flow.js` | `flow.js` (structure: injected deps and ui, resumable steps, clean exit before any write) | Backup saved and re-hashed from disk before any write; restore checks MAC and SHA-256 and writes from 0x8000 only; DARKSIDE install plan |
| `app.js` | `ui.js` (`createCues`) | Reduced to tones and speech behind a checkbox |

Not taken from OpenPuck: its writes below 0x8000 (bootloader), its full-flash restore from 0x0, and its requirement for an exact partition-table match.

### esptool-js

`js/vendor/esptool-js/`: Apache-2.0, Espressif. Vendored unmodified. Provenance and hashes are in its README.md.
