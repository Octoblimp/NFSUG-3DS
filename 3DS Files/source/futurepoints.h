// futurepoints -- retail's FuturePoint / FuturePoints (Speed.elf AI/FuturePoints.cpp,
// 0x801bc72c..0x801c0b40): the AI car's look-ahead along the track routes, one point per route
// point from a little behind the car to a few seconds ahead, with each driving line's fixup (the
// sideways correction where a signpost joins two routes) and the road's usable width (MinL /
// MaxL). DriveTargets are built from them. New for NFSUG-3DS (TASKS.md #62).
//
// FuturePointsForwards / FuturePointsBackwards (and FuturePointForwards / FuturePointBackwards)
// are one struct here with a direction: 0 driving the routes forwards, 1 backwards. A point's own
// direction flips again on a route marked reversed (CreateNewFuturePoint 0x801c086c / 0x801c0adc).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "trackroute.h"

#define FP_MAX 40      // FuturePoints +0x4: 40 pointers (FillUpArray stops past 39)
#define FP_FIXUPS 7    // [0] the car-class driving line, [1..6] traffic lanes 11..16

// FuturePoint (0x70 bytes, from a SlotPool).
typedef struct {
	float fixup[FP_FIXUPS];  // +0x00 / +0x04
	float minL[FP_FIXUPS];   // +0x1c / +0x20
	float maxL[FP_FIXUPS];   // +0x38 / +0x3c
	float dist;              // +0x54: the distance along the points from the first
	int8_t route;            // +0x58: the TrackRoute number, -1 none
	int16_t point;           // +0x5a: the point index, -1 none
	bool took;               // +0x5c: reached over a signpost
	bool backwards;          // the vtable: FuturePointBackwards
	// +0x60 owner, +0x64 prev, +0x68 next: PORT, by index in FuturePoints.fp.
} FuturePoint;

// CarController::SignPostDecision 0x8005bbe0, which FuturePoints::AdvancePoint asks.
typedef bool (*FpSignpostFn)(void* user, const Signpost* sp);

// What FuturePoints reads off its Car and CarController.
typedef struct {
	int carClass;          // RideInfo::GetCarClass: the car's driving line (forwards number)
	float pos[2];          // Car +0x5c
	float lookahead;       // CarController::CalculateLookaheadDistance 0x8005bb8c
	bool keepBehind;       // CarController vtable +0x54 (AIDriver: KeepFuturePointsBehindMe, 1)
	FpSignpostFn decide;   // SignPostDecision on the car's controller
	void* user;
} FpCar;

// FuturePoints (0xd8 bytes).
typedef struct FuturePoints {
	int dir;                 // the vtable: 0 FuturePointsForwards, 1 FuturePointsBackwards
	int count;               // +0x00
	FuturePoint fp[FP_MAX];  // +0x04 (pointers in retail)
	int index;               // +0xa8: Update's index of the car's location, -1 none
	// The aggregate data (ClearAggregateData 0x801bc7c8 / FillInAggregateData 0x801bca88).
	bool lineExtends;        // +0xac: the class driving line runs on through every route ahead
	bool laneExtends[6];     // +0xb0..+0xc4: traffic lanes 11..16, the same
	int firstIntersection;   // +0xc8: the first point at a traffic intersection, -1 none
	bool anySp10;            // +0xcc: a signpost ahead with +0x10 set (AllowTeleportation's)
	int firstType9;          // +0xd0: the first point with a type-9 signpost, -1 none
	int carClass;            // PORT: the last Update's FpCar carClass (ShiftLeft refills with it)
} FuturePoints;

void fp_init(FuturePoints* f, int dir);  // ctor: Clear
void fp_clear(FuturePoints* f);          // Clear 0x801bc72c
// Update(DrivingLocation*, Car*) 0x801bcc78.
void fp_update(FuturePoints* f, const DrivingLocation* loc, const FpCar* car);
// GetClosestPoint(bVector2*, int flags, int start) 0x801bdb9c: flags 1 = only points ahead of
// pos, 2 = only behind; -1 none.
int fp_get_closest_point(const FuturePoints* f, const float pos[2], int flags, int start);
// GetClosestPoint(float, int, int) 0x801be268: by distance along.
int fp_get_closest_point_dist(const FuturePoints* f, float d, int flags, int start);
// GetDL(bVector2*, float*, float*, int) 0x801be030 / GetDL(Car*, ...) 0x801be148.
int fp_get_dl(const FuturePoints* f, const float pos[2], float* d, float* l, int line);
int fp_get_dl_car(const FuturePoints* f, const float pos[2], float* d, float* l, int line);
// CalculateCurvature(int, bVector2*, float) 0x801be5d0 over 0x801be308.
float fp_calculate_curvature(const FuturePoints* f, int line, const float pos[2], float dist);
// CalculateCurvature(int, int, float) 0x801be308 from point idx (dist < 0: the first, middle and last
// points; dist >= 0, which no AI code asks for, left out).
float fp_calculate_curvature_at(const FuturePoints* f, int line, int idx, float dist);
// WhichSignpostWasTaken 0x801be8b8: the signpost between point i and i + 1, NULL none.
const Signpost* fp_which_signpost_was_taken(const FuturePoints* f, int i);

