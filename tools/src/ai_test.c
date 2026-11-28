/* NFSUG-3DS host test for `3DS Files/source/aidriver.c` (TASKS.md #62): AI racers on a race's
 * grid (TRACKB's ForwardStartingPosition / BackwardStartingPosition markers), a stock UG1 car from
 * GLOBALB each, TheDifficultyInfo from GLOBALB's chunk 0x34B00. A 3 s countdown with the start-line
 * state on, the GO, then N seconds of racing: each car's AIDriver thinks, PsychoDriver drives and
 * carsim moves it (ai_step + ai_move_physics). Each second it prints every car's route / point,
 * speed, distance along the track, lateral error from its DriveTarget and the action; at the end
 * the distance covered, the resets asked for, the falls (off TRACKB's road), the stalls (under
 * 1 m/s for 3 s after the GO) and NaNs. After `laps` laps a car gets ai_finish (EndOfRace).
 * Every car is an Avoidable to the others (ai_init registers it; ai_avoidables_update each frame),
 * and each action change is printed (Pass / Block / Draft among them). There is no car-to-car
 * collision here: the cars drive through each other.
 *
 * scenario 1 (the 10th argument): the AI's Pass / Block / Draft. Cars 0 and 1 side by side at the
 * first grid marker, 2.6 m either side of it, car 2 `gap` m (11th argument, default 12) behind car 0
 * and car 3 (if any) as far behind car 1. A test handicap so the ones behind can catch up: the
 * cars in front have their throttle capped at `frontThrottle` (12th argument, default 0.8).
 * scenario 2: as 1, with stand-in contacts for IJustGotHit: two cars whose centres are under
 * 4.4 m apart along the first's heading and 1.9 m across it "collide" (impulse 1) that frame
 * (the cars still drive through each other).
 *
 * build (msys2 gcc, from the repo root):
 *   gcc -O2 -Wall -ffp-contract=off -Itools/src/host -I"3DS Files/source" tools/src/ai_test.c \
 *     "3DS Files/source/aidriver.c" "3DS Files/source/psychodriver.c" "3DS Files/source/drivetarget.c" \
 *     "3DS Files/source/futurepoints.c" "3DS Files/source/aiutil.c" "3DS Files/source/brandom.c" \
 *     "3DS Files/source/carsim.c" "3DS Files/source/topology.c" "3DS Files/source/rideinfo.c" \
 *     "3DS Files/source/carparts.c" "3DS Files/source/trackroute.c" "3DS Files/source/trafficinter.c" "3DS Files/source/trackpath.c" \
 *     "3DS Files/source/quickspline.c" "3DS Files/source/jdlz.c" -lm -o ai_test
 * run:
 *   ai_test ["PC Files" [race [seconds [cars [reverse [laps [skill [traceCar [CARNAME
 *            [scenario [gap [frontThrottle [nitrous]]]]]]]]]]]]]
 * nitrous (13th argument, default 0): a test nitrous charge, s, for every car in place of the
 * car's NitrousInfo (a stock car has none), so the AI's MaybeUseNitrous / StopNitrous can be seen:
 * each burn's start and stop is printed with the car's speed, gear and the charge left.
 * e.g. ai_test "PC Files" 1001 40 3 0 2 5 -1 "" 1    (CARNAME "": the first player car)
 */
#include "aidriver.h"
#include "carparts.h"
#include "carsim.h"
#include "jdlz.h"
#include "rideinfo.h"
#include "topology.h"
#include "trackpath.h"
#include "trackroute.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void dbglog_line(const char* tag, const char* line) {
	printf("%s%s\n", tag, line);
}

static u8* load_lzc(const char* path, u32* len) {
	FILE* f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	const long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	u8* d = (u8*)malloc((size_t)n);
	if (!d || fread(d, 1, (size_t)n, f) != (size_t)n) {
		fclose(f);
		free(d);
		return NULL;
	}
	fclose(f);
	u8* out = NULL;
	u32 outLen = 0, used = 0;
	const bool ok = jdlz_decompress(d, (size_t)n, 0, &out, &outLen, &used);
	free(d);
	if (!ok)
		return NULL;
	*len = outLen;
	return out;
}

static u32 rd32(const u8* p) {
	u32 v;
	memcpy(&v, p, 4);
	return v;
}

