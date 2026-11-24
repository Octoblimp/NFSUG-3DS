// aidriver -- retail's AIDriver / AICarController / CarController, the WinRoadRace goal, its
// actions and DrivingInformation / DrivingChoice (Speed.elf; addresses per function). New for
// NFSUG-3DS (TASKS.md #62); see aidriver.h and docs/retail_ai.md.
//
// The cars around come from the Avoidables (Avoidable.cpp) through the NearbyAvoidableList; on it
// sit DrivingChoice's sides of an avoidable, the CollisionPredictor, DriveTarget::EstimateScore
// and the Pass, Block and Draft actions.
//
// The traffic cars' TrafficController (0x8018e84c..0x8018fc50), its BeTrafficCar and
// BeAmbientTrafficCar (cross traffic) goals and the DriveTrafficLane / AvoidAvoidableAsTraffic
// actions run on the same DrivingInformation (an AiCar with `traffic` set; the section "traffic"
// below, docs/retail_traffic.md).
//
// Not yet (each marked where it is called): AvoidAvoidable (MakeNewChoice / TryChoice),
// AvoidCrossTraffic and PullOver, IJustGotHit (collision records), DecideBoostFactor's
// catch-up, PickRouteToAvoidAnimation (type-9 signposts), chasing a target car, reset zones, the
// BeltMover, collision classifications, drag races and traffic intersections. AvoidCrossTraffic
// is the racers' action against the ambient cross traffic.
#include "aidriver.h"

#include <math.h>
#include <string.h>

#include "aiutil.h"
#include "brandom.h"

#define AI_CAR_TYPE_RACER 3  // Car +0x24: 3 an AI racer (1 human, 4 traffic)

static void controller_think(AiCar* a, float dt);
static void find_where_i_am(AiCar* a, bool anyBounds);

// ---- small helpers --------------------------------------------------------------------------------

// (float)(int)(now - then) x 0.00025: retail's tick differences in seconds.
static float secs_since(const AiWorld* w, uint32_t then) {
	return (float)(int32_t)(w->tick - then) * 0.00025f;
}

static bool race_started(const AiWorld* w) {
	return w->raceStartTick != 0 && w->raceStartTick != 0x7fffffffu;
}

// CarController vtable +0x8c, GetDirectionWithRespectToTrack: the race direction for an AI racer,
// SetDirection's for a traffic car (TrafficController 0x8018fc08, +0x4c4).
static int ctrl_dir(const AiCar* a) {
	return a->traffic ? a->trafficDir : a->world->direction;
}

// Timer::CountDown(float) 0x801933b4: a tick count (0 / 0x7fffffff: not running) less dt x
// 4000, stopped at 0; true while still running.
static bool timer_running(int t) {
	return t != 0 && t != 0x7fffffff;
}

static bool timer_count_down(int* t, float dt) {
	if (timer_running(*t)) {
		const int v = *t - (int)(dt * 4000.0f);
		*t = v < 0 ? 0 : v;
	}
	return timer_running(*t);
}

// TheDifficultyInfo reads (0x8030740c; per-skill rows of 0x54 bytes at +0x380..).
static float diff_float(const AiWorld* w, int off, float def) {
	if (!w->difficulty)
		return def;
	float f;
	memcpy(&f, w->difficulty + off, sizeof f);
	return f;
}

static int diff_int(const AiWorld* w, int off, int def) {
	if (!w->difficulty)
		return def;
	int32_t v;
	memcpy(&v, w->difficulty + off, sizeof v);
	return v;
}

static int diff_byte(const AiWorld* w, int off) {
	return w->difficulty ? w->difficulty[off] : 0;
}

static bool loc_clear(const DrivingLocation* l) {  // DrivingLocation::IsClear 0x801ae9b8
	return l->route == NULL || l->point == NULL;
}

static void loc_clear_set(DrivingLocation* l) {
	l->route = NULL;
	l->point = NULL;
	l->line = -1;
}

static int signpost_index(const Signpost* sp) {  // (sp - SignpostArray) >> 5 & 0xff
	return (int)(sp - tr_manager()->signposts) & 0xff;
}

static void car_view(const AiCar* a, DtCar* out) {
	pd_car_view(a->car, out);
}

// The car's lateral offset from a route point (dx * fwd.y - dy * fwd.x), as the controllers
// inline it.
static float point_l(const TrackRoutePoint* pt, const float p[2]) {
	return (p[0] - pt->pos[0]) * pt->fwd[1] - (p[1] - pt->pos[1]) * pt->fwd[0];
}

static float point_oob(const TrackRoutePoint* pt, float l) {
	return l <= 0.0f ? -(l + pt->widthLeft) : l - pt->widthRight;
}

// AICarController::GetAmountOutOfBounds 0x8004ac80.
static float controller_oob(const AiCar* a) {
	if (loc_clear(&a->loc))
		return 0.0f;
	return point_oob(a->loc.point, point_l(a->loc.point, a->car->pos));
}

// Race::GracePeriodIsActive 0x80037754 (road race): 12 s after the start, less for cars
// numbered 101..149.
static bool grace_period_active(const AiCar* a) {
	const AiWorld* w = a->world;
	float grace = 12.0f;  // r13 - 0x7a4c
	if ((unsigned)(a->carNumber - 0x65) <= 0x30)
		grace = (float)(100 - a->carNumber) * 0.5f + grace;  // r13 - 0x7a48
	return secs_since(w, w->raceStartTick) <= grace;
}

// CarController::CalculateLookaheadDistance 0x8005bb8c with AIDriver::GetLookaheadTime 0x800681cc
// (max(r13 - 0x78ec = 3, r13 - 0x78f0 = 2, DAT_8026ea80 = 2) = 3): max(speed x 3, 50).
// A traffic car's GetLookaheadTime 0x8018eae0 is 4 (DAT_80286ef8): max(speed x 4, 50).
static float lookahead_distance(const AiCar* a) {
	float t = a->traffic ? 4.0f : 3.0f;
	if (t - 2.0f < 0.0f)
		t = 2.0f;
	if (t - 2.0f < 0.0f)
		t = 2.0f;
	const float d = a->car->speed * t;
	return d - 50.0f < 0.0f ? 50.0f : d;  // r13 - 0x78d0
}

// ---- sticky signpost decisions (CarController) --------------------------------------------------

// ClearStickyDecisions 0x8005be50.
static void clear_sticky_decisions(AiCar* a) {
	for (int i = 0; i < 8; i++)
		a->sticky[i] &= 0x7fffffffu;
}

// GetStickyIndex 0x8005be08: the first free entry, -1 none.
static int get_sticky_index(const AiCar* a) {
	for (int i = 0; i < 8; i++)
		if (!(a->sticky[i] & 0x80000000u))
			return i;
	return -1;
}

// DoStickyDecisions 0x8005bd4c: forget a decision 10 m behind the car.
static void do_sticky_decisions(AiCar* a, int dir) {
	const Signpost* sps = tr_manager()->signposts;
	for (int i = 0; i < 8; i++) {
		if (!(a->sticky[i] & 0x80000000u))
			continue;
		float d = tp_compare_distances(sps[(a->sticky[i] >> 22) & 0xff].dist, a->coord.dist);
		if (dir != a->world->direction)
			d = -d;
		if (d < -10.0f)  // DAT_8026df98
			a->sticky[i] &= 0x7fffffffu;
	}
}

// TrafficController::WantToTakeSignpost 0x8018f7f0: by +0xc (2 yes, 4 half the time).
static bool traffic_want_to_take_signpost(AiCar* a, const Signpost* sp) {
	if (sp->unkc == 2)
		return true;
	if (sp->unkc == 5 || sp->unkc == 7 || sp->unkc != 4)
		return false;
	return b_random_float_seeded(1.0f, &a->world->seed) < 0.5f;  // World::Random(DAT_80286f30), 0x80286f34
}

// AIDriver::WantToTakeSignpost 0x800686c0.
static bool want_to_take_signpost(AiCar* a, const Signpost* sp) {
	AiWorld* w = a->world;
	if (a->traffic)
		return traffic_want_to_take_signpost(a, sp);
	// Type 8 is taken by human drivers only.
	if (sp->type == 2)
		return true;
	if (sp->type == 5 || sp->type == 7)
		return false;
	if (sp->type == 9) {
		// AIActionPickRouteToAvoidAnimation::CanThisCarBeatThisAnimation ^ 1: not yet (animations);
		// taken as beatable, so not taken.
		return false;
	}
	if (sp->unke[1] != 0)  // +0xf
		return false;
	// RaceParameters +0xb8 == 0xffff: the grace period gates it (the timed branch: not yet).
	if (grace_period_active(a))
		return false;
	// AICarController::MadeDecisionToChaseTargetCar: not yet (no target cars).
	if (sp->type != 4) {
		int s = a->skill > 0 ? a->skill : 0;
		if (s > 9)
			s = 9;
		const float r = b_random_float_seeded(1.0f, &w->seed);  // World::Random(DAT_8026eae4 = 1)
		int u = 0;
		if (r <= diff_float(w, 0x380 + s * 0x54, 0.0f))
			u = 2;
		else if (r <= diff_float(w, 0x384 + s * 0x54, 0.0f))
			u = 1;
		else if (r <= diff_float(w, 0x388 + s * 0x54, 0.0f))
			u = 3;
		if (u == 2)
			return sp->type == 1;
		if (u > 2)
			return false;
		return sp->type == 0;
	}
	return b_random_float_seeded(1.0f, &w->seed) < 0.5f;  // DAT_8026eae8
}

// AIDriver::DealWithTakingFutureSignpost 0x80068954.
static void deal_with_taking_future_signpost(AiCar* a, const Signpost* sp) {
	if (a->traffic)
		return;  // TrafficController 0x8018f860: nothing
	if (sp->unk8 == 2)
		a->signpostChosen = signpost_index(sp);
}

// AIDriver::JustCrossedSignpost 0x80068974.
static void just_crossed_signpost(AiCar* a, const Signpost* sp) {
	if (!sp || a->traffic)
		return;  // NFSUG-3DS: WhichSignpostWasTaken may find none; TrafficController 0x8018f864: nothing
	if (sp->unk8 == 1)
		a->crossedTimer = 10000;
	if (signpost_index(sp) == a->signpostChosen)
		a->signpostChosen = -1;
}

// CarController::SignPostDecision 0x8005bbe0 (FuturePoints::AdvancePoint asks it at each fork).
static bool sign_post_decision(void* user, const Signpost* sp) {
	AiCar* a = user;
	const int idx = signpost_index(sp);
	if ((ctrl_dir(a) == 1) != (sp->backwards == 1) || sp->type == 3)
		return false;
	for (int i = 0; i < 8; i++) {
		const uint32_t v = a->sticky[i];
		if ((v & 0x80000000u) && (int)((v >> 22) & 0xff) == idx)
			return (v & 0x40000000u) != 0;
	}
	const bool r = want_to_take_signpost(a, sp);
	if (r)
		deal_with_taking_future_signpost(a, sp);
	if (sp->type != 9) {
		const int k = get_sticky_index(a);
		// NFSUG-3DS: with all 8 in use retail dumps them (debug) and writes entry -1 (the word
		// before the array); the decision is not stored here.
		if (k >= 0)
			a->sticky[k] = (uint32_t)idx << 22 | (uint32_t)(r & 1) << 30 | (a->sticky[k] & 0x803fffffu) | 0x80000000u;
	}
	return r;
}

// ---- DrivingInformation ---------------------------------------------------------------------------

static void fp_car(AiCar* a, FpCar* fc) {
	fc->carClass = a->carClass;
	fc->pos[0] = a->car->pos[0];
	fc->pos[1] = a->car->pos[1];
	fc->lookahead = lookahead_distance(a);
	fc->keepBehind = !a->traffic;  // AIDriver::KeepFuturePointsBehindMe 0x80069940 (1); TrafficController's
	                               // 0x8018fc40 (0)
	fc->decide = sign_post_decision;
	fc->user = a;
}

// DrivingChoice::SetChoice(DrivingChoiceType, Avoidable*, bool, float) 0x8005ee10: type 1 takes no
// avoidable, types 2 and 3 need one, 0 clears (Clear 0x8025f504); anything else is ignored.
static void choice_set(AiChoice* c, int type, const AiAvoidable* av, bool wide, float offset) {
	bool ok;
	if (type == 1) {
		ok = av == NULL;
	} else if (type == 2 || type == 3) {
		ok = av != NULL;
	} else {
		if (type == 0) {
			c->type = 0;
			c->av = NULL;
			c->wide = false;
			c->offset = 0.0f;  // DAT_8026e1f4
		}
		return;
	}
	if (!ok)
		return;
	c->offset = offset;
	c->type = type;
	c->av = av;
	c->wide = wide;
}

static bool choice_is_side(int type) {  // DrivingChoiceTypeIsSideOfAvoidable 0x8025f560
	return type == 2 || type == 3;
}

// SetChoice(DrivingLocation*, float) 0x8025f524 (with 0).
static void set_choice_driving_location(AiChoice* c) {
	choice_set(c, 1, NULL, false, 0.0f);
}

// DrivingInformation::Clear 0x8004dd94.
static void di_clear(AiCar* a) {
	a->nearCount = 0;  // NearbyAvoidableList::Clear 0x8025f598
	a->myIndex = -1;
	fp_clear(&a->fp);
	loc_clear_set(&a->loc);
	choice_set(&a->choice, 0, NULL, false, 0.0f);  // DAT_8026d00c
}

// ---- Avoidables (Avoidable.cpp 0x80182438..0x80182b28) -----------------------------------------

// The lengths as bWare takes them: 0 at or under 5e-11 squared (0x2e5be6ff).
static float vlen3(const float v[3]) {
	const float s = v[2] * v[2] + v[0] * v[0] + v[1] * v[1];
	return 5e-11f < s ? sqrtf(s) : 0.0f;
}

static float vlen2(float x, float y) {
	const float s = x * x + y * y;
	return 5e-11f < s ? sqrtf(s) : 0.0f;
}

// bNormalize(bVector2*, const bVector2*, float): `v` at length `len`.
static void normlen2(float out[2], const float v[2], float len) {
	ai_normalize2(out, v);
	out[0] *= len;
	out[1] *= len;
}

static uint16_t av_heading(const AiAvoidable* av) {  // bATan of its rotation's forward row
	return ai_batan(av->car->R[0][0], av->car->R[0][1]);
}

static bool av_is_player(const AiAvoidable* av) {  // IsPlayerCar 0x8018281c
	return av->driver == AI_DRIVER_HUMAN;
}

static bool av_is_ai_racer(const AiAvoidable* av) {  // IsAIRaceCar 0x80182864
	return av->driver == AI_DRIVER_RACER;
}

static bool av_is_race_car(const AiAvoidable* av) {  // IsRaceCar 0x801828ac
	return av_is_player(av) || av_is_ai_racer(av);
}

// IsTrafficCar 0x801828dc (DriverInfo +4 == 3; its WorldObject +0x24 == 6: a car, always here).
static bool av_is_traffic(const AiAvoidable* av) {
	return av->driver == AI_DRIVER_TRAFFIC;
}

// The action an avoidable's controller runs (AICarController +0x3f8 -> +0x1e4, 0x14 none).
static int av_action_type(const AiAvoidable* av) {
	if (!av->ai || !av->ai->haveAction)
		return AI_ACTION_CHOOSE;
	return av->ai->action.type;
}

// Car::GetForwardAcceleration 0x80028f40: the acceleration along the forward row.
static float car_forward_accel(const CarSim* c) {
	return c->accel[1] * c->R[0][1] + c->accel[0] * c->R[0][0] + c->accel[2] * c->R[0][2];
}

// Avoidable::GetForwardAcceleration 0x80182704 over CalculateForwardAcceleration 0x80028e5c: the
// acceleration along the velocity, its length below 0.1 m/s (DAT_8026a408).
static float av_forward_accel(const AiAvoidable* av) {
	const float* v = av->car->vel;
	const float* acc = av->car->accel;
	if (0.1f <= vlen3(v)) {
		float n[3];
		ai_normalize3(n, v);
		return n[2] * acc[2] + n[0] * acc[0] + n[1] * acc[1];
	}
	return vlen3(acc);
}

// Avoidable::CalculateLookaheadDistance 0x801829ac: its controller's, else max(2 |v|, 50).
static float av_lookahead(const AiAvoidable* av) {
	if (av->ai)
		return lookahead_distance(av->ai);
	const float d = vlen3(av->car->vel) * 2.0f;
	return d - 50.0f < 0.0f ? 50.0f : d;  // r13 - 0x78d0
}

// StraightLinePredict(DriveTarget*, float, bVector3*, bVector3*, unsigned short) 0x80059e0c: one
// point `lookahead` along the velocity (the heading below 1 m/s).
static void straight_line_predict(DriveTarget* dt, float lookahead, const float vel[3], const float pos[3],
                                  uint16_t heading) {
	float d[3];
	if (1.0f <= vlen3(vel)) {  // DAT_8026de40
		ai_normalize3(d, vel);
	} else {
		d[0] = ai_bcos(heading);
		d[1] = ai_bsin(heading);
		d[2] = 0.0f;
	}
	const float p[3] = {pos[0] + d[0] * lookahead, pos[1] + d[1] * lookahead, pos[2] + d[2] * lookahead};
	dt_clear(dt, 0.0f, NULL);
	dt_add_point(dt, p, -1, -1, -1, false, NULL);
}

void ai_avoidable_init(AiAvoidable* av, const CarSim* car, const AiCar* ai, int driver, const float bbMin[3],
                       const float bbMax[3], const float* trackDist) {
	// Avoidable::Avoidable 0x80182484 (the list link: ai_world_add_avoidable).
	memset(av, 0, sizeof *av);
	dt_init(&av->dt);
	av->car = car;
	av->ai = ai;
	av->driver = driver;
	av->trackDist = trackDist;
	if (bbMin && bbMax) {
		memcpy(av->bbMin, bbMin, sizeof av->bbMin);
		memcpy(av->bbMax, bbMax, sizeof av->bbMax);
	} else {
		// PORT: no collision body given: the wheels' footprint, 0.9 m longer at each end and 0.1 m
		// wider at each side, 1.3 m tall.
		float x = 0.0f, y = 0.0f;
		for (int i = 0; i < 4; i++) {
			if (fabsf(car->wheel[i].pos[0]) > x)
				x = fabsf(car->wheel[i].pos[0]);
			if (fabsf(car->wheel[i].pos[1]) > y)
				y = fabsf(car->wheel[i].pos[1]);
		}
		av->bbMin[0] = -x - 0.9f;
		av->bbMin[1] = -y - 0.1f;
		av->bbMin[2] = 0.0f;
		av->bbMax[0] = x + 0.9f;
		av->bbMax[1] = y + 0.1f;
		av->bbMax[2] = 1.3f;
	}
}

bool ai_world_add_avoidable(AiWorld* w, AiAvoidable* av) {
	for (int i = 0; i < w->numAvoidables; i++)
		if (w->avoidables[i] == av)
			return true;
	if (w->numAvoidables >= AI_MAX_AVOIDABLES)
		return false;
	w->avoidables[w->numAvoidables++] = av;
	return true;
}

void ai_avoidables_update(AiWorld* w) {
	// AvoidableUpdate 0x80182438 over Avoidable::Update 0x80182590 (a car's; Car +0x24 3/2/4 has a
	// controller).
	for (int i = 0; i < w->numAvoidables; i++) {
		AiAvoidable* av = w->avoidables[i];
		if (av->ai)
			av->dt = av->ai->pd.target;  // Car +0x30: its CarDriver's DriveTarget
		else  // StraightLinePredict(DriveTarget*, Avoidable*) 0x80059d74
			straight_line_predict(&av->dt, av_lookahead(av), av->car->vel, av->car->pos, av_heading(av));
	}
}

// ---- NearbyAvoidableList (0x80182b28..0x80183758) ----------------------------------------------

// NearbyAvoidable::GetL 0x80182b28: its offset from a driving line (the class line's slot) or a
// traffic lane.
static float near_get_l(const AiNearby* e, int line) {
	if (tr_is_forwards_driving_line(line))
		return e->L;
	if (tr_is_forwards_traffic_lane(line))
		return e->laneL[(unsigned)(line - TR_LINE_TRAFFIC_FWD) % 6u];  // lanes 11..16 (% 6: for gcc)
	return 0.0f;  // DAT_802858e0
}

// This car's own entry (callers have myIndex != -1).
static const AiNearby* near_me(const AiCar* a) {
	return &a->near[a->myIndex];
}

