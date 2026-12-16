// topology -- retail's TopologyTree and TopologyCoordinate (Speed.elf, world/Topology*.cpp): the
// road polygons GetElevation stands things on. New for NFSUG-3DS (TASKS.md #67), ported from the
// GameCube build function by function; see topology.h.
//
// NFSUG-3DS: retail shares built TrackPolygons between coordinates through a slot pool (0x400 of
// them, TopologyTree::AssignTrackPolygon 0x8003d980, FlushUnusedTrackPolygons 0x8003d8f0, the
// record's +6 the slot); here each coordinate builds its own, which gives the same polygons.
// MobileTopology (FlatMobileTopology: a world object's flat top as ground, MobileTopology-
// Coordinate::GetElevation 0x8017dc38) is worldobj.c's. Left out: TrackPolygon::TestSegmentToPoly
// / SegmentIntersects 0x8003c928, whose only caller is PreviewRoute::MakePauseSpline (the zone
// preview camera, joy event 0x78 JOY_EVENT_ZONE_PREVIEW, which no ScannerConfig row binds).
#include "topology.h"

#include <float.h>
#include <math.h>
#include <string.h>

// TheTopologyTree (0x803032b8): +0 nodes / +4 count, +8 squares / +0xc, +0x10 polygons / +0x14,
// +0x18 the polygon lists / +0x1c, +0x24 / +0x34 the bounds.
static const uint8_t* s_nodes;  // 0x34130: u16 child[4] per node, node 0 the root
static uint32_t s_nnodes;
static const uint8_t* s_squares;  // 0x34131: bVector2 corner, u32 first, u32 count (0x10)
static uint32_t s_nsquares;
static uint8_t* s_polys;  // 0x34132: the TopologyTreePolygon records (0x20)
static uint32_t s_npolys;
static const uint8_t* s_list;  // 0x34133: u16 polygon indices
static uint32_t s_nlist;

static uint16_t rd16(const uint8_t* p) {
	uint16_t v;
	memcpy(&v, p, 2);
	return v;
}
static int16_t rd16s(const uint8_t* p) {
	int16_t v;
	memcpy(&v, p, 2);
	return v;
}
static uint32_t rd32(const uint8_t* p) {
	uint32_t v;
	memcpy(&v, p, 4);
	return v;
}

// The fixed point the polygons keep x and y in: (s16 << 13) x 2^-16 (0x8026b718), 1/8 m.
static float fx(int16_t v) {
	return (float)(v * 8192) * (1.0f / 65536.0f);
}

static void walk(uint8_t* d, uint32_t a, uint32_t b) {
	while (a + 8 <= b) {
		const uint32_t id = rd32(d + a), sz = rd32(d + a + 4);
		if (a + 8 + sz > b)
			return;
		// The aligned chunks' data starts at (chunk + 0x17) & ~0xf (the buffer is the file's).
		const uint32_t al = (a + 0x17) & ~0xfu, alLen = sz - (al - (a + 8));
		if (id & 0x80000000u) {
			walk(d, a + 8, a + 8 + sz);
		} else if (id == 0x34130) {
			s_nodes = d + al;
			s_nnodes = alLen >> 3;
		} else if (id == 0x34131) {
			s_squares = d + al;
			s_nsquares = alLen >> 4;
		} else if (id == 0x34132) {
			s_polys = d + a + 8;
			s_npolys = sz >> 5;
		} else if (id == 0x34133) {
			s_list = d + a + 8;
			s_nlist = sz >> 1;
		}
		a += 8 + sz;
	}
}

// TopologyTree::Loader 0x8003d0e0 (the PC data is little-endian, so no swaps); the loader sets
// each record's slot (+6) to 0xffff, unused here.
bool topo_load(uint8_t* trackb, uint32_t len) {
	topo_free();
	if (!trackb)
		return false;
	walk(trackb, 0, len);
	if (!s_nodes || !s_squares || !s_polys || !s_list) {
		topo_free();
		return false;
	}
	for (uint32_t i = 0; i < s_npolys; i++)
		s_polys[i * 0x20] = 0;  // the "collected" byte GetIntersectingPolygons uses
	return true;
}

void topo_free(void) {
	s_nodes = s_squares = s_list = NULL;
	s_polys = NULL;
	s_nnodes = s_nsquares = s_npolys = s_nlist = 0;
}

bool topo_ready(void) {
	return s_nodes != NULL;
}

