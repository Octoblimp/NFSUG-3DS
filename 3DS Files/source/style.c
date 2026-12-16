// style -- retail's style points: StyleMoment, StylePointsAccumulator and MiscStyleManager, from
// the GC debug build (Speed.elf). New for NFSUG-3DS (TASKS.md #63); see style.h for the functions
// and their addresses. Times are WorldTimer ticks (4000 a second, the 0.00025 at 0x8026b208 and
// its twins); r13-0x5508 is the World timer.
#include "style.h"

#include <math.h>

#include "drift.h"
#include <stdlib.h>
#include <string.h>

#include "trackpath.h"

#define CHUNK_STYLE_MOMENTS 0x34a07u
#define TICK 0.00025f   // DAT_8026b208 / b238 / b390 / b3a8 / b410 / b438

// StyleMomentsInfo (0x20 bytes; little-endian on the PC, byte-swapped by the loader on the GC).
typedef struct {
	uint32_t name;      // +0x00: the language hash of its name
	uint16_t w4;        // +0x04
	uint8_t cont;       // +0x06: continuous (Trigger refreshes it while it lasts)
	uint8_t mask;       // +0x07: the game kinds it is on in (bit 0 one player offline)
	float minDur;       // +0x08: a continuous moment's least seconds before it counts
	float timeout;      // +0x0c: seconds after the last trigger before it ends
	float threshold;    // +0x10: the points it must pass (below, for a negative rate)
	float cap;          // +0x14: its most points (0 none; negative: its least)
	float rate;         // +0x18: points a trigger (a second, while continuous)
	int8_t maxMult;     // +0x1c
	int8_t multInc;     // +0x1d
	int8_t maxCount;    // +0x1e: <0 any number
	int8_t pad;
} StyleInfo;

// StyleMoment (0x48 bytes).
typedef struct {
	const StyleInfo* info;  // +0x08
	int type;               // +0x0c
	int state;              // +0x10: 0 shown (counting), 1 continuous, not counted yet, 2 idle, 3 done, 4 cancelled
	int enabled;            // +0x14
	int counts;             // +0x18 (1)
	int mult;               // +0x1c
	int count;              // +0x20
	float points;           // +0x24
	float accum;            // +0x28
	float total;            // +0x2c
	float bestDur;          // +0x30
	float bestPoints;       // +0x34
	int aborted;            // +0x38
	float intensity;        // +0x3c
	int trigTime;           // +0x40
	int startTime;          // +0x44
} StyleMoment;

static StyleInfo s_info[STYLE_MOMENTS];
static bool s_loaded;

static struct {
	StyleMoment m[STYLE_MOMENTS];   // StylePointsAccumulator +0x00 (pointers there)
	float total;                    // +0x7c
} s_acc;

// MiscStyleManager (Player +0xa70).
static struct {
	int cleanSection, cleanLap, cleanRace;  // +0x08 / +0x0c / +0x10
	int sectionEdge, lapEdge;               // +0x14 / +0x18
	int finishDone;                         // +0x1c
	int8_t spin;                            // +0x20: Detect360's half-turns
	float spinHeading;                      // +0x24
	int8_t nearMiss;                        // +0x28
	int nmWitness;                          // +0x2c (PORT: the witness's index, -1 none)
	int nmA, nmB;                           // +0x30 / +0x34: its bodies (PORT: car slots)
	int lastColl;                           // +0x38: WorldTimer of the last collision
	float lastImpulse;                      // +0x3c
	int lastType;                           // +0x40: 3 a wall / track, 0 a car (-1 none)
} s_misc;

static int s_now;              // r13-0x5508 this frame (PORT: the World timer, from the race)
static const StyleInput* s_in; // this frame's (the collision hook runs between updates: the last)
static StyleInput s_last;
static int s_lastNos;          // PORT: CarState +0x3b8 last frame (StartNitrous gives it a new value)

#define HUD_LIST_MAX 32
static StyleHudMoment s_hud[HUD_LIST_MAX];
static int s_hudN;

