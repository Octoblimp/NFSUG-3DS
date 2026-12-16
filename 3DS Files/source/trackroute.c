// trackroute -- retail's TrackRouteManager, TrackRoute, TrackRoutePoint and Signpost (Speed.elf,
// world/TrackRoute.cpp) and the human player's place on the routes (RealController,
// TrackedController, DrivingLocation). New for NFSUG-3DS (TASKS.md #62), ported from the GameCube
// build function by function; see trackroute.h and docs/formats/track_routes.md.
//
// Ported: Signpost ctor 0x8003e528, GetNewRoute 0x8003e568, GetNewRoutePoint 0x8003e594,
// GetOldRoutePoint 0x8003e5d0, SetDistances 0x8003e60c, GetIndex 0x8003e690; TrackRoutePoint
// SetSignpostNumber 0x8003e6dc, GetForwardPosition 0x8003e6e8 / 0x8003e760, GetBackwardPosition
// 0x8003e808 / 0x8003e880, GetSignpost 0x8003e928, GetTrafficIntersection 0x8003e950,
// GetDistanceAway 0x8003e988 / 0x8003ea58, GetNumSignposts 0x8003ea94, IsPosted 0x8003eac4,
// IsPostedBackwards 0x8003eb34, IsPostedAtAll 0x8003eba4, IsPostedAtAllBackwards 0x8003ec0c,
// GetDistanceAroundTrackBackwards 0x8003ec74, GetDistanceAroundTrack 0x8003ec88,
// GetForwardsDrivingLineOffset 0x8003ecc0, GetPostedFor* 0x8025efe0..0x8025f064, GetBits 0x8025f090,
// GetAmountOutOfBounds 0x8025f474, GetTrafficIntersectionNumber 0x802632b4; TrackRoute
// GetRelativePoint 0x8003edd0, FindClosestPoint 0x8003ee4c, FindClosestPointAheadAtLeastThisFarAway
// 0x8003f0a4, HasTrafficLaneData 0x8003f1f4, SetFirstAndLast 0x8003f238, DistanceIsWithinRoute
// 0x8003f390; TrackRouteManager ctor 0x8003f3f4, AddRoute 0x8003f4d8, Loader 0x8003f534, Unloader
// 0x8003f9b4; LoaderTrackRoutes 0x8003fcc4, UnloaderTrackRoutes 0x80040398, HeapSort 0x80040450,
// CompareSignposts 0x800405ec, InitTrackRoutes 0x80040604; GetNearestRoutePoint 0x80058df8,
// GetNearestTrafficLane 0x80059f3c, IsForwardsDrivingLine 0x8005a0e0, IsForwardsTrafficLane
// 0x8005a0f0, IsTrafficLane 0x8005a104, DrivingLineNumberIsForwards 0x8005a118,
// MakeDrivingLineNumberBackwards 0x8005a178; DrivingLocation Clear 0x8025f4d4, SetRoute 0x801ae980,
// IsClear 0x801ae9b8, GetRoute 0x8025f4ec, GetRoutePoint 0x8025f4f4; TrackedController ctor
// 0x801aec54, Think 0x801aece8, SetCurrentRoute 0x801aee14, GetCurrentRoute 0x801aee34,
// FindWhereIAm 0x801aee64, GetAmountOutOfBounds 0x801af058, GetCurrentRoutePoint 0x801af108;
// RealController ctor 0x801af120, GetPlayerDrivingLineNumber 0x801af328, Think 0x801af3b0 (its
// route part), UpdateFuturePoints 0x801af63c (its FindWhereIAm branch),
// GetDirectionWithRespectToTrack 0x801afae4, GetCurrentRoute 0x801afbc4, GetCurrentRoutePoint
// 0x801afbcc, GetCurrentDrivingLineNumber 0x801afbd4.
//
// PORT: the PC data is little-endian, so the loader's swaps are left out. Fused multiply-adds are
// written as a multiply then an add, in retail's order; distances keep retail's frsqrte + two
// Newton steps, starting from 1/sqrtf (as trackpath.c). The race direction and the drag-race test
// are set by tr_set_race_parameters (retail: TheRaceParameters +0xc, +0x60 and bIsDragRace).
// NFSUG-3DS: the route lists are arrays in TrackRouteManager, not links in the records (a file's
// 4-byte slot cannot hold a host pointer); retail's crashes on bad data (route numbers past 127,
// records past the chunk, signpost indices past the array, misaligned records) are refusals here.
// RealController's FuturePoints and sticky signpost decisions pick the player's route point (see
// tr_location_think). Left out: DoPointerSnapshot 0x8003fa24..0x8003fbac and
// DrivingLocation::DoSnapshot (replays), the TrafficIntersection and CrossTrafficEmitter records
// (loaded; traffic.c reads the emitters), the route editor stubs 0x80040898..0x800408b8.
#include "trackroute.h"
#include "futurepoints.h"
#include "trafficinter.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define CHUNK_ROUTES 0x00034121u
#define CHUNK_SIGNPOSTS 0x00034122u
#define CHUNK_INTERSECTIONS 0x00034123u
#define CHUNK_EMITTERS 0x00034124u

#define ROUTE_HEADER 0x27c
#define POINT_SIZE 0x88
#define SIGNPOST_SIZE 0x20
#define INTERSECTION_SIZE 0x170
#define EMITTER_SIZE 0x108

