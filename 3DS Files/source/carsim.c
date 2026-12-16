// NFSUG-3DS: the player car's physics, ported from NFS Underground's GameCube Speed.elf (the
// debug build: DWARF names and addresses). New for NFSUG-3DS (TASKS.md #61). The layout follows
// NFSU2-3DS carsim.c (helpers, rigid body, wheel, suspension, engine, drivetrain, mover, driver);
// every function was ported again from UG1's own code, and where the two games differ, UG1 wins.
// docs/retail_car_physics.md is the write-up, with every constant's address.
//
// Retail classes: RigidBody, Wheel, Suspension, TwoWheelAckermanSteering, Engine, DriveTrain,
// Aerodynamics, PhysicsSystem / PhysicsMover, CarState / Car, RealDriver, PlayerSteering,
// AverageWindow, Table / Graph.
//
// Conventions: tonnes, kN, kN m, metres, seconds, radians. bWare row matrices: R[0] forward,
// R[1] left, R[2] up, each a world vector; a car-frame vector l is sum(l[k] R[k]) in the world.
// Wheels FL, FR, RR, RL. Gears 0 reverse, 1 neutral, 2 first.
//
// "PORT:" marks a choice the port makes where retail's code does not carry over as is;
// "NFSUG-3DS:" marks a change; "not yet" marks retail behaviour this file does not have yet.
#include "carsim.h"

#include <limits.h>
#include <math.h>
#include <string.h>

// ---- constants ---------------------------------------------------------------------------------

#define PI_F      3.14159012f   // retail's pi (e.g. 0x80287458)
#define TWO_PI_F  6.28318024f   // 0x8028745c
#define U16_RAD   9.58738019e-05f  // 2 pi / 65536 (0x80287454)
#define RAD_DEG   57.2957764f   // 0x8028747c
#define RPM_RAD   0.104719758f  // rpm -> rad/s
#define RAD_RPM   9.54930401f   // 0x8026f928
#define MPS_MPH   2.23699999f   // 0x8026f26c and others
#define SUBSTEP   0.0044f       // PhysicsMover::Move's largest Euler step
#define GRAVITY   9.80000019f   // 0x802871b8

// ---- helpers -----------------------------------------------------------------------------------

// fctiwz: truncation, saturating, NaN -> INT_MIN (rideinfo.c's ppc_ftoi).
static int ppc_ftoi(float f) {
	if (f != f)
		return INT_MIN;
	if (f >= 2147483648.0f)
		return INT_MAX;
	if (f <= -2147483648.0f)
		return INT_MIN;
	return (int)f;
}

typedef struct {
	int n;
	float min, max;
	const float* data;
} Table;

// Table::GetValue 0x8018fc7c (TableBase::CalcIndexMultiplier 0x8025ee8c: (n - 1) / (max - min)).
static float table_get(const Table* t, float x) {
	const float mult = (float)(t->n - 1) / (t->max - t->min);
	const float f = mult * (x - t->min);
	const int i = ppc_ftoi(f);
	if (i < 0)
		return t->data[0];
	if (i < t->n - 1) {
		float fi = (float)i;
		if (f < fi)
			fi -= 1.0f;
		const float frac = f - fi;
		return (1.0f - frac) * t->data[i] + frac * t->data[i + 1];
	}
	return t->data[t->n - 1];
}

// Graph::GetValue 0x8018fd78: piecewise linear through (x, y) points, level beyond the ends.
static float graph_get(const float (*p)[2], int n, float x) {
	if (x <= p[0][0])
		return p[0][1];
	for (int i = 1; i < n; i++)
		if (x < p[i][0])
			return p[i - 1][1] + (x - p[i - 1][0]) / (p[i][0] - p[i - 1][0]) * (p[i][1] - p[i - 1][1]);
	return p[n - 1][1];
}

static float clampf(float v, float lo, float hi) {
	return v < lo ? lo : (v > hi ? hi : v);
}

