# DARKSIDE user guide

One page. Everything you need to run your puck. (Screens below are simulator renders of the real screens.)

## Power on and off

| You do | What happens |
|---|---|
| Press the button | Power on (boot screen, then the counter). |
| Short press (under 2 s) | **Standby.** The screen goes dark and your game is kept. A press or a touch wakes it. |
| Long press (about 2 s) | "POWERING OFF - release the button", then a **true power-off**. Press the button to turn it back on. |
| Leave it alone | After the Auto-off time (default 8 min) the puck goes to standby. After 30 more minutes in standby it powers off for real. |

Auto-off is set in Settings: 5, 8, 10, 15 or 30 min, or off. A touch or a running timer resets the countdown.

## The counter

![2P counter](img/counter-2p.png)

- **Tap** the top half: +1. Tap the bottom half: -1.
- **Swipe up / down:** +5 / -5.
- In **2P**, the left half is Player 1 and the right half is Player 2. Each half works on its own.
- A small chip shows what just changed ("+3" for quick taps in a row). A 6 or a 9 gets an underline so you can read it upside down.
- Life runs from -999 to 999.
- The first touch after standby, dimming or an alert only wakes the screen. It never changes a life total.

![1P counter with timer and battery](img/counter-1p-timer-battery.png)

## Menu, history and undo

**Long-press** (about 0.4 s) anywhere on the counter, drag to a corner and let go:

![Radial menu](img/radial-menu.png)

| Corner | Does |
|---|---|
| Top-left | MENU |
| Top-right | Switch 1P / 2P |
| Bottom-right | HISTORY |
| Bottom-left | RESET |

Releasing in the middle cancels. Reset and 1P/2P ask you to **hold HOLD for 0.7 s** when there is a game to lose; tap anywhere else to cancel.

![Hold to confirm](img/hold-to-confirm.png)

**Menu** (six wedges): Timer, Set Life, Colours, Settings, Coin Flip, Undo. CLOSE in the middle returns to the counter. Menu screens return to the counter after 20 s without a touch.

![Menu](img/menu.png)

**History** lists the newest changes first (who, how much, totals, game clock). Swipe up or down to scroll. **UNDO** (in Menu or History) removes the newest change, or the whole burst of quick taps shown as one chip, and restores that player's life. There is no redo. The puck keeps the last 250 changes.

![History and undo](img/history-undo.png)

**Set Life** sets the starting life (-999 to 999; in 2P tap the centre to switch player). **SET** applies it to the current life as well.

## Timer

Menu > Timer. Set 1 min to 99:59:59 with the +/- 1 and 5 min wedges (they work while the timer is off or at its full time). Tap the centre to start or pause. SHOW / HIDE / RESET sits at the bottom. When the timer is on, a small pill on the counter shows the time left. It turns amber in the last minute and shows "TIME" in red at zero, with a three-flash rim alert. Tap to dismiss. A running timer keeps the puck from going to standby.

![Timer](img/timer.png)

## Coin flip

Menu > Coin Flip, then tap the centre to flip (tap again to re-flip). 1P shows HEADS or TAILS. 2P shows which player goes first.

![Coin flip](img/coin-flip.png)

## 2P mode

Switch from the radial menu (top-right, hold to confirm). Each half has its own colour (or image), life and chip. Switching starts a new game.

## Settings

Menu > Settings.

![Settings](img/settings.png)

- **Brightness:** 5 to 100 %, 1 % steps, live preview.
- **Battery:** hidden, bar, or percent.
- **Auto-off:** see Power above.
- **Auto-dim:** after 60 s without a touch the screen fades to 20 % of your brightness. The next touch wakes it.
- **Wi-Fi:** image upload (next section).
- **System:** version and Update mode.

**Colours** (Menu > Colours): swipe or tap the arrows to pick a colour for each player; in 2P tap the name plate to switch player. The digits switch between white and dark so they stay readable.

![Colours](img/colours.png)

## Images and upload

You can use your own pictures as backgrounds. The puck holds up to 18.

1. Settings > Wi-Fi. The puck shows a QR code.
2. On your phone, scan it to join the puck's own network (it is called `Darkside-` plus four characters; the password is made fresh each time). Then open **192.168.4.1** in the browser if it does not open by itself.
3. Pick a photo, zoom and move it into the circle, name it and upload it to a slot. You can rename or delete slots from the same page.
4. Back on the puck, tap DONE, then pick the image in Menu > Colours.

![Wi-Fi upload screen](img/wifi-upload.png)

Notes:
- One phone at a time. The puck's Wi-Fi is only on while you are on this screen. It ends on DONE, after 10 min idle, or at 10 % battery.
- If the puck cannot be seen, tap CHANNEL on the puck and try again. If the phone says the network has no internet, accept staying connected.
- The page darkens a band behind the number so it stays readable on any photo.
- Wi-Fi turns Update mode off until the next restart.

![Image backgrounds, shown with a test pattern](img/image-backgrounds.png)

## Update mode

Settings > System > UPDATE MODE. It is offered only when USB is plugged in and Wi-Fi has not run since the last start (otherwise it says "plug in USB" or "restart first").

![Update mode confirm](img/update-mode.png)

1. Plug the puck into your computer and open the DARKSIDE updater.
2. On the puck, tap UPDATE MODE and **hold HOLD for 0.7 s**. The puck stops and waits for the updater.
3. Let the updater write the new version. It checks the result and then restarts the puck.

**Only enter Update mode when the updater is ready.** The puck has no timeout in Update mode: it waits, powered, until the updater ends it. Unplugging does not end it. If you get stuck, run the updater again and use its exit.

## Battery and charging

- A battery plate sits at the bottom of the counter (Settings > Battery: hidden, bar, percent).
- The bar is green above 30 %, amber from 11 to 30 %, red at 10 % or less. A bolt shows while charging.
- At 10 % a "Plug in soon" warning appears once. Tap to dismiss. It comes back after a charge.
- Near empty (about 3.3 V) the puck powers itself off.

![Battery percent while charging](img/battery-charging.png)

## Restoring the original

Your original firmware is saved before DARKSIDE is installed. To go back, open the DARKSIDE installer, choose **Restore**, pick your backup file (the .bin and its .json) and follow the prompts. It writes your saved backup back and hands power control back to the original firmware. When it finishes the puck switches itself off; one short press of the button starts the original software. Keep your backup file safe.

Notes:
- Your saved backup (with its checksum) is on your computer. Keep it.
- Restoring returns the settings stored in that backup, not your latest ones.
- You can restore at any time, and install DARKSIDE again afterwards.

See [features.md](features.md) for what is different, and [DISCLAIMER.md](DISCLAIMER.md).
