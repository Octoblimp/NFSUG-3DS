/* Host test for 3DS Files/source/eaxa.c (TASKS.md #31), run by tools/eaxa_check.py.
 * Walks an EA chunk file (.mad movie or .ast stream: SCHl header, SCDl data, SCEl end; other
 * chunks such as MADk video are skipped), decodes every SCDl with the port's decoder and writes
 * the sound as raw s16le, channels interleaved. Each SCHl starts a new stream (history reset).
 * usage: eaxa_test in.mad out.raw [--first-stream] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "eaxa.h"

static unsigned le32(const unsigned char* p) {
	return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24;
}

int main(int argc, char** argv) {
	if (argc < 3) {
		fprintf(stderr, "usage: eaxa_test in out.raw [--first-stream]\n");
		return 2;
	}
	const int firstOnly = argc > 3 && !strcmp(argv[3], "--first-stream");
	FILE* f = fopen(argv[1], "rb");
	FILE* o = fopen(argv[2], "wb");
	if (!f || !o)
		return 2;
	fseek(f, 0, SEEK_END);
	long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	unsigned char* d = malloc(size);
	if (fread(d, 1, size, f) != (size_t)size)
		return 2;
	EaStreamHeader h = { 0 };
	EaxaChannel ch[2];
	int16_t* pcm = malloc(sizeof(int16_t) * 2 * 65536);
	long pos = 0, total = 0;
	int streams = 0, chunks = 0, bad = 0;
	while (pos + 8 <= size) {
		const unsigned len = le32(d + pos + 4);
		if (len < 8 || pos + len > size)
			break;
		if (!memcmp(d + pos, "SCHl", 4)) {
			if (firstOnly && streams)
				break;
			if (!ea_parse_schl(d + pos + 8, len - 8, &h)) {
				fprintf(stderr, "bad SCHl at %ld\n", pos);
				return 1;
			}
			memset(ch, 0, sizeof ch);
			if (!streams)
				printf("stream: %u Hz, %d ch, %u samples, version %d, codec %d\n", (unsigned)h.rate,
					h.channels, (unsigned)h.samples, h.version, h.codec);
			streams++;
		} else if (!memcmp(d + pos, "SCDl", 4) && streams) {
			const int n = eaxa_decode_scdl(ch, h.channels, d + pos + 8, len - 8, pcm, 65536);
			if (n < 0) {
				bad++;
			} else {
				fwrite(pcm, sizeof(int16_t) * h.channels, n, o);
				total += n;
			}
			chunks++;
		}
		pos += len;
		// Chunks are not padded in the files checked so far; a stray zero word ends the walk.
	}
	printf("port: %d streams, %d SCDl, %d malformed, %ld samples per channel\n", streams, chunks, bad, total);
	fclose(o);
	return bad ? 1 : 0;
}
