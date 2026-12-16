// trackpath -- retail's TrackPathManager, TrackPathCoordinate and TrackPathZone (Speed.elf,
// world/TrackPath.cpp). New for NFSUG-3DS (TASKS.md #57), ported from the GameCube build function
// by function; see trackpath.h.
//
// Ported: TrackPathManager ctor 0x800408bc, Init 0x80040964, Close 0x80040a88, Load 0x80040afc,
// Unload 0x80040bb0, Loader 0x80040c14, SetReverseTrackDirection 0x8004114c, FindClosestPoint
// 0x800411bc / 0x800415b8, FindWrongWayOrResetZone 0x800412ec, FindResetZone 0x80041394, FindZone
// 0x800413fc / 0x800414e8, ResetZoneVisitInfos 0x8004157c, FindClosestAdjacentPointOnSamePath
// 0x80041754, UpdatePosition 0x800418f8 / 0x80041cf0, CompareDistances 0x80041e08,
// ComparePercentDistances 0x80041e70; TrackPathZone::GetIntercept 0x80041ee8, IsPointInside
// 0x800422d4; TrackPathCoordinate ctors 0x80042304 / 0x80042348, UpdatePosition 0x800424b0 /
// 0x800424e0, ResetPosition 0x80042510 / 0x80042538 / 0x80042560; InitTrackPaths 0x800425c0;
// CalculateRacerPositions 0x80020d34's track-path branch; and the helpers bNormalize(bVector2)
// 0x8016b8d4, bEqual(bVector2) 0x8016bd28, bBoundingBoxIsInside(bVector2, f) 0x8016bf50,
// bIsPointInPoly 0x8016c308, bScaleAdd(bVector2) 0x8016bc80.
//
// PORT: the PC data is little-endian, so the loader's swaps are left out. The fused
// multiply-adds are written as a multiply then an add, in retail's order; distances keep retail's
// frsqrte + two Newton steps, starting from 1/sqrtf (see quickspline.c).
// NFSUG-3DS: each path's QuickSpline is held in TrackPathManager.splines, not in the record's
// +0x24 (the file's 4-byte slot cannot hold a 64-bit host pointer); retail's crashes on bad data
// (no paths, a point index < 0, misaligned records) are refusals here.
// Left out: DoSnapshot 0x800410b0 / 0x800423dc (replays), the Caffeine debug connection
// (TrackPathInitRemoteCaffeineConnection 0x800425e8, PlotTrackPathCoordinates 0x803c0cd8);
// CalculateRacerPositions' handicap shift (TheRaceParameters +0x60 or r13 - 0x7a54) and the
// marker path live with the caller.
#include "trackpath.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TRACKPATH_CHUNK 0x80034147u

static TrackPathManager s_tpm;  // TheTrackPathManager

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

// |a - b| for bVector2s, summed as retail: dx^2 + dy^2.
static float dist2(const float* a, const float* b) {
	const float dy = a[1] - b[1], dx = a[0] - b[0];
	return newton_sqrt(dx * dx + dy * dy);
}

// bNormalize(bVector2) 0x8016b8d4: (1, 0) for a zero vector.
static void normalize2(float out[2], const float v[2]) {
	const float len = newton_sqrt(v[0] * v[0] + v[1] * v[1]);
	if (len == 0.0f) {
		out[1] = 0.0f;
		out[0] = 1.0f;
		return;
	}
	const float x = v[0];
	out[1] = v[1] / len;
	out[0] = x / len;
}

static const TrackPathPoint* point_at(int i) {
	return i < 0 ? NULL : &s_tpm.points[i];
}

static int point_index(const TrackPathPoint* p) {
	return (int)(p - s_tpm.points);
}

// ---- loading ----

