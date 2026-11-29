/*
 * crowd.c -- the NIS scenes' people (crowd.h, TASKS.md #104). The skinning and culling are
 * NFSU2-3DS's crowd.c; the file, the clock and the lit draw are UG1's.
 */
#include "crowd.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dbglog.h"

#define VFLOATS 8         // model3d's vertex: pos[3], normal[3], uv[2]
#define MAX_BONES 64
#define NIS_FPS 30.0f     // r13-0x764c

typedef struct { float q[4], t[3]; } Key;

typedef struct {
	int parent;
	float ib[4][3];       // the inverse bind's affine part
	Key bind;
} Bone;

typedef struct {
	u32 hash;
	int nBones;
	Bone* bone;
} Skel;

typedef struct {
	u32 hash;
	int nBones, nKeys;
	const u8* key;        // nKeys x nBones x {s16 q[4], f32 t[3]}, in the file buffer
} Anim;

typedef struct {
	u8 b[4];
	float w[3];
} Skin;

typedef struct {
	u32 hash;
	int skel, nVerts;
	Model3D* m;
	float* bind;          // nVerts x 6: the bind pose's pos, normal
	float radius;         // the bind pose's reach from the origin, for culling
	const Skin* skin;
} Model;

typedef struct {
	u32 type;
	int model, skel, anim;
	u32 flags;
	float m[4][3];
	float speed, hold;
	float* verts;         // linear, nVerts x VFLOATS: this person's pool
	float posedT;         // the time `verts` holds, -1 none
	bool grounded;
	float groundZ;
} Ent;

struct Crowd {
	u8* file;
	int nModel, nSkel, nAnim, nEnt;
	Model* model;
	Skel* skel;
	Anim* anim;
	Ent* ent;
	int inView;
	u64 skinTicks;
	float lastT;          // the last crowd_draw's t
	u32 tick;             // how many times t has moved
};

static bool (*s_groundFn)(const float p[3], float* outZ);

