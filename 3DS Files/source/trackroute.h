// trackroute -- retail's track routes: TrackRouteManager, TrackRoute, TrackRoutePoint and Signpost
// (Speed.elf, world/TrackRoute.cpp), and the human player's place on them (RealController /
// TrackedController / DrivingLocation, Speed.elf 0x801ae980..0x801afbec). The routes are the
// driving lines the AI, the traffic and the reset follow: each a run of points with the road's
// width, slope, per-line offsets and speeds, joined by signposts. New for NFSUG-3DS (TASKS.md #62,
// groundwork for #61's reset); see trackroute.c and docs/formats/track_routes.md.
//
// TRACKB<race> carries them in four top-level chunks (LoaderTrackRoutes 0x8003fcc4):
//   0x00034121 the TrackRoutes, back to back, each 0x27c + n x 0x88 bytes (TrackRouteManager::Loader
//              0x8003f534);
//   0x00034122 the Signposts (0x20 each: SignpostArray / NumSignposts);
//   0x00034123 the TrafficIntersections (0x170 each), absent on some races;
//   0x00034124 the CrossTrafficEmitters (0x108 each).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "trackpath.h"

#define TR_MAX_ROUTES 128   // TrackRouteManager's table (0x80 entries)
#define TR_MAX_POINTS 0x400 // TrackRoute's points (the loader's 0x2227c = 0x27c + 0x400 x 0x88)
#define TR_NUM_LINES 23     // driving lines per point (see the line numbers below)

// eTrackRouteType (TrackRouteTypeNames 0x803c0cd0: "Racing route", "Traffic route").
enum { TR_TYPE_RACING = 0, TR_TYPE_TRAFFIC = 1 };

// Driving line numbers (IsForwardsDrivingLine 0x8005a0e0, IsForwardsTrafficLane 0x8005a0f0,
// IsTrafficLane 0x8005a104, MakeDrivingLineNumberBackwards 0x8005a178): 0..4 the racing lines
// driving the route forwards (one per car class, GetDrivingLineNumberForCar 0x8005a1a0 =
// RideInfo::GetCarClass), 5..9 the same backwards, 10 unused in the data, 11..16 the forwards
// traffic lanes, 17..22 the backwards ones.
enum {
	TR_LINE_RACING_FWD = 0,
	TR_LINE_RACING_BWD = 5,
	TR_LINE_TRAFFIC_FWD = 11,
	TR_LINE_TRAFFIC_BWD = 17
};

// ePostednessType (IsPosted 0x8003eac4).
enum { TR_POSTED_RACERS = 0, TR_POSTED_TRAFFIC = 1, TR_POSTED_PLAYERS = 2 };

// FindClosestPoint's / GetNearestRoutePoint's flags. PORT: the names are ours; retail tests the
// bits as numbers.
enum {
	TRF_AHEAD = 0x1,           // only points ahead of the position (along the point's forward)
	TRF_BEHIND = 0x2,          // only points behind it
	TRF_POSTED_RACERS = 0x4,   // GetPostedForRacersForward
	TRF_TRACK_DISTANCE = 0x20, // measure with GetDistanceAway(pos, dist), not the plain distance
	TRF_IN_BOUNDS = 0x40,      // GetNearestRoutePoint: only a point whose road the position is on
	TRF_HAS_LANES = 0x80,      // GetNearestRoutePoint: only routes with traffic lanes (race direction)
	TRF_NO_LANES = 0x100,      // GetNearestRoutePoint: only routes without
	TRF_POSTED_TRAFFIC = 0x200, // GetPostedForTrafficForward
	TRF_POSTED_PLAYERS = 0x400, // GetPostedForPlayersForward
	TRF_NEAR = 0x800           // GetNearestRoutePoint: within 48 m (else 999999)
};

