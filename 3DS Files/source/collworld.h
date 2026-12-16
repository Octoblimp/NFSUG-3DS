// collworld -- the race cars against the track and against each other: retail's CollisionBody /
// witness / contact machinery (Speed.elf physics/Collision*.cpp, GJK*.cpp) for up to
// CW_MAX_CARS dynamic car bodies and the static TrackPolygonCollisionBodies the topology gives
// them. New for NFSUG-3DS, ported from the GameCube build function by function; see collworld.c
// and docs/retail_collision.md sections 6 and 7.
//
// What keeps a car off a wall in UG1 is the topology: every TrackPolygon near the car whose
// plane the car's bounding volumes reach becomes a TrackPolygonCollisionBody (a GJKWafer), a
// witness tracks the GJK distance between it and the car's hull (collision.h's CollPolytope),
// and a hit is backed up to its contact time, pushed apart, given an impulse, and moved on. Two
// cars whose 2D boxes meet get a witness too (GJK between the two hulls), and their contacts go
// in the same time-sorted list as the track contacts.
//
// ---- how racescene calls it ------------------------------------------------------------------
//
//   static CollWorld s_coll;   // big (track bodies, witnesses, a TopoCoord per car): keep static
//
// One car (the player alone; coll_car_world_step steps slot 0 only):
//   once, after carsim_init and coll_car_body_init (and topo_load):
//     coll_world_init(&s_coll, &s_body);
//   every frame, INSTEAD OF carsim_update(&s_sim, &in, ground_probe, &s_probeCoord, dt):
//     coll_car_world_step(&s_coll, &s_sim, &in, ground_probe, &s_probeCoord, dt);
//   after any teleport (carsim_place / carsim_reset, a route reset):
//     coll_world_reset(&s_coll);
//
// Every race car in one world (car-vs-car; World::DoTimestep moves every car, then collides):
//   coll_world_init(&s_coll, body0 or NULL);  coll_world_set_car(&s_coll, slot, &body) per car;
//   every frame, after every car's controls are set (RealDriver input, ai_step), one call:
//     CwCarStep st[CW_MAX_CARS] = {0};  st[k] = {sim, in or NULL (AI), probe, probeUser};
//     coll_world_multi_step(&s_coll, st, dt);
//   after one car's teleport: coll_world_reset_car(&s_coll, slot).
//
// A step does World::DoTimestep's order:
//   1. Car::BeginMovement 0x80024d68 per car: its TopoCoord's interest box (speed x 0.05 + 3 m).
//   2. World::DoTimestepMove 0x8001ef68 -> CarCollisionBody::Move 0x8007247c per car: BeginMove
//      (the pose / velocity snapshot), carsim's RealDriver::Drive + PhysicsMover::Move over dt,
//      UpdatePosition (the 2D box).
//   3. World::DoTimestepCollisions 0x8001f014: expire witnesses, make track bodies and witnesses
//      (car-vs-track and car-vs-car), test every witness, then resolve the earliest contact (back
//      up to its time, separate, impulse on both bodies, re-move the rest of the frame) and
//      retest, at most 20 times a frame for the whole world and 2 per witness.
//   4. Car::FinishMovement 0x80024f3c per car: acceleration, distance, odometer (carsim).
// So for one car the result is carsim_update plus the collisions; with no contact it is exactly
// carsim_update. The probe and its argument are used as carsim_update uses them (the re-moves
// after an impulse probe the ground too). Each car slot owns its own TopoCoord (retail's Car
// +0x518); racescene's probe coordinates are untouched.
//
// Body handles: a track body's index (>= 0), a car's, CW_CAR_HANDLE(slot) = -1 - slot (CW_CAR
// is slot 0), or a smokeable's, CW_SMOKE_HANDLE(i) (TASKS.md #107: the signs, posts and barrels
// smokeable.c owns; see CwSmoke). The witness and contact code asks them through body_* functions
// with retail's virtual calls' meanings.
// Car::AddDamage / AnimateCollisionReaction, the collision effects / sounds and
// CheckForWildCollision (but for its drag-race totalling) are not ported; the stats say what each
// frame did.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "carsim.h"
#include "collision.h"
#include "topology.h"

#define CW_MAX_CARS      12   // PORT: RACE_MAX_CARS (Race::Race's RacingCar[4]) + opponents.h's
                              // TRAFFIC_MAX traffic cars (racescene: slots 4..11)
