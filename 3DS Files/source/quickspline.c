// quickspline -- retail's QuickSpline (Speed.elf, QuickSpline.cpp). New for NFSUG-3DS (TASKS.md
// #57), ported from the GameCube build function by function; see quickspline.h.
//
// Ported: ctor 0x801afdc4, Init 0x801afea0, dtor 0x801afe48, SetNumControlPoints 0x801affec,
// FixupEndpoints 0x801b00b4, EvaluateSpline 0x801b0378, ClampParam 0x801b03f4,
// GenerateExtrapolatedControlPoints 0x801b0454, GetPoint 0x801b05cc, FindClosestParam 0x801b0810,
// GetParam 0x801b0bb8, CalibrateLength 0x801b0dbc, and the helpers they call: InitBasisMatricies
// 0x801afbec (as a constant table), bFMod 0x801679c0, bDistBetween(bVector3) 0x8016b84c,
// bScaleAdd(bVector4) 0x8016bce0, bMulMatrix(bVector4) 0x80168184 / eMulVector 0x8000d824.
//
// PORT: the GameCube's fused multiply-adds (fmadds, ps_madd) are written as a multiply then an
// add, in retail's order; distances keep retail's frsqrte + two Newton steps, starting from
// 1/sqrtf (Gekko's frsqrte is a ~12-bit estimate; after two steps both are at float precision).
// Left out (replays, debug, or no caller): DoSnapshot 0x801aff28, FindClosestControlPoint 0x801b073c,
// FindClosestLateralOffset 0x801b0a70, MemoryImageLoad 0x801b0fb8, HasKink 0x801b100c,
// LoaderQuickSpline 0x801b1128 (stand-alone spline chunks), the Caffeine debug plots, and the
// worst-case statistics GetParam keeps (nQuickSplineDistanceWorstCaseIterations 0x803c2040,
// fQuickSplineDistanceWorstCaseError 0x803c2044; debug only).
#include "quickspline.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

// OverhauserBasisMatricies (0x80350b90, three bMatrix4), as InitBasisMatricies 0x801afbec builds
// them from the constants at 0x80289730 (0, -1, 2, -5, 3, 1, 4, -3, 0.5, 9, -9) and transposes
// them: [deriv][power of t][control point]. Catmull-Rom; deriv 1 and 2 are its derivatives.
static const float s_overhauser[3][4][4] = {
	{
		{ 0.0f, 1.0f, 0.0f, 0.0f },
		{ -0.5f, 0.0f, 0.5f, 0.0f },
		{ 1.0f, -2.5f, 2.0f, -0.5f },
		{ -0.5f, 1.5f, -1.5f, 0.5f },
	},
	{
		{ -0.5f, 0.0f, 0.5f, 0.0f },
		{ 2.0f, -5.0f, 4.0f, -1.0f },
		{ -1.5f, 4.5f, -4.5f, 1.5f },
		{ 0.0f, 0.0f, 0.0f, 0.0f },
	},
	{
		{ 2.0f, -5.0f, 4.0f, -1.0f },
		{ -3.0f, 9.0f, -9.0f, 3.0f },
		{ 0.0f, 0.0f, 0.0f, 0.0f },
		{ 0.0f, 0.0f, 0.0f, 0.0f },
	},
};

// The distance idiom (bDistBetween 0x8016b84c and others): d2 > 5e-11 ? d2 x rsqrt(d2) : 0,
// rsqrt refined by two Newton steps (constants 0.5 and 1).
static float newton_sqrt(float d2) {
	if (!(d2 > 5e-11f))
		return 0.0f;
	float r = 1.0f / sqrtf(d2);
	r = (1.0f - d2 * (r * r)) * (r * 0.5f) + r;
	r = (1.0f - d2 * (r * r)) * (r * 0.5f) + r;
	return r * d2;
}

// bDistBetween(bVector3) 0x8016b84c, summed as retail: z^2 + (x^2 + y^2).
static float dist3(const float* a, const float* b) {
	const float dz = a[2] - b[2], dx = a[0] - b[0], dy = a[1] - b[1];
	return newton_sqrt(dz * dz + (dx * dx + dy * dy));
}

// bScaleAdd(bVector4) 0x8016bce0: out = a + b x s.
static void scale_add4(float out[4], const float a[4], const float b[4], float s) {
	for (int k = 0; k < 4; k++)
		out[k] = b[k] * s + a[k];
}

// bFMod 0x801679c0: x - floor(x / |m|) x |m|, the floor by truncation and a step down.
static float bfmod(float x, float m) {
	const float am = fabsf(m);
	const float q = x / am;
	float f = (float)(int)q;
	if (q < f)
		f -= 1.0f;
	return (q - f) * am;
}

