/* NFSUG-3DS race.c -- new for UG1 (TASKS.md #63): retail's Race / RacingCar (misc/Race.cpp in GC
 * Speed.elf). See race.h for the class map. Every function names its Speed.elf address; constants
 * cite theirs (DAT_8026xxxx). PORT marks what has no retail counterpart, NFSUG-3DS changes.
 *
 * Done elsewhere: SetInitialRoutesForAI (racescene.c, ai_set_initial_route), traffic cars'
 * movement mode at the start (the caller's traffic_set_race_stage), BlinkBlinkPoof (racescene.c
 * poofs the car), the finished AI car's goal (racescene.c's ai_finish), GracePeriodIsActive
 * (aidriver.c). Left out: the replay manager's events (MonitorLeadership, CrossFinishLine) and
 * its playback branch -- the PC game never records or plays back a replay.
 */
#include "race.h"

#include <math.h>
#include <string.h>

#include "brandom.h"
#include "trackpath.h"
#include "trackroute.h"
#include "trackworld.h"

static bool timer_set(int t) {  // Timer::IsSet: not 0 and not 0x7fffffff
	return t != 0 && t != RACE_TIMER_UNSET;
}

float race_ticks_to_seconds(int t) {
	return (float)t * 0.00025f;  // DAT_80287380
}

// Timer::SetTime 0x8025e464: s * 4000 + 0.5 (DAT_8026b4b8 / b4bc).
int race_set_time(float s) {
	return (int)(s * 4000.0f + 0.5f);
}

// Timer::GetSecondsRounded 0x80193448: to the nearest `res` (half up), then up to a whole tick.
static float seconds_rounded(float res, int t) {
	const float q = race_ticks_to_seconds(t) / res;
	float n = (float)(int)q;
	if (q < n)
		n -= 1.0f;          // DAT_80287384
	if (q - n >= 0.5f)      // DAT_80287388
		n += 1.0f;
	const float ticks = n * res * 4000.0f;  // DAT_8028738c
	float whole = (float)(int)ticks;
	if (whole < ticks)
		whole += 1.0f;
	return whole / 4000.0f;
}

// Timer::RoundTime 0x8019354c.
int race_round_time(float res, int t) {
	return (int)(seconds_rounded(res, t) * 4000.0f + 0.5f);  // DAT_80287390 / 7394
}

// ResetWorldTime 0x801929ec: WorldTimer 4000 (one second, 0x80287248), WorldTimeFrames and
// WorldTime 1, the rest 0.
void race_clock_reset(RaceClock* c) {
	c->timer = 0xfa0;
	c->frames = 1;
	c->elapsed = 0.0f;
	c->frameAccum = 0.0f;
}

void race_clock_prepare(RaceClock* c, float dt) {  // PrepareWorldTimestep 0x80192a38
	c->elapsed = dt;
}

// AdvanceWorldTime 0x80192a48: whole 60ths (DAT_80287258) of the step onto WorldTimeFrames, the
// remainder kept; WorldTimer += SetTime(step); the step back to 0.
void race_clock_advance(RaceClock* c) {
	if (c->elapsed == 0.0f)
		return;
	c->frameAccum += c->elapsed;
	const int n = (int)(c->frameAccum * 60.0f);
	c->frames += n;
	c->frameAccum -= (float)n / 60.0f;
	c->timer += race_set_time(c->elapsed);
	c->elapsed = 0.0f;
}

static float elapsed_since(const Race* r, int t) {
	return race_ticks_to_seconds(r->clock->timer - t);
}

static const RaceCarInput* car_in(const Race* r, const RacingCar* rc) {
	return &r->input[rc->car];
}

// GetBestLapTime 0x800358a8 / GetLastLapTime 0x8003588c / GetLastFinishLineCrossingTime
// 0x80035870 / GetLastStartLineCrossingTime 0x80035854.
static int* best_lap(const Race* r, RacingCar* rc) {
	return &rc->bestSplit[r->finishBoundary];
}
static int last_lap(const Race* r, const RacingCar* rc) {
	return rc->splitTime[r->finishBoundary];
}

// ---------------------------------------------------------------- TimeAroundTrackTable

// GetTimeTableEntry 0x80034590: the slice `laps` falls in (laps below 0 taken as 0), and when
// `time` is given the seconds to `laps`: whole laps x the lap time + the slice's start + the part
// of the slice / its rate.
static float* time_table_entry(RaceTimeTable* t, float laps, float* time) {
	if (laps < 0.0f)  // DAT_8026af0c
		laps = 0.0f;
	const float whole = (float)(int)laps;
	const float frac = laps - whole;
	unsigned k = (unsigned)(frac * 256.0f);  // DAT_8026af18
	if (k > 255)  // NFSUG-3DS: guard (frac < 1 keeps it in range)
		k = 255;
	if (time)
		*time = (whole * t->lapTime + t->slice[k][1]) + (frac - (float)k * 0.00390625f) / t->slice[k][0];  // af1c
	return t->slice[k];
}

float race_time_around_track(const Race* r, float laps) {  // GetTimeAroundTrack 0x80034660
	float s = 0.0f;
	time_table_entry((RaceTimeTable*)&r->timeTable, laps, &s);
	return s;
}

