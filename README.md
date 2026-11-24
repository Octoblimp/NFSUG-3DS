# NFSUG-3DS

A port of the PC version of *Need for Speed: Underground* (2003) to the New Nintendo 3DS,
rebuilt from the GameCube version's debug symbols. A sibling of NFSHP2-3DS and NFSU2-3DS.

**Work in progress -- nothing is playable yet.**

## What you need

- A New Nintendo 3DS / New 2DS XL with custom firmware (an original 3DS is not supported).
- Your own copy of the PC game. No game data ships with this port.

## Installing

To be written (#8).

## Controls

To be written.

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
