NFSUG-3DS PC apps
=================

Two programs that make the files the 3DS port of Need for Speed Underground
reads, from your own PC copy of the game. Nothing else needs installing.

  NFSUG-3DS Data Setup   Makes the game data folder from the PC game's folder
                         (the one Speed.exe is in). Copy the folder it makes
                         to the 3DS's SD card as /NFSUG (the CIA) or
                         /3ds/NFSUG (the .3dsx). The first run takes a few
                         minutes; later runs only redo what changed ("Check
                         what is out of date" says what that is, changing
                         nothing). Your PC saves and mods (SAVE, scripts) are
                         never copied. If anything fails, the end of the log
                         lists it. nfsug_setup.json in the data folder records
                         what was packed; leave it there.

  NFSUG-3DS Mod Packer   Turns a PC mod (a folder laid out like the game's,
                         e.g. <mod>/CARS/SKYLINE/TEXTURES.BIN) into a 3DS mod
                         in <game data>/mods/<name>; the game lays it over the
                         stock files. Run Data Setup first. Every mod in mods/
                         loads, in name order; a Mods=a,b line in
                         nfsug_config.txt picks which (Mods=off: none).

Command line -- the same work without a window:

  nfsug-3ds setup --pc "<PC game folder>" --gamedir "<SD>/NFSUG"
  nfsug-3ds setup --pc "<PC game folder>" --gamedir "<SD>/NFSUG" --list
  nfsug-3ds setup --pc "<PC game folder>" --gamedir "<SD>/NFSUG" --prune
  nfsug-3ds mods --mod "<mod folder>" --pc "<PC game folder>" --gamedir "<SD>/NFSUG"
  nfsug-3ds gui setup        (or: gui mods) opens a window from the command line
  nfsug-3ds setup --help     every option

bin/ holds the outside programs the sound packer uses: dspenc (the 3DS's
ADPCM) and vgmstream-cli (EA audio), with their licences. source/ holds the
Python the app is built from (the project's tools/ folder): with Python 3.10+
and `pip install numpy capstone`, `python nfsug_app.py setup ...` does the
same (dspenc and vgmstream-cli on PATH; dspenc builds from source/src/dspenc.c).
--prune deletes only inside the folders Data Setup writes, never SAVE or mods.
