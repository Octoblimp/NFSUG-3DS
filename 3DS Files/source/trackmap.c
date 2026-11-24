// trackmap -- retail's TrackMap (Speed.elf TrackMap.cpp, 0x8019e394..0x801a0aa4). New for
// NFSUG-3DS (TASKS.md #63); see trackmap.h.
//
// The map is the track's TRACK%d_MAP texture drawn into HUD_SingleRace's track_map_placeholder
// rectangle: tilted back in mode 1 (MapToScreen's eRotateX and divide), turned with the camera
// (GetAngle: a cubic chase of the camera's direction), zoomed around the player's car (DrawMap's
// GetBoxOnMap), with a marker for the start line, each AI racer and the player (DrawMarker),
// clipped to the rectangle on the CPU (ClipPolygon) and drawn as screen-space ePolys
// (eViewPlatInterface::Render 0x80006770), here through model3d_hud_poly.
//
// Retail's ePoly screen is 640x480 (ConvertFEngCoordinatesToEPoly 0x8010617c: FEng + (320,
// 240)); trackmap_render maps it onto the 3DS screen as the HUD's canvas is.
#include "trackmap.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "carparts.h"
#include "dbglog.h"
#include "drivecam.h"
#include "model3d.h"
#include "race.h"
#include "racescene.h"
#include "trackinfo.h"