static float near_rel_d(const AiCar* a, const AiNearby* e) {  // GetRelativeD 0x8018337c
	return e->D - near_me(a)->D;
}

static float near_rel_l(const AiCar* a, const AiNearby* e, int line) {  // GetRelativeL 0x8018339c
	return near_get_l(e, line) - near_get_l(near_me(a), line);
}

static int near_index(const AiCar* a, const AiAvoidable* av) {  // GetIndex(Avoidable*) 0x8018350c
	for (int i = 0; i < a->nearCount; i++)
		if (a->near[i].av == av)
			return i;
	return -1;
}

// GetNearbyAvoidable(Avoidable*) 0x8018363c / (Car*) 0x801835f4: NULL when not in the list.
static const AiNearby* near_find(const AiCar* a, const AiAvoidable* av) {
	const int i = near_index(a, av);
	return i == -1 ? NULL : &a->near[i];
}

// GetAvoidableAhead(NearbyAvoidable*) 0x80183714: the entry before (the list runs farthest first).
static const AiNearby* near_ahead(const AiCar* a, int i) {
	return (0 < i && i < a->nearCount) ? &a->near[i - 1] : NULL;
}

// CanICatchThisAvoidable(Avoidable*, Car*, float, float, float, bool) 0x800598ec: can `me` close
// `dist` within 3 s (r13 - 0x78ec) at `relSpd` plus half the accelerations' difference.
// (CalculateMaxAcceleration 0x80059754's bound and the bool are unused.)
static bool can_i_catch(float dist, float relSpd, const AiAvoidable* av, const CarSim* me) {
	float acc = car_forward_accel(me);
	const float* r = av->car->R[0];
	if (me->R[0][0] * r[0] + me->R[0][1] * r[1] <= 0.0f)  // DAT_8026de0c
		acc = acc + av_forward_accel(av);
	else
		acc = acc - av_forward_accel(av);
	const float t = 3.0f;
	return dist < relSpd * t + acc * 0.5f * t * t;  // DAT_8026de10
}

// DoWeCareAboutThisAvoidable(NearbyAvoidable*, NearbyAvoidableList*) 0x800596a0: another car not
// wholly behind (a player's half a metre closer).
static bool do_we_care(const AiCar* a, const AiNearby* e) {
	if (!e || e->av == &a->self)
		return false;
	const float m = av_is_player(e->av) ? -0.5f : 0.0f;  // DAT_8026ddfc / DAT_8026ddf8
	return -(e->halfD + near_me(a)->halfD + m) < near_rel_d(a, e);
}

// FuturePoint::GetDirection 0x801bf44c: the route point's heading in the points' direction.
static uint16_t fp_direction_angle(const FuturePoint* p) {
	const TrackRoutePoint* pt = fpt_route_point(p);
	if (!pt)
		return 0;  // NFSUG-3DS: retail reads through NULL
	const float* h = p->backwards ? pt->bwd : pt->fwd;
	return ai_batan(h[0], h[1]);
}

// eRotateZ(0x4000 - the point's angle) applied to a velocity: x across the road (to the right),
// y along it.
static void rotate_to_point(const FuturePoint* p, const float v[3], float* lat, float* along) {
	const uint16_t r = (uint16_t)(0x4000 - fp_direction_angle(p));
	const float c = ai_bcos(r), s = ai_bsin(r);
	*lat = v[0] * c - v[1] * s;
	*along = v[0] * s + v[1] * c;
}

// NearbyAvoidableList::Build 0x80182ba8: the cars within the lookahead (or catchable) and within
// three lookaheads of track, relative to the FuturePoints, sorted farthest ahead first.
static void near_build(AiCar* a, int line) {
	const AiWorld* w = a->world;
	const CarSim* c = a->car;
	const FuturePoints* f = &a->fp;
	a->nearCount = 0;
	a->myIndex = -1;
	if (f->count <= 0)
		return;
	const float myDist = a->coord.dist;  // Car +0x7ec
	int cap = 15;                        // one slot kept for this car until it is met
	const float look = lookahead_distance(a);
	float myD = 0.0f, myL = 0.0f;  // DAT_80285914
	int idx = fp_get_dl_car(f, c->pos, &myD, &myL, line);
	if (idx < 0)
		idx = 0;  // NFSUG-3DS guard
	float myLat, myAlong;
	rotate_to_point(&f->fp[idx], c->vel, &myLat, &myAlong);
	AiNearby tmp[AI_MAX_NEARBY];
	int n = 0;
	for (int k = 0; k < w->numAvoidables; k++) {
		const AiAvoidable* av = w->avoidables[k];
		const bool isMe = av == &a->self;  // IsEqualTo(Car*) 0x801827c4
		if (isMe)
			cap = 16;
		// WorldObject vtable +0x4c (a car): every avoidable here is one.
		if (n >= cap)
			continue;
		const CarSim* o = av->car;
		const float dp[3] = {o->pos[0] - c->pos[0], o->pos[1] - c->pos[1], o->pos[2] - c->pos[2]};
		const float dv[3] = {o->vel[0] - c->vel[0], o->vel[1] - c->vel[1], o->vel[2] - c->vel[2]};
		const float dist = vlen3(dp);
		float rel = vlen3(dv);
		if (c->R[0][0] * o->R[0][0] + c->R[0][1] * o->R[0][1] < 0.0f)
			rel = -rel;
		const float apart = tp_compare_distances(*av->trackDist, myDist);
		if (!((dist <= look || can_i_catch(dist, rel, av, c)) && fabsf(apart) <= look * 3.0f))  // DAT_80285924
			continue;
		AiNearby* e = &tmp[n++];
		float D = 0.0f, l0 = 0.0f;
		fp_get_dl_car(f, o->pos, &D, &l0, 0);  // GetDL(Avoidable*) 0x801be1d0
		int cl = fp_get_closest_point_dist(f, D, 0, 0);
		if (cl < 0)
			cl = 0;  // NFSUG-3DS guard
		// FuturePoint::GetL(Avoidable*, float, int) 0x801bf868: off the point before.
		const FuturePoint* pl = cl > 0 ? &f->fp[cl - 1] : &f->fp[cl];
		e->L = fpt_get_l(pl, o->pos, a->carClass);
		for (int j = 0; j < 6; j++)
			e->laneL[j] = fpt_get_l(pl, o->pos, TR_LINE_TRAFFIC_FWD + j);
		e->D = D;
		e->closest = cl;
		float lat, along;
		rotate_to_point(&f->fp[cl], o->vel, &lat, &along);
		e->latVel = lat - myLat;
		e->alongVel = along - myAlong;
		// GetLocalBoundingBox 0x80182680, blended by its heading against this car's.
		const float hy = (av->bbMax[1] - av->bbMin[1]) * 0.5f;
		const float hx = (av->bbMax[0] - av->bbMin[0]) * 0.5f;
		const float cs = ai_bcos((uint16_t)(av_heading(av) - c->heading));
		const float c2 = cs * cs, s2 = 1.0f - c2;
		e->halfL = c2 * hy + s2 * hx;
		e->halfD = c2 * hx + s2 * hy;
		e->av = av;
	}
	// The sort: by the squared distance in (D, L) from this car, negative behind; bubble sort,
	// largest first.
	float key[AI_MAX_NEARBY];
	int order[AI_MAX_NEARBY];
	for (int i = 0; i < n; i++) {
		const float dd = tmp[i].D - myD;
		const float dl = near_get_l(&tmp[i], line) - myL;
		const float k2 = dd * dd + dl * dl;
		key[i] = dd < 0.0f ? -k2 : k2;
		order[i] = i;
	}
	for (int pass = 0; pass < n; pass++) {
		for (int j = 0; j < n - 1; j++) {
			if (key[j] < key[j + 1]) {
				const float t = key[j];
				key[j] = key[j + 1];
				key[j + 1] = t;
				const int o = order[j];
				order[j] = order[j + 1];
				order[j + 1] = o;
			}
		}
	}
	for (int i = 0; i < n; i++) {
		a->near[i] = tmp[order[i]];
		if (a->near[i].av == &a->self)
			a->myIndex = i;
	}
	a->nearCount = n;
}

// AICarController::CleanUpAfterThink 0x8004d680: the nearby list's reset (the debug renderers:
// not ported).
static void clean_up_after_think(AiCar* a) {
	a->nearCount = 0;
	a->myIndex = -1;
}

// AIDriver::ShouldWeAvoidThisAvoidable 0x80068524: the skill's chance (TheDifficultyInfo +0x38c)
// of bothering; a "no" holds for that car for 1 s.
static bool should_we_avoid(AiCar* a, const AiAvoidable* av) {
	AiWorld* w = a->world;
	if (1.0f <= secs_since(w, a->ignoredTick))  // DAT_8026ea9c
		a->ignoredAv = NULL;
	if (av == a->ignoredAv)
		return false;
	const float r = b_random_float_seeded(1.0f, &w->seed);  // World::Random(1)
	int s = a->skill;
	if (s == -2)
		s = 0;
	if (diff_float(w, 0x38c + s * 0x54, 1.0f) <= r) {  // 0x80307798
		a->ignoredAv = av;
		a->ignoredTick = w->tick;
		return false;
	}
	return true;
}

static void traffic_set_current_route(AiCar* a, TrackRoute* r, TrackRoutePoint* pt, int lane);
static void stop_driving(AiCar* a);

// AICarController::FindClosestTrackRoute 0x8004ae0c (routes lo..hi; flags 5 for an AI racer, 0x201
// for a traffic car, which also needs the route's traffic lanes in its direction:
// TrafficController::GetRouteNumbersToUse 0x8018f190's bool).
static void find_closest_track_route(AiCar* a, int lo, int hi, bool anyBounds) {
	const float* pos = a->car->pos;
	const TrackRoute* current = a->loc.route;
	TrackRoute* bestRoute = NULL;
	TrackRoutePoint* bestPt = NULL;
	const int flags = a->traffic ? (TRF_AHEAD | TRF_POSTED_TRAFFIC) : (TRF_AHEAD | TRF_POSTED_RACERS);
	for (int pass = 0; pass < 2; pass++) {
		float best = 999999.0f;  // DAT_8026cd28
		for (int i = lo; i <= hi; i++) {
			TrackRoute* r = i >= 0 ? tr_get_route(i) : NULL;
			if (!r)
				continue;
			if (pass == 0 && !tr_route_distance_is_within_route(r, a->coord.dist))
				continue;
			if (a->traffic && !tr_route_has_traffic_lane_data(r, ctrl_dir(a) == 0))
				continue;
			TrackRoutePoint* pt = tr_route_find_closest_point(r, pos, 999999.0f, flags, 0.0f);
			if (!pt)
				continue;
			float fp3[3];
			tr_point_get_forward_position3(pt, fp3, 0.0f, 0.0f);
			const float d = ai_dist3(pos, fp3);
			if ((anyBounds || tr_point_get_amount_out_of_bounds(pt, point_l(pt, pos), 0) < 0.0f) && d < best &&
			    r != current) {
				bestPt = pt;
				bestRoute = r;
				best = d;
			}
		}
		if (bestRoute)
			break;
	}
	if (!bestRoute || !bestPt) {
		loc_clear_set(&a->loc);
		return;
	}
	if (a->traffic) {
		traffic_set_current_route(a, bestRoute, bestPt, -1);  // vtable +0x2c
		return;
	}
	// SetCurrentRoute 0x8004aab4 with line -1: GetNewDrivingLine 0x8004c190 -> the car's class
	// line (GetDrivingLineNumberForCar; the actions' GetNewDrivingLine keep it).
	a->loc.route = bestRoute;
	a->loc.point = bestPt;
	a->loc.line = a->carClass;
}

// AICarController::FindWhereIAm 0x8004cd14 (AIDriver::GetRouteNumbersToUse 0x80068634: 0..99; a
// traffic car's TrafficController::GetRouteNumbersToUse 0x8018f190: its cross-traffic emitter's
// route alone, else 100..119 (0x77) for an ambient car, else 0..99).
static void find_where_i_am(AiCar* a, bool anyBounds) {
	loc_clear_set(&a->loc);
	clear_sticky_decisions(a);
	int lo = 0, hi = 99;
	if (a->traffic && a->emitter) {
		lo = hi = a->emitter->route;
	} else if (a->traffic && a->ambient) {
		lo = 100;
		hi = 0x77;
	}
	find_closest_track_route(a, lo, hi, anyBounds);
	a->signpostChosen = -1;
	a->myClosest = -1;
}

// DrivingInformation::Update 0x8004deb4.
static bool di_update(AiCar* a) {
	const CarSim* c = a->car;
	const float width = a->halfWidth + a->halfWidth;  // 2 x CalculateMyHalfSizeL
	const int line = loc_clear(&a->loc) ? 0 : a->loc.line;
	bool ok = true;
	bool found = false;
	FuturePoints* f = &a->fp;
	if (f->count == 0) {
		if (!loc_clear(&a->loc)) {
			const TrackRoutePoint* pt = a->loc.point;
			const float dy = c->pos[1] - pt->pos[1], dx = c->pos[0] - pt->pos[0];
			const float l = dx * pt->fwd[1] - dy * pt->fwd[0];
			const float along = dx * pt->fwd[0] + dy * pt->fwd[1];
			if (point_oob(pt, l) <= width && along <= pt->lenFwd && -pt->lenBwd <= along)
				found = true;
		}
	} else {
		float d = 0.0f, l = 0.0f;
		fp_get_dl_car(f, c->pos, &d, &l, line);
		const int idx = fp_get_closest_point_dist(f, d, 0, 0);
		const FuturePoint* p = &f->fp[idx];
		const float first = f->fp[0].dist;
		// AIDriver::AllowedToBeOutOfBounds 0x800689ac: 0 in a road race; TrafficController's
		// 0x8018f868: 1.
		if (first - 24.0f <= d && d <= f->fp[f->count - 1].dist &&
		    (fpt_get_amount_out_of_bounds(p, l, line) <= width || a->traffic)) {
			TrackRoute* r = (p->route == -1 || p->point == -1 || p->route < 0) ? NULL : tr_get_route(p->route);
			a->loc.route = r;
			a->loc.point = (r && p->point != -1) ? &r->points[p->point] : NULL;
			found = true;
			for (int k = a->myClosest > 0 ? a->myClosest : 0; k <= idx; k++)
				if (f->fp[k].took && k > 0)
					just_crossed_signpost(a, fp_which_signpost_was_taken(f, k - 1));
		}
	}
	if (!found)
		find_where_i_am(a, true);
	if (!loc_clear(&a->loc)) {
		// Out of bounds by more than the car's width (GetAmountOutOfBounds 0x8004ac80): vtable +0xdc.
		// TrafficController's DealWithBeingOutOfBounds 0x8018f870 stops an ambient car (the goal's
		// IsAmbientCar); AIDriver's 0x80068a1c does nothing.
		if (a->traffic && a->ambient && width < controller_oob(a))
			stop_driving(a);
		FpCar fc;
		fp_car(a, &fc);
		fp_update(f, &a->loc, &fc);
		a->myClosest = fp_get_closest_point(f, c->pos, 1, 0);
		if (a->myClosest == -1) {
			fp_clear(f);
		} else if (!fp_is_driving_line_valid(f, a->myClosest, a->loc.line, a->traffic ? 4 : AI_CAR_TYPE_RACER) &&
		           tr_is_traffic_lane(a->loc.line)) {
			// The lane runs out ahead: the next one over that does not (1..5 either side), else the
			// nearest at the location's point. (Racers drive their class line: never here.)
			bool done = false;
			for (int k = 1; k < 6 && !done; k++) {
				const int cand[2] = {a->loc.line + k, a->loc.line - k};
				for (int j = 0; j < 2; j++) {
					if (fp_is_driving_line_valid(f, a->myClosest, cand[j], a->traffic ? 4 : AI_CAR_TYPE_RACER)) {
						a->loc.line = cand[j];  // SetDrivingLine
						choice_set(&a->choice, 1, NULL, false, 0.0f);
						done = true;
						break;
					}
				}
			}
			if (!done) {
				const int lane = tr_get_nearest_traffic_lane(c->pos, a->loc.point, f->dir, 0xff, 0xff);
				if (lane != -1)
					a->loc.line = lane;
			}
		}
	} else {
		ok = false;
		fp_clear(f);
	}
	if (f->count == 0) {
		clean_up_after_think(a);  // NFSUG-3DS: no list without points
		return false;
	}
	near_build(a, a->loc.line);
	if (a->myIndex == -1)
		return false;  // NFSUG-3DS: retail reads entry -1 (this car is always registered)
	if (near_me(a)->D <= f->fp[f->count - 1].dist)
		return ok;
	return false;
}

// ---- DrivingChoice (0x8005ee10..0x800614d0) ------------------------------------------------------

// DrivingChoice::IsValid 0x8005ee80. The driving location: the route has the line in the
// FuturePoints' direction (NFSUG-3DS: the TrackRoute word (+0x34 + line x 0x34) read as the
// host has it; the PC data's byte order of that word is unverified -- an offset of 0 makes both
// BuildDriveTarget branches the same). A side of an avoidable: the avoidable is in the list.
static bool choice_is_valid(const AiCar* a, const AiChoice* c) {
	if (choice_is_side(c->type))
		return near_index(a, c->av) != -1;
	if (c->type != 1 || loc_clear(&a->loc))
		return false;
	const int line = a->loc.line;
	const int dline = a->fp.dir == 1 ? tr_make_driving_line_number_backwards(line) : line;
	const uint8_t* r = (const uint8_t*)a->loc.route;
	if (tr_is_forwards_driving_line(line))
		return r[0x34 + dline * 0x34] != 0 || r[0x35 + dline * 0x34] != 0;
	if (tr_is_forwards_traffic_lane(line))
		return a->loc.route->hasLine[dline] != 0;
	return false;
}

// DrivingChoice::IsEqualTo 0x8005ef88.
static bool choice_is_equal(const AiChoice* x, const AiChoice* y) {
	if (choice_is_side(x->type))
		return x->av == y->av && x->type == y->type;
	return x->type == y->type && fabsf(x->offset - y->offset) <= 0.001f;  // DAT_8026e1f8
}

// AreEqual 0x800614d0: a preferred side (1 either, 2 left, 3 right) against a choice type.
static bool are_equal(int side, int type) {
	return ((side == 1 || side == 2) && type == 2) || ((side == 3 || side == 1) && type == 3);
}

// DrivingChoice::IsEnoughRoom 0x8005fc00: 5 m to spare between the avoidable and the road's edge
// on the choice's side.
static bool is_enough_room(const AiCar* a, const AiChoice* c) {
	if (c->type == 1)
		return true;
	if (!choice_is_side(c->type))
		return false;
	const AiNearby* e = near_find(a, c->av);
	if (!e)
		return false;  // NFSUG-3DS guard: retail's callers checked IsValid
	const int line = a->loc.line;
	const float relL = near_rel_l(a, e, line);
	const float m = e->halfL + near_me(a)->halfL + 5.0f;
	const FuturePoint* p = &a->fp.fp[e->closest];
	if (c->type == 2)
		return fpt_get_min_l(p, line) <= relL - m;
	return relL + m <= fpt_get_max_l(p, line);
}

// DrivingChoice::FixupAvoidableToExcludeFromCollisionPrediction 0x800602bc (AICarController
// +0x3e8): the avoidable a side choice drives around is left out of WhoWillThisDriveTargetHit
// when there is room and the offset was not clamped -- but not a traffic car coming the other way
// that is itself passing this one on the other side, or pulling over (type 9) while this one
// passes it on the left.
static void fixup_exclude(AiCar* a, const AiChoice* c, const DriveTarget* dt, bool b) {
	if (c->type != 1) {
		if (!choice_is_side(c->type))
			return;
		if (b && !dt->clamped) {
			const AiAvoidable* av = c->av;
			if (av_is_traffic(av) && av->ai &&
			    av->car->R[0][0] * a->car->R[0][0] + av->car->R[0][1] * a->car->R[0][1] < 0.0f) {  // DAT_8026e2dc
				const AiChoice* its = &av->ai->choice;  // its controller's DrivingChoice
				if (choice_is_side(its->type) && its->av == &a->self &&
				    ((its->type == 2 && c->type == 3) || (its->type == 3 && c->type == 2)))
					return;
				if (av_action_type(av) == AI_ACTION_PULL_OVER && c->type == 2)
					return;
			}
			if (!is_enough_room(a, c))
				return;
			a->exclude = c->av;
			return;
		}
	}
	a->exclude = NULL;
}