_Static_assert(sizeof(TrackRoutePoint) == POINT_SIZE, "TrackRoutePoint is 0x88 bytes");
_Static_assert(offsetof(TrackRoutePoint, lineOffset) == 0x3c, "TrackRoutePoint +0x3c");
_Static_assert(offsetof(TrackRoutePoint, lineSpeed) == 0x6a, "TrackRoutePoint +0x6a");
_Static_assert(offsetof(TrackRoutePoint, signpost) == 0x81, "TrackRoutePoint +0x81");
_Static_assert(offsetof(TrackRoutePoint, bits) == 0x84, "TrackRoutePoint +0x84");
_Static_assert(sizeof(TrackRouteLineInfo) == 0x34, "TrackRouteLineInfo is 0x34 bytes");
_Static_assert(offsetof(TrackRoute, first) == 0x18, "TrackRoute +0x18");
_Static_assert(offsetof(TrackRoute, lineInfo) == 0x38, "TrackRoute +0x38");
_Static_assert(offsetof(TrackRoute, lineInfo10) == 0x240, "TrackRoute +0x240");
_Static_assert(offsetof(TrackRoute, hasLine) == 0x265, "TrackRoute +0x265");
_Static_assert(offsetof(TrackRoute, points) == ROUTE_HEADER, "TrackRoute's points at +0x27c");
_Static_assert(sizeof(Signpost) == SIGNPOST_SIZE, "Signpost is 0x20 bytes");

static TrackRouteManager s_trm;  // TheTrackRouteManager
static bool s_loaded;
static int s_raceDirection;      // TheRaceParameters +0xc
static int s_dragRace;           // TheRaceParameters +0x60 || bIsDragRace

static uint32_t rd32(const uint8_t* p) {
	uint32_t v;
	memcpy(&v, p, 4);
	return v;
}

// The distance idiom: d2 > 5e-11 ? d2 x rsqrt(d2) : 0, rsqrt refined by two Newton steps.
static float newton_sqrt(float d2) {
	if (!(d2 > 5e-11f))
		return 0.0f;
	float r = 1.0f / sqrtf(d2);
	r = (1.0f - d2 * (r * r)) * (r * 0.5f) + r;
	r = (1.0f - d2 * (r * r)) * (r * 0.5f) + r;
	return r * d2;
}

// fctiwz: toward zero, saturating (NaN gives 0x80000000).
static int fctiwz(float f) {
	if (f >= 2147483647.0f)
		return 0x7fffffff;
	if (f > -2147483648.0f)
		return (int)f;
	return (int)0x80000000u;
}

// The point's lateral offset of p: (p - pt) . (d.y, -d.x), to the right of direction d.
static float lateral(const float p[2], const TrackRoutePoint* pt, const float d[2]) {
	return (p[0] - pt->pos[0]) * d[1] - (p[1] - pt->pos[1]) * d[0];
}

void tr_set_race_parameters(int direction, int dragRace) {
	s_raceDirection = direction;
	s_dragRace = dragRace;
}

// ---- loading ----

// TrackRouteManager::AddRoute 0x8003f4d8: into the table by number, onto the list by type.
static void add_route(TrackRoute* r) {
	s_trm.routes[r->number] = r;
	if (r->type == TR_TYPE_RACING)
		s_trm.racing[s_trm.numRacing++] = r;
	else if (r->type == TR_TYPE_TRAFFIC)
		s_trm.traffic[s_trm.numTraffic++] = r;
}

// TrackRouteManager::Loader 0x8003f534 on chunk 0x34121's data d[0, sz): the routes back to back.
static bool load_routes(uint8_t* d, uint32_t sz) {
	if (((uintptr_t)d & 3) != 0)
		return false;  // NFSUG-3DS: the records are read in place
	uint32_t a = 0;
	while (a < sz) {
		if (a + ROUTE_HEADER > sz)
			return false;
		TrackRoute* r = (TrackRoute*)(d + a);
		if (r->numPoints < 0 || r->numPoints > TR_MAX_POINTS || r->number < 0 || r->number >= TR_MAX_ROUTES)
			return false;  // NFSUG-3DS: retail writes past its table
		const uint32_t size = ROUTE_HEADER + (uint32_t)r->numPoints * POINT_SIZE;
		if (a + size > sz)
			return false;
		if (s_trm.numRacing >= TR_MAX_ROUTES || s_trm.numTraffic >= TR_MAX_ROUTES)
			return false;
		add_route(r);
		a += size;
	}
	return true;
}

// LoaderTrackRoutes 0x8003fcc4 on one chunk (data d, size sz).
static bool load_chunk(uint32_t id, uint8_t* d, uint32_t sz) {
	switch (id) {
	case CHUNK_ROUTES:
		return load_routes(d, sz);
	case CHUNK_SIGNPOSTS:
		if (((uintptr_t)d & 3) != 0)
			return false;
		s_trm.signposts = (Signpost*)d;
		s_trm.numSignposts = (int)(sz >> 5);
		return true;
	case CHUNK_INTERSECTIONS:
		// NFSUG-3DS: read in place (trafficinter.c), so a misaligned array is left out.
		if (((uintptr_t)d & 3) != 0)
			return true;
		s_trm.intersections = d;
		s_trm.numIntersections = (int)(sz / INTERSECTION_SIZE);
		return true;
	case CHUNK_EMITTERS:
		// NFSUG-3DS: a misaligned array is left out (no cross traffic) rather than read unaligned.
		if (((uintptr_t)d & 3) != 0)
			return true;
		s_trm.emitters = (CrossTrafficEmitter*)d;
		s_trm.numEmitters = (int)(sz / EMITTER_SIZE);
		return true;
	}
	return true;
}

static bool walk(uint8_t* d, uint32_t a, uint32_t b) {
	while (a + 8 <= b) {
		const uint32_t id = rd32(d + a), sz = rd32(d + a + 4);
		if (a + 8 + sz > b)
			return false;
		if (id >= CHUNK_ROUTES && id <= CHUNK_EMITTERS) {
			if (!load_chunk(id, d + a + 8, sz))
				return false;
		} else if ((id & 0x80000000u) && !walk(d, a + 8, a + 8 + sz)) {
			return false;
		}
		a += 8 + sz;
	}
	return true;
}

