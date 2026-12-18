# DARKSIDE

*Emblem: an eclipse.*


DARKSIDE is a community firmware for the round life-counter puck that Star Wars: Unlimited players use at the table. It replaces the puck's built-in software with a rebuilt one: a bigger, clearer counter, undo, a timer with an alert, a coin flip, your own pictures as backgrounds, and updates you can install yourself.

## Why it exists

The puck's maker gave owners no way to change it. The original software cannot be updated, and its source is not available. So DARKSIDE was rebuilt from scratch: the original was studied from a backup, the new firmware was written new, and it was tested on the bench and in a simulator.

## Key features

- **Familiar gestures.** Tap top or bottom for +1 / -1, swipe for +5 / -5, long-press for the corner menu. If you know the original, you already know this.
- **Bigger numbers.** The life number is as large as the round screen allows, never smaller than the original, with a 6 / 9 underline. Digits switch between white and dark so they stay readable on any colour.
- **1P and 2P.** Two halves, each with its own colour or image.
- **Undo and history.** Undo the last change (or a burst of quick taps). History shows who, how much, totals and game clock.
- **Round timer.** 1 min to 99:59:59, a pill on the counter, and a flashing rim alert at zero.
- **Coin flip.** HEADS / TAILS, or which player goes first.
- **Your own backgrounds.** Upload pictures from your phone over the puck's own Wi-Fi (18 slots), plus ten built-in colours.
- **Safer menus.** Reset and 1P/2P ask you to hold a button for 0.7 s when there is a game to lose.
- **Power you control.** Short press for standby, long press for a true off, auto-off of 5 to 30 min, and auto-dim.
- **Better battery info.** Bar or percent, a charging bolt, and a one-time warning at 10 %.
- **Brightness 5 to 100 %** in 1 % steps.
- **Update mode.** Update DARKSIDE yourself from a computer, with no soldering or special hardware.

## Original vs DARKSIDE

"Original" means the puck's built-in firmware as read from a backup of an actual puck. Where that is not known, the table says so.

| | Original | DARKSIDE |
|---|---|---|
| Tap / swipe / long-press on the counter | Tap +/-1, swipe +/-5, long-press opens the corner menu | Same |
| Corner menu | Menu, 1P/2P, history, reset (reset and 1P/2P act at once) | Same four corners. Reset and 1P/2P ask for a 0.7 s hold when there is something to lose |
| Life range, history length | -999 to 999, last 250 changes | Same |
| 2P layout | Left / right halves (probably not rotated) | Same |
| Undo | None recorded | Undo of the last change or burst |
| Timer | Counts down; no alarm found. Tap the label to start / pause | Set in the menu; flashing rim alert and "TIME" at zero |
| Coin flip | None recorded | HEADS / TAILS, or first player |
| 6 / 9 underline | None recorded | Yes |
| Digit readability | White digits (1.4:1 contrast on bright green) | Digits switch white or dark by contrast |
| Backgrounds | Colours chosen in a Background menu; whether images exist: unknown | Ten colours, a custom colour, and 18 uploaded images |
| Wi-Fi / phone upload | No Wi-Fi code found | Image upload over the puck's own Wi-Fi |
| Brightness | Slider 10 to 50 | 5 to 100 %, 1 % steps |
| Low brightness | Choosing 10 to 19 can wipe the saved game at next power-on (probable bug) | Not carried over |
| Auto-off | Fixed 8 min, no setting | On / off, 5 / 8 / 10 / 15 / 30 min (default 8) |
| Power button | Powers off at once | Short press standby, long press (about 2 s) true off |
| Standby | None (no sleep code found) | Yes; powers off after 30 min in standby |
| Auto-dim | None recorded | After 60 s, to 20 %; the waking touch is ignored |
| Battery display | Bar (green / orange / red) with a Show switch; charging icon | Bar or percent, charging bolt, 10 % warning |
| Low-battery shutdown | At about 3.3 V (0 %) | Same cut-off |
| Updates | No update path: no update partition | Update mode, driven from a computer |
| Version screen | Shows "Ver:2.0-0x-00" on a long press (where: unknown) | Shown on Settings > System |
| Typeface | Bold sans digits | Same typeface for digits |

## Safety

- **Your original is backed up first.** The installer reads your puck's full flash and saves it with a checksum before it writes anything.
- **The startup code is never touched.** DARKSIDE does not write the bootloader, so a failed install can be retried. It does not change any one-time chip settings (eFuses) and never turns off download mode.
- **Restore any time.** One step in the installer puts your original back, and a bad update can be recovered the same way.
- It checks your puck matches the expected layout before writing, and refuses if it does not.

DARKSIDE is a community project. Read [DISCLAIMER.md](DISCLAIMER.md), and see the [user guide](user-guide.md) to get going.
