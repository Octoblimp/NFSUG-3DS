/* NFSUG-3DS host test for car-vs-car collisions in `3DS Files/source/collworld.c`: up to four stock
 * cars (GLOBALB, ri_build_cpi, each with its GEOMETRY.BIN hull) in ONE CollWorld on a race's
 * TRACKB topology, stepped with coll_world_multi_step (World::DoTimestep's order: every car
 * moves, then the car-vs-track and car-vs-car contacts are resolved together). Scripted runs on
 * the race's grid (ForwardStartingPosition slot 0, its heading):
 *   1. side swipe: two cars side by side at 20 m/s, each steering into the other;
 *   2. rear-end: a car at 25 m/s into a car rolling at 5 m/s 12 m ahead;
 *   3. head-on: two cars at 15 m/s towards each other, 0.3 m off centre;
 *   4. blinking: the rear-end again with the front car blinking (Car::IsBlinking) -- no contact;
 *   5. a second car 200 m away changes nothing: car 0 bit-identical to coll_car_world_step alone;
 * then 6. an AI race: N AI cars from the grid in one world (ai_step for each, then one
 * coll_world_multi_step with NULL inputs, as racescene does), counting car-vs-car hits.
 * Throughout: NaN checks, the impulses, and the hulls' overlap after every frame (an independent
 * support-function search over unit directions: negative is a penetration depth).
 *
 * build (msys2 gcc, from the repo root):
 *   gcc -O2 -Wall -ffp-contract=off -Itools/src/host -I"3DS Files/source" tools/src/cvc_test.c \
 *     "3DS Files/source/collworld.c" "3DS Files/source/collision.c" "3DS Files/source/aidriver.c" \
 *     "3DS Files/source/psychodriver.c" "3DS Files/source/drivetarget.c" "3DS Files/source/futurepoints.c" \
 *     "3DS Files/source/aiutil.c" "3DS Files/source/brandom.c" "3DS Files/source/carsim.c" \
 *     "3DS Files/source/topology.c" "3DS Files/source/rideinfo.c" "3DS Files/source/carparts.c" \
 *     "3DS Files/source/trackroute.c" "3DS Files/source/trafficinter.c" "3DS Files/source/trackpath.c" "3DS Files/source/quickspline.c" \
 *     "3DS Files/source/jdlz.c" -lm -o cvc_test
 * run:
 *   cvc_test ["PC Files" [race [CAR [seconds [cars]]]]]     (defaults 1001, GOLF, 60, 4)
 */
#include "aidriver.h"
#include "carparts.h"
#include "carsim.h"
#include "collision.h"
#include "collworld.h"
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

static u8* load_file(const char* path, u32* n) {
	FILE* f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	long len = ftell(f);
	fseek(f, 0, SEEK_SET);
	u8* d = (u8*)malloc(len > 0 ? (size_t)len : 1);
	if (!d || fread(d, 1, (size_t)len, f) != (size_t)len) {
		fclose(f);
		free(d);
		return NULL;
	}
	fclose(f);
	*n = (u32)len;
	return d;
}

static u8* load_lzc(const char* path, u32* len) {
	u32 n;
	u8* d = load_file(path, &n);
	if (!d)
		return NULL;
	u8* out = NULL;
	u32 outLen = 0, used = 0;
	const bool ok = jdlz_decompress(d, n, 0, &out, &outLen, &used);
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

static float dot3(const float a[3], const float b[3]) {
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static float len3(const float a[3]) {
	return sqrtf(dot3(a, a));
}

static uint32_t bstring_hash(const char* s) {
	uint32_t h = 0xFFFFFFFFu;
	while (*s)
		h = h * 33 + (uint8_t)*s++;
	return h;
}

// TrackPositionMarkers (chunk 0x34146), as ai_test.c reads them.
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

// ---- the probe: GetElevation per car; off the road the AI's route point plane, else level

typedef struct {
	TopoCoord tc;
	float lastZ;
	int misses;
	const DrivingLocation* loc;
} Probe;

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
			const float side = dx * pt->fwd[1] - dy * pt->fwd[0];
			out->z = pt->pos[2] + along * pt->fwdSlope + side * pt->sideSlope;
		}
		out->terrain = 1;
	}
	out->hit = true;
	return true;
}

// ---- the cars

#define MAXCARS CW_MAX_CARS

typedef struct {
	CarSim sim;
	Probe pr;
	AiCar ai;
	CollCarBody body;
	float progress, lastDist;
	int resets, nan;
} Racer;

static Racer s_r[MAXCARS];
static CollWorld s_w;
static float s_rest;
static int s_fail, s_nanTotal;

static void expect(bool ok, const char* what) {
	printf("  %s: %s\n", ok ? "PASS" : "FAIL", what);
	if (!ok)
		s_fail++;
}

