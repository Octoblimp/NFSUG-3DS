// carrender -- one car's models and how they are drawn (TASKS.md #67). New for NFSUG-3DS: the
// code is miniworld.c's (#93 stages 1-3, #70), moved here unchanged so a race draws its cars
// the way the front end draws its one; see carrender.h.
//
// Retail: CarRenderInfo (Speed.elf), Render 0x80171cdc:
// - the simple shadow grid under %s_SHADOWFE (tools/car_pack.py shadow_model): x and y the car's,
//   z the ground's, drawn before the car;
// - the neon (#70): the same grid's second layer under %s_NEON, in the neon part's colour pulsing
//   on the RealTimer (neon_colour);
// - the body, then each wheel: [RotZ(180)] RotY(spin) [RotZ(steer)] T(pos + lift) in the car's space;
// - the car's light flares after it (RenderFEFlares 0x80175514; flares.c).
// NFSUG-3DS: the grids are turned with the car (the front end's car is never turned, so its
// draws are as before). The neon's alpha fades as the car tilts and, in a race, as it leaves the
// ground (neon_colour). In a race the racers have no shadow grid (carrender_drop_fe_shadow:
// retail's in-game grid is %s_SHADOWIG, which no racer has; carshadow.c draws the hull shadow
// instead) but keep the neon.
#include "carrender.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_WHEELS 4

// The PC's SHADOW 0 (Speed.exe 0x56dc30 skips the grid, both layers, when it is 0).
static bool s_gridOn = true;
// The PC's CarLOD 0 (0x40a580 sets 0x734608 / 0x73460c to 1): 0x56dc30's body and wheel LOD
// search starts at 1, so no car draws at LOD A.
static int s_minLod;

void carrender_set_min_lod(int lod) {
	s_minLod = lod < 0 ? 0 : lod > 3 ? 3 : lod;
}

void carrender_set_grid(bool on) {
	s_gridOn = on;
}

// Render's ground probe (0x801728fc: skipped in the front end, cr3 / r15).
static bool s_inGame;
void carrender_set_in_game(bool on) {
	s_inGame = on;
}

struct CarRender {
	Model3D* car;
	Model3D* wheel;
	// NFSUG-3DS: the race's LODs B..D (carbuild's lodBody / lodWheel; NULL when not built) and the
	// one carrender_pick_lod chose (0 = A; -1 not drawn).
	Model3D* lodCar[3];
	Model3D* lodWheel[3];
	int lod;
	Model3D* shadow;
	Model3D* neon;
	s16 neonAttr[8];  // CarRenderInfo +0x4c0..0x4ce
	float rideHeight;
	// The wheel table (carbuild.c's NFSW, tools/car_pack.py wheel_table): per wheel, the RotZ(180)
	// of the +Y side, the radius and the position in the car's space; the spin goes between them.
	int nwheels;
	u32 flip[MAX_WHEELS];
	float radius[MAX_WHEELS];
	float pos[MAX_WHEELS][3];
	float spin[MAX_WHEELS];  // radians
	// CarState::CalculateWheelMatrices 0x8006c334: the fronts' steer (CarState +0x372) and each
	// wheel's render compression (CarState +0x2fc + i x 4) -- carrender_set_wheels.
	u16 steer;
	float lift[MAX_WHEELS];
	u8* flr;  // the NFSF light flares (carbuild's .FLR copy; NULL none)
	u32 flrLen;
};

static void clog_(void (*log)(const char*), const char* fmt, ...) {
	if (!log)
		return;
	char b[240];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	log(b);
}

static bool load_wheel_table(CarRender* cr, const u8* b, u32 got) {
	u32 ver, n;
	if (!b || got < 12 || memcmp(b, "NFSW", 4))
		return false;
	memcpy(&ver, b + 4, 4);
	memcpy(&n, b + 8, 4);
	if (ver != 1 || n == 0 || n > MAX_WHEELS || got < 12 + n * 20)
		return false;
	for (u32 i = 0; i < n; i++) {
		const u8* r = b + 12 + i * 20;
		memcpy(&cr->flip[i], r, 4);
		memcpy(&cr->radius[i], r + 4, 4);
		memcpy(cr->pos[i], r + 8, 12);
		cr->spin[i] = 0.0f;
	}
	cr->nwheels = (int)n;
	return true;
}

