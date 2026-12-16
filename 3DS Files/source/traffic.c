// traffic -- the TrafficTeleporter, the cross traffic and the TrafficMover; see traffic.h and
// docs/retail_traffic.md.
//
// Per frame cost: the teleporter does nothing until its 1 s timer runs out (0.3 s in a drag race),
// then one traffic car's teleport try: an ambient (cross traffic) try over the track's few
// CrossTrafficEmitters, a GuessTargetDestinations walk of at most a few hundred route points ahead
// of / behind a random player, and a few TooCloseToAnotherCar passes over the world's cars. A
// TrafficMover step is a handful of sines and one PutFlatOnTrack (four ground probes).
#include "traffic.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "aiutil.h"
#include "brandom.h"
#include "trackpath.h"
#include "trafficinter.h"

#define MAX_SPEED 24.5865f  // DAT_80288fb4 / DAT_80284f94 / TrafficController +0x4cc (55 mph)

// ---- small helpers ----------------------------------------------------------------------------

// World::Random(int) / Random(float) on the World's seed (World +0x2d0).
static int rnd_i(TrafficWorld* t, int range) {
	return range > 0 ? b_random_seeded(range, &t->world->seed) : 0;
}
static float rnd_f(TrafficWorld* t, float range) {
	return b_random_float_seeded(range, &t->world->seed);
}