static uint32_t rd32(const uint8_t* p) {
	uint32_t v;
	memcpy(&v, p, 4);
	return v;
}

static const uint8_t* find_chunk(const uint8_t* d, uint32_t a, uint32_t b, uint32_t want, uint32_t* at) {
	while (a + 8 <= b) {
		const uint32_t id = rd32(d + a), sz = rd32(d + a + 4);
		if (a + 8 + sz > b)
			return NULL;
		if (id == want) {
			*at = a;
			return d + a;
		}
		if (id & 0x80000000u) {
			const uint8_t* p = find_chunk(d, a + 8, a + 8 + sz, want, at);
			if (p)
				return p;
		}
		a += 8 + sz;
	}
	return NULL;
}

// LoaderStyleMomentsInfo 0x80037c84: the records at (chunk + 0x17) & ~0xf.
bool style_load(const uint8_t* globalB, uint32_t len) {
	uint32_t at = 0;
	s_loaded = false;
	if (!globalB || !find_chunk(globalB, 0, len, CHUNK_STYLE_MOMENTS, &at))
		return false;
	const uint32_t base = (at + 0x17u) & ~0xfu;
	if (base + sizeof s_info > len)
		return false;
	memcpy(s_info, globalB + base, sizeof s_info);
	s_loaded = true;
	return true;
}

uint32_t style_name(int type) {
	return s_loaded && type >= 0 && type < STYLE_MOMENTS ? s_info[type].name : 0;
}

static float since(int t) {
	return (float)(s_now - t) * TICK;
}

// ---- StyleMoment -------------------------------------------------------------------------------

static void moment_reset(StyleMoment* m) {  // 0x80038234
	m->bestPoints = 0.0f;
	m->mult = 1;
	m->intensity = 1.0f;
	m->trigTime = 0;
	m->count = 0;
	m->points = m->accum = m->total = m->bestDur = 0.0f;
	m->aborted = 0;
	m->startTime = 0;
	m->state = 2;
}

// CalculateNewPoints 0x80038018: the points so far plus rate x dt x the multiplier x the
// intensity, held to the cap (a positive cap the most, a negative one the least); the accumulator
// takes rate x dt x intensity (at most the new points).
static float moment_calc(StyleMoment* m, float dt) {
	const float cap = m->info->cap;
	const float nw = m->info->rate * dt * (float)m->mult * m->intensity + m->points;
	float res = nw;
	if (cap > 0.0f) {          // DAT_8026b218 = 0
		if (cap - nw < 0.0f)
			res = cap;
	} else if (cap < 0.0f) {
		res = cap;
		if (cap - nw < 0.0f)
			res = nw;
	}
	float inc = m->info->rate * dt * m->intensity;
	if (res - inc < 0.0f)
		inc = res;
	m->accum += inc;
	return res;
}

static bool past_threshold(const StyleInfo* i, float v) {  // DAT_8026b20c / b220 = 0
	return (i->rate < 0.0f && v < i->threshold) || (0.0f < i->rate && i->threshold < v);
}

static void moment_force_done(StyleMoment* m, int aborted) {  // 0x800381f8
	m->aborted = aborted;
	m->total += m->points;
	m->state = 3;
}

static void moment_cancel(StyleMoment* m, int aborted) {  // 0x800381b4
	if (m->state == 1)
		m->accum = m->points = 0.0f;  // DAT_8026b224
	m->aborted = aborted;
	m->state = 4;
}

static void moment_inc_mult(StyleMoment* m) {  // 0x80038384
	if (m->info->maxMult <= m->mult)
		return;
	m->mult += m->info->multInc;
}

static void moment_deactivate(StyleMoment* m) {  // 0x800382a0
	if (m->aborted) {
		m->aborted = 0;
		return;
	}
	if (m->state == 3) {
		m->count++;
		moment_inc_mult(m);
		const float dur = since(m->startTime);
		if (m->bestDur < dur)
			m->bestDur = dur;
		if (m->bestPoints < m->points)
			m->bestPoints = m->points;
	}
	m->startTime = 0;
	m->accum = m->points = 0.0f;  // DAT_8026b23c
	m->state = 2;
}

