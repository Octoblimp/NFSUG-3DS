// psychodriver -- retail's PsychoDriver (Speed.elf 0x80063138..0x80069950). New for NFSUG-3DS
// (TASKS.md #62); see psychodriver.h.
//
// Not ported, with no effect here: the BeltMover / simple-mover movement indices (3, 4: a
// PhysicsMover car is index 1, GetMovementIndex 0x80063a4c), the damp-state-2 throttle (only a
// MellowMover reports it; PhysicsMover::GetDampState 0x800851a4 reads +0x78, which only its ctor
// sets, to 0), PidDerivativeTableDragRace (the same data and range as PidDerivativeTable) and the
// J-stop's friction boost (SetJStop's one caller, AIActionEndOfRace::CleanUp, passes false).
#include "psychodriver.h"

#include <math.h>
#include <string.h>

#define DEG_RAD 0.0174532924f  // DAT_8026e820

// ---- the tables (static init 0x80069268; data at 0x802b695c..0x802b6b44, 0x8026ebdc..) ----------

static const float kPidProportional[10] = {.328f, .22f, .148f, .115f, .09f, .074f, .057f, .049f, .043f, .04f};
static const float kPidDerivative[10] = {0.0f, .075829f, .075829f, .073826f, .060403f, .04698f, .04698f, .040268f, .040268f, .040268f};
static const float kPidIntegral[10] = {.21f, .244f, .267f, .29f, .305f, .321f, .328f, .336f, .341f, .344f};
static const float kPidSteerTo[10] = {8.0f, 12.0f, 17.0f, 25.0f, 33.0f, 39.0f, 45.8f, 49.4f, 53.1f, 55.9f};
static const float kThrottleSpeed[10] = {1.0f, .5f, .25f, .2f, .2f, .2f, .2f, .2f, .2f, .2f};
static const float kSteeringRange[10] = {45.0f, 30.0f, 20.0f, 12.0f, 8.0f, 6.0f, 4.5f, 4.2f, 4.1f, 4.0f};
static const float kSteeringSpeed[10] = {4.0f, 2.0f, 1.0f, .5f, .27f, .14f, .1f, .1f, .1f, .1f};
static const float kPropScale[2] = {1.0f, 1.2f};    // r13 - 0x78a0
static const float kDerivScale[2] = {1.0f, 2.0f};   // r13 - 0x7898
static const float kIntegScale[2] = {3.0f, 3.0f};   // r13 - 0x7890
static const float kSteerToScale[2] = {.9f, .9f};   // r13 - 0x7888
// By movement index (0x8026ebdc.., 0x802b6a4c..).
static const float kSteerP[7] = {.9f, 1.0f, .8f, .7f, .85f, .5f, 0.0f};
static const float kSteerI[7] = {.2f, 0.0f, .1f, 1.42f, .79f, 1.0f, 0.0f};
static const float kSteerD[7] = {.3f, .08f, .18f, 0.0f, .12f, 0.0f, 0.0f};
static const float kPAcc[7] = {.1f, .1f, .1f, .1f, .005f, .1f, .1f};
static const float kIAcc[7] = {.02f, .02f, .02f, .02f, .005f, .02f, .02f};
static const float kDAcc[7] = {.02f, .02f, .01f, .01f, .01f, .01f, .01f};
static const float kPDec[7] = {.1f, .1f, .1f, .1f, .005f, .1f, .1f};
static const float kIDec[7] = {.02f, .02f, .02f, .02f, 0.0f, .02f, .02f};
static const float kDDec[7] = {.02f, .02f, .01f, .01f, .008f, .01f, .01f};
// Graphs: vBodyBlendData (r13 - 0x5988), vHeadingBlendData (r13 - 0x5980).
static const float kBodyBlend[2][2] = {{10.0f * DEG_RAD, 0.3f}, {30.0f * DEG_RAD, 1.0f}};
static const float kHeadingBlend[2][2] = {{10.0f, 0.0f}, {20.0f, 1.0f}};