static void tlog(const TrafficWorld* t, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
#include <stdarg.h>
static void tlog(const TrafficWorld* t, const char* fmt, ...) {
	if (!t->log)
		return;
	char buf[192];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	t->log(buf);
}

// LoadedTrackInfo (r13 - 0x7a0c, the same record as GetTrackInfo(TheRaceParameters)): GLOBALB is
// little-endian, as the 3DS.
static int ti_byte(const TrafficWorld* t, int off) {
	return t->trackInfo ? t->trackInfo[off] : 0;
}
static float ti_float(const TrafficWorld* t, int off) {
	float f = 0.0f;
	if (t->trackInfo)
		memcpy(&f, t->trackInfo + off, 4);
	return f;
}

static float car_dist(const TrafficCar* tc) {
	return tc->ai.coord.dist;  // Car +0x7ec
}

// DrivingLocation::IsClear.
static bool loc_is_clear(const DrivingLocation* l) {
	return !l->route || !l->point;
}

// NearestRoutePointInfo::IsValid 0x80059cd0: route number below 0x78, the point on it.
static bool info_valid(const TrackRoute* r, const TrackRoutePoint* pt) {
	if (!r || !pt || (uint16_t)r->number >= 0x78)
		return false;
	const int i = tr_point_index(r, pt);
	return 0 <= i && i < r->numPoints;
}

static TrackRoutePoint* relative_point(TrackRoute* r, const TrackRoutePoint* pt, bool forwards) {
	return r && pt ? tr_route_get_relative_point(r, pt, forwards) : NULL;  // NFSUG-3DS: NULL-safe
}

// ---- Car::PutFlatOnTrack for a CarSim (carsim.c cannot be changed from here) --------------------

// Car::PutFlatOnTrack 0x80025eac: FindFlatOnTrackPosition 0x80025b3c at the car's position and
// heading (Car +0x3b0), then Car +0x4c (the target) = position less the CG. carsim_reset carries the
// same code; this is its copy for the TrafficMover, which writes the CarSim's fields directly.
// NFSUG-3DS: with a wheel off the topology the rows are the heading's alone (flat), z as it was.
static void put_flat_on_track(CarSim* c, CarSimProbe probe, void* user) {
	const float a = (float)c->heading * 9.58738e-05f, ca = cosf(a), sa = sinf(a);  // 2pi / 65536
	const float R0[3][3] = {{ca, sa, 0}, {-sa, ca, 0}, {0, 0, 1}};
	memcpy(c->R, R0, sizeof R0);
	float w[4][3];
	float sumZ = 0.0f, sumH = 0.0f;
	bool all = true;
	for (int i = 0; i < 4; i++) {
		const float* m = c->wheel[i].pos;
		w[i][0] = m[0] * ca - m[1] * sa + c->pos[0];
		w[i][1] = m[0] * sa + m[1] * ca + c->pos[1];
		w[i][2] = m[2] + c->pos[2];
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
		const float fl = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
		const float ll = sqrtf(l[0] * l[0] + l[1] * l[1] + l[2] * l[2]);
		if (fl > 0.0f && ll > 0.0f) {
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
			c->pos[2] = sumZ * 0.25f + (sumH * 0.25f + c->info.cg[2]) / u[2];
		}
	}
	for (int k = 0; k < 3; k++)
		c->target[k] = c->pos[k] - (c->info.cg[0] * c->R[0][k] + c->info.cg[1] * c->R[1][k] + c->info.cg[2] * c->R[2][k]);
}

// ---- the movers ---------------------------------------------------------------------------------

// TrafficMover::TrafficMover 0x8017ca90 (SetMovementMode(2)): the Car's x, y, heading and speed.
static void mover_init(TrafficCar* tc) {
	const CarSim* c = tc->sim;
	tc->mvPos[0] = c->pos[0];
	tc->mvPos[1] = c->pos[1];
	tc->mvHeading = (float)c->heading * 9.58738e-05f;  // DAT_80284f48
	tc->mvSpeed = c->speed;                            // Car +0x3d0
}

// SetMovementMode(1 / 3): PhysicsMover / MellowMover from the Car. PhysicsMover::
// InitializeStateFromCar 0x80081fec hands RigidBody::SetState 0x80190f30 the Car's position,
// matrix, velocity (+0x6c) and angular velocity (+0xcc), so the momenta follow from them.
// NFSUG-3DS: MellowMover is not ported; the car sim stands in for it (as for mode 1). The suspension's
// and wheels' SetState: the sim keeps what it had.
static void physics_init(TrafficCar* tc) {
	CarSim* c = tc->sim;
	const float m = c->info.mass;
	float wb[3], lb[3];
	for (int r = 0; r < 3; r++)
		wb[r] = c->R[r][0] * c->w[0] + c->R[r][1] * c->w[1] + c->R[r][2] * c->w[2];  // to the car frame
	for (int j = 0; j < 3; j++)
		lb[j] = wb[0] * c->info.I[0][j] + wb[1] * c->info.I[1][j] + wb[2] * c->info.I[2][j];
	for (int k = 0; k < 3; k++) {
		c->v[k] = c->vel[k];
		c->P[k] = c->vel[k] * m;
		c->L[k] = lb[0] * c->R[0][k] + lb[1] * c->R[1][k] + lb[2] * c->R[2][k];
	}
	c->needAux = true;
	c->probe = tc->probe;  // PORT: the sim's ground probe (a collision's re-move runs the physics at once)
	c->probeUser = tc->probeUser;
}

// Car::SetMovementMode's mover for the controller's movement (aidriver keeps the mode only).
// SetMovementMode returns early on the same mode; ResetCore and CreateNewCar pass through mode 0,
// so they set tc->mode = -1 to have the mover made again.
static void sync_mode(TrafficCar* tc) {
	const int m = tc->ai.movement;
	if (m == tc->mode)
		return;
	const bool wasPhys = tc->mode == AI_MOVE_PHYSICS || tc->mode == AI_MOVE_MELLOW;
	if (m == AI_MOVE_TRAFFIC)
		mover_init(tc);
	else if ((m == AI_MOVE_PHYSICS || m == AI_MOVE_MELLOW) && !wasPhys)
		physics_init(tc);
	tc->mode = m;
}

// TrafficAccelerationTable 0x802c4b88 / TrafficBrakingTable 0x802c4b98 (static init 0x8017d160: four
// entries each over 0 .. 24.5865 m/s), m/s^2 at full throttle / brake.
static const float k_accel[4] = {3.57622f, 2.68216f, 2.01162f, 1.34108f};
static const float k_brake[4] = {6.70541f, 13.4108f, 20.1162f, 26.8216f};

void traffic_move(TrafficCar* tc, float dt) {
	// TrafficMover::Move 0x8017cbcc.
	if (tc->mode != AI_MOVE_TRAFFIC || !(dt > 0.0f))
		return;
	CarSim* c = tc->sim;
	static AiTable accel, brake;
	static bool tables;
	if (!tables) {
		ai_table_init(&accel, k_accel, 4, 0.0f, MAX_SPEED);
		ai_table_init(&brake, k_brake, 4, 0.0f, MAX_SPEED);
		tables = true;
	}
	memcpy(c->prevVel, c->vel, sizeof c->prevVel);  // PORT: FinishMovement's acceleration
	// The wheelbase (CarPhysicsInfo +0x10 - +0xa0: the front-left and rear-left wheels' x).
	const float rearX = c->wheel[3].pos[0];
	const float wb = c->wheel[0].pos[0] - rearX;
	float d = tc->mvSpeed * dt;
	const float h = tc->mvHeading;
	const float fx = sinf(90.0f * 0.0174533f + h), fy = sinf(h);  // DAT_80284f78 x DAT_80284f7c
	const float lx = -fy, ly = fx;
	// Car::GetSteering: the driver's steering angle (pd_apply's steerU16), -pi .. pi.
	float steer = (float)c->steerU16 * 9.58738e-05f;  // DAT_80284f80
	if (3.14159f < steer)                             // DAT_80284f84
		steer -= 6.28318f;                            // DAT_80284f88
	const float lim = wb / 100.0f;                    // DAT_80284f8c
	if (lim <= steer || steer <= -lim) {
		// A circle about the point level with the rear axle, R to the left.
		const float R = wb / steer;
		const float ang = d / R;
		const float ax = tc->mvPos[0] + fx * rearX, ay = tc->mvPos[1] + fy * rearX;
		const float cx = ax + lx * R, cy = ay + ly * R;
		const float c2 = sinf(90.0f * 0.0174533f + ang), s2 = sinf(ang);
		const float rx = tc->mvPos[0] - cx, ry = tc->mvPos[1] - cy;
		tc->mvPos[0] = cx + (c2 * rx - s2 * ry);
		tc->mvPos[1] = cy + (s2 * rx + c2 * ry);
		tc->mvHeading = h + ang;
	} else {
		tc->mvPos[0] += fx * d;
		tc->mvPos[1] += fy * d;
	}
	// The pedals (CarDriver +0x1b8 throttle, +0x1c0 brake) through the tables at the old speed.
	const float v0 = tc->mvSpeed;
	float v = v0 + ((dt * tc->ai.pd.throttle) * ai_table_value(&accel, v0) -
	                (dt * tc->ai.pd.brake) * ai_table_value(&brake, v0));
	if (v < 0.0f)
		v = 0.0f;  // DAT_80284f90
	else if (MAX_SPEED < v)
		v = MAX_SPEED;
	tc->mvSpeed = v;

	// Into the Car: x, y (z kept), PutFlatOnTrack (at the old heading, as retail orders it).
	const float old[3] = {c->pos[0], c->pos[1], c->pos[2]};
	c->pos[0] = tc->mvPos[0];
	c->pos[1] = tc->mvPos[1];
	put_flat_on_track(c, tc->probe, tc->probeUser);
	float vel[3] = {c->pos[0] - old[0], c->pos[1] - old[1], c->pos[2] - old[2]};
	if (fabsf(v) <= 1e-5f)  // DAT_80284f98
		vel[0] = vel[1] = vel[2] = 0.0f;
	else
		ai_normalize3_len(vel, vel, v);
	memcpy(c->vel, vel, sizeof vel);                // Car +0x6c
	c->speed = sqrtf(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);  // +0x3d0
	c->fwd = v;                                     // +0x3cc
	// PORT: the rigid body's velocity and momentum follow the Car's (the collision code reads them).
	for (int k = 0; k < 3; k++) {
		c->v[k] = vel[k];
		c->P[k] = vel[k] * c->info.mass;
	}
	const int16_t oldH = (int16_t)c->heading;
	const int16_t newH = (int16_t)(int32_t)(tc->mvHeading * 10430.4f);  // DAT_80284fa8
	c->heading = (u16)newH;
	// The angular velocity (Car +0xcc): the heading's change about z.
	c->w[0] = c->w[1] = 0.0f;
	c->w[2] = (float)(int16_t)(newH - oldH) * 6.28319f * 1.52588e-05f / dt;  // DAT_80284fb8 / fbc
	// Each wheel rolls at v / radius, on the ground, on road (terrain 1); the slips are cleared.
	for (int i = 0; i < 4; i++) {
		CarSimWheel* wh = &c->wheel[i];
		wh->w = v / wh->radius;
		wh->angle += wh->w * dt;
		wh->onGround = true;
		wh->terrain = 1;
		wh->sliding = false;
	}
	c->wheelsDown = 4;
	// CarState::CalculateWheelMatrices / CalculateGeometryPosition, Car::ComputeFakeRPM: left out
	// (the renderer reads the sim's wheels; retail's EAXTrafficCar has no engine sound).
}

void traffic_finish(TrafficCar* tc, float dt) {
	if (tc->mode == AI_MOVE_TRAFFIC)  // the physics movers finish in their own step (ai_move_physics)
		carsim_finish_movement(tc->sim, dt);
}

int traffic_movement(const TrafficCar* tc) {
	switch (tc->mode) {
	case AI_MOVE_TRAFFIC:
		return TRAFFIC_MOVE_KINEMATIC;
	case AI_MOVE_PHYSICS:
	case AI_MOVE_MELLOW:
		return TRAFFIC_MOVE_PHYSICS;
	default:
		return TRAFFIC_MOVE_NONE;
	}
}

void traffic_to_physics(TrafficCar* tc) {
	// CarCollisionBody 0x80072414 -> Car::SetToPhysicsMode -> TrafficController::SetToPhysicsMode
	// 0x8018fba0: SetMovementMode(3), only for a TrafficMover car (the others are already there).
	if (tc->mode != AI_MOVE_TRAFFIC)
		return;
	ai_traffic_set_to_physics_mode(&tc->ai);
	sync_mode(tc);
}

void traffic_set_collisions(TrafficCar* tc, int count, float maxImpulseSum) {
	tc->ai.collCount = count;
	tc->ai.collMaxImpulse = maxImpulseSum;
}

bool traffic_take_teleported(TrafficCar* tc) {
	const bool r = tc->teleported;
	tc->teleported = false;
	return r;
}

// ---- the World / players reads -------------------------------------------------------------------

static bool race_racing(const TrafficWorld* t) {
	return t->race && t->race->stage == RACE_STAGE_RACING;  // pCurrentRace [0] == 4
}

// World::GetDATToClosestPlayer 0x8001ff40 over World +0x2c0 / +0x2c4 (World::DoTimestep fills them
// from the players' Car +0x7ec and the unused slots with 1e7, DAT_80269a5c).
static float dat_to_closest_player(const TrafficWorld* t, float d) {
	float pd[TRAFFIC_PLAYERS];
	for (int i = 0; i < TRAFFIC_PLAYERS; i++)
		pd[i] = i < t->numPlayers && t->player[i].coord ? t->player[i].coord->dist : 1e7f;
	const float a = fabsf(tp_compare_distances(pd[0], d)), b = fabsf(tp_compare_distances(pd[1], d));
	return a - b < 0.0f ? a : b;
}

// CheckIsVisibleOnRaceTrack(float) 0x801adaa8: racing and within 250 m (DAT_8028901c) of a player
// along the track (TrafficTeleporterChaseAICar, a debug tweak: off).
static bool visible_on_race_track(const TrafficWorld* t, float d) {
	return race_racing(t) && fabsf(dat_to_closest_player(t, d)) < 250.0f;
}

// CheckIsVisibleOnRaceTrack(Car*) 0x801ada2c.
static bool car_visible_on_race_track(const TrafficWorld* t, const TrafficCar* tc) {
	return race_racing(t) && visible_on_race_track(t, car_dist(tc));
}

// ClosestPlayerCar 0x801ae2b8: by |CompareDistances| (99999 to start, DAT_80289054).
static const TrafficPlayer* closest_player(const TrafficWorld* t, const TrafficCar* tc) {
	const TrafficPlayer* best = NULL;
	float bd = 99999.0f;
	for (int i = 0; i < t->numPlayers; i++) {
		const float d = tp_compare_distances(car_dist(tc), t->player[i].coord->dist);
		if (fabsf(d) < fabsf(bd)) {
			best = &t->player[i];
			bd = d;
		}
	}
	return best;
}

// RandomPlayerCar 0x801ae1a8.
static const TrafficPlayer* random_player(TrafficWorld* t) {
	return &t->player[rnd_i(t, t->numPlayers)];
}

// IsMovingAwayFromClosestPlayer 0x801abbf8: behind the player (or level) and not keeping up in its
// direction, or ahead of it in its direction and pulling away.
static bool moving_away_from_closest_player(const TrafficWorld* t, const TrafficCar* tc) {
	const TrafficPlayer* p = closest_player(t, tc);
	if (!p)
		return true;  // NFSUG-3DS: retail always has a player here
	const float cmp = tp_compare_distances(car_dist(tc), p->coord->dist);
	const float dv = tc->sim->speed - p->sim->speed;  // Car +0x3d0
	const int mine = tc->ai.trafficDir;               // TrafficController vtable +0x8c (+0x4c4)
	if (cmp <= 0.0f) {                                // DAT_80288ed8
		if (mine == p->direction && 0.0f <= dv)
			return false;
	} else {
		if (mine != p->direction)
			return false;
		if (dv <= 0.0f)
			return false;
	}
	return true;
}

// IsPrimaryTeleportationSpotAllowed 0x801abd0c: not when a player slower than 20 m/s (Car +0x3cc <
// DAT_80288edc) is within 50 m (DAT_80288ee0) of `d` along the track.
static bool is_primary_spot_allowed(const TrafficWorld* t, float d) {
	for (int i = 0; i < t->numPlayers; i++) {
		const TrafficPlayer* p = &t->player[i];
		if (p->sim->fwd < 20.0f && fabsf(tp_compare_distances(p->coord->dist, d)) < 50.0f)
			return false;
	}
	return true;
}

// CheckIsAmbientCarVisible 0x801ada6c: within 250 m (DAT_80289000) of a player along the track (the
// race stage is not checked, unlike CheckIsVisibleOnRaceTrack).
static bool ambient_car_visible(const TrafficWorld* t, const TrafficCar* tc) {
	return dat_to_closest_player(t, car_dist(tc)) < 250.0f;
}

// CanWeTeleportThisCar 0x801abb20. The goal's IsAmbientCar (vtable +0x24) picks the branch: an
// ambient (cross traffic) car goes once it has crossed its emitter's opposite primary spot (+0x4b8)
// where a primary spot is allowed, when it waits to be teleported, or when no player is near.
static bool can_we_teleport(const TrafficWorld* t, const TrafficCar* tc) {
	if (tc->ai.ambient) {
		if (tc->ai.crossed && is_primary_spot_allowed(t, car_dist(tc)))
			return true;
		if (tc->ai.teleportMe)
			return true;
		return !ambient_car_visible(t, tc);
	}
	const bool me = tc->ai.teleportMe;  // +0x4bc
	const bool away = moving_away_from_closest_player(t, tc);
	const bool visible = car_visible_on_race_track(t, tc);
	if (me)
		return true;
	if (!away)
		return false;
	return !visible;
}

// TooManyStalledCarsNearThisCar 0x801ae7a0: a traffic car under 1 m/s (DAT_80289068), not waiting to
// be teleported, within 250 m (DAT_8028906c) of the player along the track.
static bool too_many_stalled_cars_near(const TrafficWorld* t, const TrafficPlayer* p) {
	int n = 0;
	for (int i = 0; i < t->numCars; i++) {
		const TrafficCar* tc = t->car[i];
		if (!(tc->sim->speed < 1.0f))
			continue;
		if (!tc->ai.teleportMe && fabsf(tp_compare_distances(p->coord->dist, car_dist(tc))) < 250.0f && 0 < ++n)
			return true;
	}
	return false;
}

// GetMinDistanceBetweenCars 0x801ae20c: in a TRAFFIC_DENSITY zone (at the player's TrackPathCoordinate)
// a random distance between the zone's min and max for the density (GetMin/MaxDistanceFromTrackPathZone
// 0x801ae480 / 0x801ae4c0: ints at +0x7c + (density - 1) x 8, +4), else 99999 (DAT_80289050).
static float min_distance_between_cars(TrafficWorld* t, const TrafficPlayer* p) {
	float d = 99999.0f;
	const TrackPathZone* z = tp_find_zone_type(p->coord->pos, t->direction, TPZ_TRAFFIC_DENSITY, NULL);
	if (z && !too_many_stalled_cars_near(t, p) && 1 <= t->density && t->density <= 3) {
		const float mn = (float)z->data[(t->density - 1) * 2];
		const float mx = (float)z->data[(t->density - 1) * 2 + 1];
		d = rnd_f(t, mx - mn) + mn;
	}
	return d;
}

// PickSkillLevel 0x801ae438 (TheRaceParameters +0x124).
static int pick_skill_level(const TrafficWorld* t) {
	switch (t->aiSkill) {
	case 1:
		return 4;
	case 0:
		return 9;
	case 2:
		return 0;
	default:
		return -1;
	}
}

// ForwardsOrBackwards 0x801adbb4: the race direction, or against it when Random(1) >= +0x14; true =
// the routes forwards.
static bool forwards_or_backwards(TrafficWorld* t) {
	const float r = rnd_f(t, 1.0f);  // DAT_80289028
	int d = t->direction;
	if (t->withRaceDir <= r)
		d = t->direction == 0;
	return d == 0;
}

// FillInTotals 0x801adc1c (start route 0).
static void fill_in_totals(TrafficWorld* t, bool forwards) {
	t->total = 0;
	for (int i = 0; i < TRAFFIC_ROUTES; i++) {
		const TrackRoute* r = tr_get_route(i);
		if (r && tr_route_has_traffic_lane_data(r, forwards))
			t->total += (uint32_t)r->numPoints;
		t->totals[i] = t->total;
	}
}

// GenerateRandomPoint 0x801ae0cc: a random point by index over the routes with traffic lanes in that
// direction. The index taken is cum - r (1 .. numPoints: the last can be past the end, which IsValid
// rejects); nothing is written when the walk runs out.
static void generate_random_point(TrafficWorld* t, TrackRoute** route, TrackRoutePoint** pt, bool forwards) {
	const int r = rnd_i(t, (int)t->total);
	int cum = 0;
	for (int i = 0; i < TRAFFIC_ROUTES; i++) {
		TrackRoute* q = tr_get_route(i);
		if (q && tr_route_has_traffic_lane_data(q, forwards) && r < (cum += q->numPoints)) {
			*route = q;
			// NFSUG-3DS: the pointer as retail computes it, kept within the route's buffer for C.
			const int idx = cum - r;
			*pt = idx < q->numPoints ? &q->points[idx] : &q->points[q->numPoints - 1] + 1;
			return;
		}
	}
}

// ChooseRandomValidTrafficLaneInSingleDirection 0x801ac768: lanes 11..16 (forwards) or 17..22. In a
// drag race, half the time (Random(1) < 0.5, DAT_80288f40 / f44) a random player's lane (its
// controller's driving line, as the same lane number that way) when the route has it. Else ten
// random tries (Random(600000) / 100000), then the first present; -1 none.
static int choose_lane_single(TrafficWorld* t, const TrackRoutePoint* pt, bool forwards) {
	const TrackRoute* r = tr_point_route(pt);
	if (!r)
		return -1;
	const int base = forwards ? TR_LINE_TRAFFIC_FWD : TR_LINE_TRAFFIC_BWD;
	if (t->drag && t->numPlayers > 0 && rnd_f(t, 1.0f) < 0.5f) {
		const int k = (int)((unsigned)rnd_i(t, t->numPlayers * 100000) / 100000u);
		const int line = t->player[k < t->numPlayers ? k : 0].line;
		if (line >= 0 && tr_is_traffic_lane(line)) {
			const int n = line - (tr_is_forwards_traffic_lane(line) ? TR_LINE_TRAFFIC_FWD : TR_LINE_TRAFFIC_BWD);
			if (r->hasLine[base + n])
				return base + n;
		}
	}
	for (int i = 0; i < 10; i++) {
		const int lane = (int)((unsigned)rnd_i(t, 600000) / 100000u) + base;
		if (r->hasLine[lane])
			return lane;
	}
	for (int i = 0; i < 6; i++)
		if (r->hasLine[base + i])
			return base + i;
	return -1;
}

// ChooseRandomValidTrafficLane 0x801ac71c: that direction, else the other.
static int choose_lane(TrafficWorld* t, const TrackRoutePoint* pt, bool forwards) {
	const int l = choose_lane_single(t, pt, forwards);
	return l != -1 ? l : choose_lane_single(t, pt, !forwards);
}

// TooCloseToAnotherCar(float, float, Car*, bool) 0x801adfc4 over the World's cars (players, racers,
// traffic): a traffic car within minDist either way along the track; another car with the spot
// ahead of it by less than minDist (0 < CompareDistances < minDist). A poofed car (IsPoofed,
// 0x801ae024) is passed over.
static bool too_close_to_another_car(const TrafficWorld* t, float d, float minDist, const TrafficCar* except,
	bool includeInactive) {
	for (int i = 0; i < t->numPlayers; i++) {
		const float c = tp_compare_distances(d, t->player[i].coord->dist);
		if (c < minDist && 0.0f < c)  // DAT_8028904c
			return true;
	}
	for (int i = 0; i < t->numOthers; i++) {
		if (!t->other[i].dist || (t->other[i].poofed && *t->other[i].poofed) ||
			!(includeInactive || t->other[i].active))
			continue;
		const float c = tp_compare_distances(d, *t->other[i].dist);
		if (c < minDist && 0.0f < c)
			return true;
	}
	for (int i = 0; i < t->numCars; i++) {
		const TrafficCar* tc = t->car[i];
		if (tc == except || !tc->placed || !(includeInactive || tc->ai.active))  // placed: PORT
			continue;
		if (fabsf(tp_compare_distances(d, car_dist(tc))) < minDist)
			return true;
	}
	return false;
}

// CanPlaceCarHere 0x801ad858: not near the start line before the GO (TrackInfo +0xc8[dir] == 0:
// within +0xcc[dir] m of the start boundary), not visible, and not too close to another car.
static bool can_place_car_here(const TrafficWorld* t, float minDist, const TrackRoutePoint* pt,
	const TrafficCar* except, bool includeInactive) {
	bool near = false, visible = false, tooClose = false;
	if (ti_byte(t, 0xc8 + t->direction) == 0) {
		bool check = true;
		if (t->race) {
			const Race* r = t->race;
			const bool set = r->goTime != 0 && r->goTime != RACE_TIMER_UNSET;
			float secs = -1.0f;  // DAT_80288ff4
			if (set && r->clock)
				secs = (float)(r->clock->timer - r->goTime) * 0.00025f;  // DAT_80288ff0
			if (0.0f <= secs)
				check = false;
		}
		if (check && t->race) {  // NFSUG-3DS: no race, no start line
			const float excl = ti_float(t, 0xcc + t->direction * 4);
			const int sb = t->race->startBoundary;
			const float start = sb >= 0 && sb < RACE_MAX_BOUNDARIES ? t->race->boundary[sb] : 0.0f;
			const float c = tp_compare_distances(tr_point_get_distance_around_track(pt),
				tp_manager()->length * (start / 100.0f));  // DAT_80288ffc
			if (fabsf(c) < excl)
				near = true;
		}
	}
	if (!near) {
		visible = visible_on_race_track(t, tr_point_get_distance_around_track(pt));
		if (!visible)
			tooClose = too_close_to_another_car(t, tr_point_get_distance_around_track(pt), minDist, except,
				includeInactive);
	}
	return !visible && !tooClose && !near;
}

static float dist_2d(const float a[2], float x, float y) {
	const float dx = x - a[0], dy = y - a[1];
	const float d2 = dx * dx + dy * dy;
	return 5e-11f < d2 ? sqrtf(d2) : 0.0f;  // DAT_8028903c / DAT_80289048
}

// TooCloseToAnotherCar(bVector2*, float, Car*, bool) 0x801adea0: any of the World's cars (players,
// racers, traffic) within minDist of `pos` in x, y, passing over a poofed one (IsPoofed).
static bool too_close_to_position(const TrafficWorld* t, const float pos[2], float minDist,
	const TrafficCar* except, bool includeInactive) {
	for (int i = 0; i < t->numPlayers; i++)
		if (dist_2d(pos, t->player[i].sim->pos[0], t->player[i].sim->pos[1]) < minDist)
			return true;
	for (int i = 0; i < t->numOthers; i++) {
		const TrafficOther* o = &t->other[i];
		if (!o->pos || (o->poofed && *o->poofed) || !(includeInactive || o->active))
			continue;
		if (dist_2d(pos, o->pos[0], o->pos[1]) < minDist)
			return true;
	}
	for (int i = 0; i < t->numCars; i++) {
		const TrafficCar* tc = t->car[i];
		if (tc == except || !tc->placed || !(includeInactive || tc->ai.active))  // placed: PORT
			continue;
		if (dist_2d(pos, tc->sim->pos[0], tc->sim->pos[1]) < minDist)
			return true;
	}
	return false;
}

// TooCloseToAnotherCar(TrackRoutePoint*, int, float, float, Car*, bool) 0x801adcc8: a traffic car on
// the point's route (its DrivingLocation's) driving the lane's way (the controller's direction ==
// the lane is not forwards) within `radius` m in x, y of the lane's spot `along` m on.
static bool too_close_on_route(const TrafficWorld* t, const TrackRoutePoint* pt, int lane, float along,
	float radius, const TrafficCar* except, bool includeInactive) {
	const bool fwd = tr_driving_line_number_is_forwards(lane);
	const TrackRoute* r = tr_point_route(pt);
	const int number = r ? r->number : -1;
	float p[2];
	tr_point_get_forward_position2(pt, p, along, tr_point_get_forwards_driving_line_offset(pt, lane));
	for (int i = 0; i < t->numCars; i++) {
		const TrafficCar* tc = t->car[i];
		if (tc == except || !tc->placed || !(includeInactive || tc->ai.active))  // placed: PORT
			continue;
		const int on = loc_is_clear(&tc->ai.loc) ? 0xffff : (uint16_t)tc->ai.loc.route->number;
		if (on != number || tc->ai.trafficDir != (int)!fwd)
			continue;
		if (dist_2d(p, tc->sim->pos[0], tc->sim->pos[1]) < radius)
			return true;
	}
	return false;
}

// ---- the CrossTrafficEmitters (CrossTrafficEmitter.cpp 0x801c4614..0x801c4a34) -------------------

static int num_emitters(void) {
	const TrackRouteManager* m = tr_manager();
	return m->emitters ? m->numEmitters : 0;  // NumCrossTrafficEmitters (r13 - 0x79f4)
}

// PORT: TheRaceParameters +0x10 as the tables' index (retail trusts it to be 0..3).
static int emitter_density(const TrafficWorld* t) {
	return t->density < 0 ? 0 : t->density > 3 ? 3 : t->density;
}

// ChooseNewPrimarySpotMaxTimeAhead 0x801c4778: each density and track direction's primary spot,
// the mean +- its variance (Random(v + v) - v).
static void choose_new_primary_spot(AiWorld* w, CrossTrafficEmitter* e) {
	for (int d = 0; d < 4; d++)
		for (int k = 0; k < 2; k++) {
			const float v = e->primaryVar[d][k];
			e->primarySpot[d][k] = e->primaryTime[d][k] + (b_random_float_seeded(v + v, &w->seed) - v);
		}
}

// GetDAT 0x801c47f8: the distance around the track of the cross route's middle point (0 with no
// route, DAT_8028b540).
static float emitter_dat(const CrossTrafficEmitter* e) {
	const TrackRoute* r = tr_get_route(e->route);
	if (!r || r->numPoints <= 0)
		return 0.0f;
	return tr_point_get_distance_around_track(&r->points[r->numPoints / 2]);
}

static bool emitter_enabled(const CrossTrafficEmitter* e, int cross, int density, int dir) {
	return e->primary[cross] != -1 && e->enabled[density][cross][dir] != 0;
}

// GetRoutePoint 0x801c492c: NULL unless that direction has a primary spot and is enabled; the
// primary spot, else the cross route's first point (driving it forwards) or last.
static TrackRoutePoint* emitter_route_point(const CrossTrafficEmitter* e, int cross, bool primary, int density,
	int dir) {
	if (!emitter_enabled(e, cross, density, dir))
		return NULL;
	TrackRoute* r = tr_get_route(e->route);
	if (!r || r->numPoints <= 0)
		return NULL;  // PORT: retail offsets a NULL route
	if (primary)
		return e->primary[cross] < r->numPoints ? &r->points[e->primary[cross]] : NULL;  // PORT: bound
	return cross == 0 ? &r->points[0] : &r->points[r->numPoints - 1];
}

// ChooseRandomAmbientTeleportationSpot 0x801ad01c(lo, hi, unused, timeScale, cross, primary, dir):
// a random emitter (Random(count)) among those with under 6 cars (+0x100) enabled for the density,
// `cross` and `dir`, whose middle lies ahead of `lo` (behind it when `dir` is not the race's) by
// less than the window's width: (hi - lo) + b - a, where with a primary spot a = timeScale x
// minTimeAhead (at least 20 m, DAT_80288fa0) and b = timeScale x the primary spot (at least 120 m,
// DAT_80288fa4), else both 0 (DAT_80288f9c). The distance is measured from `lo` itself.
static CrossTrafficEmitter* choose_random_ambient_spot(TrafficWorld* t, float lo, float hi, float timeScale,
	int cross, bool primary, int dir) {
	CrossTrafficEmitter* cand[20];  // the stack's 20 entries
	int n = 0;
	const int den = emitter_density(t);
	const int ne = num_emitters();
	for (int i = 0; i < ne; i++) {
		CrossTrafficEmitter* e = &tr_manager()->emitters[i];
		if (6 <= e->numCars || !emitter_enabled(e, cross, den, dir))
			continue;
		float a = 0.0f, b = 0.0f;
		if (primary) {
			a = timeScale * e->minTimeAhead[den][dir];
			b = timeScale * e->primarySpot[den][dir];
			if (a - 20.0f < 0.0f)
				a = 20.0f;
			if (b - 120.0f < 0.0f)
				b = 120.0f;
		}
		float c = tp_compare_distances(emitter_dat(e), lo);
		float l, h;
		if (dir == t->direction) {  // TheRaceParameters +0xc
			l = lo + a;
			h = hi + b;
		} else {
			l = lo - b;
			h = hi - a;
			c = -c;
		}
		if (0.0f < c && c < h - l && n < 20)  // n < 20: PORT (retail overruns its array)
			cand[n++] = e;
	}
	return n > 0 ? cand[rnd_i(t, n)] : NULL;
}

// ChooseRandomPointFromStartingRoute 0x801ac0a8: a random point between `pt` and its route's
// middle ((numPoints - 1) / 2), at least one draw wide.
static TrackRoutePoint* choose_random_point_from_starting_route(TrafficWorld* t, TrackRoutePoint* pt) {
	TrackRoute* r = tr_point_route(pt);
	int lo = tr_point_index(r, pt), hi = (r->numPoints - 1) / 2;
	if (hi < lo) {
		const int k = lo;
		lo = hi;
		hi = k;
	}
	const int range = 1 < hi - lo ? hi - lo : 1;
	return &r->points[rnd_i(t, range) + lo];
}

// ---- GuessTargetDestinations 0x800590e8 (AI/AIUtil: the route points `d` metres on) ----------------

typedef struct {
	TrackRoute* route;
	TrackRoutePoint* point;
	float remaining;
} GtdEntry;

// GuessTargetDestinations(NearestRoutePointInfo*, n, route, point, d, forwards, racers): walks the
// routes from `pt` `d` metres in the routes' `forwards` direction, taking each must-take signpost
// (traffic: posted for traffic and +0xc == 2; racers: posted for racers and type 2), ignoring the
// ones flagged so (+0xc / type 7), and queueing both ways at the others (a type-0 branch in front of
// the straight-on, any other behind it, in a 20-entry ring) to find up to `n` points; returns how many
// (0 when the walk gives up: over 100 queued branches taken or 0x19000 points).
static int guess_target_destinations(float d, TrackRoute** outR, TrackRoutePoint** outP, int n, TrackRoute* route,
	TrackRoutePoint* pt, bool forwards, bool racers) {
	if (!route || !pt)
		return 0;
	GtdEntry ring[20];
	unsigned head = 0, tail = 0;
	bool full = false;
	int pops = 0, count = 0, steps = 1;
	const bool bwd = !forwards;
	if (bwd)
		d += pt->lenFwd;
	TrackRoute* curR = route;
	TrackRoutePoint* cur = pt;
	TrackRoutePoint* found = pt;
	float remaining = d - pt->lenFwd;
	int state;  // 0 found, 1 walk, 2 check
	if (0.0f <= remaining) {  // DAT_8026dde8
		state = 1;
	} else {
		count = 1;
		state = 0;
	}
	for (;;) {
		if (state == 0) {
			outR[count - 1] = curR;
			outP[count - 1] = found;
			if (count == n)
				return count;
			cur = NULL;
			state = 2;
		}
		if (state == 1) {
			bool advance = true, queued = false;
			const int ns = tr_point_get_num_signposts(cur);
			for (int i = 0; i < ns; i++) {
				const Signpost* sp = tr_point_get_signpost(cur, i);
				if (!sp)
					continue;
				const bool match = bwd ? sp->backwards == 1 : sp->backwards != 1;
				if (!match)
					continue;
				advance = false;
				if (sp->type == 3) {
					remaining = -1.0f;  // DAT_8026ddec
					break;
				}
				bool ignore = false, take = false;
				const bool pr = tr_point_get_posted_for_racers_forward(cur);
				const bool ptf = tr_point_get_posted_for_traffic_forward(cur);
				if (!racers) {
					if (ptf && sp->unkc == 7)
						ignore = true;
					else if (ptf)
						take = sp->unkc == 2;
				} else if (pr) {
					if (sp->type == 7)
						ignore = true;
					else
						take = sp->type == 2;
				}
				if (ignore) {
					advance = true;
					continue;
				}
				TrackRoutePoint* np = tr_signpost_get_new_route_point(sp);
				TrackRoute* nr = tr_signpost_get_new_route(sp);
				if (!np)
					continue;  // NFSUG-3DS: a bad signpost
				const float rem2 = (remaining + cur->lenFwd) -
				                   ((np->pos[0] - cur->pos[0]) * cur->fwd[0] + (np->pos[1] - cur->pos[1]) * cur->fwd[1]);
				if (take) {
					remaining = rem2;
					curR = nr;
					cur = np;
					break;
				}
				TrackRoutePoint* straight = relative_point(curR, cur, forwards);
				if (straight && !full) {
					head = head == 0 ? 19 : head - 1;
					full = tail == head;
					ring[head] = (GtdEntry){curR, straight, remaining};
				}
				if (sp->type == 0) {
					if (!full) {
						head = head == 0 ? 19 : head - 1;
						full = tail == head;
						ring[head] = (GtdEntry){nr, np, rem2};
					}
				} else if (!full) {
					ring[tail] = (GtdEntry){nr, np, rem2};
					tail = tail + 1 == 20 ? 0 : tail + 1;
					full = tail == head;
				}
				queued = true;
			}
			if (queued)
				cur = NULL;
			if (advance)
				cur = relative_point(curR, cur, forwards);
			state = 2;
		}
		// The check (0x8005954c): an unposted point drops out; an empty spot takes the ring's front.
		if (cur && !(bwd ? tr_point_is_posted_at_all_backwards(cur) : tr_point_is_posted_at_all(cur)))
			cur = NULL;
		if (!cur) {
			if (!full && tail == head)
				return count;
			remaining = ring[head].remaining;
			cur = ring[head].point;
			curR = ring[head].route;
			head = head + 1 == 20 ? 0 : head + 1;
			full = false;
			if (100 < ++pops)
				return 0;
		}
		if (0x19000 < ++steps)
			return 0;
		remaining -= cur->lenFwd;  // +0x1c in either direction
		if (0.0f <= remaining) {
			state = 1;
		} else {
			count++;
			found = cur;
			state = 0;
		}
	}
}

// ---- placing and teleporting --------------------------------------------------------------------

static void log_car(const TrafficWorld* t, const char* what, const TrafficCar* tc, const TrackRoutePoint* pt,
	int lane, float speed) {
	const TrackRoute* r = tr_point_route(pt);
	const float pd = t->numPlayers > 0 ? tp_compare_distances(tr_point_get_distance_around_track(pt),
	                                                          t->player[0].coord->dist)
	                                   : 0.0f;
	tlog(t, "traffic: %s car %d on route %d point %d lane %d at %.0f m (%+.0f m from player) %.1f m/s", what,
	     tc->index, r ? r->number : -1, r ? tr_point_index(r, pt) : -1, lane,
	     (double)tr_point_get_distance_around_track(pt), (double)pd, (double)speed);
}

// CreateNewCar 0x801ac480 on the port's existing Car: at `pt` on `lane` (17..22 backwards), facing
// the lane's way, moving at `speed`; its CrossTrafficEmitter `e` (NULL: a race-track car) and goal;
// collisions on but Car +0x4b0 cleared; the TrafficMover. The car's skin (PickRandomSkin's Random
// draw among them): left out -- CarRenderInfo drops the skin's GetSkinInfo on the PC too.
static void create_new_car(TrafficWorld* t, TrafficCar* tc, float speed, TrackRoutePoint* pt, int lane,
	CrossTrafficEmitter* e) {
	AiCar* a = &tc->ai;
	CarSim* c = tc->sim;
	const int origLane = lane;
	const bool backwards = !tr_is_forwards_traffic_lane(lane);
	TrackRoute* route = tr_point_route(pt);
	const float offset = tr_point_get_forwards_driving_line_offset(pt, lane);
	if (backwards)
		lane -= 6;
	const int skill = pick_skill_level(t);
	const u16 heading = backwards ? ai_batan(pt->bwd[0], pt->bwd[1]) : ai_batan(pt->fwd[0], pt->fwd[1]);
	float pos[3];
	tr_point_get_forward_position3(pt, pos, 0.0f, offset);  // DAT_80288f2c
	// Car::Car(DriverInfo*, bVector3*, heading, dist): CarState::ResetCar, PutFlatOnTrack, its
	// TrackPathCoordinate at the point's distance.
	carsim_place(c, pos, heading);
	put_flat_on_track(c, tc->probe, tc->probeUser);
	tp_coord_reset_near(&a->coord, pos, tr_point_get_distance_around_track(pt));
	// SetMovementMode(0), SetControlMode(4): the TrafficController (traffic_add_car made it).
	// NFSUG-3DS: SetDirection first, as ai_traffic_set_direction clears the DrivingLocation it rebuilds.
	ai_traffic_set_direction(a, backwards);
	ai_traffic_set_current_route(a, route, pt, lane);
	a->skill = skill;          // +0x4c8
	ai_traffic_set_cross_traffic_emitter(a, e);
	a->ambient = e != NULL;    // SetCurrentGoal(5): BeAmbientTrafficCar, else (4) BeTrafficCar
	a->haveGoal = true;
	// The velocity: the car's forward row x speed (0 at or below 1e-5, DAT_80288f30).
	float v[3] = {0.0f, 0.0f, 0.0f};
	if (1e-5f < speed)
		ai_normalize3_len(v, c->R[0], speed);
	memcpy(c->vel, v, sizeof v);
	memcpy(c->prevVel, v, sizeof v);
	for (int k = 0; k < 3; k++) {
		c->v[k] = v[k];
		c->P[k] = v[k] * c->info.mass;
	}
	c->speed = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);  // +0x3d0
	c->fwd = speed;
	for (int i = 0; i < 4; i++)
		c->wheel[i].w = speed / c->wheel[i].radius;
	a->active = false;  // Car +0x4b0 = 0
	a->collOff = false;
	a->teleportMe = false;
	a->movement = AI_MOVE_TRAFFIC;  // SetMovementMode(2)
	tc->mode = -1;
	sync_mode(tc);
	tc->placed = true;
	tc->teleported = true;
	log_car(t, e ? "placed ambient" : "placed", tc, pt, origLane, speed);
}

