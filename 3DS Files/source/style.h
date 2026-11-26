// NFSUG-3DS style -- retail's style points (TASKS.md #63): StyleMoment, StylePointsAccumulator and
// MiscStyleManager from the GC debug build (Speed.elf, misc/StylePoints.cpp):
//
//   LoaderStyleMomentsInfo 0x80037c84 (GLOBALB chunk 0x34a07: 31 StyleMomentsInfo records,
//   0x20 bytes, at r13-0x7a40), StyleMoment (0x48 bytes): ctor 0x80037e28, Update 0x80037e84,
//   CalculateNewPoints 0x80038018, Trigger 0x800380c4, Cancel 0x800381b4, ForceDone 0x800381f8,
//   Reset 0x80038234, Deactivate 0x800382a0, IncMultiplier 0x80038384. StylePointsAccumulator
//   (Player +0x984): ctor 0x800383c4, Update 0x80038544, TriggerMoment 0x8003871c, AbortMoment
//   0x80038750, ClearMultiplier 0x8003879c, ForceFinishAll 0x800387d0, GetRaceStylePoints
//   0x80038840. MiscStyleManager (Player +0xa70): ctor 0x80039f18, Update 0x80039f94,
//   GetTimeSinceLastCollision 0x8003a234, DirtyCleanRun 0x8003a2b0, DetectCleanRun 0x8003a2c4,
//   DetectAirTime 0x8003a464, DetectNearMiss 0x8003a58c, DetectPowerSlide 0x8003a8e0, Detect360
//   0x8003a9a4, DetectMiscellaneous 0x8003aaec, DetectShortcut 0x8003ac04,
//   RegisterCollisionImpulse 0x8003aca0. The nitrous purge is Player::RacingJoyHandler's
//   (0x80033090). Constants are named where they are used (style.c).
//
// The port has one player, offline: the moments enabled are those whose record mask has bit 1
// (the ctor's mask for a game neither online, split-screen nor DAT_802f56fc). A drift race's
// DriftManager (drift.c) runs between the MiscStyleManager and the accumulator, as
// Player::UpdateGameState orders them, and drives DRIFT, BONUS ZONE, WALL IMPACT, CHAINED DRIFT and
// the KING DRIFT levels (4..10) through the functions at the end of this header.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "collworld.h"
#include "race.h"

#define STYLE_MOMENTS 31   // eStyleMomentType 0..0x1e

// eStyleMomentType, as the records name them (their language hashes).
enum {
	STYLE_DRIFT = 0, STYLE_BONUS_ZONE = 1, STYLE_WALL_IMPACT = 2, STYLE_CHAINED_DRIFT = 3,
	STYLE_POWERSLIDE = 0x0b, STYLE_HANG_TIME = 0x0c, STYLE_VICTORY = 0x0d, STYLE_NOS_PURGE = 0x0e,
	STYLE_HIT_TRAFFIC = 0x0f, STYLE_LEAD_LAP = 0x10, STYLE_CLEAN_SECTION = 0x11, STYLE_CLEAN_LAP = 0x12,
	STYLE_CLEAN_RACE = 0x13, STYLE_SHORTCUT = 0x14, STYLE_BEST_LAP = 0x15, STYLE_NEAR_MISS = 0x16,
	STYLE_360 = 0x19, STYLE_DRAFTING = 0x1a, STYLE_TIME_BONUS = 0x1b, STYLE_HEAD_START = 0x1c,
	STYLE_TOTALLED = 0x1d, STYLE_BLOWN_ENGINE = 0x1e,
};

// What the moments read from the player each frame (PORT: retail reads its Player and Car).
typedef struct {
	const Race* race;
	const RacingCar* rc;      // Car +0x1c's DriverInfo: the player's RacingCar
	bool finished;            // Player +0x58 (Race::finishFrame)
	float dt;                 // r13-0x6880, the frame's seconds
	int wheelsDown;           // Car +0x3c8
	float speed;              // Car +0x3d0, |velocity| m/s
	float fwdSpeed;           // Car +0x3cc (CarState +0x38c): GetYaw's gate
	float vel[2];             // Car +0x6c / +0x70
	uint16_t heading;         // Car +0x3b0
	float upZ;                // Car +0xb4: the up row's z
	float yawRate;            // Car +0xd4: the angular velocity's z, rad/s
	float height;             // Car +0x64 - CarPhysicsInfo +0x08 - the ground's elevation there
	int collisions;           // Car +0x3c's CollisionBody +0x1a
	bool blinking;            // Car::IsBlinking
	float pos[2];             // the TrackPathCoordinate's position (Car +0x7d8), for FindZone
	int direction;            // the race direction (FindZone's)
	int nosStart;             // CarState +0x3b8's Timer: a new value is a new burn
	const CollWorld* coll;    // the collision world (the near-miss scan)
	bool carBlink[CW_MAX_CARS];  // each car slot's Car::IsBlinking
	// A drift race's (TheRaceParameters +0x64): DriftManager::Update runs (drift.c).
	bool drift;
	int terrain[4];           // Car +0x350: each wheel's eTerrainType (3 a bonus zone)
	bool wrongWay;            // Player +0x48c: DetectWrongWay's answer
} StyleInput;

