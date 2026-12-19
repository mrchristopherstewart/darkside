# Changelog

All notable changes to DARKSIDE are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow
[Semantic Versioning](https://semver.org/).

The firmware version and the website are tracked together: website-only changes are listed under
**Unreleased** until the next firmware release.

## [Unreleased]

### Added
- Website analytics: GoatCounter (no cookies) on every page, and Google Analytics only after Accept in the cookie
  banner. The installer and updater send only fixed event names: `install_verified` and `update_verified`, and
  why a browser was refused (`browser_no_serial`, `browser_mobile`, `browser_mac_chromium`, `browser_untested`).
  Never anything about the puck.
- Search basics: page titles, descriptions, share cards and structured data, and a clearer home page.
- Issue templates (bug report, feature idea, Mac tester sign-up), GitHub Discussions and a Feedback link in the
  site footer.

### Changed
- The installer refuses Firefox and other non-Chromium browsers until its backup has been tested there. Firefox
  has had Web Serial since version 151.
- The updater allows Firefox: an update was run on a real puck in Firefox 152 on Windows. Other browser engines
  stay refused.
- The Mac FAQ now invites Mac owners to help test. Chrome and Edge on macOS stay blocked in the installer.
- Site: one menu on every main page, a banded home page, and a comparison table built from the stock firmware notes.
- Site: feature images are real DARKSIDE screens from the firmware's own simulator, including a two-colour 2P view
  and a single player over a picture.
- Site: the user guide lays each screen beside the text it explains, and adds a Base HP section.

## [1.0.0-rc2] - 2026-12-18

First public pre-release.

### Added
- Firmware for the MetalFab Life Puck (ESP32-C3, 4 MB): undo and history, hold-to-confirm, coin flip, match timer,
  your own backgrounds over Wi-Fi, 1P/2P, standby and true power-off, battery display, brightness, Update mode.
- Browser installer with a full, checked backup before anything is written, and restore.
- Browser updater that rewrites only the app.

### Changed
- Since rc1: the screen stays off until the first frame is drawn, so there is no panel static at power-on.

[Unreleased]: https://github.com/mrchristopherstewart/darkside/compare/v1.0.0-rc2...HEAD
[1.0.0-rc2]: https://github.com/mrchristopherstewart/darkside/releases/tag/v1.0.0-rc2