static float table10(const float* d, float x) {
	AiTable t;
	ai_table_init(&t, d, 10, 0.0f, 160.0f);
	return ai_table_value(&t, x);
}

static float table2(const float* d, float x) {
	AiTable t;
	ai_table_init(&t, d, 2, 0.0f, 3.0f);
	return ai_table_value(&t, x);
}

// ---- the car ------------------------------------------------------------------------------------

void pd_car_view(const CarSim* c, DtCar* out) {
	memcpy(out->pos, c->pos, sizeof out->pos);
	memcpy(out->vel, c->vel, sizeof out->vel);
	memcpy(out->fwd, c->R[0], sizeof out->fwd);
	out->speed = c->speed;
}

// Car::IsDriveWheel 0x8006c900.
static bool is_drive_wheel(const CarSim* c, int i) {
	if (c->info.split > 0.9f)
		return i >= 2;
	if (c->info.split >= 0.1f)
		return true;
	return i < 2;
}

// CarState::GetYaw 0x8006be80.
static float get_yaw(const CarSim* c) {
	if (c->fwd < 1.0f)
		return 0.0f;
	return ai_radian_wrap((uint16_t)(c->heading - ai_batan(c->vel[0], c->vel[1])));
}

// ---- PsychoDriver -------------------------------------------------------------------------------

// PsychoDriver::PsychoDriver(Car*) 0x80063194.
void pd_init(PsychoDriver* pd, CarSim* car, int carClass, int driverType) {
	memset(pd, 0, sizeof *pd);
	pd->car = car;
	pd->carClass = carClass;
	pd->driverType = driverType;
	dt_init(&pd->target);
	pd->gear = 1;
	pd->unk1b4 = 1;
	pd->steer = 0;
	pd->fwdRev = 1;
	pd->speedBool = true;
	pd->maxThrottle = 1.0f;
	ai_pid_init(&pd->steer0, 5, 5, 5, 30.0f);
	ai_pid_init(&pd->steer2, 5, 5, 5, 30.0f);
	ai_pid_init(&pd->steer1, 5, 5, 5, 30.0f);
	ai_pid_init(&pd->throttlePid, 4, 4, 4, 30.0f);
	ai_pid_init(&pd->slip, 4, 4, 4, 30.0f);
	pd->lastDesired = pd->desired;
	pd_zero_steering_memory(pd);
	pd_zero_throttle_memory(pd);
	pd->steerTo[0] = pd->steerTo[1] = 0.0f;
}

void pd_set_desired_speed(PsychoDriver* pd, float speed, float time, float p3, bool b) {
	pd->desired = speed;
	pd->desiredTime = time;
	pd->desiredP3 = p3;
	pd->speedBool = b;
}

void pd_set_target(PsychoDriver* pd, const DriveTarget* dt) {
	if (dt && dt->count >= 0 && dt->count < 21) {
		pd->target = *dt;
		dt_resample(&pd->target);
	}
}

void pd_set_steer_to_point(PsychoDriver* pd, const float p[2]) {
	pd->steerTo[0] = p[0];
	pd->steerTo[1] = p[1];
}

// CarController::SteerStraightAhead 0x8004c488: a point a metre ahead along the heading.
void pd_steer_straight_ahead(PsychoDriver* pd) {
	const CarSim* c = pd->car;
	const float p[2] = {c->pos[0] + ai_bcos(c->heading), c->pos[1] + ai_bsin(c->heading)};
	pd_set_steer_to_point(pd, p);
}

void pd_enable_start_line_state(PsychoDriver* pd) {
	pd->startLine = 1;
}

void pd_disable_start_line_state(PsychoDriver* pd) {
	pd->startLine = 0;
	pd_set_low_gear(pd);
}

void pd_set_low_gear(PsychoDriver* pd) {
	pd->gear = -1;
}

void pd_set_jstop(PsychoDriver* pd, bool on) {
	pd->jstop = on ? 1 : 0;
}