// TrackRoutePoint (0x88 bytes, in place after its TrackRoute's header).
typedef struct TrackRoutePoint {
	float pos[3];            // +0x00: x, y, z (ResetToRoutePoint stands the car at +0x8)
	float fwd[2];            // +0x0c: the unit heading driving the route forwards
	float bwd[2];            // +0x14: and backwards (not always -fwd: the previous segment's)
	float lenFwd;            // +0x1c: the length on to the next point (FuturePointsForwards::
	                         // GetLengthFromRoutePoint 0x801c0a40; 4 at the last point)
	float lenBwd;            // +0x20: back to the previous one (0x801c0cb0; 4 at the first)
	float widthLeft;         // +0x24: the road to the left of the point, driving forwards
	float widthRight;        // +0x28: and to the right (GetAmountOutOfBounds 0x8025f474)
	float sideSlope;         // +0x2c: z per metre to the right (GetForwardPosition(bVector3))
	float fwdSlope;          // +0x30: z per metre ahead, forwards (0x801c056c)
	float bwdSlope;          // +0x34: and backwards (0x801c06e8)
	float dist;              // +0x38: the distance around the track (GetDistanceAroundTrack)
	int16_t lineOffset[TR_NUM_LINES];  // +0x3c: each line's offset to the right, x 1/256 m
	                                   // (backwards lines: right of bwd); -1 where none
	uint8_t lineSpeed[TR_NUM_LINES];   // +0x6a: each line's speed (DrivingLocation::GetLineSpeed
	                                   // 0x801aea54 takes the byte as is)
	uint8_t signpost[2];     // +0x81: its signposts (indices into the sorted array), 0xff none
	uint8_t route;           // +0x83: its TrackRoute's number
	uint32_t bits;           // +0x84: GetBits 0x8025f090: bit 6 posted for racers forwards, 0x13
	                         // backwards, 0x14..0x18 the traffic intersection (31 none), 0x19 / 0x1a
	                         // posted for traffic fwd / bwd, 0x1b / 0x1c for players
} TrackRoutePoint;

// TrackRoute's per-line record at +0x38 (0x34 bytes; the loader swaps the float of 11 of them,
// the 11th overlapping hasLine below).
typedef struct {
	float unk0;              // +0x00: 999 on the unused lines
	char tag[0x2c];          // +0x04: a text tag (the tool's)
	uint8_t unk30[4];        // +0x30
} TrackRouteLineInfo;

// TrackRoute (0x27c bytes + its points).
typedef struct TrackRoute {
	uint32_t link[2];        // +0x00: retail's bTNode next / prev (junk in the file); NFSUG-3DS:
	                         // unused, see TrackRouteManager.racing / .traffic
	int16_t unk8;            // +0x08: 1 in the PC data
	int16_t number;          // +0x0a: its slot in TrackRouteManager.routes (AddRoute 0x8003f4d8)
	int32_t type;            // +0x0c: TR_TYPE_*
	int16_t numPoints;       // +0x10
	int16_t unk12;           // +0x12: = numPoints in the data
	uint8_t inChunk;         // +0x14: Unloader 0x8003f9b4 deletes a route with 0 (1 in the data)
	uint8_t reversed;        // +0x15: FuturePoints walk it backwards (IncrementPoint 0x801bed90)
	uint8_t typeFiveFwd;     // +0x16: InitTrackRoutes: a type-5 signpost leads onto it forwards
	uint8_t typeFiveBwd;     // +0x17: ... backwards (signpost +0xd == 1)
	float first;             // +0x18: SetFirstAndLast: the track distances it spans; first >
	float last;              // +0x1c: last when it crosses the start line
	float bbMin[2];          // +0x20
	float bbMax[2];          // +0x28
	int32_t unk30;           // +0x30
	int32_t unk34;           // +0x34: 0 / 1
	TrackRouteLineInfo lineInfo[10];  // +0x38
	float lineInfo10;        // +0x240: the 11th record's float
	uint8_t unk244[0x21];    // +0x244
	uint8_t hasLine[TR_NUM_LINES];  // +0x265: each line present (HasTrafficLaneData 0x8003f1f4)
	TrackRoutePoint points[];       // +0x27c
} TrackRoute;

