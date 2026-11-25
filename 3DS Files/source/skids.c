/* NFSUG-3DS skids.c -- new for UG1 (Cars): the race's tyre skid marks. See skids.h. */
#include "skids.h"

#include <math.h>
#include <string.h>

#include "carshadow.h"
#include "model3d.h"
#include "race.h"
#include "trackworld.h"

#define SKID_SEGS   8    // AddSegment's limit
#define SKID_POOL   128  // InitSkids' SkidSetSlotPool (World's count in a race)
#define NUM_TERRAIN 29   // TerrainTypeInfoTable 0x802c5964

typedef struct {  // SkidSegment (0x10 bytes): SetPoints / GetPoints / GetEndPoints
	float pos[3];
	s8 half[3];   // the half-width vector x 64
	u8 inten;     // the strength x 255
} SkidSeg;

typedef struct {   // SkidSet (0xf8 bytes)
	bool used;
	int maker;      // +0x2c: the SkidMaker (car * 4 + wheel) still adding to it, or -1
	int terrain;    // +0x30
	float dir[3];   // +0x08: the last segment's direction
	float len;      // +0x18: its length
	int n;          // +0xe4
	SkidSeg seg[SKID_SEGS];  // +0x64
	float bmin[3], bmax[3];  // +0x54 / +0x44
	float centre[3];         // +0xe8
	u32 stamp;      // the slot in the made-or-drawn list (higher: more recent)
} SkidSet;

static SkidSet s_set[SKID_POOL];
static int s_maker[RACE_MAX_CARS * 4];  // SkidMaker (Wheel +0x184): the set it adds to, or -1
static u32 s_stamp;
static const C3D_Tex* s_tex[NUM_TERRAIN];  // SkidTextureInfo
static int s_drawn;

// TerrainTypeInfoTable: +0x10 the skid texture (0 SKID_ROAD, 1 SKID_DIRT, 2 SKID_GRASS, -1 none)
// and +0x14 the width.
static const s8 k_skidTex[NUM_TERRAIN] = { -1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, -1, 2, 0, 0, 0, 0,
	-1, -1, -1, -1, -1, -1, -1, -1, -1 };
static float terrain_width(int t) {
	return t == 8 || t == 9 || t == 15 ? 1.4f : 1.0f;
}

static void clear_all(void) {
	memset(s_set, 0, sizeof s_set);
	for (int i = 0; i < SKID_POOL; i++)
		s_set[i].maker = -1;
	for (int i = 0; i < RACE_MAX_CARS * 4; i++)
		s_maker[i] = -1;
	s_stamp = 0;
	s_drawn = 0;
}

bool skids_load(void) {
	clear_all();
	static const u32 hash[3] = { 0x9076f58fu, 0x906f30fcu, 0x9e904149u };  // SKID_ROAD/DIRT/GRASS
	const Model3D* pack = carshadow_pack();
	const C3D_Tex* t[3];
	for (int i = 0; i < 3; i++)
		t[i] = pack ? model3d_texture(pack, hash[i]) : NULL;
	for (int i = 0; i < NUM_TERRAIN; i++)
		s_tex[i] = k_skidTex[i] < 0 ? NULL : t[(int)k_skidTex[i]];
	return t[0] != NULL;
}

void skids_free(void) {
	clear_all();
	memset(s_tex, 0, sizeof s_tex);
}

static void seg_set(SkidSeg* s, const float pos[3], const float half[3]) {  // SetPoints
	memcpy(s->pos, pos, sizeof s->pos);
	for (int a = 0; a < 3; a++) {
		float v = half[a] * 64.0f;
		v = v > 127.0f ? 127.0f : v < -127.0f ? -127.0f : v;
		s->half[a] = (s8)v;
	}
}

static void seg_get(const SkidSeg* s, float pos[3], float half[3]) {  // GetPoints
	memcpy(pos, s->pos, sizeof s->pos);
	for (int a = 0; a < 3; a++)
		half[a] = (float)s->half[a] * (1.0f / 64.0f);
}

// FinishedAddingSkids 0x80197718: the maker lets go of the set.
static void finished(SkidSet* set) {
	if (set->maker >= 0) {
		s_maker[set->maker] = -1;
		set->maker = -1;
	}
}

