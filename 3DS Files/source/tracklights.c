// tracklights -- see tracklights.h. New for NFSUG-3DS.
//
// Retail (GC Speed.elf, eLightE.cpp):
//   LoaderLightList 0x8015e82c, the 0x80135000 branch: per 0x135001 child, the eLightPack header
//   (at the child's data rounded up to 16, 0x1c bytes in the PC data: Version +0x08 must be 3;
//   NumLights +0x18); a 0x135002 child, the pack's vAABBTree (+0x0c); a 0x135003 child, its
//   NumLights eLight records of 0x60 (+0x14). LightPackList (0x803c3044) holds the packs.
//   eLight: +0x04 Type (0 ambient, 2 point, 3 spot), +0x05 AttenuationType, +0x07 Enabled (1),
//   +0x0c colour (bytes 0, 1, 2: the light's x, y, z channels), +0x10 position, +0x1c outer
//   radius, +0x20 direction (a spot's), +0x2c intensity (the ambient lights' only), +0x30 inner
//   radius, +0x34 a spot's cone (degrees x 0.5 + pi / 2 through bSin, 0x80160fa8).
//   QueryLightDatabase 0x8015fb24: per pack, vAABBTree::QueryLeaf at the point and each of the
//   leaf's lights through QueryLightHelper 0x8015f948, stopping once ten are taken; then the
//   dynamic packs. QueryLightHelper: an enabled light whose outer radius holds the point, its
//   falloff 1 inside the inner radius, else 1 - (d^2 - inner^2) / (outer^2 - inner^2); type 0
//   goes to the query's ambient colour (which elSetupLights does not read), types 2 and 3 are
//   returned with their falloff.
//   elSetupLights 0x80160c40 then turns each into a directional light from the model towards it
//   (model3d.c light_rig): colour bytes x 1.5 x the falloff; a spot's also x (dot - c) / (1 - c)
//   for c = sin(cone x 0.5 + pi/2) and dot its direction . (model - light) normalised, 0 outside.
// PORT: no vAABBTree; every light of every pack is tested at the point (the PC tracks hold a few
// hundred), in the packs' order. The tree's leaf lists only the lights reaching it, so the lights
// taken are the same unless more than ten reach the point. No dynamic light packs (the game adds
// none in a race).
#include "tracklights.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dbglog.h"

typedef struct {
	float pos[3];
	float dir[3];
	float col[3];   // the colour bytes
	float outer2, inner2;
	float coneCos;  // a spot's c, else 2 (no cone)
	u8 type;
} Light;

static Light* s_l;
static int s_n;

static void tlog(const char* fmt, ...) {
	char b[200];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	dbglog_line("tracklights: ", b);
}

static u32 rd32(const u8* p) {
	return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static float rdf(const u8* p) {
	const u32 v = rd32(p);
	float f;
	memcpy(&f, &v, 4);
	return f;
}

void tracklights_free(void) {
	free(s_l);
	s_l = NULL;
	s_n = 0;
}

// The lights of one 0x80135000 chunk's version-3 packs, appended (count only when `out` is NULL).
static int read_packs(const u8* base, const u8* d, const u8* end, Light* out) {
	int n = 0;
	bool ok = false;
	int want = 0;
	while (d + 8 <= end) {
		const u32 id = rd32(d), sz = rd32(d + 4);
		const u8* p = d + 8;
		if (sz > (u32)(end - p))
			break;
		const u8* a = base + (((size_t)(p - base) + 15) & ~(size_t)15);  // 16 from the file's start
		if (id == 0x135001u && a + 0x1c <= p + sz) {
			ok = rd32(a + 8) == 3;
			want = (int)rd32(a + 0x18);
		} else if (id == 0x135003u && ok) {
			const int have = a <= p + sz ? (int)((p + sz - a) / 0x60) : 0;
			const int cnt = want < have ? want : have;
			for (int i = 0; i < cnt; i++) {
				const u8* r = a + i * 0x60;
				const u8 type = r[4];
				if (r[7] != 1 || (type != 2 && type != 3))
					continue;  // disabled, or an ambient light elSetupLights never reads
				if (out) {
					Light* l = &out[n];
					const u32 c = rd32(r + 0x0c);
					for (int k = 0; k < 3; k++) {
						l->pos[k] = rdf(r + 0x10 + 4 * k);
						l->dir[k] = rdf(r + 0x20 + 4 * k);
						l->col[k] = (float)((c >> (8 * k)) & 0xff);
					}
					const float outer = rdf(r + 0x1c), inner = rdf(r + 0x30);
					l->outer2 = outer * outer;
					l->inner2 = inner * inner;
					l->type = type;
					l->coneCos = type == 3 ? sinf(rdf(r + 0x34) * 0.5f + (float)M_PI_2) : 2.0f;
				}
				n++;
			}
			ok = false;
		}
		d = p + sz;
	}
	return n;
}

static int walk(const u8* tb, u32 len, Light* out) {
	int n = 0;
	const u8* d = tb;
	const u8* end = tb + len;
	while (d + 8 <= end) {
		const u32 id = rd32(d), sz = rd32(d + 4);
		if (sz > (u32)(end - d - 8))
			break;
		if (id == 0x80135000u)
			n += read_packs(tb, d + 8, d + 8 + sz, out ? out + n : NULL);
		d += 8 + sz;
	}
	return n;
}

int tracklights_load(const u8* trackb, u32 len) {
	tracklights_free();
	if (!trackb)
		return 0;
	const int n = walk(trackb, len, NULL);
	if (n > 0 && (s_l = malloc(sizeof(Light) * (size_t)n)) != NULL)
		s_n = walk(trackb, len, s_l);
	int spots = 0;
	for (int i = 0; i < s_n; i++)
		spots += s_l[i].type == 3;
	tlog("%d light(s) (%d spot), %lu bytes", s_n, spots, (unsigned long)(sizeof(Light) * (size_t)s_n));
	return s_n;
}

int tracklights_query(const float pos[3], Model3DPointLight* out) {
	int n = 0;
	for (int i = 0; i < s_n && n < 10; i++) {
		const Light* l = &s_l[i];
		const float dx = pos[0] - l->pos[0], dy = pos[1] - l->pos[1], dz = pos[2] - l->pos[2];
		const float d2 = dx * dx + dy * dy + dz * dz;
		if (d2 >= l->outer2)
			continue;
		float w = 1.0f;
		if (d2 > l->inner2)
			w = 1.0f - (d2 - l->inner2) / (l->outer2 - l->inner2);
		if (l->type == 3) {
			const float dl = sqrtf(d2);
			const float dot = dl > 1e-6f ? (l->dir[0] * dx + l->dir[1] * dy + l->dir[2] * dz) / dl : 1.0f;
			w *= dot > l->coneCos ? (dot - l->coneCos) / (1.0f - l->coneCos) : 0.0f;
		}
		Model3DPointLight* o = &out[n++];
		for (int k = 0; k < 3; k++)
			o->col[k] = l->col[k] * 1.5f * w;
		o->dir[0] = -dx;  // the model towards the light
		o->dir[1] = -dy;
		o->dir[2] = -dz;
	}
	return n;
}
