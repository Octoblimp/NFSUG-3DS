// traffic -- retail's traffic cars around the AI's TrafficController: the TrafficTeleporter (Speed.elf
// AI/TrafficTeleporter.cpp, 0x801ab6dc..0x801ae7a0) that places them on the race's traffic routes
// and re-places them out of the players' sight, and the TrafficMover (0x8017ca90..0x8017d270), the
// kinematic bicycle model that moves a traffic car along its controller's steering and pedals until a
// collision hands it to the car physics. The cross traffic (ambient cars) comes from the track's
// CrossTrafficEmitters (trackroute.h). The TrafficController itself (Think, the BeTrafficCar and
// BeAmbientTrafficCar goals, DriveTrafficLane / AvoidAvoidableAsTraffic) is aidriver.c's
// ai_traffic_*. New for NFSUG-3DS (TASKS.md #62); docs/retail_traffic.md is the write-up, with every
// constant's address and the list of what is not ported yet.
//
// Retail reads the World (r13 - 0x7b50), pCurrentRace (r13 - 0x7a50), the players (r13 - 0x7ab4),
// TrackInfo::LoadedTrackInfo (r13 - 0x7a0c) and TheRaceParameters (0x802f56d0); here the caller fills
// a TrafficWorld with the same things (PORT).
//
// ---- how racescene calls it --------------------------------------------------------------------
//
//   static TrafficWorld s_traffic;  static TrafficCar s_tcar[n];   (AiCar inside: keep static)
//   once, after the routes / paths are loaded and each traffic car's carsim_init:
//     traffic_init(&s_traffic, &aiWorld, &race, trackInfo, direction, density, withRaceDir, drag, aiSkill);
//     traffic_add_car(&s_traffic, &s_tcar[i], &sim[i], carClass, 50 + i, 0, bbMin, bbMax, probe, user);
//     (each add is TrafficTeleporter::PlaceNewCar: the car is placed or, NFSUG-3DS, parked for the
//     teleporter); then aiWorld.numTraffic = s_traffic.numCars.
//   every frame, with the players' TrafficPlayer fields current (World::DoTimestep's order):
//     ai_avoidables_update(&aiWorld);                   // AvoidableUpdate
//     traffic_step_teleporter(&s_traffic, dt);          // TrafficTeleporter::DoTimestep
//     traffic_think(&s_traffic, &s_tcar[i], dt);        // Car::Think + Drive, per traffic car
//     then move each car by traffic_movement(): TRAFFIC_MOVE_KINEMATIC -> traffic_move (the
//     TrafficMover), TRAFFIC_MOVE_PHYSICS -> the car sim with no RealDriver (ai_move_physics or the
//     collision world's step), TRAFFIC_MOVE_NONE -> nothing; traffic_finish (Car::FinishMovement)
//     for the kinematic ones after the collisions. A TrafficMover car hit by anything:
//     traffic_to_physics (Contact::Resolve's SetToPhysicsMode). After traffic_take_teleported()
//     returns true for a car, drop its collision state (coll_world_reset_car).
//   With collworld.c (racescene does this): a kinematic car's CwCarStep has move = traffic_move and
//   toPhysics = traffic_to_physics (ctx the TrafficCar); a physics one is stepped as an AI racer;
//   the world's step finishes every car's movement, so traffic_finish is not called then.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "aidriver.h"
#include "carsim.h"
#include "race.h"
#include "trackroute.h"

#define TRAFFIC_CARS 8      // PORT: opponents.h's TRAFFIC_MAX (TrackInfo +0xc0's counts are small)
#define TRAFFIC_PLAYERS 2   // World +0x2c0 / +0x2c4: GetDATToClosestPlayer reads two players' distances
#define TRAFFIC_OTHERS 8    // PORT: the AI racers, for TooCloseToAnotherCar's walk of the World's cars
#define TRAFFIC_ROUTES 100  // FillInTotals / GenerateRandomPoint walk routes 0..99

// What moves a traffic car this frame (Car +0x28 through Car::SetMovementMode 0x80024440).
enum {
	TRAFFIC_MOVE_NONE = 0,       // NullMover (mode 0): collisions off, it stays put
	TRAFFIC_MOVE_KINEMATIC = 1,  // TrafficMover (mode 2): traffic_move
	TRAFFIC_MOVE_PHYSICS = 2     // PhysicsMover (1) / MellowMover (3; NFSUG-3DS: the car sim too)
};

