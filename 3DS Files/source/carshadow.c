/* NFSUG-3DS carshadow.c -- new for UG1 (Cars): the race's car shadow. See carshadow.h. */
#include "carshadow.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dbglog.h"
#include "model3d.h"
#include "trackinfo.h"
#include "trackworld.h"

#define SHADOWRAMP 0xbadb4475u
#define HULL_MAX   64  // hullVertArray1/2 (P's 0x40 entries)

static Model3D* s_pack;
static const C3D_Tex* s_ramp;  // CarRenderInfo +0x4b8 (param_1[0x12e])
static float s_sun[3];         // sh_Setup's light source
static int s_lastCount;

static void slog(const char* fmt, ...) {
	char b[200];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	dbglog_line("carshadow: ", b);
}

bool carshadow_load(const char* gameDir) {
	if (s_pack)
		return s_ramp != NULL;
	char p[256];
	snprintf(p, sizeof(p), "%s/FRONTEND/FE_FLARES.NFSC", gameDir);
	s_pack = model3d_load(p);
	s_ramp = s_pack ? model3d_texture(s_pack, SHADOWRAMP) : NULL;
	if (!s_ramp)
		slog("no SHADOWRAMP in %s -- no car shadows (restage FRONTEND)", p);
	return s_ramp != NULL;
}

void carshadow_free(void) {
	if (s_pack)
		model3d_free(s_pack);
	s_pack = NULL;
	s_ramp = NULL;
}

const Model3D* carshadow_pack(void) {
	return s_pack;
}

void carshadow_set_track(const u8* trackInfo) {
	// sh_Setup: SunInfo +0x2c, +0x30, +0x34 + 0; with none, (-16384, 0, 7000) (0x802830c0..c8).
	if (!ti_sun_position(trackInfo, s_sun)) {
		s_sun[0] = -16384.0f;
		s_sun[1] = 0.0f;
		s_sun[2] = 7000.0f;
		slog("no SunInfo for the track -- the default sun");
	} else
		slog("sun at %.0f %.0f %.0f", s_sun[0], s_sun[1], s_sun[2]);
}

void carshadow_begin(const C3D_Mtx* vp, const float eye[3]) {
	model3d_decal_begin(vp, eye);
}

void carshadow_end(void) {
	model3d_decal_end();
}

int carshadow_last_count(void) {
	return s_lastCount;
}

// sh_Setup 0x80171598: cs_lightV (car - sun), held at least 0x1a90 above the horizon, and
// cs_OneOverZ (r13-0x55d0).
static void sh_setup(const float pos[3], float l[3], float* oneOverZ) {
	l[0] = pos[0] - s_sun[0];
	l[1] = pos[1] - s_sun[1];
	l[2] = pos[2] - s_sun[2];
	const float hor2 = l[0] * l[0] + l[1] * l[1];
	const float hor = hor2 > 5e-11f ? sqrtf(hor2) : 0.0f;
	// bATan(horiz, -lz): the 16-bit angle of (horiz, -lz).
	float a = atan2f(-l[2], hor);
	if (a < 0.0f)
		a += (float)(2.0 * M_PI);
	const u32 ang = (u32)(a * (float)(65536.0 / (2.0 * M_PI))) & 0xffffu;
	if (ang < 0x1a90) {
		const float r = (float)0x1a90 * (float)(2.0 * M_PI / 65536.0);
		const float s = sinf(r), c = cosf(r);
		const float len2 = l[0] * l[0] + l[1] * l[1] + l[2] * l[2];
		const float len = len2 > 5e-11f ? sqrtf(len2) : 0.0f;
		const float l1 = fabsf(l[0]) + fabsf(l[1]);
		l[2] = -len * s;
		if (l1 > 0.0f) {
			l[1] = l[1] / l1 * len * c;
			l[0] = l[0] / l1 * len * c;
		}
	}
	*oneOverZ = l[2] != 0.0f ? 1.0f / l[2] : 0.0f;
}