// TimeAroundTrackTable::TimeAroundTrackTable 0x8003419c: along every racing route that has the
// class's line (route bytes +0x34 / +0x35 + line x 0x34) for the race's direction (line = class +
// direction x 5), each step from point to point: the two points' places on the line, their laps
// (GetLapNumberExact of the track percent, one taken a lap on where the step crosses the line),
// and the line's speed at the first point; a slice the step starts in gets laps / (length /
// speed) if it has nothing yet. Then the slices are summed into times; an empty slice takes the
// one before's rate (the first, 1/180 laps a second).
static void time_table_build(Race* r, int carClass) {
	RaceTimeTable* t = &r->timeTable;
	memset(t->slice, 0, sizeof t->slice);
	t->lapTime = 0.0f;  // DAT_8026aee0
	const int dir = r->params.direction;  // TheRaceParameters +0xc (DAT_802f56dc)
	const int line = carClass + dir * 5;
	const TrackRouteManager* m = tr_ready() ? tr_manager() : NULL;
	for (int k = 0; m && k < m->numRacing && line >= 0 && line < TR_NUM_LINES; k++) {
		const TrackRoute* rt = m->racing[k];
		const uint8_t* raw = (const uint8_t*)rt;
		if (!raw[0x34 + line * 0x34] && !raw[0x35 + line * 0x34])
			continue;
		TrackPathCoord c;
		tp_coord_init(&c);
		for (int i = 0; i < rt->numPoints - 1; i++) {
			int a = i, b = i + 1;
			if (dir == 1) {
				b = rt->numPoints - i - 2;
				a = rt->numPoints - i - 1;
			}
			const TrackRoutePoint* pa = &rt->points[a];
			const TrackRoutePoint* pb = &rt->points[b];
			float p1[2], p2[2];
			// The offset: (short << 8) x 1/65536 (DAT_8026aef0), metres.
			tr_point_get_forward_position2(pa, p1, 0.0f, (float)(pa->lineOffset[line] * 256) * 1.52587890625e-05f);
			tr_point_get_forward_position2(pb, p2, 0.0f, (float)(pb->lineOffset[line] * 256) * 1.52587890625e-05f);
			tp_coord_update(&c, p1);
			float l1 = race_lap_number_exact(r, c.percent * 100.0f);  // DAT_8026aef4
			tp_coord_update(&c, p2);
			float l2 = race_lap_number_exact(r, c.percent * 100.0f);
			if (l2 - l1 <= 0.5f) {  // DAT_8026aef8
				if (0.5f < l1 - l2)
					l2 += 1.0f;  // DAT_8026aefc
			} else {
				l1 += 1.0f;
			}
			const float speed = (float)(pa->lineSpeed[line] << 16) * 1.52587890625e-05f;
			float rate = 0.0f;
			if (0.0f < speed) {
				float d = 0.0f;
				const float dx = p1[0] - p2[0], dy = p1[1] - p2[1];
				const float d2 = dx * dx + dy * dy;
				if (5e-11f < d2)  // DAT_8026af00
					d = sqrtf(d2);
				rate = (l2 - l1) / (d / speed);
			}
			float* e = time_table_entry(t, l1, NULL);
			if (0.0f < rate && e[0] == 0.0f)
				e[0] = rate;
		}
	}
	float time = 0.0f, last = 0.00555556f;  // DAT_8026af04: 180 s a lap
	for (int k = 0; k < 256; k++) {
		t->slice[k][1] = time;
		if (t->slice[k][0] == 0.0f)
			t->slice[k][0] = last;
		last = t->slice[k][0];
		time += 0.00390625f / last;  // DAT_8026af08
	}
	t->lapTime = time;
}

int race_calculate_split_time(const Race* r, const RacingCar* a, const RacingCar* b) {  // 0x80036ad8
	const int now = r->clock->timer;  // WorldTimer
	if (a->finishReason == RACE_FINISH_COMPLETED) {
		if (b->finishReason == RACE_FINISH_COMPLETED)
			return b->raceTime - a->raceTime;
		const int t = race_set_time(race_time_around_track(r, b->leaderKey) - race_time_around_track(r, (float)a->lapsDone));
		return t - ((now - a->raceTime) - r->startTime);
	}
	if (b->finishReason == RACE_FINISH_COMPLETED) {
		const int t = race_set_time(race_time_around_track(r, (float)b->lapsDone) - race_time_around_track(r, a->leaderKey));
		return t + ((now - b->raceTime) - r->startTime);
	}
	return race_set_time(race_time_around_track(r, b->leaderKey) - race_time_around_track(r, a->leaderKey));
}

float race_lap_number_exact(const Race* r, float percent100) {  // GetLapNumberExact 0x80036150
	float d = tp_compare_percent_distances(percent100, r->boundary[r->finishBoundary]);
	if (d < 0.0f)       // DAT_8026b0fc
		d += 100.0f;    // DAT_8026b100
	return d / 100.0f;
}

// ---------------------------------------------------------------- boundaries

