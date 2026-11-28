// The light streaks: the PC's LIGHTSTREAKS (Speed.exe 0x409b70, display.h). See trails.c.
//
// Once a frame, trails_frame(); then, for each eye, trails_begin() before the flare pass (true:
// the flares go into the streak buffer, which is then bound) and trails_end() after it.
#pragma once

#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

void trails_set_log(void (*sink)(const char* msg));

// The streaks this frame (`on`: LIGHTSTREAKS and LIGHTGLOW both on), `dt` seconds since the
// last frame. Call before any trails_begin() this frame.
void trails_frame(bool on, float dt);

// Before the eye's flare pass, `eyeTarget` bound with the world drawn: fades the eye's streak
// buffer, copies the eye's depth into it and binds it. False when the streaks are off or have no
// buffer: the flares then draw on `eyeTarget` as they always do, and trails_end() must not be
// called.
bool trails_begin(C3D_RenderTarget* eyeTarget, int eye);

// After the flare pass trails_begin() took: adds the buffer over `eyeTarget`, ONE / ONE, and
// binds `eyeTarget` again.
void trails_end(C3D_RenderTarget* eyeTarget, int eye);

// The buffers' VRAM back (at the race's end).
void trails_free(void);
