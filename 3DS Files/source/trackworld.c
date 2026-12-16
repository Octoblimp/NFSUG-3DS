// trackworld -- a race's streamed world (TASKS.md #67). New for NFSUG-3DS.
//
// What retail does (Speed.elf, the GameCube debug build):
// - The track's sections live in STREAML1R?.BUN; TrackStreamer (Loader 0x80042b94, Service
//   0x80044064) pages them in and out around the car, and LoaderScenery (0x800447a0) puts each
//   loaded section's ScenerySectionHeader in ScenerySectionHeaderTable (0x80303bc0) by number --
//   the header's own number: one stream section can hold groups for other numbers (L1RA's X99
//   holds 85, e.g. 1316 / 1249, that the visibility lists name); track_pack.py packs each apart.
//   Here tools/track_pack.py has made each section a .nfsc (TRACKS/<stream>/<name>.nfsc) and an
//   index (WORLD<race>.NFSX); this module pages those.
// - TRACKB<race>'s 0x80034150 is the VisibleSections chunk, VisibleSectionManager::Loader
//   (0x80046d90):
//     0x34151 boundaries, 0x8c each: +8 s16 section, +0xa s16 point count, +0xc bVector2[16]
//     0x34152 drivable sections, 0x94 each: +8 s16 section, +0x10 s32 count, +0x14 s16[64] the
//             sections seen from it (its boundary is the one of the same number, FindBoundary)
//     0x34153 drivable sections per track, 0x110: +8 s32 race, +0xc s32 count, +0x10 s16[128]
//     0x34154 track-specific sections, 0x20: +8 s32 race, +0xc s32 count, +0x10 s16[8]
// - WhatSectionsShouldWeDraw (0x800461c8): the camera's 2D position finds its drivable section
//   (FindDrivableSection 0x8004730c: the first whose boundary holds the point, by
//   MyIsPointInPoly 0x80046848's even-odd test, moved to the front of the list); drawn are every
//   loaded 26xx section (ScenerySectionHeaderTable[2600..2699]) and every loaded section in its
//   visible list. With no drivable section, every loaded section numbered xx00..xx09.
// - TrackStreamer's special sections (AddSpecialSection 0x80042f84) are the race's
//   track-specific ones: race 1001's is Z1, its barriers.
// - Each section's batches are three runs (track_pack.py): always, forward races only, reverse
//   races only (SetupSceneryCullInfo 0x8015ad2c's 0x08/0x04 by TheRaceParameters+4 (0x802f56dc), and
//   FlipObjectsOnBackwardsTrack 0x80045ed0); the race's direction picks one.
// PORT: retail's streamer works from a memory pool and the car's predicted position
// (DetermineStreamingSections 0x80043a50, GetPredictedZone 0x8004366c); here the sections the
// camera's drivable section sees are loaded, read on a worker thread, and the ones no longer
// seen are freed past a budget, least recently seen first. Each section is culled whole by its
// box (retail culls each instance with TreeCull 0x80045d60).
// Per-instance LOD: track_pack.py's GRPS groups, each a (cell, distance band) of DrawAScenery
// 0x800458bc's FarClipSize rule; lod_list picks the groups in band and in view.
// The predicted zone (GetPredictedZone 0x8004366c, DetermineCurrentZones 0x80043f64): the
// sections the player's car will see 1.5 s ahead are read before the camera gets there.
// The sky: skyrender.c (SKY_<race>, section 2600 in the index only so tools/stage.py copies it).
#include "trackworld.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dbglog.h"
#include "jdlz.h"
#include "topology.h"
#include "trackpath.h"
#include "trackroute.h"
#include "model3d.h"

#define MAX_BOUNDARY_POINTS 16
#define MAX_VISIBLE 64
#define MAX_SPECIAL 8
#define INDEX_RECORD 0x40
// PORT: the pool's floor, in .nfsc bytes kept loaded. Hardware run 2026-11-23: about 48 MB loaded
// left 53 MB of linear memory free, so the predicted zone's sections get room beside the camera's.
#define BUDGET_BYTES (64u * 1024 * 1024)
// PORT: past the floor the pool grows into the linear memory free beyond LINEAR_RESERVE and this
// headroom (pool_budget; the headroom also keeps room for a big section's one-piece vertex buffer
// in a fragmented heap). Hardware 2026-11-28: at the 64 MB floor 3-9 of the predicted zone's
// sections waited idle with 25 MB free, so buildings popped in as they came into view.
#define BUDGET_HEADROOM (10u * 1024 * 1024)
#define BUDGET_MAX (112u * 1024 * 1024)
// PORT: linear memory left free while racing (the HUD's and post-race packages' textures, the
// audio's buffers). Sections are evicted to keep it, and a section waits rather than load into
// less (a section's textures + vertices take about its .nfsc size). Run 90: with only the byte
// budget the linear heap ran out mid-lap ("no linear memory"): the world vanished, the audio
// cracked and the garage car glitched after the race.
#define LINEAR_RESERVE (6u * 1024 * 1024)
#define WORKER_STACK (32 * 1024)

typedef struct {
	s16 num, npts;
	float pts[MAX_BOUNDARY_POINTS][2];
} Boundary;

typedef struct {
	s16 num;
	const Boundary* b;
	int nvis;
	s16 vis[MAX_VISIBLE];
} Drivable;

// SEC_BUILD / SEC_BUILT (#105): the read bytes are being made into a model on the loader thread
// (BUILD, the thread's) and it is done (BUILT, s->m set or NULL); the main thread takes BUILT to
// LOADED or FAILED. The section's size is in s_loadedBytes from BUILD on.
enum { SEC_IDLE, SEC_QUEUED, SEC_READ, SEC_LOADED, SEC_FAILED, SEC_BUILD, SEC_BUILT, SEC_NSTATES };
// PORT: why a section is kept. Retail streams only the predicted zone's sections; the port keeps
// the camera's drivable section's too (it draws those), and reads and keeps them first.
enum { WANT_NONE, WANT_PREDICTED, WANT_CURRENT };
#define MAX_TRACK_DRIVABLE 128

typedef struct {
	char stem[17];
	int num;
	float bbmin[3], bbmax[3];
	u32 size, nbatches, fwd, rev;
	volatile int state;
	u8* bytes;     // the worker's read, until made a model
	Model3D* m;
	u32 lastSeen;  // the frame it was last wanted
	volatile u8 want; // WANT_*: page()'s, read by the worker under s_lock
	bool waitLogged;  // PORT: "waits for linear memory" logged
	u32 retryAt;      // PORT: a model that failed for memory is read again from this frame (0 never)
	u64 buildTicks;   // #105: the loader thread's make_model time
	struct LodGroup* groups; // the file's LOD groups (track_pack.py), NULL in an older pack
	int ngroups;
	u16* list;        // the batches drawn this frame (lod_list), ascending
	int nlist;
	int nhlist;       // #100: of those, the headlight's (list + nbatches; trackworld_set_headlight)
} WSec;

