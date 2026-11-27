/*
 * smokeable.c -- the race's smokeables (smokeable.h, TASKS.md #107; docs/retail_smokeables.md).
 *
 * A spawner starts as a virgin: its scenery instance, drawn here (track_pack.py leaves it out of
 * the sections). A car about to reach it converts it (ConvertToSmokeable): a CwSmoke in the
 * CollWorld that the cars' contacts push (collworld.c: ConsiderImpulse, the anchor) and that this
 * file moves (Smokeable::Move) and draws from its pose.
 *
 * PORT, against retail:
 *   - Retail converts a virgin when the World's broadphase finds a car's box on the virgin's (it is
 *     a StaticCollisionBody of type 2); here when a car's position, this frame's travel and a 3 m
 *     radius reach the spawner's box.
 *   - Retail's smokeables have witnesses with the track's polygons; here each is held up by the
 *     topology's plane under its CG (its hull's points below it get a bounce and friction impulse)
 *     and does not meet walls or other smokeables.
 *   - No Break (no child art in this data), no ApplyWindResistance (two models).
 *   - The emitters (info +0x84 the anchor group, +0x88 the break group): the break group's start
 *     at the first Awaken and follow the body while it is awake (ServiceEmitters); the anchor
 *     group's start where it stood when its anchor breaks (ActivateAnchorEmitters).
 *   - DeleteFarAwaySmokeableCollisionBodies: a loose smokeable asleep 300 m from the player goes,
 *     and its instance stays hidden for the race (as retail's, unless info +0xc0 respawns it).
 */
#include "smokeable.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "carsim.h"
#include "collision.h"
#include "dbglog.h"
#include "model3d.h"
#include "particles.h"
#include "trackworld.h"

#define INFO_TAG 0x00034026u
#define INFO_SIZE 0x100u
#define SPAWNER_TAG 0x00034027u
#define SPAWNER_SIZE 0x70u
#define MAX_INFO 128
#define MAX_SPAWNER 1024

#define SM_STEP 0.01f           // SmokeableMaximumTimeStep 0x803c2020
#define SM_GRAVITY 9.8f         // 0x803c0f00
#define SM_LIFT_PAD 0.05f       // DAT_80288b44
#define SM_LIFT_DECAY 0.2f      // r13-0x669c (0x803c2024), m/s
#define SM_BOX_HALF 1.5f        // DAT_80288b60 / b64: GJKBoxPoly with no hull
#define SM_SLEEP_CAR 0.1f       // ConsiderSleeping: c08 x ticks, c0c, c10
#define SM_SLEEP_GROUND 0.025f
#define SM_SLEEP_SPEED 0.1f
#define SM_VIRGIN_AFTER 2.0f    // CheckTimers be4
#define SM_FAR_AWAY 300.0f      // DeleteFarAway a38
#define SM_CAR_REACH 3.0f       // PORT: the car's half size for the conversion test

