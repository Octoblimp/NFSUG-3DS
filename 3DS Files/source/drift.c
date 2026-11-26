// drift -- retail's DriftManager from the GC debug build (Speed.elf); see drift.h for the
// functions and their addresses. New for NFSUG-3DS (TASKS.md #66). Times are WorldTimer ticks
// (0.00025 s, DAT_8026b310 / b348); retail's r13-0x5510 timer is the World timer here.
#include "drift.h"

#include <math.h>
#include <string.h>

#include "brandom.h"
#include "race.h"
#include "trackpath.h"

#define TICK 0.00025f


static const float k_minStartVel[4] = { 15.2778f, 13.9444f, 12.7778f, 10.0833f };    // 0x8026b500
static const float k_minSustainVel[4] = { 12.5f, 11.1111f, 9.72222f, 8.33333f };      // 0x8026b510
static const int k_multPoints[4][4] = {                                               // 0x8026b520
	{ 350, 1400, 4200, 11200 }, { 300, 1200, 3600, 9600 },
	{ 250, 1000, 3000, 8000 },  { 200, 800, 2400, 6400 },
};
static const int k_kingLevels[7] = { 4, 5, 6, 7, 8, 9, 10 };                          // 0x8026b560
static const float k_tooSlowVel[5] = { 0.0f, 8.33333f, 11.1111f, 13.8889f, 16.6667f };  // 0x8026b57c

// DriftManager (0x6c bytes; the fields named by their offsets).
static struct {
	int carClass;       // +0x0c
	int collWall;       // +0x14: the last hit was a wall (GetCollisionIntensity)
	int dropping;       // +0x18: CalcDriftMultiplier's "too slow" flag
	int holding;        // +0x1c
	int bonusWheels;    // +0x20: CalcBonusZoneMult's wheels in a bonus zone (1 below two)
	int mult;           // +0x24
	int multPoints;     // +0x28: the DRIFT points that raise the multiplier
	int dropTime;       // +0x2c: when the multiplier last fell
	int wrongTime;      // +0x30: when the car started the wrong way
	float wrongSecs;    // +0x34
	int lapPos[10];     // +0x38
	float maxProgress;  // +0x60
	int kingLevel;      // +0x64
	float yaw;          // +0x68: the slide's widest yaw this way
	float topSpeed;     // RideInfo::GetTheoreticalTopSpeed (PORT: read once)
} s_dm;

static DriftLbEntry s_lb[DRIFT_LB_MAX];  // LeaderBoardScoreArray
static int s_lbN;
static int s_order[DRIFT_LB_MAX];         // the bList (sorted by score)
static float s_aiScale = 1.0f;            // r13-0x7a3c
static float s_aiMult = 1.0f;             // TheRaceParameters +0xa8
static const uint8_t* s_diff;
static int s_now;
static bool s_resetReq;
static uint32_t s_nifty;

static bool timer_set(int t) {
	return t != 0 && t != RACE_TIMER_UNSET;
}

static float since(int t) {
	return (float)(s_now - t) * TICK;
}

static float diff_float(int off, float def) {
	if (!s_diff)
		return def;
	float f;
	memcpy(&f, s_diff + off, sizeof f);
	return f;
}

static DriftLbEntry* lb_entry(int id) {  // GetLeaderBoardScore 0x800398a8
	for (int i = 0; i < s_lbN; i++)
		if (s_lb[s_order[i]].id == id)
			return &s_lb[s_order[i]];
	return NULL;
}

int drift_leaderboard_pos(int id) {  // GetLeaderBoardPos 0x800398e4
	for (int i = 0; i < s_lbN; i++)
		if (s_lb[s_order[i]].id == id)
			return i + 1;
	return 0;
}

// bList::Sort with 0x80039efc (b before a only when b's score is higher): a stable sort, highest
// first.
static void lb_sort(void) {
	for (int i = 1; i < s_lbN; i++) {
		const int k = s_order[i];
		int j = i;
		while (j > 0 && s_lb[s_order[j - 1]].score < s_lb[k].score) {
			s_order[j] = s_order[j - 1];
			j--;
		}
		s_order[j] = k;
	}
}

