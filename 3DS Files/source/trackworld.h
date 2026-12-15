// trackworld -- a race's streamed world: the sections, which ones are seen, and drawing them
// (TASKS.md #67). New for NFSUG-3DS; see trackworld.c.
#pragma once
#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

#include "topology.h"

// Loads the race's TRACKB (TRACKS/TRACKB<race>.lzc: its VisibleSections) and the stream's index
// (TRACKS/<stream>/WORLD<race>.NFSX, tools/track_pack.py), then the sections seen from `start` (x, y in
// the world) synchronously, so the first frame has its world. `reverse` is TheRaceParameters+4 (0x802f56dc).
// `start` NULL is the race's grid slot 0.
bool trackworld_load(const char* gameDir, int race, const char* stream, bool reverse, const float start[2]);

// The race's starting grid (CalculateRacerPositions 0x80020d34, from the TRACKB's
// Forward/BackwardStartingPosition markers by the race's direction): slot's position and its
// heading as a bAngle (65536 a turn; the car faces (cos, sin)), z the road's under the marker
// (TopologyCoordinate::GetElevation). False if the slot has no marker.
bool trackworld_grid(int slot, float pos[3], u16* angle);
// GetNumTrackPositionMarkers(name) 0x8003b7bc and GetTrackPositionMarker(name, i) 0x8003b7e0:
// the TRACKB's 0x34146 markers named `name` (bStringHash), the i-th in file order. Any out
// pointer may be NULL; false if there is no such marker.
int trackworld_marker_count(const char* name);
bool trackworld_marker(const char* name, int index, float pos[3], int* param, u16* angle);

// TopologyCoordinate::GetElevation (topology.h) on the loaded race's road through the asker's own
// coordinate `c` (topo_coord_init it once); with no road loaded, as a miss.
float trackworld_elevation(TopoCoord* c, const float p[3], int* terrain, float normal[3], bool* hit);
void trackworld_free(void);
// PORT: frees every loaded section nothing wants (the pool grows into free linear memory while
// racing): before the pause's and the post-race screens' packages load.
void trackworld_trim(const char* why);
bool trackworld_ready(void);
const u8* trackworld_trackb(u32* len);

// Once a frame with the camera's position: finds its drivable section and pages the sections it
// sees (the reads on a worker thread, at most one section made into a model per call).
void trackworld_update(const float cam[3]);
// PORT (#105): the sections made into models (on the loader thread) / unloaded since the last call,
// and the loader's time making them.
void trackworld_frame_stats(int* made, float* makeMs, int* evicted);
// The camera's sections not drawable yet (the post-race loading waits for 0, #104's ending NIS).
int trackworld_current_pending(void);
// The player car's position and velocity (x, y) for the predicted zone (StreamingPositionEntry),
// before trackworld_update each frame. Without it only the camera's sections are read.
void trackworld_set_stream_position(const float pos[2], const float vel[2]);

// Draws what WhatSectionsShouldWeDraw would: the camera's drivable section's visible sections
// and every loaded Z (26xx) section. `vp` is projection x view. Between model3d_begin/_end.
void trackworld_draw(const C3D_Mtx* vp);
// NFSUG-3DS (#56): the reflection view's scenery (track_pack.py's mirrored runs 3..5), for the
// wet road's picture. The same `vp` as trackworld_draw; between model3d_begin/_end.
void trackworld_draw_reflection(const C3D_Mtx* vp);
// NFSUG-3DS (#100, WORLDENVMAP): an env view's scenery (track_pack.py's runs 6..8) from `eye`, the
// view's H = 256 / tan(fov / 2) choosing the LODs. Between model3d_begin/_end.
void trackworld_draw_env(const C3D_Mtx* vp, const float eye[3], float H);
// NFSUG-3DS (#100, HEADLIGHTS): the headlight view's six planes (world space, a point inside has
// x a + y b + z c + d >= 0 for each), NULL off. While set, trackworld_draw also draws its batches
// in them again with model3d_draw_headlight_list, after the opaque pass.
void trackworld_set_headlight(const float planes[6][4]);
// DrawAScenery's LODs (trackworld.c): the view's position and H (256 / tan(fov / 2)) for the
// next trackworld_draw.
void trackworld_set_lod_view(const float eye[3], float H);
// A view's far plane for trackworld_draw (sections whose box is further from the LOD eye are
// skipped); 0 turns it off. The rear-view mirror's 192.
void trackworld_set_far_cull(float far);
// #100 WorldLOD < 2: the player view's LOD-0 picks swapped for the next model (track_pack.py KIND_*).
void trackworld_set_lod_swap(bool on);

// The drivable section the camera is in (its number, A1 = 101), or -1.
int trackworld_drivable_section(void);
// NFSUG-3DS (#56, eRenderWorldLightFlares): that section's visible-section list (DrivableScenery
// Section +0x10 count, +0x14 numbers); 0 and NULL when the camera is in none.
int trackworld_visible_sections(const s16** out);