// ch2d (Clarkson): the 2D convex hull of p[0..n), counterclockwise, in place; returns its size.
static int cmp_xy(const void* a, const void* b) {
	const float* p = (const float*)a;
	const float* q = (const float*)b;
	if (p[0] != q[0])
		return p[0] < q[0] ? -1 : 1;
	if (p[1] != q[1])
		return p[1] < q[1] ? -1 : 1;
	return 0;
}
static float cross2(const float* o, const float* a, const float* b) {
	return (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0]);
}
static int ch2d(float (*p)[3], int n) {
	if (n < 3)
		return n;
	qsort(p, (size_t)n, sizeof(p[0]), cmp_xy);
	float h[2 * HULL_MAX][3];
	int k = 0;
	for (int i = 0; i < n; i++) {
		while (k >= 2 && cross2(h[k - 2], h[k - 1], p[i]) <= 0.0f)
			k--;
		memcpy(h[k++], p[i], sizeof(h[0]));
	}
	for (int i = n - 2, t = k + 1; i >= 0; i--) {
		while (k >= t && cross2(h[k - 2], h[k - 1], p[i]) <= 0.0f)
			k--;
		memcpy(h[k++], p[i], sizeof(h[0]));
	}
	k--;  // the first point again
	memcpy(p, h, sizeof(h[0]) * (size_t)k);
	return k;
}

// smooth_shadow_corners 0x80171378: each point v cut into v - pe, v + (e - pe) k, v + e, with pe
// and e a third (DAT_802830bc) of the edges in and out.
static int smooth_corners(const float (*v)[3], int n, float (*out)[3]) {
	const float k = 0.333f;
	float pe[3];
	for (int a = 0; a < 3; a++)
		pe[a] = (v[0][a] - v[n - 1][a]) * k;
	for (int i = 0; i < n; i++) {
		const int j = i + 1 == n ? 0 : i + 1;
		float e[3];
		for (int a = 0; a < 3; a++)
			e[a] = (v[j][a] - v[i][a]) * k;
		for (int a = 0; a < 3; a++) {
			out[3 * i][a] = v[i][a] - pe[a];
			out[3 * i + 1][a] = v[i][a] + (e[a] - pe[a]) * k;
			out[3 * i + 2][a] = v[i][a] + e[a];
		}
		memcpy(pe, e, sizeof(pe));
	}
	return 3 * n;
}