bool qs_init(QuickSpline* s, int endType, int basis, int capacity) {
	memset(s, 0, sizeof(*s));
	s->unk19 = 1;
	s->capacity = (uint16_t)capacity;
	s->mem = (float(*)[4])malloc(((size_t)(uint16_t)capacity + 3) * sizeof(float[4]));
	if (!s->mem)
		return false;
	memset(s->mem, 0, ((size_t)(uint16_t)capacity + 3) * sizeof(float[4]));  // PORT: bVector4 ctors
	// Init 0x801afea0
	s->endType = endType;
	s->basisMats = NULL;
	s->basis = basis;
	if (basis == QSPLINE_OVERHAUSER)
		s->basisMats = s_overhauser;
	s->unk1a = 2;
	s->cp = s->mem + 1;
	if (s->endType == QSPLINE_CYCLIC)
		s->unk1a = 3;
	s->length = 0.0f;  // DAT_80289780
	qs_set_num_control_points(s, 0);
	return true;
}

void qs_free(QuickSpline* s) {
	free(s->mem);
	memset(s, 0, sizeof(*s));
}

void qs_set_num_control_points(QuickSpline* s, int n) {
	s->dirty = 1;
	s->n = (uint16_t)n;
	if (s->n == 0) {
		s->minParam = s->maxParam = 0.0f;
		return;
	}
	switch (s->endType) {
	case QSPLINE_CYCLIC:
		s->minParam = 0.0f;
		s->maxParam = (float)s->n;
		break;
	case QSPLINE_CLAMPED:
		s->minParam = 0.0f;
		s->maxParam = (float)((int)s->n - 1);
		break;
	case QSPLINE_EXTRAPOLATED:
		s->minParam = -1e7f;  // 0x802897a0
		s->maxParam = 1e7f;   // 0x802897a4
		break;
	default:
		break;
	}
}

// FixupEndpoints 0x801b00b4: fills cp[-1], cp[n] (and cp[n + 1] when cyclic); with a length,
// the w of those continues the arc length past the ends.
static void fixup_endpoints(QuickSpline* s) {
	const int n = s->n;
	if (n == 0)
		return;
	float(*cp)[4] = s->cp;
	const float len = s->length;
	if (s->endType == QSPLINE_CLAMPED) {
		memcpy(cp[-1], cp[0], sizeof(cp[0]));
		memcpy(cp[n], cp[n - 1], sizeof(cp[0]));
		if (len != 0.0f) {
			cp[-1][3] = -cp[1][3];
			cp[n][3] = (len + len) - cp[n - 1][3];
		}
	} else if (s->endType == QSPLINE_CYCLIC) {
		memcpy(cp[-1], cp[n - 1], sizeof(cp[0]));
		memcpy(cp[n], cp[0], sizeof(cp[0]));
		memcpy(cp[n + 1], cp[1], sizeof(cp[0]));
		if (len != 0.0f) {
			cp[-1][3] = cp[n - 1][3] - len;
			cp[n][3] = len + cp[0][3];
			cp[n + 1][3] = len + cp[1][3];
		}
	} else if (s->endType == QSPLINE_EXTRAPOLATED) {
		float d[4];
		for (int k = 0; k < 4; k++)
			d[k] = cp[1][k] - cp[0][k];
		scale_add4(cp[-1], cp[0], d, -1.0f);  // 0x802897ac
		for (int k = 0; k < 4; k++)
			d[k] = cp[n - 1][k] - cp[n - 2][k];
		scale_add4(cp[n], cp[n - 1], d, 1.0f);  // 0x802897b0
		if (len != 0.0f) {
			cp[-1][3] = -cp[1][3];
			cp[n][3] = (len + len) - cp[n - 1][3];
		}
	}
}

// eMulVector 0x8000d824: v.x m[0] + v.y m[1] + v.z m[2] + v.w m[3], in that order.
static void mul_rows(float out[4], const float m[4][4], const float v[4]) {
	float r[4];
	for (int k = 0; k < 4; k++)
		r[k] = ((v[0] * m[0][k] + v[1] * m[1][k]) + v[2] * m[2][k]) + v[3] * m[3][k];
	memcpy(out, r, sizeof(r));
}

// EvaluateSpline 0x801b0378: weights = basis[deriv] x (1, t, t^2, t^3), out = the four control
// points so weighted.
static void evaluate(const QuickSpline* s, float out[4], float t, int deriv, const float (*cps)[4]) {
	const float t2 = t * t;
	const float T[4] = { 1.0f, t, t2, t * t2 };  // 0x802897b4
	float w[4];
	mul_rows(w, s->basisMats[deriv], T);
	mul_rows(out, cps, w);
}

float qs_clamp_param(const QuickSpline* s, float t) {
	if (s->endType == QSPLINE_CYCLIC) {
		t = bfmod(t, s->maxParam);
	} else if (s->endType == QSPLINE_CLAMPED) {
		if (t - s->minParam < 0.0f)
			t = s->minParam;
		const float hi = s->maxParam - 1e-7f;  // 0x802897b8
		if (hi - t < 0.0f)
			t = hi;
	}
	return t;
}

