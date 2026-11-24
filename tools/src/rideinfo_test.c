/* NFSUG-3DS host test for `3DS Files/source/rideinfo.c` (TASKS.md #93 / #70).
 *
 * Checks the port's FECarConfig::SetDefaults and RideInfo::RebuildPhysicsInfo against a PC save
 * (opened read-only, nothing written): every car config's performance measure (+0x338) recomputed
 * from its own car type and upgrade spec (+0x2e0), the handles DefaultCustomizableCars gives
 * ("CUSTOMIZABLE_<car>"), and which slots of each config differ from the stock defaults. Also
 * prints the garage's ratings and reputation (ri_ratings / ri_reputation) for each car.
 *
 * build (msys2 gcc, from the repo root):
 *   gcc -O2 -Wall -ffp-contract=off -Itools/src/host -I"3DS Files/source" tools/src/rideinfo_test.c \
 *     "3DS Files/source/rideinfo.c" "3DS Files/source/carparts.c" "3DS Files/source/jdlz.c" -lm \
 *     -o rideinfo_test
 * run:
 *   rideinfo_test "PC Files" SAVE.ugd
 */
#include "carparts.h"
#include "jdlz.h"
#include "rideinfo.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void dbglog_line(const char* tag, const char* line) {
	printf("%s%s\n", tag, line);
}

static u8* load_file(const char* path, long* n) {
	FILE* f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	*n = ftell(f);
	fseek(f, 0, SEEK_SET);
	u8* d = (u8*)malloc(*n);
	if (!d || fread(d, 1, *n, f) != (size_t)*n) {
		fclose(f);
		free(d);
		return NULL;
	}
	fclose(f);
	return d;
}

