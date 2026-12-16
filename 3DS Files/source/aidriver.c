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
// Not ported, with no effect here (each marked where it is called): PullOver (unreachable for a
// racer), chasing a target car (MadeDecisionToChaseTargetCar 0x8004c08c reads Car +0x18's Player,
// which an AI car has none of), the BeltMover (a movement no PC car uses) and the actions'
// GetNewDrivingLine / GetNewTrafficLane (not called on these paths).
// AvoidCrossTraffic is the racers' action against the ambient cross traffic; a drag race's
// racers run AIGoalWinDragRace (drag_choose_new_action).
#include "aidriver.h"

#include <math.h>
#include <string.h>

#include "aiutil.h"
#include "brandom.h"
#include "trafficinter.h"

static void maybe_honk_and_or_blink(AiCar* a, const AiAvoidable* av);  // 0x8004cdb4, below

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

// Race::GracePeriodIsActive 0x80037754: never in a drag race (DAT_802f5730 or r13 - 0x7a54; or
// TheRaceParameters +0 == 0x44b, no PC event); else 12 s after the start, less for cars numbered
// 101..149.
static bool grace_period_active(const AiCar* a) {
	const AiWorld* w = a->world;
	if (w->drag)
		return false;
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

// AnimationToAvoidInfo::SetAnimation 0x800690e8: the signpost's WorldEntity (+0x14) when it is an
// AnimationMover (WorldEntity +0x1c +8 == 4; here the train engine alone), with the track
// distance of its position at the signpost's first frame (+0x18) and both frames.
static void set_animation(AiCar* a, const Signpost* sp) {
	const AiWorld* w = a->world;
	if (!w->trainOn || (uint32_t)sp->unk14 != w->trainEntity || !w->trainDatAtFrame)
		return;
	a->animSet = true;
	a->animFrame1 = (float)(int32_t)sp->unk18;
	a->animFrame2 = (float)(int32_t)sp->unk1c;
	a->animDist = w->trainDatAtFrame(a->animFrame1);
}

// AnimationMover::GetNumSecondsBetweenFrames 0x80181d54: (b - a) / speed / 30 (r13 - 0x764c);
// 9999999 (0x8028563c) when either is past the last frame.
static float anim_secs_between(const AiAnimState* m, float from, float to) {
	if (from > m->end || to > m->end || m->speed == 0.0f)
		return 9999999.0f;
	return (to - from) / m->speed / 30.0f;
}

// The seconds until the mover reaches `frame`: GetNumSecondsUntilThisFrame 0x80181ce8 while it
// plays, else the engine's delay (+0x58) and the frames from where it stands.
static float anim_secs_until(const AiAnimState* m, float delay, float frame) {
	return m->playing ? anim_secs_between(m, m->frame, frame) : delay + anim_secs_between(m, m->frame, frame);
}

// AIActionPickRouteToAvoidAnimation::CanThisCarBeatThisAnimation 0x800578f8: true with no
// animation, or its spot behind us; else whether we get there (less 0.3 s, DAT_8026dc64) before
// the engine reaches its first frame or after the tail has passed its second -- but never while
// the train is in the crossing and we wait stopped (|speed| <= 0.001) within 30 m of it.
static bool can_beat_animation(const AiCar* a) {
	const AiWorld* w = a->world;
	if (!a->animSet || !w->trainOn)
		return true;
	const float c = tp_compare_distances(a->animDist, a->coord.dist);  // Car +0x7ec
	if (c <= 0.0f)  // DAT_8026dc60
		return true;
	const float t = ai_how_long_to_cover(a->car, c) - 0.3f;
	const float t1 = anim_secs_until(&w->trainEngine, w->trainDelay, a->animFrame1);
	const float t2 = anim_secs_until(&w->trainTail, w->trainDelay, a->animFrame2);
	bool r = t < t1 || t > t2;
	if (t1 < 0.0f && 0.0f < t2 && fabsf(a->car->speed - 0.0f) <= 0.001f && c < 30.0f)  // DAT_8026dc68 / dc6c
		r = false;
	return r;
}

// AIDriver::WantToTakeSignpost 0x800686c0.
static bool want_to_take_signpost(AiCar* a, const Signpost* sp) {
	AiWorld* w = a->world;
	if (a->self.driver == AI_DRIVER_TRAFFIC)
		return traffic_want_to_take_signpost(a, sp);
	// Type 8 is taken by human drivers only.
	if (sp->type == 2)
		return true;
	if (sp->type == 5 || sp->type == 7)
		return false;
	if (sp->type == 9) {  // the way round the train when it would block us (0x80068724)
		if (!a->animSet)
			set_animation(a, sp);
		return !can_beat_animation(a);
	}
	if (sp->unke[1] != 0)  // +0xf
		return false;
	// The race's TrackInfo +0xb8 (0x80068784): 0xffff, the grace period gates it; else only once
	// the race has run more than that many seconds (Race +0x14 x 0.00025, 0x8026eae0). Nine PC
	// tracks have 0, the rest 0xffff.
	if (w->shortcutSecs < 0) {
		if (grace_period_active(a))
			return false;
	} else if (!((float)(int32_t)w->raceTime * 0.00025f > (float)w->shortcutSecs)) {
		return false;
	}
	// AICarController::MadeDecisionToChaseTargetCar 0x8004c08c: false (Car +0x18, the Player whose
	// GetTargetCar it asks, is NULL for an AI car).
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
	if (a->self.driver == AI_DRIVER_TRAFFIC)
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

float ai_how_long_to_cover(const CarSim* car, float d) {
	const float v = car->speed, acc = car_forward_accel(car);
	if (0.001f < fabsf(acc - 0.0f)) {  // DAT_8026de90 / de94
		const float disc = v * v + (acc + acc) * d;
		const float s = 0.0f < disc ? sqrtf(disc) : 0.0f;
		return (s - v) / acc;
	}
	if (0.001f < fabsf(v - 0.0f))
		return d / v;
	return 99999.0f;  // DAT_8026de8c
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
	// Movement 0. In a drag race (DAT_802f5730 or r13 - 0x7a54) a racer (Car +0x24 3 or 2) reads the
	// Graph at r13 - 0x5990 (built 0x80062360: (0, 5) to (100, 1)) at its mph (Car +0x3d0 x 2.237).
	// (Retail's other way in, TheRaceParameters +0 == 0x44b with r13 - 0x76c4 set and r13 - 0x76bc
	// 4, is no event of the PC game's.) A traffic car (+0x24 4) moves 1.0.
	if (a->world->drag && a->self.driver == AI_DRIVER_RACER) {
		const float mph = a->car->speed * 2.237f;
		if (mph <= 0.0f)
			return 5.0f;
		if (mph >= 100.0f)
			return 1.0f;
		return 5.0f + (1.0f - 5.0f) * (mph / 100.0f);
	}
	if (a->self.driver == AI_DRIVER_TRAFFIC)
		return 1.0f;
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

// ChoiceToTry (0x1d0 bytes): a choice, its target, and what IsDriveable made of it.
typedef struct {
	AiChoice c;                 // +0x0
	DriveTarget dt;             // +0x10
	bool pref;                  // +0x1bc: on the preferred side
	float score;                // +0x1c0
	const AiAvoidable* hitAv;   // +0x1c4
	float hitTime;              // +0x1c8
} AiChoiceToTry;

static void ctt_init(AiChoiceToTry* t) {
	choice_set(&t->c, 0, NULL, false, 0.0f);  // DrivingChoice::Clear
	dt_init(&t->dt);
	dt_clear(&t->dt, 0.0f, NULL);
	t->pref = false;
	t->score = -1.0f;      // DAT_8026e27c
	t->hitAv = NULL;
	t->hitTime = 99999.0f;  // DAT_8026e280
}

// DrivingChoice::TryChoice 0x8005fa30: a driveable choice that scores at least the best so far
// (within 0.1) becomes the best; one that scored at all, on the preferred side of the car the
// present choice would hit and not wide, becomes the fallback. Returns: it scored.
static bool try_choice(AiCar* a, float thresh, AiChoiceToTry* t, bool* found, AiChoiceToTry* best,
                       AiChoiceToTry* fb, const AiAvoidable* hitCur) {
	t->score = -1.0f;  // DAT_8026e2a8
	t->hitAv = NULL;
	t->hitTime = 99999.0f;  // DAT_8026e2ac
	if (is_driveable(a, thresh, &t->c, &t->dt, t->pref, &t->score, &t->hitAv, &t->hitTime, 0) &&
	    (best->score < t->score || fabsf(t->score - best->score) <= 0.1f)) {  // DAT_8026e2b4
		*found = true;
		*best = *t;
	}
	const bool r = 0.001f < fabsf(t->score - -1.0f);  // DAT_8026e2b8
	if (r && choice_is_side(t->c.type) && !t->c.wide && t->c.av == hitCur && t->pref) {
		*fb = *t;
		fb->c.wide = false;
	}
	return r;
}

// DrivingChoice::MakeNewChoice 0x8005f390: the present choice (when `b`), else the driving
// location, else a side of each car around (both, then the preferred one wide for a car coming
// the other way), the best scoring driveable one; failing all, the preferred side of the car the
// present choice hits if that hits later, else the present choice (or the location's target).
// *side: the result is on the preferred side. Returns: a driveable choice was found.
static bool make_new_choice(AiCar* a, float thresh, AiChoice* choice, DriveTarget* dt, bool* side, bool b) {
	static AiChoiceToTry cur, tmp, best, fb;  // PORT: static (four DriveTargets; AI is single-threaded)
	ctt_init(&cur);
	ctt_init(&tmp);
	ctt_init(&best);
	ctt_init(&fb);
	bool found = false;
	const AiAvoidable* hitCur = NULL;
	set_choice_driving_location(&cur.c);
	if (choice_is_valid(a, choice))
		cur.c = *choice;
	if (b) {
		cur.pref = false;
		const AiNearby* e;
		if (choice_is_side(cur.c.type) && (e = near_find(a, cur.c.av)) != NULL)
			cur.pref = are_equal(get_preferred_side(a, e), cur.c.type);
		try_choice(a, thresh, &cur, &found, &best, &fb, NULL);
		hitCur = cur.hitAv;
		if (cur.pref && cur.c.av == cur.hitAv)
			fb = cur;
	}
	bool s;
	if (!found) {
		set_choice_driving_location(&tmp.c);
		if (!b || !choice_is_equal(&tmp.c, &cur.c)) {
			tmp.pref = false;
			try_choice(a, thresh, &tmp, &found, &best, &fb, hitCur);
		}
		if (!found) {
			for (int k = 0; k < a->nearCount; k++) {
				const AiNearby* e = &a->near[k];
				if (!do_we_care(a, e))
					continue;
				const int pref = get_preferred_side(a, e);
				bool r2 = false, r3;
				choice_set(&tmp.c, 2, e->av, false, 0.0f);
				tmp.pref = are_equal(pref, 2);
				if (!b || !choice_is_equal(&tmp.c, &cur.c))
					r2 = try_choice(a, thresh, &tmp, &found, &best, &fb, hitCur);
				choice_set(&tmp.c, 3, e->av, false, 0.0f);
				tmp.pref = are_equal(pref, 3);
				r3 = r2;
				if (!b || !choice_is_equal(&tmp.c, &cur.c))
					r3 = try_choice(a, thresh, &tmp, &found, &best, &fb, hitCur) || r2;
				const float* v = e->av->car->vel;
				if (!r3 && v[0] * a->car->vel[0] + v[1] * a->car->vel[1] < 0.0f) {  // DAT_8026e278
					choice_set(&tmp.c, pref == 2 ? 2 : 3, e->av, true, 0.0f);
					tmp.pref = true;
					try_choice(a, thresh, &tmp, &found, &best, &fb, hitCur);
				}
			}
			if (!found) {
				if (!choice_is_valid(a, &fb.c) || fb.hitTime < cur.hitTime - 0.1f) {  // DAT_8026e284
					if (fabsf(cur.score - -1.0f) <= 0.001f) {  // DAT_8026e288
						set_choice_driving_location(choice);
						fill_up_drive_target(a, dt, 1.0f, 0.0f, 99999.0f, 2);  // r13 - 0x78c8
						s = false;
					} else {
						*choice = cur.c;
						*dt = cur.dt;
						s = cur.pref;
					}
				} else {
					*choice = fb.c;
					*dt = fb.dt;
					s = true;
				}
				*side = s;
				fixup_exclude(a, choice, dt, s);
				return false;
			}
		}
	}
	*choice = best.c;
	*dt = best.dt;
	*side = best.pref;
	fixup_exclude(a, choice, dt, *side);
	return true;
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
		// 0x80053574: a class-0 Collision 0.4 s old or more (ticks x 0.00025, 0x8026d620..)
		// while |velocity| (Car +0x3d0) is under 5 m/s, or within 0.001 of it.
		for (int i = 0; i < a->nColl && !stuck; i++)
			if (a->collClass[i] == 0 && a->collAge[i] >= 0.4f &&
				(c->speed < 5.0f || fabsf(c->speed - 5.0f) <= 0.001f))
				stuck = true;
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
	if (!(0.9f <= f[0] * d[0] + f[1] * d[1]))
		return false;
	// 0x80053918: a class-0 Collision 0.4 s old or more while under 5 m/s (0x8026d680..) vetoes it.
	for (int i = 0; i < a->nColl; i++)
		if (a->collClass[i] == 0 && a->collAge[i] >= 0.4f && a->car->speed < 5.0f)
			return false;
	return true;
}

// HasFailed 0x80053a6c.
static bool get_unstuck_failed(const AiCar* a, const AiAction* x) {
	if (loc_clear(&a->loc))
		return true;
	if (x->hasMinLife && secs_since(a->world, x->tick1e8) < x->minLife)
		return false;
	if (get_heading_classification(a, true) == 2)
		return true;
	// 0x80053b3c: a class-1 Collision 0.4 s old or more while |speed| is under 5 m/s (or within
	// 0.001 of it, 0x8026d6a4..).
	const float v = a->car->speed;
	for (int i = 0; i < a->nColl; i++)
		if (a->collClass[i] == 1 && a->collAge[i] >= 0.4f && (fabsf(v) < 5.0f || fabsf(v - 5.0f) <= 0.001f))
			return true;
	return false;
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

// ---- AvoidAvoidable (AIActionAvoidAvoidable 0x800509d8..0x80051484) ----

// AIActionIJustGotHit::AIActionIJustGotHit 0x80053e04 (+0x1e8 the car, +0x1ec 0).
static void make_i_just_got_hit(AiAction* x, const AiWorld* w, float lifetime, int score, const AiAvoidable* av) {
	action_init(x, w, AI_ACTION_I_JUST_GOT_HIT, lifetime, score);
	x->av = av;
}

// AIActionAvoidAvoidable::AIActionAvoidAvoidable 0x800509d8 (score, lifetime, the car, f, b1, b2).
static void make_avoid_avoidable(AiAction* x, const AiWorld* w, float lifetime, int score, const AiAvoidable* av,
                                 float f, bool ok, bool side) {
	action_init(x, w, AI_ACTION_AVOID_AVOIDABLE, lifetime, score);
	x->av = av;
	x->aaF = f;
	x->aaEnd = f + 2.0f;  // DAT_8026d1f8
	x->aaOk = ok;
	x->aaSide = side;
	x->aaTick = x->aaStart = w->tick;
}

// AIActionAvoidAvoidable::CalculateScore 0x80050b60: 300 when the car's target hits a car within
// AIDriverAvoidAvoidableImpactTimeThreshold (2 s): *choice is MakeNewChoice's way round it, *ok
// whether it found one. Else 300 when the present choice is a side of a car still cared about
// and reached within 2.3 s (or closer than 10 m when level with it): keep at it. *t the time.
static int avoid_avoidable_score(AiCar* a, const AiAvoidable** av, AiChoice* choice, float* t, bool* ok, bool* side) {
	static DriveTarget tmp;  // PORT: static (the AI is single-threaded)
	dt_init(&tmp);
	dt_clear(&tmp, 0.0f, NULL);  // DAT_8026d214
	*ok = false;
	*side = false;
	*t = 99999.0f;  // DAT_8026d218
	const float thresh = 2.0f;  // AIDriverAvoidAvoidableImpactTimeThreshold 0x803c0dd0
	float ht = 99999.0f;
	const AiAvoidable* who = who_will_hit(a, thresh, &a->pd.target, &ht);  // Car +0x30
	if (who && ht < thresh) {
		*av = who;
		*t = ht;
		*choice = a->choice;
		*ok = make_new_choice(a, thresh, choice, &tmp, side, true);
		return 300;
	}
	if (!choice_is_side(a->choice.type) || a->myIndex == -1)  // (NFSUG-3DS guard: GetRelativeD reads entry -1)
		return -1;
	const AiNearby* e = near_find(a, a->choice.av);
	if (!e || !do_we_care(a, e))
		return -1;
	const float relD = near_rel_d(a, e);
	float f = 99999.0f;
	if (fabsf(e->alongVel) <= 0.01f) {  // DAT_8026d21c
		const float* p0 = a->car->pos;
		const float* p1 = e->av->car->pos;
		const float dx = p0[0] - p1[0], dy = p0[1] - p1[1], dz = p0[2] - p1[2];
		if (sqrtf(dx * dx + dy * dy + dz * dz) < 10.0f)  // DAT_8026d224
			f = thresh;
	} else {
		f = relD / e->alongVel + 0.3f;  // DAT_8026d220
	}
	if (!(f <= thresh + 2.0f))  // DAT_8026d228
		return -1;
	*av = a->choice.av;
	*t = f;
	*choice = a->choice;
	*ok = true;
	// DecideIfIsPreferredSide 0x80061cb0.
	*side = are_equal(get_preferred_side(a, e), choice->type);
	return 300;
}

// AIActionAvoidAvoidable::HasBeenAccomplished 0x80050d90 (HasExpired / HasFailed: 0).
static bool avoid_avoidable_accomplished(const AiCar* a, const AiAction* x) {
	return x->aaEnd < secs_since(a->world, x->aaStart);
}

// AIAction::SetDesiredSpeedSlowerThanThisAvoidable 0x8004f884: its speed less `less`, the time to
// close the gap.
static void set_desired_speed_slower(const AiCar* a, AiAction* x, const AiNearby* e, float less) {
	x->speed = vlen3(e->av->car->vel) - less;
	const float along = e->alongVel;
	float t = 99999.0f;  // DAT_8026d0f0
	if (0.01f < fabsf(along))  // DAT_8026d0ec
		t = ((near_rel_d(a, e) - near_me(a)->halfD) - e->halfD) / along;
	x->time = t;
	if (x->speed < 0.0f)  // DAT_8026d0e8
		x->speed = 0.0f;
	if (x->time < 0.1f)  // DAT_8026d0f4
		x->time = 0.1f;
}

// AIActionAvoidAvoidable::CalculatePointsToDrive 0x80050e04.
static void avoid_avoidable_points(AiCar* a, AiAction* x) {
	const AiWorld* w = a->world;
	AiChoice* choice = &a->choice;
	const AiNearby* me = a->myIndex != -1 ? near_me(a) : NULL;  // (NFSUG-3DS: retail reads entry -1)
	const AiNearby* other = near_find(a, choice->av);
	const AiNearby* e = near_find(a, x->av);
	x->dt = a->pd.target;  // Car +0x30
	x->speedBool = true;
	x->p3 = 0.0f;  // DAT_8026d280
	x->useLineSpeed = true;
	// (Two DoWeCareAboutThisAvoidable calls with unused results.)
	bool slow = false;
	if (e && a->car->speed < 10.0f && vlen3(e->av->car->vel) < 5.0f)  // DAT_8026d284 / d294
		slow = true;
	const bool mayChoose = !grace_period_active(a) || av_is_player(x->av);
	const bool rechoose = 0.0f < secs_since(w, x->aaTick) && mayChoose;
	bool skip = false;
	if (rechoose) {
		if (choice->type == 1 && slow) {
			choice_set(choice, 2, e->av, false, 0.0f);
			if (!is_enough_room(a, choice))
				choice_set(choice, 3, e->av, false, 0.0f);
		}
		x->aaSide = false;
		x->aaOk = make_new_choice(a, 2.0f, choice, &x->dt, &x->aaSide, true);  // r13 - 0x78f0
		x->aaTick = w->tick;
		if (x->aaOk || 20.0f < a->car->speed) {  // DAT_8026d2a4
			if (choice->type == 1)
				other = NULL;
			else if (choice_is_side(choice->type))
				other = near_find(a, choice->av);
		} else {
			// Nowhere to go: the location, eased towards the roomier side.
			dt_clear(&x->dt, 0.0f, NULL);
			choice_set(choice, 1, NULL, false, 0.0f);
			const int line = a->loc.line;
			if (me && me->closest >= 0) {
				const FuturePoint* p = &a->fp.fp[me->closest];
				const float l = near_get_l(me, line);
				if (fabsf(fpt_get_max_l(p, line) - l) <= fabsf(fpt_get_min_l(p, line) - l))
					fill_up_drive_target(a, &x->dt, 0.0f, 0.0f, 99999.0f, 4);
				else
					fill_up_drive_target(a, &x->dt, 0.0f, 0.0f, 99999.0f, 3);
			}
			x->aaOk = true;
		}
	}
	bool check;
	if (x->dt.count == 0)
		check = choice->type != 0 && choice_is_valid(a, choice);
	else if (choice->type != 0) {
		skip = rechoose;
		check = rechoose || choice_is_valid(a, choice);
	} else
		check = false;
	if (!skip) {
		if (!check) {
			x->aaOk = false;
			choice_set(choice, 1, NULL, false, 0.0f);
		}
		float sc = -1.0f, ht = 99999.0f;  // DAT_8026d2a8 / d27c
		const AiAvoidable* hit = NULL;
		x->aaOk = is_driveable(a, 2.0f, choice, &x->dt, x->aaSide, &sc, &hit, &ht, 0);
		if (x->dt.count == 0) {
			build_drive_target(a, choice, &x->dt, 2);
			x->aaOk = false;
		}
	}
	if (!x->aaOk && ((e && do_we_care(a, e)) || (other && do_we_care(a, other)))) {
		const AiNearby* t = (e && !e->av->car->blinking) ? e : NULL;  // Avoidable::IsBlinking
		if (t && me) {
			const int line = a->loc.line;
			const float relL = near_rel_l(a, t, line);
			float relD = near_rel_d(a, t);
			float minD = 0.0f;
			if (av_is_player(t->av)) {
				relD = t->alongVel * 0.1f + relD;  // DAT_8026d2ac
				minD = me->halfD * 0.5f;           // DAT_8026d28c
			}
			if (fabsf(relL) < me->halfL + t->halfL + 1.0f && minD < relD) {  // DAT_8026d290
				x->useLineSpeed = false;
				if (slow)
					x->useLineSpeed = true;
				else
					set_desired_speed_slower(a, x, t, 0.1f);
				if (av_is_traffic(t->av) && x->speed < 20.0f)  // (or IsCopCar: no cops)
					x->speed = 20.0f;
			}
		}
	}
	x->pointsValid = true;
}

// ---- IJustGotHit (AIActionIJustGotHit 0x80053e04..0x80054330) ----

// CalculateMaxDeceleration 0x80059898: what the brakes can do at `v` (negative), from the
// CarPhysicsInfo (Car +0x20): the downforce terms +0x264 / +0x268, the mass +0x110 and the front /
// rear tyres' +0xdc / +0xfc.
static float calculate_max_deceleration(const CarSim* c, float v) {
	const float m = c->info.mass;
	const float grip = (c->wheel[2].tire[3] + c->wheel[0].tire[3]) * 0.5f;  // DAT_8026de08
	return -(((fabsf(v) * 0.5f) * (c->info.a1 + c->info.a2) + 9.8f * m) * grip) / m;  // Gravity 0x803c0f00
}

// AIAction::SetDesiredSpeedToMaxDeceleration 0x8004f9cc.
static void set_desired_speed_to_max_deceleration(const AiCar* a, AiAction* x, float t) {
	const float v = a->car->speed;  // Car +0x3d0
	x->time = t;
	x->speed = calculate_max_deceleration(a->car, v) * t + v;
}

// AIAction::GetMostImportantNearbyCollidingAvoidable 0x8004fe64: of the car's Collisions with
// an impulse sum of `thresh` or more whose other car is nearby (race cars only when `raceOnly`),
// the player's first, else the nearest ahead. (Car-vs-WorldObject Collisions: none here.)
static const AiNearby* most_important_colliding(const AiCar* a, float thresh, bool raceOnly) {
	const AiNearby* best = NULL;
	for (int i = 0; i < a->numHits; i++) {
		if (a->hitImpulse[i] < thresh)
			continue;
		const AiNearby* e = near_find(a, a->hitAv[i]);
		if (!e || (raceOnly && !av_is_race_car(e->av)))
			continue;
		bool take = false;
		if (!best || (av_is_player(e->av) && !av_is_player(best->av)))
			take = true;
		else if (av_is_player(e->av) == av_is_player(best->av)) {
			const float db = near_rel_d(a, best), de = near_rel_d(a, e);
			if ((db < 0.0f && 0.0f < de) || de < db)  // DAT_8026d1b4
				take = true;
		}
		if (take)
			best = e;
	}
	return best;
}

// AIActionIJustGotHit::CalculateScore 0x80053ed0: 400 with the car that hit us (any impulse:
// DAT_8026d714 is -1).
static int i_just_got_hit_score(const AiCar* a, const AiAvoidable** av) {
	*av = NULL;
	const AiNearby* e = most_important_colliding(a, -1.0f, true);
	if (!e)
		return -1;
	*av = e->av;
	return 400;
}

// HasBeenAccomplished 0x80053f3c: no race car touching any more (else follow the new one).
static bool i_just_got_hit_accomplished(const AiCar* a, AiAction* x) {
	const AiNearby* e = most_important_colliding(a, -1.0f, true);  // DAT_8026d718
	if (e)
		x->av = e->av;
	return e == NULL;
}

// CalculatePointsToDrive 0x80054004: steer to the side of the car away from it; ahead of us while
// we point the right way, brake hard; a racer that hit us: keep up (or drop back behind the player
// when level with it); else just ahead of it, full speed.
static void i_just_got_hit_points(AiCar* a, AiAction* x) {
	AiChoice* choice = &a->choice;
	const AiNearby* e = near_find(a, x->av);
	x->useLineSpeed = false;
	x->speedBool = true;
	x->p3 = 0.0f;  // DAT_8026d768
	if (!e) {
		bool side = false;
		make_new_choice(a, 2.0f, choice, &x->dt, &side, true);  // r13 - 0x78f0
		x->useLineSpeed = true;
	} else {
		const float relL = near_rel_l(a, e, a->loc.line);
		choice_set(choice, relL <= 0.0f ? 3 : 2, x->av, false, 0.0f);
		build_drive_target(a, choice, &x->dt, 0);
		float less = 0.1f;  // DAT_8026d778
		bool slower = true;
		if (get_heading_classification(a, false) == 1 && 0.0f < near_rel_d(a, e)) {
			set_desired_speed_to_max_deceleration(a, x, 0.2f);  // DAT_8026d76c
			slower = false;
		} else if (!av_is_player(x->av) || a->self.driver == AI_DRIVER_TRAFFIC) {
			if (near_rel_d(a, e) <= 0.0f) {
				x->speed = 1000.0f;  // vtable +0xc4: GetMaxSpeed (a racer's)
				x->time = 0.0f;
				slower = false;
			}
			// (A traffic car facing away from it keeps its speed: no traffic runs this action.)
		} else {
			const AiNearby* me = a->myIndex != -1 ? near_me(a) : NULL;
			const float sum = (me ? me->halfD : 0.0f) + e->halfD;
			const float d = near_rel_d(a, e);
			if (d <= sum - 2.8f) {  // DAT_8026d770
				if (d < -sum + 2.8f) {
					x->speed = 1000.0f;
					x->time = 0.0f;
				} else {
					x->useLineSpeed = true;
				}
				slower = false;
			} else {
				less = 6.0f;  // DAT_8026d774
			}
		}
		if (slower)
			set_desired_speed_slower(a, x, e, less);
	}
	if (!x->useLineSpeed && x->speed < 20.0f)  // DAT_8026d77c
		x->speed = 20.0f;
	x->pointsValid = true;
}

// ---- AvoidCrossTraffic (AIActionAvoidCrossTraffic 0x800549c4..0x800553bc) ----

static bool need_to_avoid_traffic_car(const AiCar* a, const AiAvoidable* av);
static void maybe_use_nitrous(AiCar* a, AiAction* x);

// WantTrafficLanes 0x80054b44: a drag race (DAT_802f5730 or r13 - 0x7a54).
static bool cross_want_traffic_lanes(const AiCar* a) {
	return a->world->drag;
}

// AIActionAvoidCrossTraffic::AIActionAvoidCrossTraffic 0x800549c4 (lifetime, window, time, score,
// the car).
static void make_avoid_cross_traffic(AiAction* x, const AiWorld* w, float lifetime, float window, float t, int score,
                                     const AiAvoidable* av) {
	action_init(x, w, AI_ACTION_AVOID_CROSS_TRAFFIC, lifetime, score);
	x->ctEnd = t + 2.0f;  // DAT_8026d878
	x->ctWindow = window;
	x->av = av;
	x->avTime = t;
	x->ctStart = w->tick;
	x->ctEmitter = av_is_traffic(av) && av->ai ? av->ai->emitter : NULL;
}

// CalculateScore 0x80054b6c: 400 when the car's target meets an ambient (cross) traffic car within
// 2 s (r13 - 0x78f0); in a drag race any car. *t the time.
static int avoid_cross_traffic_score(const AiCar* a, const AiAvoidable** av, float* t) {
	*av = NULL;
	float ht = 0.0f;  // DAT_8026d898
	const AiAvoidable* hit = who_will_hit(a, 2.0f, &a->pd.target, &ht);
	bool yes = false;
	if (hit) {
		if (cross_want_traffic_lanes(a))
			yes = true;
		else if (av_is_traffic(hit) && hit->ai && hit->ai->ambient)  // its goal's IsAmbientCar (vt +0x24)
			yes = true;
	}
	if (!yes)
		return -1;
	*av = hit;
	*t = ht;
	return 400;
}

// GetLength 0x801c4898: the cross route's middle point's wider side (0 with no route,
// DAT_8028b544).
static float emitter_length(const CrossTrafficEmitter* e) {
	const TrackRoute* r = e->route < 0 ? NULL : tr_get_route(e->route);
	if (!r || r->numPoints <= 0)
		return 0.0f;
	const TrackRoutePoint* pt = &r->points[r->numPoints / 2];
	return pt->widthLeft - pt->widthRight < 0.0f ? pt->widthRight : pt->widthLeft;
}

// GetDAT 0x801c47f8 (traffic.c's emitter_dat): the middle point's distance around the track.
static float emitter_dat_ai(const CrossTrafficEmitter* e) {
	const TrackRoute* r = e->route < 0 ? NULL : tr_get_route(e->route);
	if (!r || r->numPoints <= 0)
		return 0.0f;  // DAT_8028b540
	return tr_point_get_distance_around_track(&r->points[r->numPoints / 2]);
}

// HasBeenAccomplished 0x80054c68: past the emitter's crossing (by its width and our half length),
// or (no emitter, or a drag race) no car to avoid any more. Else follow the car the target meets.
static bool avoid_cross_traffic_accomplished(const AiCar* a, AiAction* x) {
	float ht = 99999.0f;  // DAT_8026d89c
	const AiAvoidable* hit = who_will_hit(a, 2.0f, &a->pd.target, &ht);
	bool done;
	if (!cross_want_traffic_lanes(a) && x->ctEmitter && a->myIndex != -1) {
		const AiNearby* me = near_me(a);
		const float myDat = me->av->trackDist ? *me->av->trackDist : 0.0f;
		const float d = tp_compare_distances(emitter_dat_ai(x->ctEmitter), myDat);
		done = d < -(emitter_length(x->ctEmitter) + me->halfD);
	} else {
		done = !hit || !need_to_avoid_traffic_car(a, hit);
	}
	if (!done && hit) {
		x->av = hit;
		x->avTime = ht;
	}
	return done;
}

// DrivingChoice::ChooseOffsetFromDrivingLine 0x80061874: the present choice (a side of an
// avoidable becomes the location) if driveable, else the location on the line, else offsets from
// the line 4, 8, ... m (the left first when `left`) while the road is that wide; none: the
// present choice's target, false.
static bool choose_offset_from_driving_line(AiCar* a, float thresh, AiChoice* choice, DriveTarget* dt, bool left) {
	const int line = a->loc.line;
	const FuturePoint* p = a->myIndex != -1 && near_me(a)->closest >= 0 ? &a->fp.fp[near_me(a)->closest] : NULL;
	float sc = -1.0f, ht = 99999.0f;  // DAT_8026e408 / e404
	const AiAvoidable* hit = NULL;
	if (choice_is_side(choice->type))
		choice_set(choice, 1, NULL, false, 0.0f);  // DAT_8026e40c
	if (is_driveable(a, thresh, choice, dt, false, &sc, &hit, &ht, 0))
		return true;
	AiChoice c;
	choice_set(&c, 1, NULL, false, 0.0f);
	bool ok = is_driveable(a, thresh, &c, dt, false, &sc, &hit, &ht, 0);
	if (!ok && p) {
		float off = 4.0f;  // DAT_8026e410
		bool roomMin, roomMax;
		do {
			roomMin = fpt_get_min_l(p, line) < -off;
			roomMax = off < fpt_get_max_l(p, line);
			const float first = left ? -off : off, second = -first;
			const bool r1 = left ? roomMin : roomMax, r2 = left ? roomMax : roomMin;
			if (r1) {
				choice_set(&c, 1, NULL, false, first);
				ok = is_driveable(a, thresh, &c, dt, false, &sc, &hit, &ht, 0);
			}
			if (!ok && r2) {
				choice_set(&c, 1, NULL, false, second);
				ok = is_driveable(a, thresh, &c, dt, false, &sc, &hit, &ht, 0);
			}
			off += 4.0f;
		} while (!ok && (roomMax || roomMin));
	}
	if (!ok) {
		build_drive_target(a, choice, dt, 0);
		return false;
	}
	*choice = c;
	return true;
}

static bool change_traffic_lane(AiCar* a, float thresh, AiChoice* choice, DriveTarget* dt, bool toRight);
static bool choose_traffic_lane(AiCar* a, float thresh, AiChoice* choice, DriveTarget* dt);

// CalculatePointsToDrive 0x80054e1c: an offset from the line that misses it; failing that, flat
// out (with nitrous) if we clear it in time, else slow by the time to it (the graph (0, 0),
// (w/3, 0.9), (w, 0.999), (w + 0.001, 1) of the window w) to at least 20 m/s.
static void avoid_cross_traffic_points(AiCar* a, AiAction* x) {
	AiChoice* choice = &a->choice;
	const AiNearby* e = near_find(a, x->av);
	bool slow = false, flat = false;
	if (!e) {
		fill_up_drive_target(a, &x->dt, 0.0f, 0.0f, 99999.0f, 0);  // DAT_8026d8f0 / d900
	} else {
		bool ok;
		if (cross_want_traffic_lanes(a))  // a drag race: the next traffic lane over
			ok = change_traffic_lane(a, 2.0f, choice, &x->dt, 0.0f < e->latVel);  // r13 - 0x78f0
		else
			ok = choose_offset_from_driving_line(a, 2.0f, choice, &x->dt, 0.0f < e->latVel);
		if (!ok) {
			if (0.001f < fabsf(x->avTime - 0.0f)) {  // DAT_8026d8f4
				const float D = near_rel_d(a, e);
				float acc[3];
				carsim_accel(a->car, acc);  // GetForwardAcceleration 0x80028f40
				const float fwd = acc[0] * a->car->R[0][0] + acc[1] * a->car->R[0][1] + acc[2] * a->car->R[0][2];
				const float t = x->avTime;
				if (3.0f < fwd * 0.5f * t * t + e->alongVel * t + D)  // DAT_8026d8f8 / d8fc
					slow = true;
				else
					flat = true;
			} else if (0.0f < near_rel_d(a, e)) {
				slow = true;
			}
		}
	}
	if (!slow) {
		if (flat) {
			x->speed = 2000.0f;  // GetMaxSpeed (vtable +0xc4) twice
			x->p3 = x->time = 0.0f;
			maybe_use_nitrous(a, x);
		} else {
			x->speed = 1000.0f;
			x->time = 0.0f;
			x->p3 = 2.0f;  // DAT_8026d914
		}
		// (SetArtificialColour: the debug tint.)
	} else {
		const float wnd = x->ctWindow, t = x->avTime;
		const float gx[4] = {0.0f, wnd / 3.0f, wnd, wnd + 0.001f};  // DAT_8026d8fc, d8f4
		const float gy[4] = {0.0f, 0.9f, 0.999f, 1.0f};               // DAT_8026d904 / d908 / d90c
		float f;
		if (t <= gx[0])
			f = gy[0];
		else if (gx[3] <= t)
			f = gy[3];
		else {
			f = gy[3];
			for (int k = 0; k < 3; k++)
				if (gx[k] <= t && t < gx[k + 1]) {
					f = gy[k] + (gy[k + 1] - gy[k]) * ((t - gx[k]) / (gx[k + 1] - gx[k]));
					break;
				}
		}
		if (1.0f <= f) {
			x->speed = 1000.0f;
			x->p3 = 2.0f;
			x->time = 0.0f;
		} else {
			x->p3 = f + f;
			x->speed = a->car->speed * f;
			x->time = 0.0f;
		}
		if (x->speed < 20.0f)  // DAT_8026d918
			x->speed = 20.0f;
	}
	if (cross_want_traffic_lanes(a))  // 0x80055388
		choose_traffic_lane(a, 2.0f, choice, &x->dt);
	x->pointsValid = true;
	x->useLineSpeed = false;
	x->speedBool = x->catchUp = true;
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

// ---- AIGoalWinDragRace (a drag race's AI racers) ----------------------------------------------

static void make_drive_traffic_lane(AiAction* x, const AiWorld* w, float lifetime, int score);
static void drive_traffic_lane_points(AiCar* a, AiAction* x);

// AIActionIJustGotHitDragRace (0x80055410..0x800559b8): type 0xd, the car that hit us at +0x1e8.
static void make_i_just_got_hit_drag(AiAction* x, const AiWorld* w, float lifetime, int score, const AiAvoidable* av) {
	action_init(x, w, AI_ACTION_I_JUST_GOT_HIT_DRAG, lifetime, score);
	x->av = av;
}

// CalculateScore 0x800554bc: 400 with a race car that hit us at least 8.33 (DAT_8026d93c).
static int i_just_got_hit_drag_score(const AiCar* a, const AiAvoidable** av) {
	*av = NULL;
	const AiNearby* e = most_important_colliding(a, 8.3333f, true);
	if (!e)
		return -1;
	*av = e->av;
	return 400;  // AIActionIJustGotHitDragRaceScore 0x803c39a4
}

// HasBeenAccomplished 0x80055528: no race car touching (any impulse, DAT_8026d940 -1).
static bool i_just_got_hit_drag_accomplished(const AiCar* a, AiAction* x) {
	const AiNearby* e = most_important_colliding(a, -1.0f, true);
	if (e)
		x->av = e->av;
	return e == NULL;
}

static int drag_car_type(const AiCar* a) {
	return a->traffic ? 4 : AI_CAR_TYPE_RACER;
}

// The nearest traffic lane to `pos` at FuturePoint `i` (GetNearestTrafficLane on its route
// point; -1 none).
static int drag_nearest_lane(const AiCar* a, const float pos[3], int i) {
	const TrackRoutePoint* pt = 0 <= i && i < a->fp.count ? fpt_route_point(&a->fp.fp[i]) : NULL;
	return pt ? tr_get_nearest_traffic_lane(pos, pt, a->fp.dir, 0xff, 0xff) : -1;
}

// The common tail of both drag actions' CalculatePointsToDrive: the drive target on the line,
// the controller's max speed (vtable +0xc4: AIDriver::GetMaxSpeed 0x8006991c, 1000).
static void drag_action_tail(AiCar* a, AiAction* x) {
	build_drive_target(a, &a->choice, &x->dt, 0);
	x->pointsValid = true;
	x->speed = a->traffic ? 24.5865f : 1000.0f;
	x->p3 = 0.0f;
	x->useLineSpeed = false;
	x->time = 0.0f;
	x->speedBool = true;
	x->catchUp = true;
}

// CalculatePointsToDrive 0x800555f0: onto a traffic lane clear of the car that hit us. Both on
// the same lane: the one further off its middle (or, both on it, the one behind) moves to the
// next lane away from the other, when FuturePoint::CanChangeDrivingLine allows; else this car's
// nearest lane. (DragController::SetLanesToNotLockOnto for a human's car: not here.)
static void i_just_got_hit_drag_points(AiCar* a, AiAction* x) {
	const AiNearby* me = a->myIndex >= 0 ? near_me(a) : NULL;
	const AiNearby* e = me && x->av ? near_find(a, x->av) : NULL;
	const int lane = me ? drag_nearest_lane(a, a->car->pos, me->closest) : -1;
	const int his = e && e->av->car ? drag_nearest_lane(a, e->av->car->pos, e->closest) : -1;
	if (lane == -1 || his == -1) {
		if (a->choice.type == 0)
			choice_set(&a->choice, 1, NULL, false, 0.0f);
		drag_action_tail(a, x);
		return;
	}
	bool change = false;
	const float relL = near_rel_l(a, e, lane);
	if (lane == his) {
		const float myL = near_get_l(me, lane), hisL = near_get_l(e, lane);
		if (me->halfL <= fabsf(myL) || e->halfL <= fabsf(hisL))
			change = !(fabsf(myL) < fabsf(hisL));
		else
			change = 0.0f <= near_rel_d(a, e);
		const int to = relL < 0.0f ? lane - 1 : lane + 1;
		if (!fp_can_change_driving_line(&a->fp, me->closest, lane, to, drag_car_type(a), a->coord.dist, ctrl_dir(a)))
			change = true;
	}
	int line = lane;
	if (change) {
		const int to = 0.0f <= relL ? lane - 1 : lane + 1;
		if (fp_can_change_driving_line(&a->fp, me->closest, lane, to, drag_car_type(a), a->coord.dist, ctrl_dir(a)))
			line = to;
	}
	a->loc.line = line;  // SetDrivingLine
	choice_set(&a->choice, 1, NULL, false, 0.0f);
	drag_action_tail(a, x);
}

// AIActionHitWallDragRace (0x800559d8..0x80055de8): type 0x10. CalculateScore 0x80055a90: 300
// while one of the car's Collisions involves a wall (IsWallInvolved; PORT: AiCar.wallContact);
// HasBeenAccomplished 0x80055b1c: none does.
static int hit_wall_drag_score(const AiCar* a) {
	return a->wallContact ? 300 : -1;
}

// AIActionPickRouteToAvoidAnimation (0x800577bc..0x80057ea8): type 0x13. CalculateScore 0x80057ab0:
// 600 (AIActionPickRouteToAvoidAnimationScore 0x803c39bc) while the FuturePoints hold a type-9
// signpost (+0xd0) and the driver has its animation (+0x4d4). HasBeenAccomplished 0x80057af0: the
// animation's spot is behind the car. HasFailed 0x80057ba8: never. CleanUp 0x80057e64: the
// AnimationToAvoidInfo cleared. (GetNewDrivingLine 0x8005789c: not called on the ported paths.)
static int pick_route_to_avoid_animation_score(const AiCar* a) {
	return a->fp.firstType9 != -1 && a->animSet ? 600 : -1;
}

static bool pick_route_to_avoid_animation_accomplished(const AiCar* a) {
	return tp_compare_distances(a->animDist, a->coord.dist) < 0.0f;  // DAT_8026dc70
}

// CalculatePointsToDrive 0x80057bb0: the line (a drag race's traffic lane) at full speed; stopped
// short when the type-9 signpost was not taken and the train cannot be beaten, or the way is
// blocked: on a driving line no new choice, on a traffic lane a race car ahead of us and across it
// that no lane change gets round.
static void pick_route_to_avoid_animation_points(AiCar* a, AiAction* x) {
	const AiWorld* w = a->world;
	x->speed = a->traffic ? 24.5865f : 1000.0f;  // vtable +0xc4: GetMaxSpeed
	x->p3 = 2.0f;                                // DAT_8026dcd0
	x->time = 0.0f;
	x->useLineSpeed = !w->drag;
	x->pointsValid = x->speedBool = x->catchUp = true;
	bool stop = false;
	if (a->fp.firstType9 != -1) {
		const Signpost* sp = fp_which_signpost_was_taken(&a->fp, a->fp.firstType9);
		x->prOnRoute = sp && sp->type == 9;
	} else if (!x->prOnRoute && !can_beat_animation(a)) {
		stop = true;
	}
	const int line = a->loc.line;  // DrivingInformation +0x38c +8
	if (tr_is_forwards_driving_line(line)) {
		bool side = false;
		if (!make_new_choice(a, 2.0f, &a->choice, &x->dt, &side, true))  // r13 - 0x78f0
			stop = true;
	} else {
		float sc, ht;
		const AiAvoidable* hit = NULL;
		if (!is_driveable(a, 2.0f, &a->choice, &x->dt, false, &sc, &hit, &ht, 0) && hit && av_is_race_car(hit) &&
		    a->myIndex >= 0) {
			const AiNearby* e = near_find(a, hit);
			if (e && 0.0f < near_rel_d(a, e) && near_rel_l(a, e, line) < near_me(a)->halfL + e->halfL &&
			    !change_traffic_lane(a, 2.0f, &a->choice, &x->dt, 0.0f < e->latVel)) {
				stop = true;
				build_drive_target(a, &a->choice, &x->dt, 0);
			}
		}
	}
	if (stop) {
		x->useLineSpeed = false;
		x->time = x->speed = 0.0f;
	}
}

// CalculatePointsToDrive 0x80055c10: back onto the nearest traffic lane.
static void hit_wall_drag_points(AiCar* a, AiAction* x) {
	const AiNearby* me = a->myIndex >= 0 ? near_me(a) : NULL;
	const int lane = me ? drag_nearest_lane(a, a->car->pos, me->closest) : -1;
	if (lane != -1) {
		a->loc.line = lane;
		choice_set(&a->choice, 1, NULL, false, 0.0f);
	} else if (a->choice.type == 0) {
		choice_set(&a->choice, 1, NULL, false, 0.0f);
	}
	drag_action_tail(a, x);
}

// AIGoalWinDragRace::ChooseNewAction 0x8004ece4: GetUnstuck (as the road race's), then
// PickRouteToAvoidAnimation (lifetime -1: DAT_8026d098), HitWallDragRace, IJustGotHitDragRace (these
// two with no type / score test, lifetime -1: DAT_8026d098), AvoidCrossTraffic, else the default
// (CreateDefaultAction 0x8004ef0c: DriveTrafficLane, lifetime -1 (DAT_8026d09c), score 0
// (r13 - 0x4d3c)). GetSpeedLimit 0x80062f80 is 1e9 and ThrowOutDriveTargetEveryThink 1, as the
// road race's.
static bool drag_choose_new_action(AiCar* a, AiAction* out, int curType, int minScore) {
	const AiWorld* w = a->world;
	int s;
	if (curType != AI_ACTION_GET_UNSTUCK && minScore <= 500 && allowed_to_call_get_unstuck(a) &&
	    (s = get_unstuck_score(a)) > -1) {
		const float minLife = get_min_lifetime_for_get_unstuck(a);
		a->lastUnstuck = w->tick;
		make_get_unstuck(out, w, 5.0f, minLife, s);
		return true;
	}
	if ((s = pick_route_to_avoid_animation_score(a)) > -1) {  // 0x8004edb0
		action_init(out, w, AI_ACTION_PICK_ROUTE_TO_AVOID_ANIMATION, -1.0f, s);
		return true;
	}
	if ((s = hit_wall_drag_score(a)) > -1) {
		action_init(out, w, AI_ACTION_HIT_WALL_DRAG, -1.0f, s);
		return true;
	}
	const AiAvoidable* hit = NULL;
	if ((s = i_just_got_hit_drag_score(a, &hit)) > -1) {
		make_i_just_got_hit_drag(out, w, -1.0f, s, hit);
		return true;
	}
	if (curType != AI_ACTION_AVOID_CROSS_TRAFFIC && minScore <= 400) {  // r13 - 0x4d24
		const AiAvoidable* ct = NULL;
		float t = 99999.0f;  // DAT_8026d094
		if ((s = avoid_cross_traffic_score(a, &ct, &t)) > -1) {
			maybe_honk_and_or_blink(a, ct);  // 0x8004eeb4
			make_avoid_cross_traffic(out, w, -1.0f, 2.0f, t, s, ct);
			return true;
		}
	}
	make_drive_traffic_lane(out, w, -1.0f, 0);
	return true;
}

// AICarController::Think 0x8004b304's drag-race start: the launch time (+0x494) is drawn once,
// World::Random between TheDifficultyInfo +0x39c / +0x3a0 by skill (0x803077a8 / 0x803077ac:
// -5 .. -1.8 s) + 0.001. Negative (always, with the retail table): from that long before the GO
// until the race runs (Race +0 == 4), PsychoDriver::SetDesiredSpeed(100, 0, 0, true) -- the revs
// against the start hold. Positive: held at 0 until that long after the GO. True: think no more.
static bool drag_launch(AiCar* a) {
	AiWorld* w = a->world;
	if (a->dragLaunch == 0.0f) {
		const int s = skill_row(a);
		const float lo = diff_float(w, 0x39c + s * 0x54, -3.0f), hi = diff_float(w, 0x3a0 + s * 0x54, -2.5f);
		a->dragLaunch = b_random_float_seeded(hi - lo, &w->seed) + lo + 0.001f;  // DAT_8026cea4
	}
	if (0.0f <= a->dragLaunch) {
		const float since = race_started(w) ? secs_since(w, w->raceStartTick) : -1.0f;  // DAT_8026cebc
		if (since < a->dragLaunch) {
			pd_set_desired_speed(&a->pd, 0.0f, 0.0f, 0.0f, false);
			pd_steer_straight_ahead(&a->pd);
			return true;
		}
	} else if (w->secsToGo < -a->dragLaunch && !w->canStart) {
		pd_set_desired_speed(&a->pd, 100.0f, 0.0f, 0.0f, true);  // DAT_8026cea8
		pd_steer_straight_ahead(&a->pd);
		return true;
	}
	return false;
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
	case AI_ACTION_AVOID_AVOIDABLE:
		return avoid_avoidable_accomplished(a, x);
	case AI_ACTION_I_JUST_GOT_HIT:
		return i_just_got_hit_accomplished(a, x);
	case AI_ACTION_AVOID_CROSS_TRAFFIC:
		return avoid_cross_traffic_accomplished(a, x);
	case AI_ACTION_I_JUST_GOT_HIT_DRAG:
		return i_just_got_hit_drag_accomplished(a, x);
	case AI_ACTION_HIT_WALL_DRAG:  // 0x80055b1c
		return !a->wallContact;
	case AI_ACTION_PICK_ROUTE_TO_AVOID_ANIMATION:
		return pick_route_to_avoid_animation_accomplished(a);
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
	if (x->type == AI_ACTION_AVOID_CROSS_TRAFFIC) {  // 0x800553bc
		choice_set(&a->choice, 1, NULL, false, 0.0f);  // DAT_8026d91c
	} else if (x->type == AI_ACTION_GET_UNSTUCK) {  // 0x80053d8c
		find_where_i_am(a, true);
		pd_clear_steering_memory(&a->pd);  // PsychoDriver vtable +0xc4
	} else if (x->type == AI_ACTION_PICK_ROUTE_TO_AVOID_ANIMATION) {  // 0x80057e64
		a->animSet = false;  // AnimationToAvoidInfo::Clear 0x800691ac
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
	case AI_ACTION_AVOID_AVOIDABLE:
		avoid_avoidable_points(a, x);
		break;
	case AI_ACTION_I_JUST_GOT_HIT:
		i_just_got_hit_points(a, x);
		break;
	case AI_ACTION_AVOID_CROSS_TRAFFIC:
		avoid_cross_traffic_points(a, x);
		break;
	case AI_ACTION_DRIVE_TRAFFIC_LANE:  // the drag goal's default
		drive_traffic_lane_points(a, x);
		break;
	case AI_ACTION_I_JUST_GOT_HIT_DRAG:
		i_just_got_hit_drag_points(a, x);
		break;
	case AI_ACTION_HIT_WALL_DRAG:
		hit_wall_drag_points(a, x);
		break;
	case AI_ACTION_PICK_ROUTE_TO_AVOID_ANIMATION:
		pick_route_to_avoid_animation_points(a, x);
		break;
	case AI_ACTION_END_OF_RACE: {  // 0x80055f3c
		bool side = false;
		make_new_choice(a, 2.0f, &a->choice, &x->dt, &side, true);  // DAT_8026da68
		x->pointsValid = true;
		x->p3 = x->speed = x->time = 0.0f;
		x->useLineSpeed = false;
		x->speedBool = x->catchUp = true;
		break;
	}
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
	if (w->drag && drag_choose_new_action(a, out, curType, minScore))  // DecideCurrentGoal: WinDragRace
		return;
	if (curType != AI_ACTION_GET_UNSTUCK && minScore <= 500 && allowed_to_call_get_unstuck(a) &&
	    (s = get_unstuck_score(a)) > -1) {
		const float minLife = get_min_lifetime_for_get_unstuck(a);
		a->lastUnstuck = w->tick;  // JustCalledGetUnstuckAction 0x8004d7ac
		make_get_unstuck(out, w, 5.0f, minLife, s);
		return;
	}
	// (PickRouteToAvoidAnimation: the drag goal's alone, above.)
	if (curType != AI_ACTION_I_JUST_GOT_HIT && minScore <= 400) {  // AIActionIJustGotHitScore 0x803c39a0
		const AiAvoidable* hit = NULL;
		if ((s = i_just_got_hit_score(a, &hit)) > -1) {
			make_i_just_got_hit(out, w, -1.0f, s, hit);  // DAT_8026d07c
			return;
		}
	}
	if (curType != AI_ACTION_AVOID_CROSS_TRAFFIC && minScore <= 400) {  // AIActionAvoidCrossTrafficScore 0x803c399c
		const AiAvoidable* ct = NULL;
		float t = 99999.0f;  // DAT_8026d078
		if ((s = avoid_cross_traffic_score(a, &ct, &t)) > -1) {
			maybe_honk_and_or_blink(a, ct);  // 0x8004ea3c (after GetSkillLevel, unused)
			make_avoid_cross_traffic(out, w, -1.0f, 2.0f, t, s, ct);  // r13 - 0x4ce0, DAT_8026d080
			return;
		}
	}
	if (curType != AI_ACTION_AVOID_AVOIDABLE && minScore <= 300) {  // AIActionAvoidAvoidableScore 0x803c3994
		const AiAvoidable* aav = NULL;
		AiChoice c = a->choice;
		float t;
		bool ok, side;
		if ((s = avoid_avoidable_score(a, &aav, &c, &t, &ok, &side)) > -1 &&
			(maybe_honk_and_or_blink(a, aav), should_we_avoid(a, aav))) {  // 0x8004eaa8, then ShouldWeAvoid
			a->choice = c;
			// AIActionAvoidAvoidableLifetime 0x803c39dc (-1); the float is the score's bool (sic).
			make_avoid_avoidable(out, w, -1.0f, s, aav, ok ? 1.0f : 0.0f, side, false);
			return;
		}
	}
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
		// PullOver (9, the default): unreachable for a racer -- the only store to +0x3f4 outside
		// the ctor and InterruptAction is FinishCar 0x800368b0's EndOfRace (0x11), and
		// TrafficController has its own ChooseNewAction. NFSUG-3DS: JustDrive (not ported).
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

// A Graph of 11 bVector2 points out of TheDifficultyInfo (LE floats).
static float diff_graph(const AiWorld* w, int off, float x) {
	float pts[11][2];
	memcpy(pts, w->difficulty + off, sizeof pts);
	return ai_graph_value(pts, 11, x);
}

// Linear::Init 0x80190940 (0, y0, 9, y1) and GetValue 0x80190960 at the skill.
static float skill_linear(float y0, float y1, int skill) {
	return y0 + (y1 - y0) * ((float)skill / 9.0f);  // DAT_8026cf20 / DAT_8026cf34
}

// AICarController::CalculateDistanceAndPositionBoost 0x8004c988: the AI car's lead over the player
// through the difficulty graphs (*dist) and the rank difference (*pos).
static void calc_dist_and_pos_boost(const AiCar* a, int skill, float* dist, float* pos) {
	const AiWorld* w = a->world;
	*dist = *pos = 0.0f;  // DAT_8026cf20
	if (!w->catchUp || !w->difficulty)
		return;
	// The lap wrap (TheRaceParameters +0x90, or online) does not apply.
	const float m = w->trackLength * (a->progress - w->playerProgress);
	if (!(m <= diff_float(w, 0x828, 0.0f)))  // DAT_80307c34
		return;
	// MinLapsInRaceForDistanceBoostClassification 0x803c0db4 {0, 4}.
	const int set = w->pointToPoint ? 0 : (w->laps >= 4 ? 1 : 0);
	const int h = (unsigned)(w->traffic - 2) < 2u ? 0x58 : 0;
	const float v1 = diff_graph(w, set * 0xb0 + h, m);
	const float v2 = diff_graph(w, 0x160 + set * 0xb0 + h, m);
	float d = skill_linear(v1, v2, skill);
	// Speed: retail's Car +0x3cc for a MellowMover, else +0x3d0 (the PhysicsMover here).
	float sp = ((a->car->speed - w->playerSpeed) * -0.005f) / (m * 0.01f * m + 1.0f);  // cf38 cf3c cf30
	if (sp < -0.05f)  // DAT_8026cf40
		sp = -0.05f;
	if (sp > 0.05f)  // DAT_8026cf44
		sp = 0.05f;
	*dist = d + sp;
	const int dr = w->playerRank - a->rank;
	const int idx = dr >= 0 ? dr + 7 : dr + 8;
	if (idx < 0 || idx > 15)
		return;  // PORT: retail reads past the 16 entries
	*pos = skill_linear(diff_float(w, 0x2c0 + idx * 4, 0.0f), diff_float(w, 0x300 + idx * 4, 0.0f), skill);
}

// AICarController::DecideBoostFactor 0x8004c534: the catch-up rubber band. a->boost scales the
// line speed (ExecuteCurrentAction), a->carBoost (at least 1) the car's PhysicsMover::SetBoost.
static void decide_boost_factor(AiCar* a) {
	AiWorld* w = a->world;
	// No RacingCar (traffic), +0x46c off, a human's car, or a drag race: nothing.
	if (a->traffic || !a->boostOn || w->drag)
		return;
	const bool act = a->haveAction && a->action.catchUp;
	const float raceSecs = (float)w->raceTime * 0.00025f;  // DAT_8026cf10
	const int skill = a->skill > 0 ? a->skill : 0;
	const float minTime = diff_float(w, 0x3cc + skill * 0x54, 0.0f);  // 0x803077d8
	if (secs_since(w, a->boostTick) <= diff_float(w, 0x824, 0.0f))  // DAT_80307c30
		return;
	a->boostTick = w->tick;
	a->boostTarget = false;
	float f = 1.0f;  // DAT_8026cf14
	// r13 - 31000 == 0 and the game mode not 9 (not online / split screen here).
	if (w->numPlayers > 0) {
		if (!act)
			goto done;
		if (minTime <= raceSecs && w->havePlayer) {
			a->boostTarget = true;  // numPlayers == 1: player 1
			float d, p;
			calc_dist_and_pos_boost(a, skill, &d, &p);
			f = p * w->playerWeight + d + 1.0f;
			a->boostDist = d;
			a->boostPos = p;
		}
	}
	if (act && a->boostTarget && w->difficulty) {
		const float minF = diff_float(w, 0x398 + skill * 0x54, 0.0f);  // 0x803077a4
		// Player::CatchupAllowed 0x80031be0: 1.
		const float r = w->playerSpeedRatio;
		const int rk = w->playerRank;
		if (rk >= 0 && rk < 8) {
			float tab[2];
			memcpy(tab, w->difficulty + (r < 1.0f ? 0x358 : 0x338) + rk * 8, sizeof tab);
			AiTable t;
			ai_table_init(&t, tab, 2, 0.0f, 9.0f);  // DAT_8026cf18 / cf1c
			float f2 = (r - 1.0f) * ai_table_value(&t, (float)skill) + 1.0f;
			if (f2 < minF)
				f2 = minF;
			f = f * f2;
			a->boostSpeed = f2;
		}
	}
done:
	a->carBoost = f < 1.0f ? 1.0f : f;  // Car +0x400
	a->boost = f;                       // +0x4ac
}

// AICarController::ExecuteCurrentAction 0x8004d070.
static void execute_current_action(AiCar* a) {
	AiWorld* w = a->world;
	AiAction* x = &a->action;
	pd_set_target(&a->pd, &x->dt);
	decide_boost_factor(a);  // DecideBoostFactor 0x8004c534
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
	if (w->drag && !a->traffic && drag_launch(a))
		return;
	if (!w->canStart) {
		if (w->drag)  // Think: a drag race's car keeps its controls (the launch's)
			return;
		pd_set_desired_speed(&a->pd, 0.0f, 0.0f, 0.0f, true);
		pd_steer_straight_ahead(&a->pd);
		// +0x428 = 20000 and the movement-mode timers (Car::SetMovementMode 0x8004b564..0x8004b630):
		// left out -- a racer here stays on its PhysicsMover (no MellowMover / BeltMover).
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
	timer_count_down(&a->crossedTimer, dt);  // +0x47c (+0x424 / +0x428: the movers' timers, left
	                                         // out; +0x43c / +0x440: the ctor's, read nowhere)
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
	// TrackPathManager::FindResetZone 0x8004baf0 on the car's track path coordinate (Car +0x7d8)
	// and Car::MaybeResetToTrackPathZone: the caller's, which has the coordinate (zoneCheck).
	a->zoneCheck = true;
	a->prevChoice = a->choice;  // SetChoice(+0x49c, the current choice)
	if (a->stopped) {
		stop_driving(a);
		clean_up_after_think(a);
		return;
	}
	// DecideCurrentGoal 0x800681f0: WinDragRace (2) in a drag race (DAT_802f5730 / r13 - 0x7a54),
	// else WinRoadRace (1). (SteerPlayerInDragRace, a human's: not here.)
	a->haveGoal = true;
	if (!a->haveAction) {
		if (w->drag)
			make_drive_traffic_lane(&a->action, w, -1.0f, 0);  // CreateDefaultAction 0x8004ef0c
		else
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

// FuturePoints::GetFirstTrafficIntersection 0x801bead0: the first FuturePoint at a traffic
// intersection, NULL none.
static const FuturePoint* first_inter_fp(const AiCar* a) {
	const FuturePoints* f = &a->fp;
	if (f->firstIntersection < 0 || f->firstIntersection >= f->count)
		return NULL;  // (NFSUG-3DS: past the count too)
	return &f->fp[f->firstIntersection];
}

// The callers' TrackRoutePoint::GetTrafficIntersection on that point (NULL with no route point,
// where retail reads the array at 0).
static TrafficIntersection* first_inter(const AiCar* a) {
	const FuturePoint* p = first_inter_fp(a);
	return p ? tint_of_point(fpt_route_point(p)) : NULL;
}

// A traffic car's place in the intersections' IncomingTrafficCar array (Car +0xa - 0x32), -1 for
// any other car (GetDriverInfo +4 != 3).
static int inter_slot(const AiCar* a) {
	return a && a->traffic ? a->slot : -1;
}

// FuturePoints::GetDistanceToFirstTrafficIntersection 0x801beaf4: from the front of this car (its
// NearbyAvoidable D + halfD) to the start of the stopping zone (12 m short of the crossing road);
// 999999 (DAT_8028aec4) with none.
static float distance_to_first_inter(const AiCar* a, const AiNearby* me) {
	const FuturePoint* p = first_inter_fp(a);
	if (!p)
		return 999999.0f;
	const TrafficIntersection* ti = first_inter(a);
	const float len = ti ? tint_get_length(ti, p->route, a->fp.dir) : 0.0f;  // vtable +0x14: the direction
	return p->dist - len - tint_get_length_of_stopping_zone(ti) - me->D - me->halfD;
}

// TrafficController::FlagUpcomingTrafficIntersections 0x8018f92c: tell the first intersection ahead
// how far off this car is and when it will get there (0 inside, 99999 when about stopped: speed
// Car +0x3cc at most 0.001, DAT_80286f4c / f50).
static void flag_upcoming_intersections(AiCar* a) {
	if (a->fp.count == 0 || a->nearCount == 0 || a->myIndex < 0)
		return;
	const FuturePoint* p = first_inter_fp(a);
	TrafficIntersection* ti = first_inter(a);
	if (!p || !ti)
		return;
	const float d = distance_to_first_inter(a, near_me(a));
	float eta = 0.0f;  // DAT_80286f48
	if (0.0f < d) {
		const float v = carsim_forward_speed(a->car);
		if (v <= 0.001f) {
			eta = 99999.0f;
		} else {
			eta = d / v;
			if (eta - 0.0f < 0.0f)
				eta = 0.0f;
		}
	}
	if (a->traffic)  // AddCarToList: traffic cars only
		tint_add_car(ti, d, eta, inter_slot(a), p->route);
}

// AIAction::NeedToAvoidTrafficCar 0x80050060: with a traffic intersection ahead, a traffic car is
// not avoided while the two come at it along different routes (the baton sorts them out).
static bool need_to_avoid_traffic_car(const AiCar* a, const AiAvoidable* av) {
	if (!av || av->driver != AI_DRIVER_TRAFFIC || !first_inter_fp(a))
		return true;
	const TrafficIntersection* ti = first_inter(a);
	if (!ti)
		return true;  // NFSUG-3DS: retail reads the array at 0
	const int other = av->ai ? inter_slot(av->ai) : -1;
	return !tint_cars_on_different_routes(ti, other, inter_slot(a));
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

// DrivingChoice::CanChangeTrafficLane 0x80061b78: FuturePoint::CanChangeDrivingLine from the
// current line at this car's point, and the lane driveable (IsDriveable with DAT_8026e414 0 /
// 99999 on a DrivingLocation copy set to it).
static bool can_change_traffic_lane(AiCar* a, float thresh, DriveTarget* dt, int lane) {
	const AiNearby* me = a->myIndex >= 0 ? near_me(a) : NULL;
	if (!me || !fp_can_change_driving_line(&a->fp, me->closest, a->loc.line, lane, a->traffic ? 4 : AI_CAR_TYPE_RACER,
		a->coord.dist, ctrl_dir(a)))
		return false;
	return is_driveable_on_lane(a, thresh, lane, dt);
}

// DrivingChoice::ChangeTrafficLane 0x80061738: on a forwards traffic lane, the nearest lane 1..5
// over that can be changed to (line - k before line + k when `toRight` is set -- the caller's
// bool: the other car moving left; else line + k first); off one, ChooseTrafficLane (and false).
static bool change_traffic_lane(AiCar* a, float thresh, AiChoice* choice, DriveTarget* dt, bool toRight) {
	if (!(choice->type == 1 && tr_is_forwards_traffic_lane(a->loc.line))) {
		choose_traffic_lane(a, thresh, choice, dt);
		return false;
	}
	const int line = a->loc.line;
	for (int k = 1; k < 6; k++) {
		const int first = toRight ? line - k : line + k, second = toRight ? line + k : line - k;
		int to = -999;
		if (can_change_traffic_lane(a, thresh, dt, first))
			to = first;
		else if (can_change_traffic_lane(a, thresh, dt, second))
			to = second;
		if (to != -999) {
			a->loc.line = to;  // SetDrivingLine
			choice_set(choice, 1, NULL, false, 0.0f);  // DAT_8026e400
			return true;
		}
	}
	return false;
}

// (AIAction::GetNewTrafficLane 0x80050214, the traffic actions' GetNewDrivingLine: not called on
// the ported paths -- left out.)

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
	x->speed = a->traffic ? traffic_max_speed(a) : 1000.0f;  // vtable +0xc4 (AIDriver::GetMaxSpeed 0x8006991c)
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
	if (lane != cur && !fp_can_change_driving_line(&a->fp, near_me(a)->closest, cur, lane, 4, a->coord.dist, ctrl_dir(a)))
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

// --- ObeyTrafficIntersections (0x80056b48..0x80057774)

// DecideWayToProceed 0x80056ea8: left (CanProceedLeft 0x80056c74: never) / right (CanProceedRight
// 0x80056c7c) / straight by a World::Random(1) draw (DAT_8026dbb8) against -1 / 0.33 steps. Nothing
// reads the way back, so only the draw (it moves the World's random sequence) and straight (1)
// are kept.
static int decide_way_to_proceed(AiCar* a) {
	const float r = b_random_float_seeded(1.0f, &a->world->seed);
	(void)r;
	return 1;  // (CanProceedRight's 3 for r < 0.33 on the rightmost lane: not ported, unused)
}

// AIActionObeyTrafficIntersections::AIActionObeyTrafficIntersections 0x80056b48.
static void make_obey_intersections(AiAction* x, const AiWorld* w, float lifetime, int score, TrafficIntersection* ti,
                                    int way) {
	action_init(x, w, AI_ACTION_OBEY_INTERSECTIONS, lifetime, score);
	x->oiInter = ti;
	x->oiWay = way;
	x->oiStopped = false;
}

// CalculateScore 0x80056ff8: 600 with a traffic intersection ahead, else -1.
static int obey_intersections_score(AiCar* a, TrafficIntersection** ti, int* way) {
	*ti = NULL;
	*way = 0;
	if (!first_inter_fp(a))
		return -1;
	*ti = first_inter(a);
	*way = decide_way_to_proceed(a);
	return 600;  // AIActionObeyTrafficIntersectionsScore (r13 - 0x4d08)
}

// HasBeenAccomplished 0x8005710c: no intersection ahead; a new one restarts the action on it
// (ResetForNewIntersection 0x80056c34).
static bool obey_intersections_accomplished(AiCar* a, AiAction* x) {
	if (!first_inter_fp(a))
		return true;
	TrafficIntersection* ti = first_inter(a);
	if (ti != x->oiInter) {
		x->oiInter = ti;
		x->oiStopped = false;
		x->oiWay = decide_way_to_proceed(a);
	}
	return false;
}

// CalculatePointsToDrive 0x8005728c: follow the car ahead in this lane like AvoidAsTraffic (stop
// within 15 m of it, else 6 m/s, when it is under 1.5 s or 30 m off); then, made to stop or without
// the baton, slow to 6 m/s within 30 m of the stopping zone and stop at it (marking the stop once
// under 0.5 m/s); with the baton taken (SetBaton), drive on at the max. (SetArtificialColour:
// debug, not ported.)
static void obey_intersections_points(AiCar* a, AiAction* x) {
	const FuturePoint* p = first_inter_fp(a);
	TrafficIntersection* ti = first_inter(a);
	const float mx = traffic_max_speed(a);  // vtable +0xc4
	x->speed = mx;
	if (p && ti && a->myIndex >= 0) {
		const AiNearby* me = near_me(a);
		const int line = a->loc.line;
		float t = 0.0f, d = 0.0f;  // DAT_8026dc14
		const AiAvoidable* who = is_someone_ahead(a, near_get_l(me, line), 30.0f, line, &t, &d);  // DAT_8026dc18
		if (who && need_to_avoid_traffic_car(a, who) && (t < 1.5f || d < 30.0f)) {  // DAT_8026dc1c
			if (d <= 15.0f) {  // DAT_8026dc20
				if (x->speed - 0.0f >= 0.0f)
					x->speed = 0.0f;
			} else if (x->speed - 6.0f >= 0.0f) {  // DAT_8026dc24
				x->speed = 6.0f;
			}
		}
		bool hold = false;
		const int route = p->route;
		if (!x->oiStopped && tint_must_stop_before_proceeding(ti, route, a->fp.dir))
			hold = true;
		else if (!tint_allowed_to_proceed(ti, route, a->fp.dir))
			hold = true;
		else
			tint_set_baton(ti, route);
		const float D = distance_to_first_inter(a, me);
		if (hold) {
			const float cap = D <= 30.0f ? 6.0f : mx;  // DAT_8026dc18 / dc24
			if (x->speed - cap >= 0.0f)
				x->speed = cap;
			if (D < 0.0f) {
				if (x->speed - 0.0f >= 0.0f)
					x->speed = 0.0f;
				if (a->car->speed < 0.5f)  // Car +0x3d0, DAT_8026dc34
					x->oiStopped = true;
			}
		} else if (x->speed - mx >= 0.0f) {
			x->speed = mx;
		}
	}
	// (NFSUG-3DS: with no point or record, retail reads through NULL; HasBeenAccomplished ends the
	// action on the next think.)
	if (a->choice.type == 0)
		choice_set(&a->choice, 1, NULL, false, 0.0f);
	build_drive_target(a, &a->choice, &x->dt, 0);
	x->time = 0.0f;
	x->pointsValid = true;
	x->p3 = 1.0f;  // DAT_8026dc38 (the car-ahead branch's 0 / 2 are overwritten here)
	x->catchUp = false;
	x->useLineSpeed = false;
	x->speedBool = true;
}

// --- Headlights and horn

// Car::HonkAndOrBlinkHeadlights 0x80027d10: a new burst once the last one is over (d1 + d2 + d3 s).
static void honk_and_or_blink_headlights(AiCar* a, float d1, float d2, float d3, bool lights, bool horn, bool once) {
	const AiWorld* w = a->world;
	if (!(a->hbD1 + a->hbD2 + a->hbD3 < secs_since(w, a->hbTick)))  // DAT_8026a338: 0.00025 s a tick
		return;
	a->hbTwice = once;
	a->hbTick = w->tick;
	a->hbD1 = d1;
	a->hbD2 = d2;
	a->hbD3 = d3;
	a->hbLights = lights;
	a->hbHorn = horn;
	a->hbCount++;
}

void ai_update_headlights_and_horn(AiCar* a) {
	const AiWorld* w = a->world;
	const float d1 = a->hbD1;
	float t = secs_since(w, a->hbTick);  // DAT_8026a348
	bool on = true;
	if (d1 <= t) {
		t = t - d1;
		if (t < d1)
			on = !a->hbTwice;
		else if (a->hbD3 <= t - a->hbD2)
			on = false;
	}
	a->brightLights = on && a->hbLights;  // || Car +0x838 (the player's flash: never on an AI car)
	// The driver's StartHonkHorn / StopHonkHorn (CarDriver vtable +0x9c / +0xa4): AIDriver's and
	// TrafficController's are empty on the GameCube (EAXTrafficCar honks on its own, ugengine.c).
	a->hornOn = on && a->hbHorn;
}

// AICarController::MaybeHonkAndOrBlinkHeadlights 0x8004cdb4: before AvoidAvoidableAsTraffic, a
// traffic car (Car +0x24 4) may flash and honk at the car it slows for; before AvoidCrossTraffic
// and AvoidAvoidable a racer may too, at the player it cares about (RenderFlare caps the
// headlights at 1 either way, so the flash shows nothing; the draws keep World::Random's order) -- only the player (or any
// non-traffic, non-cop car in the AI demo, RCState 9, not in the port). Six World::Random draws.
static void maybe_honk_and_or_blink(AiCar* a, const AiAvoidable* av) {
	if (!av || av->driver == AI_DRIVER_TRAFFIC)  // IsCopCar (no cops in UG) / IsTrafficCar
		return;
	if (!av_is_player(av))  // RaceCoordinator +0 != 9 (AIDemoMode)
		return;
	const AiNearby* e = near_find(a, av);
	// Car +0x24: 3 an AI racer (DoWeCareAboutThisAvoidable 0x800596a0), 4 traffic (always).
	bool care = a->traffic;
	if (!a->traffic && e && a->myIndex >= 0) {
		const float m = av_is_player(e->av) ? -0.5f : 0.0f;  // DAT_8026ddfc / DAT_8026ddf8
		care = -(e->halfD + near_me(a)->halfD + m) < near_rel_d(a, e);
	}
	if (!care || !e)
		return;  // (NFSUG-3DS: no entry -- retail reads through NULL)
	uint32_t* seed = &a->world->seed;
	const float r1 = b_random_float_seeded(0.4f, seed);            // DAT_8026cf4c
	const float d2 = b_random_float_seeded(0.2f, seed) + 0.15f - 0.1f;  // cf54, cf58, cf5c
	float d3 = b_random_float_seeded(0.4f, seed) + 0.3f - 0.2f;   // cf50
	bool once = b_random_float_seeded(1.0f, seed) < 0.5f;          // cf60, cf64
	float pHorn;
	if (e->alongVel <= 50.0f) {  // DAT_8026cf68
		if (!a->traffic || -3.0f <= e->alongVel)  // DAT_8026cf70
			pHorn = av_is_player(e->av) ? 0.75f : (a->nearCount < 6 ? 0.075f : 0.05f);  // cf74, cf7c, cf78
		else
			pHorn = 1.0f;
	} else {
		pHorn = 1.0f;
		once = true;
		d3 = d3 + 0.6f;  // DAT_8026cf6c
	}
	const bool horn = b_random_float_seeded(1.0f, seed) < pHorn;
	bool lights = false;
	if (horn) {
		const float pLights = 50.0f < e->alongVel ? 0.9f : 0.5f;  // DAT_8026cf80 / cf64
		lights = b_random_float_seeded(1.0f, seed) < pLights;
	}
	honk_and_or_blink_headlights(a, r1 + 0.3f - 0.2f, d2, d3, lights, horn, once);
}

// AIGoalBeTrafficCar::ChooseNewAction 0x8004f020 (CreateDefaultAction 0x8004f14c: DriveTrafficLane,
// lifetime -1, score r13 - 0x4d3c = 0). AIGoalBeAmbientTrafficCar's 0x8004f180 is the same but for
// ObeyTrafficIntersections' lifetime (r13 - 0x4ce0, AvoidCrossTraffic's: also -1).
static void traffic_choose_new_action(AiCar* a, AiAction* out, int curType, int curScore) {
	const AiWorld* w = a->world;
	if (curType != AI_ACTION_OBEY_INTERSECTIONS && curScore <= 600) {
		TrafficIntersection* ti;
		int way;
		const int s = obey_intersections_score(a, &ti, &way);
		if (s > -1) {
			make_obey_intersections(out, w, -1.0f, s, ti, way);  // r13 - 0x4cc8
			return;
		}
	}
	if (curType != AI_ACTION_AVOID_AS_TRAFFIC && curScore <= 300) {
		const AiAvoidable* av;
		float t = 0.0f, d = 0.0f;
		const int s = avoid_as_traffic_score(a, &av, &t, &d);
		if (s > -1) {
			maybe_honk_and_or_blink(a, av);  // MaybeHonkAndOrBlinkHeadlights 0x8004cdb4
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
	if (x->type == AI_ACTION_OBEY_INTERSECTIONS && obey_intersections_accomplished(a, x))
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
	else if (x->type == AI_ACTION_OBEY_INTERSECTIONS)
		obey_intersections_points(a, x);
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

// AICarController::SetCurrentRoute 0x8004aab4 with a driving line (no GetNewDrivingLine): +0x3ec
// the current route's number (-1 none), then DrivingLocation::SetRoute.
static void racer_set_current_route(AiCar* a, TrackRoute* r, TrackRoutePoint* pt, int line) {
	if (!r || !pt)
		return;
	a->prevRoute = a->loc.route ? a->loc.route->number : 0xff;  // +0x3ec, a byte: -1 reads 0xff
	a->loc.route = r;
	a->loc.point = pt;
	a->loc.line = line;
}

// Race::SetInitialRoutesForAI 0x80037834, one racer: a grid slot's route takes the car on its
// closest point (FindClosestPoint, 1e8 m, flags 0, distance 0: 0x8026b1e0 / 0x8026b1dc) and the
// car's driving line (GetDrivingLineNumberForCar: its class). Without one, a drag race finds
// where the car is (FindWhereIAm(0)) and puts it on its nearest traffic lane; any other race only
// does FindWhereIAm(0) for the first AI racer (the NearestRoutePointInfo it fills is never valid
// before). PORT: the test track 1099's debug branch (r13-0x76c4 / -0x76bc) is left out.
int ai_set_initial_route(AiCar* a, int route, bool first) {
	if (route >= 0) {
		TrackRoute* r = tr_get_route(route);
		TrackRoutePoint* pt = r ? tr_route_find_closest_point(r, a->car->pos, 1e8f, 0, 0.0f) : NULL;
		racer_set_current_route(a, r, pt, a->carClass);
		return r && pt ? route : -1;
	}
	if (a->world->drag) {
		find_where_i_am(a, false);
		if (loc_clear(&a->loc))
			return -1;
		const int lane = tr_get_nearest_traffic_lane(a->car->pos, a->loc.point, ctrl_dir(a), 0xff, 0xff);
		racer_set_current_route(a, a->loc.route, a->loc.point, lane);
		return a->loc.route->number;
	}
	if (first) {
		find_where_i_am(a, false);
		return loc_clear(&a->loc) ? -1 : a->loc.route->number;
	}
	return -1;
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
	tint_remove_from_all(inter_slot(a));  // RemoveMeFromAllTrafficIntersections 0x8004d878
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
	flag_upcoming_intersections(a);  // FlagUpcomingTrafficIntersections 0x8018f92c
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
	// BeTrafficCar's (0x8004f020) but for ObeyTrafficIntersections' lifetime (-1 both).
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
	pw.physicsMover = false;  // a TrafficMover
	pw.wallHit = false;
	pw.tick = w->tick;
	pw.nosStopped = NULL;  // TrafficController::JustStoppedNitrous 0x8018fc34: nothing
	pd_drive(&a->pd, &pw, dt);
	pd_apply(&a->pd);
	ai_update_headlights_and_horn(a);  // Car::FinishMovement's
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
	a->carBoost = 1.0f;
	a->boostOn = true;  // +0x46c = 1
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
	pw.physicsMover = true;
	pw.wallHit = a->wallHit;
	pw.tick = w->tick;
	pw.nosStopped = &a->nosStopped;  // AIDriver::JustStoppedNitrous 0x80069934
	pd_drive(&a->pd, &pw, dt);
	pd_apply(&a->pd);
	ai_update_headlights_and_horn(a);  // Car::FinishMovement's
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
	case AI_ACTION_AVOID_CROSS_TRAFFIC: return "cross";
	case AI_ACTION_DRAFT: return "draft";
	case AI_ACTION_BLOCK: return "block";
	case AI_ACTION_JUST_DRIVE: return "justdrive";
	case AI_ACTION_PULL_OVER: return "pullover";
	case AI_ACTION_I_JUST_GOT_HIT: return "gothit";
	case AI_ACTION_I_JUST_GOT_HIT_DRAG: return "gothitdrag";
	case AI_ACTION_HIT_WALL_DRAG: return "hitwalldrag";
	case AI_ACTION_PICK_ROUTE_TO_AVOID_ANIMATION: return "avoidtrain";
	case AI_ACTION_DRIVE_TRAFFIC_LANE: return "lane";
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