void carshadow_draw(const CollPolytope* prim, const float rot[3][3], const float pos[3], TopoCoord* coord,
	int lod, int px) {
	s_lastCount = 0;
	if (!s_ramp || !prim || !coord || lod < 0 || lod > 2)
		return;
	// hull_Origin / hull_Normal: the ground under the car.
	float origin[3] = { pos[0], pos[1], pos[2] }, normal[3] = { 0.0f, 0.0f, 1.0f };
	bool hit = false;
	origin[2] = trackworld_elevation(coord, pos, NULL, normal, &hit);
	if (!hit)
		return;
	// h: the car's height over that ground / 3, 0..1 (Render's dVar56).
	const float d = pos[2] - origin[2];
	const float h = d <= 0.0f ? 0.0f : d >= 3.0f ? 1.0f : d / 3.0f;

	float l[3], ooz;
	sh_setup(pos, l, &ooz);
	// The hull's points, projected along the light to the car's height.
	float p1[HULL_MAX][3];
	int n = prim->numVerts < HULL_MAX ? prim->numVerts : HULL_MAX;
	for (int i = 0; i < n; i++) {
		float c[3];
		coll_point(prim, i, c);
		const float q[3] = { c[0] * 0.85f, c[1] * 0.85f, c[2] + 0.275f };
		float w[3];
		for (int a = 0; a < 3; a++)
			w[a] = pos[a] + q[0] * rot[0][a] + q[1] * rot[1][a] + q[2] * rot[2][a];
		const float f = -(w[2] - pos[2]) * ooz;
		p1[i][0] = w[0] + f * l[0];
		p1[i][1] = w[1] + f * l[1];
		p1[i][2] = 0.0f;
	}
	n = ch2d(p1, n);
	if (n < 3)
		return;
	// convex_hull, in game (param_6 1): one GetElevation at the first point for all of them.
	const float base = origin[2] + 0.06f;
	float at[3] = { p1[0][0], p1[0][1], base };
	bool hit2 = false;
	const float z = trackworld_elevation(coord, at, NULL, NULL, &hit2) + 0.06f;
	if (!hit2 || fabsf(z - base) > 4.0f)
		return;
	float p2[HULL_MAX][3];
	int m = 0;
	for (int i = 0; i < n; i++) {
		float dist = (z - origin[2]) * normal[2] + (p1[i][0] - origin[0]) * normal[0] +
		             (p1[i][1] - origin[1]) * normal[1];
		if (dist < 0.0f)
			dist = -dist;
		if (dist >= 1.5f)
			continue;
		p2[m][0] = p1[i][0];
		p2[m][1] = p1[i][1];
		p2[m][2] = z;
		m++;
	}
	if (m < 3)
		return;
	float v[3 * HULL_MAX][3];
	n = smooth_corners((const float (*)[3])p2, m, v);
	s_lastCount = n;

	const float c[3] = { (v[0][0] + v[n / 2][0]) * 0.5f, (v[0][1] + v[n / 2][1]) * 0.5f,
		(v[0][2] + v[n / 2][2]) * 0.5f };
	float alpha = h * (0.0f - 55.0f) + 55.0f;
	if (lod == 2)  // CarBodyLodSwapSize C..B: 20..45 px
		alpha *= ((float)px - 20.0f) / (45.0f - 20.0f);
	int a = (int)alpha;
	a = a < 0 ? 0 : a > 0xfe ? 0xfe : a;
	if (!a)
		return;
	// 0x808080 | a << 24 under psModulate: the texture's colour, alpha 2a.
	const u32 rgba = 0x00ffffffu | (u32)(2 * a > 255 ? 255 : 2 * a) << 24;
	const float edge = h * -0.3f + 1.4f;  // FancyCarShadowEdgeMult (r13-0x6aec)

	// The fan: strips (v_i, c, v_i+1, v_i+2) and, for an odd count, (v_n-1, c, v_0).
	float sv[2 * (3 * HULL_MAX + 1)][3], uv[2 * (3 * HULL_MAX + 1)][2];
	for (int i = 0; i + 1 < (n & ~1); i += 2) {
		memcpy(sv[0], v[i], sizeof(sv[0]));
		memcpy(sv[1], c, sizeof(sv[0]));
		memcpy(sv[2], v[i + 1], sizeof(sv[0]));
		memcpy(sv[3], v[(i + 2) % n], sizeof(sv[0]));
		const float u4[4][2] = { { 0.155f, 0 }, { 0, 0 }, { 0.155f, 0 }, { 0.155f, 0 } };
		model3d_decal_strip(s_ramp, (const float (*)[3])sv, u4, NULL, 4, rgba, false);
	}
	if (n & 1) {
		memcpy(sv[0], v[n - 1], sizeof(sv[0]));
		memcpy(sv[1], c, sizeof(sv[0]));
		memcpy(sv[2], v[0], sizeof(sv[0]));
		const float u3[3][2] = { { 0.155f, 0 }, { 0, 0 }, { 0.155f, 0 } };
		model3d_decal_strip(s_ramp, (const float (*)[3])sv, u3, NULL, 3, rgba, false);
	}
	// The edge: three strips over thirds of the ring, each closed on the next one's first point.
	const int third = n / 3;
	for (int seg = 0, start = 0; seg < 3; seg++, start += third) {
		const int cnt = seg < 2 ? third : n - start;
		int k = 0;
		for (int j = start; j <= start + cnt; j++) {
			const int jj = j >= n ? 0 : j;
			memcpy(sv[k], v[jj], sizeof(sv[0]));
			uv[k][0] = 0.155f;
			uv[k][1] = 0.0f;
			k++;
			sv[k][0] = edge * (v[jj][0] - c[0]) + c[0];
			sv[k][1] = edge * (v[jj][1] - c[1]) + c[1];
			sv[k][2] = v[jj][2];
			uv[k][0] = 1.0f;
			uv[k][1] = 0.0f;
			k++;
		}
		model3d_decal_strip(s_ramp, (const float (*)[3])sv, (const float (*)[2])uv, NULL, k, rgba, false);
	}
}
