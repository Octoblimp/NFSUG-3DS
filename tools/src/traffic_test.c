/* NFSUG-3DS host test for `3DS Files/source/traffic.c` (TASKS.md #62): retail's traffic cars on a
 * race's real routes. One AI racer stands in for the human player (its route point, distance and
 * speed are what the TrafficTeleporter reads off the Player), `racers` - 1 more AI racers are the
 * World's other cars, and `traffic` traffic cars (the same stock car) are placed by
 * TrafficTeleporter::PlaceNewCar during the countdown, then driven by their TrafficController
 * (aidriver.c's ai_traffic_*) and moved by the TrafficMover; the teleporter re-places the ones the
 * "player" leaves behind out of sight. Without `coll` there are no collisions, so a traffic car
 * stays on its TrafficMover unless its avoidance hands it to the MellowMover. With `coll` 1 every car
 * gets a CarCollisionBody (the car's GEOMETRY.BIN hull) in one collworld.c CollWorld, stepped as
 * racescene steps it: the racers in slots 0.., traffic car i in slot 4 + i, a TrafficMover car moved
 * by traffic_move through CwCarStep.move and handed to the physics (traffic_to_physics) on its first
 * contact; the walls are then real too.
 *
 * Prints TrackInfo +0xc0..+0xd8 (the teleporter's per-direction start-line rule and spacing), the
 * route totals, each placement / teleport, and every 5 s each traffic car's route / point / lane,
 * speed, lane error and track distance from the player. Checks (exit 1 on a failure): no NaN; every
 * placed traffic car on the road while its TrafficMover drives it, 3 s after its last teleport: its
 * lateral distance from its current lane under 15 m (frames over 6 m are counted and printed: the
 * lanes' lines do not always meet where two routes join, and the car closes the gap over a few
 * seconds) -- except a location reassigned over 100 m from the car (retail's FindWhereIAm after the
 * car ran past a dead end's type-3 signpost; see aidriver.c traffic_think), which instead must be
 * flagged teleportMe within 3 s; teleports happen once the player has covered 500 m; some traffic car is placed by the
 * end (on some tracks, 1005 forwards among them, every point posted for traffic both ways lies
 * within TrackInfo +0xcc's 500 m of the start line, so PlaceNewCar finds nothing before the GO and
 * the cars only appear by teleport, as in retail).
 *
 * build (msys2 gcc, from the repo root):
 *   gcc -O2 -Wall -ffp-contract=off -Itools/src/host -I"3DS Files/source" tools/src/traffic_test.c \
 *     "3DS Files/source/traffic.c" "3DS Files/source/trackinfo.c" \
 *     "3DS Files/source/aidriver.c" "3DS Files/source/psychodriver.c" "3DS Files/source/drivetarget.c" \
 *     "3DS Files/source/futurepoints.c" "3DS Files/source/aiutil.c" "3DS Files/source/brandom.c" \
 *     "3DS Files/source/carsim.c" "3DS Files/source/topology.c" "3DS Files/source/rideinfo.c" \
 *     "3DS Files/source/carparts.c" "3DS Files/source/trackroute.c" "3DS Files/source/trafficinter.c" "3DS Files/source/trackpath.c" \
 *     "3DS Files/source/quickspline.c" "3DS Files/source/jdlz.c" "3DS Files/source/collworld.c" \
 *     "3DS Files/source/collision.c" -lm -o traffic_test
 * run:
 *   traffic_test ["PC Files" [race [seconds [traffic [racers [reverse [density [verbose [traceCar [coll]]]]]]]]]]
 *   (traceCar: a traffic car to print every 0.25 s, -1 none; coll: 1 the collision world)
 * e.g. traffic_test "PC Files" 1001 90 6 2 0 2
 */
#include "aidriver.h"
#include "carparts.h"
#include "carsim.h"
#include "collision.h"
#include "collworld.h"
#include "jdlz.h"
#include "race.h"
#include "rideinfo.h"
#include "topology.h"
#include "trackinfo.h"
#include "trackpath.h"
#include "trackroute.h"
#include "traffic.h"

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

