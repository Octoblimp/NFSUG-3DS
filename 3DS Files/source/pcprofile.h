/* NFSUG-3DS pcprofile.h -- new for UG1 (TASKS.md #51): the PC build's profile list.
 *
 * The profile screen is the PC one (the user, 2026-11-12: "PC screen + PC save import"), so its
 * list is the PC's. Speed.exe keeps it in "<save dir>\Profiles.usr" (the save dir is
 * "%APPDATA%\NFS Underground\", SHGetFolderPathA(CSIDL_APPDATA) + "\NFS Underground\"):
 *   u32 count, then count records of 32 bytes, each a NUL-terminated name,
 * most recently used first. Readers and writers (Speed.exe, no symbols):
 *   0x41d140  reads it into a 32-byte-record array (none: an empty list);
 *   0x41d2a0  puts a name at the front -- an existing one (case-blind) moves up, a new one is
 *             added -- and writes the file back (profile create 0x41cf40 and load 0x41d030);
 *   0x41dd60  takes a name out and deletes its files (profile delete).
 * Names compare with a-z folded to A-Z only (0x418330, 0x41d2a0).
 *
 * The 3DS keeps the same file, little-endian like the PC, under "<GameDir>/SAVE/NFS Underground/",
 * so a PC Profiles.usr copies straight in. A profile's own save, "<name>_autosave.ugd"
 * (0x41d8a0 / 0x41da40: u32 version 0x13, 18-byte name, 25-byte date and time, 0xF660 bytes of
 * game state, u32 checksum), is userprofile.c's (#90), kept in the PC's format.
 */
#pragma once
#include <3ds.h>

#define PCPROF_RECORD    32 // Profiles.usr record size
#define PCPROF_NAME_MAX  12 // the text entry's limit (PCUserProfileScreen ctor, Speed.exe 0x417700)
#define PCPROF_CREATE_MAX 30 // a create past 29 profiles is refused (0x4183b0)
#define PCPROF_LIST_MAX  64 // how many records this port reads

typedef struct {
	int count;
	char names[PCPROF_LIST_MAX][PCPROF_RECORD];
} PcProfiles;

// The folder that holds Profiles.usr (no trailing slash).
void pcprof_set_dir(const char* dir);
const char* pcprof_dir(void);
// Speed.exe 0x41d140. False (and an empty list) when there is no file or it is short.
bool pcprof_read(PcProfiles* l);
// Speed.exe 0x41d2a0: `name` to the front of the list on the SD. False when it cannot be written.
bool pcprof_put_front(const char* name);
// Speed.exe 0x418330: whether the list holds `name`, a-z folded.
bool pcprof_has(const PcProfiles* l, const char* name);
// Speed.exe 0x41dd60: `name` out of the list and its files deleted. False when either fails.
bool pcprof_delete(const char* name);
