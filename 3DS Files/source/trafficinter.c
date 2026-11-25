// trafficinter -- retail's TrafficIntersection; see trafficinter.h. Ported from Speed.elf
// 0x801c3e5c..0x801c45c8 (GetLength, AllowedToProceed x2, SetBaton, MustStopBeforeProceeding,
// AreCarsApproachingAlongDifferentRoutes, AddCarToList, RemoveCarFromList, GetSoonestIncomingCarETA,
// RecomputeSoonestIncomingCar, MaybeReleaseBaton, GetIntersectionRoute) and the callers'
// UpdateTrafficIntersections 0x801ae504 / RemoveMeFromAllTrafficIntersections 0x8004d878.
// Not ported: Dump / PrintUnknownRouteNumberWarning (debug) and DoSnapshot (replays).
#include "trafficinter.h"

#include <stddef.h>
#include <string.h>

_Static_assert(sizeof(TiIncoming) == 0x10, "IncomingTrafficCar");
_Static_assert(sizeof(TrafficIntersection) == 0x170, "TrafficIntersection");

TrafficIntersection* tint_get(int n) {
	TrackRouteManager* m = tr_manager();
	if (!m->intersections || n < 0 || n >= m->numIntersections)
		return NULL;
	return (TrafficIntersection*)(m->intersections + n * sizeof(TrafficIntersection));
}

int tint_count(void) {
	TrackRouteManager* m = tr_manager();
	return m->intersections ? m->numIntersections : 0;
}

void tint_reset_all(void) {
	for (int i = 0; i < tint_count(); i++) {
		TrafficIntersection* ti = tint_get(i);
		ti->soonest[0] = ti->soonest[1] = -1;
		ti->baton = -1;
		memset(ti->in, 0, sizeof(ti->in));
	}
}

TrafficIntersection* tint_of_point(const TrackRoutePoint* pt) {
	if (!pt)
		return NULL;
	return tint_get(tr_point_get_traffic_intersection_number(pt));
}

int tint_get_intersection_route(const TrafficIntersection* ti, int routeNum) {
	for (int i = 0; i < 2; i++)
		if (ti->route[i] == routeNum)
			return i;
	return -1;
}

// GetSoonestIncomingCarETA 0x801c447c: 99999 (DAT_8028b438) with none.
static float soonest_eta(const TrafficIntersection* ti, int r) {
	const int id = ti->soonest[r];
	if (id == -1)
		return 99999.0f;
	const int k = id - TI_FIRST_CAR_ID;
	if (k < 0 || k >= TI_MAX_CARS)
		return 99999.0f;  // NFSUG-3DS guard
	return ti->in[k].eta;
}

// RecomputeSoonestIncomingCar 0x801c44ac (999999 to start: DAT_8028b440).
static void recompute_soonest(TrafficIntersection* ti, int r) {
	ti->soonest[r] = -1;
	float best = 999999.0f;
	for (int k = 0; k < TI_MAX_CARS; k++) {
		if (ti->in[k].on && ti->in[k].route == r && ti->in[k].eta < best) {
			ti->soonest[r] = (int8_t)(TI_FIRST_CAR_ID + k);
			best = ti->in[k].eta;
		}
	}
}

bool tint_must_stop_before_proceeding(const TrafficIntersection* ti, int routeNum, int dir) {
	(void)dir;
	switch (ti->type) {
	case 2:
		return routeNum == ti->route[1];
	case 3:
		return true;
	default:
		return false;
	}
}

// AllowedToProceed(eIntersectionRoute, eTrackDirection) 0x801c4070: types 1 and 2 only. The baton's
// route goes; with the baton free (not the other route's), route 0 goes, and route 1 when no car
// on route 0 is due within 3 s (DAT_8028b430).
static bool allowed_route(const TrafficIntersection* ti, int r) {
	const int t = ti->type;
	if (t == 3 || 3 < t || t <= 0)
		return false;
	if (ti->baton == r)
		return true;
	if (ti->baton != (r == 0)) {
		if (r == 0)
			return true;
		return 3.0f <= soonest_eta(ti, 0);
	}
	return false;
}

bool tint_allowed_to_proceed(const TrafficIntersection* ti, int routeNum, int dir) {
	(void)dir;
	const int r = tint_get_intersection_route(ti, routeNum);
	if (r == -1)
		return false;
	return allowed_route(ti, r);
}

