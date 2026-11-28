/* NFSUG-3DS host test for `3DS Files/source/race.c` (TASKS.md #63): loads a race's track path and
 * markers from its TRACKB, builds the Race (boundaries from the start / split / finish markers),
 * runs the countdown, then drives cars along the path at fixed speeds (PORT: no physics here) and
 * prints each boundary crossing, lap, position change and finish.
 *
 * build (msys2 gcc, from the repo root):
 *   gcc -O2 -Wall -Wextra -Itools/src/host -I"3DS Files/source" tools/src/race_test.c \
 *     "3DS Files/source/race.c" "3DS Files/source/trackpath.c" "3DS Files/source/quickspline.c" \
 *     "3DS Files/source/jdlz.c" "3DS Files/source/brandom.c" "3DS Files/source/trackroute.c" "3DS Files/source/trafficinter.c" -lm -o race_test
 * run:
 *   race_test "PC Files/Tracks/TRACKB1001.lzc" laps pointToPoint [reverse]
 */
#include "jdlz.h"
#include "race.h"
#include "trackpath.h"
#include "trackroute.h"
#include "trackworld.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rd32(const uint8_t* p) {
	uint32_t v;
	memcpy(&v, p, 4);
	return v;
}

static uint32_t bstring_hash(const char* s) {  // bStringHash
	uint32_t h = 0xFFFFFFFFu;
	while (*s)
		h = h * 33 + (uint8_t)*s++;
	return h;
}

// The TRACKB's 0x34146 markers, as trackworld.c reads them (its trackworld_marker* stand-ins).
typedef struct {
	uint32_t hash;
	int param;
	float pos[3];
	uint16_t angle;
} Mark;
static Mark s_m[64];
static int s_n;

static void find_marks(const uint8_t* d, uint32_t a, uint32_t b) {
	while (a + 8 <= b) {
		const uint32_t id = rd32(d + a), sz = rd32(d + a + 4);
		if (a + 8 + sz > b)
			return;
		if (id == 0x34146) {
			const uint32_t q = (a + 0x17) & ~0xFu, end = a + 8 + sz;
			for (uint32_t r = q; r + 0x30 <= end && s_n < 64; r += 0x30) {
				Mark* m = &s_m[s_n++];
				m->hash = rd32(d + r + 8);
				m->param = (int)rd32(d + r + 0xc);
				memcpy(m->pos, d + r + 0x10, 12);
				memcpy(&m->angle, d + r + 0x20, 2);
			}
		} else if (id & 0x80000000u) {
			find_marks(d, a + 8, a + 8 + sz);
		}
		a += 8 + sz;
	}
}

int trackworld_marker_count(const char* name) {
	const uint32_t h = bstring_hash(name);
	int n = 0;
	for (int i = 0; i < s_n; i++)
		n += s_m[i].hash == h;
	return n;
}

bool trackworld_marker(const char* name, int index, float pos[3], int* param, u16* angle) {
	const uint32_t h = bstring_hash(name);
	for (int i = 0; i < s_n; i++) {
		if (s_m[i].hash != h || index-- != 0)
			continue;
		if (pos)
			memcpy(pos, s_m[i].pos, 12);
		if (param)
			*param = s_m[i].param;
		if (angle)
			*angle = s_m[i].angle;
		return true;
	}
	return false;
}

static double secs(int t) {
	return t * 0.00025;
}