// AddSegment 0x80197284: 1 if the set is full (the caller starts another).
static int add_segment(SkidSet* set, const float pos[3], const float half[3], float inten) {
	float dist = 0.0f, dir[3] = { 0, 0, 0 };
	if (set->n > 0) {
		const float* last = set->seg[set->n - 1].pos;
		for (int a = 0; a < 3; a++)
			dir[a] = pos[a] - last[a];
		const float d2 = dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2];
		if (d2 > 5e-11f) {
			dist = sqrtf(d2);
			for (int a = 0; a < 3; a++)
				dir[a] /= dist;
		}
	}
	bool replace = false;
	if (set->n > 1) {
		const float f = 1.0f - (dir[0] * set->dir[0] + dir[1] * set->dir[1] + dir[2] * set->dir[2]);
		const float acc = set->len + dist;
		if (f > 0.2f) {
			finished(set);
			return 0;
		}
		replace = f < 0.002f || acc < 0.25f;
		if (acc > 3.0f)
			replace = false;
	}
	int idx;
	if (replace) {
		idx = set->n - 1;
		set->len += dist;
	} else {
		if (set->n == SKID_SEGS)
			return 1;
		idx = set->n++;
		if (set->n > 1)
			memcpy(set->dir, dir, sizeof dir);
		set->len = dist;
	}
	seg_set(&set->seg[idx], pos, half);
	const float i255 = inten * 255.0f;
	set->seg[idx].inten = (u8)(i255 < 0.0f ? 0 : i255 > 255.0f ? 255 : (int)i255);
	for (int a = 0; a < 3; a++) {
		if (pos[a] < set->bmin[a])
			set->bmin[a] = pos[a];
		if (pos[a] > set->bmax[a])
			set->bmax[a] = pos[a];
		set->centre[a] = (set->bmin[a] + set->bmax[a]) * 0.5f;
	}
	return 0;
}

// CreateNewSkidSet 0x801978a0 / SkidSet::SkidSet 0x8019710c.
static int create_set(int maker, const float pos[3], const float half[3], float inten, int terrain) {
	int k = -1;
	for (int i = 0; i < SKID_POOL; i++)
		if (!s_set[i].used) {
			k = i;
			break;
		}
	if (k < 0) {  // the pool is full: the oldest in the made-or-drawn list goes (~SkidSet)
		u32 best = 0xffffffffu;
		for (int i = 0; i < SKID_POOL; i++)
			if (s_set[i].stamp < best) {
				best = s_set[i].stamp;
				k = i;
			}
		finished(&s_set[k]);
	}
	SkidSet* s = &s_set[k];
	memset(s, 0, sizeof *s);
	s->used = true;
	s->maker = maker;
	s->terrain = terrain;
	s->stamp = ++s_stamp;
	memcpy(s->bmin, pos, sizeof s->bmin);
	memcpy(s->bmax, pos, sizeof s->bmax);
	memcpy(s->centre, pos, sizeof s->centre);
	add_segment(s, pos, half, inten);
	return k;
}

// SkidMaker::MakeSkid 0x80197958.
static void make_skid(int maker, const float carPos[3], const float pos[3], const float half[3], float inten,
	int terrain) {
	const float dx = carPos[0] - pos[0], dy = carPos[1] - pos[1], dz = carPos[2] - pos[2];
	if (dx * dx + dy * dy + dz * dz > 16.0f)
		return;
	int k = s_maker[maker];
	if (k < 0) {
		s_maker[maker] = create_set(maker, pos, half, inten, terrain);
		return;
	}
	SkidSet* set = &s_set[k];
	if (set->terrain != terrain || add_segment(set, pos, half, inten) != 0) {
		// Start again from the set's last point, at its strength.
		float lp[3], lh[3];
		const SkidSeg* last = &set->seg[set->n - 1];
		seg_get(last, lp, lh);
		const float li = (float)last->inten * (1.0f / 255.0f);
		finished(set);
		const int nk = create_set(maker, lp, lh, li, terrain);
		add_segment(&s_set[nk], pos, half, inten);
		s_maker[maker] = nk;
	}
}

static void make_no_skid(int maker) {  // SkidMaker::MakeNoSkid 0x80197af4
	if (s_maker[maker] >= 0)
		finished(&s_set[s_maker[maker]]);
}