#define CW_MAX_BODIES    160  // TrackPolygonCollisionBody slot pool (InitCollisionBody 0x8006e040)
#define CW_MAX_WITNESSES 256  // CollisionBodyWitnessSlotPool (0x100, every pair's)
#define CW_MAX_CONTACTS  CW_MAX_WITNESSES
#define CW_CAR_HANDLE(slot) (-1 - (slot))  // a car's body handle (else a track body's index)
#define CW_CAR           CW_CAR_HANDLE(0)
#define CW_MAX_SMOKE     32   // SmokeableSlotPool (SpawnSmokeables 0x801a82e4: 0x20 of 0x4a0)
#define CW_SMOKE_BASE    100000
#define CW_SMOKE_HANDLE(i) (CW_SMOKE_BASE + (i))
#define CW_MAX_WOBJ      16   // PORT: the PC tracks' collidable world objects (at most 6 a track)
#define CW_WOBJ_BASE     200000
#define CW_WOBJ_HANDLE(i) (CW_WOBJ_BASE + (i))

// bMatrix4 as the witness keeps it: rows 0-2 the rotation, row 3 the translation.
typedef struct {
	float r[3][3];
	float t[3];
} CwMatrix;

// GJKWafer (0x1f0 bytes; ctor 0x8007cc40, Init 0x8007cd1c): a track polygon's points, and the
// same pushed back along -normal by the thickness while it is "thick".
typedef struct {
	float p[8][3];         // +0x18 GJKVertex[9] +0x10 (FillGJKWafer's ninth is never made)
	int16_t idx[8];        // the vertices' +0xc
	int count;             // +0x14
	int thick;             // +0x1c8
	float thickness;       // +0x1cc
	float centre[3];       // +0x1d0 the face's points' average
	float centreThick[3];  // +0x1e0 every point's average
} CwWafer;

// GJKPrimitive*: a car hull (GJKPolytope / GJKBoxPoly) or a wafer.
typedef struct {
	const CollPolytope* poly;
	CwWafer* wafer;
} CwPrim;

// SCEA_GJKsimplexPair (GJKWitness +0x4c): the two simplices and what DistanceSqr found.
typedef struct {
	float a[4][3], b[4][3];  // +0x4c / +0x8c world points
	float ca[3], cb[3];      // +0xcc / +0xdc the closest points
	float dir[3];            // +0xec B - A
	int ia[4], na;           // +0xfc / +0x10c the A points' vertex indices
	int ib[4], nb;           // +0x110 / +0x120
} CwSimplexPair;

// GJKWitness (CollisionBodyWitness +8).
typedef struct {
	float dist;                       // +0x00
	int near, colliding;              // +0x04 (<= 0.005) / +0x08 (<= 0.0001)
	float closestA[3], closestB[3];   // +0x0c / +0x1c
	float posA[3], posB[3];           // +0x2c / +0x3c
	CwSimplexPair s;                  // +0x4c
	int warm;                         // +0x124
	CwMatrix mA, mB;                  // +0x128 / +0x1a8 (their transposes +0x168 / +0x1e8)
	int dirty;                        // +0x228
	int thickState;                   // +0x22c
	CwPrim A, B;                      // +0x230 / +0x234
} CwGjk;

// TrackPolygonCollisionBody (StaticCollisionBody, type 3; ctor 0x80072a14).
typedef struct {
	bool used;
	TrackPolygon poly;          // +0x60 (retail: the pool's polygon; here a copy, keyed by rec)
	CwWafer wafer;              // +0x0c's primitive
	float bbMin[2], bbMax[2];   // +0x20 / +0x28 (SetBBoxMinMax: the polygon's box)
	int witnesses;              // +0x18
	int collisions;             // +0x1a
} CwTrackBody;

