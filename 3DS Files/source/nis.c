/*
 * nis.c -- the race intro and ending NIS's camera and cars (nis.h, TASKS.md #104).
 */
#include "nis.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crowd.h"
#include "dbglog.h"
#include "topology.h"
#include "trackworld.h"

#define NIS_BANGLE_TO_RAD (float)(2.0 * M_PI / 65536.0)
#define NIS_FPS 30.0f        // r13-0x764c: the NIS clock's frames a second
#define NIS_CAR_SPEED 0.5f   // CreateCarAnimationControllers: CAnimCtrl +0x5C
#define NIS_MAX_CAMS 5
#define NIS_ELEV_SMOOTH 0.03f  // AnimationControllerCameraMover::Update: 0.03 new + 0.97 old

typedef struct {
	u32 frames;
	const float* f;  // frames x {t xyz, q xyzw, s x}
} NisTrack;

typedef struct {
	u32 section, flags, endF, goF, carsF, cams, carMask;
	u32 loopF;  // header +0x78: EndingNisCameraCoordinator's replay frame (NIS2; 0 in NIS1)
	const char* desc;
	NisTrack cam[NIS_MAX_CAMS];
	NisTrack car[4];
} NisScene;

static u8* s_bin;
static u32 s_binLen;
static u32 s_counts[12];
static const u32* s_lists;
static NisScene* s_scenes;
static int s_numScenes;

static const NisScene* s_cur;
static float s_rot[2];      // the scene's eRotateZ: cos, sin
static float s_origin[3];   // the start line marker, z on the road
static float s_time;        // the camera's clock: seconds since the scene began
static float s_carTime;     // the cars' clock (the ending's camera replays, its cars don't)
static float s_elev;        // the camera's smoothed ground elevation
static bool s_elevSet;
static TopoCoord* s_coord;
// #104: the scene's people (crowd.c), their clock (seconds since ActivateNis: neither the
// countdown's jump nor the ending's replay moves it) and their ground probe's coordinate.
static Crowd* s_crowd;
static float s_crowdTime;
static TopoCoord* s_crowdCoord;
static char s_dir[200];

