// trackpath -- retail's track path: TrackPathManager, TrackPathCoordinate and TrackPathZone
// (Speed.elf, world/TrackPath.cpp). The racing line as splines through points, with the distance
// along the track at each, and the zones (wrong way, reset, traffic, tunnel, ...) laid over it.
// Race distance, laps, positions, the grid fallback and the AI ask it. New for NFSUG-3DS
// (TASKS.md #57); see trackpath.c and docs/formats/track_world.md.
//
// TRACKB<race> carries it in the nested chunk 0x80034147, three children back to back: the
// TrackPaths (0x28 each), the TrackPathPoints (0x14) and the TrackPathZones (0xb4), sorted by
// type (TrackPathManager::Loader 0x80040c14).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "quickspline.h"

// eTrackPathZoneType (TrackPathZoneTypeNames 0x802b6658).
enum {
	TPZ_NO_WRONG_WAY = 0,
	TPZ_WRONG_WAY = 1,
	TPZ_RESET = 2,
	TPZ_RESET_TO_POINT = 3,
	TPZ_TRAFFIC_DENSITY = 4,
	TPZ_TUNNEL = 5,
	TPZ_DRIFT_GATE = 6,
	TPZ_DRIFT_HOT_SPOT = 7,
	TPZ_TUTORIAL = 8,
	TPZ_SHORTCUT = 9,
	TPZ_STREAMER_PREDICTION = 10,
	TPZ_NUM = 11
};

// TrackPath (0x28 bytes in the file).
typedef struct {
	uint8_t unk0;       // +0x00
	uint8_t closed;     // +0x01: a loop (a cyclic spline), else open (extrapolated ends)
	int16_t first;      // +0x02: its first point
	int16_t end;        // +0x04: one past its last point
	int16_t count;      // +0x06: its points (the spline's control points); a closed path's
	                    // file has one more point after them, a copy of the first at distance 0
	float startDist;    // +0x08: the track distance at its start
	float length;       // +0x0c: the track length (path 0's is TrackPathManager +0)
	float distScale;    // +0x10: track distance per spline metre
	float startPos[2];  // +0x14: its first point's position (as the data has it; unread here)
	float endPos[2];    // +0x1c: its last point's (points[end - 1])
	uint32_t spline;    // +0x24: retail's QuickSpline* (0 in the file); NFSUG-3DS: unused, see
	                    // TrackPathManager.splines
} TrackPath;

// TrackPathPoint (0x14 bytes).
typedef struct {
	float pos[2];     // +0x00
	int8_t path;      // +0x08: its TrackPath
	uint8_t unk9;     // +0x09
	int16_t nbr[3];   // +0x0a: nearby points (on other paths too), -1 none
	float dist;       // +0x10: the track distance here
} TrackPathPoint;

// TrackPathZone (0xb4 bytes).
typedef struct {
	int32_t type;          // +0x00: TPZ_*, the zones sorted by it
	float resetPos[2];     // +0x04: RESET_TO_POINT's position (MaybeResetToTrackPathZone 0x8002664c)
	float resetDir[2];     // +0x0c: and heading
	float resetBelowZ;     // +0x14: resets only a car below this elevation (Car +0x64; 0: any)
	int8_t direction;      // +0x18: the race direction it applies to (0 / 1), -1 both
	uint8_t unk19;         // +0x19
	uint16_t visitInfo;    // +0x1a: cleared by ResetZoneVisitInfos
	float dist[3];         // +0x1c: track distances (one inside, its two ends?), mirrored by
	                       // SetReverseTrackDirection
	float bbMin[2];        // +0x28
	float bbMax[2];        // +0x30
	int32_t nverts;        // +0x38
	float verts[8][2];     // +0x3c: the outline
	int32_t data[14];      // +0x7c: per type; TRAFFIC_DENSITY: (min, max) distance per density
} TrackPathZone;

// TrackPathManager (TheTrackPathManager 0x80303514, 0x50 bytes).
typedef struct {
	float length;          // +0x00: the track length (path 0's +0x0c)
	int reverse;           // +0x04: SetReverseTrackDirection's
	int numPaths;          // +0x08
	TrackPath* paths;      // +0x0c
	int numPoints;         // +0x10
	TrackPathPoint* points;  // +0x14
	int numZones;          // +0x18
	TrackPathZone* zones;  // +0x1c
	int zoneStart[TPZ_NUM + 1];  // +0x20: the first zone of each type; [TPZ_NUM] = numZones
	QuickSpline* splines;  // NFSUG-3DS: each path's spline (retail: TrackPath +0x24)
} TrackPathManager;