// DrivingChoice::GetLateralSpeed 0x800609a0: how far the line moves sideways per FuturePoint.
static float get_lateral_speed(const AiCar* a, int movement) {
	if (movement == 2)
		return 0.0f;
	if (movement == 3 || movement == 4)
		return 0.5f;
	if (movement == 1)
		return 1.0f;
	// Movement 0 (a drag race's graph: not yet).
	const float t = race_started(a->world) ? secs_since(a->world, a->world->raceStartTick) : -1.0f;
	const float v = a->car->speed;
	if (t < 5.0f || v <= 26.8216362f)
		return 0.0f;
	if (v <= 29.5038013f)
		return 0.25f;
	return 0.5f;
}

// DrivingChoice::ReduceCurrentL 0x80060b70.
static void reduce_current_l(const AiCar* a, float step, float target, float margin, float* L, int line, int movement,
                             const FuturePoint* p) {
	const float cur = *L;
	const float hw = near_me(a)->halfL;
	float l;
	if (movement == 4) {
		l = cur + step;
	} else if (movement == 3) {
		l = cur - step;
	} else if (target <= cur) {
		l = cur - step;
		if (cur - step - target < 0.0f)
			l = target;
	} else {
		l = target;
		if (cur + step - target < 0.0f)
			l = cur + step;
	}
	const float lo0 = fpt_get_min_l(p, line) + hw + margin;
	float hi = fpt_get_max_l(p, line) - hw - margin;
	float lo = 0.0f;  // DAT_8026e340
	if (lo0 - 0.0f < 0.0f)
		lo = lo0;
	if (hi - 0.0f < 0.0f)
		hi = 0.0f;
	if (l - lo < 0.0f)
		l = lo;
	if (hi - l < 0.0f)
		l = hi;
	*L = l;
}

// DrivingChoice::FillUpDriveTarget 0x800606ec.
static void fill_up_drive_target(AiCar* a, DriveTarget* dt, float margin, float target, float lat, int movement) {
	FuturePoints* f = &a->fp;
	const int line = a->loc.line;
	if (loc_clear(&a->loc) || f->count == 0 || dt->count >= DT_MAX_POINTS || a->myIndex == -1)
		return;  // (NFSUG-3DS: no entry for this car: retail reads entry -1)
	float L = 0.0f;
	int start;
	if (dt->count == 0) {
		const AiNearby* me = near_me(a);
		L = near_get_l(me, line);
		start = f->count - 1;
		if (me->closest + 1 < f->count - 1)
			start = me->closest + 1;
		if (fabsf(L) < 2.0f)  // DAT_8026e300
			L = 0.0f;
	} else {
		const float* last = dt->pts[dt->count - 1];
		start = fp_get_closest_point(f, last, 1, 0);
		if (start < 0)
			return;
		L = fpt_get_l(&f->fp[start], last, line);
	}
	if (fabsf(lat - 99999.0f) <= 0.001f)
		lat = get_lateral_speed(a, movement);
	DtCar car;
	car_view(a, &car);
	for (int i = start; i < f->count; i++) {
		const FuturePoint* p = &f->fp[i];
		reduce_current_l(a, lat, target, margin, &L, line, movement, p);
		// AddToDriveTarget 0x80060930.
		float pos[3];
		fpt_get_position3(p, pos, p->dist, L, line);
		dt_add_point(dt, pos, p->route, p->point, line, true, &car);
	}
	AiChoice loc;
	set_choice_driving_location(&loc);
	fixup_exclude(a, &loc, dt, false);
}

// DrivingChoice::DecideLateralDistance 0x800612a4: the gap to leave beside an avoidable, at least
// the present one. A traffic car (DriverInfo +4 == 3) keeps 2 m (DAT_8026e3e0); a racer 5 m from a
// car at or under 5 m/s (DAT_8026e3f0), else 1.5 m from a player (DAT_8026e3f4), else 2 m.
static float decide_lateral_distance(const AiCar* a, const AiNearby* e) {
	if (!e)
		return 0.0f;  // DAT_8026e3dc
	float v = fabsf(near_rel_l(a, e, a->loc.line));
	if (v - 0.0f < 0.0f)
		v = 0.0f;
	float floor = 2.0f;
	if (a->self.driver != AI_DRIVER_TRAFFIC) {
		if (fabsf(vlen3(e->av->car->vel) - 0.0f) <= 5.0f)
			floor = 5.0f;
		else
			floor = av_is_player(e->av) ? 1.5f : 2.0f;
	}
	if (v - floor < 0.0f)
		v = floor;
	return v;
}

// FuturePoints::DoSmoothOffsetChange 0x801bdda8 (NFSUG-3DS: here, as it reads this car's list):
// points from `startIdx` to two before the avoidable's, the offset going linearly from `startL`
// to `targetL` and clamped to the road (1 m in with `flag`).
static void do_smooth_offset_change(const AiCar* a, DriveTarget* dt, float startL, int startIdx, float targetL,
                                    int avIdx, int line, bool flag) {
	const FuturePoints* f = &a->fp;
	const int n = f->count;
	if (n <= 0)
		return;
	int i0 = startIdx < 0 ? 0 : startIdx;
	if (i0 > n - 1)
		i0 = n - 1;
	int i1 = avIdx - 2 < i0 ? i0 : avIdx - 2;
	if (i1 > n - 1)
		i1 = n - 1;
	if (i1 - i0 + 1 <= 0)
		return;
	const float d0 = f->fp[i0].dist;
	const float span = f->fp[i1].dist - d0;
	float base = targetL, rate = 0.0f;
	if (fabsf(span) > 0.001f) {
		base = startL;
		rate = (targetL - startL) / span;
	}
	const float hw = near_me(a)->halfL;
	DtCar car;
	car_view(a, &car);
	for (int i = i0; i <= i1 && dt->count < DT_MAX_POINTS; i++) {
		const FuturePoint* p = &f->fp[i];
		float l = (p->dist - d0) * rate + base;
		if (targetL <= base) {
			if (l < targetL)
				l = targetL;
		} else if (l > targetL) {
			l = targetL;
		}
		float lo = fpt_get_min_l(p, line) + hw;
		float hi = fpt_get_max_l(p, line) - hw;
		if (flag) {
			lo += 1.0f;
			hi -= 1.0f;
		}
		if (lo > 0.0f)
			lo = 0.0f;
		if (hi < 0.0f)
			hi = 0.0f;
		float lc = l < lo ? lo : l;
		if (lc > hi)
			lc = hi;
		float pos[3];
		fpt_get_position3(p, pos, p->dist, lc, line);
		dt_add_point(dt, pos, p->route, p->point, line, true, &car);
		if (lc != l)
			dt->clamped = true;
	}
}

// DrivingChoice::MakeDriveTargetParallelToAvoidable 0x80060f38: past where the target reaches,
// follow the avoidable's own DriveTarget `par` metres to its side, while both cars run over 5 m/s
// within 45 degrees of each other.
static void make_parallel(const AiCar* a, DriveTarget* dt, const AiNearby* e, int type, float par) {
	const CarSim* c = a->car;
	if (!e)
		return;
	const AiAvoidable* av = e->av;
	const CarSim* o = av->car;
	if (!(5.0f < vlen3(o->vel)) || !(5.0f < c->speed))
		return;
	float u[2], v[2];
	const float cv[2] = {c->vel[0], c->vel[1]}, ov[2] = {o->vel[0], o->vel[1]};
	ai_normalize2(u, cv);
	ai_normalize2(v, ov);
	if (!(0.7071f < u[0] * v[0] + u[1] * v[1]))
		return;
	const FuturePoints* f = &a->fp;
	const int line = a->loc.line;
	const AiNearby* me = near_me(a);
	const float hw = me->halfL;
	float dStart = me->D;
	if (dt->count > 0) {
		const float* last = dt->pts[dt->count - 1];
		const int ci = fp_get_closest_point(f, last, 1, me->closest);
		if (ci != -1 && me->D < fpt_get_d(&f->fp[ci], last))
			dStart = fpt_get_d(&f->fp[ci], last);
	}
	DtCar oc, car;
	pd_car_view(o, &oc);
	car_view(a, &car);
	int k = dt_get_first_point(&av->dt, &oc);
	int ci = me->closest;
	const float t0 = near_get_l(e, line) + par;
	while (dt->count < DT_MAX_POINTS && k < av->dt.count) {
		const float* pt = av->dt.pts[k];
		ci = fp_get_closest_point(f, pt, 1, ci);
		if (ci == -1)
			break;
		const FuturePoint* p = &f->fp[ci];
		const float dd = fpt_get_d(p, pt);
		float l = fpt_get_l(p, pt, line);
		if (dStart < dd) {
			l += par;
			float t = type == 2 ? (t0 < l ? t0 : l) : (t0 > l ? t0 : l);
			float lo = fpt_get_min_l(p, line) + hw, hi = fpt_get_max_l(p, line) - hw;
			if (lo > 0.0f)
				lo = 0.0f;
			if (hi < 0.0f)
				hi = 0.0f;
			if (t < lo)
				t = lo;
			if (t > hi)
				t = hi;
			float pos[3];
			fpt_get_position3(p, pos, dd, t, line);
			dt_add_point(dt, pos, p->route, p->point, line, true, &car);
		}
		k++;
	}
}

// DrivingChoice::BuildDriveTargetAroundAvoidable 0x80060c74: ease over to the choice's side of the
// avoidable by the time it is reached (0 when it is off the road), then hold the offset.
static int build_around_avoidable(AiCar* a, const AiChoice* c, DriveTarget* dt) {
	const AiNearby* e = near_find(a, c->av);
	const FuturePoints* f = &a->fp;
	if (!e || f->count == 0) {
		fill_up_drive_target(a, dt, 1.0f, 0.0f, 99999.0f, 2);  // NFSUG-3DS guard (IsValid passed)
		return 0;
	}
	const AiNearby* me = near_me(a);
	const int line = a->loc.line;
	const float eL = near_get_l(e, line);
	const FuturePoint* pe = &f->fp[e->closest];
	const float myL = near_get_l(me, line);
	int start = f->count - 1;
	if (me->closest + 1 < start)
		start = me->closest + 1;
	if (fpt_get_amount_out_of_bounds(pe, fpt_get_l(pe, e->av->car->pos, 0), 0) < 5.0f) {
		const float sign = c->type == 2 ? -1.0f : 1.0f;
		float lat = decide_lateral_distance(a, e);
		if (c->wide)
			lat += 4.0f;
		const float d = sign * (me->halfL + e->halfL + lat);
		const float want0 = eL + d;
		float want = want0;
		const float lo = fpt_get_min_l(pe, line) + 1.0f + me->halfL;
		if (want < lo)
			want = lo;
		const float hi = fpt_get_max_l(pe, line) - 1.0f - me->halfL;
		if (want > hi)
			want = hi;
		do_smooth_offset_change(a, dt, myL, start, want, e->closest, line, false);
		if (want != want0)
			dt->clamped = true;
		dt->lastToCheck = (int8_t)(dt->count - 1);
		// A player's car, or a traffic car when this one is not traffic (not a cop's: not ported).
		if (av_is_player(e->av) || (av_is_traffic(e->av) && a->self.driver != AI_DRIVER_TRAFFIC))
			make_parallel(a, dt, e, c->type, d);
		fill_up_drive_target(a, dt, 1.0f, 0.0f, 99999.0f, 2);
		return 1;
	}
	fill_up_drive_target(a, dt, 1.0f, 0.0f, 99999.0f, 2);
	return 0;
}

// DrivingChoice::BuildDriveTarget 0x8005f038; 0 when the target could not follow the choice.
// AICarController::ThrowOutDriveTarget 0x8004dc14 is true for this goal
// (AIGoalWinRoadRace::ThrowOutDriveTargetEveryThink 0x80062f24 = 1), so the target is rebuilt
// from scratch each think.
static int build_drive_target(AiCar* a, const AiChoice* c, DriveTarget* dt, int movement) {
	DtCar car;
	car_view(a, &car);
	dt_clear(dt, 0.0f, &car);
	int r = 0;
	if (!choice_is_valid(a, c)) {
		fill_up_drive_target(a, dt, 1.0f, 0.0f, 99999.0f, movement);  // r13 - 0x78c8, DAT_8026e228
	} else if (c->type == 1) {
		if (fabsf(c->offset - 0.0f) > 0.001f)
			movement = 1;
		r = 1;
		fill_up_drive_target(a, dt, 1.0f, c->offset, 99999.0f, movement);
	} else {
		r = build_around_avoidable(a, c, dt);
	}
	fixup_exclude(a, c, dt, false);
	return r;
}

// ---- DriveTarget predictions and EstimateScore (0x80059d2c..0x8005e9f0) ---------------------------

// FillWithCurrentAcceleration(Car*) 0x8005dff8 over the Core 0x8005e0ec: 0.1 s steps of the
// present acceleration (when it is under 0.75 of the speed) for up to the lookahead, else the
// straight line.
static void fill_with_current_accel(DriveTarget* dt, const AiCar* a) {
	const CarSim* c = a->car;
	const float look = lookahead_distance(a);
	dt_clear(dt, 0.0f, NULL);
	const float acc[2] = {c->accel[0], c->accel[1]};
	float p[2] = {c->pos[0], c->pos[1]};
	float v[2] = {c->vel[0], c->vel[1]};
	if (vlen2(acc[0], acc[1]) <= vlen2(v[0], v[1]) * 0.75f) {  // DAT_8026e07c
		float dist = 0.0f;
		int steps = 0;
		if (0.0f < look && dt->count < DT_MAX_POINTS) {
			float nv[2];
			do {
				nv[0] = v[0] + acc[0] * 0.1f;  // DAT_8026e080
				nv[1] = v[1] + acc[1] * 0.1f;
				const float np[2] = {p[0] + nv[0] * 0.1f, p[1] + nv[1] * 0.1f};
				const float q[3] = {np[0], np[1], c->pos[2]};  // PORT: the bVector2 AddPointToTarget's z
				dt_add_point(dt, q, -1, -1, -1, true, NULL);
				dist = dist + vlen2(p[0] - np[0], p[1] - np[1]);
				steps++;
				p[0] = np[0];
				p[1] = np[1];
				v[0] = nv[0];
				v[1] = nv[1];
			} while (0.0f <= nv[0] * c->vel[0] + nv[1] * c->vel[1] && dist < look && dt->count < DT_MAX_POINTS &&
			         steps < 20);
		}
	} else {
		straight_line_predict(dt, look, c->vel, c->pos, c->heading);
	}
}

// BlendWithCurrentAcceleration(Car*) 0x8005e3e4 over the Core 0x8005e4cc: the points from the
// first ahead pulled toward where the present acceleration takes the car, fading out over 0.75 s
// (a human's: never here). (+0x19c's once-a-tick mark: the copies are fresh.)
static void blend_with_current_accel(DriveTarget* dt, const AiCar* a) {
	const CarSim* c = a->car;
	DtCar car;
	car_view(a, &car);
	const int first = dt_get_first_point(dt, &car);
	const float s = vlen3(c->vel);
	if (!(1.0f <= s) || !(first < dt->count))  // DAT_8026e08c
		return;
	const float acc[2] = {c->accel[0], c->accel[1]};
	float v[2] = {c->vel[0], c->vel[1]};
	float p[2] = {c->pos[0], c->pos[1]};
	float t = 0.0f;
	int i = first;
	do {
		const float* q = i == first ? c->pos : dt->pts[i - 1];
		const float step = vlen2(q[0] - dt->pts[i][0], q[1] - dt->pts[i][1]) / s;
		v[0] = v[0] + acc[0] * step;
		v[1] = v[1] + acc[1] * step;
		t = t + step;
		p[0] = p[0] + v[0] * step;
		p[1] = p[1] + v[1] * step;
		float wt = t / 0.75f;  // DAT_8026e094
		if (wt - 1.0f >= 0.0f)
			wt = 1.0f;
		const float np[3] = {dt->pts[i][0] * wt + p[0] * (1.0f - wt), dt->pts[i][1] * wt + p[1] * (1.0f - wt), 0.0f};
		dt_set_point(dt, i, np, dt->route[i], dt->point[i], dt->line[i]);
		i++;
	} while (t < 0.75f && i < dt->count);
}

// DriveTarget::CalculateTime 0x8005df8c.
static float calc_time(float d, float v0, float v1) {
	if (fabsf(v0 - 0.0f) <= 0.001f && fabsf(v1 - 0.0f) <= 0.001f)  // DAT_8026e05c / e060
		return 1e7f;                                                   // DAT_8026e068
	return d / ((v0 + v1) * 0.5f);
}

// DriveTarget::CalculateMaxSpeedCore 0x8005dd74: false when turning from dir0 to dir1 over `d`
// takes over 30 m/s/s across.
static bool max_speed_core(float d, float v0, const float dir0[2], const float dir1[2], float* out) {
	const float t = calc_time(d, v0, *out);
	if (fabsf(t) > 0.001f) {
		const float k = 1.0f / t;
		const float dl[2] = {(dir1[0] - dir0[0]) * k, (dir1[1] - dir0[1]) * k};
		const float n2 = dir0[0] * dir0[0] + dir0[1] * dir0[1];
		float pr[2] = {0.0f, 0.0f};
		if (n2 > 1e-5f) {
			const float m = (dir0[0] * dl[0] + dir0[1] * dl[1]) / n2;
			pr[0] = dir0[0] * m;
			pr[1] = dir0[1] * m;
		}
		const float lat = vlen2(dl[0] - pr[0], dl[1] - pr[1]);
		if (30.0f <= lat && fabsf(lat - 30.0f) > 0.001f)
			return false;
	} else {
		*out = v0;
	}
	return true;
}

// CalculateMaxSpeed(Car*, bVector2*, float, float*) 0x8005db80: from the car to a point.
static bool max_speed_a(float f, const CarSim* c, const float pt[3], float* v) {
	float l[2] = {pt[0] - c->pos[0], pt[1] - c->pos[1]};
	if (fabsf(*v) <= 1e-5f) {  // DAT_8026e030
		l[0] = l[1] = 0.0f;
	} else {
		normlen2(l, l, *v);
	}
	const float v0[2] = {c->vel[0], c->vel[1]};
	return max_speed_core(f * fabsf(c->fwd), c->speed, v0, l, v);
}

// CalculateMaxSpeed(Car*, bVector2*, bVector2*, bVector2*, float, float, float*) 0x8005dc48.
static bool max_speed_b(float d, float v, const float p0[3], const float p1[3], const float p2[3], float* out) {
	if (0.001f < fabsf(v - 0.0f)) {  // DAT_8026e03c
		if (0.001f < fabsf(d - 0.0f)) {
			float u[2] = {p1[0] - p0[0], p1[1] - p0[1]};
			float w[2] = {p2[0] - p1[0], p2[1] - p1[1]};
			normlen2(u, u, v);
			normlen2(w, w, *out);
			return max_speed_core(d, v, u, w, out);
		}
		*out = v;
	}
	return true;
}

// DriveTarget::EstimateScore(Car*) 0x8005d490: the distance-weighted speed along the points ahead
// (each at the car's speed), -1 when a turn in them is too sharp at that speed.
static float estimate_score(const AiCar* a, const DriveTarget* dt) {
	const CarSim* c = a->car;
	const int n = dt->count;
	float dist[DT_MAX_POINTS], spd[DT_MAX_POINTS];
	bool ok = true, done = false;
	if (n == 0)
		return -1.0f;
	if (n == 1) {
		dist[0] = vlen2(dt->pts[0][0] - c->pos[0], dt->pts[0][1] - c->pos[1]);
		spd[0] = c->speed;
		done = true;
	}
	DtCar car;
	car_view(a, &car);
	const int f = dt_get_first_point(dt, &car);
	if (f < n && !done) {
		for (int i = f; i < n; i++) {
			spd[i] = c->speed;
			const float* q = i > f ? dt->pts[i - 1] : c->pos;
			dist[i] = vlen2(dt->pts[i][0] - q[0], dt->pts[i][1] - q[1]);
		}
	}
	if (!done) {
		bool ms = true;
		float t = calc_time(dist[f], c->speed, spd[f]);
		int j = f;
		if (t < 0.4f) {
			do {
				j++;
				if (j >= n)
					break;  // NFSUG-3DS: retail reads the point past the end (the outcome is the same)
				t = calc_time(vlen2(c->pos[0] - dt->pts[j][0], c->pos[1] - dt->pts[j][1]), c->speed, spd[j]);
			} while (t < 0.4f && j < n);
		}
		int k = j + 1;
		if (k < n) {
			ms = max_speed_a(0.5f, c, dt->pts[j], &spd[j]);
			if (!ms) {
				ok = false;
				done = true;
			}
		}
		const int last = dt->lastToCheck != -1 ? dt->lastToCheck - 1 : n - 2;  // 0x8005c3cc
		while (!done && k <= last) {
			const int m = k - 1;
			float d = vlen2(dt->pts[m][0] - dt->pts[k][0], dt->pts[m][1] - dt->pts[k][1]);
			t = calc_time(d, spd[m], spd[k]);
			if (t < 0.4f && k < n) {
				do {
					k++;
					if (k >= n)
						break;  // NFSUG-3DS: as above
					d = vlen2(dt->pts[m][0] - dt->pts[k][0], dt->pts[m][1] - dt->pts[k][1]);
					t = calc_time(d, spd[m], spd[k]);
				} while (t < 0.4f && k < n);
			}
			if (last < k) {
				done = true;
			} else {
				ms = max_speed_b(d, spd[m], dt->pts[m], dt->pts[k], dt->pts[k + 1], &spd[k]);
				k++;
			}
			if (!ms) {
				ok = false;
				done = true;
			}
		}
	}
	if (!ok)
		return -1.0f;
	float wsum = dist[f];
	float acc = dist[f] * (spd[f] + c->speed) * 0.5f;
	for (int i = f + 1; i < n; i++) {
		acc = acc + dist[i] * (spd[i] + spd[i - 1]) * 0.5f;
		wsum = wsum + dist[i];
	}
	return wsum > 0.0f ? acc / wsum : -1.0f;
}

