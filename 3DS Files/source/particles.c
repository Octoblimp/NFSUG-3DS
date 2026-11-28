/* NFSUG-3DS particles.c -- new for UG1 (#100): retail's Acid FX particles. See particles.h. */
#include "particles.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "carparts.h"
#include "dbglog.h"
#include "model3d.h"

#define DATA_CHUNK    0x35021
#define EMITTER_CHUNK 0x35020

// PORT: the pools, smaller than retail's (afxInit 0x800138a8: 1000 particles, 400 groups, 600
// emitters) for the 3DS's CPU and the draw.
#define MAX_PARTS    600
#define MAX_GROUPS   200
#define MAX_COPIES   400
#define MAX_BINDINGS 160
#define MAX_LIB      128
#define MAX_AUTO     128
#define MAX_ATTACH   64   // the smokeables' emitters (32 smokeables, up to 4 + 2 each in this data)

// AcidEmitterData (0x220), as the file has it (little-endian on the PC data, as the 3DS reads it).
typedef struct {
	u32 node[2];
	u32 nameHash, texHash, groupHash, texInfo;
	s8 disc, sheetW, sheetH, animFps, randStart, randRot, motionLive, pad0;
	float onCycle, onVar, offCycle, offVar;      // +0x20
	float num, numVar, life, lifeVar;            // +0x30
	float speed, speedVar, angleRange, spread;   // +0x40
	float inherit, inheritVar;                   // +0x50
	u32 carPos, pad1;                            // +0x58
	float volCenter[4], volExtent[4];            // +0x60 / +0x70
	float farClip, gravity, drag, maxPix;        // +0x80
	float keys[4], colourM[4][4], size[4], relAngle[4];  // +0x90 .. +0xF0
	float colourB[4][4], extraB[4][4];           // +0x100 / +0x140: rows t^3, t^2, t, 1
	char name[64], tex[48], group[48];           // +0x180 / +0x1C0 / +0x1F0
} AcidData;
_Static_assert(sizeof(AcidData) == 0x220, "AcidEmitterData");

// AcidEmitter (0xC0) in the file.
typedef struct {
	u32 node[2];
	u32 nameHash, dataHash;
	s32 state;
	float cycle, countdown;
	u32 data, lastGroup, seed;
	s32 dontEmit;
	u32 pad;
	float world[4][4];  // +0x30
	float inheritVel[4];
	char name[64];
} AcidEmitterFile;
_Static_assert(sizeof(AcidEmitterFile) == 0xC0, "AcidEmitter");

enum { ST_OFF, ST_ON, ST_DISABLED, ST_LIBRARY };

typedef struct {
	const AcidData* d;
	int state;
	float cycle, countdown;
	u32 seed;
	int lastGroup;      // AcidEmitter +0x20 (an index, -1 none)
	int lastCar;
	float local[4][4];  // the file's LocalWorld
	float world[4][4];  // this trigger's
	float inheritVel[3];
	int dontEmit;       // AcidEmitter +0x28: the draws are made, no particle
} Emitter;

typedef struct {
	bool used;
	const AcidData* d;
	const Emitter* e;
	int car;            // -1: none
	int head;           // particle list
	int count;
} Group;

typedef struct {
	float pos[3], dir[3];
	float speed, inherit;
	s32 life;           // 1/1024 s ticks
	u8 frame;
	s16 next;
} Part;

typedef struct {
	int owner;          // car slot, -1 the terrain lists
	u32 group;
	int first, n;       // in s_copy
} Binding;

static const AcidData* s_lib[MAX_LIB];      // GLOBALB's data, by index
static int s_nLibData;
static Emitter s_libEm[MAX_LIB];           // its LIBRARY emitters
static int s_nLib;
static const AcidData* s_trackData[64];
static int s_nTrackData;
static Emitter s_auto[MAX_AUTO];
static int s_nAuto;
static Emitter s_copy[MAX_COPIES];
static int s_nCopy;
static Emitter s_att[MAX_ATTACH];          // particles_attach's: auto emitters with an owner
static bool s_attUsed[MAX_ATTACH];
static Binding s_bind[MAX_BINDINGS];
static int s_nBind;
static Group s_group[MAX_GROUPS];
static Part s_part[MAX_PARTS];
static int s_freePart;
static int s_nParts, s_drawn;
static u32 s_seed = 0x2545f491u;  // AcidRandomSeed 0x803c0b18 (PORT: its start value not traced)
static float s_eye[3];
static PCarFrame s_car[PFX_MAX_CARS];
static bool s_carOk[PFX_MAX_CARS];
static Model3D* s_pack;
static bool s_init, s_loaded;
static u32 s_terrHash[PTERRAIN_COUNT][7];
static u32 s_carFxHash[PFX_CAR_EFFECTS];

static void plog(const char* fmt, ...) {
	char b[200];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	dbglog_line("particles: ", b);
}