// GetSteeringError 0x8006379c: e0 the heading's error to the steer-to point, e1 the same blended
// toward the velocity's above 10 m/s, e2 the angle of the lateral offset from the target 5 m on.
static void get_steering_error(const PsychoDriver* pd, float* e0, float* e1, float* e2) {
	const CarSim* c = pd->car;
	const uint16_t a = ai_batan(pd->steerTo[0] - c->pos[0], pd->steerTo[1] - c->pos[1]);
	*e0 = ai_radian_wrap((uint16_t)(c->heading - a));
	const float hb = ai_graph_value(kHeadingBlend, 2, c->speed);
	if (hb <= 0.0f) {
		*e1 = *e0;
	} else {
		const float v = ai_radian_wrap((uint16_t)(ai_batan(c->vel[0], c->vel[1]) - a));
		*e1 = v * hb + *e0 * (1.0f - hb);
	}
	*e2 = ai_radian_wrap(ai_batan(5.0f, dt_get_lateral_offset(&pd->target, c->pos)));
}

void pd_zero_steering_memory(PsychoDriver* pd) {
	ai_pid_reset(&pd->steer0, 0.0f);
	ai_pid_reset(&pd->steer1, 0.0f);
}

void pd_clear_steering_memory(PsychoDriver* pd) {
	float e0, e1, e2;
	get_steering_error(pd, &e0, &e1, &e2);
	ai_pid_reset(&pd->steer0, e0);
	ai_pid_reset(&pd->steer2, e2);
	ai_pid_reset(&pd->steer1, e1);
}

void pd_zero_steering_derivative_memory(PsychoDriver* pd) {
	ai_pid_reset_derivative(&pd->steer0, 0.0f);
	ai_pid_reset_derivative(&pd->steer1, 0.0f);
}

void pd_clear_steering_derivative_memory(PsychoDriver* pd) {
	float e0, e1, e2;
	get_steering_error(pd, &e0, &e1, &e2);
	ai_pid_reset_derivative(&pd->steer0, e0);
	ai_pid_reset_derivative(&pd->steer2, e2);
	ai_pid_reset_derivative(&pd->steer1, e1);
}

void pd_zero_throttle_memory(PsychoDriver* pd) {
	ai_pid_reset(&pd->throttlePid, 0.0f);
}

void pd_clear_throttle_memory(PsychoDriver* pd) {
	ai_pid_reset(&pd->throttlePid, fabsf(pd->desired) - pd->car->speed);
}

// GetMovementIndex 0x80063a4c: a PhysicsMover car (Car +0x28 == 1) is index 1.
static int get_movement_index(const PsychoDriver* pd) {
	(void)pd;
	return 1;
}

// SteerStraightVector3D 0x800599e8 / SteerStraightVelocity3D 0x80059aa0 (CarController).
static void steer_straight_vector(const CarSim* c, float d, float out[3]) {
	const float k = 5.0f - d < 0.0f ? d : 5.0f;
	out[0] = c->pos[0] + ai_bcos(c->heading) * k;
	out[1] = c->pos[1] + ai_bsin(c->heading) * k;
	out[2] = c->pos[2];
}

static void steer_straight_velocity(const CarSim* c, float d, float out[3]) {
	const float k = 5.0f - d < 0.0f ? d : 5.0f;
	float v[3];
	ai_normalize3_len(v, c->vel, k);
	out[0] = c->pos[0] + v[0];
	out[1] = c->pos[1] + v[1];
	out[2] = c->pos[2] + v[2];
}

// CalcSteerToPoint 0x800648cc.
static void calc_steer_to_point(PsychoDriver* pd) {
	const CarSim* c = pd->car;
	// Movement indices 3 / 4 (seconds ahead, minimum distance): not this car's.
	const float d = table10(kPidSteerTo, c->fwd) * table2(kSteerToScale, (float)pd->carClass);
	float p[3];
	if (pd->target.count < 2) {
		if (5.0f <= c->fwd)  // DAT_8026e864
			steer_straight_velocity(c, d, p);
		else
			steer_straight_vector(c, d, p);
	} else {
		DtCar view;
		pd_car_view(c, &view);
		dt_interpolate_point(&pd->target, d, &view, p);
	}
	pd->steerTo[0] = p[0];
	pd->steerTo[1] = p[1];
}

