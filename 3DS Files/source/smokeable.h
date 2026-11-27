/* NFSUG-3DS smokeable.h -- new for UG1 (TASKS.md #107): the road signs, lamp posts, cones,
 * barrels and boxes a car knocks over (retail's Smokeables; docs/retail_smokeables.md).
 *
 * The race's TRACKB holds the SmokeableInfos (chunk 0x34026) and SmokeableSpawners (0x34027) and
 * their hulls (0x80034020); TRACKS/<stream>/SMOKE.BIN (tools/smoke_pack.py) holds the models and
 * the scenery instances track_pack.py leaves out of the sections for this file to draw.
 *
 * Retail (SpeedPS.elf):
 *   SpawnSmokeables 0x801a82e4            a VirginSmokeable per spawner (FilterSmokeablePerTrack
 *                                         0x801a8200 drops track 1201's reverse cones)
 *   ConvertToSmokeable 0x801a8c6c         a car reaches the virgin: a Smokeable (ctor 0x801a8e6c)
 *                                         takes the instance's place, lifted off the ground
 *   Smokeable::Move 0x801a9c98            0.01 s Euler steps, ConsiderSleeping, CheckTimers
 *   Smokeable::ConsiderImpulse 0x801aa5f8 the anchor (collworld.c smoke_consider)
 */
#pragma once
#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

#include "collworld.h"

// After trackworld_load: `trackb` is the race's (trackworld_trackb; its hull chunks are read in
// place), `track` the race number, `reverse` its direction.
bool smokeable_load(const char* gameDir, const char* stream, const u8* trackb, u32 len, int track, bool reverse);
// Before trackworld_free (the hulls live in its TRACKB).
void smokeable_free(void);
// Before the cars' collision step: the virgins a car is about to reach become smokeables in `w`.
void smokeable_pre_step(CollWorld* w, const CwCarStep st[CW_MAX_CARS], float dt);
// After the step: Smokeable::Move for each (gravity, the ground, sleeping, the timers).
// `player` (NULL: none) for DeleteFarAwaySmokeableCollisionBodies.
void smokeable_update(CollWorld* w, float dt, const float player[3]);
// With the scenery: the standing instances and the loose smokeables.
void smokeable_draw(const C3D_Mtx* vp, const float eye[3]);
// For the log: spawners, live smokeables, knocked loose so far, drawn last frame.
void smokeable_stats(int* spawners, int* live, int* knocked, int* drawn);
