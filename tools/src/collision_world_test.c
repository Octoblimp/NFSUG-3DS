/* NFSUG-3DS host test for `3DS Files/source/collworld.c`: the stock GOLF (GLOBALB, ri_build_cpi)
 * with its GEOMETRY.BIN hull on race 1003's TRACKB topology, driven through
 * coll_car_world_step. It finds straight walls in the topology (|n.z| < 0.1 polygons with level
 * road in front), then:
 *   1. drives the GOLF head-on into one at 50 mph (22.35 m/s) -- it must stop or bounce, never
 *      put its CG (or its hull) through the wall's plane; the same run through carsim_update
 *      alone is shown passing through, as the contrast;
 *   2. hits a wall at 20 degrees -- it must slide along, keeping most of its speed along the wall;
 *   3. leaves the car at rest on the road (and then drives it straight away from the wall) -- no
 *      contacts at all, and the state bit-identical to carsim_update's;
 *   4. at the 3DS's race frame (1/12 s) at 120 mph, head-on and at 30 degrees, in racescene.c
 *      cars_step's coll_world_substeps steps -- never through;
 *   5. (race 1003) the construction site's walls at 6..89 degrees, 95 / 120 mph, 0.1 s frames: one
 *      step a frame grazes through polygon 4 into the pocket behind it (the v0.6.0 tester's stuck
 *      car), the substeps never go through or crowbar-fail;
 * checking the state for NaNs throughout, and that the hull's vertex +0xc indices are their own
 * positions (GJKPolytope::GetSPImpl returns them).
 *
 * build (msys2 gcc, from the repo root):
 *   gcc -O2 -Wall -ffp-contract=off -Itools/src/host -I"3DS Files/source" \
 *     tools/src/collision_world_test.c "3DS Files/source/collworld.c" "3DS Files/source/collision.c" \
 *     "3DS Files/source/carsim.c" "3DS Files/source/topology.c" "3DS Files/source/rideinfo.c" \
 *     "3DS Files/source/carparts.c" "3DS Files/source/jdlz.c" "3DS Files/source/brandom.c" -lm -o collision_world_test
 * run:
 *   collision_world_test ["PC Files" [CAR [TRACKB number]]]     (defaults GOLF, 1003)
 */
#include "carparts.h"
#include "carsim.h"
#include "collision.h"
#include "collworld.h"
#include "jdlz.h"
#include "rideinfo.h"
#include "topology.h"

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

static s32 rd32(const u8* p) {
	s32 v;
	memcpy(&v, p, 4);
	return v;
}

