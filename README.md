# Curse of Enchantia — PC native

Core Design's 1992 point-and-click adventure, the DOS version, running as a Windows program.
The game's own 16-bit x86 code is translated to C ahead of time; DOS, the VGA card, the AdLib and the Sound Blaster are replaced by PC code.
No game data is included: you supply your own copy of the DOS game.

| | |
|---|---|
| ![Title screen](docs/title.png) | ![The witch at her cauldron](docs/witch.png) |
| ![Brad in the dungeon](docs/cell.png) | ![The icon bar](docs/bar.png) |

Features: AdLib music and Sound Blaster effects (own FM synthesiser), CRT / sharp / smooth / scanline picture, fullscreen, a smooth mouse pointer that moves at your Windows pointer speed, saved games.

## Install

Run `Curse-of-Enchantia-Setup.exe`. It asks for your own copy of the game:

- the **4 floppy disk images** (`.img`): pick disk 1 and keep all 4 in the same folder, or
- **CURSE.EXE** from an installed DOS copy (with its `DATA` folder next to it).

Setup builds the `game` folder from it the way the game's own `INSTALL.EXE` did. Nothing else is needed: no DOSBox, no Python.

Without the installer: start `enchantia.exe`; on first start it asks for the same files.

## Play

| Mouse / key | Does |
|---|---|
| Left click | Walk, use the selected action |
| Right click | Open / close the icon bar |
| Click in the window | Capture the mouse (Alt+Tab releases it) |
| F9 | Picture: CRT, sharp, smooth, scanlines |
| F11 or Alt+Enter | Fullscreen |
| F12 | Screenshot (`screenshots` folder) |
| Alt+F4 | Quit |

Settings are kept in `enchantia.ini` (picture, fullscreen, `speed` under `[mouse]` as an extra pointer speed multiplier).
Saved games are in `game\DATA\curse.sav`; uninstalling leaves the `game` folder, so your saves stay.

## Build

Needs gcc (MinGW-w64), Python 3 and your own `CURSE.EXE` in `game\`.

```
python tools/recompmz.py game/CURSE.EXE src/gen
mingw32-make -j8
```

`tools/recompmz.py` translates CURSE.EXE to C (`src/gen`); `tools/tables.py` and `tools/extra_mz.txt` list the code the game reaches through jump tables. The installer is built with Inno Setup: `ISCC installer\enchantia.iss`.

## Credits

Curse of Enchantia © 1992 Core Design. This project contains none of the game's code or data.
Rob Northen ProPack unpacker from [lab313ru/rnc_propack_source](https://github.com/lab313ru/rnc_propack_source).