// Race::AddBoundaryPosition 0x80035d6c: the line at marker `name` (the one whose Param is `param`
// when that is non-zero, else the first), its track percent x 100; with no marker, `percent`
// itself (wrapped past 100), or none if that is negative.
static int add_boundary(Race* r, float percent, const char* name, float pos[2], int param) {
	pos[0] = pos[1] = 0.0f;              // DAT_8026b054
	if (percent > 100.0f)                // DAT_8026b058
		percent -= 100.0f;
	float mp[3];
	int idx = trackworld_marker(name, 0, mp, NULL, NULL) ? 0 : -1;
	if (param != 0) {
		const int n = trackworld_marker_count(name);
		for (int i = 0; i < n; i++) {
			int pr;
			if (trackworld_marker(name, i, NULL, &pr, NULL) && pr == param)
				idx = i;
		}
	}
	if (r->numBoundaries >= RACE_MAX_BOUNDARIES)
		return -1;  // NFSUG-3DS: retail has room for exactly the five it can add
	if (idx < 0) {
		if (percent < 0.0f)
			return -1;
		r->boundary[r->numBoundaries++] = percent;
		return r->numBoundaries - 1;
	}
	trackworld_marker(name, idx, mp, NULL, NULL);
	TrackPathCoord c;
	tp_coord_init_at(&c, mp);  // TrackPathCoordinate(const bVector2*)
	pos[0] = mp[0];
	pos[1] = mp[1];
	r->boundary[r->numBoundaries++] = c.percent * 100.0f;
	return r->numBoundaries - 1;
}

// Race::FigureOutBoundaries 0x80035ed4: the start line, the split lines and, on point-to-point
// races, a finish line apart from the start (constants DAT_8026b0e8..b0f8: 5, 33, 66, -1, 95).
static void figure_out_boundaries(Race* r) {
	const RaceParams* p = &r->params;
	float pos[2];
	r->numBoundaries = 0;
	const char* finishName;
	int finishParam;
	if (p->direction == 0) {
		r->startBoundary = (int8_t)add_boundary(r, 5.0f, "ForwardStartLine", pos, 0);
		r->startLine[0] = pos[0];
		r->startLine[1] = pos[1];
		add_boundary(r, r->boundary[r->startBoundary] + 33.0f, "SplitTimeBoundary1", pos, 0);
		add_boundary(r, r->boundary[r->startBoundary] + 66.0f, "SplitTimeBoundary2", pos, 0);
		add_boundary(r, -1.0f, "SplitTimeBoundary3", pos, 0);
		finishName = "ForwardFinishLine";
		finishParam = p->finishParam;
	} else {
		r->startBoundary = (int8_t)add_boundary(r, 5.0f, "BackwardStartLine", pos, p->finishParam);
		r->startLine[0] = pos[0];
		r->startLine[1] = pos[1];
		add_boundary(r, -1.0f, "SplitTimeBoundary3", pos, 0);
		add_boundary(r, r->boundary[r->startBoundary] + 33.0f, "SplitTimeBoundary2", pos, 0);
		add_boundary(r, r->boundary[r->startBoundary] + 66.0f, "SplitTimeBoundary1", pos, 0);
		finishName = "BackwardFinishLine";
		finishParam = 0;
	}
	if (p->pointToPoint == 0) {
		r->finishBoundary = r->startBoundary;
		r->finishLine[0] = r->startLine[0];
		r->finishLine[1] = r->startLine[1];
		return;
	}
	r->finishBoundary = (int8_t)add_boundary(r, r->boundary[r->startBoundary] + 95.0f, finishName, pos, finishParam);
	r->finishLine[0] = pos[0];
	r->finishLine[1] = pos[1];
}

// ---------------------------------------------------------------- RacingCar

// RacingCar::CheckBoundaryCrossing 0x80034a94: did the car cross line `b` (percent x 100) since
// last frame, which way, and how many ticks ago (from its speed).
typedef struct {
	int forward, backward, ticksAgo;
} BoundaryCrossingInfo;

static bool check_boundary_crossing(const Race* r, const RacingCar* rc, float cur, float b, BoundaryCrossingInfo* info) {
	const float d = tp_compare_percent_distances(cur, b);
	const float dPrev = tp_compare_percent_distances(rc->prevPercent, b);
	info->forward = info->backward = info->ticksAgo = 0;
	if (fabsf(d) > 25.0f)  // DAT_8026af4c
		return false;
	if (dPrev < 0.0f && d >= 0.0f)
		info->forward = 1;
	else if (dPrev >= 0.0f && d < 0.0f)
		info->backward = 1;
	else
		return false;
	float t = 0.0f;
	const float speed = car_in(r, rc)->speed;
	if (speed > 1.0f)  // DAT_8026af54
		t = ((d * tp_manager()->length) / 100.0f) / speed;  // DAT_8026af48
	info->ticksAgo = (int)(t * 4000.0f + 0.5f);  // DAT_8026af58 / af5c
	return true;
}