static void tlog(const char* fmt, ...) {
	char b[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	dbglog_line("trackmap: ", b);
}

// TrackMapModeInfo 0x8035062c, 0x3c bytes a mode, as InitTrackMapModeInfo 0x801a0aa4 fills it.
typedef struct {
	u16 rotX;             // +0x00: MapToScreen's eRotateX
	float d;              // +0x04: the perspective distance
	float ox, oy;         // +0x08 / +0x0c: the screen offset
	float extraW, extraH; // +0x10 / +0x14: added to the half size
	float zoomA, zoomB;   // +0x18 / +0x1c: the zoomed box ahead / behind the car (map units)
	u8 zoomToTarget;      // +0x20
	float markerSize;     // +0x24
	float startW, startH; // +0x28 / +0x2c: the start and finish line markers
	u8 rotate;            // +0x30: turn with the camera
	u8 zoomed;            // +0x31
	u8 markersRotate;     // +0x32
	float alpha;          // +0x34: the map's alpha scale
	u8 visible;           // +0x38
	u8 overlay;           // +0x39: MAPBACK under, TRACKMAPFRAME over
} ModeInfo;

static const ModeInfo k_modes[12] = {
	{ 0xffff, 200, 0, 0, 150, 0, 1, 1, 0, 0.07f, 0.044977f, 0.149972f, 0, 0, 0, 1.0f, 1, 0 },
	{ 0xd57a, 200, 0, -20, 37, 75, 0.564014f, 0.283737f, 0, 0.09589f, 0.024999f, 0.134995f, 1, 1, 1, 0.2f, 1, 0 },
	{ 0xd5da, 200, 0, -12, 25.5f, 49.3568f, 0.441781f, 0.202055f, 0, 0.09589f, 0.03499f, 0.169987f, 0, 1, 1, 0.2f, 1, 0 },
	{ 0xffff, 200, 0, 0, 30, 30, 0.33f, 0.33f, 0, 0.1f, 0.039982f, 0.18498f, 1, 1, 1, 0.2f, 1, 0 },
	{ 0xffff, 200, 0, 0, 15, 15, 0.33f, 0.33f, 0, 0.1f, 0.03998f, 0.194978f, 0, 1, 1, 0.2f, 1, 0 },
	{ 0xffff, 200, 0, 0, 0, 0, 1, 1, 0, 0.06f, 0.03f, 0.095f, 0, 0, 1, 0.29f, 1, 0 },
	{ 0 },  // 6: off
	{ 0xffff, 200, 0, 0, 0, 0, 1, 1, 0, 0.07f, 0.044977f, 0.149972f, 0, 0, 0, 0.2f, 1, 0 },
	{ 0xffff, 200, 0, 0, 0, 0, 1, 1, 0, 0.07f, 0.044977f, 0.149972f, 0, 0, 0, 0.2f, 1, 0 },
	{ 0xffff, 200, 0, 0, 0, 0, 1, 1, 0, 0.06f, 0.03f, 0.095f, 0, 0, 1, 0.29f, 1, 0 },
	{ 0xffff, 200, 0, 0, 30, 30, 0.33f, 0.33f, 1, 0.1f, 0.039982f, 0.18498f, 1, 1, 1, 0.2f, 1, 0 },
	{ 0xffff, 200, 0, 0, 100, 0, 0, 0, 0, 0.06f, 0.039982f, 0.18498f, 0, 0, 1, 1.0f, 1, 0 },
};

// TrackMapMarkerColour (RGB): TrackMapMarkerInfo 0x803508fc and the entries after it.
static const u8 k_colPlayer[3] = { 0xac, 0x35, 0x00 };     // 0x803508fc
static const u8 k_colSpecial[3] = { 0x00, 0x00, 0xff };    // 0x80350902 (DriverInfo +0xc54 == 1)
static const u8 k_colAi[3] = { 0x00, 0x42, 0xff };         // 0x80350905
static const u8 k_colTraffic[3] = { 0x00, 0x00, 0x80 };    // 0x80350908
static const u8 k_colLine[3] = { 0x84, 0xa9, 0xeb };       // 0x8035090e: start / finish
static const u8 k_colTarget[3] = { 0x00, 0x40, 0x7a };     // 0x80350911
// OnePlayerTrackMapModes 0x802c5940.
static const int k_onePlayerModes[5] = { 1, 3, 11, 5, 6 };

enum { TX_MAP, TX_MARKER, TX_MARKERB, TX_FRAME, TX_BACK, TX_START, TX_BKG, TX_COUNT };
static const char* const k_texName[TX_COUNT] = { NULL, "CAR_MARKER", "CAR_MARKERB", "TRACKMAPFRAME", "MAPBACK",
	"START_LINE", "BKGBMP" };

typedef struct {
	const TexPackEntry* e;  // the pack's record (NULL: missing)
	C3D_Tex tex;
	Tex3DS_SubTexture sub;
	bool decoded, failed;
} Tex;

static Tex s_tex[TX_COUNT];
static int s_texTrack = -1;

// TrackMap (0xbc bytes), the members the port keeps.
static struct {
	bool exists;
	float state[2];       // +0x00: the angle chase's position (a direction)
	float vel[2];         // +0x08: and its velocity
	int last;             // +0x10: WorldTimer at the last GetAngle
	u16 mapRot;           // +0x14: the bMatrix4 eRotateZ(TrackInfo +0x98) -- kept as the angle
	float cx, cy;         // +0x5c / +0x60: the placeholder's centre (ePoly)
	float hw, hh;         // +0x64 / +0x68: its half size
	const u8* ti;         // +0x98: TrackInfo
	float zoom[2];        // +0xa0 / +0xa4
	float dragA, dragB;   // +0xa8 / +0xac: the start / finish lines' v
	bool enabled;         // +0xb0
	int requested;        // +0xb4
	int mode;             // +0xb8
	bool opaque;          // PORT: drawn with alpha scale 1 (trackmap_set_opaque)
} s_tm;

static const TexPackEntry* (*s_find)(u32);

static bool tex_ready(int i) {
	Tex* t = &s_tex[i];
	if (t->decoded)
		return true;
	if (t->failed || !t->e)
		return false;
	// The decoded texture is clamped at its edges (texpack.c), so the zoomed map's box past the
	// map's border repeats the border texels. PORT: the GameCube's wrap mode for it is not checked.
	t->decoded = texpack_decode_entry(t->e, 0, false, &t->tex, &t->sub);
	t->failed = !t->decoded;
	if (t->failed)
		tlog("%s: not decoded", i == TX_MAP ? "the map" : k_texName[i]);
	return t->decoded;
}

void trackmap_free_textures(void) {
	for (int i = 0; i < TX_COUNT; i++) {
		if (s_tex[i].decoded)
			C3D_TexDelete(&s_tex[i].tex);
		memset(&s_tex[i], 0, sizeof s_tex[i]);
	}
	s_texTrack = -1;
}

void trackmap_load_textures(int track, TrackMapFind find) {
	trackmap_free_textures();
	s_find = find;
	if (!find)
		return;
	char name[32];
	snprintf(name, sizeof name, "TRACK%d_MAP", track);  // the ctor's bSPrintf of TrackInfo +0x6c
	int got = 0;
	for (int i = 0; i < TX_COUNT; i++) {
		s_tex[i].e = find(cp_hash(i == TX_MAP ? name : k_texName[i]));
		got += s_tex[i].e != NULL;
	}
	// The ones a mode can draw now, so the first frame of the map does not wait on the card.
	tex_ready(TX_MAP);
	tex_ready(TX_MARKER);
	tex_ready(TX_MARKERB);
	tex_ready(TX_START);
	s_texTrack = track;
	tlog("%s: %d of %d textures (map %dx%d blend %d usage %d)", name, got, TX_COUNT,
	     s_tex[TX_MAP].e ? s_tex[TX_MAP].e->width : 0, s_tex[TX_MAP].e ? s_tex[TX_MAP].e->height : 0,
	     s_tex[TX_MAP].e ? s_tex[TX_MAP].e->alphaBlend : -1, s_tex[TX_MAP].e ? s_tex[TX_MAP].e->alphaUsage : -1);
}

// eRotateZ's row-vector turn (x' = x c - y s, y' = x s + y c) with eCreateRotationZ's sine.
static void rotz(u16 a, float x, float y, float* ox, float* oy) {
	float s, c;
	drivecam_rot_sc(a, &s, &c);
	*ox = x * c - y * s;
	*oy = x * s + y * c;
}

// TrackMap::GetCarUVPosition 0x801a02c0: (x, -y) through the map's rotation, then the TrackInfo
// offset (+0x8c, +0x90) and scale (+0x94).
static void car_uv(const float pos[3], float uv[2]) {
	float x, y;
	rotz(s_tm.mapRot, pos[0], -pos[1], &x, &y);
	const float scale = ti_map_float(s_tm.ti, 2);
	uv[0] = (x - ti_map_float(s_tm.ti, 0)) / scale;
	uv[1] = (y + ti_map_float(s_tm.ti, 1)) / scale;
}

// TrackMap::GetBoxOnMap 0x801a0364: the corners (p4, p1), (-p3, p1), (-p3, -p2), (p4, -p2) turned
// by `ang` and moved to `c` (eRotateZ then eCreateTranslationMatrix, eMulMatrix).
static void box_on_map(float p1, float p2, float p3, float p4, const float c[2], u16 ang, float out[4][2]) {
	const float k[4][2] = { { p4, p1 }, { -p3, p1 }, { -p3, -p2 }, { p4, -p2 } };
	for (int i = 0; i < 4; i++) {
		rotz(ang, k[i][0], k[i][1], &out[i][0], &out[i][1]);
		out[i][0] += c[0];
		out[i][1] += c[1];
	}
}

// The GameCube's quantised store to a byte (psq_st through qr2: the u8 type, saturating). PORT:
// the conversion truncates here; the paired-single unit's rounding is not checked.
static u8 q_u8(float f) {
	if (!(f > 0.0f))
		return 0;
	if (f >= 255.0f)
		return 255;
	return (u8)f;
}

// An ePoly as the map builds it: screen x y (ePoly pixels), the texcoords (u, v, q), RGBA bytes.
typedef struct {
	float xy[4][2];
	float uvq[4][3];
	u8 rgba[4][4];
} Poly;

// ePoly::ePoly: colour 0x80808080, UVs (0,0) (1,0) (1,1) (0,1) with q 1.
static void poly_init(Poly* p) {
	static const float uv[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
	memset(p, 0, sizeof *p);
	for (int i = 0; i < 4; i++) {
		p->uvq[i][0] = uv[i][0];
		p->uvq[i][1] = uv[i][1];
		p->uvq[i][2] = 1.0f;
		memset(p->rgba[i], 0x80, 4);
	}
}

// TrackMap::MapToScreen 0x801a04dc: the mode's eRotateX on each vertex (in place), its divide by
// z + d, onto the placeholder's centre plus the mode's offset; and each vertex's alpha, 0x80 where
// z <= 0, else fading out (1 - z / ((hh + extraH) / 1.5)) x 128.
static void map_to_screen(Poly* p, float v[4][3]) {
	const ModeInfo* m = &k_modes[s_tm.mode];
	const float sx = s_tm.cx + m->ox, sy = s_tm.cy + m->oy;
	float s, c;
	drivecam_rot_sc(m->rotX, &s, &c);
	for (int i = 0; i < 4; i++) {
		const float y = v[i][1] * c - v[i][2] * s;
		const float z = v[i][1] * s + v[i][2] * c;
		v[i][1] = y;
		v[i][2] = z;
	}
	for (int i = 0; i < 4; i++) {
		p->xy[i][0] = v[i][0] * m->d / (v[i][2] + m->d) + sx;
		p->xy[i][1] = v[i][1] * m->d / (v[i][2] + m->d) + sy;
		p->rgba[i][3] = v[i][2] <= 0.0f ? 0x80 : q_u8((1.0f - v[i][2] / ((s_tm.hh + m->extraH) / 1.5f)) * 128.0f);
	}
}

// What trackmap_render maps the ePoly screen with.
static float s_scale, s_left, s_top;
// PORT (the user, 2026-11-23: the map across the bottom screen's width): the placeholder's width
// times this for the clip and the zoomed map's quad, the map's texture box widened with it so a
// texel stays the same size (more of the map either side, not stretched); markers unchanged.
static float s_wide = 1.0f;

void trackmap_set_wide(float k) {
	s_wide = k > 1.0f ? k : 1.0f;
}

// TrackMap::ClipPolygon 0x8019fae4: the polygon cut to the placeholder rectangle (left, top,
// right, bottom edges in turn; each edge keeps the points on its inner side and adds the crossing
// where an edge of the polygon leaves or enters it, interpolating x y, u v q and the alpha byte
// linearly), then drawn from its topmost point (the leftmost of a tie within 0.001) as a fan --
// retail's run of ePolys (0, k, k + 1, k + 2) with eViewPlatInterface::Render mode 0x61,
// psModulateNormalAsSTQ; RGB is the polygon's own (each vertex's, constant here).
#define CLIP_MAX 16
static void clip_polygon(const Poly* p, int texIdx) {
	if (!tex_ready(texIdx))
		return;
	float xy[CLIP_MAX][2], uvq[CLIP_MAX][3], a[CLIP_MAX];
	int n = 4;
	for (int i = 0; i < 4; i++) {
		memcpy(xy[i], p->xy[i], sizeof xy[i]);
		memcpy(uvq[i], p->uvq[i], sizeof uvq[i]);
		a[i] = p->rgba[i][3];
	}
	const float x0 = s_tm.cx - s_tm.hw * s_wide, x1 = s_tm.cx + s_tm.hw * s_wide;
	const float y0 = s_tm.cy - s_tm.hh, y1 = s_tm.cy + s_tm.hh;
	for (int edge = 0; edge < 4 && n > 0; edge++) {
		float oxy[CLIP_MAX][2], ouvq[CLIP_MAX][3], oa[CLIP_MAX];
		int m = 0;
		const int axis = (edge & 1) ? 1 : 0;  // left / right: x; top / bottom: y
		const float lim = edge == 0 ? x0 : edge == 1 ? y0 : edge == 2 ? x1 : y1;
		const bool keepGreater = edge < 2;
#define INSIDE(q) (keepGreater ? (q)[axis] >= lim : (q)[axis] <= lim)
		for (int cur = 0, prev = n - 1; cur < n; prev = cur++) {
			const bool inCur = INSIDE(xy[cur]), inPrev = INSIDE(xy[prev]);
			if (inPrev && m < CLIP_MAX) {
				memcpy(oxy[m], xy[prev], sizeof oxy[m]);
				memcpy(ouvq[m], uvq[prev], sizeof ouvq[m]);
				oa[m] = a[prev];
				m++;
			}
			if (inCur != inPrev && m < CLIP_MAX) {
				// From the current point towards the previous one (retail's EmitPoint order).
				const float t = (lim - xy[cur][axis]) / (xy[prev][axis] - xy[cur][axis]);
				for (int k = 0; k < 2; k++)
					oxy[m][k] = xy[cur][k] + t * (xy[prev][k] - xy[cur][k]);
				for (int k = 0; k < 3; k++)
					ouvq[m][k] = uvq[cur][k] + t * (uvq[prev][k] - uvq[cur][k]);
				oa[m] = (float)q_u8(a[cur] + t * (a[prev] - a[cur]));
				m++;
			}
		}
#undef INSIDE
		n = m;
		memcpy(xy, oxy, sizeof(float) * 2 * (size_t)n);
		memcpy(uvq, ouvq, sizeof(float) * 3 * (size_t)n);
		memcpy(a, oa, sizeof(float) * (size_t)n);
	}
	if (n < 3)
		return;
	int start = 0;
	for (int i = 1; i < n; i++)
		if (xy[i][1] < xy[start][1] || (fabsf(xy[i][1] - xy[start][1]) <= 0.001f && xy[i][0] < xy[start][0]))
			start = i;
	const Tex* t = &s_tex[texIdx];
	const float su = t->sub.right - t->sub.left, sv = t->sub.bottom - t->sub.top;
	Model3DHudVert v[CLIP_MAX];
	for (int k = 0; k < n; k++) {
		const int i = (start + k) % n;
		v[k].x = xy[i][0] * s_scale + s_left;
		v[k].y = xy[i][1] * s_scale + s_top;
		v[k].q = uvq[i][2];
		// The C2D subtexture's corners: the STQ's (u, v) put onto it, q-weighted.
		v[k].s = t->sub.left * uvq[i][2] + uvq[i][0] * su;
		v[k].t = t->sub.top * uvq[i][2] + uvq[i][1] * sv;
		v[k].rgba[0] = p->rgba[0][0];
		v[k].rgba[1] = p->rgba[0][1];
		v[k].rgba[2] = p->rgba[0][2];
		v[k].rgba[3] = a[i];
	}
	model3d_hud_poly(&t->tex, v, n, t->e->alphaBlend, t->e->alphaUsage == 1);
}

// TrackMap::DrawOverOrUnderLay 0x8019f9e0: the texture over the placeholder rectangle when the
// mode has the overlay (none does) and is visible, eViewPlatInterface::Render mode 0.
static void draw_over_or_under(int texIdx) {
	const ModeInfo* m = &k_modes[s_tm.mode];
	if (!m->overlay || !m->visible || !tex_ready(texIdx))
		return;
	const Tex* t = &s_tex[texIdx];
	const float x[4] = { s_tm.cx - s_tm.hw, s_tm.cx + s_tm.hw, s_tm.cx + s_tm.hw, s_tm.cx - s_tm.hw };
	const float y[4] = { s_tm.cy - s_tm.hh, s_tm.cy - s_tm.hh, s_tm.cy + s_tm.hh, s_tm.cy + s_tm.hh };
	const float u[4] = { t->sub.left, t->sub.right, t->sub.right, t->sub.left };
	const float w[4] = { t->sub.top, t->sub.top, t->sub.bottom, t->sub.bottom };
	Model3DHudVert v[4];
	for (int i = 0; i < 4; i++) {
		v[i].x = x[i] * s_scale + s_left;
		v[i].y = y[i] * s_scale + s_top;
		v[i].q = 1.0f;
		v[i].s = u[i];
		v[i].t = w[i];
		v[i].rgba[0] = v[i].rgba[1] = v[i].rgba[2] = v[i].rgba[3] = 128.0f;
	}
	model3d_hud_poly(&t->tex, v, 4, t->e->alphaBlend, t->e->alphaUsage == 1);
}

// TrackMap::DrawMap 0x8019f010 (one player: the 2P / drag packages' TrackMapStart / Finish toggles
// do not apply). Leaves the map box's centroid in `centre` and its outer box in `outer`.
static void draw_map(u16 angle, float centre[2], float outer[4][2]) {
	const ModeInfo* m = &k_modes[s_tm.mode];
	if (!m->visible)
		return;
	float pos[3], fwd[3], uvC[2] = { 0, 0 };
	u16 heading;
	if (racescene_map_car(0, pos, &heading, fwd))  // the player's car (TrackMap +0x90) +0x5c
		car_uv(pos, uvC);
	float inner[4][2];
	float wq = 1.0f;  // PORT: the quad's widening (s_wide), zoomed only
	if (!m->zoomed) {
		static const float unit[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
		memcpy(inner, unit, sizeof inner);
		memcpy(outer, unit, sizeof inner);
	} else {
		// No target car (TrackMap +0x9c is cleared each Render), so the mode's own box.
		const float a = m->zoomA, b = m->zoomB, c = (a + b) * 0.5f;
		s_tm.zoom[0] = a;
		s_tm.zoom[1] = b;
		// PORT: the quad's half width W -> W' = (hw * s_wide + extraW) and the texture's c with it.
		wq = (s_tm.hw * s_wide + m->extraW) / (s_tm.hw + m->extraW);
		box_on_map(a, b, c * wq, c * wq, uvC, angle, inner);
		box_on_map(a * 1.2f, b * 1.2f, c * 1.2f * wq, c * 1.2f * wq, uvC, angle, outer);
	}
	Poly p;
	poly_init(&p);
	for (int i = 0; i < 4; i++) {
		p.uvq[i][0] = inner[i][0];
		p.uvq[i][1] = inner[i][1];
	}
	// CalculateCentroidOfQuad 0x801a1298: the mean of triangles (0, 1, 2) and (0, 2, 3)'s centroids.
	for (int k = 0; k < 2; k++)
		centre[k] = ((inner[0][k] + inner[1][k] + inner[2][k]) / 3.0f + (inner[0][k] + inner[2][k] + inner[3][k]) / 3.0f) *
		            0.5f;
	const float W = (s_tm.hw + m->extraW) * wq, H = s_tm.hh + m->extraH;
	float v[4][3] = { { -W, -H, 0 }, { W, -H, 0 }, { W, H, 0 }, { -W, H, 0 } };
	map_to_screen(&p, v);
	for (int i = 0; i < 4; i++) {
		p.rgba[i][3] = q_u8((float)p.rgba[i][3] * (s_tm.opaque ? 1.0f : m->alpha));  // PORT: opaque
		const float q = 1.0f / (v[i][2] + m->d);
		p.uvq[i][0] *= q;
		p.uvq[i][1] *= q;
		p.uvq[i][2] *= q;
	}
	clip_polygon(&p, TX_MAP);
}

// bIsPointInPoly 0x8016c308 on the outer box. PORT: a crossing-number test (not compared with
// retail's for points on an edge).
static bool point_in_quad(const float pt[2], const float q[4][2]) {
	bool in = false;
	for (int i = 0, j = 3; i < 4; j = i++) {
		if ((q[i][1] > pt[1]) != (q[j][1] > pt[1]) &&
		    pt[0] < (q[j][0] - q[i][0]) * (pt[1] - q[i][1]) / (q[j][1] - q[i][1]) + q[i][0])
			in = !in;
	}
	return in;
}

// TrackMap::DrawMarker 0x8019f688: a w x h marker at `pos` (world), turned by `rot`, when its map
// position is inside the map's outer box: placed relative to the box's centre, unturned by the
// map's angle, scaled to the zoom, then through MapToScreen like the map; RGB from `col`, the
// alpha MapToScreen's.
static void draw_marker(float w, float h, const float pos[3], const float centre[2], u16 angle,
                        float outer[4][2], const u8 col[3], int texIdx, u16 rot) {
	const ModeInfo* m = &k_modes[s_tm.mode];
	if (!m->visible)
		return;
	float uv[2];
	car_uv(pos, uv);
	if (!point_in_quad(uv, outer))
		return;
	float d[2];
	rotz((u16)-angle, uv[0] - centre[0], uv[1] - centre[1], &d[0], &d[1]);
	if (m->zoomed) {
		const float z = s_tm.zoom[0] + s_tm.zoom[1];
		d[0] /= z;
		d[1] /= z;
	}
	if (s_tm.mode == 11)
		d[1] = ((d[1] + 0.5f) - (1.0f - s_tm.dragA)) / (s_tm.dragA - s_tm.dragB) - 0.5f;
	float box[4][2];
	box_on_map(h * 0.5f, h * 0.5f, w * 0.5f, w * 0.5f, d, rot, box);
	const float W = s_tm.hw + m->extraW, H = s_tm.hh + m->extraH;
	float v[4][3];
	for (int i = 0; i < 4; i++) {
		v[i][0] = -box[i][0] * (W + W);
		v[i][1] = -box[i][1] * (H + H);
		v[i][2] = 0.0f;
	}
	Poly p;
	poly_init(&p);
	map_to_screen(&p, v);
	for (int i = 0; i < 4; i++)
		memcpy(p.rgba[i], col, 3);
	clip_polygon(&p, texIdx);
}

// The camera's direction for GetAngle: TrackMap::GetCameraDirection 0x801a0910.
static void camera_direction(float dir[2]) {
	float d[3];
	u16 lookback;
	if (racescene_map_camera(d, &lookback)) {
		// The DriveCameraMover's view: its Camera's Direction turned by GetLookbackAngle.
		float x, y;
		rotz(lookback, d[0], d[1], &x, &y);
		dir[0] = x;
		dir[1] = y;
		if (fabsf(s_tm.state[0] - 0.0f) > 0.001f || fabsf(s_tm.state[1] - 0.0f) > 0.001f)
			return;
		s_tm.state[0] = dir[0];  // the first direction: taken at once
		s_tm.state[1] = dir[1];
		s_tm.last = racescene_world_timer();
		return;
	}
	const Race* r = racescene_race();
	float pos[3], fwd[3];
	u16 heading;
	if (r && r->stage == RACE_STAGE_RACING) {
		dir[0] = s_tm.state[0];
		dir[1] = s_tm.state[1];
	} else if (racescene_map_car(0, pos, &heading, fwd)) {
		dir[0] = fwd[0];  // the car's matrix row 0 (Car +0x8c, +0x90)
		dir[1] = fwd[1];
	} else {
		dir[0] = s_tm.state[0];
		dir[1] = s_tm.state[1];
	}
}

// EvalCubic__FPfT0ff 0x801a133c: the cubic from x0 (slope v0) that reaches `target` at t = 1 with
// zero slope; x and v are moved to time t.
static void eval_cubic(float target, float t, float* x, float* v) {
	const float x0 = *x, v0 = *v, d = target - x0;
	const float b = 3.0f * d - 2.0f * v0, c = v0 - 2.0f * d;
	*x = x0 + v0 * t + b * t * t + c * t * t * t;
	*v = v0 + 2.0f * b * t + 3.0f * c * t * t;
}

// TrackMap::GetAngle 0x8019eedc: 0x8000 for a mode that does not turn; else the camera's
// direction chased by EvalCubic over (now - last) x 0.00025 x 0.9 seconds, bATan(y, x) - 0x8000.
static u16 get_angle(void) {
	if (!k_modes[s_tm.mode].rotate)
		return 0x8000;
	float dir[2];
	camera_direction(dir);
	const int now = racescene_world_timer();
	const float t = (float)(now - s_tm.last) * 0.00025f * 0.9f;
	eval_cubic(dir[0], t, &s_tm.state[0], &s_tm.vel[0]);
	eval_cubic(dir[1], t, &s_tm.state[1], &s_tm.vel[1]);
	s_tm.last = now;
	return (u16)(drivecam_batan(s_tm.state[1], s_tm.state[0]) - 0x8000);
}

void trackmap_set_mode(int mode) {
	bool ok = false;
	for (int i = 0; i < 5; i++)
		ok |= k_onePlayerModes[i] == mode;
	s_tm.requested = ok ? mode : k_onePlayerModes[0];
}

void trackmap_create(bool found, float feX, float feY, float feW, float feH) {
	memset(&s_tm, 0, sizeof s_tm);
	s_tm.exists = true;
	s_tm.enabled = true;
	const Race* r = racescene_race();
	s_tm.ti = racescene_track_info();
	if (!s_tm.ti || !r) {
		s_tm.enabled = false;
		tlog("TrackMap: no TrackInfo or race -- disabled");
		return;
	}
	if (!found) {  // FEngFindImage(the HUD package, "track_map_placeholder")
		s_tm.enabled = false;
		tlog("TrackMap: no track_map_placeholder -- disabled");
		return;
	}
	s_tm.cx = feX + 320.0f;  // ConvertFEngCoordinatesToEPoly
	s_tm.cy = feY + 240.0f;
	s_tm.hw = feW * 0.5f;
	s_tm.hh = feH * 0.5f;
	s_tm.mode = s_tm.requested = 6;
	s_tm.last = racescene_world_timer();
	const int track = ti_number(s_tm.ti);
	if (track != s_texTrack || !s_tex[TX_MAP].e)
		s_tm.enabled = false;
	if (!s_tex[TX_MARKER].e || !s_tex[TX_MARKERB].e || !s_tex[TX_FRAME].e || !s_tex[TX_BACK].e)
		s_tm.enabled = false;
	if (!r->params.pointToPoint && !s_tex[TX_START].e)
		s_tm.enabled = false;
	s_tm.mapRot = ti_map_angle(s_tm.ti, 0);
	if (s_tm.enabled) {
		const float sl[3] = { r->startLine[0], r->startLine[1], 0.0f };
		const float fl[3] = { r->finishLine[0], r->finishLine[1], 0.0f };
		float a[2], b[2];
		car_uv(sl, a);
		car_uv(fl, b);
		s_tm.dragA = a[1];
		s_tm.dragB = b[1];
	}
	tlog("TrackMap: track %d, placeholder centre (%.0f, %.0f) half (%.0f, %.0f), map offset (%.1f, %.1f) "
	     "scale %.2f, angles %04x %04x %04x -- %s",
	     track, (double)s_tm.cx, (double)s_tm.cy, (double)s_tm.hw, (double)s_tm.hh, (double)ti_map_float(s_tm.ti, 0),
	     (double)ti_map_float(s_tm.ti, 1), (double)ti_map_float(s_tm.ti, 2), ti_map_angle(s_tm.ti, 0),
	     ti_map_angle(s_tm.ti, 1), ti_map_angle(s_tm.ti, 2), s_tm.enabled ? "enabled" : "disabled (a texture is missing)");
}

void trackmap_destroy(void) {
	memset(&s_tm, 0, sizeof s_tm);
}

bool trackmap_exists(void) {
	return s_tm.exists;
}

void trackmap_set_opaque(bool opaque) {
	s_tm.opaque = opaque;
}

bool trackmap_box(float box[4]) {
	if (!s_tm.exists || !s_tm.enabled)
		return false;
	box[0] = s_tm.cx - s_tm.hw;
	box[1] = s_tm.cy - s_tm.hh;
	box[2] = s_tm.cx + s_tm.hw;
	box[3] = s_tm.cy + s_tm.hh;
	return true;
}

void trackmap_render(float scale, float left, float top, float screenW) {
	const Race* r = racescene_race();
	if (!s_tm.exists || !s_tm.enabled || !r || !s_tm.ti)
		return;
	s_scale = scale;
	s_left = left;
	s_top = top;
	s_tm.mode = s_tm.requested;
	if (s_tm.mode < 0 || s_tm.mode > 11)
		return;
	const u16 angle = get_angle();
	if (!model3d_hud_begin(screenW))
		return;
	const ModeInfo* m = &k_modes[s_tm.mode];
	float centre[2] = { 0, 0 }, outer[4][2];
	memset(outer, 0, sizeof outer);
	draw_over_or_under(TX_BACK);
	draw_map(angle, centre, outer);
	const s16 base = (s16)(ti_map_angle(s_tm.ti, 0) - angle);
	if (s_tm.mode != 11) {
		u16 sA = (u16)(ti_map_angle(s_tm.ti, 1) + base), sF = (u16)(ti_map_angle(s_tm.ti, 2) + base);
		if (r->params.direction == 1 && r->params.pointToPoint) {
			const u16 x = sA;
			sA = sF;
			sF = x;
		}
		const float sl[3] = { r->startLine[0], r->startLine[1], 0.0f };
		draw_marker(m->startW, m->startH, sl, centre, angle, outer, k_colLine, TX_START, sA);
		if (r->params.pointToPoint) {
			const float fl[3] = { r->finishLine[0], r->finishLine[1], 0.0f };
			draw_marker(m->startW, m->startH, fl, centre, angle, outer, k_colLine, TX_START, sF);
		}
	}
	const int markTex = m->markersRotate ? TX_MARKERB : TX_MARKER;
	// The World's AI racers (DriverInfo type 2), then its traffic (types 4 and 5: the port has
	// none), then the player. PORT: TrackMap +0x9c (the target car) is never set, so neither the
	// target colour (k_colTarget) is used; DriverInfo +0xc54 (k_colSpecial) is not ported (0).
	(void)k_colTarget;
	(void)k_colSpecial;
	(void)k_colTraffic;
	float pos[3], fwd[3];
	u16 heading;
	for (int i = 1; i < racescene_num_cars(); i++) {
		if (!racescene_map_car(i, pos, &heading, fwd))
			continue;
		const u16 rot = m->markersRotate ? (u16)(ti_map_angle(s_tm.ti, 0) - heading - angle + 0x4000) : 0;
		draw_marker(m->markerSize, m->markerSize, pos, centre, angle, outer, k_colAi, markTex, rot);
	}
	if (racescene_map_car(0, pos, &heading, fwd)) {  // Player::NumPlayers == 1
		const u16 rot = m->markersRotate ? (u16)(ti_map_angle(s_tm.ti, 0) - heading - angle + 0x4000) : 0;
		draw_marker(m->markerSize, m->markerSize, pos, centre, angle, outer, k_colPlayer, markTex, rot);
	}
	// The humans with DriverInfo +0x72c set would follow: never set in this build (only the ctor
	// and AddDriverInfo's copy write it), so none.
	draw_over_or_under(TX_FRAME);
	model3d_hud_end();
}