bool tr_load(uint8_t* trackb, uint32_t len) {
	tr_free();
	if (!trackb)
		return false;
	if (!walk(trackb, 0, len) || s_trm.numRacing + s_trm.numTraffic == 0) {
		tr_free();
		return false;
	}
	s_loaded = true;
	tint_reset_all();
	return true;
}

// UnloaderTrackRoutes 0x80040398 (and TrackRouteManager::Unloader 0x8003f9b4).
void tr_free(void) {
	memset(&s_trm, 0, sizeof(s_trm));
	s_loaded = false;
}

bool tr_ready(void) {
	return s_loaded;
}

TrackRouteManager* tr_manager(void) {
	return &s_trm;
}

TrackRoute* tr_get_route(int number) {
	if (number < 0 || number >= TR_MAX_ROUTES)
		return NULL;  // retail: GetNewRoute's `(int)n < 0 ? 0 : routes[n]`, unchecked above
	return s_trm.routes[number];
}

// TrackRoute::SetFirstAndLast 0x8003f238: a TrackPathCoordinate carried along the points from the
// first; the distances of points 1.. kept as (min, max) in one of two sets, switching sets when
// the distance jumps by more than half the track (the start line). The first point's own distance
// is not counted, as retail.
static void set_first_and_last(TrackRoute* r) {
	const float len = tp_manager()->length;
	const float jump = len * 0.5f;
	float mm[2][2] = { { len, 0.0f }, { len, 0.0f } };  // [set] = (min, max)
	TrackPathCoord c;
	tp_coord_init(&c);
	int set = 0;
	bool wrapped = false;
	tp_coord_update(&c, r->points[0].pos);
	float prev = c.dist;
	for (int i = 1; i < r->numPoints; i++) {
		tp_coord_update(&c, r->points[i].pos);
		const float d = c.dist;
		if (fabsf(d - prev) > jump) {
			wrapped = true;
			set ^= 1;
		}
		prev = d;
		if (d > mm[set][1])
			mm[set][1] = d;
		if (d < mm[set][0])
			mm[set][0] = d;
	}
	if (wrapped) {
		r->first = mm[0][0] - mm[1][0] >= 0.0f ? mm[0][0] : mm[1][0];
		r->last = mm[0][1] - mm[1][1] >= 0.0f ? mm[1][1] : mm[0][1];
	} else {
		r->first = mm[0][0];
		r->last = mm[0][1];
	}
}

// Signpost::SetDistances 0x8003e60c: one TrackPathCoordinate carried through every signpost's old
// point.
static void set_signpost_distances(void) {
	TrackPathCoord c;
	tp_coord_init(&c);
	for (int i = 0; i < s_trm.numSignposts; i++) {
		Signpost* s = &s_trm.signposts[i];
		const TrackRoutePoint* old = tr_signpost_get_old_route_point(s);
		if (!old)
			continue;  // NFSUG-3DS: retail reads NULL + ...
		tp_coord_update(&c, old->pos);
		s->dist = c.dist;
	}
}

// HeapSort 0x80040450: Numerical Recipes' heapsort over n records of `size` bytes, compare < 0
// meaning a before b.
static void heap_sort(void* base, int n, int size, float (*compare)(const void*, const void*)) {
	if (n < 2)
		return;
	uint8_t* b = (uint8_t*)base;
	uint8_t* tmp = (uint8_t*)malloc((size_t)size);
	if (!tmp)
		return;
	int l = n / 2 + 1;
	int ir = n;
	for (;;) {
		if (l < 2) {
			ir--;
			memcpy(tmp, b + ir * size, (size_t)size);
			memcpy(b + ir * size, b, (size_t)size);
			if (ir == 1) {
				memcpy(b, tmp, (size_t)size);
				free(tmp);
				return;
			}
		} else {
			l--;
			memcpy(tmp, b + (l - 1) * size, (size_t)size);
		}
		int i = l, j = l * 2;
		while (j <= ir) {
			int k = j;
			if (j < ir && compare(b + (j - 1) * size, b + j * size) < 0.0f)
				k = j + 1;
			if (compare(tmp, b + (k - 1) * size) >= 0.0f) {
				j = ir + 1;
			} else {
				j = k * 2;
				memcpy(b + (i - 1) * size, b + (k - 1) * size, (size_t)size);
				i = k;
			}
		}
		memcpy(b + (i - 1) * size, tmp, (size_t)size);
	}
}

typedef struct {
	Signpost* s;
	int index;
} SignpostRef;

// CompareSignposts 0x800405ec.
static float compare_signposts(const void* a, const void* b) {
	return ((const SignpostRef*)a)->s->dist - ((const SignpostRef*)b)->s->dist;
}