// RacingCar::UpdateLapCounts 0x80034df8.
// RacingCar::UpdateDriftScore 0x80034bd8 (a drift race: TheRaceParameters +0x64 or r13-0x7a58).
// Finishing, a human's DriftManager::Update, MiscStyleManager::Update, ForceFinishAll and the
// accumulator's Update run once more and the DRIFT moment is switched off (Race::driftFinish). The
// score is a human's DRIFT total (an AI's 0); the lap's (lapScore[the completed lap, or the next
// one, at most the race's laps]) takes the most of it since the lap began (+0x10c), which moves on
// with each completed lap.
static void update_drift_score(Race* r, RacingCar* rc, bool finishing) {
	if (!r->params.drift)
		return;
	const RaceCarInput* in = car_in(r, rc);
	float score = 0.0f;
	if (in->isPlayer)
		score = finishing && r->driftFinish ? r->driftFinish(r->driftCtx) : in->driftScore;
	int lap = rc->lapsDone;
	if (!rc->lapCompleted)
		lap = lap + 1 < r->laps ? lap + 1 : r->laps;
	if (lap < 0 || lap >= RACE_MAX_LAPS)
		return;
	const float d = score - rc->scoreBase;
	if (d > rc->lapScore[lap])
		rc->lapScore[lap] = d;
	if (rc->lapCompleted)
		rc->scoreBase = score;
}

static void update_lap_counts(Race* r, RacingCar* rc) {
	const RaceCarInput* in = car_in(r, rc);
	rc->newBoundary = 0;
	rc->lapCompleted = 0;
	if (!in->active)  // Car +0x28, or DriverInfo +0x72c (PORT: not modelled)
		return;
	const float cur = in->trackPercent * 100.0f;  // DAT_8026af70
	for (int i = 0; i < r->numBoundaries; i++) {
		BoundaryCrossingInfo info;
		if (!check_boundary_crossing(r, rc, cur, r->boundary[i], &info))
			continue;
		if (!info.forward) {
			if (i == r->finishBoundary)
				rc->lap--;
			continue;
		}
		if (i == r->finishBoundary) {
			rc->lap++;
			if (rc->lapsDone < rc->lap) {
				rc->lapsDone = rc->lap;
				rc->lapCompleted = 1;
			}
		}
		const int16_t b = (int16_t)(rc->lap * 5 + i);
		rc->boundary = b;
		if (rc->maxBoundary >= b)
			continue;
		rc->maxBoundary = b;
		rc->newBoundary = 1;
		const int t = race_round_time(0.01f, r->clock->timer - info.ticksAgo);  // DAT_8026af74
		// (the replay manager's playback branch: the PC never plays back)
		if (timer_set(rc->crossTime[0])) {
			rc->prevSplit[i] = rc->splitTime[i];
			rc->prevBestSplit[i] = rc->bestSplit[i];
			const int split = t - rc->crossTime[0];
			rc->splitTime[i] = split;
			if (split < rc->bestSplit[i])
				rc->bestSplit[i] = split;
			if (i == r->finishBoundary && (uint8_t)rc->lap < RACE_MAX_LAPS) {
				const int l = rc->lap;
				rc->lapTime[l] = rc->splitTime[i];
				rc->lapTotal[l] = rc->lapTime[l];
				if (l > 0)
					rc->lapTotal[l] += rc->lapTotal[l - 1];
			}
		}
		rc->crossTime[i] = t;
	}
	// Top speed (UpdateLapCounts 0x80034df8): a human's is its speed. An AI's is its controller's
	// speed (PhysicsMover vtable +0xec) over its catch-up boost (Car +0x400, at least 1,
	// DAT_8026af84), capped by |speed| and RideInfo::GetTheoreticalTopSpeed, kept only inside
	// 0..1000 (DAT_8026af88 / DAT_8026af8c). PORT: the controller's speed is the car's |speed|.
	if (in->wheelsOnGround > 2) {
		if (in->isPlayer) {
			if (rc->topSpeed - in->speed < 0.0f)
				rc->topSpeed = in->speed;
		} else {
			const float boost = 1.0f - in->catchBoost < 0.0f ? in->catchBoost : 1.0f;
			const float est0 = fabsf(in->speed) / boost;
			float est = fabsf(in->speed);
			if (est0 - est < 0.0f)
				est = est0;
			float cap = in->theoreticalTop;
			if (est - cap < 0.0f)
				cap = est;
			float top = rc->topSpeed;
			if (top - cap < 0.0f)
				top = cap;
			if (!(top < 0.0f) && !(1000.0f < top))
				rc->topSpeed = top;
		}
	}
	// Drag: the time and speed at 400 m from the start line (DAT_8026af90).
	if (r->params.drag && rc->quarterSpeed < 0.0f &&
	    fabsf(tp_compare_distances(in->trackDist, tp_manager()->length * (r->boundary[r->startBoundary] / 100.0f))) >= 400.0f) {
		const float s = timer_set(r->goTime) ? elapsed_since(r, r->goTime) : -1.0f;  // DAT_8026af94
		rc->quarterTime = (int)(s * 4000.0f + 0.5f);
		rc->quarterSpeed = in->speed;
	}
	// The average speed and the 0-60 mph time (2.237 mph per m/s, DAT_8026afa0 / afa4).
	const float secs = race_ticks_to_seconds(r->raceTime);
	if (secs > 0.0f) {
		rc->avgSpeed = in->odometer / secs;
		if (rc->zeroToSixty == race_set_time(0.0f) && in->speed * 2.237f >= 60.0f)
			rc->zeroToSixty = race_set_time(secs);
	}
	// Gear changes up, and the perfect ones (Car::GetShiftBonus > 0.5, DAT_8026af9c).
	if (rc->lastGear < in->gear && in->gear != 0) {
		rc->shifts++;
		if (in->shiftBonus > 0.5f)
			rc->perfectShifts++;
	}
	rc->lastGear = in->gear;
	const float prev = rc->progress;
	rc->progress = (float)rc->lap + race_lap_number_exact(r, cur);
	rc->leaderKey = rc->progress;
	if (r->clock->elapsed > 0.0f)  // WorldTimeElapsed; DAT_8026afa8 / afac
		rc->progressRate = ((rc->progress - prev) / r->clock->elapsed) * 0.667f + rc->progressRate * 0.333f;
	rc->prevPercent = cur;
	update_drift_score(r, rc, false);
}