int main(int argc, char** argv) {
	if (argc < 4) {
		fprintf(stderr, "usage: race_test TRACKB.lzc laps pointToPoint [reverse]\n");
		return 2;
	}
	const int laps = atoi(argv[2]), p2p = atoi(argv[3]), reverse = argc >= 5 ? atoi(argv[4]) : 0;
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
	if (!jdlz_decompress(raw, (size_t)len, 0, &d, &dl, &used) || !tp_load(d, dl)) {
		fprintf(stderr, "no track paths\n");
		return 1;
	}
	tp_set_reverse_track_direction(reverse);
	find_marks(d, 0, dl);
	// The routes, for Race::Init's TimeAroundTrackTable (InitTrackRoutes after the path's direction).
	const bool routes = tr_load(d, dl) && tr_init_track_routes();
	printf("track routes: %s\n", routes ? "loaded" : "none");
	const float L = tp_manager()->length;
	printf("track length %.2f m, %d markers\n", L, s_n);

	RaceParams p;
	memset(&p, 0, sizeof(p));
	p.direction = reverse;
	p.goal = 1;
	p.laps = laps;
	p.pointToPoint = p2p;
	p.numPlayers = 1;
	RaceClock clk;
	race_clock_reset(&clk);
	static Race r;
	race_init(&r, &p, &clk);
	printf("laps %d, %d boundaries:", r.laps, r.numBoundaries);
	for (int i = 0; i < r.numBoundaries; i++)
		printf(" %.3f%s%s", r.boundary[i], i == r.startBoundary ? "(start)" : "", i == r.finishBoundary ? "(finish)" : "");
	printf("\n  start line (%.1f %.1f) finish line (%.1f %.1f)\n", r.startLine[0], r.startLine[1], r.finishLine[0],
		r.finishLine[1]);

	// Cars on the grid (slot i), each driving at its own speed along the path.
	const char* gridName = reverse ? "BackwardStartingPosition" : "ForwardStartingPosition";
	enum { N = 4 };
	RaceCarInput in[N];
	float dist[N];
	const float speed[N] = { 52.0f, 50.0f, 49.0f, 47.0f };
	memset(in, 0, sizeof(in));
	for (int i = 0; i < N; i++) {
		float pos[3] = { 0 };
		for (int k = 0; k < trackworld_marker_count(gridName); k++) {
			int slot;
			float mp[3];
			trackworld_marker(gridName, k, mp, &slot, NULL);
			if (slot == i)
				memcpy(pos, mp, 12);
		}
		TrackPathCoord c;
		tp_coord_init_at(&c, pos);
		dist[i] = c.dist;
		in[i].trackPercent = c.percent;
		in[i].trackDist = c.dist;
		in[i].active = true;
		in[i].isPlayer = i == 0;
		in[i].gear = 1;
		in[i].wheelsOnGround = 4;
		printf("  car %d grid (%.1f %.1f) -> dist %.2f pct %.4f\n", i, pos[0], pos[1], c.dist, c.percent);
	}
	race_start(&r, in, N, RACE_STAGE_COUNTDOWN);
	printf("TimeAroundTrackTable (class 0): lap %.2f s; slices 0 / 64 / 128 / 192: %.5f %.5f %.5f %.5f laps/s\n",
	       r.timeTable.lapTime, r.timeTable.slice[0][0], r.timeTable.slice[64][0], r.timeTable.slice[128][0],
	       r.timeTable.slice[192][0]);

	const float dt = 1.0f / 60.0f;
	int lastCount = -1, lastRank[N] = { 0 };
	int lastLap[N], lastB[N];
	for (int i = 0; i < N; i++)
		lastLap[i] = lastB[i] = -99;
	for (int frame = 0; frame < 60 * 60 * 20; frame++) {
		race_clock_prepare(&clk, dt);
		if (r.released) {
			for (int i = 0; i < N; i++) {
				if (r.aiDriving[i] || race_car(&r, i)->finishReason)
					continue;  // finished cars stop counting; hold them
				in[i].speed = speed[i];
				in[i].odometer += speed[i] * dt;
				dist[i] += speed[i] * dt;
				float dd = fmodf(dist[i], L);
				if (dd < 0)
					dd += L;
				in[i].trackDist = dd;
				in[i].trackPercent = dd / L;
			}
		}
		race_update(&r);
		race_clock_advance(&clk);
		const int cn = race_countdown_number(&r);
		if (cn != lastCount) {
			printf("t %7.3f  countdown %d  stage %d  until GO %.3f\n", secs(clk.timer), cn, r.stage, race_seconds_until_go(&r));
			lastCount = cn;
		}
		for (int i = 0; i < N; i++) {
			const RacingCar* rc = race_car(&r, i);
			if (rc->boundary != lastB[i] || rc->lap != lastLap[i]) {
				printf("t %7.3f  car %d boundary %d lap %d done %d progress %.3f", secs(clk.timer), i, rc->boundary, rc->lap,
					rc->lapsDone, rc->progress);
				if (rc->lapCompleted)
					printf("  LAP %.2f s", secs(rc->splitTime[r.finishBoundary]));
				printf("\n");
				lastB[i] = rc->boundary;
				lastLap[i] = rc->lap;
			}
			if (rc->rank != lastRank[i] && r.stage == RACE_STAGE_RACING) {
				printf("t %7.3f  car %d now P%d\n", secs(clk.timer), i, rc->rank);
				lastRank[i] = rc->rank;
			}
		}
		if (race_post_race_due(&r)) {
			printf("t %7.3f  post-race due (frame %d)\n", secs(clk.timer), clk.frames);
			race_finish(&r);
			break;
		}
	}
	printf("results (race time %.2f, best human lap %.2f):\n", secs(r.raceTime), secs(r.bestLap));
	for (int k = 0; k < r.numCars; k++) {
		const RacingCar* rc = r.order[k];
		printf("  P%d car %d finishRank %d reason %d time %.2f%s best lap %.2f avg %.1f m/s laps:", rc->rank, rc->car,
			rc->finishRank, rc->finishReason, secs(rc->raceTime), rc->extrapolated ? " (extrapolated)" : "",
			secs(rc->bestSplit[r.finishBoundary]), rc->avgSpeed);
		for (int l = 1; l <= r.laps && l < RACE_MAX_LAPS; l++)
			printf(" %.2f", secs(rc->lapTime[l]));
		printf("\n");
	}
	return 0;
}