static const u8* find_chunk(const u8* d, u32 a, u32 b, u32 want, u32* size) {
	while (a + 8 <= b) {
		const u32 id = rd32(d + a), sz = rd32(d + a + 4);
		if (a + 8 + sz > b)
			return NULL;
		if (id == want) {
			*size = sz;
			return d + a + 8;
		}
		if (id & 0x80000000u) {
			const u8* p = find_chunk(d, a + 8, a + 8 + sz, want, size);
			if (p)
				return p;
		}
		a += 8 + sz;
	}
	return NULL;
}

static uint32_t bstring_hash(const char* s) {
	uint32_t h = 0xFFFFFFFFu;
	while (*s)
		h = h * 33 + (uint8_t)*s++;
	return h;
}

// TrackPositionMarkers (chunk 0x34146), as trackroute_test.c reads them.
typedef struct {
	int slot;
	float pos[3];
	unsigned angle;
} Mark;
static Mark s_marks[16];
static int s_nmarks;

static void find_marks(const uint8_t* d, uint32_t a, uint32_t b, uint32_t want) {
	while (a + 8 <= b) {
		const uint32_t id = rd32(d + a), sz = rd32(d + a + 4);
		if (a + 8 + sz > b)
			return;
		if (id == 0x34146) {
			const uint32_t q = (a + 0x17) & ~0xFu, end = a + 8 + sz;
			for (uint32_t r = q; r + 0x30 <= end && s_nmarks < 16; r += 0x30) {
				if (rd32(d + r + 8) != want)
					continue;
				Mark* m = &s_marks[s_nmarks++];
				m->slot = (int)rd32(d + r + 0xc);
				memcpy(m->pos, d + r + 0x10, 12);
				uint16_t ang;
				memcpy(&ang, d + r + 0x20, 2);
				m->angle = ang;
			}
		} else if (id & 0x80000000u) {
			find_marks(d, a + 8, a + 8 + sz, want);
		}
		a += 8 + sz;
	}
}

// ---- the probe: topology.c's GetElevation, one coordinate per car

typedef struct {
	TopoCoord tc;
	float lastZ;
	int misses;
	const DrivingLocation* loc;  // the AI's route point: the off-road plane's
} Probe;

// Test only: off TRACKB's topology (no walls here: the collision world is another module) the
// probe answers the plane of the car's current route point carried on sideways and ahead (its
// fwdSlope / sideSlope), else a level plane at the last road height, and counts the miss.
static bool probe(void* user, const float p[3], CarSimGround* out) {
	Probe* pr = (Probe*)user;
	bool hit = false;
	out->z = topo_get_elevation(&pr->tc, p, &out->terrain, out->n, &hit);
	if (hit) {
		pr->lastZ = out->z;
	} else {
		pr->misses++;
		out->z = pr->lastZ;
		out->n[0] = out->n[1] = 0.0f;
		out->n[2] = 1.0f;
		const TrackRoutePoint* pt = pr->loc ? pr->loc->point : NULL;
		if (pt) {
			const float dx = p[0] - pt->pos[0], dy = p[1] - pt->pos[1];
			const float along = dx * pt->fwd[0] + dy * pt->fwd[1];
			const float side = dx * pt->fwd[1] - dy * pt->fwd[0];  // right +
			out->z = pt->pos[2] + along * pt->fwdSlope + side * pt->sideSlope;
			// The plane's normal: -grad z, 1 (the right vector is (fwd.y, -fwd.x)).
			float n[3] = {-(pt->fwd[0] * pt->fwdSlope + pt->fwd[1] * pt->sideSlope),
			              -(pt->fwd[1] * pt->fwdSlope - pt->fwd[0] * pt->sideSlope), 1.0f};
			const float l = sqrtf(n[0] * n[0] + n[1] * n[1] + 1.0f);
			out->n[0] = n[0] / l;
			out->n[1] = n[1] / l;
			out->n[2] = 1.0f / l;
		}
		out->terrain = 1;
	}
	out->hit = true;
	return true;
}

static bool finite_state(const CarSim* c) {
	const float* v[3] = {c->pos, &c->R[0][0], c->vel};
	const int n[3] = {3, 9, 3};
	for (int k = 0; k < 3; k++)
		for (int i = 0; i < n[k]; i++)
			if (!isfinite(v[k][i]))
				return false;
	return true;
}

static uint16_t angle_of(float x, float y) {
	return (uint16_t)(int)lrint(atan2((double)y, (double)x) * 32768.0 / M_PI);
}