// RacingCar::Init 0x80034688.
static void racing_car_init(Race* r, RacingCar* rc, int car) {
	rc->car = car;
	rc->prevRank = rc->finishRank = rc->rank = 0;
	rc->finishReason = 0;
	rc->leaderKey = 0.0f;
	rc->prevPercent = r->input[car].trackPercent * 100.0f;  // DAT_8026af24
	for (int i = 0; i < RACE_MAX_BOUNDARIES; i++) {
		rc->crossTime[i] = rc->splitTime[i] = rc->prevSplit[i] = 0;
		rc->bestSplit[i] = rc->prevBestSplit[i] = RACE_TIMER_UNSET;
	}
	for (int i = 0; i < RACE_MAX_LAPS; i++) {
		rc->lapTime[i] = 0;
		rc->lapScore[i] = 0.0f;
	}
	rc->avgSpeed = 0.0f;
	rc->quarterSpeed = -1.0f;  // DAT_8026af28
	rc->lastGear = 1;
	rc->lap = -1;
	rc->maxBoundary = -1;
	rc->lapsDone = 0;
	rc->scoreBase = 0.0f;
	rc->raceTime = 0;
	rc->extrapolated = 0;
	rc->topSpeed = 0.0f;
	rc->zeroToSixty = 0;
	rc->quarterTime = rc->shifts = rc->perfectShifts = rc->unk134 = rc->unk138 = 0;
	rc->boundary = -1;
	update_lap_counts(r, rc);
}

// RacingCar::FakeStartlineCrossing 0x800349dc: GO counts as crossing the start line.
static void fake_startline_crossing(Race* r, RacingCar* rc) {
	rc->crossTime[0] = race_round_time(0.01f, r->clock->timer);  // DAT_8026af38
	rc->maxBoundary = 0;
	if (r->params.pointToPoint) {
		rc->boundary = 0;
		rc->lap = 0;
	}
}

// RacingCar::ExtrapolateRaceTime 0x800354d8: a finish time for a car the race stopped short.
static void extrapolate_race_time(Race* r, RacingCar* rc, int laps, int start) {
	float frac = rc->progress / (float)laps;
	if (frac < 0.01f)  // DAT_8026afb8
		frac = 0.01f;
	// With a leader that finished (not extrapolated) other than this car: the elapsed time plus the
	// table's time from this car's place to the leader's laps; else the elapsed time over the part
	// done.
	const RacingCar* lead = r->numCars > 0 ? r->order[0] : NULL;
	if (!lead || lead == rc || lead->finishReason != RACE_FINISH_COMPLETED || lead->extrapolated) {
		rc->raceTime = race_set_time((race_ticks_to_seconds(r->clock->timer - start)) / frac);  // DAT_8026afbc
	} else {
		const float gap = race_time_around_track(r, rc->leaderKey) - race_time_around_track(r, (float)lead->lapsDone);
		rc->raceTime = (r->clock->timer - start) - race_set_time(gap);
	}
	rc->raceTime = race_round_time(0.01f, rc->raceTime);
	rc->extrapolated = 1;
	if (rc->lapsDone == 0 && laps > 0) {
		const float s = race_ticks_to_seconds(r->clock->timer - rc->crossTime[r->startBoundary]);
		int* best = best_lap(r, rc);
		*best = (int)(((s / frac) / (float)laps) * 4000.0f + 0.5f);  // DAT_8026afc0 / afc4
		*best = race_round_time(0.01f, *best);
	}
	const int k = rc->lapsDone;
	if (k < 0 || k >= RACE_MAX_LAPS)
		return;  // NFSUG-3DS: retail's tables have 11 entries and no check
	const float rest = race_ticks_to_seconds(rc->raceTime - rc->lapTotal[k]);
	if (k + 1 > laps)
		return;
	const int per = (int)((rest / (float)(laps - k)) * 4000.0f + 0.5f);
	for (int j = k + 1; j <= laps && j < RACE_MAX_LAPS; j++) {
		rc->lapTime[j] = per;
		rc->lapTotal[j] = rc->lapTotal[j - 1] + per;
		int* best = best_lap(r, rc);
		if (rc->lapTime[j] < *best)
			*best = rc->lapTime[j];
	}
}

