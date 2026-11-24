/* NFSUG-3DS host test for `3DS Files/source/collision.c`.
 *
 * Loads the collision volumes of a car's GEOMETRY.BIN and of a TRACKB (JDLZ), prints each one
 * (name, hash and whether it is bStringHash(name), vertex / index counts, its own bounding box),
 * then builds the car's collision body as the CarCollisionBody ctor would (the hull named by
 * RideInfo::GetCollisionVolumeNameHash for the stock car, moved to the stock CG from GLOBALB's
 * CarTypeInfo) and prints the car-space bounding box Car::GetCarSpaceBoundingBox returns. A
 * second and a traffic body check the clone / shared paths give the same box.
 *
 * build (msys2 gcc, from the repo root):
 *   gcc -O2 -Wall -Wextra -ffp-contract=off -Itools/src/host -I"3DS Files/source" \
 *     tools/src/collision_test.c "3DS Files/source/collision.c" "3DS Files/source/carparts.c" \
 *     "3DS Files/source/jdlz.c" -lm -o collision_test
 * run:
 *   collision_test "PC Files" [CAR] [TRACKB number]       (defaults GOLF, 1003)
 */
#include "carparts.h"
#include "collision.h"
#include "jdlz.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void dbglog_line(const char* tag, const char* line) {
	printf("%s%s\n", tag, line);
}

static u8* load_file(const char* path, u32* n) {
	FILE* f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	long len = ftell(f);
	fseek(f, 0, SEEK_SET);
	u8* d = (u8*)malloc(len > 0 ? (size_t)len : 1);
	if (!d || fread(d, 1, (size_t)len, f) != (size_t)len) {
		fclose(f);
		free(d);
		return NULL;
	}
	fclose(f);
	*n = (u32)len;
	return d;
}

static u8* load_lzc(const char* path, u32* len) {
	u32 n;
	u8* d = load_file(path, &n);
	if (!d)
		return NULL;
	u8* out = NULL;
	u32 outLen = 0, used = 0;
	const bool ok = jdlz_decompress(d, n, 0, &out, &outLen, &used);
	free(d);
	if (!ok)
		return NULL;
	*len = outLen;
	return out;
}

static void print_volumes(int from, int to) {
	printf("  %-3s %-28s %-10s %-4s %5s %5s  %-32s %s\n", "#", "name", "hash", "ok", "verts",
	       "idx", "min", "max");
	for (int i = from; i < to; i++) {
		const CollPolytope* p = coll_get(i);
		float mn[3], mx[3];
		coll_bounding_box(p, mn, mx);
		// Each vertex's neighbour counts add up to the index list.
		int adj = 0;
		for (int v = 0; v < p->numVerts; v++) {
			s16 n;
			memcpy(&n, p->verts + v * COLL_VERTEX_SIZE + 8, 2);
			adj += n;
		}
		printf("  %-3d %-28s 0x%08x %-4s %5d %5d%s  (%7.3f %7.3f %7.3f) (%7.3f %7.3f %7.3f)\n",
		       i - from, p->name, (unsigned)p->nameHash, cp_hash(p->name) == p->nameHash ? "yes" : "NO",
		       p->numVerts, p->numIndices, adj == p->numIndices ? " " : "!", mn[0], mn[1], mn[2],
		       mx[0], mx[1], mx[2]);
	}
}

static void print_body(const char* what, const CollCarBody* b) {
	printf("  %s: prim %s%s (%s)\n", what, b->prim->type == COLL_PRIM_BOX ? "GJKBoxPoly" : b->prim->name,
	       b->ownsPrim ? " [owned]" : "", b->prim == coll_get(0) ? "shared" : "");
	printf("    bbMin (+0xe4) = (%.6f, %.6f, %.6f)\n", b->bbMin[0], b->bbMin[1], b->bbMin[2]);
	printf("    bbMax (+0xf4) = (%.6f, %.6f, %.6f)\n", b->bbMax[0], b->bbMax[1], b->bbMax[2]);
	printf("    below %.6f  above %.6f  radiusXY %.6f  radius %.6f\n", b->below, b->above,
	       b->radiusXY, b->radius);
	printf("    centre (+0x114) = (%.6f, %.6f, %.6f)\n", b->centre[0], b->centre[1], b->centre[2]);
}