// ---- CollisionPredictor (0x8005a5e0..0x8005b690) --------------------------------------------------

typedef struct {
	float ax[2], ay[2];  // the box's axes
	float hx, hy;        // its half sizes along them
} AiObb;

// MakeOBBsForDriveTarget 0x8005b2f8: a box per point, the first along `heading`, the others
// along the leg from the point before. (The positions: the points themselves.)
static void make_obbs(const DriveTarget* dt, const float mn[3], const float mx[3], uint16_t heading, float scale,
                      AiObb* o) {
	const float hx = fabsf((mx[0] - mn[0]) * 0.5f) * scale;
	const float hy = fabsf((mx[1] - mn[1]) * 0.5f) * scale;
	for (int i = 0; i < dt->count; i++) {
		o[i].hx = hx;
		o[i].hy = hy;
		if (i == 0) {
			o[i].ax[0] = ai_bcos(heading);
			o[i].ax[1] = ai_bsin(heading);
		} else {
			const float d[2] = {dt->pts[i - 1][0] - dt->pts[i][0], dt->pts[i - 1][1] - dt->pts[i][1]};
			ai_normalize2(o[i].ax, d);
		}
		o[i].ay[0] = -o[i].ax[1];
		o[i].ay[1] = o[i].ax[0];
	}
}

// TimeIntervalForSeparatingAxis 0x8005b5d4: when |p + v t| <= r.
static void time_interval(float v, float p, float r, float* lo, float* hi) {
	if (1e-4f <= fabsf(v)) {  // DAT_8026df74
		*hi = (r - p) / v;
		*lo = -(r + p) / v;
		if (v < 0.0f) {
			const float t = *lo;
			*lo = *hi;
			*hi = t;
		}
	} else if (fabsf(p) <= r) {
		*lo = -9999.0f;  // DAT_8026df7c
		*hi = 9999.0f;   // DAT_8026df78
	} else {
		*lo = 9999.0f;
		*hi = 9999.0f;
	}
}

// IntervalOverlap 0x8005b508.
static bool interval_overlap(float a, float b, float c, float d, float* lo, float* hi) {
	float s[4] = {a, b, c, d};
	for (int n = 3; n > 0; n--)
		for (int i = 0; i < n; i++)
			if (s[i + 1] < s[i]) {
				const float t = s[i];
				s[i] = s[i + 1];
				s[i + 1] = t;
			}
	const float m = s[1];
	if (m < a || b < m || m < c || d < m)
		return false;
	*lo = s[1];
	*hi = s[2];
	return true;
}

// WhenWillOverlapOccur2D(OBB&, OBB&, bVector4&, bVector4&) 0x8005b690: the separating-axis time of
// first contact of box B moving at `rv` from `rp` relative to box A; 99999 never.
static float when_overlap(const AiObb* A, const AiObb* B, const float rp[2], const float rv[2]) {
	const float f7 = A->ax[0] * B->ay[0] + A->ax[1] * B->ay[1];
	const float f8 = A->ay[0] * B->ay[0] + A->ay[1] * B->ay[1];
	const float f9 = A->ay[0] * B->ax[0] + A->ay[1] * B->ax[1];
	const float f10 = A->ax[0] * B->ax[0] + A->ax[1] * B->ax[1];
	float l1, h1, l2, h2, l3, h3, l4, h4, lo, hi;
	time_interval(rv[0] * A->ay[0] + rv[1] * A->ay[1], rp[0] * A->ay[0] + rp[1] * A->ay[1],
	              fabsf(A->hy) + fabsf(B->hx * f9) + fabsf(B->hy * f8), &l1, &h1);
	time_interval(rv[0] * A->ax[0] + rv[1] * A->ax[1], rp[0] * A->ax[0] + rp[1] * A->ax[1],
	              fabsf(A->hx) + fabsf(B->hx * f10) + fabsf(B->hy * f7), &l2, &h2);
	time_interval(rv[0] * B->ay[0] + rv[1] * B->ay[1], rp[0] * B->ay[0] + rp[1] * B->ay[1],
	              fabsf(B->hy) + fabsf(A->hx * f7) + fabsf(A->hy * f8), &l3, &h3);
	time_interval(rv[0] * B->ax[0] + rv[1] * B->ax[1], rp[0] * B->ax[0] + rp[1] * B->ax[1],
	              fabsf(B->hx) + fabsf(A->hx * f10) + fabsf(A->hy * f9), &l4, &h4);
	if (!interval_overlap(l1, h1, l2, h2, &lo, &hi) || !interval_overlap(lo, hi, l3, h3, &lo, &hi) ||
	    !interval_overlap(lo, hi, l4, h4, &lo, &hi))
		return 99999.0f;
	if (lo > 0.0f)
		return lo;
	if (lo == 0.0f)
		return 99999.0f;
	return hi > 0.0f ? 0.0f : 99999.0f;
}

static bool action_backs_up(int type) {  // GetUnstuck, the idle value and AccidentRecovery
	return type == AI_ACTION_GET_UNSTUCK || type == AI_ACTION_CHOOSE || type == AI_ACTION_ACCIDENT_RECOVERY;
}

// CollisionPredictor::WillIHitThisAvoidable 0x8005a7ac: step both cars along their predicted
// targets, leg by leg at their speeds, and test each pair of legs' boxes; the time of the first
// contact within `thresh` seconds.
static bool will_i_hit(const AiCar* a, const DriveTarget* dt, const AiNearby* e, float thresh, float* tOut) {
	const CarSim* c = a->car;
	const AiAvoidable* av = e->av;
	const CarSim* o = av->car;
	DriveTarget mine = *dt, its = av->dt;
	// NFSUG-3DS (enum fix): retail tests DriverInfo +4 != 3, i.e. not a traffic car, so an AI
	// racer always blends; a traffic car fills unless it is inside the road by 0.25 m.
	if (a->self.driver != AI_DRIVER_TRAFFIC || controller_oob(a) <= -0.25f)  // DAT_8026df18
		blend_with_current_accel(&mine, a);
	else
		fill_with_current_accel(&mine, a);
	// A traffic car's prediction: blended (its action not JustDrive) inside the road, else filled.
	if (av_is_traffic(av) && av->ai) {
		if (controller_oob(av->ai) <= -0.25f) {
			if (av_action_type(av) != AI_ACTION_JUST_DRIVE)
				blend_with_current_accel(&its, av->ai);
		} else {
			fill_with_current_accel(&its, av->ai);
		}
	}
	// DAT_8026df1c; DAT_8026df20 (1.3) for a traffic car's boxes seen by a car that is not traffic
	// (Car +0x24 != 4).
	float scMe = 1.0f, scIt = (!a->traffic && av_is_traffic(av)) ? 1.3f : 1.0f;
	float sMe = c->speed, sIt = vlen3(o->vel);
	const float aMe = car_forward_accel(c);
	if (c->fwd < 0.0f && (action_backs_up(a->haveAction ? a->action.type : AI_ACTION_CHOOSE) || mine.count == 0)) {
		straight_line_predict(&mine, lookahead_distance(a), c->vel, c->pos, c->heading);  // 0x80059d2c
		sMe = fabsf(sMe);
		scMe = 1.3f;  // DAT_8026df20
	}
	if (o->vel[0] * o->R[0][0] + o->vel[1] * o->R[0][1] + o->vel[2] * o->R[0][2] < 0.0f && av->ai &&
	    (av_is_ai_racer(av) || av_is_traffic(av)) && (action_backs_up(av_action_type(av)) || its.count == 0)) {
		straight_line_predict(&its, av_lookahead(av), o->vel, o->pos, av_heading(av));
		sIt = fabsf(sIt);
		scIt = 1.3f;
	}
	if (sMe < 0.001f)  // DAT_8026df30
		sMe = 0.001f;
	if (sIt < 0.001f)
		sIt = 0.001f;
	if (sMe < 2.0f)  // DAT_8026df34
		scMe = 1.0f;
	if (sIt < 2.0f)
		scIt = 1.0f;
	AiObb mo[DT_MAX_POINTS], io[DT_MAX_POINTS];
	make_obbs(&mine, a->self.bbMin, a->self.bbMax, c->heading, scMe, mo);
	make_obbs(&its, av->bbMin, av->bbMax, av_heading(av), scIt, io);
	DtCar car, oc;
	car_view(a, &car);
	pd_car_view(o, &oc);
	int i = dt_get_first_point(&mine, &car), j = dt_get_first_point(&its, &oc);
	float result = 99999.0f;
	if (i < mine.count && j < its.count && 0.0f <= thresh) {
		float pMe[2] = {c->pos[0], c->pos[1]}, pIt[2] = {o->pos[0], o->pos[1]};
		const float* tMe = mine.pts[i];
		const float* tIt = its.pts[j];
		float T = 0.0f;
		for (;;) {
			const float dMe = vlen2(tMe[0] - pMe[0], tMe[1] - pMe[1]);
			const float dIt = vlen2(tIt[0] - pIt[0], tIt[1] - pIt[1]);
			const float tm = dMe / sMe, ti = dIt / sIt;
			const float st = tm < ti ? tm : ti;
			const float rp[2] = {pIt[0] - pMe[0], pIt[1] - pMe[1]};
			float vi[2] = {tIt[0] - pIt[0], tIt[1] - pIt[1]}, vm[2] = {tMe[0] - pMe[0], tMe[1] - pMe[1]};
			normlen2(vi, vi, sIt);
			normlen2(vm, vm, sMe);
			const float rv[2] = {vi[0] - vm[0], vi[1] - vm[1]};
			const float ov = when_overlap(&mo[i], &io[j], rp, rv);
			if (ov <= st) {
				result = T + ov;
				break;
			}
			const float kMe = fabsf(dMe) <= 1e-5f ? 0.0f : st * sMe / dMe;
			pMe[0] = pMe[0] + (tMe[0] - pMe[0]) * kMe;
			pMe[1] = pMe[1] + (tMe[1] - pMe[1]) * kMe;
			sMe = sMe + st * aMe;
			const float kIt = fabsf(dIt) <= 1e-5f ? 0.0f : st * sIt / dIt;
			pIt[0] = pIt[0] + (tIt[0] - pIt[0]) * kIt;
			pIt[1] = pIt[1] + (tIt[1] - pIt[1]) * kIt;
			sIt = sIt + st * aMe;  // (sic: this car's acceleration)
			if (fabsf(tm - st) > 0.001f) {
				j++;
				if (j < its.count)
					tIt = its.pts[j];
			} else {
				i++;
				if (i < mine.count)
					tMe = mine.pts[i];
			}
			T = T + st;
			if (i >= mine.count || j >= its.count || thresh < T)
				break;
		}
	}
	*tOut = result;
	return result < 99999.0f && fabsf(result - 99999.0f) > 0.001f;
}

// CollisionPredictor::WhoWillThisDriveTargetHit 0x8005a5e0: the car in the list this target
// meets first (but the excluded one), its time in *t.
static const AiAvoidable* who_will_hit(const AiCar* a, float thresh, const DriveTarget* dt, float* t) {
	if (loc_clear(&a->loc) || dt->count < 1 || dt->count > DT_MAX_POINTS)
		return NULL;
	const AiAvoidable* ex = a->exclude;
	const AiAvoidable* who = NULL;
	float best = 99999.0f;
	for (int k = 0; k < a->nearCount; k++) {
		const AiNearby* e = &a->near[k];
		if (!do_we_care(a, e))
			continue;
		float ht = 1234.0f;
		if (fabsf(a->car->speed - 0.0f) > 0.001f && e->av != ex) {
			if (will_i_hit(a, dt, e, thresh, &ht) && ht < best) {
				best = ht;
				who = e->av;
			}
		}
	}
	*t = best;
	return who;
}

// DrivingChoice::IsDriveable 0x8005f258: the choice's target can be built, is not too sharp
// (EstimateScore, x1.2 on the preferred side) and meets no car within `thresh` seconds. (The
// first float and the debug counter: unused.)
static bool is_driveable(AiCar* a, float thresh, const AiChoice* c, DriveTarget* dt, bool pref, float* score,
                         const AiAvoidable** hitAv, float* hitTime, int movement) {
	*score = -1.0f;  // DAT_8026e24c
	*hitAv = NULL;
	*hitTime = 99999.0f;  // DAT_8026e250
	bool r = false;
	if (build_drive_target(a, c, dt, movement) != 0) {
		const float s = estimate_score(a, dt);
		*score = s;
		if (-1.0f < s) {
			if (!pref || dt->clamped) {
				a->exclude = NULL;
			} else {
				*score = s * 1.2f;  // DAT_8026e254
				a->exclude = c->av;
			}
			*hitAv = who_will_hit(a, thresh, dt, hitTime);
			r = thresh < *hitTime;  // (retail also tests the pointer, never NULL)
		}
	}
	return r;
}

// DrivingChoice::GetPreferredSideOfAvoidable 0x80060448: 1 either, 2 left, 3 right.
static int get_preferred_side(const AiCar* a, const AiNearby* e) {
	const int line = a->loc.line;
	const AiNearby* me = near_me(a);
	const float eL = near_get_l(e, line), myL = near_get_l(me, line);
	const float curv = fp_calculate_curvature_at(&a->fp, line, me->closest, -1.0f);  // DAT_8026e2e0
	const float relD = e->D - me->D;
	const bool close = relD - (e->halfD + me->halfD + 5.0f) <= 0.0f;  // DAT_8026e2e4
	int side = 0;
	// Both on the line, far off, in a bend: the inside.
	if (fabsf(myL) <= 1.0f && fabsf(eL) <= 1.0f && 50.0f < relD && 0.12f <= fabsf(curv))
		side = curv > 0.0f ? 3 : 2;
	if (side == 0) {
		if (2.0f <= fabsf(myL - eL) || close)
			side = eL < myL ? 3 : 2;
		else
			side = 1;
	}
	const float wdt = e->halfL + me->halfL + 5.0f;
	const FuturePoint* p = &a->fp.fp[e->closest];
	const bool roomL = fpt_get_min_l(p, line) <= eL - wdt;
	const bool roomR = eL + wdt <= fpt_get_max_l(p, line);
	if (!(side == 1 || side == 2) || roomL) {
		if ((side == 3 || side == 1) && !roomR && roomL && !close)
			side = 2;
	} else if (roomR && !close) {
		side = 3;
	}
	return side;
}

// DrivingChoice::TryToDriveAroundAvoidable 0x8005fd20: keep the present choice if it is still
// driveable, else (when either car is fast) the driving location, else the preferred side of the
// avoidable, else the other; *side: the result is on the preferred side. On failure the target is
// the present choice's (or the location's).
static bool try_to_drive_around(AiCar* a, float thresh, AiChoice* choice, DriveTarget* dt, bool* side,
                                const AiNearby* e, bool b) {
	const int pref = get_preferred_side(a, e);
	const DriveTarget save = *dt;
	AiChoice orig;
	if (choice->type != 0)
		orig = *choice;
	else
		choice_set(&orig, 0, NULL, false, 0.0f);
	AiChoice loc;
	set_choice_driving_location(&loc);
	float s0 = -1.0f, sc;
	const AiAvoidable* hit;
	float ht;
	const bool fast = 20.0f < vlen3(e->av->car->vel) || 20.0f < a->car->speed;
	bool ok = false;
	if (b && (orig.type != 1 || fast) && choice_is_valid(a, &orig) &&
	    (!choice_is_side(orig.type) || orig.av == e->av)) {
		const bool flag = are_equal(pref, orig.type);
		*dt = save;
		if (is_driveable(a, thresh, &orig, dt, flag, &s0, &hit, &ht, 0)) {
			*side = flag;
			ok = true;
		}
	}
	if (!ok && fast && (!b || !choice_is_equal(&loc, &orig))) {
		*dt = save;
		if (is_driveable(a, thresh, &loc, dt, false, &sc, &hit, &ht, 0)) {
			*choice = loc;
			*side = false;
			ok = true;
		}
	}
	if (!ok) {
		const int t1 = are_equal(pref, 2) ? 2 : 3;
		AiChoice first = {0}, second = {0};  // DrivingChoice::DrivingChoice: none
		choice_set(&first, t1, e->av, false, 0.0f);
		choice_set(&second, t1 == 2 ? 3 : 2, e->av, false, 0.0f);
		if ((!b || !choice_is_equal(&first, &orig)) && (fast || is_enough_room(a, &first))) {
			*dt = save;
			if (is_driveable(a, thresh, &first, dt, true, &sc, &hit, &ht, 0)) {
				*choice = first;
				*side = true;
				ok = true;
			}
		}
		if (!ok && (!b || !choice_is_equal(&second, &orig)) && (fast || is_enough_room(a, &second))) {
			*dt = save;
			if (is_driveable(a, thresh, &second, dt, false, &sc, &hit, &ht, 0)) {
				*choice = second;
				*side = false;
				ok = true;
			}
		}
	}
	if (!ok) {
		const AiChoice c = (!choice_is_valid(a, &orig) || fabsf(s0 - -1.0f) <= 0.001f) ? loc : orig;
		build_drive_target(a, &c, dt, 2);
		*choice = c;
	}
	fixup_exclude(a, choice, dt, *side);
	return ok;
}

// ---- AIAction ----------------------------------------------------------------------------------

// AIAction::AIAction 0x8004f2d8 with AIPlan::SetTimeout 0x80062400.
static void action_init(AiAction* x, const AiWorld* w, int type, float lifetime, int score) {
	memset(x, 0, sizeof *x);
	dt_init(&x->dt);
	x->lifetime = lifetime;
	x->timeout = 0.0f <= lifetime;
	x->start = (uint32_t)(int)((float)(int32_t)w->tick * 0.00025f * 4000.0f + 0.5f);
	x->type = type;
	x->score = score;
	x->time = x->speed = x->p3 = 0.0f;  // DAT_8026d0b8
	x->speedBool = true;
	x->nitrous = false;
	x->status = 0;
	x->useLineSpeed = true;
	x->catchUp = true;
}

static void make_just_drive(AiAction* x, const AiWorld* w, float lifetime, int score) {
	action_init(x, w, AI_ACTION_JUST_DRIVE, lifetime, score);  // 0x80051484
	x->tick1e8 = 0;
}

static void make_get_unstuck(AiAction* x, const AiWorld* w, float lifetime, float minLife, int score) {
	action_init(x, w, AI_ACTION_GET_UNSTUCK, lifetime, score);  // 0x800532f4
	x->hasMinLife = !(fabsf(minLife - -1.0f) <= 0.001f);
	x->tick1e8 = w->tick;
	x->minLife = minLife;
}

static void make_accident_recovery(AiAction* x, const AiWorld* w, float lifetime, int score) {
	action_init(x, w, AI_ACTION_ACCIDENT_RECOVERY, lifetime, score);  // 0x80054350
	x->resetAsked = false;
	x->tick1e8 = w->tick;
}

static void make_end_of_race(AiAction* x, const AiWorld* w, float lifetime, int score) {
	action_init(x, w, AI_ACTION_END_OF_RACE, lifetime, score);  // 0x80055e08
	x->tick1e8 = 0;
}

