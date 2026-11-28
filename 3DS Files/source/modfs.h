/* NFSUG-3DS: copied from NFSU2-3DS `3DS Files/source/modfs.h` (2026-11-28, TASKS.md #30 / #9);
 * the examples are UG1's. TASKS.md numbers below are NFSU2-3DS's. */
// modfs.h -- data mods laid over the game data (TASKS.md #320).
//
// A mod is a folder under GameDir/mods/, laid out like GameDir itself:
// GameDir/mods/<name>/CARS/SKYLINE/... replaces GameDir/CARS/SKYLINE/... . The stock
// files on the card are never touched; taking a mod's folder away takes the
// mod away.
//
// At boot modfs_init() walks every mod's folder once and keeps an index of
// the files it holds (paths folded to upper case with forward slashes, as
// the SD card's FAT matches them). The linker wraps fopen() and stat()
// (Makefile --wrap=fopen,--wrap=stat): a read-only open or a stat of a path
// under GameDir that a mod holds goes to the mod's copy instead. Writes, and
// anything outside GameDir (the saves, the log, the config), go through as
// they are. With no mods folder the index is empty and the wraps cost a
// pointer test.
//
// Which mods, and in what order, is the config's `Mods=` line:
//   (no line)        every folder in mods/, in name order;
//   Mods=a,b         only a and b; a's file wins where both have one;
//   Mods=off  (or 0) none.
// When two mods hold the same file, the first in that order wins.
//
// UG1: the port reads most PC files as they are (CARS/<car>/*.BIN, the FrontEnd
// and Global packs, LANGUAGES, the movies). Some it reads in forms of its own
// (TRACKS/<stream>/WORLD*.NFSX and its .nfsc sections, SOUND/**/*.AEM, the
// FRONTEND/FE_*.NFSC backdrop, GLOBAL/NIS.BIN ...): tools/stage.py's pack_mod (the
// Mod Packer, nfsug-3ds mods) runs the same packers over a PC mod and writes
// the packed files into the mod's folder.
#ifndef MODFS_H
#define MODFS_H

#include <stdbool.h>

// `gameDir` is the config's GameDir ("/NFSUG"), `modsCfg` its Mods= value
// or NULL for no line. Logs through `log` what it found. Call once, before
// the first asset is read.
void modfs_init(const char* gameDir, const char* modsCfg, void (*log)(const char*));

// The mod files read since the last call, one log line each ("mods: CARS/...
// read from <mod>"). Main thread only; cheap when there are none.
void modfs_report(void (*log)(const char*));

// How many files the active mods hold (0 with none).
int modfs_file_count(void);

#endif
