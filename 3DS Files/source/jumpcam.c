/* NFSUG-3DS jumpcam.c -- new for UG1: the jump cameras (jumpcam.h; docs/retail_jump_camera.md).
 *
 * Retail (SpeedPS.elf):
 *   Car::FinishMovement 0x80024f3c        the zone's checks (landing every frame, the rest every 8th)
 *   Car::AverageAir 0x80028f70            the jump's predicted height and air time
 *   Player::IsJumpCamAvailable 0x8002b8f4 the road ahead (FuturePoints) reaches 75 m in 5+ points
 *   Player::RequestZone 0x8002d2d0        zones 6 / 7: SetTimeScale(0.4, 8 s), ChangeCameraMover
 *   Player::ClearZone 0x8002d82c          RestoreCameraMover, ResetTimeScale
 *   Player::ChangeCameraMover 0x8002bce8  0xf / 0x10: TrackCarCameraMover at the road's edge
 *   World::GetTimestep 0x8001eddc         real dt x the scale; the 8 s count down in real time,
 *                                         then PlayerClearZone (ClearZone(1))
 *   The graphs (RegisterCollisionImpulse's static init 0x8003af2c): x = the slider, 0 .. 255.
 * PORT: the player has no FuturePoints, so the road ahead is the player's route walked forward
 * from its point (a route's end stops it; retail's FuturePoints follow the signposts on).
 */
#include "jumpcam.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dbglog.h"
#include "topology.h"

#define TIME_SCALE 0.4f       // DAT_8026a95c
#define TIME_SCALE_SECS 8.0f  // DAT_8026a950
#define AVAIL_DIST 75.0f      // DAT_8026a768
#define EDGE 2.0f             // DAT_8026a8b8: past the road's edge
#define EYE_UP 1.0f           // DAT_8026a8a4
#define GRAVITY 9.80000019f   // r13-0x77c0

static struct {
	int zone, frame;
	float scale, scaleLeft;  // World +0x2e0 / +0x2e4
	float simT;              // the sim's clock (r13-0x5508 x 0.00025)
	float landT;             // Car +0x4a4
	float zoneT;             // PORT: Car +0x4a8 (the drag car's clock) taken as the zone's start
	float eye[3];            // Player +0x55c: the camera's place
	float eye2[3];           // Player +0x57c: zone 7's
	TopoCoord coord;
} s_j = { .scale = 1.0f };

static float graph(float y0, float y1, int slider) {  // Graph::GetValue over (0, y0) .. (255, y1)
	const float x = slider < 0 ? 0.0f : slider > 255 ? 255.0f : (float)slider;
	return y0 + (y1 - y0) * (x / 255.0f);
}
static float speed_max(int s) { return graph(50.0f, 5.0f, s); }      // gJumpSpeedMaximums
static float airtime_max(int s) { return graph(4.0f, 0.5f, s); }     // gAirtimeMaximums
static float height_max(int s) { return graph(2.5f, 0.5f, s); }      // gJumpHeightMaximums
static float jump_air_max(int s) { return graph(2.5f, 0.5f, s); }    // gJumpAirtimeMaximums

static float ground(const float p[3]) { return topo_get_elevation(&s_j.coord, p, NULL, NULL, NULL); }

// AverageAir(T, &maxHeight, &airTime, stopAtGround = 1): the car's path over T seconds in steps of
// 3 m (DAT_8026a428), under gravity and the downforce. PORT: the start is the car's position less
// its rest height (retail averages the four wheels' bottoms).
static void average_air(const JumpCamCar* c, float T, float* maxH, float* airT) {
	const float p0[3] = { c->pos[0], c->pos[1], c->pos[2] - c->restHeight };
	const float az = -(c->downforce + GRAVITY);
	const int n = (int)(c->speed * T / 3.0f);
	float h = p0[2] - ground(p0);
	if (h < 0.0f)
		h = 0.0f;
	// Already in the air, the clock starts at T x n (fmuls f30, f24, f0 at 0x800291c8: the horizon
	// times the step count, as retail has it). FinishMovement only asks with no wheel down, so in
	// practice the air time always passes and the landing time lies far off: the height decides,
	// and zone 6 runs to the landing (or the 8 s).
	float best = h, air = 0.0f, off = 0.0f;
	if (h > 0.0f)
		off = air = T * (float)n;
	for (int i = 1; i < n; i++) {
		const float t = T * (float)i / (float)n + off;
		const float p[3] = { p0[0] + c->vel[0] * t, p0[1] + c->vel[1] * t,
		                     p0[2] + (c->vel[2] + az * t * 0.5f) * t };
		const float hh = p[2] - ground(p);
		if (hh <= 0.0f)
			break;
		if (hh > best)
			best = hh;
		if (t > air)
			air = t;
	}
	*maxH = best;
	*airT = air;
}