// ---- FuturePoint ----
TrackRoutePoint* fpt_route_point(const FuturePoint* p);
// GetPosition(bVector3*, float, float, int) 0x801bf29c: `dist` along, `lateral` right of the line.
void fpt_get_position3(const FuturePoint* p, float out[3], float dist, float lateral, int line);
void fpt_get_position2(const FuturePoint* p, float out[2], float dist, float lateral, int line);  // 0x801bf40c
float fpt_get_l(const FuturePoint* p, const float pos[2], int line);  // GetL 0x801bf5c0
float fpt_get_d(const FuturePoint* p, const float pos[2]);            // GetD 0x801bf918
float fpt_get_fixup(const FuturePoint* p, int line);                  // GetFixup 0x801bf9e4
float fpt_get_max_l(const FuturePoint* p, int line);                  // GetMaxL 0x801bfa64
float fpt_get_min_l(const FuturePoint* p, int line);                  // GetMinL 0x801bfae4
float fpt_get_amount_out_of_bounds(const FuturePoint* p, float l, int line);  // 0x801bf24c
float fpt_get_driving_line_speed(const FuturePoint* p, int line);     // 0x801bfca8
float fpt_get_unadjusted_min_l(const FuturePoint* p, int line);       // 0x801c0194 / 0x801c03e8
float fpt_get_unadjusted_max_l(const FuturePoint* p, int line);       // 0x801c006c / 0x801c02c0
// GetForwardSlope (FuturePointForwards / Backwards): the route point's slope in the points'
// direction (0, DAT_8028af18, without a point).
float fpt_get_forward_slope(const FuturePoint* p);

// ---- the traffic's (aggregate data, lanes) ----
// DoesDrivingLineExtendAllTheWay 0x801bd9bc.
bool fp_does_driving_line_extend_all_the_way(const FuturePoints* f, int line);
// FuturePoint::IsDrivingLineValid 0x801bfb64 for point `i`; carType is Car +0x24 (2: no
// extends-all-the-way test; a traffic car is 4).
bool fp_is_driving_line_valid(const FuturePoints* f, int i, int line, int carType);
// FuturePoint::CanChangeDrivingLine 0x801bfda8: `to` a forward line that IsDrivingLineValid, and
// a traffic lane to traffic lane change on track 1206 / 1214 allowed lane by lane by
// InvalidLaneChange::IsValidLaneChange 0x801bff90 at the car's distance `dist` (Car +0x7ec) and
// its controller's direction `dir` (vtable +0x8c, GetDirectionWithRespectToTrack).
bool fp_can_change_driving_line(const FuturePoints* f, int i, int from, int to, int carType, float dist,
	int dir);
// The race's track (TrackInfo +0x6c, the number the InvalidLaneChange tables are keyed by).
void fp_set_track(int track);
// PORT: how many lane changes the tables refused since fp_set_track.
unsigned fp_refused_lane_changes(void);
// InterpolateDrivingLineSpeed 0x801be640: the line's speed at distance `d` along the points.
float fp_interpolate_driving_line_speed(const FuturePoints* f, float d, int line);
// AreDrivingLineSpeedsIncreasingMonotonically 0x801bece8: the line's speed never drops from point
// `start` to the last.
bool fp_are_driving_line_speeds_increasing_monotonically(const FuturePoints* f, int line, int start);
// GetMinForwardSlopeDifference 0x801be768: the most negative slope change between neighbouring
// points from `start` up to distance `d`, *atD where (99999 and 99999 when none).
float fp_get_min_forward_slope_difference(const FuturePoints* f, int start, float d, float* atD);
// AllowTeleportation 0x801be850: a signpost with +0x10 set ahead and fewer than 2 points left
// past distance `d`.
bool fp_allow_teleportation(const FuturePoints* f, float d);
