// NFSUG-3DS drift -- retail's DriftManager (Player +0xa04) from the GC debug build (Speed.elf,
// misc/DriftManager.cpp), new for NFSUG-3DS (TASKS.md #66):
//
//   ctor 0x800388d8, Initialize 0x800389cc, BuildLeaderBoard 0x80038b44, Update 0x800390c0,
//   CalcDriftIntensity 0x800392b4, CalcBonusZoneMult 0x80039434, CalcDriftMultiplier 0x800394f8,
//   GetCollisionIntensity 0x80039818, GetLeaderBoardScore 0x800398a8, GetLeaderBoardPos
//   0x800398e4, UpdateLeaderBoard 0x80039924, DetectWrongWay 0x80039bb4, NotifyPlayerReset
//   0x80039ce0, DetectStylePoints 0x80039d28, GetCurrentDriftSpeedGate 0x80039e98, the leaderboard
//   sort 0x80039efc. Data: SP_DriftMinStartVel 0x8026b500, SP_DriftMinSustainVel 0x8026b510,
//   SP_DriftMultPoints 0x8026b520, SP_KingDriftLevels 0x8026b560, SP_DriftTooSlowVel 0x8026b57c,
//   LeaderBoardScoreArray 0x80303218 (0x28 bytes each), the bList at r13-0x59e0, the AI scale
//   r13-0x7a3c.
//
// The player's drift scores through the style moments (style.c): DRIFT (0) is triggered each
// frame with the slide's intensity times the bonus zone's wheels, its multiplier climbs with its
// points and falls when the car is too slow; a hit aborts it. The leaderboard's other drifters
// (100, 101, 102: no cars on the track) score at each speed gate (TrackPathZone type 6) the zone's
// points for their class and lap, scaled by their skill's TheDifficultyInfo range.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "style.h"

#define DRIFT_LB_MAX 4  // Initialize's count without TheRaceParameters +0x6c

// LeaderBoardScore (0x28 bytes; +0 / +4 the bList links).
typedef struct {
	int id;            // +0x08: DriverInfo +0x01 (the player's), 100 + i (the fake drifters')
	int carClass;      // +0x0c: RideInfo::GetCarClass; a fake drifter's the race's lowest
	float score;       // +0x10
	bool human;        // +0x14
	const char* name;  // +0x18: the player's profile name; a fake's GetFourRandomCharacterNames /
	                   // OpponentDesc name
	const char* car;   // +0x1c: its car type (PORT: the car's name)
	int skill;         // +0x20: DecideAISkillLevel / OpponentDesc +0x0c[difficulty], 0..9
	float rnd;         // +0x24: bRandom(1.0), where in its skill's range it scores
} DriftLbEntry;

typedef struct {
	int playerId;            // DriverInfo +0x01
	const char* playerName;
	const char* playerCar;
	int playerClass;
	float playerPerf;        // GetPerformanceMeasure(true), 0..10
	int numFakes;            // 4 - the race's drivers (3)
	const char* fakeName[DRIFT_LB_MAX];
	const char* fakeCar[DRIFT_LB_MAX];
	int fakeSkill[DRIFT_LB_MAX];
	float aiMult;            // TheRaceParameters +0xa8: quick race 1.0 (0x80275c00), the career's
	                         // EventDesc +0x13c + difficulty x 4 (GC +0x130)
	const uint8_t* difficulty;  // TheDifficultyInfo (+0x3c4 / +0x3c8 + skill x 0x54: the gate
	                            // points' range), NULL: 1.0
} DriftBoardSetup;

// BuildLeaderBoard: the race's drivers then the fake drifters (bRandom for each one's +0x24).
void drift_build_leaderboard(const DriftBoardSetup* s);
// The ctor and Initialize (Player::InitForRace 0x80031ca0): the player's class, the multiplier's
// first threshold, every leaderboard score back to 0 (new bRandom draws), DRIFT left out of the
// race's style total. `topSpeed` is RideInfo::GetTheoreticalTopSpeed (m/s; CalcBonusZoneMult).
void drift_init(int carClass, float topSpeed);
// Update(dt), from style_update between MiscStyleManager::Update and the accumulator's.
void drift_update(const StyleInput* in);
// NotifyPlayerReset (Player::HandleReset 0x80032584).
void drift_notify_reset(void);
// DetectWrongWay asked for Player::HandleReset (4 s the wrong way); cleared by the call.
bool drift_take_reset_request(void);
// RacingCar::UpdateDriftScore(true)'s first part for the player: DriftManager::Update,
// MiscStyleManager::Update, ForceFinishAll, the accumulator's Update, DRIFT switched off. Returns
// the DRIFT total after it.
float drift_finish(const StyleInput* in);

int drift_multiplier(void);          // +0x24 (FEngHud::SetMultiplier)
// What DriftGauge::Update 0x800b41ec reads off the player: Player +0xa1c / +0xa20 / +0xa24 / +0xa2c.
typedef struct {
	bool dropping;    // +0x18: the multiplier is falling (LosingMult)
	bool holding;     // +0x1c: too slow to gain (TooSlowToGain)
	int bonusWheels;  // +0x20
	int multPoints;   // +0x28: the DRIFT points for the next multiplier (0 at the top)
} DriftHudState;
void drift_hud_state(DriftHudState* out);
float drift_wrong_way_secs(void);    // +0x34: seconds left before the reset (-1 none)
float drift_player_score(void);      // the DRIFT moment's total
// The ShowNiftyDriftyMessage hashes queued since the last call (KING DRIFT levels).
uint32_t drift_take_nifty(void);
// The leaderboard sorted (FEUpdateDriftLeaderBoard's list); returns how many.
// (out NULL: just how many are on it.)
int drift_leaderboard(DriftLbEntry* out, int max);
int drift_leaderboard_pos(int id);   // GetLeaderBoardPos: 1.., 0 not on it
int drift_player_pos(void);          // the player's GetLeaderBoardPos (RacePosition's drift branch)
// +0x38[lap - 1]: the player's place at the end of each lap (1..9), 0 none.
int drift_lap_pos(int lap);
// Race::Update 0x80036e24's store into Player +0xa3c (DriftManager +0x38) for a forced finish.
void drift_set_lap_pos(int lap, int pos);