// One traffic car: its Car (the CarSim), TrafficController (the AiCar) and TrafficMover.
typedef struct {
	CarSim* sim;
	AiCar ai;               // ai.traffic set; ai.movement is Car +0x28 (AI_MOVE_*)
	CarSimProbe probe;      // the car's ground probe (its own TopologyCoordinate, Car +0x518)
	void* probeUser;
	int number;             // Car +0x8 (DriverInfo's number: 50 + i, AddTrafficCars)
	int index;              // its place in the World's traffic list (World +0x24 + index)
	bool placed;            // NFSUG-3DS: PlaceNewCar found it a spot (retail never makes the car
	                        // otherwise; here it waits, parked and disabled, for the teleporter)
	bool teleported;        // set by every placement / teleport; traffic_take_teleported clears it
	int mode;               // PORT: the mover traffic.c last set up (AI_MOVE_*), -1 none yet
	// TrafficMover (0x24 bytes; ctor 0x8017ca90 from the Car at SetMovementMode(2)):
	float mvPos[2];         // +0xc: the car's x, y
	float mvHeading;        // +0x14: radians (Car +0x3b0 x 2pi / 65536), not wrapped
	float mvSpeed;          // +0x18: m/s, 0 .. 24.5865
	int teleports;          // PORT: stats
} TrafficCar;

// A human player's Car and Player as the teleporter reads them. Fill each frame.
typedef struct {
	const CarSim* sim;           // Car: speed (+0x3d0, sim->speed), forward speed (+0x3cc, sim->fwd)
	const TrackPathCoord* coord; // Car +0x7d8: its pos (FindZone's) and dist (Car +0x7ec)
	TrackRoute* route;           // Car::GetRoute(false) 0x80026a6c
	TrackRoutePoint* point;      // Car::GetRoutePoint(false) 0x80026aa4
	int direction;               // the controller's GetDirectionWithRespectToTrack (vtable +0x8c)
	bool wrongWay;               // Player +0x48c
	int index;                   // Player +0x10: its slot in DoTimestep's minimum-distance array
	int line;                    // its controller's driving line (vtable +0x44; -1 none): a drag
	                             // race's traffic copies it (ChooseRandomValidTrafficLaneInSingleDirection)
} TrafficPlayer;

// Another (non-traffic, non-player) car in the World: an AI racer.
typedef struct {
	const float* dist;  // Car +0x7ec
	const float* pos;   // Car +0x5c: x, y (TooCloseToAnotherCar(bVector2*) 0x801adea0)
	bool active;        // Car +0x4b0
	const bool* poofed; // Car::IsPoofed (+0x890); NULL never
} TrafficOther;

typedef void (*TrafficLogFn)(const char* line);

typedef struct {
	// TrafficTeleporter (ctor 0x801ab6dc).
	float timer;                       // +0x00: to the next round (SetThinkTime)
	int last;                          // +0x04: the round robin's last traffic car
	bool enabled;                      // +0x08: MakeAllTrafficCars(Dis)Appear's (debug toggle)
	uint32_t total;                    // +0x0c: route points on routes with forwards traffic lanes
	uint32_t totals[TRAFFIC_ROUTES];   // +0x10: the running sums, per route

	// What retail reads off globals (PORT).
	AiWorld* world;                    // World::Random's seed, the tick
	const Race* race;                  // pCurrentRace: stage, goTime, the start boundary
	const uint8_t* trackInfo;          // LoadedTrackInfo (+0xc8 / +0xcc / +0xd4 per direction)
	int direction;                     // TheRaceParameters +0xc
	int density;                       // +0x10: 0 none .. 3 heavy
	float withRaceDir;                 // +0x14: the chance a car drives the race direction (0.5)
	bool drag;                         // +0x60 || bIsDragRace (r13 - 0x7a54)
	int aiSkill;                       // +0x124 (PickSkillLevel)
	TrafficPlayer player[TRAFFIC_PLAYERS];
	int numPlayers;                    // NumPlayers (r13 - 0x7aac)
	TrafficOther other[TRAFFIC_OTHERS];
	int numOthers;
	TrafficCar* car[TRAFFIC_CARS];     // World +0x28[+0x24 ..]: the traffic cars
	int numCars;

	TrafficLogFn log;                  // PORT: one line per placement / teleport (NULL: quiet)
	// PORT: counts for logs and tests.
	int placedAtLoad, notPlacedAtLoad;
	int rounds, teleports, failures;
	int ambientPlaced, ambientTeleports;  // PlaceNewAmbientCar / TryToTeleportAmbientCar successes
} TrafficWorld;