bool tr_init_track_routes(void) {
	if (!s_loaded || !tp_ready())
		return false;  // NFSUG-3DS: retail runs on the track path regardless
	// A type-5 signpost marks the route it leads onto, by direction.
	for (int i = 0; i < s_trm.numSignposts; i++) {
		const Signpost* s = &s_trm.signposts[i];
		if (s->type != 5)
			continue;
		TrackRoute* r = tr_signpost_get_new_route(s);
		if (!r)
			continue;  // NFSUG-3DS: retail writes through NULL
		if (s->backwards == 1)
			r->typeFiveBwd = 1;
		else
			r->typeFiveFwd = 1;
	}
	for (int i = 0; i < TR_MAX_ROUTES; i++)
		if (s_trm.routes[i] && s_trm.routes[i]->numPoints > 0)  // NFSUG-3DS: retail reads point 0
			set_first_and_last(s_trm.routes[i]);
	set_signpost_distances();
	// Sort the signposts by distance and renumber the points' references to match.
	const int n = s_trm.numSignposts;
	if (n <= 0)
		return true;
	SignpostRef* refs = (SignpostRef*)malloc((size_t)n * sizeof(SignpostRef));
	Signpost* sorted = (Signpost*)malloc((size_t)n * sizeof(Signpost));
	uint8_t* rank = (uint8_t*)malloc((size_t)n);
	if (!refs || !sorted || !rank) {
		free(refs);
		free(sorted);
		free(rank);
		return false;
	}
	for (int i = 0; i < n; i++) {
		refs[i].index = i;
		refs[i].s = &s_trm.signposts[i];
	}
	heap_sort(refs, n, (int)sizeof(SignpostRef), compare_signposts);
	for (int i = 0; i < n; i++)
		rank[refs[i].index] = (uint8_t)i;  // retail: a char[260]
	for (int i = 0; i < TR_MAX_ROUTES; i++) {
		TrackRoute* r = s_trm.routes[i];
		if (!r)
			continue;
		for (int j = 0; j < r->numPoints; j++) {
			TrackRoutePoint* pt = &r->points[j];
			for (int k = 0; k < 2; k++) {
				const unsigned sp = pt->signpost[k];
				if (sp != 0xff && (int)sp < n)  // NFSUG-3DS: retail reads its array's junk past n
					pt->signpost[k] = rank[sp];  // SetSignpostNumber 0x8003e6dc
			}
		}
	}
	for (int i = 0; i < n; i++)
		memcpy(&sorted[i], refs[i].s, sizeof(Signpost));
	memcpy(s_trm.signposts, sorted, (size_t)n * sizeof(Signpost));
	free(refs);
	free(sorted);
	free(rank);
	return true;
}

// ---- TrackRoutePoint ----

TrackRoute* tr_point_route(const TrackRoutePoint* pt) {
	return pt ? s_trm.routes[pt->route & 0x7f] : NULL;  // NFSUG-3DS: masked to the table
}

int tr_point_index(const TrackRoute* r, const TrackRoutePoint* pt) {
	return (int)(pt - r->points);
}

uint32_t tr_point_get_bits(const TrackRoutePoint* pt, int word, int shift, int n) {
	(void)word;  // retail: (&bits)[word]; the point has one word
	return (pt->bits >> (shift & 31)) & ~(0xffffffffu << (n & 31));
}

// bScaleAdd 0x8016bc80 / 0x8016bca8: out = a + b x s.
void tr_point_get_forward_position2(const TrackRoutePoint* pt, float out[2], float along, float side) {
	const float right[2] = { pt->fwd[1], -pt->fwd[0] };
	out[0] = right[0] * side + pt->pos[0];
	out[1] = right[1] * side + pt->pos[1];
	out[0] = pt->fwd[0] * along + out[0];
	out[1] = pt->fwd[1] * along + out[1];
}

void tr_point_get_forward_position3(const TrackRoutePoint* pt, float out[3], float along, float side) {
	const float right[3] = { pt->fwd[1], -pt->fwd[0], pt->sideSlope };
	const float dir[3] = { pt->fwd[0], pt->fwd[1], pt->fwdSlope };
	for (int i = 0; i < 3; i++)
		out[i] = right[i] * side + pt->pos[i];
	for (int i = 0; i < 3; i++)
		out[i] = dir[i] * along + out[i];
}

void tr_point_get_backward_position2(const TrackRoutePoint* pt, float out[2], float along, float side) {
	const float right[2] = { pt->bwd[1], -pt->bwd[0] };
	out[0] = right[0] * side + pt->pos[0];
	out[1] = right[1] * side + pt->pos[1];
	out[0] = pt->bwd[0] * along + out[0];
	out[1] = pt->bwd[1] * along + out[1];
}

void tr_point_get_backward_position3(const TrackRoutePoint* pt, float out[3], float along, float side) {
	const float right[3] = { pt->bwd[1], -pt->bwd[0], -pt->sideSlope };
	const float dir[3] = { pt->bwd[0], pt->bwd[1], pt->bwdSlope };
	for (int i = 0; i < 3; i++)
		out[i] = right[i] * side + pt->pos[i];
	for (int i = 0; i < 3; i++)
		out[i] = dir[i] * along + out[i];
}

Signpost* tr_point_get_signpost(const TrackRoutePoint* pt, int i) {
	const unsigned n = pt->signpost[i];
	if (n == 0xff)
		return NULL;
	if ((int)n >= s_trm.numSignposts)
		return NULL;  // NFSUG-3DS
	return &s_trm.signposts[n];
}

int tr_point_get_num_signposts(const TrackRoutePoint* pt) {
	int n = 0;
	while (n < 2 && pt->signpost[n] != 0xff)
		n++;
	return n;
}

int tr_point_get_traffic_intersection_number(const TrackRoutePoint* pt) {
	return (int)tr_point_get_bits(pt, 0, 0x14, 5);
}

const uint8_t* tr_point_get_traffic_intersection(const TrackRoutePoint* pt) {
	const int n = tr_point_get_traffic_intersection_number(pt);
	if (n >= s_trm.numIntersections)
		return NULL;  // NFSUG-3DS
	return s_trm.intersections + n * INTERSECTION_SIZE;
}

float tr_point_get_distance_away_pos(const TrackRoutePoint* pt, const float pos[2], float dist) {
	const float dy = pt->pos[1] - pos[1], dx = pt->pos[0] - pos[0];
	const float d = newton_sqrt(dx * dx + dy * dy);
	const float t = fabsf(tp_compare_distances(tr_point_get_distance_around_track(pt), dist)) - 24.0f;
	return d - t >= 0.0f ? d : t;  // fsel
}

float tr_point_get_distance_away(const TrackRoutePoint* pt, float dist) {
	return tp_compare_distances(tr_point_get_distance_around_track(pt), dist);
}