// PORT: FuturePoints' points in the direction of travel. A route's end goes on to the nearest
// racing route's point 2 m past it, the way the signposts lead (FuturePoints::AdvancePoint).
static int walk_points(const TrackRoute* r, const TrackRoutePoint* pt, const float vel[3],
                       const TrackRoutePoint* out[], float dist[], int max) {
	int n = 0, idx = tr_point_index(r, pt);
	float d = 0.0f;
	while (r && idx >= 0 && n < max) {
		const TrackRoutePoint* p = &r->points[idx];
		const int dir = p->fwd[0] * vel[0] + p->fwd[1] * vel[1] >= 0.0f ? 1 : -1;
		out[n] = p;
		dist[n++] = d;
		d += dir > 0 ? p->lenFwd : p->lenBwd;
		const int next = idx + dir;
		if (next >= 0 && next < r->numPoints) {
			idx = next;
			continue;
		}
		float on[2];
		if (dir > 0)
			tr_point_get_forward_position2(p, on, p->lenFwd + 2.0f, 0.0f);
		else
			tr_point_get_backward_position2(p, on, p->lenBwd + 2.0f, 0.0f);
		TrackRoute* nr = NULL;
		TrackRoutePoint* np = NULL;
		if (!tr_get_nearest_route_point(&nr, &np, on, 0, TRF_NEAR, 0.0f) || !np || np == p)
			break;
		r = nr;
		idx = tr_point_index(nr, np);
	}
	return n;
}

// The road's edge at pt, `right` or left, EDGE past it.
static void edge(const TrackRoutePoint* pt, bool right, float out[3]) {
	tr_point_get_forward_position3(pt, out, 0.0f, right ? pt->widthRight + EDGE : -(pt->widthLeft + EDGE));
}

static float dot_rel(const float a[3], const float o[3], const float v[3]) {
	return (a[0] - o[0]) * v[0] + (a[1] - o[1]) * v[1] + (a[2] - o[2]) * v[2];
}

// IsJumpCamAvailable, then ChangeCameraMover(0xf)'s placing. False: no jump camera here.
static bool place_camera(const JumpCamCar* c) {
	// Near a fixed spot on tracks 1001 and 1002, never (within 40 m, DAT_8026a764).
	static const float kNo[2][3] = { { 1001, 1415.0f, -920.0f }, { 1002, 1290.9f, -905.0f } };
	for (int k = 0; k < 2; k++)
		if (c->track == (int)kNo[k][0]) {
			const float dx = c->pos[0] - kNo[k][1], dy = c->pos[1] - kNo[k][2];
			if (dx * dx + dy * dy < 40.0f * 40.0f)
				return false;
		}
	if (!c->route || !c->point)
		return false;
	// The run: from the closest point to the first 75 m on; at least 5 points.
	const TrackRoutePoint* pts[40];
	float dist[40];
	const int n = walk_points(c->route, c->point, c->vel, pts, dist, 40);
	int end = -1;
	for (int k = 0; k < n; k++)
		if (dist[k] >= AVAIL_DIST) {
			end = k;
			break;
		}
	if (end < 0 || end + 1 <= 4)
		return false;
	// The camera at the run's end less 2, on the edge nearer the car along its travel; zone 7's
	// place at the run's start plus 2, on the other edge.
	const TrackRoutePoint* far = pts[end - 2];
	const TrackRoutePoint* near = pts[2];
	float a[3], b[3];
	edge(far, false, a);
	edge(far, true, b);
	const bool left = dot_rel(a, c->pos, c->vel) <= dot_rel(b, c->pos, c->vel);
	memcpy(s_j.eye, left ? a : b, sizeof s_j.eye);
	edge(near, left, s_j.eye2);  // PORT: LineSegmentIsInBounds (the eye's view across the road) is not checked
	s_j.eye[2] += EYE_UP;
	s_j.eye2[2] += EYE_UP;
	const float g = ground(s_j.eye);
	if (s_j.eye[2] < g)
		s_j.eye[2] = g + EYE_UP;
	return true;
}