void skids_wheel(int car, int wheel, const CarSimSkidIn* in, TopoCoord* coord, const float carPos[3]) {
	if (car < 0 || car >= RACE_MAX_CARS || wheel < 0 || wheel > 3)
		return;
	const int maker = car * 4 + wheel;
	if (!s_tex[1] || !in || !coord)
		return;
	// MaybeMakeSkids 0x80194f98.
	if (!((in->sliding || in->Fz * in->gripUse > 8.0f) && in->onGround)) {
		make_no_skid(maker);
		return;
	}
	const float v2 = in->cvel[0] * in->cvel[0] + in->cvel[1] * in->cvel[1];
	const float speed = v2 > 5e-11f ? sqrtf(v2) : 0.0f;
	if (!(speed > 1.0f)) {
		make_no_skid(maker);
		return;
	}
	// Across the wheel's travel.
	float d[3] = { -in->cvel[1] / speed, in->cvel[0] / speed, 0.0f };
	const float dot = fabsf(in->axle[0] * d[0] + in->axle[1] * d[1] + in->axle[2] * d[2]);
	const int t = (unsigned)in->terrain < NUM_TERRAIN ? in->terrain : 0;
	const float hw = in->width * terrain_width(t) * (dot < 0.5f ? 0.5f : dot) * 0.5f;
	for (int a = 0; a < 3; a++)
		d[a] *= hw;
	const float pa[3] = { in->gpt[0] + d[0], in->gpt[1] + d[1], in->gpt[2] + d[2] };
	const float pb[3] = { in->gpt[0] - d[0], in->gpt[1] - d[1], in->gpt[2] - d[2] };
	bool ha = false, hb = false;
	float ea = trackworld_elevation(coord, pa, NULL, NULL, &ha);
	float eb = trackworld_elevation(coord, pb, NULL, NULL, &hb);
	if (!ha)  // PORT: a miss keeps the wheel's own ground height
		ea = in->gpt[2];
	if (!hb)
		eb = in->gpt[2];
	const float pos[3] = { in->gpt[0], in->gpt[1], (ea + eb) * 0.5f };
	d[2] = ea * 0.5f - eb * 0.5f;
	const float l2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
	if (l2 > 5e-11f) {
		const float s = hw / sqrtf(l2);
		for (int a = 0; a < 3; a++)
			d[a] *= s;
	}
	float inten = in->sliding ? dot : dot / 3.0f;
	if (t != 13 && inten < 0.3f)  // not a PUDDLE
		inten = 0.3f;
	else if (t == 13)
		inten = 0.0f;
	make_skid(maker, carPos, pos, d, inten, t);
}

void skids_draw(const float eye[3], const float fwd[3], float H) {
	s_drawn = 0;
	for (int k = 0; k < SKID_POOL; k++) {
		SkidSet* s = &s_set[k];
		if (!s->used || s->n < 2 || !s_tex[s->terrain])
			continue;
		// GetVisibleState: PORT -- only behind the camera is culled (the PICA clips the rest).
		const float dv[3] = { s->centre[0] - eye[0], s->centre[1] - eye[1], s->centre[2] - eye[2] };
		const float r[3] = { (s->bmax[0] - s->bmin[0]) * 0.5f, (s->bmax[1] - s->bmin[1]) * 0.5f,
			(s->bmax[2] - s->bmin[2]) * 0.5f };
		const float rad = sqrtf(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]) + 1.0f;
		if (dv[0] * fwd[0] + dv[1] * fwd[1] + dv[2] * fwd[2] < -rad)
			continue;
		// eView::GetPixelSize(dist, 1.0).
		const float dist = sqrtf(dv[0] * dv[0] + dv[1] * dv[1] + dv[2] * dv[2]) - 1.0f;
		const int px = dist > 0.5f ? (int)(H / dist) : (int)(H + H);
		const float fpx = (float)px;
		if (!(fpx > 4.0f))
			continue;
		const u32 fade = fpx <= 10.0f ? (u32)(int)(256.0f - (fpx - 4.0f) * 256.0f / 6.0f) & 0xffu : 0u;
		// SkidSet::Render 0x8019773c.
		for (int i = 0; i + 1 < s->n; i++) {
			float p0[3], h0[3], p1[3], h1[3];
			seg_get(&s->seg[i], p0, h0);
			seg_get(&s->seg[i + 1], p1, h1);
			const float v[4][3] = {
				{ p0[0] + h0[0], p0[1] + h0[1], p0[2] + h0[2] + 0.05f },
				{ p1[0] + h1[0], p1[1] + h1[1], p1[2] + h1[2] + 0.05f },
				{ p1[0] - h1[0], p1[1] - h1[1], p1[2] - h1[2] + 0.05f },
				{ p0[0] - h0[0], p0[1] - h0[1], p0[2] - h0[2] + 0.05f },
			};
			static const float uv[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
			const u32 b0 = s->seg[i].inten < fade ? 0 : (s->seg[i].inten - fade) & 0xffu;
			const u32 b1 = s->seg[i + 1].inten < fade ? 0 : (s->seg[i + 1].inten - fade) & 0xffu;
			// The vertex alpha (b >> 1) doubled by the GC's modulate: about b / 255.
			const float a0 = (float)((b0 >> 1) * 2) / 255.0f, a1 = (float)((b1 >> 1) * 2) / 255.0f;
			const float al[4] = { a0, a1, a1, a0 };
			model3d_decal_strip(s_tex[s->terrain], v, uv, al, 4, 0xffffffffu, true);
		}
		// Drawn: to the end of the made-or-drawn list.
		s->stamp = ++s_stamp;
		s_drawn++;
	}
}

void skids_stats(int* sets, int* segs, int* drawn) {
	int a = 0, b = 0;
	for (int k = 0; k < SKID_POOL; k++)
		if (s_set[k].used) {
			a++;
			b += s_set[k].n;
		}
	if (sets)
		*sets = a;
	if (segs)
		*segs = b;
	if (drawn)
		*drawn = s_drawn;
}
