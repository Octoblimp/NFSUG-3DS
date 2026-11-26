// flares -- see flares.h. New for NFSUG-3DS (TASKS.md #93 stage 3).
//
// eRenderLightFlare (0x80162584), per flare at P = M x pos:
//   flareType 0: drawn only if P is inside the view (GetVisibleStateSB, no occlusion test);
//                D = the flare's direction
//   flareType 1: drawn only if the box P +- LightFlareEnvmapExpandSize 2.0 (0x803c1984) is in the
//                view; D = 0 (zeroed at 0x80162814), so facing is 0 and the flare is its least
//   V = camera - P, d2 = |V|^2; (near, far) = (3900, 4000) for type 1, else (32000, 40000)
//   (0x802816cc..d8); none past far, fade = 1 - (d2 - near) / (far - near) past near
//   facing = Vn . (D through M's rotation), floored at 0 (|.| when Flags bit 0 is set)
//   zscale = P's depth in the view / H
// and for each of the type's parameter sets (LightFlareParameterIndicies 0x802c2ee8),
// RenderSingleFlare (0x801621c4):
//   t = min(facing^Power x intensity, 1); size = lerp(SizeMin, SizeMax, t), none if <= 0
//   centre = P + Vn x CamOffset; s = size x clamp(zscale, ScaleMin, ScaleMax)
//   R = camera right x s, U = camera column 1 x s
//   RGB = min(lerp(Col0, Col1, t), 255); A = min(2 min(lerp(A0, A1, t) fade, 255), 255)
//   quad (c - R + U, c + R + U, c + R - U, c - R - U), uv (0,0) (1,0) (1,1) (0,1)
// psModulate (0x8000e8d0) doubles the vertex colour into the TEV, so the quad is
// min(2 RGB / 255, 1) x texture and min(2 A / 255, 1) x texture alpha, added (SRCALPHA, ONE).
// The quad goes through eViewPlatInterface::Render (0x800066fc) with mode 0, so eSetBlendMode
// (0x80009df8) sets the Z state from the texture: blended, so eSetZBuffering(1, 0) -- tested, not
// written. That is why the road's flares do not show: FrontB puts its TRFE_ROAD02_FLARE markers
// 13.67 m up (14 m with PositionZ), over the tunnel's ceiling (about 10 m), which hides them; with
// the test off (a debug build, not kept) they line up along the ceiling as they should.
// flareType 2 (the wet road's reflection view, #56): eRenderLightFlare's GetElevation step
// (0x80162628..) puts g, the ground under P, in the flare's +0x1c, then 2g - z there, or 9999
// (0x802816c4: no reflection) when |g - z| < 0.05 (0x802816c0); P's z becomes that, the box P +-
// reflectionStretch 10 (0x803c1920) must be in the view, D's z is negated, and RenderSingleFlare
// multiplies the quad's R and U z by reflectionStretch (a streak down the wet road). Near / far as
// type 0. PORT: g is the car's ground height (racescene.c's), not a probe under each flare.
// UNVERIFIED: the field names of eLightFlareParams (no DWARF; the layout is RenderSingleFlare's)
// and the sign of the camera's column 1 (bWare's camera frame is right, down, forward, as
// model3d_light_fe takes it; it only flips the 128x64 INNER/OUTER textures).
// PORT: CarRenderInfo::RenderFlare's own culls -- the car under 4 pixels (GetPixelSize) or out of
// the view (GetVisibleState) -- are left out; the front end's car is always in view.
#include "flares.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dbglog.h"
#include "model3d.h"

// SingleLightFlareParameters (0x802c2c90), 0x3c bytes each.
typedef struct {
	float sizeMin, sizeMax;
	float col0[4], col1[4];
	float power, camOffset, scaleMin, scaleMax;
	int tex;
} FlareParams;