// CollisionBodyWitness (0x264 bytes; ctor 0x8006e224) with its Collision (0x8006c9e8).
typedef struct {
	bool used;
	int a, b;                   // +0x244 / +0x248 body handles (a: the car whose
	                            // MaybeCreateWitnesses made it; b: a track body, another car or a
	                            // smokeable)
	CwGjk gjk;                  // +0x008
	int resolved;               // +0x24c contacts resolved this frame
	int normalCache;            // +0x260 FindWaferNormal's cached side (smokeables only)
	bool collision;             // +0x250 != 0
	float collStart;            // Collision +0x08 (PORT: seconds of CollWorld clock, not ticks)
	float collLastImpulse;      // Collision +0x0c
	float collStartPoint[3];    // Collision +0x14 the point it began at
	float collPoint[3];         // Collision +0x24 the last contact point
	float collNormal[3];        // Collision +0x54 the last impulse's direction (AddImpulse)
	float collScrape;           // Collision +0x34 the last tangential speed
	float collImpulse[3];       // Collision +0x38 the impulses on A, summed
	float collImpulseSum;       // Collision +0x48 their lengths, summed
	bool collWild;              // Collision +0x10: CheckForWildCollision fired on it
} CwWitness;

// Contact (0x2c bytes; ctor 0x8007350c).
typedef struct {
	float t;                    // +0x08 how far back the contact was (s)
	float sep[3];               // +0x18 Crowbar's push apart
	int a, b;                   // +0x0c / +0x10
	int witness;                // +0x14
} CwContact;

typedef struct {
	int tests;          // TestForContact calls
	int contacts;       // ... that found a contact
	int resolutions;    // contacts resolved (MAX_CONTACT_RESOLUTIONS 20)
	int carHits;        // ... of them between two cars
	int crowbarFails;   // Crowbar gave up (20 pushes)
	int bodies;         // live track bodies after the frame
	int witnesses;      // live witnesses after the frame (a car's: its own)
	float lastT;        // the last resolved contact's backup time
	int lastRec;        // its track polygon's record (TrackPolygon.rec); -1 for a car
	int lastOther;      // a car's: the other car's slot in its last contact, -1 a track body
	float lastNormal[3];// its normal (the world's: A to B; a car's: away from the car)
	float lastJ[3];     // the last impulse on the car (the world's: on any car)
	float maxJ;         // the largest |impulse| on the car this frame
} CwStats;

// A car slot's CarCollisionBody / DynamicCollisionBody state.
typedef struct {
	bool used;                  // coll_world_set_car gave it a body
	bool active;                // stepped this frame with a hull (else AreCollisionsEnabled false)
	bool physics;               // +0x1b: in physics mode (a racer always; a traffic car once
	                            // SetToPhysicsMode ran). Only these make witnesses of their own.
	void (*toPhysics)(void* ctx);  // this frame's CwCarStep.toPhysics / .ctx
	void* ctx;
	CollCarBody* vol;           // its bounding volumes and hull (+0x0c, +0xd4.., +0x114)
	CarSim* sim;                // the Car / RigidBody (the last step's)
	TopoCoord coord;            // Car +0x518: the topology near the car
	float snapR[3][3];          // +0x74 BeginMove's rotation
	float snapPos[3];           // +0xb4
	float snapVel[3];           // +0xc4
	float dt;                   // +0x70 the move's time (GetMaxBackupTime)
	float bbMin[2], bbMax[2];   // +0x20 / +0x28 the 2D box (UpdatePosition)
	float centre[3];            // +0x104 the hull's centre at the snapshot, world
	int witnesses;              // +0x18
	int collisions;             // +0x1a (Car::ResetDampenMode's test)
	float lastPenetration;      // Car +0x12c (PORT: seconds; -1 never)
	float lastBlinkPass;        // Car +0x130 (PORT: seconds; -1 never): a blinking pair's overlap
	CwStats stats;              // this car's part of the last step
	CwStats total;              // summed since it was set / reset
} CwCar;

