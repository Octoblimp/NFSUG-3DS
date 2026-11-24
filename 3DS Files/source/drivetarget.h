// drivetarget -- retail's DriveTarget (Speed.elf AI/DriveTarget.cpp, 0x8005bf50..0x8005e9f0): the
// run of up to 20 points an AI car steers along, built by the AI's actions from the future points
// and followed by the PsychoDriver. New for NFSUG-3DS (TASKS.md #62).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define DT_MAX_POINTS 20

// What DriveTarget reads off its Car.
typedef struct {
	float pos[3];  // Car +0x5c
	float vel[3];  // Car +0x6c
	float fwd[3];  // Car +0x8c: the matrix's forward row
	float speed;   // Car +0x3d0
} DtCar;

// DriveTarget (0x1ac bytes).
typedef struct {
	int count;                     // +0x000 (s8)
	float pts[DT_MAX_POINTS][3];   // +0x004: x, y, z (stride 0x10)
	int8_t route[DT_MAX_POINTS];   // +0x144: each point's TrackRoute number, -1 none
	int16_t point[DT_MAX_POINTS];  // +0x158: and its point index
	int8_t line[DT_MAX_POINTS];    // +0x180: and driving line
	float length;                  // +0x1a0: the 3D length along the points
	int8_t lastToCheck;            // +0x1a4: GetLastIndexToCheckForDrivability's index + 1, -1 none
	                               // (BuildDriveTargetAroundAvoidable sets it)
	bool clamped;                  // +0x1a8: an offset change was clamped to the road's edges
	// +0x194 / +0x198 GetFirstPoint's per-tick cache: PORT, not kept (the answer is recomputed,
	// which is the same within a tick); +0x19c BlendWithCurrentAcceleration's once-per-tick mark:
	// PORT, not kept (it only blends copies, whose mark Clear reset).
} DriveTarget;

void dt_init(DriveTarget* dt);  // ctor 0x8005bf50
// Clear(Car*, float) 0x8005c1a4: dist <= 0 empties it; else keeps the points ahead of the car up
// to `dist` along them, the last one interpolated.
void dt_clear(DriveTarget* dt, float dist, const DtCar* car);
// InterpolatePoint(Car*, float, bVector3*) 0x8005c400: the point `dist` (3D) along from the car;
// returns the index of the point before it (-1: between the car and the first point).
int dt_interpolate_point(const DriveTarget* dt, float dist, const DtCar* car, float out[3]);
// GetLateralOffset 0x8005c6f4: how far `pos` is to the right of the points.
float dt_get_lateral_offset(const DriveTarget* dt, const float pos[3]);
// AddPointToTarget(bVector3*, s8, short, s8, bool, Car*) 0x8005caa0.
bool dt_add_point(DriveTarget* dt, const float p[3], int route, int point, int line, bool checkSpacing,
	const DtCar* car);
// GetFirstPoint(Car*) 0x8005cdf4 / 0x8005ceb4: the first point ahead of the car's velocity and
// more than 4 m (DriveTargetMinDistanceToPointSquared) away; else the last.
int dt_get_first_point(const DriveTarget* dt, const DtCar* car);
// GetPoint(bVector3*, float) 0x8005d00c: the point at fractional index t, clamped.
void dt_get_point(const DriveTarget* dt, float t, float out[3]);
// Resample(Car*) 0x8005d158: the points respaced evenly along their length (count > 2).
void dt_resample(DriveTarget* dt);
void dt_shift_left(DriveTarget* dt, int n, bool recalc);  // ShiftLeft 0x8005e804
void dt_set_point(DriveTarget* dt, int i, const float p[3], int route, int point, int line);  // 0x8005e8e8
void dt_recalculate_length(DriveTarget* dt);  // RecalculateLength 0x8005e978
// IsPointAheadOfCar 0x800581d0 (CarController): thresh < norm(dir) . norm(p - pos), dir the
// velocity, or the forward row below 1 m/s.
bool dt_is_point_ahead_of_car(const DtCar* car, float thresh, const float p[3]);
