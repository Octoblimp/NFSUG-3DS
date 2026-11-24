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

// eRenderLightFlare's flareType: 0 a normal view, 1 an env-map face (2, the reflection views,
// is not used by the port).
enum { FLARE_VIEW_MAIN = 0, FLARE_VIEW_ENV = 1 };

// The view a set is drawn in: projection x view, the camera's position and its right, down and
// forward axes in the world (bWare's camera frame), and H = 256 / tan(fov / 2) (CalculateH
// 0x80005654).
typedef struct {
	const C3D_Mtx* vp;
	float eye[3], right[3], down[3], fwd[3];
	float h;
	int type;
} FlareView;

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