// TerrainTypeInfoTable 0x802c5964 (0x94 per type): +0x30 the collision priority, then the seven
// TerrainEffects' {group, min, max} at +0x40.
typedef struct {
	const char* g;
	float mn, mx;
} TerrFx;
static const struct {
	float prio;
	TerrFx fx[7];
} k_terrain[PTERRAIN_COUNT] = {
	{ 0.1f, { { 0, 50, 100 }, { 0, 50, 100 }, { 0, 50, 100 }, { 0, 50, 100 }, { 0, 50, 100 }, { 0, 50, 100 }, { 0, 20, 50 } } },  // NONE
	{ 0.1f, { { "XETT_ROAD_DR", 20, 100 }, { 0, 50, 100 }, { "XETT_ROAD_SK", 5, 40 }, { "XETT_ROAD_SP", 2, 200 }, { "XEBO_ROAD", 1, 2 }, { 0, 50, 100 }, { 0, 50, 50 } } },  // ROAD
	{ 0.1f, { { "XETT_ROAD_DR", 20, 100 }, { 0, 50, 100 }, { "XETT_ROAD_SK", 5, 40 }, { "XETT_ROAD_SP", 2, 200 }, { "XEBO_ROAD", 1, 2 }, { 0, 50, 100 }, { 0, 50, 50 } } },  // ROAD_WET
	{ 0.1f, { { "XETT_ROAD_DR", 20, 100 }, { 0, 50, 100 }, { "XETT_ROAD_SK", 5, 40 }, { "XETT_ROAD_SP", 2, 200 }, { "XEBO_ROAD", 1, 2 }, { 0, 50, 100 }, { 0, 50, 50 } } },  // ROAD_DRIFT
	{ 0.1f, { { 0, 20, 100 }, { 0, 50, 100 }, { "XEM_ROADSKBLUE", 5, 40 }, { 0, 2, 200 }, { "XEBO_ROAD", 1, 2 }, { 0, 50, 100 }, { 0, 50, 50 } } },  // ROAD_SMOKE_1
	{ 0.1f, { { 0, 20, 100 }, { 0, 50, 100 }, { "XEM_ROADSKYELW", 5, 40 }, { 0, 2, 200 }, { "XEBO_ROAD", 1, 2 }, { 0, 50, 100 }, { 0, 50, 50 } } },  // ROAD_SMOKE_2
	{ 0.1f, { { 0, 20, 100 }, { 0, 50, 100 }, { "XEM_ROADSKRED", 5, 40 }, { 0, 2, 200 }, { "XEBO_ROAD", 1, 2 }, { 0, 50, 100 }, { 0, 50, 50 } } },  // ROAD_SMOKE_3
	{ 0.1f, { { "XETT_ROAD_DR", 20, 100 }, { 0, 50, 100 }, { "XETT_ROAD_SK", 5, 40 }, { "XETT_ROAD_SP", 2, 200 }, { "XEBO_ROAD", 1, 2 }, { 0, 50, 100 }, { 0, 50, 50 } } },  // ROAD_BRIDGE
	{ 0.5f, { { 0, 3, 30 }, { "XETT_DIRTRD_DR", 35, 100 }, { "XETT_DIRTRD_SK", 5, 20 }, { "XETT_DIRTRD_SP", 1.5f, 10 }, { "XEBO_DIRT", 1, 2 }, { 0, 50, 100 }, { 0, 50, 100 } } },  // DIRT
	{ 0.2f, { { 0, 3, 30 }, { "XETT_DIRTRD_DR", 35, 100 }, { "XETT_DIRTRD_SK", 5, 20 }, { "XETT_DIRTRD_SP", 1.5f, 10 }, { "XEBO_DIRT", 1, 2 }, { 0, 50, 100 }, { 0, 50, 100 } } },  // GRAVEL
	{ 0.1f, { { "XETT_RRCSSW_DR", 15, 100 }, { 0, 50, 100 }, { "XETT_RRCSSW_SK", 5, 20 }, { "XETT_RRCSSW_SP", 2, 100 }, { "XEBO_ROAD", 1, 2 }, { 0, 50, 100 }, { 0, 50, 100 } } },  // ROUGH_ROAD
	{ 0.1f, { { "XETT_RRCSSW_DR", 15, 100 }, { 0, 50, 100 }, { "XETT_RRCSSW_SK", 5, 20 }, { "XETT_RRCSSW_SP", 2, 100 }, { "XEBO_ROAD", 1, 2 }, { 0, 50, 100 }, { 0, 50, 100 } } },  // COBBLESTONE
	{ 0.1f, { { "XETT_RRCSSW_DR", 15, 100 }, { 0, 50, 100 }, { "XETT_RRCSSW_SK", 5, 20 }, { "XETT_RRCSSW_SP", 2, 100 }, { "XEBO_ROAD", 1, 2 }, { 0, 50, 100 }, { 0, 50, 100 } } },  // STAIRS
	{ 1.0f, { { "XETT_PUDDLE_DRSL", 3, 30 }, { "XETT_PUDDLE_DR", 35, 100 }, { "XETT_PUDDLE_SK", 5, 20 }, { "XETT_PUDDLE_SP", 1, 100 }, { 0, 0.6f, 3 }, { 0, 50, 100 }, { 0, 50, 100 } } },  // PUDDLE
	{ 1.0f, { { "XETT_DEEPWATER_DRSL", 3, 30 }, { "XETT_DEEPWATER_DR", 35, 100 }, { "XETT_DEEPWATER_SK", 5, 20 }, { "XETT_DEEPWATER_SP", 1, 100 }, { 0, 0.6f, 3 }, { 0, 50, 100 }, { 0, 50, 100 } } },  // DEEP_WATER
	{ 1.0f, { { 0, 3, 30 }, { "XETT_XETT_GRASS_DR", 35, 100 }, { "XETT_GRASS_SK", 5, 20 }, { "XETT_GRASS_SP", 2, 200 }, { "XEBO_DIRT", 1, 2 }, { "XECS_GRASS", 15, 100 }, { "XECS_GRASS", 15, 50 } } },  // GRASS
	{ 0.1f, { { "XETT_RRCSSW_DR", 15, 100 }, { 0, 50, 100 }, { "XETT_RRCSSW_SK", 5, 20 }, { "XETT_RRCSSW_SP", 2, 100 }, { "XEBO_ROAD", 1, 2 }, { 0, 50, 100 }, { 0, 50, 100 } } },  // SIDEWALK
	{ 0.5f, { { 0, 20, 100 }, { 0, 50, 100 }, { 0, 20, 20 }, { 0, 20, 100 }, { 0, 0.6f, 3 }, { "XECS_WOOD_WALL", 4, 15 }, { "XECS_WOOD_WALL", 15, 50 } } },  // WOOD
	{ 0.5f, { { 0, 20, 100 }, { 0, 50, 100 }, { 0, 20, 20 }, { 0, 20, 100 }, { 0, 0.6f, 3 }, { "XECS_PLASTIC_WALL", 4, 15 }, { "XECS_PLASTIC_WALL", 15, 50 } } },  // PLASTIC
	{ 0.5f, { { 0, 20, 100 }, { 0, 50, 100 }, { 0, 20, 20 }, { 0, 20, 100 }, { 0, 0.6f, 3 }, { "XECS_GLASS_WALL", 4, 15 }, { "XECS_GLASS_WALL", 15, 50 } } },  // GLASS
	{ 0.1f, { { 0, 20, 100 }, { 0, 50, 100 }, { 0, 20, 100 }, { 0, 20, 100 }, { 0, 0.6f, 3 }, { "XECS_SOLID_WALL", 10, 15 }, { "XECS_SOLID_WALL", 15, 50 } } },  // SOLID_WALL
	{ 0.1f, { { 0, 20, 100 }, { 0, 50, 100 }, { 0, 20, 100 }, { 0, 20, 100 }, { 0, 0.6f, 3 }, { 0, 10, 15 }, { 0, 15, 50 } } },  // SEE_THROUGH_WALL
	{ 1.0f, { { 0, 15, 100 }, { 0, 50, 100 }, { 0, 2, 100 }, { 0, 5, 100 }, { 0, 0.6f, 3 }, { 0, 50, 100 }, { 0, 50, 100 } } },  // PLANT
	{ 0.2f, { { 0, 15, 100 }, { 0, 50, 100 }, { 0, 2, 100 }, { 0, 5, 100 }, { 0, 0.6f, 3 }, { 0, 50, 100 }, { 0, 50, 100 } } },  // POST
	{ 0.2f, { { 0, 15, 100 }, { 0, 50, 100 }, { 0, 2, 100 }, { 0, 5, 100 }, { 0, 0.6f, 3 }, { 0, 50, 100 }, { 0, 50, 100 } } },  // PILLAR
	{ 0.0f, { { 0, 15, 100 }, { 0, 50, 100 }, { 0, 2, 100 }, { 0, 5, 100 }, { 0, 0.6f, 3 }, { 0, 50, 100 }, { 0, 50, 100 } } },  // METAL_GRATE
	{ 0.2f, { { 0, 15, 100 }, { 0, 50, 100 }, { 0, 2, 100 }, { 0, 5, 100 }, { 0, 0.6f, 3 }, { 0, 50, 100 }, { 0, 50, 100 } } },  // METAL
	{ 0.2f, { { 0, 15, 100 }, { 0, 50, 100 }, { 0, 2, 100 }, { 0, 5, 100 }, { 0, 0.6f, 3 }, { 0, 50, 100 }, { 0, 50, 100 } } },  // CHAINLINK
	{ 0.0f, { { 0, 15, 100 }, { 0, 50, 100 }, { 0, 2, 100 }, { 0, 5, 100 }, { 0, 0.6f, 3 }, { "XECI_CAR", 10, 15 }, { 0, 2, 4 } } },  // CAR
};

