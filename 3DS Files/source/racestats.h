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
	float progress;      // +0x7c: RacingCar +0x14
	int lapPos[10];      // +0x80: [lap - 1] the race position after that lap
	                     //        (CalculatePositionsForEachLap)
	int lapsLed;         // +0xa8: laps ended in first place (CalculatePositionsForEachLap)
	float distance;      // +0xac: Car +0x3b4, metres (the stats screen's "Trip odometer")
	int zeroToSixty;     // +0xb0: RacingCar +0x120
	int quarterTime;     // +0xb4: RacingCar +0x128
	float quarterSpeed;  // +0xb8: RacingCar +0x124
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
void racestats_construct(RaceStats* s, const Race* r);
// GetStatsForDriver 0x800ba7b4 (by +0x04), GetFinisher 0x800ba7f4 (by +0x00). NULL if none.
const RaceStatsEntry* racestats_for_driver(const RaceStats* s, int car);
const RaceStatsEntry* racestats_finisher(const RaceStats* s, int rank);

// Timer::PrintToString 0x80193254 (and PrintToString__FPciiiii 0x80192dac) for `ticks` (4000 a
// second): flags 1 a '-' first, 2 a '+' first, 4 zeros in place of the dashes. `out` holds 16.
#define RACE_TIME_TEXT 16
void race_time_print(char* out, int ticks, unsigned flags);