static void nlog(const char* fmt, ...) {
	char b[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	dbglog_line("nis: ", b);
}

static u32 rd32(u32 off) {
	u32 v;
	memcpy(&v, s_bin + off, 4);
	return v;
}

static bool take_track(u32* off, NisTrack* t) {
	if (*off + 4 > s_binLen)
		return false;
	t->frames = rd32(*off);
	*off += 4;
	if (t->frames == 0 || *off + t->frames * 32 > s_binLen)
		return false;
	t->f = (const float*)(s_bin + *off);
	*off += t->frames * 32;
	return true;
}

void nis_free(void) {
	nis_end();
	free(s_scenes);
	free(s_bin);
	free(s_coord);
	free(s_crowdCoord);
	s_crowdCoord = NULL;
	s_scenes = NULL;
	s_bin = NULL;
	s_coord = NULL;
	s_lists = NULL;
	s_numScenes = 0;
	s_binLen = 0;
}

bool nis_load(const char* gameDir) {
	nis_free();
	snprintf(s_dir, sizeof(s_dir), "%s", gameDir);
	char path[256];
	snprintf(path, sizeof(path), "%s/GLOBAL/NIS.BIN", gameDir);
	FILE* f = fopen(path, "rb");
	if (!f) {
		nlog("no GLOBAL/NIS.BIN -- races start without their intro (stage.py packs it)");
		return false;
	}
	fseek(f, 0, SEEK_END);
	const long len = ftell(f);
	fseek(f, 0, SEEK_SET);
	s_bin = len > 0x38 ? (u8*)malloc((size_t)len) : NULL;
	if (!s_bin || fread(s_bin, 1, (size_t)len, f) != (size_t)len || (memcmp(s_bin, "NIS1", 4) != 0 && memcmp(s_bin, "NIS2", 4) != 0)) {
		fclose(f);
		nlog("GLOBAL/NIS.BIN: unreadable or not NIS1 / NIS2 (%ld bytes)", len);
		nis_free();
		return false;
	}
	fclose(f);
	s_binLen = (u32)len;
	const bool v2 = s_bin[3] == '2';  // NIS2: header +0x70 / +0x74 / +0x78 after the frames
	const u32 n = rd32(4);
	u32 total = 0;
	for (int i = 0; i < 12; i++)
		total += s_counts[i] = rd32(8 + 4 * i);
	u32 off = 0x38;
	s_lists = (const u32*)(s_bin + off);
	off += total * 4;
	s_scenes = (NisScene*)calloc(n ? n : 1, sizeof(NisScene));
	if (!s_scenes || off > s_binLen) {
		nis_free();
		return false;
	}
	for (u32 i = 0; i < n; i++) {
		const u32 hl = v2 ? 40 : 28;
		if (off + hl + 64 > s_binLen)
			break;
		NisScene* sc = &s_scenes[s_numScenes];
		sc->section = rd32(off);
		sc->flags = rd32(off + 4);
		sc->endF = rd32(off + 8);
		sc->goF = rd32(off + 12);
		sc->carsF = rd32(off + 16);
		sc->loopF = v2 ? rd32(off + 28) : 0;
		sc->cams = rd32(off + hl - 8);
		sc->carMask = rd32(off + hl - 4);
		sc->desc = (const char*)(s_bin + off + hl);
		off += hl + 64;
		bool ok = sc->cams <= NIS_MAX_CAMS;
		for (u32 c = 0; ok && c < sc->cams; c++)
			ok = take_track(&off, &sc->cam[c]);
		for (int c = 0; ok && c < 4; c++)
			if (sc->carMask & (1u << c))
				ok = take_track(&off, &sc->car[c]);
		if (!ok) {
			nlog("GLOBAL/NIS.BIN: scene %u is cut short -- %d scenes kept", sc->section, s_numScenes);
			break;
		}
		s_numScenes++;
	}
	s_coord = (TopoCoord*)malloc(sizeof(TopoCoord));
	s_crowdCoord = (TopoCoord*)malloc(sizeof(TopoCoord));
	nlog("%d scenes, %u bytes", s_numScenes, s_binLen);
	return s_numScenes > 0;
}

static const NisScene* find_scene(int section) {
	for (int i = 0; i < s_numScenes; i++)
		if ((int)s_scenes[i].section == section)
			return &s_scenes[i];
	return NULL;
}

int nis_pick_intro(int numCars, int playerStart, int rnd) {
	if (!s_lists)
		return 0;
	// LoadIntroNis 0x80086890: the list by the car count, then the player's start position.
	int b;
	switch (numCars) {
	case 4: b = playerStart == 3 ? 0 : playerStart == 2 ? 2 : playerStart == 4 ? 3 : 1; break;
	case 3: b = playerStart == 3 ? 4 : playerStart == 2 ? 6 : 5; break;
	case 2: b = playerStart == 2 ? 8 : 7; break;
	default: b = 9; break;
	}
	u32 first = 0;
	for (int i = 0; i < b; i++)
		first += s_counts[i];
	if (s_counts[b] == 0)
		return 0;
	if (rnd < 0)
		rnd = -rnd;
	// PORT: a picked scene the pack left out (W38 has no camera) falls to the next in the list.
	for (u32 k = 0; k < s_counts[b]; k++) {
		const int sec = (int)s_lists[first + ((u32)rnd + k) % s_counts[b]];
		const NisScene* sc = find_scene(sec);
		if (sc && sc->cams > 0)
			return sec;
	}
	return 0;
}

int nis_pick_ending(int racingCars, bool won, int track, int rnd) {
	// LoadEndingNis 0x80086cd4 (one player; two: 0x912): the defaults set by NisSceneManager's
	// static init 0x80088104 (r13-0x5858 .. -0x5844).
	int sec = 0x912;  // "End Win - Drive into crowd"
	if (racingCars == 1)
		sec = 0x916;  // "Only Car - Loss" (PORT: FEDatabase +0x2eedc's 0x912 case not ported)
	else if (track == 0x450)
		sec = won ? 0x912 : 0x913;
	else if (s_lists) {
		const int b = won ? 10 : 11;  // the mapper's win / loss lists
		u32 first = 0;
		for (int i = 0; i < b; i++)
			first += s_counts[i];
		if (rnd < 0)
			rnd = -rnd;
		for (u32 k = 0; k < s_counts[b]; k++) {
			const int c = (int)s_lists[first + ((u32)rnd + k) % s_counts[b]];
			const NisScene* sc = find_scene(c);
			if (sc && sc->cams > 0)
				return c;
		}
	}
	return sec;
}

bool nis_begin(int section, bool reverse, int markerParam) {
	nis_end();
	const NisScene* sc = find_scene(section);
	if (!sc || sc->cams == 0) {
		nlog("scene %d: not in NIS.BIN", section);
		return false;
	}
	// FindNisStartingMatrix 0x80087cc4: the start line marker, the road's elevation there.
	const char* name = reverse ? "BackwardStartLine" : "ForwardStartLine";
	int idx = 0;
	if (reverse) {
		for (int i = 0, n = trackworld_marker_count(name); i < n; i++) {
			int pr = 0;
			if (trackworld_marker(name, i, NULL, &pr, NULL) && pr == markerParam) {
				idx = i;
				break;
			}
		}
	}
	float mp[3] = { 0, 0, 0 };
	u16 ang = 0;
	if (!trackworld_marker(name, idx, mp, NULL, &ang)) {
		nlog("scene %d: no %s marker -- no intro", section, name);
		return false;
	}
	if (!s_coord)
		return false;
	topo_coord_init(s_coord);
	mp[2] = trackworld_elevation(s_coord, mp, NULL, NULL, NULL);
	memcpy(s_origin, mp, sizeof(s_origin));
	s_rot[0] = cosf((float)ang * NIS_BANGLE_TO_RAD);
	s_rot[1] = sinf((float)ang * NIS_BANGLE_TO_RAD);
	s_cur = sc;
	s_time = s_carTime = 0.0f;
	s_elevSet = false;
	// LaunchCohort(section): the scene's NISCrowd / NISFlagGirl WorldObjects.
	s_crowd = crowd_load(s_dir, (int)sc->section);
	s_crowdTime = 0.0f;
	if (s_crowdCoord)
		topo_coord_init(s_crowdCoord);
	nlog("scene %u \"%s\": %u cameras, cars 0x%x, frames cars %u go %u end %u; %s %.1f %.1f %.1f bAngle %u",
		sc->section, sc->desc, sc->cams, sc->carMask, sc->carsF, sc->goF, sc->endF, name,
		(double)mp[0], (double)mp[1], (double)mp[2], ang);
	return true;
}

void nis_end(void) {
	s_cur = NULL;
	s_time = s_carTime = 0.0f;
	crowd_free(s_crowd);
	s_crowd = NULL;
}

bool nis_active(void) {
	return s_cur != NULL;
}

int nis_cars_done_frame(void) {
	return s_cur ? (int)s_cur->carsF : 0;
}

int nis_go_frame(void) {
	return s_cur ? (int)s_cur->goF : 0;
}

int nis_end_frame(void) {
	return s_cur ? (int)s_cur->endF : 0;
}

static bool cuts_done(float t) {
	float fr = t * NIS_FPS;
	for (u32 c = 0; c < s_cur->cams; c++) {
		const float n = (float)(s_cur->cam[c].frames - 1 > 0 ? s_cur->cam[c].frames - 1 : 1);
		if (fr <= n)
			return false;
		fr -= n;
	}
	return true;
}

void nis_update(float dt) {
	if (!s_cur)
		return;
	s_time += dt;
	s_carTime += dt;
	s_crowdTime += dt;
	// EndingNisCameraCoordinator::Update 0x8008b9cc: once the cuts are over, ResetToBeginning and
	// JumpAhead to header +0x78 (the win scenes' 550 of 551 frames: the last shot holds).
	if ((s_cur->flags & 2) && cuts_done(s_time))
		s_time = (float)s_cur->loopF / NIS_FPS;
}

bool nis_ending(void) {
	return s_cur && (s_cur->flags & 2);
}

float nis_time(void) {
	return s_time;
}

void nis_jump_to_countdown(void) {
	if (s_cur && s_time < (float)s_cur->carsF / NIS_FPS)
		s_time = s_carTime = (float)s_cur->carsF / NIS_FPS;
}

// A track's sample at frame `fr` (clamped), t and q blended between the whole frames.
static void sample(const NisTrack* t, float fr, float out[8]) {
	if (fr < 0.0f)
		fr = 0.0f;
	const float last = (float)(t->frames - 1);
	if (fr > last)
		fr = last;
	const u32 i = (u32)fr;
	const float a = fr - (float)i;
	const float* p = t->f + i * 8;
	if (a <= 0.0f || i + 1 >= t->frames) {
		memcpy(out, p, 32);
		return;
	}
	const float* q = p + 8;
	const float sgn = p[3] * q[3] + p[4] * q[4] + p[5] * q[5] + p[6] * q[6] < 0.0f ? -1.0f : 1.0f;
	for (int k = 0; k < 8; k++) {
		const float qk = (k >= 3 && k < 7) ? q[k] * sgn : q[k];
		out[k] = p[k] + (qk - p[k]) * a;
	}
	const float l = sqrtf(out[3] * out[3] + out[4] * out[4] + out[5] * out[5] + out[6] * out[6]);
	if (l > 0.0f)
		for (int k = 3; k < 7; k++)
			out[k] /= l;
}

// The sample's matrix (rows 0..2, row vectors) in the world: quat rows, then eRotateZ.
static void world_rows(const float s[8], float r[3][3]) {
	const float x = s[3], y = s[4], z = s[5], w = s[6];
	const float m[3][3] = {
		{ 1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w) },
		{ 2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w) },
		{ 2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y) },
	};
	const float c = s_rot[0], sn = s_rot[1];
	for (int i = 0; i < 3; i++) {
		r[i][0] = m[i][0] * c - m[i][1] * sn;
		r[i][1] = m[i][0] * sn + m[i][1] * c;
		r[i][2] = m[i][2];
	}
}

