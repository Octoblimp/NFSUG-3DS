/* NFSUG-3DS host test for `3DS Files/source/topology.c` (TASKS.md #67): GetElevation on a race's
 * TRACKB, at its grid markers (CalculateRacerPositions' use) and along a line, with one
 * TopologyCoordinate carried from point to point as a car's is.
 *
 * build (msys2 gcc, from the repo root):
 *   gcc -O2 -Itools/src/host -I"3DS Files/source" tools/src/topology_test.c \
 *     "3DS Files/source/topology.c" "3DS Files/source/jdlz.c" -lm -o topology_test
 * run:
 *   topology_test "PC Files/Tracks/TRACKB1001.lzc" [x y z [dx dy steps]]
 */
#include "jdlz.h"
#include "topology.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static TopoCoord s_coord;

static void probe(const float p[3]) {
	int terrain;
	float n[3];
	bool hit;
	const float z = topo_get_elevation(&s_coord, p, &terrain, n, &hit);
	printf("(%9.2f %9.2f %7.2f) -> %s z %8.3f terrain %d n (%.3f %.3f %.3f), %d polys near\n", p[0], p[1], p[2],
		hit ? "hit " : "miss", z, terrain, n[0], n[1], n[2], s_coord.n);
}

int main(int argc, char** argv) {
	if (argc < 2) {
		fprintf(stderr, "usage: topology_test TRACKB.lzc [x y z [dx dy steps]]\n");
		return 2;
	}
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
	if (!topo_load(d, dl)) {
		fprintf(stderr, "no TopologyTree\n");
		return 1;
	}
	topo_coord_init(&s_coord);
	float p[3] = { 1685.4f, -456.4f, 63.5f };  // race 1001's forward slot 0
	if (argc >= 5)
		for (int k = 0; k < 3; k++)
			p[k] = (float)atof(argv[2 + k]);
	probe(p);
	if (argc >= 8) {
		const float dx = (float)atof(argv[5]), dy = (float)atof(argv[6]);
		const int steps = atoi(argv[7]);
		for (int i = 0; i < steps; i++) {
			p[0] += dx;
			p[1] += dy;
			p[2] = topo_get_elevation(&s_coord, p, NULL, NULL, NULL) + 0.5f;
			probe(p);
		}
	}
	return 0;
}
