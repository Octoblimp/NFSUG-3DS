/* NFSUG-3DS host test for `3DS Files/source/trackroute.c` (TASKS.md #62): loads a race's track
 * routes and signposts from its TRACKB, runs InitTrackRoutes, then asks FindClosestPoint,
 * GetNearestRoutePoint and the player's TrackRouteLocation at the grid markers, and drives a car
 * along a route's points.
 *
 * build (msys2 gcc, from the repo root):
 *   gcc -O2 -Wall -Wextra -Itools/src/host -I"3DS Files/source" tools/src/trackroute_test.c \
 *     "3DS Files/source/trackroute.c" "3DS Files/source/trafficinter.c" "3DS Files/source/trackpath.c" "3DS Files/source/quickspline.c" \
 *     "3DS Files/source/jdlz.c" -lm -o trackroute_test
 * run:
 *   trackroute_test "PC Files/Tracks/TRACKB1001.lzc" [reverse]
 */
#include "jdlz.h"
#include "trackroute.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rd32(const uint8_t* p) {
	uint32_t v;
	memcpy(&v, p, 4);
	return v;
}

static uint32_t bstring_hash(const char* s) {  // bStringHash: h = h * 33 + c from 0xffffffff
	uint32_t h = 0xFFFFFFFFu;
	while (*s)
		h = h * 33 + (uint8_t)*s++;
	return h;
}

// TrackPositionMarkers (chunk 0x34146), as trackpath_test.c reads them.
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

static int route_no(const TrackRoute* r) {
	return r ? r->number : -1;
}

static int pt_index(const TrackRoutePoint* pt) {
	if (!pt)
		return -1;
	return tr_point_index(tr_point_route(pt), pt);
}

static int count_lines(const TrackRoute* r) {
	int n = 0;
	for (int i = 0; i < TR_NUM_LINES; i++)
		n += r->hasLine[i] != 0;
	return n;
}

static void make_car(TrackRouteCar* car, TrackPathCoord* c, const float p[2], unsigned angle, float speed) {
	const double a = angle * M_PI / 32768.0;
	car->pos[0] = p[0];
	car->pos[1] = p[1];
	car->fwd[0] = (float)cos(a);
	car->fwd[1] = (float)sin(a);
	car->vel[0] = car->fwd[0] * speed;
	car->vel[1] = car->fwd[1] * speed;
	car->speed = speed;
	car->carClass = 0;
	tp_coord_reset(c, p);
	car->coord = c;
}