// PlaceNewCarOntoRaceTrack 0x801ac164: up to 100 random points (posted for traffic both ways, not
// the route's last point, CanPlaceCarHere at TrackInfo +0xd4[dir] m with the inactive cars counted,
// a lane there), CreateNewCar at the lane's speed.
static bool place_new_car_onto_race_track(TrafficWorld* t, TrafficCar* tc) {
	if (t->total == 0)
		return false;
	for (int i = 0; i < 100; i++) {
		TrackRoute* route = NULL;
		TrackRoutePoint* pt = NULL;
		const bool fwd = forwards_or_backwards(t);
		generate_random_point(t, &route, &pt, fwd);
		if (!info_valid(route, pt))
			continue;
		if (!tr_point_get_posted_for_traffic_forward(pt) || !tr_point_get_posted_for_traffic_backward(pt))
			continue;
		if (tr_point_index(route, pt) > route->numPoints - 2)
			continue;
		if (!can_place_car_here(t, ti_float(t, 0xd4 + t->direction * 4), pt, NULL, true))
			continue;
		const int lane = choose_lane(t, pt, fwd);
		if (lane == -1)
			continue;
		create_new_car(t, tc, (float)pt->lineSpeed[lane], pt, lane, NULL);  // the byte as m/s (x 2^16 x 2^-16)
		return true;
	}
	return false;
}