// TopologyTree::GetSquareCorner 0x8003d56c: down to the 32 m grid ((int)(f x 65536) & 0xffe00000).
static float square_corner(float f) {
	const int32_t i = (int32_t)(f * 65536.0f) & (int32_t)0xffe00000u;
	return (float)i * (1.0f / 65536.0f);
}

// TopologyTree::GetSquare 0x8003d5c8: down the quadtree from the root (-16384, -16384), ten levels;
// at level L the split is (1 << L) x 16 m on. An empty child ends it (NULL), or with `nearest`,
// the first non-empty child (retail measures one distance for all four, so the first wins).
static const uint8_t* get_square(float x, float y, bool nearest) {
	if (!s_nnodes)
		return NULL;
	const uint8_t* node = s_nodes;
	float ox = -16384.0f, oy = -16384.0f;
	for (int lev = 10;; lev--) {
		const float h = (float)(1 << lev) * 32.0f * 0.5f;
		const float mx = ox + h, my = oy + h;
		int q = mx <= x ? 1 : 0;
		if (my <= y)
			q += 2;
		if (q & 1)
			ox = mx;
		if (q & 2)
			oy = my;
		uint32_t c = rd16(node + 2 * q);
		if (c == 0) {
			if (!nearest)
				return NULL;
			c = 0xffffffffu;
			for (int k = 0; k < 4 && c == 0xffffffffu; k++)
				if (rd16(node + 2 * k))
					c = rd16(node + 2 * k);
			if (c == 0xffffffffu)
				return NULL;  // NFSUG-3DS: retail reads out of the table here
		}
		if (lev == 1)
			return c < s_nsquares ? s_squares + c * 0x10 : NULL;
		if (c >= s_nnodes)
			return NULL;
		node = s_nodes + c * 8;
	}
}

// TrackPolygon::__ct 0x8003b814 from record `r`.
static void make_polygon(TrackPolygon* t, const uint8_t* r) {
	const uint8_t sel = r[1];
	t->terrain = (int8_t)r[2];
	t->flags = r[3];
	t->rec = (int)((r - s_polys) / 0x20);  // NFSUG-3DS: the polygon's identity (topology.h)
	t->bbMin[0] = fx(rd16s(r + 8 + (sel & 3) * 2));
	t->bbMin[1] = fx(rd16s(r + 0x10 + ((sel >> 1) & 6)));
	t->bbMax[0] = fx(rd16s(r + 8 + ((sel >> 3) & 6)));
	t->bbMax[1] = fx(rd16s(r + 0x10 + ((sel >> 5) & 6)));
	const int base = rd16s(r + 4);
	for (int k = 0; k < 4; k++) {
		t->v[k][0] = fx(rd16s(r + 8 + 2 * k));
		t->v[k][1] = fx(rd16s(r + 0x10 + 2 * k));
		// z: (s16 x 0x100 + the record's +4 x 0x10000) x 2^-16.
		t->v[k][2] = (float)(rd16s(r + 0x18 + 2 * k) * 0x100 + base * 0x10000) * (1.0f / 65536.0f);
	}
	t->nverts = (t->flags & 0x10) ? 4 : 3;
	if (t->flags & 4)
		for (int k = 0; k < 4; k++)
			t->v[k][2] *= 4.0f;  // 0x8026b5cc
	const float a[3] = { t->v[1][0] - t->v[0][0], t->v[1][1] - t->v[0][1], t->v[1][2] - t->v[0][2] };
	const float b[3] = { t->v[2][0] - t->v[0][0], t->v[2][1] - t->v[0][1], t->v[2][2] - t->v[0][2] };
	float n[3] = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
	const float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
	if (l > 0.0f)
		for (int k = 0; k < 3; k++)
			n[k] /= l;
	memcpy(t->n, n, sizeof(n));
	t->d = t->v[0][2] * n[2] + t->v[0][0] * n[0] + t->v[0][1] * n[1];
}

// TrackPolygon::GetAmountOutside 0x8003bb94: the largest edge function, at least -1; <= 0 is
// inside. Edges v0-v1, v1-v2, v3-v0, then v2-v3 for a quad (a triangle's v3 is its own record's).
static float amount_outside(const TrackPolygon* t, const float p[2]) {
	const float (*v)[3] = t->v;
#define EDGE(a, b) ((v[b][1] - v[a][1]) * (p[0] - v[a][0]) - (v[b][0] - v[a][0]) * (p[1] - v[a][1]))
	float r = -1.0f;
	float e = EDGE(0, 1);
	if (e > r)
		r = e;
	if (r > 0.0f)
		return r;
	e = EDGE(1, 2);
	if (e > r)
		r = e;
	if (r > 0.0f)
		return r;
	e = EDGE(3, 0);
	if (e > r)
		r = e;
	if (r > 0.0f)
		return r;
	if (t->nverts == 4) {
		e = EDGE(2, 3);
		if (e > r)
			r = e;
	}
#undef EDGE
	return r;
}

