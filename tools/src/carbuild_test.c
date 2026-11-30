/* NFSUG-3DS host test for `3DS Files/source/carbuild.c` (TASKS.md #93 step B).
 *
 * Builds a front-end preset's car the way the 3DS does at run time and writes the five files
 * tools/car_pack.py writes for it, so tools/carbuild_check.py can compare the two byte for byte.
 *
 * build (msys2 gcc, from the repo root; -ffp-contract=off keeps a*b+c two roundings, as Python):
 *   gcc -O2 -ffp-contract=off -Itools/src/host -I"3DS Files/source" tools/src/carbuild_test.c \
 *     "3DS Files/source/carbuild.c" "3DS Files/source/carparts.c" "3DS Files/source/texpack.c" \
 *     "3DS Files/source/jdlz.c" "3DS Files/source/cardamage.c" -lm -o carbuild_test
 * run:
 *   carbuild_test "PC Files" OUTDIR [PRESET [MAXTEX [CONFIG]]]
 * CONFIG: a file holding one 0x348-byte FECarConfig (carbuild_check.py --save writes it); the car
 * is then that config's (cp_resolve_config) and PRESET only names the files.
 * CARBUILD_LODS=4 in the environment builds the race's four LODs (carbuild_set_lods) and also
 * writes <PRESET>_B/_C/_D.NFSC and <PRESET>_WHEEL_B/_C.NFSC.
 */
#include "carbuild.h"
#include "carparts.h"
#include "jdlz.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void dbglog_line(const char* tag, const char* line) {
	printf("%s%s\n", tag, line);
}

static void log_line(const char* line) {
	printf("%s\n", line);
}

static u8* load_lzc(const char* path, u32* len) {
	FILE* f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	const long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	u8* d = (u8*)malloc(n);
	if (!d || fread(d, 1, n, f) != (size_t)n) {
		fclose(f);
		free(d);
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

static void write_blob(const char* dir, const char* name, const CarBlob* b) {
	if (!b->len)
		return;
	char p[512];
	snprintf(p, sizeof p, "%s/%s", dir, name);
	FILE* f = fopen(p, "wb");
	if (f) {
		fwrite(b->data, 1, b->len, f);
		fclose(f);
	}
}

int main(int argc, char** argv) {
	if (argc < 3) {
		fprintf(stderr, "usage: carbuild_test PCDIR OUTDIR [PRESET [MAXTEX]]\n");
		return 2;
	}
	const char* pc = argv[1];
	const char* preset = argc > 3 ? argv[3] : "FE_SKYLINE";
	const int maxTex = argc > 4 ? atoi(argv[4]) : 128;
	char p[512];
	u32 fbLen = 0, gbLen = 0;
	snprintf(p, sizeof p, "%s/FrontEnd/FrontB.lzc", pc);
	u8* fb = load_lzc(p, &fbLen);
	snprintf(p, sizeof p, "%s/Global/GlobalB.lzc", pc);
	u8* gb = load_lzc(p, &gbLen);
	if (!fb || !gb || !cp_init(gb, gbLen)) {
		fprintf(stderr, "FrontB/GlobalB missing\n");
		return 1;
	}
	char car[32];
	const CarPart* ride[CP_NUM_SLOTS];
	// The front end's composite names (GameMainMenuScreen's RideInfo): DUMMY_SKIN1, DUMMY_WHEEL1.
	u32 skin = cp_hash("DUMMY_SKIN1"), wheel = cp_hash("DUMMY_WHEEL1");
	if (argc > 5) {
		u8 cfg[CP_CONFIG_SIZE];
		FILE* f = fopen(argv[5], "rb");
		const bool got = f && fread(cfg, 1, sizeof cfg, f) == sizeof cfg;
		if (f)
			fclose(f);
		if (!got || !cp_resolve_config(gb, gbLen, cfg, 0, car, ride, &skin, &wheel)) {
			fprintf(stderr, "config %s: unreadable or an unknown car type\n", argv[5]);
			return 1;
		}
	} else if (!cp_resolve_preset(fb, fbLen, preset, car, ride)) {
		fprintf(stderr, "no preset %s\n", preset);
		return 1;
	}
	int n;
	u32 sig;
	cp_signature(ride, &n, &sig);
	printf("%s: car %s, %d parts, signature 0x%08lx\n", preset, car, n, (unsigned long)sig);
	carbuild_set_log(log_line);
	if (getenv("CARBUILD_LODS"))
		carbuild_set_lods(atoi(getenv("CARBUILD_LODS")));
	CarBuild b;
	if (!carbuild_build(pc, car, ride, skin, wheel, gb, gbLen, maxTex, &b)) {
		fprintf(stderr, "carbuild failed\n");
		return 1;
	}
	char nm[96];
	snprintf(nm, sizeof nm, "%s.NFSC", preset); write_blob(argv[2], nm, &b.body);
	snprintf(nm, sizeof nm, "%s_WHEEL.NFSC", preset); write_blob(argv[2], nm, &b.wheel);
	snprintf(nm, sizeof nm, "%s_SHADOW.NFSC", preset); write_blob(argv[2], nm, &b.shadow);
	snprintf(nm, sizeof nm, "%s_NEON.NFSC", preset); write_blob(argv[2], nm, &b.neon);
	snprintf(nm, sizeof nm, "%s.FLR", preset); write_blob(argv[2], nm, &b.flares);
	snprintf(nm, sizeof nm, "%s.WHL", preset); write_blob(argv[2], nm, &b.wheels);
	for (int i = 0; i < 3; i++) {
		if (b.lodBody[i].len) {
			snprintf(nm, sizeof nm, "%s_%c.NFSC", preset, 'B' + i);
			write_blob(argv[2], nm, &b.lodBody[i]);
		}
		if (b.lodWheel[i].len) {
			snprintf(nm, sizeof nm, "%s_WHEEL_%c.NFSC", preset, 'B' + i);
			write_blob(argv[2], nm, &b.lodWheel[i]);
		}
	}
	carbuild_free(&b);
	free(fb);
	free(gb);
	return 0;
}