static void moment_update(StyleMoment* m, float dt) {  // 0x80037e84
	const float el = since(m->trigTime);
	if (m->info->timeout < el) {
		if (m->state == 0)
			moment_force_done(m, 0);
		else if (m->state == 1) {
			moment_cancel(m, 0);
			moment_deactivate(m);
		}
	}
	if ((unsigned)m->state < 2 && el < dt + dt)
		m->points = moment_calc(m, dt);
	if (m->state == 1 && m->info->minDur < since(m->startTime) && past_threshold(m->info, m->accum)) {
		m->count++;
		m->state = 0;
	}
}

static void moment_trigger(StyleMoment* m, float intensity) {  // 0x800380c4
	const int mc = m->info->maxCount;
	if (!((mc < 0 || m->count < mc) && (unsigned)(m->state - 3) > 1u))
		return;
	m->intensity = intensity;
	m->trigTime = s_now;
	if (!m->info->cont) {
		const float p = moment_calc(m, 1.0f);  // DAT_8026b21c
		if (past_threshold(m->info, p)) {
			m->points = p;
			m->state = 0;
			moment_force_done(m, 0);
		}
	} else if (m->state == 2) {
		m->startTime = s_now;
		m->state = 1;
	}
}

// ---- StylePointsAccumulator --------------------------------------------------------------------

static void trigger(int t, float intensity) {  // TriggerMoment 0x8003871c
	if (s_acc.m[t].enabled)
		moment_trigger(&s_acc.m[t], intensity);
}

static void clear_mult(int t) {  // ClearMultiplier 0x8003879c
	if (s_acc.m[t].enabled)
		s_acc.m[t].mult = 1;
}

static float race_points(bool recalc) {  // GetRaceStylePoints 0x80038840
	if (recalc) {
		s_acc.total = 0.0f;  // DAT_8026b270
		for (int i = 0; i < STYLE_MOMENTS; i++)
			if (s_acc.m[i].enabled && s_acc.m[i].counts)
				s_acc.total += (float)(int)s_acc.m[i].total;
	}
	return s_acc.total;
}

int style_race_points(void) {
	return (int)race_points(false);
}

float style_moment_total(int type) {
	return type >= 0 && type < STYLE_MOMENTS ? s_acc.m[type].total : 0.0f;
}

float style_moment_best_dur(int type) {
	return type >= 0 && type < STYLE_MOMENTS ? s_acc.m[type].bestDur : 0.0f;
}

float style_moment_best_points(int type) {
	return type >= 0 && type < STYLE_MOMENTS ? s_acc.m[type].bestPoints : 0.0f;
}

// Update 0x80038544: the total again, the moments shown or ended this frame to the HUD
// (FEUpdateStylePoints 0x800b4e54, only with feature 0x20000), then each moment's own update
// (the ended ones deactivated first).
static void acc_update(float dt, bool hud) {
	s_acc.total = 0.0f;  // DAT_8026b250
	for (int i = 0; i < STYLE_MOMENTS; i++) {
		StyleMoment* m = &s_acc.m[i];
		if ((m->state == 0 || m->state == 3 || m->state == 4) && !m->aborted && hud && s_hudN < HUD_LIST_MAX) {
			StyleHudMoment* h = &s_hud[s_hudN++];
			h->type = m->type;
			h->state = m->state;
			h->mult = m->mult;
			h->points = m->points;
			h->name = m->info->name;
			h->continuous = m->info->cont != 0;
		}
		if (m->counts)
			s_acc.total += (float)(int)m->total;
	}
	for (int i = 0; i < STYLE_MOMENTS; i++) {
		StyleMoment* m = &s_acc.m[i];
		if (m->state == 3 || m->state == 4)
			moment_deactivate(m);
		moment_update(m, dt);
	}
}