CarRender* carrender_create(const CarBuild* car, void (*log)(const char* line)) {
	if (!car || !car->body.len)
		return NULL;
	CarRender* cr = (CarRender*)calloc(1, sizeof(CarRender));
	if (!cr)
		return NULL;
	cr->car = model3d_load_mem_tagged("car", car->body.data, car->body.len, NULL, car->bodyTags.data,
	                                  (int)car->bodyTags.len);
	if (!cr->car) {
		free(cr);
		return NULL;
	}
	cr->rideHeight = car->rideHeight;
	clog_(log, "car loaded, ride height %.4f; %d batch(es) without their texture", car->rideHeight,
		model3d_missing_batches(cr->car));
	cr->wheel = car->wheel.len ? model3d_load_mem("wheel", car->wheel.data, car->wheel.len) : NULL;
	static const char* const lodName[3][2] = { { "car B", "wheel B" }, { "car C", "wheel C" }, { "car D", "wheel D" } };
	for (int i = 0; i < 3; i++) {
		const CarBlob* b = &car->lodBody[i];
		const CarBlob* w = &car->lodWheel[i];
		cr->lodCar[i] = b->len ? model3d_load_mem_tagged(lodName[i][0], b->data, b->len, cr->car,
		                                                 car->lodBodyTags[i].data, (int)car->lodBodyTags[i].len)
		                       : NULL;
		cr->lodWheel[i] = w->len && cr->wheel ? model3d_load_mem_shared(lodName[i][1], w->data, w->len, cr->wheel) : NULL;
	}
	cr->shadow = car->shadow.len ? model3d_load_mem("shadow", car->shadow.data, car->shadow.len) : NULL;
	if (!cr->shadow)
		clog_(log, "the car has no shadow (no BODY model or no %%s_SHADOWFE, as retail)");
	cr->neon = car->neon.len ? model3d_load_mem("neon", car->neon.data, car->neon.len) : NULL;
	if (car->flares.len && (cr->flr = (u8*)malloc(car->flares.len)) != NULL) {
		memcpy(cr->flr, car->flares.data, car->flares.len);
		cr->flrLen = car->flares.len;
	}
	for (int i = 0; i < 8; i++)
		cr->neonAttr[i] = car->neonAttr[i];
	if (cr->wheel && !load_wheel_table(cr, car->wheels.data, car->wheels.len))
		clog_(log, "the wheel table is missing or bad -- the car has no wheels");
	else if (!cr->wheel)
		clog_(log, "the car has no wheel model -- no wheels");
	return cr;
}

int carrender_set_window(CarRender* cr, int tag, const C3D_Tex* t) {
	if (!cr)
		return 0;
	int n = model3d_set_tag_texture(cr->car, (u8)tag, t);
	for (int i = 0; i < 3; i++)
		n += model3d_set_tag_texture(cr->lodCar[i], (u8)tag, t);
	return n;
}

void carrender_drop_fe_shadow(CarRender* cr) {
	if (!cr)
		return;
	model3d_free(cr->shadow);
	cr->shadow = NULL;
}

void carrender_free(CarRender* cr) {
	if (!cr)
		return;
	for (int i = 0; i < 3; i++) {  // before the LOD A models, whose textures they borrow
		model3d_free(cr->lodCar[i]);
		model3d_free(cr->lodWheel[i]);
	}
	model3d_free(cr->car);
	model3d_free(cr->wheel);
	model3d_free(cr->shadow);
	model3d_free(cr->neon);
	free(cr->flr);
	free(cr);
}

void carrender_draw_flares(const CarRender* cr, const FlareView* fv, const float rot[3][3], const float origin[3],
		bool traffic, float brake) {
	// RenderFlare skips a car smaller than 4 px (GetPixelSize radius 3, 0x80283118): the LOD
	// choice's -1.
	if (!cr || !fv || !cr->flr || cr->lod < 0)
		return;
	// The headlights (0x9DB90133 / 0xD09091C6): 1 a racer (0x80283114), 0 traffic, + 1 when the
	// bright flag is on (a traffic car always, else Car +0x83c), capped at 1 -- always 1. The brake
	// lights (0x31A66786 / 0xA2A2FC7C / 0xBF700A79): 0.7 a racer (0x80283128), 0.85 traffic
	// (0x80283130), + brake x 16 (0x80283138) once over 0.05 (0x80283134), capped at 1. (The
	// damage parts 0x0d / 0x0e that put them out: no visual damage in the port.)
	float b = traffic ? 0.85f : 0.7f;
	if (brake > 0.05f)
		b += brake * 16.0f;
	if (b > 1.0f)
		b = 1.0f;
	flares_draw_set(fv, cr->flr, cr->flrLen, rot, origin, 1.0f, b);
}