// TrackPathManager::Init 0x80040964 (InitTrackPaths 0x800425c0 and Load call it): each path's
// spline through its points (z, w 0), cyclic when the path is closed, calibrated 16 chords a span.
static bool tp_init(void) {
	if (s_tpm.numPaths <= 0)
		return false;  // NFSUG-3DS: retail reads paths[0] regardless
	s_tpm.length = s_tpm.paths[0].length;
	if (!s_tpm.splines) {
		s_tpm.splines = (QuickSpline*)calloc((size_t)s_tpm.numPaths, sizeof(QuickSpline));
		if (!s_tpm.splines)
			return false;
	}
	for (int i = 0; i < s_tpm.numPaths; i++) {
		const TrackPath* path = &s_tpm.paths[i];
		QuickSpline* s = &s_tpm.splines[i];
		if (s->mem)
			continue;
		if (path->first < 0 || path->count < 0 || path->first + path->count > s_tpm.numPoints)
			return false;  // NFSUG-3DS: retail reads past the points
		if (!qs_init(s, path->closed ? QSPLINE_CYCLIC : QSPLINE_EXTRAPOLATED, QSPLINE_OVERHAUSER, path->count))
			return false;
		qs_set_num_control_points(s, path->count);
		for (int j = 0; j < path->count; j++) {
			const TrackPathPoint* p = &s_tpm.points[j + path->first];
			s->cp[j][0] = p->pos[0];
			s->cp[j][1] = p->pos[1];
			s->cp[j][2] = 0.0f;  // DAT_8026bc4c
			s->cp[j][3] = 0.0f;
			s->dirty = 1;
		}
		qs_calibrate_length(s, 16);
	}
	return true;
}

// TrackPathManager::Load 0x80040afc: the arrays, and where each zone type starts.
static bool tp_load_arrays(TrackPathPoint* points, int npoints, TrackPath* paths, int npaths,
	TrackPathZone* zones, int nzones) {
	s_tpm.numPaths = npaths;
	s_tpm.paths = paths;
	s_tpm.numPoints = npoints;
	s_tpm.points = points;
	s_tpm.numZones = nzones;
	s_tpm.zones = zones;
	int z = 0;
	for (int t = 0; t < TPZ_NUM; t++) {
		while (z < s_tpm.numZones && s_tpm.zones[z].type < t)
			z++;
		s_tpm.zoneStart[t] = z;
	}
	s_tpm.zoneStart[TPZ_NUM] = s_tpm.numZones;
	return tp_init();
}

// TrackPathManager::Loader 0x80040c14 on chunk 0x80034147 at d + a (size sz): its three
// children in order, ids unchecked (as retail).
static bool load_chunk(uint8_t* d, uint32_t a, uint32_t sz) {
	const uint32_t end = a + 8 + sz;
	uint32_t c = a + 8;
	uint8_t* data[3];
	uint32_t size[3];
	for (int k = 0; k < 3; k++) {
		if (c + 8 > end)
			return false;
		size[k] = rd32(d + c + 4);
		data[k] = d + c + 8;
		if (c + 8 + size[k] > end)
			return false;
		if (((uintptr_t)data[k] & 3) != 0)
			return false;  // NFSUG-3DS: the records are read in place
		c += 8 + size[k];
	}
	return tp_load_arrays((TrackPathPoint*)data[1], (int)(size[1] / 0x14), (TrackPath*)data[0],
		(int)(size[0] / 0x28), (TrackPathZone*)data[2], (int)(size[2] / 0xb4));
}

static bool walk(uint8_t* d, uint32_t a, uint32_t b) {
	while (a + 8 <= b) {
		const uint32_t id = rd32(d + a), sz = rd32(d + a + 4);
		if (a + 8 + sz > b)
			return false;
		if (id == TRACKPATH_CHUNK)
			return load_chunk(d, a, sz);
		if ((id & 0x80000000u) && walk(d, a + 8, a + 8 + sz))
			return true;
		a += 8 + sz;
	}
	return false;
}

bool tp_load(uint8_t* trackb, uint32_t len) {
	tp_free();
	if (!trackb)
		return false;
	if (!walk(trackb, 0, len)) {
		tp_free();
		return false;
	}
	return true;
}

// Close 0x80040a88 (the splines) and Unload 0x80040bb0 (the arrays).
void tp_free(void) {
	if (s_tpm.splines) {
		for (int i = 0; i < s_tpm.numPaths; i++)
			qs_free(&s_tpm.splines[i]);
		free(s_tpm.splines);
	}
	memset(&s_tpm, 0, sizeof(s_tpm));
}

bool tp_ready(void) {
	return s_tpm.splines != NULL;
}

TrackPathManager* tp_manager(void) {
	return &s_tpm;
}

void tp_set_reverse_track_direction(int reverse) {
	s_tpm.reverse = reverse;
	if (reverse == 0)
		return;
	for (int i = 0; i < s_tpm.numZones; i++) {
		TrackPathZone* z = &s_tpm.zones[i];
		z->dist[0] = s_tpm.length - z->dist[0];
		z->dist[1] = s_tpm.length - z->dist[1];
		z->dist[2] = s_tpm.length - z->dist[2];
	}
}

// ---- points ----