// IsEnoughRoomLeftOnRoute 0x801acd4c: over 9 points in from the route's start (backwards), or more
// than 10 before its end (forwards).
static bool enough_room_left_on_route(const TrackRoutePoint* pt, const TrackRoute* r, bool forwards) {
	const int i = tr_point_index(r, pt);
	return forwards ? i < r->numPoints - 10 : 9 < i;
}

// GetClosestPointToThisPosition 0x801acbf0: over routes 0..98 with traffic lanes that way, each one's
// point ahead of `dist` at least `minAhead` on (FindClosestPointAheadAtLeastThisFarAway; `pos` may
// be NULL), posted for traffic that way and with room left on the route; the one least ahead of
// `dist` (0 < CompareDistances < 999999, DAT_80288f74 / f70). NULL none.
static TrackRoutePoint* closest_point_to_this_position(float dist, float minAhead, const float* pos, bool fwd) {
	TrackRoutePoint* best = NULL;
	float bestCmp = 999999.0f;
	for (int i = 0; i < 99; i++) {
		TrackRoute* r = tr_get_route(i);
		if (!r || !tr_route_has_traffic_lane_data(r, fwd))
			continue;
		TrackRoutePoint* pt = tr_route_find_closest_point_ahead(r, pos, dist, minAhead, 0, false);
		if (!pt)
			continue;
		const bool posted = fwd ? tr_point_get_posted_for_traffic_forward(pt) : tr_point_get_posted_for_traffic_backward(pt);
		if (!posted || !enough_room_left_on_route(pt, r, fwd))
			continue;
		const float c = tp_compare_distances(tr_point_get_distance_around_track(pt), dist);
		if (0.0f < c && c < bestCmp) {
			best = pt;
			bestCmp = c;
		}
	}
	return best;
}