int main(int argc, char** argv) {
	if (argc < 2) {
		fprintf(stderr, "usage: %s <PC Files> [CAR] [TRACKB number]\n", argv[0]);
		return 1;
	}
	const char* root = argv[1];
	const char* car = argc > 2 ? argv[2] : "GOLF";
	const char* track = argc > 3 ? argv[3] : "1003";
	char path[512];

	snprintf(path, sizeof path, "%s/Global/GlobalB.lzc", root);
	u32 gbLen = 0;
	u8* gb = load_lzc(path, &gbLen);
	if (!gb || !cp_init(gb, gbLen)) {
		fprintf(stderr, "GLOBALB or its car parts missing\n");
		return 1;
	}

	snprintf(path, sizeof path, "%s/Cars/%s/GEOMETRY.BIN", root, car);
	u32 geoLen = 0;
	u8* geo = load_file(path, &geoLen);
	if (!geo) {
		fprintf(stderr, "%s missing\n", path);
		return 1;
	}
	int nCar = coll_load(geo, geoLen);
	printf("%s GEOMETRY.BIN: %d volume(s)\n", car, nCar);
	print_volumes(0, nCar);

	snprintf(path, sizeof path, "%s/Tracks/TRACKB%s.lzc", root, track);
	u32 tbLen = 0;
	u8* tb = load_lzc(path, &tbLen);
	if (tb) {
		int nTrack = coll_load(tb, tbLen);
		printf("\nTRACKB%s: %d volume(s)\n", track, nTrack);
		print_volumes(nCar, nCar + nTrack);
	} else {
		printf("\nTRACKB%s missing\n", track);
	}

	// The car's body.
	const u8* cti = cp_car_type_info(gb, gbLen, cp_hash(car));
	if (!cti) {
		fprintf(stderr, "no CarTypeInfo for %s\n", car);
		return 1;
	}
	char base[0x21];
	memcpy(base, cti + 0x20, 0x20);
	base[0x20] = 0;
	float cog[3];
	coll_stock_cog(cti, cog);
	u32 dflt = coll_default_cv_hash(cti);
	u32 cv = coll_cv_hash(cti, NULL, NULL);  // the stock car: no BODY / WIDE_BODY part on
	printf("\n%s: CarTypeInfo '%.32s' base '%s' type %u\n", car, (const char*)cti, base,
	       (unsigned)*(const u32*)(cti + 0xc50));
	printf("  CV hash 0x%08x, default 0x%08x\n", (unsigned)cv, (unsigned)dflt);
	printf("  stock CG (CarTypeInfo +0x110) = (%.6f, %.6f, %.6f)\n", cog[0], cog[1], cog[2]);

	CollCarBody b1, b2, b3;
	if (!coll_car_body_init(&b1, cv, dflt, cog, COLL_DRIVER_HUMAN)) {
		fprintf(stderr, "out of memory\n");
		return 1;
	}
	print_body("first car", &b1);
	if (coll_car_body_init(&b2, cv, dflt, cog, COLL_DRIVER_AI))
		print_body("second car (clone, reset, moved)", &b2);
	if (coll_car_body_init(&b3, cv, dflt, cog, COLL_DRIVER_TRAFFIC))
		print_body("traffic (shares the moved hull)", &b3);
	int same = memcmp(b1.bbMin, b2.bbMin, sizeof b1.bbMin) == 0 &&
	           memcmp(b1.bbMax, b2.bbMax, sizeof b1.bbMax) == 0;
	printf("  clone box %s the first\n", same ? "matches" : "DIFFERS from");

	// The fallback box, for a hash nothing has.
	CollCarBody bx;
	coll_car_body_init(&bx, 0x12345678u, 0x12345678u, cog, COLL_DRIVER_HUMAN);
	print_body("no hull (GJKBoxPoly fallback)", &bx);

	coll_car_body_free(&b1);
	coll_car_body_free(&b2);
	coll_car_body_free(&b3);
	coll_car_body_free(&bx);
	coll_unload(tb);
	coll_unload(geo);
	printf("\nafter unload: %d volume(s)\n", coll_count());
	free(tb);
	free(geo);
	free(gb);
	return 0;
}
