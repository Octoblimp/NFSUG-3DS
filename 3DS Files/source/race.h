/* NFSUG-3DS race.h -- new for UG1 (TASKS.md #63): retail's Race and RacingCar, the race's stages
 * (countdown, racing), lap / boundary counting, leadership (race positions), finishing and the
 * per-car stats the post-race screens show.
 *
 * Retail (GC Speed.elf, misc/Race.cpp): Race::Race 0x8003590c (0x578 bytes, the global r13-0x7a50),
 * Init 0x80035cdc, AddBoundaryPosition 0x80035d6c, FigureOutBoundaries 0x80035ed4,
 * GetLapNumberExact 0x80036150, AddRacingCars 0x800361bc, AddRacingCar 0x8003628c, SetRaceStage
 * 0x800362fc, GetCountdownNumberToDisplay 0x800364bc, SortRacingCarsByLeadership 0x80036600,
 * FinishCar(int, int, bool, reason) 0x800368b0, Update 0x80036c58, SimulateRaceFinish 0x800373c8,
 * NotifyTheRaceIsOver 0x8003750c, CanAICarsStartDriving 0x80037524, AreAllPlayersFinishedRacing
 * 0x80037558, GetMostRecentlyFinishedPlayer 0x800375a0, GetFinisher 0x800375f0, GetNextFinishRank
 * 0x80037630, GetLastAvailableRank 0x8003767c, FinishCar(Car*, ...) 0x800376e8, GracePeriodIsActive
 * 0x80037754, GetNumSecondsUntilGoWillBeDisplayed 0x80037ba4. RacingCar (0x140 bytes, Race +0x30,
 * four): ctor 0x8025e8b0, Init 0x80034688, FakeStartlineCrossing 0x800349dc, SetLap 0x80034a3c,
 * CheckBoundaryCrossing 0x80034a94, UpdateLapCounts 0x80034df8, ExtrapolateRaceTime 0x800354d8.
 * Timer (misc/Timer.cpp): 4000 ticks a second; SetTime 0x8025e464, GetSecondsRounded 0x80193448,
 * RoundTime 0x8019354c. WorldTimer (0x803c31b8), WorldTimeFrames (0x803c1e38) and
 * WorldTimeElapsed (0x803c1e40) are the clocks Race reads; here they are RaceClock, which the
 * caller steps.
 *
 * Retail reads the Car directly (its TrackPathCoordinate's percent at Car +0x7e8, speed +0x3cc...);
 * the port has no Car class yet, so the caller fills a RaceCarInput per car each frame (PORT).
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define RACE_TICKS_PER_SECOND 4000      // Timer (SetTime 0x8025e464: s * 4000 + 0.5)
#define RACE_TIMER_UNSET 0x7fffffff     // Timer::IsSet is "not 0 and not 0x7fffffff"
#define RACE_MAX_CARS 4                 // Race::Race builds RacingCar[4]
#define RACE_MAX_BOUNDARIES 5           // Race +0x550 float[5]
#define RACE_MAX_LAPS 11                // RacingCar's per-lap tables (11 entries)

// eRaceStage (Race +0).
enum {
	RACE_STAGE_NONE = 0,       // RaceCoordinator::InitForRace -> Race::Init(0)
	RACE_STAGE_PRERACE = 2,    // the flyby / intro NIS (RCStateCameraFlybyCallback 0x8002191c)
	RACE_STAGE_COUNTDOWN = 3,  // 3, 2, 1 (RCStateLoadingCallback / RCStatePreRaceCallback)
	RACE_STAGE_RACING = 4,     // GO: Race::Update when the countdown reads 4
};

// eRaceFinishReason (RacingCar +0x10; 0 still racing). Named from where FinishCar is called.
enum {
	RACE_FINISH_NONE = 0,
	RACE_FINISH_COMPLETED = 1,     // crossed the last line (Update, SimulateRaceFinish)
	RACE_FINISH_KNOCKED_OUT = 3,   // lap knockout's last car (Update, RaceParameters +0x20 == 3)
	RACE_FINISH_REASON4 = 4,       // FinishCar times it from the race start (callers not ported)
	RACE_FINISH_REASON5 = 5,       // FinishCar times it from RaceParameters +0x24
	RACE_FINISH_ENGINE_BLOWN = 6,  // drag: Car::IsEngineBlown
	RACE_FINISH_DRAG_OUT = 7,      // drag: Car +0x85c set
	RACE_FINISH_TIME_UP = 8,       // RaceParameters +0x60 race: its +0x28 time ran out
	RACE_FINISH_RACE_OVER = 9,     // Race +0x1c / +0x20 (NotifyTheRaceIsOver's delay)
};

// What Race reads from a Car each frame (PORT: retail reads these Car fields itself).
typedef struct {
	float trackPercent;  // Car +0x7e8: its TrackPathCoordinate's percent (0..1)
	float trackDist;     // Car +0x7ec: and distance (metres along the race)
	float pos[3];        // Car +0x5c
	float speed;         // Car +0x3cc, m/s
	float odometer;      // Car +0x3b8, metres
	float distance;      // Car +0x3b4, metres (speed x dt; FinishedRaceStatsEntry +0xac)
	int gear;            // Car +0x3d4
	int wheelsOnGround;  // Car +0x3c8
	float shiftBonus;    // Car::GetShiftBonus
	float catchBoost;    // Car +0x400: the AI's catch-up boost (1 none; an AI's top speed)
	float theoreticalTop; // RideInfo::GetTheoreticalTopSpeed (Car +0x10; an AI's top speed), m/s
	float miscZeroToSixty, miscQuarterTime, miscQuarterSpeed;  // RideInfo +0x438 / +0x43c / +0x440
	                     // (ComputeMiscStats: s, s, m/s), the results' fallbacks
	bool active;         // Car +0x28 (UpdateLapCounts runs while it is set)
	bool isPlayer;       // its DriverInfo +4 == 1 (a human)
	bool engineBlown;    // Car::IsEngineBlown (drag)
	bool dragOut;        // Car +0x85c (drag)
	int carClass;        // RideInfo::GetCarClass (Race::Init's TimeAroundTrackTable: player 0's)
	float driftScore;    // a drift race: the player's DRIFT moment total (StyleMoment +0x2c), else 0
} RaceCarInput;

// TimeAroundTrackTable (misc/Race.cpp, 0x804 bytes; ctor 0x8003419c): how long a lap takes along
// the routes' racing line for one car class, in 256 slices of a lap. `lapTime` is the whole lap's
// seconds; each slice holds its rate (laps a second) and the seconds to its start.
typedef struct {
	float lapTime;       // +0x000
	float slice[256][2]; // +0x004: [0] the rate, [1] the time at the slice's start
} RaceTimeTable;

// RacingCar (0x140 bytes). Offsets are retail's.
typedef struct {
	int car;                   // +0x00 Car* -> the index of its RaceCarInput (PORT)
	int16_t boundary;          // +0x04: lap * 5 + the boundary last crossed (-1 none)
	int16_t maxBoundary;       // +0x06: the most it has been
	int8_t lap;                // +0x08: the lap it is on (-1 behind the start line)
	int8_t lapsDone;           // +0x09: the most laps completed
	int8_t rank;               // +0x0a: its race position (1 = leader)
	int8_t prevRank;           // +0x0b
	int8_t finishRank;         // +0x0c: 0 not finished
	uint8_t lapCompleted;      // +0x0d: completed a lap this frame
	uint8_t newBoundary;       // +0x0e: reached a new boundary this frame
	int16_t finishReason;      // +0x10: RACE_FINISH_*
	float progress;            // +0x14: laps + GetLapNumberExact (the leadership sort key)
	float progressRate;        // +0x18: progress a second, smoothed
	float prevPercent;         // +0x1c: trackPercent * 100 last frame
	float leaderKey;           // +0x20: progress, frozen once finished
	int crossTime[RACE_MAX_BOUNDARIES];     // +0x24: when it last reached each boundary
	int splitTime[RACE_MAX_BOUNDARIES];     // +0x38: the lap's time at each boundary
	int prevSplit[RACE_MAX_BOUNDARIES];     // +0x4c
	int bestSplit[RACE_MAX_BOUNDARIES];     // +0x60 (the finish line's is the best lap)
	int prevBestSplit[RACE_MAX_BOUNDARIES]; // +0x74
	int lapTime[RACE_MAX_LAPS];             // +0x88
	int lapTotal[RACE_MAX_LAPS];            // +0xb4: the race time at each lap's end
	float lapScore[RACE_MAX_LAPS];          // +0xe0: drift points per lap
	float scoreBase;           // +0x10c
	int raceTime;              // +0x110: the finish time
	int extrapolated;          // +0x114: raceTime came from ExtrapolateRaceTime
	float topSpeed;            // +0x118
	float avgSpeed;            // +0x11c
	int zeroToSixty;           // +0x120: the race time it first reached 60 mph
	float quarterSpeed;        // +0x124: drag: its speed at 400 m (-1 not yet)
	int quarterTime;           // +0x128: and the time
	int shifts;                // +0x12c
	int perfectShifts;         // +0x130
	int unk134, unk138;        // +0x134 / +0x138
	int lastGear;              // +0x13c
} RacingCar;

// The race's clocks (misc/Timer.cpp: WorldTimer 0x803c31b8, WorldTimeFrames 0x803c1e38,
// WorldTimeElapsed 0x803c1e40, WorldTimeElapsedFrame 0x803c1e44). race_clock_reset is
// ResetWorldTime; each world step the caller sets `elapsed` (PrepareWorldTimestep), runs the
// race, then race_clock_advance (AdvanceWorldTime).
typedef struct {
	int timer;         // ticks (4000 a second); ResetWorldTime starts it at 4000
	int frames;        // 60ths of a second, from 1
	float elapsed;     // this step, seconds
	float frameAccum;  // WorldTimeElapsedFrame: the part of a 60th not yet counted
} RaceClock;

// TheRaceParameters (0x802f56d0) fields Race reads. +0x0c..+0x34 as SetupCircuit 0x800c2d84
// stores them and Update 0x80036e68 / FinishCar 0x80036930 read them; the flags below are as
// first noted, not rechecked.
typedef struct {
	int direction;     // +0x0c
	int goal;          // +0x20: 1 normal, 2 a lap time to beat (+0x24), 3 lap knockout
	int goalTime;      // +0x24: Timer
	int timeLimit;     // +0x28: Timer (with +0x60)
	int pointToPoint;  // +0x2c: TrackInfo +0x69 (sprints, drags)
	int laps;          // +0x30
	int numPlayers;    // +0x34
	int finishParam;   // +0x54: drag length (the finish / backward start marker's Param)
	bool drag;         // +0x58
	bool drift;        // +0x5c
	bool timed;        // +0x60
	bool online;       // +0x88 (the countdown's 1 s steps; quick race 0)
} RaceParams;

typedef struct {
	int stage;                // +0x00: RACE_STAGE_*
	int goTime;               // +0x04: when GO was reached
	int countdownStart;       // +0x08
	float countdownStep;      // +0x0c: seconds per number (0.9, 1 online)
	int startTime;            // +0x10: GO, rounded to 0.01 s (race times run from here)
	int raceTime;             // +0x14
	int bestLap;              // +0x18: the best lap by a human
	int overTime;             // +0x1c
	float overDelay;          // +0x20
	int numCars;              // +0x24
	int numFinished;          // +0x28
	RacingCar cars[RACE_MAX_CARS];       // +0x30
	RacingCar* order[RACE_MAX_CARS];     // +0x530: by race position
	int laps;                 // +0x540: laps to finish (0 never: free run)
	int forceRank;            // +0x544
	int forcePlayer;          // +0x548
	int16_t numBoundaries;    // +0x54c
	int8_t startBoundary;     // +0x54e
	int8_t finishBoundary;    // +0x54f
	float boundary[RACE_MAX_BOUNDARIES];  // +0x550: track percent (0..100)
	float startLine[2];       // +0x564
	float finishLine[2];      // +0x56c
	RaceTimeTable timeTable;  // +0x574: TimeAroundTrackTable* (PORT: held in place)
	// Player / Car state FinishCar sets, per input car (PORT: retail's Player and Car fields):
	int finishFrame[RACE_MAX_CARS];   // Player +0x58: WorldTimeFrames at the finish (0 racing)
	int finishDelay[RACE_MAX_CARS];   // Player +0x5c: frames before the post-race (180, 360)
	bool aiDriving[RACE_MAX_CARS];    // SetInputMode(0) + Car::SetControlMode(3): AI drives it home
	bool vanish[RACE_MAX_CARS];       // Car::BlinkBlinkPoof (racescene.c blinks and poofs the car)
	bool released;                    // SetRaceStage(4) let the drivers go (CarDriver vt +0x4c)
	int trafficGo;                    // PORT: SetRaceStage(3 / 4)'s traffic pass, counted for the caller
	RaceParams params;        // TheRaceParameters (PORT: a copy)
	RaceClock* clock;         // the World clocks (PORT)
	RaceCarInput* input;      // [numCars] (PORT)
	// UpdateDriftScore(true)'s DriftManager / MiscStyleManager / ForceFinishAll / accumulator pass
	// for a finishing human in a drift race (PORT: the caller's; returns the DRIFT total after it).
	float (*driftFinish)(void* ctx);
	void* driftCtx;
	// Race::Update's forced finish in first place in a drift race: the Player's DriftManager lap
	// table (+0xa3c[lap - 1]) gets the forced place (PORT: the caller's).
	void (*driftLapPos)(void* ctx, int lap, int pos);
} Race;

// Race::Race (FigureOutBoundaries needs the track path and markers loaded).
void race_init(Race* r, const RaceParams* p, RaceClock* clock);
// Race::Init: the cars (the players first; each input stays the caller's), then the stage.
void race_start(Race* r, RaceCarInput* input, int numCars, int stage);
void race_set_stage(Race* r, int stage);
// Race::Update, once per world step after the cars moved.
void race_update(Race* r);
int race_countdown_number(const Race* r);  // 3, 2, 1, 4 (GO), 0 none
float race_seconds_until_go(const Race* r);
bool race_ai_can_drive(const Race* r);
// RacingCar of input car i.
RacingCar* race_car(Race* r, int i);
float race_lap_number_exact(const Race* r, float percent100);
// TimeAroundTrackTable::GetTimeAroundTrack 0x80034660: the seconds from the race's start to
// `laps` (laps and a fraction) along the table.
float race_time_around_track(const Race* r, float laps);
// Race::CalculateSplitTime 0x80036ad8: car a's gap to car b (a Timer, ticks): negative when a is
// ahead.
int race_calculate_split_time(const Race* r, const RacingCar* a, const RacingCar* b);
// TheRaceHasFinished's part: SimulateRaceFinish then NotifyTheRaceIsOver.
void race_finish(Race* r);
// FinishCar(int, int rank, bool blink, reason).
void race_finish_car(Race* r, int orderIndex, int rank, bool blink, int reason);
// AreAllPlayersFinishedRacing, and RCStateRaceInProgressCallback's test for the post-race: every
// human finished and the last one's delay ran out.
bool race_all_players_finished(const Race* r);
bool race_post_race_due(const Race* r);
float race_ticks_to_seconds(int t);
void race_clock_reset(RaceClock* c);    // ResetWorldTime 0x801929ec
void race_clock_prepare(RaceClock* c, float dt);  // PrepareWorldTimestep 0x80192a38
void race_clock_advance(RaceClock* c);  // AdvanceWorldTime 0x80192a48
int race_set_time(float s);  // Timer::SetTime
int race_round_time(float res, int t);  // Timer::RoundTime
