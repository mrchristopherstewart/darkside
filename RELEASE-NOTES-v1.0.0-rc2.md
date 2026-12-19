# DARKSIDE v1.0.0-rc2 (release candidate 2)

The first public pre-release of DARKSIDE, community firmware for the round Life Puck life counter (ESP32-C3, 4 MB
flash) used at the Star Wars: Unlimited table.

**Install, update and restore in your browser:** <https://darkside.mrchrisstewart.com/>

## Changes since rc1

- **No static at power-on.** The screen panel now stays off until the first frame (the boot splash on a cold
  boot) has been drawn, so the brief burst of panel static before the splash is gone.
- Version `1.0.0-rc2`.

## Status: release candidate

The browser and website notes below describe the live site, which can be newer than this tag (see CHANGELOG.md).

- The firmware has been tested on the bench and in a simulator.
- **Tested on a real puck, in Chrome on Windows 11:** a first install from the original software (twice), a restore
  back to the original software, and an update through Update mode with settings and images kept. The backup the page
  made was byte-for-byte identical to an independent dump of the puck's original flash.
- **Not yet tested on a real puck:** Edge (it loads the pages without errors and uses the same Web Serial as Chrome),
  and the page's recovery steps after an interrupted write ("Screen still dark?"). The installer backs up your puck
  before it writes anything: keep that backup.
- After a restore the puck switches itself off; one short press of the button brings the original software up.
- The installer supports Chrome and Edge on Windows, Linux and ChromeOS. It refuses Mac for now (Chromium on macOS has
  been reported to corrupt data read from the puck) and refuses phones and tablets. The updater lets a Mac through,
  untested, because every write it makes is checked against an MD5 the chip computes. The updater also allows Firefox
  (tested on a real puck in Firefox 152 on Windows). The installer refuses Firefox and other non-Chromium browsers until its
  backup has been tested there (Firefox has had Web Serial since version 151).
- The installer fetches the firmware from the website, so download counts on this release page cover manual
  downloads only.

## Features

- **Familiar gestures.** Tap top or bottom for +1 / -1, swipe for +5 / -5, long-press for the corner menu.
- **Bigger numbers.** The life number as large as the round screen allows, with a 6 / 9 underline; the digits switch
  between white and dark so they stay readable on any colour.
- **1P and 2P**, each half with its own colour or image.
- **Undo and history.** Undo the last change or a burst of quick taps; history shows who, how much, totals and game
  clock (last 250 changes).
- **Round timer** from 1 min to 99:59:59, a pill on the counter and a flashing rim alert at zero.
- **Coin flip:** HEADS / TAILS, or which player goes first.
- **Your own backgrounds:** up to 18 pictures uploaded from your phone over the puck's own Wi-Fi (network
  `Darkside-` plus four characters, a fresh password each time, page at 192.168.4.1), plus ten built-in colours.
- **Safer menus:** Reset and 1P/2P ask for a 0.7 s hold when there is a game to lose.
- **Power you control:** short press for standby, long press for a true off, auto-off of 5 to 30 min, auto-dim.
- **Battery info:** bar or percent, a charging bolt, a one-time warning at 10 %.
- **Brightness** 5 to 100 % in 1 % steps.
- **Update mode:** update DARKSIDE from a computer through the browser updater, with no soldering or special hardware.
- **Version** shown on Settings > System: `1.0.0-rc2`.

See [docs/features.md](docs/features.md) for a comparison with the original firmware and
[docs/user-guide.md](docs/user-guide.md) for how to use it.

## What the installer writes

A full backup of the 4 MB flash is read, saved to your computer and re-checked from disk first. Then it writes only:
the DARKSIDE partition table at 0x8000, blank settings at 0x9000 (skipped when the puck already has DARKSIDE's layout
and you keep your settings) and the app at 0x30000. It never writes the bootloader (0x0 to 0x7FFF), never changes
eFuses and never turns off download mode. The updater writes only the app, inside the factory partition
(0x30000 to 0x1DFFFF).

## How to restore the original firmware

1. Open <https://darkside.mrchrisstewart.com/install.html> in Chrome or Edge on Windows, Linux or ChromeOS.
2. Choose **Restore** and pick the backup saved when you installed DARKSIDE: the `.bin` and its `.json`
   (`darkside-backup-<MAC>-<date>.bin` / `.json`).
3. Plug the puck in and follow the prompts. The installer checks that the backup belongs to this puck (MAC and
   SHA-256), saves a fresh backup of the current state, writes your saved backup back from 0x8000 to the end of the
   flash and hands power control back to the original firmware.

Restoring returns the settings stored in that backup, not your latest ones. You can install DARKSIDE again afterwards.
Restore has been tested on a real puck in Chrome; afterwards the puck switches itself off and one short press brings
the original software up. Keep your backup files safe.

## Release files

| File | Size | SHA-256 |
|---|---|---|
| `site/firmware/darkside.bin` (app image, written at 0x30000) | 1,451,744 B | `2761f871c326f756ca599b3857dae362458cfd2aae70eb58701869c77af8e7fb` |

`site/firmware/manifest.json` carries the same version, size and SHA-256; the installer and updater refuse the image
unless both match. Built with ESP-IDF v5.4.4 from the firmware source in this repository (`firmware/`), release
configuration (`sdkconfig.release`): no development marker and no debug serial channel.

## Known limits

- Browser install, restore and update are tested on one real puck in Chrome on Windows 11 only; Edge and the
  recovery steps after an interrupted write are not yet tested on a puck (see Status).
- Mac: the installer refuses Chrome and Edge on macOS. Mac support is in progress. Mac owners can sign up to help test
  (issue template "Mac tester sign-up").
- The firmware UI simulator's screenshot checks use helper scripts that are not in this repository yet.