#define MAXCARS 8

typedef struct {
	CarSim sim;
	AiCar ai;
	Probe pr;
	float progress;   // track metres covered since the GO
	float lastDist;
	int resets, misses0, stallFrames, stalls, nan, lastFallSec;
	int falls;
	bool finished, stalled;
	float maxLat, sumSpeed;
	int samples;
	int changes[0x16];  // action changes, by the new action's type
	bool nosOn;
	int burns;
	float burnSecs, burnFrom;
	float draftSecs, draftMax;  // time with Car +0x464 > 0, and its peak
} Racer;

static Racer s_r[MAXCARS];

static const char* action_name(int t) {
	return ai_action_name(t);
}

// For an action change: the car's place relative to the nearest other car (track metres ahead,
// metres to its left), from the nearby list the last think left (empty after CleanUpAfterThink,
// so from positions here).
static void print_neighbour(int i, int ncars) {
	const CarSim* me = &s_r[i].sim;
	const float fx = me->R[0][0], fy = me->R[0][1];
	int best = -1;
	float bd = 1e30f, ba = 0.0f, bl = 0.0f;
	for (int j = 0; j < ncars; j++) {
		if (j == i)
			continue;
		const float dx = s_r[j].sim.pos[0] - me->pos[0], dy = s_r[j].sim.pos[1] - me->pos[1];
		const float d2 = dx * dx + dy * dy;
		if (d2 < bd) {
			bd = d2;
			best = j;
			ba = dx * fx + dy * fy;
			bl = -dx * fy + dy * fx;
		}
	}
	if (best >= 0)
		printf(" (nearest: car %d, %+.1f m ahead, %+.1f m left, %.1f vs %.1f m/s)", best, ba, bl, me->speed,
		       s_r[best].sim.speed);
}

// Test stand-in for the AI's reset (Car::ResetToRoutePoint 0x800266f8 at speed 0 onto the
// AI's current route point, else the nearest racing route point), then AICarController::JustReset.
static void reset_racer(Racer* r, int dir) {
	CarSim* c = &r->sim;
	TrackRoute* route = r->ai.loc.route;
	TrackRoutePoint* pt = r->ai.loc.point;
	if (!route || !pt) {
		float best = 1e30f;
		const TrackRouteManager* m = tr_manager();
		for (int i = 0; i < m->numRacing; i++) {
			TrackRoutePoint* q = tr_route_find_closest_point(m->racing[i], c->pos, 999999.0f, 0, r->ai.coord.dist);
			if (!q)
				continue;
			const float dx = q->pos[0] - c->pos[0], dy = q->pos[1] - c->pos[1];
			if (dx * dx + dy * dy < best) {
				best = dx * dx + dy * dy;
				pt = q;
				route = m->racing[i];
			}
		}
	}
	if (!pt)
		return;
	const float sign = dir ? -1.0f : 1.0f;
	float at[3];
	tr_point_get_forward_position3(pt, at, 0.0f, 0.0f);
	at[2] = pt->pos[2];
	r->pr.lastZ = pt->pos[2];
	carsim_reset(c, at, angle_of(pt->fwd[0] * sign, pt->fwd[1] * sign), 0.0f, probe, &r->pr);
	c->resetRequest = false;
	ai_just_reset(&r->ai);
	r->lastDist = r->ai.coord.dist;
	r->resets++;
}