// track_pack.py's group table (header +0x3c): a cell's batches for one LOD distance band.
typedef struct LodGroup {
	float lo[3], hi[3];
	float near, far;  // drawn for near < d <= far, d at LOD_H
	u16 first, count;
	u8 run;
	u8 kind;  // track_pack.py KIND_*: WorldLOD's LOD-0 swap (0 in an older pack: always)
	u8 pad[2];
} LodGroup;
enum { KIND_ALWAYS, KIND_NORMAL, KIND_EXTEND, KIND_SWAP };
// #100 WorldLOD 0 / 1: Speed.exe 0x40a580 sets 0x736128 = 2, and DrawAScenery 0x445ec0 draws the
// first loaded model of NameHash[1..3] for a LOD-0 pick in the player view (trackworld_set_lod_swap).
static bool s_lodSwap;
#define LOD_H (256.0f / 0.8390996f) // track_pack.py LOD_H
#define RUN_REFLECT 3 // track_pack.py RUN_REFLECT: the reflection view's runs are 3..5
#define RUN_ENV 6     // track_pack.py RUN_ENV: the env views' runs are 6..8
#define GROUP_RECORD_SIZE 0x28 // track_pack.py GROUP_RECORD

static float s_lodEye[3];
static float s_lodScale = 1.0f; // LOD_H / H
static bool s_lodView;
static u32 s_lodDrawn, s_lodTotal;

static char s_dir[256];
static u8* s_trackb;
static u32 s_trackbLen;
static Boundary* s_bounds;
static int s_nbounds;
static Drivable* s_drv;
static int* s_order;  // FindDrivableSection's list order (move to front)
static int s_ndrv;
static s16 s_special[MAX_SPECIAL];
static int s_nspecial;
static WSec* s_sec;
static int s_nsec;
static bool s_reverse;
static bool s_ready;
static int s_cur = -1;  // the camera's drivable section, an index into s_drv
static u32 s_frame;
static u32 s_loadedBytes;
static int s_race;
// 0x34153's list for this race (TrackStreamer +0x5a8): a predicted point past the car counts
// only in one of these drivable sections.
static s16 s_trackDrv[MAX_TRACK_DRIVABLE];
static int s_ntrackDrv;  // -1: the race has no list
// StreamingPositionEntry (TrackStreamer +0xd4, 0x44 each; one per player, the port has one):
// +0 position, +8 velocity, +0x10 on, +0x14 the current zone, +0x16 the last prediction,
// +0x18 how many calls in a row it was predicted.
static float s_spPos[2], s_spVel[2];
static bool s_spOn;
static int s_spZone = -1, s_spCand = -1, s_spCount = -1;
static int s_pred = -1;  // index into s_drv of s_spZone, or -1
static u32 s_changes, s_late, s_predChanges;  // PORT diagnostics, every 300 frames
static int s_wantCur = -2, s_wantPred = -2;     // the s_cur / s_pred page() set the want levels for

static Thread s_thread;
static LightLock s_lock;
static LightEvent s_go;
static volatile bool s_quit;

static void wlog(const char* fmt, ...) {
	char b[300];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	dbglog_line("trackworld: ", b);
}

