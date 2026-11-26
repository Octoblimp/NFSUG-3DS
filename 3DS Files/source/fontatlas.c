// PORT: the FFN fonts' glyphs, repacked for the front end's mip levels. See fontatlas.h.
#include "fontatlas.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dbglog.h"
#include "texpack.h"

#define FA_MAX 8
#define FA_GRID 4     // one texel of mip level 2 (texpack.c FE_MAX_MIP)
#define FA_MAX_DIM 1024

typedef struct {
	u32 hash;
	const C3D_Tex* page;   // the page it was built from, and its pixels' address then
	const void* pageData;
	C3D_Tex tex;
	u16 (*uv)[2];          // by glyph table index
	int count;
	bool ok, failed;
} FontAtlas;

static FontAtlas s_atlas[FA_MAX];

static void flog(const char* msg) { dbglog_line("fontatlas: ", msg); }

static void release(FontAtlas* a) {
	if (a->ok)
		C3D_TexDelete(&a->tex);
	free(a->uv);
	memset(a, 0, sizeof(*a));
}

void fontatlas_free_all(void) {
	for (int i = 0; i < FA_MAX; i++)
		if (s_atlas[i].hash)
			release(&s_atlas[i]);
}

static int align_up(int x) { return (x + FA_GRID - 1) & ~(FA_GRID - 1); }

static int pow2(int x) {
	int p = 8;
	while (p < x)
		p <<= 1;
	return p;
}

// Level 0 texel (x, y) of an RGBA8 texture as RGBA (texpack.c tile_level's layout: 8 x 8 Morton
// tiles, bytes A B G R).
static void read_texel(const C3D_Tex* t, int x, int y, u8* out) {
	const int local = (x & 1) | ((y & 1) << 1) | (((x >> 1) & 1) << 2) | (((y >> 1) & 1) << 3) |
		(((x >> 2) & 1) << 4) | (((y >> 2) & 1) << 5);
	const u8* p = (const u8*)t->data + ((size_t)((y >> 3) * (t->width >> 3) + (x >> 3)) * 64 + local) * 4;
	out[0] = p[3];
	out[1] = p[2];
	out[2] = p[1];
	out[3] = p[0];
}

static const FfnFont* s_sortF;
static int cmp_height(const void* a, const void* b) {
	FfnGlyph ga, gb;
	ffn_glyph_at(s_sortF, *(const int*)a, &ga);
	ffn_glyph_at(s_sortF, *(const int*)b, &gb);
	return (int)gb.h - (int)ga.h;
}

// Shelf-packs the glyphs (tallest first) into a w-wide atlas: each at a FA_GRID-aligned spot
// with FA_GRID empty texels before it, its cell running to the next grid line, and FA_GRID
// empty texels after the last cell of a row / the last row. Returns the height used, or -1
// when a glyph is wider than the atlas or the atlas grows past FA_MAX_DIM.
static int pack(const FfnFont* f, const int* order, int n, int w, u16 (*uv)[2]) {
	int x = 0, y = 0, rowH = 0;
	for (int k = 0; k < n; k++) {
		FfnGlyph g;
		ffn_glyph_at(f, order[k], &g);
		const int cw = align_up(FA_GRID + g.w), ch = align_up(FA_GRID + g.h);
		if (cw + FA_GRID > w)
			return -1;
		if (x + cw + FA_GRID > w) {
			x = 0;
			y += rowH;
			rowH = 0;
		}
		if (uv) {
			uv[order[k]][0] = (u16)(x + FA_GRID);
			uv[order[k]][1] = (u16)(y + FA_GRID);
		}
		x += cw;
		if (ch > rowH)
			rowH = ch;
	}
	const int h = y + rowH + FA_GRID;
	return h > FA_MAX_DIM ? -1 : h;
}

