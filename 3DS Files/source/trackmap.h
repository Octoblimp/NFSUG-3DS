// trackmap -- the in-race track map: retail's TrackMap (Speed.elf, the GameCube debug build;
// TrackMap.cpp: the ctor 0x8019e394, Render 0x8019e6d4 and its helpers to 0x801a0aa4), which
// Player::SetHudFeaturesTrackMap 0x8002f178 makes when the HUD's map bit comes on and
// Player::RenderTrackMap 0x80031ef8 draws after the FEng HUD (eDisplayFrame). New for NFSUG-3DS
// (TASKS.md #63); the polygons go through model3d_hud_* (hudmap.v.pica).
#pragma once
#include <3ds.h>
#include <stdbool.h>

#include "texpack.h"

// The texture packs' lookup by name hash (retail's GetTextureInfo(hash, 1, 0)), or NULL.
typedef const TexPackEntry* (*TrackMapFind)(u32 hash);

// PORT: the textures the map draws, decoded for the race ahead of the map (retail's are resident
// with their packs: TRACK%d_MAP in TRACKS/TEX%dTRACK.BIN, the rest in GLOBAL/INGAMEB.BUN). The
// overlay pair (TRACKMAPFRAME, MAPBACK) is only looked up: no mode draws them (every mode's
// overlay flag is 0) -- they would be decoded when first drawn.
void trackmap_load_textures(int track, TrackMapFind find);
void trackmap_free_textures(void);

// TrackMap::TrackMap 0x8019e394 for the player, with HUD_SingleRace's track_map_placeholder
// (FEng position and size; `found` false when the package has none: the map is then disabled,
// as retail). The race's TrackInfo comes from racescene.
void trackmap_create(bool found, float feX, float feY, float feW, float feH);
void trackmap_destroy(void);
bool trackmap_exists(void);
// Player::SetTrackMapMode 0x8002e2fc, one player: `mode` (the options' 1P map byte) coerced to
// OnePlayerTrackMapModes (0x802c5940: 1, 3, 11, 5, 6), else its first, 1.
void trackmap_set_mode(int mode);
// TrackMap::Render 0x8019e6d4. `scale`, `left` and `top` place retail's 640x480 ePoly screen on
// the 3DS screen (screen = ePoly x scale + (left, top)); `screenW` is that screen's width (400
// top, 320 bottom). Between a C2D_Flush and a C2D_Prepare.
void trackmap_render(float scale, float left, float top, float screenW);
// PORT: the clipping box (the placeholder rectangle) in ePoly coordinates, x0 y0 x1 y1, for the
// caller to place the map where it likes. False when there is no enabled map.
bool trackmap_box(float box[4]);
// PORT (NFSUG-3DS: the map on the bottom screen): DrawMap's alpha scale (the mode's +0x34, 0.2 for
// the default mode) is taken as 1. Retail lays the map over the road, see-through; on the bottom
// screen there is nothing under it, and at 0.2 the road would be near black on black. The
// MapToScreen fade with distance stays.
void trackmap_set_opaque(bool opaque);
// PORT: widen the map's view by k (>= 1) for the next trackmap_render (1 is retail's).
void trackmap_set_wide(float k);