static const FlareParams kParams[10] = {
	{ 0, 64, { 0, 0, 0, 0 }, { 100, 120, 170, 80 }, 1.45f, 0.8f, 0.01f, 0.015f, 0 },
	{ 28, 28, { 0, 0, 0, 0 }, { 100, 120, 140, 20 }, 3.0f, 0.8f, 0.01f, 0.015f, 1 },
	{ 20, 30, { 0, 0, 0, 0 }, { 128, 0, 0, 80 }, 1.0f, 0.2f, 0.01f, 0.02f, 2 },
	{ 20, 20, { 0, 0, 0, 0 }, { 255, 255, 255, 128 }, 1.2f, 0.2f, 0.005f, 0.01f, 2 },
	{ 20, 20, { 0, 0, 0, 0 }, { 128, 128, 128, 128 }, 1.0f, 0.2f, 0.005f, 0.01f, 2 },
	{ 30, 40, { 128, 64, 64, 48 }, { 128, 64, 64, 128 }, 1.0f, 1.0f, 0.01f, 0.02f, 0 },
	{ 30, 40, { 64, 64, 128, 48 }, { 64, 64, 128, 128 }, 1.0f, 1.0f, 0.01f, 0.02f, 0 },
	{ 30, 40, { 128, 128, 128, 32 }, { 128, 128, 128, 128 }, 1.0f, 1.0f, 0.01f, 0.02f, 0 },
	{ 30, 100, { 110, 100, 75, 110 }, { 110, 100, 75, 150 }, 1.0f, 4.0f, 0.001f, 0.1f, 2 },
	{ 1, 4, { 0, 0, 0, 0 }, { 100, 120, 140, 16 }, 1.0f, 0.0f, 0.0f, 0.1f, 1 },
};

// LightFlareParameterIndicies (0x802c2ee8): two parameter sets per type, -1 none.
static const int kTypeParams[10][2] = {
	{ 0, 1 }, { 2, -1 }, { 3, -1 }, { 4, -1 }, { 5, -1 }, { 6, -1 }, { 7, -1 }, { 0, 1 }, { 0, 1 }, { 8, -1 },
};

// eLightFlareTextureNameHashes (0x802c2c84).
static const u32 kTexHash[3] = { 0x8868656f, 0x88d8e8a2, 0x3394fe62 };

#define REFLECT_STRETCH 10.0f  // reflectionStretch 0x803c1920
static u32 s_reflectQuads;  // the log's count (flares_reflect_take)
u32 flares_reflect_take(void) {
	const u32 n = s_reflectQuads;
	s_reflectQuads = 0;
	return n;
}
#define ENV_EXPAND 2.0f  // LightFlareEnvmapExpandSize

typedef struct {
	u32 type, flags;
	float intensity;
	float pos[3], dir[3];
} Flare;

typedef struct {
	int n;
	Flare* f;
} FlareSet;

static Model3D* s_texPack;
static const C3D_Tex* s_tex[3];
static FlareSet s_road, s_car;
static bool s_borrowed;  // s_texPack is another module's (flares_use_textures)