const TrackPathPoint* tp_find_closest_point(const float p[2]) {
	const TrackPathPoint* best = NULL;
	float bestD = 0.0f;
	for (int i = 0; i < s_tpm.numPaths; i++) {
		const TrackPath* path = &s_tpm.paths[i];
		for (int j = path->first; j < path->end; j++) {
			const TrackPathPoint* q = point_at(j);
			if (!q)
				continue;  // NFSUG-3DS: retail reads NULL
			const float d = dist2(q->pos, p);
			if (!best || d < bestD) {
				best = q;
				bestD = d;
			}
		}
	}
	return best;
}

const TrackPathPoint* tp_find_closest_point_dist(const float p[2], float dist) {
	if (s_tpm.reverse != 0)
		dist = s_tpm.length - dist;
	const TrackPathPoint* best = NULL;
	float bestD = 0.0f;
	for (int i = 0; i < s_tpm.numPaths; i++) {
		const TrackPath* path = &s_tpm.paths[i];
		for (int j = path->first; j < path->end; j++) {
			const TrackPathPoint* q = point_at(j);
			if (!q)
				continue;
			const float d = dist2(q->pos, p) + fabsf(tp_compare_distances(q->dist, dist) * 0.25f);
			if (!best || d < bestD) {
				best = q;
				bestD = d;
			}
		}
	}
	return best;
}

// The point, or its neighbour along its own path (wrapping on a loop), nearest p.
const TrackPathPoint* tp_find_closest_adjacent_point(const float p[2], const TrackPathPoint* pt) {
	const TrackPathPoint* cand[3];
	int n = 1;
	cand[0] = pt;
	const TrackPath* path = &s_tpm.paths[pt->path];
	const int idx = point_index(pt);
	if (idx != path->first)
		cand[n++] = pt - 1;
	else if (path->closed)
		cand[n++] = point_at(path->end - 1);
	if (idx != path->end - 1)
		cand[n++] = pt + 1;
	else if (path->closed)
		cand[n++] = point_at(path->first);
	const TrackPathPoint* best = NULL;
	float bestD = 0.0f;
	for (int k = 0; k < n; k++) {
		const float dy = p[1] - cand[k]->pos[1], dx = p[0] - cand[k]->pos[0];
		const float d = newton_sqrt(dx * dx + dy * dy);
		if (!best || d < bestD) {
			best = cand[k];
			bestD = d;
		}
	}
	return best;
}

float tp_compare_distances(float a, float b) {
	const float d = a - b;
	if (!(s_tpm.numPaths > 0 && s_tpm.paths[0].closed))
		return d;
	const float len = s_tpm.length;
	if (d < -len * 0.5f)
		return d + len;
	if (d <= len * 0.5f)
		return d;
	return d - len;
}

float tp_compare_percent_distances(float a, float b) {
	const float d = a - b;
	if (s_tpm.numPaths > 0 && s_tpm.paths[0].closed) {
		if (d < -50.0f)
			return d + 100.0f;
		if (50.0f < d)
			return d - 100.0f;
	}
	return d;
}

// ---- zones ----

// bBoundingBoxIsInside(bVector2, bVector2, bVector2, f) 0x8016bf50.
static bool bbox_inside(const float mn[2], const float mx[2], const float p[2], float m) {
	return mn[0] - m <= p[0] && p[0] <= mx[0] + m && mn[1] - m <= p[1] && p[1] <= mx[1] + m;
}

// bIsPointInPoly 0x8016c308: even-odd crossings of the horizontal through p.
static bool point_in_poly(const float p[2], const float (*v)[2], int n) {
	bool in = false;
	const float y = p[1];
	for (int i = 0, j = n - 1; i < n; j = i++) {
		if (((v[i][1] <= y && y < v[j][1]) || (v[j][1] <= y && y < v[i][1])) &&
			p[0] < ((v[j][0] - v[i][0]) * (y - v[i][1])) / (v[j][1] - v[i][1]) + v[i][0])
			in = !in;
	}
	return in;
}

bool tp_zone_is_point_inside(const TrackPathZone* z, const float p[2]) {
	return point_in_poly(p, (const float(*)[2])z->verts, z->nverts);
}

TrackPathZone* tp_find_zone_type(const float p[2], int dir, int type, const TrackPathZone* prev) {
	if (type < 0 || type >= TPZ_NUM)
		return NULL;  // NFSUG-3DS: retail reads past zoneStart
	const int last = s_tpm.zoneStart[type + 1];
	int i = s_tpm.zoneStart[type];
	if (prev)
		i = (int)(prev - s_tpm.zones) + 1;
	for (; i < last; i++) {
		TrackPathZone* z = &s_tpm.zones[i];
		if ((z->direction == -1 || z->direction == dir) && bbox_inside(z->bbMin, z->bbMax, p, 0.0f) &&
			tp_zone_is_point_inside(z, p))
			return z;
	}
	return NULL;
}