static bool build(FontAtlas* a, const FfnFont* f, const C3D_Tex* page) {
	char b[160];
	if (page->fmt != GPU_RGBA8 || !page->data) {
		snprintf(b, sizeof b, "%s: page format %d, drawn from the page", ffn_name(f), (int)page->fmt);
		flog(b);
		return false;
	}
	const int n = ffn_glyph_count(f);
	int* order = malloc(sizeof(int) * (size_t)(n ? n : 1));
	a->uv = calloc((size_t)(n ? n : 1), sizeof(*a->uv));
	if (!order || !a->uv) {
		free(order);
		return false;
	}
	for (int i = 0; i < n; i++)
		order[i] = i;
	s_sortF = f;
	qsort(order, (size_t)n, sizeof(int), cmp_height);

	// The smallest power-of-two atlas that holds them.
	int bestW = 0, bestH = 0;
	for (int w = 64; w <= FA_MAX_DIM; w <<= 1) {
		const int h = pack(f, order, n, w, NULL);
		if (h < 0)
			continue;
		const int ph = pow2(h);
		// The least area; on a tie the squarer one.
		const int big = w > ph ? w : ph, bestBig = bestW > bestH ? bestW : bestH;
		if (!bestW || w * ph < bestW * bestH || (w * ph == bestW * bestH && big < bestBig)) {
			bestW = w;
			bestH = ph;
		}
	}
	if (!bestW) {
		free(order);
		return false;
	}
	pack(f, order, n, bestW, a->uv);
	free(order);

	u8* rgba = calloc((size_t)bestW * bestH, 4);
	if (!rgba) {
		snprintf(b, sizeof b, "%s: no memory for %d x %d", ffn_name(f), bestW, bestH);
		flog(b);
		return false;
	}
	for (int i = 0; i < n; i++) {
		FfnGlyph g;
		ffn_glyph_at(f, i, &g);
		for (int y = 0; y < g.h; y++) {
			const int sy = g.v + y;
			if (sy >= page->height)
				break;
			u8* dst = rgba + ((size_t)(a->uv[i][1] + y) * bestW + a->uv[i][0]) * 4;
			for (int x = 0; x < g.w && g.u + x < page->width; x++)
				read_texel(page, g.u + x, sy, dst + x * 4);
		}
	}
	Tex3DS_SubTexture st;  // the whole texture: both sides are powers of two
	const bool ok = texpack_upload_rgba(rgba, (u16)bestW, (u16)bestH, &a->tex, &st);
	free(rgba);
	snprintf(b, sizeof b, "%s: %d glyphs, %d x %d page -> %d x %d%s", ffn_name(f), n, page->width,
		page->height, bestW, bestH, ok ? "" : " -- upload failed, drawn from the page");
	flog(b);
	return ok;
}

bool fontatlas_glyph(const FfnFont* f, const C3D_Tex* page, const FfnGlyph* g, C3D_Tex** tex,
		u16* u, u16* v) {
	if (!f || !page)
		return false;
	const u32 hash = ffn_hash(f);
	FontAtlas* a = NULL;
	FontAtlas* freeSlot = NULL;
	for (int i = 0; i < FA_MAX; i++) {
		if (s_atlas[i].hash == hash) {
			a = &s_atlas[i];
			break;
		}
		if (!s_atlas[i].hash && !freeSlot)
			freeSlot = &s_atlas[i];
	}
	// The page was re-uploaded (a screen change freed it): build again from the new one.
	if (a && (a->page != page || a->pageData != page->data))
		release(a), freeSlot = a, a = NULL;
	if (!a) {
		if (!freeSlot)
			return false;
		a = freeSlot;
		a->hash = hash;
		a->page = page;
		a->pageData = page->data;
		a->count = ffn_glyph_count(f);
		a->ok = build(a, f, page);
		a->failed = !a->ok;
	}
	if (!a->ok || g->index >= a->count)
		return false;
	*tex = &a->tex;
	*u = a->uv[g->index][0];
	*v = a->uv[g->index][1];
	return true;
}