int style_take_hud_list(StyleHudMoment* out, int max) {
	const int n = s_hudN < max ? s_hudN : max;
	memcpy(out, s_hud, (size_t)n * sizeof *out);
	s_hudN = 0;
	return n;
}

// ---- MiscStyleManager --------------------------------------------------------------------------

static bool timer_set(int t) {
	return t != 0 && t != RACE_TIMER_UNSET;
}

static float time_since_collision(void) {  // 0x8003a234
	return timer_set(s_misc.lastColl) ? since(s_misc.lastColl) : 99999.9f;  // DAT_8026b398
}

static void dirty_clean_run(void) {  // 0x8003a2b0
	s_misc.cleanSection = s_misc.cleanLap = s_misc.cleanRace = 0;
}

// DetectCleanRun 0x8003a2c4: on a new boundary, CLEAN SECTION if nothing was hit since the last
// one (else the section starts clean and the multiplier goes); on a completed lap the same for
// CLEAN LAP, and LEAD LAP in first place (else its multiplier goes).
static void detect_clean_run(const StyleInput* in) {
	const RacingCar* rc = in->rc;
	if (!rc->newBoundary || s_misc.sectionEdge) {
		s_misc.sectionEdge = rc->newBoundary != 0;
	} else {
		s_misc.sectionEdge = 1;
		if (!s_misc.cleanSection) {
			s_misc.cleanSection = 1;
			clear_mult(STYLE_CLEAN_SECTION);
		} else
			trigger(STYLE_CLEAN_SECTION, 1.0f);  // DAT_8026b3ac
	}
	if (!rc->lapCompleted || s_misc.lapEdge) {
		s_misc.lapEdge = rc->lapCompleted != 0;
	} else {
		s_misc.lapEdge = 1;
		if (!s_misc.cleanLap) {
			s_misc.cleanLap = 1;
			clear_mult(STYLE_CLEAN_LAP);
		} else
			trigger(STYLE_CLEAN_LAP, 1.0f);
		// A drift race (TheRaceParameters +0x64) or online: GetLeaderBoardPos != 0 (0x8003a3e0 --
		// any place on the leaderboard); else the race position (DriverInfo +0x0a) is 1.
		if (in->drift ? drift_leaderboard_pos(0) != 0 : rc->rank == 1)
			trigger(STYLE_LEAD_LAP, 1.0f);
		else
			clear_mult(STYLE_LEAD_LAP);
	}
}

// DetectAirTime 0x8003a464: no wheel down, touching nothing, upright (up z > 0.8, or already
// counting) and 0.5 s since the last collision (or counting): HANG TIME while the car is more
// than 0.75 m over the ground.
static void detect_air_time(const StyleInput* in) {
	const float tsc = time_since_collision();
	const bool counting = s_acc.m[STYLE_HANG_TIME].state == 0;
	const bool air = in->wheelsDown == 0 && in->collisions == 0 && (0.8f < in->upZ || counting);  // DAT_8026b3b0
	const bool ok = air && (0.5f < tsc || counting);                                               // DAT_8026b3b4
	if (ok && 0.75f < in->height)                                                                  // DAT_8026b3b8
		trigger(STYLE_HANG_TIME, 1.0f);                                                            // DAT_8026b3bc
}