// RecordWheelSlip 0x80063ab0: the wheels' slip past +-4, signed with the travel.
static void record_wheel_slip(PsychoDriver* pd, float dt) {
	const CarSim* c = pd->car;
	float sum = 0.0f;
	for (int i = 0; i < 4; i++) {
		const float s = c->wheel[i].sndSlip[0];  // Car +0x370 + i x 8
		float k = s;
		if (k - -4.0f < 0.0f)
			k = -4.0f;
		if (4.0f - k < 0.0f)
			k = 4.0f;
		if (s != k)
			sum = sum + s;
	}
	if (c->fwd < 0.0f)
		sum = -sum;
	ai_pid_record(&pd->slip, sum, dt, false, false);
}

// PORT (#108): the derivative the steering damps on, averaged over the time retail's five samples
// cover. Retail records a PidError once a 60 Hz tick, so its Average of five spans 1/12 s; the port
// records once a drawn frame (20..30 a second), where five span 0.17..0.25 s. That lag on the
// damping rocked the racers side to side on straights (NFSU2-3DS #550 measured it). The newest
// samples that fit PD_DERIV_SEC are averaged instead, at least one.
#define PD_DERIV_SEC (5.0f / 60.0f)
static float deriv_recent(const AiAverage* a, float dt) {
	if (a->count == 0)
		return 0.0f;
	int n = dt > 0.0f ? (int)(PD_DERIV_SEC / dt + 0.5f) : a->count;
	if (n < 1)
		n = 1;
	if (n > a->count)
		n = a->count;
	float sum = 0.0f;
	for (int i = 0, j = a->idx; i < n; i++) {
		j = j > 0 ? j - 1 : a->n - 1;
		sum += a->data[j];
	}
	return sum / (float)n;
}

// TractionControlAllowed 0x80064f38.
static bool traction_control_allowed(const PsychoDriver* pd, const PsychoWorld* w) {
	if (pd->startLine != 0 || pd->driverType == 3)
		return false;
	return 10.0f < w->raceSeconds && w->racing;
}