// A Smokeable (0x4a0 bytes; ctor 0x801a8e6c) as a collision body, type 1: a DynamicCollisionBody
// with a RigidBody (its CG at `pos`). smokeable.c makes and moves it (ConvertToSmokeable,
// Smokeable::Move); collworld gives the cars witnesses with it and asks it the virtuals below.
// PORT: it moves outside the cars' step (Interpolate / Backup see it where it is) and has no
// witnesses of its own with the track (smokeable.c keeps it on the ground).
typedef struct {
	bool used;
	bool awake;                 // +0x496 (Awaken 0x801aaad4 / PutToSleep 0x801aaa94)
	const CollPolytope* prim;   // +0xc: FindGJKPolytope(info +0x80, info +0xb0), else `own`
	CollPolytope own;           // GJKBoxPoly(-1.5 .. 1.5, DAT_80288b60 / b64)
	float pos[3];               // RigidBody +0x18 (the CG)
	float R[3][3];              // +0x28 (rows: the body's axes)
	float v[3], w[3];           // +0x8c / +0xac the velocities (world)
	float massInv;              // +0x134
	float invI[3][3];           // the body frame's inverse inertia (info +0x30's, inverted)
	float bbMin[2], bbMax[2];   // +0x20 / +0x28 (UpdatePosition: pos -+ radiusXY)
	float radiusXY;
	float threshold;            // +0x144 the anchor (info +0xc4); 0 once broken loose
	float offset[3];            // info +0xb0: the CG from the model's origin, model frame
	float bounce, friction;     // info +0xcc / +0xe0
	int terrain;                // info +0xd0 (the effects' TerrainType)
	int category;               // info +0xd8 (MatchSmokeableCategory: the sounds' SmokeableCategory)
	bool rolled;                // +0x49c a WATER_DRUM's roll sound has played (stSmokableCollision)
	int witnesses, collisions;  // +0x18 / +0x1a
	float touchCar;             // +0x154 the last time a car touched it (IsTouchingACar), clock
	float awokeAt;              // +0x150 the first Awaken (-1 never), clock
} CwSmoke;

// A WorldObjectCollisionBody (0x3f4 bytes; ctors 0x801a282c / 0x801a2954), type 4: a
// DynamicCollisionBody with no RigidBody (+0x60 0), so GetMassInverse 0 (0x802885a8), the zero
// inertia (0x80307ce8), ApplyImpulse nothing; its pose and velocities are its WorldObject's
// (GetPosition / GetVelocity / GetAngularVelocity 0x8017f900..), bounciness 0.1 (0x802885c0),
// friction 0.3 (0x802885c4), terrain 0 (0x801a306c). worldobj.c makes and moves it.
// PORT: it moves outside the cars' step (Interpolate / Backup see it where it is).
typedef struct {
	bool used;
	bool enabled;               // !+0x19
	CollCarBody vol;            // +0xc the primitive and BuildBoundingVolumes' radii
	float pos[3];               // the WorldObject's world matrix row 3
	float R[3][3];              // and rows 0..2
	float v[3], w[3];           // its velocity and angular velocity (world)
	float bbMin[2], bbMax[2];   // +0x20 / +0x28 (UpdatePosition: pos -+ radiusXY)
	int witnesses, collisions;  // +0x18 / +0x1a
} CwWobj;

typedef struct CollWorldS {
	CwCar car[CW_MAX_CARS];
	CwWobj wobj[CW_MAX_WOBJ];        // worldobj.c's (handles CW_WOBJ_HANDLE(i))
	CwSmoke smoke[CW_MAX_SMOKE];     // smokeable.c's (handles CW_SMOKE_HANDLE(i))
	CwTrackBody body[CW_MAX_BODIES];
	CwWitness witness[CW_MAX_WITNESSES];
	int order[CW_MAX_WITNESSES];     // the witness list, oldest first
	int nOrder;
	CwContact contact[CW_MAX_CONTACTS];  // the sorted contact list
	int nContacts;
	float clock;                     // PORT: the world ticker (r13-0x5508), seconds
	bool enabled;                    // !r13-0x7874 and !CollisionBody +0x19
	CwStats stats;                   // the last step's
	CwStats total;                   // summed since init / reset (bodies / witnesses: peaks)
	// NFSUG-3DS (style points): called from Collision::AddImpulse for each of its impulses, with
	// the witness's index (MiscStyleManager::RegisterCollisionImpulse's caller). NULL: none.
	void (*impulseHook)(void* ctx, const struct CollWorldS* w, int witness);
	void* impulseCtx;
	// NFSUG-3DS (#100, particles): Collision::AddImpulse's terrain effects. ta / tb are the two
	// bodies' TerrainTypes (a car 28, a track polygon its own; GetTerrainType 0x8006da34 picks by
	// priority, particles_collision_terrain), p the contact point, j the impulse, scrape the
	// tangential speed, vel the slower body's velocity (the scrape's inherit). The hook gates on
	// the player's distance.
	void (*fxHook)(void* ctx, int ta, int tb, const float p[3], const float j[3], float scrape,
		const float vel[3]);
	void* fxCtx;
	// NFSUG-3DS (cardamage.c): CarCollisionBody::ApplyImpulse's AddDamage 0x80072828 for car slot
	// `slot`: |J| (the scaled impulse's) and the contact r (from the centre of gravity, world axes).
	void (*damageHook)(void* ctx, int slot, float impulse, const float r[3]);
	void* damageCtx;
	// A drag race (TheRaceParameters +0x60 / bIsDragRace): CheckForWildCollision 0x8006d204 totals
	// a car (Car +0x85c) on an impulse of 35 or more (DAT_8026f0e0; |impulse| held at 50). The
	// caller reads and clears `totalled`.
	bool drag;
	bool totalled[CW_MAX_CARS];
	// CheckForWildCollision's other arm: a car in DampeningMode 0 hit at 30 or more in a two-car
	// collision goes to mode 1 and gets the spin / flip kicks (`wild`, for the caller's log); at 35
	// or more its crash camera (0x8006d940) is asked for (`crash`; the caller checks the drift
	// race, the human and the jump camera). The caller reads and clears both. `seed`: World::Random's
	// (World +0x2d0); NULL uses bRandom's default seed.
	bool wild[CW_MAX_CARS];
	bool crash[CW_MAX_CARS];
	uint32_t* seed;
	// NFSUG-3DS (#96c): a car slot the caller marks a ghost meets no other car (no witness either
	// way): a remote racer's puppet, which its owner's console drives. It still meets the track
	// and the smokeables. Kept across coll_world_set_car; coll_world_init clears it.
	bool ghost[CW_MAX_CARS];
} CollWorld;

