/* Host test for the BNKl reader in 3DS Files/source/eaxa.c (TASKS.md #31), run by
 * tools/eaxa_check.py --bnk. Finds the BNKl in an .abk, decodes each entry as fesound.c does and
 * writes entry_<i>.raw (s16le mono) into the output directory.
 * usage: bnk_test in.abk outdir */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "eaxa.h"

int main(int argc, char** argv) {
	if (argc < 3)
		return 2;
	FILE* f = fopen(argv[1], "rb");
	if (!f)
		return 2;
	fseek(f, 0, SEEK_END);
	long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	unsigned char* d = malloc(size);
	if (fread(d, 1, size, f) != (size_t)size)
		return 2;
	fclose(f);
	long bnk = 0;
	while (bnk + 4 <= size && memcmp(d + bnk, "BNKl", 4))
		bnk += 4;
	const size_t blen = size - bnk;
	const int n = ea_bnk_count(d + bnk, blen);
	printf("BNKl at 0x%lx, version %d, %d entries\n", bnk, d[bnk + 4], n);
	for (int i = 0; i < n; i++) {
		EaStreamHeader h;
		if (!ea_bnk_entry(d + bnk, blen, i, &h)) {
			printf("entry %d: empty\n", i);
			continue;
		}
		int16_t* pcm = malloc(h.samples * 2);
		EaxaChannel ch = { 0, 0 };
		const int used = eaxa_decode(&ch, d + bnk + h.dataOffset, blen - h.dataOffset, pcm, 1, (int)h.samples);
		printf("entry %d: %u Hz, %d ch, %u samples, data +0x%x, %d bytes used\n", i, (unsigned)h.rate,
			h.channels, (unsigned)h.samples, (unsigned)h.dataOffset, used);
		char p[512];
		snprintf(p, sizeof p, "%s/entry_%d.raw", argv[2], i);
		FILE* o = fopen(p, "wb");
		fwrite(pcm, 2, h.samples, o);
		fclose(o);
		free(pcm);
	}
	return 0;
}
