# DARKSIDE

Community firmware for the round Life Puck life counter (ESP32-C3, 4 MB flash) used at the Star Wars: Unlimited table.
DARKSIDE replaces the puck's built-in software with a rebuilt one: a bigger, clearer counter, undo and history, a round
timer with an alert, a coin flip, your own pictures as backgrounds, and updates you install yourself.

**Website and installer: <https://darkside.mrchrisstewart.com/>**

> **Release candidate (v1.0.0-rc2).** The browser installer, the restore and the browser updater have been tested on
> a real puck in Chrome on Windows 11. Edge, and the recovery steps after an interrupted write, are not yet tested on a
> puck. Keep your backup file. See [RELEASE-NOTES-v1.0.0-rc2.md](RELEASE-NOTES-v1.0.0-rc2.md).

## What it does

- Tap top or bottom for +1 / -1, swipe for +5 / -5, long-press for the corner menu (the original's gestures).
- The life number as large as the round screen allows, with a 6 / 9 underline and digits that stay readable on any colour.
- 1P and 2P, undo (last change or burst of quick taps), and history of the last 250 changes.
- Round timer from 1 min to 99:59:59 with a flashing rim alert at zero.
- Coin flip: HEADS / TAILS, or which player goes first.
- Up to 18 of your own background pictures, uploaded from your phone over the puck's own Wi-Fi, plus ten built-in colours.
- Standby and true power-off, auto-off (5 to 30 min), auto-dim, brightness 5 to 100 %, battery bar or percent.
- Update mode: update DARKSIDE from a computer, with no soldering or special hardware.

Full list and a comparison with the original firmware: [docs/features.md](docs/features.md). How to use it:
[docs/user-guide.md](docs/user-guide.md).

## Install

You need the puck, a USB-C cable that carries data, and a computer running **Chrome or Edge on Windows, Linux or
ChromeOS**. Mac is not supported by the installer for now (Chromium on macOS has been reported to corrupt data read
from the puck). Phones and tablets cannot install.

1. Open <https://darkside.mrchrisstewart.com/install.html>.
2. Plug the puck in, choose it when the browser asks, and press the puck's button when the page tells you to.
3. The installer reads the puck's whole flash and saves it as a backup (a `.bin` and its `.json`), checks the saved
   file, and only then writes DARKSIDE. Keep the backup.

The installer writes the DARKSIDE partition table at 0x8000, blank settings (unless the puck already has DARKSIDE's
layout) and the app at 0x30000. It never writes the bootloader, never changes eFuses and never turns off download mode.

To update a puck that already runs DARKSIDE, use the [browser updater](https://darkside.mrchrisstewart.com/update.html)
and the puck's Settings > System > Update mode (see the user guide).

## Restore the original firmware

Open the installer, choose **Restore**, pick the backup you saved at install time (the `.bin` and its `.json`) and
follow the prompts. The installer checks that the backup belongs to the connected puck (MAC and SHA-256), takes a fresh
backup of the current state first, then writes your saved backup back from 0x8000 and hands power control back to the
original firmware. The puck then switches itself off; one short press brings the original software up. Keep your
backup file safe.

## Website analytics

The website counts visits with [GoatCounter](https://www.goatcounter.com/) on every page (no cookies, no
personal data). [Google Analytics 4](https://marketingplatform.google.com/about/analytics/) runs only after a
visitor clicks **Accept** in the cookie banner, with Google signals and ad personalisation off and its automatic
outbound-link, download, form and site-search tracking off. The installer and updater send one event each,
with only its name: `install_verified` or `update_verified` when an install or update finishes, or why the
browser can't run them (`browser_no_serial`, `browser_mobile`, `browser_mac_chromium` or `browser_untested`).
Nothing about the puck (no MAC address, file names, versions or log text) is ever sent.

- Hosts: `gc.zgo.at` (GoatCounter script, version-pinned with SRI), `darkside.goatcounter.com` (counts),
  `www.googletagmanager.com` (gtag.js, after Accept), `*.google-analytics.com` and `*.analytics.google.com`
  (GA collection, after Accept). install.html and update.html list exactly these in their Content-Security-Policy.
- **Forks:** `site/js/analytics-config.js` holds this site's IDs. Change them to your own, or set them to `""` to
  switch analytics off, and change the GoatCounter host in the CSP of `site/install.html` and `site/update.html`.

## Build from source

The firmware is an ESP-IDF project in [`firmware/`](firmware/). It needs **ESP-IDF v5.4.4** with its tools installed;
the component manager fetches the pinned components listed in `firmware/dependencies.lock` on the first build.

```sh
cd firmware
# Release build (what the website ships): sdkconfig.release on top of sdkconfig.defaults (target esp32c3)
idf.py -B build-release -D SDKCONFIG=build-release/sdkconfig \
       -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.release" build
```

The app image is `build-release/lifepuck.bin` (the website serves it as `site/firmware/darkside.bin`). A plain
`idf.py build` gives a development build (`build/`) for bench work only: it shows a "DEV BUILD" marker, keeps a
power hold at boot, soft-offs on the button and has a serial debug channel. Do not put a development build on a puck
you use. Version: `firmware/version.txt`.

On Windows, keep the project in a short path: the bootloader sub-build in `build-release` can pass the 260-character
path limit.

The phone upload page, `firmware/main/web/upload.html`, is embedded in the image as it is on disk, and the published
image was built with it in CRLF line endings. `.gitattributes` checks that file out with CRLF on every platform, so a
build from a fresh clone embeds the same page.

### Tests

- Website and installer (Node.js 18 or later): from `site/`, run
  `node --test tests/install.test.mjs tests/guard.test.mjs`.
- Firmware host unit tests: `firmware/test/host/run.ps1` (Windows PowerShell with Cygwin gcc at `C:\cygwin64`).
- The UI simulator, `firmware/test/sim/run_sim.ps1`, builds and runs here too, but its screenshot checks call helper
  scripts (`tools/scripts/*.py`) that are not part of this repository yet.

## Repository layout

| Path | What |
|---|---|
| `firmware/` | Firmware source (ESP-IDF 5.4.4, LVGL 8.4), with its own `NOTICE` for the firmware image |
| `site/` | The website, browser installer (`install.html`) and updater (`update.html`), deployed to GitHub Pages |
| `site/firmware/` | The released app image and `manifest.json` (version, size, SHA-256) that the installer and updater check |
| `site/tests/` | Installer tests (not deployed) |
| `docs/` | Feature list, user guide, disclaimer |
| `.github/workflows/pages.yml` | Deploys `site/` (without `tests/` and developer notes) to GitHub Pages |

## Credits

- The browser installer is adapted in part from [OpenPuck](https://github.com/wavemoran/openpuck) by David Moran and
  contributors (Apache-2.0); see `site/js/install/README.md` for what was taken and changed.
- [esptool-js](https://github.com/espressif/esptool-js) by Espressif (Apache-2.0), vendored unmodified.
- [ESP-IDF](https://github.com/espressif/esp-idf) and its components by Espressif; [LVGL](https://lvgl.io) by LVGL Kft.
- Fonts: Rajdhani (Indian Type Foundry), Source Sans 3 (Adobe) and LVGL's built-in Montserrat in the firmware;
  Chakra Petch, JetBrains Mono and Michroma on the website; all under the SIL Open Font License 1.1.

Full third-party notices: [NOTICE](NOTICE), [firmware/NOTICE](firmware/NOTICE) and [site/NOTICE.txt](site/NOTICE.txt).

## Licence and disclaimer

Apache License 2.0 ([LICENSE](LICENSE)), except the firmware's font bitmaps (SIL Open Font License 1.1, licence files
beside them). The licence does not grant permission to use the DARKSIDE name or emblem, except as its section 6 allows.

DARKSIDE is an unofficial community project, not affiliated with or endorsed by Lucasfilm Ltd., Disney, Fantasy Flight
Games, Asmodee, or the puck's manufacturer. It is provided as is, with no warranty; installing it replaces the software
on your puck and may void any warranty. See [docs/DISCLAIMER.md](docs/DISCLAIMER.md).