// DetectNearMiss 0x8003a58c: over 45 mph (20.1162 m/s), not blinking, 0.5 s since a collision.
// Idle: the first car-vs-car witness of the player's, neither blinking, not touching, closer than
// 1.5 m with the two closing at over 90 mph (40.2325 m/s) is watched. Watched: NEAR MISS when the
// pair parts (the witness expires or is past 1.875 m, or the slot holds another pair); a
// Collision ends it with nothing.
static void detect_near_miss(const StyleInput* in) {
	const bool ok = !in->blinking && 20.1162f < in->speed && 0.5f < time_since_collision();  // b3c0 / b3c4
	if (!ok) {
		s_misc.nearMiss = 0;
		s_misc.nmWitness = -1;
		s_misc.nmA = s_misc.nmB = -1;
	} else if (s_misc.nearMiss == 0) {
		s_misc.nmWitness = -1;
		s_misc.nmA = s_misc.nmB = -1;
		const CollWorld* w = in->coll;
		const int n = w ? coll_world_witness_count(w) : 0;
		for (int i = 0; i < n; i++) {
			const int k = coll_world_witness_at(w, i);
			CwWitnessInfo x;
			if (!coll_world_witness_info(w, k, &x) || x.near || x.a < 0 || x.b < 0)
				continue;
			if (x.a != 0 && x.b != 0)  // the player's car (slot 0)
				continue;
			if (in->carBlink[x.a] || in->carBlink[x.b] || !(x.dist < 1.5f))  // DAT_8026b3cc
				continue;
			float va[3], vb[3];
			if (!coll_world_car_velocity(w, x.a, va) || !coll_world_car_velocity(w, x.b, vb))
				continue;
			const float d2 = (va[2] - vb[2]) * (va[2] - vb[2]) + (va[0] - vb[0]) * (va[0] - vb[0]) +
			                 (va[1] - vb[1]) * (va[1] - vb[1]);
			const float rel = 5e-11f < d2 ? sqrtf(d2) : 0.0f;  // DAT_8026b3d0 / b3c8
			if (40.2325f < rel) {                              // DAT_8026b3d8
				s_misc.nmWitness = k;
				s_misc.nmA = x.a;
				s_misc.nmB = x.b;
				break;
			}
		}
		if (s_misc.nmWitness >= 0)
			s_misc.nearMiss++;
	} else if (s_misc.nearMiss == 1) {
		CwWitnessInfo x;
		const bool live = coll_world_witness_info(in->coll, s_misc.nmWitness, &x);
		if (live && (x.a != s_misc.nmA || x.b != s_misc.nmB)) {
			s_misc.nearMiss = 2;
		} else if (live && x.collision) {
			s_misc.nearMiss = 0;
		} else if (!live || !(x.dist <= 1.875f)) {  // HasExpired, or DAT_8026b3dc
			s_misc.nearMiss++;
		}
	}
	if (s_misc.nearMiss == 2) {
		trigger(STYLE_NEAR_MISS, 1.0f);  // DAT_8026b3d4
		s_misc.nearMiss = 0;
		s_misc.nmWitness = -1;
		s_misc.nmA = s_misc.nmB = -1;
	}
}

// CarState::GetYaw 0x8006be80: 0 below 1 m/s forward (DAT_8026efc8), else GetYawAlways 0x8006bec0:
// the heading less the velocity's direction (bATan), as an s16 x 2pi/65536, in -pi..pi.
float style_car_yaw(const StyleInput* in) {
	if (!(in->fwdSpeed >= 1.0f))
		return 0.0f;  // DAT_8026efcc
	const float a = atan2f(in->vel[1], in->vel[0]);
	const uint16_t va = (uint16_t)(int)lroundf(a * (65536.0f / 6.2831853f));
	const int16_t d = (int16_t)(uint16_t)(in->heading - va);
	float r = (float)d * 9.58738e-05f;  // DAT_8026efd0
	if (r > 3.14159f)                   // DAT_8026efd4 / efd8
		r -= 6.28318f;
	return r;
}

// DetectPowerSlide 0x8003a8e0: four wheels down, over 25 m/s, sliding over 5 degrees: POWERSLIDE
// at speed x |yaw| / 20, at most 1.
static void detect_power_slide(const StyleInput* in) {
	const float yaw = fabsf(style_car_yaw(in));
	if (5.0f * 0.0174533f < yaw && 25.0f < in->speed && in->wheelsDown == 4) {  // b3e4 / b3e8 / b3ec
		float k = in->speed * yaw / 20.0f;                                       // DAT_8026b3f0
		if (1.0f - k < 0.0f)                                                     // DAT_8026b3e0
			k = 1.0f;
		trigger(STYLE_POWERSLIDE, k);
	}
}

