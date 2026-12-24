# Need for Speed: Underground for the New 3DS

An unofficial homebrew port of the PC version of **Need for Speed: Underground** (2003) to the
New Nintendo 3DS. It is the PC game itself, not a remake: its code was reverse-engineered from
the PC's `Speed.exe` and reimplemented in C, with the GameCube release's debug symbols as a guide
to its names and structure. It plays from your own PC copy's files, which a PC app converts and
copies to the SD card. No game data comes with it. A sibling of NFSHP2-3DS and NFSU2-3DS.

What you get is the PC game:

- **Go Underground:** the full career, with its story movies, events, tournaments, rewards,
  magazine covers and car trade-ins.
- **Quick Race:** every mode (circuit, sprint, lap knockout, drag, drift and free run), with AI
  opponents and traffic.
- **The garage:** visual customization (body kits, rims, paint, vinyls, decals, neon and more)
  and performance upgrades, shown on your car in 3D.
- **The rest of the game:** the boot movies, the race intro scenes, EA TRAX and speech, and the
  PC's profiles and saves (a PC save carries over as it is).
- **Graphics and controls:** the PC's graphics settings and stereoscopic 3D, with a 30 FPS lock
  when a race can hold it. You can remap the racing buttons.
- **Local wireless races** for up to four New 3DS consoles, and support for PC mods.

## What you need

- A New Nintendo 3DS, New 3DS XL or New 2DS XL with custom firmware. The original 3DS and 2DS
  are not supported: the game says so and exits.
- The 3DS's **DSP firmware** dumped to `sdmc:/dspfirm.cdc` for the CIA, or
  `sdmc:/3ds/dspfirm.cdc` for the `.3dsx`, for the sound. Either game looks in the other place
  too. From the Rosalina menu (L + D-Pad Down + SELECT): Miscellaneous
  options > Dump DSP firmware. Without it the game runs silent.
- **Your own PC copy** of Need for Speed: Underground, installed (the folder `Speed.exe` is in).
  It must be the **US version, patched to v1.4** (the title screen says "version no: 1.4.0").
  No other version has been tested (EU or other regions, other patch levels), so they may not
  work. No game data ships with this port.
- About 2.2 GB free on the SD card.

## Installing

1. Install `NFSUG-3DS.cia` with FBI (or another CIA installer). The `.3dsx` build runs from
   the Homebrew Launcher instead.
2. Make the game's data from your own PC copy with **NFSUG-3DS Data Setup** (see below).
3. Put the SD card back and start the game from the HOME Menu.

### NFSUG-3DS Data Setup (Windows, no Python needed)

It's in `PC Apps/NFSUG-3DS Tools/`.

1. Run `NFSUG-3DS Data Setup.exe`.
2. For the PC game, pick the folder `Speed.exe` is in.
3. For the data folder, pick `E:/NFSUG`, where `E:` is the SD card. For the `.3dsx`, pick
   `E:/3ds/NFSUG`. You can also pick a folder on the PC and copy it to the SD card afterwards.
4. Click **Set up / update**. It copies only the files the port reads and builds the 3DS packs
   from them. The first run takes a few minutes; later runs redo only what changed.

**Check what is out of date** shows what a run would do, without changing anything. Data Setup
never copies the PC game's `SAVE` or `scripts` folders. If anything fails, the end of the log
lists it. Leave `nfsug_setup.json` in the data folder: it records what has been built.

The same work from the command line:

```
nfsug-3ds setup --pc "<PC game folder>" --gamedir "E:/NFSUG"
nfsug-3ds setup --pc "<PC game folder>" --gamedir "E:/NFSUG" --list
nfsug-3ds setup --help
```

`--list` is the same as **Check what is out of date**. `--prune` also deletes old packs the
port no longer reads, only inside the folders Data Setup writes (never `SAVE` or `mods`).

With Python 3.10+ (`pip install numpy capstone`), the same works on any system, without the
exe:

```
python tools/stage.py --pc "<PC game folder>" --gamedir E:/NFSUG
```

### The CIA stays on a black screen, but the .3dsx works

If your New 3DS was region-changed (a Japanese console changed to USA, for
example), system settings left over from the old region can stop the CIA from
starting. The CIA uses the New 3DS's 178 MB memory mode, so the console has to
restart into that mode first, and that restart is what fails. The `.3dsx`
doesn't need it.