bool tr_point_is_posted(const TrackRoutePoint* pt, int type) {
	switch (type) {
	case TR_POSTED_RACERS:
		return tr_point_get_bits(pt, 0, 6, 1) != 0;
	case TR_POSTED_TRAFFIC:
		return tr_point_get_bits(pt, 0, 0x19, 1) != 0;
	case TR_POSTED_PLAYERS:
		return tr_point_get_bits(pt, 0, 0x1b, 1) != 0;
	}
	return false;
}

bool tr_point_is_posted_backwards(const TrackRoutePoint* pt, int type) {
	switch (type) {
	case TR_POSTED_RACERS:
		return tr_point_get_bits(pt, 0, 0x13, 1) != 0;
	case TR_POSTED_TRAFFIC:
		return tr_point_get_bits(pt, 0, 0x1a, 1) != 0;
	case TR_POSTED_PLAYERS:
		return tr_point_get_bits(pt, 0, 0x1c, 1) != 0;
	}
	return false;
}

bool tr_point_is_posted_at_all(const TrackRoutePoint* pt) {
	for (int t = 0; t <= 2; t++)
		if (tr_point_is_posted(pt, t))
			return true;
	return false;
}

bool tr_point_is_posted_at_all_backwards(const TrackRoutePoint* pt) {
	for (int t = 0; t <= 2; t++)
		if (tr_point_is_posted_backwards(pt, t))
			return true;
	return false;
}

bool tr_point_get_posted_for_racers_forward(const TrackRoutePoint* pt) {
	return tr_point_get_bits(pt, 0, 6, 1) != 0;
}

bool tr_point_get_posted_for_traffic_forward(const TrackRoutePoint* pt) {
	return tr_point_get_bits(pt, 0, 0x19, 1) != 0;
}

bool tr_point_get_posted_for_traffic_backward(const TrackRoutePoint* pt) {
	return tr_point_get_bits(pt, 0, 0x1a, 1) != 0;
}

bool tr_point_get_posted_for_players_forward(const TrackRoutePoint* pt) {
	return tr_point_get_bits(pt, 0, 0x1b, 1) != 0;
}

float tr_point_get_distance_around_track_backwards(const TrackRoutePoint* pt) {
	return tp_manager()->length - pt->dist;
}

float tr_point_get_distance_around_track(const TrackRoutePoint* pt) {
	if (tp_manager()->reverse == 0)
		return pt->dist;
	return tr_point_get_distance_around_track_backwards(pt);
}

float tr_point_get_forwards_driving_line_offset(const TrackRoutePoint* pt, int line) {
	const float off = (float)pt->lineOffset[line] * (1.0f / 256.0f);
	if (tr_is_forwards_traffic_lane(line) || tr_is_forwards_driving_line(line))
		return off;
	float p[2];
	tr_point_get_backward_position2(pt, p, 0.0f, off);
	return (p[0] - pt->pos[0]) * pt->fwd[1] - (p[1] - pt->pos[1]) * pt->fwd[0];
}

float tr_point_get_amount_out_of_bounds(const TrackRoutePoint* pt, float lat, int backwards) {
	if (backwards != 0) {
		if (lat < 0.0f)
			return -(lat + pt->widthRight);
		return lat - pt->widthLeft;
	}
	if (0.0f < lat)
		return lat - pt->widthRight;
	return -(lat + pt->widthLeft);
}

// ---- TrackRoute ----

TrackRoutePoint* tr_route_get_relative_point(TrackRoute* r, const TrackRoutePoint* pt, bool forwards) {
	const int i = tr_point_index(r, pt);
	if (!forwards)
		return i != 0 ? &r->points[i - 1] : NULL;
	return i + 1 < r->numPoints ? &r->points[i + 1] : NULL;
}

// bBoundingBoxIsInside(bVector2, bVector2, bVector2, f) 0x8016bf50.
static bool bbox_inside(const float mn[2], const float mx[2], const float p[2], float m) {
	return mn[0] - m <= p[0] && p[0] <= mx[0] + m && mn[1] - m <= p[1] && p[1] <= mx[1] + m;
}

TrackRoutePoint* tr_route_find_closest_point(TrackRoute* r, const float pos[2], float maxDist, int flags, float dist) {
	if (!bbox_inside(r->bbMin, r->bbMax, pos, maxDist))
		return NULL;
	TrackRoutePoint* best = NULL;
	float bestD = maxDist;
	for (int i = 0; i < r->numPoints; i++) {
		TrackRoutePoint* pt = &r->points[i];
		float d;
		if (flags & TRF_TRACK_DISTANCE) {
			d = tr_point_get_distance_away_pos(pt, pos, dist);
		} else {
			const float dy = pt->pos[1] - pos[1], dx = pt->pos[0] - pos[0];
			d = newton_sqrt(dx * dx + dy * dy);
		}
		// How far the point is ahead of pos along its forward heading.
		const float ahead = -((pos[0] - pt->pos[0]) * pt->fwd[0] + (pos[1] - pt->pos[1]) * pt->fwd[1]);
		if (((flags & TRF_AHEAD) == 0 || ahead > 0.1f) && ((flags & TRF_BEHIND) == 0 || ahead < 0.1f) && d < bestD &&
			((flags & TRF_POSTED_RACERS) == 0 || tr_point_get_posted_for_racers_forward(pt)) &&
			((flags & TRF_POSTED_TRAFFIC) == 0 || tr_point_get_posted_for_traffic_forward(pt)) &&
			((flags & TRF_POSTED_PLAYERS) == 0 || tr_point_get_posted_for_players_forward(pt))) {
			best = pt;
			bestD = d;
		}
		const int skip = fctiwz(d / 24.0f) - 2;
		if (skip > 0)
			i += skip;
	}
	return best;
}