static void flog(const char* fmt, ...) {
	char b[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	dbglog_line("flares: ", b);
}

// An NFSF v1 set from memory.
static bool parse_set(FlareSet* s, const u8* d, u32 len) {
	s->n = 0;
	s->f = NULL;
	u32 ver = 0, n = 0;
	if (!d || len < 16 || memcmp(d, "NFSF", 4))
		return false;
	memcpy(&ver, d + 4, 4);
	memcpy(&n, d + 8, 4);
	if (ver != 1 || n >= 256 || len < 16 + n * sizeof(Flare))
		return false;
	if (n) {
		s->f = (Flare*)calloc(n, sizeof(Flare));
		if (!s->f)
			return false;
		memcpy(s->f, d + 16, n * sizeof(Flare));
	}
	s->n = (int)n;
	return true;
}

static bool load_set(FlareSet* s, const char* path) {
	s->n = 0;
	s->f = NULL;
	FILE* fp = fopen(path, "rb");
	if (!fp)
		return false;
	u8 hdr[16];
	bool ok = fread(hdr, 1, 16, fp) == 16 && !memcmp(hdr, "NFSF", 4);
	u32 ver = 0, n = 0;
	if (ok) {
		memcpy(&ver, hdr + 4, 4);
		memcpy(&n, hdr + 8, 4);
		ok = ver == 1 && n < 256;
	}
	if (ok && n) {
		s->f = (Flare*)calloc(n, sizeof(Flare));
		for (u32 i = 0; ok && i < n; i++)
			ok = fread(&s->f[i], 1, sizeof(Flare), fp) == sizeof(Flare);
		s->n = ok ? (int)n : 0;
	}
	fclose(fp);
	if (!ok) {
		free(s->f);
		s->f = NULL;
		s->n = 0;
	}
	return ok;
}

bool flares_load(const char* gameDir, const u8* carFlr, u32 carFlrLen) {
	flares_free();
	char p[300];
	snprintf(p, sizeof(p), "%s/FRONTEND/FE_FLARES.NFSC", gameDir);
	s_texPack = model3d_load(p);
	for (int i = 0; i < 3; i++)
		s_tex[i] = model3d_texture(s_texPack, kTexHash[i]);
	snprintf(p, sizeof(p), "%s/FRONTEND/FE_ROAD.FLR", gameDir);
	const bool road = load_set(&s_road, p);
	const bool car = parse_set(&s_car, carFlr, carFlrLen);
	flog("%d road flares%s, %d car flares%s; textures %s%s%s", s_road.n, road ? "" : " (FE_ROAD.FLR missing)",
		s_car.n, car ? "" : " (no car)", s_tex[0] ? "INNER " : "", s_tex[1] ? "OUTER " : "",
		s_tex[2] ? "GLOW" : (s_texPack ? "" : "(FE_FLARES.NFSC missing)"));
	return s_texPack != NULL;
}

// NFSUG-3DS (#93 step D): a new car's flares (FrontEndRenderingCar::ReInit makes a new
// CarRenderInfo, whose ctor reads them); the road's and the textures stay.
void flares_set_car(const u8* carFlr, u32 carFlrLen) {
	free(s_car.f);
	memset(&s_car, 0, sizeof(s_car));
	const bool car = parse_set(&s_car, carFlr, carFlrLen);
	flog("%d car flares%s", s_car.n, car ? "" : " (no car)");
}

void flares_free(void) {
	if (!s_borrowed)
		model3d_free(s_texPack);
	s_borrowed = false;
	s_texPack = NULL;
	memset(s_tex, 0, sizeof(s_tex));
	free(s_road.f);
	free(s_car.f);
	memset(&s_road, 0, sizeof(s_road));
	memset(&s_car, 0, sizeof(s_car));
}

static void clip_of(const C3D_Mtx* m, const float p[3], float out[4]) {
	for (int r = 0; r < 4; r++)
		out[r] = m->r[r].x * p[0] + m->r[r].y * p[1] + m->r[r].z * p[2] + m->r[r].w;
}

// GetVisibleStateSB: the point inside the view.
static bool point_visible(const C3D_Mtx* vp, const float p[3]) {
	float c[4];
	clip_of(vp, p, c);
	return c[3] > 0.0f && fabsf(c[0]) <= c[3] && fabsf(c[1]) <= c[3];
}

// GetVisibleState on the box p +- e: not wholly outside one side of the view.
static bool box_visible(const C3D_Mtx* vp, const float p[3], float e) {
	int out[5] = { 0, 0, 0, 0, 0 };
	for (int k = 0; k < 8; k++) {
		const float q[3] = { p[0] + ((k & 1) ? e : -e), p[1] + ((k & 2) ? e : -e), p[2] + ((k & 4) ? e : -e) };
		float c[4];
		clip_of(vp, q, c);
		out[0] += c[0] < -c[3];
		out[1] += c[0] > c[3];
		out[2] += c[1] < -c[3];
		out[3] += c[1] > c[3];
		out[4] += c[3] <= 0.0f;
	}
	for (int i = 0; i < 5; i++)
		if (out[i] == 8)
			return false;
	return true;
}

static float lerpf(float a, float b, float t) {
	return a + (b - a) * t;
}

static u8 tev_byte(float v) {
	// psModulate's 2 x colour, clamped to 1, as a TEV constant.
	float f = 2.0f * v / 255.0f;
	if (f > 1.0f)
		f = 1.0f;
	if (f < 0.0f)
		f = 0.0f;
	return (u8)(f * 255.0f + 0.5f);
}

static void single(const FlareView* v, const FlareParams* p, const float P[3], const float Vn[3],
		float intensity, float facing, float zscale, float fade) {
	const C3D_Tex* tex = (p->tex >= 0 && p->tex < 3) ? s_tex[p->tex] : NULL;
	if (!tex)
		return;
	float t = powf(facing, p->power) * intensity;
	if (t > 1.0f)
		t = 1.0f;
	const float size = lerpf(p->sizeMin, p->sizeMax, t);
	if (size <= 0.0f)
		return;
	float c[3];
	for (int i = 0; i < 3; i++)
		c[i] = P[i] + Vn[i] * p->camOffset;
	float z = zscale < p->scaleMin ? p->scaleMin : zscale > p->scaleMax ? p->scaleMax : zscale;
	const float s = size * z;
	float R[3], U[3];
	for (int i = 0; i < 3; i++) {
		R[i] = v->right[i] * s;
		U[i] = v->down[i] * s;
	}
	if (v->type == FLARE_VIEW_REFLECT) {
		R[2] *= REFLECT_STRETCH;
		U[2] *= REFLECT_STRETCH;
		s_reflectQuads++;
	}
	float rgb[3];
	for (int i = 0; i < 3; i++) {
		rgb[i] = lerpf(p->col0[i], p->col1[i], t);
		if (rgb[i] > 255.0f)
			rgb[i] = 255.0f;
		rgb[i] = (float)(int)rgb[i];  // the vertex colour's bytes
	}
	float a = lerpf(p->col0[3], p->col1[3], t) * fade;
	if (a > 255.0f)
		a = 255.0f;
	a = 2.0f * a;
	if (a > 255.0f)
		a = 255.0f;
	a = (float)(int)a;
	const u32 rgba = (u32)tev_byte(rgb[0]) | ((u32)tev_byte(rgb[1]) << 8) | ((u32)tev_byte(rgb[2]) << 16) |
		((u32)tev_byte(a) << 24);
	float q[4][3];
	for (int i = 0; i < 3; i++) {
		q[0][i] = c[i] - R[i] + U[i];
		q[1][i] = c[i] + R[i] + U[i];
		q[2][i] = c[i] + R[i] - U[i];
		q[3][i] = c[i] - R[i] - U[i];
	}
	model3d_flare_quad(tex, (const float(*)[3])q, rgba);
}

// eRenderLightFlare for one flare placed by rot (rows) and origin.
static void render(const FlareView* v, const Flare* f, const float rot[3][3], const float origin[3],
		float intensity, float plane) {
	if (f->type >= 10)
		return;
	float P[3];
	for (int i = 0; i < 3; i++)
		P[i] = origin[i] + f->pos[0] * rot[0][i] + f->pos[1] * rot[1][i] + f->pos[2] * rot[2][i];
	float D[3] = { 0.0f, 0.0f, 0.0f };
	if (v->type == FLARE_VIEW_REFLECT) {
		if (fabsf(plane - P[2]) < 0.05f)
			return;
		P[2] = 2.0f * plane - P[2];
		if (!box_visible(v->vp, P, REFLECT_STRETCH))
			return;
		memcpy(D, f->dir, sizeof(D));
		D[2] = -D[2];
	} else if (v->type == FLARE_VIEW_ENV) {
		if (!box_visible(v->vp, P, ENV_EXPAND))
			return;
	} else {
		if (!point_visible(v->vp, P))
			return;
		memcpy(D, f->dir, sizeof(D));
	}
	float V[3] = { v->eye[0] - P[0], v->eye[1] - P[1], v->eye[2] - P[2] };
	const float d2 = V[0] * V[0] + V[1] * V[1] + V[2] * V[2];
	const float nearD = v->type == FLARE_VIEW_ENV ? 3900.0f : 32000.0f;
	const float farD = v->type == FLARE_VIEW_ENV ? 4000.0f : 40000.0f;
	if (d2 > farD || d2 <= 0.0f)
		return;
	const float fade = d2 > nearD ? 1.0f - (d2 - nearD) / (farD - nearD) : 1.0f;
	float Dw[3];
	for (int i = 0; i < 3; i++)
		Dw[i] = D[0] * rot[0][i] + D[1] * rot[1][i] + D[2] * rot[2][i];
	const float vl = sqrtf(d2);
	const float Vn[3] = { V[0] / vl, V[1] / vl, V[2] / vl };
	float facing = Vn[0] * Dw[0] + Vn[1] * Dw[1] + Vn[2] * Dw[2];
	facing = (f->flags & 1) ? fabsf(facing) : (facing > 0.0f ? facing : 0.0f);
	const float depth = (P[0] - v->eye[0]) * v->fwd[0] + (P[1] - v->eye[1]) * v->fwd[1] +
		(P[2] - v->eye[2]) * v->fwd[2];
	const float zscale = depth / v->h;
	for (int k = 0; k < 2; k++) {
		const int pi = kTypeParams[f->type][k];
		if (pi >= 0)
			single(v, &kParams[pi], P, Vn, intensity, facing, zscale, fade);
	}
}

static const float kIdentity[3][3] = { { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f } };
static const float kZero[3] = { 0.0f, 0.0f, 0.0f };

void flares_draw_road(const FlareView* v, const float (*seg)[3], int nseg) {
	if (!s_texPack || !s_road.n)
		return;
	model3d_flares_begin(v->vp);
	for (int k = 0; k < nseg; k++)
		for (int i = 0; i < s_road.n; i++)
			render(v, &s_road.f[i], kIdentity, seg[k], 1.0f, v->plane);  // MiniWorld::RenderFlares: 1.0
	model3d_flares_end();
}

bool flares_use_textures(const struct Model3D* pack) {
	flares_free();
	s_texPack = (Model3D*)pack;
	s_borrowed = pack != NULL;
	for (int i = 0; i < 3; i++)
		s_tex[i] = model3d_texture(s_texPack, kTexHash[i]);
	flog("in game: textures %s%s%s", s_tex[0] ? "INNER " : "", s_tex[1] ? "OUTER " : "",
		s_tex[2] ? "GLOW" : (s_texPack ? "" : "(FE_FLARES.NFSC missing)"));
	return s_texPack != NULL;
}

void flares_draw_set(const FlareView* v, const u8* flr, u32 len, const float rot[3][3], const float origin[3],
		float head, float brake) {
	u32 ver = 0, n = 0;
	if (!s_texPack || !flr || len < 16 || memcmp(flr, "NFSF", 4))
		return;
	memcpy(&ver, flr + 4, 4);
	memcpy(&n, flr + 8, 4);
	if (ver != 1 || n >= 256 || len < 16 + n * sizeof(Flare) || !n)
		return;
	model3d_flares_begin(v->vp);
	for (u32 i = 0; i < n; i++) {
		Flare f;
		memcpy(&f, flr + 16 + i * sizeof(Flare), sizeof(Flare));
		render(v, &f, rot, origin, f.type == 1 ? brake : head, v->plane);
	}
	model3d_flares_end();
}

bool flares_box_visible(const FlareView* v, const float mn[3], const float mx[3]) {
	int out[5] = { 0, 0, 0, 0, 0 };
	for (int k = 0; k < 8; k++) {
		const float q[3] = { (k & 1) ? mx[0] : mn[0], (k & 2) ? mx[1] : mn[1], (k & 4) ? mx[2] : mn[2] };
		float c[4];
		clip_of(v->vp, q, c);
		out[0] += c[0] < -c[3];
		out[1] += c[0] > c[3];
		out[2] += c[1] < -c[3];
		out[3] += c[1] > c[3];
		out[4] += c[3] <= 0.0f;
	}
	for (int i = 0; i < 5; i++)
		if (out[i] == 8)
			return false;
	return true;
}

void flares_world_begin(const FlareView* v) {
	model3d_flares_begin(v->vp);
}

void flares_world_end(void) {
	model3d_flares_end();
}

void flares_draw_world(const FlareView* v, const FlareWorld* w, int n, float intensity) {
	if (!s_texPack)
		return;
	for (int i = 0; i < n; i++) {
		if (w[i].reflectZ >= 999.0f && v->type == FLARE_VIEW_REFLECT)
			continue;  // no ground under it (its +0x1c stays the data's 999)
		Flare f = { w[i].type, w[i].flags, intensity, { w[i].pos[0], w[i].pos[1], w[i].pos[2] },
			{ w[i].dir[0], w[i].dir[1], w[i].dir[2] } };
		render(v, &f, kIdentity, kZero, intensity, w[i].reflectZ);
	}
}

void flares_draw_car(const FlareView* v, const float rot[3][3], const float origin[3]) {
	if (!s_texPack || !s_car.n)
		return;
	model3d_flares_begin(v->vp);
	for (int i = 0; i < s_car.n; i++)
		render(v, &s_car.f[i], rot, origin, s_car.f[i].intensity, v->plane);
	model3d_flares_end();
}
