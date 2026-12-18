# esptool-js 0.7.1 (vendored, unmodified)

Used by `install.html` (via `js/install/`) and `update.html` (via `js/updater.js`). Nothing is loaded from a CDN at run time.

| | |
|---|---|
| Package | `esptool-js@0.7.1` (npm), Apache-2.0, Copyright Espressif Systems (Shanghai) CO LTD |
| Fetched with | `npm pack esptool-js@0.7.1` (2026-12-14) |
| Tarball | `esptool-js-0.7.1.tgz`, 265,785 bytes |
| npm integrity | `sha512-vw1isT5ROHgpRmMG3y6B81dceeZ7O1WhF1x05qFbAlH8N0N/pOQqODzJLA+36lCbOXCw06iA4CWctyrQQ7VeSA==` (matches `npm view esptool-js@0.7.1 dist.integrity` and the local SHA-512 of the tarball) |
| npm shasum (SHA-1) | `493dccb5f33f35336e9217c38ed838611471e5a4` |
| Tarball SHA-256 | `2fec38259eaeb65aacfac87806625c2da6d2296da59c6dfaee7debba9f63f6b9` |
| `bundle.js` SHA-256 | `d6a4b0b7c9b747a7370cfa976164a962f56332d5faa7c3b45cdb95a2a8b1d456` (315,949 bytes; `package/bundle.js` from the tarball) |
| `LICENSE` SHA-256 | `1c25f29242785d63e9adb0be7fdc137551dfbbc0756b622fcd26d9cd7de3a4f3` |

`bundle.js` is self-contained: the flasher stubs and pako are inlined, so it makes no further imports or fetches.

Known limits of 0.7.1 that the installer works around (see `js/install/`):

- `readFlash` copies the whole buffer per packet and never checks the MD5. The installer reads in 64 KB chunks and checks each one (`js/install/flashio.js`).
- `Transport.read` grows the packet one byte at a time. The installer uses a linear SLIP reader (`js/install/transport.js`).
- `HardReset` / `after("hard_reset")` never raises RTS. The installer does not use esptool-js's reset classes: `pulseReset` (`js/install/device.js`) calls `Transport.setDTR` / `setRTS` itself (DTR low, RTS high, wait 200 ms, RTS low), each with a time limit, and records which step failed and the original error text.

To check the file: `sha256sum bundle.js`, or re-run `npm pack esptool-js@0.7.1` and compare.