int main(int argc, char** argv) {
	if (argc < 2) {
		fprintf(stderr, "usage: trackroute_test TRACKB.lzc [reverse]\n");
		return 2;
	}
	const int reverse = argc >= 3 ? atoi(argv[2]) : 0;
	FILE* f = fopen(argv[1], "rb");
	if (!f) {
		perror(argv[1]);
		return 1;
	}
	fseek(f, 0, SEEK_END);
	const long len = ftell(f);
	fseek(f, 0, SEEK_SET);
	u8* raw = (u8*)malloc((size_t)len);
	if (fread(raw, 1, (size_t)len, f) != (size_t)len)
		return 1;
	fclose(f);
	u8* d = NULL;
	u32 dl = 0, used = 0;
	if (!jdlz_decompress(raw, (size_t)len, 0, &d, &dl, &used)) {
		fprintf(stderr, "not JDLZ\n");
		return 1;
	}
	if (!tp_load(d, dl)) {
		fprintf(stderr, "no track paths\n");
		return 1;
	}
	tp_set_reverse_track_direction(reverse);
	if (!tr_load(d, dl)) {
		fprintf(stderr, "no track routes\n");
		return 1;
	}
	tr_set_race_parameters(reverse, 0);
	if (!tr_init_track_routes()) {
		fprintf(stderr, "InitTrackRoutes failed\n");
		return 1;
	}
	const TrackRouteManager* m = tr_manager();
	printf("track length %.2f reverse %d: %d racing routes, %d traffic routes, %d signposts, %d intersections, %d "
		   "emitters\n",
		tp_manager()->length, reverse, m->numRacing, m->numTraffic, m->numSignposts, m->numIntersections, m->numEmitters);
	int totalPts = 0;
	for (int t = 0; t < 2; t++) {
		const int n = t ? m->numTraffic : m->numRacing;
		for (int i = 0; i < n; i++) {
			const TrackRoute* r = t ? m->traffic[i] : m->racing[i];
			int posted = 0;
			for (int j = 0; j < r->numPoints; j++)
				posted += tr_point_get_posted_for_racers_forward(&r->points[j]);
			totalPts += r->numPoints;
			const TrackRoutePoint* p0 = &r->points[0];
			const TrackRoutePoint* pn = &r->points[r->numPoints - 1];
			printf("  route %3d %s: %4d points (%4d posted) lines %2d lanes F%d B%d first %8.2f last %8.2f rev %d t5 %d%d"
				   "  (%7.1f %7.1f) .. (%7.1f %7.1f)\n",
				r->number, r->type ? "traffic" : "racing ", r->numPoints, posted, count_lines(r),
				tr_route_has_traffic_lane_data(r, true), tr_route_has_traffic_lane_data(r, false), r->first, r->last,
				r->reversed, r->typeFiveFwd, r->typeFiveBwd, p0->pos[0], p0->pos[1], pn->pos[0], pn->pos[1]);
		}
	}
	printf("  %d points in all\n", totalPts);
	for (int i = 0; i < m->numSignposts && i < 8; i++) {
		const Signpost* s = &m->signposts[i];
		printf("  signpost %2d: dist %8.2f type %d bwd %d route %3d pt %4d -> route %3d pt %4d\n", i, s->dist, s->type,
			s->backwards, s->oldRoute, s->oldPoint, s->newRoute, s->newPoint);
	}
	int sorted = 1;
	for (int i = 1; i < m->numSignposts; i++)
		if (m->signposts[i].dist < m->signposts[i - 1].dist)
			sorted = 0;
	printf("  signposts sorted: %s; GetIndex(length / 2) = %d\n", sorted ? "yes" : "NO",
		tr_signpost_get_index(tp_manager()->length * 0.5f));
	// Every point's signpost references must still name a signpost leaving from it (or onto it).
	int refs = 0, refsOk = 0;
	for (int i = 0; i < TR_MAX_ROUTES; i++) {
		const TrackRoute* r = m->routes[i];
		if (!r)
			continue;
		for (int j = 0; j < r->numPoints; j++)
			for (int k = 0; k < tr_point_get_num_signposts(&r->points[j]); k++) {
				const Signpost* s = tr_point_get_signpost(&r->points[j], k);
				refs++;
				if (s && ((s->oldRoute == r->number && s->oldPoint == j) || (s->newRoute == r->number && s->newPoint == j)))
					refsOk++;
			}
	}
	printf("  point -> signpost references: %d, %d naming their point\n", refs, refsOk);

	find_marks(d, 0, dl, bstring_hash(reverse ? "BackwardStartingPosition" : "ForwardStartingPosition"));
	printf("grid (%d markers):\n", s_nmarks);
	for (int i = 0; i < s_nmarks; i++) {
		const Mark* mk = &s_marks[i];
		TrackPathCoord c;
		TrackRouteCar car;
		make_car(&car, &c, mk->pos, mk->angle, 0.0f);
		// FindClosestPoint over every racing route, plain distance, then FindWhereIAm's flags.
		const TrackRoutePoint* bestPlain = NULL;
		float bestD = 1e9f;
		for (int r = 0; r < m->numRacing; r++) {
			const TrackRoutePoint* pt = tr_route_find_closest_point(m->racing[r], car.pos, 48.0f, 0, c.dist);
			if (pt) {
				const float dx = pt->pos[0] - car.pos[0], dy = pt->pos[1] - car.pos[1];
				const float dd = sqrtf(dx * dx + dy * dy);
				if (dd < bestD) {
					bestD = dd;
					bestPlain = pt;
				}
			}
		}
		TrackRoute* nr = NULL;
		TrackRoutePoint* np = NULL;
		const bool got = tr_get_nearest_route_point(&nr, &np, car.pos, 0,
			TRF_POSTED_RACERS | TRF_TRACK_DISTANCE | TRF_NEAR | TRF_HAS_LANES | TRF_IN_BOUNDS, c.dist);
		TrackRouteLocation loc;
		tr_location_init(&loc, &car);
		tr_location_think(&loc, &car);
		const TrackRoutePoint* lp = tr_location_point(&loc);
		printf("  slot %d (%8.1f %8.1f %6.1f) dist %8.2f: closest route %3d pt %4d (%.2f m); nearest(0x8e4) %s route %3d pt "
			   "%4d; location route %3d pt %4d line %d dir %d oob %.2f\n",
			mk->slot, mk->pos[0], mk->pos[1], mk->pos[2], c.dist, route_no(bestPlain ? tr_point_route(bestPlain) : NULL),
			pt_index(bestPlain), bestD, got ? "yes" : "no", route_no(nr), pt_index(np), route_no(tr_location_route(&loc)),
			pt_index(lp), tr_location_line(&loc), loc.direction, tr_location_amount_out_of_bounds(&loc, &car));
		if (lp && i == 0) {
			float out[3];
			const float side = tr_point_get_forwards_driving_line_offset(lp, 0);
			tr_point_get_forward_position3(lp, out, 0.0f, side);
			const TrackRoutePoint* nx = tr_route_get_relative_point(tr_location_route(&loc), lp, true);
			const TrackRoutePoint* ah = tr_route_find_closest_point_ahead(tr_location_route(&loc), car.pos, c.dist, 50.0f,
				0, false);
			printf("    point: pos (%.2f %.2f %.2f) fwd (%.3f %.3f) width L %.2f R %.2f slopes %.4f %.4f %.4f dist %.2f "
				   "around %.2f lenF %.2f; line 0 offset %.2f -> GetForwardPosition3 (%.2f %.2f %.2f); next pt %d; "
				   "50 m ahead pt %d (around %.2f); within route %d\n",
				lp->pos[0], lp->pos[1], lp->pos[2], lp->fwd[0], lp->fwd[1], lp->widthLeft, lp->widthRight, lp->sideSlope,
				lp->fwdSlope, lp->bwdSlope, lp->dist, tr_point_get_distance_around_track(lp), lp->lenFwd, side, out[0],
				out[1], out[2], pt_index(nx), pt_index(ah), ah ? tr_point_get_distance_around_track(ah) : -1.0f,
				tr_route_distance_is_within_route(tr_location_route(&loc), c.dist));
		}
	}
	// Drive car 0 along its route's points at 30 m/s, a Think every 1/60 s, and log the location.
	if (s_nmarks > 0) {
		TrackPathCoord c;
		TrackRouteCar car;
		make_car(&car, &c, s_marks[0].pos, s_marks[0].angle, 30.0f);
		TrackRouteLocation loc;
		tr_location_init(&loc, &car);
		tr_location_think(&loc, &car);
		TrackRoute* r = tr_location_route(&loc);
		const TrackRoutePoint* pt = tr_location_point(&loc);
		if (r && pt) {
			printf("drive along route %d from point %d:\n", r->number, pt_index(pt));
			float pos[2] = { car.pos[0], car.pos[1] };
			int idx = pt_index(pt), changes = 0, lost = 0;
			int lastRoute = r->number;
			for (int frame = 0; frame < 60 * 120 && idx + 1 < r->numPoints; frame++) {
				const TrackRoutePoint* a = &r->points[idx];
				const TrackRoutePoint* b = &r->points[idx + 1];
				float dx = b->pos[0] - pos[0], dy = b->pos[1] - pos[1];
				float dd = sqrtf(dx * dx + dy * dy);
				float step = 30.0f / 60.0f;
				if (dd <= step) {
					pos[0] = b->pos[0];
					pos[1] = b->pos[1];
					idx++;
				} else {
					pos[0] += dx / dd * step;
					pos[1] += dy / dd * step;
				}
				(void)a;
				car.pos[0] = pos[0];
				car.pos[1] = pos[1];
				if (dd > 0.0f) {
					car.fwd[0] = dx / dd;
					car.fwd[1] = dy / dd;
				}
				car.vel[0] = car.fwd[0] * 30.0f;
				car.vel[1] = car.fwd[1] * 30.0f;
				tp_coord_update(&c, pos);
				tr_location_think(&loc, &car);
				const TrackRoute* lr = tr_location_route(&loc);
				if (!lr)
					lost++;
				else if (lr->number != lastRoute) {
					changes++;
					lastRoute = lr->number;
				}
				if (frame % 600 == 0)
					printf("  t %5.1f s pos (%8.1f %8.1f) dist %8.2f -> route %3d pt %4d line %d (driving pt %d)\n",
						frame / 60.0f, pos[0], pos[1], c.dist, route_no(lr), pt_index(tr_location_point(&loc)),
						tr_location_line(&loc), idx);
			}
			printf("  ended at point %d of %d; %d route changes, %d frames without a route\n", idx, r->numPoints, changes,
				lost);
		}
	}
	printf("MakeDrivingLineNumberBackwards:");
	for (int i = 0; i < TR_NUM_LINES; i++)
		printf(" %d", tr_make_driving_line_number_backwards(i));
	printf("\n");
	tr_free();
	tp_free();
	free(d);
	free(raw);
	return 0;
}