// Signpost (0x20 bytes): where a route joins another.
typedef struct {
	float dist;              // +0x00: the track distance at its old point (SetDistances 0x8003e60c);
	                         // the array is sorted by it (InitTrackRoutes)
	uint16_t newPoint;       // +0x04: the point it leads to, on newRoute
	uint16_t oldPoint;       // +0x06: the point it leaves from, on oldRoute
	uint8_t unk8;            // +0x08: cleared by the ctor 0x8003e528
	uint8_t newRoute;        // +0x09
	uint8_t oldRoute;        // +0x0a
	uint8_t type;            // +0x0b: 3 = the route's end (old == new); RealController takes 2
	                         // and 8 (WantToTakeSignpost 0x801afb9c); see track_routes.md
	uint8_t unkc;            // +0x0c
	uint8_t backwards;       // +0x0d: 1 = for driving the routes backwards (SignPostDecision
	                         // 0x8005bbe0)
	uint8_t unke[6];         // +0x0e: +0x10 is 1 on type 3
	int32_t unk14;           // +0x14: -1 / 0 in the data
	uint32_t unk18;          // +0x18
	uint32_t unk1c;          // +0x1c
} Signpost;

// CrossTrafficEmitter (0x108 bytes, CrossTrafficEmitter.cpp 0x801c4614..0x801c4a34): a cross
// street's traffic route and where the TrafficTeleporter may put an ambient car on it. The loader
// (LoaderTrackRoutes 0x8003fcc4) swaps +0x00, +0x04 / +0x06, +0x08 / +0x0c and the eight floats of
// each [4][2] table; +0xd0 is bytes; +0xe0 and +0x100 are written at run time. Indices: the
// density (TheRaceParameters +0x10, 0..3), eCrossTrafficDirection (0 driving the cross route
// forwards, 1 backwards) and eTrackDirection (0 the race track forwards, 1 reversed).
typedef struct CrossTrafficEmitter {
	int32_t route;               // +0x00: the cross route's number
	int16_t primary[2];          // +0x04: [crossDir] the primary spot's point on it, -1 none
	float along[2];              // +0x08: [crossDir] how far ahead of that point a car goes
	                             // (TryToTeleportAmbientCar's TeleportCar / TooCloseToAnotherCar)
	float minTimeAhead[4][2];    // +0x10: [density][trackDir] s ahead of the player (x its speed)
	float primaryTime[4][2];     // +0x30: [density][trackDir] the primary spot's mean s ahead
	float primaryVar[4][2];      // +0x50: [density][trackDir] and its +-
	float minSpacing[4][2];      // +0x70: [density][trackDir] the room a teleported car needs, m:
	float maxSpacing[4][2];      // +0x90: min + Random(max - min)
	float speedMph[4][2];        // +0xb0: [density][trackDir] the cars' max speed, mph
	uint8_t enabled[4][2][2];    // +0xd0: [density][crossDir][trackDir]
	float primarySpot[4][2];     // +0xe0: ChooseNewPrimarySpotMaxTimeAhead's draw (run time)
	int8_t numCars;              // +0x100: cars using it (TrafficController::SetCrossTrafficEmitter)
	uint8_t pad101[7];
} CrossTrafficEmitter;
_Static_assert(sizeof(CrossTrafficEmitter) == 0x108, "CrossTrafficEmitter is 0x108 bytes");

// TrackRouteManager (TheTrackRouteManager 0x80303304, 0x210 bytes) plus the arrays the loader
// points at (SignpostArray 0x803c0cb8 .. NumCrossTrafficEmitters 0x803c0ccc).
typedef struct {
	// +0x00 / +0x08: retail's two bTLists, racing and traffic routes in load order.
	// NFSUG-3DS: arrays, not links in the records.
	TrackRoute* racing[TR_MAX_ROUTES];
	int numRacing;
	TrackRoute* traffic[TR_MAX_ROUTES];
	int numTraffic;
	TrackRoute* routes[TR_MAX_ROUTES];  // +0x10: by number
	Signpost* signposts;                // SignpostArray (r13 - 0x7a08)
	int numSignposts;                   // NumSignposts (r13 - 0x7a04)
	uint8_t* intersections;             // TrafficIntersectionArray (r13 - 0x7a00): 0x170-byte
	int numIntersections;               // records, trafficinter.h's TrafficIntersection
	CrossTrafficEmitter* emitters;      // CrossTrafficEmitterArray (r13 - 0x79f8): traffic.c's
	int numEmitters;                    // NumCrossTrafficEmitters (r13 - 0x79f4)
} TrackRouteManager;