// PlaceNewCarOntoDragTrack 0x801ac2f0: up to 100 tries i, the point at least (DriverInfo +1, the
// car's number (50 + n) + i - 50) x TrackInfo +0xd4[dir] m past the track's start (distance 0,
// DAT_80288f20; no position), a lane there (ForwardsOrBackwards' way), CanPlaceCarHere at that
// spacing with the inactive cars counted; CreateNewCar at the lane's speed (x 2^16 x 2^-16).
static bool place_new_car_onto_drag_track(TrafficWorld* t, TrafficCar* tc) {
	const float spacing = ti_float(t, 0xd4 + t->direction * 4);
	for (int i = 0; i < 100; i++) {
		const bool fwd = forwards_or_backwards(t);
		TrackRoutePoint* pt = closest_point_to_this_position(0.0f, (float)(tc->number + i - 50) * spacing, NULL, fwd);
		if (!pt)
			continue;
		const int lane = choose_lane(t, pt, fwd);
		if (lane == -1 || !can_place_car_here(t, spacing, pt, NULL, true))
			continue;
		create_new_car(t, tc, (float)pt->lineSpeed[lane], pt, lane, NULL);
		return true;
	}
	return false;
}

static void teleport_car(TrafficWorld* t, TrafficCar* tc, float along, float maxSpeed, float speed,
	TrackRoutePoint* pt, int lane, CrossTrafficEmitter* e);

