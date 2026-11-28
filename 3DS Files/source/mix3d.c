/* NFSUG-3DS mix3d.c -- EAXS_3DMixer::GenerateDistanceRolloff and EAXS_SoundShape (mix3d.h). */
#include "mix3d.h"

#include <math.h>

#include "mixmgr.h"

// st3DMCTL_* (0x802c2100 + 0x6c n): +0, +4, +0x18[4], +0x28[4], +0x38[4][2], +8, +0x64.
#define MC(k, q, s0, s1, s2, s3, n0, x0, n1, x1, n2, x2, n3, x3, r, dp) \
	{ k, q, { s0, s1, s2, s3 }, { 0, 0, 0, 0 }, { n0, n1, n2, n3 }, { x0, x1, x2, x3 }, r, dp }
const Mix3dCtl k_mc_AIEngines =             // 0x802c216c
	MC(2, 1, 5, 5, 5, 5, 2.0f, 150.0f, 2.0f, 120.0f, 2.0f, 100.0f, 2.0f, 120.0f, 2, 1.2f);
const Mix3dCtl k_mc_TrafficCar =            // 0x802c2244
	MC(4, 1, 5, 5, 5, 5, 10.0f, 50.0f, 10.0f, 50.0f, 10.0f, 50.0f, 10.0f, 50.0f, 2, 0.5f);
const Mix3dCtl k_mc_TrolleySndObj =         // 0x802c2460
	MC(4, 1, 5, 5, 5, 5, 20.0f, 160.0f, 20.0f, 120.0f, 20.0f, 100.0f, 20.0f, 120.0f, 2, 0.0f);
const Mix3dCtl k_mc_BridgeWarningySndObj =  // 0x802c24cc
	MC(4, 1, 5, 5, 5, 5, 25.0f, 220.0f, 25.0f, 150.0f, 25.0f, 140.0f, 25.0f, 150.0f, 2, 0.0f);
const Mix3dCtl k_mc_FountainSndObj =        // 0x802c2538
	MC(4, 1, 5, 5, 5, 5, 20.0f, 125.0f, 20.0f, 100.0f, 20.0f, 85.0f, 20.0f, 100.0f, 2, 1.0f);
const Mix3dCtl k_mc_PlaneSndObj_0 =         // 0x802c2610
	MC(4, 1, 1, 1, 1, 1, 80.0f, 200.0f, 80.0f, 200.0f, 80.0f, 200.0f, 80.0f, 200.0f, 2, 1.0f);
const Mix3dCtl k_mc_NormalCollisionsObj =   // 0x802c267c
	MC(4, 1, 5, 5, 5, 5, 10.0f, 80.0f, 10.0f, 30.0f, 10.0f, 30.0f, 10.0f, 30.0f, 2, 1.0f);
const Mix3dCtl k_mc_SmokableCollisionObj =  // 0x802c26e8
	MC(4, 1, 5, 5, 5, 5, 10.0f, 60.0f, 8.0f, 35.0f, 10.0f, 60.0f, 8.0f, 35.0f, 2, 1.0f);
const Mix3dCtl k_mc_MonoPointStreamObj =    // 0x802c2754
	MC(4, 1, 3, 3, 3, 3, 20.0f, 150.0f, 20.0f, 150.0f, 20.0f, 150.0f, 20.0f, 150.0f, 2, 1.0f);
const Mix3dCtl k_mc_Lamppost =              // 0x802c2ab4 (kind 0: no roll-off)
	MC(0, 1, 1, 1, 1, 1, 20.0f, 100.0f, 20.0f, 80.0f, 20.0f, 100.0f, 20.0f, 80.0f, 0, 1.0f);
const Mix3dCtl k_mc_Wind =                  // 0x802c2b20
	MC(4, 1, 2, 2, 2, 2, 1.0f, 65.0f, 1.0f, 65.0f, 1.0f, 65.0f, 1.0f, 65.0f, 0, 1.0f);