// TrafficTeleporter::TrafficTeleporter 0x801ab6dc: FillInTotals (forwards), SetThinkTime, the round
// robin at 0, enabled. Its last step is traffic_choose_primary_spots (below).
void traffic_init(TrafficWorld* t, AiWorld* w, const Race* race, const uint8_t* trackInfo, int direction,
	int density, float withRaceDir, bool drag, int aiSkill);
// The ctor's end: each CrossTrafficEmitter's ChooseNewPrimarySpotMaxTimeAhead 0x801c4778 (8 World
// draws per emitter). Retail's World ctor builds the teleporter every race, right after setting the
// World's seed, so call this then -- with or without traffic -- once the routes are loaded.
void traffic_choose_primary_spots(AiWorld* w);
// The car's TrafficController (ai_traffic_init) and TrafficTeleporter::PlaceNewCar 0x801abdc4 for it
// (CreateNewCar on success). `sim` must be carsim_init'ed. `bbMin` / `bbMax`: the car's collision
// box for its Avoidable (NULL: ai_traffic_init's default, and `halfWidth`, 0 for the box's). Returns
// whether a spot was found.
bool traffic_add_car(TrafficWorld* t, TrafficCar* tc, CarSim* sim, int carClass, int number, float halfWidth,
	const float bbMin[3], const float bbMax[3], CarSimProbe probe, void* probeUser);
// TrafficTeleporter::DoTimestep 0x801ab8f8.
void traffic_step_teleporter(TrafficWorld* t, float dt);
// One traffic car's Car::Think / Drive: ai_traffic_step (TrafficController::Think on its frame,
// PsychoDriver::Drive), then the mover its movement mode asks for.
void traffic_think(TrafficWorld* t, TrafficCar* tc, float dt);
int traffic_movement(const TrafficCar* tc);  // TRAFFIC_MOVE_*
// TrafficMover::Move 0x8017cbcc (only while traffic_movement is TRAFFIC_MOVE_KINEMATIC).
void traffic_move(TrafficCar* tc, float dt);
// Car::FinishMovement 0x80024f3c after traffic_move (carsim_finish_movement; a no-op in the other
// modes, whose car-sim step finishes the movement itself).
void traffic_finish(TrafficCar* tc, float dt);
// Contact::Resolve's Car::SetToPhysicsMode on a traffic car: TrafficController::SetToPhysicsMode
// 0x8018fba0 (MellowMover) and the car sim's state from the car (InitializeStateFromCar).
void traffic_to_physics(TrafficCar* tc);
// CheckForMajorCollisions' inputs (CollisionBody +0x1a, the Collisions' +0x48 sums), before think.
void traffic_set_collisions(TrafficCar* tc, int count, float maxImpulseSum);
// True once after each placement / teleport of the car (then the caller drops its contacts).
bool traffic_take_teleported(TrafficCar* tc);
// Race::SetRaceStage 0x800362fc at stages 3 and 4 (0x80036440..0x8003649c): every traffic car's
// Car +0x4b0 = 1 (TooCloseToAnotherCar counts it from then on) and SetMovementMode(2).
void traffic_set_race_stage(TrafficWorld* t);
// TrafficTeleporter::ResetCar 0x801ad760 (no caller found in Speed.elf; ported, not called).
void traffic_reset_car(TrafficWorld* t, TrafficCar* tc);
// MakeAllTrafficCarsDisappear 0x801ae55c / Reappear 0x801ae5fc (the ToggleTrafficOnOff tweak).
void traffic_make_all_disappear(TrafficWorld* t);
void traffic_make_all_reappear(TrafficWorld* t);
