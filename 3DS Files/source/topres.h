// PORT: the top screen's resolution (the Configure Graphics Card screen's Resolution row, #100).
//
// GFX(RES) holds the port's choice: DISPLAY_RES_AUTO (0) renders the top screen at 800 x 240
// (libctru's wide mode, twice the pixels across) while the 3D slider is off and at 400 x 240
// while a race is in 3D; DISPLAY_RES_400 (1) keeps 400 x 240. Wide mode doesn't work on the
// Old 2DS: there Auto is 400 x 240.
//
// The top screen's render target keeps its pointer; its colour and depth buffers are swapped
// for ones twice as tall (the framebuffer is rotated: the 400 axis is its height) at the start
// of a frame, once the last frame's GPU work and display transfer are done. Everything drawn
// in 2-D keeps its 400 x 240 coordinates (C2D_SceneSize is wrapped to give the 400-wide scene
// on the wide target); the 3-D projections use a fixed 400 / 240 aspect, so they fill the wide
// viewport unchanged.
#pragma once
#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

// The top screen's left-eye target (the one that can go wide). Call once after creating it.
void topres_init(C3D_RenderTarget* top);

// From the C3D_FrameBegin wrap, after a successful begin: switch to the mode GFX(RES) and the
// stereo state ask for.
void topres_frame_begin(void);

// In place of gfxSet3D: 3D on leaves wide mode at the next frame's start.
void topres_set_stereo(bool on);

// 2 while the top target is 800 wide, else 1 (framebuffer pixels per 2-D unit along the 400
// axis, for C3D_SetScissor).
int topres_scale(void);

// False on the Old 2DS (no wide mode).
bool topres_wide_supported(void);