static float dot3(const float a[3], const float b[3]) {
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static float len3(const float a[3]) {
	return sqrtf(dot3(a, a));
}

static void cross3(float o[3], const float a[3], const float b[3]) {
	const float x = a[1] * b[2] - a[2] * b[1];
	const float y = a[2] * b[0] - a[0] * b[2];
	const float z = a[0] * b[1] - a[1] * b[0];
	o[0] = x;
	o[1] = y;
	o[2] = z;
}

// Car frame -> world (bMulMatrixVector with the body rows).
static void to_world(const CarSim* c, float o[3], const float l[3]) {
	const float x = l[0], y = l[1], z = l[2];
	for (int k = 0; k < 3; k++)
		o[k] = x * c->R[0][k] + y * c->R[1][k] + z * c->R[2][k];
}

// World -> car frame (the transposed rows).
static void to_car(const CarSim* c, float o[3], const float v[3]) {
	const float x = dot3(c->R[0], v), y = dot3(c->R[1], v), z = dot3(c->R[2], v);
	o[0] = x;
	o[1] = y;
	o[2] = z;
}

static bool inv3(float o[3][3], const float m[3][3]) {
	const float a = m[1][1] * m[2][2] - m[1][2] * m[2][1];
	const float b = m[1][2] * m[2][0] - m[1][0] * m[2][2];
	const float d = m[1][0] * m[2][1] - m[1][1] * m[2][0];
	const float det = m[0][0] * a + m[0][1] * b + m[0][2] * d;
	if (det == 0.0f)
		return false;
	const float k = 1.0f / det;
	o[0][0] = a * k;
	o[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * k;
	o[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * k;
	o[1][0] = b * k;
	o[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * k;
	o[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * k;
	o[2][0] = d * k;
	o[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * k;
	o[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * k;
	return true;
}

// PORT: bATan__Fff 0x80167ddc is a table lookup (drivecam.c has the exact port); atan2f gives
// the same u16 to within a unit or two, which the physics does not notice.
static u16 b_atan(float x, float y) {
	return (u16)(s32)(atan2f(y, x) * (32768.0f / 3.14159265f));
}

// PORT: bRandom(range), a float in [0, range); the sequence is the port's own.
static float rnd(CarSim* c, float range) {
	c->rng = c->rng * 1664525u + 1013904223u;
	return (float)(c->rng >> 8) * (1.0f / 16777216.0f) * range;
}

static float cpif(const u8* cpi, int off) {
	float f;
	memcpy(&f, cpi + off, 4);
	return f;
}

static s32 cpii(const u8* cpi, int off) {
	s32 v;
	memcpy(&v, cpi + off, 4);
	return v;
}

// ---- retail tables -------------------------------------------------------------------------------

// TerrainTypeInfoTable 0x802c5964 (stride 0x94): +0x24 grip cap, +0x28 mu, +0x2c rolling.
static const float k_terrain[29][3] = {
	{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1},
	{0.97f, 0.957875f, 1}, {0.99f, 0.9813f, 1}, {1, 1, 1.01f}, {1, 1, 1.02f}, {1, 1, 1.02f},
	{0.96f, 0.9513f, 1.1f}, {0.96f, 0.948f, 1.5f}, {0.96f, 0.948f, 1.05f},
	{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1},
	{0.99f, 0.981f, 1}, {0.99f, 0.981f, 1}, {0.99f, 0.981f, 1}, {0.99f, 0.9813f, 1},
	{0.99f, 0.981f, 1}, {0.99f, 0.981f, 1}, {0.99f, 0.9813f, 1},
};

// AngularMomentumDamping 0x802c54f8 (n6 over |w| 0..10) and MotionDampingTable 0x802c5510 (n8 0..1).
static const float k_angMomData[6] = {0.05f, 0.05f, 0.25f, 0.7f, 2.0f, 5.0f};
static const Table k_angMom = {6, 0.0f, 10.0f, k_angMomData};
static const float k_motionData[8] = {1.5f, 1.0f, 0.6f, 0.22f, 0.06f, 0.03f, 0.015f, 0.0f};
static const Table k_motion = {8, 0.0f, 1.0f, k_motionData};

// LoadSensitivityTable 0x802c556c: seven n6 tables over load 0..10.
static const float k_lstData[7][6] = {
	{0, 0, 0, 0, 0, 0},
	{0, 1.2f, 2.3f, 3.0f, 3.0f, 2.8f},
	{0, 1.7f, 3.2f, 4.3f, 5.1f, 5.2f},
	{0, 1.8f, 3.5f, 4.9f, 5.8f, 6.1f},
	{0, 1.83f, 3.6f, 5.0f, 5.96f, 6.4f},
	{0, 1.86f, 3.7f, 5.1f, 6.13f, 6.7f},
	{0, 1.9f, 3.8f, 5.2f, 6.3f, 7.1f},
};

// RevCut 0x802b6f24: the rev limiter's cut time per gear.
static const float k_revCut[8] = {0.05f, 0.04f, 0.055f, 0.06f, 0.07f, 0.075f, 0.075f, 0.075f};

// ClutchSpeed (DriveTrain::GetDerivative 0x80077a54): the clutch's rate per state.
static const float k_clutchSpeed[4] = {-3.0f, 0.0f, 1.5f, 0.0f};

// ClutchPlay graph 0x802b6f54.
static const float k_clutchPlay[5][2] = {
	{-10.0f, 1.0f}, {-7.5f, 0.96f}, {-3.5f, 0.925f}, {-0.3f, 0.875f}, {-0.05f, 0.0f}};

// MiscCarTunings 0x802c4f74 (stride 0x6c), by the torque split: +0x5c, +0x60, +0x64, +0x68.
static const float k_misc[3][4] = {
	{1.0f, 0.0f, -0.7f, -0.9f}, {1.2f, 0.0f, -0.7f, -0.9f}, {1.1f, 0.0f, -0.7f, -0.9f}};

// The JumpStabilizer graph (0x80082aa0): (0, 0) (0.4, 0) (2, 20) over |w|.
static const float k_jump[3][2] = {{0.0f, 0.0f}, {0.4f, 0.0f}, {2.0f, 20.0f}};

// PlayerSteering's tables (static init 0x80069268).
static const float k_stRangeData[10] = {45, 23, 11, 5.5f, 4, 3.1f, 2.9f, 2.9f, 2.9f, 2.9f};
static const Table k_stRange = {10, 0.0f, 160.0f, k_stRangeData};          // 0x802b6b84
static const float k_stSpeedData[10] = {1, 0.92f, 0.78f, 0.64f, 0.54f, 0.48f, 0.42f, 0.38f, 0.34f, 0.32f};
static const Table k_stSpeed = {10, 0.0f, 160.0f, k_stSpeedData};          // 0x802b6b5c
static const float k_stRangeCoeffData[6] = {1, 1.1f, 1.2f, 1.25f, 1.35f, 1.45f};
static const Table k_stRangeCoeff = {6, 0.0f, 1.0f, k_stRangeCoeffData};   // 0x802b6c2c
static const float k_stInSpeedData[6] = {1, 1.1f, 2.2f, 3.1f, 3.7f, 4.5f};
static const Table k_stInSpeed = {6, 0.0f, 10.0f, k_stInSpeedData};        // 0x802b6bfc
static const float k_stInCoeffData[6] = {1, 1.1f, 1.25f, 1.4f, 1.5f, 1.65f};
static const Table k_stInCoeff = {6, 0.0f, 1.0f, k_stInCoeffData};         // 0x802b6c14
static const float k_yawCoeffData[5] = {0.65f, 0.7f, 0.74f, 0.77f, 0.9f};
static const Table k_yawCoeff = {5, 0.0f, 1.0f, k_yawCoeffData};           // 0x802b6bd4
static const float k_driftYawCoeffData[5] = {0.525f, 0.55f, 0.575f, 0.6f, 1.0f};
static const Table k_driftYawCoeff = {5, 0.0f, 1.0f, k_driftYawCoeffData}; // DriftYawCoeffCurve 0x802b6be8
// DriftStabilizer's data (static init 0x80084c98): DriftStabilizerTable 0x803c2de8 over |yaw| (rad),
// DriftRearFrictionTable 0x80307ea8 (DriftRearFrictionData 0x802b6ff4, 0..1), and TheMiscCarTunings
// 0x802c4f74 by the torque split: +0x00..+0x08 the yaw damping by the race's difficulty, +0x0c the
// rear-friction blend of |yaw rate| against |yaw|.
static const float k_driftStab[5][2] = {{0.0f, 0.0f}, {0.785398f, 0.7f}, {1.308997f, 0.9f}, {1.553343f, 1.0f},
                                         {1.570796f, 0.0f}};
static const float k_driftRearData[10] = {1.1f, 0.93f, 0.86f, 0.82f, 0.8f, 0.792f, 0.78f, 0.77f, 0.765f, 0.76f};
static const Table k_driftRear = {10, 0.0f, 1.0f, k_driftRearData};
static const float k_driftMisc[3][4] = {{-14.0f, -11.0f, -7.0f, 0.55f}, {-9.0f, -7.5f, -5.0f, 0.55f},
                                        {-10.0f, -9.0f, -8.0f, 0.55f}};

static float torque_table(const CarSim* c, float rpm) {
	const Table t = {9, c->info.idle, c->info.max, c->info.torque};
	return table_get(&t, rpm);
}

static float braking_table(const CarSim* c, float rpm) {
	const Table t = {3, c->info.idle, c->info.max, c->info.braking};
	return table_get(&t, rpm);
}

// ---- RigidBody ---------------------------------------------------------------------------------

// RigidBody::ApplyForce 0x801910c0: |F| clipped at 1200, the torque r x F at 100.
static void rb_apply_force(CarSim* c, const float f[3], const float r[3]) {
	float F[3] = {f[0], f[1], f[2]};
	const float fl = len3(F);
	if (fl > 1200.0f)
		for (int k = 0; k < 3; k++)
			F[k] *= 1200.0f / fl;
	float t[3];
	cross3(t, r, F);
	const float tl = len3(t);
	if (tl > 100.0f)
		for (int k = 0; k < 3; k++)
			t[k] *= 100.0f / tl;
	for (int k = 0; k < 3; k++) {
		c->F[k] += F[k];
		c->T[k] += t[k];
	}
}

// RigidBody::ApplyForceInFrame 0x801912c4: force and arm in the car frame.
static void rb_apply_force_in_frame(CarSim* c, const float fl[3], const float rl[3]) {
	float f[3], r[3];
	to_world(c, f, fl);
	to_world(c, r, rl);
	rb_apply_force(c, f, r);
}

// RigidBody::ApplyMoment 0x80191328 (no clip).
static void rb_apply_moment(CarSim* c, const float m[3]) {
	for (int k = 0; k < 3; k++)
		c->T[k] += m[k];
}

// RigidBody::ApplyImpulse 0x80191360: |J| clipped at 1000, r x J at 10.
static void rb_apply_impulse(CarSim* c, const float j[3], const float r[3]) {
	float J[3] = {j[0], j[1], j[2]};
	const float jl = len3(J);
	if (jl > 1000.0f)
		for (int k = 0; k < 3; k++)
			J[k] *= 1000.0f / jl;
	float t[3];
	cross3(t, r, J);
	const float tl = len3(t);
	if (tl > 10.0f)
		for (int k = 0; k < 3; k++)
			t[k] *= 10.0f / tl;
	for (int k = 0; k < 3; k++) {
		c->P[k] += J[k];
		c->L[k] += t[k];
	}
}

// RigidBody::ComputeAuxiliaries 0x80192138.
static void rb_aux(CarSim* c) {
	const float m = c->info.mass, im = 1.0f / m;
	for (int k = 0; k < 3; k++)
		c->v[k] = c->P[k] * im;
	const float vl = len3(c->v);
	if (vl > 200.0f && m > 1.79999995f) {  // VelocityClamp 200 (0x803c1e00)
		for (int k = 0; k < 3; k++) {
			c->P[k] *= 200.0f / vl;
			c->v[k] = c->P[k] * im;
		}
	}
	for (int k = 0; k < 3; k++)
		c->accelG[k] = c->F[k] * (im / GRAVITY);
	// w = R^T I^-1 R L (bMulMatrix(a, b) is b . a): the body-frame momentum through the inverse
	// inertia, back to the world. zDamp picks the tensor with the scaled Izz.
	const float (*ii)[3] = c->zDamp ? c->invIz : c->invI;
	float lb[3], wb[3];
	to_car(c, lb, c->L);
	for (int j = 0; j < 3; j++)
		wb[j] = lb[0] * ii[0][j] + lb[1] * ii[1][j] + lb[2] * ii[2][j];
	to_world(c, c->w, wb);
	const float wl = len3(c->w);
	if (wl > 250.0f)
		for (int k = 0; k < 3; k++)
			c->w[k] *= 250.0f / wl;
	if (c->damp < 0.0f)
		c->damp = 0.0f;
	memset(c->F, 0, sizeof c->F);
	memset(c->T, 0, sizeof c->T);
	if (c->gravity) {
		const float g[3] = {0.0f, 0.0f, -GRAVITY * m}, o[3] = {0, 0, 0};
		rb_apply_force(c, g, o);
	}
}

typedef struct {
	float dpos[3], dR[3][3], dP[3], dL[3], ddamp;
} RbDeriv;

// RigidBody::GetDerivative 0x80191c14.
static void rb_deriv(CarSim* c, RbDeriv* d) {
	// The speed limiter (CPI +0x290): above the governor, a small backwards force replaces the
	// forward part of the push. SpeedLimiter*: DownHillClip / UpHillClip 0.3, DownHillFactor 1.1,
	// UpHillFactor 0.9, NegativeForce 5, MinNegForce -0.5; SpeedHPMultiplier 1.03.
	if (c->governor != 0.0f) {
		float lim = c->governor * c->rbBoost + 1.89999998f;
		if (c->info.hp)
			lim *= 1.02999997f;
		const float fz = c->R[0][2];
		float f, factor;
		if (fz <= 0.0f) {
			f = -fz < 0.3f ? -fz : 0.3f;
			factor = ((1.1f - 1.0f) * f) / 0.3f + 1.0f;
		} else {
			f = fz < 0.3f ? fz : 0.3f;
			factor = 1.0f - ((1.0f - 0.9f) * f) / 0.3f;
		}
		const float vxy = sqrtf(c->v[0] * c->v[0] + c->v[1] * c->v[1]);
		if (lim * factor < (vxy * 3.5999999f) / 1.61000001f && dot3(c->R[0], c->F) > 0.0f) {
			float l[3];
			to_car(c, l, c->F);
			l[0] = -f * 5.0f;
			if (-0.5f < l[0])
				l[0] = -0.5f;
			to_world(c, c->F, l);
		}
	}
	memcpy(d->dpos, c->v, sizeof d->dpos);
	for (int i = 0; i < 3; i++)  // VectorStarMatrix 0x80191ad0: each row's w x row
		cross3(d->dR[i], c->w, c->R[i]);
	memcpy(d->dP, c->F, sizeof d->dP);
	memcpy(d->dL, c->T, sizeof d->dL);
	const float wl = len3(c->w);
	if (c->angDamp) {
		const float a = table_get(&k_angMom, wl);
		for (int k = 0; k < 3; k++)
			d->dL[k] -= a * c->L[k];
	}
	// MotionDampingSpeed 4, AngularMotionDampingSpeed 2; MotionDampingFactorSpeed 0.1,
	// MotionDampingFactorUnSpeed 10.
	float s = len3(c->v) / 4.0f;
	if (s < wl / 2.0f)
		s = wl / 2.0f;
	d->ddamp = table_get(&k_motion, s) <= c->damp ? -10.0f : 0.1f;
	if (c->linDamp) {  // AngularMotionDampingMultiplier 2, MotionDampingMultiplier 8
		for (int k = 0; k < 3; k++) {
			d->dL[k] += c->L[k] * (-2.0f * c->damp);
			d->dP[k] += c->P[k] * (-8.0f * c->damp);
		}
	}
	const float yc = c->yawClamp;
	if (yc != 0.0f) {
		if (c->T[2] > yc)
			d->dL[2] = yc;
		else if (c->T[2] < -yc)
			d->dL[2] = -yc;
	}
}

// eOrthonormalizeMatrix 0x8000e3a8: x = |row0|, z = |x cross row1|, y = z cross x.
static void orthonormalize(float R[3][3]) {
	float x[3], z[3], y[3];
	float l = len3(R[0]);
	for (int k = 0; k < 3; k++)
		x[k] = R[0][k] / l;
	cross3(z, x, R[1]);
	l = len3(z);
	for (int k = 0; k < 3; k++)
		z[k] /= l;
	cross3(y, z, x);
	memcpy(R[0], x, sizeof x);
	memcpy(R[1], y, sizeof y);
	memcpy(R[2], z, sizeof z);
}

// ---- Wheel -------------------------------------------------------------------------------------

// Wheel::ComputeAuxiliaries 0x80193cdc.
static void wheel_aux(CarSimWheel* w) {
	w->Flong = w->Flat = w->T = w->s = 0.0f;
	if (w->angle > 628.318f) {
		w->angle -= 628.318f;
		if (w->angle > 6283.18f)
			w->angle = 0.0f;
	} else if (w->angle < -628.318f) {
		w->angle += 628.318f;
		if (w->angle < -6283.18f)
			w->angle = 0.0f;
	}
	if ((w->dir == 0 && w->w < 0.0f) || (w->dir == 2 && w->w > 0.0f))
		w->w = 0.0f;  // a wheel does not reverse inside one step
	w->dir = w->w > 1e-05f ? 0 : (w->w < -1e-05f ? 2 : 1);
}

// Wheel::ExchangeZForces 0x80193e4c: the suspension's push becomes the tyre's load, less on a
// tilted contact.
static void wheel_exchange_z(CarSimWheel* w, float F, bool contact) {
	w->onGround = contact;
	if (contact)
		for (int k = 0; k < 3; k++)
			w->gpt[k] = w->wpos[k] - w->radius * w->n[k];
	if (F > 0.0f) {
		float a[3], b[3];
		cross3(a, w->wrow[1], w->n);
		cross3(b, a, w->wrow[1]);
		float f = 4.0f * dot3(b, w->n) - 3.0f;
		if (f < 0.3f)
			f = 0.3f;
		w->Fz = F * f;
	} else {
		w->Fz = 0.0f;
	}
}

// Wheel::GetDerivative 0x801940b8. g (the smoothed ground torque) is written here, as retail.
static float wheel_deriv(CarSim* c, CarSimWheel* w) {
	w->g = 0.5f * ((w->T - w->Flong * w->radius) + w->g);
	const int t = (unsigned)w->terrain < 29u ? w->terrain : 0;
	float dw = (w->g - w->w * k_terrain[t][2] * 0.002f - w->w * 0.1f * w->damage) / w->I;
	if (w->locked)
		return 0.0f;
	if (!w->sliding && c->ugly > 0.001f)
		dw -= w->s / (w->radius * c->ugly);
	return dw;
}

// Wheel::CheckForBrakeLock 0x801941a4.
static void wheel_brake_lock(const CarSim* c, CarSimWheel* w, float Fp) {
	const float Tb = (4.0f * w->brake * c->info.ctl[1] + 10.0f * w->ebrake * c->info.ctl[2]) * 1.2f;
	if (Fp * w->radius + fabsf(w->w) * 0.1f < Tb) {
		w->locked = Tb > 1.0f;
		w->w = 0.0f;
	} else {
		w->locked = 0;
	}
}

// Wheel::GetPilotFactor 0x80194234 (driving style 1 only).
static float wheel_pilot(const CarSim* c, const CarSimWheel* w) {
	if (!w->locked && w->w >= 0.0f && w->number > 1)
		return 0.85f + 0.15f * clampf((c->fwd - 13.4108f) / 8.94055f, 0.0f, 1.0f);
	return 1.0f;
}

// Wheel::GetLateralForce 0x80194764 (UseNewTireForces 1): the load-sensitivity tables, blended
// by the slip angle. LoadFactor 0.8, NewCorneringScale 2.5.
static float wheel_lateral(const CarSimWheel* w, float Fz, float a) {
	const float f = a * RAD_DEG * (12.0f / w->tire[0]) * 0.5f;
	const int u = (int)f;
	const float L = (Fz * 0.8f) / w->tire[1];
	if (u < 6) {
		const Table t0 = {6, 0.0f, 10.0f, k_lstData[u]}, t1 = {6, 0.0f, 10.0f, k_lstData[u + 1]};
		const float v0 = table_get(&t0, L), v1 = table_get(&t1, L);
		return ((f - (float)u) * (v1 - v0) + v0) * (w->tire[2] * 2.5f);
	}
	const Table t6 = {6, 0.0f, 10.0f, k_lstData[6]};
	return table_get(&t6, L) * (w->tire[2] * 2.5f);
}

// The slip angle: bATan of the contact velocity in the wheel's frame, folded to +-pi/2.
static float wheel_slip_angle(float vx, float vy) {
	float a = (float)b_atan(vx, vy) * U16_RAD;
	if (a > PI_F)
		a -= TWO_PI_F;
	if (vx < 0.0f) {
		a += PI_F;
		if (a > PI_F)
			a -= TWO_PI_F;
	}
	return a;
}

// Wheel::GuessGroundForce 0x801942cc (flag 0). BrakingTorque 4, EBrakingTorque 10,
// MaxStaticSlip 0.5, ZForceScale 1.
static void wheel_guess(CarSim* c, CarSimWheel* w) {
	float Tb = 4.0f * w->brake * c->info.ctl[1];
	const float Te = 10.0f * w->ebrake * c->info.ctl[2];
	if (w->w > 0.0f)
		Tb = -Tb;
	if (!w->locked)
		w->T += Tb;
	const float Tee = w->w > 0.0f ? -Te : Te;
	if (!w->locked)
		w->T += Tee;
	const float vx = dot3(w->wrow[0], w->cvel), vy = dot3(w->wrow[1], w->cvel);
	const float a = wheel_slip_angle(vx, vy);
	const float s = w->w * w->radius - vx;
	w->s = w->slip2 = s;
	if (s < -0.5f && w->T < 0.0f && Te == 0.0f)
		w->T *= 0.15f;
	const float slip = sqrtf(s * s + vy * vy);
	bool sliding = false;
	float k = 0.0f, mu = 0.0f;
	if (slip != 0.0f && (vy != 0.0f || vx != 0.0f)) {
		const int t = (unsigned)w->terrain < 29u ? w->terrain : 0;
		mu = w->tire[4] * k_terrain[t][1] * w->grip0 * w->grip1 * w->grip2;
		if (c->style == 1)
			mu *= wheel_pilot(c, w);
		k = (w->Fz * mu) / slip;
		const float vl = sqrtf(vx * vx + vy * vy);
		wheel_brake_lock(c, w, fabsf(vx) * ((w->Fz * mu) / vl));
		sliding = fabsf(s) > 0.5f || w->tire[0] < fabsf(a) || w->locked;
	}
	w->sliding = sliding;
	if (sliding) {
		w->Flong = k * s;
		w->Flat = -k * vy;
		if (c->fwd * MPS_MPH < 1.0f && mu > 0.1f) {
			w->Flat = (-k * vy) / mu;
			w->Flong = (k * s) / mu;
		}
		w->sndSlip[0] = s;
		w->sndSlip[1] = vy;
	} else {
		w->Flong = w->T / w->radius;
		const float sx = vx > 0.0f ? 1.0f : -1.0f;
		w->Flat = (a > 0.0f ? -sx : sx) * wheel_lateral(w, w->Fz, fabsf(a));
		w->sndSlip[0] = w->sndSlip[1] = 0.0f;
	}
}

// Wheel::ModifyGroundForce 0x801948d0: the longitudinal force that keeps the rolling wheel with
// the car's acceleration at its contact. Retail reads the steering matrix's first column
// (+0xb0, +0xc0), as here.
static void wheel_modify(CarSimWheel* w, float ax, float ay) {
	const float r = w->radius;
	w->Flong += ((((w->T - w->Flong * r) / w->I) * r - (w->rowC[0][0] * ax + w->rowC[1][0] * ay)) * w->I) / r;
}

// Wheel::FinalizeGroundForce 0x80194920. TireForceEllipseRatio 1.5.
static void wheel_finalize(CarSim* c, CarSimWheel* w) {
	bool ell = false;
	if (w->T > 0.0f && !w->locked) {
		ell = true;
		w->Flong *= 1.5f;
	}
	const float f = sqrtf(w->Flong * w->Flong + w->Flat * w->Flat);
	const int t = (unsigned)w->terrain < 29u ? w->terrain : 0;
	float cap = w->Fz * w->tire[3] * k_terrain[t][0] * w->grip0 * w->grip1 * w->grip2;
	if (c->style == 1)
		cap *= wheel_pilot(c, w);
	if (f <= cap || f <= 0.001f) {
		if (ell)
			w->Flong /= 1.5f;
	} else {
		w->Flong *= cap / f;
		w->Flat *= cap / f;
	}
	if (cap <= 0.001f)
		w->gripUse = 1.0f;
	else
		w->gripUse = f / cap < 1.0f ? f / cap : 1.0f;
	if (w->sliding || w->locked)
		w->gripUse = 1.0f;
	if (!w->onGround)
		w->gripUse = 0.0f;
	const float vx = dot3(w->wrow[0], w->cvel), vy = dot3(w->wrow[1], w->cvel);
	if (fabsf(vx) > 1.0f)
		w->Flong -= sinf(wheel_slip_angle(vx, vy)) * w->Flat * 0.5f;
	for (int k = 0; k < 3; k++)
		w->F[k] = w->Flong * w->wrow[0][k] + w->Flat * w->wrow[1][k] + w->Fz * w->wrow[2][k];
}

// Wheel::GetHorizontalGroundForceInCarFrame 0x80194ec8.
static void wheel_car_force(const CarSimWheel* w, float* fx, float* fy) {
	*fx = w->rowC[0][0] * w->Flong + w->rowC[1][0] * w->Flat;
	*fy = w->rowC[0][1] * w->Flong + w->rowC[1][1] * w->Flat;
}

// ---- Suspension --------------------------------------------------------------------------------

// GetRoadNoise__FP8bVector211TerrainType 0x8003dc44: TerrainTypeInfoTable (0x802c5964, 0x94
// each) +0x18 frequency and +0x1c amplitude, the bilinear blend of GetRoadNoiseGridValue
// 0x8003dc14 (RoadNoiseTable[(i j 11 + (i + 1)(j + 1) 13) & 15]) around p x frequency. Only
// terrains 8..21 (dirt, gravel, grass and the like) have an amplitude. (drivecam.c has the DIRT
// one for the camera's shake.)
static float road_noise(const float p[2], int terrain) {
	static const float k_amp[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 0.05f, 0.02f, 0.02f, 0.048f, 0.048f, 0.01f,
		0.03f, 0.05f, 0.03f, 0.01f, 0.01f, 0.01f, 0.01f, 0.01f, 0, 0, 0, 0, 0, 0, 0 };
	if ((unsigned)terrain >= 29u || k_amp[terrain] == 0.0f)
		return 0.0f;
	static const float k_grid[16] = { -0.5f, -0.2f, 0.5f, 0.2f, -0.4f, -0.1f, 0.2f, 0.5f,
		-0.2f, -0.5f, 0.4f, -0.3f, 0.3f, 0.0f, -0.2f, 0.1f };
	const float freq = terrain == 11 || terrain == 12 ? 3.0f : terrain == 16 ? 1.1f : 1.0f;
	float x = p[0] * freq, y = p[1] * freq;
	float fx = (float)(int)x;
	if (x < fx)
		fx -= 1.0f;
	float fy = (float)(int)y;
	if (y < fy)
		fy -= 1.0f;
	const int i = (int)fx, j = (int)fy;
	x -= fx;
	y -= fy;
#define RN_GRID(a, b) k_grid[((uint32_t)(a) * (uint32_t)(b) * 11u + (uint32_t)((a) + 1) * (uint32_t)((b) + 1) * 13u) & 15]
	const float g00 = RN_GRID(i, j), g10 = RN_GRID(i + 1, j), g01 = RN_GRID(i, j + 1), g11 = RN_GRID(i + 1, j + 1);
#undef RN_GRID
	const float ox = 1.0f - x, oy = 1.0f - y;
	return (x * y * g11 + (ox * y * g01 + (x * oy * g10 + ox * oy * g00))) * k_amp[terrain];
}

// Wheel::CheckTerrain 0x80193f70: the distance along the body's up from the mount to the
// surface, the ground raised by GetRoadNoise at the mount's x, y for the ground's terrain
// (0x80194004; kept in Wheel +0x15c).
static float check_terrain(CarSim* c, CarSimWheel* w, const float P[3]) {
	CarSimGround g;
	memset(&g, 0, sizeof g);
	g.hit = true;
	bool hit = c->probe && c->probe(c->probeUser, P, &g) && g.hit;
	if (!hit)
		return -10000.0f;  // PORT: the normal and terrain keep their last values
	memcpy(w->n, g.n, sizeof w->n);
	w->terrain = (unsigned)g.terrain < 29u ? g.terrain : 1;
	w->noise = road_noise(P, w->terrain);
	const float G[3] = {P[0], P[1], g.z + w->noise};
	const float d = dot3(w->n, c->R[2]);
	if (d < 0.001f) {
		w->terrain = 0;
		return -100.0f;
	}
	const float D[3] = {G[0] - P[0], G[1] - P[1], G[2] - P[2]};
	return dot3(w->n, D) / d;
}

// Suspension::ComputeAuxiliaries 0x8019589c: the wheel's travel, its frame and contact
// velocity, and the spring / damper / anti-roll push.
static void susp_aux(CarSim* c, int i) {
	CarSimSusp* s = &c->susp[i];
	CarSimWheel* w = &c->wheel[i];
	float P[3];
	to_world(c, P, s->attach);
	for (int k = 0; k < 3; k++)
		P[k] += c->pos[k];
	float x = check_terrain(c, w, P) + w->radius;
	s->pen = 0.0f;
	if (x > s->info[5]) {
		s->pen = x - s->info[5] < 0.15f ? x - s->info[5] : 0.15f;
		x = s->info[5];
		s->contact = true;
	} else {
		s->contact = x >= s->info[6];
		if (x < s->info[6])
			x = s->info[6];
	}
	if (c->ugly > 0.0001f)
		s->xdot = (x - s->x) / c->ugly;
	s->x = x;
	s->lpos[0] = s->attach[0];
	s->lpos[1] = s->attach[1];
	s->lpos[2] = s->attach[2] + x;
	// The steering matrix: TwoWheelAckermanSteering's angle for the fronts, identity behind.
	const float a = i < 2 ? s->steer : 0.0f;
	const float ca = cosf(a), sa = sinf(a);
	const float rc[3][3] = {{ca, sa, 0}, {-sa, ca, 0}, {0, 0, 1}};
	memcpy(w->rowC, rc, sizeof rc);
	float rl[3];
	to_world(c, rl, s->lpos);
	cross3(w->cvel, c->w, rl);
	for (int k = 0; k < 3; k++) {
		w->cvel[k] += c->v[k];
		w->wpos[k] = c->pos[k] + rl[k];
	}
	for (int r = 0; r < 3; r++)
		to_world(c, w->wrow[r], rc[r]);
	if (s->contact) {
		const float damp = s->xdot * (s->xdot > 0.0f ? s->info[2] : s->info[3]);
		const float spring = x * s->info[1] * ((x > 0.0f ? x : 0.0f) * s->info[0] + 1.0f);
		const float sway = s->info[4] * (x - c->susp[s->partner].x);  // the partner's current x
		const float F = damp + spring + s->preload + sway;
		s->F = F > 0.0f ? F : 0.0f;
	} else {
		s->F = 0.0f;
	}
}

// Suspension::ApplyGroundPenaltyImpulse 0x80195f5c: a bottomed-out wheel stops the body's
// approach along the ground normal (a fifth of it per call). Returns the impulse's size (0 when
// the wheel is moving off the ground), which BottomOut adds up per wheel.
static float susp_ground_penalty(CarSim* c, int i) {
	const CarSimSusp* s = &c->susp[i];
	const CarSimWheel* w = &c->wheel[i];
	float rl[3], vr[3];
	to_world(c, rl, s->lpos);
	cross3(vr, c->w, rl);
	for (int k = 0; k < 3; k++)
		vr[k] += c->v[k];
	const float vn = dot3(w->n, vr);
	if (!(-vn >= 0.0f))
		return 0.0f;
	const float m = -vn * 0.2f * c->info.mass;
	float j[3];
	for (int k = 0; k < 3; k++)
		j[k] = w->n[k] * m;
	rb_apply_impulse(c, j, rl);
	return m;
}

// TwoWheelAckermanSteering::SetSteering 0x80195590.
static void ackerman(CarSim* c, u16 steer) {
	float th = (float)steer * U16_RAD;
	if (th > PI_F)
		th -= TWO_PI_F;
	const float L = c->wheel[0].pos[0] - c->wheel[3].pos[0];
	const float T = c->wheel[0].pos[1] - c->wheel[1].pos[1];
	const float a = fabsf(th);
	const float a2 = (L * a) / (T * a + L);
	if (th >= 0.0f) {
		c->susp[0].steer = a;
		c->susp[1].steer = a2;
	} else {
		c->susp[0].steer = -a2;
		c->susp[1].steer = -a;
	}
}

// ---- Engine ------------------------------------------------------------------------------------

// Engine::GetEffectiveThrottle 0x80076510.
static float engine_eff(const CarSim* c) {
	return c->cut != 0.0f ? 0.0f : c->thr * c->mult;
}

// NOSCurve 0x802b6e64: Engine +0x60's nine points, idle to redline (Engine::__ct 0x80075b0c).
static const float k_nosCurve[9] = {0.3f, 0.4f, 0.45f, 0.5f, 0.55f, 0.6f, 0.7f, 1.0f, 0.7f};

// Engine::GetTotalEngineTorque 0x80076598 (GetTorque 0x80076534: the curve x boost, x 1.05 with
// the HP flag; the turbo's curve is already in the torque table, ri_build_cpi). With the nitro
// flag (+0x84) the car's CarPhysicsInfo +0x2ac x NOSCurve(rpm) is added to the throttled torque;
// in a drag race (TheRaceParameters +0x60 or bIsDragRace 0x803c0c6c) that is x1.5 (DAT_8026f874)
// for the first OneTimeNitroBoostTime (0.5 s, 0x803c0f68) of a burn. Engine heat (+0x8c) over
// HeatPenaltyThreshold (0.7, 0x803c0f58) cuts it: x (1 - (heat - 0.7) / (1 - 0.7)) / 1.1
// (DAT_8026f878 / 87c), nothing left at 1.
static float engine_total(const CarSim* c) {
	const float rpm = c->engW * RAD_RPM;
	const float eff = engine_eff(c);
	float tq = torque_table(c, rpm) * c->engBoost;
	if (c->info.hp)
		tq *= 1.05f;
	float drive = tq * eff;
	if (c->engNitro) {
		const Table nos = {9, c->info.idle, c->info.red, k_nosCurve};
		drive = c->nosTorque * table_get(&nos, rpm) + drive;
		if (c->drag && (float)c->nowTicks * 0.00025f <= c->engNitroStart + 0.5f)
			drive *= 1.5f;
	}
	if (0.7f < c->heat)
		drive *= (1.0f - (c->heat - 0.7f) / (1.0f - 0.7f)) / 1.1f;
	const float brk = braking_table(c, rpm) * (c->cut != 0.0f && c->gear != 1 ? 4.0f : 1.0f);
	float total = drive - brk * (1.0f - eff);
	if (total < 0.0f) {
		if (c->gear == 1)
			total *= 0.85f;
		else if (c->style == 1)
			total /= 2.5f;
	}
	return total;
}

// Engine::GetAngularAcceleration 0x8007678c (and GetDerivative 0x800764dc).
static float engine_acc(const CarSim* c) {
	return (engine_total(c) + c->ext) / c->info.moi;
}

// Engine::ComputeTurboPressure 0x800761cc, at most 60 times a second (DAT_8026f824) by the
// WorldTimer (r13 -0x5508; the sim's clock here). The peak is the TurboTorqueCurve's over 0.19;
// off the throttle (GetEffectiveThrottle under 0.3) the boost is a vacuum, a quarter of the peak
// below 0 at the rpm's share of idle..max (x2, at most 1); on it, it builds by that share x 2 x
// the throttle a second up to the peak; let off while building, with no rev cut, it bounces
// (a sine over its clock) down to the vacuum, settling when a swing turns within 0.15 or after
// 0.5 s.
static void engine_turbo(CarSim* c) {
	if (!(c->turboMax > 0.0f))
		return;
	const float now = c->clock;
	const float el = now - c->turboLast;
	if (!(el > 0.0166667f))
		return;
	const float peak = c->turboMax / 0.19f;
	c->turboLast = now;
	const float rpm = c->engW * 9.5493f;
	const float low = -(peak * 0.25f);
	const float share = (rpm - c->info.idle) / (c->info.max - c->info.idle);
	if (c->turboState == 1) {
		float eff = engine_eff(c);
		if (eff < 0.3f) {
			if (c->cut == 0.0f) {
				c->turboState = 2;
				c->turboB0 = c->turboBoost;
				c->turboB4 = el;
			}
		} else {
			if (1.0f - eff < 0.0f)
				eff = 1.0f;
			float b = (share + share) * eff * el + c->turboBoost;
			if (peak - b < 0.0f)
				b = peak;
			c->turboBoost = b;
		}
	} else if (c->turboState == 0) {
		if (engine_eff(c) < 0.3f) {
			float f = share + share;
			if (1.0f - f < 0.0f)
				f = 1.0f;
			c->turboBoost = low * f;
		} else {
			c->turboState = 1;
		}
	} else if (c->turboState == 2) {
		float t = c->turboB4 + 1.1f;
		t = t * t;
		const float s = sinf(t * t * 6.5f + 90.0f * 0.0174533f);  // bSin__Ff
		const float b0 = c->turboB0, last = c->turboB8;
		float v = (b0 / peak * 0.015f) * s / c->turboB4 + low;
		if (v - (low + low) < 0.0f)
			v = low + low;
		if (b0 - v < 0.0f)
			v = b0;
		bool settled = false;
		if (last == 0.0f) {
			c->turboB8 = v;
		} else {
			const float cur = c->turboBoost;
			if ((cur < v && v < last) || (v < cur && last < v)) {
				if (0.15f <= fabsf(cur - c->turboB8))
					c->turboB8 = cur;
				else
					settled = true;
			}
		}
		c->turboBoost = v;
		c->turboB4 = c->turboB4 + el;
		if (settled || 0.5f < c->turboB4) {
			c->turboState = 0;
			c->turboB8 = 0.0f;
		}
	}
}

// Engine::ComputeAuxiliaries 0x80075e7c: the speed held between idle and the maximum, a drag
// race's engine heat, the rev limiter's cut (RevCut per gear), then the turbo's pressure.
//
// The heat (+0x8c): from its last update (+0x90; the WorldTimer, s) it climbs HeatDelta[0]
// (0.35, 0x802b6f18) a second at or over the redline (EngineInfo +4), else falls HeatDelta[2]
// (0.1); a nitrous burn adds HeatDelta[1] (0). It only climbs while under 1, never goes under 0,
// and stands still before GO (pCurrentRace's stage under 4) and in first gear after a launch with
// a shift bonus. 1 s (DAT_8026f804) at 0.95 (DAT_8026f808) or more blows the engine (+0x94).
static void engine_heat(CarSim* c, float rpm) {
	if (!c->drag || c->blown)
		return;
	const float now = c->clock;
	if (c->raceState < 4 || (c->gear == 2 && 0.0f < c->shiftBonus))
		c->heatLast = now;
	const float last = c->heatLast;
	c->heatLast = now;
	float d = c->info.red <= rpm ? 0.35f : -0.1f;
	if (c->engNitro)
		d += 0.0f;
	if (d < 0.0f || c->heat < 1.0f)
		c->heat += d * (now - last);
	if (c->heat < 0.0f)
		c->heat = 0.0f;
	if (c->heat < 0.95f) {
		c->heatHigh = 0.0f;
	} else {
		if (c->heatHigh == 0.0f)
			c->heatHigh = now;
		if (1.0f < now - c->heatHigh)
			c->blown = 1;
	}
}

static void engine_aux(CarSim* c) {
	c->engW = clampf(c->engW, c->info.idle * RPM_RAD, c->info.max * RPM_RAD);
	c->ext = 0.0f;
	const float rpm = c->engW * RAD_RPM;
	engine_heat(c, rpm);
	if (c->cut == 0.0f && rpm > c->info.max - 50.0f)
		c->cut = c->clock + k_revCut[(unsigned)c->gear < 8u ? c->gear : 7];
	else if (c->cut != 0.0f && c->cut < c->clock)
		c->cut = 0.0f;
	engine_turbo(c);
}

// ---- DriveTrain --------------------------------------------------------------------------------

static bool drive_wheel(const CarSim* c, int i) {  // Car::IsDriveWheel
	if (c->info.split > 0.9f)
		return i >= 2;
	if (c->info.split >= 0.1f)
		return true;
	return i < 2;
}

// DriveTrain::GetDifferentialAngularVelocity 0x80076dd0 (and, over (T - Flong r) / I,
// GetDifferentialAngularAcceleration 0x80077244).
static float dt_diff(const CarSim* c, bool acc) {
	float wv[4];
	for (int i = 0; i < 4; i++) {
		const CarSimWheel* w = &c->wheel[i];
		wv[i] = acc ? (w->T - w->Flong * w->radius) / w->I : w->w;
	}
	float d = 0.0f;
	const bool rear = c->info.split >= 0.001f, front = c->info.split <= 0.999f;
	if (rear)
		d += (wv[2] + wv[3]) * 0.5f * c->info.fdR;
	if (front)
		d += (wv[0] + wv[1]) * 0.5f * c->info.fdF;
	if (rear && front)
		d *= 0.5f;
	return d * c->info.gr[c->gear];
}

// DriveTrain::SetDifferentialAngularVelocity 0x8007706c: each driven axle's wheels moved so the
// differential turns at `target`; below 40 mph (or with the axle in the air) both wheels take the
// axle's mean.
static void dt_set_diff(CarSim* c, float target) {
	const float diff = dt_diff(c, false);
	const float mph = len3(c->v) * MPS_MPH;
	for (int ax = 0; ax < 2; ax++) {
		const bool rear = ax == 1;
		if (rear ? !(c->info.split >= 0.001f) : !(c->info.split <= 0.999f))
			continue;
		const float fd = rear ? c->info.fdR : c->info.fdF;
		const float den = c->info.gr[c->gear] * fd;
		if (den == 0.0f)
			continue;
		const float delta = (target - diff) / den;
		CarSimWheel* a = &c->wheel[rear ? 2 : 0];
		CarSimWheel* b = &c->wheel[rear ? 3 : 1];
		if (mph < 40.0f || (!a->onGround && !b->onGround)) {
			const float avg = (a->w + b->w) * 0.5f;
			a->w = b->w = avg + delta;
		} else {
			a->w += delta;
			b->w += delta;
		}
	}
}

// DriveTrain::ApplyClutchTorque 0x80077ae0: the clutch's torque through the gear to the axles,
// each split between its wheels by their speeds (the differential: 0.825 / 0.175 past the bias).
static void dt_apply_clutch(CarSim* c, float T) {
	if (c->gear == 1)
		return;
	c->clutchT += T;
	c->ext -= T;
	const float Tg = T * c->info.gr[c->gear];
	const float rear = Tg * c->info.split * c->info.fdR;
	const float front = Tg * (1.0f - c->info.split) * c->info.fdF;
	for (int ax = 0; ax < 2; ax++) {
		CarSimWheel* a = &c->wheel[ax ? 2 : 0];
		CarSimWheel* b = &c->wheel[ax ? 3 : 1];
		const float bias = a->onGround && b->onGround ? 0.35f : 0.5f;
		const float sum = a->w + b->w;
		// Front: W1's share; rear: W2's (the first of the pair), as retail.
		const float mine = ax ? a->w : b->w;
		float f = fabsf(sum) <= 1e-05f ? 0.5f : mine / sum;
		if (f < bias)
			f = 0.825f;
		else if (f > 1.0f - bias)
			f = 0.175f;
		if (ax == 0) {
			if (!a->locked)
				a->T += front * (1.0f - f);
			if (!b->locked)
				b->T += front * f;
		} else {
			if (!a->locked)
				a->T += rear * f;
			if (!b->locked)
				b->T += rear * (1.0f - f);
		}
	}
}

// DriveTrain::GuessClutchTorque 0x80077db4.
static void dt_guess_clutch(CarSim* c) {
	c->clutchT = 0.0f;
	if (c->dtState == 3) {
		dt_apply_clutch(c, engine_total(c));
	} else if (c->dtState == 0 || c->dtState == 2) {
		const float sl = clampf(c->engW - c->diffW, -300.0f, 300.0f);
		const float rs = (c->diffW - c->engW) * RAD_RPM;
		float k = c->info.clutchK;
		if (c->rpmSlip != 0.0f && rs * c->rpmSlip < 0.0f && fabsf(rs) > 2000.0f && fabsf(c->rpmSlip) > 2000.0f)
			k *= 0.3f;
		c->rpmSlip = rs;
		dt_apply_clutch(c, sl * k * c->clutch);
	}
}

// DriveTrain::ModifyClutchTorque 0x80077ee4: with the clutch locked, the torque that makes the
// engine and the differential accelerate together.
static void dt_modify_clutch(CarSim* c) {
	if (c->dtState != 3)
		return;
	const float r = c->info.gr[c->gear];
	float den = 1.0f / c->info.moi;
	if (c->info.split <= 0.999f) {
		const float g = c->info.fdF * r;
		den += (1.0f - c->info.split) / c->wheel[0].I * g * g * 0.5f;
	}
	if (c->info.split >= 0.001f) {
		const float g = c->info.fdR * r;
		den += c->info.split / c->wheel[2].I * g * g * 0.5f;
	}
	dt_apply_clutch(c, (engine_acc(c) - dt_diff(c, true)) / den);
}

static float dt_slippage(const CarSim* c) {  // DriveTrain::GetDriveWheelSlippage 0x80076fac
	float s = 0.0f;
	int n = 0;
	for (int i = 0; i < 4; i++)
		if (drive_wheel(c, i)) {
			s += c->wheel[i].slip2;
			n++;
		}
	return n ? s / (float)n : 0.0f;
}

// DriveTrain::FinalizeClutchTorque 0x80078020 (UseMikesClutchPlay 1).
static void dt_finalize_clutch(CarSim* c) {
	const float total = engine_total(c);
	if (c->gear != 1 && c->dtState == 3 && (c->thr <= 0.2f || dt_slippage(c) <= 0.0f)) {
		const float d = c->diffW - c->engW;
		if (d < 0.0f) {
			const float lim = fabsf(2.0f * total);
			c->ext += clampf(d * c->info.clutchK, -lim, lim);
		}
	}
	const float t = total + c->ext;
	if (c->ext < total && t < 0.0f)
		c->ext += graph_get(k_clutchPlay, 5, t) * t * c->e4;
}

static bool dt_idling(const CarSim* c) {  // DriveTrain::Idling 0x80078244
	return c->thr < 0.3f && c->diffW <= c->info.idle * RPM_RAD + 0.0001f;
}

static bool dt_matched(const CarSim* c) {  // ClutchMatched 0x80078298 (threshold 50)
	return fabsf(c->engW - c->diffW) <= 50.0f;
}

static void dt_new_modifiers(CarSim* c) {  // ChooseNewShiftModifiers 0x80076f34
	c->mod78 = -100.0f + rnd(c, 100.0f);
	c->mod7c = -100.0f + rnd(c, 100.0f);
}

// DriveTrain::ComputeAuxiliaries 0x800773f8 (transmission modes 0..2; the manual clutch, mode 3,
// and its gear grinding (+0x5c), are the GC's alone: the PC has no clutch). After a shift with a bonus (+0x68 over 0) the
// engaged box's throttle multiplier (Engine +0x80) gets 1 + 2 x bonus, fading to 1 over 0.5 s
// (DAT_8026f95c); then the bonus is spent.
static void dt_aux(CarSim* c) {
	c->diffW = dt_diff(c, false);
	// +0x74, the clutch kick: RealDriver::Drive 0x800667f0 sets it in a drift race while the e-brake
	// (CarDriver +0x1bc) is over 0.6 (DAT_8026e9cc); the box then holds state 1 at full throttle.
	const bool kick = c->drift && !c->drag && c->drvEBrake > 0.6f;
	switch (c->dtState) {
	case 1:
		c->mult = kick ? 1.0f : 0.0f;
		c->gear = c->desired;
		if (c->shifting || !dt_idling(c)) {
			c->shifting = 0;
			if (!kick)
				c->dtState = 2;
			dt_new_modifiers(c);
		}
		goto bonus;
	case 0:
		c->mult = kick ? 1.0f : 0.0f;
		if (c->clutch <= 0.0f) {
			c->clutch = 0.0f;
			c->dtState = 1;
		}
		break;
	case 2:
		c->mult = kick ? 1.0f : 0.7f;
		if (1.0f <= c->clutch) {
			c->clutch = 1.0f;
			if (dt_matched(c) || c->gear == 1)
				c->dtState = 3;
		}
		if (dt_idling(c) && c->gear != 1)
			c->dtState = 0;
		break;
	case 3:
		if (0.0f < c->shiftBonus && c->bonusStart == 0.0f)
			c->bonusStart = c->clock;
		c->e4 = k_misc[c->misc][c->drift && !c->drag ? 2 : 1];  // +0x64 in a drift race, else +0x60
		c->mult = 1.0f;
		if (c->gear != 1) {
			const float d = c->diffW - c->engW;
			if (c->thr <= 0.2f || dt_slippage(c) <= 0.0f) {
				if (0.0f < d)
					c->engW = d * 0.04f + c->engW;
			} else {
				c->diffW = c->engW;
				dt_set_diff(c, c->engW);
			}
			if (dt_idling(c))
				c->dtState = 0;
		}
		if (c->gear != c->desired) {
			c->shifting = 1;
			c->dtState = 0;
			if (c->gear == 1 && c->desired == 2)
				c->e4 = k_misc[c->misc][3];
		}
		break;
	}
	if (kick)
		c->dtState = 1;
bonus:
	if (c->dtState == 3 && 0.0f < c->bonusStart) {  // LAB_80077910
		const float el = c->clock - c->bonusStart;
		const float f = ((c->shiftBonus + c->shiftBonus) * (0.5f - el)) / 0.5f;
		if (0.0f < f)
			c->mult = f + 1.0f;
		if (0.5f <= el)
			c->shiftBonus = c->bonusStart = 0.0f;
	}
}

// CalculateShiftPoints 0x800767cc: optimal up-shifts (the next gear's wheel torque beats this
// one's), down-shifts where the up-shift lands in the lower gear.
static void dt_shift_points(CarSim* c) {
	const float idle = c->info.idle, red = c->info.red;
	const float* r = c->info.gr;
	const int n = c->info.numGears;
	memset(c->up, 0, sizeof c->up);
	memset(c->down, 0, sizeof c->down);
	c->up[1] = c->info.launch * (red - idle) + idle;
	int g = 2;
	for (; g < n + 1 && g < 7; g++) {
		float rpm = (idle + red) * 0.5f;
		bool found = false;
		for (; rpm < red; rpm = rpm + 50.0f) {
			const float t = torque_table(c, rpm);
			float tn = 0.0f;
			if (fabsf(r[g]) > 9.99999975e-06f)
				tn = (torque_table(c, (rpm * r[g + 1]) / r[g]) * r[g + 1]) / r[g];
			if (tn > t) {
				found = true;
				break;
			}
		}
		c->up[g] = found ? rpm : red - 100.0f;
		c->down[g + 1] = fabsf(r[g]) > 9.99999975e-06f ? (c->up[g] * r[g + 1]) / r[g] : 0.0f;
	}
	if (g < 10)
		c->up[g] = red;
}

// GetShiftUpRPM 0x80076e94 / GetShiftDownRPM 0x80076f0c.
static float dt_up_rpm(const CarSim* c, int g, bool optimal) {
	const float r = c->up[g] + (optimal ? -100.0f : c->mod78);
	return r < c->info.red ? r : c->info.red;
}

static float dt_down_rpm(const CarSim* c, int g, bool optimal) {
	return c->down[g] + (optimal ? -100.0f : c->mod7c);
}

// PerfectShiftMaxRPMDiff 0x802b6e88: by car class, then gear (0 R, 1 N, 2 first, ...).
static const float k_perfectShift[4][9] = {
	{0, 560, 360, 175, 160, 140, 140, 0, 0},
	{0, 600, 400, 230, 220, 160, 160, 0, 0},
	{0, 850, 550, 300, 250, 200, 180, 0, 0},
	{0, 1100, 750, 400, 325, 290, 230, 0, 0},
};

// DriveTrain::GetPerfectShiftRange 0x8007877c.
static float dt_perfect_range(const CarSim* c, int g) {
	const int row = (unsigned)c->carClass < 4u ? c->carClass : 0;
	return k_perfectShift[row][(unsigned)g < 9u ? g : 8] * c->psMult;
}

// DriveTrain::CheckPerfectShift 0x800787a4 (drag races only), on an up-shift out of `gear` at
// `rpm`: against the gear's optimal up-shift (+0x80), within PerfectShiftSplit (0.95, r13-0x776c)
// of the range under it scores 1 - miss / (range x 0.95), shown as 0.5 under half (DAT_8026f9e4)
// and 0.85 (DAT_8026f9e8) from it; over it, within the last 5% is perfect (1), past that late
// (-1, DAT_8026f9ec); under the whole range 0.
static void dt_check_perfect_shift(CarSim* c, float rpm) {
	if (!c->drag || c->desired < c->gear)
		return;
	c->shiftBonus = 0.0f;
	const float miss = c->up[c->gear] - rpm;
	const float range = dt_perfect_range(c, c->gear);
	if (miss < 0.0f) {
		c->shiftBonus = fabsf(miss) < range * (1.0f - 0.95f) ? 1.0f : -1.0f;
		return;
	}
	float b = 1.0f - miss / (range * 0.95f);
	if (b < 0.0f)
		b = 0.0f;
	c->shiftBonus = b;
	if (b <= 0.0f)
		return;
	c->shiftBonus = b < 0.5f ? 0.5f : 0.85f;
}

// DriveTrain::SetDesiredGear 0x80078304: a gear (>= 0) or -1, the automatic box. Left out: the
// sport box (-2), which the PC's options (automatic, manual) never pick. An up-shift from neutral or a forward gear gets CheckPerfectShift.
static int dt_set_desired(CarSim* c, int param) {
	const float rpmNow = c->engW * RAD_RPM;
	if (param >= 0) {
		if (param != c->gear && param != c->desired) {
			c->desired = param;
			if (param > c->gear && c->gear >= 1)
				dt_check_perfect_shift(c, rpmNow);
		}
		return param;
	}
	if (param != -1)
		return param;  // the sport box (never on the PC)
	if (c->gear <= 1) {
		c->desired = 2;
		if (c->dtState == 3 && c->gear == 1)  // LAB_800784c8
			dt_check_perfect_shift(c, rpmNow);
		return -1;
	}
	if (c->dtState != 3)
		return -1;
	const int g = c->gear;
	const float rpm = c->engW * RAD_RPM;
	const float up = dt_up_rpm(c, g, false);
	float down, d13;
	if (g == 2) {
		down = c->thr >= 0.2f ? 0.0f : c->info.idle + 100.0f;
		d13 = 0.0f;
	} else {
		down = dt_down_rpm(c, g, false);
		d13 = (dt_up_rpm(c, g - 1, true) * c->info.gr[g]) / c->info.gr[g - 1] - 200.0f;
	}
	if (rpm < up || g >= c->info.numGears + 1) {
		if (rpm <= down && rpm <= d13)
			c->desired = g - 1;
	} else {
		bool ok = true;
		for (int i = 0; i < 4; i++)
			if (!c->wheel[i].onGround || !(c->wheel[i].s < 4.0f))
				ok = false;
		if (ok)
			c->desired = g + 1;
	}
	if (c->gear < c->desired && 0 < c->gear)  // LAB_800784c8 (dtState is 3 here)
		dt_check_perfect_shift(c, rpm);
	return -1;
}

// ---- Aerodynamics ------------------------------------------------------------------------------

static float aero_downforce(const CarSim* c, float v) {  // GetDownforceAtSpeed 0x80069dcc
	return (v > 0.0f ? v : 0.0f) * (c->info.a1 + c->info.a2);
}

// Aerodynamics::ResolveForces 0x80069a8c: drag against the velocity (doubled off the throttle)
// and the downforce at FrontDownforceLocation (1, 0, 0) / RearDownforceLocation (-1, 0, 0)
// (bss 0x80307c38 / 0x80307c48, from 0x8026f74c / 0x8026f754).
static void aero_resolve(CarSim* c) {
	const float s = len3(c->v) / c->aeroBoost;
	const float fd = -(s * c->aeroDamage * c->info.cd) * ((2.0f - 1.0f) * (1.0f - c->aeroThr) + 1.0f);
	const float drag[3] = {c->v[0] * fd, c->v[1] * fd, c->v[2] * fd}, o[3] = {0, 0, 0};
	rb_apply_force(c, drag, o);
	float up = c->R[2][2] > 0.0f ? c->R[2][2] : 0.0f;
	if (c->aeroWd >= 0.5f)
		up = 1.0f;
	float dir[3] = {1.0f, 0.0f, 0.0f};
	if (s > 0.0001f)
		for (int k = 0; k < 3; k++)
			dir[k] = c->v[k] / s;
	float cs = dot3(dir, c->R[0]);
	if (cs < 0.0f)
		cs = 0.0f;
	cs = cs * cs * cs * cs;
	float front, rear;
	if (c->aeroWd == 0.0f) {
		const float F = s * up * cs * (c->info.a1 + c->info.a2);
		front = F * 0.4f;
		rear = F * 0.41f;
	} else {
		front = s * up * cs * c->info.a1;
		rear = s * up * cs * c->info.a2;
	}
	const float ff[3] = {0, 0, -front}, fl[3] = {1, 0, 0};
	const float rf[3] = {0, 0, -rear}, rl[3] = {-1, 0, 0};
	rb_apply_force_in_frame(c, ff, fl);
	rb_apply_force_in_frame(c, rf, rl);
}

// ---- PhysicsMover ------------------------------------------------------------------------------

// PhysicsMover::IterateForces 0x800822ac: five passes matching the rolling wheels' longitudinal
// forces to the car's acceleration, with the clutch.
static void iterate_forces(CarSim* c) {
	dt_guess_clutch(c);
	for (int i = 0; i < 4; i++)
		wheel_guess(c, &c->wheel[i]);
	float loc[3];
	to_car(c, loc, c->F);
	for (int it = 0; it < 5; it++) {
		float fx = loc[0], fy = loc[1], M = 0.0f;
		for (int i = 0; i < 4; i++) {
			float wx, wy;
			wheel_car_force(&c->wheel[i], &wx, &wy);
			fx += wx;
			fy += wy;
			M += c->susp[i].attach[0] * wy - c->susp[i].attach[1] * wx;
		}
		const float ax = fx / c->info.mass, ay = fy / c->info.mass;
		const float alpha = M * c->invI[2][2];
		for (int i = 0; i < 4; i++) {
			CarSimWheel* w = &c->wheel[i];
			if (!w->sliding && !w->locked)
				wheel_modify(w, ax - alpha * c->susp[i].attach[1], ay + alpha * c->susp[i].attach[0]);
		}
		dt_modify_clutch(c);
	}
	for (int i = 0; i < 4; i++)
		wheel_finalize(c, &c->wheel[i]);
	dt_finalize_clutch(c);
}

// PhysicsMover::CalcWheelieBarMoment 0x80083688: a rear-drive car pushing its front wheels
// forward on all four wheels below 44.7 m/s is held down at the nose.
static void wheelie_bar(CarSim* c) {
	if (!(c->info.split < 0.2f && c->wheelsDown == 4 && len3(c->v) < 44.7f))
		return;
	float f[2][3];
	for (int i = 0; i < 2; i++) {
		float l[3] = {0, 0, 0};
		wheel_car_force(&c->wheel[i], &l[0], &l[1]);
		if (!(l[0] > 0.0f))
			return;
		to_world(c, f[i], l);
	}
	const float r[3] = {0.0f, 0.0f, -c->info.cg[2]};
	float m0[3], m1[3], m[3];
	cross3(m0, r, f[0]);
	cross3(m1, r, f[1]);
	for (int k = 0; k < 3; k++)
		m[k] = -1.75f * (m0[k] + m1[k]);
	rb_apply_moment(c, m);
}

// PhysicsMover::JumpStabilizer 0x80082aa0: in the air the spin is damped.
static void jump_stabilizer(CarSim* c) {
	if (c->wheelsDown >= 2)
		return;
	const float g = -c->info.mass * graph_get(k_jump, 3, len3(c->w));
	const float m[3] = {c->w[0] * g, c->w[1] * g, c->w[2] * g};
	rb_apply_moment(c, m);
}

// CarState::GetYawAlways 0x8006bec0: GetYaw without its 1 m/s floor.
float carsim_yaw_always(const CarSim* c) {
	float yaw = 0.0f;
	if (c->vel[0] != 0.0f || c->vel[1] != 0.0f) {
		yaw = (float)(u16)(c->heading - b_atan(c->vel[0], c->vel[1])) * U16_RAD;
		if (yaw > PI_F)
			yaw -= TWO_PI_F;
	}
	return yaw;
}

// PhysicsMover::DriftStabilizer 0x80082ca8 (drift races): while the slide grows (yaw x yaw rate
// over 0) a moment about the body's up against the spin -- yaw rate x TheMiscCarTunings[split]
// [difficulty] x DriftStabilizerTable(|yaw|); and the rears' grip (Wheel +0x180) from
// DriftRearFrictionTable((1 - k) |yaw| + k |yaw rate|), k = TheMiscCarTunings +0x0c.
static void drift_stabilizer(CarSim* c) {
	const float yaw = carsim_yaw_always(c);
	const float wz = c->w[2];  // CarState +0x94
	const float* k = k_driftMisc[c->misc];
	if (yaw * wz > 0.0f) {  // DAT_80270344
		const float d = wz * k[(unsigned)c->driftDiff < 3u ? c->driftDiff : 0] * graph_get(k_driftStab, 5, fabsf(yaw));
		const float m[3] = {c->R[2][0] * d, c->R[2][1] * d, c->R[2][2] * d};
		rb_apply_moment(c, m);
	}
	const float g = table_get(&k_driftRear, (1.0f - k[3]) * fabsf(yaw) + k[3] * fabsf(wz));
	c->wheel[2].grip2 = c->wheel[3].grip2 = g;
}

// PhysicsMover::ResolveForces 0x800820d8. Car::MaybeForceYaw 0x80029eb0 pushes only while the
// driver's GetForceYaw is non-zero: PsychoDriver's 0x80065038 needs the J-stop (+0x1f8), which
// only AIActionEndOfRace::CleanUp ever sets, to false -- so never, and it is left out. The
// smokeshow stabiliser
// and the drag race's ExagerateLurch are for those race types only.
static void resolve_forces(CarSim* c) {
	if (c->dampMode != 1)
		aero_resolve(c);
	for (int i = 0; i < 4; i++)  // Suspension::ResolveForces 0x80195de8
		wheel_exchange_z(&c->wheel[i], c->susp[i].F, c->susp[i].contact);
	iterate_forces(c);
	for (int i = 0; i < 4; i++) {  // Suspension::ResolveMoreForces 0x80195e40
		CarSimWheel* w = &c->wheel[i];
		if (c->susp[i].contact) {
			const float r[3] = {w->gpt[0] - c->pos[0], w->gpt[1] - c->pos[1], w->gpt[2] - c->pos[2]};
			rb_apply_force(c, w->F, r);
		}
	}
	if (!(c->drift && !c->drag))  // CalcWheelieBarMoment 0x80083688: not with the drift handling
		wheelie_bar(c);
	jump_stabilizer(c);
	if (c->drift && !c->drag)
		drift_stabilizer(c);
}

// PhysicsSystem::ComputeAuxiliaries 0x800731d8: the components in retail's order.
static void system_aux(CarSim* c) {
	rb_aux(c);
	for (int i = 0; i < 4; i++) {
		wheel_aux(&c->wheel[i]);
		susp_aux(c, i);
	}
	engine_aux(c);
	dt_aux(c);
}

// CheckDampingSuitability 0x800845ec: 2 parks a car at rest, 1 bleeds off a slow drift.
// A blinking car (Car::IsBlinking 0x80026914, after a reset) is never damped.
static int damping_suitability(const CarSim* c, int prev) {
	if (!(c->drvThr <= 0.3f || c->gear == 1 || c->wheelsDown < 1))
		return 0;
	const float v = len3(c->v), w = len3(c->w);
	if (v <= 0.7f && w <= 0.7f) {
		if ((fabsf(c->R[0][2]) > 0.15f || fabsf(c->R[1][2]) > 0.15f) && c->wheelsDown > 0)
			return 0;
		if (c->blinking)
			return 0;
		if (c->wheelsDown > 0 || prev == 2)  // PORT: "touching the ground" is wheelsDown > 0
			return v <= 0.25f && w <= 0.25f ? 2 : 1;
	}
	return 0;
}

static bool drive_wheels_off(const CarSim* c) {  // Car::AreDriveWheelsOffGround
	for (int i = 0; i < 4; i++)
		if (drive_wheel(c, i) && c->wheel[i].onGround)
			return false;
	return true;
}

// MovementDousingAndRoofReset 0x80084884.
static bool dousing(CarSim* c) {
	const int r = damping_suitability(c, c->damping);
	c->damping = r;
	if (r == 1 || r == 0) {
		if (r == 1) {
			for (int k = 0; k < 3; k++) {
				c->P[k] *= 0.95f;
				c->L[k] *= 0.95f;
			}
			for (int i = 0; i < 4; i++)
				c->wheel[i].w *= 0.95f;
		}
		if (len3(c->v) > 0.8f)
			c->douseTimer = 0.0f;
		c->gravity = 1;
		return r == 1;
	}
	memset(c->P, 0, sizeof c->P);
	memset(c->L, 0, sizeof c->L);
	if (c->wheelsDown > 0)
		for (int i = 0; i < 4; i++)
			c->wheel[i].w = 0.0f;
	if (c->R[2][2] < 0.1f || drive_wheels_off(c)) {
		if (c->douseTimer == 0.0f)
			c->douseTimer = c->clock;
		else if (1.0f < c->clock - c->douseTimer)
			c->resetRequest = true;  // Car::PleaseResetMeLater
	} else {
		c->douseTimer = 0.0f;
	}
	c->gravity = 0;
	return true;
}

// PhysicsMover::BottomOut 0x80080cac: CarState +0x2ec[wheel] adds up this frame's ground
// penalties (PhysicsMover::Move 0x80081318 zeroes them; TriggerCarTerrainEffects' BOTTOM_OUT).
static void bottom_out(CarSim* c) {
	bool r = dousing(c);
	if (!r)
		for (int i = 0; i < 4; i++)
			if (c->susp[i].x == c->susp[i].info[5]) {
				c->bottomOut[i] += susp_ground_penalty(c, i);
				r = true;
			}
	if (r) {
		c->ugly = 0.0f;
		system_aux(c);
	}
}

// PhysicsMover::ComputeAuxiliaries 0x80080c58.
static void mover_aux(CarSim* c) {
	system_aux(c);
	bottom_out(c);
	resolve_forces(c);
}

// PhysicsSystem::IntegrateEuler 0x80073044: every derivative first, then every state.
static void integrate(CarSim* c, float h) {
	RbDeriv d;
	rb_deriv(c, &d);
	float dw[4];
	for (int i = 0; i < 4; i++)
		dw[i] = wheel_deriv(c, &c->wheel[i]);
	const float de = engine_acc(c);
	const float dc = c->info.clutchSpeed * 1.0f * k_clutchSpeed[c->dtState & 3];
	for (int k = 0; k < 3; k++) {
		c->pos[k] += h * d.dpos[k];
		c->P[k] += h * d.dP[k];
		c->L[k] += h * d.dL[k];
		for (int r = 0; r < 3; r++)
			c->R[r][k] += h * d.dR[r][k];
	}
	c->damp += h * d.ddamp;
	for (int i = 0; i < 4; i++) {
		c->wheel[i].angle += h * c->wheel[i].w;
		c->wheel[i].w += h * dw[i];
	}
	c->engW += h * de;
	c->clutch += h * dc;
	mover_aux(c);
}

// PhysicsMover::Calibrate 0x80080a64: the static load (with the downforce at this speed) shared
// out by the wheelbase as each spring's preload.
static void calibrate(CarSim* c) {
	const float a = c->wheel[0].pos[0] - c->info.cg[0], b = c->wheel[3].pos[0] - c->info.cg[0];
	const float rear = (a / (a - b)) * 0.5f, front = 0.5f - rear;
	const float load = c->info.mass * GRAVITY + c->info.dfLoad * aero_downforce(c, c->fwd);
	for (int i = 0; i < 4; i++) {
		c->susp[i].preload = load * (i < 2 ? front : rear);  // Suspension::Calibrate 0x8019581c
		c->wheel[i].I = 0.01f;                               // Wheel::Calibrate 0x80193cd0
		for (int k = 0; k < 3; k++)
			c->susp[i].attach[k] = c->wheel[i].pos[k] - c->info.cg[k];
	}
}

// CarState::GetYaw 0x8006be80: the angle from the velocity to the nose, 0 below 1 m/s.
static float get_yaw(const CarSim* c) {
	if (c->fwd < 1.0f)
		return 0.0f;
	float a = (float)(u16)(c->heading - b_atan(c->vel[0], c->vel[1])) * U16_RAD;
	if (a > PI_F)
		a -= TWO_PI_F;
	return a;
}

// YawFrictionBoost 0x80080de4: rear grip rises with the slide angle. YawEBrakeThreshold 0.5,
// YawAngleThreshold 20 deg, HighSpeedSpeed 30, MaxYawBonus 0.35.
static float yaw_friction_boost(float yaw, float e, float speed, float p4, float p5, float p6, int style,
                                float fz) {
	const float base = fabsf(fz) + 1.0f;
	if (style != 0)
		p5 = p6 * p5;
	if (0.5f < e && fabsf(yaw) < 20.0f * 0.0174532924f)
		return base;
	float b = (fabsf(yaw) * (p4 + p5)) * ((1.0f - 0.0f) * ((speed - 0.0f) / (30.0f - 0.0f)) + 0.0f);
	if (0.35f < b)
		b = 0.35f;
	return base + b;
}

// PhysicsMover::UpdateCar 0x800824d0 (with CarState::CalculateGeometryPosition 0x8006c5b4).
static void update_car(CarSim* c, float dt) {
	memcpy(c->vel, c->v, sizeof c->vel);
	c->speed = len3(c->v);
	c->fwd = dot3(c->v, c->R[0]);
	c->heading = b_atan(c->R[0][0], c->R[0][1]);
	float cg[3];
	to_world(c, cg, c->info.cg);
	for (int k = 0; k < 3; k++)
		c->target[k] = c->pos[k] - cg[k];
	int n = 0;
	for (int i = 0; i < 4; i++)
		n += c->wheel[i].onGround;
	c->wheelsDown = n;
	c->effThr = engine_eff(c);
	// The tachometer falls no faster than 2.5 / moi per second.
	const float t = c->engW * RAD_RPM, lim = -2.5f / c->info.moi;
	if (dt > 0.0f && (t - c->displayRpm) / dt < lim)
		c->displayRpm = lim * dt + c->displayRpm > t ? lim * dt + c->displayRpm : t;
	else
		c->displayRpm = t;
}

// ---- CarState's nitrous (Speed.elf 0x8006c634..0x8006c8fc) ------------------------------------
// The Timers are WorldTimer ticks (4000 a second); 0 and 0x7fffffff mean unset (Timer::IsSet).
// Read as seconds at 0.00025 (0x8026f038 / 0x8026f048 / 0x8026f058).
#define NOS_TICK   0.00025f
#define NOS_UNSET  0x7fffffff

static bool nos_set(int t) {
	return t != 0 && t != NOS_UNSET;
}

// CarState::StopNitrous 0x8006c828: a burn in progress gives back what it had not used
// (max(0, left - burnt), to ticks at x 4000 + 0.5, truncated), and the burn and shot clear.
void carsim_stop_nitrous(CarSim* c) {
	if (!nos_set(c->nosStart))
		return;
	const float burnt = (float)(c->nowTicks - c->nosStart) * NOS_TICK;
	const float rest = (float)c->nosLeft * NOS_TICK - burnt;
	const float keep = 0.0f - rest >= 0.0f ? 0.0f : rest;  // fsel
	c->nosStart = 0;
	c->nosShot = 0;
	c->nosLeft = (int)(keep * 4000.0f + 0.5f);
}

// CarState::IsNitrousOn 0x8006c634: burning, and not past what was left at the start (that stops
// it, StopNitrous, and answers false).
bool carsim_nitrous_on(CarSim* c) {
	if (!nos_set(c->nosStart))
		return false;
	if ((float)(c->nowTicks - c->nosStart) * NOS_TICK > (float)c->nosLeft * NOS_TICK) {
		carsim_stop_nitrous(c);
		return false;
	}
	return true;
}

// CarState::IsNitrousAvailable 0x8006c70c: some left (> 0 s) and not burning.
bool carsim_nitrous_available(const CarSim* c) {
	const float left = nos_set(c->nosLeft) ? (float)c->nosLeft * NOS_TICK : 0.0f;
	return left > 0.0f && !nos_set(c->nosStart);
}

// CarState::StartNitrous 0x8006c7c4: the burn starts now. NitrousContinuous (0x803c0ea8) is 1:
// the shot is all that is left (else what is left would lose one shot).
bool carsim_start_nitrous(CarSim* c) {
	const bool ok = carsim_nitrous_available(c);
	if (ok) {
		c->nosStart = c->nowTicks;
		c->nosShot = c->nosLeft;  // NitrousContinuous
	}
	return ok;
}

void carsim_nitrous_timers(const CarSim* c, int* total, int* left, int* start, int* now) {
	*total = c->nosTotal;
	*left = c->nosLeft;
	*start = c->nosStart;
	*now = c->nowTicks;
}

// Player::RacingJoyHandler 0x80032c40, the nitrous event (0x80033044; PORT: from the held button's
// edges): pressed with some available starts a burn (StartNitrous); released while burning stops
// it (NitrousContinuous). Not in drift or drag races (r13-0x7a58 / r13-0x7a5c): racescene.c's
// drive_input never sets in->nitrous there. Its StylePointsAccumulator moment is style.c's NOS
// PURGE, its radial blur smear.c's nitrous look (racescene.c); the rumble has no 3DS counterpart.
static void nitrous_joy(CarSim* c, const CarSimInput* in) {
	if (in->nitrous && !c->nosHeld) {
		if (carsim_nitrous_available(c))
			carsim_start_nitrous(c);
	} else if (!in->nitrous && c->nosHeld) {
		if (carsim_nitrous_on(c))
			carsim_stop_nitrous(c);  // NitrousContinuous 1
	}
	c->nosHeld = in->nitrous;
}

// The tGraph at r13 - 0x58c8 (0x802b7044, built 0x80084ff0): the burnout's grip by the most
// spinning wheel's measure.
static float burnout_graph(float x) {
	static const float k[6][2] = { { 0.0f, 1.0f }, { 5.0f, 0.8f }, { 9.0f, 0.9f }, { 12.6f, 0.833f },
		{ 17.1f, 0.72f }, { 25.0f, 0.65f } };
	if (x <= k[0][0])
		return k[0][1];
	for (int i = 1; i < 6; i++)
		if (x < k[i][0])
			return k[i - 1][1] + (k[i][1] - k[i - 1][1]) * (x - k[i - 1][0]) / (k[i][0] - k[i - 1][0]);
	return k[5][1];
}

void carsim_set_racer(CarSim* c, bool racer) {
	c->racer = racer;
}

int carsim_burnout(const CarSim* c) {
	return c->burnCount;
}

// PhysicsMover::CalcBurnout 0x8008316c, after the wheels' grip (Wheel +0x178, grip0) is set.
// MiscCarTunings +0x4c by the torque split and the car class (f31 below).
static void calc_burnout(CarSim* c, float mph, float dt) {
	static const float k_burnClass[3][4] = { { 0.55f, 0.7f, 0.85f, 1.0f }, { 5.0f, 4.6f, 4.3f, 4.0f },
		{ 1.3f, 1.35f, 1.4f, 1.4f } };
	const int cls = c->carClass >= 0 && c->carClass < 4 ? c->carClass : 0;
	const float k = k_burnClass[c->misc][cls];
	// A racer (Car +0x24 1..3), not blinking, rolling forward (Car +0x3cc > 0).
	const bool on = c->racer && !c->blinking && carsim_forward_speed(c) > 0.0f;
	// The shift bonus (DriveTrain +0x68) over 0, for every car: each wheel's grip x
	// (1 + min(1, bonus / k)).
	if (c->shiftBonus > 0.0f) {
		float f = c->shiftBonus / k;
		if (f > 1.0f)
			f = 1.0f;
		for (int i = 0; i < 4; i++)
			c->wheel[i].grip0 *= f + 1.0f;
	}
	if (!on)
		return;
	if (c->burnCount != 0) {
		// Burning: a yaw over 0.3 (r13 - 0x767c) ends it; no wheel at 2.5 (- 0x7680) for 1 s
		// (- 0x7678) ends it; while one is, every 0.5 s (- 0x766c) takes a swap off.
		if (fabsf(get_yaw(c)) > 0.3f) {
			c->burnCount = 0;
		} else {
			bool spin = false;
			for (int i = 0; i < 4; i++)
				spin |= c->wheel[i].s >= 2.5f;
			if (!spin) {
				c->burnCalm += dt;
				if (c->burnCalm > 1.0f)
					c->burnCount = 0;
			} else {
				c->burnCalm = 0.0f;
				c->burnTimer -= dt;
				if (c->burnTimer < 0.0f) {
					c->burnCount--;
					c->burnTimer = 0.5f;
				}
			}
		}
	} else if (c->raceState == 4 && mph < 15.0f) {
		// The launch (race state 4, under 15 mph, r13 - 0x7670): the most spinning wheel by
		// min(s, s x Fz / 3) (- 0x7674); over 0.5 (0x80270378) it starts: the grip Graph(m) / k,
		// 6 x (1.5 - Graph(m)) + (that wheel's index & 1) swaps (- 0x7668), the timer 0.5.
		float m = 0.0f;
		int at = 0;
		for (int i = 0; i < 4; i++) {
			const CarSimWheel* w = &c->wheel[i];
			const float a = w->s * (w->Fz / 3.0f);
			const float v = w->s - a >= 0.0f ? a : w->s;
			if (v > m) {
				m = v;
				at = i;
			}
		}
		if (m > 0.5f) {
			const float g = burnout_graph(m);
			c->burnScale = g * (1.0f / k);
			c->burnCount = (int)(6.0f * (1.5f - g) + (float)(at & 1));
			c->burnTimer = 0.5f;
			c->burnCalm = 0.0f;
		}
	}
	if (c->burnCount == 0)
		return;
	// BurnoutFrictionMul (r13 - 0x7684) is 1. Wheels 0 and 3 burn on an odd count, 1 and 2 on
	// an even one.
	for (int i = 0; i < 4; i++) {
		const bool odd = (c->burnCount & 1) != 0;
		if ((i == 0 || i == 3) ? odd : !odd)
			c->wheel[i].grip0 *= c->burnScale;
	}
}

// PhysicsMover::Move 0x80080ec8.
static void move(CarSim* c, float dt) {
	// SetBoost 0x80082a08 (Car +0x400: the AI's catch-up, 1 for the player), then the calibration:
	// the engine torque (Engine +0xa0; x 0.4 for a land shark, not ported), the governor (+0x1d0),
	// the aero speed (+8), the drag (+0xc: 1 - the draft, Car +0x464), the tyre grip (each
	// wheel's +0x17c).
	const float b = c->catchBoost > 0.0f ? c->catchBoost : 1.0f;
	c->engBoost = c->rbBoost = c->aeroBoost = b;
	c->aeroDamage = 1.0f - c->draft;
	for (int i = 0; i < 4; i++)
		c->wheel[i].grip1 = b;
	calibrate(c);
	if (c->gear != 1) {  // throttle against the brakes: the lesser under half drops out
		if (c->drvThr <= c->drvBrake || c->drvThr <= c->drvEBrake) {
			if (c->drvThr < 0.5f)
				c->drvThr = 0.0f;
		} else {
			if (c->drvBrake < 0.5f)
				c->drvBrake = 0.0f;
			if (c->drvEBrake < 0.5f)
				c->drvEBrake = 0.0f;
		}
	}
	ackerman(c, c->steerU16);
	c->thr = c->drvThr;
	// 0x800810d8: a burn the Engine has not flagged yet stamps its start (+0x88, s), then
	// SetNitroFlag 0x80076590 takes IsNitrousOn (which ends a spent burn).
	if (carsim_nitrous_on(c) && !c->engNitro)
		c->engNitroStart = (float)c->nowTicks * NOS_TICK;
	c->engNitro = carsim_nitrous_on(c);
	c->drvDesired = dt_set_desired(c, c->drvDesired);
	memset(c->bottomOut, 0, sizeof c->bottomOut);  // 0x80081318: CarState +0x2ec, this Move's ground penalties
	// 0x800811b8: DampeningMode (Car +0x38) 0 and 2 turn the damping (RigidBody +0x11c / +0x120 /
	// +0x124) and the aero (Aerodynamics +0x28) on, 1 turns them all off; resolve_forces skips the
	// aero then (its ResolveForces gives no force with +0x28 clear).
	c->linDamp = c->angDamp = c->zDamp = c->dampMode != 1;
	if (c->wheelsDown == 0)
		c->zDamp = 0;
	if (c->raceState == 4 && (c->drvThr > 0.3f || (c->wheelsDown == 4 && fabsf(c->R[0][2]) > 0.15f)))
		c->linDamp = 0;
	// 0x8008128c: the 0.85 (r13-0x76e0) for driving style 0, not with the drift handling.
	const bool driftH = c->drift && !c->drag;
	float grip = c->gripBase * (c->style == 0 && !driftH ? 0.85f : 1.0f);
	const float mph = c->fwd * MPS_MPH;
	if (c->drvEBrake < 0.5f)
		c->ebRecovery = c->ebRecovery + dt < 1.0f ? c->ebRecovery + dt : 1.0f;
	else
		c->ebRecovery = c->ebRecovery - dt * 20.0f > 0.5f ? c->ebRecovery - dt * 20.0f : 0.5f;
	const float yaw = get_yaw(c);
	for (int i = 0; i < 4; i++) {
		CarSimWheel* w = &c->wheel[i];
		// GetBrakeSettings 0x80080e84: the bias (CPI +0x27c) between the axles.
		if (c->raceState == 4 || (c->lurchHold && i < 2)) {
			if (c->drvThr <= 0.8f || c->drvBrake <= 0.5f || mph >= 10.0f || i < 2)
				w->brake = c->drvBrake * (i < 2 ? 2.0f * (1.0f - c->info.ctl[3]) : 2.0f * c->info.ctl[3]);
			else
				w->brake = mph / 20.0f;
		} else {
			w->brake = 0.0f;
		}
		// GetEBrakeSettings 0x80080eb0: the rears only.
		float e = c->drvEBrake * (i >= 2 ? 1.0f : 0.0f);
		if (c->style == 0) {
			if (0.2f < e)
				e += 0.5f;
		} else if (0.2f < e && 0.3f < fabsf(yaw) && mph < 80.0f) {
			e += 0.5f;
		}
		w->ebrake = e;
		if (i > 1 && !driftH)  // cumulative over the two rears, as retail; not with the drift handling
			grip *= c->ebRecovery * (yaw_friction_boost(yaw, e, c->speed, c->info.yawP4, c->info.yawP5, 0.0f,
			                                           c->style, c->R[0][2]) - 1.0f) + 1.0f;
		w->grip0 = grip;
		w->damage = 0.0f;
	}
	calc_burnout(c, mph, dt);
	c->aeroThr = c->drvThr;
	c->aeroWd = (float)c->wheelsDown * 0.25f;
	if (c->style == 0) {
		c->yawClamp = c->info.yawClamp;
	} else {
		c->yawClamp = c->info.yawClampNFS;
		if (c->yawClamp == 0.0f && yaw * c->L[2] < 0.0f && fabsf(yaw) > 0.1f)
			c->yawClamp = 20.0f;
	}
	c->governor = c->info.governor;
	if (c->needAux) {  // PORT: the first ground probe, before the first step
		c->ugly = 0.0f;
		mover_aux(c);
		c->needAux = false;
	}
	const int n = (int)(dt / SUBSTEP) + 1;
	const float h = dt / (float)n;
	for (int k = 0; k < n; k++) {
		c->ugly = h;
		c->clock += h;
		integrate(c, h);
		orthonormalize(c->R);
		if (c->raceState != 4) {
			if (c->raceState > 1) {  // the start line: revving lets the car lurch, twice
				if (c->clock - c->lurchStart > c->lurchLen)
					c->lurchHold = 1;
				if (c->drvThr <= 0.5f) {
					c->lurchArm = 1;
					c->lurchHold = 1;
				} else if (c->lurchArm && c->lurches) {
					c->lurchLen = rnd(c, 0.15f) + 0.4f;
					c->lurches--;
					c->lurchHold = 0;
					c->lurchArm = 0;
					c->lurchStart = c->clock;
				}
			}
			if (c->lurchHold)
				memset(c->P, 0, sizeof c->P);
		}
	}
	update_car(c, dt);
	// Skids (MaybeMakeSkids 0x80194f98): skids.c, from racescene.c.
}

// ---- RealDriver / PlayerSteering ---------------------------------------------------------------

static void window_init(CarSimWindow* w, int n, float len) {
	memset(w, 0, sizeof *w);
	w->n = n;
	w->len = len;
}

// AverageWindow::Record 0x80190570 (Reset 0x801904e0).
static void window_record(CarSimWindow* w, float v, float t) {
	w->count = w->count + 1 < w->n ? w->count + 1 : w->n;
	w->sum += v - w->value[w->idx];
	w->time[w->idx] = t;
	w->value[w->idx] = v;
	int it = 0;
	while (w->len < t - w->time[w->oldest] && it < w->n) {
		if (w->time[w->oldest] > 0.0f) {
			w->sum -= w->value[w->oldest];
			w->value[w->oldest] = 0.0f;
			w->time[w->oldest] = 0.0f;
			w->oldest = (w->oldest + 1) % w->n;
			w->count--;
		}
		it++;
	}
	if (it == w->n) {
		window_init(w, w->n, w->len);
		return;
	}
	w->idx = (w->idx + 1) % w->n;
	w->avg = w->count > 0 ? w->sum / (float)w->count : 0.0f;
}

// The Graph at r13 - 0x5974 (built 0x800696c0): the steering kept, by seconds since the hit.
static float post_hit_graph(float t) {
	static const float k[4][2] = { { 0.0f, 0.2f }, { 0.2f, 0.5f }, { 0.5f, 0.7f }, { 0.7f, 1.0f } };
	if (t <= k[0][0])
		return k[0][1];
	for (int i = 1; i < 4; i++)
		if (t < k[i][0])
			return k[i - 1][1] + (k[i][1] - k[i - 1][1]) * (t - k[i - 1][0]) / (k[i][0] - k[i - 1][0]);
	return k[3][1];
}

void carsim_set_top_speed(CarSim* c, float theoTop) {
	c->theoTop = theoTop;
}

// PlayerSteering::CalculateMaxSteering 0x80065adc.
static float steer_max(CarSim* c, float input) {
	const float fwd = c->fwd;
	const float pedal = ((c->drvThr + 1.0f) - (c->drvEBrake + c->drvBrake) * 0.5f) * 0.5f;
	float max = table_get(&k_stRange, fwd) * ((1.0f - pedal) * 0.8f * table_get(&k_stSpeed, fwd) + 1.0f) *
	            table_get(&k_stRangeCoeff, fabsf(c->win1.avg));
	// 0x80065bec: within 1 s (0x8026e92c; ticks x 0.00025) of a yaw-control-inducing contact
	// (CollisionBody +0x134), the range x (g + (1 - g)(1 - min(1, forward speed (Car +0x3cc) /
	// (top speed x 0.7)))), g the Graph of the seconds: a fast car steers less right after a hit.
	if (c->yawHitAt >= 0.0f && c->theoTop > 0.0f) {
		const float t = c->clock - c->yawHitAt;
		if (t < 1.0f) {
			float s = carsim_forward_speed(c) / (c->theoTop * 0.7f);
			if (s > 1.0f)
				s = 1.0f;
			const float g = post_hit_graph(t);
			max *= (1.0f - g) * (1.0f - s) + g;
		}
	}
	const float yaw = get_yaw(c);
	const float yawDeg = fabsf(yaw * 57.2958f);
	const bool same = yaw * 57.2958f * input >= 0.0f;
	const float vm = c->speed;
	if (c->psFlag == 0) {  // PowerSlideYawIn 7, CounterSteerOn 13.4108; out below 5 deg or 17.8811
		if (yawDeg > 7.0f && vm >= 13.4108f)
			c->psFlag = 1;
	} else if (yawDeg < 5.0f || vm < 17.8811f) {
		c->psFlag = 0;
	}
	if (same) {
		if (fabsf(c->win1.avg) >= 0.5f && max < c->lastMax)
			max = c->lastMax;
	} else if (!(c->psFlag == 0 && yawDeg <= max)) {
		const float k = table_get(c->drift && !c->drag ? &k_driftYawCoeff : &k_yawCoeff, fabsf(input));
		const float a = yawDeg * k * (0.0f / 1.5f + 1.0f), b = k * 45.0f;
		max = a < b ? a : b;
	}
	if (max > 45.0f)
		max = 45.0f;
	c->lastMax = max;
	return max;
}

// PlayerSteering::CalculateSteeringSpeed 0x80065f44.
static float steer_speed(CarSim* c, float input, float dt) {
	const float rate = dt > 0.0f ? fabsf((input - c->lastInput) / dt) : 0.0f;
	window_record(&c->win2, table_get(&k_stInSpeed, rate), c->clock);
	return table_get(&k_stSpeed, c->fwd) * 110.0f * c->win2.avg * table_get(&k_stInCoeff, fabsf(c->win1.avg));
}

// PlayerSteering::DoSteering 0x800658e8 -> DoUndergroundSteering 0x80065984 (the pad; the wheel
// controller's path has no 3DS counterpart).
static u16 do_steering(CarSim* c, float input, float dt) {
	window_record(&c->win1, input, c->clock);
	float cur = (float)c->steerU16 * 0.00549316f;
	if (cur >= 180.0f)
		cur -= 360.0f;
	const float max = steer_max(c, input);
	float t = input * max * c->info.ctl[0];
	if (t > 45.0f)
		t = 45.0f;
	const float sp = steer_speed(c, input, dt);
	if (t < cur - sp * dt)
		t = cur - sp * dt;
	if (t > cur + sp * dt)
		t = cur + sp * dt;
	if (fabsf(t) < 1.0f)
		t = 0.0f;
	c->lastInput = input;
	return (u16)(s16)(ppc_ftoi(t * 65536.0f) / 360);
}

// RealDriver::SetManualTransmission 0x8006675c.
static void set_manual(CarSim* c, int mode) {
	c->mode = mode;
	c->drvDesired = (mode == 1 || mode == 3) ? c->gear : -1;
}

// RealDriver::SetLowGear 0x800667c4: manual (1 / 3) -> first (2), else the automatic box (-1).
static void set_low_gear(CarSim* c) {
	c->drvDesired = (c->mode == 1 || c->mode == 3) ? 2 : -1;
}

// RealDriver::DoThrottleBrakeReverse 0x80066fac.
static void throttle_brake_reverse(CarSim* c, float dt) {
	if (c->idle)  // carsim_set_idle: no pedals at all (a held brake is the reverse's throttle below, #104)
		c->inThr = c->inBrake = c->inEBrake = 0.0f;
	const float fwd = c->fwd;
	float thrIn;
	c->ebTimer -= dt;
	if (c->ebTimer <= 0.0f || fabsf(fwd) <= 8.94f) {
		thrIn = c->inThr;
		c->ebTimer = 0.0f;
		c->drvEBrake = c->inEBrake;
	} else {
		c->drvEBrake = 1.0f;
		thrIn = 0.0f;
	}
	const float brakeIn = c->inBrake;
	if (brakeIn > 0.6f)
		c->revFlag = 1;
	else if (fwd > -2.0f)
		c->revFlag = 0;
	float rev, brake, ft;
	if (fwd <= 0.5f) {
		if (fwd < -30.0f || (c->revFlag && fwd < -2.0f)) {
			rev = brakeIn;
			brake = thrIn;
			ft = 0.0f;
		} else {
			rev = brakeIn;
			brake = 0.0f;
			ft = thrIn;
		}
	} else {
		brake = brakeIn;
		rev = 0.0f;
		ft = thrIn;
	}
	const float revThr = 2.0f * rev < 1.0f ? 2.0f * rev : 1.0f;
	c->drvBrake = brake;
	if (revThr <= ft + 0.2f) {
		if (c->gear == 1) {
			ft = clampf(ft, c->drvThr - 1.5f * dt, c->drvThr + 1.0f * dt);
			if (thrIn > 0.6f && c->displayRpm < c->info.idle + 1000.0f && ft < 0.6f)
				ft = 0.6f;
		}
		c->drvThr = clampf(ft, 0.0f, 1.0f);
		if (c->drvDesired == 0)  // SetLowGear 0x800667c4
			set_low_gear(c);
	} else {
		c->drvThr = revThr;
		c->drvDesired = 0;
	}
}

// RealDriver::Drive 0x800667f0 (with the JoyHandler's shift and transmission events first).
static void drive(CarSim* c, const CarSimInput* in, float dt) {
	c->inSteer = clampf(in->steer, -1.0f, 1.0f);
	c->inThr = clampf(in->throttle, 0.0f, 1.0f);
	c->inBrake = clampf(in->brake, 0.0f, 1.0f);
	c->inEBrake = clampf(in->ebrake, 0.0f, 1.0f);
	const int mode = in->manual ? 1 : 0;
	if (mode != c->mode)
		set_manual(c, mode);
	if (c->mode == 1 && !c->hold) {
		if (in->shiftUp && c->drvDesired != 0 && c->drvDesired < c->info.numGears + 1)
			c->drvDesired++;
		if (in->shiftDown && c->drvDesired >= 2)
			c->drvDesired--;
	}
	throttle_brake_reverse(c, dt);
	if (c->distance > 2.0f)  // MinDistanceBeforeSteeringAllowed
		c->steerU16 = do_steering(c, c->inSteer, dt);
	if (c->hold) {
		c->drvDesired = 1;
		c->drvBrake = 1.0f;
	}
}

// ---- public ------------------------------------------------------------------------------------

void carsim_init(CarSim* c, const u8 cpi[0x2b0], const u8* cti) {
	memset(c, 0, sizeof *c);
	for (int k = 0; k < 3; k++)
		c->info.cg[k] = cpif(cpi, 4 * k);
	c->info.mass = cpif(cpi, 0x110);
	for (int r = 0; r < 3; r++)
		for (int k = 0; k < 3; k++)
			c->info.I[r][k] = cpif(cpi, 0x120 + 0x10 * r + 4 * k);
	c->info.izzScale = cpif(cpi, 0x160);
	c->info.launch = cpif(cpi, 0x1b0);
	c->info.fdF = cpif(cpi, 0x1b8);
	c->info.fdR = cpif(cpi, 0x1bc);
	c->info.split = cpif(cpi, 0x1c0);
	c->info.clutchK = cpif(cpi, 0x1c4);
	c->info.numGears = cpii(cpi, 0x1c8);
	if (c->info.numGears < 1)
		c->info.numGears = 1;
	if (c->info.numGears > 6)
		c->info.numGears = 6;
	c->info.clutchSpeed = cpif(cpi, 0x1cc);
	for (int g = 0; g < 8; g++)
		c->info.gr[g] = cpif(cpi, 0x1d0 + 4 * g);
	c->info.idle = cpif(cpi, 0x1f0);
	c->info.red = cpif(cpi, 0x1f4);
	c->info.max = cpif(cpi, 0x1f8);
	c->info.moi = cpif(cpi, 0x1fc);
	for (int k = 0; k < 9; k++)
		c->info.torque[k] = cpif(cpi, 0x200 + 4 * k);
	for (int k = 0; k < 3; k++)
		c->info.braking[k] = cpif(cpi, 0x248 + 4 * k);
	c->info.cd = cpif(cpi, 0x260);
	c->info.a1 = cpif(cpi, 0x264);
	c->info.a2 = cpif(cpi, 0x268);
	c->info.dfLoad = cpif(cpi, 0x26c);
	for (int k = 0; k < 4; k++)
		c->info.ctl[k] = cpif(cpi, 0x270 + 4 * k);
	c->info.yawP4 = cpif(cpi, 0x280);
	c->info.yawP5 = cpif(cpi, 0x284);
	c->info.yawClamp = cpif(cpi, 0x288);
	c->info.yawClampNFS = cpif(cpi, 0x28c);
	c->info.governor = cpif(cpi, 0x290);
	c->info.hp = cti ? cpii(cti, 0xd8) != 0 : 0;
	for (int k = 0; k < 4; k++)  // CarHudInfo (CarTypeInfo +0xc00) +4..+0x10: DragTachometer's dial
		c->hudAngle[k] = cti ? cpif(cti, 0xc04 + 4 * k) : 0.0f;
	c->nosTime = cpif(cpi, 0x2a0);    // NitrousInfo (ri_build_cpi: the car's nitrous level)
	c->nosShots = cpii(cpi, 0x2a4);
	c->nosTorque = cpif(cpi, 0x2ac);

	// RigidBody::__ct 0x80190ad0 / CalculateInertiaTensor 0x80190e20.
	inv3(c->invI, c->info.I);
	float iz[3][3];
	memcpy(iz, c->info.I, sizeof iz);
	iz[2][2] *= c->info.izzScale;
	if (!inv3(c->invIz, iz))
		memcpy(c->invIz, c->invI, sizeof c->invIz);
	c->linDamp = c->angDamp = 1;
	c->zDamp = 0;
	c->gravity = 1;
	c->rbBoost = 1.0f;
	c->catchBoost = 1.0f;  // Car +0x400
	c->dampMode = 0;       // Car::__ct 0x800238dc
	c->dampOkT = c->dampStartT = 0.0f;
	c->draft = 0.0f;       // Car +0x464

	for (int i = 0; i < 4; i++) {  // Wheel::__ct 0x80193640, Suspension::__ct 0x801956e0
		CarSimWheel* w = &c->wheel[i];
		for (int k = 0; k < 3; k++)
			w->pos[k] = cpif(cpi, 0x10 + 0x30 * i + 4 * k);
		w->radius = cpif(cpi, 0x20 + 0x30 * i);
		w->width = cpif(cpi, 0x24 + 0x30 * i);
		w->number = cpii(cpi, 0x28 + 0x30 * i);
		for (int k = 0; k < 5; k++)
			w->tire[k] = cpif(cpi, 0xd0 + 0x20 * (i / 2) + 4 * k);
		w->dir = 1;
		w->grip0 = w->grip1 = w->grip2 = 1.0f;
		w->I = 0.01f;
		w->terrain = 1;
		w->n[2] = 1.0f;
		CarSimSusp* s = &c->susp[i];
		for (int k = 0; k < 8; k++)
			s->info[k] = cpif(cpi, 0x170 + 0x20 * (i / 2) + 4 * k);
		s->partner = i ^ 1;
	}

	c->engBoost = 1.0f;  // Engine::__ct 0x80075b0c
	// The ctor's +0xa8: the largest of EngineInfo +0x34's nine (CarPhysicsInfo +0x224, the
	// TurboTorqueCurve), from 0; +0xa4..+0xbc 0.
	c->turboMax = 0.0f;
	for (int k = 0; k < 9; k++)
		if (cpif(cpi, 0x224 + 4 * k) > c->turboMax)
			c->turboMax = cpif(cpi, 0x224 + 4 * k);
	c->turboBoost = c->turboB0 = c->turboB4 = c->turboB8 = c->turboLast = 0.0f;
	c->turboState = 0;
	c->aeroBoost = c->aeroDamage = 1.0f;

	// DriveTrain::__ct 0x80076a1c.
	c->misc = c->info.split < 0.2f ? 0 : (c->info.split > 0.8f ? 2 : 1);
	c->rng = 0x2b0u;
	c->dtState = 2;
	c->gear = c->desired = 1;
	dt_shift_points(c);
	dt_new_modifiers(c);
	c->up[1] *= k_misc[c->misc][0];
	c->e4 = k_misc[c->misc][1];
	c->psMult = 1.0f;  // PORT: PhysicsMover::__ct sets +0xd8 only in a drag race (carsim_set_drag)
	c->shiftBonus = c->bonusStart = 0.0f;
	c->drag = false;
	c->drift = false;
	c->driftDiff = 0;
	c->heat = c->heatLast = c->heatHigh = 0.0f;
	c->blown = 0;

	// RealDriver::__ct 0x80066010 / PlayerSteering::__ct 0x80065750.
	c->drvDesired = 1;
	window_init(&c->win1, 25, 0.55f);
	window_init(&c->win2, 7, 0.15f);
	c->lastMax = 45.0f;
	c->hold = 0;  // PORT: retail's RealDriver starts held until the race lets go
	set_manual(c, 0);  // PORT: Player::InitForRace's SetManualTransmission

	// PhysicsMover::__ct 0x800803dc.
	c->ebRecovery = 1.0f;
	c->lurchArm = 1;
	c->lurches = 2;
	c->lurchHold = 1;
	c->gripBase = 1.0f;
	c->damping = 0;
	c->raceState = 4;
	c->clock = 1.0f;  // PORT: AverageWindow ignores slots stamped 0, so the clock starts past it
	c->yawHitAt = -1.0f;

	const float o[3] = {0, 0, 0};
	carsim_place(c, o, 0);
}

void carsim_place(CarSim* c, const float pos[3], u16 angle) {
	// CarState::ResetCar 0x8006bba8: on four wheels, neutral, 1000 RPM.
	c->wheelsDown = 4;
	c->gear = 1;
	c->displayRpm = 1000.0f;
	// 0x8006bd14: the first reset (no full charge yet, +0x3ac) fills the nitrous: the charge,
	// what is left = NitrousInfo's seconds x 4000 + 0.5; one shot = that over +0x2a4 when it is
	// > 0, else 0; no burn. Later resets leave it as it is.
	if ((nos_set(c->nosTotal) ? (float)c->nosTotal * NOS_TICK : 0.0f) == 0.0f) {
		c->nosTotal = (int)(c->nosTime * 4000.0f + 0.5f);
		c->nosLeft = (int)(c->nosTime * 4000.0f + 0.5f);
		c->nosShot = c->nosShots > 0 ? (int)(c->nosTime / (float)c->nosShots * 4000.0f + 0.5f) : 0;
		c->nosStart = 0;
	}
	memcpy(c->pos, pos, sizeof c->pos);
	const float a = (float)angle * U16_RAD, ca = cosf(a), sa = sinf(a);
	const float R[3][3] = {{ca, sa, 0}, {-sa, ca, 0}, {0, 0, 1}};
	memcpy(c->R, R, sizeof R);
	// PhysicsMover::InitializeStateFromCar 0x80081fec.
	memset(c->P, 0, sizeof c->P);
	memset(c->L, 0, sizeof c->L);
	memset(c->v, 0, sizeof c->v);
	memset(c->w, 0, sizeof c->w);
	memset(c->F, 0, sizeof c->F);
	memset(c->T, 0, sizeof c->T);
	c->damp = 0.0f;
	for (int i = 0; i < 4; i++) {
		c->susp[i].x = c->susp[i].xdot = 0.0f;
		c->wheel[i].angle = c->wheel[i].w = 0.0f;
		c->wheel[i].onGround = true;
		c->wheel[i].locked = 0;
		c->wheel[i].dir = 1;
	}
	c->engW = 1000.0f * RPM_RAD;
	c->cut = 0.0f;
	c->dtState = 3;
	c->desired = c->gear;
	c->clutch = 1.0f;
	c->rpmSlip = 0.0f;
	c->steerU16 = 0;
	c->drvThr = c->drvBrake = c->drvEBrake = 0.0f;
	if (c->drvDesired >= 0)
		set_manual(c, c->mode);
	memset(c->vel, 0, sizeof c->vel);
	memset(c->prevVel, 0, sizeof c->prevVel);
	memset(c->accel, 0, sizeof c->accel);
	memcpy(c->prevPos, pos, sizeof c->prevPos);
	c->fwd = c->speed = 0.0f;
	c->distance = 0.0f;
	c->heading = angle;
	c->douseTimer = 0.0f;
	c->resetRequest = false;
	c->damping = 0;
	c->needAux = true;
	float cg[3];
	to_world(c, cg, c->info.cg);
	for (int k = 0; k < 3; k++)
		c->target[k] = c->pos[k] - cg[k];
}

// NFSUG-3DS: Car::ResetCore 0x80026330 (the physics half; the replay and Player::JustReset are
// the caller's), with Car::PutFlatOnTrack 0x80025eac / FindFlatOnTrackPosition 0x80025b3c.
void carsim_reset(CarSim* c, const float pos[3], u16 angle, float speed, CarSimProbe probe, void* user) {
	// CarState::ResetCar, the position (Car +0x5c), the heading (+0x3b0) and the speed (+0x3cc).
	carsim_place(c, pos, angle);
	// FindFlatOnTrackPosition: each wheel's mount (CarPhysicsInfo +0x10 + i * 0x30, model space)
	// turned by the heading about the position (eRotateZ, w = 1 at 0x8026a1a8), its elevation
	// (TopologyCoordinate, with racescene.c's probe adding the MobileTopology half), then the car's rows from
	// the four and the CG's height over them. With a wheel off the topology: flat, z as given.
	const float a = (float)angle * U16_RAD, ca = cosf(a), sa = sinf(a);
	float w[4][3];
	float sumZ = 0.0f, sumH = 0.0f;  // 0x8026a1ac
	bool all = true;
	for (int i = 0; i < 4; i++) {
		const float* m = c->wheel[i].pos;
		w[i][0] = m[0] * ca - m[1] * sa + pos[0];
		w[i][1] = m[0] * sa + m[1] * ca + pos[1];
		w[i][2] = m[2] + pos[2];
		CarSimGround g;
		memset(&g, 0, sizeof g);
		const bool hit = probe && probe(user, w[i], &g) && g.hit;
		w[i][2] = g.z;
		sumZ += g.z;
		sumH += c->wheel[i].radius - c->wheel[i].pos[2];
		all = all && hit;
	}
	if (all) {
		float f[3], l[3], u[3];
		for (int k = 0; k < 3; k++) {
			f[k] = (w[0][k] - w[3][k]) + (w[1][k] - w[2][k]);
			l[k] = (w[0][k] - w[1][k]) + (w[3][k] - w[2][k]);
		}
		const float fl = len3(f), ll = len3(l);
		for (int k = 0; k < 3; k++) {
			f[k] /= fl;
			l[k] /= ll;
		}
		u[0] = f[1] * l[2] - f[2] * l[1];
		u[1] = f[2] * l[0] - f[0] * l[2];
		u[2] = f[0] * l[1] - f[1] * l[0];
		memcpy(c->R[0], f, sizeof f);
		memcpy(c->R[1], l, sizeof l);
		memcpy(c->R[2], u, sizeof u);
		c->pos[2] = sumZ * 0.25f + (sumH * 0.25f + c->info.cg[2]) / u[2];  // 0x8026a1b0
	}
	memcpy(c->prevPos, c->pos, sizeof c->prevPos);
	float cg[3];
	to_world(c, cg, c->info.cg);
	for (int k = 0; k < 3; k++)
		c->target[k] = c->pos[k] - cg[k];
	// The velocity: forward at speed + 0.1 (0x8026a1e4), its length +0x3d0; each wheel spins at
	// speed / radius (CarState +0x2ac); InitializeStateFromCar's RigidBody::SetState and
	// Wheel::SetState take them.
	for (int k = 0; k < 3; k++) {
		c->v[k] = c->R[0][k] * (speed + 0.1f);
		c->P[k] = c->v[k] * c->info.mass;
		c->vel[k] = c->prevVel[k] = c->v[k];
	}
	c->fwd = speed;
	c->speed = len3(c->v);
	for (int i = 0; i < 4; i++)
		c->wheel[i].w = speed / c->wheel[i].radius;
}

float carsim_rest_height(const CarSim* c) {
	float h = 0.0f;
	for (int i = 0; i < 4; i++)
		h += c->wheel[i].radius - (c->wheel[i].pos[2] - c->info.cg[2]);
	return h * 0.25f;
}

void carsim_update(CarSim* c, const CarSimInput* in, CarSimProbe probe, void* user, float dt) {
	if (!(dt > 0.0f))
		return;
	if (dt > 0.1f)
		dt = 0.1f;  // PORT: a long frame (a load hitch) is not integrated whole
	c->probe = probe;
	c->probeUser = user;
	memcpy(c->prevVel, c->vel, sizeof c->prevVel);  // PORT: Car +0x480, kept before the move
	c->nowTicks = (int)(c->clock * 4000.0f);        // PORT: the frame's WorldTimer
	if (in)
		nitrous_joy(c, in);
	drive(c, in, dt);
	move(c, dt);
	// Car::FinishMovement 0x80024f3c.
	for (int k = 0; k < 3; k++)
		c->accel[k] = (c->vel[k] - c->prevVel[k]) / dt;
	if (0.0f <= c->speed && c->speed <= 1000.0f)
		c->distance += c->speed * dt;
	const float d[3] = {c->pos[0] - c->prevPos[0], c->pos[1] - c->prevPos[1], c->pos[2] - c->prevPos[2]};
	c->odometer += len3(d);
	memcpy(c->prevPos, c->pos, sizeof c->prevPos);
}

void carsim_set_boost(CarSim* c, float boost) {
	c->catchBoost = boost;
}

// Car::CalculateDraftFactor(Car*) 0x80024684. gDraftSpeedRange (r13 - 0x5a3c; vDraftSpeedRange
// 0x802f54c4, set in the Car file's static init 0x8003ae58 from 0x8026b450..): the draft's reach
// by the other car's speed (+0x3d0), m/s -> m. tDraftFalloff (0x802f54e4: 6 entries over 0..1,
// fDraftFalloff 0x802b62d4) by the distance over that reach. The other car must be within 60 m
// and the self car within acos(0.95) of its direction of travel (+0x6c), the reach scaled down
// to 0 at the cone's edge (DAT_8026a048 0.95, DAT_8026a04c 0.05).
float carsim_draft_from(const float self[3], const float pos[3], const float vel[3]) {
	static const float rangeX[4] = {0.0f, 1.0f, 5.0f, 150.0f}, rangeY[4] = {0.0f, 0.0f, 10.0f, 60.0f};
	static const float falloff[6] = {1.0f, 0.9f, 0.75f, 0.55f, 0.3f, 0.0f};
	const float sp = len3(vel);
	if (!(rangeX[1] <= sp))  // DAT_802f54cc
		return 0.0f;
	const float d[3] = {pos[0] - self[0], pos[1] - self[1], pos[2] - self[2]};
	const float dist = len3(d);
	if (!(1e-5f <= dist && dist <= rangeY[3]))  // DAT_8026a044, DAT_802f54e0
		return 0.0f;
	const float n[3] = {vel[0] / sp, vel[1] / sp, vel[2] / sp};
	const float cone = (dot3(d, n) / dist - 0.95f) / 0.05f;
	if (cone < 0.0f)
		return 0.0f;
	float reach = rangeY[3];  // Graph::GetValue: linear, clamped to the ends
	for (int k = 1; k < 4; k++)
		if (sp <= rangeX[k]) {
			const float u = (sp - rangeX[k - 1]) / (rangeX[k] - rangeX[k - 1]);
			reach = rangeY[k - 1] + (rangeY[k] - rangeY[k - 1]) * u;
			break;
		}
	reach *= cone;
	if (reach < 1e-5f)
		return 0.0f;
	float r = dist / reach;
	r = r < 0.0f ? 0.0f : r > 1.0f ? 1.0f : r;
	const float x = r * 5.0f;  // Table::GetValue: 6 entries over 0..1
	const int i = x >= 5.0f ? 4 : (int)x;
	return falloff[i] + (falloff[i + 1] - falloff[i]) * (x - (float)i);
}

void carsim_set_draft(CarSim* c, float draft) {
	c->draft = draft;
}

void carsim_set_driving_style(CarSim* c, int style) {
	c->style = style ? 1 : 0;
}

void carsim_set_car_class(CarSim* c, int carClass) {
	c->carClass = carClass < 0 ? 0 : (carClass > 3 ? 3 : carClass);
}

void carsim_set_idle(CarSim* c, bool idle) {
	c->idle = idle;
}

void carsim_set_race_state(CarSim* c, int state) {
	c->raceState = state;
}

void carsim_set_blinking(CarSim* c, bool blinking) {
	c->blinking = blinking;
}

void carsim_set_hold(CarSim* c, bool hold) {
	const bool was = c->hold != 0;
	c->hold = hold ? 1 : 0;
	// The GO: RealDriver::DisableStartLineState 0x80066720 clears the start-line state (+0x250) and
	// calls the driver's SetLowGear (vtable +0x74; DragDriver's 0x800699e0 forwards to its
	// RealDriver) -- a manual box goes from neutral into first by itself, as a drag race's
	// always-manual one must (the user, 2026-11-28: the car sat in neutral at the green light).
	if (was && !hold)
		set_low_gear(c);
}

void carsim_position(const CarSim* c, float out[3]) {
	memcpy(out, c->pos, sizeof c->pos);
}

void carsim_target(const CarSim* c, float out[3]) {
	memcpy(out, c->target, sizeof c->target);
}

void carsim_velocity(const CarSim* c, float out[3]) {
	memcpy(out, c->vel, sizeof c->vel);
}

void carsim_accel(const CarSim* c, float out[3]) {
	memcpy(out, c->accel, sizeof c->accel);
}

void carsim_rotation(const CarSim* c, float out[3][3]) {
	memcpy(out, c->R, sizeof c->R);
}

void carsim_matrix4(const CarSim* c, float out[4][4]) {
	for (int r = 0; r < 3; r++) {
		for (int k = 0; k < 3; k++)
			out[r][k] = c->R[r][k];
		out[r][3] = 0.0f;
	}
	out[3][0] = out[3][1] = out[3][2] = 0.0f;
	out[3][3] = 1.0f;
}

u16 carsim_heading(const CarSim* c) {
	return c->heading;
}

int carsim_wheels_on_ground(const CarSim* c) {
	return c->wheelsDown;
}

float carsim_odometer(const CarSim* c) {
	return c->odometer;
}

float carsim_distance(const CarSim* c) {
	return c->distance;
}

float carsim_speed(const CarSim* c) {
	return c->speed;
}

float carsim_forward_speed(const CarSim* c) {
	return c->fwd;
}

float carsim_rpm(const CarSim* c) {
	return c->displayRpm;
}

float carsim_turbo_boost(const CarSim* c, bool* has) {
	if (has)
		*has = 0.0f < c->turboMax;
	return c->turboBoost;
}

int carsim_gear(const CarSim* c) {
	return c->gear;
}

// PhysicsMover::UpdateCar 0x80082894: Car +0x3a4 = the drivetrain's state (+0x44) is 3, in gear.
bool carsim_clutch_engaged(const CarSim* c) {
	return c->dtState == 3;
}

float carsim_bottom_out(const CarSim* c) {
	return c->bottomOut[0] + c->bottomOut[1] + c->bottomOut[2] + c->bottomOut[3];
}

int carsim_clutch_state(const CarSim* c) {
	return c->dtState;
}

float carsim_rev_range(const CarSim* c) {
	return c->info.max - c->info.idle;
}

float carsim_shift_bonus(const CarSim* c) {  // Car::GetShiftBonus 0x80029bf4 (DriveTrain +0x68)
	return c->shiftBonus;
}

void carsim_set_drift(CarSim* c, bool drift, int difficulty) {
	c->drift = drift;
	c->driftDiff = difficulty;
	for (int i = 0; i < 4; i++)
		c->wheel[i].grip2 = 1.0f;
}

// PerfectShiftRangeMultipliers 0x80270510 by the race's difficulty (cRaceOptions +0x14).
void carsim_set_drag(CarSim* c, bool drag, int difficulty) {
	static const float k_mult[3] = {3.0f, 1.5f, 1.0f};
	c->drag = drag;
	if (drag)
		c->psMult = k_mult[(unsigned)difficulty < 3u ? difficulty : 0];
}

float carsim_engine_heat(const CarSim* c) {
	return c->heat;
}

bool carsim_engine_blown(const CarSim* c) {
	return c->blown != 0;
}

void carsim_total(CarSim* c) {
	c->heat = 1.5f;
}

float carsim_optimal_shift_up(const CarSim* c, int gear) {
	return (unsigned)gear < 10u ? c->up[gear] : 0.0f;
}

float carsim_perfect_shift_range(const CarSim* c, int gear) {
	return dt_perfect_range(c, gear);
}

bool carsim_is_shifting(const CarSim* c) {
	return c->shifting != 0;
}

float carsim_wheel_spin(const CarSim* c, int i) {
	return (unsigned)i < 4u ? c->wheel[i].angle : 0.0f;
}

float carsim_wheel_compression(const CarSim* c, int i) {
	if ((unsigned)i >= 4u)
		return 0.0f;
	const float x = c->susp[i].x, m = c->susp[i].info[7];  // clipped at MaxRender
	return x > m ? m : x;
}

float carsim_wheel_steer(const CarSim* c, int i) {
	return (unsigned)i < 2u ? c->susp[i].steer : 0.0f;
}

u16 carsim_steer_angle(const CarSim* c) {
	return c->steerU16;
}

bool carsim_reset_requested(const CarSim* c) {
	return c->resetRequest;
}

bool carsim_is_drive_wheel(const CarSim* c, int i) {
	return drive_wheel(c, i);
}

float carsim_wheel_slip(const CarSim* c, int i) {
	return c->wheel[i].sndSlip[0];
}

float carsim_wheel_slip_lat(const CarSim* c, int i) {
	return c->wheel[i].sndSlip[1];
}

void carsim_wheel_skid_in(const CarSim* c, int i, CarSimSkidIn* out) {
	const CarSimWheel* w = &c->wheel[i & 3];
	out->sliding = w->sliding;
	out->onGround = w->onGround;
	out->Fz = w->Fz;
	out->gripUse = w->gripUse;
	for (int k = 0; k < 3; k++) {
		out->cvel[k] = w->cvel[k];
		out->axle[k] = w->wrow[1][k];
		out->gpt[k] = w->gpt[k];
	}
	out->terrain = w->terrain;
	out->width = w->width;
}

float carsim_yaw(const CarSim* c) {
	return get_yaw(c);
}

bool carsim_nitro_flag(const CarSim* c) {
	return c->engNitro != 0;
}

void carsim_shift_rpms(const CarSim* c, int gear, float* down, float* up) {
	if (gear < 0 || gear >= 10) {  // NFSUG-3DS: up[] / down[] hold gears 0..9
		*down = *up = 0.0f;
		return;
	}
	*down = dt_down_rpm(c, gear, false);
	*up = dt_up_rpm(c, gear, false);
}

// ---- NFSUG-3DS: what the car-vs-world collisions (collworld.c) need --------------------------
// New for NFSUG-3DS, added after everything above, which these leave as it was. carsim_update is
// still the whole frame without collisions; coll_car_world_step calls the halves below instead.

// PORT: carsim_update's first half (RealDriver::Drive, then PhysicsMover::Move 0x80080ec8), what
// CarCollisionBody::Move 0x8007247c runs for the frame between BeginMove and UpdatePosition.
void carsim_drive_and_move(CarSim* c, const CarSimInput* in, CarSimProbe probe, void* user, float dt) {
	if (!(dt > 0.0f))
		return;
	c->probe = probe;
	c->probeUser = user;
	memcpy(c->prevVel, c->vel, sizeof c->prevVel);  // PORT: Car +0x480, kept before the move
	c->nowTicks = (int)(c->clock * 4000.0f);        // PORT: the frame's WorldTimer
	if (in) {  // NULL: an AI car, whose PsychoDriver::Drive set the controls (no RealDriver)
		nitrous_joy(c, in);
		drive(c, in, dt);
	}
	move(c, dt);
}

// Car::FinishMovement 0x80024f3c (after DoTimestepCollisions): carsim_update's second half.
void carsim_finish_movement(CarSim* c, float dt) {
	if (!(dt > 0.0f))
		return;
	for (int k = 0; k < 3; k++)
		c->accel[k] = (c->vel[k] - c->prevVel[k]) / dt;
	if (0.0f <= c->speed && c->speed <= 1000.0f)
		c->distance += c->speed * dt;
	const float d[3] = {c->pos[0] - c->prevPos[0], c->pos[1] - c->prevPos[1], c->pos[2] - c->prevPos[2]};
	c->odometer += len3(d);
	memcpy(c->prevPos, c->pos, sizeof c->prevPos);
}

// PhysicsMover::Move 0x80080ec8 alone, over `dt`, with this frame's probe and driver state: what
// Car::Move 0x800249b0 runs when Contact::Resolve re-moves the car for the time it backed up.
void carsim_move_physics(CarSim* c, float dt) {
	if (dt > 0.0f)
		move(c, dt);
}

// RigidBody +0x18 / +0x28 / +0x68 as DynamicCollisionBody::Backup 0x80071448 writes them: the
// position, the rotation rows and the momentum (velocity x mass, RigidBody +0x130). L is kept.
void carsim_set_state(CarSim* c, const float pos[3], const float R[3][3], const float v[3]) {
	memcpy(c->pos, pos, sizeof c->pos);
	memcpy(c->R, R, sizeof c->R);
	for (int k = 0; k < 3; k++)
		c->P[k] = v[k] * c->info.mass;
}

// NFSUG-3DS (#96c, NFSU2-3DS's carsim_net_pull): a remote racer's car pulled toward its owner's
// last state. The CG and the forward / up rows go `k` of the way, the momenta `kv` of the way to
// m v and to the angular momentum of w (L = R^T I R w: the body-frame w through the inverse of the
// step's own inverse inertia), then the auxiliaries as after a collision's backup.
void carsim_net_pull(CarSim* c, const float pos[3], const float fwd[3], const float up[3], const float vel[3],
		const float w[3], float k, float kv) {
	k = clampf(k, 0.0f, 1.0f);
	kv = clampf(kv, 0.0f, 1.0f);
	float f[3], u[3], l[3];
	for (int i = 0; i < 3; i++) {
		c->pos[i] += k * (pos[i] - c->pos[i]);
		f[i] = c->R[0][i] + k * (fwd[i] - c->R[0][i]);
		u[i] = c->R[2][i] + k * (up[i] - c->R[2][i]);
	}
	cross3(l, u, f);  // left = up x forward
	if (len3(f) > 1e-3f && len3(l) > 1e-3f) {
		memcpy(c->R[0], f, sizeof f);
		memcpy(c->R[1], l, sizeof l);
		orthonormalize(c->R);
	}
	float wv[3];
	for (int i = 0; i < 3; i++) {
		c->P[i] = (c->v[i] + kv * (vel[i] - c->v[i])) * c->info.mass;
		wv[i] = c->w[i] + kv * (w[i] - c->w[i]);
	}
	float I[3][3];
	if (inv3(I, c->zDamp ? c->invIz : c->invI)) {
		float wb[3], lb[3];
		to_car(c, wb, wv);
		// rb_aux: wb[j] = sum_i lb[i] * ii[i][j], so lb[i] = sum_j wb[j] * I[j][i].
		for (int i = 0; i < 3; i++)
			lb[i] = wb[0] * I[0][i] + wb[1] * I[1][i] + wb[2] * I[2][i];
		to_world(c, c->L, lb);
	}
	mover_aux(c);
}

// DynamicCollisionBody::SetPosition 0x80075950: RigidBody +0x18 only.
void carsim_set_position(CarSim* c, const float pos[3]) {
	memcpy(c->pos, pos, sizeof c->pos);
}

// DynamicCollisionBody::RecomputeAuxilliaries 0x800715e8: PhysicsMover::ComputeAuxiliaries
// 0x80080c58 (v and w from P and L, the components, the ground, the forces).
void carsim_recompute_auxiliaries(CarSim* c) {
	mover_aux(c);
}

// The WorldTimer in seconds, in whole ticks (4000 a second) like retail's.
static float world_seconds(const CarSim* c) {
	return (float)(int)(c->clock * 4000.0f) * 0.00025f;  // 0x8026a470
}

void carsim_set_dampen_mode(CarSim* c, int mode) {
	c->dampMode = mode;
	if (mode == 1) {
		c->dampOkT = 0.0f;  // 0x8026a478
		c->dampStartT = world_seconds(c);
	}
}

// Mode 1 goes back to 0 once the car has had all four wheels down and no Collision for 0.1 s
// (0x8026a474); mode 0 goes to 2 with a Collision, and 2 back to 0 with none and four wheels down.
void carsim_reset_dampen_mode(CarSim* c, int collisions) {
	const bool settled = collisions == 0 && c->wheelsDown == 4;
	switch (c->dampMode) {
	case 1:
		if (!settled)
			c->dampOkT = 0.0f;
		else if (c->dampOkT == 0.0f)
			c->dampOkT = world_seconds(c);
		else if (world_seconds(c) - c->dampOkT >= 0.1f)
			carsim_set_dampen_mode(c, 0);
		break;
	case 0:
		if (collisions > 0)
			carsim_set_dampen_mode(c, 2);
		break;
	case 2:
		if (settled)
			carsim_set_dampen_mode(c, 0);
		break;
	}
}

// RigidBody::ApplyImpulseWithScaledInverseInertiaTensor 0x80191564: |J| clipped at 1000
// (0x8028716c) into P; r x J (of the clipped J) clipped at 10 (0x80287170), times `scale`, into L.
void carsim_apply_impulse_scaled(CarSim* c, const float j[3], const float r[3], float scale) {
	float J[3] = {j[0], j[1], j[2]};
	const float jl = len3(J);
	if (jl > 1000.0f)
		for (int k = 0; k < 3; k++)
			J[k] *= 1000.0f / jl;
	for (int k = 0; k < 3; k++)
		c->P[k] += J[k];
	float t[3];
	cross3(t, r, J);
	const float tl = len3(t);
	if (tl > 10.0f)
		for (int k = 0; k < 3; k++)
			t[k] *= 10.0f / tl;
	for (int k = 0; k < 3; k++)
		c->L[k] += t[k] * scale;
}

float carsim_mass(const CarSim* c) {  // RigidBody +0x130, tonnes
	return c->info.mass;
}

// RigidBody +0x138 (or +0x178, the scaled Izz, while +0x124 / zDamp is set): the body-frame
// inverse inertia tensor DynamicCollisionBody::GetInertiaTensorInverse 0x800759c8 returns.
void carsim_inverse_inertia(const CarSim* c, float out[3][3]) {
	memcpy(out, c->zDamp ? c->invIz : c->invI, sizeof c->invI);
}

void carsim_rb_velocity(const CarSim* c, float out[3]) {  // RigidBody +0x8c (P / mass)
	memcpy(out, c->v, sizeof c->v);
}

void carsim_angular_velocity(const CarSim* c, float out[3]) {  // RigidBody +0xac, world
	memcpy(out, c->w, sizeof c->w);
}

// Car::IsMovementDoused 0x8002a178: the mover's DampingSuitability is 2 (parked by
// CheckDampingSuitability). CarCollisionBody::IsMoveable 0x80075a14 is its negation.
bool carsim_movement_doused(const CarSim* c) {
	return c->damping == 2;
}