// GetHeadingClassification 0x8004fa24: 0 fine, 1 heading off the road, 2 off the road and
// going backwards.
static int get_heading_classification(const AiCar* a, bool checkSteer) {
	const CarSim* c = a->car;
	const TrackRoutePoint* pt = a->loc.point;
	const float pos[2] = {c->pos[0], c->pos[1]};
	int cls = 0;
	if (fabsf(c->speed) <= 1.0f) {
		const float ahead[2] = {pos[0] + ai_bcos(c->heading) * 2.0f, pos[1] + ai_bsin(c->heading) * 2.0f};
		const float la = point_l(pt, ahead), ln = point_l(pt, pos);
		const float rA = pt->widthRight - la;
		const float lA = pt->widthLeft + la;
		if ((0.0f <= rA || 0.0f <= rA - (pt->widthRight - ln)) && (0.0f <= lA || 0.0f <= lA - (pt->widthLeft + ln)))
			cls = 0;
		else
			cls = 1;
	} else {
		const float ahead[2] = {pos[0] + c->vel[0] * 0.1f, pos[1] + c->vel[1] * 0.1f};
		const float la = point_l(pt, ahead), ln = point_l(pt, pos);
		const float lA = pt->widthLeft + la;
		const float lN = pt->widthLeft + ln;
		const float lat = (lA - lN) / 0.1f;
		const float rN = pt->widthRight - ln;
		float t;
		if (lat <= 0.001f || rN <= 0.0f || lN <= 0.0f) {
			t = 99999.0f;
			if (0.001f < lat && 0.0f < lN && 0.0f < rN)
				t = lN / lat;  // dead in retail too
		} else {
			t = rN / lat;
		}
		bool fwdTest = true;
		if (1.0f < t) {
			if (0.0f <= rN || rN <= pt->widthRight - la) {
				if (0.0f <= lN || lN <= lA)
					fwdTest = false;
			}
		}
		if (fwdTest)
			cls = c->fwd <= 0.0f ? 2 : 1;
	}
	if (cls == 1) {
		bool ahead = false;
		if (checkSteer) {
			DtCar car;
			car_view(a, &car);
			const float p[3] = {a->pd.steerTo[0], a->pd.steerTo[1], 0.0f};
			ahead = dt_is_point_ahead_of_car(&car, 0.5f, p);
		}
		if (ahead)
			cls = 0;
	}
	if (cls == 2) {
		float u[2], v[2];
		const float f2[2] = {c->R[0][0], c->R[0][1]};
		ai_normalize2(u, f2);
		ai_normalize2(v, pt->fwd);
		if (0.342f < u[0] * v[0] + u[1] * v[1])
			cls = 0;
	}
	return cls;
}

// --- GetUnstuck (0x800532f4..0x80053d8c)

// AIActionGetUnstuck::CalculateScore 0x80053424.
static int get_unstuck_score(AiCar* a) {
	const CarSim* c = a->car;
	bool stuck = false;
	// Avoidable::IsOnTheGround 0x80182974: always for a racer (Car +0x24 3).
	if (!grace_period_active(a) && !loc_clear(&a->loc)) {
		const TrackRoutePoint* pt = a->loc.point;
		if (20.0f <= point_oob(pt, point_l(pt, c->pos)))
			stuck = true;
		if (!stuck && c->speed <= 25.0f && get_heading_classification(a, true) == 1)
			stuck = true;
		// A class-0 collision over 0.4 s old while under 5 m/s: not yet (collisions).
	}
	if (!stuck)
		return -1;
	find_where_i_am(a, true);
	return 500;
}

// GetGoalTrackRoutePoint 0x800536c4 / GetGoalPoint 0x8005378c: three points on, on the line.
static void get_unstuck_goal(const AiCar* a, float out[3]) {
	const TrackRoute* r = a->loc.route;
	int i = tr_point_index(r, a->loc.point) + 3;
	if (i > r->numPoints - 1)
		i = r->numPoints - 1;  // NFSUG-3DS: retail runs off the route's end
	const TrackRoutePoint* pt = &r->points[i];
	tr_point_get_forward_position3(pt, out, 0.0f, (float)pt->lineOffset[a->loc.line] * (1.0f / 256.0f));
}

// HasBeenAccomplished 0x80053810.
static bool get_unstuck_accomplished(const AiCar* a, const AiAction* x) {
	if (x->hasMinLife && secs_since(a->world, x->tick1e8) < x->minLife)
		return false;
	float g[3];
	get_unstuck_goal(a, g);
	float d[2] = {g[0] - a->car->pos[0], g[1] - a->car->pos[1]};
	ai_normalize2(d, d);
	float f[2];
	const float f0[2] = {a->car->R[0][0], a->car->R[0][1]};
	ai_normalize2(f, f0);
	// (A recent class-0 collision under DAT_8026d684 m/s vetoes it: not yet.)
	return 0.9f <= f[0] * d[0] + f[1] * d[1];
}

// HasFailed 0x80053a6c.
static bool get_unstuck_failed(const AiCar* a, const AiAction* x) {
	if (loc_clear(&a->loc))
		return true;
	if (x->hasMinLife && secs_since(a->world, x->tick1e8) < x->minLife)
		return false;
	if (get_heading_classification(a, true) == 2)
		return true;
	return false;  // a class-1 collision while slow: not yet
}

// CalculatePointsToDrive 0x80053c5c: reverse toward a point three ahead.
static void get_unstuck_points(AiCar* a, AiAction* x) {
	if (a->choice.type != 1)
		set_choice_driving_location(&a->choice);
	DtCar car;
	car_view(a, &car);
	dt_clear(&x->dt, 0.0f, &car);
	x->useLineSpeed = false;
	x->p3 = 0.0f;
	x->catchUp = false;
	x->pointsValid = true;
	x->speedBool = true;
	if (!loc_clear(&a->loc)) {
		float g[3];
		get_unstuck_goal(a, g);
		dt_add_point(&x->dt, g, a->loc.route->number, tr_point_index(a->loc.route, a->loc.point), a->loc.line, false, NULL);
		fill_up_drive_target(a, &x->dt, 1.0f, 0.0f, 99999.0f, 2);
		x->speed = AI_CAR_TYPE_RACER == 3 ? -15.0f : -6.0f;  // DAT_8026d6f8 / DAT_8026d6fc
	} else {
		x->pointsValid = false;
	}
}

// AIDriver::GetMinLifetimeForGetUnstuck 0x80068a7c.
static float get_min_lifetime_for_get_unstuck(const AiCar* a) {
	if (0.0f < controller_oob(a) && ai_average_full(&a->unstuckAvg) && a->unstuckAvg.avg < 0.2f)
		return 1.6f;
	return 1.3f;
}

// AIDriver::AllowedToCallGetUnstuckAction 0x80068a20.
static bool allowed_to_call_get_unstuck(const AiCar* a) {
	return 6.0f < secs_since(a->world, a->lastUnstuck);
}

// --- AccidentRecovery (0x80054350..0x800546e4)

// SortOfParallelToTrack 0x80054480: the car's up row against world up.
static bool sort_of_parallel(const CarSim* c, float thresh) {
	float u[3];
	ai_normalize3(u, c->R[2]);
	return thresh < u[2] * 1.0f + u[0] * 0.0f + u[1] * 0.0f;
}

static int accident_recovery_score(const AiCar* a) {  // 0x8005442c
	if (a->car->wheelsDown < 2 && !sort_of_parallel(a->car, 0.707f))
		return 500;
	return -1;
}

static void accident_recovery_points(AiCar* a, AiAction* x) {  // 0x800545e0
	if (a->choice.type != 1)
		set_choice_driving_location(&a->choice);
	build_drive_target(a, &a->choice, &x->dt, 2);
	x->speedBool = false;
	x->time = x->speed = x->p3 = 0.0f;
	x->useLineSpeed = false;
	x->pointsValid = true;
	if (5.0f <= secs_since(a->world, x->tick1e8) && !x->resetAsked) {
		a->car->resetRequest = true;  // Car::PleaseResetMeLater
		x->resetAsked = true;
	}
}

// --- Draft (0x800517b4..0x80051abc)

static void make_draft(AiAction* x, const AiWorld* w, float lifetime, int score) {
	action_init(x, w, AI_ACTION_DRAFT, lifetime, score);  // 0x800517b4
}

// AIActionDraft::CalculatePointsToDrive 0x800518c8: the line, slowing (below the speed it holds)
// to 20 m less than the gap behind a racing car right ahead within 6 m.
static void draft_points(AiCar* a, AiAction* x) {
	if (a->choice.type != 1) {
		a->loc.line = a->carClass;  // GetDrivingLineNumberForCar
		choice_set(&a->choice, 1, NULL, false, 0.0f);
	}
	build_drive_target(a, &a->choice, &x->dt, 0);
	x->catchUp = true;
	x->p3 = 0.0f;
	x->useLineSpeed = true;
	x->speedBool = true;
	const AiNearby* e = near_ahead(a, a->myIndex);
	if (e && av_is_race_car(e->av)) {
		const float relL = near_rel_l(a, e, a->loc.line), relD = near_rel_d(a, e);
		if (fabsf(relL) < near_me(a)->halfL + e->halfL && relD < 6.0f) {  // DAT_8026d380
			const float s = vlen3(e->av->car->vel) - (20.0f - relD);    // DAT_8026d390
			if (s < x->speed) {
				x->speed = s;
				x->time = 0.0f;
				x->useLineSpeed = false;
			}
		}
	}
	x->pointsValid = true;
}

// --- Pass (0x80051adc..0x80052384)

static void make_pass(AiAction* x, const AiWorld* w, float lifetime, int score, float f, const AiAvoidable* av) {
	action_init(x, w, AI_ACTION_PASS, lifetime, score);  // 0x80051adc
	x->av = av;
	x->passF = f;
	x->passTick = w->tick;
}

// AIActionPass::SideOfAvoidableIsOkay 0x800520e0: a fast car is passed only on the preferred side
// (or by the driving location); a traffic car on either.
static bool pass_side_ok(const AiNearby* e, const AiChoice* c, bool side) {
	if (av_is_traffic(e->av))
		return true;
	return vlen3(e->av->car->vel) <= 20.0f || c->type == 1 || side;
}

// AIActionPass::CalculateScore 0x80051bd8: 200 when, 5 s into the race, a car ahead that this one
// can catch (3 s) can be driven around; *av and *choice: the car and the way round.
static int pass_score(AiCar* a, const AiAvoidable** av, AiChoice* choice) {
	const AiWorld* w = a->world;
	const float t = race_started(w) ? secs_since(w, w->raceStartTick) : -1.0f;  // DAT_8026d3b4
	bool found = false;
	if (5.0f < t && a->myIndex != -1) {  // DAT_8026d3b8
		// (CalculateMaxAcceleration: CanICatchThisAvoidable's unused bound.)
		for (int i = 0; i < a->myIndex && !found; i++) {
			const AiNearby* e = &a->near[i];
			const float relL = near_rel_l(a, e, a->loc.line), relD = near_rel_d(a, e);
			// (sic, lfs f2, 4(r31) at 0x80051d14: alongVel is its speed less this car's, negative
			// when closing, so a slower car ahead is reached only by the acceleration term or close up.)
			if (!(0.0f < relD && relL < relD + relD && can_i_catch(relD, e->alongVel, e->av, a->car)))
				continue;
			DriveTarget tmp;
			dt_init(&tmp);
			bool side = false;
			*choice = a->choice;
			if (try_to_drive_around(a, 2.0f, choice, &tmp, &side, e, true) && pass_side_ok(e, choice, side)) {
				found = true;  // r13 - 0x78f0
				*av = e->av;
			}
		}
	}
	return found ? 200 : -1;
}

// AIActionPass::HasBeenAccomplished 0x80051dfc: re-aim at a new car when the lead changed; done 3 s
// on once the car is gone or 10 m behind.
static bool pass_accomplished(AiCar* a, AiAction* x) {
	const AiWorld* w = a->world;
	if (0 < a->nearCount && a->near[0].av != x->av) {
		AiChoice c;
		choice_set(&c, 0, NULL, false, 0.0f);
		const AiAvoidable* av = NULL;
		if (-1 < pass_score(a, &av, &c) && !choice_is_equal(&a->choice, &c)) {
			a->choice = c;
			x->av = av;
			x->passTick = w->tick;
		}
	}
	if (3.0f <= secs_since(w, x->passTick)) {  // DAT_8026d3d4
		const AiNearby* e = near_find(a, x->av);
		return !e || near_rel_d(a, e) < -(near_me(a)->halfD + e->halfD + 10.0f);  // DAT_8026d3d8
	}
	return false;
}

// AIActionPass::HasFailed 0x80051ff0: the car is gone, or 3 s on it is still ahead and out of reach.
static bool pass_failed(const AiCar* a, const AiAction* x) {
	const AiNearby* e = near_find(a, x->av);
	if (!e)
		return true;
	if (3.0f < secs_since(a->world, x->passTick)) {  // DAT_8026d3fc
		const float relD = near_rel_d(a, e);
		if (0.0f < relD)  // DAT_8026d400
			return !can_i_catch(relD, e->alongVel, e->av, a->car);
	}
	return false;
}

// --- nitrous: AICarController 0x8004d91c..0x8004dc14, AIDriver 0x80068b10..0x80069940 and
// AIAction::MaybeUseNitrous 0x80050834. The skill's row of TheDifficultyInfo: +0x3b4 the time
// between burns (35 s; 30 at the top skill), +0x3b8 that on the last lap (17 s / 15 s), +0x3bc the
// shortest burn before letting go (0.7 s / 0.5 s), +0x3c0 the longest burn (1 s), +0x3d1 a drag
// race's gear threshold less one, +0x3d2 a car-timer gate (0 for every skill in the shipped data).

static int skill_row(const AiCar* a) {  // GetSkillLevel (vtable +0xbc), at least 0
	return a->skill > 0 ? a->skill : 0;
}

// AICarController::AreDriveWheelsSlipping 0x8004db54: the drive wheels' mean |slip| over 2.
static bool drive_wheels_slipping(const AiCar* a) {
	int n = 0;
	float sum = 0.0f;  // DAT_8026cff8
	for (int i = 0; i < 4; i++) {
		if (carsim_is_drive_wheel(a->car, i)) {
			n++;
			sum += fabsf(carsim_wheel_slip(a->car, i));
		}
	}
	if (n > 0)
		sum /= (float)n;
	return 2.0f < sum;  // DAT_8026d008
}

// AICarController::IsCloseToShiftingGears 0x8004da68: the RPM outside [the gear's shift-down
// RPM, 95% of the way up to its shift-up RPM]. TestRPM (0x803c0ea4) is 100: the car's own RPM.
// Car +0x28 3 reads the MellowMover's table (mover +0x24 +0x19c / +0x1c0); NFSUG-3DS: no
// MellowMover (aidriver.h), so the DriveTrain's as for the PhysicsMover. Other movers: false.
static bool close_to_shifting_gears(const AiCar* a) {
	if (a->movement != AI_MOVE_PHYSICS && a->movement != AI_MOVE_MELLOW)
		return false;
	float down, up;
	carsim_shift_rpms(a->car, carsim_gear(a->car), &down, &up);
	const float limit = (up - down) * 0.95f + down;  // DAT_8026cff0
	const float rpm = carsim_rpm(a->car);
	float v = rpm;
	if (rpm - down < 0.0f)
		v = down;
	if (limit - v < 0.0f)
		v = limit;
	return rpm != v;
}

// AICarController::ShortTermCanUseNitrousRightNow 0x8004d91c: all four wheels down (Car +0x3c8),
// no wall in the car's Collisions, the drive wheels gripping, in the threshold gear or above
// (a road race: AICarControllerGearThresholdForUsingNitrousInCircuitRace 0x803c0dc0, 2 = first)
// and not about to shift.
static bool short_term_can_use_nitrous(const AiCar* a) {
	const AiWorld* w = a->world;
	if (carsim_wheels_on_ground(a->car) != 4 || a->wallContact || drive_wheels_slipping(a))
		return false;
	const int threshold = w->drag ? diff_byte(w, 0x3d1 + skill_row(a) * 0x54) + 1 : 2;  // 0x803077dd
	return threshold <= carsim_gear(a->car) && !close_to_shifting_gears(a);
}

// AIDriver::CanUseNitrousRightNow 0x80068b10 (vtable +0xf8; TrafficController's 0x8018fc38 is
// false). DrivingInformation's car location, FuturePoints and own NearbyAvoidable are the AI's.
static bool can_use_nitrous_right_now(AiCar* a) {
	AiWorld* w = a->world;
	CarSim* c = a->car;
	const int s = skill_row(a);
	// Car +0x28 == 4 (the BeltMover) is false: not ported, never the movement here.
	if (!w->drag) {
		float pct = tp_compare_percent_distances(a->coord.percent * 100.0f, w->startPercent);  // DAT_8026eb10
		if (pct < 0.0f)
			pct = pct + 100.0f;
		const bool lastLap = a->lapsDone == w->laps - 1;
		const bool late = lastLap && 0.75f < pct / 100.0f;  // DAT_8026eb18
		if (diff_byte(w, 0x3d2 + s * 0x54)) {  // 0x803077de (set for skills 5..7)
			// Keep the last second for the end: Car +0x3f4 / +0x3f8 are CarState +0x3b4 / +0x3b8
			// (what is left, the burn's start); what is left after this burn, at most 1 s
			// (DAT_8026eb2c), and not late: no nitrous. Unset Timers read 0 (DAT_8026eb14).
			int total, left, start, now;
			carsim_nitrous_timers(c, &total, &left, &start, &now);
			const float have = timer_running(left) ? (float)left * 0.00025f : 0.0f;  // DAT_8026eb28
			const float burnt = timer_running(start) ? (float)now * 0.00025f - (float)start * 0.00025f : 0.0f;
			if (have - burnt <= 1.0f && !late)
				return false;
		}
		if (carsim_nitrous_on(c) && diff_float(w, 0x3c0 + s * 0x54, 1.0f) <= secs_since(w, a->nosStarted))
			return false;  // burned the longest burn (0x803077cc)
		float wait = diff_float(w, (lastLap ? 0x3b8 : 0x3b4) + s * 0x54, 35.0f);  // 0x803077c4 / c0
		if (late)
			wait = 0.0f;
		if (!carsim_nitrous_on(c) && secs_since(w, a->nosStopped) <= wait)
			return false;  // too soon after the last burn
		// Behind the line's speed (or in a forwards traffic lane), or the line speeds ahead have
		// kept rising for over 1 s.
		// NFSUG-3DS: no driving line (-1) reads as no speed and nothing rising (retail reads
		// before the point's speed bytes).
		const int line = a->loc.line;
		bool behind = false, rising = false;
		float lineSpeed = 50.0f;  // GetLineSpeed 0x801aea54: DAT_80289244 when clear
		if (!loc_clear(&a->loc))
			lineSpeed = line >= 0 ? (float)a->loc.point->lineSpeed[line] : 0.0f;
		if (tr_is_forwards_traffic_lane(line))
			behind = true;
		else if (0.001f < lineSpeed)  // DAT_8026eb30
			behind = carsim_speed(c) / lineSpeed < 0.8f;  // DAT_8026eb34
		const int start = a->myIndex >= 0 ? a->near[a->myIndex].closest : 0;
		if (line < 0 || !fp_are_driving_line_speeds_increasing_monotonically(&a->fp, line, start))
			a->nosRising = 0;
		else if (!timer_running((int)a->nosRising))
			a->nosRising = w->tick;
		if (timer_running((int)a->nosRising))
			rising = 1.0f < secs_since(w, a->nosRising);  // DAT_8026eb2c
		if (!behind && !rising)
			return false;
	}
	return short_term_can_use_nitrous(a);
}

// AIDriver::CanDisengageNitrousRightNow 0x80069008 (vtable +0x120): a drag race, or the burn is
// past its shortest (+0x3bc).
static bool can_disengage_nitrous(const AiCar* a) {
	const AiWorld* w = a->world;
	if (w->drag)
		return true;
	return diff_float(w, 0x3bc + skill_row(a) * 0x54, 0.7f) < secs_since(w, a->nosStarted);  // 0x803077c8
}

// AIAction::MaybeUseNitrous 0x80050834: +0x1dc set when an AI racer (DriverInfo +4 == 2) is not
// burning and its controller can use the nitrous now.
static void maybe_use_nitrous(AiCar* a, AiAction* x) {
	x->nitrous = false;
	if (a->pd.driverType == AI_DRIVER_RACER && !carsim_nitrous_on(a->car) && can_use_nitrous_right_now(a))
		x->nitrous = true;
}