TrackPathZone* tp_find_zone(const float p[2], int typeMask, const TrackPathZone* prev) {
	int t = prev ? prev->type : 0;
	for (;;) {
		if (t > 10 || (typeMask >> t) == 0)
			return NULL;
		if ((typeMask >> t) & 1) {
			TrackPathZone* z = tp_find_zone_type(p, s_tpm.reverse, t, prev);
			if (z)
				return z;
		}
		t++;
		prev = NULL;
	}
}

TrackPathZone* tp_find_wrong_way_or_reset_zone(const TrackPathCoord* c, int dir) {
	TrackPathZone* z = tp_find_zone_type(c->pos, dir, TPZ_NO_WRONG_WAY, NULL);
	if (!z)
		z = tp_find_zone_type(c->pos, dir, TPZ_WRONG_WAY, NULL);
	if (!z)
		z = tp_find_zone_type(c->pos, dir, TPZ_RESET, NULL);
	if (!z)
		z = tp_find_zone_type(c->pos, dir, TPZ_RESET_TO_POINT, NULL);
	return z;
}

TrackPathZone* tp_find_reset_zone(const TrackPathCoord* c, int dir) {
	TrackPathZone* z = tp_find_zone_type(c->pos, dir, TPZ_RESET, NULL);
	if (!z)
		z = tp_find_zone_type(c->pos, dir, TPZ_RESET_TO_POINT, NULL);
	return z;
}

void tp_reset_zone_visit_infos(void) {
	for (int i = 0; i < s_tpm.numZones; i++)
		s_tpm.zones[i].visitInfo = 0;
}

// bEqual(bVector2) 0x8016bd28.
static bool equal2(const float a[2], const float b[2], float eps) {
	return !(eps < fabsf(a[0] - b[0])) && !(eps < fabsf(a[1] - b[1]));
}

// A ray parallel to an edge gives start when it runs along that edge, else no intercept at all.
// Retail measures each later hit against the first and keeps the first anyway.
bool tp_zone_get_intercept(const TrackPathZone* z, float out[2], const float start[2], const float dir[2]) {
	const float x0 = start[0], y0 = start[1];
	bool found = false;
	float D[2];
	normalize2(D, dir);
	for (int i = 0; i < z->nverts; i++) {
		const int j = (i + 1) % z->nverts;
		const float* a = z->verts[i];
		const float* b = z->verts[j];
		const float e[2] = { a[0] - b[0], a[1] - b[1] };
		float E[2];
		normalize2(E, e);
		if (E[0] * D[0] + E[1] * D[1] == 1.0f) {
			const float w[2] = { x0 - a[0], y0 - a[1] };
			float W[2];
			normalize2(W, w);
			if (!equal2(W, E, 0.001f))
				return false;
			out[1] = start[1];
			out[0] = start[0];
			return true;
		}
		const float cross = D[0] * E[1] - D[1] * E[0];
		if (cross < 0.001f && cross > -0.001f)
			continue;
		const float t = (E[0] * (y0 - a[1]) - E[1] * (x0 - a[0])) / cross;
		if (t < 0.0f)
			continue;
		const float P[2] = { D[0] * t + x0, D[1] * t + y0 };
		const float pa[2] = { a[0] - P[0], a[1] - P[1] };
		const float pb[2] = { b[0] - P[0], b[1] - P[1] };
		if (!(pa[0] * pb[0] + pa[1] * pb[1] >= 0.0f) && !found) {
			found = true;
			out[1] = P[1];
			out[0] = P[0];
		}
	}
	return found;
}

// ---- coordinates ----