// CarEffectParameters 0x802c42f8's names.
static const char* const k_carFx[PFX_CAR_EFFECTS] = {
	NULL, "CARFX_DRIVE_OVER", "CARFX_DRIVE_OVER2", "CARFX_SKID_SMOKE", "CARFX_TIRE_SPEW",
	"CARFX_BOTTOM_OUT", "CARFX_DAM_RADIATOR", "CARFX_DAM_ENGINE", "CARFX_BLOWN_TIRE",
	"CARFX_DRIVE_ON_FLAT_TIRE", "CARFX_NITRO", "CARFX_EXHAUST_SMOKE", "CARFX_EXHAUST_BLOWOFF",
	"CARFX_NOS_BLOWOFF", "CARFX_BREAK_SIDE_MIRROR_LEFT", "CARFX_BREAK_SIDE_MIRROR_RIGHT",
	"CARFX_BREAK_LICENSE_PLATE_FRONT", "CARFX_BREAK_LICENSE_PLATE_RIGHT", "CARFX_BREAK_HEADLIGHT_LEFT",
	"CARFX_BREAK_HEADLIGHT_RIGHT", "CARFX_BREAK_BRAKELIGHT_LEFT", "CARFX_BREAK_BRAKELIGHT_RIGHT",
	"CARFX_BREAK_BRAKELIGHT_CENTRE", "CARFX_BREAK_WINDSHIELD", "CARFX_BREAK_WINDOW_REAR",
	"CARFX_BREAK_WINDOW_LEFT_FRONT", "CARFX_BREAK_WINDOW_LEFT_REAR", "CARFX_BREAK_WINDOW_RIGHT_FRONT",
	"CARFX_BREAK_WINDOW_RIGHT_REAR",
};

bool particles_terrain_range(int t, int e, float* mn, float* mx) {
	if (t < 0 || t >= PTERRAIN_COUNT || e < 0 || e > 6)
		return false;
	*mn = k_terrain[t].fx[e].mn;
	*mx = k_terrain[t].fx[e].mx;
	return k_terrain[t].fx[e].g != NULL;
}

int particles_collision_terrain(int a, int b) {
	if (a < 0 || a >= PTERRAIN_COUNT)
		a = 0;
	if (b < 0 || b >= PTERRAIN_COUNT)
		b = 0;
	return k_terrain[a].prio < k_terrain[b].prio ? b : a;
}

