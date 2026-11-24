/* NFSUG-3DS host test for `3DS Files/source/trackpath.c` + `quickspline.c` (TASKS.md #57): loads a
 * race's TrackPathManager from its TRACKB, places TrackPathCoordinates at the grid markers and
 * along a line, lays out CalculateRacerPositions' track-path fallback, and asks FindZone.
 *
 * build (msys2 gcc, from the repo root):
 *   gcc -O2 -Wall -Wextra -Itools/src/host -I"3DS Files/source" tools/src/trackpath_test.c \
 *     "3DS Files/source/trackpath.c" "3DS Files/source/quickspline.c" "3DS Files/source/jdlz.c" \
 *     -lm -o trackpath_test
 * run:
 *   trackpath_test "PC Files/Tracks/TRACKB1001.lzc" [reverse]
 */
#include "jdlz.h"
#include "trackpath.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char* const kZoneNames[TPZ_NUM] = { "NO_WRONG_WAY", "WRONG_WAY", "RESET", "RESET_TO_POINT",
	"TRAFFIC_DENSITY", "TUNNEL", "DRIFT_GATE", "DRIFT_HOT_SPOT", "TUTORIAL", "SHORTCUT", "STREAMER_PREDICTION" };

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

// TrackPositionMarkers (chunk 0x34146, 0x30 each from (chunk + 0x17) & ~0xf): +8 hash, +0xc
// slot, +0x10 position, +0x20 u16 angle -- as trackworld.c reads them.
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

// bATan's convention: atan2(y, x) in 65536ths of a turn.
static unsigned bangle(const float dir[2]) {
	double a = atan2((double)dir[1], (double)dir[0]) * 32768.0 / M_PI;
	return (unsigned)((long)floor(a + 0.5) & 0xffff);
}

static void show(const char* tag, const float p[2], const TrackPathCoord* c) {
	printf("  %-10s (%8.1f %8.1f) -> dist %8.2f  pct %.4f  dir (%6.3f %6.3f) = %5u  point %4d path %d param %7.3f\n", tag,
		p[0], p[1], c->dist, c->percent, c->dir[0], c->dir[1], bangle(c->dir),
		c->closest ? (int)(c->closest - tp_manager()->points) : -1, c->closest ? c->closest->path : -1, c->param);
}