// CalcThrottleAndBrake 0x80064a18.
static void calc_throttle_and_brake(PsychoDriver* pd, const PsychoWorld* w, float* thr, float* brk, int idx) {
	const CarSim* c = pd->car;
	if (pd->jstop != 0 || 5.0f <= fabsf(pd->desired)) {
		const AiPid* tp = &pd->throttlePid;
		const float I = ai_pid_integral(tp);
		float D = tp->deriv.avg;
		if (D - -2.0f < 0.0f)  // r13 - 0x7878
			D = -2.0f;
		if (2.0f - D < 0.0f)
			D = 2.0f;
		float pg, ig, dg, lo, hi;
		if (fabsf(pd->desired) + 2.0f <= c->speed) {
			dg = kDDec[idx];
			pg = kPDec[idx];
			lo = -1.0f;  // -fPsychoMaxBrake (r13 - 0x78b4)
			ig = kIDec[idx];
			hi = 0.0f;
		} else {
			pg = kPAcc[idx];
			dg = kDAcc[idx];
			ig = kIAcc[idx];
			lo = 0.0f;
			hi = pd->maxThrottle;
		}
		float u = I * ig + tp->p * pg + D * dg;
		const float ts = table10(kThrottleSpeed, fabsf(c->speed));
		if (u - -ts < 0.0f)
			u = -ts;
		if (ts - u < 0.0f)
			u = ts;
		float cmd = (pd->throttle - pd->brake) + u;
		if (cmd - lo < 0.0f)
			cmd = lo;
		if (hi - cmd < 0.0f)
			cmd = hi;
		const bool tc = traction_control_allowed(pd, w);
		float lim = 0.0f;
		if (tc) {
			const AiPid* sp = &pd->slip;
			const float sI = ai_pid_integral(sp);
			float wi = -.02f, wp = -.2f, wd = -.005f;  // DAT_8026e898 / e894 / e89c
			if (cmd < 0.0f) {
				wi = .02f;  // DAT_8026e88c
				wp = .02f;
				wd = .005f;  // DAT_8026e890
			}
			lim = sp->deriv.avg * wd + sI * wi + sp->p * wp + 1.0f;
		}
		if (0.0f <= cmd) {
			float t = cmd;
			if (tc) {
				t = lim;
				if (cmd - lim < 0.0f)
					t = cmd;
			}
			*thr = t;
			*brk = 0.0f;
		} else {
			cmd = -cmd;
			float b = cmd;
			if (tc) {
				b = lim;
				if (cmd - lim < 0.0f)
					b = cmd;
			}
			*thr = 0.0f;
			*brk = b;
		}
	} else {
		const float want = fabsf(pd->desired);
		if (1.0f < fabsf(want - c->speed)) {
			if (want <= c->speed) {
				*thr = 0.0f;
				*brk = 1.0f;
			} else {
				*thr = 1.0f;
				*brk = 0.0f;
			}
		} else {
			*thr = 0.0f;
			*brk = 0.0f;
		}
	}
	// A PhysicsMover car whose engine is hot (Engine +0x8c at least 0.7, r13 - 0x7768): no throttle
	// (0x8026e878), and a burn stops (StopNitrous, then the controller's JustStoppedNitrous,
	// vtable +0x108).
	if (w->physicsMover && carsim_engine_heat(pd->car) >= 0.7f) {
		*thr = 0.0f;
		if (carsim_nitrous_on(pd->car)) {
			carsim_stop_nitrous(pd->car);
			if (w->nosStopped)
				*w->nosStopped = w->tick;
		}
	}
	float t = *thr;
	if (t - 0.0f < 0.0f)
		t = 0.0f;
	if (pd->maxThrottle - t < 0.0f)
		t = pd->maxThrottle;
	*thr = t;
	float b = *brk;
	if (b - 0.0f < 0.0f)
		b = 0.0f;
	if (1.0f - b < 0.0f)
		b = 1.0f;
	*brk = b;
}