static u8* load_file(const char* path, u32* len) {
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
	*len = (u32)n;
	return d;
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

#define MAXRACERS 4

typedef struct {
	CarSim sim;
	AiCar ai;
	Probe pr;
	float progress, lastDist;
	int nan;
} Racer;

static Racer s_r[MAXRACERS];
static TrafficCar s_tc[TRAFFIC_CARS];
static CarSim s_tsim[TRAFFIC_CARS];
static Probe s_tpr[TRAFFIC_CARS];
static TrafficWorld s_t;
static int s_verbose = 1;
static float s_now;
// coll 1: the collision world (racescene's: racer k in slot k, traffic car i in slot TSLOT + i).
#define TSLOT 4
static CollWorld s_cw;
static CollCarBody s_rbody[MAXRACERS], s_tbody[TRAFFIC_CARS];

static void cw_move(void* ctx, float dt) {
	traffic_move((TrafficCar*)ctx, dt);
}

static void cw_to_physics(void* ctx) {
	traffic_to_physics((TrafficCar*)ctx);
}

typedef struct {
	int nan, wide, offLane, offLaneEnd, kin, phys, none;
	int hits;    // coll: TrafficMover -> physics during the CollWorld step (a contact)
	bool atEnd;  // placed / teleported onto its route's last point (below)
	// Its location reassigned far from the car (as retail: a traffic car that runs past a dead
	// end's type-3 signpost loses its FuturePoints -- the index-before-shift quirk drops the
	// signpost's AllowTeleportation flag -- and FindWhereIAm's FindClosestTrackRoute, uncapped,
	// takes the nearest posted point of any route spanning its track distance). Not off the road:
	// it must be flagged teleportMe within 3 s.
	int lost, lostUnresolved;
	float lostSince;  // -1: not lost
	float maxLane, sumLane;
	int laneSamples;
	float lastTeleport;  // seconds since the GO (-99: at load)
	float sumSpeed;
	int speedSamples;
} TStats;
static TStats s_ts[TRAFFIC_CARS];

static void tlog(const char* line) {
	if (s_verbose)
		printf("  %7.2f s %s\n", (double)s_now, line);
}

// The traffic car's distance from its current lane (DrivingLocation +0x8: 11..16; a backwards car's
// lane is +6 in the route's numbering): the lane's point level with the car, from its current route
// point or either neighbour (the AI moves its point on at its think rate, so on a bend the current
// point's straight line alone overstates it), the least.
static float lane_error_at(const CarSim* c, const TrackRoutePoint* pt, int lane) {
	const float along = (c->pos[0] - pt->pos[0]) * pt->fwd[0] + (c->pos[1] - pt->pos[1]) * pt->fwd[1];
	float lp[3];
	tr_point_get_forward_position3(pt, lp, along, tr_point_get_forwards_driving_line_offset(pt, lane));
	const float dx = c->pos[0] - lp[0], dy = c->pos[1] - lp[1];
	return sqrtf(dx * dx + dy * dy);
}

static float lane_error(const TrafficCar* tc) {
	const AiCar* a = &tc->ai;
	TrackRoutePoint* pt = a->loc.point;
	if (!pt || !a->loc.route || a->loc.line < 0)
		return -1.0f;
	const int lane = a->trafficDir ? a->loc.line + 6 : a->loc.line;
	float e = lane_error_at(tc->sim, pt, lane);
	for (int k = 0; k < 2; k++) {
		const TrackRoutePoint* q = tr_route_get_relative_point(a->loc.route, pt, k == 0);
		if (q) {
			const float eq = lane_error_at(tc->sim, q, lane);
			if (eq < e)
				e = eq;
		}
	}
	return e;
}

int main(int argc, char** argv) {
	const char* pc = argc > 1 ? argv[1] : "PC Files";
	const int race = argc > 2 ? atoi(argv[2]) : 1001;
	const float seconds = argc > 3 ? (float)atof(argv[3]) : 90.0f;
	int ntraffic = argc > 4 ? atoi(argv[4]) : 6;
	int nracers = argc > 5 ? atoi(argv[5]) : 2;
	const int reverse = argc > 6 ? atoi(argv[6]) : 0;
	const int density = argc > 7 ? atoi(argv[7]) : 2;
	s_verbose = argc > 8 ? atoi(argv[8]) : 1;
	const int trace = argc > 9 ? atoi(argv[9]) : -1;
	const bool coll = argc > 10 && atoi(argv[10]) != 0;
	const int skill = 5;
	fp_set_track(race);  // the InvalidLaneChange tables (tracks 1206 / 1214)
	if (ntraffic > TRAFFIC_CARS)
		ntraffic = TRAFFIC_CARS;
	if (nracers > MAXRACERS)
		nracers = MAXRACERS;
	if (nracers < 1)
		nracers = 1;
	char p[512];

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

	// TrackInfo (LoadedTrackInfo): the teleporter's fields.
	const u8* ti = ti_init(gb, gbLen) ? ti_get(race) : NULL;
	if (ti) {
		printf("TrackInfo %d \"%s\": +0xc0..+0xd8:", race, ti_name(ti));
		for (int o = 0xc0; o < 0xdc; o += 4)
			printf(" %02x%02x%02x%02x", ti[o], ti[o + 1], ti[o + 2], ti[o + 3]);
		float f[4];
		memcpy(f, ti + 0xcc, 8);
		memcpy(f + 2, ti + 0xd4, 8);
		printf("\n  start-line rule +0xc8 [%d %d], exclusion +0xcc %.1f / %.1f m, load spacing +0xd4 %.1f / %.1f m\n",
		       ti[0xc8], ti[0xc9], (double)f[0], (double)f[1], (double)f[2], (double)f[3]);
	} else {
		printf("no TrackInfo for %d\n", race);
	}

	u32 tbLen = 0, trLen = 0;
	snprintf(p, sizeof p, "%s/Tracks/TRACKB%d.lzc", pc, race);
	u8* tb = load_lzc(p, &tbLen);
	u8* tr = load_lzc(p, &trLen);
	if (!tb || !tr || !topo_load(tb, tbLen) || !tp_load(tr, trLen)) {
		fprintf(stderr, "TRACKB%d, its topology or track paths missing\n", race);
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
	int withFwd = 0, withBwd = 0;
	for (int i = 0; i < TRAFFIC_ROUTES; i++) {
		const TrackRoute* r = tr_get_route(i);
		withFwd += r && tr_route_has_traffic_lane_data(r, true);
		withBwd += r && tr_route_has_traffic_lane_data(r, false);
	}
	printf("race %d %s: track length %.1f m, %d racing / %d traffic routes (%d with forwards lanes, %d backwards), "
	       "%d CrossTrafficEmitters\n",
	       race, reverse ? "reverse" : "forward", (double)length, m->numRacing, m->numTraffic, withFwd, withBwd,
	       m->numEmitters);
	// Each emitter's route, primary spots and its tables at this density and direction.
	for (int i = 0; i < m->numEmitters; i++) {
		const CrossTrafficEmitter* e = &m->emitters[i];
		const TrackRoute* r = tr_get_route(e->route);
		const int den = density >= 0 && density < 4 ? density : 0, td = reverse ? 1 : 0;
		printf("  emitter %d: route %d (%d points, fwd lanes %d, bwd lanes %d) at %.0f m, primary %d / %d, along "
		       "%.1f / %.1f, count %d\n",
		       i, e->route, r ? r->numPoints : -1, r ? tr_route_has_traffic_lane_data(r, true) : -1,
		       r ? tr_route_has_traffic_lane_data(r, false) : -1,
		       r ? (double)tr_point_get_distance_around_track(&r->points[r->numPoints / 2]) : 0.0, e->primary[0],
		       e->primary[1], (double)e->along[0], (double)e->along[1], e->numCars);
		printf("    density %d dir %d: enabled fwd %d bwd %d, minTime %.2f, primary %.2f +- %.2f, spacing %.0f..%.0f, "
		       "%.0f mph; enabled all:",
		       den, td, e->enabled[den][0][td], e->enabled[den][1][td], (double)e->minTimeAhead[den][td],
		       (double)e->primaryTime[den][td], (double)e->primaryVar[den][td], (double)e->minSpacing[den][td],
		       (double)e->maxSpacing[den][td], (double)e->speedMph[den][td]);
		for (int k = 0; k < 16; k++)
			printf(" %d", ((const u8*)e->enabled)[k]);
		printf("\n");
	}

	find_marks(tr, 0, trLen, bstring_hash(reverse ? "BackwardStartingPosition" : "ForwardStartingPosition"));
	for (int i = 0; i < s_nmarks; i++)
		for (int j = i + 1; j < s_nmarks; j++)
			if (s_marks[j].slot < s_marks[i].slot) {
				const Mark t = s_marks[i];
				s_marks[i] = s_marks[j];
				s_marks[j] = t;
			}
	if (nracers > s_nmarks)
		nracers = s_nmarks;
	if (nracers <= 0) {
		fprintf(stderr, "no grid markers\n");
		return 1;
	}

	static AiWorld w;
	memset(&w, 0, sizeof w);
	w.tick = 4000;
	w.direction = reverse;
	w.numRacers = nracers;
	w.difficulty = diff;
	w.seed = 0x1234567u;
	w.racing = true;
	traffic_choose_primary_spots(&w);  // the World ctor's TrafficTeleporter, right after the seed
	static RaceClock clock;
	memset(&clock, 0, sizeof clock);
	clock.timer = (int)w.tick;
	static Race rc;
	memset(&rc, 0, sizeof rc);
	rc.stage = RACE_STAGE_COUNTDOWN;
	rc.goTime = 0;  // not set: CanPlaceCarHere keeps the start line clear
	rc.startBoundary = 0;
	rc.boundary[0] = 0.0f;
	rc.clock = &clock;

	u32 cvHash = 0, cvDefault = 0;
	if (coll) {  // the car's GEOMETRY.BIN hull for every body (racescene: each car's own)
		u32 geoLen = 0;
		snprintf(p, sizeof p, "%s/Cars/%s/GEOMETRY.BIN", pc, (const char*)cti);
		u8* geo = load_file(p, &geoLen);
		if (!geo || coll_load(geo, geoLen) <= 0) {
			fprintf(stderr, "%s GEOMETRY.BIN missing\n", (const char*)cti);
			return 1;
		}
		cvHash = coll_cv_hash(cti, NULL, NULL);
		cvDefault = coll_default_cv_hash(cti);
		coll_world_init(&s_cw, NULL);
		printf("collision world: car %s, racers in slots 0..%d, traffic in %d..\n", (const char*)cti, nracers - 1,
		       TSLOT);
	}

	for (int i = 0; i < nracers; i++) {
		Racer* r = &s_r[i];
		CarSim* c = &r->sim;
		carsim_init(c, cpi, cti);
		carsim_set_car_class(c, cls);
		topo_coord_init(&r->pr.tc);
		r->pr.loc = &r->ai.loc;
		const Mark mk = s_marks[i];
		const float road = topo_get_elevation(&r->pr.tc, mk.pos, NULL, NULL, NULL);
		r->pr.lastZ = road;
		const float at[3] = {mk.pos[0], mk.pos[1], road + carsim_rest_height(c)};
		carsim_place(c, at, (u16)mk.angle);
		carsim_set_race_state(c, 2);
		ai_init(&r->ai, &w, c, cls, skill, i, 0.0f);
		r->ai.carNumber = i + 1;
		ai_set_start_line(&r->ai, true);
		if (coll && coll_car_body_init(&s_rbody[i], cvHash, cvDefault, c->info.cg,
		                               i ? COLL_DRIVER_AI : COLL_DRIVER_HUMAN)) {
			coll_world_set_car(&s_cw, i, &s_rbody[i]);
			ai_set_bounding_box(&r->ai, s_rbody[i].bbMin, s_rbody[i].bbMax);
		}
	}

	// The teleporter: TheRaceParameters' density, half the cars with the race (+0x14 0.5), skill 1.
	traffic_init(&s_t, &w, &rc, ti, reverse, density, 0.5f, false, 1);
	s_t.log = tlog;
	printf("traffic: %u route points on routes with forwards traffic lanes; density %d; %d cars\n", s_t.total, density,
	       ntraffic);
	s_t.numPlayers = 1;
	for (int i = 1; i < nracers; i++) {
		s_t.other[s_t.numOthers].dist = &s_r[i].ai.coord.dist;
		s_t.other[s_t.numOthers].pos = s_r[i].sim.pos;
		s_t.other[s_t.numOthers].active = true;
		s_t.numOthers++;
	}
	TrafficPlayer* pl = &s_t.player[0];
	pl->index = 0;
	pl->direction = reverse;  // a racer's GetDirectionWithRespectToTrack: the race direction
	pl->sim = &s_r[0].sim;
	pl->coord = &s_r[0].ai.coord;
	pl->route = s_r[0].ai.loc.route;
	pl->point = s_r[0].ai.loc.point;
	for (int i = 0; i < ntraffic; i++) {
		CarSim* c = &s_tsim[i];
		carsim_init(c, cpi, cti);
		carsim_set_car_class(c, cls);
		topo_coord_init(&s_tpr[i].tc);
		s_tpr[i].loc = &s_tc[i].ai.loc;
		s_tpr[i].lastZ = 0.0f;
		const bool body = coll && coll_car_body_init(&s_tbody[i], cvHash, cvDefault, c->info.cg, COLL_DRIVER_TRAFFIC) &&
		                  coll_world_set_car(&s_cw, TSLOT + i, &s_tbody[i]);
		traffic_add_car(&s_t, &s_tc[i], c, cls, 50 + i, 0.0f, body ? s_tbody[i].bbMin : NULL,
		                body ? s_tbody[i].bbMax : NULL, probe, &s_tpr[i]);
		traffic_take_teleported(&s_tc[i]);  // the load's placement
		s_ts[i].lastTeleport = -99.0f;
		s_ts[i].lostSince = -1.0f;
		s_ts[i].atEnd = s_tc[i].ai.loc.route && s_tc[i].ai.loc.point &&
		                ai_route_point(&s_tc[i].ai) == s_tc[i].ai.loc.route->numPoints - 1;
	}
	w.numTraffic = s_t.numCars;
	printf("PlaceNewCar: %d placed (%d ambient), %d not\n", s_t.placedAtLoad, s_t.ambientPlaced, s_t.notPlacedAtLoad);
	traffic_set_race_stage(&s_t);  // Race::SetRaceStage(3) after the load (racescene: traffic_pre)

	const float dt = 1.0f / 60.0f;
	const int countdown = 180;
	const int total = countdown + (int)(seconds * 60.0f);
	int racerNan = 0;
	for (int f = 0; f < total; f++) {
		s_now = (f - countdown) * dt;
		ai_world_tick(&w, dt);
		clock.timer = (int)w.tick;
		if (f == countdown) {
			w.canStart = true;
			w.raceStartTick = w.tick;
			rc.stage = RACE_STAGE_RACING;
			rc.goTime = (int)w.tick;
			traffic_set_race_stage(&s_t);  // and SetRaceStage(4) at the GO
			for (int i = 0; i < nracers; i++) {
				ai_set_start_line(&s_r[i].ai, false);
				carsim_set_race_state(&s_r[i].sim, 4);
				s_r[i].lastDist = s_r[i].ai.coord.dist;
			}
		}
		// World::DoTimestep: AvoidableUpdate, the TrafficTeleporter, then the cars.
		ai_avoidables_update(&w);
		pl->route = s_r[0].ai.loc.route;
		pl->point = s_r[0].ai.loc.point;
		traffic_step_teleporter(&s_t, dt);
		for (int i = 0; i < s_t.numCars; i++) {
			TrafficCar* tc = &s_tc[i];
			TStats* st = &s_ts[i];
			if (!traffic_take_teleported(tc))
				continue;
			if (coll)
				coll_world_reset_car(&s_cw, TSLOT + i);  // as racescene's traffic_pre
			st->lastTeleport = s_now;
			// TryToTeleportCarOntoRaceTrack has no last-point test (PlaceNewCar has), and GuessTarget-
			// Destinations stops on a route's end (a type-3 signpost): a car put there leaves its
			// FuturePoints at once, and FindWhereIAm picks the nearest route point ahead of it, which
			// can be across the block. Retail does the same (its walls then hand the car to the
			// physics); counted apart, not a failure.
			const AiCar* a = &tc->ai;
			st->atEnd = a->loc.route && a->loc.point && ai_route_point(a) == a->loc.route->numPoints - 1;
		}
		for (int i = 0; i < nracers; i++) {
			Racer* r = &s_r[i];
			r->ai.closestPlayer = i == 0 ? 0.0f : fabsf(tp_compare_distances(r->ai.coord.dist, s_r[0].ai.coord.dist));
			ai_step(&r->ai, dt);
			if (!coll)
				ai_move_physics(&r->sim, probe, &r->pr, dt);
		}
		if (coll) {
			// The traffic's Think + Drive after the racers', then racescene's cars_step: one CollWorld step.
			int before[TRAFFIC_CARS];
			for (int i = 0; i < s_t.numCars; i++) {
				int n = 0;
				float j = 0.0f;
				coll_world_car_collisions(&s_cw, TSLOT + i, &n, &j);
				traffic_set_collisions(&s_tc[i], n, j);
				traffic_think(&s_t, &s_tc[i], dt);
			}
			CwCarStep st[CW_MAX_CARS];
			memset(st, 0, sizeof st);
			for (int i = 0; i < nracers; i++) {
				st[i].sim = &s_r[i].sim;
				st[i].probe = probe;
				st[i].user = &s_r[i].pr;
			}
			for (int i = 0; i < s_t.numCars; i++) {
				TrafficCar* tc = &s_tc[i];
				CwCarStep* s = &st[TSLOT + i];
				before[i] = traffic_movement(tc);
				if (before[i] == TRAFFIC_MOVE_NONE) {
					s_ts[i].none++;
					continue;
				}
				s->sim = tc->sim;
				s->probe = probe;
				s->user = &s_tpr[i];
				if (before[i] == TRAFFIC_MOVE_KINEMATIC) {
					s->move = cw_move;
					s->toPhysics = cw_to_physics;
					s->ctx = tc;
					s_ts[i].kin++;
				} else {
					s_ts[i].phys++;
				}
			}
			coll_world_multi_step(&s_cw, st, dt);
			for (int i = 0; i < s_t.numCars; i++)
				if (before[i] == TRAFFIC_MOVE_KINEMATIC && traffic_movement(&s_tc[i]) == TRAFFIC_MOVE_PHYSICS) {
					if (!s_ts[i].hits++ && s_verbose)
						printf("  %7.2f s traffic %d: first contact -> physics (%d resolved in the world so far)\n",
						       (double)s_now, i, s_cw.total.resolutions);
				}
		}
		for (int i = 0; i < nracers; i++) {
			Racer* r = &s_r[i];
			if (!finite_state(&r->sim) && !r->nan++) {
				printf("  racer %d: NaN at %.2f s\n", i, (double)s_now);
				racerNan++;
			}
			if (f >= countdown) {
				const float d = tp_compare_distances(r->ai.coord.dist, r->lastDist);
				r->lastDist = r->ai.coord.dist;
				if (fabsf(d) < 50.0f)
					r->progress += d;
			}
		}
		for (int i = 0; i < s_t.numCars; i++) {
			TrafficCar* tc = &s_tc[i];
			TStats* st = &s_ts[i];
			if (!coll) {
				traffic_think(&s_t, tc, dt);
				switch (traffic_movement(tc)) {
				case TRAFFIC_MOVE_KINEMATIC:
					traffic_move(tc, dt);
					traffic_finish(tc, dt);
					st->kin++;
					break;
				case TRAFFIC_MOVE_PHYSICS:
					ai_move_physics(tc->sim, probe, &s_tpr[i], dt);
					st->phys++;
					break;
				default:
					st->none++;
					break;
				}
			}
			if (i == trace && (f - countdown) % 15 == 0) {
				const int mv = traffic_movement(tc);
				printf("    [%d] %6.2f s %s pos %8.1f %8.1f %6.1f  v %5.1f mv %5.1f  route %3d pt %4d line %2d dir %d  "
				       "lane err %5.2f  steer %6d thr %.2f brk %.2f  %s%s\n",
				       i, (double)s_now, mv == TRAFFIC_MOVE_KINEMATIC ? "kin " : mv == TRAFFIC_MOVE_PHYSICS ? "phys" : "none",
				       (double)tc->sim->pos[0], (double)tc->sim->pos[1], (double)tc->sim->pos[2], (double)tc->sim->speed,
				       (double)tc->mvSpeed, tc->ai.loc.route ? tc->ai.loc.route->number : -1, ai_route_point(&tc->ai),
				       tc->ai.loc.line, tc->ai.trafficDir, (double)lane_error(tc), tc->ai.pd.steer,
				       (double)tc->ai.pd.throttle, (double)tc->ai.pd.brake,
				       tc->ai.haveAction ? ai_action_name(tc->ai.action.type) : "-", tc->ai.teleportMe ? "  teleportMe" : "");
			}
			if (!tc->placed)
				continue;
			if (!finite_state(tc->sim) || !isfinite(tc->mvHeading) || !isfinite(tc->mvSpeed)) {
				if (!st->nan++)
					printf("  traffic %d: NaN at %.2f s\n", i, (double)s_now);
				continue;
			}
			if (st->lostSince >= 0.0f) {
				if (tc->ai.teleportMe || traffic_movement(tc) != TRAFFIC_MOVE_KINEMATIC)
					st->lostSince = -1.0f;
				else if (s_now - st->lostSince > 3.0f) {
					st->lostUnresolved++;
					st->lostSince = -1.0f;
					printf("  traffic %d: location still lost at %.2f s, no teleportMe in 3 s\n", i, (double)s_now);
				}
			}
			if (traffic_movement(tc) == TRAFFIC_MOVE_KINEMATIC && s_now - st->lastTeleport > 3.0f) {
				const float e = lane_error(tc);
				const TrackRoutePoint* lp = tc->ai.loc.point;
				const float lx = lp ? lp->pos[0] - tc->sim->pos[0] : 0.0f, ly = lp ? lp->pos[1] - tc->sim->pos[1] : 0.0f;
				if (e > 15.0f && lp && !st->atEnd && lx * lx + ly * ly > 100.0f * 100.0f) {
					if (st->lostSince < 0.0f) {
						st->lost++;
						st->lostSince = s_now;
						printf("  traffic %d: location reassigned %.0f m away at %.2f s (route %d point %d; retail's "
						       "FindWhereIAm past a route end)\n",
						       i, (double)sqrtf(lx * lx + ly * ly), (double)s_now,
						       tc->ai.loc.route ? tc->ai.loc.route->number : -1, ai_route_point(&tc->ai));
					}
				} else if (e >= 0.0f) {
					if (e > st->maxLane)
						st->maxLane = e;
					st->sumLane += e;
					st->laneSamples++;
					if (e > 6.0f)
						st->wide++;
					if (e > 15.0f && !(st->atEnd ? st->offLaneEnd++ : st->offLane++))
						printf("  traffic %d: %.1f m off its lane at %.2f s (route %d point %d line %d)%s\n", i,
						       (double)e, (double)s_now, tc->ai.loc.route ? tc->ai.loc.route->number : -1,
						       ai_route_point(&tc->ai), tc->ai.loc.line,
						       st->atEnd ? " after a teleport onto a route's end" : "");
				}
				st->sumSpeed += tc->sim->speed;
				st->speedSamples++;
			}
		}
		if (f >= countdown && (f - countdown) % 300 == 0) {
			printf("t %5.1f s: player route %d pt %d %.1f m/s progress %.0f m; teleporter rounds %d, teleports %d "
			       "(%d ambient), failures %d\n",
			       (double)s_now, s_r[0].ai.loc.route ? s_r[0].ai.loc.route->number : -1, ai_route_point(&s_r[0].ai),
			       (double)s_r[0].sim.speed, (double)s_r[0].progress, s_t.rounds, s_t.teleports, s_t.ambientTeleports,
			       s_t.failures);
			for (int i = 0; i < s_t.numCars; i++) {
				const TrafficCar* tc = &s_tc[i];
				printf("    traffic %d: %s route %3d pt %4d dir %d line %2d  %5.1f m/s (max %.1f)  lane err %5.2f  "
				       "%+7.0f m from player  steer %6d thr %.2f brk %.2f%s%s\n",
				       i, traffic_movement(tc) == TRAFFIC_MOVE_KINEMATIC ? "kin " :
				          traffic_movement(tc) == TRAFFIC_MOVE_PHYSICS  ? "phys" : "none",
				       tc->ai.loc.route ? tc->ai.loc.route->number : -1, ai_route_point(&tc->ai), tc->ai.trafficDir,
				       tc->ai.loc.line, (double)tc->sim->speed, (double)tc->ai.maxSpeed, (double)lane_error(tc),
				       (double)tp_compare_distances(tc->ai.coord.dist, s_r[0].ai.coord.dist), tc->ai.pd.steer,
				       (double)tc->ai.pd.throttle, (double)tc->ai.pd.brake, tc->ai.teleportMe ? "  teleportMe" : "",
				       tc->ai.ambient ? "  ambient" : "");
			}
		}
	}

	int bad = 0;
	printf("summary after %.0f s: player %.0f m (%.2f laps); PlaceNewCar %d placed (%d ambient) / %d not; %d "
	       "teleporter rounds, %d teleports (%d ambient), %d failed tries\n",
	       (double)seconds, (double)s_r[0].progress, (double)(s_r[0].progress / length), s_t.placedAtLoad,
	       s_t.ambientPlaced, s_t.notPlacedAtLoad, s_t.rounds, s_t.teleports, s_t.ambientTeleports, s_t.failures);
	for (int i = 0; i < s_t.numCars; i++) {
		const TStats* st = &s_ts[i];
		printf("  traffic %d: teleports %d, frames kinematic %d / physics %d / none %d, lane error max %.2f mean %.2f m, "
		       "avg %.1f m/s, frames > 6 m %d, off the road %d (after a route-end teleport %d), location lost %d "
		       "(unresolved %d), NaN %d, contacts -> physics %d\n",
		       i, s_tc[i].teleports, st->kin, st->phys, st->none, (double)st->maxLane,
		       (double)(st->laneSamples ? st->sumLane / st->laneSamples : 0.0f),
		       (double)(st->speedSamples ? st->sumSpeed / st->speedSamples : 0.0f), st->wide, st->offLane,
		       st->offLaneEnd, st->lost, st->lostUnresolved, st->nan, st->hits);
		if (st->nan || st->offLane || st->lostUnresolved)
			bad++;
	}
	if (coll)
		printf("collision world: %d tests, %d contacts, %d resolved (%d car-vs-car), %d crowbar failures; peak %d "
		       "track bodies, %d witnesses\n",
		       s_cw.total.tests, s_cw.total.contacts, s_cw.total.resolutions, s_cw.total.carHits,
		       s_cw.total.crowbarFails, s_cw.total.bodies, s_cw.total.witnesses);
	printf("InvalidLaneChange: %u lane change(s) refused\n", fp_refused_lane_changes());
	int placedNow = 0;
	for (int i = 0; i < s_t.numCars; i++)
		placedNow += s_tc[i].placed;
	const int wantTeleports = s_r[0].progress > 500.0f ? 1 : 0;
	const bool tooFew = s_t.numCars > 0 && s_t.teleports < wantTeleports;
	const bool unplaced = s_t.numCars > 0 && placedNow == 0;
	printf("%s: %d traffic car(s) with NaN or off the road, racer NaN %d, teleports %d (want >= %d), %d of %d cars "
	       "placed%s\n",
	       bad || racerNan || tooFew || unplaced ? "FAIL" : "ok", bad, racerNan, s_t.teleports, wantTeleports, placedNow,
	       s_t.numCars, unplaced ? " (none)" : "");
	return bad || racerNan || tooFew || unplaced ? 1 : 0;
}
