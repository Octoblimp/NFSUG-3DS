// quickspline -- retail's QuickSpline (Speed.elf, QuickSpline.cpp): a uniform cubic spline through
// bVector4 control points, the track paths' curve (TrackPathManager::Init 0x80040964 builds one per
// TrackPath). New for NFSUG-3DS (TASKS.md #57), ported from the GameCube build function by
// function; see quickspline.c.
//
// The control points' w is the arc length: CalibrateLength writes each point's distance from the
// start into it, so GetPoint(t).w is the length along the curve at t and GetParam inverts it.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// QuickSplineEndPointType (QuickSpline +4). PORT: retail's enumerator names are not in the ELF;
// these name what FixupEndpoints / ClampParam do with each.
enum {
	QSPLINE_CYCLIC = 0,        // closed: wraps (bFMod), cp[-1] = cp[n-1], cp[n] = cp[0]
	QSPLINE_CLAMPED = 1,       // ends repeated, the parameter clamped to [min, max)
	QSPLINE_EXTRAPOLATED = 2,  // ends extended along the end segments, no clamp
};

// QuickSplineBasisType (QuickSpline +8): 0 Overhauser (Catmull-Rom), the only one retail
// gives a matrix (Init 0x801afea0). Not yet: any other basis (EvaluateSpline would read NULL).
enum { QSPLINE_OVERHAUSER = 0 };

// QuickSpline (0x2c bytes; ctor 0x801afdc4).
typedef struct {
	int unk0;             // +0x00: 0
	int endType;          // +0x04: QSPLINE_*
	int basis;            // +0x08
	float maxParam;       // +0x0c
	float minParam;       // +0x10
	float length;         // +0x14: CalibrateLength's total
	uint8_t dirty;        // +0x18: FixupEndpoints is due
	uint8_t unk19;        // +0x19: 1
	uint8_t unk1a;        // +0x1a: 3 cyclic, else 2
	uint16_t capacity;    // +0x1c
	uint16_t n;           // +0x1e: control points
	float (*mem)[4];      // +0x20: (capacity + 3) points
	float (*cp)[4];       // +0x24: mem + 1, so cp[-1] .. cp[capacity + 1] are valid
	const float (*basisMats)[4][4];  // +0x28: [deriv][power][control point]
} QuickSpline;

// __11QuickSpline...i 0x801afdc4 (with Init 0x801afea0): room for `capacity` points, none set.
// False when the allocation fails (NFSUG-3DS: retail does not check).
bool qs_init(QuickSpline* s, int endType, int basis, int capacity);
// _._11QuickSpline 0x801afe48.
void qs_free(QuickSpline* s);

// SetNumControlPoints 0x801affec: sets n and the parameter range. Write s->cp[0 .. n-1] after
// it and set s->dirty (retail's callers write the array directly, as TrackPathManager::Init).
void qs_set_num_control_points(QuickSpline* s, int n);

// CalibrateLength 0x801b0dbc: each point's w = the length so far (`steps` chords per segment).
void qs_calibrate_length(QuickSpline* s, int steps);

// ClampParam 0x801b03f4.
float qs_clamp_param(const QuickSpline* s, float t);

// GetPoint 0x801b05cc: the curve at t (deriv 0), its first (1) or second (2) derivative.
void qs_get_point(QuickSpline* s, float out[4], float t, int deriv);

// FindClosestParam 0x801b0810: Newton steps from `t` to the parameter nearest `p` (xyz),
// stopping when the projection on the tangent is under `tol`. `unused` is retail's int argument.
float qs_find_closest_param(QuickSpline* s, const float p[3], float t, float tol, int unused);

// GetParam 0x801b0bb8: the parameter whose w (arc length) is `dist`.
float qs_get_param(QuickSpline* s, float dist);