// ---- loading ----

// LoaderTrackRoutes 0x8003fcc4 / TrackRouteManager::Loader 0x8003f534 over TRACKB's chunks: points
// the manager into the buffer (the caller's; it must outlive the routes and is written by
// tr_init_track_routes). False when TRACKB has no routes.
bool tr_load(uint8_t* trackb, uint32_t len);
// InitTrackRoutes 0x80040604: each route's SetFirstAndLast, the signposts' distances, sorted.
// Call after tp_load and tp_set_reverse_track_direction (EndGameFlowLoadingTrackSpecific
// 0x80049dcc / 0x80049df0 / 0x80049e08 in that order). False when the track path is not loaded.
bool tr_init_track_routes(void);
// UnloaderTrackRoutes 0x80040398.
void tr_free(void);
bool tr_ready(void);
TrackRouteManager* tr_manager(void);  // TheTrackRouteManager
TrackRoute* tr_get_route(int number); // TrackRouteManager +0x10[number], NULL none

// PORT: TheRaceParameters +0xc (the race direction, 1 = backwards) and the drag-race test
// (TheRaceParameters +0x60 || bIsDragRace, r13 - 0x7a54), which the code below reads as globals.
void tr_set_race_parameters(int direction, int dragRace);

// ---- TrackRoutePoint ----

TrackRoute* tr_point_route(const TrackRoutePoint* pt);    // TrackRouteManager +0x10[pt->route]
int tr_point_index(const TrackRoute* r, const TrackRoutePoint* pt);
uint32_t tr_point_get_bits(const TrackRoutePoint* pt, int word, int shift, int n);  // 0x8025f090
// GetForwardPosition 0x8003e6e8 / 0x8003e760: pos + fwd x along + (fwd.y, -fwd.x) x side; the
// bVector3 one adds z along the slopes (fwdSlope, sideSlope).
void tr_point_get_forward_position2(const TrackRoutePoint* pt, float out[2], float along, float side);
void tr_point_get_forward_position3(const TrackRoutePoint* pt, float out[3], float along, float side);
// GetBackwardPosition 0x8003e808 / 0x8003e880: the same along bwd (z: bwdSlope, -sideSlope).
void tr_point_get_backward_position2(const TrackRoutePoint* pt, float out[2], float along, float side);
void tr_point_get_backward_position3(const TrackRoutePoint* pt, float out[3], float along, float side);
Signpost* tr_point_get_signpost(const TrackRoutePoint* pt, int i);  // 0x8003e928
int tr_point_get_num_signposts(const TrackRoutePoint* pt);          // 0x8003ea94
int tr_point_get_traffic_intersection_number(const TrackRoutePoint* pt);  // 0x802632b4
// GetTrafficIntersection 0x8003e950: the raw 0x170-byte record. NFSUG-3DS: NULL past the array
// (retail returns array + n x 0x170 regardless). trafficinter.h decodes it.
const uint8_t* tr_point_get_traffic_intersection(const TrackRoutePoint* pt);
// GetDistanceAway 0x8003e988: max(|pos - pt|, |CompareDistances(pt dist, dist)| - 24).
float tr_point_get_distance_away_pos(const TrackRoutePoint* pt, const float pos[2], float dist);
// GetDistanceAway 0x8003ea58: CompareDistances(pt dist, dist), signed.
float tr_point_get_distance_away(const TrackRoutePoint* pt, float dist);
bool tr_point_is_posted(const TrackRoutePoint* pt, int type);            // 0x8003eac4
bool tr_point_is_posted_backwards(const TrackRoutePoint* pt, int type);  // 0x8003eb34
bool tr_point_is_posted_at_all(const TrackRoutePoint* pt);               // 0x8003eba4
bool tr_point_is_posted_at_all_backwards(const TrackRoutePoint* pt);     // 0x8003ec0c
bool tr_point_get_posted_for_racers_forward(const TrackRoutePoint* pt);   // 0x8025efe0
bool tr_point_get_posted_for_traffic_forward(const TrackRoutePoint* pt);  // 0x8025f00c
bool tr_point_get_posted_for_traffic_backward(const TrackRoutePoint* pt); // 0x8025f038
bool tr_point_get_posted_for_players_forward(const TrackRoutePoint* pt);  // 0x8025f064
float tr_point_get_distance_around_track(const TrackRoutePoint* pt);            // 0x8003ec88
float tr_point_get_distance_around_track_backwards(const TrackRoutePoint* pt);  // 0x8003ec74
// GetForwardsDrivingLineOffset 0x8003ecc0: line's offset to the right of fwd (a backwards line's
// is measured off bwd, so it is carried over).
float tr_point_get_forwards_driving_line_offset(const TrackRoutePoint* pt, int line);
// GetAmountOutOfBounds 0x8025f474: how far `lateral` (to the right of fwd, or of bwd when
// backwards) is past the road's edge; negative inside.
float tr_point_get_amount_out_of_bounds(const TrackRoutePoint* pt, float lateral, int backwards);