// TopologyTree::GetIntersectingPolygons 0x8003d748: the square's polygons whose box meets
// [lo, hi] and that are not collected yet (the record's +0 byte, set here).
static int intersecting(int* out, int room, const uint8_t* sq, const float lo[2], const float hi[2]) {
	int got = 0;
	const uint32_t first = rd32(sq + 8), count = rd32(sq + 12);
	for (uint32_t k = first; k < first + count && k < s_nlist; k++) {
		const uint32_t pi = rd16(s_list + 2 * k);
		if (pi >= s_npolys)
			continue;
		uint8_t* r = s_polys + pi * 0x20;
		if (r[0])
			continue;
		const uint8_t sel = r[1];
		if (fx(rd16s(r + 8 + (sel & 3) * 2)) <= hi[0] && fx(rd16s(r + 0x10 + ((sel >> 1) & 6))) <= hi[1] &&
		    lo[0] <= fx(rd16s(r + 8 + ((sel >> 3) & 6))) && lo[1] <= fx(rd16s(r + 0x10 + ((sel >> 5) & 6))) &&
		    got < room) {
			out[got++] = (int)pi;
			r[0] = 1;
		}
	}
	return got;
}

// TopologyTree::BuildTrackPolygons 0x8003da2c: every 32 m square over [lo, hi] (inside the
// tree's +-32768 m), at most `room` polygons; each is uncollected again once listed.
static int build_polygons(int* out, int room, const float lo[2], const float hi[2]) {
	int n = 0;
	if (-32768.0f < lo[0] && hi[0] < 32767.0f && -32768.0f < lo[1] && hi[1] < 32767.0f) {
		for (float y = square_corner(lo[1]); y <= hi[1]; y += 32.0f)
			for (float x = square_corner(lo[0]); x <= hi[0]; x += 32.0f) {
				const uint8_t* sq = get_square(x, y, false);
				if (sq)
					n += intersecting(out + n, room - n, sq, lo, hi);
			}
	}
	for (int i = 0; i < n; i++)
		s_polys[out[i] * 0x20] = 0;
	return n;
}

static void box_init(float lo[2], float hi[2]) {  // bInitializeBoundingBox 0x8016be14
	lo[0] = lo[1] = FLT_MAX;
	hi[0] = hi[1] = -FLT_MAX;
}

static void box_expand(float lo[2], float hi[2], const float p[2], float f) {  // 0x8016bea0
	for (int k = 0; k < 2; k++) {
		if (p[k] - f < lo[k])
			lo[k] = p[k] - f;
		if (p[k] + f > hi[k])
			hi[k] = p[k] + f;
	}
}

void topo_coord_init(TopoCoord* c) {
	box_init(c->inMin, c->inMax);
	box_init(c->outMin, c->outMax);
	c->n = c->nRoad = c->nFlag2 = c->nFlag8 = 0;
	c->cached = -1;
}

