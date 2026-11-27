/* NFSUG-3DS worldobj.h -- new for UG1 (TASKS.md #106): the race's world objects, the cohort-0
 * WorldObjectInfo records of its TRACKB (chunk 0x3B300): spinning signs, revolving doors, the
 * trolleys, track 1004's plane and the drag tracks' train (docs/retail_world_objects.md).
 *
 * Their models and anims are TRACKS/<stream>/PROPS.BIN (tools/worldobj_pack.py); the records and
 * the EventManager triggers that start the plane (0x10009) and the train (0x10006) are read in
 * place from the race's TRACKB at load.
 *
 * Retail (SpeedPS.elf):
 *   WorldObject ctor 0x8017f2cc / AnimationMover 0x80181240   the anim controller: speed (0 -> 1),
 *                                         flags (0 -> 0x12 loop, else | 2)
 *   AnimationMover::DoTimestep 0x801816fc the node: the anim's bone x the placement
 *   CAnimCtrl::AdvanceAnimTime 0x800856ac frame += dt x speed x 30; 0x10 wraps, 0x20 stops at
 *                                         the end, 0x80 frozen until SetPlay 0x8008569c
 *   TrainCar ctor 0x80183ce8 / TrainEngine ctor 0x80183e70    car n starts at frame 6n, the
 *                                         engine at 6 x the number of cars
 *   Car::TriggerEvents 0x80026c04         0x10009 plays XO_PlaneA_1b_01, 0x10006
 *                                         SetTrainInMotion 0x80183f94
 */
#pragma once
#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

// After trackworld_load: `trackb` is the race's (trackworld_trackb); `reverse` the race direction.
bool worldobj_load(const char* gameDir, const char* stream, const u8* trackb, u32 len, bool reverse);
void worldobj_free(void);
// World::DoTimestep's movers: the anim clocks; `player` fires the triggers it is in.
void worldobj_update(float dt, const float player[3]);
// After the scenery (opaque, then blended).
void worldobj_draw(const C3D_Mtx* vp, const float eye[3]);
// Track 1004's plane (XO_PlaneA_1b_01) where it is now; false with no plane. PlaneSoundObject
// 0x8014cacc / SoundObject::Update 0x8014be5c follow it for the flyover (ambstream_set_plane).
bool worldobj_plane_pos(float out[3]);
// The objects whose WorldObjectInfo +0x6c SoundHash is bStringHash(soundName) (e.g.
// "TrolleySoundObject"): their positions and velocities (m/s) this frame. Returns how many.
int worldobj_sounding(const char* soundName, float pos[][3], float vel[][3], int max);
// For the log: objects loaded / drawn last frame.
void worldobj_stats(int* loaded, int* drawn);