// ---- TrackRoute ----

// GetRelativePoint 0x8003edd0: the next point (forwards) or the previous, NULL past the end.
TrackRoutePoint* tr_route_get_relative_point(TrackRoute* r, const TrackRoutePoint* pt, bool forwards);
// FindClosestPoint 0x8003ee4c: the nearest point (by TRF_* `flags`) closer than maxDist, with
// `dist` the track distance for TRF_TRACK_DISTANCE; NULL when pos is not within maxDist of the
// route's box. It skips ahead (distance / 24 - 2 points) from points far away.
TrackRoutePoint* tr_route_find_closest_point(TrackRoute* r, const float pos[2], float maxDist, int flags, float dist);
// FindClosestPointAheadAtLeastThisFarAway 0x8003f0a4: the point ahead on the track (by
// CompareDistances against `dist`) whose distance away (pos may be NULL: the track distance
// alone) is least but at least minDist. The int and bool are unused, as retail.
TrackRoutePoint* tr_route_find_closest_point_ahead(TrackRoute* r, const float* pos, float dist, float minDist, int unused, bool unused2);
bool tr_route_has_traffic_lane_data(const TrackRoute* r, bool forwards);  // 0x8003f1f4
bool tr_route_distance_is_within_route(const TrackRoute* r, float dist);  // 0x8003f390

// ---- Signpost ----

TrackRoute* tr_signpost_get_new_route(const Signpost* s);            // 0x8003e568
TrackRoutePoint* tr_signpost_get_new_route_point(const Signpost* s); // 0x8003e594
TrackRoutePoint* tr_signpost_get_old_route_point(const Signpost* s); // 0x8003e5d0
int tr_signpost_get_index(float dist);  // GetIndex 0x8003e690: the first at or past dist, else 0

// ---- driving lines ----

bool tr_is_forwards_driving_line(int line);         // 0x8005a0e0
bool tr_is_forwards_traffic_lane(int line);         // 0x8005a0f0
bool tr_is_traffic_lane(int line);                  // 0x8005a104
bool tr_driving_line_number_is_forwards(int line);  // 0x8005a118
int tr_make_driving_line_number_backwards(int line);  // 0x8005a178
// GetNearestTrafficLane 0x80059f3c: the present traffic lane (forwards lanes 11..16 numbered as
// such in either direction) whose offset is nearest pos's at pt, lanes lo..hi (0xff: none)
// excluded; -1 none.
int tr_get_nearest_traffic_lane(const float pos[2], const TrackRoutePoint* pt, int direction, int lo, int hi);

// GetNearestRoutePoint 0x80058df8: over the racing routes, FindClosestPoint by `flags` (TRF_*),
// nearest wins. `routesToSearch` 0 / 1: all; 2: only routes with traffic lanes in the race
// direction; 3: against it. False when none.
bool tr_get_nearest_route_point(TrackRoute** route, TrackRoutePoint** pt, const float pos[2], int routesToSearch,
	int flags, float dist);

// ---- the player's place: RealController (Car +0x2c for a human, ControlMode 1) ----

// What the controller reads off its Car.
typedef struct {
	float pos[2];                // Car +0x5c
	float vel[2];                // Car +0x6c
	float fwd[2];                // Car +0x8c (the matrix's forward row)
	float speed;                 // Car +0x3d0
	const TrackPathCoord* coord; // Car +0x7d8 (its dist is Car +0x7ec, its dir Car +0x7f0)
	int carClass;                // RideInfo::GetCarClass 0x8018a6c8 (RideInfo +0x424)
	float halfWidth;             // GetCarSpaceBoundingBox's width x 0.5 (UpdateFuturePoints)
} TrackRouteCar;