// ---- RNG and variance ----------------------------------------------------------------------------

static u32 xs(u32 x) {
	x ^= x << 17;
	x ^= x >> 13;
	x ^= x << 5;
	return x;
}
static float rnd(u32* x) {
	*x = xs(*x);
	return (float)(*x & 0x7fffffff) * 4.656613e-10f;
}
// "X, XVariance": uniform in [X (1 - Var), X].
static float vary(u32* x, float v, float var) {
	return rnd(x) * v * var + v * (1.0f - var);
}

// ---- loading ---------------------------------------------------------------------------------

typedef struct {
	const u8* p;
	int count;
} ChunkHit;

static int find_chunks(const u8* b, u32 o, u32 end, u32 id, ChunkHit* out, int max, int n) {
	while (o + 8 <= end && n < max) {
		u32 cid, sz;
		memcpy(&cid, b + o, 4);
		memcpy(&sz, b + o + 4, 4);
		if (o + 8 + sz > end)
			break;
		if (cid == id) {
			const uintptr_t base = (uintptr_t)(b + o + 8);
			const u8* h = (const u8*)((base + 15) & ~(uintptr_t)15);
			s32 ver, cnt;
			memcpy(&ver, h + 8, 4);
			memcpy(&cnt, h + 12, 4);
			const int need = id == DATA_CHUNK ? 4 : 5;
			const u32 rec = id == DATA_CHUNK ? 0x220 : 0xC0;
			if (ver == need && cnt > 0 && (u32)(h + 16 - b) + (u32)cnt * rec <= o + 8 + sz) {
				out[n].p = h + 16;
				out[n].count = cnt;
				n++;
			}
		}
		if ((cid & 0x80000000u) && sz)
			n = find_chunks(b, o + 8, o + 8 + sz, id, out, max, n);
		o += 8 + sz;
	}
	return n;
}

static const AcidData* data_by_name(u32 h) {
	for (int i = 0; i < s_nTrackData; i++)
		if (s_trackData[i]->nameHash == h)
			return s_trackData[i];
	for (int i = 0; i < s_nLibData; i++)
		if (s_lib[i]->nameHash == h)
			return s_lib[i];
	return NULL;
}

static void emitter_from_file(Emitter* e, const AcidEmitterFile* f, const AcidData* d) {
	memset(e, 0, sizeof *e);
	e->d = d;
	e->state = f->state;
	memcpy(e->local, f->world, sizeof e->local);
	memcpy(e->world, f->world, sizeof e->world);
	e->lastGroup = -1;
	e->lastCar = -1;
	e->dontEmit = f->dontEmit;
}

// The PC's WorldLOD (Speed.exe 0x402d30, its TriggerEmitter): below 2, a toggle (0x78eb98) flips
// at every particle an emitter without DontEmit makes, and only those at 0 are kept -- half.
static int s_worldLod = 3;
static u8 s_halfToggle;

void particles_set_world_lod(int lod) {
	s_worldLod = lod;
}

bool particles_init(const u8* globalB, u32 len) {
	if (s_init)
		return s_nLib > 0;
	s_init = true;
	for (int t = 0; t < PTERRAIN_COUNT; t++)
		for (int k = 0; k < 7; k++)
			s_terrHash[t][k] = k_terrain[t].fx[k].g ? cp_hash(k_terrain[t].fx[k].g) : 0;
	for (int k = 1; k < PFX_CAR_EFFECTS; k++)
		s_carFxHash[k] = cp_hash(k_carFx[k]);
	if (!globalB)
		return false;
	ChunkHit hit[4];
	int n = find_chunks(globalB, 0, len, DATA_CHUNK, hit, 4, 0);
	for (int c = 0; c < n; c++)
		for (int i = 0; i < hit[c].count && s_nLibData < MAX_LIB; i++)
			s_lib[s_nLibData++] = (const AcidData*)(hit[c].p + i * 0x220);
	n = find_chunks(globalB, 0, len, EMITTER_CHUNK, hit, 4, 0);
	for (int c = 0; c < n; c++)
		for (int i = 0; i < hit[c].count && s_nLib < MAX_LIB; i++) {
			const AcidEmitterFile* f = (const AcidEmitterFile*)(hit[c].p + i * 0xC0);
			const AcidData* d = data_by_name(f->dataHash);
			if (!d || f->state != ST_LIBRARY)
				continue;
			emitter_from_file(&s_libEm[s_nLib++], f, d);
		}
	plog("GLOBALB: %d effect definitions, %d library emitters", s_nLibData, s_nLib);
	return s_nLib > 0;
}

static void free_parts_init(void) {
	for (int i = 0; i < MAX_PARTS; i++)
		s_part[i].next = (s16)(i + 1 < MAX_PARTS ? i + 1 : -1);
	s_freePart = 0;
	memset(s_group, 0, sizeof s_group);
	s_nParts = 0;
}

void particles_kill_all(void) {
	free_parts_init();
	for (int i = 0; i < MAX_ATTACH; i++)
		s_att[i].lastGroup = -1;
	for (int i = 0; i < s_nAuto; i++)
		s_auto[i].lastGroup = -1;
	for (int i = 0; i < s_nCopy; i++)
		s_copy[i].lastGroup = -1;
}

