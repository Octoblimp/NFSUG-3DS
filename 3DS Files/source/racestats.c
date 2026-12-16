// racestats -- cFinishedRaceStats / FinishedRaceStatsEntry and Timer's text, from the GC debug
// build (Speed.elf). New for NFSUG-3DS (TASKS.md #63); see racestats.h.
#include "racestats.h"

#include <string.h>

#include "brandom.h"

// FinishedRaceStatsEntry::Construct(RacingCar*, bool) 0x800ba1ec. +0xbc / +0xc0 (the style points
// and the DriverInfo's +0x730) are the caller's (racescene.c: style.c is not in the host build).
static void construct_entry(RaceStatsEntry* e, const Race* r, const RacingCar* rc, const RaceStatsDrift* d) {
	memset(e, 0, sizeof *e);
	const bool human = r->input && r->input[rc->car].isPlayer;
	e->rank = rc->rank;
	e->car = rc->car;
	e->status = rc->finishReason;
	e->raceTime = rc->raceTime;
	e->topSpeed = rc->topSpeed;
	e->avgSpeed = rc->avgSpeed;
	e->lapsDone = rc->lapsDone;
	float best = 0.0f;  // GetBestLapScore: +0xe0's 11 floats, from DAT_8026afc8 (0)
	for (int i = 0; i < RACE_MAX_LAPS; i++)
		if (rc->lapScore[i] > best)
			best = rc->lapScore[i];
	e->bestLapScore = (int)best;
	e->progress = rc->progress;
	if (r->input)
		e->distance = r->input[rc->car].distance;  // Car +0x3b4
	e->zeroToSixty = rc->zeroToSixty;
	e->quarterTime = rc->quarterTime;
	e->quarterSpeed = rc->quarterSpeed;
	e->shifts = rc->shifts;
	e->perfectShifts = rc->perfectShifts;
	if (rc->lapsDone > 0)
		e->bestLap = rc->bestSplit[r->finishBoundary];  // GetBestLapTime 0x800358a8
	e->player = human ? 0 : -1;  // Player +0x22 (PORT: one player)
	// +0x148 0, +0x14c 0.0; a human in a drift race (TheRaceParameters +0x64 or r13-0x7a58): the
	// accumulator's first moment (DRIFT) +0x34 as an int and +0x30.
	if (human && r->params.drift && d) {
		e->bestDrift = (int)d->bestPoints;
		e->longestDrift = d->bestDur;
	}
	// Laps 1..TheRaceParameters +0x30 (at most 10): the times, the lap score rounded (+ 0.5,
	// DAT_802740f0), its running total from +0xf4, a human's place after the lap (+0xa3c).
	for (int l = 1; l <= r->params.laps && l <= 10; l++) {
		e->lapTime[l] = rc->lapTime[l];
		e->lapTotal[l] = rc->lapTotal[l];
		e->lapScore[l] = (int)(rc->lapScore[l] + 0.5f);
		e->lapScoreSum[l] = e->lapScoreSum[l - 1] + e->lapScore[l];
		if (human && d)
			e->driftLapPos[l - 1] = d->lapPos[l - 1];
	}
	// A drift race: the entry's place is its place after the last lap (+0x120[laps - 1]; an AI's
	// 0).
	if (r->params.drift && r->params.laps >= 1 && r->params.laps <= 10)
		e->rank = e->driftLapPos[r->params.laps - 1];
	// A car that completed the race (status 1) with no quarter mile (speed <= 0, DAT_802740ec, or
	// a time 0 / 0x7fffffff) or no 0-60 gets its RideInfo's (+0x440 / +0x43c / +0x438), each
	// +-5% (DAT_802740f4) by bRandom(2.0) - 1; a time to Timer ticks (x 4000 + 0.5, SetTime
	// 0x8025e464). Extrapolated (+0x114) in a drag race: GetTheoreticalTopSpeed less up to 5%.
	if (e->status == 1 && r->input) {
		const RaceCarInput* in = &r->input[rc->car];
		const bool qtSet = e->quarterTime != 0 && e->quarterTime != 0x7fffffff;
		if (e->quarterSpeed <= 0.0f || !qtSet) {
			float q = in->miscQuarterSpeed;
			e->quarterSpeed = q * 0.05f * (b_random_float(2.0f) - 1.0f) + q;
			q = in->miscQuarterTime;
			e->quarterTime = (int)((q * 0.05f * (b_random_float(2.0f) - 1.0f) + q) * 4000.0f + 0.5f);
		}
		if (e->zeroToSixty == 0 || e->zeroToSixty == 0x7fffffff) {
			const float z = in->miscZeroToSixty;
			e->zeroToSixty = (int)((z * 0.05f * (b_random_float(2.0f) - 1.0f) + z) * 4000.0f + 0.5f);
		}
		if (rc->extrapolated && r->params.drag) {
			const float t = in->theoreticalTop;
			e->topSpeed = t - t * 0.05f * b_random_float(1.0f);
		}
	}
	if (e->status == RACE_FINISH_KNOCKED_OUT)
		e->raceTime = 0;
}

