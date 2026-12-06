# NFSUG-3DS

A port of the PC version of *Need for Speed: Underground* (2003) to the New Nintendo 3DS,
rebuilt from the GameCube version's debug symbols. A sibling of NFSHP2-3DS and NFSU2-3DS.

**Work in progress.** The boot movies, the front end, profiles and saves, and Quick Race
(circuit, sprint, drag and drift, with opponents and traffic) run. The career is not finished
yet.

## What you need

- A New Nintendo 3DS / New 2DS XL with custom firmware (an original 3DS is not supported).
- Your own copy of the PC game. No game data ships with this port.

## Installing

1. Install `NFSUG-3DS.cia` with FBI (or another CIA installer). The `.3dsx` build runs from
   the Homebrew Launcher instead.
2. Make the game's data from your own PC copy with **NFSUG-3DS Data Setup** (Windows, no
   Python needed: `PC Apps/NFSUG-3DS Tools/`). Pick the PC game's folder (the one `Speed.exe`
   is in) and the data folder, `E:/NFSUG` with `E:` the SD card (`E:/3ds/NFSUG` for the
   `.3dsx`), then **Set up / update**. It copies only the files the port reads and bakes the
   packs it makes from them (about 2.2 GB, a few minutes the first time; later runs redo only
   what changed). **Check what is out of date** says what a run would do and changes nothing.
   It never copies the PC game's `SAVE` or `scripts` folders, and if anything fails the end of
   the log lists it. `PC Apps/NFSUG-3DS Tools/README.txt` has the command line and the Mod
   Packer.

   With Python 3 (tested on 3.13; `pip install numpy capstone`), the same from the command line on any
   system:

   ```
   python tools/stage.py --pc "<PC game folder>" --gamedir E:/NFSUG
   python tools/stage.py --pc "<PC game folder>" --gamedir E:/NFSUG --list
   ```

   (`--pc` defaults to `PC Files/` in this repository; `--prune` also deletes old packs the
   port no longer reads, never `SAVE` or `mods`.)
3. Put the SD card back and start the game from the HOME Menu.

If the game crashes, a crash report needs the Luma3DS dump (`/luma/dumps/arm11/`) and
`nfsug_debug.txt` from the SD card's root.

## Controls

Racing:

| Button | Action |
|---|---|
| Circle Pad (or D-pad left / right) | Steer |
| A | Gas |
| B | Brake / reverse |
| Y | E-brake |
| R / L | Shift up / down |
| ZR or D-pad up | Nitrous (not in drift races) |
| X | Look back |
| D-pad down | Reset the car onto the road |
| SELECT | Change the camera view |
| ZL | Cycle the HUD (full, map only, gauges only, none) |
| START | Pause |

Menus: the D-pad or Circle Pad moves, A selects, B goes back, and ZL shows the screen's help.

You can remap the racing buttons under Options > Controller > Controller Setup. Each action
has a primary and a secondary button. Pick a cell and press A, then press the new button
(START cancels). X clears a cell, Y puts the defaults back, and B saves and goes back. A button
does only one job: giving it to a new action leaves its old action "Not Used". The Circle Pad
always steers and START always pauses. The bindings are saved per profile as
`<profile>.controls` in the save folder; delete that file to get the defaults back. Menus keep
the buttons above whatever you remap.

## The config file

`nfsug_config.txt` (beside the `.3dsx`, or at the SD root for the CIA) names `GameDir`, the
folder holding the data made from your PC game by the setup tool. It defaults to
`/3ds/NFSUG` for the `.3dsx` and `/NFSUG` for the CIA.

## Saves

Profiles are kept in `<GameDir>/SAVE/NFS Underground/` in the PC game's own format, so a PC
save carries over as it is: copy the files from `%APPDATA%\NFS Underground\` on the PC
(`Profiles.usr` and each `<name>_autosave.ugd`) into that folder.

## Building from source

Needs devkitPro (devkitARM, libctru, citro3d, citro2d) and Python 3.

```
powershell -ExecutionPolicy Bypass -File tools/build_cia.ps1
```

## About

Not affiliated with or endorsed by Electronic Arts. *Need for Speed* is a trademark of
Electronic Arts Inc.

## License

GPLv3 (see `LICENSE`). Covers the port's own code and tools only, not the game's data.

## AI Disclosure

This port is written with the help of an AI coding assistant.