bool particles_load(const char* gameDir, const u8* trackb, u32 len) {
	particles_free();
	char p[256];
	snprintf(p, sizeof p, "%s/GLOBAL/PARTICLES.NFSC", gameDir);
	s_pack = model3d_load(p);
	if (!s_pack)
		plog("no %s -- no particles (tools/stage.py packs it)", "GLOBAL/PARTICLES.NFSC");
	s_nTrackData = s_nAuto = 0;
	if (trackb) {
		ChunkHit hit[4];
		int n = find_chunks(trackb, 0, len, DATA_CHUNK, hit, 4, 0);
		for (int c = 0; c < n; c++)
			for (int i = 0; i < hit[c].count && s_nTrackData < 64; i++)
				s_trackData[s_nTrackData++] = (const AcidData*)(hit[c].p + i * 0x220);
		n = find_chunks(trackb, 0, len, EMITTER_CHUNK, hit, 4, 0);
		// AddAutoEmitter 0x80014718: OFF / ON get their varied cycle time, countdown 0.
		for (int c = 0; c < n; c++)
			for (int i = 0; i < hit[c].count && s_nAuto < MAX_AUTO; i++) {
				const AcidEmitterFile* f = (const AcidEmitterFile*)(hit[c].p + i * 0xC0);
				const AcidData* d = data_by_name(f->dataHash);
				if (!d || (f->state != ST_ON && f->state != ST_OFF))
					continue;
				Emitter* e = &s_auto[s_nAuto++];
				emitter_from_file(e, f, d);
				s_seed = xs(s_seed);
				e->seed = s_seed;
				e->cycle = e->state == ST_ON ? vary(&e->seed, d->onCycle, d->onVar) : vary(&e->seed, d->offCycle, d->offVar);
			}
	}
	s_nCopy = s_nBind = 0;
	memset(s_carOk, 0, sizeof s_carOk);
	free_parts_init();
	s_loaded = s_pack != NULL;
	plog("race: %d track definitions, %d auto emitters, textures %s", s_nTrackData, s_nAuto, s_pack ? "in" : "missing");
	return s_loaded;
}

void particles_free(void) {
	if (s_pack)
		model3d_free(s_pack);
	s_pack = NULL;
	s_loaded = false;
	s_nAuto = s_nTrackData = s_nCopy = s_nBind = 0;
	memset(s_attUsed, 0, sizeof s_attUsed);
	free_parts_init();
}

// ---- groups and particles --------------------------------------------------------------------

static int group_get(Emitter* e, int car) {
	if (e->lastGroup >= 0 && s_group[e->lastGroup].used && s_group[e->lastGroup].e == e &&
	    s_group[e->lastGroup].car == car)
		return e->lastGroup;
	for (int i = 0; i < MAX_GROUPS; i++)
		if (!s_group[i].used) {
			Group* g = &s_group[i];
			g->used = true;
			g->d = e->d;
			g->e = e;
			g->car = car;
			g->head = -1;
			g->count = 0;
			e->lastGroup = i;
			return i;
		}
	return -1;
}

static void rot_x(float v[3], float a) {
	const float c = cosf(a), s = sinf(a), y = v[1], z = v[2];
	v[1] = y * c - z * s;
	v[2] = y * s + z * c;
}
static void rot_y(float v[3], float a) {
	const float c = cosf(a), s = sinf(a), x = v[0], z = v[2];
	v[0] = x * c + z * s;
	v[2] = -x * s + z * c;
}
static void rot_z(float v[3], float a) {
	const float c = cosf(a), s = sinf(a), x = v[0], y = v[1];
	v[0] = x * c - y * s;
	v[1] = x * s + y * c;
}
static void xform_dir(float o[3], const float v[3], const float m[4][4]) {
	for (int k = 0; k < 3; k++)
		o[k] = v[0] * m[0][k] + v[1] * m[1][k] + v[2] * m[2][k];
}

// The spawn half of TriggerEmitter, its random draws in retail's order.
static void spawn(Emitter* e, int gi) {
	const AcidData* d = e->d;
	u32* x = &e->seed;
	const float D2R = 0.017453292f;
	float v[3], dir[3];
	if (d->disc) {
		const float yaw = (rnd(x) * d->spread - d->spread * 0.5f) * D2R;
		const float phi = (rnd(x) * 360.0f - 180.0f) * D2R;
		v[0] = cosf(phi);
		v[1] = sinf(phi);
		v[2] = 0.0f;
		rot_y(v, yaw);
	} else {
		const float ax = (rnd(x) * d->spread - d->spread * 0.5f) * D2R;
		const float ay = (rnd(x) * d->spread - d->spread * 0.5f) * D2R;
		const float az = (rnd(x) * d->spread - d->spread * 0.5f) * D2R;
		v[0] = 0.0f;
		v[1] = 0.0f;
		v[2] = 1.0f;
		rot_z(v, az);
		rot_y(v, ay);
		rot_x(v, ax);
	}
	xform_dir(dir, v, e->world);
	float lp[3];
	for (int k = 0; k < 3; k++)
		lp[k] = d->volCenter[k] + (rnd(x) * d->volExtent[k] - d->volExtent[k] * 0.5f);
	float pos[3];
	xform_dir(pos, lp, e->world);
	for (int k = 0; k < 3; k++)
		pos[k] += e->world[3][k];
	const int cells = (1 << (d->sheetW & 7)) * (1 << (d->sheetH & 7));
	int frame = 0;
	if (d->randStart)
		frame = (int)(rnd(x) * (float)cells);
	float life = vary(x, d->life, d->lifeVar);
	(void)rnd(x);  // the angle: drawn, never drawn with (RenderEffects ignores it)
	float speed = vary(x, d->speed, d->speedVar);
	float inherit = 0.0f;
	if (d->inherit * (1.0f - d->inheritVar) != 0.0f) {
		inherit = vary(x, d->inherit, d->inheritVar);
		inherit = inherit < 0.0f ? 0.0f : inherit > 1.0f ? 1.0f : inherit;
	}
	if (!d->motionLive) {
		float vel[3];
		for (int k = 0; k < 3; k++)
			vel[k] = dir[k] * speed + inherit * e->inheritVel[k];
		speed = sqrtf(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);
		for (int k = 0; k < 3; k++)
			dir[k] = speed > 1e-6f ? vel[k] / speed : 0.0f;
	}
	// The draws are spent whether a particle comes of them or not (the PC's 0x402d30 makes them
	// before DontEmit, the WorldLOD toggle and the pool are looked at).
	if (e->dontEmit)
		return;
	s_halfToggle = s_worldLod < 2 ? (u8)(s_halfToggle ^ 1) : 0;
	if (gi < 0 || s_freePart < 0 || s_halfToggle)
		return;
	const int pi = s_freePart;
	Part* p = &s_part[pi];
	s_freePart = p->next;
	memcpy(p->pos, pos, sizeof pos);
	memcpy(p->dir, dir, sizeof dir);
	p->speed = speed > 511.0f ? 511.0f : speed;  // speed * 128 in a u16
	p->inherit = inherit;
	if (life > 60.0f)
		life = 60.0f;
	p->life = (s32)(life * 1024.0f);
	p->frame = (u8)frame;
	Group* g = &s_group[gi];
	p->next = (s16)g->head;
	g->head = pi;
	g->count++;
	s_nParts++;
}