float carrender_ride_height(const CarRender* cr) {
	return cr ? cr->rideHeight : 0.0f;
}

float carrender_calc_h(float fovRad) {
	return 256.0f / tanf(fovRad * 0.5f);
}

int carrender_pick_lod(CarRender* cr, float H, const float eye[3], const float fwd[3], const float pos[3]) {
	if (!cr)
		return 0;
	// eView::GetPixelSize (0x80163908) with radius 3.0 (Render).
	const float radius = 3.0f;
	const float d[3] = { pos[0] - eye[0], pos[1] - eye[1], pos[2] - eye[2] };
	int px = 0;
	if (d[0] * fwd[0] + d[1] * fwd[1] + d[2] * fwd[2] >= -radius) {
		const float dist = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) - radius;
		px = dist > radius * 0.5f ? (int)(radius * H / dist) : (int)(H + H);
	}
	// Render: CarBodyLodSwapSize (0x8028366c), capped at 3; 3 px or fewer is not drawn.
	// PORT (#80, NFSUG-3DS): the swap sizes are the PC's, on its 480 lines; the top screen has 240,
	// so a car there is half the pixels the figure says. The swaps take the 3DS's size (px / 2):
	// the start's pack had all four racers at LOD B, GPU 25.5 + draw 9.7 ms on hardware
	// (2026-12-05), the 30 FPS slot missed. The cull keeps the figure (no earlier pop-out).
	static const int swap[4] = { 120, 45, 20, 0 };
	const int lodPx = px / 2;
	int lod = s_minLod;
	while (lod < 3 && lodPx < swap[lod])
		lod++;
	cr->lod = px <= 3 ? -1 : lod;
	return lodPx;
}

int carrender_lod(const CarRender* cr) {
	return cr ? cr->lod : 0;
}

void carrender_roll(CarRender* cr, float distance) {
	if (!cr)
		return;
	for (int i = 0; i < cr->nwheels; i++) {
		cr->spin[i] += distance / cr->radius[i];
		while (cr->spin[i] > 2.0f * (float)M_PI)
			cr->spin[i] -= 2.0f * (float)M_PI;
		while (cr->spin[i] < 0.0f)
			cr->spin[i] += 2.0f * (float)M_PI;
	}
}

// bSin(float) 0x80167ae4: radians x 10430.4 (0x80281a54) to a 16-bit angle, then bSin(u16).
static float bsin_f(float rad) {
	const u16 a = (u16)(int)(rad * 10430.4f);
	return sinf((float)a * (float)(2.0 * M_PI / 65536.0));
}

// CarRenderInfo::Render's neon colour (0x801739a8..0x80173c04), each frame: t the RealTimer x
// 0.00025 = `t`; flicker = (int)(|bSin(6.1 t)| |bSin(7.2 t)| 1.2); p = |bSin(4.7 t)|; R = RED +
// (int)(p (RED2 - RED)), G and B the same, A = (int)((ALPHA + (int)(p (ALPHA2 - ALPHA)) +
// flicker) f28), each clamped to 0..254. f28 = min(max(the car matrix's [2][2], 0), 1) (1 - f21):
// f21 (0x80172920) is the car's height over the ground (its origin's z less GetElevation's) over
// 3 m (0x80283194), clamped to 0..1, and 0 in the front end. An alpha of 0 skips the layer
// (0x80173c30). The strips' psModulate takes 2 x the colour, clamped (as flares.c), so *rgba is
// that.
static bool neon_colour(const CarRender* cr, float t, float fade, u32* rgba) {
	const float a1 = fabsf(bsin_f(t * 6.1f)), a2 = fabsf(bsin_f(t * 7.2f)), p = fabsf(bsin_f(t * 4.7f));
	const int flicker = (int)(a1 * a2 * 1.2f);
	int c[4];
	for (int i = 0; i < 4; i++)
		c[i] = cr->neonAttr[i] + (int)(p * (float)cr->neonAttr[4 + i]);
	c[3] = (int)((float)(c[3] + flicker) * fade);
	for (int i = 0; i < 4; i++)
		c[i] = c[i] < 0 ? 0 : c[i] > 0xfe ? 0xfe : c[i];
	if (!c[3])
		return false;
	u32 out = 0;
	for (int i = 0; i < 4; i++)
		out |= (u32)(c[i] * 2 > 255 ? 255 : c[i] * 2) << (8 * i);
	*rgba = out;
	return true;
}