// ---------------------------------------------------------------- Race

static RacingCar* finisher(Race* r, int rank) {  // GetFinisher 0x800375f0
	for (int i = 0; i < r->numCars; i++)
		if (r->order[i]->finishRank == rank)
			return r->order[i];
	return NULL;
}

static int next_finish_rank(Race* r) {  // GetNextFinishRank 0x80037630
	int k = 1;
	while (finisher(r, k))
		k++;
	return k;
}

static int last_available_rank(Race* r) {  // GetLastAvailableRank 0x8003767c
	for (int i = r->numCars; i > 0; i--)
		if (r->order[i - 1]->finishRank == 0)
			return i;
	return next_finish_rank(r);
}

// SortRacingCarsByLeadership 0x80036600: bubble sort, finished cars by finish rank, the rest by
// progress; then the positions (the old one kept in +0xb).
static void sort_by_leadership(Race* r) {
	int swaps;
	do {
		swaps = 0;
		for (int i = 0; i < r->numCars - 1; i++) {
			RacingCar* a = r->order[i];
			RacingCar* b = r->order[i + 1];
			bool swap;
			if (a->finishRank == 0 || b->finishRank == 0)
				swap = a->leaderKey < b->leaderKey;
			else
				swap = b->finishRank < a->finishRank;
			if (swap) {
				r->order[i] = b;
				r->order[i + 1] = a;
				swaps++;
			}
		}
	} while (swaps != 0);
	for (int i = 0; i < r->numCars; i++) {
		RacingCar* c = r->order[i];
		const int8_t old = c->rank;
		c->rank = (int8_t)(i + 1);
		c->prevRank = old;
	}
}

void race_init(Race* r, const RaceParams* p, RaceClock* clock) {  // Race::Race 0x8003590c
	memset(r, 0, sizeof(*r));  // PORT: the RacingCar ctor (0x8025e8b0) zeroes most of this
	r->params = *p;
	r->clock = clock;
	r->stage = RACE_STAGE_NONE;
	r->laps = p->laps;
	if (r->laps != 0 && (p->pointToPoint || p->drag))
		r->laps = 1;
	r->countdownStart = 0;
	r->bestLap = RACE_TIMER_UNSET;
	r->overDelay = 0.0f;     // DAT_8026b030
	r->countdownStep = p->online ? 1.0f : 0.9f;  // DAT_8026b034 / b038
	figure_out_boundaries(r);
}

RacingCar* race_car(Race* r, int i) {
	for (int k = 0; k < r->numCars; k++)
		if (r->cars[k].car == i)
			return &r->cars[k];
	return NULL;
}

static void time_table_build(Race* r, int carClass);

void race_start(Race* r, RaceCarInput* input, int numCars, int stage) {  // Race::Init 0x80035cdc
	r->input = input;
	r->numCars = 0;
	// AddRacingCars 0x800361bc: the humans, then the rest, in the caller's order (PORT: the input
	// array is already players first). AddRacingCar 0x8003628c.
	for (int i = 0; i < numCars && i < RACE_MAX_CARS; i++) {
		RacingCar* rc = &r->cars[r->numCars];
		racing_car_init(r, rc, i);
		r->order[r->numCars++] = rc;
	}
	sort_by_leadership(r);
	sort_by_leadership(r);
	// SetInitialRoutesForAI 0x80037834: racescene.c's opponents_ai_init (ai_set_initial_route).
	race_set_stage(r, stage);
	// The TimeAroundTrackTable by the first car's class (one player: Race +0x30's car).
	time_table_build(r, numCars > 0 ? input[0].carClass : 0);
}

void race_set_stage(Race* r, int stage) {  // SetRaceStage 0x800362fc
	r->stage = stage;
	// Each car's driver: held until GO (CarDriver vt +0x44), let go at it (vt +0x4c); an AI driver
	// also gets throttle 1, brake and e-brake 0 at GO. PORT: `released` for the caller to act on.
	r->released = stage == RACE_STAGE_RACING;
	if (stage == RACE_STAGE_RACING)
		for (int i = 0; i < r->numCars; i++)
			fake_startline_crossing(r, r->order[i]);
	if (stage == RACE_STAGE_COUNTDOWN) {
		r->countdownStart = r->clock->timer;
	} else if (stage == RACE_STAGE_RACING) {
		r->startTime = race_round_time(0.01f, r->clock->timer);  // DAT_8026b10c
		r->countdownStart = 0;
		r->goTime = r->clock->timer;
	}
	// Stages 3 and 4 (0x80036440..0x8003649c): every traffic car's Car +0x4b0 = 1 and
	// SetMovementMode(2). PORT: counted here, done by the caller (racescene: traffic_set_race_stage).
	if (stage == RACE_STAGE_COUNTDOWN || stage == RACE_STAGE_RACING)
		r->trafficGo++;
}