// TriggerEmitter 0x8001497c. t < 0: one shot of -t; else a time step.
static void trigger(Emitter* e, float t, int car) {
	const AcidData* d = e->d;
	if (!d)
		return;
	const float dx = e->world[3][0] - s_eye[0], dy = e->world[3][1] - s_eye[1], dz = e->world[3][2] - s_eye[2];
	if (dx * dx + dy * dy + dz * dz >= d->farClip * d->farClip)
		return;
	if (e->seed == 0) {
		s_seed = xs(s_seed);
		e->seed = (u32)((float)(s_seed & 0x7fffffff) * 4.656613e-10f * 4294967040.0f);
		if (!e->seed)
			e->seed = 1;
	}
	if (!(e->state == ST_ON || t < 0.0f))
		return;
	float amount;
	if (t < 0.0f)
		amount = -t;
	else {
		amount = t;
		if (e->cycle != 0.0f && e->cycle < t)
			amount = e->cycle;
	}
	float cd = e->countdown;
	if (cd < amount) {
		const int gi = group_get(e, car);
		while (cd <= amount) {
			amount -= cd;
			spawn(e, gi);
			const float rate = vary(&e->seed, d->num, d->numVar);
			cd = rate > 0.0f ? 1.0f / rate : 0.1f;
			if (cd > 240.0f)
				cd = 240.0f;
			if (cd < 0.0f)
				cd = 0.0f;
			if (cd <= 0.0f)
				break;  // PORT: guard (a rate beyond any float)
		}
		if (gi >= 0 && s_group[gi].count == 0)
			s_group[gi].used = false;
	}
	e->countdown = t < 0.0f ? 0.0f : cd - amount;
}

// afxGetEmitters per owner: copies of every LIBRARY emitter in `group`, made once.
static Binding* group_bind(int owner, u32 group) {
	if (!group)
		return NULL;
	for (int i = 0; i < s_nBind; i++)
		if (s_bind[i].owner == owner && s_bind[i].group == group)
			return &s_bind[i];
	if (s_nBind >= MAX_BINDINGS)
		return NULL;
	Binding* b = &s_bind[s_nBind++];
	b->owner = owner;
	b->group = group;
	b->first = s_nCopy;
	b->n = 0;
	for (int i = 0; i < s_nLib && s_nCopy < MAX_COPIES; i++)
		if (s_libEm[i].d->groupHash == group) {
			Emitter* e = &s_copy[s_nCopy++];
			*e = s_libEm[i];
			e->seed = 0;
			e->countdown = 0.0f;
			e->lastGroup = -1;
			b->n++;
		}
	return b;
}

// ---- triggers ----------------------------------------------------------------------------------

void particles_car_frame(int car, const PCarFrame* f) {
	if (car < 0 || car >= PFX_MAX_CARS || !f)
		return;
	s_car[car] = *f;
	s_carOk[car] = true;
}

static void mid(float o[3], const float a[3], const float b[3]) {
	for (int k = 0; k < 3; k++)
		o[k] = (a[k] + b[k]) * 0.5f;
}

// CarEffectPosition (data +0x58) for car c, in the world. PORT: 9 and up are the car model's
// position markers, which the port's car packs do not carry: the exhaust (10) is put at the rear
// axle's middle pushed 1 m back and 0.2 m up from the ground, the rest at the car's position.
static void car_position(const PCarFrame* f, int pos, float o[3]) {
	switch (pos) {
	case 1: mid(o, f->wheel[0], f->wheel[1]); break;
	case 2: mid(o, f->wheel[2], f->wheel[3]); break;
	case 3: mid(o, f->wheel[0], f->wheel[3]); break;
	case 4: mid(o, f->wheel[1], f->wheel[2]); break;
	case 5: case 6: case 7: case 8: memcpy(o, f->wheel[pos - 5], 3 * sizeof(float)); break;
	case 10:
		mid(o, f->wheel[2], f->wheel[3]);
		for (int k = 0; k < 3; k++)
			o[k] += -1.0f * f->rot[0][k] + 0.2f * f->rot[2][k];
		break;
	default: memcpy(o, f->pos, 3 * sizeof(float)); break;
	}
}