void carrender_set_wheels(CarRender* cr, u16 steer, const float lift[4]) {
	if (!cr)
		return;
	cr->steer = steer;
	for (int i = 0; i < MAX_WHEELS; i++)
		cr->lift[i] = lift ? lift[i] : 0.0f;
}

// Each wheel: [RotZ(180)] RotY(spin) [RotZ(steer): wheels 0 and 1] T(x, y, z + lift) in the car's
// space (row vectors), then the car's. CarState::CalculateWheelMatrices 0x8006c334: eRotateY by
// the wheel's angle (+0x2bc + i x 4, x 10430.4), the fronts eRotateZ by +0x372 (PhysicsMover::
// UpdateCar 0x800824d0 copies RealDriver +0x1ac there), the translation the wheel's place with
// +0x2fc (the suspension's x, clipped at MaxRender) on z.
static void draw_wheels(const CarRender* cr, const Model3D* wheel, const C3D_Mtx* vp, const float carRot[3][3],
	const float carOrigin[3], const float eye[3], const Model3DLight* light, Model3DPass pass) {
	// NFSUG-3DS (PORT, performance): the wheels go to model3d in one call, which sets each
	// layer's state once for all of them; they look as four calls drew them.
	float rots[MODEL3D_LIT_MAX][3][3], orgs[MODEL3D_LIT_MAX][3];
	const float (*rp[MODEL3D_LIT_MAX])[3];
	const float* op[MODEL3D_LIT_MAX];
	const int n = cr->nwheels < MODEL3D_LIT_MAX ? cr->nwheels : MODEL3D_LIT_MAX;
	for (int i = 0; i < n; i++) {
		const float c = cosf(cr->spin[i]), s = sinf(cr->spin[i]);
		const float f = cr->flip[i] ? -1.0f : 1.0f;
		// RotY rows (c 0 -s; 0 1 0; s 0 c), the first two rows negated by RotZ(180) before it.
		const float y[3][3] = { { f * c, 0.0f, -f * s }, { 0.0f, f, 0.0f }, { s, 0.0f, c } };
		float w[3][3];
		memcpy(w, y, sizeof(w));
		if (i < 2 && cr->steer) {
			// eRotateZ: x [[cz, sz, 0], [-sz, cz, 0], [0, 0, 1]].
			const float sa = (float)cr->steer * (float)(2.0 * M_PI / 65536.0);
			const float cz = cosf(sa), sz = sinf(sa);
			for (int a = 0; a < 3; a++) {
				w[a][0] = y[a][0] * cz - y[a][1] * sz;
				w[a][1] = y[a][0] * sz + y[a][1] * cz;
			}
		}
		float (*rot)[3] = rots[i];
		float* org = orgs[i];
		for (int a = 0; a < 3; a++) {
			for (int j = 0; j < 3; j++)
				rot[a][j] = w[a][0] * carRot[0][j] + w[a][1] * carRot[1][j] + w[a][2] * carRot[2][j];
			org[a] = carOrigin[a] + cr->pos[i][0] * carRot[0][a] + cr->pos[i][1] * carRot[1][a] +
			         (cr->pos[i][2] + cr->lift[i]) * carRot[2][a];
		}
		rp[i] = (const float (*)[3])rot;
		op[i] = org;
	}
	model3d_draw_lit_n(wheel, vp, n, rp, op, eye, light, pass);
}

// The grid's place: the car's x, y and heading, the ground's z.
static void grid_mvp(C3D_Mtx* out, const C3D_Mtx* vp, const float rot[3][3], const float origin[3], float groundZ) {
	C3D_Mtx at;
	Mtx_Zeros(&at);
	// C3D_Mtx is column-vector (out = M v): column j of the 3x3 is the car's row j. (C3D_FVec
	// keeps w, z, y, x in c[0..3], so the named fields.)
	const float t[3] = { origin[0], origin[1], groundZ };
	for (int r = 0; r < 3; r++) {
		at.r[r].x = rot[0][r];
		at.r[r].y = rot[1][r];
		at.r[r].z = rot[2][r];
		at.r[r].w = t[r];
	}
	at.r[3].w = 1.0f;
	Mtx_Multiply(out, vp, &at);
}