TrackRoutePoint* tr_route_find_closest_point_ahead(TrackRoute* r, const float* pos, float dist, float minDist, int unused,
	bool unused2) {
	(void)unused;
	(void)unused2;
	TrackRoutePoint* best = NULL;
	float bestD = 999999.0f;
	for (int i = 0; i < r->numPoints; i++) {
		TrackRoutePoint* pt = &r->points[i];
		const float away = pos ? tr_point_get_distance_away_pos(pt, pos, dist) : tr_point_get_distance_away(pt, dist);
		const float d = away - minDist;
		const float cmp = tp_compare_distances(tr_point_get_distance_around_track(pt), dist);
		if (d >= 0.0f && d < bestD && cmp > 0.0f) {
			best = pt;
			bestD = d;
		}
		const int skip = fctiwz(d / 24.0f) - 2;
		if (skip > 0)
			i += skip;
	}
	return best;
}

bool tr_route_has_traffic_lane_data(const TrackRoute* r, bool forwards) {
	const int first = forwards ? TR_LINE_TRAFFIC_FWD : TR_LINE_TRAFFIC_BWD;
	for (int i = 0; i < 6; i++)
		if (r->hasLine[first + i] != 0)
			return true;
	return false;
}

bool tr_route_distance_is_within_route(const TrackRoute* r, float dist) {
	const float first = r->first, last = r->last;
	if (last <= first)  // crossing the start line
		return !(dist < first && last < dist);
	if (dist < first)
		return false;
	if (last < dist)
		return false;
	return true;
}

// ---- Signpost ----

TrackRoute* tr_signpost_get_new_route(const Signpost* s) {
	return s_trm.routes[s->newRoute & 0x7f];  // NFSUG-3DS: masked to the table
}

TrackRoutePoint* tr_signpost_get_new_route_point(const Signpost* s) {
	TrackRoute* r = tr_signpost_get_new_route(s);
	if (!r || s->newPoint >= r->numPoints)
		return NULL;  // NFSUG-3DS: retail adds to NULL / reads past the route
	return &r->points[s->newPoint];
}

TrackRoutePoint* tr_signpost_get_old_route_point(const Signpost* s) {
	TrackRoute* r = s_trm.routes[s->oldRoute & 0x7f];
	if (!r || s->oldPoint >= r->numPoints)
		return NULL;  // NFSUG-3DS
	return &r->points[s->oldPoint];
}

int tr_signpost_get_index(float dist) {
	const int n = s_trm.numSignposts;
	for (int i = 0; i < n; i++)
		if (!(s_trm.signposts[i].dist < dist))
			return i;
	return 0;
}

// ---- driving lines ----

bool tr_is_forwards_driving_line(int line) {
	return (unsigned)line < 5u;
}

bool tr_is_forwards_traffic_lane(int line) {
	return (unsigned)(line - 11) < 6u;
}

bool tr_is_traffic_lane(int line) {
	return (unsigned)(line - 11) < 12u;
}

bool tr_driving_line_number_is_forwards(int line) {
	return tr_is_forwards_driving_line(line) || tr_is_forwards_traffic_lane(line);
}

int tr_make_driving_line_number_backwards(int line) {
	if (line < 5)
		return line + 5;
	if (line < 11)
		return line;
	if (16 < line)
		return line;
	return line + 6;
}

int tr_get_nearest_traffic_lane(const float pos[2], const TrackRoutePoint* pt, int direction, int lo, int hi) {
	if (!pt)
		return -1;
	int first;
	float lat;
	if (direction == 0) {
		first = TR_LINE_TRAFFIC_FWD;
		lat = lateral(pos, pt, pt->fwd);
	} else {
		first = TR_LINE_TRAFFIC_BWD;
		lat = lateral(pos, pt, pt->bwd);
		if (lo != 0xff)
			lo += 6;
		if (hi != 0xff)
			hi += 6;
	}
	const bool all = lo == 0xff || hi == 0xff;
	const TrackRoute* r = tr_point_route(pt);
	int best = -1;
	float bestD = 9e9f;
	for (int line = first; line < first + 6; line++) {
		if (!r || r->hasLine[line] == 0)
			continue;
		if (!(all || line < lo || hi < line))
			continue;
		const float d = fabsf((float)pt->lineOffset[line] * (1.0f / 256.0f) - lat);
		if (d < bestD) {
			best = line;
			bestD = d;
		}
	}
	if (best != -1 && direction == 1)
		best -= 6;
	return best;
}

bool tr_get_nearest_route_point(TrackRoute** route, TrackRoutePoint** point, const float pos[2], int routesToSearch,
	int flags, float dist) {
	TrackRoutePoint* bestPt = NULL;
	TrackRoute* bestRoute = NULL;
	bool laneCheck = false;
	bool forwards = s_raceDirection == 0;
	if (routesToSearch != 0 && routesToSearch != 1) {
		laneCheck = true;
		if (routesToSearch == 3)
			forwards = !forwards;
	}
	float bestD = (flags & TRF_NEAR) ? 48.0f : 999999.0f;
	for (int i = 0; i < s_trm.numRacing; i++) {
		TrackRoute* r = s_trm.racing[i];
		if (laneCheck && !tr_route_has_traffic_lane_data(r, forwards))
			continue;
		if ((flags & TRF_HAS_LANES) && !tr_route_has_traffic_lane_data(r, forwards))
			continue;
		if ((flags & TRF_NO_LANES) && tr_route_has_traffic_lane_data(r, forwards))
			continue;
		TrackRoutePoint* pt = tr_route_find_closest_point(r, pos, bestD, flags, dist);
		if (!pt)
			continue;
		float d;
		if (flags & TRF_TRACK_DISTANCE) {
			d = tr_point_get_distance_away_pos(pt, pos, dist);
		} else {
			const float dy = pt->pos[1] - pos[1], dx = pt->pos[0] - pos[0];
			d = newton_sqrt(dx * dx + dy * dy);
		}
		bool ok = true;
		if (flags & TRF_IN_BOUNDS) {
			float oob;
			if (!forwards) {
				const float lat = lateral(pos, pt, pt->bwd);
				if (0.0f <= lat)
					oob = lat - pt->widthLeft;
				else
					oob = -(lat + pt->widthRight);
			} else {
				oob = tr_point_get_amount_out_of_bounds(pt, lateral(pos, pt, pt->fwd), 0);
			}
			ok = oob < 0.0f;
		}
		if (ok && d < bestD) {
			bestRoute = r;
			bestPt = pt;
			bestD = d;
		}
	}
	if (!bestRoute || !bestPt)
		return false;
	*point = bestPt;
	*route = bestRoute;
	return true;
}

