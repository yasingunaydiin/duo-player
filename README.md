# Duo

A small app for playing your own DS games: pick a game, play it. Runs on Mac, Windows and as Switch homebrew.
Emulation is by [melonDS](https://github.com/melonDS-emu/melonDS) (commit 068ef39, in `third_party/`).

## Download

Get the newest version from the [releases page](https://github.com/yasingunaydiin/duo-player/releases/latest).

- **Mac** (macOS 11 or later, Apple and Intel): unzip `Duo-mac.zip` and open Duo. It isn't registered with Apple, so the first
  time macOS stops it: go to System Settings > Privacy & Security and click Open Anyway. Games and system files go in the
  `Duo` folder in your home folder.
- **Windows** (64-bit, Windows 10 version 1903 or later): unzip `Duo-windows.zip` somewhere you like and open `Duo.exe`. If Windows
  shows a warning, click More info > Run anyway. Games and system files go in the folders next to `Duo.exe`.
- **Switch** (one that runs homebrew): unzip `Duo-switch.zip` onto the SD card, so you get `switch/duo/duo.nro`. Games and system
  files go in the folders next to it. Start the Homebrew Menu by holding R while opening a game.

## Features

- **Games:** drop `.nds` files on the window, or put them in `games/`. Saves are `.sav` files next to them.
- **Box art (optional):** `games/<same name as the .nds>.png` or `.jpg`, or select a game and drop the picture on the window.
- **Launch sound (optional):** a short chime plays when Duo opens. Put your own `launch.wav` in `system/` to replace it.
- **Menu sounds (optional):** `open`, `move`, `select`, `leave`, `start`, `browse`, `pick`, `carry` and `drop` (`.wav`) in `system/sounds/`. Without them you hear simple built-in ones.
- **Order of the games:** press Y (A on a keyboard), move the game with the arrows, then Y again to place it or B (Z) to put it back. Saved in `system/order.txt`; new games go at the end.
- **Game details (optional):** next to `game.nds`, `game.txt` holds the text for the details window: lines `Released:`, `Players:` and `Publisher:` if you like, an empty line, then the description. `game.title.png` is its picture. Duo keeps the play time itself, in `system/playtime.txt`; to change it, press A (controller: Y) in the details window.

## First-time setup: DS system files

Duo comes without games or system files. You supply these from your own DS. Drop them on the library window (any file name works; they're
recognized by size) or put them in `system/` under these names:

| File | Size |
|---|---|
| `bios9.bin` | 4 KB |
| `bios7.bin` | 16 KB |
| `firmware.bin` | 256 KB (DS), 512 KB (iQue DS) or 128 KB (from a DSi/3DS; can't show the DS menu) |

Settings shows which are in place. Turning off "Use DS system files" uses melonDS's free BIOS instead,
which is less compatible. If a game changes the firmware, the untouched dump is kept as `firmware.original.bin`.

## Controls

| DS | Keyboard | Controller |
|---|---|---|
| D-pad | Arrows | D-pad / left stick |
| A B X Y | X Z S A | by position, A on the right |
| L R | Q W | L R |
| Start / Select | Enter / Backspace | + / - |
| Touch | Mouse | |
| Menu | Esc | ZL and ZR together |

In the library, S (controller: X) shows details. Tab changes the screen layout, F11 (or Cmd+F on a Mac) is full screen.

The pause menu has four save state slots per game, stored as `games/<game>.state1` to `.state4` (about 20 MB each).
They depend on the exact game file and may stop loading after a melonDS update, so keep using in-game saves too.

## Build

After cloning, get melonDS with `git submodule update --init`. Then, on a Mac:

    brew install cmake ninja pkgconf sdl2-compat sdl2_ttf
    cmake -S . -B build -G Ninja && cmake --build build --target Duo

The ready-made downloads are made on a Mac with `tools/release-mac.sh`, `tools/release-windows.sh` (needs `brew install mingw-w64`)
and `tools/release-switch.sh`.

Checks: `cmake --build build --target emutest && ./build/emutest some-game.nds`

Not supported: DSi-only games, zipped games, wireless, microphone, camera, homebrew that needs an SD card.

## Licences

Duo is free software under the GNU GPL, version 3 (see `LICENSE`), as is [melonDS](https://github.com/melonDS-emu/melonDS), which does the
emulation. Changes to melonDS are in `switch/melonDS.patch`. Fonts: Jersey 10, Jersey 15
and DotGothic16, SIL Open Font License (texts in `assets/`).
stb_image: public domain.

Duo is a hobby project. It isn't made, approved or supported by Nintendo. Nintendo DS and Nintendo Switch are trademarks of
Nintendo. Only use games and system files that you copied from what you own, and please don't share them here.

## Switch version

Needs a Switch that runs homebrew. Build it with devkitPro (`devkita64-gcc devkita64-cmake libnx switch-tools
switch-cmake switch-pkg-config switch-sdl2 switch-sdl2_ttf`):

    export DEVKITPRO=/opt/devkitpro
    cmake -S . -B build-switch -G Ninja -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake
    cmake --build build-switch

This makes `duo.nro`. On the SD card, put it in `switch/duo/` next to the `games` and `system` folders. Start the
Homebrew Menu by holding R while opening a game, which gives Duo more memory than opening it from the Album.

Buttons are the same as on a DS, with the touchscreen for the lower screen. ZL + ZR opens the pause screen
in a game and Settings in the library. Pressing the right stick changes the screen layout. Problems and speed are written to `switch/duo/log.txt`.

On a 21:9 monitor, turn on Settings > "Fill a wide monitor (21:9)" and set the monitor's aspect ratio to Full or Wide.
It's off by default and only does something while docked. On a normal 16:9 TV it looks squeezed, so leave it off there.

`switch/melonDS.patch` updates melonDS's Switch code and is applied to a copy in `build-switch`.

While a game runs, the processor goes from its usual 1020 MHz to 1785 MHz, a speed the console supports itself. If
that isn't enough, Duo draws fewer frames so the game and its sound keep their normal speed.