void topo_set_interest(TopoCoord* c, float margin, const float p[2], const float dir[2]) {
	box_init(c->inMin, c->inMax);
	box_expand(c->inMin, c->inMax, p, margin);
	// bBoundingBoxIsInside(out, in) 0x8016bfa8: the list still covers the new box.
	if (c->outMin[0] <= c->inMin[0] && c->inMax[0] <= c->outMax[0] && c->outMin[1] <= c->inMin[1] &&
	    c->inMax[1] <= c->outMax[1])
		return;
	c->cached = -1;
	c->n = c->nRoad = c->nFlag2 = c->nFlag8 = 0;
	const float m = margin + 0.5f;  // 0x8026b658
	if (!dir) {
		box_init(c->outMin, c->outMax);
		box_expand(c->outMin, c->outMax, p, m);
	} else {
		float f = 0.15f;  // 0x8026b65c, x 0.75 (0x8026b670) a try, 0 on the fifth
		for (int i = 0; i < 5; i++) {
			box_init(c->outMin, c->outMax);
			box_expand(c->outMin, c->outMax, p, m);
			const float q[2] = { p[0] + dir[0] * f, p[1] + dir[1] * f };
			box_expand(c->outMin, c->outMax, q, m);
			const float dx = c->outMin[0] - c->outMax[0], dy = c->outMin[1] - c->outMax[1];
			const float dd = dx * dx + dy * dy;
			const float diag = dd > 5e-11f ? sqrtf(dd) : 0.0f;
			if (diag < 28.8f)  // 0x8026b66c
				break;
			f *= 0.75f;
			if (i == 3)
				f = 0.0f;
		}
	}
	int built[TOPO_MAX_POLYS];
	const int n = build_polygons(built, TOPO_MAX_POLYS, c->outMin, c->outMax);
	for (int i = 0; i < n; i++)
		make_polygon(&c->poly[i], s_polys + built[i] * 0x20);
	// The list's order: neither flag 2 nor 8 (the road GetElevation looks at), then 2, then 8.
	int k = 0;
	for (int i = 0; i < n && k < TOPO_MAX_POLYS; i++)
		if (!(c->poly[i].flags & 2) && !(c->poly[i].flags & 8))
			c->order[k++] = i;
	c->nRoad = k;
	for (int i = 0; i < n && k < TOPO_MAX_POLYS; i++)
		if (c->poly[i].flags & 2)
			c->order[k++] = i;
	c->nFlag2 = k - c->nRoad;
	for (int i = 0; i < n && k < TOPO_MAX_POLYS; i++)
		if (c->poly[i].flags & 8)
			c->order[k++] = i;
	c->nFlag8 = k - c->nFlag2 - c->nRoad;
	c->n = n;
}

static float plane_z(const TrackPolygon* t, const float p[2]) {
	return -((t->n[0] * p[0] + t->n[1] * p[1]) - t->d) / t->n[2];
}

float topo_get_elevation(TopoCoord* c, const float p[3], int* terrain, float normal[3], bool* hit) {
	if (hit)
		*hit = true;
	if (c->cached >= 0 && amount_outside(&c->poly[c->cached], p) < 0.0f) {
		const TrackPolygon* t = &c->poly[c->cached];
		if (terrain)
			*terrain = t->terrain;
		if (normal)
			memcpy(normal, t->n, sizeof(t->n));
		return plane_z(t, p);
	}
	// bBoundingBoxIsInside(in, 0, p) 0x8016bf50, else SetInterestBBox(8, p, NULL).
	if (!(c->inMin[0] <= p[0] && p[0] <= c->inMax[0] && c->inMin[1] <= p[1] && p[1] <= c->inMax[1]))
		topo_set_interest(c, 8.0f, p, NULL);
	float z = p[2];
	int best = -1;
	float zmax = p[2] + 1.0f;  // 0x8026b67c; then FLT_MAX (0x8026b684)
	for (int pass = 0; pass < 2 && best < 0; pass++, zmax = FLT_MAX) {
		float top = -FLT_MAX;
		for (int i = 0; i < c->nRoad; i++) {
			const TrackPolygon* t = &c->poly[c->order[i]];
			if (!(t->bbMin[0] <= p[0] && p[0] <= t->bbMax[0] && t->bbMin[1] <= p[1] && p[1] <= t->bbMax[1]))
				continue;
			const float out = amount_outside(t, p);
			if (out > 0.0f)
				continue;
			const float e = plane_z(t, p);
			if (!(top < e && e < zmax))
				continue;
			top = e;
			best = i;
			if (!(t->flags & 1) && out < 0.0f) {
				c->cached = c->order[i];
				break;
			}
		}
		if (best >= 0)
			z = top;
	}
	if (best < 0) {
		if (hit)
			*hit = false;
		if (terrain)
			*terrain = 1;
		if (normal) {
			normal[0] = 0.0f;
			normal[1] = 0.0f;
			normal[2] = -1.0f;  // 0x8026b688, as retail
		}
		return z;
	}
	const int pi = c->order[best];
	if (best > 4) {  // move to the front
		memmove(&c->order[1], &c->order[0], (size_t)best * sizeof(int));
		c->order[0] = pi;
	}
	const TrackPolygon* t = &c->poly[pi];
	if (terrain)
		*terrain = t->terrain;
	if (normal)
		memcpy(normal, t->n, sizeof(t->n));
	return z;
}

// NFSUG-3DS (PORT: no retail counterpart): the tree's polygon records by index, for tools that
// look over the whole track (collision_world_test finds its walls with it).
int topo_poly_count(void) {
	return s_polys ? (int)s_npolys : 0;
}

bool topo_poly(int rec, TrackPolygon* out) {
	if (!s_polys || rec < 0 || (uint32_t)rec >= s_npolys)
		return false;
	make_polygon(out, s_polys + rec * 0x20);
	return true;
}