static void clear_zone(bool sound) {  // ClearZone
	(void)sound;  // ClearZoneSound: PORT, none
	if (!s_j.zone)
		return;
	char b[64];
	snprintf(b, sizeof b, "zone %d cleared at %.2f s", s_j.zone, (double)s_j.simT);
	dbglog_line("JumpCam: ", b);
	s_j.zone = 0;
	s_j.scale = 1.0f;  // ResetTimeScale
	s_j.scaleLeft = 0.0f;
}

static void request_zone(const JumpCamCar* c, int zone) {  // RequestZone(zone, 0, ...)
	if (!c->allowed || c->slider == 0)
		return;
	s_j.zone = zone;
	s_j.scale = TIME_SCALE;  // SetTimeScale(0.4, 8, PlayerClearZone)
	s_j.scaleLeft = TIME_SCALE_SECS;
	if (zone == 6)
		s_j.zoneT = s_j.simT;
	else {
		// ChangeCameraMover(0x10): the second place, no lower than the car (FinishMovement raises
		// it as the car comes down) and 1 m over the ground.
		memcpy(s_j.eye, s_j.eye2, sizeof s_j.eye);
		if (s_j.eye[2] < c->pos[2])
			s_j.eye[2] = c->pos[2];
		const float g = ground(s_j.eye);
		if (s_j.eye[2] < g)
			s_j.eye[2] = g + EYE_UP;
	}
	char b[96];
	snprintf(b, sizeof b, "zone %d at %.2f s, eye %.1f %.1f %.1f, the car %.1f %.1f %.1f", zone, (double)s_j.simT,
	         (double)s_j.eye[0], (double)s_j.eye[1], (double)s_j.eye[2], (double)c->pos[0], (double)c->pos[1],
	         (double)c->pos[2]);
	dbglog_line("JumpCam: ", b);
}

void jumpcam_reset(void) {
	s_j.zone = 0;
	s_j.frame = 0;
	s_j.scale = 1.0f;
	s_j.scaleLeft = 0.0f;
	s_j.simT = 0.0f;
	topo_coord_init(&s_j.coord);
}

int jumpcam_zone(void) { return s_j.zone; }

float jumpcam_update(const JumpCamCar* c, float dt) {
	// GetTimestep: the 8 s run down in real time, then PlayerClearZone.
	if (s_j.scaleLeft > 0.0f) {
		s_j.scaleLeft -= dt;
		if (s_j.scaleLeft <= 0.0f) {
			s_j.scaleLeft = 0.0f;
			s_j.scale = 1.0f;
			clear_zone(true);
		}
	}
	const float sdt = dt * s_j.scale;
	s_j.simT += sdt;
	if (!c->allowed) {
		clear_zone(true);
		return sdt;
	}
	// Landing ends the zone (a drag car: all four down, 0.5 s on).
	const int w = c->wheelsOnGround;
	if (s_j.zone == 6 || s_j.zone == 7) {
		if (c->drag ? (w == 4 && s_j.simT - s_j.zoneT > 0.5f) : w > 0)
			clear_zone(true);
	}
	if ((s_j.frame++ + 3) & 7)
		return sdt;
	if (s_j.zone != 6) {
		if (s_j.zone != 7 && w == 0 && c->slider != 0 && speed_max(c->slider) < c->speed) {
			float maxH, airT;
			average_air(c, airtime_max(c->slider), &maxH, &airT);
			s_j.landT = s_j.simT + (airT >= 0.9f ? airT * 0.5f : 5.0f);  // DAT_8026a15c / DAT_8026a160
			if (height_max(c->slider) < maxH && jump_air_max(c->slider) < airT && place_camera(c))
				request_zone(c, 6);
		}
		return sdt;
	}
	if (c->vel[2] < 0.0f && s_j.eye2[2] < c->pos[2])
		s_j.eye2[2] = c->pos[2];
	if (c->drag ? s_j.simT - s_j.zoneT > 3.0f : s_j.landT < s_j.simT) {  // DAT_8026a164
		clear_zone(false);
		request_zone(c, 7);
	}
	return sdt;
}

bool jumpcam_view(const float carPos[3], float eye[3], float look[3]) {
	if (s_j.zone != 6 && s_j.zone != 7)
		return false;
	memcpy(eye, s_j.eye, sizeof s_j.eye);
	memcpy(look, carPos, 3 * sizeof(float));
	return true;
}