// ---- the player's place ----

static void dl_clear(DrivingLocation* dl) {  // Clear 0x8025f4d4
	dl->point = NULL;
	dl->line = -1;
	dl->route = NULL;
}

static void dl_set_route(DrivingLocation* dl, TrackRoute* r, TrackRoutePoint* pt, int line) {  // 0x801ae980
	dl->route = r;
	dl->point = pt;
	dl->line = line;
}

// TrackedController::GetCurrentRoute 0x801aee34.
static TrackRoute* tracked_current_route(const TrackRouteLocation* loc) {
	return loc->point ? tr_point_route(loc->point) : NULL;
}

int tr_location_direction(const TrackRouteCar* car) {
	float h[2];
	if (car->speed * 2.237f <= 10.0f) {
		h[0] = car->fwd[0];
		h[1] = car->fwd[1];
	} else {
		h[0] = car->vel[0];
		h[1] = car->vel[1];
	}
	int dir = s_raceDirection;
	if (h[0] * car->coord->dir[0] + h[1] * car->coord->dir[1] <= 0.0f)
		dir = s_raceDirection == 0;
	return dir;
}

// ---- CarController's sticky signpost decisions, for RealController ----

// ClearStickyDecisions 0x8005be50.
static void clear_sticky_decisions(TrackRouteLocation* loc) {
	for (int i = 0; i < 8; i++)
		loc->sticky[i] &= 0x7fffffffu;
}

// DoStickyDecisions 0x8005bd4c: forget a decision 10 m (DAT_8026df98) behind the car.
static void do_sticky_decisions(TrackRouteLocation* loc, const TrackRouteCar* car, int dir) {
	const Signpost* sps = tr_manager()->signposts;
	for (int i = 0; i < 8; i++) {
		if (!(loc->sticky[i] & 0x80000000u))
			continue;
		float d = tp_compare_distances(sps[(loc->sticky[i] >> 22) & 0xff].dist, car->coord->dist);
		if (dir != s_raceDirection)
			d = -d;
		if (d < -10.0f)
			loc->sticky[i] &= 0x7fffffffu;
	}
}

// CarController::SignPostDecision 0x8005bbe0 with RealController's WantToTakeSignpost 0x801afb9c
// (types 8 and 2) and its empty DealWithTakingFutureSignpost 0x801afbbc.
static bool player_sign_post_decision(void* user, const Signpost* sp) {
	TrackRouteLocation* loc = user;
	const int idx = (int)(sp - tr_manager()->signposts);
	if ((loc->direction == 1) != (sp->backwards == 1) || sp->type == 3)
		return false;
	for (int i = 0; i < 8; i++) {
		const uint32_t v = loc->sticky[i];
		if ((v & 0x80000000u) && (int)((v >> 22) & 0xff) == idx)
			return (v & 0x40000000u) != 0;
	}
	const bool r = sp->type == 8 || sp->type == 2;
	if (sp->type != 9)
		for (int k = 0; k < 8; k++)  // GetStickyIndex 0x8005be08: the first free entry
			if (!(loc->sticky[k] & 0x80000000u)) {
				loc->sticky[k] = (uint32_t)idx << 22 | (uint32_t)(r & 1) << 30 | (loc->sticky[k] & 0x803fffffu) |
				                 0x80000000u;
				break;
			}
	return r;
}

void tr_location_find_where_i_am(TrackRouteLocation* loc, const TrackRouteCar* car, bool racing) {
	const float dist = car->coord->dist;
	bool found = false;
	if (loc->point) {
		TrackRoute* r = tracked_current_route(loc);
		loc->point = r ? tr_route_find_closest_point(r, car->pos, 24.0f, TRF_POSTED_RACERS | TRF_TRACK_DISTANCE, dist)
					   : NULL;
		if (loc->point) {
			const TrackRoutePoint* pt = loc->point;
			float oob;
			if (tr_location_direction(car) == 0) {
				const float lat = lateral(car->pos, pt, pt->fwd);
				if (lat <= 0.0f)
					oob = -(lat + pt->widthLeft);
				else
					oob = lat - pt->widthRight;
			} else {
				const float lat = lateral(car->pos, pt, pt->bwd);
				if (0.0f <= lat)
					oob = lat - pt->widthLeft;
				else
					oob = -(lat + pt->widthRight);
			}
			if (5.0f < oob)
				loc->point = NULL;
			found = loc->point != NULL;
		}
	}
	if (!found) {
		const int flags = racing ? (TRF_POSTED_RACERS | TRF_TRACK_DISTANCE)
								 : (TRF_POSTED_RACERS | TRF_TRACK_DISTANCE | TRF_IN_BOUNDS);
		TrackRoute* r = NULL;
		TrackRoutePoint* pt = NULL;
		if (tr_get_nearest_route_point(&r, &pt, car->pos, 0, flags | TRF_NEAR | TRF_HAS_LANES | TRF_IN_BOUNDS, dist) ||
			tr_get_nearest_route_point(&r, &pt, car->pos, 0, flags, dist))
			loc->point = pt;
	}
	loc->timer = 0.1f;
	loc->lastSpeed = car->speed;
}

