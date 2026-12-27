# Comix Zone Recomp

An unofficial Windows port of the Genesis / Mega Drive game Comix Zone, by static recompilation of **your own ROM**.

**This project does not contain the game.** There is no ROM, no artwork, no sound and no translated game code in the source or in the release. When it starts, the program reads your ROM and translates its 68000 code to x86-64 code in memory. This takes a fraction of a second and nothing of the game is written to disk, except in the save file you make yourself. Please do not ask for ROMs here.

## How to play

1. You need your own copy of **Comix Zone (USA)** for the Genesis: `.md`, `.bin`, `.gen`, `.smd` or `.zip`. CRC32 of the ROM: `17DA0354`. The European and Japanese versions do not work.
2. Unzip the release and start `ComixZone.exe`.
3. Point to your ROM. The program remembers where it is. You can also put the ROM in the same folder.

Needs Windows 10 or 11 (64-bit) and a graphics card with Direct3D 11. The program is not signed, so Windows may show a warning at the first start.

## Features

- Widescreen that shows more of the comic page, without stretching
- Resolutions up to 3840 × 2160, in a window or full screen; sharp, smooth or enhanced picture; scanlines
- No slowdown: busy scenes stay at 60 fps (off by default, as on the console)
- Cheats: infinite energy, lives and items, invincible, one-hit knockouts, item boxes, start page, skip page, game speed
- Save anywhere (F5) and load (F8)
- Xbox controllers with rumble, and the keyboard
- Settings menu on F1, or in RecompLauncher

## Controls

| | Xbox controller | Keyboard |
| --- | --- | --- |
| Move | Left stick, D-pad | Arrows |
| A (punch) | X | A |
| B (jump) | A | S |
| C | B | D |
| Item 1 / 2 / 3 | LB / Y / RB | Q / W / E |
| Start | Menu | Enter |
| Settings | View | F1, Esc |
| Full screen | | F11 |
| Save / load | | F5 / F8 |

## Command line

`--game FILE` uses this ROM. `--data FOLDER` keeps the settings (`comixzone.ini`) and the saved game (`comixzone.sav`) there. Without it they are next to the program.

## Building

On Linux or WSL (Ubuntu 24.04), with `sudo apt install cmake make g++ mingw-w64`:

```sh
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=cmake/mingw64.cmake
cmake --build build -j4
./package.sh 1.0.0        # dist/ComixZone-v1.0.0-Windows-x64.zip
```

No ROM is needed to build.

## How it works

- `src/translate.cpp` is the recompiler. It follows the code from the reset vector and from the addresses in `src/entries.h`, and writes x86-64 code for about 19,000 instructions. Code it did not find runs in the interpreter (under 1.5 % of the instructions in our tests).
- `src/game.cpp` has what is special for this game: cheats, widescreen and the saved game.
- `src/render.cpp` draws with Direct3D 11. `src/winapp.cpp` is the window, the menu, sound and controllers.
- `runtime/` is the console around the 68000 (picture chip, Z80, sound), from mdkit.

`headless` is a test program for Linux (`cmake -S . -B build-test && cmake --build build-test -j4`). `build-test/headless ROM lockstep 1 5000` runs the translated code next to the interpreter and compares the whole machine after every frame.

## Licence and credits

The code of this project: MIT, see [LICENSE](LICENSE). It uses mdkit, ymfm and miniz, and a table from MAME's 68000 disassembler: see [LICENSES.txt](LICENSES.txt).

Comix Zone is a trademark of its owner, and the game is their copyright. This is a fan project that is not made, approved or supported by SEGA.