void particles_car_effect(int car, int effect, float intensity, int param, const float* inheritVel) {
	if (!s_loaded || intensity == 0.0f || effect <= 0 || effect >= PFX_CAR_EFFECTS || car < 0 ||
	    car >= PFX_MAX_CARS || !s_carOk[car])
		return;
	Binding* b;
	if (effect <= PFX_BOTTOM_OUT) {
		const int t = param & 0xffff;
		if (t >= PTERRAIN_COUNT)
			return;
		b = group_bind(-1, s_terrHash[t][effect - 1]);
	} else
		b = group_bind(car, s_carFxHash[effect]);
	if (!b || !b->n)
		return;
	const PCarFrame* f = &s_car[car];
	const int over = param >> 16;
	for (int i = 0; i < b->n; i++) {
		Emitter* e = &s_copy[b->first + i];
		const int pos = over ? over : (int)e->d->carPos;
		// LocalWorld = the emitter's own (translation = the position) x the car's matrix.
		for (int r = 0; r < 3; r++)
			for (int k = 0; k < 3; k++)
				e->world[r][k] = e->local[r][0] * f->rot[0][k] + e->local[r][1] * f->rot[1][k] +
				                 e->local[r][2] * f->rot[2][k];
		car_position(f, pos, e->world[3]);
		const float* iv = inheritVel ? inheritVel : f->vel;
		memcpy(e->inheritVel, iv, 3 * sizeof(float));
		trigger(e, -intensity, car);
	}
}

void particles_terrain_effect(int effect, int terrain, float intensity, const float pos[3], const float* vel) {
	if (!s_loaded || intensity == 0.0f || effect < 0 || effect > 6 || terrain < 0 || terrain >= PTERRAIN_COUNT)
		return;
	Binding* b = group_bind(-1, s_terrHash[terrain][effect]);
	if (!b)
		return;
	for (int i = 0; i < b->n; i++) {
		Emitter* e = &s_copy[b->first + i];
		memset(e->world, 0, sizeof e->world);
		e->world[0][0] = e->world[1][1] = e->world[2][2] = e->world[3][3] = 1.0f;
		memcpy(e->world[3], pos, 3 * sizeof(float));
		if (vel)
			memcpy(e->inheritVel, vel, 3 * sizeof(float));
		else
			memset(e->inheritVel, 0, sizeof e->inheritVel);
		trigger(e, -intensity, -1);
	}
}

void particles_set_eye(const float eye[3]) {
	memcpy(s_eye, eye, sizeof s_eye);
}

// ---- DoTimeStep ---------------------------------------------------------------------------------

// DoTimeStep's auto-emitter step: ON emits; RemainingCycleTime counts down and flips ON / OFF, the
// new state's varied cycle plus the leftover. A new state with no cycle (its base 0) gets 0, so it
// stays (a one-shot burst: on for OnCycle, then off for good).
static void auto_step(Emitter* e, float dt) {
	if (e->state == ST_ON)
		trigger(e, dt, -1);
	if (e->cycle == 0.0f || e->state >= ST_DISABLED)
		return;
	const float left = e->cycle - dt;
	if (left > 0.0f) {
		e->cycle = left;
		return;
	}
	e->state = e->state == ST_ON ? ST_OFF : ST_ON;
	const float base = e->state == ST_ON ? e->d->onCycle : e->d->offCycle;
	const float var = e->state == ST_ON ? e->d->onVar : e->d->offVar;
	e->cycle = base != 0.0f ? vary(&e->seed, base, var) + left : 0.0f;
	e->countdown = 0.0f;
}

// ---- attached emitters (a smokeable's) ----------------------------------------------------------

int particles_attach(u32 group, const float world[4][4], int* ids, int max) {
	if (!s_loaded || !group)
		return 0;
	int n = 0;
	for (int i = 0; i < s_nLib && n < max; i++) {
		if (s_libEm[i].d->groupHash != group)
			continue;
		int k = 0;
		while (k < MAX_ATTACH && s_attUsed[k])
			k++;
		if (k >= MAX_ATTACH)
			break;
		// afxCopyEmitter (seed, countdown zeroed) with State 1; AddAutoEmitter: the seed from
		// AcidRandomSeed, RemainingCycleTime the varied OnCycle.
		Emitter* e = &s_att[k];
		*e = s_libEm[i];
		e->state = ST_ON;
		e->lastGroup = -1;
		e->lastCar = -1;
		e->countdown = 0.0f;
		s_seed = xs(s_seed);
		e->seed = s_seed ? s_seed : 1;
		e->cycle = vary(&e->seed, e->d->onCycle, e->d->onVar);
		memcpy(e->world, world, sizeof e->world);
		memset(e->inheritVel, 0, sizeof e->inheritVel);
		s_attUsed[k] = true;
		ids[n++] = k;
	}
	return n;
}

void particles_attach_set(int id, const float world[4][4], const float vel[3]) {
	if (id < 0 || id >= MAX_ATTACH || !s_attUsed[id])
		return;
	if (world)
		memcpy(s_att[id].world, world, sizeof s_att[id].world);
	if (vel)
		memcpy(s_att[id].inheritVel, vel, sizeof s_att[id].inheritVel);
}

void particles_detach(int id) {
	if (id < 0 || id >= MAX_ATTACH || !s_attUsed[id])
		return;
	s_attUsed[id] = false;
	// RemoveAutoEmitter: its particles live on; their group no longer matches a new emitter here.
	for (int i = 0; i < MAX_GROUPS; i++)
		if (s_group[i].used && s_group[i].e == &s_att[id])
			s_group[i].e = NULL;
	s_att[id].lastGroup = -1;
}