// NFSUG-3DS (PORT, performance): carrender_draw's parts in ticks, for the race scene's log.
static CarRenderProf s_prof;
void carrender_prof_take(CarRenderProf* out) {
	*out = s_prof;
	memset(&s_prof, 0, sizeof(s_prof));
}

// NFSUG-3DS (#56): RenderCarReflections 0x801756a8 for one car: CarRenderInfo::Render at LOD D
// (3; a LOD the build lacks draws the one above it) with the car's matrix times a z-negating
// identity -- the car mirrored in its own up axis about its origin. No shadow, neon or wheels
// (Render draws none at LOD D).
void carrender_draw_reflection(const CarRender* cr, const C3D_Mtx* vp, const float rot[3][3],
	const float origin[3], const float eye[3], const Model3DLight* light) {
	if (!cr || cr->lod < 0)
		return;
	const Model3D* body = cr->car;
	for (int l = 3; l > 0; l--)
		if (cr->lodCar[l - 1]) {
			body = cr->lodCar[l - 1];
			break;
		}
	float m[3][3];
	memcpy(m, rot, sizeof(m));
	for (int k = 0; k < 3; k++)
		m[2][k] = -m[2][k];
	model3d_draw_lit(body, vp, (const float (*)[3])m, origin, eye, light, MODEL3D_OPAQUE);
	model3d_draw_lit(body, vp, (const float (*)[3])m, origin, eye, light, MODEL3D_BLENDED);
}

void carrender_draw(const CarRender* cr, const C3D_Mtx* vp, const float rot[3][3], const float origin[3],
	float groundZ, const float eye[3], const Model3DLight* light, const FlareView* fv, float seconds) {
	if (!cr)
		return;
	if (cr->lod < 0) {
		s_prof.culled++;
		return;
	}
	// NFSUG-3DS: the LOD's models (carrender_pick_lod); a LOD not built draws the one above it.
	// Render draws no wheels at LOD D.
	const Model3D* body = cr->car;
	const Model3D* wheel = cr->lod < 3 ? cr->wheel : NULL;
	for (int l = cr->lod; l > 0; l--)
		if (cr->lodCar[l - 1]) {
			body = cr->lodCar[l - 1];
			break;
		}
	for (int l = cr->lod < 3 ? cr->lod : 0; l > 0; l--)
		if (cr->lodWheel[l - 1]) {
			wheel = cr->lodWheel[l - 1];
			break;
		}
	s_prof.drawnAt[cr->lod]++;
	u64 t = svcGetSystemTick(), t1;
	if (cr->shadow && s_gridOn) {
		C3D_Mtx m;
		grid_mvp(&m, vp, rot, origin, groundZ);
		model3d_draw(cr->shadow, &m, MODEL3D_BLENDED);
	}
	u32 neonRgba;
	float up = rot[2][2] < 0.0f ? 0.0f : rot[2][2] > 1.0f ? 1.0f : rot[2][2];
	float h = 0.0f;
	if (s_inGame) {
		const float d = origin[2] - groundZ;
		h = d <= 0.0f ? 0.0f : d < 3.0f ? d / 3.0f : 1.0f;
	}
	if (cr->neon && s_gridOn && neon_colour(cr, seconds, up * (1.0f - h), &neonRgba)) {
		C3D_Mtx m;
		grid_mvp(&m, vp, rot, origin, groundZ);
		model3d_draw_tinted(cr->neon, &m, MODEL3D_BLENDED, neonRgba);
	}
	t1 = svcGetSystemTick();
	s_prof.grid += t1 - t;
	t = t1;
	model3d_draw_lit(body, vp, rot, origin, eye, light, MODEL3D_OPAQUE);
	t1 = svcGetSystemTick();
	s_prof.bodyOpaque += t1 - t;
	t = t1;
	if (wheel)
		draw_wheels(cr, wheel, vp, rot, origin, eye, light, MODEL3D_OPAQUE);
	t1 = svcGetSystemTick();
	s_prof.wheels += t1 - t;
	t = t1;
	model3d_draw_lit(body, vp, rot, origin, eye, light, MODEL3D_BLENDED);
	t1 = svcGetSystemTick();
	s_prof.bodyBlended += t1 - t;
	t = t1;
	if (wheel)
		draw_wheels(cr, wheel, vp, rot, origin, eye, light, MODEL3D_BLENDED);
	s_prof.wheels += svcGetSystemTick() - t;
	if (fv)
		flares_draw_car(fv, rot, origin);
}