// One table entry of curve `sel` (GetCurveOutput's cases, at index i of 512).
static int curve_at(int sel, int i) {
	const int t = mixmgr_q15pow(i);
	switch (sel) {
	case 2:
	case 4: return t * t >> 15;
	case 3: return 0x7fff - mixmgr_q15pow(0x1ff - i);
	case 5: return t * (0x7fff - mixmgr_q15pow(0x1ff - i)) >> 15;
	default: return t;  // 1 (PORT: 6..8 blend in GetDistanceRolloff's table; no UG1 record uses them)
	}
}

int mix3d_curve(int sel, float x) {
	// x * 511.9999 (0x8027fcf0); past 511.5 (0x8027fcf4) the curve is 0.
	const float fx = x * 511.9999f;
	if (fx > 511.5f)
		return 0;
	if (sel == 0)
		return (int)((1.0f - x) * 32767.0f);
	const int i = fx < 0.0f ? 0 : (int)fx;
	const float frac = i == 0x1ff ? 0.0f : fx - (float)i;
	const int v = curve_at(sel, i);
	const int dv = frac > 0.0f && i < 0x1ff ? curve_at(sel, i + 1) - v : 0;
	const int r = v + (int)(frac * (float)dv);
	return r > 0x7fff ? 0x7fff : r;
}

static int rolloff(const Mix3dCtl* c, float d, uint16_t azim, const float* mn, const float* mx) {
	if (c->kind == 0 || c->kind > 4)
		return 0x7fff;
	// GenerateQuadrant: 0..0x3fff quadrant 0, then 1, 2, 3 clockwise; +0xb0 the angle inside it.
	int q = 0;
	uint16_t a = 0;
	if (c->quadSrc == 1 || c->quadSrc == 2) {
		q = azim >> 14;
		a = azim & 0x3fff;
	}
	const int q1 = (q + 1) & 3;
	float v0 = d, v1 = d;
	if (c->kind == 1 || c->kind == 3) {  // bCos / bSin of the angle
		const float r = (float)a * (6.2831853f / 65536.0f);
		v0 = d * cosf(r);
		v1 = d * sinf(r);
	}
	// The linear mode (+0x28[q] == 0); clamped to 0..1. PORT: the inverse mode isn't used by UG1.
	const float n0 = v0 - mn[q] < 0.0f ? 0.0f : (v0 - mn[q]) / (mx[q] - mn[q]);
	const float n1 = v1 - mn[q1] < 0.0f ? 0.0f : (v1 - mn[q1]) / (mx[q1] - mn[q1]);
	// GetAzimShapeOutput: this quadrant's curve, the next one's, blended by the angle.
	const int r0 = mix3d_curve(c->sel[q], n0 > 1.0f ? 1.0f : n0);
	const int r1 = a ? mix3d_curve(c->sel[q1], n1 > 1.0f ? 1.0f : n1) : 0x7fff;
	return (r0 * (0x7fff - 2 * (int)a) >> 15) + (r1 * (int)a * 2 >> 15);
}

int mix3d_rolloff(const Mix3dCtl* c, float dist, uint16_t azim) {
	return rolloff(c, dist, azim, c->mn, c->mx);
}

int mix3d_rolloff_mm(const Mix3dCtl* c, float dist, uint16_t azim, float mn, float mx) {
	const float n[4] = { mn, mn, mn, mn }, x[4] = { mx, mx, mx, mx };
	return rolloff(c, dist, azim, n, x);
}

float mix3d_doppler(const Mix3dCtl* c, float rate) {
	if (c->dopRef != 1 && c->dopRef != 2)
		return 1.0f;
	// PORT: retail doesn't guard the divide; a source closing at over half the speed of sound
	// (x dop) is held at 2 (the pitch caps at 0x1fa0 anyway).
	const float den = c->dop * rate + 343.0f;
	return den < 171.5f ? 2.0f : 343.0f / den;
}

float mix3d_range_rate(const float src[3], const float srcVel[3], const float lis[3], const float lisVel[3]) {
	const float d[3] = { src[0] - lis[0], src[1] - lis[1], src[2] - lis[2] };
	const float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
	if (l < 1e-3f)
		return 0.0f;
	float r = 0.0f;
	for (int k = 0; k < 3; k++)
		r += ((srcVel ? srcVel[k] : 0.0f) - (lisVel ? lisVel[k] : 0.0f)) * d[k] / l;
	return r;
}
