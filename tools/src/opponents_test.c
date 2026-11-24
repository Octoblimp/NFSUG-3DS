/* NFSUG-3DS host test for `3DS Files/source/opponents.c` (TASKS.md #62).
 *
 * Builds a stock player car of car type `type` (ri_set_defaults, as a new profile's cars are),
 * then runs the port's AddAIOpponentCars for `count` opponents at AI strength `skill` and prints
 * each opponent's name, skill, car, paint, performance before / after MatchCarPerformance and
 * upgrade levels. `skip` steps bRandom's default seed first, to see other draws.
 *
 * build (msys2 gcc, from the repo root):
 *   gcc -O2 -Wall -Wextra -ffp-contract=off -Itools/src/host -I"3DS Files/source" \
 *     tools/src/opponents_test.c "3DS Files/source/opponents.c" "3DS Files/source/rideinfo.c" \
 *     "3DS Files/source/carparts.c" "3DS Files/source/jdlz.c" "3DS Files/source/brandom.c" -lm \
 *     -o opponents_test
 * run:
 *   opponents_test "PC Files" type count skill [skip [traffic]]
 */
#include "brandom.h"
#include "carparts.h"
#include "jdlz.h"
#include "opponents.h"
#include "rideinfo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void dbglog_line(const char* tag, const char* line) {
	printf("%s%s\n", tag, line);
}

static u8* load_lzc(const char* path, u32* len) {
	FILE* f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	const long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	u8* d = (u8*)malloc((size_t)n);
	if (!d || fread(d, 1, (size_t)n, f) != (size_t)n) {
		fclose(f);
		return NULL;
	}
	fclose(f);
	u8* out = NULL;
	u32 outLen = 0, used = 0;
	const bool ok = jdlz_decompress(d, (size_t)n, 0, &out, &outLen, &used);
	free(d);
	if (!ok)
		return NULL;
	*len = outLen;
	return out;
}

static void print_spec(const u8* spec) {
	s32 v[RI_SPEC_SIZE / 4];
	memcpy(v, spec, sizeof v);
	printf("levels");
	for (int i = 0; i < 11; i++)
		printf(" %d", (int)v[i]);
}

int main(int argc, char** argv) {
	if (argc < 5) {
		fprintf(stderr, "usage: opponents_test PCDIR type count skill [skip]\n");
		return 2;
	}
	char p[512];
	u32 gbLen = 0;
	snprintf(p, sizeof p, "%s/Global/GlobalB.lzc", argv[1]);
	u8* gb = load_lzc(p, &gbLen);
	if (!gb || !cp_init(gb, gbLen)) {
		fprintf(stderr, "GLOBALB or its car parts missing\n");
		return 1;
	}
	ri_check_physics_extrema(gb, gbLen);
	const int type = atoi(argv[2]), count = atoi(argv[3]), skill = atoi(argv[4]);
	const int skip = argc > 5 ? atoi(argv[5]) : 0;
	static u8 cfg[CP_CONFIG_SIZE];
	if (!ri_set_defaults(gb, gbLen, cfg, type, 0)) {
		fprintf(stderr, "no car type %d\n", type);
		return 1;
	}
	char car[32];
	const CarPart* parts[CP_NUM_SLOTS];
	u32 skin, wheel;
	if (!cp_resolve_config(gb, gbLen, cfg, 0, car, parts, &skin, &wheel)) {
		fprintf(stderr, "config does not resolve\n");
		return 1;
	}
	const u8* cti = cp_car_type_info_at(gb, gbLen, type);
	u8 spec[RI_SPEC_SIZE];
	memcpy(spec, cfg + 0x2e0, RI_SPEC_SIZE);
	s8 cls;
	const float perf = ri_rebuild_physics(cti, spec, &cls);
	printf("player: type %d %s perf %.3f class %d paint %s\n", type, car, perf, cls,
	       parts[0x1e] ? cp_name(parts[0x1e]) : "-");
	b_seed_random_number();
	for (int i = 0; i < skip; i++)
		b_random(1);
	QrOpponent o[OPP_MAX];
	const int n = qr_add_ai_opponents(gb, gbLen, count, skill, cti, cfg + 0x2e0, parts, o);
	printf("%d opponents\n", n);
	for (int i = 0; i < n; i++) {
		u8 stock[RI_SPEC_SIZE];
		memset(stock, 0, sizeof stock);
		s8 c0;
		const float p0 = ri_rebuild_physics(o[i].cti, stock, &c0);
		printf("  #%d %-8s skill %d start %d  type %2d %-12s paint %-28s skin %08x  perf %.3f -> %.3f class %d  ",
		       o[i].number, o[i].name, o[i].skill, o[i].start, o[i].carType, o[i].car,
		       o[i].parts[0x1e] ? cp_name(o[i].parts[0x1e]) : "-", (unsigned)o[i].skinHash, p0, o[i].perf,
		       o[i].carClass);
		print_spec(o[i].spec);
		printf("\n");
		// SyncPartsToPhysicsForAI's visual parts: body kit, rims, vinyl layers, brakes, plates.
		static const int k_show[] = {0x06, 0x11, 0x1f, 0x20, 0x21, 0x22, 0x10, 0x12, 0x2a, 0x27};
		printf("     ");
		for (size_t s = 0; s < sizeof k_show / sizeof k_show[0]; s++) {
			const CarPart* q = o[i].parts[k_show[s]];
			printf(" %02x=%s", k_show[s], q ? cp_name(q) : "-");
		}
		printf("\n");
	}
	// AddTrafficCars with a TrackInfo whose +0xc0 counts are all `traffic` (argv[6]), after the
	// opponents' draws: the traffic car types (usage 2) with their weights, then the picks.
	const int ntraffic = argc > 6 ? atoi(argv[6]) : 0;
	if (ntraffic > 0) {
		for (int t = 0; t < 0x23; t++) {
			const u8* c = cp_car_type_info_at(gb, gbLen, t);
			u32 usage;
			float w;
			if (!c)
				continue;
			memcpy(&usage, c + 0xc54, 4);
			memcpy(&w, c + 0xc60, 4);
			if (usage == 2)
				printf("  traffic type %2d %-12.31s +0x40 %d skins %d weight %.3f\n", t, (const char*)c, c[0x40],
				       (s8)c[0xd9], w);
		}
		static u8 ti[0xfc];
		memset(ti + 0xc0, ntraffic, 8);
		int taken[1 + OPP_MAX];
		int nTaken = 0;
		taken[nTaken++] = type;
		for (int i = 0; i < n; i++)
			taken[nTaken++] = o[i].carType;
		QrTraffic tr[TRAFFIC_MAX];
		const int nt = qr_add_traffic_cars(gb, gbLen, ti, 0, 1, taken, nTaken, tr);
		for (int i = 0; i < nt; i++)
			printf("  traffic #%d type %2d %-12s skin %d paint %s\n", tr[i].number, tr[i].carType, tr[i].car, tr[i].skin,
			       tr[i].parts[0x1e] ? cp_name(tr[i].parts[0x1e]) : "-");
	}
	return 0;
}