// Detect360 0x8003a9a4: four wheels down and turning (over 2 rad/s to start, over 1 to keep on):
// each 170 degrees of heading from the last mark is a step; the third is a 360.
static void detect_360(const StyleInput* in) {
	const float yr = fabsf(in->yawRate);
	const float hdeg = (float)in->heading * 0.00549316f;  // DAT_8026b3f4
	(void)time_since_collision();
	const bool spin = in->wheelsDown == 4 && ((s_misc.spin == 0 && 2.0f < yr) || (0 < s_misc.spin && 1.0f < yr));
	if (!spin) {
		s_misc.spin = 0;
	} else {
		const int8_t c = s_misc.spin;
		bool step = true;
		if (c != 0) {
			if (c < 0 || 2 < c)
				step = false;
			else {
				const float d = fabsf(hdeg - s_misc.spinHeading);
				float f = 360.0f - d;  // DAT_8026b400
				if (d - (360.0f - d) < 0.0f)
					f = d;
				if (fabsf(f) < 170.0f)  // DAT_8026b404
					step = false;
			}
		}
		if (step) {
			s_misc.spinHeading = hdeg;
			s_misc.spin = (int8_t)(c + 1);
		}
	}
	if (s_misc.spin == 3) {
		trigger(STYLE_360, 1.0f);  // DAT_8026b3fc
		s_misc.spin = 0;
	}
}

// DetectMiscellaneous 0x8003aaec: HEAD START in first place 1..1.5 s after GO with others in the
// race; DRAFTING over 20 m/s with Car +0x464 (the draft) over 0.25. PORT: the draft is not
// modelled (no Car +0x464), so no DRAFTING.
static void detect_misc(const StyleInput* in) {
	const Race* r = in->race;
	if (r->stage == RACE_STAGE_RACING && 1 < r->numCars) {  // +0x34..+0x40: the racers
		const float t = (float)r->raceTime * TICK;
		if (1.0f < t && t < 1.5f && in->rc->rank == 1)  // DAT_8026b414 / b418
			trigger(STYLE_HEAD_START, 1.0f);
	}
}

// DetectShortcut 0x8003ac04: the first time in each SHORTCUT zone (TrackPathZone +0x1a).
static void detect_shortcut(const StyleInput* in) {
	TrackPathZone* z = tp_find_zone_type(in->pos, in->direction, TPZ_SHORTCUT, NULL);
	if (z && z->visitInfo == 0) {
		z->visitInfo = 1;
		trigger(STYLE_SHORTCUT, 1.0f);  // DAT_8026b424
	}
}

// RegisterCollisionImpulse 0x8003aca0 for a Collision of the player's: an impulse of 5 or more
// in its first 0.1 s, with a wall or a car, or the car not on its wheels or tipped (up z <= 0.9).
// Over 10 the clean run is lost. With a traffic car: HIT TRAFFIC at impulse / 40 (at most 1) and
// the near-miss multiplier goes.
void style_collision_hook(void* ctx, const CollWorld* w, int witness) {
	(void)ctx;
	CwWitnessInfo x;
	if (!s_in || !coll_world_witness_info(w, witness, &x) || (x.a != 0 && x.b != 0))
		return;
	const float imp = x.impulseSum;
	if (!(5.0f <= imp))  // DAT_8026b428
		return;
	const bool twoCar = x.a >= 0 && x.b >= 0;
	// Collision +0x08 is its start; PORT: on the CollWorld clock.
	if (!(w->clock - x.start <= 0.1f && (x.wall || twoCar || s_in->wheelsDown < 1 || s_in->upZ <= 0.9f)))
		return;  // DAT_8026b43c / b440
	if (10.0f < imp)  // DAT_8026b444
		dirty_clean_run();
	int type = 3;
	if (twoCar) {
		// GetDriverInfo +4 == 3: a traffic car (the port's slots from RACE_MAX_CARS on).
		if (x.a >= RACE_MAX_CARS || x.b >= RACE_MAX_CARS) {
			float k = imp / 40.0f;  // DAT_8026b448
			if (1.0f - k < 0.0f)    // DAT_8026b44c
				k = 1.0f;
			if (s_in->rc->finishReason == 0)
				trigger(STYLE_HIT_TRAFFIC, k);
		}
		clear_mult(STYLE_NEAR_MISS);
		type = 0;
	}
	s_misc.lastType = type;
	s_misc.lastColl = s_now;
	s_misc.lastImpulse = imp;
}