static void slog(const char* fmt, ...) {
	char b[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	dbglog_line("smokeable: ", b);
}

typedef struct {
	u32 hash;
	Model3D* m;
	float c[3], r;
} SmModel;

typedef struct {
	u32 key;                  // +0x80 the hull's hash (FindSmokeableInfo matches a spawner's +0)
	char name[24];            // +0x08
	float mass;               // +0x20 RigidBodyInfo
	float invI[3][3];         // +0x30's inverse
	float offset[3];          // +0xb0
	float respawn;            // +0xc0
	float threshold;          // +0xc4
	float bounce;             // +0xcc
	int terrain;              // MatchTerrainType(+0xd4)
	int category;             // MatchSmokeableCategory(+0xdc), +0xd8
	float friction;           // +0xe0
	u32 anchorFx, breakFx;    // +0x84 / +0x88: emitter groups (SpawnSmokeables' afxGetEmitters)
	const CollPolytope* hull; // FindGJKPolytope(+0x80, +0xb0), NULL: the box
	float hullMinZ;           // its bounding box's (BuildBoundingVolumes, +0xe4..)
	CollPolytope box;
} SmInfo;

enum { SP_VIRGIN, SP_LIVE, SP_GONE, SP_FILTERED };

typedef struct {
	int info;
	int inst;                 // SMOKE.BIN's, -1 none
	int model;                // -1 none
	float M[4][3];            // +0x30: rows x, y, z, position
	float bbMin[3], bbMax[3]; // +0x10 / +0x20
	int state;
	int slot;                 // SP_LIVE: the CollWorld smoke slot
} SmSpawner;

typedef struct {
	s16 sec, idx;
	u32 hash;
	u16 flags;
	int model;
	float w[4][3];
	float far;
	int spawner;              // this race's, -1: plain scenery here
} SmInst;

typedef struct {
	int spawner;
	float lift;               // +0x15c
	float created;
	float groundSince;        // -1 off the ground
	// The Smokeable's emitter lists (+0x484 anchor, +0x48c break) and their flags (+0x494: 1
	// started, 2 its velocity set; +0x495 the break group started).
	int anchorId[6], breakId[6];
	int nAnchor, nBreak;
	int anchorState;
	bool breakOn, anchored;
} SmSlot;

static struct {
	u8* file;
	SmModel* model;
	int nModel;
	SmInst* inst;
	int nInst;
	SmInfo* info;
	int nInfo;
	SmSpawner* sp;
	int nSp;
	SmSlot slot[CW_MAX_SMOKE];
	u8* hullBuf;              // the TRACKB coll_load read the hulls from
	CollWorld* world;
	bool reverse;
	int track;
	int converted, knocked, drawn;
} s_s;

static TopoCoord s_coord;  // the ground under each smokeable (14 KB: static)

static u32 rd32(const u8* p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
static s16 rd16(const u8* p) { return (s16)(p[0] | p[1] << 8); }
static float rdf(const u8* p) {
	const u32 v = rd32(p);
	float f;
	memcpy(&f, &v, 4);
	return f;
}

static u32 bstring_hash(const char* s) {
	u32 h = 0xffffffffu;
	while (*s) h = h * 33u + (u8)*s++;
	return h;
}

// MatchSmokeableCategory 0x801a7120 over SmokeableCategoryNameTable 0x802c6a78 (17 names; else 0).
static int match_category(u32 h) {
	static const char* const k_names[17] = {
		"NONE", "GARBAGE_BAG", "SHOPPING_CART", "METAL_FENCE", "TRAFFIC_CONE", "WATER_DRUM", "OIL_DRUM",
		"PARKING_METER", "ROAD_SIGN_METAL", "ROAD_SIGN_WOOD", "MARKET_STALL", "SANDWICH_BOARD",
		"SAW_HORSE", "METAL_SMALL", "METAL_BIG", "WOODBOX", "TRASHCAN"};
	for (int i = 0; i < 17; i++)
		if (bstring_hash(k_names[i]) == h)
			return i;
	return 0;
}

// MatchTerrainType 0x801a2764 over TerrainTypeInfoTable 0x802c5964's names.
static int match_terrain(u32 h) {
	static const char* const k_names[29] = {
		"NONE", "ROAD", "ROAD_WET", "ROAD_DRIFT", "ROAD_SMOKE_1", "ROAD_SMOKE_2", "ROAD_SMOKE_3",
		"ROAD_BRIDGE", "DIRT", "GRAVEL", "ROUGH_ROAD", "COBBLESTONE", "STAIRS", "PUDDLE",
		"DEEP_WATER", "GRASS", "SIDEWALK", "WOOD", "PLASTIC", "GLASS", "SOLID_WALL",
		"SEE_THROUGH_WALL", "PLANT", "POST", "PILLAR", "METAL_GRATE", "METAL", "CHAINLINK", "CAR"};
	for (int i = 0; i < 29; i++)
		if (bstring_hash(k_names[i]) == h)
			return i;
	return 0;
}

static bool inv3(const float a[3][3], float o[3][3]) {
	const float c00 = a[1][1] * a[2][2] - a[1][2] * a[2][1];
	const float c01 = a[1][2] * a[2][0] - a[1][0] * a[2][2];
	const float c02 = a[1][0] * a[2][1] - a[1][1] * a[2][0];
	const float det = a[0][0] * c00 + a[0][1] * c01 + a[0][2] * c02;
	if (fabsf(det) < 1e-20f)
		return false;
	const float id = 1.0f / det;
	o[0][0] = c00 * id;
	o[1][0] = c01 * id;
	o[2][0] = c02 * id;
	o[0][1] = (a[0][2] * a[2][1] - a[0][1] * a[2][2]) * id;
	o[1][1] = (a[0][0] * a[2][2] - a[0][2] * a[2][0]) * id;
	o[2][1] = (a[0][1] * a[2][0] - a[0][0] * a[2][1]) * id;
	o[0][2] = (a[0][1] * a[1][2] - a[0][2] * a[1][1]) * id;
	o[1][2] = (a[0][2] * a[1][0] - a[0][0] * a[1][2]) * id;
	o[2][2] = (a[0][0] * a[1][1] - a[0][1] * a[1][0]) * id;
	return true;
}

static void cross(float o[3], const float a[3], const float b[3]) {
	const float x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0];
	o[0] = x;
	o[1] = y;
	o[2] = z;
}
static float dot(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// v (row) x R: v0 R0 + v1 R1 + v2 R2.
static void row_mul(float o[3], const float v[3], const float R[3][3]) {
	for (int k = 0; k < 3; k++)
		o[k] = v[0] * R[0][k] + v[1] * R[1][k] + v[2] * R[2][k];
}

static int find_model(u32 h) {
	for (int i = 0; i < s_s.nModel; i++)
		if (s_s.model[i].hash == h)
			return s_s.model[i].m ? i : -1;
	return -1;
}

static bool load_file(const char* gameDir, const char* stream) {
	char path[256];
	snprintf(path, sizeof path, "%s/TRACKS/%s/SMOKE.BIN", gameDir, stream);
	FILE* f = fopen(path, "rb");
	if (!f)
		return false;
	fseek(f, 0, SEEK_END);
	const long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	s_s.file = size > 16 ? (u8*)malloc((size_t)size) : NULL;
	const bool ok = s_s.file && fread(s_s.file, 1, (size_t)size, f) == (size_t)size;
	fclose(f);
	if (!ok || memcmp(s_s.file, "SMOK", 4) || rd32(s_s.file + 4) != 1) {
		slog("%s: not a SMOKE.BIN v1 (run tools/stage.py)", path);
		return false;
	}
	const u32 nm = rd32(s_s.file + 8), ni = rd32(s_s.file + 12);
	if (16 + (u64)ni * 0x30 > (u64)size)
		return false;
	s_s.model = (SmModel*)calloc(nm ? nm : 1, sizeof(SmModel));
	s_s.inst = (SmInst*)calloc(ni ? ni : 1, sizeof(SmInst));
	if (!s_s.model || !s_s.inst)
		return false;
	u32 p = 16 + ni * 0x30;
	for (u32 i = 0; i < nm; i++) {
		if (p + 8 > (u32)size)
			return false;
		const u32 h = rd32(s_s.file + p), nb = rd32(s_s.file + p + 4);
		p += 8;
		if (nb > (u32)size - p || nb < 0x40)
			return false;
		SmModel* m = &s_s.model[s_s.nModel++];
		m->hash = h;
		char name[32];
		snprintf(name, sizeof name, "smoke %08lx", (unsigned long)h);
		m->m = model3d_load_mem(name, s_s.file + p, nb);
		const u8* hd = s_s.file + p;
		float d2 = 0.0f;
		for (int a = 0; a < 3; a++) {
			const float mn = rdf(hd + 0x18 + 4 * a), mx = rdf(hd + 0x24 + 4 * a);
			m->c[a] = 0.5f * (mn + mx);
			d2 += 0.25f * (mx - mn) * (mx - mn);
		}
		m->r = sqrtf(d2);
		p += (nb + 3u) & ~3u;
	}
	for (u32 i = 0; i < ni; i++) {
		const u8* q = s_s.file + 16 + i * 0x30;
		SmInst* t = &s_s.inst[s_s.nInst++];
		t->sec = rd16(q);
		t->idx = rd16(q + 2);
		t->hash = rd32(q + 4);
		t->flags = (u16)(q[8] | q[9] << 8);
		t->model = find_model(t->hash);
		for (int r = 0; r < 3; r++)
			for (int c = 0; c < 3; c++)
				t->w[r][c] = (float)rd16(q + 0x1c + 2 * (3 * r + c)) / 8192.0f;
		for (int c = 0; c < 3; c++)
			t->w[3][c] = rdf(q + 0x10 + 4 * c);
		t->far = rdf(q + 0x2c);
		t->spawner = -1;
	}
	return true;
}

// The bChunk walk over TRACKB for the infos and spawners.
static void walk(const u8* d, u32 lo, u32 hi, int depth) {
	for (u32 off = lo; off + 8 <= hi;) {
		const u32 id = rd32(d + off), n = rd32(d + off + 4);
		if (n > hi - off - 8)
			break;
		const u32 body = off + 8;
		if ((id & 0x80000000u) && depth < 4) {
			walk(d, body, body + n, depth + 1);
		} else if (id == INFO_TAG) {
			const u32 a = (body + 15u) & ~15u;
			for (u32 r = a; r + INFO_SIZE <= body + n && s_s.nInfo < MAX_INFO; r += INFO_SIZE) {
				const u8* q = d + r;
				SmInfo* in = &s_s.info[s_s.nInfo];
				memset(in, 0, sizeof *in);
				in->key = rd32(q + 0x80);
				memcpy(in->name, q + 8, sizeof in->name - 1);
				in->mass = rdf(q + 0x20);
				float I[3][3];
				for (int i = 0; i < 3; i++)
					for (int k = 0; k < 3; k++)
						I[i][k] = rdf(q + 0x30 + 16 * i + 4 * k);
				if (!inv3(I, in->invI) || !(in->mass > 0.0f)) {
					slog("info %s: mass %.4f, no inverse inertia -- left out", in->name, (double)in->mass);
					continue;
				}
				for (int c = 0; c < 3; c++)
					in->offset[c] = rdf(q + 0xb0 + 4 * c);
				in->respawn = rdf(q + 0xc0);
				in->threshold = rdf(q + 0xc4);
				in->bounce = rdf(q + 0xcc);
				in->terrain = match_terrain(rd32(q + 0xd4));
				in->category = match_category(rd32(q + 0xdc));
				in->friction = rdf(q + 0xe0);
				in->anchorFx = rd32(q + 0x84);
				in->breakFx = rd32(q + 0x88);
				s_s.nInfo++;
			}
		} else if (id == SPAWNER_TAG) {
			const u32 a = (body + 15u) & ~15u;
			for (u32 r = a; r + SPAWNER_SIZE <= body + n && s_s.nSp < MAX_SPAWNER; r += SPAWNER_SIZE) {
				const u8* q = d + r;
				const u32 key = rd32(q);
				int info = -1;
				for (int i = 0; i < s_s.nInfo; i++)
					if (s_s.info[i].key == key) {
						info = i;
						break;
					}
				SmSpawner* s = &s_s.sp[s_s.nSp++];
				memset(s, 0, sizeof *s);
				s->info = info;
				s->model = find_model(rd32(q + 8));
				s->inst = -1;
				const s16 sec = rd16(q + 4), idx = rd16(q + 6);
				for (int i = 0; i < s_s.nInst; i++)
					if (s_s.inst[i].sec == sec && s_s.inst[i].idx == idx) {
						s->inst = i;
						break;
					}
				for (int c = 0; c < 3; c++) {
					s->bbMin[c] = rdf(q + 0x10 + 4 * c);
					s->bbMax[c] = rdf(q + 0x20 + 4 * c);
				}
				for (int k = 0; k < 4; k++)
					for (int c = 0; c < 3; c++)
						s->M[k][c] = rdf(q + 0x30 + 16 * k + 4 * c);
				// FilterSmokeablePerTrack 0x801a8200: track 1201 reverse, two models near
				// (660, 0) (DAT_80288a6c / a74, +-20 a70).
				const u32 mh = rd32(q + 8);
				const bool filtered = s_s.track == 1201 && s_s.reverse &&
				                      (mh == bstring_hash("XO_CONSTRUCSIGNA_1B_00") || mh == bstring_hash("XO_PYLONA_1B_00")) &&
				                      fabsf(s->M[3][0] - 660.0f) <= 20.0f && fabsf(s->M[3][1]) <= 20.0f;
				// SpawnSmokeables: no info, no virgin (and SmokeableNotifySceneryLoader hides the
				// instance of a spawner with no virgin).
				s->state = filtered || info < 0 ? SP_FILTERED : SP_VIRGIN;
				if (s->inst >= 0)
					s_s.inst[s->inst].spawner = s_s.nSp - 1;
			}
		}
		off = body + n;
	}
}

bool smokeable_load(const char* gameDir, const char* stream, const u8* trackb, u32 len, int track, bool reverse) {
	smokeable_free();
	s_s.reverse = reverse;
	s_s.track = track;
	topo_coord_init(&s_coord);
	if (!trackb || !load_file(gameDir, stream)) {
		smokeable_free();
		return false;
	}
	s_s.info = (SmInfo*)calloc(MAX_INFO, sizeof(SmInfo));
	s_s.sp = (SmSpawner*)calloc(MAX_SPAWNER, sizeof(SmSpawner));
	if (!s_s.info || !s_s.sp) {
		smokeable_free();
		return false;
	}
	// The hulls (0x80034020 in the race's TRACKB): coll_load reads them in place and
	// MoveCenterOfGravity writes their points, so the buffer is taken writable. It is
	// trackworld.c's heap copy of the TRACKB, and nothing else reads those chunks.
	s_s.hullBuf = (u8*)trackb;
	const int nh = coll_load(s_s.hullBuf, len);
	// Two passes: the infos first (a spawner names its info by the hull's hash).
	walk(trackb, 0, len, 0);
	int boxes = 0;
	for (int i = 0; i < s_s.nInfo; i++) {
		SmInfo* in = &s_s.info[i];
		in->hull = coll_find(in->key, in->offset);
		if (!in->hull) {
			coll_box_init(&in->box, -SM_BOX_HALF, -SM_BOX_HALF, -SM_BOX_HALF, SM_BOX_HALF, SM_BOX_HALF, SM_BOX_HALF);
			boxes++;
		}
		float mn[3], mx[3];
		coll_bounding_box(in->hull ? in->hull : &in->box, mn, mx);
		in->hullMinZ = mn[2];
	}
	int virgins = 0, filtered = 0, noInst = 0;
	for (int i = 0; i < s_s.nSp; i++) {
		virgins += s_s.sp[i].state == SP_VIRGIN;
		filtered += s_s.sp[i].state == SP_FILTERED;
		noInst += s_s.sp[i].inst < 0;
	}
	slog("%s: %d models, %d instances; %d infos (%d hulls loaded, %d boxes), %d spawners (%d virgins, %d "
	     "filtered, %d with no instance)",
	     stream, s_s.nModel, s_s.nInst, s_s.nInfo, nh, boxes, s_s.nSp, virgins, filtered, noInst);
	{
		int cats[17] = {0};
		for (int i = 0; i < s_s.nInfo; i++)
			cats[s_s.info[i].category]++;
		char b[160];
		int o = 0;
		for (int c = 0; c < 17 && o < (int)sizeof b - 8; c++)
			o += snprintf(b + o, sizeof b - o, " %d", cats[c]);
		slog("infos by SmokeableCategory (NONE .. TRASHCAN):%s", b);
		int fx = 0;
		for (int i = 0; i < s_s.nInfo; i++)
			if (s_s.info[i].anchorFx || s_s.info[i].breakFx)
				fx++, slog("info %s: emitter groups %08lX (anchor), %08lX (break)", s_s.info[i].name,
				            (unsigned long)s_s.info[i].anchorFx, (unsigned long)s_s.info[i].breakFx);
		slog("%d info(s) with emitters", fx);
	}
	return true;
}

static void slot_fx_stop(SmSlot* sl) {  // ~Smokeable: RemoveAutoEmitter for each started
	for (int i = 0; i < sl->nAnchor; i++)
		particles_detach(sl->anchorId[i]);
	for (int i = 0; i < sl->nBreak; i++)
		particles_detach(sl->breakId[i]);
	sl->nAnchor = sl->nBreak = 0;
	sl->anchorState = 0;
	sl->breakOn = false;
}

static void slot_release(int k) {
	slot_fx_stop(&s_s.slot[k]);
	if (s_s.world)
		coll_world_smoke_free(s_s.world, k);
	s_s.slot[k].spawner = -1;
}

void smokeable_free(void) {
	for (int k = 0; k < CW_MAX_SMOKE; k++)
		if (s_s.slot[k].spawner >= 0)
			slot_fx_stop(&s_s.slot[k]);
	if (s_s.world)
		for (int k = 0; k < CW_MAX_SMOKE; k++)
			if (s_s.world->smoke[k].used)
				coll_world_smoke_free(s_s.world, k);
	if (s_s.hullBuf)
		coll_unload(s_s.hullBuf);
	for (int i = 0; i < s_s.nModel; i++)
		model3d_free(s_s.model[i].m);
	free(s_s.model);
	free(s_s.inst);
	free(s_s.info);
	free(s_s.sp);
	free(s_s.file);
	memset(&s_s, 0, sizeof s_s);
	for (int k = 0; k < CW_MAX_SMOKE; k++)
		s_s.slot[k].spawner = -1;
}

static float smoke_ground(const float p[3], float n[3], int* terrain, bool* hit) {
	return trackworld_elevation(&s_coord, p, terrain, n, hit);
}

// ConvertToSmokeable 0x801a8c6c + the Smokeable ctor 0x801a8e6c + SetInitialPosition 0x801a9548.
static bool convert(CollWorld* w, int si) {
	SmSpawner* sp = &s_s.sp[si];
	int k = -1;
	for (int i = 0; i < CW_MAX_SMOKE; i++)
		if (!w->smoke[i].used) {
			k = i;
			break;
		}
	if (k < 0)
		return false;  // bIsSlotPoolFull: the virgin stays
	const SmInfo* in = &s_s.info[sp->info];
	CwSmoke* s = &w->smoke[k];
	memset(s, 0, sizeof *s);
	s->used = true;
	s->awake = false;
	s->own = in->box;
	s->prim = in->hull ? in->hull : &s->own;
	for (int r = 0; r < 3; r++)
		for (int c = 0; c < 3; c++)
			s->R[r][c] = sp->M[r][c];
	float off[3];
	row_mul(off, in->offset, s->R);
	for (int c = 0; c < 3; c++)
		s->pos[c] = sp->M[3][c] + off[c];  // SetInitialPosition: the CG
	s->massInv = 1.0f / in->mass;
	memcpy(s->invI, in->invI, sizeof s->invI);
	memcpy(s->offset, in->offset, sizeof s->offset);
	s->threshold = in->threshold;
	s->bounce = in->bounce;
	s->friction = in->friction;
	s->terrain = in->terrain;
	s->category = in->category;
	s->rolled = false;
	s->touchCar = -1000.0f;
	s->awokeAt = -1.0f;
	float minZ = in->hullMinZ;
	// The lift: the hull's lowest point (the CG's z + (min z + offset z) x the normal's z)
	// 0.05 over the road, when it is below that.
	float lift = 0.0f;
	{
		float n[3];
		bool hit = false;
		const float e = smoke_ground(sp->M[3], n, NULL, &hit);
		if (hit) {
			const float l = e - ((minZ + in->offset[2]) * n[2] + sp->M[3][2]) + SM_LIFT_PAD;
			if (l > 0.0f)
				lift = l;
		}
	}
	s->pos[2] += lift;
	const float rad = sqrtf((sp->bbMax[0] - sp->bbMin[0]) * (sp->bbMax[0] - sp->bbMin[0]) +
	                        (sp->bbMax[1] - sp->bbMin[1]) * (sp->bbMax[1] - sp->bbMin[1])) * 0.5f;
	s->radiusXY = rad > 0.5f ? rad : 0.5f;
	for (int c = 0; c < 2; c++) {
		s->bbMin[c] = s->pos[c] - s->radiusXY;
		s->bbMax[c] = s->pos[c] + s->radiusXY;
	}
	SmSlot* sl = &s_s.slot[k];
	sl->spawner = si;
	sl->lift = lift;
	sl->created = w->clock;
	sl->groundSince = -1.0f;
	sl->nAnchor = sl->nBreak = 0;
	sl->anchorState = 0;
	sl->breakOn = false;
	sl->anchored = in->threshold != 0.0f;
	sp->state = SP_LIVE;
	sp->slot = k;
	s_s.converted++;
	return true;
}

// Back to the virgin (CheckTimers: never pushed, or its respawn time up).
static void revert(int k) {
	const int si = s_s.slot[k].spawner;
	slot_release(k);
	if (si >= 0)
		s_s.sp[si].state = SP_VIRGIN;
}

// The loose one farthest from `player` that is asleep, or -1.
static int far_sleeper(const CollWorld* w, const float player[3]) {
	int best = -1;
	float bd = -1.0f;
	for (int k = 0; k < CW_MAX_SMOKE; k++) {
		const CwSmoke* s = &w->smoke[k];
		if (!s->used || s->awake || s->threshold != 0.0f || s_s.slot[k].spawner < 0)
			continue;
		const float dx = s->pos[0] - player[0], dy = s->pos[1] - player[1];
		const float d = dx * dx + dy * dy;
		if (d > bd) {
			bd = d;
			best = k;
		}
	}
	return best;
}

void smokeable_pre_step(CollWorld* w, const CwCarStep st[CW_MAX_CARS], float dt) {
	if (!s_s.nSp)
		return;
	s_s.world = w;
	// A slot the CollWorld lost (coll_world_init on a restart): its virgin stands again.
	for (int k = 0; k < CW_MAX_SMOKE; k++)
		if (s_s.slot[k].spawner >= 0 && !w->smoke[k].used) {
			s_s.sp[s_s.slot[k].spawner].state = SP_VIRGIN;
			slot_fx_stop(&s_s.slot[k]);
			s_s.slot[k].spawner = -1;
		}
	for (int c = 0; c < CW_MAX_CARS; c++) {
		if (!st[c].sim)
			continue;
		float p[3], v[3];
		carsim_position(st[c].sim, p);
		carsim_velocity(st[c].sim, v);
		const float q[3] = { p[0] + v[0] * dt, p[1] + v[1] * dt, p[2] + v[2] * dt };
		float lo[3], hi[3];
		for (int a = 0; a < 3; a++) {
			lo[a] = (p[a] < q[a] ? p[a] : q[a]) - SM_CAR_REACH;
			hi[a] = (p[a] > q[a] ? p[a] : q[a]) + SM_CAR_REACH;
		}
		for (int i = 0; i < s_s.nSp; i++) {
			SmSpawner* sp = &s_s.sp[i];
			if (sp->state != SP_VIRGIN)
				continue;
			if (sp->bbMax[0] < lo[0] || sp->bbMin[0] > hi[0] || sp->bbMax[1] < lo[1] || sp->bbMin[1] > hi[1] ||
			    sp->bbMax[2] < lo[2] || sp->bbMin[2] > hi[2])
				continue;
			if (!convert(w, i)) {
				// PORT: room by DeleteFarAway's rule, the loose one farthest from this car.
				const int k = far_sleeper(w, p);
				if (k < 0)
					continue;
				s_s.sp[s_s.slot[k].spawner].state = SP_GONE;
				slot_release(k);
				if (!convert(w, i))
					continue;
			}
		}
	}
}

// The ground under the CG as a plane: each hull point below it gets a contact impulse (bounce,
// friction) and the body is lifted out.
static bool ground_contact(CwSmoke* s, const CollPolytope* prim, float e, const float n[3]) {
	const int nv = prim->numVerts;
	float deepest = 0.0f;
	bool touch = false;
	float M[3][3];
	coll_smoke_world_inv_inertia(s, M);
	for (int i = 0; i < nv; i++) {
		float lp[3], r[3];
		coll_point(prim, i, lp);
		row_mul(r, lp, s->R);
		const float wp[3] = { s->pos[0] + r[0], s->pos[1] + r[1], s->pos[2] + r[2] };
		// the plane through (x, y, e) under the CG
		const float d = r[0] * n[0] + r[1] * n[1] + (wp[2] - e) * n[2];
		if (d >= 0.0f)
			continue;
		touch = true;
		if (d < deepest)
			deepest = d;
		float wr[3], vp[3];
		cross(wr, s->w, r);
		for (int c = 0; c < 3; c++)
			vp[c] = s->v[c] + wr[c];
		const float vn = dot(vp, n);
		if (vn >= 0.0f)
			continue;
		float rn[3], t[3], u[3];
		cross(rn, r, n);
		row_mul(t, rn, M);
		cross(u, t, r);
		const float k = s->massInv + dot(u, n);
		if (k <= 0.0f)
			continue;
		const float jn = -(1.0f + s->bounce) * vn / k;
		float J[3];
		for (int c = 0; c < 3; c++)
			J[c] = n[c] * jn;
		// Coulomb friction against the sliding velocity, at most what stops it.
		float vt[3];
		for (int c = 0; c < 3; c++)
			vt[c] = vp[c] - n[c] * vn;
		const float vtl = sqrtf(dot(vt, vt));
		if (vtl > 1e-4f) {
			float jt = s->friction * jn;
			const float stop = vtl / k;
			if (jt > stop)
				jt = stop;
			for (int c = 0; c < 3; c++)
				J[c] -= vt[c] / vtl * jt;
		}
		coll_smoke_apply_impulse(s, J, r);
		coll_smoke_world_inv_inertia(s, M);
	}
	if (deepest < 0.0f)
		s->pos[2] -= deepest / n[2];  // out of the road, straight up (n z >= 0.2)
	return touch;
}

static void orthonormalize(float R[3][3]) {
	float l = sqrtf(dot(R[0], R[0]));
	for (int c = 0; c < 3; c++)
		R[0][c] /= l > 1e-6f ? l : 1.0f;
	const float d = dot(R[0], R[1]);
	for (int c = 0; c < 3; c++)
		R[1][c] -= R[0][c] * d;
	l = sqrtf(dot(R[1], R[1]));
	for (int c = 0; c < 3; c++)
		R[1][c] /= l > 1e-6f ? l : 1.0f;
	cross(R[2], R[0], R[1]);
}

// Smokeable::Move 0x801a9c98 for slot k.
static void move(CollWorld* w, int k, float dt) {
	CwSmoke* s = &w->smoke[k];
	SmSlot* sl = &s_s.slot[k];
	if (s->awake) {
		float n[3];
		bool hit = false;
		const float e = smoke_ground(s->pos, n, NULL, &hit);
		if (!hit || n[2] < 0.2f) {
			n[0] = n[1] = 0.0f;
			n[2] = 1.0f;
		}
		const int steps = (int)(dt / SM_STEP) + 1;
		const float h = dt / (float)steps;
		bool ground = false;
		for (int i = 0; i < steps; i++) {
			s->v[2] -= SM_GRAVITY * h;  // IntegrateEuler: the gravity force
			for (int c = 0; c < 3; c++)
				s->pos[c] += s->v[c] * h;
			// R' = R + h (w x each row)
			float dR[3][3];
			for (int r = 0; r < 3; r++)
				cross(dR[r], s->w, s->R[r]);
			for (int r = 0; r < 3; r++)
				for (int c = 0; c < 3; c++)
					s->R[r][c] += dR[r][c] * h;
			orthonormalize(s->R);  // eOrthonormalizeMatrix
			if (hit)
				ground |= ground_contact(s, s->prim, e, n);
		}
		if (ground) {
			if (sl->groundSince < 0.0f)
				sl->groundSince = w->clock;
		} else {
			sl->groundSince = -1.0f;
		}
		// ConsiderSleeping 0x801aa8b4 (PORT: the ground contact stands in for its Collision).
		if (w->clock - s->touchCar > SM_SLEEP_CAR && sl->groundSince >= 0.0f &&
		    w->clock - sl->groundSince > SM_SLEEP_GROUND && sqrtf(dot(s->v, s->v)) < SM_SLEEP_SPEED &&
		    sqrtf(dot(s->w, s->w)) < SM_SLEEP_SPEED) {
			s->awake = false;  // PutToSleep 0x801aaa94
			memset(s->v, 0, sizeof s->v);
			memset(s->w, 0, sizeof s->w);
		}
		// PositionChanged: the box.
		for (int c = 0; c < 2; c++) {
			s->bbMin[c] = s->pos[c] - s->radiusXY;
			s->bbMax[c] = s->pos[c] + s->radiusXY;
		}
		if (s->threshold == 0.0f) {
			sl->lift -= dt * SM_LIFT_DECAY;
			if (sl->lift < 0.0f)
				sl->lift = 0.0f;
		}
	}
}

// The model's matrix (rows, position in row 3): Move's, the CG less offset R, z less the lift.
static void model_matrix(const CwSmoke* s, const SmSlot* sl, float m[4][4]) {
	float off[3];
	row_mul(off, s->offset, s->R);
	memset(m, 0, 16 * sizeof(float));
	for (int r = 0; r < 3; r++)
		memcpy(m[r], s->R[r], 3 * sizeof(float));
	for (int c = 0; c < 3; c++)
		m[3][c] = s->pos[c] - off[c];
	m[3][2] -= sl->lift;
	m[3][3] = 1.0f;
}

// Awaken's break group, ActivateAnchorEmitters' anchor group, and ServiceEmitters 0x801aa264.
static void service_emitters(const CwSmoke* s, SmSlot* sl, const SmSpawner* sp, const SmInfo* in) {
	float m[4][4];
	if (!sl->breakOn && s->awokeAt >= 0.0f) {
		// Awaken 0x801aaad4: the break group, once (+0x495).
		sl->breakOn = true;
		model_matrix(s, sl, m);
		sl->nBreak = particles_attach(in->breakFx, m, sl->breakId, 6);
	}
	if (sl->anchored && sl->anchorState == 0 && s->threshold == 0.0f) {
		// ConsiderImpulse past the anchor: ActivateAnchorEmitters 0x801aa598 at the placement
		// (SetInitialPosition gave both lists the spawner's matrix).
		float pm[4][4] = { { 0 } };
		for (int r = 0; r < 4; r++)
			memcpy(pm[r], sp->M[r], 3 * sizeof(float));
		pm[3][3] = 1.0f;
		sl->nAnchor = particles_attach(in->anchorFx, pm, sl->anchorId, 6);
		sl->anchorState = 1;
		if (sl->nAnchor || sl->nBreak)
			slog("%s: %d anchor, %d break emitter(s) going", in->name, sl->nAnchor, sl->nBreak);
	}
	if (!s->awake)
		return;
	model_matrix(s, sl, m);
	for (int i = 0; i < sl->nBreak; i++)
		particles_attach_set(sl->breakId[i], m, s->v);
	if (sl->anchorState == 1) {
		for (int i = 0; i < sl->nAnchor; i++)
			particles_attach_set(sl->anchorId[i], NULL, s->v);
		sl->anchorState = 2;
	}
}

void smokeable_update(CollWorld* w, float dt, const float player[3]) {
	if (!s_s.nSp)
		return;
	s_s.world = w;
	for (int k = 0; k < CW_MAX_SMOKE; k++) {
		if (s_s.slot[k].spawner < 0 || !w->smoke[k].used)
			continue;
		CwSmoke* s = &w->smoke[k];
		SmSlot* sl = &s_s.slot[k];
		const SmSpawner* sp = &s_s.sp[sl->spawner];
		const SmInfo* in = &s_s.info[sp->info];
		move(w, k, dt);
		service_emitters(s, sl, sp, in);
		// CheckTimers 0x801aa3f4.
		if (s->awokeAt < 0.0f) {
			if (s->witnesses <= 0 && w->clock - sl->created > SM_VIRGIN_AFTER) {
				revert(k);
				continue;
			}
		} else {
			if (in->respawn != 0.0f && w->clock - s->awokeAt >= in->respawn) {
				revert(k);  // PORT: vt +0x104 taken as restoring the virgin
				continue;
			}
		}
		// DeleteFarAwaySmokeableCollisionBodies: a loose one asleep far from the player.
		if (player && !s->awake && s->threshold == 0.0f) {
			const float dx = s->pos[0] - player[0], dy = s->pos[1] - player[1];
			if (dx * dx + dy * dy > SM_FAR_AWAY * SM_FAR_AWAY) {
				s_s.sp[sl->spawner].state = SP_GONE;
				slot_release(k);
			}
		}
	}
	// The log: each anchor that broke this frame.
	static bool s_loose[CW_MAX_SMOKE];
	for (int k = 0; k < CW_MAX_SMOKE; k++) {
		const bool loose = s_s.slot[k].spawner >= 0 && w->smoke[k].used && w->smoke[k].awokeAt >= 0.0f;
		if (loose && !s_loose[k]) {
			const SmSpawner* sp = &s_s.sp[s_s.slot[k].spawner];
			s_s.knocked++;
			slog("%s (category %d) knocked loose at (%.1f, %.1f, %.1f), v %.1f m/s", s_s.info[sp->info].name,
			     s_s.info[sp->info].category,
			     (double)w->smoke[k].pos[0], (double)w->smoke[k].pos[1], (double)w->smoke[k].pos[2],
			     (double)sqrtf(dot(w->smoke[k].v, w->smoke[k].v)));
		}
		s_loose[k] = loose;
	}
}

// Whether a sphere is inside the clip space's four side planes (worldobj.c's).
static bool sphere_in_view(const C3D_Mtx* vp, const float p[3], float r) {
	for (int axis = 0; axis < 2; axis++)
		for (int sgn = -1; sgn <= 1; sgn += 2) {
			const float pl[4] = { vp->r[3].x + (float)sgn * vp->r[axis].x, vp->r[3].y + (float)sgn * vp->r[axis].y,
				                  vp->r[3].z + (float)sgn * vp->r[axis].z, vp->r[3].w + (float)sgn * vp->r[axis].w };
			const float len = sqrtf(pl[0] * pl[0] + pl[1] * pl[1] + pl[2] * pl[2]);
			if (len > 0.0f && pl[0] * p[0] + pl[1] * p[1] + pl[2] * p[2] + pl[3] < -r * len)
				return false;
		}
	return true;
}

#define DRAW_MAX 256
typedef struct {
	int model;
	float w[4][3];
} SmDraw;

static bool add_draw(SmDraw* d, int* n, int model, const float w[4][3], const C3D_Mtx* vp, const float eye[3],
                     float far) {
	if (model < 0 || *n >= DRAW_MAX)
		return false;
	const SmModel* m = &s_s.model[model];
	float c[3];
	for (int k = 0; k < 3; k++)
		c[k] = m->c[0] * w[0][k] + m->c[1] * w[1][k] + m->c[2] * w[2][k] + w[3][k];
	const float dx = w[3][0] - eye[0], dy = w[3][1] - eye[1], dz = w[3][2] - eye[2];
	if (dx * dx + dy * dy + dz * dz > far * far || !sphere_in_view(vp, c, m->r))
		return false;
	d[*n].model = model;
	memcpy(d[*n].w, w, sizeof d[*n].w);
	(*n)++;
	return true;
}

void smokeable_draw(const C3D_Mtx* vp, const float eye[3]) {
	s_s.drawn = 0;
	if (!s_s.nInst)
		return;
	static SmDraw d[DRAW_MAX];
	int n = 0;
	// The player views' ExcludeFlags (track_pack.py's notes): 0x12 | (forward 0x08, reverse 0x04).
	const u16 excl = (u16)(0x12 | (s_s.reverse ? 0x04 : 0x08));
	for (int i = 0; i < s_s.nInst; i++) {
		const SmInst* t = &s_s.inst[i];
		if (t->spawner >= 0 && s_s.sp[t->spawner].state != SP_VIRGIN)
			continue;  // loose, gone or filtered (SetSceneryVisibility: 0x10)
		if (((t->flags & 0xff) ^ 0x60) & excl)
			continue;
		float w[4][3];
		memcpy(w, t->w, sizeof w);
		if (s_s.reverse && (t->flags & 0x400) && !(t->flags & 0x200))
			for (int r = 0; r < 3; r++)
				w[r][0] = -w[r][0];  // FlipObjectsOnBackwardsTrack: Rotation[0], [3], [6]
		add_draw(d, &n, t->model, w, vp, eye, t->far);
	}
	// The loose ones: Move's matrix, pos - offset R, z - the lift.
	for (int k = 0; s_s.world && k < CW_MAX_SMOKE; k++) {
		const SmSlot* sl = &s_s.slot[k];
		const CwSmoke* s = &s_s.world->smoke[k];
		if (sl->spawner < 0 || !s->used)
			continue;
		const SmSpawner* sp = &s_s.sp[sl->spawner];
		float w[4][3], off[3];
		memcpy(w, s->R, sizeof s->R);
		row_mul(off, s->offset, s->R);
		for (int c = 0; c < 3; c++)
			w[3][c] = s->pos[c] - off[c];
		w[3][2] -= sl->lift;
		const float far = sp->inst >= 0 ? s_s.inst[sp->inst].far : 300.0f;
		add_draw(d, &n, sp->model, w, vp, eye, far);
	}
	s_s.drawn = n;
	for (int pass = MODEL3D_OPAQUE; pass <= MODEL3D_BLENDED; pass++)
		for (int i = 0; i < n; i++) {
			C3D_Mtx at, mvp;
			Mtx_Zeros(&at);
			for (int r = 0; r < 3; r++) {
				at.r[r].x = d[i].w[0][r];
				at.r[r].y = d[i].w[1][r];
				at.r[r].z = d[i].w[2][r];
				at.r[r].w = d[i].w[3][r];
			}
			at.r[3].w = 1.0f;
			Mtx_Multiply(&mvp, vp, &at);
			model3d_draw(s_s.model[d[i].model].m, &mvp, (Model3DPass)pass);
		}
}

void smokeable_stats(int* spawners, int* live, int* knocked, int* drawn) {
	int l = 0;
	for (int k = 0; k < CW_MAX_SMOKE; k++)
		l += s_s.slot[k].spawner >= 0;
	if (spawners)
		*spawners = s_s.nSp;
	if (live)
		*live = l;
	if (knocked)
		*knocked = s_s.knocked;
	if (drawn)
		*drawn = s_s.drawn;
}