void drift_build_leaderboard(const DriftBoardSetup* s) {
	memset(s_lb, 0, sizeof s_lb);
	s_lbN = 0;
	// The race's drivers (the player): +0x10 0 (DAT_8026b2a0); the AI scale from the lowest
	// performance measure, held to 0..10 (99.9 to start: DAT_8026b29c).
	DriftLbEntry* e = &s_lb[s_lbN++];
	e->id = s->playerId;
	e->carClass = s->playerClass;
	e->human = true;
	e->name = s->playerName;
	e->car = s->playerCar;
	float perf = s->playerPerf < 0.0f ? 0.0f : s->playerPerf > 10.0f ? 10.0f : s->playerPerf;
	if (!(perf < 99.9f))
		perf = 99.9f;
	// r13-0x7a3c: perf x 0.35 + 0.65 (DAT_8026b2a8 / b2ac), at least 0.65, at most 1 (b2b0).
	float sc = perf * 0.35f + 0.65f;
	if (sc < 0.65f)
		sc = 0.65f;
	if (sc > 1.0f)
		sc = 1.0f;
	s_aiScale = sc;
	s_aiMult = s->aiMult;
	s_diff = s->difficulty;
	for (int i = 0; i < s->numFakes && s_lbN < DRIFT_LB_MAX; i++) {
		e = &s_lb[s_lbN++];
		e->id = 100 + i;
		e->carClass = s->playerClass;  // the race's lowest class
		e->name = s->fakeName[i];
		e->car = s->fakeCar[i];
		e->skill = s->fakeSkill[i];
		e->rnd = b_random_float(1.0f);  // DAT_8026b2b0
	}
	for (int i = 0; i < s_lbN; i++)
		s_order[i] = i;
}

void drift_init(int carClass, float topSpeed) {
	memset(&s_dm, 0, sizeof s_dm);  // the ctor: +0x20 / +0x24 1, +0x34 -1, +0x60 / +0x68 0
	s_dm.bonusWheels = 1;
	s_dm.mult = 1;
	s_dm.wrongSecs = -1.0f;
	s_dm.carClass = carClass < 0 ? 0 : carClass > 3 ? 3 : carClass;
	s_dm.topSpeed = topSpeed;
	s_dm.multPoints = (int)((float)k_multPoints[s_dm.carClass][0] + 0.5f);  // DAT_8026b290
	// Player +0x10 == 0 (the first player): every entry's score back to 0, a new draw for +0x24.
	for (int i = 0; i < s_lbN; i++) {
		s_lb[i].score = 0.0f;
		s_lb[i].rnd = b_random_float(1.0f);  // DAT_8026b298
		s_order[i] = i;
	}
	style_moment_set_counts(STYLE_DRIFT, false);  // DRIFT is not in the race's style total
	s_resetReq = false;
	s_nifty = 0;
}

void drift_notify_reset(void) {  // 0x80039ce0
	s_dm.mult = 1;
	style_abort(STYLE_DRIFT);
	style_clear_multiplier(STYLE_DRIFT);
}

bool drift_take_reset_request(void) {
	const bool r = s_resetReq;
	s_resetReq = false;
	return r;
}

int drift_multiplier(void) {
	return s_dm.mult;
}

void drift_hud_state(DriftHudState* out) {
	out->dropping = s_dm.dropping != 0;
	out->holding = s_dm.holding != 0;
	out->bonusWheels = s_dm.bonusWheels;
	out->multPoints = s_dm.multPoints;
}

float drift_wrong_way_secs(void) {
	return s_dm.wrongSecs;
}

float drift_player_score(void) {
	return style_moment_total(STYLE_DRIFT);
}

uint32_t drift_take_nifty(void) {
	const uint32_t n = s_nifty;
	s_nifty = 0;
	return n;
}

