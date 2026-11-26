// racestats -- the finished race's numbers the post-race screens show: cFinishedRaceStats and
// FinishedRaceStatsEntry (GC Speed.elf, FEDatabase's +0x2eedc: 0x8033c510) and Timer's text
// (misc/Timer.cpp). New for NFSUG-3DS (TASKS.md #63); no #ifdef, so the host can build it.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "race.h"

// FinishedRaceStatsEntry (0x15c bytes). Offsets are retail's; fields the port does not fill yet
// are left out (below).
typedef struct {
	int rank;            // +0x00: RacingCar +0x0a
	int car;             // +0x04: Car +0x0a, its number (PORT: the driver index, RacingCar.car)
	int status;          // +0x08: RacingCar +0x10, RACE_FINISH_*
	int raceTime;        // +0x0c: RacingCar +0x110 (0 when status is 3)
	int bestLap;         // +0x10: GetBestLapTime when a lap was done, else 0
	int player;          // +0x14: the Player's index (+0x22), -1 for an AI driver
	float topSpeed;      // +0x18: RacingCar +0x118
	float avgSpeed;      // +0x1c: RacingCar +0x11c
	int lapTime[11];     // +0x20: [lap] RacingCar +0x88 (lap 1..laps; [0] 0)
	int lapTotal[11];    // +0x4c: [lap] RacingCar +0xb4
	int lapsDone;        // +0x78: RacingCar +0x09
	int bestLapScore;    // +0xc4: (int)GetBestLapScore 0x800358c4, the most of lapScore[] (from 0)
	int lapScore[11];    // +0xc8: [lap] (int)(RacingCar +0xe0[lap] + 0.5) (lap 1..laps; [0] 0)
	int lapScoreSum[11]; // +0xf4: [lap] the running total of lapScore[]
	int driftLapPos[10]; // +0x120: [lap - 1] a human's Player +0xa3c (DriftManager's leaderboard
	                     //         place after the lap); 0 for an AI
	int bestDrift;       // +0x148: a drift race's human: (int) the DRIFT moment's +0x34 (best points)
	float longestDrift;  // +0x14c: and its +0x30 (the longest drift, seconds)
	float progress;      // +0x7c: RacingCar +0x14
	int lapPos[10];      // +0x80: [lap - 1] the race position after that lap
	                     //        (CalculatePositionsForEachLap)
	int lapsLed;         // +0xa8: laps ended in first place (CalculatePositionsForEachLap)
	float distance;      // +0xac: Car +0x3b4, metres (the stats screen's "Trip odometer")
	int zeroToSixty;     // +0xb0: RacingCar +0x120
	int quarterTime;     // +0xb4: RacingCar +0x128
	float quarterSpeed;  // +0xb8: RacingCar +0x124
	float stylePoints;   // +0xbc: a human's GetRaceStylePoints(Player +0x984, false), else 0
	float styleMult;     // +0xc0: a human's max(DriverInfo +0x730, 1.0) -- the ride's reputation
	                     //        (CalculateRideReputationPoints), else 0 (set by racescene.c)
	int perfectShifts;   // +0x150: RacingCar +0x130
	int shifts;          // +0x154: RacingCar +0x12c
} RaceStatsEntry;

// cFinishedRaceStats: an entry per car by race position (Race +0x530 order[]), the count at
// +0xae0.
typedef struct {
	RaceStatsEntry e[RACE_MAX_CARS];
	int count;
} RaceStats;

// cFinishedRaceStats::Construct 0x800ba72c for a finished race (RacingCar::GetPlayer: the input
// car's isPlayer), then CalculatePositionsForEachLap 0x800ba838. Not yet: the entry fields listed in
// racestats.c.
// The player's drift numbers (DriftManager +0x38, the DRIFT moment's +0x34 / +0x30); NULL: none.
typedef struct {
	int lapPos[10];
	float bestPoints;
	float bestDur;
} RaceStatsDrift;
void racestats_construct(RaceStats* s, const Race* r, const RaceStatsDrift* d);
// AddFakeDrifter 0x800ba6e8 (ConstructFakeDrifter 0x800ba1b0): an entry for drift leaderboard
// driver `id` (100..) -- +0x00 its leaderboard place, +0x04 the id, the rest 0. CalculateUnofficial-
// ResultsRace 0x801b8978 / CommitResultsRace add 100, 101, 102 after a drift race (FERaceEvent
// +0x58a4 3). No room: nothing.
void racestats_add_fake_drifter(RaceStats* s, int id, int rank);
// GetStatsForDriver 0x800ba7b4 (by +0x04), GetFinisher 0x800ba7f4 (by +0x00). NULL if none.
const RaceStatsEntry* racestats_for_driver(const RaceStats* s, int car);
const RaceStatsEntry* racestats_finisher(const RaceStats* s, int rank);

// Timer::PrintToString 0x80193254 (and PrintToString__FPciiiii 0x80192dac) for `ticks` (4000 a
// second): flags 1 a '-' first, 2 a '+' first, 4 zeros in place of the dashes. `out` holds 16.
#define RACE_TIME_TEXT 16
void race_time_print(char* out, int ticks, unsigned flags);
