/*
 * worldobj.c -- the race's world objects (worldobj.h, TASKS.md #106; docs/retail_world_objects.md).
 */
#include "worldobj.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "model3d.h"
#include "collision.h"
#include "dbglog.h"

#define WO_TAG 0x0003B300u
#define WO_SIZE 0xA0u
#define EV_TRIGGERS 0x36003u
#define EV_TRAIN 0x10006u
#define EV_PLANE 0x10009u
#define WO_MAX 64
#define WO_TRIG_MAX 4
#define ANIM_FPS 30.0f        // r13-0x764c
#define TRAIN_CAR_STEP 6.0f   // DAT_802859e0 / DAT_80285a08
// PORT: retail draws a world object as long as its LOD's far clip allows (FarClipSize, 1 for all
// of them: the scenery's ladder); here up to this many metres from the eye.
#define WO_DRAW_DIST 600.0f
// CAnimCtrl +0x34.
#define AC_LOOP 0x10u
#define AC_STOP 0x20u
#define AC_FROZEN 0x80u

static void wlog(const char* fmt, ...) {
	char b[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	dbglog_line("worldobj: ", b);
}

typedef struct {
	u32 hash;
	Model3D* m;
	float c[3], r;  // the bounding box's centre and half diagonal
	float mn[3], mx[3];  // WorldModel::GetLocalBoundingBox 0x801a1e34
} WoModel;

typedef struct {
	u32 hash, ch;
	int n;
	const float* k;  // n x 4
} WoAnim;

typedef struct {
	u32 type, name;
	int model;
	int anim[3];       // t, q, s (-1 none)
	float place[4][3]; // WorldObjectInfo +0x10: rows x, y, z, position
	float frame, end, speed;
	u32 flags;
	u32 sound;         // +0x6c SoundHash (CreateSoundObject 0x8014b28c's type name)
	float pos[3], vel[3];  // GetPosition / GetVelocity (PORT: by difference), sounding ones only
	bool posSet;
	u32 cv;            // +0x08 CollisionVolumeHash (0 none)
	bool flat;         // +0x68: a FlatMobileTopology on its body (WorldObject ctor 0x8017f400)
	int body;          // its CW_WOBJ slot, -1 none
	float bodyPos[3], bodyR[3][3];  // the body's last pose (its velocities by difference)
	bool bodySet;
	// FlatMobileTopology 0x8017e168: one MobileTrackPolygon, the top of the body primitive's
	// bounding box (z = its max), in world space after MobileTopology::Update 0x8017df3c.
	float top[4][3];   // the body-space corners
	float topW[4][3];  // UpdatePosition 0x8017e43c: the corners through the world matrix
	float topN[4];     // +0x64: the plane (normal, d)
	float topMin[2], topMax[2];  // MobileTopology +0x08 / +0x10: the polygon's box
	int terrain;       // the body's GetTerrainType (0)
} WoObj;

typedef struct {
	u32 type;
	u32 flags;
	float pos[3], r;
	bool done;
} WoTrig;

static struct {
	u8* file;
	WoModel* model;
	int nModel;
	WoAnim* anim;
	int nAnim;
	WoObj obj[WO_MAX];
	int nObj;
	WoTrig trig[WO_TRIG_MAX];
	int nTrig;
	int dir;
	int drawn;
	float trainDelay;  // the engine's AnimationMover +0x58
	bool trainIn;      // the player is in the 0x10006 trigger this frame
} s_w;

static u32 rd32(const u8* p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
static float rdf(const u8* p) {
	const u32 v = rd32(p);
	float f;
	memcpy(&f, &v, 4);
	return f;
}

static u32 bstring_hash(const char* s) {
	u32 h = 0xffffffffu;
	while (*s) h = h * 33u + (u8)*s++;
	return h;
}

static int find_model(u32 h) {
	for (int i = 0; i < s_w.nModel; i++)
		if (s_w.model[i].hash == h)
			return s_w.model[i].m ? i : -1;
	return -1;
}

static int find_anim(u32 h, u32 ch) {
	if (!h)
		return -1;
	for (int i = 0; i < s_w.nAnim; i++)
		if (s_w.anim[i].hash == h && s_w.anim[i].ch == ch)
			return i;
	return -1;
}

static bool load_props(const char* gameDir, const char* stream) {
	char path[256];
	snprintf(path, sizeof path, "%s/TRACKS/%s/PROPS.BIN", gameDir, stream);
	FILE* f = fopen(path, "rb");
	if (!f)
		return false;
	fseek(f, 0, SEEK_END);
	const long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	s_w.file = size > 16 ? (u8*)malloc((size_t)size) : NULL;
	const bool ok = s_w.file && fread(s_w.file, 1, (size_t)size, f) == (size_t)size;
	fclose(f);
	if (!ok || memcmp(s_w.file, "WOBJ", 4) || rd32(s_w.file + 4) != 1) {
		wlog("%s: not a PROPS.BIN v1 (run tools/stage.py)", path);
		return false;
	}
	const u32 nm = rd32(s_w.file + 8), na = rd32(s_w.file + 12);
	s_w.model = (WoModel*)calloc(nm ? nm : 1, sizeof(WoModel));
	s_w.anim = (WoAnim*)calloc(na ? na : 1, sizeof(WoAnim));
	if (!s_w.model || !s_w.anim)
		return false;
	u32 p = 16;
	for (u32 i = 0; i < nm; i++) {
		if (p + 8 > (u32)size)
			return false;
		const u32 h = rd32(s_w.file + p), nb = rd32(s_w.file + p + 4);
		p += 8;
		if (nb > (u32)size - p || nb < 0x40)
			return false;
		WoModel* m = &s_w.model[s_w.nModel++];
		m->hash = h;
		char name[32];
		snprintf(name, sizeof name, "prop %08lx", (unsigned long)h);
		m->m = model3d_load_mem(name, s_w.file + p, nb);
		const u8* hd = s_w.file + p;
		float mn[3], mx[3], d2 = 0.0f;
		for (int a = 0; a < 3; a++) {
			mn[a] = rdf(hd + 0x18 + 4 * a);
			mx[a] = rdf(hd + 0x24 + 4 * a);
			m->c[a] = 0.5f * (mn[a] + mx[a]);
			m->mn[a] = mn[a];
			m->mx[a] = mx[a];
			d2 += 0.25f * (mx[a] - mn[a]) * (mx[a] - mn[a]);
		}
		m->r = sqrtf(d2);
		p += (nb + 3u) & ~3u;
	}
	for (u32 i = 0; i < na; i++) {
		if (p + 12 > (u32)size)
			return false;
		WoAnim* a = &s_w.anim[s_w.nAnim];
		a->hash = rd32(s_w.file + p);
		a->ch = rd32(s_w.file + p + 4);
		a->n = (int)rd32(s_w.file + p + 8);
		p += 12;
		if (a->n <= 0 || (u32)a->n * 16u > (u32)size - p)
			return false;
		a->k = (const float*)(s_w.file + p);  // 4-aligned in the file and the buffer
		p += (u32)a->n * 16u;
		s_w.nAnim++;
	}
	return true;
}

// The bChunk walk over TRACKB: containers (high bit) are walked into.
static void walk(const u8* d, u32 lo, u32 hi, int depth) {
	for (u32 off = lo; off + 8 <= hi;) {
		const u32 id = rd32(d + off), n = rd32(d + off + 4);
		if (n > hi - off - 8)
			break;
		const u32 body = off + 8;
		if ((id & 0x80000000u) && depth < 4) {
			walk(d, body, body + n, depth + 1);
		} else if (id == WO_TAG) {
			const u32 a = (body + 15u) & ~15u;
			for (u32 r = a; r + WO_SIZE <= body + n && s_w.nObj < WO_MAX; r += WO_SIZE) {
				const u8* q = d + r;
				if (rd32(q + 0xC) != 0)
					continue;  // a NIS scene's people (crowd.c) or another cohort
				const int mi = find_model(rd32(q + 0x50));
				if (mi < 0)
					continue;
				WoObj* o = &s_w.obj[s_w.nObj++];
				memset(o, 0, sizeof *o);
				o->type = rd32(q);
				o->name = rd32(q + 4);
				o->sound = rd32(q + 0x6c);
				o->cv = rd32(q + 0x08);
				o->flat = rd32(q + 0x68) != 0;
				o->body = -1;
				o->model = mi;
				for (int k = 0; k < 4; k++)
					for (int c = 0; c < 3; c++)
						o->place[k][c] = rdf(q + 0x10 + 16 * k + 4 * c);
				for (int c = 0; c < 3; c++)
					o->anim[c] = find_anim(rd32(q + 0x80 + 4 * c), (u32)c);
				// AnimationMover 0x80181240: a rigid object's speed (0 -> DAT_80285618 1.0) and
				// flags (0 -> 0x12, else | 2).
				const float sp = rdf(q + 0x94);
				const u32 fl = rd32(q + 0x98);
				o->speed = sp != 0.0f ? sp : 1.0f;
				o->flags = fl ? fl | 2u : 0x12u;
				int n = 0;
				for (int c = 0; c < 3; c++)
					if (o->anim[c] >= 0 && s_w.anim[o->anim[c]].n > n)
						n = s_w.anim[o->anim[c]].n;
				o->end = n > 0 ? (float)(n - 1) : 0.0f;
			}
		} else if (id == EV_TRIGGERS) {
			const u32 a = (body + 15u) & ~15u;
			for (u32 r = a; r + 32 <= body + n && s_w.nTrig < WO_TRIG_MAX; r += 32) {
				const u8* q = d + r;
				const u32 t = rd32(q + 4);
				if (t != EV_TRAIN && t != EV_PLANE)
					continue;
				WoTrig* g = &s_w.trig[s_w.nTrig++];
				g->type = t;
				g->flags = rd32(q + 12);
				for (int c = 0; c < 3; c++)
					g->pos[c] = rdf(q + 16 + 4 * c);
				g->r = rdf(q + 28);
				g->done = false;
			}
		}
		off = body + n;
	}
}

bool worldobj_load(const char* gameDir, const char* stream, const u8* trackb, u32 len, bool reverse) {
	worldobj_free();
	s_w.dir = reverse ? 1 : 0;
	if (!trackb || !load_props(gameDir, stream)) {
		worldobj_free();
		return false;
	}
	walk(trackb, 0, len, 0);
	s_w.trainDelay = 99999.0f;  // AnimationMover ctor 0x80181294 (0x80285610)
	for (int i = 0; i < s_w.nTrig; i++)
		wlog("trigger 0x%lx at (%.1f, %.1f, %.1f) r %.1f, directions 0x%lx (race direction %d)",
		     (unsigned long)s_w.trig[i].type, (double)s_w.trig[i].pos[0], (double)s_w.trig[i].pos[1],
		     (double)s_w.trig[i].pos[2], (double)s_w.trig[i].r, (unsigned long)s_w.trig[i].flags, s_w.dir);
	// TrainCar ctor 0x80183ce8: car n (in spawn order) starts at frame 6n; TrainEngine ctor
	// 0x80183e70 and each car's AddTrainCar leave the engine at 6 x the number of cars.
	const u32 hCar = bstring_hash("TrainCar"), hEngine = bstring_hash("TrainEngine");
	int cars = 0;
	for (int i = 0; i < s_w.nObj; i++)
		if (s_w.obj[i].type == hCar)
			s_w.obj[i].frame = TRAIN_CAR_STEP * (float)cars++;
	for (int i = 0; i < s_w.nObj; i++)
		if (s_w.obj[i].type == hEngine)
			s_w.obj[i].frame = TRAIN_CAR_STEP * (float)cars;
	for (int i = 0; i < s_w.nObj; i++)
		if (s_w.obj[i].frame > s_w.obj[i].end)
			s_w.obj[i].frame = s_w.obj[i].end;
	int anim = 0, frozen = 0, sounding = 0;
	for (int i = 0; i < s_w.nObj; i++) {
		const WoObj* o = &s_w.obj[i];
		if (o->anim[0] >= 0 || o->anim[1] >= 0 || o->anim[2] >= 0) {
			anim++;
			frozen += (o->flags & AC_FROZEN) != 0;
		}
		sounding += o->sound != 0;
	}
	wlog("%s: %d models, %d anims; %d objects (%d animated, %d waiting for a trigger, %d sounding), %d triggers",
	     stream, s_w.nModel, s_w.nAnim, s_w.nObj, anim, frozen, sounding, s_w.nTrig);
	return true;
}

void worldobj_free(void) {
	for (int i = 0; i < s_w.nModel; i++)
		model3d_free(s_w.model[i].m);
	free(s_w.model);
	free(s_w.anim);
	free(s_w.file);
	memset(&s_w, 0, sizeof s_w);
}

// SetPlay__14AnimationMover 0x80181ea4 -> CAnimCtrl::SetPlay: the frozen bit off.
static void play_type(u32 type, u32 name) {
	for (int i = 0; i < s_w.nObj; i++)
		if (s_w.obj[i].type == type && (!name || s_w.obj[i].name == name))
			s_w.obj[i].flags &= ~AC_FROZEN;
}

static void object_rows(const WoObj* o, float w[4][3]);

void worldobj_update(float dt, const float player[3]) {
	if (!s_w.nObj)
		return;
	// Car::TriggerEvents 0x80026c04, the player's car. PORT: the plane's trigger fires once, as the
	// car enters it. The train's (0x10006) is asked every frame the car is in it: racescene.c times
	// the start (worldobj_train_triggered) so the train meets the car at the crossing.
	s_w.trainIn = false;
	for (int i = 0; player && i < s_w.nTrig; i++) {
		WoTrig* g = &s_w.trig[i];
		if (g->done || !((g->flags >> (s_w.dir & 0x1f)) & 1u))
			continue;
		const float dx = player[0] - g->pos[0], dy = player[1] - g->pos[1], dz = player[2] - g->pos[2];
		if (dx * dx + dy * dy + dz * dz >= g->r * g->r)
			continue;
		if (g->type == EV_TRAIN) {
			s_w.trainIn = true;
			continue;
		}
		g->done = true;
		if (g->type == EV_PLANE) {
			play_type(bstring_hash("WorldObject"), bstring_hash("XO_PlaneA_1b_01"));
			wlog("the plane takes off");
		}
	}
	// CAnimCtrl::AdvanceAnimTime 0x800856ac.
	for (int i = 0; i < s_w.nObj; i++) {
		WoObj* o = &s_w.obj[i];
		if (o->end <= 0.0f || (o->flags & AC_FROZEN))
			continue;
		const float step = dt * o->speed * ANIM_FPS;
		if (o->flags & AC_LOOP) {
			o->frame += step;
			if (o->frame > o->end)
				o->frame = 0.0f;
			else if (o->frame < 0.0f)
				o->frame = o->end;
		}
		if (o->flags & AC_STOP) {
			if (o->frame + step <= o->end)
				o->frame = o->frame + step < 0.0f ? 0.0f : o->frame + step;
		}
	}
	// The sounding objects' position and velocity (their SoundObject's 3D mix and the trolley's
	// bell read WorldObject::GetPosition / GetVelocity).
	for (int i = 0; i < s_w.nObj; i++) {
		WoObj* o = &s_w.obj[i];
		if (!o->sound)
			continue;
		float w[4][3];
		object_rows(o, w);
		for (int c = 0; c < 3; c++) {
			const float v = o->posSet && dt > 0.0f ? (w[3][c] - o->pos[c]) / dt : 0.0f;
			// a looping anim's wrap is a jump, not a speed
			o->vel[c] = __builtin_fabsf(v) < 60.0f ? v : o->vel[c];
			o->pos[c] = w[3][c];
		}
		o->posSet = true;
	}
}

// MobileTrackPolygon::UpdatePosition 0x8017e43c (the corners through the body's world matrix,
// the plane through the first three) and MobileTopology::Update's box.
static void flat_update(WoObj* o, const float rows[4][3]) {
	for (int k = 0; k < 4; k++)
		for (int c = 0; c < 3; c++)
			o->topW[k][c] = o->top[k][0] * rows[0][c] + o->top[k][1] * rows[1][c] + o->top[k][2] * rows[2][c] + rows[3][c];
	float e1[3], e2[3], nn[3];
	for (int c = 0; c < 3; c++) {
		e1[c] = o->topW[1][c] - o->topW[0][c];
		e2[c] = o->topW[2][c] - o->topW[1][c];
	}
	nn[0] = e1[1] * e2[2] - e1[2] * e2[1];
	nn[1] = e1[2] * e2[0] - e1[0] * e2[2];
	nn[2] = e1[0] * e2[1] - e1[1] * e2[0];
	const float l = sqrtf(nn[0] * nn[0] + nn[1] * nn[1] + nn[2] * nn[2]);
	for (int c = 0; c < 3; c++)
		o->topN[c] = l > 0.0f ? nn[c] / l : 0.0f;
	o->topN[3] = o->topN[0] * o->topW[0][0] + o->topN[1] * o->topW[0][1] + o->topN[2] * o->topW[0][2];
	o->topMin[0] = o->topMax[0] = o->topW[0][0];
	o->topMin[1] = o->topMax[1] = o->topW[0][1];
	for (int k = 1; k < 4; k++)
		for (int c = 0; c < 2; c++) {
			if (o->topW[k][c] < o->topMin[c])
				o->topMin[c] = o->topW[k][c];
			if (o->topW[k][c] > o->topMax[c])
				o->topMax[c] = o->topW[k][c];
		}
}

// WorldObject::SetCollisionVolume 0x8017f790: "BB" (bStringHash, 0x80285120) boxes the model's
// local bounding box (WorldObjectCollisionBody 0x801a2954, GJKBoxPoly); any other hash is
// FindGJKPolytope(hash, no CG), else the stock box -2.217, -0.971, -0.2 .. 2.165, 0.971, 0.624
// (0x80288570..0x80288584; WorldObjectCollisionBody 0x801a282c). Then BuildBoundingVolumes and
// UpdatePosition.
int worldobj_coll_init(CollWorld* w) {
	int n = 0;
	const u32 bb = bstring_hash("BB");
	for (int i = 0; i < s_w.nObj; i++) {
		WoObj* o = &s_w.obj[i];
		o->body = -1;
		o->bodySet = false;
		if (!o->cv || n >= CW_MAX_WOBJ)
			continue;
		CwWobj* b = &w->wobj[n];
		memset(b, 0, sizeof *b);
		if (o->cv == bb) {
			const WoModel* m = &s_w.model[o->model];
			coll_box_init(&b->vol.own, m->mn[0], m->mn[1], m->mn[2], m->mx[0], m->mx[1], m->mx[2]);
			b->vol.prim = &b->vol.own;
		} else {
			b->vol.prim = coll_find(o->cv, NULL);
			if (!b->vol.prim) {
				coll_box_init(&b->vol.own, -2.217f, -0.971f, -0.2f, 2.165f, 0.971f, 0.624f);
				b->vol.prim = &b->vol.own;
			}
		}
		coll_build_bounding_volumes(&b->vol);
		if (o->flat) {
			float mn[3], mx[3];
			coll_bounding_box(b->vol.prim, mn, mx);
			const float c[4][3] = { { mn[0], mn[1], mx[2] }, { mx[0], mn[1], mx[2] },
			                        { mx[0], mx[1], mx[2] }, { mn[0], mx[1], mx[2] } };
			memcpy(o->top, c, sizeof o->top);
			o->terrain = 0;  // WorldObjectCollisionBody::GetTerrainType 0x801a306c
		}
		b->used = true;
		b->enabled = true;
		o->body = n++;
		float rows[4][3];
		object_rows(o, rows);
		memcpy(b->R, rows, sizeof b->R);
		memcpy(b->pos, rows[3], sizeof b->pos);
		coll_world_wobj_moved(w, o->body);
		if (o->flat)
			flat_update(o, rows);
		wlog("collision body %d: object %d (type 0x%08lx) volume 0x%08lx%s%s at (%.1f, %.1f, %.1f), radius %.2f",
		     o->body, i, (unsigned long)o->type, (unsigned long)o->cv,
		     b->vol.prim == &b->vol.own ? (o->cv == bb ? " (its model's box)" : " (the stock box)") : "",
		     o->flat ? ", flat top" : "", (double)b->pos[0], (double)b->pos[1], (double)b->pos[2],
		     (double)b->vol.radiusXY);
	}
	return n;
}

// WorldObjectCollisionBody::Move 0x801a2c0c follows the AnimationMover: the body takes the
// object's world matrix; GetVelocity / GetAngularVelocity (the SpaceNode's) are here the
// differences from the last sync (a looping anim's wrap is a jump, not a speed).
void worldobj_coll_sync(CollWorld* w, float dt) {
	for (int i = 0; i < s_w.nObj; i++) {
		WoObj* o = &s_w.obj[i];
		if (o->body < 0)
			continue;
		CwWobj* b = &w->wobj[o->body];
		if (!b->used)
			continue;
		float rows[4][3];
		object_rows(o, rows);
		float v[3] = { 0, 0, 0 }, av[3] = { 0, 0, 0 };
		if (o->bodySet && dt > 0.0f) {
			for (int c = 0; c < 3; c++)
				v[c] = (rows[3][c] - o->bodyPos[c]) / dt;
			// w = 1/2 sum over the axes of a x da/dt
			for (int a = 0; a < 3; a++) {
				const float* p = o->bodyR[a];
				const float d[3] = { (rows[a][0] - p[0]) / dt, (rows[a][1] - p[1]) / dt, (rows[a][2] - p[2]) / dt };
				av[0] += 0.5f * (p[1] * d[2] - p[2] * d[1]);
				av[1] += 0.5f * (p[2] * d[0] - p[0] * d[2]);
				av[2] += 0.5f * (p[0] * d[1] - p[1] * d[0]);
			}
			if (v[0] * v[0] + v[1] * v[1] + v[2] * v[2] > 60.0f * 60.0f || av[0] * av[0] + av[1] * av[1] + av[2] * av[2] > 100.0f)
				memset(v, 0, sizeof v), memset(av, 0, sizeof av);
		}
		memcpy(o->bodyPos, rows[3], sizeof o->bodyPos);
		memcpy(o->bodyR, rows, sizeof o->bodyR);
		o->bodySet = true;
		memcpy(b->R, rows, sizeof b->R);
		memcpy(b->pos, rows[3], sizeof b->pos);
		memcpy(b->v, v, sizeof b->v);
		memcpy(b->w, av, sizeof b->w);
		coll_world_wobj_moved(w, o->body);
		if (o->flat)
			flat_update(o, rows);  // MobileTopologyUpdate 0x8017dbdc
	}
}

// MobileTrackPolygon::GetAmountOutside (TrackPolygon's 0x8003bb94 on the moved corners): <= 0
// inside. PORT: the largest distance outside an edge of the convex quad.
static float flat_outside(const WoObj* o, const float p[3]) {
	float out = -1e30f;
	for (int k = 0; k < 4; k++) {
		const float* a = o->topW[k];
		const float* b = o->topW[(k + 1) & 3];
		float ex = b[0] - a[0], ey = b[1] - a[1];
		const float l = sqrtf(ex * ex + ey * ey);
		if (l <= 0.0f)
			continue;
		ex /= l;
		ey /= l;
		// the outward side: right of the edge for counter-clockwise corners (o->topN[2] > 0)
		const float d = (p[0] - a[0]) * ey - (p[1] - a[1]) * ex;
		if (d > out)
			out = d;
	}
	return out;
}

float worldobj_mobile_elevation(const float box[4], float z, const float p[3], int* terrain, float n[3], bool* hit) {
	float best = z;
	for (int i = 0; i < s_w.nObj; i++) {
		const WoObj* o = &s_w.obj[i];
		if (!o->flat || o->body < 0 || !o->bodySet)
			continue;
		// bBoundingBoxOverlapping(the coordinate's box, the topology's)
		if (box[0] > o->topMax[0] || o->topMin[0] > box[2] || box[1] > o->topMax[1] || o->topMin[1] > box[3])
			continue;
		// MobileTopology::GetElevation 0x8017e01c: an up-facing polygon (n.z > 0, 0x80285064) the
		// point is not outside of; the plane's z there.
		if (!(o->topN[2] > 0.0f) || !(flat_outside(o, p) <= 0.0f))
			continue;
		const float e = -(o->topN[0] * p[0] + o->topN[1] * p[1] - o->topN[3]) / o->topN[2];
		const float c = p[2] + 1.0f;  // 0x8028505c
		const float cur = best >= c ? best - 50000.0f : best;  // 0x80285060
		const float cand = e >= c ? e - 50000.0f : e;
		if (!(cand > cur) && (!hit || *hit))
			continue;
		best = e;
		if (terrain)
			*terrain = o->terrain;
		if (n)
			memcpy(n, o->topN, 3 * sizeof(float));
		if (hit)
			*hit = true;
	}
	return best;
}

int worldobj_sounding(const char* soundName, float pos[][3], float vel[][3], int max) {
	const u32 h = bstring_hash(soundName);
	int n = 0;
	for (int i = 0; i < s_w.nObj && n < max; i++)
		if (s_w.obj[i].sound == h && s_w.obj[i].posSet) {
			memcpy(pos[n], s_w.obj[i].pos, 12);
			memcpy(vel[n], s_w.obj[i].vel, 12);
			n++;
		}
	return n;
}

static void sample(const WoAnim* a, float f, float out[4]) {
	if (f < 0.0f)
		f = 0.0f;
	int k = (int)f;
	if (k >= a->n - 1) {
		memcpy(out, a->k + 4 * (a->n - 1), 16);
		return;
	}
	const float u = f - (float)k;
	const float* p = a->k + 4 * k;
	const float* q = p + 4;
	float s = 1.0f;
	if (a->ch == 1 && p[0] * q[0] + p[1] * q[1] + p[2] * q[2] + p[3] * q[3] < 0.0f)
		s = -1.0f;
	for (int c = 0; c < 4; c++)
		out[c] = p[c] + (s * q[c] - p[c]) * u;
	if (a->ch == 1) {
		const float n = sqrtf(out[0] * out[0] + out[1] * out[1] + out[2] * out[2] + out[3] * out[3]);
		if (n > 1e-6f)
			for (int c = 0; c < 4; c++)
				out[c] /= n;
	}
}

// Whether a sphere is inside the clip space's four side planes (crowd.c's).
static bool sphere_in_view(const C3D_Mtx* vp, const float p[3], float r) {
	for (int axis = 0; axis < 2; axis++)
		for (int sgn = -1; sgn <= 1; sgn += 2) {
			const float pl[4] = { vp->r[3].x + (float)sgn * vp->r[axis].x, vp->r[3].y + (float)sgn * vp->r[axis].y,
				                  vp->r[3].z + (float)sgn * vp->r[axis].z, vp->r[3].w + (float)sgn * vp->r[axis].w };
			const float len = sqrtf(pl[0] * pl[0] + pl[1] * pl[1] + pl[2] * pl[2]);
			if (len > 0.0f && pl[0] * p[0] + pl[1] * p[1] + pl[2] * p[2] + pl[3] < -r * len)
				return false;
		}
	return true;
}

// AnimationMover::DoTimestep 0x801816fc: the node = the anim's bone (scale, rotation, translation;
// row vectors) x the placement.
static void object_rows(const WoObj* o, float w[4][3]) {
	float t[4] = { 0, 0, 0, 0 }, q[4] = { 0, 0, 0, 1 }, s[4] = { 1, 1, 1, 0 };
	if (o->anim[0] >= 0)
		sample(&s_w.anim[o->anim[0]], o->frame, t);
	if (o->anim[1] >= 0)
		sample(&s_w.anim[o->anim[1]], o->frame, q);
	if (o->anim[2] >= 0)
		sample(&s_w.anim[o->anim[2]], o->frame, s);
	const float x = q[0], y = q[1], z = q[2], ww = q[3];
	const float L[3][3] = { { 1 - 2 * (y * y + z * z), 2 * (x * y + z * ww), 2 * (x * z - y * ww) },
		                    { 2 * (x * y - z * ww), 1 - 2 * (x * x + z * z), 2 * (y * z + x * ww) },
		                    { 2 * (x * z + y * ww), 2 * (y * z - x * ww), 1 - 2 * (x * x + y * y) } };
	for (int r = 0; r < 3; r++)
		for (int c = 0; c < 3; c++)
			w[r][c] = s[r] * (L[r][0] * o->place[0][c] + L[r][1] * o->place[1][c] + L[r][2] * o->place[2][c]);
	for (int c = 0; c < 3; c++)
		w[3][c] = t[0] * o->place[0][c] + t[1] * o->place[1][c] + t[2] * o->place[2][c] + o->place[3][c];
}

static WoObj* train_engine(void) {
	const u32 h = bstring_hash("TrainEngine");
	for (int i = 0; i < s_w.nObj; i++)
		if (s_w.obj[i].type == h)
			return &s_w.obj[i];
	return NULL;
}

static void anim_state(const WoObj* o, WoAnimState* st) {
	st->playing = !(o->flags & AC_FROZEN);
	st->frame = o->frame;
	st->end = o->end;
	st->speed = o->speed;
}

bool worldobj_train(WoAnimState* engine, WoAnimState* tail) {
	const WoObj* e = train_engine();
	if (!e)
		return false;
	anim_state(e, engine);
	*tail = *engine;  // CanThisCarBeatThisAnimation: the engine's own with no cars
	const u32 h = bstring_hash("TrainCar");
	for (int i = 0; i < s_w.nObj; i++)
		if (s_w.obj[i].type == h) {
			anim_state(&s_w.obj[i], tail);
			break;
		}
	return true;
}

bool worldobj_train_engine_pos_at(float frame, float out[3]) {
	const WoObj* e = train_engine();
	if (!e)
		return false;
	WoObj o = *e;
	o.frame = frame;  // CAnimCtrl::PredictPositionAtTime 0x80085a40
	float w[4][3];
	object_rows(&o, w);
	memcpy(out, w[3], 12);
	return true;
}

float worldobj_train_delay(void) { return s_w.trainDelay; }
void worldobj_train_set_delay(float s) { s_w.trainDelay = s; }
bool worldobj_train_triggered(void) { return s_w.trainIn; }

void worldobj_train_start(void) {
	const WoObj* e = train_engine();
	if (e && (e->flags & AC_FROZEN))
		wlog("the train sets off");
	play_type(bstring_hash("TrainCar"), 0);  // SetTrainInMotion 0x80183f94
	play_type(bstring_hash("TrainEngine"), 0);
}

bool worldobj_plane_pos(float out[3]) {
	const u32 name = bstring_hash("XO_PlaneA_1b_01"), type = bstring_hash("WorldObject");
	for (int i = 0; i < s_w.nObj; i++)
		if (s_w.obj[i].type == type && s_w.obj[i].name == name) {
			float w[4][3];
			object_rows(&s_w.obj[i], w);
			memcpy(out, w[3], 12);  // WorldObject::GetPosition: the node's translation
			return true;
		}
	return false;
}

void worldobj_draw(const C3D_Mtx* vp, const float eye[3]) {
	s_w.drawn = 0;
	if (!s_w.nObj)
		return;
	static float rows[WO_MAX][4][3];
	static bool vis[WO_MAX];
	for (int i = 0; i < s_w.nObj; i++) {
		const WoObj* o = &s_w.obj[i];
		const WoModel* m = &s_w.model[o->model];
		object_rows(o, rows[i]);
		const float(*w)[3] = rows[i];
		float c[3];
		for (int k = 0; k < 3; k++)
			c[k] = m->c[0] * w[0][k] + m->c[1] * w[1][k] + m->c[2] * w[2][k] + w[3][k];
		const float dx = c[0] - eye[0], dy = c[1] - eye[1], dz = c[2] - eye[2];
		const float far = WO_DRAW_DIST + m->r;
		vis[i] = dx * dx + dy * dy + dz * dz < far * far && sphere_in_view(vp, c, m->r);
		s_w.drawn += vis[i];
	}
	for (int pass = MODEL3D_OPAQUE; pass <= MODEL3D_BLENDED; pass++)
		for (int i = 0; i < s_w.nObj; i++) {
			if (!vis[i])
				continue;
			const float(*w)[3] = rows[i];
			C3D_Mtx at, mvp;
			Mtx_Zeros(&at);
			for (int r = 0; r < 3; r++) {
				at.r[r].x = w[0][r];
				at.r[r].y = w[1][r];
				at.r[r].z = w[2][r];
				at.r[r].w = w[3][r];
			}
			at.r[3].w = 1.0f;
			Mtx_Multiply(&mvp, vp, &at);
			model3d_draw(s_w.model[s_w.obj[i].model].m, &mvp, (Model3DPass)pass);
		}
}

void worldobj_stats(int* loaded, int* drawn) {
	if (loaded)
		*loaded = s_w.nObj;
	if (drawn)
		*drawn = s_w.drawn;
}