// TryToTeleportCarOntoDragTrack 0x801aca7c: the point at least 250 m (DAT_80288f58) ahead of the
// player (its distance and position), a lane there, CanPlaceCarHere at minDist (the active cars
// only); TeleportCar 0 m on (f54) at the lane's speed, top speed 24.5865 m/s (f6c).
static bool try_onto_drag_track(TrafficWorld* t, float minDist, TrafficCar* tc, const TrafficPlayer* p) {
	const bool fwd = forwards_or_backwards(t);
	const float pos[2] = { p->sim->pos[0], p->sim->pos[1] };
	TrackRoutePoint* pt = closest_point_to_this_position(p->coord->dist, 250.0f, pos, fwd);
	if (!pt)
		return false;
	const int lane = choose_lane(t, pt, fwd);
	if (lane == -1 || !can_place_car_here(t, minDist, pt, tc, false))
		return false;
	teleport_car(t, tc, 0.0f, MAX_SPEED, (float)pt->lineSpeed[lane], pt, lane, NULL);
	return true;
}

// TeleportCar 0x801ad5a4: onto `pt` / `lane` at `along` m, the lane's direction, its
// CrossTrafficEmitter `e` (NULL: the race track) and goal, then Car::ResetToRoutePoint 0x800266f8 at
// `speed` and the TrafficMover.
static void teleport_car(TrafficWorld* t, TrafficCar* tc, float along, float maxSpeed, float speed,
	TrackRoutePoint* pt, int lane, CrossTrafficEmitter* e) {
	AiCar* a = &tc->ai;
	CarSim* c = tc->sim;
	const int origLane = lane;
	const bool backwards = !tr_is_forwards_traffic_lane(lane);
	TrackRoute* route = tr_point_route(pt);
	const int skill = pick_skill_level(t);
	const float offset = tr_point_get_forwards_driving_line_offset(pt, lane);
	const float sign = backwards ? -1.0f : 1.0f;  // DAT_80288fd0 / DAT_80288fcc
	if (backwards)
		lane -= 6;
	// NFSUG-3DS: SetDirection before the DrivingLocation (ai_traffic_set_direction clears it).
	ai_traffic_set_direction(a, backwards);
	a->choice.type = 1;  // DrivingChoice::SetChoice(1, NULL, false, 0)
	a->choice.av = NULL;
	a->choice.wide = false;
	a->choice.offset = 0.0f;
	a->loc.route = route;  // DrivingLocation::SetRoute
	a->loc.point = pt;
	a->loc.line = lane;
	a->skill = skill;
	a->maxSpeed = maxSpeed;  // +0x4cc
	ai_traffic_set_cross_traffic_emitter(a, e);
	ai_traffic_mark_last_teleportation_time(a);
	a->ambient = e != NULL;  // SetCurrentGoal(5): BeAmbientTrafficCar, else (4) BeTrafficCar
	a->haveGoal = true;
	// ResetToRoutePoint(route, pt, speed, sign, along, offset, no blink, 0).
	float pos[3];
	tr_point_get_forward_position3(pt, pos, along, offset);
	pos[2] = pt->pos[2];
	tp_coord_reset_near(&a->coord, pt->pos, tr_point_get_distance_around_track(pt));
	const u16 heading = ai_batan(pt->fwd[0] * sign, pt->fwd[1] * sign);
	// ResetCore 0x80026330: through SetMovementMode(0) and back, CarState::ResetCar, PutFlatOnTrack,
	// forward at speed + 0.1 (carsim_reset).
	carsim_reset(c, pos, heading, speed, tc->probe, tc->probeUser);
	tc->mode = -1;
	tp_coord_update(&a->coord, c->pos);
	ai_traffic_set_current_route(a, route, pt, -1);  // the controller's vtable +0x2c
	ai_traffic_just_reset(a);                        // vtable +0x6c
	carsim_set_blinking(c, false);                   // StopBlinking
	// SetArtificialColour(NULL): the renderer's. SwitchSkin 0x801ae3e8: left out (no skin shows).
	a->movement = AI_MOVE_TRAFFIC;  // SetMovementMode(2)
	sync_mode(tc);
	tc->placed = true;
	tc->teleported = true;
	tc->teleports++;
	t->teleports++;
	log_car(t, e ? "teleport ambient" : "teleport", tc, pt, origLane, speed);
}