static void world_pos(const float s[8], float p[2]) {
	const float c = s_rot[0], sn = s_rot[1];
	p[0] = s[0] * c - s[1] * sn + s_origin[0];
	p[1] = s[0] * sn + s[1] * c + s_origin[1];
}

bool nis_camera(float eye[3], float look[3], float up[3], u16* fov) {
	if (!s_cur)
		return false;
	// AnimationControllerCameraMover: the cuts one after another (JumpAhead when one ends).
	float fr = s_time * NIS_FPS;
	u32 c = 0;
	while (c < s_cur->cams && fr > (float)(s_cur->cam[c].frames - 1)) {
		fr -= (float)(s_cur->cam[c].frames - 1 > 0 ? s_cur->cam[c].frames - 1 : 1);
		c++;
	}
	if (c >= s_cur->cams)
		return false;
	float smp[8], r[3][3];
	sample(&s_cur->cam[c], fr, smp);
	world_rows(smp, r);
	world_pos(smp, eye);
	// The road under the eye, smoothed after the first frame, plus the anim's own height.
	float p[3] = { eye[0], eye[1], s_origin[2] + smp[2] };
	bool hit = false;
	const float g = s_coord ? trackworld_elevation(s_coord, p, NULL, NULL, &hit) : s_origin[2];
	const float gz = hit ? g : s_origin[2];
	if (!s_elevSet) {
		s_elev = gz;
		s_elevSet = true;
	} else {
		s_elev = NIS_ELEV_SMOOTH * gz + (1.0f - NIS_ELEV_SMOOTH) * s_elev;
	}
	eye[2] = s_elev + smp[2];
	for (int k = 0; k < 3; k++) {
		look[k] = eye[k] - r[2][k];
		up[k] = r[1][k];
	}
	// Camera +0xc4: 2 atan(36.01 / 2 s), the focal length s in mm.
	*fov = 0;
	if (smp[7] > 1.0f)
		*fov = (u16)(int)(2.0f * atanf(36.01f / (2.0f * smp[7])) / NIS_BANGLE_TO_RAD);
	return true;
}