static void clog_(const char* fmt, ...) {
	char b[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	dbglog_line("crowd: ", b);
}

typedef struct {
	const u8* p;
	const u8* end;
	bool bad;
} Rd;

static const void* take(Rd* r, u32 n) {
	if (r->bad || (u32)(r->end - r->p) < n) {
		r->bad = true;
		return NULL;
	}
	const void* q = r->p;
	r->p += n;
	return q;
}

static u32 rdU32(Rd* r) {
	const void* q = take(r, 4);
	u32 v = 0;
	if (q)
		memcpy(&v, q, 4);
	return v;
}

static float rdF(Rd* r) {
	const void* q = take(r, 4);
	float v = 0;
	if (q)
		memcpy(&v, q, 4);
	return v;
}

void crowd_free(Crowd* c) {
	if (!c)
		return;
	for (int i = 0; i < c->nEnt && c->ent; i++)
		if (c->ent[i].verts)
			linearFree(c->ent[i].verts);
	for (int i = 0; i < c->nModel && c->model; i++) {
		if (c->model[i].m)
			model3d_free(c->model[i].m);
		free(c->model[i].bind);
	}
	for (int i = 0; i < c->nSkel && c->skel; i++)
		free(c->skel[i].bone);
	free(c->model);
	free(c->skel);
	free(c->anim);
	free(c->ent);
	free(c->file);
	free(c);
}

static u8* read_scene(const char* gameDir, int section, u32* size) {
	char path[256];
	snprintf(path, sizeof(path), "%s/GLOBAL/NISCROWD.BIN", gameDir);
	FILE* f = fopen(path, "rb");
	if (!f) {
		clog_("no GLOBAL/NISCROWD.BIN -- the NIS scenes play without their people (stage.py packs it)");
		return NULL;
	}
	u32 hdr[3];
	u8* buf = NULL;
	if (fread(hdr, 4, 3, f) == 3 && memcmp(hdr, "NCRW", 4) == 0 && hdr[1] == 1 && hdr[2] < 256) {
		for (u32 i = 0; i < hdr[2]; i++) {
			u32 e[3];
			if (fread(e, 4, 3, f) != 3)
				break;
			if ((int)e[0] != section)
				continue;
			buf = e[2] ? (u8*)malloc(e[2]) : NULL;
			if (buf && (fseek(f, (long)e[1], SEEK_SET) != 0 || fread(buf, 1, e[2], f) != e[2])) {
				free(buf);
				buf = NULL;
			}
			*size = e[2];
			break;
		}
	}
	fclose(f);
	return buf;
}

Crowd* crowd_load(const char* gameDir, int section) {
	u32 size = 0;
	u8* file = read_scene(gameDir, section, &size);
	if (!file)
		return NULL;
	Crowd* c = (Crowd*)calloc(1, sizeof(Crowd));
	if (!c) {
		free(file);
		return NULL;
	}
	c->file = file;
	c->lastT = -1.0f;
	Rd r = { file, file + size, false };
	const void* magic = take(&r, 4);
	if (!magic || memcmp(magic, "CRWD", 4) != 0 || rdU32(&r) != 1) {
		clog_("scene %d: not a CRWD 1 block", section);
		crowd_free(c);
		return NULL;
	}
	c->nModel = (int)rdU32(&r);
	c->nSkel = (int)rdU32(&r);
	c->nAnim = (int)rdU32(&r);
	c->nEnt = (int)rdU32(&r);
	if (r.bad || c->nModel > 64 || c->nSkel > 16 || c->nAnim > 256 || c->nEnt > 256) {
		crowd_free(c);
		return NULL;
	}
	c->model = (Model*)calloc((size_t)c->nModel + 1, sizeof(Model));
	c->skel = (Skel*)calloc((size_t)c->nSkel + 1, sizeof(Skel));
	c->anim = (Anim*)calloc((size_t)c->nAnim + 1, sizeof(Anim));
	c->ent = (Ent*)calloc((size_t)c->nEnt + 1, sizeof(Ent));
	if (!c->model || !c->skel || !c->anim || !c->ent) {
		crowd_free(c);
		return NULL;
	}
	char name[48];
	for (int i = 0; i < c->nModel && !r.bad; i++) {
		Model* m = &c->model[i];
		m->hash = rdU32(&r);
		m->skel = (int)rdU32(&r);
		m->nVerts = (int)rdU32(&r);
		const u32 nb = rdU32(&r);
		const u8* nfsc = (const u8*)take(&r, nb);
		take(&r, (4 - (nb & 3)) & 3);
		m->skin = (const Skin*)take(&r, (u32)m->nVerts * sizeof(Skin));
		if (r.bad || m->skel < 0 || m->skel >= c->nSkel)
			break;
		snprintf(name, sizeof(name), "NIS %d model %08lx", section, (unsigned long)m->hash);
		m->m = model3d_load_mem(name, nfsc, nb);
		int nv = 0;
		const float* pool = m->m ? (const float*)model3d_pool(m->m, &nv) : NULL;
		m->bind = pool && nv == m->nVerts ? (float*)malloc((size_t)nv * 6 * sizeof(float)) : NULL;
		if (!m->bind) {
			r.bad = true;
			break;
		}
		float r2 = 0;
		for (int v = 0; v < nv; v++) {
			memcpy(m->bind + v * 6, pool + v * VFLOATS, 6 * sizeof(float));
			const float* p = pool + v * VFLOATS;
			const float d2 = p[0] * p[0] + p[1] * p[1] + p[2] * p[2];
			if (d2 > r2)
				r2 = d2;
		}
		m->radius = sqrtf(r2);
	}
	for (int i = 0; i < c->nSkel && !r.bad; i++) {
		Skel* s = &c->skel[i];
		s->hash = rdU32(&r);
		s->nBones = (int)rdU32(&r);
		if (s->nBones <= 0 || s->nBones > MAX_BONES || !(s->bone = (Bone*)calloc((size_t)s->nBones, sizeof(Bone)))) {
			r.bad = true;
			break;
		}
		for (int b = 0; b < s->nBones; b++) {
			Bone* bn = &s->bone[b];
			bn->parent = (int)rdU32(&r);
			float ib[16];
			for (int k = 0; k < 16; k++)
				ib[k] = rdF(&r);
			for (int row = 0; row < 4; row++)
				for (int k = 0; k < 3; k++)
					bn->ib[row][k] = ib[row * 4 + k];
			for (int k = 0; k < 4; k++)
				bn->bind.q[k] = rdF(&r);
			for (int k = 0; k < 3; k++)
				bn->bind.t[k] = rdF(&r);
			if (bn->parent >= b)
				bn->parent = -1;
		}
	}
	for (int i = 0; i < c->nAnim && !r.bad; i++) {
		Anim* a = &c->anim[i];
		a->hash = rdU32(&r);
		a->nBones = (int)rdU32(&r);
		a->nKeys = (int)rdU32(&r);
		a->key = (const u8*)take(&r, (u32)a->nBones * (u32)a->nKeys * 20);
	}
	int n = 0;
	for (int i = 0; i < c->nEnt && !r.bad; i++) {
		Ent* e = &c->ent[n];
		e->type = rdU32(&r);
		e->model = (int)rdU32(&r);
		e->skel = (int)rdU32(&r);
		e->anim = (int)rdU32(&r);
		e->flags = rdU32(&r);
		for (int row = 0; row < 4; row++)
			for (int k = 0; k < 3; k++)
				e->m[row][k] = rdF(&r);
		e->speed = rdF(&r);
		e->hold = rdF(&r);
		if (r.bad || e->model < 0 || e->model >= c->nModel || e->skel < 0 || e->skel >= c->nSkel ||
			e->anim >= c->nAnim || !c->model[e->model].m)
			continue;
		const Model* m = &c->model[e->model];
		int nv = 0;
		const void* pool = model3d_pool(m->m, &nv);
		e->verts = (float*)linearAlloc((size_t)nv * VFLOATS * sizeof(float));
		if (!e->verts) {
			clog_("scene %d: no linear memory for person %d (%d vertices) -- the rest are left out", section, i, nv);
			break;
		}
		memcpy(e->verts, pool, (size_t)nv * VFLOATS * sizeof(float));
		e->posedT = -1.0f;
		n++;
	}
	if (r.bad) {
		clog_("scene %d: NISCROWD.BIN's block is malformed", section);
		crowd_free(c);
		return NULL;
	}
	const int listed = c->nEnt;
	c->nEnt = n;
	clog_("scene %d: %d of %d people, %d models, %d skeletons, %d anims (%lu bytes)", section, n, listed, c->nModel,
		c->nSkel, c->nAnim, (unsigned long)size);
	return c;
}

int crowd_count(const Crowd* c) {
	return c ? c->nEnt : 0;
}

int crowd_in_view(const Crowd* c) {
	return c ? c->inView : 0;
}

u64 crowd_skin_ticks(const Crowd* c) {
	return c ? c->skinTicks : 0;
}

void crowd_ground_source(bool (*fn)(const float p[3], float* outZ)) {
	s_groundFn = fn;
}

static void qmat(const float q[4], float m[3][3]) {
	const float x = q[0], y = q[1], z = q[2], w = q[3];
	m[0][0] = 1 - 2 * (y * y + z * z); m[0][1] = 2 * (x * y + z * w);     m[0][2] = 2 * (x * z - y * w);
	m[1][0] = 2 * (x * y - z * w);     m[1][1] = 1 - 2 * (x * x + z * z); m[1][2] = 2 * (y * z + x * w);
	m[2][0] = 2 * (x * z + y * w);     m[2][1] = 2 * (y * z - x * w);     m[2][2] = 1 - 2 * (x * x + y * y);
}

static void readKey(const Anim* a, int k, int b, Key* out) {
	const u8* p = a->key + ((size_t)k * (size_t)a->nBones + (size_t)b) * 20;
	s16 q[4];
	memcpy(q, p, 8);
	memcpy(out->t, p + 8, 12);
	for (int i = 0; i < 4; i++)
		out->q[i] = (float)q[i] * (1.0f / 32767.0f);
}

static void lerpKey(const Key* k0, const Key* k1, float a, Key* out) {
	const float s = (k0->q[0] * k1->q[0] + k0->q[1] * k1->q[1] + k0->q[2] * k1->q[2] + k0->q[3] * k1->q[3]) < 0
		? -1.0f : 1.0f;
	float n = 0;
	for (int i = 0; i < 4; i++) {
		out->q[i] = k0->q[i] * (1 - a) + s * k1->q[i] * a;
		n += out->q[i] * out->q[i];
	}
	n = n > 0 ? 1.0f / sqrtf(n) : 1.0f;
	for (int i = 0; i < 4; i++)
		out->q[i] *= n;
	for (int i = 0; i < 3; i++)
		out->t[i] = k0->t[i] * (1 - a) + k1->t[i] * a;
}

// out = a x b for affine 4x3 row-vector matrices.
static void mulAff(const float a[4][3], const float b[4][3], float out[4][3]) {
	for (int r = 0; r < 4; r++)
		for (int k = 0; k < 3; k++)
			out[r][k] = a[r][0] * b[0][k] + a[r][1] * b[1][k] + a[r][2] * b[2][k] + (r == 3 ? b[3][k] : 0.0f);
}

// AdvanceAnimTime 0x800856ac, from the person's spawn: the anim frame at `t` seconds.
static float animFrame(const Ent* e, float t, int nKeys) {
	const float last = (float)(nKeys - 1);
	if (last <= 0.0f || (e->flags & 0x80))
		return 0.0f;
	const float f = t * e->speed * NIS_FPS;
	if (e->flags & 0x10)  // past the end: back to the start (PORT: keeping the remainder)
		return fmodf(f, last);
	if (e->flags & 0x20)  // stops at the end
		return f < last ? f : last;
	if (e->flags & 0x40) {  // to the end, +0x68 frames there, back to the start, again
		const float hold = e->hold > 0.0f ? e->hold : 0.0f;
		const float m = fmodf(f, last * 2.0f + hold);
		return m < last ? m : m < last + hold ? last : last * 2.0f + hold - m;
	}
	return f < last ? f : last;
}

static void skinEnt(Crowd* c, Ent* e, float t) {
	const Model* m = &c->model[e->model];
	const Skel* s = &c->skel[e->skel];
	const Anim* a = e->anim >= 0 ? &c->anim[e->anim] : NULL;
	static float g[MAX_BONES][4][3], S[MAX_BONES][4][3];
	float invScale[MAX_BONES];
	int k0 = 0, k1 = 0;
	float frac = 0.0f;
	if (a && a->nKeys > 0) {
		const float f = animFrame(e, t, a->nKeys);
		k0 = (int)f;
		if (k0 > a->nKeys - 1)
			k0 = a->nKeys - 1;
		k1 = k0 < a->nKeys - 1 ? k0 + 1 : k0;
		frac = f - (float)k0;
	}
	for (int b = 0; b < s->nBones; b++) {
		Key k;
		if (a && b < a->nBones && a->nKeys > 0) {
			Key ka, kb;
			readKey(a, k0, b, &ka);
			readKey(a, k1, b, &kb);
			lerpKey(&ka, &kb, frac, &k);
		} else
			k = s->bone[b].bind;
		float L[4][3];
		qmat(k.q, L);
		L[3][0] = k.t[0];
		L[3][1] = k.t[1];
		L[3][2] = k.t[2];
		const int p = s->bone[b].parent;
		if (p >= 0)
			mulAff((const float (*)[3])L, (const float (*)[3])g[p], g[b]);
		else
			memcpy(g[b], L, sizeof L);
		mulAff((const float (*)[3])s->bone[b].ib, (const float (*)[3])g[b], S[b]);
		const float l2 = S[b][0][0] * S[b][0][0] + S[b][0][1] * S[b][0][1] + S[b][0][2] * S[b][0][2];
		invScale[b] = l2 > 1e-12f ? 1.0f / sqrtf(l2) : 0.0f;
	}
	// Most vertices follow one bone and take its matrix as it is; the rest blend the matrices
	// first and transform once (NFSU2-3DS).
	const float* src = m->bind;
	float* dst = e->verts;
	for (int v = 0; v < m->nVerts; v++, src += 6, dst += VFLOATS) {
		const Skin* sk = &m->skin[v];
		float B[4][3];
		const float (*M)[3];
		float nl;
		const int nw = (sk->w[0] > 0.0f) + (sk->w[1] > 0.0f) + (sk->w[2] > 0.0f);
		if (nw <= 1) {
			const int j = sk->w[0] > 0.0f ? 0 : sk->w[1] > 0.0f ? 1 : sk->w[2] > 0.0f ? 2 : 0;
			const int bi = sk->b[j] < s->nBones ? sk->b[j] : 0;
			M = (const float (*)[3])S[bi];
			nl = invScale[bi];
		} else {
			memset(B, 0, sizeof B);
			for (int j = 0; j < 3; j++) {
				const float w = sk->w[j];
				if (w <= 0.0f)
					continue;
				const int bi = sk->b[j] < s->nBones ? sk->b[j] : 0;
				const float* Sb = &S[bi][0][0];
				float* Bp = &B[0][0];
				for (int q = 0; q < 12; q++)
					Bp[q] += w * Sb[q];
			}
			M = (const float (*)[3])B;
			nl = -1.0f;
		}
		float p[3], n[3];
		for (int q = 0; q < 3; q++) {
			p[q] = src[0] * M[0][q] + src[1] * M[1][q] + src[2] * M[2][q] + M[3][q];
			n[q] = src[3] * M[0][q] + src[4] * M[1][q] + src[5] * M[2][q];
		}
		if (nl < 0.0f) {
			nl = n[0] * n[0] + n[1] * n[1] + n[2] * n[2];
			nl = nl > 1e-12f ? 1.0f / sqrtf(nl) : 0.0f;
		}
		dst[0] = p[0];
		dst[1] = p[1];
		dst[2] = p[2];
		dst[3] = n[0] * nl;
		dst[4] = n[1] * nl;
		dst[5] = n[2] * nl;
	}
	GSPGPU_FlushDataCache(e->verts, (u32)m->nVerts * VFLOATS * sizeof(float));
}

// Whether a sphere is inside the clip space's four side planes (NFSU2-3DS).
static bool sphereInView(const C3D_Mtx* vp, const float p[3], float r) {
	float row[4][4];
	for (int i = 0; i < 4; i++) {
		row[i][0] = vp->r[i].x;
		row[i][1] = vp->r[i].y;
		row[i][2] = vp->r[i].z;
		row[i][3] = vp->r[i].w;
	}
	for (int axis = 0; axis < 2; axis++)
		for (int sgn = -1; sgn <= 1; sgn += 2) {
			float pl[4];
			for (int k = 0; k < 4; k++)
				pl[k] = row[3][k] + (float)sgn * row[axis][k];
			const float len = sqrtf(pl[0] * pl[0] + pl[1] * pl[1] + pl[2] * pl[2]);
			if (len <= 0.0f)
				continue;
			if (pl[0] * p[0] + pl[1] * p[1] + pl[2] * p[2] + pl[3] < -r * len)
				return false;
		}
	return true;
}

void crowd_draw(Crowd* c, float t, const C3D_Mtx* vp, const float scene[4][3], const float eye[3],
	const Model3DLight* light) {
	if (!c)
		return;
	c->inView = 0;
	static float W[256][4][3];
	static bool seen[256];
	const u64 t0 = svcGetSystemTick();
	if (t != c->lastT) {
		c->lastT = t;
		c->tick++;
	}
	for (int i = 0; i < c->nEnt; i++) {
		Ent* e = &c->ent[i];
		const Model* m = &c->model[e->model];
		seen[i] = false;
		mulAff((const float (*)[3])e->m, scene, W[i]);
		// AnimationMover: the start matrix's height from GetElevation (once).
		if (!e->grounded && s_groundFn) {
			float z;
			if (s_groundFn(W[i][3], &z))
				e->groundZ = z;
			else
				e->groundZ = W[i][3][2];
			e->grounded = true;
		}
		if (e->grounded)
			W[i][3][2] = e->groundZ;
		float sc = 0.0f;
		for (int ax = 0; ax < 3; ax++) {
			const float l = sqrtf(W[i][ax][0] * W[i][ax][0] + W[i][ax][1] * W[i][ax][1] + W[i][ax][2] * W[i][ax][2]);
			if (l > sc)
				sc = l;
		}
		if (!sphereInView(vp, W[i][3], m->radius * sc + 1.0f))
			continue;
		seen[i] = true;
		c->inView++;
		// Each person in view re-posed every frame (UpdateAnimPose). The half-a-frame rotation
		// this replaced animated them at half the frame rate, choppy on hardware (the user,
		// 2026-11-28: ~9 Hz at the NIS's 18 fps); the skinning is CPU (~3 ms for 22 in view on
		// hardware) while the frame waits on the GPU (~40 ms).
		if (e->posedT != t) {
			skinEnt(c, e, t);
			e->posedT = t;
		}
	}
	c->skinTicks = svcGetSystemTick() - t0;
	for (int pass = 0; pass < 2; pass++)
		for (int i = 0; i < c->nEnt; i++) {
			if (!seen[i])
				continue;
			Ent* e = &c->ent[i];
			Model3D* mm = c->model[e->model].m;
			model3d_use_pool(mm, e->verts);
			model3d_draw_lit(mm, vp, (const float (*)[3])W[i], W[i][3], eye, light,
				pass ? MODEL3D_BLENDED : MODEL3D_OPAQUE);
			model3d_use_pool(mm, NULL);
		}
}
