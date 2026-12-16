/* NFSUG-3DS carbuild.c -- new for UG1 (TASKS.md #93 step B). See carbuild.h.
 *
 * Retail, by step (GC Speed.elf unless marked PC):
 * - Parts: RideInfo::UpdatePartsEnabled 0x8018a0b0 (cp_update_parts_enabled).
 * - Models: CarRenderInfo's ctor (0x8016e830) inits each part slot 0..0x1d's four LOD models
 *   from the part's +0x20..+0x2c solid hashes: a hash whose solid is not loaded falls back to the
 *   last one that was, starting from LOD B's; a zero hash leaves the model empty. The front end
 *   draws LOD A.
 * - Smoothing: the ctor's eSmoothNormals pass is left out. On the PC (Speed.exe 0x53fd70 ->
 *   0x53fbc0) it sums and normalises each vertex's neighbours' normals and then drops the result
 *   (nothing is written back); the GameCube's SetSmoothVertex (0x8001117c) is empty.
 * - Textures: the replacement tables eModel::ApplyReplacementTextureTable (0x8015c3b0) applies --
 *   UsedCarTextureInfo (GetUsedCarTextureInfo 0x8018c6d4, SwitchSkin 0x801704bc) for most models,
 *   the decal zone tables (UpdateDecalTextures 0x801705b8) for slots 0x13..0x1d, the brakes' own
 *   two. Every texture of a solid is GetTextureInfo(hash, 1, 0) (0x801655c4): eSolid::
 *   FixTextureTable 0x8015c888 for its own, the table for a replaced one. One no loaded pack holds
 *   is DefaultTextureInfo (r13-0x6d30, the texture TexturePack::AttachTextureTable 0x801648c4 finds
 *   with hash 0x66994F4A, DEFAULTALPHA: 32x32, black, alpha 0, blended, no Z write), which draws
 *   nothing, so those subsets are left out. NFSUG-3DS: that covers the KIT00 headlight /
 *   brakelight textures CIVIC, PEUGOT, MIATA and ECLIPSE name and no PC file holds.
 * - The composite skin and wheel: CompositeSkin(RideInfo) 0x801c2e80, CompositeWheel(RideInfo)
 *   0x801c39fc; the texel arithmetic is the PC's (CompositeSkin32 Speed.exe 0x5a8a50,
 *   CompositeWheel32 0x5aa680, GetBlendColour 0x5a8640, ScaleColours 0x5a8570). The PC's D3D9
 *   device is created without D3DCREATE_FPU_PRESERVE (Speed.exe 0x408a64), so its x87 runs in
 *   single precision: float arithmetic here is the PC's.
 * - Light materials: the ctor (paint, tint, rim, exhaust, brake and spoiler paints) and Render's
 *   ReplaceLightMaterial calls.
 * - Order and placement: Render (body slots ascending, then the exhausts and the plate at the
 *   body's markers, the brakes; the wheels are their own model), as car_pack.py.
 * - The shadow (Render's simple FE shadow), the flares (CreateCarLightFlares 0x80170cc0), the
 *   wheel table: car_pack.py has the addresses.
 * The .nfsc writer is tools/scene_pack.py's (box_downscale, encode_texture_chain, pack_nfsc).
 */
#include "carbuild.h"

#include <float.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cardamage.h"
#include "texpack.h"

// ------------------------------------------------------------------ small things

static void (*s_log)(const char* line);

void carbuild_set_log(void (*fn)(const char* line)) {
	s_log = fn;
}

// NFSUG-3DS (#95): carbuild_set_pump (carbuild.h).
static void (*s_pump)(void);

void carbuild_set_pump(void (*fn)(void)) {
	s_pump = fn;
}

static void pump(void) {
	if (s_pump)
		s_pump();
}

// NFSUG-3DS: carbuild_set_lods (carbuild.h).
static int s_lods = 1;

void carbuild_set_lods(int n) {
	s_lods = n < 1 ? 1 : n > 4 ? 4 : n;
}

