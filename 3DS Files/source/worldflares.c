// worldflares -- see worldflares.h. New for NFSUG-3DS (TASKS.md #56).
//
// Retail (GC Speed.elf, WorldModel.cpp / eLightFlare):
//   LoaderLightList 0x8015e82c, the 0x80135100 branch: per 0x135101 child, the eLightFlarePackHeader
//   (0x40 bytes at the child's data rounded up to 16: Version +0x08 must be 3, else the pack is
//   dropped; NumLightFlares +0x30); per 0x135102 child, NumLightFlares eLightFlare records of 0x50
//   (data rounded up to 16), linked in order onto the pack's list; then bList::Sort with
//   flareCheck 0x8015e44c (ScenerySectionNumber +0x2c, ascending) and MakeMapping 0x8015e588.
//   eLightFlare: +0x08 NameHash, +0x0c Enabled, +0x0d Type, +0x0e Flags, +0x10 position,
//   +0x1c ReflectPosZ (999 in the PC data), +0x20 direction, +0x2c ScenerySectionNumber, +0x2e name.
//   MakeMapping: SectionFlareMapping (0x80345ea8), 26 rows (section / 100) x 10 (section % 100) of
//   0x30 bytes: +0 touched, +4 the section, +8 the count, +0xc the first flare (each run of one
//   section in the sorted list), +0x10 max xyz, +0x20 min xyz (unMakeMapping 0x8015e4d4: -999999 /
//   999999) over its flares' positions.
//   eRenderWorldLightFlares 0x801634dc (view, flareType): in game (state 6, no streaming loading
//   screen), FindDrivableSection(view's position); unTouchMapping 0x8015e468; per section in its
//   visible list (a % 100 in 10..19 -- a LOD section -- is its section - 10),
//   RenderMappedSection 0x801633cc: % 100 < 10, a count, not yet touched this call -> touched; the
//   box in the view (GetVisibleState) -> eRenderLightFlare(view, flare, identity, 1.0 (0x802816e4),
//   reflexion 0, flareType, 0.0) for each. (With r13-0x6d38 set every pack's every flare is drawn
//   at 1.0 instead; it is 0.)
//   eDisplayFrame calls it in the reflection views (flareType 2), the env-map faces (1) and the
//   player views (0, after RenderCars' world models).
// PORT: the env-map faces draw no world flares (they draw the race's sky dome only, racescene.c).
// PORT: eRenderLightFlare's GetElevation for flareType 2 (the ground under the flare into +0x1c) is
// done once here at load from the track's topology; with no road under a flare it keeps 999 and
// the reflection view skips it (retail: g = z there, inside 0.05, so none).
// PORT: every pack's flares are mapped together (one pack per PC TRACKB).
#include "worldflares.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dbglog.h"
#include "topology.h"
#include "trackworld.h"

#define ROWS 26
#define COLS 10

typedef struct {
	u8 touched;
	int count, first;
	float mx[3], mn[3];
} Mapping;

static FlareWorld* s_f;
static int s_n;
static Mapping s_map[ROWS][COLS];
static u32 s_drawn;  // flares submitted since the last worldflares_take

