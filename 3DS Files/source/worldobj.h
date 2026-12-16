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

#include "collworld.h"

// After trackworld_load: `trackb` is the race's (trackworld_trackb); `reverse` the race direction.
bool worldobj_load(const char* gameDir, const char* stream, const u8* trackb, u32 len, bool reverse);
void worldobj_free(void);
// World::DoTimestep's movers: the anim clocks; `player` fires the triggers it is in.
void worldobj_update(float dt, const float player[3]);
// WorldObject::SetCollisionVolume 0x8017f790 for each object with a CollisionVolumeHash (+0x08):
// a WorldObjectCollisionBody in `w` (after coll_world_init; the TRACKB's polytopes loaded by
// smokeable_load). Returns how many.
int worldobj_coll_init(CollWorld* w);
// The bodies to their objects' poses and velocities (over `dt`), before the cars' collisions.
void worldobj_coll_sync(CollWorld* w, float dt);
// MobileTopologyCoordinate::GetElevation 0x8017dc38 over the flat-topped objects
// (FlatMobileTopology): `z` is the topology's elevation under `p` and *hit whether it had one;
// `box` the asker's TopologyCoordinate box (min x, min y, max x, max y). A top wins when it is
// higher -- either one over p.z + 1 m counting 50000 m lower -- or when the topology had nothing.
// Returns the elevation, with *terrain, n and *hit set from a winning top.
float worldobj_mobile_elevation(const float box[4], float z, const float p[3], int* terrain, float n[3], bool* hit);
// After the scenery (opaque, then blended).
void worldobj_draw(const C3D_Mtx* vp, const float eye[3]);
// Track 1004's plane (XO_PlaneA_1b_01) where it is now; false with no plane. PlaneSoundObject
// 0x8014cacc / SoundObject::Update 0x8014be5c follow it for the flyover (ambstream_set_plane).
bool worldobj_plane_pos(float out[3]);
// The objects whose WorldObjectInfo +0x6c SoundHash is bStringHash(soundName) (e.g.
// "TrolleySoundObject"): their positions and velocities (m/s) this frame. Returns how many.
int worldobj_sounding(const char* soundName, float pos[][3], float vel[][3], int max);
// The drag tracks' train: its TrainEngine (XO_Train_EngineA_1b_3001, WorldEntity 0x24cebc53)
// and its first TrainCar (TrainEngine +0x94, the tail: AddTrainCar 0x80183f44). Each one's
// AnimationMover: IsPlaying 0x80181ec8 (CAnimCtrl +0x34 & 0x80 clear), the frame (+0x64), the last
// frame (+0x60) and the speed (+0x5c). False with no train.
typedef struct {
	bool playing;
	float frame, end, speed;
} WoAnimState;
bool worldobj_train(WoAnimState* engine, WoAnimState* tail);
// AnimationMover::GetWorldPositionAtFrame 0x80181d98 on the engine.
bool worldobj_train_engine_pos_at(float frame, float out[3]);
// The engine's AnimationMover +0x58 (ctor: 99999): the seconds until Car::TriggerEvents means to
// start the train.
float worldobj_train_delay(void);
void worldobj_train_set_delay(float s);
// True while the player's car is in the train's trigger (0x10006) this frame.
bool worldobj_train_triggered(void);
// TrainEngine::SetTrainInMotion 0x80183f94: every TrainCar and the engine play.
void worldobj_train_start(void);
// For the log: objects loaded / drawn last frame.
void worldobj_stats(int* loaded, int* drawn);