// Update 0x80039f94.
static void misc_update(const StyleInput* in) {
	detect_clean_run(in);
	if (!in->finished) {
		detect_air_time(in);
		detect_power_slide(in);
		detect_360(in);
		detect_near_miss(in);
		detect_misc(in);
		detect_shortcut(in);
		return;
	}
	const Race* r = in->race;
	const RacingCar* rc = in->rc;
	if (s_misc.cleanRace && rc->lapsDone == r->params.laps) {  // DriverInfo +9, TheRaceParameters +0x30
		s_misc.cleanRace = 0;
		trigger(STYLE_CLEAN_RACE, 1.0f);  // DAT_8026b384
	}
	if (s_misc.finishDone)
		return;
	s_misc.finishDone = 1;
	if (r->numCars < 2 && !in->drift) {  // drift (+0x64): the leaderboard's place (0x8003a0e0)
		// A lap time to beat (goal 2, its time set, +0x90 0): TIME BONUS, the seconds under it.
		const bool goalSet = r->params.goalTime != 0 && r->params.goalTime != RACE_TIMER_UNSET;
		if (r->params.goal == 2 && goalSet && rc->raceTime < r->params.goalTime)
			trigger(STYLE_TIME_BONUS, (float)(r->params.goalTime - rc->raceTime) * TICK);
	} else if (in->drift ? drift_leaderboard_pos(0) == 1 : rc->finishRank == 1) {  // DriverInfo +0x0c
		trigger(STYLE_VICTORY, 1.0f);
	}
	if (0.0f < race_points(true)) {  // DAT_8026b394
		if (rc->finishReason == 7)
			trigger(STYLE_TOTALLED, 1.0f);
		else if (rc->finishReason == 6)
			trigger(STYLE_BLOWN_ENGINE, 1.0f);
	}
}

// ---- the player's -----------------------------------------------------------------------------

// StylePointsAccumulator::StylePointsAccumulator 0x800383c4 and MiscStyleManager's ctor
// 0x80039f18. PORT: TrackPathManager::ResetZoneVisitInfos too, so each race's shortcuts count.
// Each moment is enabled by its info's game kinds (+7) against the race's: 4 a drift race
// (0x802f5734 / r13 -0x7a58), 2 a drag race (0x802f5730 / r13 -0x7a54), 8 online (0x802f56fc;
// not ported), else 1.
void style_start(bool drift, bool drag) {
	const uint8_t kind = drift ? 4 : drag ? 2 : 1;
	memset(&s_acc, 0, sizeof s_acc);
	memset(&s_misc, 0, sizeof s_misc);
	for (int i = 0; i < STYLE_MOMENTS; i++) {
		StyleMoment* m = &s_acc.m[i];
		m->info = &s_info[i];
		m->type = i;
		m->counts = 1;
		moment_reset(m);
		m->enabled = s_loaded && (s_info[i].mask & kind) != 0;
	}
	s_misc.cleanSection = s_misc.cleanLap = s_misc.cleanRace = 1;
	s_misc.lastType = -1;
	s_misc.nmWitness = s_misc.nmA = s_misc.nmB = -1;
	s_lastNos = 0;
	s_hudN = 0;
	s_in = NULL;
	tp_reset_zone_visit_infos();
}