static void cblog(const char* fmt, ...) {
	if (!s_log)
		return;
	char b[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	s_log(b);
}

static u32 rd32(const u8* p) {
	return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static float rdf(const u8* p) {
	u32 v = rd32(p);
	float f;
	memcpy(&f, &v, 4);
	return f;
}

static float f_bits(u32 v) {
	float f;
	memcpy(&f, &v, 4);
	return f;
}

static u32 hash_extend(u32 h, const char* s) {
	return cp_hash_seeded(s, h);
}

// A growing byte buffer.
typedef struct {
	u8* p;
	u32 n, cap;
	bool bad;
} Buf;

static void buf_put(Buf* b, const void* d, u32 n) {
	if (b->bad)
		return;
	if (b->n + n > b->cap) {
		u32 cap = b->cap ? b->cap : 4096;
		while (cap < b->n + n)
			cap *= 2;
		u8* q = (u8*)realloc(b->p, cap);
		if (!q) {
			b->bad = true;
			return;
		}
		b->p = q;
		b->cap = cap;
	}
	memcpy(b->p + b->n, d, n);
	b->n += n;
}

static void buf_u32(Buf* b, u32 v) {
	u8 t[4] = { (u8)v, (u8)(v >> 8), (u8)(v >> 16), (u8)(v >> 24) };
	buf_put(b, t, 4);
}

static void buf_u16(Buf* b, u16 v) {
	u8 t[2] = { (u8)v, (u8)(v >> 8) };
	buf_put(b, t, 2);
}

static void buf_f32(Buf* b, float f) {
	u32 v;
	memcpy(&v, &f, 4);
	buf_u32(b, v);
}

// ------------------------------------------------------------------ solids

#define CHUNK_SOLID_PACK  0x80134000u
#define CHUNK_SOLID_INDEX 0x80134001u
#define CHUNK_INDEX_RECS  0x00134004u
#define CHUNK_SOLID       0x80134010u
#define CHUNK_SOLID_INFO  0x00134011u
#define CHUNK_TEXTURES    0x00134012u
#define CHUNK_MATERIALS   0x00134013u
#define CHUNK_MARKERS     0x0013401Au
#define CHUNK_MESH        0x80134100u
#define CHUNK_MESH_HEADER 0x00134900u
#define CHUNK_VERTS       0x00134B01u
#define CHUNK_SUBSETS     0x00134B02u
#define CHUNK_INDICES     0x00134B03u

#define VERTEX_STRIDE 36   // pos3, normal3, D3DCOLOR, uv2
#define SUBSET_STRIDE 60
#define MARKER_STRIDE 0x50

// One GEOMETRY.BIN: its solid index (chunk 0x134004: {hash, file offset of the solid's chunk,
// its size with the header, 0, 0}) and the open file, read from per solid.
typedef struct {
	FILE* f;
	u32 n;
	u32* rec; // hash, offset, size
} GeoFile;

typedef struct {
	u32 hash;
	u8* buf;
	char name[32];
	float matrix[16], bbmin[3], bbmax[3];
	const u8 *tex, *mat, *mark, *vert, *sub, *idx;
	u32 ntex, nmat, nmark, nvert, nsub, nidx;
	bool mesh;
} Solid;

#define MAX_GEO 5
#define MAX_SOLIDS 256 // NFSUG-3DS: 96 -> 256 for the race's four LODs

typedef struct {
	GeoFile geo[MAX_GEO];
	int ngeo;
	Solid solids[MAX_SOLIDS];
	u32 missing[MAX_SOLIDS]; // hashes looked for and not found
	int nsolids, nmissing;
} SolidSet;

static bool kid(const u8* d, u32 q, u32* p, u32* id, u32* pay, u32* size) {
	if (*p + 8 > q)
		return false;
	*id = rd32(d + *p);
	*size = rd32(d + *p + 4);
	*pay = *p + 8;
	if (*pay + *size > q || *pay + *size < *pay)
		return false;
	*p = *pay + *size;
	return true;
}

static bool read_at(FILE* f, u32 off, void* d, u32 n) {
	return fseek(f, (long)off, SEEK_SET) == 0 && fread(d, 1, n, f) == n;
}

// Walks the top-level chunks with seeks to the solid pack's index.
static bool geo_open(GeoFile* g, const char* path) {
	memset(g, 0, sizeof *g);
	g->f = fopen(path, "rb");
	if (!g->f)
		return false;
	fseek(g->f, 0, SEEK_END);
	const long flen = ftell(g->f);
	u8 h[8];
	for (u32 o = 0; o + 8 <= (u32)flen;) {
		if (!read_at(g->f, o, h, 8))
			break;
		const u32 id = rd32(h), size = rd32(h + 4);
		if (id == CHUNK_SOLID_PACK) {
			for (u32 k = o + 8; k + 8 <= o + 8 + size;) {
				if (!read_at(g->f, k, h, 8))
					break;
				const u32 kid_ = rd32(h), ks = rd32(h + 4);
				if (kid_ == CHUNK_SOLID_INDEX) {
					u8* d = (u8*)malloc(ks);
					if (!d || !read_at(g->f, k + 8, d, ks)) {
						free(d);
						break;
					}
					u32 p = 0, id2, pay, s2;
					while (kid(d, ks, &p, &id2, &pay, &s2)) {
						if (id2 != CHUNK_INDEX_RECS)
							continue;
						const u32 lead = s2 % 20, n = s2 / 20;
						g->rec = (u32*)malloc(n * 12 + 12);
						if (!g->rec)
							break;
						for (u32 i = 0; i < n; i++) {
							const u8* r = d + pay + lead + i * 20;
							g->rec[i * 3] = rd32(r);
							g->rec[i * 3 + 1] = rd32(r + 4);
							g->rec[i * 3 + 2] = rd32(r + 8);
						}
						g->n = n;
						break;
					}
					free(d);
					return g->n > 0;
				}
				k += 8 + ks;
			}
			break;
		}
		o += 8 + size;
	}
	return false;
}

// NFSUG-3DS: the car's collision volumes chunk (0x80034020, LoaderCollisionVolumes; a small
// top-level chunk at the file's end, 16-byte aligned in every car's file), copied whole, header
// included, so collision.c's coll_load can read it as it reads the file (it needs the records
// 16-aligned from the buffer's start, which the chunk's file offset gives).
#define CHUNK_COLLISION_VOLUMES 0x80034020u
static void geo_read_cv(GeoFile* g, CarBlob* out) {
	memset(out, 0, sizeof *out);
	if (!g->f || fseek(g->f, 0, SEEK_END) != 0)
		return;
	const long flen = ftell(g->f);
	u8 h[8];
	for (u32 o = 0; o + 8 <= (u32)flen;) {
		if (!read_at(g->f, o, h, 8))
			return;
		const u32 id = rd32(h), size = rd32(h + 4);
		if (id == CHUNK_COLLISION_VOLUMES && (o & 15) == 0 && o + 8 + size <= (u32)flen) {
			u8* d = (u8*)malloc(8 + size);
			if (d && read_at(g->f, o, d, 8 + size)) {
				out->data = d;
				out->len = 8 + size;
			} else
				free(d);
			return;
		}
		o += 8 + size;
	}
}

static void geo_close(GeoFile* g) {
	if (g->f)
		fclose(g->f);
	free(g->rec);
	memset(g, 0, sizeof *g);
}

// A leaf's data: its last n bytes, after the 0x11 filler (scene_pack.tail).
static bool leaf_tail(u32 pay, u32 size, u32 n, u32* at) {
	if (n > size)
		return false;
	*at = pay + size - n;
	return true;
}

// scene_pack.parse_solids for one solid chunk (stride 36).
static bool parse_solid(Solid* s, u8* d, u32 len) {
	u32 p = 8, id, pay, size; // past the 0x80134010 header
	u32 mh = 0, mhs = 0, mv = 0, mvs = 0, ms = 0, mss = 0, mi = 0, mis = 0;
	bool info = false;
	if (len < 8)
		return false;
	while (kid(d, len, &p, &id, &pay, &size)) {
		if (id == CHUNK_SOLID_INFO) {
			u32 r;
			if (!leaf_tail(pay, size, 176, &r))
				return false;
			s->hash = rd32(d + r + 0x10);
			for (int i = 0; i < 3; i++) {
				s->bbmin[i] = rdf(d + r + 0x20 + 4 * i);
				s->bbmax[i] = rdf(d + r + 0x30 + 4 * i);
			}
			for (int i = 0; i < 16; i++)
				s->matrix[i] = rdf(d + r + 0x40 + 4 * i);
			memcpy(s->name, d + r + 0x94, 28);
			s->name[28] = 0;
			info = true;
		} else if (id == CHUNK_MARKERS) {
			s->mark = d + pay + size % MARKER_STRIDE;
			s->nmark = size / MARKER_STRIDE;
		} else if (id == CHUNK_TEXTURES) {
			s->tex = d + pay + size % 8;
			s->ntex = size / 8;
		} else if (id == CHUNK_MATERIALS) {
			s->mat = d + pay + size % 8;
			s->nmat = size / 8;
		} else if (id == CHUNK_MESH) {
			u32 q = pay, id3, p3, s3;
			while (kid(d, pay + size, &q, &id3, &p3, &s3)) {
				if (id3 == CHUNK_MESH_HEADER) { mh = p3; mhs = s3; }
				else if (id3 == CHUNK_VERTS) { mv = p3; mvs = s3; }
				else if (id3 == CHUNK_SUBSETS) { ms = p3; mss = s3; }
				else if (id3 == CHUNK_INDICES) { mi = p3; mis = s3; }
			}
		}
	}
	if (!info)
		return false;
	if (mhs) {
		u32 hp, vp, sp;
		if (!leaf_tail(mh, mhs, 64, &hp))
			return false;
		const u32 nsub = rd32(d + hp + 0x10), ntri = rd32(d + hp + 0x24), nvert = rd32(d + hp + 0x34);
		if (!mvs || !mss || !mis || nvert > 65535 || !leaf_tail(mv, mvs, nvert * VERTEX_STRIDE, &vp) ||
		    !leaf_tail(ms, mss, nsub * SUBSET_STRIDE, &sp) || ntri * 6 > mis)
			return false;
		// The index leaf may end in alignment padding: 0x11 bytes, then the indices.
		u32 lead = 0;
		while (lead < mis - ntri * 6 && d[mi + lead] == 0x11)
			lead++;
		s->vert = d + vp;
		s->nvert = nvert;
		s->sub = d + sp;
		s->nsub = nsub;
		s->idx = d + mi + lead;
		s->nidx = ntri * 3;
		for (u32 i = 0; i < s->nidx; i++)
			if ((u32)(s->idx[2 * i] | (s->idx[2 * i + 1] << 8)) >= nvert)
				return false;
		s->mesh = true;
	}
	return true;
}

// The loaded solid named `hash`, or NULL (eModel::Init finds no solid).
static const Solid* solid_get(SolidSet* ss, u32 hash) {
	if (!hash)
		return NULL;
	for (int i = 0; i < ss->nsolids; i++)
		if (ss->solids[i].hash == hash)
			return &ss->solids[i];
	for (int i = 0; i < ss->nmissing; i++)
		if (ss->missing[i] == hash)
			return NULL;
	for (int g = 0; g < ss->ngeo; g++) {
		const GeoFile* gf = &ss->geo[g];
		for (u32 i = 0; i < gf->n; i++) {
			if (gf->rec[i * 3] != hash)
				continue;
			const u32 off = gf->rec[i * 3 + 1], size = gf->rec[i * 3 + 2];
			if (ss->nsolids == MAX_SOLIDS) {
				cblog("carbuild: more than %d solids -- 0x%08lx left out", MAX_SOLIDS, (unsigned long)hash);
				return NULL;
			}
			Solid* s = &ss->solids[ss->nsolids];
			memset(s, 0, sizeof *s);
			s->buf = (u8*)malloc(size);
			if (!s->buf || !read_at(gf->f, off, s->buf, size) || rd32(s->buf) != CHUNK_SOLID ||
			    !parse_solid(s, s->buf, size) || s->hash != hash) {
				cblog("carbuild: solid 0x%08lx unreadable", (unsigned long)hash);
				free(s->buf);
				s->buf = NULL;
				break;
			}
			ss->nsolids++;
			return s;
		}
	}
	if (ss->nmissing < MAX_SOLIDS)
		ss->missing[ss->nmissing++] = hash;
	return NULL;
}

// A part slot's model at `lod` (0 A .. 3 D), as the ctor inits them (0x8016f060..0x8016f140): the
// fallback hash starts as LOD B's (+0x24); for each LOD in turn, a zero hash leaves the model
// empty, a loaded solid is the model and becomes the fallback, and a hash whose solid is not loaded
// takes the fallback's (eModel::UnInit then Init(fallback); empty when that one is not loaded
// either).
static const Solid* part_model_lod(SolidSet* ss, const CarPart* p, int lod) {
	if (!p)
		return NULL;
	u32 last = p->tail[1];
	const Solid* m = NULL;
	for (int k = 0; k <= lod && k < 4; k++) {
		const u32 h = p->tail[k];
		if (!h) {
			m = NULL;
			continue;
		}
		m = solid_get(ss, h);
		if (m)
			last = h;
		else
			m = last ? solid_get(ss, last) : NULL;
	}
	return m;
}

// The front end's model for a part slot: LOD A.
static const Solid* part_model(SolidSet* ss, const CarPart* p) {
	return part_model_lod(ss, p, 0);
}

// ------------------------------------------------------------------ textures

typedef struct {
	u32 hash;
	u16 w, h;
	u8 mat;
	u8* rgba; // downscaled to maxTex
} Tex;

#define MAX_PACKS 9
#define MAX_TEX 160

typedef struct {
	TexPack packs[MAX_PACKS];
	int npacks;
	Tex tex[MAX_TEX];
	u32 missing[MAX_TEX];
	int ntex, nmissing;
	int maxTex;
} TexSet;

static const TexPackEntry* tex_entry(const TexSet* ts, u32 hash) {
	for (int i = 0; i < ts->npacks; i++) {
		const TexPackEntry* e = texpack_find(&ts->packs[i], hash);
		if (e)
			return e;
	}
	return NULL;
}

// scene_pack.texture_material: blend | usage << 2 | depth << 4 | order << 5.
static u8 texture_material(const TexPackEntry* e) {
	u8 blend = e->alphaBlend, usage = e->alphaUsage;
	if (blend > 2)
		blend = 1;
	if (usage > 2)
		usage = 2;
	const u8 order = e->order < 7 ? e->order : 7;
	return (u8)((blend & 3) | ((usage & 3) << 2) | ((e->writeZ ? 1 : 0) << 4) | ((order & 7) << 5));
}

// scene_pack.box_downscale: halve with a 2x2 box (sum // 4) until both sides fit maxdim.
static u8* box_downscale(u8* img, u16* w, u16* h, int maxdim) {
	while (*w > maxdim || *h > maxdim) {
		const u16 nw = *w / 2 ? *w / 2 : 1, nh = *h / 2 ? *h / 2 : 1;
		u8* o = (u8*)malloc((size_t)nw * nh * 4);
		if (!o) {
			free(img);
			return NULL;
		}
		for (u16 y = 0; y < nh; y++)
			for (u16 x = 0; x < nw; x++)
				for (int c = 0; c < 4; c++) {
					u32 sum = 0;
					for (int dy = 0; dy < 2; dy++)
						for (int dx = 0; dx < 2; dx++) {
							const u32 sy = 2u * y + dy < *h ? 2u * y + dy : *h - 1u;
							const u32 sx = 2u * x + dx < *w ? 2u * x + dx : *w - 1u;
							sum += img[(sy * *w + sx) * 4 + c];
						}
					o[((u32)y * nw + x) * 4 + c] = (u8)(sum / 4);
				}
		free(img);
		img = o;
		*w = nw;
		*h = nh;
	}
	return img;
}

static Tex* tex_add(TexSet* ts, u32 hash, u8* rgba, u16 w, u16 h, u8 mat) {
	rgba = box_downscale(rgba, &w, &h, ts->maxTex);
	if (!rgba || ts->ntex == MAX_TEX) {
		free(rgba);
		return NULL;
	}
	Tex* t = &ts->tex[ts->ntex++];
	t->hash = hash;
	t->w = w;
	t->h = h;
	t->mat = mat;
	t->rgba = rgba;
	return t;
}

// The texture `hash` as the builder draws it, or NULL when no pack has it (or it does not decode).
static const Tex* tex_get(TexSet* ts, u32 hash) {
	for (int i = 0; i < ts->ntex; i++)
		if (ts->tex[i].hash == hash)
			return &ts->tex[i];
	for (int i = 0; i < ts->nmissing; i++)
		if (ts->missing[i] == hash)
			return NULL;
	const TexPackEntry* e = tex_entry(ts, hash);
	u16 w = 0, h = 0;
	u8* rgba = e ? texpack_decode_rgba(e, &w, &h) : NULL;
	const Tex* t = rgba ? tex_add(ts, hash, rgba, w, h, texture_material(e)) : NULL;
	if (!t && ts->nmissing < MAX_TEX)
		ts->missing[ts->nmissing++] = hash;
	return t;
}

// ------------------------------------------------------------------ the composite skin and wheel

#define K_1_255   0x3B808081u // 1/255f, Speed.exe 0x6cc970
#define K_1_128   0.0078125f  // Speed.exe 0x6cc7cc

// An image as the PC's 32-bit texels: ARGB u32s.
static u32* argb_of(const TexPackEntry* e, u16* w, u16* h) {
	u8* rgba = e ? texpack_decode_rgba(e, w, h) : NULL;
	if (!rgba)
		return NULL;
	const u32 n = (u32)*w * *h;
	u32* o = (u32*)malloc((size_t)n * 4);
	if (o)
		for (u32 i = 0; i < n; i++)
			o[i] = ((u32)rgba[i * 4 + 3] << 24) | ((u32)rgba[i * 4] << 16) | ((u32)rgba[i * 4 + 1] << 8) |
			       rgba[i * 4 + 2];
	free(rgba);
	return o;
}

static u8* rgba_of(const u32* argb, u32 n) {
	u8* o = (u8*)malloc((size_t)n * 4);
	if (o)
		for (u32 i = 0; i < n; i++) {
			o[i * 4] = (u8)(argb[i] >> 16);
			o[i * 4 + 1] = (u8)(argb[i] >> 8);
			o[i * 4 + 2] = (u8)argb[i];
			o[i * 4 + 3] = (u8)(argb[i] >> 24);
		}
	return o;
}

// GetBlendColour, Speed.exe 0x5a8640: each colour whose weight is over 1/255 adds its bytes
// times the weight, each product truncated; byte 3 takes the largest product instead when
// `alphaMax`. Each sum is clamped to 255.
static u32 blend_colour(const u32* c, const float* w, int n, bool alphaMax) {
	int acc[4] = { 0, 0, 0, 0 };
	const float k = f_bits(K_1_255);
	for (int i = 0; i < n; i++) {
		if (!(w[i] > k))
			continue;
		for (int b = 0; b < 3; b++)
			acc[b] += (int)((float)((c[i] >> (8 * b)) & 0xFF) * w[i]);
		const int a = (int)((float)(c[i] >> 24) * w[i]);
		if (alphaMax) {
			if ((u8)a > acc[3])
				acc[3] = (u8)a;
		} else
			acc[3] += a;
	}
	u32 r = 0;
	for (int b = 0; b < 4; b++)
		r |= (u32)(acc[b] > 255 ? 255 : acc[b]) << (8 * b);
	return r;
}

// ScaleColours, Speed.exe 0x5a8570: each byte of a times b's byte / 255.
static u32 scale_colours(u32 a, u32 b) {
	const float k = f_bits(K_1_255);
	u32 r = 0;
	for (int i = 0; i < 4; i++) {
		const float s = (float)((b >> (8 * i)) & 0xFF) * k;
		r |= (u32)(u8)(int)(s * (float)((a >> (8 * i)) & 0xFF)) << (8 * i);
	}
	return r;
}

// A paint part's colour as CompositeSkin reads it: GLOSS << 24 | BLUE << 16 | GREEN << 8 | RED,
// the four GetAppliedAttributeIParam values ORed unmasked as retail does. swizzle() is the PC's
// turn of it into its texels' ARGB.
static u32 paint_gbgr(const CarPart* p) {
	return (cp_attr(p, cp_hash("GLOSS"), 0) << 24) | (cp_attr(p, cp_hash("BLUE"), 0) << 16) |
	       (cp_attr(p, cp_hash("GREEN"), 0) << 8) | cp_attr(p, cp_hash("RED"), 0);
}

static u32 swizzle(u32 gbgr) {
	return (gbgr & 0xFF000000u) | ((gbgr & 0xFF) << 16) | (gbgr & 0xFF00) | ((gbgr >> 16) & 0xFF);
}

typedef struct {
	u32 hash, remap;
	u32 colours[4]; // GLOSS:B:G:R
	bool isVinyl;
} SkinLayer;

// CompositeWheel(RideInfo) 0x801c39fc with the PC's CompositeWheel32 (Speed.exe 0x5aa680).
static void composite_wheel(TexSet* ts, const CarPart* const ride[], u32 wheelHash) {
	const TexPackEntry* dst = wheelHash ? tex_entry(ts, wheelHash) : NULL;
	if (!dst)
		return;
	const bool bits8 = dst->compType != ' ';
	const CarPart* wp = ride[0x11];
	if (!wp) {
		cblog("carbuild: composite wheel: no wheel part");
		return;
	}
	const u32 name = cp_attr(wp, CP_ATTR_VINYL_NAME, 0);
	const TexPackEntry* wheel = tex_entry(ts, hash_extend(name, "_WHEEL"));
	const TexPackEntry* mask = tex_entry(ts, hash_extend(name, "_WHEEL_INNER_MASK"));
	if (!wheel || !mask) {
		cblog("carbuild: composite wheel: wheel %s, mask %s -- not composited", wheel ? "yes" : "no",
		     mask ? "yes" : "no");
		return;
	}
	const CarPart* rim = ride[0x29];
	const u32 paint = rim ? paint_gbgr(rim) : 0xFFFFFFFFu;
	if ((wheel->compType == ' ') == bits8 || (mask->compType == ' ') == bits8) {
		cblog("carbuild: composite wheel: image types 0x%02x/0x%02x/0x%02x differ -- not composited",
		     dst->compType, wheel->compType, mask->compType);
		return;
	}
	if (dst->width != wheel->width || dst->width != mask->width || dst->height != wheel->height ||
	    dst->height != mask->height) {
		cblog("carbuild: composite wheel: sizes differ -- not composited");
		return;
	}
	if (bits8) {
		cblog("carbuild: composite wheel: 8-bit (CompositeWheel8) -- left out, no PC wheel is 8-bit");
		return;
	}
	u16 w, h, w2, h2;
	u32* wt = argb_of(wheel, &w, &h);
	u32* mt = argb_of(mask, &w2, &h2);
	u32* out = (u32*)malloc((size_t)w * h * 4);
	if (wt && mt && out) {
		const u32 sp = swizzle(paint);
		const float k = f_bits(K_1_255);
		for (u32 i = 0; i < (u32)w * h; i++) {
			const u32 m = mt[i] & 0xFF;
			if (!m) {
				out[i] = wt[i];
				continue;
			}
			const float t = (float)m * k;
			const u32 c[2] = { wt[i], scale_colours(wt[i], sp) };
			const float wgt[2] = { 1.0f - t, t };
			out[i] = (blend_colour(c, wgt, 2, false) & 0xFFFFFF) | (wt[i] & 0xFF000000u);
		}
		u8* rgba = rgba_of(out, (u32)w * h);
		if (rgba && tex_add(ts, wheelHash, rgba, w, h, texture_material(dst)))
			cblog("carbuild: composite wheel: rim paint 0x%08lx", (unsigned long)paint);
	}
	free(wt);
	free(mt);
	free(out);
}

// CompositeSkin(RideInfo) 0x801c2e80 with the PC's CompositeSkin32 (Speed.exe 0x5a8a50).
static void composite_skin(TexSet* ts, const CarPart* const ride[], u32 skinHash, u32 wheelHash,
                           const char* base) {
	const TexPackEntry* skin = skinHash ? tex_entry(ts, skinHash) : NULL;
	const CarPart* bp = ride[0x1e];
	if (!skin || !bp) {
		cblog("carbuild: composite skin: %s -- not composited", !skinHash ? "none" : !skin ? "no texture" :
		     "no base paint");
		return;
	}
	const u32 basec = paint_gbgr(bp);
	u32 swatch[4];
	for (int k = 0; k < 4; k++) // PAINT_ENGINE, _SPOILER, _BRAKE, _EXHAUST (0x8028b170)
		swatch[k] = ride[0x25 + k] ? paint_gbgr(ride[0x25 + k]) : basec;
	SkinLayer layer[8];
	int nl = 0;
	char b[96];
	for (int i = 0; i < 8; i++) {
		SkinLayer L;
		memset(&L, 0, sizeof L);
		if (i >= 1 && i <= 4) {
			const CarPart* p = ride[0x1e + i];
			for (int j = 1; j < i; j++)
				if (ride[0x1e + j] == p)
					p = NULL;
			if (p) {
				// GetVinylLayerHash 0x801c2d14: <base>_<TEXTURE>.
				const char* tx = cp_attr_string(p, cp_hash("TEXTURE"), NULL);
				if (tx) {
					snprintf(b, sizeof b, "%s_%s", base, tx);
					L.hash = cp_hash(b);
				}
				if (!cp_attr(p, cp_hash("NUMCOLOURS"), 0)) {
					cblog("carbuild: composite skin: vinyl %s has no NUMCOLOURS -- not composited", cp_name(p));
					return;
				}
				L.isVinyl = true;
			}
		} else if (i == 0) {
			// GetHoodSpoilerHash 0x801c2aec.
			const bool hood = ride[0x23] != NULL, spoiler = ride[0x24] != NULL;
			if (hood || spoiler) {
				snprintf(b, sizeof b, "%s%s", base, hood ? (spoiler ? "_HOOD_SPOILER" : "_HOOD") : "_SPOILER");
				L.hash = cp_hash(b);
			}
		} else if (i == 5) {
			// GetDoorLineHash 0x801c28d4.
			const char* sfx = "_DOORLINE";
			if (ride[6])
				sfx = "_DOORLINE_WIDEBODY";
			else if ((ride[1] && ride[1]->level) || (ride[2] && ride[2]->level) || (ride[5] && ride[5]->level))
				sfx = "_DOORLINE_KIT";
			snprintf(b, sizeof b, "%s%s", base, sfx);
			L.hash = cp_hash(b);
		}
		if (!L.hash || !tex_entry(ts, L.hash) || !tex_entry(ts, hash_extend(L.hash, "_MASK")))
			continue;
		if (L.isVinyl) {
			const CarPart* p = ride[0x1e + i];
			L.remap = cp_attr(p, cp_hash("REMAP"), 0);
			if (L.remap)
				for (int k = 0; k < 4; k++) {
					const CarPart* c = ride[0x2a + (i - 1) * 4 + k];
					L.colours[k] = c ? paint_gbgr(c) : 0xFFu << (8 * k);
				}
		}
		layer[nl++] = L;
	}
	composite_wheel(ts, ride, wheelHash);
	if (skin->compType == '') {
		cblog("carbuild: composite skin: 8-bit (CompositeSkin, Speed.exe 0x5a8e90) -- left out, no PC skin is 8-bit");
		return;
	}
	if (skin->compType != ' ') { // CompositeSkin32 does nothing to a texture that is not 32-bit
		cblog("carbuild: composite skin: image type 0x%02x -- not composited", skin->compType);
		return;
	}
	u16 w, h;
	u32* orig = argb_of(skin, &w, &h);
	if (!orig)
		return;
	const u32 n = (u32)w * h;
	// The swatch markers, found once in the placeholder's texels: positions m * 16 + count in a
	// flat 64 (retail does not bound it; past 64 is left out here).
	static const u32 marker[4] = { 0xBFFF0000u, 0xBF00FF00u, 0xBF0000FFu, 0xBFFF00FFu };
	u32 pos[64], cnt[4] = { 0, 0, 0, 0 };
	for (u32 i = 0; i < n; i++)
		for (int m = 0; m < 4; m++)
			if (orig[i] == marker[m]) {
				if (m * 16 + cnt[m] < 64)
					pos[m * 16 + cnt[m]] = i;
				cnt[m]++;
				break;
			}
	const u32 fill = swizzle(basec);
	for (u32 i = 0; i < n; i++)
		orig[i] = fill;
	cblog("carbuild: composite skin %ux%u: base 0x%08lx, %d layer(s)", w, h, (unsigned long)fill, nl);
	const float k255 = f_bits(K_1_255);
	for (int l = 0; l < nl; l++) {
		u16 lw, lh, mw, mh;
		u32* lt = argb_of(tex_entry(ts, layer[l].hash), &lw, &lh);
		u32* mt = argb_of(tex_entry(ts, hash_extend(layer[l].hash, "_MASK")), &mw, &mh);
		if (!lt || !mt || lw != w || lh != h || mw != w || mh != h) {
			// PORT: retail reads the layer texel for texel without a size check.
			cblog("carbuild: composite skin: layer 0x%08lx is not the skin's size -- left out",
			     (unsigned long)layer[l].hash);
			free(lt);
			free(mt);
			continue;
		}
		u32 rc[4];
		for (int k = 0; k < 4; k++)
			rc[k] = swizzle(layer[l].colours[k]);
		for (u32 i = 0; i < n; i++) {
			if ((i & 0x3fff) == 0)
				pump();
			u32 c = lt[i];
			const u32 m = mt[i] & 0xFF;
			if (layer[l].remap && m) {
				const float wr[3] = { (float)((c >> 16) & 0xFF) * k255, (float)((c >> 8) & 0xFF) * k255,
				                      (float)(c & 0xFF) * k255 };
				c = blend_colour(rc, wr, 3, true);
			}
			if (m >= 0x80)
				orig[i] = c;
			else if (m) {
				float w1 = (float)m * K_1_128;
				if (w1 > 1.0f)
					w1 = 1.0f;
				float w2 = 1.0f - w1;
				if (w2 < 0.0f)
					w2 = 0.0f;
				const u32 cc[2] = { c, orig[i] };
				const float ww[2] = { w1, w2 };
				orig[i] = blend_colour(cc, ww, 2, false);
			}
		}
		cblog("carbuild: composite skin: layer 0x%08lx%s", (unsigned long)layer[l].hash,
		     layer[l].remap ? " (remapped)" : "");
		free(lt);
		free(mt);
	}
	for (int m = 0; m < 4; m++)
		for (u32 j = 0; j < cnt[m] && m * 16 + j < 64; j++)
			orig[pos[m * 16 + j]] = swizzle(swatch[m]);
	u8* rgba = rgba_of(orig, n);
	free(orig);
	if (rgba)
		tex_add(ts, skinHash, rgba, w, h, texture_material(skin));
}

// ------------------------------------------------------------------ replacement tables

typedef struct {
	u32 from, to;
} Repl;

#define CAR_TABLE 0x3a

// The windows' own texture names (the solids' WINDOW_* / WINDOW2_*).
static const u32 k_win[6] = { 0x7B220DDFu, 0x1B0763A0u, 0xE7E4EF49u, 0x4CDEBFCAu, 0x60F8B13Cu, 0x0AB88F5Du };
static const u32 k_win2[6] = { 0x90E09671u, 0x13EE21F2u, 0xD689A31Bu, 0xB8F3415Cu, 0x2433DF4Eu, 0xF95D432Fu };

// GetUsedCarTextureInfo 0x8018c6d4 / SwitchSkin 0x801704bc: the car table.
static int car_table(Repl* t, const CarPart* const ride[], const char* base, u32 skinHash, u32 wheelHash) {
	char b[64];
	memset(t, 0, sizeof(Repl) * CAR_TABLE);
	snprintf(b, sizeof b, "%s_SKIN1", base);
	const u32 skin1 = cp_hash(b);
	const u32 skin = skinHash ? skinHash : skin1;
	snprintf(b, sizeof b, "%s_SKIN1B", base);
	t[0] = (Repl){ skin1, skin };
	t[1] = (Repl){ cp_hash(b), 0 };
	t[2] = (Repl){ 0xDDA11455u, skin }; // GLOBAL_SKIN1
	snprintf(b, sizeof b, "%s_BADGING", base);
	t[3] = (Repl){ cp_hash(b), cp_hash(b) }; // GetBuildRegion 0: the region's own badging
	if (ride[0x11])
		t[4] = (Repl){ hash_extend(cp_attr(ride[0x11], CP_ATTR_VINYL_NAME, 0), "_WHEEL"), wheelHash };
	t[6] = (Repl){ 0x5799E60Bu, 0xA244D489u }; // DRIVER -> DRIVER_MALE
	snprintf(b, sizeof b, "%s_TIRE", base);
	t[7] = (Repl){ cp_hash(b), 0 };
	snprintf(b, sizeof b, "%s_WHEEL_BLUR", base);
	t[8] = (Repl){ cp_hash(b), 0 };
	// The WINDOW_ and WINDOW2_ sixes -> DamagedWindowHashes[0] / DamagedWindow2Hashes[0].
	for (int i = 0; i < 6; i++) {
		t[9 + i] = (Repl){ k_win[i], cp_hash("WINDOW") };
		t[15 + i] = (Repl){ k_win2[i], cp_hash("WINDOW2") };
	}
	// 21..30 the lights, to 0; the rest unused.
	return CAR_TABLE;
}

// UpdateDecalTextures 0x801705b8: seven zones of eight.
static void decal_tables(Repl zone[7][8], const CarPart* const ride[]) {
	char dn[16];
	const u32 alpha = cp_hash("DEFAULTALPHA");
	for (int z = 0; z < 7; z++)
		for (int k = 0; k < 8; k++) {
			snprintf(dn, sizeof dn, "DUMMY_DECAL%d", k + 1);
			zone[z][k] = (Repl){ cp_hash(dn), alpha };
		}
	const u32 SIZE = cp_hash("SIZE"), SHAPE = cp_hash("SHAPE"), NAME = cp_hash("NAME");
	// PORT: retail's suffix buffer is uninitialised until a part's shape matches, and keeps the
	// last match after.
	const char* sfx = "";
	for (int z = 0x13; z <= 0x19; z++) {
		const CarPart* p = ride[z];
		if (!p || (z == 0x13 && !ride[8]) || !cp_has_attr(p, SIZE) || !cp_has_attr(p, SHAPE))
			continue;
		const u32 shape = cp_attr(p, SHAPE, 0);
		for (int k = 0; k < 8; k++) {
			const CarPart* d = ride[0x3b + (z - 0x13) * 8 + k];
			if (!d)
				continue;
			if (shape == cp_hash("SQUARE")) sfx = "_SQUARE";
			else if (shape == cp_hash("RECT")) sfx = "_RECT";
			else if (shape == cp_hash("WIDE")) sfx = "_WIDE";
			zone[z - 0x13][k].to = hash_extend(cp_attr(d, NAME, 0), sfx);
		}
	}
}

// The ctor's WINDOW_ and WINDOW2_ sixes (CarRenderInfo +0x79c / +0x7fc, 0x10 apart), in
// BreakableCarItems' window order: front, rear, left front, left rear, right front, right rear.
static u8 window_tag(u32 h) {
	for (int i = 0; i < 6; i++) {
		if (h == k_win[i])
			return (u8)(1 + i);
		if (h == k_win2[i])
			return (u8)(7 + i);
	}
	return 0;
}

// eModel::ApplyReplacementTextureTable: the first entry from `h` with a `to`.
static u32 apply_table(const Repl* t, int n, u32 h, bool* replaced) {
	for (int i = 0; i < n; i++)
		if (t[i].from == h && t[i].to) {
			*replaced = true;
			return t[i].to;
		}
	*replaced = false;
	return h;
}

// ------------------------------------------------------------------ assembly

typedef struct {
	const Solid* s;
	bool hasMtx;
	double m[16];
	const Repl* table;
	int ntable;
	u32 matFrom[3], matTo[3];
	int nmat;
	char label[48];
} Part;

#define MAX_PARTS 64

static void mat_identity(double* m) {
	memset(m, 0, 16 * sizeof(double));
	m[0] = m[5] = m[10] = m[15] = 1.0;
}

static void mat_mul(const double* a, const double* b, double* r) {
	double t[16];
	for (int i = 0; i < 4; i++)
		for (int j = 0; j < 4; j++)
			t[i * 4 + j] = a[i * 4] * b[j] + a[i * 4 + 1] * b[4 + j] + a[i * 4 + 2] * b[8 + j] + a[i * 4 + 3] * b[12 + j];
	memcpy(r, t, sizeof t);
}

static void mat_translate(double* m, double x, double y, double z) {
	mat_identity(m);
	m[12] = x;
	m[13] = y;
	m[14] = z;
}

static void mat_scale(double* m, double x, double y, double z) {
	mat_identity(m);
	m[0] = x;
	m[5] = y;
	m[10] = z;
}

// The B / C term (car_pack.side_shift).
static double side_shift(double y, double half) {
	return y >= 0 ? -(y - half) : -(y + half);
}

static const u8* marker_find(const Solid* s, u32 h, u32 after) {
	for (u32 i = after; i < s->nmark; i++)
		if (rd32(s->mark + i * MARKER_STRIDE) == h)
			return s->mark + i * MARKER_STRIDE;
	return NULL;
}

static void marker_matrix(const u8* rec, double* m) {
	for (int i = 0; i < 16; i++)
		m[i] = rdf(rec + 0x10 + 4 * i);
}

// ------------------------------------------------------------------ the .nfsc writer

#define FMT_RGB565 0
#define FMT_RGBA8  2

static const u8* morton_tile(void) {
	static u8 t[64];
	static bool init;
	if (!init) {
		for (int i = 0; i < 64; i++) {
			const int x = (i & 1) | ((i >> 1) & 2) | ((i >> 2) & 4);
			const int y = ((i >> 1) & 1) | ((i >> 2) & 2) | ((i >> 3) & 4);
			t[y * 8 + x] = (u8)i;
		}
		init = true;
	}
	return t;
}

// scene_pack.encode_texture (rgba8): PICA200 8x8 tiles, RGB565 when opaque, else RGBA8.
static void encode_level(Buf* b, const u8* img, u16 w, u16 h, bool opaque) {
	const u8* tile = morton_tile();
	const u32 n = (u32)w * h, bpp = opaque ? 2 : 4;
	u8* out = (u8*)calloc(n, bpp);
	if (!out) {
		b->bad = true;
		return;
	}
	for (u32 y = 0; y < h; y++) {
		if ((y & 31) == 0)
			pump();
		for (u32 x = 0; x < w; x++) {
			const u32 dst = ((y >> 3) * (w / 8) + (x >> 3)) * 64 + tile[(y & 7) * 8 + (x & 7)];
			const u8* p = img + (y * w + x) * 4;
			if (dst >= n)
				continue;
			if (opaque) {
				const u16 v = (u16)(((p[0] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[2] >> 3));
				out[dst * 2] = (u8)v;
				out[dst * 2 + 1] = (u8)(v >> 8);
			} else {
				out[dst * 4] = p[3];
				out[dst * 4 + 1] = p[2];
				out[dst * 4 + 2] = p[1];
				out[dst * 4 + 3] = p[0];
			}
		}
	}
	buf_put(b, out, n * bpp);
	free(out);
}

// scene_pack.encode_texture_chain: level 0 and every mip to 8, one format for all.
static u16 encode_chain(Buf* b, const Tex* t) {
	bool opaque = true;
	for (u32 i = 0; i < (u32)t->w * t->h; i++)
		if (t->rgba[i * 4 + 3] != 255) {
			opaque = false;
			break;
		}
	encode_level(b, t->rgba, t->w, t->h, opaque);
	int maxlvl = 0;
	for (u32 m = t->w < t->h ? t->w : t->h; m > 8; m >>= 1)
		maxlvl++;
	u16 w = t->w, h = t->h;
	u8* cur = (u8*)malloc((size_t)w * h * 4);
	if (!cur) {
		b->bad = true;
		return 0;
	}
	memcpy(cur, t->rgba, (size_t)w * h * 4);
	for (int l = 0; l < maxlvl && cur; l++) {
		cur = box_downscale(cur, &w, &h, (w > h ? w : h) / 2);
		if (cur)
			encode_level(b, cur, w, h, opaque);
	}
	free(cur);
	return (u16)((opaque ? FMT_RGB565 : FMT_RGBA8) | (maxlvl << 8));
}

typedef struct {
	u32 first, count;
	s32 ti;
	u32 flags;
} Batch;

typedef struct {
	float v[8];
} Vert;

typedef struct {
	const Tex* tex[MAX_TEX];
	u32 hash[MAX_TEX];
	int n;
} TexList;

// NFSUG-3DS: a texture entry whose pixels are in another model (a lower LOD's, in its LOD A
// model's): blob offset NFSC_SHARED, read by model3d_load_mem_shared.
#define NFSC_SHARED 0xFFFFFFFFu

static bool in_list(const TexList* l, u32 hash) {
	for (int i = 0; l && i < l->n; i++)
		if (l->hash[i] == hash)
			return true;
	return false;
}

// scene_pack.pack_nfsc. NFSUG-3DS: `share` (NULL: none) lists the textures left to another model.
static bool pack_nfsc(CarBlob* out, const TexList* tl, const Tex* const* texs, int ntexOverride,
                      const Batch* bat, u32 nbat, const Vert* v, u32 nv, const u16* idx, u32 ni,
                      const float bbmin[3], const float bbmax[3], u32 shading, const u8* matOverride,
                      const TexList* share) {
	Buf body = { 0 }, blob = { 0 };
	const int nt = tl ? tl->n : ntexOverride;
	u32* offs = (u32*)malloc(sizeof(u32) * (nt + 1));
	u16* fmts = (u16*)malloc(sizeof(u16) * (nt + 1));
	if (!offs || !fmts) {
		free(offs);
		free(fmts);
		return false;
	}
	for (int i = 0; i < nt; i++) {
		const Tex* t = tl ? tl->tex[i] : texs[i];
		if (in_list(share, t->hash)) {
			offs[i] = NFSC_SHARED;
			fmts[i] = 0;
			continue;
		}
		offs[i] = blob.n;
		fmts[i] = encode_chain(&blob, t);
	}
	for (int i = 0; i < nt; i++) {
		const Tex* t = tl ? tl->tex[i] : texs[i];
		buf_u32(&body, t->hash);
		buf_u16(&body, t->w);
		buf_u16(&body, t->h);
		buf_u16(&body, fmts[i]);
		buf_u16(&body, matOverride ? matOverride[i] : t->mat);
		buf_u32(&body, offs[i]);
	}
	free(offs);
	free(fmts);
	for (u32 i = 0; i < nbat; i++) {
		buf_u32(&body, bat[i].first);
		buf_u32(&body, bat[i].count);
		buf_u32(&body, (u32)bat[i].ti);
		buf_u32(&body, bat[i].flags);
	}
	for (u32 i = 0; i < nv; i++)
		for (int k = 0; k < 8; k++)
			buf_f32(&body, v[i].v[k]);
	for (u32 i = 0; i < ni; i++)
		buf_u16(&body, idx[i]);
	if (ni & 1)
		buf_u16(&body, 0);
	const u32 texOff = 0x40 + body.n;
	buf_put(&body, blob.p, blob.n);
	Buf o = { 0 };
	buf_put(&o, "NFSC", 4);
	buf_u32(&o, 3);
	buf_u32(&o, (u32)nt);
	buf_u32(&o, nbat);
	buf_u32(&o, nv);
	buf_u32(&o, ni);
	for (int k = 0; k < 3; k++)
		buf_f32(&o, bbmin[k]);
	for (int k = 0; k < 3; k++)
		buf_f32(&o, bbmax[k]);
	buf_u32(&o, texOff);
	buf_u32(&o, blob.n);
	buf_u32(&o, shading);
	buf_u32(&o, 0);
	buf_put(&o, body.p, body.n);
	const bool ok = !o.bad && !body.bad && !blob.bad;
	free(body.p);
	free(blob.p);
	if (!ok) {
		free(o.p);
		return false;
	}
	out->data = o.p;
	out->len = o.n;
	return true;
}

// car_pack.build: the parts' solids as one lit .nfsc. NFSUG-3DS: `share` as pack_nfsc's; the
// textures it used go to `used` (NULL: not wanted).
static bool build_model(CarBlob* out, const Part* parts, int np, TexSet* ts, const char* what,
                        const TexList* share, TexList* used, CarBlob* tagsOut) {
	const u32 DEFAULTALPHA = cp_hash("DEFAULTALPHA");
	Vert* v = NULL;
	u16* idx = NULL;
	Batch* bat = NULL;
	u8* tags = NULL;  // NFSUG-3DS: each batch's window tag (window_tag), for tagsOut
	bool anyTag = false;
	u32 nv = 0, ni = 0, nb = 0, capv = 0, capi = 0, capb = 0, dropped = 0, unresolved = 0;
	TexList tl;
	tl.n = 0;
	double bbmin[3] = { 1e30, 1e30, 1e30 }, bbmax[3] = { -1e30, -1e30, -1e30 };
	bool ok = true;
	for (int pi = 0; pi < np && ok; pi++) {
		pump();
		const Part* P = &parts[pi];
		const Solid* s = P->s;
		if (!s->mesh)
			continue;
		// The subsets left after the table (DEFAULTALPHA draws nothing).
		u32* texOf = (u32*)malloc(sizeof(u32) * (s->ntex + 1));
		if (!texOf) {
			ok = false;
			break;
		}
		for (u32 t = 0; t < s->ntex; t++) {
			bool rep;
			const u32 h = rd32(s->tex + t * 8);
			const u32 to = P->table ? apply_table(P->table, P->ntable, h, &rep) : h;
			// GetTextureInfo(to, 1, 0): DefaultTextureInfo (DEFAULTALPHA) when no pack holds it, the
			// solid's own textures as much as the table's (FixTextureTable).
			(void)rep;
			texOf[t] = !tex_get(ts, to) && !tex_entry(ts, to) ? DEFAULTALPHA : to;
		}
		u32 keep = 0;
		for (u32 k = 0; k < s->nsub; k++) {
			const u32 slot = rd32(s->sub + k * SUBSET_STRIDE + 0x1c);
			if (slot < s->ntex && texOf[slot] == DEFAULTALPHA)
				dropped++;
			else
				keep++;
		}
		if (!keep) {
			free(texOf);
			continue;
		}
		const u32 base = nv, ibase = ni;
		if (nv + s->nvert > 65535) {
			cblog("carbuild: %s: too many vertices for u16 indices", what);
			free(texOf);
			ok = false;
			break;
		}
		if (nv + s->nvert > capv) {
			capv = (nv + s->nvert) * 2;
			Vert* q = (Vert*)realloc(v, sizeof(Vert) * capv);
			if (!q) { free(texOf); ok = false; break; }
			v = q;
		}
		if (ni + s->nidx > capi) {
			capi = (ni + s->nidx) * 2;
			u16* q = (u16*)realloc(idx, sizeof(u16) * capi);
			if (!q) { free(texOf); ok = false; break; }
			idx = q;
		}
		if (nb + keep > capb) {
			capb = (nb + keep) * 2 + 16;
			Batch* q = (Batch*)realloc(bat, sizeof(Batch) * capb);
			if (!q) { free(texOf); ok = false; break; }
			bat = q;
			u8* qt = (u8*)realloc(tags, capb);
			if (!qt) { free(texOf); ok = false; break; }
			tags = qt;
		}
		double nm[16];
		if (P->hasMtx) {
			// Normals through the inverse transpose of the 3x3 (row vectors), from the cofactors.
			const double* a = P->m;
			const double a00 = a[0], a01 = a[1], a02 = a[2], a10 = a[4], a11 = a[5], a12 = a[6];
			const double a20 = a[8], a21 = a[9], a22 = a[10];
			const double c00 = a11 * a22 - a12 * a21, c01 = a12 * a20 - a10 * a22, c02 = a10 * a21 - a11 * a20;
			const double c10 = a02 * a21 - a01 * a22, c11 = a00 * a22 - a02 * a20, c12 = a01 * a20 - a00 * a21;
			const double c20 = a01 * a12 - a02 * a11, c21 = a02 * a10 - a00 * a12, c22 = a00 * a11 - a01 * a10;
			const double det = a00 * c00 + a01 * c01 + a02 * c02;
			mat_identity(nm);
			nm[0] = c00 / det; nm[1] = c01 / det; nm[2] = c02 / det;
			nm[4] = c10 / det; nm[5] = c11 / det; nm[6] = c12 / det;
			nm[8] = c20 / det; nm[9] = c21 / det; nm[10] = c22 / det;
		}
		for (u32 i = 0; i < s->nvert; i++) {
			if ((i & 0x3ff) == 0)
				pump();
			const u8* q = s->vert + i * VERTEX_STRIDE;
			double x = rdf(q), y = rdf(q + 4), z = rdf(q + 8), nx = rdf(q + 12), ny = rdf(q + 16), nz = rdf(q + 20);
			const double u = rdf(q + 28), vv = rdf(q + 32);
			if (P->hasMtx) {
				const double* m = P->m;
				const double X = x * m[0] + y * m[4] + z * m[8] + 1.0 * m[12];
				const double Y = x * m[1] + y * m[5] + z * m[9] + 1.0 * m[13];
				const double Z = x * m[2] + y * m[6] + z * m[10] + 1.0 * m[14];
				const double NX = nx * nm[0] + ny * nm[4] + nz * nm[8] + 0.0 * nm[12];
				const double NY = nx * nm[1] + ny * nm[5] + nz * nm[9] + 0.0 * nm[13];
				const double NZ = nx * nm[2] + ny * nm[6] + nz * nm[10] + 0.0 * nm[14];
				double nl = sqrt(NX * NX + NY * NY + NZ * NZ);
				if (nl == 0.0)
					nl = 1.0;
				x = X; y = Y; z = Z;
				nx = NX / nl; ny = NY / nl; nz = NZ / nl;
			}
			const double c[3] = { x, y, z };
			for (int k = 0; k < 3; k++) {
				if (c[k] < bbmin[k]) bbmin[k] = c[k];
				if (c[k] > bbmax[k]) bbmax[k] = c[k];
			}
			Vert* o = &v[nv + i];
			o->v[0] = (float)x; o->v[1] = (float)y; o->v[2] = (float)z;
			o->v[3] = (float)nx; o->v[4] = (float)ny; o->v[5] = (float)nz;
			o->v[6] = (float)u; o->v[7] = (float)-vv;
		}
		nv += s->nvert;
		for (u32 i = 0; i < s->nidx; i++)
			idx[ni + i] = (u16)((s->idx[2 * i] | (s->idx[2 * i + 1] << 8)) + base);
		ni += s->nidx;
		for (u32 k = 0; k < s->nsub; k++) {
			const u8* q = s->sub + k * SUBSET_STRIDE;
			const u32 first = rd32(q + 0x34), count = rd32(q + 0x0c), slot = rd32(q + 0x1c);
			const u32 flags = rd32(q + 0x38), mslot = rd32(q + 0x20);
			const u32 th = slot < s->ntex ? texOf[slot] : 0;
			if (th == DEFAULTALPHA && slot < s->ntex)
				continue;
			u32 mat = mslot < s->nmat ? rd32(s->mat + mslot * 8) : 0;
			for (int r = 0; r < P->nmat; r++)
				if (mat == P->matFrom[r]) {
					mat = P->matTo[r];
					break;
				}
			s32 ti = -1;
			const Tex* t = th ? tex_get(ts, th) : NULL;
			if (t) {
				int j = 0;
				while (j < tl.n && tl.hash[j] != th)
					j++;
				if (j == tl.n) {
					if (tl.n == MAX_TEX) { ok = false; break; }
					tl.hash[tl.n] = th;
					tl.tex[tl.n++] = t;
				}
				ti = j;
			} else if (th) {
				unresolved++;
				cblog("  texture 0x%08lx does not decode (%s) -- its batches are not drawn", (unsigned long)th,
				     P->label);
			}
			const u32 packed = ((u32)ti & 0xFFFF) | ((flags & 0xFFFF) << 16);
			tags[nb] = slot < s->ntex ? window_tag(rd32(s->tex + slot * 8)) : 0;
			anyTag |= tags[nb] != 0;
			bat[nb++] = (Batch){ ibase + first, count, (s32)packed, mat };
		}
		free(texOf);
	}
	float fmin[3], fmax[3];
	for (int k = 0; k < 3; k++) {
		fmin[k] = (float)bbmin[k];
		fmax[k] = (float)bbmax[k];
	}
	if (ok)
		ok = pack_nfsc(out, &tl, NULL, 0, bat, nb, v, nv, idx, ni, fmin, fmax, 0, NULL, share);
	if (ok && used)
		*used = tl;
	if (ok)
		cblog("carbuild: %s: %lu bytes, %lu verts, %lu tris, %lu batches, %d textures, %lu subsets on "
		     "DEFAULTALPHA left out", what, (unsigned long)out->len, (unsigned long)nv, (unsigned long)(ni / 3),
		     (unsigned long)nb, tl.n, (unsigned long)dropped);
	(void)unresolved;
	if (ok && tagsOut && anyTag) {
		u32 nt = 0, mask = 0;
		for (u32 i = 0; i < nb; i++)
			if (tags[i]) {
				nt++;
				mask |= 1u << tags[i];
			}
		cblog("carbuild: %s: %lu window batches (windows 0x%04lx)", what, (unsigned long)nt, (unsigned long)(mask >> 1));
		tagsOut->data = tags;
		tagsOut->len = nb;
		tags = NULL;
	}
	free(tags);
	free(v);
	free(idx);
	free(bat);
	return ok;
}

// ------------------------------------------------------------------ CarTypeInfo

#define CHUNK_CAR_TYPE_INFO 0x34600u
#define CAR_TYPE_INFO_SIZE  0xC90u

static const u8* car_type_info(const u8* d, u32 p, u32 q, const char* car) {
	u32 id, pay, size;
	while (kid(d, q, &p, &id, &pay, &size)) {
		if (id & 0x80000000u) {
			const u8* r = car_type_info(d, pay, pay + size, car);
			if (r)
				return r;
		} else if (id == CHUNK_CAR_TYPE_INFO) {
			for (u32 r = pay + size % CAR_TYPE_INFO_SIZE; r + CAR_TYPE_INFO_SIZE <= pay + size; r += CAR_TYPE_INFO_SIZE)
				if (!strncmp((const char*)d + r, car, 32))
					return d + r;
		}
	}
	return NULL;
}

// ------------------------------------------------------------------ the build

#define MAT_CARSKIN     0xD6D6080Au
#define MAT_WINDSHIELD  0x471A1DCAu
#define MAT_EXHAUST_TIP 0x3B3A1F8Du
#define MAT_MAGSILVER   0x22719FA9u
#define MAT_MAGCHROME   0xFD102A92u
#define ATTR_LIGHTMAT   0x6BA02C05u

#define WHEEL_STANDARD_WIDTH 0.184
#define CAR_SHADOW_ELEVATION_FE 0.02f

static u32 light_material(const CarPart* p, u32 dflt) {
	return p ? cp_attr(p, ATTR_LIGHTMAT, 0) : dflt;
}

// The ctor's rim / exhaust / brake / spoiler paints: only on a part with an upgrade level.
static u32 upgrade_paint(const CarPart* part, const CarPart* paint) {
	return part && part->level && paint ? cp_attr(paint, ATTR_LIGHTMAT, 0) : 0;
}

static void part_init(Part* P, const Solid* s, const char* label) {
	memset(P, 0, sizeof *P);
	P->s = s;
	snprintf(P->label, sizeof P->label, "%s", label);
}

static void part_mat(Part* P, u32 from, u32 to) {
	if (P->nmat < 3) {
		P->matFrom[P->nmat] = from;
		P->matTo[P->nmat++] = to;
	}
}

// CarRenderInfo's ctor for CarDamage (cardamage.h): BodyDamage::SetBBox 0x8016f48c's x / y box,
// slots 0..11's LOD A boxes (eModel::GetBoundingBox: an empty model's is 0, 0, 0, and it is
// taken in too) grown by 0.1 (0x80282f30); InitSectorPositions 0x8019ce14 over slots 0..29's LOD A
// markers (a later one wins), each breakable's row 3 x / y. Runtime only: no file carries it.
static void damage_setup(CarBuild* out, SolidSet* ss, const CarPart* const ride[]) {
	float mn[2] = { 3.4e38f, 3.4e38f }, mx[2] = { -3.4e38f, -3.4e38f };
	for (int slot = 0; slot <= 11; slot++) {
		if (!ride[slot])
			continue;
		const Solid* s = part_model(ss, ride[slot]);
		for (int k = 0; k < 2; k++) {
			const float a = s ? s->bbmin[k] : 0.0f, b = s ? s->bbmax[k] : 0.0f;
			if (a < mn[k]) mn[k] = a;
			if (b > mx[k]) mx[k] = b;
		}
	}
	out->dmgBox[0] = mn[0] - 0.1f;
	out->dmgBox[1] = mn[1] - 0.1f;
	out->dmgBox[2] = mx[0] + 0.1f;
	out->dmgBox[3] = mx[1] + 0.1f;
	out->dmgHave = 0;
	for (int slot = 0; slot < 30; slot++) {
		const Solid* s = part_model(ss, ride[slot]);
		if (!s)
			continue;
		for (u32 i = 0; i < s->nmark; i++) {
			const u8* r = s->mark + i * MARKER_STRIDE;
			for (int k = 0; k < CARDMG_ITEMS; k++)
				if (rd32(r) == cardamage_marker_hash[k]) {
					out->dmgMark[k][0] = rdf(r + 0x40);
					out->dmgMark[k][1] = rdf(r + 0x44);
					out->dmgHave |= (u16)(1u << k);
					break;
				}
		}
	}
	cblog("carbuild: damage box %.2f..%.2f x %.2f..%.2f, breakables 0x%04x", (double)out->dmgBox[0],
	      (double)out->dmgBox[2], (double)out->dmgBox[1], (double)out->dmgBox[3], out->dmgHave);
}

static bool write_flares(CarBlob* out, SolidSet* ss, const CarPart* const ride[]) {
	struct { const char* name; u32 type; float inten; } kinds[5] = {
		{ "LEFT_HEADLIGHT", 0, 1.0f }, { "RIGHT_HEADLIGHT", 0, 1.0f }, { "LEFT_BRAKELIGHT", 1, 0.7f },
		{ "RIGHT_BRAKELIGHT", 1, 0.7f }, { "CENTRE_BRAKELIGHT", 1, 0.7f } };
	const Solid* body = part_model(ss, ride[5]);
	float pivot[3] = { 0, 0, 0 };
	if (body)
		for (int i = 0; i < 3; i++)
			pivot[i] = body->matrix[12 + i];
	Buf b = { 0 }, recs = { 0 };
	u32 n = 0;
	for (int slot = 0; slot < 30; slot++) {
		const Solid* s = part_model(ss, ride[slot]);
		if (!s)
			continue;
		for (u32 i = 0; i < s->nmark; i++) {
			const u8* r = s->mark + i * MARKER_STRIDE;
			const u32 mh = rd32(r);
			for (int k = 0; k < 5; k++)
				if (mh == cp_hash(kinds[k].name)) {
					buf_u32(&recs, kinds[k].type);
					buf_u32(&recs, 0);
					buf_f32(&recs, kinds[k].inten);
					for (int j = 0; j < 3; j++)
						buf_f32(&recs, rdf(r + 0x10 + 4 * (12 + j)) - pivot[j]);
					for (int j = 0; j < 3; j++)
						buf_f32(&recs, rdf(r + 0x10 + 4 * (8 + j)));
					n++;
					break;
				}
		}
	}
	buf_put(&b, "NFSF", 4);
	buf_u32(&b, 1);
	buf_u32(&b, n);
	buf_u32(&b, 0);
	buf_put(&b, recs.p, recs.n);
	free(recs.p);
	if (b.bad || recs.bad) {
		free(b.p);
		return false;
	}
	out->data = b.p;
	out->len = b.n;
	cblog("carbuild: %lu light flares", (unsigned long)n);
	return true;
}

// CarRenderInfo::Render's simple grid (0x80173374..0x80173d10) under texture `t`, whose
// RenderingOrder the ctor forces to `order` (0x8016f3f0..0x8016f450: the shadow 2, the neon 4).
static bool write_grid(CarBlob* out, SolidSet* ss, const Tex* t, const CarPart* const ride[], int order,
                       const char* what) {
	// The ctor's box (0x8016f040): the LOD-A boxes of part slots 0..11, a part without a solid
	// counting as (0,0,0); each side pushed out 0.1.
	float lo[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, hi[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
	for (int slot = 0; slot < 12; slot++) {
		if (!ride[slot])
			continue;
		const Solid* s = part_model(ss, ride[slot]);
		for (int i = 0; i < 3; i++) {
			const float mn = s ? s->bbmin[i] : 0.0f, mx = s ? s->bbmax[i] : 0.0f;
			if (mn < lo[i]) lo[i] = mn;
			if (mx > hi[i]) hi[i] = mx;
		}
	}
	for (int i = 0; i < 3; i++) {
		lo[i] -= 0.1f;
		hi[i] += 0.1f;
	}
	const float x0 = 1.115f * lo[0], x1 = 1.115f * hi[0], y0 = 1.0f * lo[1], y1 = 1.0f * hi[1];
	const float grey = (float)(64.0 / 255.0);
	Vert v[16];
	for (int i = 0; i < 4; i++)
		for (int j = 0; j < 4; j++) {
			const int k = 4 * i + j;
			const float z = CAR_SHADOW_ELEVATION_FE + (((k ^ (k >> 1)) & 5) == 5 ? 0.08f : 0.0f);
			Vert* o = &v[k];
			o->v[0] = x0 + (float)j * (x1 - x0) / 3.0f;
			o->v[1] = y0 + (float)i * (y1 - y0) / 3.0f;
			o->v[2] = z;
			o->v[3] = o->v[4] = o->v[5] = grey;
			o->v[6] = (float)j / 3.0f;
			o->v[7] = -((float)i / 3.0f);
		}
	u16 idx[54];
	int ni = 0;
	for (int row = 0; row < 3; row++) {
		u16 strip[8];
		for (int j = 0; j < 4; j++) {
			strip[2 * j] = (u16)(4 * row + j);
			strip[2 * j + 1] = (u16)(4 * (row + 1) + j);
		}
		for (int k = 0; k < 6; k++) {
			const u16 a = strip[k], bb = strip[k + 1], c = strip[k + 2];
			idx[ni++] = k % 2 == 0 ? a : bb;
			idx[ni++] = k % 2 == 0 ? bb : a;
			idx[ni++] = c;
		}
	}
	const u8 mat = (u8)((t->mat & ~(7 << 5)) | (order << 5));
	const Batch bat = { 0, (u32)ni, 0, 0 };
	const float bmin[3] = { x0, y0, CAR_SHADOW_ELEVATION_FE };
	const float bmax[3] = { x1, y1, CAR_SHADOW_ELEVATION_FE + 0.08f };
	const Tex* tt[1] = { t };
	if (!pack_nfsc(out, NULL, tt, 1, &bat, 1, v, 16, idx, (u32)ni, bmin, bmax, 1, &mat, NULL))
		return false;
	cblog("carbuild: %s: grid x %.3f..%.3f, y %.3f..%.3f, mat 0x%02x", what, x0, x1, y0, y1, mat);
	return true;
}

static bool write_shadow(CarBlob* out, SolidSet* ss, TexSet* ts, const CarPart* const ride[], const char* base) {
	char b[64];
	snprintf(b, sizeof b, "%s_SHADOWFE", base);
	const u32 th = cp_hash(b);
	const Tex* t = part_model(ss, ride[5]) ? tex_get(ts, th) : NULL;
	if (!t) {
		cblog("carbuild: no shadow (BODY model %s, %s %s)", part_model(ss, ride[5]) ? "yes" : "no", b,
		     tex_get(ts, th) ? "yes" : "no");
		return true;
	}
	return write_grid(out, ss, t, ride, 2, "shadow");
}

// The neon (the ctor, 0x8016f244..0x8016f3d8): texture "%s_NEON" (GetTextureInfo(hash, 1, 0):
// DEFAULTALPHA, which draws nothing, when missing) on Render's grid as its second layer, and the
// neon part's (slot 0x74) applied attributes RED, GREEN, BLUE, ALPHA (+0x4c0..0x4c6) and RED2 -
// RED .. ALPHA2 - ALPHA (+0x4c8..0x4ce), all 0 without a part. Render colours it each frame
// (miniworld.c neon_colour). Built only when the car has a BODY model (Render's 0x80173378 gate)
// and a neon part; PORT: the 3DS leaves the grid out when the texture is missing or every
// attribute is 0 (No Neon: the alpha stays 0, so Render skips the layer every frame).
static bool write_neon(CarBlob* out, s16 attr[8], SolidSet* ss, TexSet* ts, const CarPart* const ride[],
                       const char* base) {
	static const char* const kNames[8] = { "RED", "GREEN", "BLUE", "ALPHA", "RED2", "GREEN2", "BLUE2", "ALPHA2" };
	const CarPart* neon = ride[0x74];
	u8 c[8] = { 0 };
	for (int i = 0; neon && i < 8; i++)
		c[i] = (u8)cp_attr(neon, cp_hash(kNames[i]), 0); // GetAppliedAttributeIParam, low byte
	for (int i = 0; i < 4; i++) {
		attr[i] = c[i];
		attr[4 + i] = (s16)(c[4 + i] - c[i]);
	}
	char b[64];
	snprintf(b, sizeof b, "%s_NEON", base);
	const Tex* t = tex_get(ts, cp_hash(b));
	bool any = false;
	for (int i = 0; i < 8; i++)
		any = any || c[i];
	if (!neon || !part_model(ss, ride[5]) || !t || !any) {
		cblog("carbuild: no neon (part %s%s, BODY model %s, %s %s)", neon ? cp_name(neon) : "none",
		     neon && !any ? ", colour 0" : "", part_model(ss, ride[5]) ? "yes" : "no", b,
		     t ? "yes" : "no (DEFAULTALPHA)");
		return true;
	}
	cblog("carbuild: neon %s: RGBA %d %d %d %d, pulse %+d %+d %+d %+d", cp_name(neon), attr[0], attr[1], attr[2],
	     attr[3], attr[4], attr[5], attr[6], attr[7]);
	return write_grid(out, ss, t, ride, 4, "neon");
}

static bool write_wheel_table(CarBlob* out, const float tbl[][5], int n) {
	Buf b = { 0 };
	buf_put(&b, "NFSW", 4);
	buf_u32(&b, 1);
	buf_u32(&b, (u32)n);
	for (int i = 0; i < n; i++) {
		buf_u32(&b, (u32)tbl[i][0]);
		for (int k = 1; k < 5; k++)
			buf_f32(&b, tbl[i][k]);
	}
	if (b.bad) {
		free(b.p);
		return false;
	}
	out->data = b.p;
	out->len = b.n;
	return true;
}

void carbuild_free(CarBuild* b) {
	free(b->body.data);
	free(b->wheel.data);
	free(b->shadow.data);
	free(b->neon.data);
	free(b->flares.data);
	free(b->wheels.data);
	free(b->cv.data);
	free(b->bodyTags.data);
	for (int i = 0; i < 3; i++) {
		free(b->lodBody[i].data);
		free(b->lodWheel[i].data);
		free(b->lodBodyTags[i].data);
	}
	memset(b, 0, sizeof *b);
}

bool carbuild_build(const char* gameDir, const char* car, const CarPart* const rideIn[CP_NUM_SLOTS],
                    u32 skinHash, u32 wheelHash, const u8* globalB, u32 globalBLen, int maxTex,
                    CarBuild* out) {
	return carbuild_build_preview(gameDir, car, rideIn, NULL, skinHash, wheelHash, globalB, globalBLen,
	                              maxTex, out);
}

bool carbuild_build_preview(const char* gameDir, const char* car, const CarPart* const rideIn[CP_NUM_SLOTS],
                            const CarPart* preview,
                    u32 skinHash, u32 wheelHash, const u8* globalB, u32 globalBLen, int maxTex,
                    CarBuild* out) {
	memset(out, 0, sizeof *out);
	const u8* cti = car_type_info(globalB, 0, globalBLen, car);
	if (!cti) {
		cblog("carbuild: GLOBALB has no CarTypeInfo %s", car);
		return false;
	}
	char name[33], base[33];
	memcpy(name, cti, 32);
	name[32] = 0;
	memcpy(base, cti + 0x20, 32);
	base[32] = 0;
	const u32 carHash = cp_hash(base); // GetCarPart(CarType): bStringHash(CarTypeInfo +0x20)
	const CarPart* ride[CP_NUM_SLOTS];
	memcpy(ride, rideIn, sizeof ride);
	u8 en[CP_NUM_SLOTS];
	cp_update_parts_enabled(name, carHash, ride, preview, en);

	static SolidSet ss;
	static TexSet ts;
	memset(&ss, 0, sizeof ss);
	memset(&ts, 0, sizeof ts);
	ts.maxTex = maxTex;
	char p[256];
	static const char* const shared[4] = { "WHEELS", "BRAKES", "EXHAUST", "PLATES" };
	snprintf(p, sizeof p, "%s/CARS/%s/GEOMETRY.BIN", gameDir, base);
	bool ok = geo_open(&ss.geo[ss.ngeo], p);
	if (ok) {
		geo_read_cv(&ss.geo[ss.ngeo], &out->cv);
		if (!out->cv.data)
			cblog("carbuild: %s has no collision volumes chunk", p);
		ss.ngeo++;
	} else
		cblog("carbuild: %s missing or has no solid index", p);
	for (int i = 0; i < 4 && ok; i++) {
		snprintf(p, sizeof p, "%s/CARS/%s/GEOMETRY.BIN", gameDir, shared[i]);
		if (geo_open(&ss.geo[ss.ngeo], p))
			ss.ngeo++;
		else
			cblog("carbuild: %s missing", p);
	}
	// The texture packs, first found first: the car's, its vinyls, the shared CARS one, the part
	// sets', GLOBALB's.
	const char* tp[8];
	char tpb[8][160];
	int ntp = 0;
	snprintf(tpb[ntp], sizeof tpb[0], "%s/CARS/%s/TEXTURES.BIN", gameDir, base); tp[ntp] = tpb[ntp]; ntp++;
	snprintf(tpb[ntp], sizeof tpb[0], "%s/CARS/%s/VINYLS.BIN", gameDir, base); tp[ntp] = tpb[ntp]; ntp++;
	snprintf(tpb[ntp], sizeof tpb[0], "%s/CARS/TEXTURES.BIN", gameDir); tp[ntp] = tpb[ntp]; ntp++;
	for (int i = 0; i < 4; i++) {
		snprintf(tpb[ntp], sizeof tpb[0], "%s/CARS/%s/TEXTURES.BIN", gameDir, shared[i]);
		tp[ntp] = tpb[ntp];
		ntp++;
	}
	for (int i = 0; i < ntp && ok; i++) {
		if (texpack_load(tp[i], &ts.packs[ts.npacks]))
			cblog("carbuild: %s: %d textures", tp[i], ts.packs[ts.npacks++].count);
		else {
			// The BRAKES / EXHAUST / PLATES packs are 4616-byte TPKs with no textures in retail;
			// tell that apart from a file left off the card.
			FILE* f = fopen(tp[i], "rb");
			cblog(f ? "carbuild: %s: no textures (empty in retail)" : "carbuild: %s missing", tp[i]);
			if (f)
				fclose(f);
		}
	}
	if (ok && texpack_load_mem(globalB, globalBLen, &ts.packs[ts.npacks]))
		ts.npacks++;

	Part* parts = ok ? (Part*)calloc(MAX_PARTS, sizeof(Part)) : NULL;
	int np = 0;
	ok = ok && parts;
	Part wheelPart;
	bool haveWheel = false;
	float tbl[4][5];
	int ntbl = 0;
	if (ok) {
		composite_skin(&ts, ride, skinHash, wheelHash, base);
		static Repl ctab[CAR_TABLE], zone[7][8], brakeL[2], brakeR[2];
		car_table(ctab, ride, base, skinHash, wheelHash);
		decal_tables(zone, ride);
		const u32 skin = ctab[0].to;
		brakeL[0] = (Repl){ 0x17F9F794u, 0x85E9C79Eu }; // BRAKE_GLOBAL -> BRAKE_GLOBAL_LEFT
		brakeR[0] = (Repl){ 0x17F9F794u, 0x17F9F794u };
		brakeL[1] = brakeR[1] = (Repl){ 0xDDA11455u, skin };
		// The ctor's light materials.
		const u32 paint = light_material(ride[0x1e], 0);
		const u32 tint = light_material(ride[0x73], MAT_WINDSHIELD);
		const u32 rimPaint = upgrade_paint(ride[0x11], ride[0x29]);
		const u32 exhaustPaint = upgrade_paint(ride[0xf], ride[0x28]);
		const u32 brakePaint = upgrade_paint(ride[0x10], ride[0x27]);
		const u32 spoilerPaint = upgrade_paint(ride[0xb], ride[0x26]);
		cblog("carbuild: %s (%s): paint 0x%08lx, tint 0x%08lx, rim 0x%08lx, exhaust 0x%08lx, brake 0x%08lx, "
		     "spoiler 0x%08lx", name, base, (unsigned long)paint, (unsigned long)tint, (unsigned long)rimPaint,
		     (unsigned long)exhaustPaint, (unsigned long)brakePaint, (unsigned long)spoilerPaint);
		// NFSUG-3DS: one pass per LOD (carbuild_set_lods). Render (0x80171cdc) draws the body's
		// slots at the body LOD; the mirrors and the exhausts only at A / B, the plate at A..C,
		// the brakes at A / B (their LOD B model in game, LOD A in the front end), the wheel at
		// LOD min(lod, 2) and none at D. The exhausts and the plate are always their LOD A
		// models, at the markers of the LOD A body (the ctor's marker lists). The front end
		// (one LOD) is the pass car_pack.py makes.
		const bool race = s_lods > 1;
		static const char* const bodyWhat[4] = { "body", "body B", "body C", "body D" };
		static const char* const wheelWhat[3] = { "wheel", "wheel B", "wheel C" };
		static TexList bodyTex, wheelTex; // the LOD A models' textures, which the others share
		const Solid* body[30];
		int nbody = 0;
		const bool wide = ride[6] != NULL;
		const Solid* wheel = part_model(&ss, ride[0x11]);
		const Solid* brake = race ? part_model_lod(&ss, ride[0x10], 1) : part_model(&ss, ride[0x10]);
		double brakeY = 0;
		bool haveBrakeY = false;
		for (int L = 0; L < s_lods && ok; L++) {
			np = 0;
			// Render's body loop: slots 0..0x1d, not 0xf..0x12; the mirrors whether enabled or not.
			for (int slot = 0; slot < 0x1e; slot++) {
				if (slot >= 0xf && slot <= 0x12)
					continue;
				const bool mirror = slot == 3 || slot == 4;
				if (!mirror && !en[slot])
					continue;
				if (mirror && race && L > 1)
					continue;
				const Solid* s = part_model_lod(&ss, ride[slot], L);
				if (!s)
					continue;
				char lb[48];
				snprintf(lb, sizeof lb, "%d %s", slot, s->name);
				Part* P = &parts[np++];
				part_init(P, s, lb);
				if (slot >= 0x13) {
					P->table = zone[slot > 0x19 ? slot - 0x17 : slot - 0x13];
					P->ntable = 8;
				} else {
					P->table = ctab;
					P->ntable = CAR_TABLE;
				}
				part_mat(P, MAT_CARSKIN, slot == 0xb && spoilerPaint ? spoilerPaint : paint);
				if (!mirror)
					part_mat(P, MAT_WINDSHIELD, tint);
				if (L == 0)
					body[nbody++] = s;
			}
			// The exhausts and the plate: RotY(90) times the marker, at the body's markers.
			static const char* const exM[6] = { "EXHAUST", "EXHAUST_LEFT", "EXHAUST_RIGHT", "LEFT_EXHAUST",
			                                    "RIGHT_EXHAUST", "CENTRE_EXHAUST" };
			static const char* const plM[2] = { "LICENSE_PLATE_REAR", "REAR_LICENSE_PLATE" };
			for (int which = 0; which < 2; which++) {
				const int slot = which ? 0x12 : 0xf;
				if (race && L > (which ? 2 : 1))
					continue;
				const Solid* s = part_model(&ss, ride[slot]);
				if (!s)
					continue;
				for (int bi = 0; bi < nbody; bi++)
					for (u32 mi = 0; mi < body[bi]->nmark; mi++) {
						const u8* r = body[bi]->mark + mi * MARKER_STRIDE;
						const u32 mh = rd32(r);
						bool hit = false;
						for (int k = 0; k < (which ? 2 : 6); k++)
							hit = hit || mh == cp_hash(which ? plM[k] : exM[k]);
						if (!hit || np == MAX_PARTS)
							continue;
						char lb[48];
						snprintf(lb, sizeof lb, "%s %s", which ? "plate" : "exhaust", s->name);
						Part* P = &parts[np++];
						part_init(P, s, lb);
						P->table = ctab;
						P->ntable = CAR_TABLE;
						static const double roty90[16] = { 0, 0, -1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1 };
						double mm[16];
						marker_matrix(r, mm);
						mat_mul(roty90, mm, P->m);
						P->hasMtx = true;
						if (!which && exhaustPaint)
							part_mat(P, MAT_EXHAUST_TIP, exhaustPaint);
					}
			}
			// The wheels and brakes (car_pack.assemble has the matrices' derivation); the wheel
			// table from the LOD A pass.
			if (L == 0 && wheel) {
				const u8* r = marker_find(wheel, cp_hash("MARKER_BRAKE"), 0);
				if (r) {
					brakeY = rdf(r + 0x10 + 4 * 13);
					haveBrakeY = true;
				} else
					cblog("carbuild: %s has no MARKER_BRAKE -- brakes not drawn", wheel->name);
			}
			double width0 = 0;
			if (L == 0)
				out->rideHeight = rdf(cti + 0x120 + 0x10) - rdf(cti + 0x120 + 8) + CAR_SHADOW_ELEVATION_FE + 0.01f;
			for (int i = 0; i < 4 && wheel && L == 0; i++) {
				const u8* wr = cti + 0x120 + 0x30 * i;
				const double x0 = rdf(wr), z0 = rdf(wr + 8), radius = rdf(wr + 0x10);
				double width = rdf(wr + 0x14);
				if (width == 0)
					width = WHEEL_STANDARD_WIDTH;
				const double y = -(double)rdf(wr + (wide ? 0x20 : 0x1c));
				if (!haveWheel) {
					double sc[16], tr[16];
					mat_scale(sc, 1, width / WHEEL_STANDARD_WIDTH, 1);
					mat_translate(tr, 0, -width * 0.5, 0);
					part_init(&wheelPart, wheel, "wheel");
					mat_mul(sc, tr, wheelPart.m);
					wheelPart.hasMtx = true;
					wheelPart.table = ctab;
					wheelPart.ntable = CAR_TABLE;
					if (rimPaint) {
						part_mat(&wheelPart, MAT_MAGSILVER, rimPaint);
						part_mat(&wheelPart, MAT_MAGCHROME, rimPaint);
						part_mat(&wheelPart, 0x12049251u, rimPaint); // Render's third rim material
					}
					haveWheel = true;
					width0 = width;
				} else if (fabs(width - width0) > 1e-6)
					cblog("carbuild: wheel %d is %.4f wide, wheel 0 %.4f -- drawn at wheel 0's", i, width, width0);
				tbl[ntbl][0] = (i == 0 || i == 3) ? 1.0f : 0.0f;
				tbl[ntbl][1] = (float)radius;
				tbl[ntbl][2] = (float)x0;
				tbl[ntbl][3] = (float)side_shift(y, width * 0.5);
				tbl[ntbl][4] = (float)z0;
				ntbl++;
			}
			for (int i = 0; i < 4 && brake && haveBrakeY && np < MAX_PARTS && (!race || L <= 1); i++) {
				const u8* wr = cti + 0x120 + 0x30 * i;
				const double x0 = rdf(wr), z0 = rdf(wr + 8);
				double width = rdf(wr + 0x14);
				if (width == 0)
					width = WHEEL_STANDARD_WIDTH;
				const double y = -(double)rdf(wr + (wide ? 0x20 : 0x1c));
				double mir[16], t1[16], t2[16], m1[16];
				if (i == 0 || i == 3)
					mat_scale(mir, 1, -1, 1);
				else
					mat_identity(mir);
				mat_translate(t1, x0, 0, z0);
				mat_translate(t2, 0, side_shift(y, brakeY * width / WHEEL_STANDARD_WIDTH), 0);
				char lb[48];
				snprintf(lb, sizeof lb, "brake %d %s", i, brake->name);
				Part* P = &parts[np++];
				part_init(P, brake, lb);
				mat_mul(mir, t1, m1);
				mat_mul(m1, t2, P->m);
				P->hasMtx = true;
				P->table = (i == 0 || i == 3) ? brakeL : brakeR;
				P->ntable = 2;
				if (brakePaint) {
					part_mat(P, 0xA3186E2Bu, brakePaint);
					part_mat(P, 0xD6640DFFu, brakePaint); // CALIPER
				}
			}
			ok = build_model(L ? &out->lodBody[L - 1] : &out->body, parts, np, &ts, bodyWhat[L],
			                 L ? &bodyTex : NULL, race && !L ? &bodyTex : NULL,
			                 L ? &out->lodBodyTags[L - 1] : &out->bodyTags);
			const Solid* wm = L > 2 ? NULL : part_model_lod(&ss, ride[0x11], L);
			if (ok && haveWheel && wm) {
				Part wp = wheelPart;
				wp.s = wm;
				ok = build_model(L ? &out->lodWheel[L - 1] : &out->wheel, &wp, 1, &ts, wheelWhat[L],
				                 L ? &wheelTex : NULL, race && !L ? &wheelTex : NULL, NULL);
			}
		}
		if (ok)
			ok = write_flares(&out->flares, &ss, ride);
		if (ok)
			damage_setup(out, &ss, ride);
		if (ok)
			ok = write_shadow(&out->shadow, &ss, &ts, ride, base);
		if (ok)
			ok = write_neon(&out->neon, out->neonAttr, &ss, &ts, ride, base);
		if (ok && ntbl)
			ok = write_wheel_table(&out->wheels, (const float(*)[5])tbl, ntbl);
		if (!ok) // PORT: which step failed (each is out of memory or a bad model)
			cblog("carbuild: %s: a model step failed (body %s, wheel %s, flares %s, shadow %s, neon %s)", name,
			      out->body.data ? "ok" : "no", out->wheel.data ? "ok" : "no", out->flares.data ? "ok" : "no",
			      out->shadow.data ? "ok" : "no", out->neon.data ? "ok" : "no");
	}
	free(parts);
	for (int i = 0; i < ss.nsolids; i++)
		free(ss.solids[i].buf);
	for (int i = 0; i < ss.ngeo; i++)
		geo_close(&ss.geo[i]);
	for (int i = 0; i < ts.ntex; i++)
		free(ts.tex[i].rgba);
	for (int i = 0; i < ts.npacks; i++)
		texpack_free(&ts.packs[i]);
	if (!ok)
		carbuild_free(out);
	return ok;
}

// NFSUG-3DS: UpdateCarReplacementTextures 0x801709e4's damaged windows, DamagedWindowHashes
// 0x802c4278[1..3] / DamagedWindow2Hashes 0x802c4288[1..3] (WINDOW_DAMAGE0..2,
// WINDOW2_DAMAGE0..2; [0] is the WINDOW / WINDOW2 every car already has), from GLOBALB.
bool carbuild_window_textures(const u8* globalB, u32 globalBLen, int maxTex, CarBlob* out) {
	memset(out, 0, sizeof *out);
	static TexSet ts;
	memset(&ts, 0, sizeof ts);
	ts.maxTex = maxTex;
	if (!texpack_load_mem(globalB, globalBLen, &ts.packs[0]))
		return false;
	ts.npacks = 1;
	static const char* const names[CARBUILD_WINDOW_TEX] = {
		"WINDOW_DAMAGE0", "WINDOW_DAMAGE1", "WINDOW_DAMAGE2", "WINDOW2_DAMAGE0", "WINDOW2_DAMAGE1", "WINDOW2_DAMAGE2",
	};
	const Tex* texs[CARBUILD_WINDOW_TEX];
	bool ok = true;
	for (int i = 0; i < CARBUILD_WINDOW_TEX && ok; i++) {
		texs[i] = tex_get(&ts, cp_hash(names[i]));
		if (!texs[i]) {
			cblog("carbuild: GLOBALB has no %s", names[i]);
			ok = false;
		}
	}
	const float bb[3] = { 0, 0, 0 };
	if (ok)
		ok = pack_nfsc(out, NULL, texs, CARBUILD_WINDOW_TEX, NULL, 0, NULL, 0, NULL, 0, bb, bb, 0, NULL, NULL);
	for (int i = 0; i < ts.ntex; i++)
		free(ts.tex[i].rgba);
	texpack_free(&ts.packs[0]);
	return ok;
}
