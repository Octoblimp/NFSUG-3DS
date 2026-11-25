/* NFSUG-3DS quickrace.h -- new for UG1 (TASKS.md #67): the race a Quick Race starts.
 *
 * Retail (GC Speed.elf): RaceStarter::StartRace 0x800c4604 runs RaceParameters::InitWithDefaults
 * 0x80033128, then the race type's Setup* (SetupCircuit 0x800c2d84, SetupSprint 0x800c30b0,
 * SetupLapKO 0x800c33d8, SetupFreeRun 0x800c36fc, SetupTournament 0x800c39b8, SetupDragRace
 * 0x800c3d20, SetupDriftRace 0x800c42dc), which fill TheRaceParameters (0x802f56d8) from the race
 * type's cRaceOptions and the player's car, add the AI (AddAIOpponentCars 0x800c20c4) and the
 * traffic (AddTrafficCars 0x800c1ad0), then GameFlowManager::UnloadFrontend loads the race. The
 * front end (main.c's Quick Race screens) builds the same parameters into a QrRaceEvent and hands
 * it to start_quick_race; everything past that -- the world, the cars, the race -- is the race
 * side's (#55 and on).
 */
#pragma once
#include <3ds.h>
#include <stdbool.h>

#include "carbuild.h"
#include "opponents.h"

// TheRaceParameters (0x802f56d0, 0x150 bytes) offsets as SetupCircuit 0x800c2d84 stores them.
typedef struct {
	int raceType;      // eRaceType (DAT_8033c508): QR_CIRCUIT .. QR_DRIFT (trackinfo.h)
	int track;         // RaceParameters +0x00: the TrackInfo number (+0x6c)
	int direction;     // +0x0c: 0 forward, 1 reverse
	int traffic;       // +0x10: 0 none .. 3 heavy (cRaceOptions +0x18; drift 0)
	int field18;       // +0x20: 1 (lap knockout 3, a career time trial 2)
	int goalTime;      // +0x24: Timer ticks, the time trial's lap to beat (0 none; StartUndergroundModeRace)
	int pointToPoint;  // +0x2c: TrackInfo +0x69 (1 sprint / drag: Race::FigureOutBoundaries 0x80035ed4
	                   // then adds a finish line apart from the start line)
	int laps;          // +0x30: circuit / drift the options' laps, sprint 1, lap KO 3, else 0
	int numPlayers;    // +0x34: 1 (FEDatabase, one player in Quick Race)
	int numAI;         // +0x38: cRaceOptions +0x00 - 1 (the opponents; free run 0)
	// +0x48 / +0x49: players 1 and 2's start positions (DriverInfo +3, 1-based; InitCars
	// 0x80021128 puts position p on grid marker p - 1): 4 / 3 (free run 2 / 1, drift 1 / 2).
	u8 playerStart;    // +0x48, after RandomizePlayerStartPositions (main.c)
	u8 player2Start;   // +0x49
	int field44;       // +0x4c: UserProfile +0xd0 (1)
	int freeRunOpt;    // +0x50: free run's cRaceOptions +0x2c, else 0
	int dragLength;    // +0x5c: drag's cRaceOptions +0x2c
	int aiSkill;       // +0x124: cRaceOptions +0x14 (0 easy .. 2 hard)
	int catchUp;       // +0x128: cRaceOptions +0x28
	bool addAI;        // Setup* calls AddAIOpponentCars (not drift, not free run)
	bool addTraffic;   // Setup* calls AddTrafficCars (not drift)
	int transmission;  // UserProfile +0xb8 (DAT_8031d0c4): 0 automatic, 1 manual
	// cPlayerSettings +2 (SetOptionsMenuSettings 0x800c2964, from UserProfile +0xc8, the Car
	// page's Stability Control): Player::InitForRace 0x80031c0c makes it the car's driving style
	// (Car +0x3fc, CarState +0x3bc; carsim_set_driving_style). 0 stability control on, 1 off.
	int drivingStyle;
	// cPlayerSettings +4 (SetOptionsMenuSettings: UserProfile +0x98[+0xa8], the Camera page's
	// Favorite Drive Camera): the chase camera's POV, 0 Far, 1 Close, 2 Bumper.
	int cameraPov;
	// The player's DriverInfo: BuildCurrentRideForPlayer(0) -- FEPlayerCarDB's current car, with
	// DUMMY_SKIN1 / DUMMY_WHEEL1 as its composite skin and wheel names.
	u32 carHandle;     // FEPlayerCarDB +0x0
	const u8* carConfig;  // its FECarConfig (the profile state, UP_S_CARDB +0x2038 + i * 0x348)
	const CarPart* playerParts[CP_NUM_SLOTS];  // its RideInfo +0x44c (FECarConfig::BuildRide)
	const char* carName;  // its CarTypeInfo name
	const u8* carTypeInfo;  // that CarTypeInfo record (GLOBALB, 0xc90 bytes, read in place): the
	                        // physics' engine data (+0xd8) and the chase camera's POVs (+0xb50)
	const u8* trackInfo;  // the TrackInfo record
	const char* stream;   // its region (TrackInfo +0x40): the world stream to load ("L1RA")
	// The DriverInfos' start positions (+3) in TheRaceParameters' order: [0] the player, [1..]
	// AddAIOpponentCars' opponents (opponent i at i), after RandomizePlayerStartPositions.
	int numDrivers;
	u8 driverStart[8];
	// AddAIOpponentCars' opponents (opponents.c), driver k + 1 each; their start positions are
	// driverStart[k + 1].
	int numOpponents;
	QrOpponent opponents[OPP_MAX];
	// AddTrafficCars' traffic (opponents.c), drivers after the opponents (start position 0).
	int numTraffic;
	QrTraffic trafficCars[TRAFFIC_MAX];
} QrRaceEvent;

// The event, one line per group of fields, to the log.
void qr_log_event(const QrRaceEvent* ev);

// The race-load hook, called where RaceStarter::StartRace ends (GameFlowManager::UnloadFrontend
// -> GameFlowLoadingTrackSpecificPart1 0x80049bb0): logs the event and loads the race's world and
// the drivers' cars (`cars[k]` for driver k: [0] the player, [1..] the opponents; carbuild.c's
// outputs, which the caller frees after; NULL for a car that was not built) through racescene.c.
// True when the race is loaded (the caller then runs its frames and racescene_free); false when it
// could not load, and the options screen's back is taken as retail's would be.
bool start_quick_race(const char* gameDir, const QrRaceEvent* ev, const CarBuild* const cars[]);