void style_update(const StyleInput* in, bool hud) {
	if (!s_loaded || !in->race || !in->rc)
		return;
	s_now = in->race->clock->timer;
	s_last = *in;
	s_in = &s_last;
	// Player::RacingJoyHandler 0x80033090: a burn started before GO (Race +0 <= 3) is a NOS
	// PURGE (DAT_8026ad34 1); after it, the radial blur (RadialBlurOn 0x80003e8c: the view's +0x44,
	// smear.c's nitrous look, which racescene.c turns on while the burn lasts).
	if (in->nosStart != s_lastNos && timer_set(in->nosStart) && in->race->stage <= RACE_STAGE_COUNTDOWN)
		trigger(STYLE_NOS_PURGE, 1.0f);
	s_lastNos = in->nosStart;
	misc_update(in);
	if (in->drift)
		drift_update(in);  // Player::UpdateGameState 0x80031690: DriftManager::Update
	acc_update(in->dt, hud);
}

// ---- DriftManager's reach (drift.c) -------------------------------------------------------------

void style_trigger(int type, float intensity) {
	trigger(type, intensity);
}

void style_abort(int type) {  // AbortMoment 0x80038750: a shown or counting moment cancelled
	StyleMoment* m = &s_acc.m[type];
	if (m->enabled && (m->state == 0 || m->state == 1))
		moment_cancel(m, 1);
}

void style_clear_multiplier(int type) {
	clear_mult(type);
}

void style_set_multiplier(int type, int mult) {
	s_acc.m[type].mult = mult;
}

void style_force_finish_all(void) {  // ForceFinishAll 0x800387d0
	for (int i = 0; i < STYLE_MOMENTS; i++) {
		StyleMoment* m = &s_acc.m[i];
		if (!m->enabled)
			continue;
		if (m->state == 0)
			moment_force_done(m, 1);
		else if (m->state == 1)
			moment_cancel(m, 1);
	}
}

void style_update_accumulator(float dt) {
	acc_update(dt, true);
}

void style_update_misc(const StyleInput* in) {
	if (!s_loaded)
		return;
	s_now = in->race->clock->timer;
	s_last = *in;
	s_in = &s_last;
	misc_update(in);
}

int style_moment_state(int type) {
	return s_acc.m[type].state;
}

float style_moment_points(int type) {
	return s_acc.m[type].points;
}

void style_moment_set_enabled(int type, bool on) {
	s_acc.m[type].enabled = on;
}

bool style_moment_enabled(int type) {
	return type >= 0 && type < STYLE_MOMENTS && s_acc.m[type].enabled;
}

void style_moment_set_counts(int type, bool on) {
	s_acc.m[type].counts = on;
}

float style_info_value8(int type) {
	return s_info[type].minDur;
}

void style_dirty_clean_run(void) {
	dirty_clean_run();
}

float style_time_since_collision(void) {
	return time_since_collision();
}

float style_last_impulse(void) {
	return s_misc.lastImpulse;
}

int style_last_collision_type(void) {
	return s_misc.lastType;
}

// ---- PORT test hook: DebugStylePoints= (nfsug_config.txt) ---------------------------------------
// "type:points,..." credited to those moments' race totals when the race ends (style_debug_apply,
// racescene.c, before the stats), so the harness reaches StyleAnimator.fng and RewardPopup.fng
// without the self-driving car having to earn them. Only an enabled moment counts, as retail.
static struct { int type; float pts; } s_dbgCredit[8];
static int s_dbgCredits;

void style_debug_set_credit(const char* spec) {
	s_dbgCredits = 0;
	while (spec && *spec && s_dbgCredits < 8) {
		char* end;
		const long t = strtol(spec, &end, 0);
		if (end == spec || *end != ':')
			break;
		spec = end + 1;
		const float p = strtof(spec, &end);
		if (end == spec)
			break;
		if (t >= 0 && t < STYLE_MOMENTS) {
			s_dbgCredit[s_dbgCredits].type = (int)t;
			s_dbgCredit[s_dbgCredits++].pts = p;
		}
		spec = *end == ',' ? end + 1 : end;
	}
}

int style_debug_apply(void) {
	for (int i = 0; i < s_dbgCredits; i++)
		s_acc.m[s_dbgCredit[i].type].total += s_dbgCredit[i].pts;
	if (s_dbgCredits > 0)
		race_points(true);
	return s_dbgCredits;
}
