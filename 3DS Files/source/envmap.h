// The front-end car's env map (TASKS.md #93 stage 3): the reflection ps_Model mode 7 puts on the
// paint, the glass and the chrome.
//
// Copied from NFSU2-3DS 3DS Files/source/envmap.h, cut down to the front end's capture.
// Retail (Speed.elf) renders six 64x64 faces around the car -- three a frame, on schedule mode 0
// -- from a camera 0.95 m over it (EnvMapEyeOffset 0x8034bf24) turned to the view's camera, and
// folds them into a sphere map (cSphereMap::genSphereMap) that the car's env-mapped batches read
// at their view-space normal (model3d.c, carenv.v.pica). In the front end a face holds only the
// MiniWorld road (miniworld.c draws it).
#pragma once

#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

typedef struct EnvMap EnvMap;

// The six face render targets and the sphere map, in VRAM. NULL, logged, without the memory or
// the shader. citro3d will not delete a render target inside a frame: envmap_destroy() is for
// outside one only.
EnvMap* envmap_create(void (*log)(const char*));
void envmap_destroy(EnvMap* e);

// Forgets the faces: the next envmap_render_with() draws all six.
void envmap_reset(EnvMap* e);

// One frame's capture, inside the frame and before the top screen's scene: this frame's faces
// from `envEye` (the car + 0.95 m up), in the frame of a camera at `camEye` looking at it, each
// drawn by `draw` through `vp` from `eye` looking along `fwd` with `up` its up; then the sphere map. Leaves the
// GPU drawing on no target -- the caller binds its own again -- and citro3d's attributes,
// program, combiner, blend and depth test changed.
typedef void (*EnvMapDraw)(void* ctx, const C3D_Mtx* vp, const float eye[3], const float fwd[3],
	const float up[3]);
void envmap_render_with(EnvMap* e, EnvMapDraw draw, void* ctx, const float camEye[3],
	const float envEye[3]);

// The face schedule for the ENVMAP setting 1..3 (display.h, TASKS.md #100); 2 until set.
void envmap_set_level(int level);

// The sphere map, for model3d_set_car_env().
const C3D_Tex* envmap_sphere(const EnvMap* e);