static u8* load_lzc(const char* path, u32* len) {
	long n;
	u8* d = load_file(path, &n);
	if (!d)
		return NULL;
	u8* out = NULL;
	u32 outLen = 0, used = 0;
	const bool ok = jdlz_decompress(d, (size_t)n, 0, &out, &outLen, &used);
	free(d);
	if (!ok)
		return NULL;
	*len = outLen;
	return out;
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

#define UGD_HEADER 0x2f
#define S_CARDB    0x8
#define S_CAREER   0x62d8

static double s_maxDiff, s_maxRel;
static int s_checked;

// One config: its performance recomputed, and its slots against the stock defaults of its type.
static void check_config(const u8* gb, u32 gbLen, const u8* cfg, const char* what) {
	const u8* cti = cp_car_type_info(gb, gbLen, rd32(cfg + 8));
	if (!cti) {
		printf("%-10s car type 0x%08x not in GLOBALB\n", what, rd32(cfg + 8));
		return;
	}
	const int type = (int)rd32(cti + 0xc50);
	u8 spec[RI_SPEC_SIZE];
	memcpy(spec, cfg + 0x2e0, RI_SPEC_SIZE);
	s8 cls;
	const float perf = ri_rebuild_physics(cti, spec, &cls);
	const float saved = rdf(cfg + 0x338);
	const double d = fabs((double)perf - (double)saved);
	const double rel = saved != 0.0f ? d / fabs((double)saved) : d;
	if (d > s_maxDiff)
		s_maxDiff = d;
	if (rel > s_maxRel)
		s_maxRel = rel;
	s_checked++;
	const bool specSame = memcmp(spec, cfg + 0x2e0, RI_SPEC_SIZE) == 0;
	// The garage's stats bars and reputation (GarageMain.fng) for this config.
	float ra, rt, rh;
	ri_ratings(cti, cfg + 0x2e0, &ra, &rt, &rh);
	char car[32];
	const CarPart* parts[CP_NUM_SLOTS];
	u32 skin, wheel;
	float rep = -1.0f;
	if (cp_resolve_config(gb, gbLen, cfg, 0, car, parts, &skin, &wheel))
		rep = ri_reputation(parts);
	printf("%-10s ratings: accel %.4f  top speed %.4f  handling %.4f  rep %.4f\n", what, (double)ra,
	       (double)rt, (double)rh, (double)rep);
	char levels[64];
	int o = 0;
	for (int k = 0; k < 11; k++)
		o += snprintf(levels + o, sizeof levels - o, "%d", (int)rd32(cfg + 0x2e0 + 4 * k));
	// The stock defaults for comparison.
	static u8 stock[CP_CONFIG_SIZE];
	memset(stock, 0, sizeof stock);
	ri_set_defaults(gb, gbLen, stock, type, 0);
	int diff = 0;
	char slots[400];
	int so = 0;
	slots[0] = 0;
	for (int s = 0; s < CP_NUM_SLOTS; s++)
		if (rd32(stock + 0x100 + 4 * s) != rd32(cfg + 0x100 + 4 * s) ||
		    stock[0x10 + s] != cfg[0x10 + s] || stock[0x88 + s] != cfg[0x88 + s]) {
			diff++;
			if (so < (int)sizeof slots - 24)
				so += snprintf(slots + so, sizeof slots - so, " %x", s);
		}
	printf("%-10s %-10s type %2d levels %s  saved %9.4f  port %9.4f  diff %.6f%s  class %d  "
	       "stock perf %8.3f  slots off stock %d:%s\n",
	       what, (const char*)cti, type, levels, (double)saved, (double)perf, d,
	       specSame ? "" : " (spec 9/10 differ)", cls, (double)rdf(stock + 0x338), diff, slots);
}

int main(int argc, char** argv) {
	if (argc < 3) {
		fprintf(stderr, "usage: rideinfo_test PCDIR SAVE.ugd\n");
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
	u32 fbLen = 0;
	snprintf(p, sizeof p, "%s/FrontEnd/FrontB.lzc", argv[1]);
	u8* fb = load_lzc(p, &fbLen);
	if (!fb || !ri_upgrade_info_init(fb, fbLen))
		fprintf(stderr, "FRONTB's upgrade infos missing\n");
	// The 20 player cars' stock ratings.
	for (int t = 0; t < 0x23; t++) {
		const u8* cti = cp_car_type_info_at(gb, gbLen, t);
		if (!cti || !cti[0x40] || rd32(cti + 0xc54) != 0)
			continue;
		static u8 stock[CP_CONFIG_SIZE];
		memset(stock, 0, sizeof stock);
		ri_set_defaults(gb, gbLen, stock, t, 0);
		float ra, rt, rh;
		ri_ratings(cti, stock + 0x2e0, &ra, &rt, &rh);
		char car[32];
		const CarPart* parts[CP_NUM_SLOTS];
		u32 skin, wheel;
		const float rep = cp_resolve_config(gb, gbLen, stock, 0, car, parts, &skin, &wheel) ? ri_reputation(parts) : -1.0f;
		printf("stock %-8s accel %.4f  top speed %.4f  handling %.4f  rep %.4f\n", (const char*)cti, (double)ra,
		       (double)rt, (double)rh, (double)rep);
	}
	long n;
	u8* save = load_file(argv[2], &n);
	if (!save || n < UGD_HEADER + S_CAREER + CP_CONFIG_SIZE) {
		fprintf(stderr, "save missing or short\n");
		return 1;
	}
	const u8* st = save + UGD_HEADER;
	const u8* db = st + S_CARDB;
	const int count = (int)rd32(db + 0x61d8);
	printf("save: %d customizable cars, current handles 0x%08x 0x%08x\n", count, rd32(db + 0),
	       rd32(db + 4));
	int handlesOk = 0;
	for (int i = 0; i < count && i < 20; i++) {
		const u8* cfg = db + 0x2038 + i * CP_CONFIG_SIZE;
		char what[16];
		snprintf(what, sizeof what, "car %d", i);
		check_config(gb, gbLen, cfg, what);
		const u8* cti = cp_car_type_info(gb, gbLen, rd32(cfg + 8));
		if (cti) {
			snprintf(p, sizeof p, "CUSTOMIZABLE_%s", (const char*)cti);
			handlesOk += cp_hash(p) == rd32(cfg + 0x344);
		}
	}
	printf("handles equal to CUSTOMIZABLE_<car>: %d of %d\n", handlesOk, count);
	check_config(gb, gbLen, st + S_CAREER, "career");
	printf("career handle %s CAREER_CAR\n",
	       cp_hash("CAREER_CAR") == rd32(st + S_CAREER + 0x344) ? "is" : "is NOT");
	// The port's own DefaultCustomizableCars order: which types it gives, against the save's.
	printf("port's customizable types:");
	int m = 0;
	for (int t = 0; t < 0x23; t++) {
		const u8* cti = cp_car_type_info_at(gb, gbLen, t);
		if (cti && cti[0x40] && rd32(cti + 0xc54) == 0 && m < 20) {
			printf(" %d", t);
			const u8* cfg = db + 0x2038 + m * CP_CONFIG_SIZE;
			if (m < count && rd32(cfg + 8) != cp_hash((const char*)cti))
				printf("(save: other)");
			m++;
		}
	}
	printf("  (%d)\n", m);
	printf("checked %d configs: max |perf diff| %.6f, max relative %.3g\n", s_checked, s_maxDiff,
	       s_maxRel);
	free(save);
	return 0;
}