// PsychoDriver::Drive 0x80063b50.
void pd_drive(PsychoDriver* pd, const PsychoWorld* w, float dt) {
	CarSim* c = pd->car;
	float steerDeg = (float)(uint16_t)pd->steer * 0.00549316406f;  // DAT_8026e7ec
	float dtc = dt;
	if (dt - 1e-4f < 0.0f)
		dtc = 1e-4f;
	float thr = 0.0f, brk = 0.0f;
	float spd = c->speed;
	if (steerDeg > 180.0f)
		steerDeg = steerDeg - 360.0f;
	if (c->fwd < 0.0f)
		spd = -spd;
	bool frontGround = false, driveGround = false;
	calc_steer_to_point(pd);
	for (int i = 0; i < 4; i++) {
		if (c->wheel[i].onGround) {
			if (i < 2)
				frontGround = true;
			if (is_drive_wheel(c, i))
				driveGround = true;
		}
	}
	int idx = get_movement_index(pd);
	const bool fixedMover = idx == 3 || idx == 4;  // bVar9
	pd->collTimer = pd->collTimer - dt;
	if (0.0f < pd->collTimer)
		idx = 5;
	if (pd->jstop != 0)
		idx = 6;
	float e0, e1, e2;
	get_steering_error(pd, &e0, &e1, &e2);
	// TakeCareOfSteeringActionsToPerform 0x80064788.
	if (pd->pending == 1) {
		pd_clear_steering_memory(pd);
		pd->pending = 0;
	} else if (pd->pending == 2) {
		pd_clear_steering_derivative_memory(pd);
		pd->pending = 0;
	}
	float steer;
	if (frontGround) {
		const bool rst = pd->pending == 4;
		ai_pid_record(&pd->steer0, e0, dt, rst, false);
		ai_pid_record(&pd->steer2, e2, dt, rst, false);
		ai_pid_record(&pd->steer1, e1, dt, rst, false);
		if (rst)
			pd->pending = 0;
		const float blend = ai_graph_value(kBodyBlend, 2, fabsf(pd->steer0.p - pd->steer1.p));
		const float ib = 1.0f - blend;
		float I = blend * ai_pid_integral(&pd->steer0) + ib * ai_pid_integral(&pd->steer1);
		float D = blend * deriv_recent(&pd->steer0.deriv, dt) + ib * deriv_recent(&pd->steer1.deriv, dt);
		const float im = 6.0f * DEG_RAD;  // r13 - 0x5978
		if (I - -im < 0.0f)
			I = -im;
		if (D - -1.0f < 0.0f)
			D = -1.0f;
		if (im - I < 0.0f)
			I = im;
		if (1.0f - D < 0.0f)
			D = 1.0f;
		float pw, iw, dw;
		if (fixedMover || idx == 5) {
			pw = kSteerP[idx];
			iw = kSteerI[idx];
			dw = kSteerD[idx];
		} else {
			// (A drag race's racers read PidDerivativeTableDragRace: the same table.)
			const float s = c->speed;
			pw = table10(kPidProportional, s) * table2(kPropScale, (float)pd->carClass);
			dw = table10(kPidDerivative, s) * table2(kDerivScale, (float)pd->carClass);
			iw = table10(kPidIntegral, s) * table2(kIntegScale, (float)pd->carClass);
		}
		const float perr = -(blend * pd->steer0.p + ib * pd->steer1.p);
		steer = (perr * pw - D * dw) - I * iw;
		// A PhysicsMover car with a wall collision in the last 0.2 s harder than 10 (Collision +0x48,
		// DAT_8026e810 / e814): the error x 100 (DAT_8026e818).
		if (w->physicsMover && w->wallHit)
			steer = perr * 100.0f;
	} else {
		const float lim = 5.0f * DEG_RAD;
		steer = -get_yaw(c);
		if (steer - -lim < 0.0f)
			steer = -lim;
		if (lim - steer < 0.0f)
			steer = lim;
	}
	const float smax = 45.0f * DEG_RAD;
	if (steer - -smax < 0.0f)
		steer = -smax;
	if (smax - steer < 0.0f)
		steer = smax;
	// TakeCareOfThrottleBrakeActionsToPerform 0x8006480c.
	if (pd->pending == 3) {
		pd_clear_throttle_memory(pd);
		pd->pending = 0;
	}
	ai_pid_record(&pd->throttlePid, fabsf(pd->desired) - c->speed, dt, false, false);
	record_wheel_slip(pd, dt);
	int calcTB = pd->jstop;
	int gear = -1;
	if (driveGround) {
		if (2.0f <= fabsf(pd->desired)) {
			if (pd->desired <= 0.0f) {
				if (spd <= 7.0f) {
					if (spd < 2.0f)
						pd->fwdRev = 1;
				} else {
					pd->fwdRev = 0;
				}
				if (pd->fwdRev == 0) {
					gear = -1;
					pd_zero_throttle_memory(pd);
					brk = 0.9f;
					thr = 0.0f;
				} else {
					steer = -steer;
					calcTB = 1;
					gear = 0;
				}
			} else {
				if (-7.0f <= spd) {
					if (-2.0f < spd)
						pd->fwdRev = 1;
				} else {
					pd->fwdRev = 0;
				}
				if (pd->fwdRev == 0) {
					steer = -steer;
					gear = -1;
					pd_zero_throttle_memory(pd);
					thr = 0.0f;
					brk = 0.9f;
				} else {
					gear = -1;
					calcTB = 1;
				}
			}
		} else {
			gear = -1;
			thr = 0.0f;
			brk = 1.0f;
		}
	} else {
		gear = -1;
		brk = 0.0f;
		thr = 0.0f;
		pd_zero_throttle_memory(pd);
	}
	if (calcTB != 0)
		calc_throttle_and_brake(pd, w, &thr, &brk, idx);
	float range = 45.0f;
	if (fixedMover) {
		range = table10(kSteeringRange, spd);
		if (range - 0.0f < 0.0f)
			range = 0.0f;
		if (45.0f - range < 0.0f)
			range = 45.0f;
	}
	const float cur = steerDeg / range;
	float tgt = steer / (range * DEG_RAD);
	if (fixedMover) {
		if (tgt - -1.0f < 0.0f)
			tgt = -1.0f;
		if (1.0f - tgt < 0.0f)
			tgt = 1.0f;
	}
	float rate = table10(kSteeringSpeed, spd) * 4.0f;
	if ((0.0f < cur && tgt < cur) || (cur < 0.0f && cur < tgt))
		rate = rate + rate;
	const float step = rate * dtc;
	float delta = tgt - cur;
	if ((tgt - cur) - -step < 0.0f)
		delta = -step;
	if (step - delta < 0.0f)
		delta = step;
	float out = (cur + delta) * range;
	// fixedMover: out x the car's steering control (Car +0x20 +0x270); not this car's.
	float t = pd->desiredTime - dt;
	pd->desiredTime = t;
	if (t - 0.0f < 0.0f)
		t = 0.0f;
	pd->desiredTime = t;
	if (pd->startLine == 0) {
		if (!pd->speedBool) {
			pd->throttle = 0.0f;
			pd->brake = 0.0f;
		} else {
			pd->throttle = thr;
			pd->brake = brk;
		}
	} else {
		gear = 1;
		pd->brake = 1.0f;
		// The rev amount from the skill's row (DifficultyInfo +0x3c / +0x38) and
		// GetOptimalShiftUpRPM is passed in but unused: DoStartLineThrottlePlay 0x80065144.
		pd->throttle = 1.0f;
	}
	// NFSUG-3DS: 0x8006458c..0x80064624: a burn (IsNitrousOn) sets +0x208, which holds the throttle
	// at +0x1d4 and the brake off while the desired speed is not falling (+0x1d8 >= last frame's
	// +0x20c); it lets go once it falls, or in a drag race.
	if (carsim_nitrous_on(pd->car))
		pd->nitrous = 1;
	if (pd->nitrous) {
		if (!w->drag && pd->desired >= pd->lastDesired) {
			pd->throttle = pd->maxThrottle;
			pd->brake = 0.0f;  // DAT_8026e7e4
		} else {
			pd->nitrous = 0;
		}
	}
	pd->ebrakeTimer = pd->ebrakeTimer - dt;
	pd->lastDesired = pd->desired;
	if (pd->ebrakeTimer <= 0.0f || fabsf(spd) <= 8.94054508f) {
		pd->ebrake = 0.0f;
	} else {
		pd->brake = 0.0f;
		pd->ebrake = 1.0f;
		pd->throttle = 0.0f;
	}
	pd->gear = gear;
	const int iv = (int)(out * 65536.0f);
	pd->steer = (int16_t)(iv / 360);
	if (pd->jstop != 0) {
		pd->brake = 1.0f;
		pd->ebrake = 1.0f;
		pd->throttle = 0.0f;
		// (Car::SetFrictionBoost(1.4): the J-stop is never set.)
	}
	if (c->distance <= 2.0f)  // Car +0x3b4 <= r13 - 0x7848
		pd->steer = 0;
}

void pd_apply(const PsychoDriver* pd) {
	CarSim* c = pd->car;
	c->steerU16 = (u16)pd->steer;
	c->drvThr = c->idle ? 0.0f : pd->throttle;  // PORT (#104): carsim_set_idle -- no revving before the countdown
	c->drvBrake = pd->brake;
	c->drvEBrake = pd->ebrake;
	c->drvDesired = pd->gear;
}