// AICarController::Think's two stops (0x8004bbf0 between thinks with the short-term test,
// 0x8004bf04 in the think with the full one): an AI racer's burn that may stop, stops
// (StopNitrous, then JustStoppedNitrous: vtable +0x108).
static void maybe_stop_nitrous(AiCar* a, bool shortTerm) {
	CarSim* c = a->car;
	if (a->pd.driverType != AI_DRIVER_RACER || !carsim_nitrous_on(c))
		return;
	if ((shortTerm ? short_term_can_use_nitrous(a) : can_use_nitrous_right_now(a)) || !can_disengage_nitrous(a))
		return;
	carsim_stop_nitrous(c);
	a->nosStopped = a->world->tick;
}

// AIActionPass::CalculatePointsToDrive 0x800521d0.
static void pass_points(AiCar* a, AiAction* x) {
	dt_clear(&x->dt, 0.0f, NULL);
	x->speedBool = true;
	x->useLineSpeed = false;
	x->catchUp = true;
	x->pointsValid = true;
	const AiNearby* e = near_find(a, x->av);
	if (!e) {
		if (a->choice.type != 1)
			choice_set(&a->choice, 1, NULL, false, 0.0f);
		build_drive_target(a, &a->choice, &x->dt, 2);
		x->useLineSpeed = true;
		x->pointsValid = false;
	} else if (near_rel_d(a, e) <= 0.0f) {
		if (a->choice.type != 1)
			choice_set(&a->choice, 1, NULL, false, 0.0f);
		float s, ht;
		const AiAvoidable* hit;
		is_driveable(a, 2.0f, &a->choice, &x->dt, false, &s, &hit, &ht, 2);
		x->useLineSpeed = true;
	} else {
		bool side = false;
		try_to_drive_around(a, 2.0f, &a->choice, &x->dt, &side, e, true);
		x->useLineSpeed = true;
		if (fabsf(e->alongVel - 0.0f) <= 5.0f)  // DAT_8026d450
			maybe_use_nitrous(a, x);
	}
}

// --- Block (0x80052510..0x80052bd4)

static void make_block(AiAction* x, const AiWorld* w, float lifetime, int score, const AiAvoidable* av) {
	action_init(x, w, AI_ACTION_BLOCK, lifetime, score);  // 0x80052510
	x->av = av;
}

// TheDifficultyInfo's per-personality block table (0x80307ad4: +0x6c8, 8 bytes each): the score and
// whether the gap is measured between the cars' ends.
static int block_score_for(const AiCar* a) {
	return diff_int(a->world, 0x6c8 + a->personality * 8, -1);
}

static bool block_gap_flag(const AiCar* a) {
	return diff_byte(a->world, 0x6cc + a->personality * 8) != 0;
}

// AIActionBlock::CalculateScore 0x800525c0: the first racing car behind doing 10 m/s or more, on
// the road and on the points, under 50 m back and not dropping away at 5 m/s: blocked when it
// arrives within 2 s (30 s for a player), or a player within 35 m.
static int block_score(const AiCar* a, const AiAvoidable** av) {
	*av = NULL;
	if (grace_period_active(a) || a->myIndex == -1)
		return -1;
	const FuturePoints* f = &a->fp;
	const AiNearby* cand = NULL;
	const AiNearby* cand2 = NULL;
	for (int i = a->myIndex + 1; i < a->nearCount; i++) {
		const AiNearby* e = &a->near[i];
		if (!av_is_race_car(e->av) || !(10.0f <= vlen3(e->av->car->vel)))  // DAT_8026d4e4
			continue;
		const bool player = av_is_player(e->av);
		const float oob = fpt_get_amount_out_of_bounds(&f->fp[e->closest], near_get_l(e, 0), 0);
		float relD = near_rel_d(a, e);
		const float rv = e->alongVel;
		if (block_gap_flag(a))
			relD = relD - (e->halfD + near_me(a)->halfD);
		if (oob < 0.0f && relD < 0.0f) {
			const float first = f->count != 0 ? f->fp[0].dist : 0.0f;
			if (first < e->D && -50.0f < relD && -5.0f < rv) {  // DAT_8026d4e8 / DAT_8026d4ec
				if (0.001f < rv) {                                 // DAT_8026d4f0
					const float lim = player ? 30.0f : 2.0f;       // DAT_8026d4f4 / DAT_8026d4f8
					const float tt = fabsf(relD / rv);
					if (tt <= lim && tt < 99999.0f)  // DAT_8026d4cc
						cand = e;
				}
				if (player && -35.0f < relD)  // DAT_8026d4d0
					cand2 = e;
			}
		}
		break;
	}
	const AiNearby* pick = cand ? cand : cand2;
	if (!pick)
		return -1;
	*av = pick->av;
	return block_score_for(a);
}

// AIActionBlock::HasBeenAccomplished 0x800528d8: done when there is nothing to block; else follow
// the car to block.
static bool block_accomplished(const AiCar* a, AiAction* x) {
	const AiAvoidable* av = NULL;
	if (block_score(a, &av) < 0)
		return true;
	if (av != x->av)
		x->av = av;
	return false;
}

// AIActionBlock::HasFailed 0x800529a8: the car is in the list ahead of the FuturePoints' start
// (D > 0, DAT_8026d50c).
static bool block_failed(const AiCar* a, const AiAction* x) {
	const AiNearby* e = near_find(a, x->av);
	return e && 0.0f < e->D;
}

// AIActionBlockSpeedToLineOffsetGraph (r13 - 0x59a0): the lateral rate by the seconds until the car
// arrives.
static const float s_blockGraph[2][2] = {{2.0f, 1.0f}, {10.0f, 0.25f}};

// AIActionBlock::CalculatePointsToDrive 0x80052a04: onto the car's offset, the faster the sooner
// it arrives, at full speed. (SetArtificialColour: cosmetic, not ported.)
static void block_points(AiCar* a, AiAction* x) {
	const float margin = block_gap_flag(a) ? 1.0f : 0.0f;  // DAT_8026d54c / DAT_8026d548
	float target = 0.0f;
	float rate = s_blockGraph[0][1];  // DAT_80306d24
	const AiNearby* e = near_find(a, x->av);
	if (e) {
		target = near_get_l(e, a->loc.line);
		choice_set(&a->choice, 1, NULL, false, 0.0f);
		dt_clear(&x->dt, 0.0f, NULL);
		const float relD = near_rel_d(a, e);
		if (10.0f <= relD) {  // DAT_8026d554
			if (0.001f < fabsf(e->alongVel))  // DAT_8026d558
				rate = ai_graph_value(s_blockGraph, 2, relD / e->alongVel);
		} else {
			rate = s_blockGraph[0][1];
		}
	}
	fill_up_drive_target(a, &x->dt, margin, target, rate, 1);
	x->pointsValid = true;
	x->speed = 1000.0f;  // AICarController vtable +0xc4: GetMaxSpeed
	x->time = 0.0f;
	x->p3 = 2.0f;  // DAT_8026d55c
	x->useLineSpeed = x->speedBool = x->catchUp = true;
}

// --- the action's virtuals

// HasExpired (JustDrive 0x80051544, Draft 0x80051854, Pass 0x80051f84, Block 0x8005293c,
// GetUnstuck 0x80053a00, AccidentRecovery 0x8005456c, EndOfRace 0x80055ec8): all the same.
static bool action_expired(const AiCar* a, const AiAction* x) {
	return x->lifetime < secs_since(a->world, x->start) && x->timeout;
}

static bool action_failed(const AiCar* a, const AiAction* x) {
	switch (x->type) {
	case AI_ACTION_GET_UNSTUCK:
		return get_unstuck_failed(a, x);
	case AI_ACTION_PASS:
		return pass_failed(a, x);
	case AI_ACTION_BLOCK:
		return block_failed(a, x);
	default:  // JustDrive 0x800515b0, Draft: the base AIAction's
		return false;
	}
}

static bool action_accomplished(AiCar* a, AiAction* x) {
	switch (x->type) {
	case AI_ACTION_GET_UNSTUCK:
		return get_unstuck_accomplished(a, x);
	case AI_ACTION_ACCIDENT_RECOVERY:  // 0x8005450c
		return x->resetAsked || (a->car->wheelsDown == 4 && sort_of_parallel(a->car, 0.707f));
	case AI_ACTION_PASS:
		return pass_accomplished(a, x);
	case AI_ACTION_BLOCK:
		return block_accomplished(a, x);
	default:  // JustDrive 0x8005153c, Draft 0x8005184c, EndOfRace 0x80055ec0
		return false;
	}
}

// AIAction::UpdateStatus 0x800508c0.
static void update_status(AiCar* a, AiAction* x) {
	x->status = 0;
	if (action_expired(a, x))
		x->status = 3;
	if (action_failed(a, x))
		x->status = 2;
	if (action_accomplished(a, x))
		x->status = 1;
}

// CleanUp (JustDrive 0x80051794, Draft 0x80051abc, Pass 0x80052384, Block 0x80052bd4,
// AccidentRecovery 0x800546e4: AIAction::CleanUp 0x8004f858, SetArtificialColour only).
static void action_clean_up(AiCar* a, AiAction* x) {
	if (x->type == AI_ACTION_GET_UNSTUCK) {  // 0x80053d8c
		find_where_i_am(a, true);
		pd_clear_steering_memory(&a->pd);  // PsychoDriver vtable +0xc4
	} else if (x->type == AI_ACTION_END_OF_RACE) {  // 0x80055fb4
		a->pd.ebrakeTimer = -1.0f;  // DAT_8026da70
		a->pd.collTimer = -1.0f;
		pd_set_jstop(&a->pd, false);
	}
}

// AIActionJustDrive::CalculatePointsToDrive 0x800515b8: every 3 s, off the driving location, try
// back onto it.
static void just_drive_points(AiCar* a, AiAction* x) {
	bool back = false;
	if (3.0f <= secs_since(a->world, x->tick1e8)) {  // DAT_8026d31c
		x->tick1e8 = a->world->tick;
		if (a->choice.type != 1) {
			DriveTarget tmp;
			dt_init(&tmp);
			AiChoice loc;
			set_choice_driving_location(&loc);
			float s, ht = 99999.0f;  // DAT_8026d324
			const AiAvoidable* hit = NULL;
			back = is_driveable(a, 2.0f, &loc, &tmp, false, &s, &hit, &ht, 0);  // r13 - 0x78f0
			if (back) {
				a->choice = loc;
				a->loc.line = a->carClass;
				x->dt = tmp;
			}
		}
	}
	if (!back) {
		if (a->choice.type != 1) {
			a->loc.line = a->carClass;
			choice_set(&a->choice, 1, NULL, false, 0.0f);
		}
		build_drive_target(a, &a->choice, &x->dt, 0);
	}
	maybe_use_nitrous(a, x);
	x->pointsValid = true;
	x->p3 = 0.0f;
	x->useLineSpeed = x->speedBool = x->catchUp = true;
}

// CalculatePointsToDrive.
static void action_points(AiCar* a, AiAction* x) {
	switch (x->type) {
	case AI_ACTION_JUST_DRIVE:
		just_drive_points(a, x);
		break;
	case AI_ACTION_DRAFT:
		draft_points(a, x);
		break;
	case AI_ACTION_PASS:
		pass_points(a, x);
		break;
	case AI_ACTION_BLOCK:
		block_points(a, x);
		break;
	case AI_ACTION_GET_UNSTUCK:
		get_unstuck_points(a, x);
		break;
	case AI_ACTION_ACCIDENT_RECOVERY:
		accident_recovery_points(a, x);
		break;
	case AI_ACTION_END_OF_RACE:  // 0x80055f3c
		// MakeNewChoice(2, ...) picks a side of the cars around (AvoidAvoidable's: not yet); the
		// current choice's target here.
		build_drive_target(a, &a->choice, &x->dt, 0);
		x->pointsValid = true;
		x->p3 = x->speed = x->time = 0.0f;
		x->useLineSpeed = false;
		x->speedBool = x->catchUp = true;
		break;
	default:
		break;
	}
}

// ---- the goal and the controller ----------------------------------------------------------------

// AIGoalWinRoadRace::ChooseNewAction 0x8004e858: the first action whose score beats `minScore`,
// else the default (CreateDefaultAction 0x8004ecb0).
static void goal_choose_new_action(AiCar* a, AiAction* out, int curType, int minScore) {
	const AiWorld* w = a->world;
	int s;
	if (curType != AI_ACTION_GET_UNSTUCK && minScore <= 500 && allowed_to_call_get_unstuck(a) &&
	    (s = get_unstuck_score(a)) > -1) {
		const float minLife = get_min_lifetime_for_get_unstuck(a);
		a->lastUnstuck = w->tick;  // JustCalledGetUnstuckAction 0x8004d7ac
		make_get_unstuck(out, w, 5.0f, minLife, s);
		return;
	}
	// PickRouteToAvoidAnimation (600): not yet (animations). IJustGotHit (400): not yet (no
	// per-car collision records). AvoidCrossTraffic: not yet (traffic). AvoidAvoidable (its
	// MakeNewChoice / TryChoice and ShouldWeAvoidThisAvoidable on the impact time): not yet.
	if (curType != AI_ACTION_ACCIDENT_RECOVERY && minScore <= 500 && (s = accident_recovery_score(a)) > -1) {
		make_accident_recovery(out, w, -1.0f, s);  // DAT_8026d07c
		return;
	}
	const AiAvoidable* av = NULL;
	if (curType != AI_ACTION_BLOCK && minScore <= block_score_for(a) && (s = block_score(a, &av)) > -1) {
		make_block(out, w, -1.0f, s, av);
		return;
	}
	if (curType != AI_ACTION_PASS && minScore <= 200) {  // r13 - 0x4d34
		AiChoice c = a->choice;
		if ((s = pass_score(a, &av, &c)) > -1 && should_we_avoid(a, av)) {
			a->choice = c;
			make_pass(out, w, 5.0f, s, 0.0f, av);  // r13 - 0x4d00, local_3c
			return;
		}
	}
	make_just_drive(out, w, -1.0f, 0);  // DAT_8026d090, r13 - 0x4d40
}

// AIDriver::ChooseNewAction 0x80068374.
static void choose_new_action(AiCar* a, AiAction* out, int type, int curType, int curScore) {
	const AiWorld* w = a->world;
	switch (type) {
	case AI_ACTION_CHOOSE:
		goal_choose_new_action(a, out, curType, curScore);
		return;
	case AI_ACTION_JUST_DRIVE:
		make_just_drive(out, w, -1.0f, 0);  // r13 - 0x4cf4, r13 - 0x4d40
		return;
	case AI_ACTION_GET_UNSTUCK:
		make_get_unstuck(out, w, 5.0f, -1.0f, 500);  // r13 - 0x4cec, DAT_8026ea84, r13 - 0x4d18
		return;
	case AI_ACTION_ACCIDENT_RECOVERY:
		make_accident_recovery(out, w, -1.0f, 500);  // r13 - 0x4cd0, r13 - 0x4d14
		return;
	case AI_ACTION_END_OF_RACE:
		make_end_of_race(out, w, -1.0f, 600);  // r13 - 0x4ccc, r13 - 0x4d0c
		return;
	case AI_ACTION_DRAFT:
		make_draft(out, w, -1.0f, 100);  // r13 - 0x4cfc, r13 - 0x4d38
		return;
	default:
		// PullOver (9, the default): not yet (traffic). NFSUG-3DS: JustDrive.
		make_just_drive(out, w, -1.0f, 0);
		return;
	}
}

// AICarController::InterruptAction 0x8004c3a4: a higher-scoring action, or the forced one.
static bool interrupt_action(AiCar* a, AiAction* out) {
	if (a->forced == AI_ACTION_CHOOSE) {
		choose_new_action(a, out, AI_ACTION_CHOOSE, a->action.type, a->action.score);
		return a->haveAction && a->action.score < out->score;
	}
	choose_new_action(a, out, a->forced, a->action.type, a->action.score);
	a->forced = AI_ACTION_CHOOSE;
	return true;
}

// AICarController::StopDriving 0x8004d720.
static void stop_driving(AiCar* a) {
	pd_steer_straight_ahead(&a->pd);
	pd_set_desired_speed(&a->pd, 0.0f, 0.0f, 0.0f, true);
	a->stopped = true;
}

// AICarController::ExecuteCurrentAction 0x8004d070.
static void execute_current_action(AiCar* a) {
	AiWorld* w = a->world;
	AiAction* x = &a->action;
	pd_set_target(&a->pd, &x->dt);
	// DecideBoostFactor 0x8004c534 (the catch-up rubber band): not yet, boost stays 1.
	float speed = 0.0f, time = 0.0f, p3 = 0.0f;
	bool b = true;
	if (!loc_clear(&a->loc)) {
		// r13 - 0x7904 and r13 - 0x7874 are 0 in a race.
		if (!x->useLineSpeed) {
			time = x->time;
			speed = x->speed;
		} else {
			const unsigned skill = (unsigned)a->skill;
			if (a->signpostChosen == -1) {
				speed = 99999.0f;  // DAT_8026cfc0: just over a signpost +8 == 1
				if (!timer_running(a->crossedTimer)) {
					if (skill < 10 && w->difficulty &&
					    diff_float(w, 0x820, 0.0f) < secs_since(w, a->offsetTick)) {  // 0x80307c2c
						const int bb = diff_byte(w, 0x3d0 + (int)skill * 0x54);  // 0x803077dc
						a->offsetIndex = b_random_seeded((bb + 1) * 2, &w->seed) - (bb + 1);
						a->offsetTick = w->tick;
					}
					const TrackRoute* r = a->loc.route;
					int i = tr_point_index(r, a->loc.point) + a->offsetIndex;
					if (i < 0)
						i = 0;
					if (i > r->numPoints - 1)
						i = r->numPoints - 1;
					// DrivingLocation::GetRealDrivingLine 0x801aebe4: by the race direction.
					const int line = w->direction == 0 ? a->loc.line : tr_make_driving_line_number_backwards(a->loc.line);
					speed = (float)r->points[i].lineSpeed[line];
					if (fabsf(speed - 0.0f) <= 0.001f)
						speed = 30.0f;  // DAT_8026cfc8
					const int s = (int)skill > 0 ? (int)skill : 0;
					speed = speed * diff_float(w, 0x394 + s * 0x54, 1.0f);  // 0x803077a0
				}
			} else {
				const Signpost* sp = &tr_manager()->signposts[a->signpostChosen];
				const TrackRoutePoint* np = tr_signpost_get_new_route_point(sp);
				speed = np ? (float)np->lineSpeed[a->loc.line] : 30.0f;
				// (CompareDistances(sp, the car)'s result is unused.)
			}
			speed = speed * a->boost;
			time = 0.0f;
		}
		b = x->speedBool;
		p3 = x->p3;
	}
	const float limit = 1e9f;  // AIGoalWinRoadRace::GetSpeedLimit 0x80062f18
	if (limit - speed < 0.0f)
		speed = limit;
	pd_set_desired_speed(&a->pd, speed, time, p3, b);
	// The action's +0x1dc (MaybeUseNitrous): JustStartedNitrous (vtable +0x100; TrafficController's
	// 0x8018fc30 does nothing) when not yet burning, then StartNitrous.
	if (x->nitrous) {
		if (!carsim_nitrous_on(a->car) && !a->traffic)
			a->nosStarted = w->tick;
		carsim_start_nitrous(a->car);
	}
	dt_clear(&x->dt, 0.0f, NULL);
}

// AICarController::GeneratePointsToFulfillAction 0x8004c2ac.
static void generate_points(AiCar* a) {
	// GetAvoidableAhead / GetRelativePosition (debug only).
	action_points(a, &a->action);
	if (!a->action.pointsValid) {
		action_clean_up(a, &a->action);  // retail deletes it (vtable +0xc)
		choose_new_action(a, &a->action, AI_ACTION_DRAFT, AI_ACTION_CHOOSE, -1);
		action_points(a, &a->action);
	}
}

