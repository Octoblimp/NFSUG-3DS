// carrender -- one car's models and how they are drawn: retail's CarRenderInfo (Speed.elf;
// CarRenderInfo::Render 0x80171cdc). New for NFSUG-3DS (TASKS.md #67): moved out of miniworld.c
// so the race draws its cars as the front end draws its one. See carrender.c.
#pragma once
#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

#include "carbuild.h"
#include "flares.h"
#include "model3d.h"

typedef struct CarRender CarRender;

// The car from carbuild.c's outputs (parsed into the models' own memory: the caller may free the
// build after); NULL when it has no body. `log` takes each line (the caller's prefix).
CarRender* carrender_create(const CarBuild* car, void (*log)(const char* line));
void carrender_free(CarRender* cr);  // NULL is fine; call between frames
// NFSUG-3DS: RenderFlares 0x801755c8 -> CarRenderInfo::RenderFlare 0x801717cc, in game, after
// every car: the car's headlights and brake lights (its NFSF set, kept from the CarBuild).
// `traffic` a traffic car (Car +0x24 4); `brake` the driver's brake (CarDriver +0x1c0).
void carrender_draw_flares(const CarRender* cr, const FlareView* fv, const float rot[3][3], const float origin[3],
	bool traffic, float brake);

float carrender_ride_height(const CarRender* cr);

// NFSUG-3DS: CarRenderInfo::Render's LOD choice (0x80171cdc) for the next carrender_draw, for a
// car built with carbuild_set_lods(4). The size is eView::GetPixelSize(view, `pos`, 3.0)
// (0x80163908): 0 when `pos` is more than 3 m behind the camera's plane (`eye`, unit `fwd`), else
// (int)(3 H / (dist - 3)), or (int)(2 H) when dist - 3 <= 1.5; `H` is CalculateH (0x80005654),
// 256 / tan(fov / 2). The LOD walks CarBodyLodSwapSize (0x8028366c: 120, 45, 20, 0); a car of
// 3 px or fewer is not drawn. A LOD the build lacks draws the one above it. Returns the size the
// swaps used: the 3DS top screen's, half the PC figure (#80).
// The front end never calls it: its cars draw LOD A.
int carrender_pick_lod(CarRender* cr, float H, const float eye[3], const float fwd[3], const float pos[3]);
// The LOD carrender_pick_lod chose (0..3; -1 not drawn), for the log.
int carrender_lod(const CarRender* cr);
// CalculateH (Speed.elf 0x80005654) for a FOV in radians.
float carrender_calc_h(float fovRad);
// The wheels roll `distance` metres (each turns distance / its radius).
void carrender_roll(CarRender* cr, float distance);
// The fronts' steer (bWare u16, CarState +0x372) and each wheel's render compression (m, up +;
// CarState +0x2fc) for the next draws. The front end's car keeps 0 and none.
void carrender_set_wheels(CarRender* cr, u16 steer, const float lift[4]);
// NFSUG-3DS: UpdateCarReplacementTextures 0x801709e4: window `tag` (carbuild.h's bodyTags, 1..12)
// drawn with `t` at every LOD; NULL gives it its own WINDOW / WINDOW2 back. Returns how many
// batches that took (all LODs).
int carrender_set_window(CarRender* cr, int tag, const C3D_Tex* t);

// CarRenderInfo::Render's order: the shadow's grid, the neon's (both at (origin x, y, groundZ),
// turned by `rot`), the body and wheels opaque, then blended, then the car's flares (flares.c's
// car, when `fv` is not NULL). `rot` is the car's rows (row vectors: x' = x row0 + y row1 +
// z row2), `origin` its place, `light` its lights, `seconds` the RealTimer for the neon's pulse.
// NFSUG-3DS (Cars): frees the %s_SHADOWFE grid. Render in game draws %s_SHADOWIG's (the 0x80172d..
// simple shadow; only traffic types have one), so a racer has none there.
void carrender_drop_fe_shadow(CarRender* cr);
// The shadow grid and the neon on (the default) or off: the PC's SHADOW 0 (0x56dc30), for the race.
void carrender_set_grid(bool on);
// In a race (Render's ground probe fades the neon with the car's height over the ground) or not.
void carrender_set_in_game(bool on);
// The lowest LOD carrender_pick_lod may choose (0 = A): the PC's CarLOD 0 is 1 (0x40a580).
void carrender_set_min_lod(int lod);
void carrender_draw(const CarRender* cr, const C3D_Mtx* vp, const float rot[3][3], const float origin[3],
	float groundZ, const float eye[3], const Model3DLight* light, const FlareView* fv, float seconds);

// NFSUG-3DS (#56): RenderCarReflections' draw of one car (carrender.c): LOD D, mirrored in its
// own up axis about `origin`, for the wet road's picture.
void carrender_draw_reflection(const CarRender* cr, const C3D_Mtx* vp, const float rot[3][3],
	const float origin[3], const float eye[3], const Model3DLight* light);

// NFSUG-3DS (PORT, performance): carrender_draw's parts summed in ticks since the last take --
// the shadow and neon grids, the body's opaque pass, the wheels (both passes) and the body's
// blended pass. Taking them resets them.
typedef struct {
	u64 grid, bodyOpaque, wheels, bodyBlended;
	u32 drawnAt[4], culled;  // NFSUG-3DS: car draws at each LOD, and cars not drawn
} CarRenderProf;
void carrender_prof_take(CarRenderProf* out);