bool nis_car(int start, float pos[2], u16* heading) {
	if (!s_cur || start < 1 || start > 4 || !(s_cur->carMask & (1u << (start - 1))))
		return false;
	float smp[8], r[3][3];
	sample(&s_cur->car[start - 1], s_carTime * NIS_FPS * NIS_CAR_SPEED, smp);
	world_rows(smp, r);
	world_pos(smp, pos);
	*heading = (u16)(int)(atan2f(r[0][1], r[0][0]) / NIS_BANGLE_TO_RAD);
	return true;
}

bool nis_car_heading_ahead(int start, float ahead, u16* heading) {
	if (!s_cur || start < 1 || start > 4 || !(s_cur->carMask & (1u << (start - 1))))
		return false;
	float smp[8], r[3][3];
	sample(&s_cur->car[start - 1], (s_carTime + ahead) * NIS_FPS * NIS_CAR_SPEED, smp);
	world_rows(smp, r);
	*heading = (u16)(int)(atan2f(r[0][1], r[0][0]) / NIS_BANGLE_TO_RAD);
	return true;
}

// The road under a person (crowd_ground_source): TopologyCoordinate::GetElevation.
static bool crowd_ground(const float p[3], float* outZ) {
	if (!s_crowdCoord)
		return false;
	bool hit = false;
	const float z = trackworld_elevation(s_crowdCoord, p, NULL, NULL, &hit);
	if (hit)
		*outZ = z;
	return hit;
}

void nis_draw_crowd(const C3D_Mtx* vp, const float eye[3], const Model3DLight* light) {
	if (!s_cur || !s_crowd)
		return;
	// FindNisStartingMatrix: eRotateZ by the marker's angle, at the marker on the road.
	const float scene[4][3] = {
		{ s_rot[0], s_rot[1], 0.0f },
		{ -s_rot[1], s_rot[0], 0.0f },
		{ 0.0f, 0.0f, 1.0f },
		{ s_origin[0], s_origin[1], s_origin[2] },
	};
	crowd_ground_source(crowd_ground);
	crowd_draw(s_crowd, s_crowdTime, vp, scene, eye, light);
}

int nis_crowd_stats(int* inView, float* skinMs) {
	if (inView)
		*inView = crowd_in_view(s_crowd);
	if (skinMs)
		*skinMs = (float)crowd_skin_ticks(s_crowd) / (float)(SYSCLOCK_ARM11 / 1000);
	return crowd_count(s_crowd);
}