static u32 rd32(const u8* p) {
	return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
static s16 rd16s(const u8* p) {
	return (s16)((u16)p[0] | ((u16)p[1] << 8));
}
static float rdf(const u8* p) {
	u32 u = rd32(p);
	float f;
	memcpy(&f, &u, 4);
	return f;
}

static u8* read_whole(const char* path, u32* len) {
	FILE* f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	const long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	u8* d = n > 0 ? (u8*)malloc((size_t)n) : NULL;
	// #105: 64 KB reads, not one: a section is up to ~1.5 MB, and the music / ambience streams'
	// block reads (audio.c's thread, same card) wait behind a whole one -- the user's hardware log
	// had the music queue run dry while track 1003's L2 sections loaded.
	for (long at = 0; d && at < n;) {
		const size_t k = n - at < 0x10000 ? (size_t)(n - at) : 0x10000;
		if (fread(d + at, 1, k, f) != k) {
			free(d);
			d = NULL;
			break;
		}
		at += (long)k;
	}
	fclose(f);
	if (d && len)
		*len = (u32)n;
	return d;
}

// MyIsPointInPoly (0x80046848): even-odd crossings of the edges (j, i).
static bool point_in_poly(const float p[2], const float (*pts)[2], int n) {
	bool in = false;
	for (int i = 0, j = n - 1; i < n; j = i++) {
		const float yi = pts[i][1], yj = pts[j][1];
		if ((yi <= p[1] && p[1] < yj) || (yj <= p[1] && p[1] < yi)) {
			const float x = (pts[j][0] - pts[i][0]) * (p[1] - yi) / (yj - yi) + pts[i][0];
			if (p[0] < x)
				in = !in;
		}
	}
	return in;
}

// FindDrivableSection (0x8004730c), with its move to the front.
static int find_drivable(const float p[2]) {
	for (int k = 0; k < s_ndrv; k++) {
		const int i = s_order[k];
		const Boundary* b = s_drv[i].b;
		if (b && point_in_poly(p, (const float (*)[2])b->pts, b->npts)) {
			memmove(s_order + 1, s_order, (size_t)k * sizeof(int));
			s_order[0] = i;
			return i;
		}
	}
	return -1;
}

// LoaderTrackGeometry (0x8003dddc): 0x34146 is the TrackPositionMarker list, 0x30 each from
// (chunk + 0x17) & ~0xf: +8 u32 NameHash, +0xc s32 Param, +0x10 bVector3 Position, +0x20 u16
// Angle, into TrackPositionMarkerList (0x803c2ce8) in file order. GetTrackPositionMarker(name,
// i) 0x8003b7e0 / 0x8003b770 is the i-th with bStringHash(name), GetNumTrackPositionMarkers
// 0x8003b7bc / 0x8003b734 their count. CalculateRacerPositions (0x80020d34) takes the
// "ForwardStartingPosition" markers on forward races, "BackwardStartingPosition" on reverse ones,
// Param = grid slot; Race::FigureOutBoundaries (0x80035ed4) the start / split / finish lines.
#define MAX_MARKERS 64
typedef struct {
	u32 hash;
	int slot;     // Param
	float pos[3];
	u16 angle;
} GridMark;
static GridMark s_mark[MAX_MARKERS];
static int s_nmark;
static u32 s_gridHash;  // the race direction's starting-position name
static int s_ngrid;     // markers with it

static u32 bstring_hash(const char* s) {  // bStringHash: h = h * 33 + c from 0xffffffff
	u32 h = 0xFFFFFFFFu;
	while (*s)
		h = h * 33 + (u8)*s++;
	return h;
}

static void parse_markers(const u8* d, u32 a, u32 b) {
	while (a + 8 <= b) {
		const u32 id = rd32(d + a), sz = rd32(d + a + 4);
		if (a + 8 + sz > b)
			return;
		if (id == 0x34146) {
			const u32 q = (a + 0x17) & ~0xFu, end = a + 8 + sz;
			for (u32 r = q; r + 0x30 <= end && s_nmark < MAX_MARKERS; r += 0x30) {
				GridMark* g = &s_mark[s_nmark++];
				g->hash = rd32(d + r + 8);
				g->slot = (int)rd32(d + r + 0xc);
				for (int k = 0; k < 3; k++)
					g->pos[k] = rdf(d + r + 0x10 + k * 4);
				g->angle = (u16)(d[r + 0x20] | (d[r + 0x21] << 8));
			}
		} else if (id & 0x80000000u) {
			parse_markers(d, a + 8, a + 8 + sz);
		}
		a += 8 + sz;
	}
}

int trackworld_marker_count(const char* name) {
	const u32 h = bstring_hash(name);
	int n = 0;
	for (int i = 0; i < s_nmark; i++)
		n += s_mark[i].hash == h;
	return n;
}

bool trackworld_marker(const char* name, int index, float pos[3], int* param, u16* angle) {
	const u32 h = bstring_hash(name);
	for (int i = 0; i < s_nmark; i++) {
		if (s_mark[i].hash != h || index-- != 0)
			continue;
		if (pos)
			memcpy(pos, s_mark[i].pos, sizeof(s_mark[i].pos));
		if (param)
			*param = s_mark[i].slot;
		if (angle)
			*angle = s_mark[i].angle;
		return true;
	}
	return false;
}

// VisibleSectionManager::Loader (0x80046d90) over TRACKB's 0x80034150, and the race's
// track-specific sections (FindTrackSpecificSections 0x80046d5c).
static bool parse_visible(int race) {
	const u8* d = s_trackb;
	u32 o = 0;
	while (o + 8 <= s_trackbLen) {
		const u32 id = rd32(d + o), sz = rd32(d + o + 4);
		if (o + 8 + sz > s_trackbLen)
			break;
		if (id == 0x80034150) {
			u32 q = o + 8;
			const u32 end = o + 8 + sz;
			while (q + 8 <= end) {
				const u32 cid = rd32(d + q), csz = rd32(d + q + 4);
				const u8* p = d + q + 8;
				if (q + 8 + csz > end)
					break;
				if (cid == 0x34151) {
					s_nbounds = (int)(csz / 0x8c);
					s_bounds = (Boundary*)calloc((size_t)s_nbounds + 1, sizeof(Boundary));
					for (int i = 0; i < s_nbounds; i++) {
						const u8* r = p + (size_t)i * 0x8c;
						Boundary* b = &s_bounds[i];
						b->num = rd16s(r + 8);
						b->npts = rd16s(r + 10);
						if (b->npts > MAX_BOUNDARY_POINTS)
							b->npts = MAX_BOUNDARY_POINTS;
						for (int k = 0; k < b->npts; k++) {
							b->pts[k][0] = rdf(r + 0xc + k * 8);
							b->pts[k][1] = rdf(r + 0x10 + k * 8);
						}
					}
				} else if (cid == 0x34152) {
					s_ndrv = (int)(csz / 0x94);
					s_drv = (Drivable*)calloc((size_t)s_ndrv + 1, sizeof(Drivable));
					s_order = (int*)calloc((size_t)s_ndrv + 1, sizeof(int));
					for (int i = 0; i < s_ndrv; i++) {
						const u8* r = p + (size_t)i * 0x94;
						Drivable* v = &s_drv[i];
						v->num = rd16s(r + 8);
						v->nvis = (int)rd32(r + 0x10);
						if (v->nvis < 0 || v->nvis > MAX_VISIBLE)
							v->nvis = 0;
						for (int k = 0; k < v->nvis; k++)
							v->vis[k] = rd16s(r + 0x14 + k * 2);
						s_order[i] = i;
					}
				} else if (cid == 0x34153) {
					for (u32 i = 0; i < csz / 0x110; i++) {
						const u8* r = p + i * 0x110;
						if ((int)rd32(r + 8) != race)
							continue;
						int n = (int)rd32(r + 0xc);
						if (n > MAX_TRACK_DRIVABLE)
							n = MAX_TRACK_DRIVABLE;
						s_ntrackDrv = n < 0 ? 0 : n;
						for (int k = 0; k < s_ntrackDrv; k++)
							s_trackDrv[k] = rd16s(r + 0x10 + k * 2);
					}
				} else if (cid == 0x34154) {
					for (u32 i = 0; i < csz / 0x20; i++) {
						const u8* r = p + i * 0x20;
						if ((int)rd32(r + 8) != race)
							continue;
						int n = (int)rd32(r + 0xc);
						if (n > MAX_SPECIAL)
							n = MAX_SPECIAL;
						for (int k = 0; k < n; k++)
							s_special[s_nspecial++] = rd16s(r + 0x10 + k * 2);
					}
				}
				q += 8 + csz;
			}
		}
		o += 8 + sz;
	}
	// FindBoundary (0x800472b0): the boundary of the drivable section's own number.
	for (int i = 0; i < s_ndrv; i++)
		for (int k = 0; k < s_nbounds; k++)
			if (s_bounds[k].num == s_drv[i].num)
				s_drv[i].b = &s_bounds[k];
	return s_ndrv > 0;
}

static bool load_index(const char* stream, int race) {
	char path[300];
	snprintf(path, sizeof(path), "%s/WORLD%d.NFSX", s_dir, race);
	u32 len = 0;
	u8* d = read_whole(path, &len);
	if (!d || len < 0x40 || memcmp(d, "NFSW", 4) || rd32(d + 4) != 1 || rd32(d + 12) != INDEX_RECORD) {
		wlog("%s: not a WORLD<race>.NFSX v1 (run tools/stage.py)", path);
		free(d);
		return false;
	}
	s_nsec = (int)rd32(d + 8);
	if (0x40 + (u32)s_nsec * INDEX_RECORD > len) {
		free(d);
		return false;
	}
	s_sec = (WSec*)calloc((size_t)s_nsec + 1, sizeof(WSec));
	for (int i = 0; i < s_nsec; i++) {
		const u8* r = d + 0x40 + (size_t)i * INDEX_RECORD;
		WSec* s = &s_sec[i];
		memcpy(s->stem, r, 16);
		s->num = (int)rd32(r + 0x10);
		for (int k = 0; k < 3; k++) {
			s->bbmin[k] = rdf(r + 0x14 + k * 4);
			s->bbmax[k] = rdf(r + 0x20 + k * 4);
		}
		s->size = rd32(r + 0x2c);
		s->nbatches = rd32(r + 0x34);
		s->fwd = rd32(r + 0x38);
		s->rev = rd32(r + 0x3c);
	}
	free(d);
	wlog("%s: %d section files", stream, s_nsec);
	return true;
}

static void make_model(WSec* s);

static void worker(void* arg) {
	(void)arg;
	while (!s_quit) {
		LightEvent_Wait(&s_go);
		for (;;) {
			if (s_quit)
				return;
			// #105: a section to make into a model first (the main thread waits on it to draw).
			int build = -1;
			LightLock_Lock(&s_lock);
			for (int i = 0; i < s_nsec && build < 0; i++)
				if (s_sec[i].state == SEC_BUILD)
					build = i;
			LightLock_Unlock(&s_lock);
			if (build >= 0) {
				WSec* s = &s_sec[build];
				const u64 t0 = svcGetSystemTick();
				make_model(s);
				s->buildTicks = svcGetSystemTick() - t0;
				LightLock_Lock(&s_lock);
				s->state = SEC_BUILT;
				LightLock_Unlock(&s_lock);
				continue;
			}
			int pick = -1;
			LightLock_Lock(&s_lock);
			for (int i = 0; i < s_nsec; i++)
				if (s_sec[i].state == SEC_QUEUED && (pick < 0 || s_sec[i].want > s_sec[pick].want)) {
					pick = i;
					if (s_sec[i].want == WANT_CURRENT)
						break;
				}
			LightLock_Unlock(&s_lock);
			if (pick < 0)
				break;
			char path[300];
			snprintf(path, sizeof(path), "%s/%s.nfsc", s_dir, s_sec[pick].stem);
			u8* b = read_whole(path, NULL);
			LightLock_Lock(&s_lock);
			if (s_sec[pick].state == SEC_QUEUED) {
				s_sec[pick].bytes = b;
				s_sec[pick].state = b ? SEC_READ : SEC_FAILED;
				b = NULL;
			}
			LightLock_Unlock(&s_lock);
			free(b);
		}
	}
}

static bool in_vis(const Drivable* v, int num) {
	for (int k = 0; k < v->nvis; k++)
		if (v->vis[k] == num)
			return true;
	return false;
}

static int want_level(int num);

static bool wanted_num(int num) {
	// The sky (track_pack.py's SKY_<race>, section 2600) is not streamed: skyrender.c loads it
	// with the race and draws it before the scenery, as SkyRender.cpp does.
	if (num == 2600)
		return false;
	for (int k = 0; k < s_nspecial; k++)
		if (s_special[k] == num)
			return true;
	if (s_cur < 0)
		return num % 100 < 10;
	return in_vis(&s_drv[s_cur], num);
}

// WANT_CURRENT for what the camera's drivable section sees (wanted_num), WANT_PREDICTED for what
// the predicted zone sees besides (DetermineStreamingSections 0x80043a50's list).
static int want_level(int num) {
	if (wanted_num(num))
		return WANT_CURRENT;
	if (num != 2600 && s_pred >= 0 && in_vis(&s_drv[s_pred], num))
		return WANT_PREDICTED;
	return WANT_NONE;
}

static int drivable_by_num(int num) {
	for (int i = 0; i < s_ndrv; i++)
		if (s_drv[i].num == num)
			return i;
	return -1;
}

static bool in_track_drivable(int num) {
	if (s_ntrackDrv < 0)
		return true;  // PORT: no 0x34153 list for this race
	for (int k = 0; k < s_ntrackDrv; k++)
		if (s_trackDrv[k] == num)
			return true;
	return false;
}

// GetPredictedZone (0x8004366c): where the car will be 1.5 s on (at most 100 m; none past
// 178.8 m/s), looked at from here, halfway and there. Above 17.9 m/s a STREAMER_PREDICTION zone
// (type 10) facing the way the car goes names the section first (+0x7c; +0x80.. the races it
// is for, 0-ended, none = all); else the drivable section there, which past the car must be one
// of this race's (0x34153). The farthest of the three in a row from here wins.
static int predicted_zone(void) {
	const float* p = s_spPos;
	const float* v = s_spVel;
	const float speed = sqrtf(v[0] * v[0] + v[1] * v[1]);
	float q[2] = { p[0], p[1] };
	if (speed <= 178.81091f) {
		const float t = speed * 1.5f <= 100.0f ? 1.5f : 100.0f / speed;
		q[0] = p[0] + v[0] * t;
		q[1] = p[1] + v[1] * t;
	}
	const float dx = q[0] - p[0], dy = q[1] - p[1];
	int z[3];
	for (int i = 0; i < 3; i++) {
		const float f = (float)i * 0.5f;
		const float pt[2] = { p[0] + dx * f, p[1] + dy * f };
		z[i] = -1;
		if (speed > 17.88109f) {
			const TrackPathZone* zz = NULL;
			while ((zz = tp_find_zone_type(pt, 0, TPZ_STREAMER_PREDICTION, zz)) != NULL) {
				if (zz->resetDir[0] * dx + zz->resetDir[1] * dy <= 0.0f)
					continue;
				bool ok = zz->data[1] == 0;
				for (int k = 1; !ok && k < 14 && zz->data[k]; k++)
					ok = zz->data[k] == s_race;
				if (ok) {
					z[i] = zz->data[0];
					break;
				}
			}
		}
		if (z[i] == -1) {
			const int di = find_drivable(pt);
			if (di >= 0 && (i == 0 || in_track_drivable(s_drv[di].num)))
				z[i] = s_drv[di].num;
		}
	}
	if (z[1] == -1)
		return z[0];
	return z[2] == -1 ? z[1] : z[2];
}

// DetermineCurrentZones (0x80043f64): a new prediction is taken once it held 3 calls in a row
// (the first one at once).
static void update_predicted_zone(void) {
	const int pz = s_spOn ? predicted_zone() : -1;
	if (pz == s_spCand)
		s_spCount++;
	else if (s_spCount == -1) {
		s_spCand = pz;
		s_spCount = 1000;
	} else {
		s_spCand = pz;
		s_spCount = 1;
	}
	int out = pz;
	if (pz != s_spZone && s_spCount < 3)
		out = s_spZone;
	s_spZone = out;
	s_pred = out >= 0 ? drivable_by_num(out) : -1;
}

void trackworld_set_stream_position(const float pos[2], const float vel[2]) {
	s_spPos[0] = pos[0];
	s_spPos[1] = pos[1];
	s_spVel[0] = vel[0];
	s_spVel[1] = vel[1];
	s_spOn = true;
}

// The LOD group table at header +0x3c ("GRPS", count, records), copied before the bytes go.
static void read_groups(WSec* s) {
	s->groups = NULL;
	s->ngroups = 0;
	s->list = NULL;
	if (s->size < 0x40)
		return;
	u32 off;
	memcpy(&off, s->bytes + 0x3c, 4);
	if (!off || off + 8 > s->size || memcmp(s->bytes + off, "GRPS", 4))
		return;
	u32 n;
	memcpy(&n, s->bytes + off + 4, 4);
	if (!n || off + 8 + (u64)n * GROUP_RECORD_SIZE > s->size)
		return;
	s->groups = malloc(n * sizeof(LodGroup));
	// #100: the headlight's list after the view's (list + nbatches).
	s->list = malloc((s->nbatches ? s->nbatches : 1) * 2 * sizeof(u16));
	if (!s->groups || !s->list) {
		free(s->groups);
		free(s->list);
		s->groups = NULL;
		s->list = NULL;
		return;
	}
	for (u32 i = 0; i < n; i++) {
		const u8* r = s->bytes + off + 8 + i * GROUP_RECORD_SIZE;
		LodGroup* g = &s->groups[i];
		memcpy(g->lo, r, 12);
		memcpy(g->hi, r + 12, 12);
		memcpy(&g->near, r + 24, 4);
		memcpy(&g->far, r + 28, 4);
		memcpy(&g->first, r + 32, 2);
		memcpy(&g->count, r + 34, 2);
		g->run = r[36];
		g->kind = r[37] <= KIND_SWAP ? r[37] : KIND_ALWAYS;
		if ((u32)g->first + g->count > s->nbatches)
			g->count = 0;
	}
	s->ngroups = (int)n;
}

// PORT (#105): this frame's main-thread section work, for the slow-frame log.
static int s_fsMade, s_fsEvicted;
static u64 s_fsMakeTicks;
void trackworld_frame_stats(int* made, float* makeMs, int* evicted) {
	*made = s_fsMade;
	*makeMs = (float)s_fsMakeTicks * 1000.0f / (float)SYSCLOCK_ARM11;
	*evicted = s_fsEvicted;
	s_fsMade = s_fsEvicted = 0;
	s_fsMakeTicks = 0;
}

// The read bytes into a model (s->m, NULL on failure) and the LOD groups; the bytes go. On the
// loader thread while racing (#105), on the main thread at the start (trackworld_load).
static void make_model(WSec* s) {
	char name[40];
	snprintf(name, sizeof(name), "%s.nfsc", s->stem);
	read_groups(s);
	s->m = model3d_load_mem(name, s->bytes, s->size);
	free(s->bytes);
	s->bytes = NULL;
	if (!s->m)
		wlog("%s: model3d_load_mem failed (%lu bytes; %lu KB loaded, linear free %lu KB)", name,
		     (unsigned long)s->size, (unsigned long)(s_loadedBytes / 1024), (unsigned long)(linearSpaceFree() / 1024));
}

// The section's model is in (LOADED) or failed (FAILED, read again after 30 frames, as NFSU2-3DS's
// world.c). Its size counts in s_loadedBytes while LOADED.
static bool evict_one(int below);

static void model_done(WSec* s) {
	if (s->m) {
		s->state = SEC_LOADED;
		s_loadedBytes += s->size;
	} else {
		free(s->groups);
		free(s->list);
		s->groups = NULL;
		s->list = NULL;
		s->ngroups = s->nlist = 0;
		s->state = SEC_FAILED;
		s->retryAt = s_frame + 30;
		// PORT: room for the retry (a big section needs its vertices in one piece): the least
		// recently wanted of the sections nothing wants, if any.
		evict_one(WANT_PREDICTED);
	}
}

static void unload(WSec* s) {
	s_fsEvicted++;
	model3d_free(s->m);
	s->m = NULL;
	free(s->groups);
	free(s->list);
	s->groups = NULL;
	s->list = NULL;
	s->ngroups = 0;
	s->nlist = 0;
	s->state = SEC_IDLE;
	s_loadedBytes -= s->size;
}

// Frees the least recently wanted loaded section wanted less than `below` (WANT_PREDICTED: only
// the unwanted; WANT_CURRENT: the predicted zone's too). False: none left.
static bool evict_one(int below) {
	WSec* old = NULL;
	for (int i = 0; i < s_nsec; i++) {
		WSec* s = &s_sec[i];
		if (s->state == SEC_LOADED && s->want < below && (!old || s->want < old->want ||
			(s->want == old->want && s->lastSeen < old->lastSeen)))
			old = s;
	}
	if (!old)
		return false;
	unload(old);
	return true;
}

// The pool: what is loaded plus the linear memory free past the reserve and headroom (a section's
// textures + vertices take about its .nfsc size, so loading one moves bytes from one to the
// other and the budget holds still), no less than BUDGET_BYTES, no more than BUDGET_MAX.
static u32 pool_budget(void) {
	const u32 free = linearSpaceFree();
	const u32 keep = LINEAR_RESERVE + BUDGET_HEADROOM;
	u32 b = s_loadedBytes + (free > keep ? free - keep : 0);
	if (b < BUDGET_BYTES)
		b = BUDGET_BYTES;
	return b > BUDGET_MAX ? BUDGET_MAX : b;
}

// Queues what is wanted and not loaded; frees the least recently wanted past the budget.
static void page(void) {
	const u32 budget = pool_budget();
	u32 blocked = 0;  // the predicted zone's idle sections with no room
	LightLock_Lock(&s_lock);
	bool queued = false;
	u32 pending = 0;  // the predicted sections' bytes queued or read, not loaded yet
	// The want levels change only with the camera's or the predicted drivable section.
	const bool rewant = s_cur != s_wantCur || s_pred != s_wantPred;
	s_wantCur = s_cur;
	s_wantPred = s_pred;
	for (int i = 0; i < s_nsec; i++) {
		WSec* s = &s_sec[i];
		if (rewant)
			s->want = (u8)want_level(s->num);
		if (s->want == WANT_PREDICTED && (s->state == SEC_QUEUED || s->state == SEC_READ))
			pending += s->size;
	}
	for (int i = 0; i < s_nsec; i++) {
		WSec* s = &s_sec[i];
		if (s->state == SEC_FAILED && s->retryAt && s_frame >= s->retryAt) {
			s->state = SEC_IDLE;
			s->retryAt = 0;
		}
		if (s->want != WANT_NONE) {
			s->lastSeen = s_frame;
			// The predicted zone's only while the pool has room: past it they would push each other out.
			if (s->state == SEC_IDLE &&
				(s->want == WANT_CURRENT || s_loadedBytes + pending + s->size <= budget)) {
				if (s->want == WANT_PREDICTED)
					pending += s->size;
				s->state = SEC_QUEUED;
				queued = true;
			} else if (s->state == SEC_IDLE) {
				blocked += s->size;
			}
		} else if (s->state == SEC_QUEUED) {
			s->state = SEC_IDLE;
		}
	}
	LightLock_Unlock(&s_lock);
	if (queued)
		LightEvent_Signal(&s_go);
	// PORT: room for the predicted zone's waiting sections is made from the sections nothing wants
	// (least recently wanted first); they queue on the next frame, before they come into view.
	while (blocked && s_loadedBytes + pending + blocked > budget && evict_one(WANT_PREDICTED)) {
	}
	while ((s_loadedBytes > budget || linearSpaceFree() < LINEAR_RESERVE) && evict_one(WANT_PREDICTED)) {
	}
	while ((s_loadedBytes > budget || linearSpaceFree() < LINEAR_RESERVE) && evict_one(WANT_CURRENT)) {
	}
}

bool trackworld_load(const char* gameDir, int race, const char* stream, bool reverse, const float start[2]) {
	trackworld_free();
	char path[300];
	snprintf(path, sizeof(path), "%s/TRACKS/TRACKB%d.lzc", gameDir, race);
	u32 len = 0;
	u8* raw = read_whole(path, &len);
	u32 consumed = 0;
	if (!raw || !jdlz_decompress(raw, len, 0, &s_trackb, &s_trackbLen, &consumed)) {
		wlog("%s: not found or not JDLZ", path);
		free(raw);
		return false;
	}
	free(raw);
	// TopologyTree::Loader (0x8003d0e0) over the same TRACKB: the road GetElevation reads.
	if (!topo_load(s_trackb, s_trackbLen))
		wlog("TRACKB%d: no TopologyTree (0x34130..0x34134) -- nothing to stand on", race);
	// TrackPathManager::Loader (0x80040c14) over the same TRACKB (0x80034147), then
	// SetReverseTrackDirection (0x8004114c) by the race's direction, as
	// EndGameFlowLoadingTrackSpecific (0x80049df0) does: race distance, laps, positions.
	if (tp_load(s_trackb, s_trackbLen)) {
		tp_set_reverse_track_direction(reverse ? 1 : 0);
		wlog("TRACKB%d: track path %.1f m, %d paths, %d points, %d zones", race, (double)tp_manager()->length,
			tp_manager()->numPaths, tp_manager()->numPoints, tp_manager()->numZones);
	} else {
		wlog("TRACKB%d: no track path (0x80034147) -- no laps or positions", race);
	}
	// LoaderTrackRoutes (0x8003fcc4) over the same TRACKB (0x34121..0x34124), then
	// InitTrackRoutes (0x80040604) after the track path's direction (EndGameFlowLoadingTrackSpecific
	// 0x80049e08): the routes Car::GetRoute and the resets read.
	if (tr_load(s_trackb, s_trackbLen) && tr_init_track_routes()) {
		const TrackRouteManager* rm = tr_manager();
		wlog("TRACKB%d: track routes: %d racing, %d traffic, %d signposts", race, rm->numRacing, rm->numTraffic,
			rm->numSignposts);
	} else {
		wlog("TRACKB%d: no track routes (0x34121..0x34124)", race);
	}
	s_race = race;
	s_ntrackDrv = -1;
	s_spOn = false;
	s_spZone = s_spCand = s_pred = -1;
	s_spCount = -1;
	s_wantCur = s_wantPred = -2;
	if (!parse_visible(race)) {
		wlog("TRACKB%d: no VisibleSections (0x80034150)", race);
		trackworld_free();
		return false;
	}
	snprintf(s_dir, sizeof(s_dir), "%s/TRACKS/%s", gameDir, stream);
	if (!load_index(stream, race)) {
		trackworld_free();
		return false;
	}
	// The stream's texture animations (tools/track_pack.py's TEXANIM.BIN), before any section.
	{
		u32 alen = 0;
		snprintf(path, sizeof(path), "%s/TEXANIM.BIN", s_dir);
		u8* ad = read_whole(path, &alen);
		model3d_set_tex_anims(ad, alen);
		free(ad);
		wlog("%s: %d texture animations", path, model3d_num_tex_anims());
	}
	s_reverse = reverse;
	s_nmark = 0;
	parse_markers(s_trackb, 0, s_trackbLen);
	s_gridHash = bstring_hash(reverse ? "BackwardStartingPosition" : "ForwardStartingPosition");
	s_ngrid = 0;
	for (int i = 0; i < s_nmark; i++)
		s_ngrid += s_mark[i].hash == s_gridHash;
	wlog("race %d: %d boundaries, %d drivable sections, %d track-specific, %d grid slots, %s", race, s_nbounds,
		s_ndrv, s_nspecial, s_ngrid, reverse ? "reverse" : "forward");
	float slot0[3];
	if (!start) {
		if (!trackworld_grid(0, slot0, NULL)) {
			// CalculateRacerPositions' track-path fallback is left out: every PC TRACKB has 8 Forward- and
			// 8 BackwardStartingPosition markers (the drifts, never reversed, forward only).
			wlog("race %d: no grid slot 0 -- the car at the origin", race);
			slot0[0] = slot0[1] = 0;
		}
		start = slot0;
	}

	LightLock_Init(&s_lock);
	LightEvent_Init(&s_go, RESET_ONESHOT);
	s_quit = false;
	s32 prio = 0x30;
	svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
	prio = prio + 2 > 0x3F ? 0x3F : prio + 2;
	s_thread = threadCreate(worker, NULL, WORKER_STACK, prio, 2, false);
	if (!s_thread)
		s_thread = threadCreate(worker, NULL, WORKER_STACK, prio, -1, false);

	// The first frame's sections, read here and now.
	s_cur = find_drivable(start);
	const u64 t0 = osGetTime();
	int n = 0;
	for (int i = 0; i < s_nsec; i++) {
		WSec* s = &s_sec[i];
		if (!wanted_num(s->num))
			continue;
		snprintf(path, sizeof(path), "%s/%s.nfsc", s_dir, s->stem);
		s->bytes = read_whole(path, NULL);
		if (!s->bytes) {
			wlog("%s: not found", path);
			s->state = SEC_FAILED;
			continue;
		}
		make_model(s);
		model_done(s);
		s->lastSeen = s_frame;
		s->want = WANT_CURRENT;  // drawn before the first page()
		n++;
	}
	wlog("start in %s: %d sections, %lu KB, %lu ms", s_cur >= 0 ? "a drivable section" : "no drivable section",
		n, (unsigned long)(s_loadedBytes / 1024), (unsigned long)(osGetTime() - t0));
	s_ready = true;
	return true;
}

// CalculateRacerPositions (0x80020d34), its marker path: slot `slot`'s position and bAngle, z
// then from TopologyCoordinate::GetElevation at the marker (one coordinate for all the slots, as
// retail's local one; static here, it is 14 KB).
static TopoCoord s_gridCoord;

bool trackworld_grid(int slot, float pos[3], u16* angle) {
	for (int i = 0; i < s_nmark; i++)
		if (s_mark[i].hash == s_gridHash && s_mark[i].slot == slot) {
			memcpy(pos, s_mark[i].pos, sizeof(s_mark[i].pos));
			if (angle)
				*angle = s_mark[i].angle;
			if (topo_ready()) {
				topo_coord_init(&s_gridCoord);
				pos[2] = topo_get_elevation(&s_gridCoord, pos, NULL, NULL, NULL);
			}
			return true;
		}
	return false;
}

float trackworld_elevation(TopoCoord* c, const float p[3], int* terrain, float normal[3], bool* hit) {
	if (!topo_ready()) {
		if (hit)
			*hit = false;
		if (terrain)
			*terrain = 1;
		if (normal) {
			normal[0] = normal[1] = 0.0f;
			normal[2] = -1.0f;
		}
		return p[2];
	}
	return topo_get_elevation(c, p, terrain, normal, hit);
}

void trackworld_free(void) {
	s_ngrid = s_nmark = 0;
	if (s_thread) {
		s_quit = true;
		LightEvent_Signal(&s_go);
		threadJoin(s_thread, U64_MAX);
		threadFree(s_thread);
		s_thread = NULL;
	}
	model3d_set_tex_anims(NULL, 0);
	for (int i = 0; i < s_nsec; i++) {
		model3d_free(s_sec[i].m);
		free(s_sec[i].bytes);
		free(s_sec[i].groups);
		free(s_sec[i].list);
	}
	free(s_sec);
	s_sec = NULL;
	s_nsec = 0;
	free(s_bounds);
	s_bounds = NULL;
	s_nbounds = 0;
	free(s_drv);
	s_drv = NULL;
	free(s_order);
	s_order = NULL;
	s_ndrv = 0;
	s_nspecial = 0;
	topo_free();
	tr_free();  // these point into s_trackb
	tp_free();
	free(s_trackb);
	s_trackb = NULL;
	s_trackbLen = 0;
	s_loadedBytes = 0;
	s_cur = -1;
	s_ready = false;
}

// The decompressed TRACKB (kept until trackworld_free), for the EventManager's triggers (#75).
const u8* trackworld_trackb(u32* len) {
	if (len) *len = s_trackbLen;
	return s_trackb;
}

bool trackworld_ready(void) {
	return s_ready;
}

int trackworld_drivable_section(void) {
	return s_cur >= 0 ? s_drv[s_cur].num : -1;
}

int trackworld_visible_sections(const s16** out) {
	if (s_cur < 0 || s_drv[s_cur].nvis <= 0) {
		*out = NULL;
		return 0;
	}
	*out = s_drv[s_cur].vis;
	return s_drv[s_cur].nvis;
}

void trackworld_update(const float cam[3]) {
	if (!s_ready)
		return;
	s_frame++;
	const int was = s_cur;
	const int wasPred = s_spZone;
	update_predicted_zone();
	s_cur = find_drivable(cam);
	if (s_cur != was)
	{
		// PORT (diagnostics): the wanted sections by state.
		int n[SEC_NSTATES] = { 0 };
		for (int i = 0; i < s_nsec; i++)
			if (wanted_num(s_sec[i].num) && s_sec[i].state >= 0 && s_sec[i].state < SEC_NSTATES)
				n[s_sec[i].state]++;
		wlog("drivable section %d -> %d (wanted: %d loaded, %d read, %d queued, %d idle, %d failed; %lu KB, linear free %lu KB; predicted %d)",
		     was >= 0 ? s_drv[was].num : -1, trackworld_drivable_section(), n[SEC_LOADED], n[SEC_READ], n[SEC_QUEUED],
		     n[SEC_IDLE], n[SEC_FAILED], (unsigned long)(s_loadedBytes / 1024), (unsigned long)(linearSpaceFree() / 1024),
		     s_spZone);
		s_late += (u32)(n[SEC_READ] + n[SEC_QUEUED] + n[SEC_IDLE] + n[SEC_BUILD] + n[SEC_BUILT]);
		s_changes++;
	}
	if (s_spZone != wasPred && s_spZone >= 0)
		s_predChanges++;
	// PORT: every 300 frames, how many sections the camera wanted before they were loaded.
	if (s_frame % 300 == 0 && s_changes) {
		wlog("streaming: %lu section changes, %lu sections not loaded yet when wanted, %lu predicted-zone changes, %lu KB loaded",
		     (unsigned long)s_changes, (unsigned long)s_late, (unsigned long)s_predChanges,
		     (unsigned long)(s_loadedBytes / 1024));
		s_changes = s_late = s_predChanges = 0;
	}
	page();
	// #105: a model the loader thread finished is drawn from now on.
	bool building = false;
	for (int i = 0; i < s_nsec; i++) {
		WSec* s = &s_sec[i];
		LightLock_Lock(&s_lock);
		const int st = s->state;
		LightLock_Unlock(&s_lock);
		if (st == SEC_BUILT) {
			s_loadedBytes -= s->size;  // reserved at BUILD
			model_done(s);
			s_fsMade++;
			s_fsMakeTicks += s->buildTicks;
		} else if (st == SEC_BUILD)
			building = true;
	}
	if (building)
		return;
	// One read section at a time becomes a model (the copy into linear memory is the cost; on the
	// loader thread, #105): the camera's first, then the predicted zone's.
	for (int level = WANT_CURRENT; level >= WANT_NONE; level--) {
		for (int i = 0; i < s_nsec; i++) {
			WSec* s = &s_sec[i];
			if (s->state != SEC_READ || s->want != level)
				continue;
			if (level == WANT_NONE) {
				free(s->bytes);
				s->bytes = NULL;
				s->state = SEC_IDLE;
				return;
			}
			while (linearSpaceFree() < s->size + LINEAR_RESERVE && evict_one(level)) {
			}
			if (linearSpaceFree() < s->size + LINEAR_RESERVE) {
				// Everything loaded is wanted as much: it waits (READ) for the camera to move on.
				if (!s->waitLogged)
					wlog("%s: waits for linear memory (%lu KB, %lu KB free)", s->stem, (unsigned long)(s->size / 1024),
					     (unsigned long)(linearSpaceFree() / 1024));
				s->waitLogged = true;
				if (level == WANT_CURRENT)
					return;
				continue;
			}
			s->waitLogged = false;
			s_loadedBytes += s->size;  // reserved while it builds
			LightLock_Lock(&s_lock);
			s->state = SEC_BUILD;
			LightLock_Unlock(&s_lock);
			LightEvent_Signal(&s_go);
			return;
		}
	}
}

// TrackStreamer::IsLoadingInProgress's part the port needs: the camera's sections (WANT_CURRENT)
// not yet drawable (queued, read or being made into a model).
void trackworld_trim(const char* why) {
	const u32 before = s_loadedBytes;
	int n = 0;
	while (evict_one(WANT_PREDICTED))
		n++;
	if (n)
		wlog("trim for %s: %d unwanted section(s) freed (%lu KB), linear free %lu KB", why, n,
		     (unsigned long)((before - s_loadedBytes) / 1024), (unsigned long)(linearSpaceFree() / 1024));
}

int trackworld_current_pending(void) {
	if (!s_ready)
		return 0;
	int n = 0;
	for (int i = 0; i < s_nsec; i++) {
		LightLock_Lock(&s_lock);
		const int st = s_sec[i].state;
		LightLock_Unlock(&s_lock);
		if (s_sec[i].want == WANT_CURRENT && st != SEC_LOADED && st != SEC_FAILED)
			n++;
	}
	return n;
}

// PORT: the whole section's box against the clip volume (retail culls per instance).
static bool box_visible(const C3D_Mtx* vp, const float lo[3], const float hi[3]) {
	int out[5] = { 0, 0, 0, 0, 0 };
	for (int c = 0; c < 8; c++) {
		const C3D_FVec p = FVec4_New(c & 1 ? hi[0] : lo[0], c & 2 ? hi[1] : lo[1], c & 4 ? hi[2] : lo[2], 1.0f);
		const C3D_FVec q = Mtx_MultiplyFVec4(vp, p);
		out[0] += q.x > q.w;
		out[1] += q.x < -q.w;
		out[2] += q.y > q.w;
		out[3] += q.y < -q.w;
		out[4] += q.w <= 0.0f;
	}
	for (int k = 0; k < 5; k++)
		if (out[k] == 8)
			return false;
	return true;
}

// The view's far plane (0: none, the main views' 10000 reach past every section). A section whose
// box is further from the LOD eye is skipped.
static float s_farCull;
void trackworld_set_far_cull(float far) {
	s_farCull = far;
}

static bool box_beyond_far(const float lo[3], const float hi[3]) {
	if (s_farCull <= 0.0f || !s_lodView)
		return false;
	float d2 = 0.0f;
	for (int k = 0; k < 3; k++) {
		const float e = s_lodEye[k], d = e < lo[k] ? lo[k] - e : e > hi[k] ? e - hi[k] : 0.0f;
		d2 += d * d;
	}
	return d2 > s_farCull * s_farCull;
}

void trackworld_set_lod_swap(bool on) {
	s_lodSwap = on;
}

void trackworld_set_lod_view(const float eye[3], float H) {
	memcpy(s_lodEye, eye, sizeof(s_lodEye));
	s_lodScale = H > 1.0f ? LOD_H / H : 1.0f;
	// PORT (#80, NFSUG-3DS): the bands reach at most twice as far as at LOD_H's view. The jump
	// camera's 20-degree zoom (g_InitJumpZoom) put them 4.8 x out, the far city at full detail:
	// GPU 26.7 ms + draw 8.8 there on hardware (2026-12-05), the 30 FPS slot missed.
	if (s_lodScale < 0.5f)
		s_lodScale = 0.5f;
	s_lodView = true;
}

// DrawAScenery 0x800458bc's choice, a group at a time (track_pack.py): the groups in view whose
// band holds the camera's distance to their box (its nearest point, at LOD_H) and whose run is
// the always run or the race direction's, into s->list (the groups' batches are in file order).
// The clip volume's planes from vp (x <= w, -x <= w, y <= w, -y <= w, w > 0: box_visible's
// five tests), once a frame: a box is out when its corner farthest along a plane's normal is
// behind it -- five dot products a group instead of box_visible's eight corner transforms.
static float s_planes[5][4];
static const C3D_Mtx* s_planesFor;

static void clip_planes(const C3D_Mtx* vp) {
	const C3D_FVec* r = vp->r;
	const float sgn[4] = { -1.0f, 1.0f, -1.0f, 1.0f };
	for (int k = 0; k < 4; k++) {
		const C3D_FVec a = r[k / 2];
		s_planes[k][0] = r[3].x + sgn[k] * a.x;
		s_planes[k][1] = r[3].y + sgn[k] * a.y;
		s_planes[k][2] = r[3].z + sgn[k] * a.z;
		s_planes[k][3] = r[3].w + sgn[k] * a.w;
	}
	s_planes[4][0] = r[3].x;
	s_planes[4][1] = r[3].y;
	s_planes[4][2] = r[3].z;
	s_planes[4][3] = r[3].w;
}

// NFSUG-3DS (#100, HEADLIGHTS): the projector's planes (world space, inside >= 0), while on.
static float s_hlPlanes[6][4];
static bool s_hlOn;

void trackworld_set_headlight(const float planes[6][4]) {
	s_hlOn = planes != NULL;
	if (s_hlOn)
		memcpy(s_hlPlanes, planes, sizeof(s_hlPlanes));
}

static bool box_in_headlight(const float lo[3], const float hi[3]) {
	for (int k = 0; k < 6; k++) {
		const float* pl = s_hlPlanes[k];
		if (pl[0] * (pl[0] >= 0.0f ? hi[0] : lo[0]) + pl[1] * (pl[1] >= 0.0f ? hi[1] : lo[1]) +
			pl[2] * (pl[2] >= 0.0f ? hi[2] : lo[2]) + pl[3] < 0.0f)
			return false;
	}
	return true;
}

static bool box_in_planes(const float lo[3], const float hi[3]) {
	for (int k = 0; k < 5; k++) {
		const float* pl = s_planes[k];
		const float d = pl[0] * (pl[0] >= 0.0f ? hi[0] : lo[0]) + pl[1] * (pl[1] >= 0.0f ? hi[1] : lo[1]) +
			pl[2] * (pl[2] >= 0.0f ? hi[2] : lo[2]) + pl[3];
		if (k < 4 ? d < 0.0f : d <= 0.0f)
			return false;
	}
	return true;
}

// `base`: 0 the player view's runs, RUN_REFLECT the reflection view's (#56), RUN_ENV the env
// views' (#100); `eye` and `scale` (LOD_H / H) the view's.
static void lod_list_at(const C3D_Mtx* vp, WSec* s, u8 base, const float eye[3], float scale) {
	s->nlist = 0;
	s->nhlist = 0;
	// #100: eTagHeadlightCallback 0x800042f0 tags (+0x2e = 0x200) what the player view draws
	// inside the headlight view: those groups' batches also go to the headlight's list.
	const bool hl = base == 0 && s_hlOn;
	u16* hlist = s->list + s->nbatches;
	if (s_planesFor != vp) {
		clip_planes(vp);
		s_planesFor = vp;
	}
	const u8 dirRun = base + (s_reverse ? 2 : 1);
	for (int k = 0; k < s->ngroups; k++) {
		const LodGroup* g = &s->groups[k];
		if (!g->count || (g->run != base && g->run != dirRun))
			continue;
		float d2 = 0.0f;
		for (int a = 0; a < 3; a++) {
			const float e = eye[a];
			const float q = e < g->lo[a] ? g->lo[a] - e : (e > g->hi[a] ? e - g->hi[a] : 0.0f);
			d2 += q * q;
		}
		const float d = sqrtf(d2) * scale;
		s_lodTotal++;
		// The swap is the player view's alone (DrawAScenery's LOD-0 pick is its loop's).
		const bool swap = s_lodSwap && base == 0;
		if (g->kind == (swap ? KIND_NORMAL : KIND_SWAP))
			continue;
		const float nearEdge = swap && g->kind == KIND_EXTEND ? 0.0f : g->near;
		if (!(d > nearEdge || nearEdge <= 0.0f) || d > g->far || !box_in_planes(g->lo, g->hi))
			continue;
		for (int b = 0; b < g->count; b++)
			s->list[s->nlist++] = (u16)(g->first + b);
		if (hl && box_in_headlight(g->lo, g->hi))
			for (int b = 0; b < g->count; b++)
				hlist[s->nhlist++] = (u16)(g->first + b);
		s_lodDrawn++;
	}
}

static void lod_list(const C3D_Mtx* vp, WSec* s, bool reflect) {
	lod_list_at(vp, s, reflect ? RUN_REFLECT : 0, s_lodEye, s_lodScale);
}

// NFSUG-3DS (#100, WORLDENVMAP): an env view's scenery (eDisplayFrame 0x8000474c's StuffScenery for
// eView 10..15 with cull flag 0x1000): each section's env runs (track_pack.py RUN_ENV), seen from
// `eye` with the view's H (256 / tan(fov / 2)). Sections as the player view has them loaded.
void trackworld_draw_env(const C3D_Mtx* vp, const float eye[3], float H) {
	if (!s_ready)
		return;
	const float scale = H > 1.0f ? LOD_H / H : 1.0f;
	s_planesFor = NULL; // each face's matrix, at the same address
	for (int pass = MODEL3D_OPAQUE; pass <= MODEL3D_BLENDED; pass++) {
		for (int i = 0; i < s_nsec; i++) {
			WSec* s = &s_sec[i];
			if (s->state != SEC_LOADED || s->want != WANT_CURRENT || !s->groups ||
			    !box_visible(vp, s->bbmin, s->bbmax))
				continue;
			if (pass == MODEL3D_OPAQUE)
				lod_list_at(vp, s, RUN_ENV, eye, scale);
			model3d_draw_list(s->m, vp, (Model3DPass)pass, s->list, s->nlist);
		}
	}
	s_planesFor = NULL;
}

// NFSUG-3DS (#56): the reflection view's scenery (StuffScenery for eView 4 with cull flag 0x800):
// each section's reflection runs, mirrored by track_pack.py. Only packs with LOD groups have them.
void trackworld_draw_reflection(const C3D_Mtx* vp) {
	if (!s_ready || !s_lodView)
		return;
	s_planesFor = NULL;
	for (int pass = MODEL3D_OPAQUE; pass <= MODEL3D_BLENDED; pass++) {
		for (int i = 0; i < s_nsec; i++) {
			WSec* s = &s_sec[i];
			if (s->state != SEC_LOADED || s->want != WANT_CURRENT || !s->groups ||
			    !box_visible(vp, s->bbmin, s->bbmax))
				continue;
			if (pass == MODEL3D_OPAQUE)
				lod_list(vp, s, true);
			model3d_draw_list(s->m, vp, (Model3DPass)pass, s->list, s->nlist);
		}
	}
	s_planesFor = NULL;
}

void trackworld_draw(const C3D_Mtx* vp) {
	if (!s_ready)
		return;
	s_planesFor = NULL; // a new frame's matrix (racescene passes the same local each frame)
	// PORT: how many LOD groups were drawn of those looked at, every 300 frames.
	if (s_lodView && s_frame % 300 == 0 && s_lodTotal) {
		wlog("LOD groups: %lu of %lu drawn", (unsigned long)s_lodDrawn, (unsigned long)s_lodTotal);
		s_lodDrawn = s_lodTotal = 0;
	}
	for (int pass = MODEL3D_OPAQUE; pass <= MODEL3D_BLENDED; pass++) {
		// #100 (HEADLIGHTS): ps_Model 0x10 / 0xf's headlight term on the tagged batches, added after
		// the opaque pass (model3d_draw_headlight_list).
		if (pass == MODEL3D_BLENDED && s_hlOn)
			for (int i = 0; i < s_nsec; i++) {
				WSec* s = &s_sec[i];
				if (s->state == SEC_LOADED && s->groups && s->list && s->nhlist > 0)
					model3d_draw_headlight_list(s->m, vp, s->list + s->nbatches, s->nhlist);
			}
		for (int i = 0; i < s_nsec; i++) {
			WSec* s = &s_sec[i];
			if (pass == MODEL3D_OPAQUE)
				s->nhlist = 0;
			if (s->state != SEC_LOADED || s->want != WANT_CURRENT || !box_visible(vp, s->bbmin, s->bbmax) ||
				box_beyond_far(s->bbmin, s->bbmax))
				continue;
			if (s->groups && s_lodView) {
				if (pass == MODEL3D_OPAQUE)
					lod_list(vp, s, false);
				model3d_draw_list(s->m, vp, (Model3DPass)pass, s->list, s->nlist);
				continue;
			}
			// The always run, then the race direction's.
			if (s_reverse)
				model3d_draw_runs(s->m, vp, (Model3DPass)pass, 0, (int)s->fwd, (int)s->rev, (int)s->nbatches);
			else
				model3d_draw_runs(s->m, vp, (Model3DPass)pass, 0, (int)s->fwd, (int)s->fwd, (int)s->rev);
		}
	}
}