int drift_leaderboard(DriftLbEntry* out, int max) {
	if (!out)  // just the count
		return s_lbN;
	const int n = s_lbN < max ? s_lbN : max;
	for (int i = 0; i < n; i++)
		out[i] = s_lb[s_order[i]];
	return n;
}

int drift_lap_pos(int lap) {
	return lap >= 1 && lap <= 10 ? s_dm.lapPos[lap - 1] : 0;
}

void drift_set_lap_pos(int lap, int pos) {
	if (lap >= 1 && lap <= 10)
		s_dm.lapPos[lap - 1] = pos;
}

// DetectStylePoints 0x80039d28: while DRIFT shows, BONUS ZONE with two or more wheels in a bonus
// zone (wheels x 0.5, DAT_8026b358), the next KING DRIFT level (KingDriftLevels: moments 4..10) once
// DRIFT's points pass its record's +0x08 (ShowNiftyDriftyMessage with its name), and the widest yaw
// this way kept; else the levels start over and CHAINED DRIFT's multiplier goes.
static void detect_style_points(const StyleInput* in) {
	if (style_moment_state(STYLE_DRIFT) == 0) {
		if (s_dm.bonusWheels > 1)
			style_trigger(STYLE_BONUS_ZONE, (float)s_dm.bonusWheels * 0.5f);
		if (s_dm.kingLevel < 7) {
			const int k = k_kingLevels[s_dm.kingLevel];
			if (style_info_value8(k) < style_moment_points(STYLE_DRIFT)) {
				style_trigger(k, 1.0f);  // DAT_8026b35c
				s_dm.kingLevel++;
				s_nifty = style_name(k);
			}
		}
		const float yaw = style_car_yaw(in), prev = s_dm.yaw;
		if (prev == 0.0f || (0.0f < yaw * prev && ((yaw < 0.0f && yaw < prev) || (0.0f < yaw && prev < yaw))))
			s_dm.yaw = yaw;
	} else {
		s_dm.kingLevel = 0;
		s_dm.yaw = 0.0f;  // DAT_8026b360
		style_clear_multiplier(STYLE_CHAINED_DRIFT);
	}
}

// DetectWrongWay 0x80039bb4: the wrong way (Player +0x48c) or backwards (Car +0x3cc < 0, DAT_8026b334)
// for more than 4 s (DAT_8026b33c) resets the car; past 1 s (b34c) +0x34 counts down to it.
static void detect_wrong_way(const StyleInput* in) {
	const bool wrong = in->wrongWay || in->fwdSpeed < 0.0f;
	s_dm.wrongSecs = -1.0f;  // DAT_8026b338
	if (!wrong) {
		s_dm.wrongTime = 0;
		return;
	}
	if (!timer_set(s_dm.wrongTime))
		s_dm.wrongTime = s_now;
	const float el = since(s_dm.wrongTime);
	if (el > 4.0f) {
		s_dm.wrongTime = 0;
		s_resetReq = true;  // Player::HandleReset (the caller's)
	}
	if (el > 1.0f)
		s_dm.wrongSecs = 4.0f - el;
}

// CalcDriftIntensity 0x800392b4: nothing while behind the furthest progress reached (+0x60) or
// while the wrong-way timer runs; else, past 5 degrees of yaw (DAT_8026b2e4 x b2e8) and the class's
// least speed (MinStartVel when DRIFT is not shown or the car rotates against its slide, else
// MinSustainVel), (speed / 10.0833)^2 x |yaw|.
static float calc_drift_intensity(const StyleInput* in) {
	float r = 0.0f;  // DAT_8026b2dc
	if (in->rc->progress < s_dm.maxProgress)
		goto done;
	const float yaw = fabsf(style_car_yaw(in)), speed = in->speed;
	bool against = false;
	if (fabsf(in->yawRate) > 0.1f && in->yawRate * style_car_yaw(in) < 0.0f)  // DAT_8026b2e0
		against = true;
	const float minVel = (style_moment_state(STYLE_DRIFT) == 0 && !against) ? k_minSustainVel[s_dm.carClass]
	                                                                         : k_minStartVel[s_dm.carClass];
	if (timer_set(s_dm.wrongTime))
		goto done;
	if (yaw > 5.0f * 0.0174533f && speed > minVel) {
		const float k = speed / k_minStartVel[3];
		r = k * k * yaw;
	}
done:
	if (s_dm.maxProgress < in->rc->progress)
		s_dm.maxProgress = in->rc->progress;
	return r;
}

