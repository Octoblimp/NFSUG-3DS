// tracklights -- the track's light packs, elSetupLights' QueryLightDatabase. New for NFSUG-3DS.
#pragma once

#include <3ds.h>
#include <stdbool.h>

#include "model3d.h"

// LoaderLightList 0x8015e82c's 0x80135000 branch, over a TRACKB<track>.LZC's decompressed bytes:
// how many lights were kept (0 when it has none).
int tracklights_load(const u8* trackb, u32 len);
void tracklights_free(void);
// QueryLightDatabase 0x8015fb24 at `pos`: the point and spot lights reaching it, as elSetupLights
// adds them (model3d_light_ig); at most MODEL3D_MAX_POINT_LIGHTS - 1. How many.
int tracklights_query(const float pos[3], Model3DPointLight* out);