// SortRacingCarByTime 0x800baae4 for lap `l`: false when b belongs before a. A car with no time
// for the lap weighs 2 (DAT_80274108: time x 0.00025 == 0), and the one with the larger running
// total 1 more.
static bool sort_by_time(const RaceStatsEntry* a, const RaceStatsEntry* b, int l) {
	int wa = (float)a->lapTime[l] * 0.00025f == 0.0f ? 2 : 0;
	int wb = (float)b->lapTime[l] * 0.00025f == 0.0f ? 2 : 0;
	if (b->lapTotal[l] < a->lapTotal[l])
		wa++;
	else
		wb++;
	return wa <= wb;
}

// cFinishedRaceStats::CalculatePositionsForEachLap 0x800ba838: a list of the entries in race
// order; for each lap 1..min(laps, 11) bList::Sort 0x8016749c (a bubble sort: a pair out of order
// swaps, passes until none does) by SortRacingCarByTime, then each entry's position after that
// lap is its place in the list and first place counts a lap led. A drift race (TheRaceParameters
// +0x64 or r13-0x7a58) counts again: laps led are the laps whose +0x120 place is 1 (retail sorts
// the list by SortRacingCarByScore each lap first, which the count does not read).
static void calc_positions_for_each_lap(RaceStats* s, const Race* r) {
	RaceStatsEntry* list[RACE_MAX_CARS];
	const int n = s->count;
	for (int i = 0; i < n; i++) {
		s->e[i].lapsLed = 0;
		list[i] = &s->e[i];
	}
	const int laps = r->params.laps < 11 ? r->params.laps : 11;
	for (int l = 1; l <= laps; l++) {
		bool swapped;
		do {
			swapped = false;
			for (int i = 0; i + 1 < n; i++)
				if (!sort_by_time(list[i], list[i + 1], l)) {
					RaceStatsEntry* t = list[i];
					list[i] = list[i + 1];
					list[i + 1] = t;
					swapped = true;
				}
		} while (swapped);
		for (int i = 0; i < n; i++) {
			// NFSUG-3DS: retail's lap 11 lands on +0xa8 (lapsLed); the port keeps it out.
			if (l <= 10)
				list[i]->lapPos[l - 1] = i + 1;
			if (i == 0)
				list[i]->lapsLed++;
		}
	}
	if (r->params.drift) {
		for (int i = 0; i < n; i++)
			s->e[i].lapsLed = 0;
		for (int l = 1; l <= laps; l++)
			for (int i = 0; i < n; i++)
				// NFSUG-3DS: retail's lap 11 reads +0x148; the port keeps it out.
				if (l <= 10 && s->e[i].driftLapPos[l - 1] == 1)
					s->e[i].lapsLed++;
	}
}

void racestats_construct(RaceStats* s, const Race* r, const RaceStatsDrift* d) {
	s->count = 0;
	for (int i = 0; i < r->numCars && i < RACE_MAX_CARS; i++)
		if (r->order[i])
			construct_entry(&s->e[s->count++], r, r->order[i], d);
	calc_positions_for_each_lap(s, r);
}