// TrackPathCoordinate (0x28 bytes; ctor 0x80042304): one asker's place on the track.
typedef struct {
	float pos[2];                   // +0x00: the point it was last updated with
	const TrackPathPoint* closest;  // +0x08: the nearest path point, NULL none yet
	float param;                    // +0x0c: the spline parameter on closest's path
	float percent;                  // +0x10: dist / track length (a fraction, 0..1)
	float dist;                     // +0x14: the track distance (from the far end when reversed)
	float dir[2];                   // +0x18: the path's heading there (unit; flipped when reversed)
	int unk20, unk24;               // +0x20 / +0x24: zeroed by the ctor
} TrackPathCoord;

// TrackPathManager::Loader 0x80040c14 + Load 0x80040afc + Init 0x80040964 over TRACKB's chunks:
// points the manager into the buffer (it stays the caller's, must outlive the paths, and the
// zones in it are written) and builds each path's QuickSpline. False when TRACKB has none.
bool tp_load(uint8_t* trackb, uint32_t len);
// Close 0x80040a88 / Unload 0x80040bb0.
void tp_free(void);
bool tp_ready(void);
TrackPathManager* tp_manager(void);  // TheTrackPathManager

// SetReverseTrackDirection 0x8004114c: `reverse` = the race runs backwards (retail:
// EndGameFlowLoadingTrackSpecific 0x80049df0 passes TheRaceParameters +0xc == 1, the same
// direction CalculateRacerPositions tests). Call once per load: it mirrors the zones' distances.
void tp_set_reverse_track_direction(int reverse);

const TrackPathPoint* tp_find_closest_point(const float p[2]);              // 0x800411bc
const TrackPathPoint* tp_find_closest_point_dist(const float p[2], float dist);  // 0x800415b8
const TrackPathPoint* tp_find_closest_adjacent_point(const float p[2], const TrackPathPoint* pt);  // 0x80041754
float tp_compare_distances(float a, float b);          // 0x80041e08: a - b, wrapped on a loop
float tp_compare_percent_distances(float a, float b);  // 0x80041e70: the same on 0..100

// FindZone 0x800413fc: the first zone of `type` (after `prev`, when not NULL) for race direction
// `dir` with p inside it.
TrackPathZone* tp_find_zone_type(const float p[2], int dir, int type, const TrackPathZone* prev);
// FindZone 0x800414e8: the same over the types set in `typeMask`, from prev's type.
TrackPathZone* tp_find_zone(const float p[2], int typeMask, const TrackPathZone* prev);
TrackPathZone* tp_find_wrong_way_or_reset_zone(const TrackPathCoord* c, int dir);  // 0x800412ec
TrackPathZone* tp_find_reset_zone(const TrackPathCoord* c, int dir);                // 0x80041394
void tp_reset_zone_visit_infos(void);                                               // 0x8004157c

// TrackPathZone::GetIntercept 0x80041ee8: where the ray from `start` along `dir` crosses the
// zone's outline (the first edge found). TrackPathZone::IsPointInside 0x800422d4.
bool tp_zone_get_intercept(const TrackPathZone* z, float out[2], const float start[2], const float dir[2]);
bool tp_zone_is_point_inside(const TrackPathZone* z, const float p[2]);

// TrackPathManager::UpdatePosition 0x800418f8: c moved to p.
void tp_update_position(TrackPathCoord* c, const float p[2]);
// TrackPathManager::UpdatePosition 0x80041cf0: c moved to the point `dist` along path `path`'s
// spline (its arc length), `offset` to the side. Retail scales the offset by the tangent's length
// (dP/dt, about one point spacing: tens of metres), so a nonzero offset lands far off the path.
void tp_update_position_path(TrackPathCoord* c, float dist, float offset, int path);

// TrackPathCoordinate.
void tp_coord_init(TrackPathCoord* c);                        // ctor 0x80042304
void tp_coord_init_at(TrackPathCoord* c, const float p[2]);   // ctor 0x80042348
void tp_coord_update(TrackPathCoord* c, const float p[2]);    // UpdatePosition 0x800424b0
void tp_coord_update_dist(TrackPathCoord* c, float dist, float offset);  // UpdatePosition 0x800424e0 (path 0)
void tp_coord_reset(TrackPathCoord* c, const float p[2]);     // ResetPosition 0x80042510
void tp_coord_reset_dist(TrackPathCoord* c, float dist, float offset);   // ResetPosition 0x80042538
void tp_coord_reset_near(TrackPathCoord* c, const float p[2], float dist);  // ResetPosition 0x80042560

// CalculateRacerPositions 0x80020d34, its track-path branch (taken when the race has too few
// starting-position markers): `n` slots along path 0 from 100 m, 17 m apart in pairs, +-3 to the
// side -- times the tangent's length, as in tp_update_position_path, so the odd and even slots end
// up a few hundred metres apart on the PC data (every PC race has its markers, so retail never
// shows it). pos[i] z is 0 (the caller then stands it on the road); dir[i] the heading for bATan.
void tp_racer_positions_fallback(int n, float (*pos)[3], float (*dir)[2]);