void tint_set_baton(TrafficIntersection* ti, int routeNum) {
	const int r = tint_get_intersection_route(ti, routeNum);
	if (r != -1 && ti->baton != (r == 0))
		ti->baton = r;
}

float tint_get_length_of_stopping_zone(const TrafficIntersection* ti) {
	(void)ti;
	return 12.0f;  // DAT_8028b42c
}

static const TrackRoutePoint* route_point(int routeNum, int idx) {
	TrackRoute* r = routeNum < 0 ? NULL : tr_get_route(routeNum);
	if (!r || idx < 0 || idx >= r->numPoints)
		return NULL;  // NFSUG-3DS guard (retail indexes from 0)
	return &r->points[idx];
}

// GetLength 0x801c3e5c: how far the other route's road (its point's edges, -widthLeft and
// +widthRight) reaches back along this route's heading (fwd driving forwards, bwd backwards) from
// this route's point -- the half of the crossing this side of it.
float tint_get_length(const TrafficIntersection* ti, int routeNum, int dir) {
	const int r = tint_get_intersection_route(ti, routeNum);
	if (r == -1)
		return 0.0f;  // DAT_8028b428
	const TrackRoutePoint* own = route_point(routeNum, ti->point[r]);
	const TrackRoutePoint* other = route_point(ti->route[r == 0], ti->point[r == 0]);
	if (!own || !other)
		return 0.0f;
	float a[2], b[2];
	tr_point_get_forward_position2(other, a, 0.0f, -other->widthLeft);
	tr_point_get_forward_position2(other, b, 0.0f, other->widthRight);
	const float* h = dir == 0 ? own->fwd : own->bwd;
	const float db = (b[0] - own->pos[0]) * h[0] + (b[1] - own->pos[1]) * h[1];
	const float da = (a[0] - own->pos[0]) * h[0] + (a[1] - own->pos[1]) * h[1];
	const float m = da - db < 0.0f ? da : db;
	return -m;
}

void tint_add_car(TrafficIntersection* ti, float dist, float eta, int slot, int routeNum) {
	if (slot < 0 || slot >= TI_MAX_CARS)
		return;  // NFSUG-3DS guard
	const int r = tint_get_intersection_route(ti, routeNum);
	TiIncoming* c = &ti->in[slot];
	c->on = 1;
	c->dist = dist;
	c->eta = eta;
	c->route = r;
	if (r == -1)
		c->on = 0;
	else if (eta < soonest_eta(ti, r))
		ti->soonest[r] = (int8_t)(TI_FIRST_CAR_ID + slot);
}

void tint_remove_car(TrafficIntersection* ti, int slot) {
	if (slot < 0 || slot >= TI_MAX_CARS)
		return;
	ti->in[slot].on = 0;
	for (int i = 0; i < 2; i++) {
		if (ti->soonest[i] == TI_FIRST_CAR_ID + slot) {
			recompute_soonest(ti, i);
			return;
		}
	}
}

bool tint_cars_on_different_routes(const TrafficIntersection* ti, int slotA, int slotB) {
	if (slotA < 0 || slotB < 0 || slotA >= TI_MAX_CARS || slotB >= TI_MAX_CARS)
		return true;  // not both traffic
	const TiIncoming* a = &ti->in[slotA];
	const TiIncoming* b = &ti->in[slotB];
	return a->on && b->on && 0.0f <= a->dist && 0.0f <= b->dist && a->route != b->route;  // DAT_8028b434
}

// MaybeReleaseBaton 0x801c4520: the baton is dropped once no car on its route is inside the
// stopping zone.
static void maybe_release_baton(TrafficIntersection* ti) {
	if (ti->baton == -1)
		return;
	int inZone[2] = {0, 0};
	for (int k = 0; k < TI_MAX_CARS; k++) {
		const TiIncoming* c = &ti->in[k];
		if (c->on && c->dist < tint_get_length_of_stopping_zone(ti) && (c->route == 0 || c->route == 1))
			inZone[c->route] = 1;
	}
	if (ti->baton < 0 || ti->baton > 1 || !inZone[ti->baton])
		ti->baton = -1;
}

void tint_update_all(void) {
	for (int i = 0; i < tint_count(); i++)
		maybe_release_baton(tint_get(i));
}

void tint_remove_from_all(int slot) {
	for (int i = 0; i < tint_count(); i++)
		tint_remove_car(tint_get(i), slot);
}
