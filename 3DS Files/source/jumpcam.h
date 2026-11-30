/* NFSUG-3DS jumpcam.h -- new for UG1: the jump cameras, Player zones 6 and 7
 * (docs/retail_jump_camera.md).
 *
 * Retail (SpeedPS.elf): Car::FinishMovement 0x80024f3c predicts a jump (AverageAir 0x80028f70)
 * every 8th frame. When the jump is fast, high and long enough for the Jump Cameras slider
 * (TheRaceParameters +0x122), Player::RequestZone 0x8002d2d0 enters zone 6. Zone 6 slows the world
 * to 0.4 (World::SetTimeScale, at most 8 s of real time) and puts a TrackCarCameraMover
 * (ChangeCameraMover 0xf) at the road's edge ahead. Halfway through the predicted air time the
 * camera crosses to the other edge (zone 7, mover 0x10). Landing ends the zone
 * (ClearZone 0x8002d82c). MixUpdate sets mix type 7 while the zone is 6 or 7.
 */
#pragma once
#include <stdbool.h>

#include "trackroute.h"

// What FinishMovement and RequestZone read.
typedef struct {
	float pos[3];       // Car +0x5c
	float vel[3];       // Car +0x6c
	float speed;        // Car +0x3d0
	int wheelsOnGround; // Car +0x3c8
	float restHeight;   // PORT: carsim_rest_height (AverageAir averages the four wheels' bottoms)
	float downforce;    // AverageAir: 0.3 x speed x (CarPhysicsInfo +0x264 + +0x268) / +0x110
	bool wild;          // Car +0x38 == 1: DampeningMode 1, after a wild collision (carsim dampMode)
	int slider;         // TheRaceParameters +0x122: the Jump Cameras slider, 0 (off) .. 255
	bool allowed;       // RequestZone: the race coordinator Racing (4), no NIS, one player
	int track;          // TheRaceParameters: the track number (1001 / 1002 have an excluded spot)
	const TrackRoute* route;     // PORT: the player's place on the routes (retail: its FuturePoints)
	const TrackRoutePoint* point;
	int line;           // the car's driving line (Car +0x2c's GetDrivingLine, at least 0)
	bool backwards;     // the car drives the routes backwards (FuturePointsBackwards)
} JumpCamCar;

// Clears the zone and the time scale (a new race, or the race's end).
void jumpcam_reset(void);
// PORT test hook (DebugJumpHold=): a landing doesn't end the zone and the world runs at 0.02, so
// the shot stays still for its 8 s (screenshots).
void jumpcam_set_test_hold(bool on);
// One frame of real time `dt`. Returns the world's timestep (World::GetTimestep: dt x the scale).
float jumpcam_update(const JumpCamCar* c, float dt);
// The zone: 0 none, 6 the jump camera, 7 its second shot.
int jumpcam_zone(void);
// CheckForWildCollision 0x8006d940's crash camera: the player's car in a hard two-car hit. With
// no zone 6 / 7 already, when IsJumpCamAvailable (the road ahead) passes, RequestZone(6) as a
// jump's. True when zone 6 starts.
bool jumpcam_crash(const JumpCamCar* c);
// How many times ClearZone has ended zone 6 or 7 (the caller's SetDamageToZero).
int jumpcam_clears(void);
// The jump camera's eye, look and FOV (TrackCarCameraMover), when the zone is 6 or 7.
bool jumpcam_view(const float carPos[3], float eye[3], float look[3], uint16_t* fov);