static bool finite_state(const CarSim* c) {
	const float* v[5] = {c->pos, &c->R[0][0], c->P, c->L, c->w};
	const int n[5] = {3, 9, 3, 3, 3};
	for (int k = 0; k < 5; k++)
		for (int i = 0; i < n[k]; i++)
			if (!isfinite(v[k][i]))
				return false;
	return true;
}

static u16 angle_of(float x, float y) {
	return (u16)(int)lrint(atan2((double)y, (double)x) * 32768.0 / M_PI);
}

// The world points of car i's hull.
static int hull_points(int i, float (*out)[3], int room) {
	const CollPolytope* h = s_r[i].body.prim;
	const CarSim* c = &s_r[i].sim;
	const int n = h->numVerts < room ? h->numVerts : room;
	for (int v = 0; v < n; v++) {
		float l[3];
		coll_point(h, v, l);
		for (int k = 0; k < 3; k++)
			out[v][k] = l[0] * c->R[0][k] + l[1] * c->R[1][k] + l[2] * c->R[2][k] + c->pos[k];
	}
	return n;
}

static float gap_along(const float (*a)[3], int na, const float (*b)[3], int nb, const float u[3]) {
	float amax = -1e30f, bmin = 1e30f;
	for (int v = 0; v < na; v++)
		if (dot3(a[v], u) > amax)
			amax = dot3(a[v], u);
	for (int v = 0; v < nb; v++)
		if (dot3(b[v], u) < bmin)
			bmin = dot3(b[v], u);
	return bmin - amax;
}

