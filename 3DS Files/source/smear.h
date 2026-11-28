// The speed smear and its nitrous boost: SpeedPS.elf's eMotionBlurEffect (0x80007fa0), the
// screen effect the PC's MOTIONBLUR setting switches on (display.h). See smear.c.
//
// Once a frame, smear_update() with the camera and whether the player's nitrous is burning;
// then, for each eye, smear_draw() over the finished 3-D, before the 2-D.
#pragma once

#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

void smear_set_log(void (*sink)(const char* msg));

// The camera's eye and its basis (right, up, forward: unit, world space) this frame, `dt`
// seconds after the last; `nos` the player's nitrous burning. Call once a frame, before any
// smear_draw(); `on` false (MOTIONBLUR off) forgets the camera and lets the nitrous ramp go.
void smear_update(bool on, float dt, const float eye[3], const float right[3], const float up[3],
	const float fwd[3], bool nos);

// Over `target` (the top screen's eye, 240 x 400 or 240 x 800 RGBA8), bound with the 3-D
// finished in it: copies it, then draws the smears over it. False when nothing was drawn (too
// slow, off, or no memory). Leaves `target` bound.
bool smear_draw(C3D_RenderTarget* target);

// For the log: the last frame's speed factor (0..1), the nitrous ramp (0..NOStimer) and its
// state (0 off, 1 rising, 2 falling, 3 full).
void smear_debug(float* speedK, float* nosT, int* nosState);

// The capture's linear memory back (at the race's end).
void smear_free(void);