// AICarController::Think 0x8004b304 (a road racer: the drag-race launch and the traffic /
// human paths are not ported).
static void controller_think(AiCar* a, float dt) {
	AiWorld* w = a->world;
	CarSim* c = a->car;
	if (!w->canStart) {
		pd_set_desired_speed(&a->pd, 0.0f, 0.0f, 0.0f, true);
		pd_steer_straight_ahead(&a->pd);
		// +0x428 = 20000 and the movement-mode timers (Car::SetMovementMode): not yet.
		return;
	}
	if (a->haveAction && a->action.type != AI_ACTION_PULL_OVER && !a->finished) {
		if (timer_running(a->stuckTimer) && !timer_count_down(&a->stuckTimer, dt)) {
			a->stuckTimer = 6000;
			// TheTrackPathManager length x |RacingCar +0x18|: the race progress rate. PORT: the
			// track distance covered over the 1.5 s since the last sample, m/s.
			const float rate = fabsf(tp_compare_distances(a->coord.dist, a->lastProgressDist)) / 1.5f;
			a->lastProgressDist = a->coord.dist;
			ai_average_record(&a->stuckAvg, rate);
			if (!c->blinking && ai_average_full(&a->stuckAvg) && a->stuckAvg.avg < 0.2f && 50.0f <= a->closestPlayer)
				c->resetRequest = true;  // Car::PleaseResetMeLater
		}
	}
	timer_count_down(&a->crossedTimer, dt);  // +0x47c (+0x424, +0x43c, +0x440: theirs not yet)
	a->thinkTimer = a->thinkTimer - dt;
	// The round robin: frame % 8 picks one AI racer, at most every 0.2 s each.
	const int k = w->frame % 8;
	bool think = k < w->numRacers && a->slot == k;
	if (secs_since(w, a->lastThink) < 0.2f)
		think = false;
	if (!think && a->haveAction) {
		maybe_stop_nitrous(a, true);
		// Car +0x28 == 4 (the BeltMover): not ported.
		if (a->action.type != AI_ACTION_BLOCK) {
			// Steering around the player between thinks: rebuild the target on the side chosen.
			if (!choice_is_side(a->choice.type) || !av_is_player(a->choice.av))
				return;
			DriveTarget t;  // DAT_8026cea0's float: build_drive_target has no use for it
			di_update(a);
			if (near_find(a, a->choice.av)) {
				build_drive_target(a, &a->choice, &t, 0);
				pd_set_target(&a->pd, &t);  // PsychoDriver vtable +0x84
				clean_up_after_think(a);
			}
			return;
		}
		// Block: follow the blocked car every frame.
		di_update(a);
		generate_points(a);
		execute_current_action(a);
		clean_up_after_think(a);
		return;
	}
	a->thinkTimer = a->thinkTimer + 0.1f;
	a->lastThink = w->tick;
	// TrackPathManager::FindResetZone / MaybeResetToTrackPathZone: not yet.
	a->prevChoice = a->choice;  // SetChoice(+0x49c, the current choice)
	if (a->stopped) {
		stop_driving(a);
		clean_up_after_think(a);
		return;
	}
	a->haveGoal = true;  // DecideCurrentGoal 0x800681f0: WinRoadRace for a road race
	if (!a->haveAction) {
		make_just_drive(&a->action, w, -1.0f, 0);  // CreateDefaultAction 0x8004ecb0
		a->haveAction = true;
	}
	do_sticky_decisions(a, w->direction);
	if (!di_update(a)) {
		stop_driving(a);
		clean_up_after_think(a);
		return;
	}
	maybe_stop_nitrous(a, false);
	update_status(a, &a->action);
	const int st = a->action.status;
	if (st == 1 || st == 2 || (st == 3 && a->action.timeout)) {
		action_clean_up(a, &a->action);
		AiAction n;
		choose_new_action(a, &n, AI_ACTION_CHOOSE, AI_ACTION_CHOOSE, -1);
		a->action = n;
	} else {
		AiAction n;
		if (interrupt_action(a, &n)) {
			action_clean_up(a, &a->action);
			a->action = n;
		}
	}
	generate_points(a);
	execute_current_action(a);
	// The BeltMover: not ported.
	clean_up_after_think(a);
}

// ---- traffic: TrafficController (0x8018e84c..0x8018fc50), AIGoalBeTrafficCar and its actions ----
//
// Per frame for each traffic car (ai_traffic_step): CheckForMajorCollisions, then on its frame of
// the round robin (frame % 2n odd, n the traffic cars) the think: DrivingInformation::Update,
// AllowTeleportation (at the end of its routes: stop and wait for the teleporter), the goal's
// action (AvoidAvoidableAsTraffic when a car is ahead in its lane, else DriveTrafficLane), its
// DriveTarget and CalculateDesiredSpeed. With 8 cars one thinks every other frame; a think costs
// about what an AI racer's does (FuturePoints, the nearby list, one IsDriveable).

// GetMaxSpeed 0x8018fc18: +0x4cc capped at 24.5865 m/s (_DAT_80286f6c, 55 mph).
static float traffic_max_speed(const AiCar* a) {
	return a->maxSpeed - 24.5865f < 0.0f ? a->maxSpeed : 24.5865f;
}

// AIAction::GetWorldSpaceDistanceAndTimeToAvoidable 0x8005032c: the gap ahead to `av` when it is
// across this car's path (its box blended by the headings), and the time to close it at the
// closing part of the velocities (99999 each when not).
static void world_space_dist_time(const AiCar* a, const AiAvoidable* av, float* dist, float* time) {
	const CarSim* c = a->car;
	const CarSim* o = av->car;
	*dist = 99999.0f;  // DAT_8026d1c0
	*time = 99999.0f;
	const float myHalfW = (a->self.bbMax[1] - a->self.bbMin[1]) * 0.5f;  // Car::GetCarSpaceBoundingBox
	const float myHalfL = (a->self.bbMax[0] - a->self.bbMin[0]) * 0.5f;
	const float avHalfL = (av->bbMax[0] - av->bbMin[0]) * 0.5f;  // Avoidable::GetLocalBoundingBox
	const float avHalfW = (av->bbMax[1] - av->bbMin[1]) * 0.5f;
	const float cs = ai_bcos((uint16_t)(av_heading(av) - c->heading));
	const float c2 = cs * cs;
	// CarState::WorldToCar(bVector2): [0] across the car, [1] ahead of it (only |across| is used).
	const float d[2] = {o->pos[0] - c->pos[0], o->pos[1] - c->pos[1]};
	const float h[2] = {ai_bcos(c->heading), ai_bsin(c->heading)};
	const float ahead = d[0] * h[0] + d[1] * h[1];
	const float across = d[0] * h[1] - d[1] * h[0];
	if (0.0f <= ahead && fabsf(across) <= myHalfW + c2 * avHalfW + (1.0f - c2) * avHalfL) {
		float g = ahead - avHalfL - myHalfL;
		if (g - 0.0f < 0.0f)
			g = 0.0f;
		*dist = g;
	}
	if (0.1f < c->speed) {  // DAT_8026d1d0
		const float v[2] = {c->vel[0], c->vel[1]};
		const float k = ((o->vel[0] - v[0]) * v[0] + (o->vel[1] - v[1]) * v[1]) / (v[0] * v[0] + v[1] * v[1]);
		const float r[2] = {v[0] * k, v[1] * k};
		const float rl = vlen2(r[0], r[1]);
		if (r[0] * v[0] + r[1] * v[1] < 0.0f && 0.001f < rl)  // DAT_8026d1d8
			*time = *dist / rl;
	}
}

// AIAction::IsSomeoneAheadInThisLane 0x800505f8: the nearest car ahead (the list's entries before
// this car's, nearest first) within half a metre of `L` on `line`, its gap and time (0 inside
// `thresh` metres, or within 20 m while at a standstill); NULL and 99999 / 99999 when none.
static const AiAvoidable* is_someone_ahead(const AiCar* a, float L, float thresh, int line, float* time, float* dist) {
	float bestD = 99999.0f, t = 99999.0f;  // DAT_8026d1e0
	const AiAvoidable* found = NULL;
	if (a->myIndex < 0) {
		*time = *dist = 99999.0f;
		return NULL;  // NFSUG-3DS guard
	}
	const AiNearby* me = near_me(a);
	for (int k = a->myIndex - 1; k >= 0; k--) {
		const AiNearby* e = &a->near[k];
		if (fabsf(near_get_l(e, line) - L) <= me->halfL + e->halfL + 0.5f) {  // DAT_8026d1e4
			float gap = e->D - e->halfD - me->D - me->halfD;
			if (gap - 0.0f < 0.0f)
				gap = 0.0f;
			float tt = 99999.0f;
			if (e->alongVel < -0.01f)  // DAT_8026d1ec
				tt = gap / fabsf(e->alongVel);
			float wd, wt;
			world_space_dist_time(a, e->av, &wd, &wt);
			const float dd = gap - wd < 0.0f ? gap : wd;
			float tm = tt - wt < 0.0f ? tt : wt;
			if (gap <= thresh || wd <= thresh || ((gap <= 20.0f || wd <= 20.0f) && a->car->speed < 0.1f))
				tm = 0.0f;  // DAT_8026d1f0, DAT_8026d1f4
			if (tm < 99999.0f) {
				found = e->av;
				bestD = dd;
				t = tm;
				break;
			}
		}
	}
	*time = t;
	*dist = bestD;
	return found;
}

// AIAction::NeedToAvoidTrafficCar 0x80050060: a traffic car with a traffic intersection ahead is
// avoided only when it is not coming along another route (TrafficIntersection::
// AreCarsApproachingAlongDifferentRoutes: not yet, intersections) -- so always 1 here.
static bool need_to_avoid_traffic_car(const AiCar* a, const AiAvoidable* av) {
	(void)a;
	(void)av;
	return true;
}

// DrivingChoice::IsDriveable(..., DrivingLocation*, ...) 0x8005f1d4: the regular IsDriveable with
// the location's line swapped for `lane` meanwhile (the choice: the driving location).
static bool is_driveable_on_lane(AiCar* a, float thresh, int lane, DriveTarget* dt) {
	const int keep = a->loc.line;
	a->loc.line = lane;
	AiChoice c;
	set_choice_driving_location(&c);
	float s, ht;
	const AiAvoidable* hit;
	const bool r = is_driveable(a, thresh, &c, dt, false, &s, &hit, &ht, 0);
	a->loc.line = keep;
	return r;
}

// DrivingChoice::ChooseTrafficLane 0x80061524: on a traffic lane already, follow it; else the
// nearest lane if it can be driven; else whatever the choice gives.
static bool choose_traffic_lane(AiCar* a, float thresh, AiChoice* choice, DriveTarget* dt) {
	if (choice->type == 1 && tr_is_forwards_traffic_lane(a->loc.line)) {
		build_drive_target(a, choice, dt, 0);
		return true;
	}
	const int lane =
		loc_clear(&a->loc) ? -1 : tr_get_nearest_traffic_lane(a->car->pos, a->loc.point, a->fp.dir, 0xff, 0xff);
	if (lane != -1 && is_driveable_on_lane(a, thresh, lane, dt)) {
		a->loc.line = lane;  // SetDrivingLine
		choice_set(choice, 1, NULL, false, 0.0f);
		return true;
	}
	if (choice->type == 0)
		choice_set(choice, 1, NULL, false, 0.0f);
	build_drive_target(a, choice, dt, 0);
	return false;
}

// (DrivingChoice::ChangeTrafficLane 0x80061738 / CanChangeTrafficLane 0x80061b78 and
// AIAction::GetNewTrafficLane 0x80050214: not called on the ported traffic paths -- not yet.)

// --- DriveTrafficLane (0x80054704..0x800549a4)

static void make_drive_traffic_lane(AiAction* x, const AiWorld* w, float lifetime, int score) {
	action_init(x, w, AI_ACTION_DRIVE_TRAFFIC_LANE, lifetime, score);  // 0x80054704
	x->tick1e8 = 0;
}

// CalculatePointsToDrive 0x80054838: every 3 s (or when off a lane choice) choose the lane again;
// the speed is the car's max (CalculateDesiredSpeed caps it by the lane's).
static void drive_traffic_lane_points(AiCar* a, AiAction* x) {
	AiWorld* w = a->world;
	if (3.0f <= secs_since(w, x->tick1e8) || choice_is_side(a->choice.type) || a->choice.type == 0) {  // DAT_8026d86c
		x->tick1e8 = w->tick;
		choose_traffic_lane(a, 2.0f, &a->choice, &x->dt);  // r13 - 0x78f0
	} else {
		build_drive_target(a, &a->choice, &x->dt, 0);
	}
	x->useLineSpeed = false;
	x->speed = traffic_max_speed(a);  // vtable +0xc4
	maybe_use_nitrous(a, x);  // clears +0x1dc: only an AI racer (DriverInfo +4 == 2) burns
	x->pointsValid = true;
	x->p3 = 2.0f;  // DAT_8026d874
	x->speedBool = true;
	x->catchUp = true;
}

// --- AvoidAvoidableAsTraffic (0x80056010..0x80056b28)

static void make_avoid_as_traffic(AiAction* x, const AiWorld* w, float lifetime, int score, const AiAvoidable* av,
                                  float time) {
	action_init(x, w, AI_ACTION_AVOID_AS_TRAFFIC, lifetime, score);  // 0x80056010
	x->av = av;
	x->avTime = time;
	x->avThresh = 30.0f;  // DAT_8026da74
}

// CalculateScore 0x80056108: 300 (r13 - 0x4d28) with a car ahead in this lane (its threshold
// 99999 makes the time 0). An ambient car (the goal's IsAmbientCar: AIGoalBeAmbientTrafficCar
// 0x800630b0 is 1, AIGoalBeTrafficCar 0x80063048 0) does not avoid a race car doing over 20 m/s
// (DAT_8026daac).
static int avoid_as_traffic_score(AiCar* a, const AiAvoidable** av, float* time, float* dist) {
	*av = NULL;
	if (a->myIndex < 0)
		return -1;  // NFSUG-3DS guard
	float t = 0.0f, d = 0.0f;  // DAT_8026da98
	const int line = a->loc.line;
	const AiAvoidable* who = is_someone_ahead(a, near_get_l(near_me(a), line), 99999.0f, line, &t, &d);  // DAT_8026da9c
	bool fastRacer = false;
	if (a->ambient && who && av_is_race_car(who) && 20.0f < vlen3(who->car->vel))  // GetVelocity (+0x1b8)
		fastRacer = true;
	if (!who || fastRacer || !(t <= 5.0f) || !need_to_avoid_traffic_car(a, who))  // DAT_8026dab0
		return -1;
	*av = who;
	*time = t;
	*dist = d;
	return 300;
}

// HasBeenAccomplished 0x800562cc: the car is gone, or behind / pulling away (over 5 m/s) with no
// car (or a new one: retargeted) within 5 s ahead.
static bool avoid_as_traffic_accomplished(AiCar* a, AiAction* x) {
	const AiNearby* e = near_find(a, x->av);
	if (!e || a->myIndex < 0)
		return true;
	if (0.0f <= near_rel_d(a, e) && e->alongVel <= 5.0f)  // DAT_8026dab4 / DAT_8026dab8
		return false;
	const int line = a->loc.line;
	float t = 0.0f, d = 0.0f;
	const AiAvoidable* who = is_someone_ahead(a, near_get_l(near_me(a), line), x->avThresh, line, &t, &d);
	if (who && t <= 5.0f) {
		if (!need_to_avoid_traffic_car(a, who))
			return true;
		if (who == x->av)
			return false;
		x->avTime = t;
		x->av = who;
		x->avThresh = 30.0f;  // DAT_8026dabc
		return false;
	}
	return true;
}

// TryLane 0x80056470: `lane` (from `cur`) has no car to avoid within 5 s, or only a farther one.
static bool avoid_as_traffic_try_lane(AiCar* a, AiAction* x, int lane, int cur) {
	if (lane != cur && !fp_can_change_driving_line(&a->fp, near_me(a)->closest, cur, lane, 4))
		return false;
	float t = 0.0f, d = 0.0f;  // DAT_8026dacc
	const AiAvoidable* who = is_someone_ahead(a, 0.0f, x->avThresh, lane, &t, &d);
	if (!who || !need_to_avoid_traffic_car(a, who) || 5.0f < t)  // DAT_8026dad0
		return true;
	return x->avTime < t && who != x->av;
}

// CalculatePointsToDrive 0x80056574: while the car ahead is not coming at this one (along > -40
// m/s), try this lane and the ones beside it (the side it drifts toward first); when none will
// do, slow down. Then follow the car ahead: stop within 15 m of it, else 6 m/s, when closer than
// the following distance. (SetArtificialColour: debug, not ported.)
static void avoid_as_traffic_points(AiCar* a, AiAction* x) {
	const CarSim* c = a->car;
	bool slow = false;
	float gap = 0.0f;  // DAT_8026db1c
	const AiNearby* me = a->myIndex >= 0 ? near_me(a) : NULL;
	const AiNearby* e = me ? near_find(a, x->av) : NULL;
	if (e && -40.0f < e->alongVel) {  // DAT_8026db20
		gap = near_rel_d(a, e) - e->halfD - me->halfD;
		const bool right = e->latVel <= 0.0f;
		if (gap - 0.0f < 0.0f)
			gap = 0.0f;
		int lane = a->loc.line;
		if (!tr_is_forwards_traffic_lane(lane)) {
			const TrackRoutePoint* pt = fpt_route_point(&a->fp.fp[me->closest]);
			lane = pt ? tr_get_nearest_traffic_lane(c->pos, pt, a->fp.dir, 0xff, 0xff) : -1;
		}
		const int order[5] = {lane, right ? lane + 1 : lane - 1, right ? lane - 1 : lane + 1,
		                      right ? lane + 2 : lane - 2, right ? lane - 2 : lane + 2};
		int pick = -999;  // retail's "none" is 0x100
		for (int k = 0; k < 5; k++) {
			if (avoid_as_traffic_try_lane(a, x, order[k], lane)) {
				pick = order[k];
				break;
			}
		}
		if (pick == -999) {
			slow = true;
		} else {
			a->loc.line = pick;  // SetDrivingLine
			choice_set(&a->choice, 1, NULL, false, 0.0f);
		}
	}
	float t = 0.0f, d = 0.0f;
	const int line = a->loc.line;
	const AiAvoidable* who = me ? is_someone_ahead(a, near_get_l(me, line), x->avThresh, line, &t, &d) : NULL;
	if (who) {
		if (who != x->av) {
			x->av = who;
			x->avThresh = 30.0f;  // DAT_8026db24
		}
		x->avTime = t;
		if (c->speed < 0.5f) {  // DAT_8026db28
			// At a standstill: the following distance grows to the gap, and back to the nearest lane.
			const float th = x->avThresh - 30.0f < 0.0f ? 30.0f : x->avThresh;
			x->avThresh = d - th < 0.0f ? th : d;
			const TrackRoutePoint* pt = fpt_route_point(&a->fp.fp[me->closest]);
			const int l = pt ? tr_get_nearest_traffic_lane(c->pos, pt, a->fp.dir, 0xff, 0xff) : -1;
			if (l != -1) {
				a->loc.line = l;
				choice_set(&a->choice, 1, NULL, false, 0.0f);
			}
		}
		slow = t < 1.5f ? true : gap <= x->avThresh;  // DAT_8026db2c
	}
	if (slow) {
		if (d <= 15.0f) {  // DAT_8026db30
			x->speed = 0.0f;
			x->p3 = 0.0f;
		} else {
			x->speed = 6.0f;  // DAT_8026db34
			x->p3 = 2.0f;     // DAT_8026db38
		}
	} else {
		x->speed = traffic_max_speed(a);
		x->p3 = 2.0f;
	}
	x->time = 0.0f;
	build_drive_target(a, &a->choice, &x->dt, 0);
	x->pointsValid = true;
	x->useLineSpeed = false;
	x->speedBool = true;
	x->catchUp = true;
}

// AIGoalBeTrafficCar::ChooseNewAction 0x8004f020 (CreateDefaultAction 0x8004f14c: DriveTrafficLane,
// lifetime -1, score r13 - 0x4d3c = 0).
static void traffic_choose_new_action(AiCar* a, AiAction* out, int curType, int curScore) {
	const AiWorld* w = a->world;
	// ObeyTrafficIntersections (600, r13 - 0x4d08): not yet (intersections).
	if (curType != AI_ACTION_AVOID_AS_TRAFFIC && curScore <= 300) {
		const AiAvoidable* av;
		float t = 0.0f, d = 0.0f;
		const int s = avoid_as_traffic_score(a, &av, &t, &d);
		if (s > -1) {
			// MaybeHonkAndOrBlinkHeadlights 0x8004cdb4: not yet (horn / lights).
			make_avoid_as_traffic(out, w, -1.0f, s, av, t);  // r13 - 0x4cdc
			return;
		}
	}
	make_drive_traffic_lane(out, w, -1.0f, 0);
}