// TryToTeleportCarOntoRaceTrack 0x801ad230: from the player's route point, 250 m (DAT_80288fb8) on in
// the race direction (or behind: the other way when a fast player drives the wrong way, or half the
// time when it is slower than 24.5865 m/s), then on in growing steps up to 500 m (DAT_80288fbc) ahead
// of the player, the first point posted for traffic in the chosen direction with a lane and room
// (CanPlaceCarHere at minDist). A car that is not waiting to be teleported is not moved closer to the
// player than it is.
static bool try_onto_race_track(TrafficWorld* t, float minDist, TrafficCar* tc, const TrafficPlayer* p) {
	const bool fwd = forwards_or_backwards(t);
	const float cmp0 = tp_compare_distances(car_dist(tc), p->coord->dist);
	TrackRoute* route = p->route;
	TrackRoutePoint* pt = p->point;
	if (!info_valid(route, pt))
		return false;
	bool search = t->direction == 0;
	bool flip;
	if (MAX_SPEED <= p->sim->speed)
		flip = p->wrongWay;
	else
		flip = rnd_f(t, 1.0f) < 0.5f;  // DAT_80288fb0 / DAT_80288fac
	if (flip)
		search = !search;
	TrackRoute* prevR = NULL;
	TrackRoutePoint* prevP = NULL;
	int found = guess_target_destinations(250.0f, &route, &pt, 1, route, pt, search, false);
	if (found != 1 || prevP == pt)
		return false;
	for (;;) {
		const float cmp = tp_compare_distances(tr_point_get_distance_around_track(pt), p->coord->dist);
		if (500.0f < cmp)
			break;
		const int lane = choose_lane(t, pt, fwd);
		if (lane != -1) {
			const bool posted = fwd ? tr_point_get_posted_for_traffic_forward(pt)
			                        : tr_point_get_posted_for_traffic_backward(pt);
			if (posted && can_place_car_here(t, minDist, pt, tc, false)) {
				if (!tc->ai.teleportMe) {
					if (!search) {
						if (cmp0 < 0.0f && cmp < cmp0)
							return false;
					} else if (0.0f < cmp0 && cmp0 < cmp) {
						return false;
					}
				}
				teleport_car(t, tc, 0.0f, MAX_SPEED, (float)pt->lineSpeed[lane], pt, lane, NULL);
				return true;
			}
		}
		// On: at least minDist, at least to the next point, doubling until the walk moves.
		TrackRoutePoint* at = pt;
		float step = minDist;
		if (step - pt->lenFwd < 0.0f)
			step = pt->lenFwd;
		while ((at == pt || found == 0) && prevP != pt) {
			prevR = route;
			prevP = pt;
			found = guess_target_destinations(step, &route, &pt, 1, route, pt, search, false);
			step = step + step;
		}
		(void)prevR;
		if (found != 1 || prevP == pt)
			return false;
	}
	return false;
}

// PlaceNewAmbientCar 0x801abe80: with emitters, up to 100 tries of a random cross direction
// (Random(1) < 0.5, DAT_80288eec), an emitter anywhere on the track (lo -L, hi L: the window is
// the whole lap) with its primary spot for the race direction, a lane there driving that way, a
// random point between the primary spot and the cross route's middle, and no car within TrackInfo
// +0xd4[dir] m of the lane there (the inactive cars counted); CreateNewCar at the lane's speed,
// capped by the emitter's (mph x 0.4470273, DAT_80288ef4). Retail also passes the start line's
// distance (L x boundary / 100, DAT_80288ee4), which ChooseRandomAmbientTeleportationSpot ignores.
static bool place_new_ambient_car(TrafficWorld* t, TrafficCar* tc) {
	if (num_emitters() == 0)
		return false;
	const float len = tp_manager()->length;  // TheTrackPathManager +0
	const int den = emitter_density(t), dir = t->direction;
	for (int i = 0; i < 100; i++) {
		const int cross = rnd_f(t, 1.0f) < 0.5f;  // DAT_80288ee8 / DAT_80288eec
		CrossTrafficEmitter* e = choose_random_ambient_spot(t, -len, len, 0.0f, cross, true, dir);  // 0: DAT_80288ef0
		if (!e)
			continue;
		TrackRoutePoint* pt = emitter_route_point(e, cross, true, den, dir);
		if (!pt)
			continue;  // PORT: retail's emitter always has the point
		const int lane = choose_lane_single(t, pt, !cross);
		if (lane == -1)
			continue;
		TrackRoutePoint* at = choose_random_point_from_starting_route(t, pt);
		const float minDist = ti_float(t, 0xd4 + dir * 4);
		float pos[2];
		tr_point_get_forward_position2(at, pos, 0.0f, tr_point_get_forwards_driving_line_offset(at, lane));
		if (too_close_to_position(t, pos, minDist, NULL, true))
			continue;
		const float maxV = e->speedMph[den][dir] * 0.4470273f;  // mph to m/s
		float speed = (float)at->lineSpeed[lane];
		if (maxV - speed < 0.0f)
			speed = maxV;
		create_new_car(t, tc, speed, at, lane, e);
		t->ambientPlaced++;
		return true;
	}
	return false;
}

// TryToTeleportAmbientCar 0x801acd94: with emitters, the car leaves its emitter (put back on
// failure); a random cross direction (Random(1) < 0.5, DAT_80288f7c); around the player's distance
// `d` -- exactly, where a primary spot is allowed, else +-60 m (DAT_80288f84) and the cross route's
// end -- an emitter ChooseRandomAmbientTeleportationSpot picks for the player's direction (its
// forward speed as the time scale); a lane at the emitter's point driving that way; a spacing of
// min + Random(max - min) for the density and direction; then TeleportCar `along` m on (the
// emitter's, primary spots only; DAT_80288f80 0) at the lane's speed capped by the emitter's
// (mph x 0.4470273, DAT_80288f88; the emitter's is the car's max speed) unless a traffic car on that
// route and way is within the spacing of the spot (the active ones only).
static bool try_to_teleport_ambient_car(TrafficWorld* t, TrafficCar* tc, const TrafficPlayer* p) {
	if (num_emitters() <= 0)
		return false;
	AiCar* a = &tc->ai;
	CrossTrafficEmitter* old = a->emitter;  // +0x4d0
	ai_traffic_set_cross_traffic_emitter(a, NULL);
	const float r = rnd_f(t, 1.0f);  // DAT_80288f78
	const int cross = r < 0.5f;
	const int den = emitter_density(t);
	const int pdir = p->direction;  // the player's controller, vtable +0x8c
	const float d = p->coord->dist;  // Car +0x7ec
	const float v = p->sim->fwd;     // Car +0x3cc
	const bool primary = is_primary_spot_allowed(t, d);
	float lo = d, hi = d;
	if (!primary) {
		lo = d - 60.0f;
		hi = d + 60.0f;
	}
	CrossTrafficEmitter* e = choose_random_ambient_spot(t, lo, hi, v, cross, primary, pdir);
	if (e) {
		TrackRoutePoint* pt = emitter_route_point(e, cross, primary, den, pdir);
		// CompareDistances(pt's distance, d): computed, unused.
		const int lane = pt ? choose_lane_single(t, pt, !cross) : -1;
		if (lane != -1) {
			const float spacing = rnd_f(t, e->maxSpacing[den][pdir] - e->minSpacing[den][pdir]) +
			                      e->minSpacing[den][pdir];
			const float along = primary ? e->along[cross] : 0.0f;
			const float maxV = e->speedMph[den][pdir] * 0.4470273f;
			float speed = (float)pt->lineSpeed[lane];
			if (maxV - speed < 0.0f)
				speed = maxV;
			if (!too_close_on_route(t, pt, lane, along, spacing, tc, false)) {
				teleport_car(t, tc, along, maxV, speed, pt, lane, e);
				t->ambientTeleports++;
				return true;
			}
		}
	}
	ai_traffic_set_cross_traffic_emitter(a, old);
	return false;
}