int main(int argc, char** argv) {
	if (argc < 2) {
		fprintf(stderr, "usage: trackpath_test TRACKB.lzc [reverse]\n");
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
	const TrackPathManager* m = tp_manager();
	printf("track length %.2f, %d paths, %d points, %d zones, reverse %d\n", m->length, m->numPaths, m->numPoints,
		m->numZones, m->reverse);
	for (int i = 0; i < m->numPaths; i++) {
		const TrackPath* p = &m->paths[i];
		const QuickSpline* s = &m->splines[i];
		printf("  path %d: unk0 %d closed %d points %d..%d (%d) start %.2f len %.2f scale %.5f ends (%.0f %.0f)-(%.0f %.0f)"
			   " spline %.2f m -> %.2f track m\n",
			i, p->unk0, p->closed, p->first, p->end, p->count, p->startDist, p->length, p->distScale, p->startPos[0],
			p->startPos[1], p->endPos[0], p->endPos[1], s->length, s->length * p->distScale);
	}
	for (int i = 0; i < m->numPoints; i++) {
		if (i >= 3 && i < m->numPoints - 3)
			continue;
		const TrackPathPoint* q = &m->points[i];
		printf("  point %d: (%.1f %.1f) path %d unk9 %d nbr %d %d %d dist %.2f\n", i, q->pos[0], q->pos[1], q->path,
			q->unk9, q->nbr[0], q->nbr[1], q->nbr[2], q->dist);
	}
	for (int t = 0; t < TPZ_NUM; t++)
		if (m->zoneStart[t + 1] > m->zoneStart[t])
			printf("  zones %-19s %3d (from %d)\n", kZoneNames[t], m->zoneStart[t + 1] - m->zoneStart[t], m->zoneStart[t]);

	// The grid markers, each a fresh coordinate (ResetPosition), then one carried along a line.
	s_nmarks = 0;
	find_marks(d, 0, dl, bstring_hash(reverse ? "BackwardStartingPosition" : "ForwardStartingPosition"));
	printf("grid markers (%s):\n", reverse ? "backward" : "forward");
	TrackPathCoord c;
	for (int i = 0; i < s_nmarks; i++) {
		char tag[32];
		snprintf(tag, sizeof(tag), "slot %d", s_marks[i].slot);
		tp_coord_init(&c);
		tp_coord_reset(&c, s_marks[i].pos);
		show(tag, s_marks[i].pos, &c);
		printf("             marker bAngle %5u (%+d)\n", s_marks[i].angle,
			(int)(int16_t)(uint16_t)(bangle(c.dir) - s_marks[i].angle));
	}
	if (s_nmarks) {
		const Mark* g = &s_marks[0];
		for (int i = 1; i < s_nmarks; i++)
			if (s_marks[i].slot == 0)
				g = &s_marks[i];
		const float a = (float)g->angle * (float)(M_PI / 32768.0);
		const float h[2] = { cosf(a), sinf(a) };
		printf("along slot %d's heading, 25 m steps:\n", g->slot);
		tp_coord_init(&c);
		for (int k = 0; k <= 12; k++) {
			const float p[2] = { g->pos[0] + h[0] * 25.0f * (float)k, g->pos[1] + h[1] * 25.0f * (float)k };
			char tag[32];
			snprintf(tag, sizeof(tag), "+%d m", 25 * k);
			tp_coord_update(&c, p);
			show(tag, p, &c);
		}
	}

	// Path 0 by arc length (UpdatePosition(f, f)): the distance should come back.
	printf("path 0 by spline distance:\n");
	tp_coord_init(&c);
	for (int k = 0; k <= 10; k++) {
		const float s = m->splines[0].length * (float)k / 10.0f;
		char tag[32];
		snprintf(tag, sizeof(tag), "s %.0f", s);
		tp_coord_update_dist(&c, s, 0.0f);
		show(tag, c.pos, &c);
	}

	float pos[4][3], dir[4][2];
	tp_racer_positions_fallback(4, pos, dir);
	printf("CalculateRacerPositions track-path fallback:\n");
	for (int i = 0; i < 4; i++)
		printf("  slot %d: (%8.2f %8.2f %4.1f) dir (%6.3f %6.3f) bAngle %5u\n", i, pos[i][0], pos[i][1], pos[i][2],
			dir[i][0], dir[i][1], bangle(dir[i]));

	// FindZone: the first zone of each type at its own outline's centroid, and at grid slot 0.
	printf("FindZone:\n");
	for (int t = 0; t < TPZ_NUM; t++) {
		if (m->zoneStart[t + 1] <= m->zoneStart[t])
			continue;
		const TrackPathZone* z = &m->zones[m->zoneStart[t]];
		float p[2] = { 0, 0 };
		for (int k = 0; k < z->nverts; k++) {
			p[0] += z->verts[k][0] / (float)z->nverts;
			p[1] += z->verts[k][1] / (float)z->nverts;
		}
		const TrackPathZone* hit = tp_find_zone(p, 1 << t, NULL);
		const TrackPathZone* any = tp_find_zone(p, 0x7ff, NULL);
		printf("  zone %3d %-19s %d verts dir %2d dist (%.1f %.1f %.1f) at (%.1f %.1f): own type -> %d, any -> %d (%s)\n",
			(int)(z - m->zones), kZoneNames[t], z->nverts, z->direction, z->dist[0], z->dist[1], z->dist[2], p[0], p[1],
			hit ? (int)(hit - m->zones) : -1, any ? (int)(any - m->zones) : -1, any ? kZoneNames[any->type] : "-");
		if (t == TPZ_RESET_TO_POINT)
			printf("       reset to (%.1f %.1f) heading (%.3f %.3f) below z %.1f\n", z->resetPos[0], z->resetPos[1],
				z->resetDir[0], z->resetDir[1], z->resetBelowZ);
		float out[2];
		const float dx[2] = { 1.0f, 0.0f };
		if (tp_zone_get_intercept(z, out, p, dx))
			printf("       GetIntercept from there along +x: (%.1f %.1f)\n", out[0], out[1]);
	}
	if (s_nmarks) {
		tp_coord_init(&c);
		tp_coord_reset(&c, s_marks[0].pos);
		const TrackPathZone* z = tp_find_wrong_way_or_reset_zone(&c, m->reverse);
		const TrackPathZone* any = tp_find_zone(s_marks[0].pos, 0x7ff, NULL);
		printf("  grid slot %d: FindWrongWayOrResetZone -> %d, FindZone(all) -> %d (%s)\n", s_marks[0].slot,
			z ? (int)(z - m->zones) : -1, any ? (int)(any - m->zones) : -1, any ? kZoneNames[any->type] : "-");
	}
	tp_free();
	free(d);
	free(raw);
	return 0;
}