void tp_update_position(TrackPathCoord* c, const float p[2]) {
	const TrackPathPoint* best = c->closest;
	if (!best || dist2(p, c->pos) > 128.0f)
		best = tp_find_closest_point(p);
	if (!best) {
		c->percent = 0.0f;
		c->pos[0] = p[0];
		c->pos[1] = p[1];
		c->dir[0] = 1.0f;
		c->dir[1] = 0.0f;
		c->dist = 0.0f;
		return;
	}
	best = tp_find_closest_adjacent_point(p, best);
	float bestD = dist2(p, best->pos);
	// The neighbours of the best so far: a closer one takes over mid-loop, as in retail.
	for (int k = 0; k < 3; k++) {
		const TrackPathPoint* q = point_at(best->nbr[k]);
		if (!q)
			continue;
		const float d = dist2(p, q->pos);
		if (d < bestD) {
			best = q;
			bestD = d;
		}
	}
	const int pi = best->path;
	const TrackPath* path = &s_tpm.paths[pi];
	QuickSpline* s = &s_tpm.splines[pi];
	float t = c->param;
	if (best != c->closest) {
		c->closest = best;
		t = (float)(point_index(best) - path->first);
	}
	const float p3[3] = { p[0], p[1], 0.0f };
	t = qs_find_closest_param(s, p3, t, 0.05f, 0);
	float q[4], tan[4];
	qs_get_point(s, q, t, 0);
	qs_get_point(s, tan, t, 1);
	float dir[2] = { tan[0], tan[1] };
	qs_get_point(s, q, t, 0);
	normalize2(dir, dir);
	float dist = q[3] * path->distScale + path->startDist;
	if (s_tpm.reverse != 0) {
		dir[1] = -dir[1];
		dir[0] = -dir[0];
		dist = s_tpm.length - dist;
	}
	c->param = t;
	c->pos[0] = p[0];
	c->pos[1] = p[1];
	c->dir[0] = dir[0];
	c->dir[1] = dir[1];
	c->dist = dist;
	c->percent = dist / s_tpm.length;
}

void tp_update_position_path(TrackPathCoord* c, float dist, float offset, int path) {
	if (!s_tpm.splines || path < 0 || path >= s_tpm.numPaths || !s_tpm.splines[path].mem) {
		c->percent = 0.0f;
		c->dir[0] = 1.0f;
		c->pos[0] = 0.0f;
		c->pos[1] = 0.0f;
		c->dir[1] = 0.0f;
		c->dist = 0.0f;
		return;
	}
	QuickSpline* s = &s_tpm.splines[path];
	const float t = qs_get_param(s, dist);
	float q[4], tan[4];
	qs_get_point(s, q, t, 0);
	qs_get_point(s, tan, t, 1);
	const float side[2] = { tan[1], -tan[0] };  // not normalised, as retail
	// bScaleAdd 0x8016bc80
	const float p[2] = { side[0] * offset + q[0], side[1] * offset + q[1] };
	tp_update_position(c, p);
}

void tp_coord_init(TrackPathCoord* c) {
	c->dir[1] = 0.0f;
	c->dir[0] = 1.0f;
	c->unk24 = 0;
	c->pos[0] = 0.0f;
	c->pos[1] = 0.0f;
	c->closest = NULL;
	c->param = 0.0f;
	c->percent = 0.0f;
	c->dist = 0.0f;
	c->unk20 = 0;
}

void tp_coord_init_at(TrackPathCoord* c, const float p[2]) {
	tp_coord_init(c);
	tp_coord_update(c, p);
}

void tp_coord_update(TrackPathCoord* c, const float p[2]) {
	tp_update_position(c, p);
}

void tp_coord_update_dist(TrackPathCoord* c, float dist, float offset) {
	tp_update_position_path(c, dist, offset, 0);
}

void tp_coord_reset(TrackPathCoord* c, const float p[2]) {
	c->closest = NULL;
	tp_coord_update(c, p);
}

void tp_coord_reset_dist(TrackPathCoord* c, float dist, float offset) {
	c->closest = NULL;
	tp_coord_update_dist(c, dist, offset);
}

void tp_coord_reset_near(TrackPathCoord* c, const float p[2], float dist) {
	c->closest = NULL;
	const TrackPathPoint* q = tp_find_closest_point_dist(p, dist);
	if (q)
		tp_coord_update(c, q->pos);
	tp_coord_update(c, p);
}

void tp_racer_positions_fallback(int n, float (*pos)[3], float (*dir)[2]) {
	TrackPathCoord c;
	tp_coord_init(&c);
	// 0x80269d74 .. 0x80269d90: walk out to 100 m in 10 m steps, then the slots from there.
	float d = 0.0f;
	do {
		d += 10.0f;
		tp_coord_update_dist(&c, d, 0.0f);
	} while (d < 100.0f);
	for (int i = 0; i < n; i++) {
		const float along = (float)(i / 2) * 17.0f + 100.0f;
		tp_coord_update_dist(&c, along, (i & 1) == 0 ? 3.0f : -3.0f);
		pos[i][2] = 0.0f;
		pos[i][0] = c.pos[0];
		pos[i][1] = c.pos[1];
		dir[i][0] = c.dir[0];
		dir[i][1] = c.dir[1];
	}
}
