/* NFSUG-3DS carshadow.h -- new for UG1 (Cars): the race's "fancy" car shadow.
 *
 * Retail (GC Speed.elf): CarRenderInfo::Render 0x80171cdc, in game (state 6, not the front end)
 * with DrawFancyCarShadow (r13-0x6af0) on, a collision body (Car +0x3c) and SHADOWRAMP loaded,
 * at body LOD A..C, and not in view 3, draws the car's shadow as the convex hull of its collision
 * hull's points pushed down along the light (0x80172a0c..0x80173374):
 *   sh_Setup 0x80171598            the light from the track's sun (SetCurrentSunInfo 0x801659d0)
 *                                  to the car, kept at least 0x1a90 (37.3 deg) above the horizon
 *   each hull point (x 0.85, y 0.85, z + 0.275) in the world, moved along the light to the car's
 *   height: xy + (-(z - carZ) / lightZ) lightXY
 *   convex_hull 0x80171050         ch2d's 2D hull, set on the ground (+0.06) under the first hull
 *                                  point (in game one GetElevation for all), dropping the points
 *                                  4 m off the car's ground or 1.5 m off its plane
 *   smooth_shadow_corners 0x80171378  each corner cut into three (k 0.333)
 *   a fan of SHADOWRAMP u 0.155 to the centre's u 0, then an edge ring out to 1.4 - 0.3 h times
 *   the centre distance at u 1, in three strips; the colour 0x808080 with alpha 55 (1 - h), h
 *   the car's height over the ground / 3 clamped to 0..1, faded over LOD C's pixel range.
 */
#pragma once
#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

#include "collision.h"
#include "model3d.h"
#include "topology.h"

// SHADOWRAMP (0xbadb4475) from %s/FRONTEND/FE_FLARES.NFSC (tools/scene_pack.py packs it there).
bool carshadow_load(const char* gameDir);
void carshadow_free(void);
// The FE_FLARES pack it loaded (skids.c's SKID textures), or NULL.
const Model3D* carshadow_pack(void);
// SunTrackLoader 0x80165c34: the race track's sun (ti_sun_position), or sh_Setup's default.
void carshadow_set_track(const u8* trackInfo);

// Between model3d_begin and model3d_end, before the cars.
void carshadow_begin(const C3D_Mtx* vp, const float eye[3]);
// One car: its hull (CollCarBody.prim), its axes in the world as rows and its position, the
// topology coordinate that follows it, its body LOD (0..3) and pixel size (carrender_pick_lod).
void carshadow_draw(const CollPolytope* prim, const float rot[3][3], const float pos[3], TopoCoord* coord,
	int lod, int px);
void carshadow_end(void);

// For the log: the last car's hull point count after the filter (0: nothing drawn).
int carshadow_last_count(void);