// GenerateExtrapolatedControlPoints 0x801b0454: control points start .. start + 3, those before
// cp[-1] or after cp[n] extended along the end segments.
static void extrapolated_points(const QuickSpline* s, float out[4][4], int start) {
	const int n = s->n;
	const float(*cp)[4] = s->cp;
	for (int k = 0; k < 4; k++) {
		const int i = start + k;
		float d[4];
		if (i < -1) {
			for (int c = 0; c < 4; c++)
				d[c] = cp[0][c] - cp[1][c];
			scale_add4(out[k], cp[0], d, (float)(-i));
		} else if (n < i) {
			for (int c = 0; c < 4; c++)
				d[c] = cp[n - 1][c] - cp[n - 2][c];
			scale_add4(out[k], cp[n - 1], d, (float)(i + 1 - n));
		} else {
			memcpy(out[k], cp[i], sizeof(out[k]));
		}
	}
}

void qs_get_point(QuickSpline* s, float out[4], float t, int deriv) {
	if (s->dirty) {
		fixup_endpoints(s);
		s->dirty = 0;
	}
	if (s->n == 0) {
		out[0] = out[1] = out[2] = out[3] = 0.0f;
		return;
	}
	t = qs_clamp_param(s, t);
	float f = (float)(int)t;
	if (f > t)
		f -= 1.0f;
	const int i = (int)f;
	t -= f;
	if (s->endType == QSPLINE_EXTRAPOLATED && (i < 0 || i >= (int)s->n - 1)) {
		float cps[4][4];
		extrapolated_points(s, cps, i - 1);
		evaluate(s, out, t, deriv, (const float(*)[4])cps);
	} else {
		evaluate(s, out, t, deriv, (const float(*)[4])(s->cp + i - 1));
	}
}

float qs_find_closest_param(QuickSpline* s, const float p[3], float t, float tol, int unused) {
	(void)unused;  // retail only tests it on a dead path
	if (s->dirty) {
		fixup_endpoints(s);
		s->dirty = 0;
	}
	if (s->n == 0)
		return 0.0f;
	float maxStep = 1.0f, prevProj = 0.0f, prevStep = 0.0f;
	for (int iter = 0x3e6; iter != 0; iter--) {
		float q[4], d[4];
		qs_get_point(s, q, t, 0);
		qs_get_point(s, d, t, 1);
		const float len = newton_sqrt(d[2] * d[2] + (d[0] * d[0] + d[1] * d[1]));
		if (len == 0.0f)
			return t;
		const float proj = ((p[2] - q[2]) * d[2] + ((p[0] - q[0]) * d[0] + (p[1] - q[1]) * d[1])) / len;
		if (fabsf(proj) < tol)
			return t;
		float slope = len;
		if (prevStep != 0.0f) {
			slope = -(proj - prevProj) / prevStep;
			if (slope == 0.0f)
				return t;
		}
		float step = proj / slope;
		if (step - (-maxStep) < 0.0f)
			step = -maxStep;
		if (maxStep - step < 0.0f)
			step = maxStep;
		t = qs_clamp_param(s, t + step);
		if (step * prevStep < 0.0f)
			maxStep *= 0.5f;
		prevStep = step;
		prevProj = proj;
	}
	return t;
}

float qs_get_param(QuickSpline* s, float dist) {
	float lo = s->minParam, hi = s->maxParam;
	if (s->endType == QSPLINE_CYCLIC) {
		hi -= 0.001f;  // 0x802897f8
	} else if (s->endType == QSPLINE_EXTRAPOLATED) {
		lo = (float)(-(int)s->n);
		const float fn = (float)(int)s->n;
		hi = fn + fn;
	}
	if (!(lo < hi))
		return lo;
	float q[4];
	qs_get_point(s, q, lo, 0);
	float wlo = q[3];
	qs_get_point(s, q, hi, 0);
	float whi = q[3];
	if (whi == wlo || dist <= wlo)
		return lo;
	if (dist >= whi)
		return hi;
	float t = lo;
	for (int iter = 0; iter < 40; iter++) {
		const float f = (dist - wlo) / (whi - wlo);
		t = lo * (1.0f - f) + hi * f;
		qs_get_point(s, q, t, 0);
		const float w = q[3];
		if (fabsf(dist - w) <= 0.001f)
			break;
		if (dist < w) {
			hi = t;
			whi = w;
		}
		if (dist > w) {
			lo = t;
			wlo = w;
		}
	}
	return t;
}

void qs_calibrate_length(QuickSpline* s, int steps) {
	float acc = 0.0f;
	for (int i = 0; i < (int)s->n; i++) {
		s->cp[i][3] = acc;
		s->dirty = 1;
		const float t0 = (float)i;
		if (!(t0 < s->maxParam))
			continue;
		float a[4], b[4];
		qs_get_point(s, a, t0, 0);
		const float fs = (float)steps;
		for (int j = 1; j <= steps; j++) {
			qs_get_point(s, b, t0 + (float)j / fs, 0);
			acc += dist3(b, a);
			memcpy(a, b, sizeof(a));
		}
	}
	s->length = acc;
	fixup_endpoints(s);
	s->dirty = 0;
}
