/* NFSUG-3DS magazine.h -- new for UG1 (TASKS.md #66): the career's magazine covers.
 *
 * Retail (GC Speed.elf): MagazineTemplateDatabase (LoaderMagazines 0x8012f444, GLOBALB chunk
 * 0x30230), GetNewMagazineForEvent 0x8012831c, FillACareerMagFromGeneratedMagazine 0x8012870c,
 * FECareerMagazine::FillValuesFromMemoryImagedMagazine 0x801b6320, GetCareerMagIndex 0x801282e8,
 * GetEventHashForMagazineThumb 0x800f6c90, IsOnlineEvent 0x80128688,
 * AreThereTaskMagazinesWonButNotViewed 0x80129330.
 *
 * The chunk: 8 counts at words [2..9], then 8 lists of records from word 10, each record two
 * list-link words and its data: events (3 words), names (4), headlines (0x2a), females (4),
 * backgrounds (5), cameras (0xe), setups (0x5a), event setups (0x14). Little-endian on the PC, read
 * in place (GLOBALB stays resident).
 *
 * The career (FECareerManager, state + UP_S_CAREER) holds 27 FECareerMagazine of 0x454 bytes from
 * +0x13a8 (race magazines 0..10, task magazines 0xb..0x1a); +0x8884 + i the viewed flags.
 *   +0x000 filled              +0x001 task won (TriggerMagazineTaskEventCompletion)
 *   +0x004 PresetCarSlot (0x338 bytes: the career car when the magazine was made)
 *   +0x344 background hash, +0x348 its texture, +0x34c its flag
 *   +0x358 name hash, +0x35c its texture    +0x368 female hash, +0x36c her texture (0 = none)
 *   +0x378..+0x3a4 the camera (12 words)
 *   +0x3b0 char[0x40] headline, +0x3f0 char[0x40] the second line
 *   +0x430..+0x448 the headline's flags, position and scale, +0x44c..+0x44e its colour
 *   +0x450 the setup's flags
 */
#pragma once
#include <3ds.h>
#include <stdbool.h>
#include "carparts.h"

#define MAG_COUNT        27
#define MAG_SIZE         0x454
#define MAG_CAREER_BASE  0x13a8
#define MAG_VIEWED       0x8884
#define MAG_FIRST_TASK   0xb

// LoaderMagazines on GLOBALB (resident). False when the chunk is missing or malformed; then no
// magazine is ever generated (FillACareerMag still marks it filled and copies the car).
bool mag_init(const u8* globalB, u32 len);
// GetEventHashForMagazineThumb: 0..10 MAGAZINE_RACE_1..11, 0xb..0x1a MAGAZINE_TASK_1..16.
u32 mag_thumb_hash(int i);
// GetCareerMagIndex: the index of that hash (the static table is the thumb order), else 0.
int mag_career_index(u32 hash);
// IsOnlineEvent: MAGAZINE_TASK_13..16.
bool mag_is_online(u32 hash);
// The career's magazine i (career + 0x13a8 + i * 0x454).
static inline u8* mag_career_mag(u8* career, int i) {
	return career + MAG_CAREER_BASE + i * MAG_SIZE;
}
// FillACareerMagFromGeneratedMagazine: filled = 1, the career car (career +0, unless online) with a
// level-3 part 0x74 swapped for a lower one of its group, then GetNewMagazineForEvent's random
// picks through FillValuesFromMemoryImagedMagazine.
void mag_fill_from_generated(u8* career, u32 hash, u8* mag);
// AreThereTaskMagazinesWonButNotViewed (the GC reads the global career; the port passes it).
bool mag_task_won_not_viewed(const u8* career);
// The commit-win half of CommitWinEvent 0x801b65d8 for EventDesc d: its type-1 rewards' magazines,
// then the task magazines won but neither filled nor viewed. Returns how many were filled.
int mag_commit_win(u8* career, const u8* d);

// ---- Magazine tasks (16 of them: task t is career magazine 0xb + t) ----------------------------
// HasCompletedMagazineTask 0x801b6280: career +0x88a0 + t. PORT note: retail never sets that array
// (only Reset / the copy operator touch it), so it is always false and every check re-runs; the
// trigger is idempotent, so that is harmless.
bool mag_task_done(const u8* career, int task);
// TriggerMagazineTaskEventCompletion 0x801b62a4: magazine (GetCareerMagIndex("MAGAZINE_TASK_1") +
// t) +1 = won; tasks 12..15 (the online ones) are filled from the generator at once. CommitWinEvent
// fills the rest (mag_commit_win) and MagazineGiveth shows them.
void mag_trigger_task(u8* career, int task);
// CheckForMagazineTaskCompletion_PhysicsUpgrades 0x801289f8 (InstallPhysicsUpgrade): tasks 0 / 1 / 2
// when every physics path but 9 / 10 (career +0x2e0 + 4 * path, PhysicsUpgradeSpecification) is at
// level 1 / 2 / 3.
void mag_check_physics(u8* career);
// CheckForMagazineTaskCompletion_VisualUpgrades 0x80128b5c (InstallPart): the career car's ride
// (FECarConfig::BuildRide of career +0; the caller resolves it) -- task 3 at reputation >= 1, tasks
// 4..7 by its visual parts' levels.

void mag_check_visual(u8* career, const CarPart* const ride[CP_NUM_SLOTS], float reputation);
// CheckForMagazineTaskCompletion_BeatingPresetBestTimes 0x80129240 (CommitHighScoresPostRace, hard
// only): best lap (ms) under the track's preset time -- track 1001..1100 task 9, 1101..1200 task 11,
// 1201.. task 8.
void mag_check_best_time(u8* career, float lapMs, float presetMs, int track);
// CheckForMagazineTaskCompletion_BeatingPresetDriftScore 0x801292c8: task 10 when best lap score /
// laps beats a quarter of the preset and the track is past 1300.
void mag_check_drift(u8* career, int track, int bestLapScore, int preset, int laps);