static float dot3(const float a[3], const float b[3]) {
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

// ---- the probe (carsim_test's): GetElevation, a level plane where TRACKB has no road

static TopoCoord s_probeCoord;
static float s_lastZ;
static int s_misses;

static bool probe(void* user, const float p[3], CarSimGround* out) {
	TopoCoord* tc = (TopoCoord*)user;
	bool hit = false;
	out->z = topo_get_elevation(tc, p, &out->terrain, out->n, &hit);
	if (hit) {
		s_lastZ = out->z;
	} else {
		s_misses++;
		out->z = s_lastZ;
		out->n[0] = out->n[1] = 0.0f;
		out->n[2] = 1.0f;
		out->terrain = 1;
	}
	out->hit = true;
	return true;
}

// ---- checks

static int s_nan;

static bool finite3(const float* v, int n) {
	for (int i = 0; i < n; i++)
		if (!isfinite(v[i]))
			return false;
	return true;
}

static void check_nan(const CarSim* c, const char* where) {
	bool ok = finite3(c->pos, 3) && finite3(&c->R[0][0], 9) && finite3(c->P, 3) && finite3(c->L, 3) &&
	          finite3(c->v, 3) && finite3(c->w, 3) && isfinite(c->engW);
	for (int i = 0; i < 4; i++)
		ok = ok && isfinite(c->wheel[i].w) && isfinite(c->susp[i].x);
	if (!ok && s_nan++ < 5)
		printf("  NaN / inf in the state %s\n", where);
}

// ---- the car and the walls

static CarSim s_car, s_ref;
static CollCarBody s_body;
static CollWorld s_coll;
static float s_rest;

typedef struct {
	TrackPolygon t;
	float s;          // the side the road is on: s * n points at the car
	float base[3];    // the base's middle (z: the road there)
	float tan[3];     // horizontal, along the wall
	float len, top;   // the base's length, the wall's height over the road
} Wall;

// The signed distance of p from the wall's plane, positive on the road's side.
static float wall_side(const Wall* wl, const float p[3]) {
	return wl->s * (dot3(p, wl->t.n) - wl->t.d);
}

// The hull's deepest vertex on the far side of the wall's plane (negative: through it).
static float hull_side(const Wall* wl, const CarSim* c) {
	const CollPolytope* h = s_body.prim;
	float m = 1e30f;
	for (int i = 0; i < h->numVerts; i++) {
		float l[3], wp[3];
		coll_point(h, i, l);
		for (int k = 0; k < 3; k++)
			wp[k] = l[0] * c->R[0][k] + l[1] * c->R[1][k] + l[2] * c->R[2][k] + c->pos[k];
		const float s = wall_side(wl, wp);
		if (s < m)
			m = s;
	}
	return m;
}

// Level road over `d0`..`d1` metres out from the wall, at the wall's base height.
static bool road_in_front(const TrackPolygon* t, const float m[3], float s, float d0, float d1, float* z) {
	TopoCoord tc;
	topo_coord_init(&tc);
	float zs = 0.0f;
	int n = 0;
	for (float d = d0; d <= d1 + 1e-3f; d += 1.0f) {
		const float q[3] = {m[0] + t->n[0] * s * d, m[1] + t->n[1] * s * d, m[2] + 1.0f};
		float nrm[3];
		bool hit = false;
		const float e = topo_get_elevation(&tc, q, NULL, nrm, &hit);
		if (!hit || nrm[2] < 0.95f || fabsf(e - m[2]) > 0.5f)
			return false;
		zs += e;
		n++;
	}
	*z = zs / (float)n;
	return true;
}

// No other upright polygon (a wall, a kerb face) in the strip the test drives through: `out`
// metres out from the wall (from 0.3 m: its own plane's neighbours are fine) over its length plus
// `side` each way, up to 2 m over the road.
static bool corridor_clear(const TrackPolygon* t, const float m[3], const float tan[3], float s, float len,
                           float side, float out) {
	const int np = topo_poly_count();
	const float on[2] = {t->n[0] * s, t->n[1] * s};
	for (int r = 0; r < np; r++) {
		TrackPolygon q;
		if (r == t->rec || !topo_poly(r, &q) || fabsf(q.n[2]) >= 0.7f)
			continue;
		// In the strip's frame (a along the wall, o out from it, z up): the polygon's box meets the
		// strip's, and its plane passes between the strip's corners.
		const float lo[3] = {-(len * 0.5f + side), 0.3f, -0.5f}, hi[3] = {len * 0.5f + side, out, 2.0f};
		float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
		for (int k = 0; k < q.nverts; k++) {
			const float d[2] = {q.v[k][0] - m[0], q.v[k][1] - m[1]};
			const float f[3] = {d[0] * tan[0] + d[1] * tan[1], d[0] * on[0] + d[1] * on[1], q.v[k][2] - m[2]};
			for (int i = 0; i < 3; i++) {
				mn[i] = f[i] < mn[i] ? f[i] : mn[i];
				mx[i] = f[i] > mx[i] ? f[i] : mx[i];
			}
		}
		bool apart = false;
		for (int i = 0; i < 3; i++)
			apart = apart || mx[i] < lo[i] || mn[i] > hi[i];
		if (apart)
			continue;
		int pos = 0, neg = 0;
		for (int k = 0; k < 8; k++) {
			const float fa = (k & 1) ? hi[0] : lo[0], fo = (k & 2) ? hi[1] : lo[1], fz = (k & 4) ? hi[2] : lo[2];
			const float wp[3] = {m[0] + fa * tan[0] + fo * on[0], m[1] + fa * tan[1] + fo * on[1], m[2] + fz};
			const float e = dot3(wp, q.n) - q.d;
			pos += e > 0.0f;
			neg += e < 0.0f;
		}
		if (pos && neg)
			return false;
	}
	return true;
}

static int find_walls_at(Wall* out, int room, const float* near, float reach);
static int find_walls(Wall* out, int room) {
	return find_walls_at(out, room, NULL, 0.0f);
}

// near != NULL: walls whose base middle is within `reach` (2D) of near, >= 2 m long and >= 0.5 m
// tall with level road 1-4 m in front (a barrier, not a building), no corridor check.
static int find_walls_at(Wall* out, int room, const float* near, float reach) {
	int n = 0;
	const int np = topo_poly_count();
	for (int r = 0; r < np && n < room; r++) {
		TrackPolygon t;
		if (!topo_poly(r, &t) || fabsf(t.n[2]) >= 0.1f)
			continue;
		const int nv = t.nverts;
		float zmin = 1e30f, zmax = -1e30f;
		for (int k = 0; k < nv; k++) {
			if (t.v[k][2] < zmin)
				zmin = t.v[k][2];
			if (t.v[k][2] > zmax)
				zmax = t.v[k][2];
		}
		// The base: the vertices within 0.3 m of the lowest.
		float b0[3] = {0, 0, 0}, b1[3] = {0, 0, 0};
		int nb = 0;
		for (int k = 0; k < nv; k++)
			if (t.v[k][2] < zmin + 0.3f) {
				if (nb == 0)
					memcpy(b0, t.v[k], sizeof b0);
				else
					memcpy(b1, t.v[k], sizeof b1);
				nb++;
			}
		if (nb < 2)
			continue;
		const float len = hypotf(b1[0] - b0[0], b1[1] - b0[1]);
		if (len < (near ? 2.0f : 5.0f))
			continue;
		const float m[3] = {(b0[0] + b1[0]) * 0.5f, (b0[1] + b1[1]) * 0.5f, zmin};
		if (near && hypotf(m[0] - near[0], m[1] - near[1]) > reach)
			continue;
		for (int si = 0; si < 2; si++) {
			const float s = si ? -1.0f : 1.0f;
			float z, mr[3] = {m[0], m[1], m[2]};
			if (near) {  // a wall that goes on below the road: the road's height 2 m out
				TopoCoord tc;
				topo_coord_init(&tc);
				const float q[3] = {m[0] + t.n[0] * s * 2.0f, m[1] + t.n[1] * s * 2.0f, zmax};
				bool hit = false;
				const float e = topo_get_elevation(&tc, q, NULL, NULL, &hit);
				if (!hit || e < zmin || e > zmax)
					continue;
				mr[2] = e;
			}
			if (!road_in_front(&t, mr, s, 1.0f, near ? 4.0f : 14.0f, &z))
				continue;
			if (zmax - z < (near ? 0.5f : 1.5f))
				continue;
			const float tn[3] = {(b1[0] - b0[0]) / len, (b1[1] - b0[1]) / len, 0.0f};
			const float mz[3] = {m[0], m[1], z};
			if (!near && !corridor_clear(&t, mz, tn, s, len, 3.0f, 14.0f))
				continue;
			Wall* wl = &out[n++];
			wl->t = t;
			wl->s = s;
			wl->base[0] = m[0];
			wl->base[1] = m[1];
			wl->base[2] = z;
			wl->tan[0] = (b1[0] - b0[0]) / len;
			wl->tan[1] = (b1[1] - b0[1]) / len;
			wl->tan[2] = 0.0f;
			wl->len = len;
			wl->top = zmax - z;
			break;
		}
	}
	return n;
}

static u16 angle_of(const float d[3]) {
	float a = atan2f(d[1], d[0]);
	if (a < 0.0f)
		a += 6.2831853f;
	return (u16)(int)(a * 65536.0f / 6.2831853f + 0.5f);
}

// The car at `p` (road height + rest height), facing `dir`, moving at `speed`.
static void start_car(CarSim* c, const float p[3], const float dir[3], float speed) {
	const float q[3] = {p[0], p[1], p[2] + s_rest};
	topo_coord_init(&s_probeCoord);
	carsim_reset(c, q, angle_of(dir), speed, probe, &s_probeCoord);
	coll_world_reset(&s_coll);
}

// ---- an independent check of the GJK distances (collworld.c's DistanceSqr is a PORT equivalent)
//
// For each live witness whose distance is current: the hull's points (through the witness's own
// matrix) and the wafer's, in double precision about the car's position. Along any unit u,
// min_b b.u - max_a a.u is a lower bound on their distance, and the largest over u is the
// distance (it is concave in u): found by a pattern search from the best of a sphere's samples
// and from GJK's own direction. The closest points GJK hands back are an upper bound.

static int s_gjkChecked, s_gjkBad;
static double s_gjkWorst;

static double ddot(const double a[3], const double b[3]) {
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static double separation(const double (*a)[3], int na, const double (*b)[3], int nb, const double u[3]) {
	double ma = -1e300, mb = 1e300;
	for (int i = 0; i < na; i++)
		ma = fmax(ma, ddot(a[i], u));
	for (int j = 0; j < nb; j++)
		mb = fmin(mb, ddot(b[j], u));
	return mb - ma;
}

static void dunit(double u[3]) {
	const double l = sqrt(ddot(u, u));
	for (int k = 0; k < 3; k++)
		u[k] /= l;
}

static void check_gjk(const CollWorld* w) {
	// 26 search directions: the axes, the face and the corner diagonals.
	static double dirs[26][3];
	static int nd;
	if (!nd)
		for (int x = -1; x <= 1; x++)
			for (int y = -1; y <= 1; y++)
				for (int z = -1; z <= 1; z++)
					if (x || y || z) {
						dirs[nd][0] = x;
						dirs[nd][1] = y;
						dirs[nd][2] = z;
						dunit(dirs[nd++]);
					}
	for (int k = 0; k < w->nOrder; k++) {
		const CwWitness* x = &w->witness[w->order[k]];
		const CwGjk* g = &x->gjk;
		if (g->dirty || !g->A.poly || !g->B.wafer || g->dist <= 0.0f)
			continue;
		const double o[3] = {g->mA.t[0], g->mA.t[1], g->mA.t[2]};
		static double a[64][3], b[8][3];
		const int na = g->A.poly->numVerts < 64 ? g->A.poly->numVerts : 64;
		for (int i = 0; i < na; i++) {
			float l[3];
			coll_point(g->A.poly, i, l);
			for (int c = 0; c < 3; c++)
				a[i][c] = (double)(l[0] * g->mA.r[0][c] + l[1] * g->mA.r[1][c] + l[2] * g->mA.r[2][c] + g->mA.t[c]) - o[c];
		}
		const CwWafer* wf = g->B.wafer;
		const int nb = g->thickState ? wf->count : wf->count / 2;
		for (int j = 0; j < nb; j++)
			for (int c = 0; c < 3; c++)
				b[j][c] = (double)wf->p[j][c] - o[c];
		double d[3];
		for (int c = 0; c < 3; c++)
			d[c] = (double)g->closestB[c] - (double)g->closestA[c];
		const double pts = sqrt(ddot(d, d));
		double best = -1e300, bu[3] = {0, 0, 1};
		for (int i = 0; i < 2001; i++) {  // a Fibonacci sphere, then GJK's own direction
			double u[3];
			if (i < 2000) {
				const double z = 1.0 - (2.0 * i + 1.0) / 2000.0, r = sqrt(1.0 - z * z), ph = 2.399963229728653 * i;
				u[0] = r * cos(ph);
				u[1] = r * sin(ph);
				u[2] = z;
			} else {
				memcpy(u, d, sizeof u);
				dunit(u);
			}
			const double sp = separation((const double(*)[3])a, na, (const double(*)[3])b, nb, u);
			if (sp > best) {
				best = sp;
				memcpy(bu, u, sizeof bu);
			}
		}
		for (double step = 0.05; step > 1e-10; step *= 0.5)
			for (int moves = 0, moved = 1; moved && moves < 64; moves++) {
				moved = 0;
				for (int q = 0; q < nd; q++) {
					double u[3] = {bu[0] + dirs[q][0] * step, bu[1] + dirs[q][1] * step, bu[2] + dirs[q][2] * step};
					dunit(u);
					const double sp = separation((const double(*)[3])a, na, (const double(*)[3])b, nb, u);
					if (sp > best) {
						best = sp;
						memcpy(bu, u, sizeof bu);
						moved = 1;
					}
				}
			}
		const double err = fmax(fabs((double)g->dist - best), fabs(pts - (double)g->dist));
		s_gjkChecked++;
		if (err > s_gjkWorst)
			s_gjkWorst = err;
		if (err > 1e-3 && s_gjkBad++ < 5)
			printf("    GJK %.6f vs the separation %.6f (closest points %.6f apart; %d+%d points)\n", g->dist, best, pts,
			       g->s.na, g->s.nb);
	}
}

typedef struct {
	float minSide, minHull;   // the CG's / hull's least distance on the road's side
	float vnBefore, vnAfter;  // velocity along s * n (negative: towards the wall)
	float vtBefore, vtAfter;  // along the wall
	float speedBefore, speedAfter;
	int contacts, resolutions, crowbarFails, peakBodies, peakWitnesses, firstContactFrame;
	float maxJ, firstT;
	float firstNormal[3];
} RunResult;

static RunResult run_dt(const Wall* wl, const float start[3], const float dir[3], float speed, float secs, bool coll,
                        float throttle, bool verbose, float dt, bool split) {
	RunResult r;
	memset(&r, 0, sizeof r);
	r.minSide = r.minHull = 1e30f;
	r.firstContactFrame = -1;
	CarSim* c = &s_car;
	start_car(c, start, dir, speed);
	const float wn[3] = {wl->t.n[0] * wl->s, wl->t.n[1] * wl->s, wl->t.n[2] * wl->s};
	r.vnBefore = dot3(c->v, wn);
	r.vtBefore = dot3(c->v, wl->tan);
	r.speedBefore = sqrtf(dot3(c->v, c->v));
	CarSimInput in;
	memset(&in, 0, sizeof in);
	in.throttle = throttle;
	const int frames = (int)(secs / dt + 0.5f);
	for (int f = 0; f < frames; f++) {
		int n = 1;
		if (coll && split) {  // racescene.c cars_step's steps
			CwCarStep cs[CW_MAX_CARS];
			memset(cs, 0, sizeof cs);
			cs[0].sim = c;
			n = coll_world_substeps(cs, dt);
		}
		CwStats sum;  // the frame's, over its steps
		memset(&sum, 0, sizeof sum);
		if (coll)
			for (int i = 0; i < n; i++) {
				coll_car_world_step(&s_coll, c, &in, probe, &s_probeCoord, dt / (float)n);
				const CwStats* q = &s_coll.stats;
				if (q->contacts && !sum.contacts) {
					sum.lastT = q->lastT;
					memcpy(sum.lastNormal, q->lastNormal, sizeof sum.lastNormal);
				}
				sum.tests += q->tests;
				sum.contacts += q->contacts;
				sum.resolutions += q->resolutions;
				sum.crowbarFails += q->crowbarFails;
				if (q->resolutions)
					sum.lastRec = q->lastRec;
				sum.bodies = q->bodies > sum.bodies ? q->bodies : sum.bodies;
				sum.witnesses = q->witnesses > sum.witnesses ? q->witnesses : sum.witnesses;
				sum.maxJ = q->maxJ > sum.maxJ ? q->maxJ : sum.maxJ;
			}
		else
			carsim_update(c, &in, probe, &s_probeCoord, dt);
		check_nan(c, coll ? "with collisions" : "without collisions");
		if (coll && s_coll.stats.resolutions == 0 && dt < 0.02f)  // the 60 Hz runs (the slow ones test tunnelling)
			check_gjk(&s_coll);
		const float sd = wall_side(wl, c->pos), hs = hull_side(wl, c);
		// Only while the CG is beside the wall's own stretch.
		float rel[3] = {c->pos[0] - wl->base[0], c->pos[1] - wl->base[1], 0.0f};
		const float along = dot3(rel, wl->tan);
		if (fabsf(along) < wl->len * 0.5f + 1.0f) {
			if (sd < r.minSide)
				r.minSide = sd;
			if (hs < r.minHull)
				r.minHull = hs;
		}
		if (coll) {
			const CwStats* st = &sum;
			if (st->contacts && r.firstContactFrame < 0) {
				r.firstContactFrame = f;
				r.firstT = st->lastT;
				memcpy(r.firstNormal, st->lastNormal, sizeof r.firstNormal);
			}
			r.contacts += st->contacts;
			r.resolutions += st->resolutions;
			r.crowbarFails += st->crowbarFails;
			if (st->bodies > r.peakBodies)
				r.peakBodies = st->bodies;
			if (st->witnesses > r.peakWitnesses)
				r.peakWitnesses = st->witnesses;
			if (st->maxJ > r.maxJ)
				r.maxJ = st->maxJ;
			if (verbose && (st->contacts || (f % 15) == 0)) {
				printf("    f %3d  CG side %+7.3f  hull side %+7.3f  v.n %+7.2f  v.t %+7.2f  |v| %6.2f  "
				       "up.z %.3f  bodies %2d witn %2d tests %2d contacts %d res %d",
				       f, sd, hs, dot3(c->v, wn), dot3(c->v, wl->tan), sqrtf(dot3(c->v, c->v)), c->R[2][2],
				       st->bodies, st->witnesses, st->tests, st->contacts, st->resolutions);
				TrackPolygon hp;
				if (st->resolutions && topo_poly(st->lastRec, &hp))
					printf("  |J| %.3f t %.4f  polygon %d (flags 0x%02x, n %+.2f %+.2f %+.2f)", st->maxJ, st->lastT,
					       hp.rec, hp.flags, hp.n[0], hp.n[1], hp.n[2]);
				printf("\n");
			}
		} else if (verbose && (f % 15) == 0) {
			printf("    f %3d  CG side %+7.3f  hull side %+7.3f  v.n %+7.2f  |v| %6.2f\n", f, sd, hs,
			       dot3(c->v, wn), sqrtf(dot3(c->v, c->v)));
		}
	}
	r.vnAfter = dot3(c->v, wn);
	r.vtAfter = dot3(c->v, wl->tan);
	r.speedAfter = sqrtf(dot3(c->v, c->v));
	return r;
}

static RunResult run(const Wall* wl, const float start[3], const float dir[3], float speed, float secs, bool coll,
                     float throttle, bool verbose) {
	return run_dt(wl, start, dir, speed, secs, coll, throttle, verbose, 1.0f / 60.0f, false);
}

static void print_result(const char* tag, const RunResult* r, bool coll) {
	printf("  %s: CG's least distance to the wall plane %+.3f m, hull's %+.3f m\n", tag, r->minSide, r->minHull);
	printf("    v.n %+.2f -> %+.2f m/s, v along %+.2f -> %+.2f m/s, |v| %.2f -> %.2f m/s\n", r->vnBefore,
	       r->vnAfter, r->vtBefore, r->vtAfter, r->speedBefore, r->speedAfter);
	if (coll)
		printf("    contacts %d, resolutions %d, crowbar failures %d, peak bodies %d / witnesses %d, largest |J| "
		       "%.3f; first contact at frame %d (backed up %.4f s, normal %+.3f %+.3f %+.3f)\n",
		       r->contacts, r->resolutions, r->crowbarFails, r->peakBodies, r->peakWitnesses, r->maxJ,
		       r->firstContactFrame, r->firstT, r->firstNormal[0], r->firstNormal[1], r->firstNormal[2]);
}

static int s_fail;
static void expect(bool ok, const char* what) {
	printf("  %s: %s\n", ok ? "PASS" : "FAIL", what);
	if (!ok)
		s_fail++;
}

int main(int argc, char** argv) {
	const char* pc = argc > 1 ? argv[1] : "PC Files";
	const char* want = argc > 2 ? argv[2] : "GOLF";
	const char* track = argc > 3 ? argv[3] : "1003";
	char p[512];
	u32 gbLen = 0, tbLen = 0, geoLen = 0;
	snprintf(p, sizeof p, "%s/Global/GlobalB.lzc", pc);
	u8* gb = load_lzc(p, &gbLen);
	if (!gb || !cp_init(gb, gbLen)) {
		fprintf(stderr, "GLOBALB or its car parts missing\n");
		return 1;
	}
	ri_check_physics_extrema(gb, gbLen);
	const u8* cti = NULL;
	int type = -1;
	for (int t = 0; t < 128 && !cti; t++) {
		const u8* r = cp_car_type_info_at(gb, gbLen, t);
		if (!r || !r[0x40] || rd32(r + 0xc54) != 0 || strcmp((const char*)r, want) != 0)
			continue;
		cti = r;
		type = t;
	}
	if (!cti) {
		fprintf(stderr, "no player car %s\n", want);
		return 1;
	}
	static u8 cfg[CP_CONFIG_SIZE];
	if (!ri_set_defaults(gb, gbLen, cfg, type, 0)) {
		fprintf(stderr, "SetDefaults failed\n");
		return 1;
	}
	u8 spec[RI_SPEC_SIZE], cpi[0x2b0];
	memcpy(spec, cfg + 0x2e0, RI_SPEC_SIZE);
	s8 cls = 0;
	ri_build_cpi(cti, spec, cpi, &cls);
	carsim_init(&s_car, cpi, cti);
	carsim_set_car_class(&s_car, cls);
	s_rest = carsim_rest_height(&s_car);

	snprintf(p, sizeof p, "%s/Cars/%s/GEOMETRY.BIN", pc, want);
	u8* geo = load_file(p, &geoLen);
	if (!geo || coll_load(geo, geoLen) <= 0) {
		fprintf(stderr, "%s GEOMETRY.BIN missing\n", want);
		return 1;
	}
	snprintf(p, sizeof p, "%s/Tracks/TRACKB%s.lzc", pc, track);
	u8* tb = load_lzc(p, &tbLen);
	if (!tb || !topo_load(tb, tbLen)) {
		fprintf(stderr, "TRACKB%s or its topology missing\n", track);
		return 1;
	}
	coll_load(tb, tbLen);  // the track's own volumes (not used by the car-vs-world pass)

	const u32 dflt = coll_default_cv_hash(cti), cv = coll_cv_hash(cti, NULL, NULL);
	if (!coll_car_body_init(&s_body, cv, dflt, s_car.info.cg, COLL_DRIVER_HUMAN) || !s_body.prim) {
		fprintf(stderr, "no collision body\n");
		return 1;
	}
	const CollPolytope* h = s_body.prim;
	printf("car %s: mass %.3f t (impulse scale %.4f), CG (%.3f %.3f %.3f), rest height %.3f\n", want,
	       s_car.info.mass, s_car.info.mass > 1.85f ? 1.0f : 0.540541f * s_car.info.mass, s_car.info.cg[0],
	       s_car.info.cg[1], s_car.info.cg[2], s_rest);
	printf("  hull: type %d, %d vertices; below %.3f above %.3f radiusXY %.3f, centre (%.3f %.3f %.3f)\n", h->type,
	       h->numVerts, s_body.below, s_body.above, s_body.radiusXY, s_body.centre[0], s_body.centre[1],
	       s_body.centre[2]);
	if (h->type == COLL_PRIM_POLYTOPE) {
		int bad = 0;
		for (int i = 0; i < h->numVerts; i++) {
			s16 idx;
			memcpy(&idx, h->verts + i * COLL_VERTEX_SIZE + 0xc, 2);
			s16 nn;
			memcpy(&nn, h->verts + i * COLL_VERTEX_SIZE + 8, 2);
			if (idx != i) {
				printf("  vertex %d: +0xc %d, %d neighbours\n", i, idx, nn);
				bad += nn != 0;
			}
		}
		// GJKPolytope::GetSPImpl hands back +0xc and the warm start reads the vertex at that place;
		// a vertex with no neighbours (off the hull) keeps the file's 0 there, as on retail.
		expect(bad == 0, "every hull vertex with neighbours has its own position at +0xc");
	}

	static Wall walls[64];
	const int nw = find_walls(walls, 64);
	printf("TRACKB%s: %d topology polygons, %d straight walls (>= 5 m, >= 1.5 m tall) with level road "
	       "1-14 m in front\n",
	       track, topo_poly_count(), nw);
	if (nw == 0) {
		fprintf(stderr, "no wall to drive at\n");
		return 1;
	}
	coll_world_init(&s_coll, &s_body);

	const float mph50 = 22.352f;
	int headPass = 0, headTried = 0, glancePass = 0, glanceTried = 0;
	for (int wi = 0; wi < nw && headTried < 6; wi++) {
		const Wall* wl = &walls[wi];
		const float into[3] = {-wl->t.n[0] * wl->s, -wl->t.n[1] * wl->s, 0.0f};
		float il = hypotf(into[0], into[1]);
		const float dir[3] = {into[0] / il, into[1] / il, 0.0f};
		const bool verbose = headTried == 0;
		printf("\nwall %d (record %d, flags 0x%02x, terrain %d): base (%.1f, %.1f, %.2f), %.1f m long, %.1f m "
		       "tall, normal (%+.3f %+.3f %+.3f) x %+.0f\n",
		       wi, wl->t.rec, wl->t.flags, wl->t.terrain, wl->base[0], wl->base[1], wl->base[2], wl->len,
		       wl->top, wl->t.n[0], wl->t.n[1], wl->t.n[2], wl->s);
		// 1. Head-on at 50 mph from 12 m out.
		const float st[3] = {wl->base[0] - dir[0] * 12.0f, wl->base[1] - dir[1] * 12.0f, wl->base[2]};
		printf(" head-on at 50 mph, collisions on:\n");
		RunResult a = run(wl, st, dir, mph50, 2.0f, true, 0.0f, verbose);
		print_result("with collisions", &a, true);
		printf(" the same without collisions (carsim_update):\n");
		RunResult b = run(wl, st, dir, mph50, 2.0f, false, 0.0f, false);
		print_result("without", &b, false);
		headTried++;
		const bool ok = a.contacts > 0 && a.minSide > 0.0f && a.vnAfter > -1.0f;
		headPass += ok;
		expect(ok, "head-on: contacts, the CG never crosses the plane, not still moving into it");
		// 2. Glancing, 20 degrees, aimed at the wall's middle from 4 m out.
		const float ang = 20.0f * 3.14159265f / 180.0f;
		const float g[3] = {dir[0] * sinf(ang) + wl->tan[0] * cosf(ang), dir[1] * sinf(ang) + wl->tan[1] * cosf(ang),
		                    0.0f};
		const float back = 4.0f / tanf(ang);
		const float gs[3] = {wl->base[0] - dir[0] * 4.0f - wl->tan[0] * back,
		                     wl->base[1] - dir[1] * 4.0f - wl->tan[1] * back, wl->base[2]};
		float zs;
		if (!road_in_front(&wl->t, gs, wl->s, 0.0f, 0.0f, &zs)) {
			printf(" glancing: no level road where it would start\n");
			continue;
		}
		printf(" glancing at 20 degrees, 50 mph, collisions on:\n");
		RunResult c = run(wl, gs, g, mph50, 2.0f, true, 0.3f, verbose);
		print_result("glancing", &c, true);
		glanceTried++;
		const bool gok = c.contacts > 0 && c.minSide > 0.0f && c.vnAfter > -1.0f && c.vtAfter > 0.6f * c.vtBefore;
		glancePass += gok;
		expect(gok, "glancing: contacts, never through, slides on with >60% of its speed along the wall");
	}

	// 4. The 3DS's race frame (12 FPS, 1/12 s): head-on at 120 mph and at 30 degrees, as one
	// collision step a frame (the hardware's v0.6.0: through the barrier) and as cars_step's
	// coll_world_substeps steps (never through).
	const float mph120 = 53.645f, slow = 1.0f / 12.0f;
	int oneThrough = 0, splitPass = 0, splitTried = 0;
	for (int wi = 0; wi < nw && splitTried < 6; wi++) {
		const Wall* wl = &walls[wi];
		const float into[3] = {-wl->t.n[0] * wl->s, -wl->t.n[1] * wl->s, 0.0f};
		const float il = hypotf(into[0], into[1]);
		const float dir[3] = {into[0] / il, into[1] / il, 0.0f};
		for (int k = 0; k < 2; k++) {
			const float ang = (k ? 30.0f : 90.0f) * 3.14159265f / 180.0f;
			const float g[3] = {dir[0] * sinf(ang) + wl->tan[0] * cosf(ang),
			                    dir[1] * sinf(ang) + wl->tan[1] * cosf(ang), 0.0f};
			const float out = k ? 4.0f : 12.0f, back = k ? out / tanf(ang) : 0.0f;
			const float gs[3] = {wl->base[0] - dir[0] * out - wl->tan[0] * back,
			                     wl->base[1] - dir[1] * out - wl->tan[1] * back, wl->base[2]};
			float zs;
			if (k && !road_in_front(&wl->t, gs, wl->s, 0.0f, 0.0f, &zs))
				continue;
			printf("\nwall %d, %s at 120 mph, 1/12 s frames:\n", wi, k ? "30 degrees" : "head-on");
			RunResult a = run_dt(wl, gs, g, mph120, 2.0f, true, 0.0f, false, slow, false);
			print_result("one step a frame", &a, true);
			RunResult b = run_dt(wl, gs, g, mph120, 2.0f, true, 0.0f, false, slow, true);
			print_result("coll_world_substeps", &b, true);
			oneThrough += a.minSide <= 0.0f;
			splitTried++;
			const bool ok = b.contacts > 0 && b.minSide > 0.0f && b.vnAfter > -1.0f;
			splitPass += ok;
			expect(ok, "1/12 s frames in coll_world_substeps steps: contacts, the CG never crosses the plane");
		}
	}
	printf("\n1/12 s frames at 120 mph: one step a frame through %d / %d, coll_world_substeps held %d / %d\n",
	       oneThrough, splitTried, splitPass, splitTried);

	// 5. Race 1003's construction site, where the hardware's v0.6.0 went through a barrier at
	// (1494, 62) -- grazing polygon 4 at 95 mph, into the pocket behind it: every wall within 25 m
	// (not the 4 m pillars) at 6..89 degrees, 95 and 120 mph, full throttle, 0.1 s frames (the
	// hardware's slowest). One step a frame goes through polygon 4 at 6 degrees; the steps never.
	if (strcmp(track, "1003") == 0) {
		static Wall bar[32];
		const float site[2] = {1494.0f, 62.0f};
		const int nb = find_walls_at(bar, 32, site, 25.0f);
		int through1 = 0, throughN = 0, tried = 0;
		for (int wi = 0; wi < nb; wi++) {
			const Wall* wl = &bar[wi];
			const float into[3] = {-wl->t.n[0] * wl->s, -wl->t.n[1] * wl->s, 0.0f};
			const float il = hypotf(into[0], into[1]);
			const float dir[3] = {into[0] / il, into[1] / il, 0.0f};
			printf("\nconstruction site barrier %d (record %d, terrain %d): base (%.1f, %.1f, %.2f), %.1f m long, %.1f m "
			       "tall\n", wi, wl->t.rec, wl->t.terrain, wl->base[0], wl->base[1], wl->base[2], wl->len, wl->top);
			if (wl->len < 10.0f)  // the site's 4 m pillars: no clear run-up
				continue;
			static const float angs[] = {6.0f, 10.0f, 20.0f, 45.0f, 89.0f}, speeds[] = {42.6f, 53.645f};
			for (int k = 0; k < 10; k++) {
				const float deg = angs[k % 5], sp = speeds[k / 5];
				const float ang = deg * 3.14159265f / 180.0f;
				const float g[3] = {dir[0] * sinf(ang) + wl->tan[0] * cosf(ang),
				                    dir[1] * sinf(ang) + wl->tan[1] * cosf(ang), 0.0f};
				const float out = 4.0f, back = out / tanf(ang);
				const float gs[3] = {wl->base[0] - dir[0] * out - wl->tan[0] * back,
				                     wl->base[1] - dir[1] * out - wl->tan[1] * back, wl->base[2]};
				RunResult a = run_dt(wl, gs, g, sp, 1.0f, true, 1.0f, false, 0.1f, false);
				RunResult b = run_dt(wl, gs, g, sp, 1.0f, true, 1.0f, false, 0.1f, true);
				tried++;
				through1 += a.minSide <= 0.0f;
				throughN += b.minSide <= 0.0f || b.crowbarFails > 0;
				printf("  %3.0f mph %2.0f degrees: one step a frame CG %+.2f m (crowbar failures %d), coll_world_substeps CG "
				       "%+.2f m (crowbar failures %d)\n", sp * 2.23694f, deg, a.minSide, a.crowbarFails, b.minSide,
				       b.crowbarFails);
			}
		}
		printf("\nconstruction site, 95 and 120 mph, 0.1 s frames: %d barriers; through one step a frame %d / %d, "
		       "coll_world_substeps %d / %d\n", nb, through1, tried, throughN, tried);
		expect(tried > 0 && throughN == 0, "construction site: coll_world_substeps never through a barrier, no crowbar failure");
	}

	// 3. At rest on the road beside the first wall, parallel to it with the CG 1.5 m out (the hull's
	// side ~0.6 m off it: a track body and a witness, GJK every frame), for 5 s; then 6 m out, 5 s
	// at rest and 3 s of full throttle along it. No contacts, and every bit the same as carsim_update.
	for (int pass = 0; pass < 2; pass++) {
		const Wall* wl = &walls[0];
		const float off = pass ? 6.0f : 1.5f;
		const int frames = pass ? 480 : 300;
		const float out[3] = {wl->t.n[0] * wl->s, wl->t.n[1] * wl->s, 0.0f};
		const float tn = hypotf(out[0], out[1]);
		const float dir[3] = {wl->tan[0], wl->tan[1], 0.0f};
		const float st[3] = {wl->base[0] + out[0] / tn * off, wl->base[1] + out[1] / tn * off, wl->base[2]};
		printf(pass ? "\nat rest on the road 6 m from wall 0, 5 s, then 3 s of full throttle along it:\n"
		            : "\nat rest on the road beside wall 0 (CG 1.5 m from it, parallel), 5 s:\n");
		start_car(&s_car, st, dir, 0.0f);
		s_ref = s_car;
		TopoCoord refCoord;
		topo_coord_init(&refCoord);
		CarSimInput in;
		memset(&in, 0, sizeof in);
		int contacts = 0, tests = 0, peakBodies = 0, peakWitn = 0, diverged = -1;
		float minHull = 1e30f;
		for (int f = 0; f < frames; f++) {
			if (f == 300)
				in.throttle = 1.0f;
			coll_car_world_step(&s_coll, &s_car, &in, probe, &s_probeCoord, 1.0f / 60.0f);
			carsim_update(&s_ref, &in, probe, &refCoord, 1.0f / 60.0f);
			check_nan(&s_car, "at rest");
			check_gjk(&s_coll);
			contacts += s_coll.stats.contacts;
			tests += s_coll.stats.tests;
			if (s_coll.stats.bodies > peakBodies)
				peakBodies = s_coll.stats.bodies;
			if (s_coll.stats.witnesses > peakWitn)
				peakWitn = s_coll.stats.witnesses;
			const float hs = hull_side(wl, &s_car);
			if (hs < minHull)
				minHull = hs;
			if (diverged < 0 && (memcmp(s_car.pos, s_ref.pos, sizeof s_car.pos) || memcmp(s_car.R, s_ref.R, sizeof s_car.R) ||
			                     memcmp(s_car.P, s_ref.P, sizeof s_car.P) || memcmp(s_car.L, s_ref.L, sizeof s_car.L)))
				diverged = f;
			if (f == 299 || f == 479)
				printf("  t %.1f s: CG z over the road %.3f, |v| %.2f m/s, %d witness tests so far, %d contacts, "
				       "peak bodies %d / witnesses %d, CG %.2f m from the wall, hull %.3f m at the closest\n",
				       (f + 1) / 60.0f, s_car.pos[2] - wl->base[2], sqrtf(dot3(s_car.v, s_car.v)), tests, contacts,
				       peakBodies, peakWitn, wall_side(wl, s_car.pos), minHull);
		}
		printf("  state vs carsim_update: %s\n", diverged < 0 ? "bit-identical in every frame" : "diverged");
		if (diverged >= 0)
			printf("    first difference at frame %d\n", diverged);
		expect(contacts == 0, pass ? "at rest and driving on the road: no contacts" : "at rest beside the wall: no contacts");
		if (!pass)
			expect(tests > 0, "beside the wall the witness was tested every frame");
		expect(diverged < 0, "with no contacts the step is exactly carsim_update");
	}

	printf("\nhead-on %d / %d walls, glancing %d / %d; NaN reports %d; probe misses %d\n", headPass, headTried,
	       glancePass, glanceTried, s_nan, s_misses);
	printf("GJK distances checked against the support-function separation: %d, worst difference %.6f m\n",
	       s_gjkChecked, s_gjkWorst);
	expect(s_gjkChecked > 0 && s_gjkBad == 0, "every GJK distance within 1 mm of the independent one");
	expect(s_nan == 0, "no NaN / inf in any state");
	printf("%s (%d failure%s)\n", s_fail ? "FAILED" : "ALL PASSED", s_fail, s_fail == 1 ? "" : "s");
	return s_fail ? 1 : 0;
}