void particles_update(float dt) {
	if (!s_loaded || dt <= 0.0f)
		return;
	const s32 ticks = (s32)(dt * 1024.0f);
	for (int i = 0; i < s_nAuto; i++)
		auto_step(&s_auto[i], dt);
	for (int i = 0; i < MAX_ATTACH; i++)
		if (s_attUsed[i])
			auto_step(&s_att[i], dt);
	for (int gi = 0; gi < MAX_GROUPS; gi++) {
		Group* g = &s_group[gi];
		if (!g->used)
			continue;
		const AcidData* d = g->d;
		const int cells = (1 << (d->sheetW & 7)) * (1 << (d->sheetH & 7));
		const int k = d->animFps > 0 ? 1024 / d->animFps : 0;
		const float* cv = g->car >= 0 && g->car < PFX_MAX_CARS && s_carOk[g->car] ? s_car[g->car].vel : NULL;
		int prev = -1;
		for (int pi = g->head; pi >= 0;) {
			Part* p = &s_part[pi];
			const int next = p->next;
			const s32 old = p->life;
			p->life -= ticks;
			if (p->life < 1) {
				if (prev < 0)
					g->head = next;
				else
					s_part[prev].next = (s16)next;
				p->next = (s16)s_freePart;
				s_freePart = pi;
				g->count--;
				s_nParts--;
				pi = next;
				continue;
			}
			if (k > 0)
				p->frame = (u8)((p->frame + old / k - p->life / k) & (cells - 1));
			float v[3];
			for (int c = 0; c < 3; c++)
				v[c] = p->dir[c] * p->speed;
			v[0] += (v[0] > 0.0f ? -1.0f : 1.0f) * d->drag * v[0] * v[0] * dt;
			v[1] += (v[1] > 0.0f ? -1.0f : 1.0f) * d->drag * v[1] * v[1] * dt;
			v[2] += ((v[2] > 0.0f ? -1.0f : 1.0f) * d->drag * v[2] * v[2] - d->gravity) * dt;
			for (int c = 0; c < 3; c++)
				p->pos[c] += v[c] * dt;
			if (d->motionLive && cv)
				for (int c = 0; c < 3; c++)
					p->pos[c] += cv[c] * dt * p->inherit;
			const float sp = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
			p->speed = sp > 511.0f ? 511.0f : sp;
			for (int c = 0; c < 3; c++)
				p->dir[c] = sp > 1e-6f ? v[c] / sp : 0.0f;
			prev = pi;
			pi = next;
		}
		if (g->count <= 0)
			g->used = false;
	}
}

// ---- RenderEffects ------------------------------------------------------------------------------

static float cubic(float t, const float b[4][4], int c) {
	return ((b[0][c] * t + b[1][c]) * t + b[2][c]) * t + b[3][c];
}

void particles_draw(const C3D_Mtx* vp, const float eye[3], const float right[3], const float down[3],
	const float fwd[3]) {
	s_drawn = 0;
	if (!s_loaded || !s_nParts)
		return;
	model3d_particles_begin(vp, eye);
	for (int gi = 0; gi < MAX_GROUPS; gi++) {
		const Group* g = &s_group[gi];
		if (!g->used || g->head < 0)
			continue;
		const AcidData* d = g->d;
		int mat = 0;
		const C3D_Tex* tex = model3d_texture_mat(s_pack, d->texHash, &mat);
		if (!tex)
			continue;
		model3d_particles_texture(tex, mat);
		const int lw = d->sheetW & 7, lh = d->sheetH & 7;
		const int W = 1 << lw, H = 1 << lh;
		const float cw = 1.0f / (float)W, ch = 1.0f / (float)H;
		const float invLife = d->life > 0.0f ? 1.0f / d->life : 0.0f;
		for (int pi = g->head; pi >= 0; pi = s_part[pi].next) {
			const Part* p = &s_part[pi];
			const float t = 1.0f - (float)p->life * (1.0f / 1024.0f) * invLife;
			const float half = cubic(t, d->extraB, 0) * 0.5f;
			const float vz = (p->pos[0] - eye[0]) * fwd[0] + (p->pos[1] - eye[1]) * fwd[1] +
			                 (p->pos[2] - eye[2]) * fwd[2];
			if (vz <= 0.0f || half / vz <= 0.03f)
				continue;
			float col[4];
			for (int c = 0; c < 4; c++) {
				col[c] = cubic(t, d->colourB, c);
				col[c] = col[c] < 0.0f ? 0.0f : col[c] > 255.0f ? 255.0f : col[c];
			}
			const u32 a = (u32)(col[3] * 0.5f);
			if (!a)
				continue;
			const u32 rgba = (u32)col[0] | ((u32)col[1] << 8) | ((u32)col[2] << 16) | (a << 24);
			const int fc = p->frame & (W - 1), fr = (p->frame >> lw) & (H - 1);
			const float u0 = (float)fc * cw, v0 = (float)fr * ch, u1 = u0 + cw, v1 = v0 + ch;
			float q[4][3];
			for (int c = 0; c < 3; c++) {
				const float R = right[c] * half, U = down[c] * half;
				q[0][c] = p->pos[c] + R + U;
				q[1][c] = p->pos[c] - R + U;
				q[2][c] = p->pos[c] - R - U;
				q[3][c] = p->pos[c] + R - U;
			}
			const float uv[4][2] = { { u0, v0 }, { u1, v0 }, { u1, v1 }, { u0, v1 } };
			model3d_particle_quad(q, uv, rgba);
			s_drawn++;
		}
	}
	model3d_particles_end();
}

void particles_stats(int* parts, int* groups, int* drawn) {
	int n = 0;
	for (int i = 0; i < MAX_GROUPS; i++)
		n += s_group[i].used;
	if (parts) *parts = s_nParts;
	if (groups) *groups = n;
	if (drawn) *drawn = s_drawn;
}