int race_countdown_number(const Race* r) {  // GetCountdownNumberToDisplay 0x800364bc
	if (timer_set(r->goTime))
		return elapsed_since(r, r->goTime) > 1.0f ? 0 : 4;  // DAT_8026b11c
	if (!timer_set(r->countdownStart))
		return 0;
	const float e = elapsed_since(r, r->countdownStart), s = r->countdownStep;
	if (e < s)
		return 3;
	if (e < s + s)
		return 2;
	return e < s * 3.0f ? 1 : 4;  // DAT_8026b120
}

float race_seconds_until_go(const Race* r) {  // GetNumSecondsUntilGoWillBeDisplayed 0x80037ba4
	if (r->stage == RACE_STAGE_COUNTDOWN)
		return r->countdownStep * 3.0f - elapsed_since(r, r->countdownStart);  // DAT_8026b1e8
	const float since = timer_set(r->goTime) ? elapsed_since(r, r->goTime) : -1.0f;  // DAT_8026b1fc
	return -since;
}

bool race_ai_can_drive(const Race* r) {  // CanAICarsStartDriving 0x80037524
	return r->stage == RACE_STAGE_RACING || (r->params.online && r->stage > 1);
}

// Player::SetFinishedRacing 0x8002b534's part: the finish frame and the post-race delay
// (0x168 frames for reasons 6 / 7 -- Player +0x60 -- else 0xb4).
static void set_finished_racing(Race* r, int car, int reason) {
	if (r->finishFrame[car] != 0)
		return;
	r->finishFrame[car] = r->clock->frames;
	r->finishDelay[car] = (reason == 6 || reason == 7) ? 0x168 : 0xb4;
}

void race_finish_car(Race* r, int idx, int rank, bool blink, int reason) {  // FinishCar 0x800368b0
	RacingCar* rc = r->order[idx];
	const RaceCarInput* in = car_in(r, rc);
	if (reason == 4) {
		rc->raceTime = race_round_time(0.01f, r->clock->timer - r->startTime);  // DAT_8026b188
	} else if (reason == 5) {
		rc->raceTime = (int)((race_ticks_to_seconds(r->params.goalTime) + 0.01f) * 4000.0f + 0.5f);  // DAT_8026b198..b1a0
		rc->raceTime = race_round_time(0.01f, rc->raceTime);
	}
	rc->finishReason = (int16_t)reason;
	rc->leaderKey = rc->progress;
	update_drift_score(r, rc, true);
	if (rank == 0) {
		rc->finishRank = (int8_t)next_finish_rank(r);
		if (rc->lapsDone == r->laps)
			rc->raceTime = rc->crossTime[r->finishBoundary] - r->startTime;
		else
			extrapolate_race_time(r, rc, r->laps, r->startTime);
	} else if (rank > -1) {
		rc->finishRank = (int8_t)rank;
		if (r->params.goal == 3)
			extrapolate_race_time(r, rc, r->laps, r->startTime);
	}
	if (in->isPlayer && rc->finishRank == 1)
		b_random(3);  // retail draws (and drops) a number here; kept for the random sequence
	r->numFinished++;
	if (in->isPlayer) {
		set_finished_racing(r, rc->car, reason);
		r->aiDriving[rc->car] = true;  // SetInputMode(0), Car::SetControlMode(3)
	}
	// An AI car (Car +0x24 == 3) gets AI goal 0x11 (its controller +0x3f4): racescene.c's ai_finish
	// (AI_ACTION_END_OF_RACE).
	if (blink)
		r->vanish[rc->car] = true;  // BlinkBlinkPoof (racescene.c poofs the car)
}

