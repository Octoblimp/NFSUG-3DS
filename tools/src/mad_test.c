/* NFSUG-3DS host test for `3DS Files/source/mad.c` (TASKS.md #87).
 *
 * Decodes every video chunk of a .mad and writes the pictures as raw yuv420p, the format
 * `ffmpeg -i X.mad -f rawvideo -pix_fmt yuv420p` writes, so tools/mad_check.py can compare
 * the two frame by frame. Also prints the decode time per frame.
 *
 * build (host gcc, from the repo root):
 *   gcc -O2 -I"3DS Files/source" tools/src/mad_test.c "3DS Files/source/mad.c" -o mad_test
 * run:
 *   mad_test "PC Files/Movies/na_boot.mad" out.yuv
 */
#include "mad.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint32_t rd32(const uint8_t* p) {
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

int main(int argc, char** argv) {
	if (argc < 3) {
		fprintf(stderr, "usage: mad_test in.mad out.yuv\n");
		return 2;
	}
	FILE* f = fopen(argv[1], "rb");
	if (!f)
		return 1;
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t* buf = calloc(1, (size_t)n + 64);
	if (fread(buf, 1, (size_t)n, f) != (size_t)n)
		return 1;
	fclose(f);
	FILE* o = fopen(argv[2], "wb");

	MadDecoder d;
	bool open = false;
	int frames = 0, fails = 0, counts[3] = {0};
	double secs = 0;
	for (long p = 0; p + 8 <= n;) {
		uint32_t tag = rd32(buf + p), size = rd32(buf + p + 4);
		if (size < 8 || p + size > n)
			break;
		if (mad_is_video_tag(tag)) {
			if (!open) {
				int w, h;
				uint32_t ft;
				mad_chunk_info(buf + p, size, &w, &h, &ft);
				printf("%dx%d, frame time %.3f ms\n", w, h, ft / 65536.0);
				if (!mad_init(&d, w, h, NULL, NULL))
					return 1;
				open = true;
			}
			counts[tag == MAD_TAG_K ? 0 : tag == MAD_TAG_M ? 1 : 2]++;
			clock_t t0 = clock();
			const MadPicture* pic = mad_decode(&d, buf + p, size);
			secs += (double)(clock() - t0) / CLOCKS_PER_SEC;
			if (!pic) {
				fails++;
			} else {
				size_t ys = (size_t)d.width * d.height;
				fwrite(pic->y, 1, ys, o);
				fwrite(pic->u, 1, ys / 4, o);
				fwrite(pic->v, 1, ys / 4, o);
				frames++;
			}
		}
		p += size;
	}
	fclose(o);
	printf("%d frames (%d K, %d m, %d e), %d failed, %.3f ms/frame on the host\n", frames, counts[0],
	       counts[1], counts[2], fails, frames ? secs * 1000.0 / frames : 0.0);
	return fails ? 1 : 0;
}
