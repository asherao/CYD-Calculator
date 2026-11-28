# CYD-Calculator v1.3

A simple, standard calculator for the Cheap Yellow Display (ESP32-2432S028R),
built to also run on other CYD variants via its Settings screen.

## The app

Portrait 240×320 (adapts to landscape). Expression line + big entry display,
SET button top-right, standard 4×5 keypad:

```
C    <-    %    /
7    8     9    x
4    5     6    -
1    2     3    +
+/-  0     .    =
```

Plain left-to-right pocket-calculator logic, divide-by-zero shows Error
(only C clears it). Key labels are ASCII (`/`, `x`, `<-`) because the
TFT_eSPI fonts have no ÷ / × / ⌫ glyphs.

v1.1 extras:

- **Repeat =** — pressing = again repeats the last operation on the result
- **Long-press backspace** (600 ms) clears the whole entry; a tap deletes
  one digit. The pending operation is kept
- **Thousands separators** in the display (12,345.6), display-only
- **Tap the display** to toggle dim/bright (dim level is its own setting)
- **5 rapid taps on the display** start touch recalibration — display area
  only, so fast typing on the keys never triggers it

v1.2: calibration words centred on screen; rotation moved to a
pick/confirm screen; separate Dim brightness setting.

v1.3: the version number is shown in the app — bottom-left of the
display and in the Settings header.

## Themes (Settings > Theme)

- **Dark** — default, near-black with orange accents
- **Light** — white/grey with orange accents
- **Redshift** — black + reds only, for night use
- **Color** — navy with blue operators, green =, coral C

## Settings (tap SET, tap a row to change, Done to leave)

| Setting | What it does |
|---|---|
| Theme | Dark / Light / Redshift / Color |
| Colour order | BGR (default — the reference panel) / RGB. RGB swaps red/blue in software, for panels that show colours swapped |
| Invert colours | Off (default) / On. Panels that look like a photo negative need this flipped |
| Brightness | Backlight 15–255 (tap left/right thirds of the row) |
| Dim brightness | The tap-the-display dim level, 5–255 (default 64), previewed live as you change it |
| Rotation | Opens a pick/confirm screen: cycle < > to choose how far to turn (+1/+2/+3 turns), then CONFIRM — nothing rotates until you confirm. Recalibrates if that rotation has no calibration yet |
| Touch | Re-run the 4-corner touch calibration |
| Defaults | Reset all settings (two taps) |

Everything is saved to NVS and survives power cycles. Touch calibration is
stored separately per rotation and runs automatically on first boot.

## Build

- Arduino IDE, board **ESP32 Dev Module**, ESP32 core **2.0.17**
- Partition Scheme: **Minimal SPIFFS (1.9MB APP with OTA)** — required for
  CYD-Launcher use, harmless standalone
- Copy `setups/User_Setup_CYD_28R_DualUSB.h` over
  `libraries/TFT_eSPI/User_Setup.h` (rename it to `User_Setup.h`), restart IDE
- Flash by USB, or Sketch > Export Compiled Binary and load the `.bin`
  through CYD-Launcher

## CYD-Launcher

This sketch is designed to also run under
[CYD-Launcher](https://github.com/asherao/CYD-Launcher), an SD-card app
launcher for the CYD. The **Launcher return snippet** is already included
as the very first thing in `setup()`, with comments inside the code
explaining what it does: the app hands the boot slot back to the
Launcher for the *next* reset, so a power cycle returns to the Launcher
while this boot runs the calculator normally. The `0xE9` magic-byte check
makes it a no-op when the other OTA slot is empty (for example when the
app was flashed standalone by USB), so it is safe to leave in. One rule:
never use an app's own OTA updater while it runs under the Launcher —
it would overwrite the Launcher's slot.

For Launcher installs, put the exported `.bin` plus `meta.txt` (in this
repo) into a folder on the SD card under `/CYD-Launcher/`.

## Disclaimer — AI-assisted project

This project was designed and written with the help of an AI assistant
(Muse by Meta), working from the author's specifications and on-device
test reports. The author directed the features, tested builds on real
hardware, and made the final calls; the code itself is AI-generated.

That has practical consequences if you use it:

- The v1.2 build was **flashed and run on real hardware** by the
  author (real-world check complete, Nov 28, 2026). This v1.3 release
  adds only the in-app version display on top of that checked build;
  v1.3 itself has been stub-compiled only (syntax + link checked
  against stub headers matching the real core 2.0.17 APIs), not
  compiled with the real Arduino toolchain or separately flashed.
  Review the code before trusting it, and expect that a first flash
  may still surface board-specific surprises.
- Behaviour described here reflects the author's hardware (one
  ESP32-2432S028R) and Arduino core 2.0.17. Your panel, core version,
  or power bank may behave differently.
- No warranty of any kind: flash at your own risk. A bad flash is
  recoverable over USB, but anything you connect to your ESP32 is
  your responsibility.

## License

MIT — see [LICENSE](LICENSE).