const RaceStatsEntry* racestats_for_driver(const RaceStats* s, int car) {
	for (int i = 0; i < s->count; i++)
		if (s->e[i].car == car)
			return &s->e[i];
	return NULL;
}

void racestats_add_fake_drifter(RaceStats* s, int id, int rank) {
	if (s->count >= RACE_MAX_CARS)
		return;
	RaceStatsEntry* e = &s->e[s->count++];
	memset(e, 0, sizeof *e);
	e->rank = rank;
	e->car = id;
	e->player = -1;
}

const RaceStatsEntry* racestats_finisher(const RaceStats* s, int rank) {
	for (int i = 0; i < s->count; i++)
		if (s->e[i].rank == rank)
			return &s->e[i];
	return NULL;
}

// IntToString2(char*, int, int digits, bool zeros) 0x80192d30: `digits` characters ending at
// s + digits - 1, the lowest first; without `zeros` a 0 digit with nothing above it is a space.
static void int_to_string2(char* s, int v, int digits, bool zeros) {
	for (char* p = s + digits - 1; digits-- > 0; p--) {
		const int d = v % 10;
		*p = (!zeros && d == 0 && v <= 9) ? ' ' : (char)('0' + d);
		v /= 10;
	}
}

// PrintToString(char*, int flags, h, m, s, hundredths) 0x80192dac. PORT: the English texts only
// (GetCurrentLanguage 0); languages 1, 3 and 5 use ' and " and 2, 4 and 6 colons.
static void print_hms(char* b, unsigned flags, int h, int m, int s, int hund) {
	const bool zeros = (flags & 4) != 0;
	int big = h;  // param_3 after the branches: the hours, or the minutes when there are none
	if (h != 0) {
		strcpy(b, zeros ? "00h:00:00" : "--h:--:--");
		int_to_string2(b, h, 2, false);
		int_to_string2(b + 4, m, 2, true);
		int_to_string2(b + 7, s, 2, true);
	} else if (m != 0) {
		strcpy(b, zeros ? "00:00.00" : "--:--.--");
		int_to_string2(b, m, 2, false);
		int_to_string2(b + 3, s, 2, true);
		int_to_string2(b + 6, hund, 2, true);
		big = m;
	} else if (s != 0) {
		strcpy(b, zeros ? " 0:00.00" : "   --.--");
		if (zeros) {
			int_to_string2(b + 1, 0, 1, true);
			int_to_string2(b + 3, s, 2, true);
		} else {
			int_to_string2(b + 3, s, 2, false);
		}
		int_to_string2(b + 6, hund, 2, true);
	} else {
		strcpy(b, zeros ? " 0:00.00" : "    0.--");
		if (zeros) {
			int_to_string2(b + 1, 0, 1, true);
			int_to_string2(b + 3, s, 2, true);
		}
		int_to_string2(b + 6, hund, 2, true);
		goto sign;
	}
	if ((flags & 3) && big > 9) {  // room for the sign: one place right, the last character lost
		const size_t n = strlen(b);
		char t[RACE_TIME_TEXT];
		memcpy(t, b, n - 1);
		memcpy(b + 1, t, n - 1);
	}
sign:
	if (flags & 1)
		b[0] = '-';
	else if (flags & 2)
		b[0] = '+';
}

void race_time_print(char* out, int ticks, unsigned flags) {
	if (ticks == 0 || ticks == RACE_TIMER_UNSET) {
		print_hms(out, flags, 0, 0, 0, 0);
		return;
	}
	// GetHoursMinsSeconds 0x801931b8 on the magnitude; a negative time adds flag 1.
	const int t = ticks < 0 ? -ticks : ticks;
	const int secs = t / 4000, ms = (t % 4000) / 4;
	print_hms(out, ticks < 0 ? flags | 1 : flags, secs / 3600, secs % 3600 / 60, secs % 60, ms / 10);
}