// One car's part of a multi-car step.
typedef struct {
	CarSim* sim;             // NULL: the slot sits this frame out (no move, collisions off)
	const CarSimInput* in;   // NULL: an AI car (controls already set by PsychoDriver::Drive)
	CarSimProbe probe;
	void* user;              // the probe's argument
	// NFSUG-3DS (traffic, TASKS.md #62): all NULL for the player and the racers.
	// move: Car::Move's mover when it is not the PhysicsMover (a traffic car's TrafficMover,
	// traffic.c): called instead of carsim_drive_and_move. Such a car is not in physics mode: it
	// makes no witnesses of its own, but the cars that are find it (MaybeCreateWitnesses).
	// toPhysics: Car::SetToPhysicsMode, which Contact::Resolve calls on a car not in physics mode
	// before it backs the car up (then the car is in physics mode for the rest of the frame).
	void (*move)(void* ctx, float dt);
	void (*toPhysics)(void* ctx);
	void* ctx;
} CwCarStep;

// `body` becomes car slot 0 (coll_car_body_init's; it must outlive the world); NULL leaves every
// slot empty. Collisions are on.
void coll_world_init(CollWorld* w, CollCarBody* body);
// PORT: car slot `slot` (0..CW_MAX_CARS-1) gets `body` (NULL empties it); drops what the slot
// had. False for a bad slot.
bool coll_world_set_car(CollWorld* w, int slot, CollCarBody* body);
// Drops every witness, Collision and track body (after a teleport of the one car).
void coll_world_reset(CollWorld* w);
// PORT: drops car `slot`'s witnesses (car-vs-track and car-vs-car) and Collisions, and the track
// bodies left with none (after that car's teleport).
void coll_world_reset_car(CollWorld* w, int slot);
// One frame of every car in `step` (indexed by slot) with collisions; see the top of this file.
// A slot with no body or no hull that has a sim still moves, without collisions.
void coll_world_multi_step(CollWorld* w, const CwCarStep step[CW_MAX_CARS], float dt);
// PORT: how many coll_world_multi_step calls of dt / n a frame of `dt` takes. Retail steps the
// world at 60 Hz, under a metre a step at race speed; a 3DS race frame (12-15 FPS) as one step
// moves a car 4 m and more, past a barrier's wafer before any test sees it. So no car in `step`
// moves more than CW_STEP_REACH a step (at most CW_MAX_SUBSTEPS).
#define CW_STEP_REACH 0.75f
#define CW_MAX_SUBSTEPS 8
int coll_world_substeps(const CwCarStep step[CW_MAX_CARS], float dt);
// NFSUG-3DS (#107): smokeable `i` (0..CW_MAX_SMOKE-1) gone: its witnesses and Collisions dropped,
// the slot free.
void coll_world_smoke_free(CollWorld* w, int i);
// NFSUG-3DS: world object body `i` (0..CW_MAX_WOBJ-1) moved: its 2D box from pos and
// vol.radiusXY (DynamicCollisionBody::UpdatePosition 0x80070cb4).
void coll_world_wobj_moved(CollWorld* w, int i);
// World object body `i` gone: its witnesses and Collisions dropped, the slot free.
void coll_world_wobj_free(CollWorld* w, int i);
// RigidBody::ApplyImpulse for a smokeable: `j` at `r` (from its CG, world).
void coll_smoke_apply_impulse(CwSmoke* s, const float j[3], const float r[3]);
// Its world inverse inertia (RigidBody +0x138: R^T invI R, as the impulses apply it).
void coll_smoke_world_inv_inertia(const CwSmoke* s, float o[3][3]);
// NFSUG-3DS: car `slot`'s CollisionBody +0x1a (its live Collisions) and the largest of those
// Collisions' +0x48 impulse sums: what TrafficController::CheckForMajorCollisions 0x8018faac reads
// (traffic_set_collisions). 0 / 0 for an empty or bad slot.
void coll_world_car_collisions(const CollWorld* w, int slot, int* count, float* maxImpulseSum);
// NFSUG-3DS (AI, IJustGotHit): car `slot`'s live Collisions with other cars, in list order: the
// other car's slot and the Collision's +0x48 impulse sum (AIAction::
// GetMostImportantNearbyCollidingAvoidable 0x8004fe64's walk of GetCollision). Returns how many
// (at most `max`).
int coll_world_car_hits(const CollWorld* w, int slot, int other[], float impulseSum[], int max);
// NFSUG-3DS: one of car `slot`'s live Collisions has a wallish track polygon (Collision::
// IsWallInvolved 0x8006dd0c), what the AI's nitrous reads (AiCar.wallContact).
bool coll_world_car_touches_wall(const CollWorld* w, int slot);
// NFSUG-3DS: PsychoDriver::Drive's wall test (0x80064010): one of car `slot`'s Collisions involves
// a wall, had an impulse (+0x0c) less than `within` seconds ago and sums (+0x48) over `minSum`.
bool coll_world_car_hit_wall(const CollWorld* w, int slot, float within, float minSum);
// NFSUG-3DS: car `slot`'s live Collisions (CollisionBody::GetCollision 0x80070524 over its +0x1a
// count), what AIAction::GetCollisionClassification reads: the seconds since each began (+0x08)
// and its last contact point (+0x24, world). How many (at most `max`).
typedef struct {
	float age;
	float point[3];
} CwCarColl;
int coll_world_car_collision_list(const CollWorld* w, int slot, CwCarColl out[], int max);
// NFSUG-3DS (style points): witness k as MiscStyleManager reads it. False when the slot is not
// in use or HasExpired 0x8006e89c says so. *a / *b: car slots, or -1 for a track body; *wall:
// Collision::IsWallInvolved 0x8006dd0c; *near: GJKWitness::IsColliding 0x8007bdec's answer;
// *dist the GJK distance (+0x08); *collision whether it has a Collision (+0x250), with its
// +0x48 impulse sum and +0x08 start (CollWorld clock seconds). *smoke: the Smokeable's slot in
// w->smoke when one is a body (Collision::GetSmokeable 0x8006dcb0), else -1.
typedef struct {
	int a, b, smoke;
	bool wall, near, collision;
	float dist, impulseSum, start;
} CwWitnessInfo;
bool coll_world_witness_info(const CollWorld* w, int k, CwWitnessInfo* out);
// The live witnesses in list order (r13-0x5944: oldest first): index i of n.
int coll_world_witness_count(const CollWorld* w);
int coll_world_witness_at(const CollWorld* w, int i);
// Car slot `slot`'s body's linear velocity (the RigidBody's; vt +0x24), false with none.
bool coll_world_car_velocity(const CollWorld* w, int slot, float v[3]);
// One frame of car slot 0 alone (the other slots sit it out). `in` NULL: an AI car.
void coll_car_world_step(CollWorld* w, CarSim* c, const CarSimInput* in, CarSimProbe probe, void* user,
                         float dt);