// AIAction::UpdateStatus 0x800508c0 over the traffic actions (HasExpired 0x800547c4 / 0x800563fc
// the common one; HasFailed 0x80054830 / 0x80056468: 0; DriveTrafficLane never accomplished).
static void traffic_update_status(AiCar* a, AiAction* x) {
	x->status = 0;
	if (action_expired(a, x))
		x->status = 3;
	if (x->type == AI_ACTION_AVOID_AS_TRAFFIC && avoid_as_traffic_accomplished(a, x))
		x->status = 1;
}

// Car::SetMovementMode 0x80024440 (the caller's mover follows a->movement).
static void set_movement_mode(AiCar* a, int mode) {
	a->movement = mode;
}

void ai_traffic_disable_collisions(AiCar* a) {
	if (a->collOff)
		return;
	// CollisionBody::DisableCollisions: the caller's (a->collOff).
	a->active = false;  // Car +0x4b0
	set_movement_mode(a, AI_MOVE_NULL);
	a->collOff = true;
}

void ai_traffic_enable_collisions(AiCar* a, bool inWorld) {
	if (!a->collOff)
		return;
	a->active = inWorld;
	set_movement_mode(a, inWorld ? AI_MOVE_TRAFFIC : AI_MOVE_NULL);
	a->collOff = false;
}

void ai_traffic_set_to_physics_mode(AiCar* a) {
	set_movement_mode(a, AI_MOVE_MELLOW);
}

void ai_traffic_mark_last_teleportation_time(AiCar* a) {
	a->teleportTick = a->world->tick;
}

// CheckForMajorCollisions 0x8018faac: a collision with an impulse sum over 30 (DAT_80286f64), or any
// collision while under 1 m/s wanting over 1 m/s (DAT_80286f68), stops the car for good (until the
// teleporter resets it). PORT: the counts are the caller's (collCount / collMaxImpulse).
static void check_for_major_collisions(AiCar* a) {
	if (a->collCount <= 0)
		return;
	// GetCollisionClassification: its result is unused here.
	if (30.0f < a->collMaxImpulse)
		stop_driving(a);
	if (a->car->speed < 1.0f && 1.0f < a->pd.desired)  // PsychoDriver vtable +0xec (GetDesiredSpeed 0x800698ac)
		stop_driving(a);
}

// CalculateDesiredSpeed 0x8018f420: the action's speed, capped by the max (eased toward 10 m/s
// before a drop in the road) and the lane's speed here and a little ahead.
static void traffic_calculate_desired_speed(AiCar* a, float* speed, float* time, float* p3) {
	const AiAction* x = &a->action;
	const CarSim* c = a->car;
	const FuturePoints* f = &a->fp;
	float mx = traffic_max_speed(a);  // vtable +0xc4
	float look = c->speed * 1.3f;
	if (look - 20.0f < 0.0f)
		look = 20.0f;
	const AiNearby* me = a->myIndex >= 0 ? near_me(a) : NULL;
	float atD = 99999.0f;
	const float diff = fp_get_min_forward_slope_difference(f, me ? me->closest : 0, look, &atD);
	if (diff < -0.1f) {
		// DistanceToJumpSpeedReductionGraph: (10, 1) .. (40, 0), held at the ends.
		const float g = atD <= 10.0f ? 1.0f : (40.0f <= atD ? 0.0f : 1.0f - (atD - 10.0f) / 30.0f);
		mx = (mx - 10.0f) * (1.0f - g) + 10.0f;
	}
	float ld = c->speed * 1.3f;
	if (ld - 8.0f < 0.0f)
		ld = 8.0f;
	const float D = me ? me->D : 0.0f;
	const int line = a->loc.line;
	const float s1 = fp_interpolate_driving_line_speed(f, D, line);
	const float s2 = fp_interpolate_driving_line_speed(f, D + ld, line);
	float v = mx;
	if (s1 < v)
		v = s1;
	if (s2 < v)
		v = s2;
	if (a->teleportMe)
		v = 0.0f;
	if (!x->useLineSpeed) {
		*speed = x->speed;
		*time = x->time;
		*p3 = x->p3;
	} else {
		*speed = v;
		*time = 0.0f;
		*p3 = 0.0f;
	}
	if (v < *speed)
		*speed = v;
}

// ExecuteCurrentAction 0x8018f318.
static void traffic_execute_current_action(AiCar* a) {
	AiAction* x = &a->action;
	if (x->type == AI_ACTION_AVOID_AS_TRAFFIC)  // vtable +0x1c
		avoid_as_traffic_points(a, x);
	else
		drive_traffic_lane_points(a, x);
	float s = 0.0f, t = 0.0f, q = 0.0f;  // DAT_80286f0c
	traffic_calculate_desired_speed(a, &s, &t, &q);
	pd_set_target(&a->pd, &x->dt);
	pd_set_desired_speed(&a->pd, s, t, q, x->speedBool);
	dt_clear(&x->dt, 0.0f, NULL);
}

// SetCurrentRoute 0x8018f720.
static void traffic_set_current_route(AiCar* a, TrackRoute* r, TrackRoutePoint* pt, int lane) {
	if (!r || !pt)
		return;
	a->prevRoute = a->loc.route ? a->loc.route->number : 0xff;  // +0x3ec
	if (lane == -1) {
		const int l = tr_get_nearest_traffic_lane(a->car->pos, pt, ctrl_dir(a), 0xff, 0xff);
		lane = 0 < l ? l : 0;
	}
	a->loc.route = r;  // DrivingLocation::SetRoute
	a->loc.point = pt;
	a->loc.line = lane;
}

void ai_traffic_set_current_route(AiCar* a, TrackRoute* r, TrackRoutePoint* pt, int lane) {
	traffic_set_current_route(a, r, pt, lane);
}

// HasCrossedOppositePrimaryTeleportationSpot 0x8018f05c: on the emitter's route, past the other
// direction's primary spot -- driving it forwards, beyond primary[1] (numPoints - 2 when -1);
// backwards, before primary[0] (at least 1).
static bool has_crossed_opposite_primary_spot(const AiCar* a, const CrossTrafficEmitter* e) {
	if (!e)
		return false;
	const int route = loc_clear(&a->loc) ? -1 : a->loc.route->number;
	if (route != e->route)
		return false;
	const int idx = loc_clear(&a->loc) ? -1 : tr_point_index(a->loc.route, a->loc.point);
	if (ctrl_dir(a) == 0) {
		int opp = e->primary[1];
		if (opp == -1)
			opp = a->loc.route->numPoints - 2;  // the route by number: the location's here
		return opp < idx;
	}
	const int opp = 1 < e->primary[0] ? e->primary[0] : 1;
	return idx < opp;
}

void ai_traffic_set_cross_traffic_emitter(AiCar* a, CrossTrafficEmitter* e) {
	// SetCrossTrafficEmitter 0x8018eb1c.
	if (a->emitter)
		a->emitter->numCars--;
	a->emitter = e;
	if (e)
		e->numCars++;
}

// Think 0x8018ec48.
static void traffic_think(AiCar* a, float dt) {
	AiWorld* w = a->world;
	check_for_major_collisions(a);
	a->thinkTimer = a->thinkTimer - dt;
	// DriverInfo +4 == 3: the round robin over the traffic cars, one every other frame.
	const int n = w->numTraffic;
	bool think = false;
	if (n > 0) {
		const int k = w->frame % (n * 2);
		think = (k & 1) && (k >> 1) < n && (k >> 1) == a->slot;
	}
	if (!think)
		return;
	a->thinkTimer = a->thinkTimer + 0.2f;  // DAT_80286f00
	// RemoveMeFromAllTrafficIntersections: not yet (intersections).
	if (a->stopped) {
		stop_driving(a);
		clean_up_after_think(a);
		return;
	}
	do_sticky_decisions(a, ctrl_dir(a));
	if (!di_update(a)) {
		ai_traffic_disable_collisions(a);
		stop_driving(a);
		a->teleportMe = true;
		clean_up_after_think(a);
		return;
	}
	// FlagUpcomingTrafficIntersections 0x8018f92c: not yet.
	// As retail: AllowTeleportation (a type-3 route end with +0x10 ahead, the car at the last
	// FuturePoint) can miss a dead end. Once only the end point is left, FuturePoints::Update's
	// index (set before ShiftLeft) starts FillInAggregateData past it and the flag clears; the car
	// then runs past the end, FindWhereIAm takes the nearest posted point of any route spanning its
	// track distance (1108 reversed: route 23's end -> route 18 point 21, 528 m off), and the next
	// thinks set teleportMe. Retail 0x801bcc78 / 0x801bca88 / 0x801be850 / 0x8004ae0c checked.
	if (a->myIndex >= 0 && fp_allow_teleportation(&a->fp, near_me(a)->D))
		a->teleportMe = true;
	else if (has_crossed_opposite_primary_spot(a, a->emitter))
		a->crossed = true;  // +0x4b8: CanWeTeleportThisCar may take it once no slow player is near
	if (a->teleportMe) {
		ai_traffic_disable_collisions(a);
		pd_set_desired_speed(&a->pd, 0.0f, 0.0f, 0.0f, true);  // DAT_80286efc
		pd_steer_straight_ahead(&a->pd);
		clean_up_after_think(a);
		return;
	}
	// With no goal yet, DecideCurrentGoal 0x8018eabc: BeTrafficCar (4). CreateNewCar / TeleportCar set
	// the goal (a->ambient: BeAmbientTrafficCar, 5), whose ChooseNewAction 0x8004f180 is
	// BeTrafficCar's (0x8004f020) but for ObeyTrafficIntersections' lifetime (not yet, intersections).
	a->haveGoal = true;
	AiAction nx;
	bool have;
	if (!a->haveAction) {
		make_drive_traffic_lane(&nx, w, -1.0f, 0);  // the goal's CreateDefaultAction
		have = true;
	} else {
		traffic_update_status(a, &a->action);
		const int st = a->action.status;
		int curType = AI_ACTION_CHOOSE, curScore = -1;
		if (!(st == 1 || st == 2 || (st == 3 && a->action.timeout))) {
			curScore = a->action.score;
			curType = a->action.type;
		}
		traffic_choose_new_action(a, &nx, curType, curScore);
		have = curScore < nx.score;  // else the new one is deleted
	}
	if (have) {
		// The old action's CleanUp: AIAction::CleanUp (the debug colour only).
		a->action = nx;
		a->haveAction = true;
		const int t = nx.type;
		if ((t == AI_ACTION_PULL_OVER || t == AI_ACTION_AVOID_AVOIDABLE || t == AI_ACTION_AVOID_AS_TRAFFIC) &&
		    a->movement == AI_MOVE_TRAFFIC)
			set_movement_mode(a, AI_MOVE_MELLOW);
	}
	traffic_execute_current_action(a);
	clean_up_after_think(a);
}

void ai_traffic_init(AiCar* a, AiWorld* w, CarSim* car, int carClass, int slot, int carNumber, float halfWidth) {
	// TrafficController::TrafficController 0x8018e84c over AICarController's ctor.
	memset(a, 0, sizeof *a);
	a->car = car;
	a->world = w;
	a->traffic = true;
	a->carClass = carClass;
	a->skill = -1;  // +0x4c8 = 0xff (GetSkillLevel 0x8018fbfc)
	a->slot = slot;
	a->carNumber = carNumber;
	a->myIndex = -1;
	a->lastLoggedAction = -1;
	ai_avoidable_init(&a->self, car, a, AI_DRIVER_TRAFFIC, NULL, NULL, &a->coord.dist);
	ai_world_add_avoidable(w, &a->self);
	if (!(halfWidth > 0.0f))
		halfWidth = (a->self.bbMax[1] - a->self.bbMin[1]) * 0.5f;
	a->halfWidth = halfWidth;
	pd_init(&a->pd, car, carClass, 3);
	a->trafficDir = 0;
	fp_init(&a->fp, 0);  // SetDirectionWRTTrack(0)
	di_clear(a);
	a->forced = AI_ACTION_CHOOSE;  // +0x3f4 = 0x14
	a->signpostChosen = -1;
	a->myClosest = -1;
	a->boost = 1.0f;
	a->maxSpeed = 24.5865f;                             // +0x4cc = _DAT_80286ee0
	a->thinkTimer = (float)carNumber * -0.2f / 30.0f;  // Car +0x8 x DAT_80286ed8 / DAT_80286edc
	a->prevRoute = 0xff;
	a->movement = AI_MOVE_TRAFFIC;
	a->active = true;
	tp_coord_init_at(&a->coord, car->pos);
	a->lastProgressDist = a->lastUnstuckDist = a->coord.dist;
	a->closestPlayer = 999999.0f;
}

void ai_traffic_set_direction(AiCar* a, int dir) {
	// SetDirection 0x8018eaec / DrivingInformation::SetDirectionWRTTrack 0x8004de90.
	a->trafficDir = dir;
	if (a->fp.dir != dir) {
		fp_init(&a->fp, dir);
		di_clear(a);
	}
}

void ai_traffic_just_reset(AiCar* a) {
	// JustReset 0x8018f22c.
	a->stopped = false;
	clear_sticky_decisions(a);
	fp_clear(&a->fp);
	a->pd.throttle = a->pd.brake = a->pd.ebrake = 0.0f;  // CarDriver::SetThrottle / SetBrake / SetEBrake
	ai_traffic_enable_collisions(a, true);
	a->teleportMe = false;
	a->crossed = false;
	make_drive_traffic_lane(&a->action, a->world, -1.0f, 0);  // DAT_80286f08, r13 - 0x4d3c
	a->haveAction = true;
	tp_coord_reset(&a->coord, a->car->pos);  // PORT: Car +0x7d8 follows the reset
	a->lastProgressDist = a->lastUnstuckDist = a->coord.dist;
	if (di_update(a))
		traffic_execute_current_action(a);
	else
		stop_driving(a);
	clean_up_after_think(a);
}

void ai_traffic_step(AiCar* a, float dt) {
	AiWorld* w = a->world;
	tp_coord_update(&a->coord, a->car->pos);
	traffic_think(a, dt);
	PsychoWorld pw;
	pw.raceSeconds = race_started(w) ? secs_since(w, w->raceStartTick) : -1.0f;
	pw.racing = w->racing;
	pw.drag = w->drag;
	pd_drive(&a->pd, &pw, dt);
	pd_apply(&a->pd);
}

int ai_traffic_lane(const AiCar* a) {
	return loc_clear(&a->loc) ? -1 : a->loc.line;
}

// ---- public -------------------------------------------------------------------------------------

void ai_init(AiCar* a, AiWorld* w, CarSim* car, int carClass, int skill, int slot, float halfWidth) {
	memset(a, 0, sizeof *a);
	a->car = car;
	a->world = w;
	a->carClass = carClass;
	a->skill = skill;
	a->slot = slot;
	a->myIndex = -1;
	a->lastLoggedAction = -1;
	// The car's Avoidable (retail: Car's, made with the Car; PORT: the AiCar holds it). Its box is
	// the wheels' until ai_set_bounding_box gives the collision body's.
	ai_avoidable_init(&a->self, car, a, AI_DRIVER_RACER, NULL, NULL, &a->coord.dist);
	ai_world_add_avoidable(w, &a->self);
	if (!(halfWidth > 0.0f))
		halfWidth = (a->self.bbMax[1] - a->self.bbMin[1]) * 0.5f;  // CalculateMyHalfSizeL 0x80183758
	a->halfWidth = halfWidth;
	// AIDriver ctor 0x80067f78: a PsychoDriver for Car +0x24 == 3.
	pd_init(&a->pd, car, carClass, 2);
	a->movement = AI_MOVE_PHYSICS;  // Car +0x28: a racer's PhysicsMover (Think's SetMovementMode(1))
	// SetFrictionBoost(r13 - 0x7828 = 1): carsim has no friction boost (1 is its default).
	// DrivingInformation ctor 0x8004dc8c, SetDirectionWRTTrack 0x8004de90.
	fp_init(&a->fp, w->direction);
	di_clear(a);
	a->forced = AI_ACTION_CHOOSE;
	a->signpostChosen = -1;
	a->myClosest = -1;
	a->boost = 1.0f;  // param 299
	a->thinkTimer = (float)slot * -0.1f / 30.0f;
	a->stuckTimer = 6000;
	ai_average_init(&a->stuckAvg, 10);
	a->unstuckTimer = 6000;
	ai_average_init(&a->unstuckAvg, 5);
	tp_coord_init_at(&a->coord, car->pos);
	a->lastProgressDist = a->lastUnstuckDist = a->coord.dist;
	a->closestPlayer = 999999.0f;
}

// AICarController::JustReset 0x8004ad20.
void ai_just_reset(AiCar* a) {
	// +0x484..+0x490 = DAT_8026cd20 and +0x3f0 from Car +0x8: the timers' (not ported).
	pd_zero_steering_memory(&a->pd);  // PsychoDriver vtable +0xbc (its place before +0xc4)
	clear_sticky_decisions(a);
	a->stopped = false;
	tp_coord_reset(&a->coord, a->car->pos);
	a->lastProgressDist = a->lastUnstuckDist = a->coord.dist;
}

void ai_step(AiCar* a, float dt) {
	AiWorld* w = a->world;
	tp_coord_update(&a->coord, a->car->pos);
	// AIDriver::Think 0x800682bc.
	if (timer_running(a->unstuckTimer) && !timer_count_down(&a->unstuckTimer, dt)) {
		a->unstuckTimer = 6000;
		const float rate = fabsf(tp_compare_distances(a->coord.dist, a->lastUnstuckDist)) / 1.5f;  // PORT (above)
		a->lastUnstuckDist = a->coord.dist;
		ai_average_record(&a->unstuckAvg, rate);
	}
	controller_think(a, dt);
	// PsychoDriver::Drive, every frame.
	PsychoWorld pw;
	pw.raceSeconds = race_started(w) ? secs_since(w, w->raceStartTick) : -1.0f;
	pw.racing = w->racing;
	pw.drag = w->drag;
	pd_drive(&a->pd, &pw, dt);
	pd_apply(&a->pd);
}

void ai_set_bounding_box(AiCar* a, const float bbMin[3], const float bbMax[3]) {
	memcpy(a->self.bbMin, bbMin, sizeof a->self.bbMin);
	memcpy(a->self.bbMax, bbMax, sizeof a->self.bbMax);
	a->halfWidth = (bbMax[1] - bbMin[1]) * 0.5f;  // CalculateMyHalfSizeL 0x80183758
}

const char* ai_action_name(int type) {
	switch (type) {
	case AI_ACTION_PASS: return "pass";
	case AI_ACTION_AVOID_AVOIDABLE: return "avoid";
	case AI_ACTION_DRAFT: return "draft";
	case AI_ACTION_BLOCK: return "block";
	case AI_ACTION_JUST_DRIVE: return "justdrive";
	case AI_ACTION_PULL_OVER: return "pullover";
	case AI_ACTION_GET_UNSTUCK: return "getunstuck";
	case AI_ACTION_ACCIDENT_RECOVERY: return "accident";
	case AI_ACTION_END_OF_RACE: return "endofrace";
	case AI_ACTION_CHOOSE: return "choose";
	default: return "?";
	}
}

void ai_set_start_line(AiCar* a, bool on) {
	if (on)
		pd_enable_start_line_state(&a->pd);
	else
		pd_disable_start_line_state(&a->pd);
}

void ai_force_action(AiCar* a, int type) {
	a->forced = type;
}

void ai_finish(AiCar* a) {
	a->finished = true;
	ai_force_action(a, AI_ACTION_END_OF_RACE);
}

void ai_world_tick(AiWorld* w, float dt) {
	w->tick += (uint32_t)(int)(dt * 4000.0f + 0.5f);
	w->frame++;
}

void ai_move_physics(CarSim* c, CarSimProbe probe, void* user, float dt) {
	if (!(dt > 0.0f))
		return;
	if (dt > 0.1f)
		dt = 0.1f;  // as carsim_update
	c->probe = probe;
	c->probeUser = user;
	memcpy(c->prevVel, c->vel, sizeof c->prevVel);
	c->nowTicks = (int)(c->clock * 4000.0f);  // PORT: the nitrous Timers' clock, as carsim_update
	carsim_move_physics(c, dt);
	carsim_finish_movement(c, dt);
}

int ai_route_point(const AiCar* a) {
	if (loc_clear(&a->loc))
		return -1;
	return tr_point_index(a->loc.route, a->loc.point);
}

float ai_lateral_error(const AiCar* a) {
	return dt_get_lateral_offset(&a->pd.target, a->car->pos);
}