// TryToTeleportCar 0x801ac930: a random player; the ambient (cross traffic) try when Random(1) is
// under 1 (0.35 when the player is under 20 m/s); else, or when it fails, the drag track (a drag
// race) or the race track with that player's distance.
static bool try_to_teleport_car(TrafficWorld* t, TrafficCar* tc, const float* minDist) {
	const TrafficPlayer* p = random_player(t);
	float chance = 1.0f;          // DAT_80288f48
	if (p->sim->fwd < 20.0f)      // Car +0x3cc < DAT_80288f4c
		chance = 0.35f;           // DAT_80288f50
	const float r = rnd_f(t, 1.0f);
	if (r < chance && try_to_teleport_ambient_car(t, tc, p))
		return true;
	const int idx = p->index >= 0 && p->index < 3 ? p->index : 0;
	const float d = minDist[idx];  // a human: DoTimestep's array by Player +0x10
	if (t->drag)
		return try_onto_drag_track(t, d, tc, p);
	return try_onto_race_track(t, d, tc, p);
}

// SetThinkTime 0x801adb6c: 1 s (DAT_80289024), 0.3 s in a drag race (DAT_80289020).
static void set_think_time(TrafficWorld* t) {
	t->timer = t->drag ? 0.3f : 1.0f;
}

// ---- public ------------------------------------------------------------------------------------

void traffic_init(TrafficWorld* t, AiWorld* w, const Race* race, const uint8_t* trackInfo, int direction,
	int density, float withRaceDir, bool drag, int aiSkill) {
	memset(t, 0, sizeof *t);
	t->world = w;
	t->race = race;
	t->trackInfo = trackInfo;
	t->direction = direction;
	t->density = density;
	t->withRaceDir = withRaceDir;
	t->drag = drag;
	t->aiSkill = aiSkill;
	fill_in_totals(t, true);
	set_think_time(t);
	if (t->timer < 0.0f)  // DAT_80288e90
		t->timer = 0.0f;
	t->last = 0;
	t->enabled = true;
	// The CrossTrafficEmitters' primary spots: traffic_choose_primary_spots, at the World's ctor.
}

void traffic_choose_primary_spots(AiWorld* w) {
	// The end of the TrafficTeleporter ctor 0x801ab6dc (World::World 0x8001e504, right after the
	// World's seed): each emitter's ChooseNewPrimarySpotMaxTimeAhead. PORT: their car counts (+0x100)
	// start at 0 for the race (the track data stays loaded between races).
	for (int i = 0; i < num_emitters(); i++) {
		CrossTrafficEmitter* e = &tr_manager()->emitters[i];
		e->numCars = 0;
		choose_new_primary_spot(w, e);
	}
}

bool traffic_add_car(TrafficWorld* t, TrafficCar* tc, CarSim* sim, int carClass, int number, float halfWidth,
	const float bbMin[3], const float bbMax[3], CarSimProbe probe, void* probeUser) {
	if (t->numCars >= TRAFFIC_CARS)
		return false;
	memset(tc, 0, sizeof *tc);
	tc->sim = sim;
	tc->probe = probe;
	tc->probeUser = probeUser;
	tc->number = number;
	tc->index = t->numCars;
	tc->mode = -1;
	t->car[t->numCars++] = tc;
	ai_traffic_init(&tc->ai, t->world, sim, carClass, tc->index, number, halfWidth);
	if (bbMin && bbMax)  // the Avoidable's box: the CarCollisionBody's (CalculateMyHalfSizeL from it)
		ai_set_bounding_box(&tc->ai, bbMin, bbMax);
	// PlaceNewCar 0x801abdc4: the drag track (a drag race), else PlaceNewAmbientCar (with
	// emitters), else the race track (not in a drag race).
	bool ok = t->drag && place_new_car_onto_drag_track(t, tc);
	if (!ok)
		ok = place_new_ambient_car(t, tc);
	if (!ok && !t->drag)
		ok = place_new_car_onto_race_track(t, tc);
	if (ok) {
		t->placedAtLoad++;
	} else {
		// NFSUG-3DS: retail makes no Car then; here it waits off its routes with its collisions off for
		// the teleporter (TeleportCar places it once it may).
		ai_traffic_disable_collisions(&tc->ai);
		tc->ai.teleportMe = true;
		tc->placed = false;
		sync_mode(tc);
		t->notPlacedAtLoad++;
		tlog(t, "traffic: car %d found no spot at load (waits for the teleporter)", tc->index);
	}
	return ok;
}

void traffic_step_teleporter(TrafficWorld* t, float dt) {
	// DoTimestep 0x801ab8f8. ToggleTrafficOnOff (r13 - 0x6690) and the cross-traffic tweakables:
	// debug, not ported.
	tint_update_all();  // UpdateTrafficIntersections 0x801ae504: every frame, before the gates
	if (t->density == 0 || t->numCars == 0 || !race_racing(t) || t->numPlayers == 0 || !t->enabled)
		return;
	const bool due = t->timer - dt <= 0.0f;  // DAT_80288ed4
	t->timer = t->timer - dt;
	if (!due)
		return;
	set_think_time(t);
	t->rounds++;
	const int limit = t->drag ? 22 : 1;
	// Each player's spacing for this round (999999, 999999, 0 to start: DAT_80288ec8 .. ed0).
	float minDist[3] = {999999.0f, 999999.0f, 0.0f};
	for (int i = 0; i < t->numPlayers; i++) {
		const int idx = t->player[i].index;
		const float d = min_distance_between_cars(t, &t->player[i]);
		if (idx >= 0 && idx < 3)
			minDist[idx] = d;
	}
	int count = 0;
	int k = t->last;
	do {
		if (t->numCars <= ++k)
			k = 0;
		TrafficCar* tc = t->car[k];
		if (can_we_teleport(t, tc)) {
			if (!try_to_teleport_car(t, tc, minDist)) {
				ai_traffic_disable_collisions(&tc->ai);
				tc->ai.teleportMe = true;  // +0x4bc
				sync_mode(tc);
				t->failures++;
			}
			count++;
		}
	} while (count < limit && k != t->last);
	t->last = k;
}

void traffic_think(TrafficWorld* t, TrafficCar* tc, float dt) {
	(void)t;
	ai_traffic_step(&tc->ai, dt);
	sync_mode(tc);
}

void traffic_reset_car(TrafficWorld* t, TrafficCar* tc) {
	// ResetCar 0x801ad760: back onto its DrivingLocation at its line's offset, at the controller's
	// max speed (vtable +0xc4), facing its direction; TrafficMover, then SetToPhysicsMode(NULL).
	AiCar* a = &tc->ai;
	if (loc_is_clear(&a->loc))
		return;
	TrackRoute* route = a->loc.route;
	TrackRoutePoint* pt = a->loc.point;
	const float speed = a->maxSpeed < MAX_SPEED ? a->maxSpeed : MAX_SPEED;  // GetMaxSpeed: capped there
	const float off = tr_point_get_forwards_driving_line_offset(pt, a->loc.line);
	const float sign = a->trafficDir == 0 ? 1.0f : -1.0f;  // DAT_80288fd8 / DAT_80288fdc
	float pos[3];
	tr_point_get_forward_position3(pt, pos, 0.0f, off);  // DAT_80288fe0
	pos[2] = pt->pos[2];
	tp_coord_reset_near(&a->coord, pt->pos, tr_point_get_distance_around_track(pt));
	carsim_reset(tc->sim, pos, ai_batan(pt->fwd[0] * sign, pt->fwd[1] * sign), speed, tc->probe, tc->probeUser);
	tc->mode = -1;
	tp_coord_update(&a->coord, tc->sim->pos);
	ai_traffic_set_current_route(a, route, pt, -1);
	ai_traffic_just_reset(a);
	carsim_set_blinking(tc->sim, false);
	a->movement = AI_MOVE_TRAFFIC;
	sync_mode(tc);
	ai_traffic_set_to_physics_mode(a);
	sync_mode(tc);
	tc->teleported = true;
	(void)t;
}

void traffic_set_race_stage(TrafficWorld* t) {
	for (int i = 0; i < t->numCars; i++) {
		TrafficCar* tc = t->car[i];
		// NFSUG-3DS: an unplaced car (retail never has one) and a car with its collisions off stay
		// on the NullMover. Retail's car keeps its CollisionBody disabled while it moves; the port's
		// collision world has no per-car switch, only the mover.
		if (!tc->placed || tc->ai.collOff)
			continue;
		tc->ai.active = true;
		tc->ai.movement = AI_MOVE_TRAFFIC;
		sync_mode(tc);
	}
}

void traffic_make_all_disappear(TrafficWorld* t) {
	for (int i = 0; i < t->numCars; i++) {
		TrafficCar* tc = t->car[i];
		tc->ai.active = false;
		tc->ai.movement = AI_MOVE_NULL;
		sync_mode(tc);
	}
	t->enabled = false;
}

void traffic_make_all_reappear(TrafficWorld* t) {
	for (int i = 0; i < t->numCars; i++) {
		TrafficCar* tc = t->car[i];
		tc->ai.active = true;
		tc->ai.movement = AI_MOVE_TRAFFIC;
		sync_mode(tc);
	}
	t->enabled = true;
}