// Independent of the GJK: the largest gap min_B(b.u) - max_A(a.u) over unit directions u (500
// sphere samples and the CG line, the best few refined by hill climbing). Positive: the hulls are
// that far apart; negative: they overlap, by about -that (the penetration depth).
static float hull_gap(int i, int j) {
	static float a[96][3], b[96][3];
	static float dirs[501][3];
	static int nd;
	if (!nd)
		for (; nd < 500; nd++) {
			const float z = 1.0f - (2.0f * nd + 1.0f) / 500.0f, r = sqrtf(1.0f - z * z), ph = 2.3999632f * nd;
			dirs[nd][0] = r * cosf(ph);
			dirs[nd][1] = r * sinf(ph);
			dirs[nd][2] = z;
		}
	const int na = hull_points(i, a, 96), nb = hull_points(j, b, 96);
	int nDirs = 500;
	{
		float u[3];
		for (int k = 0; k < 3; k++)
			u[k] = s_r[j].sim.pos[k] - s_r[i].sim.pos[k];
		const float l = len3(u);
		if (l > 1e-6f) {
			for (int k = 0; k < 3; k++)
				dirs[500][k] = u[k] / l;
			nDirs = 501;
		}
	}
	enum { KEEP = 4 };
	int top[KEEP];
	float topG[KEEP];
	for (int t = 0; t < KEEP; t++) {
		top[t] = -1;
		topG[t] = -1e30f;
	}
	for (int d = 0; d < nDirs; d++) {
		const float g = gap_along(a, na, b, nb, dirs[d]);
		for (int t = 0; t < KEEP; t++)
			if (g > topG[t]) {
				for (int s = KEEP - 1; s > t; s--) {
					top[s] = top[s - 1];
					topG[s] = topG[s - 1];
				}
				top[t] = d;
				topG[t] = g;
				break;
			}
	}
	float best = topG[0];
	for (int t = 0; t < KEEP && top[t] >= 0; t++) {
		float u[3], g = topG[t], step = 0.1f;
		memcpy(u, dirs[top[t]], sizeof u);
		while (step > 1e-4f) {
			// two axes across u
			float e1[3], e2[3];
			const float* ref = fabsf(u[0]) < 0.9f ? (const float[3]){1, 0, 0} : (const float[3]){0, 1, 0};
			e1[0] = u[1] * ref[2] - u[2] * ref[1];
			e1[1] = u[2] * ref[0] - u[0] * ref[2];
			e1[2] = u[0] * ref[1] - u[1] * ref[0];
			const float l1 = len3(e1);
			for (int k = 0; k < 3; k++)
				e1[k] /= l1;
			e2[0] = u[1] * e1[2] - u[2] * e1[1];
			e2[1] = u[2] * e1[0] - u[0] * e1[2];
			e2[2] = u[0] * e1[1] - u[1] * e1[0];
			bool moved = false;
			static const float k_moves[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
			for (int m = 0; m < 8; m++) {
				const float ca = k_moves[m][0], cb = k_moves[m][1];
				float q[3];
				for (int k = 0; k < 3; k++)
					q[k] = u[k] + step * (ca * e1[k] + cb * e2[k]);
				const float lq = len3(q);
				for (int k = 0; k < 3; k++)
					q[k] /= lq;
				const float gq = gap_along(a, na, b, nb, q);
				if (gq > g) {
					g = gq;
					memcpy(u, q, sizeof u);
					moved = true;
					break;
				}
			}
			if (!moved)
				step *= 0.5f;
		}
		if (g > best)
			best = g;
	}
	return best;
}

// The grid: slot 0's marker, its heading and left vector, the road height there.
static float s_g0[3], s_fwd[3], s_left[3];

static float road_z(const float p[2]) {
	TopoCoord tc;
	topo_coord_init(&tc);
	const float q[3] = {p[0], p[1], s_g0[2] + 2.0f};
	bool hit = false;
	const float z = topo_get_elevation(&tc, q, NULL, NULL, &hit);
	return hit ? z : s_g0[2];
}

// Car i `along` metres ahead of slot 0 and `left` to its left, heading `dir` x the grid's
// heading (+1 / -1), at `speed`.
static void place(int i, float along, float left, float dir, float speed) {
	Racer* r = &s_r[i];
	float p[3];
	for (int k = 0; k < 2; k++)
		p[k] = s_g0[k] + s_fwd[k] * along + s_left[k] * left;
	p[2] = road_z(p) + s_rest;
	topo_coord_init(&r->pr.tc);
	r->pr.lastZ = p[2] - s_rest;
	r->pr.loc = NULL;
	carsim_reset(&r->sim, p, angle_of(s_fwd[0] * dir, s_fwd[1] * dir), speed, probe, &r->pr);
	carsim_set_race_state(&r->sim, 4);
	carsim_set_hold(&r->sim, false);
	carsim_set_blinking(&r->sim, false);
	r->sim.resetRequest = false;
	r->nan = 0;
}

typedef struct {
	int frames, carHits, trackHits, contacts, crowbarFails, firstHit;
	float minGap, maxJ, maxSpeed, maxW;
	float vBefore[MAXCARS][3], vHit[MAXCARS][3], vAfter[MAXCARS][3];
	float firstNormal[3], firstT;
} Run;

// n cars with fixed inputs for `secs`. vBefore: the frame before the first car-vs-car hit; vHit:
// the end of the hit's frame; vAfter: 0.25 s later.
static Run run(int n, const CarSimInput in[], float secs, bool verbose) {
	Run R;
	memset(&R, 0, sizeof R);
	R.minGap = 1e30f;
	R.firstHit = -1;
	coll_world_reset(&s_w);
	for (int i = 0; i < n; i++)
		memcpy(R.vBefore[i], s_r[i].sim.v, sizeof R.vBefore[i]);
	const float dt = 1.0f / 60.0f;
	const int frames = (int)(secs * 60.0f + 0.5f);
	for (int f = 0; f < frames; f++) {
		CwCarStep st[CW_MAX_CARS];
		memset(st, 0, sizeof st);
		for (int i = 0; i < n; i++) {
			st[i].sim = &s_r[i].sim;
			st[i].in = &in[i];
			st[i].probe = probe;
			st[i].user = &s_r[i].pr;
		}
		coll_world_multi_step(&s_w, st, dt);
		const CwStats* s = &s_w.stats;
		R.carHits += s->carHits;
		R.trackHits += s->resolutions - s->carHits;
		R.contacts += s->contacts;
		R.crowbarFails += s->crowbarFails;
		if (s->maxJ > R.maxJ)
			R.maxJ = s->maxJ;
		if (s->carHits && R.firstHit < 0) {
			R.firstHit = f;
			R.firstT = s->lastT;
			memcpy(R.firstNormal, s->lastNormal, sizeof R.firstNormal);
			for (int i = 0; i < n; i++)
				memcpy(R.vHit[i], s_r[i].sim.v, sizeof R.vHit[i]);
		}
		if (R.firstHit < 0)
			for (int i = 0; i < n; i++)
				memcpy(R.vBefore[i], s_r[i].sim.v, sizeof R.vBefore[i]);
		if (R.firstHit >= 0 && f == R.firstHit + 15)
			for (int i = 0; i < n; i++)
				memcpy(R.vAfter[i], s_r[i].sim.v, sizeof R.vAfter[i]);
		for (int i = 0; i < n; i++) {
			if (!finite_state(&s_r[i].sim) && !s_r[i].nan++) {
				printf("    car %d: NaN at frame %d\n", i, f);
				s_nanTotal++;
			}
			const float sp = len3(s_r[i].sim.v), wl = len3(s_r[i].sim.w);
			if (sp > R.maxSpeed)
				R.maxSpeed = sp;
			if (wl > R.maxW)
				R.maxW = wl;
			for (int j = i + 1; j < n; j++) {
				const float g = hull_gap(i, j);
				if (g < R.minGap)
					R.minGap = g;
			}
		}
		if (verbose && (s->carHits || (f % 10) == 0)) {
			printf("    f %3d", f);
			for (int i = 0; i < n; i++)
			{
				float d[3];
				for (int k = 0; k < 3; k++)
					d[k] = s_r[i].sim.pos[k] - s_g0[k];
				printf("  car%d at (%+6.2f %+5.2f) nose (%+.2f %+.2f) v (%+6.2f %+6.2f)", i, dot3(d, s_fwd), dot3(d, s_left),
				       dot3(s_r[i].sim.R[0], s_fwd), dot3(s_r[i].sim.R[0], s_left), dot3(s_r[i].sim.v, s_fwd),
				       dot3(s_r[i].sim.v, s_left));
			}
			printf("  gap %+.3f  witn %d tests %d contacts %d res %d (car %d)", n > 1 ? hull_gap(0, 1) : 0.0f,
			       s->witnesses, s->tests, s->contacts, s->resolutions, s->carHits);
			if (s->carHits)
				printf("  |J| %.3f t %.4f n (%+.2f %+.2f %+.2f)", s->maxJ, s->lastT, s->lastNormal[0], s->lastNormal[1],
				       s->lastNormal[2]);
			printf("\n");
		}
		R.frames++;
	}
	if (R.firstHit < 0 || R.firstHit + 15 >= frames)
		for (int i = 0; i < n; i++)
			memcpy(R.vAfter[i], s_r[i].sim.v, sizeof R.vAfter[i]);
	return R;
}

static void print_run(const Run* R, int n) {
	printf("  car-vs-car resolutions %d (first at frame %d, backed up %.4f s, normal %+.3f %+.3f %+.3f), "
	       "car-vs-track %d, contacts %d, crowbar failures %d\n",
	       R->carHits, R->firstHit, R->firstT, R->firstNormal[0], R->firstNormal[1], R->firstNormal[2], R->trackHits,
	       R->contacts, R->crowbarFails);
	printf("  largest |J| %.3f t m/s, hulls' least gap %+.3f m, top speed %.2f m/s, top |w| %.2f rad/s\n", R->maxJ,
	       R->minGap, R->maxSpeed, R->maxW);
	for (int i = 0; i < n; i++)
		printf("    car %d: v (fwd left z) before the hit (%+6.2f %+6.2f %+5.2f), after its frame (%+6.2f %+6.2f "
		       "%+5.2f), 0.25 s later (%+6.2f %+6.2f %+5.2f)\n",
		       i, dot3(R->vBefore[i], s_fwd), dot3(R->vBefore[i], s_left), R->vBefore[i][2], dot3(R->vHit[i], s_fwd),
		       dot3(R->vHit[i], s_left), R->vHit[i][2], dot3(R->vAfter[i], s_fwd), dot3(R->vAfter[i], s_left),
		       R->vAfter[i][2]);
	for (int i = 0; i < n; i++) {
		const CwStats* t = &s_w.car[i].total;
		printf("    car %d totals: %d resolutions, %d against a car (last other %d), largest |J| %.3f\n", i,
		       t->resolutions, t->carHits, t->lastOther, t->maxJ);
	}
}

// ---- the AI race (as ai_test.c, every car in the one CollWorld)

static void reset_racer(Racer* r, int slot, int dir) {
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
	c->resetRequest = false;
	if (!pt)
		return;
	const float sign = dir ? -1.0f : 1.0f;
	float at[3];
	tr_point_get_forward_position3(pt, at, 0.0f, 0.0f);
	at[2] = pt->pos[2];
	r->pr.lastZ = pt->pos[2];
	carsim_reset(c, at, angle_of(pt->fwd[0] * sign, pt->fwd[1] * sign), 0.0f, probe, &r->pr);
	c->resetRequest = false;
	coll_world_reset_car(&s_w, slot);  // the teleport drops its witnesses
	ai_just_reset(&r->ai);
	r->lastDist = r->ai.coord.dist;
	r->resets++;
}

static void ai_race(int ncars, float seconds, const u8* diff, int cls) {
	static AiWorld aw;
	memset(&aw, 0, sizeof aw);
	aw.tick = 4000;
	aw.raceStartTick = 0;
	aw.direction = 0;
	aw.numRacers = ncars;
	aw.difficulty = diff;
	aw.seed = 0x1234567u;
	aw.racing = true;
	coll_world_reset(&s_w);
	for (int i = 0; i < ncars; i++) {
		Racer* r = &s_r[i];
		CarSim* c = &r->sim;
		topo_coord_init(&r->pr.tc);
		r->pr.loc = &r->ai.loc;
		r->pr.misses = 0;
		const Mark* mk = &s_marks[i];
		const float road = topo_get_elevation(&r->pr.tc, mk->pos, NULL, NULL, NULL);
		r->pr.lastZ = road;
		const float at[3] = {mk->pos[0], mk->pos[1], road + carsim_rest_height(c)};
		carsim_reset(c, at, (u16)mk->angle, 0.0f, probe, &r->pr);
		carsim_set_race_state(c, 2);
		carsim_set_hold(c, true);
		carsim_set_blinking(c, false);
		ai_init(&r->ai, &aw, c, cls, 5, i, 0.0f);
		r->ai.carNumber = i + 1;
		ai_set_start_line(&r->ai, true);
		r->progress = 0.0f;
		r->resets = r->nan = 0;
	}
	const float dt = 1.0f / 60.0f;
	const int countdown = 180, total = countdown + (int)(seconds * 60.0f);
	int carHits = 0, trackHits = 0, hitFrames = 0;
	float minGap = 1e30f, maxSpeed = 0.0f, maxJ = 0.0f, maxW = 0.0f;
	int deepFrames = 0;
	for (int f = 0; f < total; f++) {
		ai_world_tick(&aw, dt);
		if (f == countdown) {
			aw.canStart = true;
			aw.raceStartTick = aw.tick;
			for (int i = 0; i < ncars; i++) {
				ai_set_start_line(&s_r[i].ai, false);
				carsim_set_race_state(&s_r[i].sim, 4);
				carsim_set_hold(&s_r[i].sim, false);
				s_r[i].lastDist = s_r[i].ai.coord.dist;
			}
		}
		// Every car's controls first (AIDriver::Think + PsychoDriver::Drive), then one World step.
		CwCarStep st[CW_MAX_CARS];
		memset(st, 0, sizeof st);
		for (int i = 0; i < ncars; i++) {
			s_r[i].ai.closestPlayer = 999999.0f;
			ai_step(&s_r[i].ai, dt);
			st[i].sim = &s_r[i].sim;
			st[i].in = NULL;  // AI: no RealDriver::Drive
			st[i].probe = probe;
			st[i].user = &s_r[i].pr;
		}
		coll_world_multi_step(&s_w, st, dt);
		const CwStats* s = &s_w.stats;
		carHits += s->carHits;
		trackHits += s->resolutions - s->carHits;
		hitFrames += s->carHits > 0;
		if (s->maxJ > maxJ)
			maxJ = s->maxJ;
		for (int i = 0; i < ncars; i++) {
			Racer* r = &s_r[i];
			CarSim* c = &r->sim;
			if (!finite_state(c)) {
				if (!r->nan++) {
					printf("  car %d: NaN at %.2f s\n", i, (f - countdown) * dt);
					s_nanTotal++;
				}
				continue;
			}
			const float sp = len3(c->v), wl = len3(c->w);
			if (sp > maxSpeed)
				maxSpeed = sp;
			if (wl > maxW)
				maxW = wl;
			for (int j = i + 1; j < ncars; j++) {
				const float dx = s_r[j].sim.pos[0] - c->pos[0], dy = s_r[j].sim.pos[1] - c->pos[1];
				if (dx * dx + dy * dy > 49.0f)
					continue;
				const float g = hull_gap(i, j);
				if (g < minGap)
					minGap = g;
				if (g < -0.05f)
					deepFrames++;
			}
			if (c->resetRequest)
				reset_racer(r, i, 0);
			if (f < countdown)
				continue;
			const float d = tp_compare_distances(r->ai.coord.dist, r->lastDist);
			r->lastDist = r->ai.coord.dist;
			if (fabsf(d) < 50.0f)
				r->progress += d;
		}
		if (f >= countdown && (f - countdown) % 600 == 0) {
			printf("  t %5.1f s:", (f - countdown) * dt);
			for (int i = 0; i < ncars; i++)
				printf("  car %d %6.1f m %5.1f mph", i, s_r[i].progress, s_r[i].sim.speed * 2.237f);
			printf("   car-vs-car so far %d\n", carHits);
		}
	}
	printf("  after %.0f s: car-vs-car resolutions %d (in %d frames), car-vs-track %d, largest |J| %.3f, top speed "
	       "%.1f m/s, top |w| %.2f rad/s\n",
	       seconds, carHits, hitFrames, trackHits, maxJ, maxSpeed, maxW);
	printf("  hulls' least gap (pairs within 7 m) %+.3f m; pair-frames overlapping over 5 cm: %d\n", minGap, deepFrames);
	int nan = 0;
	float worst = 1e30f;
	for (int i = 0; i < ncars; i++) {
		const CwStats* t = &s_w.car[i].total;
		printf("    car %d: %8.1f m, resets %d, NaN %d; collisions: %d resolutions, %d against a car, largest |J| %.3f\n",
		       i, s_r[i].progress, s_r[i].resets, s_r[i].nan, t->resolutions, t->carHits, t->maxJ);
		nan += s_r[i].nan;
		if (s_r[i].progress < worst)
			worst = s_r[i].progress;
	}
	const float length = tp_manager()->length;
	expect(nan == 0, "AI race: no NaN / inf");
	expect(maxSpeed < 90.0f && maxW < 30.0f, "AI race: no explosion (speed < 90 m/s, |w| < 30 rad/s)");
	expect(minGap > -0.05f, "AI race: the hulls never more than 5 cm into each other after a frame");
	expect(worst > length * 0.25f, "AI race: every car got at least a quarter lap round");
}

int main(int argc, char** argv) {
	const char* pc = argc > 1 ? argv[1] : "PC Files";
	const int race = argc > 2 ? atoi(argv[2]) : 1001;
	const char* want = argc > 3 ? argv[3] : "GOLF";
	const float seconds = argc > 4 ? (float)atof(argv[4]) : 60.0f;
	int ncars = argc > 5 ? atoi(argv[5]) : 4;
	char p[512];

	u32 gbLen = 0;
	snprintf(p, sizeof p, "%s/Global/GlobalB.lzc", pc);
	u8* gb = load_lzc(p, &gbLen);
	if (!gb || !cp_init(gb, gbLen)) {
		fprintf(stderr, "GLOBALB or its car parts missing\n");
		return 1;
	}
	u32 dsz = 0;
	const u8* diff = NULL;
	{  // TheDifficultyInfo, chunk 0x34B00
		u32 a = 0;
		while (a + 8 <= gbLen) {
			const u32 id = rd32(gb + a), sz = rd32(gb + a + 4);
			if (id == 0x34B00u) {
				diff = gb + a + 8;
				dsz = sz;
				break;
			}
			a += 8 + sz;
		}
		if (diff && dsz < 0x824)
			diff = NULL;
	}
	const u8* cti = NULL;
	int type = -1;
	for (int t = 0; t < 128 && !cti; t++) {
		const u8* r = cp_car_type_info_at(gb, gbLen, t);
		if (!r || !r[0x40] || rd32(r + 0xc54) != 0 || strcmp((const char*)r, want) != 0)
			continue;
		cti = r;
		type = t;
	}
	static u8 cfg[CP_CONFIG_SIZE];
	if (!cti || !ri_set_defaults(gb, gbLen, cfg, type, 0)) {
		fprintf(stderr, "no car %s\n", want);
		return 1;
	}
	u8 spec[RI_SPEC_SIZE], cpi[0x2b0];
	memcpy(spec, cfg + 0x2e0, RI_SPEC_SIZE);
	s8 cls = 0;
	ri_build_cpi(cti, spec, cpi, &cls);

	u32 geoLen = 0;
	snprintf(p, sizeof p, "%s/Cars/%s/GEOMETRY.BIN", pc, want);
	u8* geo = load_file(p, &geoLen);
	if (!geo || coll_load(geo, geoLen) <= 0) {
		fprintf(stderr, "%s GEOMETRY.BIN missing\n", want);
		return 1;
	}
	u32 tbLen = 0, trLen = 0;
	snprintf(p, sizeof p, "%s/Tracks/TRACKB%d.lzc", pc, race);
	u8* tb = load_lzc(p, &tbLen);
	u8* tr = load_lzc(p, &trLen);
	if (!tb || !tr || !topo_load(tb, tbLen) || !tp_load(tr, trLen)) {
		fprintf(stderr, "TRACKB%d, its topology or track paths missing\n", race);
		return 1;
	}
	tp_set_reverse_track_direction(0);
	if (!tr_load(tr, trLen)) {
		fprintf(stderr, "no track routes\n");
		return 1;
	}
	tr_set_race_parameters(0, 0);
	if (!tr_init_track_routes()) {
		fprintf(stderr, "InitTrackRoutes failed\n");
		return 1;
	}
	find_marks(tr, 0, trLen, bstring_hash("ForwardStartingPosition"));
	for (int i = 0; i < s_nmarks; i++)
		for (int j = i + 1; j < s_nmarks; j++)
			if (s_marks[j].slot < s_marks[i].slot) {
				const Mark t = s_marks[i];
				s_marks[i] = s_marks[j];
				s_marks[j] = t;
			}
	if (s_nmarks == 0) {
		fprintf(stderr, "no grid markers\n");
		return 1;
	}
	if (ncars > s_nmarks)
		ncars = s_nmarks;
	if (ncars > MAXCARS)
		ncars = MAXCARS;
	if (ncars < 2)
		ncars = 2;

	// The cars: one CarSim and one CarCollisionBody each (the second and later clone the hull the
	// first moved to its CG, as CarCollisionBody::__ct does), all in the one world.
	const u32 dflt = coll_default_cv_hash(cti), cv = coll_cv_hash(cti, NULL, NULL);
	coll_world_init(&s_w, NULL);
	for (int i = 0; i < MAXCARS; i++) {
		carsim_init(&s_r[i].sim, cpi, cti);
		carsim_set_car_class(&s_r[i].sim, cls);
		if (!coll_car_body_init(&s_r[i].body, cv, dflt, s_r[i].sim.info.cg, i ? COLL_DRIVER_AI : COLL_DRIVER_HUMAN) ||
		    !s_r[i].body.prim) {
			fprintf(stderr, "no collision body\n");
			return 1;
		}
		coll_world_set_car(&s_w, i, &s_r[i].body);
	}
	s_rest = carsim_rest_height(&s_r[0].sim);
	const Mark* m0 = &s_marks[0];
	const float ang = (float)m0->angle * 6.2831853f / 65536.0f;
	s_fwd[0] = cosf(ang);
	s_fwd[1] = sinf(ang);
	s_left[0] = -s_fwd[1];
	s_left[1] = s_fwd[0];
	memcpy(s_g0, m0->pos, sizeof s_g0);
	s_g0[2] = road_z(m0->pos);
	printf("car %s: mass %.3f t (ApplyImpulse scale %.4f), hull %d vertices, radiusXY %.3f, box y %.3f..%.3f, x "
	       "%.3f..%.3f; %d hull copies\n",
	       want, s_r[0].sim.info.mass, s_r[0].sim.info.mass > 1.85f ? 1.0f : 0.540541f * s_r[0].sim.info.mass,
	       s_r[0].body.prim->numVerts, s_r[0].body.radiusXY, s_r[0].body.bbMin[1], s_r[0].body.bbMax[1],
	       s_r[0].body.bbMin[0], s_r[0].body.bbMax[0], MAXCARS);
	printf("race %d: grid slot 0 at (%.1f, %.1f, %.2f), heading (%+.3f %+.3f); %d grid markers; CollWorld %u bytes\n",
	       race, s_g0[0], s_g0[1], s_g0[2], s_fwd[0], s_fwd[1], s_nmarks, (unsigned)sizeof(CollWorld));

	CarSimInput in[MAXCARS];
	const float halfW = s_r[0].body.bbMax[1];

	// 1. Side swipe.
	printf("\n1. side swipe: side by side 2.6 m apart at 20 m/s, steering into each other, half throttle, 2 s\n");
	memset(in, 0, sizeof in);
	place(0, 10.0f, 1.3f, 1.0f, 20.0f);
	place(1, 10.0f, -1.3f, 1.0f, 20.0f);
	in[0].throttle = in[1].throttle = 0.5f;
	in[0].steer = -0.35f;  // right, towards car 1
	in[1].steer = 0.35f;   // left, towards car 0
	Run a = run(2, in, 2.0f, true);
	print_run(&a, 2);
	expect(a.carHits > 0, "side swipe: the cars touch");
	expect(a.minGap > -0.01f, "side swipe: the hulls never more than 1 cm into each other after a frame");
	const float latA0 = dot3(a.vAfter[0], s_left) - dot3(a.vBefore[0], s_left);
	const float latA1 = dot3(a.vAfter[1], s_left) - dot3(a.vBefore[1], s_left);
	printf("  lateral velocity change from the hit: car 0 %+.2f m/s (left), car 1 %+.2f m/s\n", latA0, latA1);
	expect(latA0 > latA1, "side swipe: the impulse pushes car 0 (on the left) left of car 1");

	// 2. Rear-end.
	printf("\n2. rear-end: car 0 at 25 m/s into car 1 rolling at 5 m/s 12 m ahead, no throttle, 2 s\n");
	memset(in, 0, sizeof in);
	place(0, 0.0f, 0.0f, 1.0f, 25.0f);
	place(1, 12.0f, 0.0f, 1.0f, 5.0f);
	Run b = run(2, in, 2.0f, true);
	print_run(&b, 2);
	const float pB = dot3(b.vBefore[0], s_fwd) + dot3(b.vBefore[1], s_fwd);
	const float pA = dot3(b.vHit[0], s_fwd) + dot3(b.vHit[1], s_fwd);
	const float relB = dot3(b.vBefore[1], s_fwd) - dot3(b.vBefore[0], s_fwd);
	const float relA = dot3(b.vHit[1], s_fwd) - dot3(b.vHit[0], s_fwd);
	// GetMassInverse caps 1/m at 0.540541 and ApplyImpulse scales J by m * 0.540541 to match, so two
	// equal cars lighter than 1.85 t trade velocity as two 1.85 t bodies: momentum kept, e = 0.1.
	printf("  over the hit's frame: forward momentum / mass %.2f -> %.2f m/s; relative speed %+.2f -> %+.2f m/s "
	       "(a central e = 0.1 bounce: %+.2f)\n",
	       pB, pA, relB, relA, -0.1f * relB);
	expect(b.carHits > 0, "rear-end: contact");
	expect(dot3(b.vHit[1], s_fwd) > dot3(b.vBefore[1], s_fwd) + 5.0f &&
	           dot3(b.vHit[0], s_fwd) < dot3(b.vBefore[0], s_fwd) - 5.0f,
	       "rear-end: the front car is shoved forward, the rear car slowed");
	expect(fabsf(pA - pB) < 0.05f * fabsf(pB), "rear-end: equal cars keep the momentum over the hit (within 5%)");
	expect(relA > 0.0f && relA < -0.3f * relB, "rear-end: separating after the hit, slowly (e = 0.1)");
	expect(b.minGap > -0.01f, "rear-end: the hulls never more than 1 cm into each other after a frame");

	// 3. Head-on.
	printf("\n3. head-on: two cars at 15 m/s towards each other, 0.3 m off centre, no throttle, 2 s\n");
	memset(in, 0, sizeof in);
	place(0, 0.0f, 0.15f, 1.0f, 15.0f);
	place(1, 20.0f, -0.15f, -1.0f, 15.0f);
	Run c = run(2, in, 2.0f, true);
	print_run(&c, 2);
	// Afterwards the two yawed cars roll on slowly and pass side by side (the hull gap says whether
	// they ever went through each other), so the check is on the hit's frame.
	const float relC = dot3(c.vHit[1], s_fwd) - dot3(c.vHit[0], s_fwd);
	printf("  over the hit's frame: relative speed along the grid %+.2f -> %+.2f m/s\n",
	       dot3(c.vBefore[1], s_fwd) - dot3(c.vBefore[0], s_fwd), relC);
	expect(c.carHits > 0, "head-on: contact");
	expect(relC > 0.0f && relC < 5.0f && fabsf(dot3(c.vHit[0], s_fwd)) < 3.0f,
	       "head-on: both stopped by the hit, separating slowly");
	expect(c.minGap > -0.01f, "head-on: the hulls never more than 1 cm into each other after a frame");

	// 4. Blinking.
	printf("\n4. rear-end with the front car blinking (Car::IsBlinking): it is passed through\n");
	memset(in, 0, sizeof in);
	place(0, 0.0f, 0.0f, 1.0f, 25.0f);
	place(1, 12.0f, 0.0f, 1.0f, 5.0f);
	carsim_set_blinking(&s_r[1].sim, true);
	s_w.car[0].lastBlinkPass = s_w.car[1].lastBlinkPass = -1.0f;
	Run d = run(2, in, 2.0f, false);
	print_run(&d, 2);
	expect(d.carHits == 0 && d.minGap < -0.5f, "blinking: no car-vs-car contact, the hulls overlap");
	expect(s_w.car[0].lastBlinkPass >= 0.0f && s_w.car[1].lastBlinkPass >= 0.0f,
	       "blinking: both cars got the +0x130 stamp");
	carsim_set_blinking(&s_r[1].sim, false);

	// 5. A far car changes nothing.
	printf("\n5. car 0 driving with car 1 parked 200 m off vs car 0 alone (coll_car_world_step), 3 s\n");
	{
		static CollWorld solo;
		static CarSim ref;
		coll_world_init(&solo, &s_r[0].body);
		memset(in, 0, sizeof in);
		place(1, 200.0f, 0.0f, 1.0f, 0.0f);
		place(0, 0.0f, 0.0f, 1.0f, 15.0f);
		ref = s_r[0].sim;
		Probe refPr = s_r[0].pr;
		in[0].throttle = 0.6f;
		in[0].steer = 0.1f;
		coll_world_reset(&s_w);
		int diverged = -1;
		for (int f = 0; f < 180; f++) {
			CwCarStep st[CW_MAX_CARS];
			memset(st, 0, sizeof st);
			for (int i = 0; i < 2; i++) {
				st[i].sim = &s_r[i].sim;
				st[i].in = &in[i];
				st[i].probe = probe;
				st[i].user = &s_r[i].pr;
			}
			coll_world_multi_step(&s_w, st, 1.0f / 60.0f);
			coll_car_world_step(&solo, &ref, &in[0], probe, &refPr, 1.0f / 60.0f);
			if (diverged < 0 && (memcmp(ref.pos, s_r[0].sim.pos, sizeof ref.pos) || memcmp(ref.R, s_r[0].sim.R, sizeof ref.R) ||
			                     memcmp(ref.P, s_r[0].sim.P, sizeof ref.P) || memcmp(ref.L, s_r[0].sim.L, sizeof ref.L)))
				diverged = f;
		}
		printf("  car 0 vs the solo run: %s (car 0 %d / solo %d track resolutions)\n",
		       diverged < 0 ? "bit-identical every frame" : "diverged", s_w.car[0].total.resolutions,
		       solo.total.resolutions);
		expect(diverged < 0, "a car out of reach changes nothing");
	}

	// 6. The AI race.
	printf("\n6. AI race: %d AI cars from the grid, one CollWorld, %.0f s after a 3 s countdown\n", ncars, seconds);
	(void)halfW;
	ai_race(ncars, seconds, diff, cls);

	expect(s_nanTotal == 0, "no NaN / inf in any run");
	printf("\n%s (%d failures)\n", s_fail ? "FAILED" : "ALL PASSED", s_fail);
	return s_fail ? 1 : 0;
}