void race_update(Race* r) {  // Race::Update 0x80036c58
	if (r->stage == RACE_STAGE_COUNTDOWN && race_countdown_number(r) == 4) {
		// feStartRaceScreensSetFadeOut 0x800a6a30: PreRaceStats.fng's FadeOut. Left out: that screen
		// draws nothing (its ctor 0x800a62ec hides every object and SetVisibility(true) has no
		// caller); its skip (message 4) is racescene.c's A.
		race_set_stage(r, RACE_STAGE_RACING);
	}
	if (r->stage == RACE_STAGE_RACING)
		r->raceTime = race_round_time(0.01f, r->clock->timer - r->startTime);  // DAT_8026b1b0
	for (int i = 0; i < r->numCars; i++) {
		RacingCar* rc = r->order[i];
		if (rc->finishReason != 0)
			continue;
		update_lap_counts(r, rc);
		if (car_in(r, rc)->isPlayer && *best_lap(r, rc) < r->bestLap)
			r->bestLap = *best_lap(r, rc);
	}
	if (r->forceRank != 0) {
		r->numFinished = 0;
		for (int i = 0; i < r->numCars; i++) {
			RacingCar* rc = r->order[i];
			if (rc->finishReason == 0 && car_in(r, rc)->isPlayer && r->forcePlayer == rc->car) {
				race_finish_car(r, i, r->forceRank, false, 1);
				// 0x80036df0..0x80036e3c: a drift race forced to first place -- the last lap's score
				// (+0xe0[Race +0x540]) 1e6 (DAT_8026b1b4) and the Player's +0xa3c[laps - 1] the place.
				if (r->params.drift && r->forceRank == 1) {
					if (r->laps >= 0 && r->laps < RACE_MAX_LAPS)
						rc->lapScore[r->laps] = 1e6f;
					if (r->driftLapPos)
						r->driftLapPos(r->driftCtx, r->laps, r->forceRank);
				}
				break;
			}
		}
	}
	sort_by_leadership(r);
	// MonitorLeadership 0x800366f4: replay events only (no replays on the PC).
	if (r->params.goal == 3) {  // lap knockout: the last car on each completed lap is out
		for (int i = 0; i < r->numCars; i++) {
			RacingCar* rc = r->order[i];
			if (!rc->lapCompleted || rc->lapsDone + rc->rank != r->numCars)
				continue;
			for (int j = i + 1; j < r->numCars; j++)
				if (r->order[j]->finishReason == 0)
					race_finish_car(r, j, j + 1, !car_in(r, r->order[j])->isPlayer, RACE_FINISH_KNOCKED_OUT);
		}
	}
	if (r->params.drag) {
		for (int i = 0; i < r->numCars; i++) {
			RacingCar* rc = r->order[i];
			const RaceCarInput* in = car_in(r, rc);
			if (in->dragOut && rc->finishReason == 0)
				race_finish_car(r, i, last_available_rank(r), false, RACE_FINISH_DRAG_OUT);
			else if (in->engineBlown && rc->finishReason == 0)
				race_finish_car(r, i, last_available_rank(r), false, RACE_FINISH_ENGINE_BLOWN);
		}
	}
	if (r->params.timed) {
		int left = r->params.timeLimit;
		if (timer_set(r->startTime))
			left -= r->clock->timer - r->startTime;
		RacingCar* p1 = race_car(r, 0);  // the first player's car
		if (race_ticks_to_seconds(left) < 0.0f && p1 && p1->finishReason == 0) {
			for (int i = 0; i < r->numCars; i++)
				if (r->order[i] == p1) {
					race_finish_car(r, i, 1, false, RACE_FINISH_TIME_UP);  // FinishCar(Car*, 1, ...) 0x800376e8
					break;
				}
		}
	}
	if (r->params.goal == 2) {  // finish on a lap at or under the goal time
		for (int i = 0; i < r->numCars; i++) {
			RacingCar* rc = r->order[i];
			if (rc->lapCompleted && rc->finishReason == 0 && timer_set(last_lap(r, rc)) &&
			    last_lap(r, rc) <= r->params.goalTime)
				race_finish_car(r, i, 0, false, RACE_FINISH_COMPLETED);
		}
	}
	if (r->overDelay > 0.0f && timer_set(r->overTime) && r->overDelay <= elapsed_since(r, r->overTime)) {
		for (int i = 0; i < r->numCars; i++)
			if (r->order[i]->finishReason == 0)
				race_finish_car(r, i, last_available_rank(r), false, RACE_FINISH_RACE_OVER);
	}
	if (r->laps != 0) {
		for (int i = 0; i < r->numCars; i++) {
			RacingCar* rc = r->order[i];
			if (rc->finishReason == 0 && rc->lapsDone == r->laps)
				race_finish_car(r, i, 0, false, RACE_FINISH_COMPLETED);
		}
	}
}

// RaceCoordinator::TheRaceHasFinished 0x800228fc's Race part: SimulateRaceFinish 0x800373c8, then
// NotifyTheRaceIsOver 0x8003750c.
void race_finish(Race* r) {
	if (r->params.goal == 3 && r->forceRank == 0) {
		for (int i = r->numCars; i > 0; i--) {
			RacingCar* rc = r->order[i - 1];
			if (rc->finishReason == 0) {
				race_finish_car(r, i - 1, i, false, i == 1 ? RACE_FINISH_COMPLETED : RACE_FINISH_KNOCKED_OUT);
				rc->lapsDone = (int8_t)(4 - i);
			}
		}
	} else {
		for (int i = 0; i < r->numCars; i++)
			if (r->order[i]->finishReason == 0)
				race_finish_car(r, i, 0, false, RACE_FINISH_COMPLETED);
		sort_by_leadership(r);
		r->forcePlayer = 0;
		r->forceRank = 0;
	}
	r->overTime = 0;
	r->overDelay = 0.0f;  // DAT_8026b1c8
}

bool race_all_players_finished(const Race* r) {  // AreAllPlayersFinishedRacing 0x80037558
	for (int i = 0; i < r->numCars; i++)
		if (r->input[i].isPlayer && r->finishFrame[i] == 0)
			return false;
	return true;
}

// RCStateRaceInProgressCallback 0x80021d10: once every human finished, the post-race follows
// when the most recent finisher's (GetMostRecentlyFinishedPlayer 0x800375a0) frame + delay is
// behind WorldTimeFrames.
bool race_post_race_due(const Race* r) {
	if (!race_all_players_finished(r))
		return false;
	int last = -1, frame = 0;
	for (int i = 0; i < r->numCars; i++)
		if (r->input[i].isPlayer && r->finishFrame[i] != 0 && frame < r->finishFrame[i]) {
			frame = r->finishFrame[i];
			last = i;
		}
	return last >= 0 && r->finishFrame[last] + r->finishDelay[last] < r->clock->frames;
}