// One moment as FEUpdateStylePoints hands it to the HUD (the frame's list).
typedef struct {
	int type;        // +0x0c
	int state;       // +0x10: 0 shown, 3 done, 4 cancelled
	int mult;        // +0x1c
	float points;    // +0x24
	uint32_t name;   // its record's language hash
	bool continuous; // its record's +6
} StyleHudMoment;

// LoaderStyleMomentsInfo over GLOBALB. False without the chunk.
bool style_load(const uint8_t* globalB, uint32_t len);
// Player's ctor: a new StylePointsAccumulator and MiscStyleManager (the race's start); the
// moments on are those of the race's kind (drift, drag, else a circuit / sprint / knockout).
void style_start(bool drift, bool drag);
// Player::UpdateGameState's MiscStyleManager::Update then StylePointsAccumulator::Update, once a
// frame after the race's step. `hud` false: FEUpdateStylePoints' feature bit is off (the list is
// not kept).
void style_update(const StyleInput* in, bool hud);
// The CollWorld impulse hook (Collision::AddImpulse -> RegisterCollisionImpulse); ctx unused.
void style_collision_hook(void* ctx, const CollWorld* w, int witness);
// GetRaceStylePoints(false): the total kept by the last update.
int style_race_points(void);
// The moments queued for the HUD since the last call (oldest first); returns how many.
int style_take_hud_list(StyleHudMoment* out, int max);
// The language hash of moment type t's name, 0 without the table.
uint32_t style_name(int type);
// PORT: the per-type totals (StyleMoment +0x2c), for the log.
float style_moment_total(int type);
// StyleMoment +0x30 (the longest it ran, seconds) and +0x34 (its most points in one go), as
// FinishedRaceStatsEntry::Construct 0x800ba1ec reads them off the accumulator's first moment.
float style_moment_best_dur(int type);
float style_moment_best_points(int type);

// ---- what DriftManager (drift.c) reaches into ----
void style_trigger(int type, float intensity);   // TriggerMoment 0x8003871c
void style_abort(int type);                      // AbortMoment 0x80038750
void style_clear_multiplier(int type);           // ClearMultiplier 0x8003879c
void style_set_multiplier(int type, int mult);   // StyleMoment::SetMultiplier 0x800383b0
void style_force_finish_all(void);               // ForceFinishAll 0x800387d0
// The accumulator's Update alone (UpdateDriftScore's pass; the HUD list kept).
void style_update_accumulator(float dt);
int style_moment_state(int type);                // StyleMoment +0x10
float style_moment_points(int type);             // StyleMoment +0x24
void style_moment_set_enabled(int type, bool on);  // StyleMoment +0x14
bool style_moment_enabled(int type);               // its +0x14 (PostRaceStyleAnimator's ctor reads it)
void style_moment_set_counts(int type, bool on);   // StyleMoment +0x18 (in the race's total)
// PORT test hook DebugStylePoints= ("type:points,..."): set the credits; apply them at the race's
// end (returns how many).
void style_debug_set_credit(const char* spec);
int style_debug_apply(void);
float style_info_value8(int type);               // its StyleMomentsInfo +0x08 (KING DRIFT: the points)
void style_dirty_clean_run(void);                // MiscStyleManager::DirtyCleanRun 0x8003a2b0
float style_time_since_collision(void);          // GetTimeSinceLastCollision 0x8003a234
float style_last_impulse(void);                  // MiscStyleManager +0x3c
int style_last_collision_type(void);             // MiscStyleManager +0x40 (3 a wall)
float style_car_yaw(const StyleInput* in);       // CarState::GetYaw 0x8006be80
// MiscStyleManager::Update alone (UpdateDriftScore's pass).
void style_update_misc(const StyleInput* in);
