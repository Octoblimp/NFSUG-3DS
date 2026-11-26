// worldflares -- the track's world light flares (the streetlights' glow) in the race. New for
// NFSUG-3DS (TASKS.md #56): LoaderLightList's 0x80135100 packs, MakeMapping and
// eRenderWorldLightFlares (Speed.elf 0x801634dc); see worldflares.c.
#pragma once
#include <3ds.h>

#include "flares.h"

// From the race's TRACKB (trackworld_trackb), after trackworld_load (the topology gives each
// flare's reflection ground). Returns the number of flares (0: none).
int worldflares_load(const u8* trackb, u32 len);
void worldflares_free(void);
// eRenderWorldLightFlares(view, v->type) for the camera's drivable section (trackworld's).
void worldflares_draw(const FlareView* v);
// The flares submitted since the last call (the race log).
u32 worldflares_take(void);