static void wlog(const char* fmt, ...) {
	char b[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	dbglog_line("worldflares: ", b);
}

static u32 rd32(const u8* p) {
	u32 v;
	memcpy(&v, p, 4);
	return v;
}

static float rdf(const u8* p) {
	float v;
	memcpy(&v, p, 4);
	return v;
}

typedef struct {
	FlareWorld f;
	s16 section;
	int order;
} Rec;

static int cmp_rec(const void* a, const void* b) {
	const Rec* x = (const Rec*)a;
	const Rec* y = (const Rec*)b;
	if (x->section != y->section)
		return x->section < y->section ? -1 : 1;
	return x->order - y->order;  // bList::Sort keeps equal sections in order
}

void worldflares_free(void) {
	free(s_f);
	s_f = NULL;
	s_n = 0;
	memset(s_map, 0, sizeof(s_map));
}

int worldflares_load(const u8* trackb, u32 len) {
	worldflares_free();
	if (!trackb)
		return 0;
	// Count first: every 0x135102 under a 0x80135100 after a version-3 header.
	Rec* recs = NULL;
	int nrec = 0, cap = 0;
	for (u32 off = 0; off + 8 <= len;) {
		const u32 id = rd32(trackb + off), sz = rd32(trackb + off + 4);
		if (off + 8 + sz > len)
			break;
		if (id == 0x80135100u) {
			int want = -1;  // the current pack's NumLightFlares, -1 no (good) header yet
			for (u32 c = off + 8; c + 8 <= off + 8 + sz;) {
				const u32 cid = rd32(trackb + c), csz = rd32(trackb + c + 4);
				const u32 end = c + 8 + csz;
				if (end > off + 8 + sz)
					break;
				const u32 d = (c + 8 + 15) & ~15u;
				if (cid == 0x135101u && d + 0x40 <= end) {
					want = rd32(trackb + d + 8) == 3 ? (int)rd32(trackb + d + 0x30) : -1;
				} else if (cid == 0x135102u && want > 0) {
					int n = want;
					if (d + (u32)n * 0x50 > end)
						n = (int)((end - d) / 0x50);
					if (nrec + n > cap) {
						cap = nrec + n;
						Rec* r = (Rec*)realloc(recs, (size_t)cap * sizeof(Rec));
						if (!r) {
							free(recs);
							wlog("no memory for %d flares", cap);
							return 0;
						}
						recs = r;
					}
					for (int i = 0; i < n; i++) {
						const u8* p = trackb + d + (u32)i * 0x50;
						Rec* r = &recs[nrec];
						memset(r, 0, sizeof(*r));
						if (!p[0x0c])
							continue;  // PORT: Enabled 0 (none in the PC data) is not drawn
						r->f.type = p[0x0d];
						r->f.flags = (u16)(p[0x0e] | (p[0x0f] << 8));
						for (int k = 0; k < 3; k++) {
							r->f.pos[k] = rdf(p + 0x10 + 4 * k);
							r->f.dir[k] = rdf(p + 0x20 + 4 * k);
						}
						r->f.reflectZ = rdf(p + 0x1c);
						memcpy(&r->section, p + 0x2c, 2);
						r->order = nrec;
						nrec++;
					}
					want = -1;
				}
				c = end;
			}
		}
		off += 8 + sz;
	}
	if (!nrec) {
		free(recs);
		wlog("no world light flares in TRACKB");
		return 0;
	}
	qsort(recs, (size_t)nrec, sizeof(Rec), cmp_rec);
	s_f = (FlareWorld*)malloc((size_t)nrec * sizeof(FlareWorld));
	if (!s_f) {
		free(recs);
		wlog("no memory for %d flares", nrec);
		return 0;
	}
	// MakeMapping, and the ground under each flare for the reflection view.
	static TopoCoord coord;  // 14 KB
	topo_coord_init(&coord);
	int nGround = 0, nOut = 0;
	for (int r = 0; r < ROWS; r++)
		for (int c = 0; c < COLS; c++) {
			Mapping* m = &s_map[r][c];
			m->first = -1;
			for (int k = 0; k < 3; k++) {
				m->mx[k] = -999999.0f;
				m->mn[k] = 999999.0f;
			}
		}
	for (int i = 0; i < nrec; i++) {
		s_f[i] = recs[i].f;
		const int s = recs[i].section, row = s / 100, col = s % 100;
		if (s < 0 || row >= ROWS || col >= COLS) {
			nOut++;  // retail's grid has no cell for it (none in the PC data)
			continue;
		}
		Mapping* m = &s_map[row][col];
		if (m->first < 0)
			m->first = i;
		m->count++;
		for (int k = 0; k < 3; k++) {
			if (s_f[i].pos[k] > m->mx[k])
				m->mx[k] = s_f[i].pos[k];
			if (s_f[i].pos[k] < m->mn[k])
				m->mn[k] = s_f[i].pos[k];
		}
		bool hit = false;
		topo_set_interest(&coord, 2.0f, s_f[i].pos, NULL);
		const float g = trackworld_elevation(&coord, s_f[i].pos, NULL, NULL, &hit);
		if (hit) {
			s_f[i].reflectZ = g;
			nGround++;
		} else {
			s_f[i].reflectZ = 999.0f;
		}
	}
	free(recs);
	s_n = nrec;
	int nsec = 0;
	for (int r = 0; r < ROWS; r++)
		for (int c = 0; c < COLS; c++)
			nsec += s_map[r][c].count > 0;
	wlog("%d world light flare(s) in %d section(s), %d with road under them (reflected)%s", s_n, nsec, nGround,
		nOut ? ", some outside the section grid" : "");
	return s_n;
}

void worldflares_draw(const FlareView* v) {
	if (!s_n)
		return;
	const s16* vis = NULL;
	const int nvis = trackworld_visible_sections(&vis);
	if (!nvis)
		return;
	for (int r = 0; r < ROWS; r++)
		for (int c = 0; c < COLS; c++)
			s_map[r][c].touched = 0;  // unTouchMapping
	bool begun = false;
	for (int i = 0; i < nvis; i++) {
		int s = vis[i];
		if ((unsigned)(s % 100 - 10) < 10u)
			s -= 10;
		const int row = s / 100, col = s % 100;
		if (s < 0 || row >= ROWS || col >= COLS)
			continue;
		Mapping* m = &s_map[row][col];
		if (!m->count || m->touched)
			continue;
		m->touched = 1;
		if (!flares_box_visible(v, m->mn, m->mx))
			continue;
		if (!begun) {
			flares_world_begin(v);
			begun = true;
		}
		flares_draw_world(v, &s_f[m->first], m->count, 1.0f);
		s_drawn += (u32)m->count;
	}
	if (begun)
		flares_world_end();
}

u32 worldflares_take(void) {
	const u32 n = s_drawn;
	s_drawn = 0;
	return n;
}