// DrivingLocation (0xc bytes).
typedef struct {
	TrackRoute* route;       // +0x0
	TrackRoutePoint* point;  // +0x4
	int line;                // +0x8: the driving line, -1 none
} DrivingLocation;

// RealController (0x6c bytes; ctor 0x801af120) over TrackedController (ctor 0x801aec54); only the
// route fields are here.
typedef struct {
	TrackRoutePoint* point;   // +0x2c: TrackedController's: FindWhereIAm's point (its route is
	                          // the point's)
	float timer;              // +0x30: to the next FindWhereIAm (TrackedController::Think)
	float accel;              // +0x34: speed change per second between finds (ditto)
	float lastSpeed;          // +0x38: Car +0x3d0 at the last find
	int direction;            // +0x54: GetDirectionWithRespectToTrack as of the last Think
	DrivingLocation current;  // +0x48: what Car::GetRoute / GetRoutePoint answer
	struct FuturePoints* fp;  // +0x44: the look-ahead (the owner's storage; NULL none)
	uint32_t sticky[8];       // CarController +0x8..+0x24: the sticky signpost decisions
} TrackRouteLocation;

// The ctors (0x801aec54 then 0x801af120): FindWhereIAm(true) with no point yet, the
// DrivingLocations cleared, the direction the race's, the FuturePoints (loc->fp, set by the
// caller first) cleared in it.
void tr_location_init(TrackRouteLocation* loc, const TrackRouteCar* car);
// RealController::Think 0x801af3b0, its route part, once a frame: the direction (a change resets
// the FuturePoints and the sticky decisions), DoStickyDecisions, then UpdateFuturePoints 0x801af63c.
void tr_location_think(TrackRouteLocation* loc, const TrackRouteCar* car);
// TrackedController::FindWhereIAm 0x801aee64: the nearest point on the current point's route
// (24 m, posted for racers, by track distance), dropped when the car is more than 5 m off its
// road; else GetNearestRoutePoint over every racing route.
void tr_location_find_where_i_am(TrackRouteLocation* loc, const TrackRouteCar* car, bool racing);
// TrackedController::Think 0x801aece8 (TrackedController's own; RealController overrides it).
void tr_location_tracked_think(TrackRouteLocation* loc, const TrackRouteCar* car, float dt);
// TrackedController::SetCurrentRoute 0x801aee14 (vtable +0x2c; Car::ResetToRoutePoint calls it):
// sets +0x2c only; route and line are unused, as retail.
void tr_location_set_current_route(TrackRouteLocation* loc, const TrackRouteCar* car, TrackRoute* route,
	TrackRoutePoint* point, int line);
// GetDirectionWithRespectToTrack 0x801afae4 (vtable +0x8c): the race direction, flipped when the
// car (its velocity, its nose below 10 mph) heads against the track path. 1 = against the routes.
int tr_location_direction(const TrackRouteCar* car);
// TrackedController::GetAmountOutOfBounds 0x801af058 (vtable +0x5c): off the current point's road
// (forwards sides), 0 with no point.
float tr_location_amount_out_of_bounds(const TrackRouteLocation* loc, const TrackRouteCar* car);
// RealController::GetPlayerDrivingLineNumber 0x801af328: the nearest traffic lane in a drag race,
// else the car class.
int tr_location_player_driving_line(const TrackRouteCar* car, const TrackRoutePoint* pt);

// Car::GetRoute(bool) 0x80026a6c / GetRoutePoint(bool) 0x80026aa4 for a human (RealController
// GetCurrentRoute 0x801afbc4 / GetCurrentRoutePoint 0x801afbcc / GetCurrentDrivingLineNumber
// 0x801afbd4: the bool is unused).
TrackRoute* tr_location_route(const TrackRouteLocation* loc);
TrackRoutePoint* tr_location_point(const TrackRouteLocation* loc);
int tr_location_line(const TrackRouteLocation* loc);
