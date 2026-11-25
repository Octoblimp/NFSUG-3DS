// trafficinter -- retail's TrafficIntersection (Speed.elf AI/TrafficIntersection.cpp,
// 0x801c3cfc..0x801c45c8): where two traffic routes cross. Each intersection keeps the traffic
// cars coming at it along either route (FlagUpcomingTrafficIntersections adds them every think)
// and a baton: the route allowed through. A car on the other route waits at the stopping zone
// until the baton is free (MaybeReleaseBaton: nobody left in the zone on the holder's route).
// New for NFSUG-3DS (Cars row: traffic intersections).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "trackroute.h"

#define TI_MAX_CARS 22         // IncomingTrafficCar[22]; a car's slot is its Car +0xa less 0x32
#define TI_FIRST_CAR_ID 0x32   // traffic cars' Car +0xa from 0x32 on

// IncomingTrafficCar (0x10 bytes).
typedef struct {
	int8_t on;       // +0x0
	uint8_t pad[3];
	int32_t route;   // +0x4: the intersection route (0 / 1) it comes along, -1 none
	float dist;      // +0x8: the distance to the stopping zone
	float eta;       // +0xc: and the time
} TiIncoming;

// TrafficIntersection (0x170 bytes, TRACKB chunk 0x34123, read in place: the file's are little
// endian like the 3DS).
typedef struct TrafficIntersection {
	int32_t type;        // +0x00: 1 baton, 2 stop on route [1], 3 all-way stop, 4 (none of it).
	                     // Every shipped record is type 1.
	int8_t route[2];     // +0x04: the TrackRoute numbers
	int8_t soonest[2];   // +0x06: each route's soonest incoming car id (Car +0xa), -1 none
	int16_t point[2];    // +0x08: the point index on each route
	int32_t baton;       // +0x0c: the intersection route holding it, -1 none
	TiIncoming in[TI_MAX_CARS];  // +0x10
} TrafficIntersection;

// TrafficIntersectionArray (r13 - 0x7a00) / its count (r13 - 0x79fc). NFSUG-3DS: tr_load resets
// the runtime fields (baton, soonest, incoming), as the file's are -1 / 0 anyway.
TrafficIntersection* tint_get(int n);
int tint_count(void);
void tint_reset_all(void);

int tint_get_intersection_route(const TrafficIntersection* ti, int routeNum);      // 0x801c45c8
bool tint_must_stop_before_proceeding(const TrafficIntersection* ti, int routeNum, int dir);  // 0x801c416c
bool tint_allowed_to_proceed(const TrafficIntersection* ti, int routeNum, int dir);  // 0x801c4010
void tint_set_baton(TrafficIntersection* ti, int routeNum);                         // 0x801c410c
float tint_get_length(const TrafficIntersection* ti, int routeNum, int dir);        // 0x801c3e5c
float tint_get_length_of_stopping_zone(const TrafficIntersection* ti);              // 0x801c4004: 12
// AddCarToList 0x801c4350 / RemoveCarFromList 0x801c441c: by the car's slot (Car +0xa - 0x32);
// the caller tests for a traffic car (DriverInfo +4 == 3).
void tint_add_car(TrafficIntersection* ti, float dist, float eta, int slot, int routeNum);
void tint_remove_car(TrafficIntersection* ti, int slot);
// AreCarsApproachingAlongDifferentRoutes 0x801c41cc: slots, -1 for a car that is not traffic.
bool tint_cars_on_different_routes(const TrafficIntersection* ti, int slotA, int slotB);
// UpdateTrafficIntersections 0x801ae504: MaybeReleaseBaton 0x801c4520 on every one.
void tint_update_all(void);
// RemoveMeFromAllTrafficIntersections 0x8004d878.
void tint_remove_from_all(int slot);
// TrackRoutePoint::GetTrafficIntersection on a FuturePoint's route point, NULL none.
TrafficIntersection* tint_of_point(const TrackRoutePoint* pt);