void tr_location_init(TrackRouteLocation* loc, const TrackRouteCar* car) {
	// TrackedController ctor 0x801aec54.
	loc->accel = 0.0f;  // DAT_802894a0
	loc->point = NULL;
	tr_location_find_where_i_am(loc, car, true);
	// RealController ctor 0x801af120: SetFuturePointsDirection(the race's), Clear; the sticky
	// decisions empty (CarController ctor). +0x58 / +0x5c are Think's DriveTarget prediction's.
	dl_clear(&loc->current);
	loc->direction = s_raceDirection;
	memset(loc->sticky, 0, sizeof loc->sticky);
	if (loc->fp)
		fp_init(loc->fp, s_raceDirection);
}

void tr_location_tracked_think(TrackRouteLocation* loc, const TrackRouteCar* car, float dt) {
	const float t = loc->timer - dt;
	loc->timer = t;
	if (t <= 0.0f) {
		loc->accel = (car->speed - loc->lastSpeed) / (0.1f - t);
		tr_location_find_where_i_am(loc, car, true);
	}
}

void tr_location_set_current_route(TrackRouteLocation* loc, const TrackRouteCar* car, TrackRoute* route,
	TrackRoutePoint* point, int line) {
	(void)route;
	(void)line;
	loc->point = point;
	loc->timer = 0.1f;  // DAT_802894c0
	loc->lastSpeed = car->speed;
}

int tr_location_player_driving_line(const TrackRouteCar* car, const TrackRoutePoint* pt) {
	if (s_dragRace) {
		const int lane = tr_get_nearest_traffic_lane(car->pos, pt, s_raceDirection, 0xff, 0xff);
		if (lane != -1)
			return lane;
	}
	return car->carClass;
}

// UpdateFuturePoints 0x801af63c: first the FuturePoints -- with any, the point nearest the car's
// distance along them (GetDL(Car), GetClosestPoint(d, 0, 0)), taken with the current line when
// the car is within their span (from the first's distance less 24 m, DAT_802896f4, to the last's)
// and no more out of bounds than half its width (DAT_802896ec); else FindWhereIAm(true) and the
// tracked point. Then FuturePoints::Update on the location, or Clear when it is clear.
static void update_future_points(TrackRouteLocation* loc, const TrackRouteCar* car) {
	FuturePoints* f = loc->fp;
	bool found = false;
	if (f && f->count) {
		const int line = tr_location_player_driving_line(car, loc->current.point);
		float d = 0.0f, l = 0.0f;
		fp_get_dl_car(f, car->pos, &d, &l, line);
		const int idx = fp_get_closest_point_dist(f, d, 0, 0);
		if (idx >= 0) {
			const FuturePoint* p = &f->fp[idx];
			if (d >= f->fp[0].dist - 24.0f && d <= f->fp[f->count - 1].dist &&
				fpt_get_amount_out_of_bounds(p, l, line) <= car->halfWidth) {
				TrackRoute* r = p->route >= 0 && p->point >= 0 ? tr_get_route(p->route) : NULL;
				TrackRoutePoint* pt = r && p->point >= 0 ? &r->points[p->point] : NULL;
				dl_set_route(&loc->current, r, pt, loc->current.line);
				found = true;
			}
		}
	}
	if (!found) {
		tr_location_find_where_i_am(loc, car, true);  // vtable +0x64(1)
		TrackRoute* r = tracked_current_route(loc);
		TrackRoutePoint* pt = loc->point;
		if (!r || !pt)
			dl_clear(&loc->current);
		else
			dl_set_route(&loc->current, r, pt, tr_location_player_driving_line(car, pt));
	}
	if (!f)
		return;
	if (loc->current.route) {  // !DrivingLocation::IsClear 0x801ae9b8 (the route alone)
		FpCar fc;
		fc.carClass = car->carClass;
		fc.pos[0] = car->pos[0];
		fc.pos[1] = car->pos[1];
		// CalculateLookaheadDistance 0x8005bb8c on GetLookaheadTime 0x801af31c (DAT_802896bc).
		float t = 2.0f;
		if (t < 2.0f)
			t = 2.0f;
		const float ld = car->speed * t;
		fc.lookahead = ld < 50.0f ? 50.0f : ld;
		fc.keepBehind = false;  // KeepFuturePointsBehindMe 0x801afbe4
		fc.decide = player_sign_post_decision;
		fc.user = loc;
		fp_update(f, &loc->current, &fc);
	} else
		fp_clear(f);
}

void tr_location_think(TrackRouteLocation* loc, const TrackRouteCar* car) {
	const int dir = tr_location_direction(car);
	if (dir != loc->direction) {  // SetFuturePointsDirection, FuturePoints::Clear, ClearStickyDecisions
		if (loc->fp)
			fp_init(loc->fp, dir);
		clear_sticky_decisions(loc);
	}
	loc->direction = dir;
	do_sticky_decisions(loc, car, dir);
	update_future_points(loc, car);
}

float tr_location_amount_out_of_bounds(const TrackRouteLocation* loc, const TrackRouteCar* car) {
	const TrackRoutePoint* pt = tr_location_point(loc);  // vtable +0x3c, GetCurrentRoutePoint(true)
	if (!pt)
		return 0.0f;
	const float lat = lateral(car->pos, pt, pt->fwd);
	if (lat <= 0.0f)
		return -(lat + pt->widthLeft);
	return lat - pt->widthRight;
}

TrackRoute* tr_location_route(const TrackRouteLocation* loc) {
	return loc->current.route;
}

TrackRoutePoint* tr_location_point(const TrackRouteLocation* loc) {
	return loc->current.point;
}

int tr_location_line(const TrackRouteLocation* loc) {
	return loc->current.line;
}