int main(int argc, char** argv) {
	const char* pc = argc > 1 ? argv[1] : "PC Files";
	const int race = argc > 2 ? atoi(argv[2]) : 1001;
	const float seconds = argc > 3 ? (float)atof(argv[3]) : 120.0f;
	int ncars = argc > 4 ? atoi(argv[4]) : 4;
	const int reverse = argc > 5 ? atoi(argv[5]) : 0;
	const int laps = argc > 6 ? atoi(argv[6]) : 2;
	const int skill = argc > 7 ? atoi(argv[7]) : 5;
	const int trace = argc > 8 ? atoi(argv[8]) : -1;  // a car to print every 0.25 s
	const char* want = argc > 9 && argv[9][0] ? argv[9] : NULL;  // a car by name (default: the first player car)
	const int scenario = argc > 10 ? atoi(argv[10]) : 0;           // 1: side by side + behind (above)
	const float gap = argc > 11 ? (float)atof(argv[11]) : 12.0f;
	const float frontThrottle = argc > 12 ? (float)atof(argv[12]) : 0.8f;
	const float nitrous = argc > 13 ? (float)atof(argv[13]) : 0.0f;
	char p[512];

	// GLOBALB: the car and TheDifficultyInfo.
	u32 gbLen = 0;
	snprintf(p, sizeof p, "%s/Global/GlobalB.lzc", pc);
	u8* gb = load_lzc(p, &gbLen);
	if (!gb || !cp_init(gb, gbLen)) {
		fprintf(stderr, "GLOBALB or its car parts missing\n");
		return 1;
	}
	u32 dsz = 0;
	const u8* diff = find_chunk(gb, 0, gbLen, 0x34B00u, &dsz);
	if (diff && dsz < 0x824)
		diff = NULL;
	const u8* cti = NULL;
	int type = -1;
	for (int t = 0; t < 128 && !cti; t++) {
		const u8* r = cp_car_type_info_at(gb, gbLen, t);
		if (!r || !r[0x40] || rd32(r + 0xc54) != 0)
			continue;
		if (want && strcmp((const char*)r, want) != 0)
			continue;
		cti = r;
		type = t;
	}
	static u8 cfg[CP_CONFIG_SIZE];
	if (!cti || !ri_set_defaults(gb, gbLen, cfg, type, 0)) {
		fprintf(stderr, "no car\n");
		return 1;
	}
	u8 spec[RI_SPEC_SIZE], cpi[0x2b0];
	memcpy(spec, cfg + 0x2e0, RI_SPEC_SIZE);
	s8 cls = 0;
	ri_build_cpi(cti, spec, cpi, &cls);
	if (diff) {
		float f[4];
		memcpy(f, diff + 0x380 + skill * 0x54, 12);
		memcpy(f + 3, diff + 0x394 + skill * 0x54, 4);
		float refresh;
		memcpy(&refresh, diff + 0x820, 4);
		printf("car %s class %d; DifficultyInfo %u bytes: skill %d signpost odds %.3f %.3f %.3f, line speed x %.3f, "
		       "offset byte %d, refresh %.2f s\n",
		       (const char*)cti, cls, (unsigned)dsz, skill, f[0], f[1], f[2], f[3], diff[0x3d0 + skill * 0x54], refresh);
	} else {
		printf("car %s class %d; no DifficultyInfo\n", (const char*)cti, cls);
	}

	// TRACKB: topology for the probe; track paths and routes for the AI.
	u32 tbLen = 0, trLen = 0;
	snprintf(p, sizeof p, "%s/Tracks/TRACKB%d.lzc", pc, race);
	u8* tb = load_lzc(p, &tbLen);
	u8* tr = load_lzc(p, &trLen);
	if (!tb || !tr || !topo_load(tb, tbLen)) {
		fprintf(stderr, "TRACKB%d or its topology missing\n", race);
		return 1;
	}
	if (!tp_load(tr, trLen)) {
		fprintf(stderr, "no track paths\n");
		return 1;
	}
	tp_set_reverse_track_direction(reverse);
	if (!tr_load(tr, trLen)) {
		fprintf(stderr, "no track routes\n");
		return 1;
	}
	tr_set_race_parameters(reverse, 0);
	if (!tr_init_track_routes()) {
		fprintf(stderr, "InitTrackRoutes failed\n");
		return 1;
	}
	const float length = tp_manager()->length;
	const TrackRouteManager* m = tr_manager();
	printf("race %d %s: track length %.1f m, %d racing routes, %d signposts\n", race, reverse ? "reverse" : "forward",
	       length, m->numRacing, m->numSignposts);
	// The TrackRoute word DrivingChoice::IsValid reads (+0x34 + line x 0x34), for the first route.
	if (m->numRacing > 0) {
		const u8* rb = (const u8*)m->racing[0];
		printf("  route %d line words:", m->racing[0]->number);
		for (int l = 0; l < 4; l++)
			printf(" [%d] %02x %02x %02x %02x", l, rb[0x34 + l * 0x34], rb[0x35 + l * 0x34], rb[0x36 + l * 0x34],
			       rb[0x37 + l * 0x34]);
		printf("  hasLine %d %d %d %d\n", m->racing[0]->hasLine[0], m->racing[0]->hasLine[1], m->racing[0]->hasLine[2],
		       m->racing[0]->hasLine[3]);
	}

	find_marks(tr, 0, trLen, bstring_hash(reverse ? "BackwardStartingPosition" : "ForwardStartingPosition"));
	// By slot.
	for (int i = 0; i < s_nmarks; i++)
		for (int j = i + 1; j < s_nmarks; j++)
			if (s_marks[j].slot < s_marks[i].slot) {
				const Mark t = s_marks[i];
				s_marks[i] = s_marks[j];
				s_marks[j] = t;
			}
	if (ncars > s_nmarks)
		ncars = s_nmarks;
	if (ncars > MAXCARS)
		ncars = MAXCARS;
	if (ncars <= 0) {
		fprintf(stderr, "no grid markers\n");
		return 1;
	}

	static AiWorld w;
	memset(&w, 0, sizeof w);
	w.tick = 4000;  // PORT: the clock runs from 1 s so a start tick of 0 never reads "not started"
	w.raceStartTick = 0;
	w.direction = reverse;
	w.numRacers = ncars;
	w.difficulty = diff;
	w.seed = 0x1234567u;
	w.racing = true;
	w.laps = laps;
	w.drag = getenv("NFSUG_DRAG") != NULL;  // the drag goal (AIGoalWinDragRace) and launch

	for (int i = 0; i < ncars; i++) {
		Racer* r = &s_r[i];
		CarSim* c = &r->sim;
		carsim_init(c, cpi, cti);
		carsim_set_car_class(c, cls);
		if (nitrous > 0.0f)
			c->nosTime = nitrous;  // the test charge (above); carsim_place fills it
		topo_coord_init(&r->pr.tc);
		r->pr.loc = &r->ai.loc;
		Mark mk = s_marks[i];
		if (scenario == 1 || scenario == 2) {
			// Side by side at marker 0, the rest behind them (car-space x forward, y left).
			const float a = (float)s_marks[0].angle * (6.28318531f / 65536.0f), ca = cosf(a), sa = sinf(a);
			const float back = i >= 2 ? -gap : 0.0f, left = (i & 1) ? -2.6f : 2.6f;
			mk = s_marks[0];
			mk.pos[0] = s_marks[0].pos[0] + ca * back - sa * left;
			mk.pos[1] = s_marks[0].pos[1] + sa * back + ca * left;
		}
		const float road = topo_get_elevation(&r->pr.tc, mk.pos, NULL, NULL, NULL);
		r->pr.lastZ = road;
		const float at[3] = {mk.pos[0], mk.pos[1], road + carsim_rest_height(c)};
		carsim_place(c, at, (u16)mk.angle);
		carsim_set_race_state(c, 2);
		if (w.drag)
			carsim_set_drag(c, true, skill);
		ai_init(&r->ai, &w, c, cls, skill, i, 0.0f);
		r->ai.carNumber = i + 1;
		ai_set_start_line(&r->ai, true);
		printf("  car %d at slot %d (%.1f, %.1f) bAngle %u, half width %.2f%s\n", i, mk.slot, at[0], at[1],
		       mk.angle, r->ai.halfWidth, scenario == 1 && i < 2 ? ", throttle capped" : "");
	}

	const float dt = 1.0f / 60.0f;
	const bool noDraft = getenv("NFSUG_NODRAFT") != NULL;
	const int countdown = 180;
	const int total = countdown + (int)(seconds * 60.0f);
	printf("countdown 3 s, then %.0f s of racing (%d cars, %d laps, skill %d)\n", seconds, ncars, laps, skill);
	for (int f = 0; f < total; f++) {
		ai_world_tick(&w, dt);
		w.secsToGo = (float)(countdown - f) / 60.0f;  // GetNumSecondsUntilGoWillBeDisplayed
		if (f == countdown) {  // the GO
			w.canStart = true;
			w.raceStartTick = w.tick;
			w.startPercent = s_r[0].ai.coord.percent * 100.0f;  // the grid: the start line's percent
			for (int i = 0; i < ncars; i++) {
				ai_set_start_line(&s_r[i].ai, false);
				carsim_set_race_state(&s_r[i].sim, 4);
				s_r[i].lastDist = s_r[i].ai.coord.dist;
			}
		}
		ai_avoidables_update(&w);  // World::DoTimestep's AvoidableUpdate, before the cars
		// Car::Think 0x8002491c: Car +0x464 (racescene.c drafts_update). NFSUG_NODRAFT=1: off.
		for (int i = 0; i < ncars; i++) {
			float fsum = 0.0f;
			if (!noDraft)
				for (int j = 0; j < ncars && fsum < 0.9f; j++)
					if (j != i)
						fsum += carsim_draft_from(s_r[i].sim.pos, s_r[j].sim.pos, s_r[j].sim.v);
			fsum = fsum < 0.9f ? fsum : 0.9f;
			carsim_set_draft(&s_r[i].sim, fsum);
			if (fsum > 0.0f && f >= countdown)
				s_r[i].draftSecs += dt;
			if (fsum > s_r[i].draftMax)
				s_r[i].draftMax = fsum;
		}
		for (int i = 0; i < ncars; i++) {
			Racer* r = &s_r[i];
			CarSim* c = &r->sim;
			// World::GetDistanceToClosestPlayer: no human here.
			r->ai.closestPlayer = 999999.0f;
			r->ai.lapsDone = (int)(r->progress / length);
			r->ai.numHits = 0;
			if (scenario == 2 && f >= countdown)
				for (int j = 0; j < ncars && r->ai.numHits < AI_MAX_HITS; j++) {
					if (j == i)
						continue;
					const float dx = s_r[j].sim.pos[0] - c->pos[0], dy = s_r[j].sim.pos[1] - c->pos[1];
					const float along = dx * c->R[0][0] + dy * c->R[0][1];
					const float across = -dx * c->R[0][1] + dy * c->R[0][0];
					if (fabsf(along) < 4.4f && fabsf(across) < 1.9f) {
						r->ai.hitAv[r->ai.numHits] = &s_r[j].ai.self;
						r->ai.hitImpulse[r->ai.numHits++] = 1.0f;
					}
				}
			ai_step(&r->ai, dt);
			const bool on = carsim_nitrous_on(c);
			if (on != r->nosOn) {
				int tot, left, start, now;
				carsim_nitrous_timers(c, &tot, &left, &start, &now);
				const float t = (f - countdown) * dt;
				printf("  %6.2f s car %d: nitrous %s, %.1f mph, gear %d, %.2f s of %.2f left, lap %d", t, i,
				       on ? "ON " : "off", fabsf(c->speed) * 2.237f, carsim_gear(c), left / 4000.0f,
				       tot / 4000.0f, r->ai.lapsDone);
				if (on) {
					r->burns++;
					r->burnFrom = t;
				} else {
					r->burnSecs += t - r->burnFrom;
					printf(" (burnt %.2f s)", t - r->burnFrom);
				}
				printf("\n");
				r->nosOn = on;
			}
			if (r->ai.haveAction && r->ai.action.type != r->ai.lastLoggedAction) {
				printf("  %6.2f s car %d: action %s -> %s", (f - countdown) * dt, i,
				       r->ai.lastLoggedAction < 0 ? "none" : action_name(r->ai.lastLoggedAction),
				       action_name(r->ai.action.type));
				print_neighbour(i, ncars);
				printf("\n");
				r->ai.lastLoggedAction = r->ai.action.type;
				r->changes[r->ai.action.type < 0x15 ? r->ai.action.type : 0x15]++;
			}
			if ((scenario == 1 || scenario == 2) && i < 2 && c->drvThr > frontThrottle)
				c->drvThr = frontThrottle;  // the test handicap (above)
			ai_move_physics(c, probe, &r->pr, dt);
			if (!finite_state(c)) {
				if (!r->nan++)
					printf("  car %d: NaN at %.2f s\n", i, (f - countdown) * dt);
				continue;
			}
			if (c->resetRequest)
				reset_racer(r, reverse);
			if (f < countdown)
				continue;
			const float d = tp_compare_distances(r->ai.coord.dist, r->lastDist);
			r->lastDist = r->ai.coord.dist;
			if (fabsf(d) < 50.0f)
				r->progress += d;  // TrackPath distances already run with the race direction
			if (!r->finished && r->progress >= length * (float)laps) {
				r->finished = true;
				ai_finish(&r->ai);
				printf("  car %d finished %d laps at %.2f s\n", i, laps, (f - countdown) * dt);
			}
			if (fabsf(c->speed) < 1.0f && f - countdown > 120) {
				if (++r->stallFrames == 180 && !r->finished) {
					r->stalls++;
					printf("  car %d stalled at %.1f s (route point %d, action %s)\n", i, (f - countdown) * dt,
					       ai_route_point(&r->ai), action_name(r->ai.action.type));
				}
			} else {
				r->stallFrames = 0;
			}
			const int sec = (f - countdown) / 60;
			if (r->pr.misses > r->misses0) {
				if (sec != r->lastFallSec || r->falls == 0) {
					r->falls++;
					r->lastFallSec = sec;
				}
				r->misses0 = r->pr.misses;
			}
			const float lat = fabsf(ai_lateral_error(&r->ai));
			if (r->ai.pd.target.count > 1 && isfinite(lat) && lat > r->maxLat && !r->finished)
				r->maxLat = lat;
			r->sumSpeed += c->speed;
			r->samples++;
			if (i == trace && (f - countdown) % 15 == 0)
				printf("    [%d] %6.2f s pos %8.1f %8.1f %6.1f  v %5.1f want %6.1f  thr %.2f brk %.2f eb %.2f steer %6d  "
				       "wheels %d  route %3d pt %4d line %d  lat %+6.2f  misses %d  sp %d %s\n",
				       i, (f - countdown) * dt, c->pos[0], c->pos[1], c->pos[2], c->speed, r->ai.pd.desired,
				       r->ai.pd.throttle, r->ai.pd.brake, r->ai.pd.ebrake, r->ai.pd.steer, c->wheelsDown,
				       r->ai.loc.route ? r->ai.loc.route->number : -1, ai_route_point(&r->ai), r->ai.loc.line,
				       ai_lateral_error(&r->ai), r->pr.misses, r->ai.signpostChosen, action_name(r->ai.action.type));
		}
		if (f >= countdown && (f - countdown) % 60 == 0 && ((f - countdown) / 60) % 5 == 0) {
			printf("t %5.1f s\n", (f - countdown) * dt);
			for (int i = 0; i < ncars; i++) {
				const Racer* r = &s_r[i];
				const CarSim* c = &r->sim;
				printf("  car %d: route %3d pt %4d  %6.1f mph  progress %8.1f m  lat %+6.2f  thr %.2f brk %.2f "
				       "steer %6d  gear %d  wheels %d  %s  dt %d fp %d\n",
				       i, r->ai.loc.route ? r->ai.loc.route->number : -1, ai_route_point(&r->ai), c->speed * 2.237f,
				       r->progress, ai_lateral_error(&r->ai), r->ai.pd.throttle, r->ai.pd.brake, r->ai.pd.steer,
				       carsim_gear(c), c->wheelsDown, action_name(r->ai.action.type), r->ai.pd.target.count,
				       r->ai.fp.count);
			}
		}
	}
	int bad = 0;
	printf("summary after %.0f s:\n", seconds);
	for (int i = 0; i < ncars; i++) {
		const Racer* r = &s_r[i];
		printf("  car %d: %8.1f m (%.2f laps), avg %.1f mph, max lateral error %.2f m, resets %d, off-road %d (%d "
		       "probe misses), stalls %d, NaN %d%s\n",
		       i, r->progress, r->progress / length, r->samples ? r->sumSpeed / r->samples * 2.237f : 0.0f, r->maxLat,
		       r->resets, r->falls, r->pr.misses, r->stalls, r->nan, r->finished ? ", finished" : "");
		printf("    actions taken: pass %d, block %d, draft %d, justdrive %d, getunstuck %d, accident %d, avoid %d, gothit %d\n",
		       r->changes[AI_ACTION_PASS], r->changes[AI_ACTION_BLOCK], r->changes[AI_ACTION_DRAFT],
		       r->changes[AI_ACTION_JUST_DRIVE], r->changes[AI_ACTION_GET_UNSTUCK],
		       r->changes[AI_ACTION_ACCIDENT_RECOVERY], r->changes[AI_ACTION_AVOID_AVOIDABLE], r->changes[AI_ACTION_I_JUST_GOT_HIT]);
		printf("    draft: %.1f s in a draft, peak %.2f\n", r->draftSecs, r->draftMax);
		if (nitrous > 0.0f)
			printf("    nitrous: %d burns, %.2f s burnt%s\n", r->burns, r->burnSecs, r->nosOn ? " (one still on)" : "");
		if (r->nan || r->progress < length * 0.5f)
			bad++;
	}
	printf("%s: %d of %d cars short of half a lap or with NaNs\n", bad ? "FAIL" : "ok", bad, ncars);
	return bad ? 1 : 0;
}