To fix it, make a NAND backup, then follow "Fixing locale-related issues" in
the [region changing guide](https://3ds.hacks.guide/region-changing). Your
installed games and saves stay, but the system settings and Miis are reset.
This fixed the same problem with NFSU2-3DS on a region-changed New 3DS.

## Mods

**NFSUG-3DS Mod Packer** (`PC Apps/NFSUG-3DS Tools/NFSUG-3DS Mod Packer.exe`) turns a PC mod
into a 3DS mod. A PC mod is a folder laid out like the game's, for example
`<mod>/CARS/SKYLINE/TEXTURES.BIN`. Run Data Setup first, then pick the mod's folder, the PC
game's folder and the data folder. The mod goes into `<data folder>/mods/<name>`, and the game
loads it over the stock files.

Every mod in `mods/` loads, in name order. A `Mods=` line in the config file picks which ones
load, and in what order (see below). From the command line:

```
nfsug-3ds mods --mod "<mod folder>" --pc "<PC game folder>" --gamedir "E:/NFSUG"
```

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

You can remap the racing buttons under Options > Controller > Controller Setup. Each action has
a primary and a secondary button:

- Pick a cell and press A, then press the new button. START cancels.
- X clears a cell, Y puts the defaults back, and B saves and goes back.

A button does only one job, so giving it to a new action leaves its old action "Not Used". The
Circle Pad always steers and START always pauses. The menus keep their own buttons, whatever you
remap. The bindings are saved per profile as `<profile>.controls` in the save folder. Delete
that file to get the defaults back.

## Local wireless races

Up to four New 3DS consoles, each with its own copy of the game and the data, can race over local
wireless. There is no internet play. Choose LOCAL MULTIPLAYER on the main menu, then:

1. Each player picks a car under SELECT CAR.
2. One player opens UNRANKED GAME and presses SELECT or X to create a room. The others open
   UNRANKED GAME too and join that room with A.
3. In the room, SELECT or X creates a game; you pick its mode and track on the Quick Race
   screens.
4. The others choose Join Game, and the player who created the game chooses Start Game.

Every console must run the same version of the port. A room's host turns away a console running
a different version, and that console shows both version numbers.

## 3D and graphics

Options > Display has the PC's graphics settings, the top screen's resolution and the 3D
settings. The 3D settings are on / off, Into Screen or Pop Out, depth, focus and HUD depth. The
settings are kept per profile.

When a race can hold 30 FPS, the game locks to 30 FPS so motion stays even. The highest
graphics settings can't hold 30 FPS on the New 3DS; there the game runs unlocked at about 17-20
FPS. Lower the settings for a steady 30.

## The config file

`nfsug_config.txt` is optional; without it the game uses the defaults. For the CIA, it goes at
the SD card's root (`sdmc:/nfsug_config.txt`). For the `.3dsx`, it goes beside the `.3dsx`
(for example `sdmc:/3ds/nfsug_config.txt`). It has one `Name=value` setting per line:

| Setting | Default | What it does |
|---|---|---|
| `GameDir=` | `/NFSUG` (CIA), `/3ds/NFSUG` (`.3dsx`) | The data folder Data Setup made. |
| `Mods=` | every mod | `Mods=a,b` loads only those mods, `a` first. `Mods=off` loads none. |
| `FrameLock=` | `30` | `FrameLock=0` turns the 30 FPS lock off: races run as fast as they can. |
| `FullTrackMap=` | `0` | `FullTrackMap=1` makes the HUD's track map show the whole track, north up. |
| `DebugLogging=` | `0` (off) | `DebugLogging=1` writes a debug log to `sdmc:/nfsug_debug.txt`. |

For example:

```
GameDir=/NFSUG
Mods=off
DebugLogging=1
```

Debug logging is off by default, so the game writes nothing to the SD card except your saves.
Turn it on only to report a problem. The log reuses the same file each run instead of growing
it. Delete the file to get the space back.

## Saves

Profiles are kept in `<GameDir>/SAVE/NFS Underground/` in the PC game's own format, so a PC
save carries over as it is. Copy `Profiles.usr` and each `<name>_autosave.ugd` from
`%APPDATA%\NFS Underground\` on the PC into that folder.

## Reporting a crash

1. Add `DebugLogging=1` to the config file.
2. Make the crash happen again.
3. Send the Luma3DS dump (`/luma/dumps/arm11/`) and `nfsug_debug.txt` from the SD card's root.

## Building from source

Needs devkitPro (devkitARM, libctru, citro3d, citro2d) and Python 3.

```
powershell -ExecutionPolicy Bypass -File tools/build_cia.ps1
```

`python tools/build_apps.py` rebuilds the PC apps in `PC Apps/NFSUG-3DS Tools/` (needs
PyInstaller).

## About

A fan project, not made, endorsed or supported by Electronic Arts. Need for Speed and Need for
Speed Underground are Electronic Arts' trademarks. The repository holds no game data: the port
runs only with files from a copy you own. The one exception is the CIA's HOME Menu banner, its
sound and the icon: `tools/make_banner.py` makes them from the PC game's files, and they are kept
in `3DS Files/meta/nfsug` so the CIA builds without the game.

## License

The port's own code is under the GNU General Public License, version 3 (`LICENSE`). It covers
the code alone: the game, its data and its art stay Electronic Arts'. The vendored `makerom` and
`bannertool`, and the programs in `PC Apps/NFSUG-3DS Tools/bin`, keep their own licenses.

## AI Disclosure

Claude Opus 5.5 was used to help make this project possible. Specifically, it decompiled the game in full and ported it to the 3DS, and helped me debug in Azahar, then I tested it by myself on real hardware (on a New Nintendo 3DS XL).