// CalcBonusZoneMult 0x80039434: the wheels on terrain 3; two or more, above a quarter of the
// theoretical top speed (DAT_8026b2f0), multiply the slide by their count.
static float calc_bonus_zone_mult(const StyleInput* in) {
	s_dm.bonusWheels = 1;
	int n = 0;
	for (int i = 0; i < 4; i++)
		if (in->terrain[i] == 3)
			n++;
	if (n > 1 && in->speed > s_dm.topSpeed * 0.25f) {
		s_dm.bonusWheels = n;
		return (float)n;
	}
	return 1.0f;  // DAT_8026b2ec
}

// CalcDriftMultiplier 0x800394f8: too slow for the level below (TooSlowVel + 5 km/h, DAT_8026b300)
// or going the wrong way drops a level, then another each 1.5 s (DAT_8026b314); fast enough for the
// level above (TooSlowVel - 5 km/h) with DRIFT shown and its points past +0x28 raises it (at most
// 5). +0x28 becomes the next level's MultPoints.
static int calc_drift_multiplier(const StyleInput* in) {
	int level = s_dm.mult;
	s_dm.holding = s_dm.dropping = 0;
	const float speed = in->speed;
	if (s_dm.mult > 1 && (timer_set(s_dm.wrongTime) || speed < k_tooSlowVel[s_dm.mult - 1] + 1.38889f)) {
		s_dm.dropping = 1;
		if (!(timer_set(s_dm.dropTime) && since(s_dm.dropTime) <= 1.5f)) {
			s_dm.dropTime = s_now;
			level = s_dm.mult - 1;
		}
	} else if (timer_set(s_dm.dropTime)) {
		s_dm.holding = 1;
		if (1.5f < since(s_dm.dropTime))
			s_dm.dropTime = 0;
	} else if (s_dm.mult > 3 || k_tooSlowVel[s_dm.mult] - 1.38889f <= speed) {
		s_dm.dropTime = 0;
		if (style_moment_state(STYLE_DRIFT) == 0 && s_dm.mult < 5 &&
		    (float)s_dm.multPoints < style_moment_points(STYLE_DRIFT)) {
			level = s_dm.mult + 1;
			s_dm.multPoints = (int)((float)k_multPoints[s_dm.carClass][s_dm.mult] + 0.5f);
		}
	} else {
		s_dm.dropTime = 0;
		s_dm.holding = 1;
	}
	if (level < 5)
		s_dm.multPoints = (int)((float)k_multPoints[s_dm.carClass][level - 1] + 0.5f);  // DAT_8026b318
	else
		s_dm.multPoints = 0;
	return level;
}

// GetCollisionIntensity 0x80039818: within 0.5 s of a hit (DAT_8026b320), its impulse the first
// frame (+0x14: it was a wall), else 0.
static float get_collision_intensity(void) {
	float r = 0.0f;  // DAT_8026b31c
	if (style_time_since_collision() < 0.5f) {
		if (!s_dm.collWall) {
			s_dm.collWall = style_last_collision_type() == 3;
			r = style_last_impulse();
		}
	} else {
		s_dm.collWall = 0;
	}
	return r;
}

