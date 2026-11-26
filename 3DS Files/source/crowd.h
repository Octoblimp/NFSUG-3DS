/*
 * crowd.h -- the NIS scenes' people (TASKS.md #104; docs/retail_nis_crowd.md): the NISCrowd and
 * NISFlagGirl WorldObjects LaunchCohort (0x8017ffb4) spawns when a scene is activated, skinned
 * characters played by AnimationMover's CAnimCtrl (0x80181240, AdvanceAnimTime 0x800856ac).
 *
 * From GLOBAL/NISCROWD.BIN (tools/crowd_pack.py, whose docstring is the format). The skinning is
 * NFSU2-3DS's crowd.c (the same EAGL skeletons and skinned solids): per bone local = qt(q, t),
 * global = local x parentGlobal, S = invBind x global, a vertex v' = sum w x (v x S_bone), row
 * vectors; then the person's placement and the scene's. Done on the CPU into each person's own
 * copy of the model's vertex pool (model3d_use_pool) and drawn lit, as the cars.
 *
 * The clock (AdvanceAnimTime): frame = t x speed x 30 (speed: the info's, 1 when 0, x 0.5);
 * CAnimCtrl flags 0x10 loop to the start past the end, 0x20 stop at the end, 0x40 ping-pong
 * (holding +0x68 frames at the end), 0x80 frozen. Between keys (one an anim frame) the quaternion
 * is nlerped and the translation lerped.
 */
#ifndef NFSUG_CROWD_H
#define NFSUG_CROWD_H

#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

#include "model3d.h"

typedef struct Crowd Crowd;

// The people of NIS scene `section` (2301..2338) from <gameDir>/GLOBAL/NISCROWD.BIN; NULL when
// the file or the scene has none (the scene then plays without them).
Crowd* crowd_load(const char* gameDir, int section);
void crowd_free(Crowd* c);
int crowd_count(const Crowd* c);

// The ground under `p` (world), false for none. AnimationMover's start matrix takes its height
// from TopologyCoordinate::GetElevation: each person is stood on it once, where first drawn.
void crowd_ground_source(bool (*fn)(const float p[3], float* outZ));

// Poses (skins) and draws, at `t` seconds since the scene was activated, every person in view of
// `vp`, in `light` from `eye`; `scene` is the NIS starting matrix (rows: axes, row 3 the origin).
// Writes the pools the GPU reads: call after C3D_FrameBegin, between model3d_begin / _end. A
// person already posed at `t` is not skinned again (the second eye); half are re-posed a frame.
void crowd_draw(Crowd* c, float t, const C3D_Mtx* vp, const float scene[4][3], const float eye[3],
	const Model3DLight* light);
// How many the last crowd_draw drew, and its skinning's ticks.
int crowd_in_view(const Crowd* c);
u64 crowd_skin_ticks(const Crowd* c);

#endif
