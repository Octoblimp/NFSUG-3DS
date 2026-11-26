// flares -- the front end's light flares (TASKS.md #93 stage 3).
//
// New for NFSUG-3DS. eRenderLightFlare (Speed.elf 0x80162584) and RenderSingleFlare (0x801621c4)
// for the two sets the front end draws: the road's overhead lights (MiniWorld::RenderFlares
// 0x800bba60, FRONTEND/FE_ROAD.FLR from tools/scene_pack.py) and the menu car's headlights and
// brake lights (RenderFEFlares 0x80175514 -> CarRenderInfo::RenderFlare 0x801717cc,
// built by carbuild.c), with GLOBALB's three flare textures
// (FRONTEND/FE_FLARES.NFSC). Drawn through model3d's flare quads.
#pragma once
#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

// eRenderLightFlare's flareType: 0 a normal view, 1 an env-map face, 2 the wet road's reflection
// view (the flare mirrored in the ground plane `plane`, stretched in z).
enum { FLARE_VIEW_MAIN = 0, FLARE_VIEW_ENV = 1, FLARE_VIEW_REFLECT = 2 };

// The view a set is drawn in: projection x view, the camera's position and its right, down and
// forward axes in the world (bWare's camera frame), and H = 256 / tan(fov / 2) (CalculateH
// 0x80005654).
typedef struct {
	const C3D_Mtx* vp;
	float eye[3], right[3], down[3], fwd[3];
	float h;
	int type;
	float plane;  // FLARE_VIEW_REFLECT: the ground's height under the set (flare +0x1c)
} FlareView;

// The number of reflection-view flare quads drawn since the last call (racescene.c's log).
u32 flares_reflect_take(void);

// The road's set from FRONTEND/FE_ROAD.FLR; the car's from `carFlr` (carbuild.c's NFSF, NULL for
// none).
bool flares_load(const char* gameDir, const u8* carFlr, u32 carFlrLen);
void flares_free(void);
// A new car's flares (carbuild.c's .FLR), in place of the last car's.
void flares_set_car(const u8* carFlr, u32 carFlrLen);
// The road's flares in each segment at translation `seg[k]` (MiniWorld::RenderFlares: identity
// rotation, intensity 1).
void flares_draw_road(const FlareView* v, const float (*seg)[3], int nseg);
// The car's flares, placed by `rot` (its axes in the world, as rows) and `origin`.
void flares_draw_car(const FlareView* v, const float rot[3][3], const float origin[3]);

// NFSUG-3DS: in game, GLOBALB's three flare textures only, from `pack` (FRONTEND/FE_FLARES.NFSC,
// carshadow.c's, borrowed: flares_free leaves it); the race draws no road set.
struct Model3D;
bool flares_use_textures(const struct Model3D* pack);
// NFSUG-3DS (#56): one world light flare (eLightFlare, TRACKB chunk 0x135102; worldflares.c): its
// type (+0x0d), flags (+0x0e), position (+0x10), direction (+0x20) and, for the reflection view,
// the ground's height under it (+0x1c, 999 for none).
typedef struct {
	u32 type, flags;
	float pos[3], dir[3];
	float reflectZ;
} FlareWorld;
// GetVisibleState on the box mn..mx: not wholly outside one side of the view.
bool flares_box_visible(const FlareView* v, const float mn[3], const float mx[3]);
// eRenderLightFlare (identity matrix) on n world flares at `intensity`, between begin and end.
void flares_world_begin(const FlareView* v);
void flares_draw_world(const FlareView* v, const FlareWorld* w, int n, float intensity);
void flares_world_end(void);
// CarRenderInfo::RenderFlare 0x801717cc for one car's NFSF set (carbuild.c's .FLR, read in
// place): the headlights (type 0) at `head`, the brake lights (type 1) at `brake`.
void flares_draw_set(const FlareView* v, const u8* flr, u32 len, const float rot[3][3], const float origin[3],
	float head, float brake);