// UpdateLeaderBoard 0x80039924: the player's entry takes DRIFT's total; on a speed gate not yet
// passed this lap (its +0x1a visit count), each fake drifter scores the gate's points for its class
// (+0x7c [class + 6] on the first lap, [class + 10] after) x its skill's range (TheDifficultyInfo
// +0x3c4 .. +0x3c8 + skill x 0x54, at +0x24) x TheRaceParameters +0xa8 x r13-0x7a3c. Sorted; each
// completed lap (1..9) keeps the player's place.
static void update_leader_board(const StyleInput* in, int playerId) {
	DriftLbEntry* me = lb_entry(playerId);
	if (me)
		me->score = style_moment_total(STYLE_DRIFT);
	const RacingCar* rc = in->rc;
	TrackPathZone* z = tp_ready() ? tp_find_zone_type(in->pos, in->direction, TPZ_DRIFT_GATE, NULL) : NULL;
	if (z && (int16_t)z->visitInfo <= rc->lapsDone) {
		z->visitInfo = (uint16_t)(rc->lapsDone + 1);
		for (int i = 0; i < s_lbN; i++) {
			DriftLbEntry* e = &s_lb[i];
			if (e->id < 100)
				continue;
			const int idx = e->carClass + (rc->lapsDone == 0 ? 6 : 10);
			const float pts = (float)z->data[idx];
			const float lo = diff_float(0x3c4 + e->skill * 0x54, 1.0f), hi = diff_float(0x3c8 + e->skill * 0x54, 1.0f);
			e->score = pts * ((hi - lo) * e->rnd + lo) * s_aiMult * s_aiScale + e->score;
		}
	}
	if (s_lbN > 0)
		lb_sort();  // then FEUpdateDriftLeaderBoard (main.c's HUD reads drift_leaderboard)
	if (rc->lapCompleted && rc->lapsDone <= 9 && rc->lapsDone >= 1)
		s_dm.lapPos[rc->lapsDone - 1] = drift_leaderboard_pos(playerId);
}

static int s_playerId;

int drift_player_pos(void) {
	return drift_leaderboard_pos(s_lbN > 0 ? s_lb[0].id : 0);
}

void drift_update(const StyleInput* in) {  // Update 0x800390c0
	s_now = in->race->clock->timer;
	s_playerId = s_lbN > 0 ? s_lb[0].id : 0;
	if (in->finished) {
		if (in->race->stage == RACE_STAGE_RACING)
			update_leader_board(in, s_playerId);
		return;
	}
	detect_style_points(in);
	detect_wrong_way(in);
	const float intensity = calc_drift_intensity(in);
	int mult = calc_drift_multiplier(in);
	const float bonus = calc_bonus_zone_mult(in);
	const float coll = get_collision_intensity();
	if (coll > 0.2f) {  // DAT_8026b2c4
		style_abort(STYLE_DRIFT);
		mult = 1;
		if (coll > 5.0f) {  // DAT_8026b2c8
			style_dirty_clean_run();
			if (s_dm.collWall)
				style_trigger(STYLE_WALL_IMPACT, coll);
		}
	} else if (intensity > 0.0f) {  // DAT_8026b2c0
		style_set_multiplier(STYLE_DRIFT, mult);
		style_trigger(STYLE_DRIFT, intensity * bonus);
		if (style_moment_state(STYLE_DRIFT) == 0) {
			// A swing the other way past 0.267 rad (DAT_8026b2cc) out of one past 0.4 (b2d0) above
			// 17.88 m/s (b2d4): CHAINED DRIFT.
			const float yaw = style_car_yaw(in);
			if (yaw * s_dm.yaw < 0.0f && fabsf(yaw) > 0.266667f) {
				if (fabsf(s_dm.yaw) > 0.4f && in->speed > 17.8811f)
					style_trigger(STYLE_CHAINED_DRIFT, 1.0f);  // DAT_8026b2d8
				s_dm.yaw = yaw;
			}
		}
	}
	update_leader_board(in, s_playerId);
	s_dm.mult = mult;  // and FEngHud::SetMultiplier
}

float drift_finish(const StyleInput* in) {  // UpdateDriftScore(true) 0x80034c24..0x80034cb8
	drift_update(in);
	style_update_misc(in);
	style_force_finish_all();
	style_update_accumulator(in->dt);
	style_moment_set_enabled(STYLE_DRIFT, false);
	return style_moment_total(STYLE_DRIFT);
}
