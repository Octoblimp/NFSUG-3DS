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
 * PORT: the player's FuturePoints are built from its driving location at each check (retail's
 * RealController keeps them up to date), with RealController's signpost decisions.
 */
#include "jumpcam.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dbglog.h"
#include "futurepoints.h"
#include "topology.h"
#include "trackpath.h"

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
	float zoneT;             // PORT: Car +0x4a8 (when the wild collision's DampeningMode 1 began)
	                         // taken as the zone's start: the crash camera asks for zone 6 then
	float eye[3];            // Player +0x55c: the camera's place
	float eye2[3];           // Player +0x57c: zone 7's
	float side;              // CameraDataItems +0x88: the car's place across the frame, +-0.4
	float pctFrom, pctTo;    // CameraDataItems +0x0c / +0x10: the zoom's run in track percent
	TopoCoord coord;
} s_j = { .scale = 1.0f };
static bool s_hold;  // PORT test hook: DebugJumpHold=

static float graph(float y0, float y1, int slider) {  // Graph::GetValue over (0, y0) .. (255, y1)
	const float x = slider < 0 ? 0.0f : slider > 255 ? 255.0f : (float)slider;
	return y0 + (y1 - y0) * (x / 255.0f);
}
static float speed_max(int s) { return graph(50.0f, 5.0f, s); }      // gJumpSpeedMaximums
static float airtime_max(int s) { return graph(4.0f, 0.5f, s); }     // gAirtimeMaximums
static float height_max(int s) { return graph(2.5f, 0.5f, s); }      // gJumpHeightMaximums
static float jump_air_max(int s) { return graph(2.5f, 0.5f, s); }    // gJumpAirtimeMaximums

static float ground(const float p[3]) { return topo_get_elevation(&s_j.coord, p, NULL, NULL, NULL); }

// A TrackPathCoordinate's +0x10 at `p`: its track distance over the track's length.
static float track_percent(const float p[3]) {
	if (!tp_ready())
		return 0.0f;
	TrackPathCoord tc;
	tp_coord_init_at(&tc, p);
	return tc.percent;
}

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

// The player's FuturePoints (retail: the car's, copied to Player +0x5c0 by IsJumpCamAvailable),
// built from its driving location when a jump is checked.
static FuturePoints s_fp;

// CarController::SignPostDecision 0x8005bbe0 with RealController::WantToTakeSignpost 0x801afb9c:
// a signpost the car's way (its direction the car's against the track), not type 3, is taken when
// it is type 8 or 2. PORT: the sticky decisions are not kept (the points are built once a check).
static bool player_takes_signpost(void* user, const Signpost* sp) {
	const bool backwards = *(const bool*)user;
	if (backwards != (sp->backwards == 1) || sp->type == 3)
		return false;
	return sp->type == 8 || sp->type == 2;
}

// GetPosition(dist, GetMinL - 2 / GetMaxL + 2, line): the road's edge at point k, EDGE past it.
static void edge(const FuturePoint* p, bool right, int line, float out[3]) {
	fpt_get_position3(p, out, p->dist, right ? fpt_get_max_l(p, line) + EDGE : fpt_get_min_l(p, line) - EDGE, line);
}

// The camera's place on that edge, raised EYE_UP (DAT_8026a8a4). PORT: where the road runs in a
// cutting (the track 1006 shortcut, below the plaza beside it), retail's spot lies inside the
// cutting's wall, and "at least 1 m over the ground" lifts the eye onto the plaza, where the wall
// hides the car; a spot stepped in to the road's edge still has the kerb's bollards and planters
// between it and the car (Azahar, 2026-11-28). So when retail's spot has no ground within 1 m over
// the eye (GetElevation's first pass found nothing), the camera takes the road's middle at that
// point: the car's own path, open to it. Where retail's spot is open (every other jump seen), it is
// kept as is.
static void roadside(const FuturePoint* p, bool right, int line, float out[3]) {
	edge(p, right, line, out);
	out[2] += EYE_UP;
	if (ground(out) < out[2] + 1.0f)
		return;
	const float mid = (fpt_get_min_l(p, line) + fpt_get_max_l(p, line)) * 0.5f;
	fpt_get_position3(p, out, p->dist, mid, line);
	out[2] += EYE_UP;
}

// LineSegmentsIntersect: the 2D segments p0-p1 and q0-q1 meet (ends included).
static bool segs_meet(const float p0[2], const float p1[2], const float q0[2], const float q1[2]) {
	const float rx = p1[0] - p0[0], ry = p1[1] - p0[1], sx = q1[0] - q0[0], sy = q1[1] - q0[1];
	const float den = rx * sy - ry * sx;
	if (den == 0.0f)
		return false;
	const float qx = q0[0] - p0[0], qy = q0[1] - p0[1];
	const float t = (qx * sy - qy * sx) / den, u = (qx * ry - qy * rx) / den;
	return t >= 0.0f && t <= 1.0f && u >= 0.0f && u <= 1.0f;
}

// LineSegmentIsInBounds 0x8005a4a8 (car, eye, points, first, last): each point's road section
// (GetMinL .. GetMaxL of line 0) crosses the segment from `from` to `to`.
static bool in_bounds(const float from[3], const float to[3], int first, int last) {
	if (first < 0 || last < first)
		return false;
	for (int k = first; k <= last; k++) {
		const FuturePoint* p = &s_fp.fp[k];
		float l[2], r[2];
		fpt_get_position2(p, l, p->dist, fpt_get_min_l(p, 0), 0);
		fpt_get_position2(p, r, p->dist, fpt_get_max_l(p, 0), 0);
		if (!segs_meet(l, r, from, to))
			return false;
	}
	return true;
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
	// The car's FuturePoints from its driving location, as RealController::UpdateFuturePoints
	// 0x801af63c: its signpost decisions, KeepFuturePointsBehindMe 0x801afbe4 (0). PORT: a 150 m
	// reach (retail: max(speed x GetLookaheadTime 2, 50), kept up every frame).
	fp_init(&s_fp, c->backwards ? 1 : 0);
	const DrivingLocation loc = { (TrackRoute*)c->route, (TrackRoutePoint*)c->point, c->line };
	bool backwards = c->backwards;
	const FpCar fc = { .carClass = c->line, .pos = { c->pos[0], c->pos[1] }, .lookahead = 150.0f,
	                   .keepBehind = false, .decide = player_takes_signpost, .user = &backwards };
	fp_update(&s_fp, &loc, &fc);
	// IsJumpCamAvailable: the run from the closest point (+0x5c4) to the first 75 m on (+0x5c8),
	// at least 5 points.
	const int start = fp_get_closest_point(&s_fp, c->pos, 0, 0);
	if (start < 0)
		return false;
	int end = -1;
	for (int k = start; k < s_fp.count; k++)
		if (s_fp.fp[k].dist - s_fp.fp[start].dist >= AVAIL_DIST) {
			end = k;
			break;
		}
	if (end < 0 || end - start + 1 < 5 || start + 2 >= s_fp.count)
		return false;
	// The camera at the run's end (less 2 when the run is over 4 points), on the edge nearer the
	// car along its travel; zone 7's place at the run's start plus 2, on the other edge.
	const int at = end - start > 4 ? end - 2 : end;
	const int line = c->line < 0 ? 0 : c->line;
	const FuturePoint* far = &s_fp.fp[at];
	const FuturePoint* near = &s_fp.fp[start + 2];
	float a[3], b[3];
	edge(far, false, line, a);
	edge(far, true, line, b);
	bool left = dot_rel(a, c->pos, c->vel) <= dot_rel(b, c->pos, c->vel);
	// LineSegmentIsInBounds(car, eye, points, start, at - 1): the view from the car to the eye
	// must cross every point's road section up to the eye's; else both cameras take the other side.
	if (!in_bounds(c->pos, left ? a : b, start, at - 1))
		left = !left;
	s_j.side = left ? -0.4f : 0.4f;  // +0x88: DAT_8026a8c0 (min L) / DAT_8026a8bc (max L)
	roadside(far, !left, line, s_j.eye);
	roadside(near, left, line, s_j.eye2);  // the other edge (roadside()'s flag is `right`)
	// CameraDataItems +0x10: the track percent at the far point (a TrackPathCoordinate there,
	// 0x8002c19c; PORT: at the eye beside it, the same place along the track).
	s_j.pctTo = track_percent(s_j.eye);
	const float g = ground(s_j.eye);
	if (s_hold) {  // PORT test hook (DebugJumpHold=): retail's spot against the one used
		const float* r = left ? a : b;
		char msg[160];
		snprintf(msg, sizeof msg, "place: route %d pt %d..%d, %s, retail spot %.1f %.1f %.1f, used %.1f %.1f %.1f (ground %.1f)",
		         far->route, s_fp.fp[start].point, far->point, left ? "min L" : "max L", (double)r[0], (double)r[1],
		         (double)(r[2] + EYE_UP), (double)s_j.eye[0], (double)s_j.eye[1], (double)s_j.eye[2], (double)g);
		dbglog_line("JumpCam: ", msg);
	}
	if (s_j.eye[2] < g)
		s_j.eye[2] = g + EYE_UP;
	return true;
}

static int s_clears;  // jumpcam_clears

static void clear_zone(bool sound) {  // ClearZone
	(void)sound;  // ClearZoneSound: PORT, none
	if (!s_j.zone)
		return;
	// Zones 6 and 7: RestoreCameraMover, and a car in DampeningMode 1 not totalled gets SetDamageToZero and
	// SetVisibleDamageEnabled(0) (the caller, by jumpcam_clears).
	s_clears++;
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
	s_j.scale = s_hold ? 0.02f : TIME_SCALE;  // SetTimeScale(0.4, 8, PlayerClearZone); the test hook all but stops it
	s_j.scaleLeft = s_hold ? 1000.0f : TIME_SCALE_SECS;
	if (zone == 6)
		s_j.zoneT = s_j.simT;
	else {
		// CameraDataItems +0x0c (and +0x28): the car's track percent now (Car +0x7e8).
		s_j.pctFrom = track_percent(c->pos);
		// ChangeCameraMover(0x10): the second place, no lower than the car (FinishMovement raises
		// it as the car comes down) and 1 m over the ground.
		memcpy(s_j.eye, s_j.eye2, sizeof s_j.eye);
		s_j.side = -s_j.side;  // +0x88 changes sign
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

int jumpcam_clears(void) { return s_clears; }

bool jumpcam_crash(const JumpCamCar* c) {
	if (s_j.zone == 6 || s_j.zone == 7 || !c->allowed || c->slider == 0 || !place_camera(c))
		return false;  // retail: CleanUpJumpCam
	request_zone(c, 6);
	dbglog_line("JumpCam: ", "the crash camera (CheckForWildCollision)");
	return s_j.zone == 6;
}

void jumpcam_set_test_hold(bool on) { s_hold = on; }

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
	// Landing ends the zone (after a wild collision: all four down, 0.5 s on).
	const int w = c->wheelsOnGround;
	if ((s_j.zone == 6 || s_j.zone == 7) && !s_hold) {
		if (c->wild ? (w == 4 && s_j.simT - s_j.zoneT > 0.5f) : w > 0)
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
	if (c->wild ? s_j.simT - s_j.zoneT > 3.0f : s_j.landT < s_j.simT) {  // DAT_8026a164
		clear_zone(false);
		request_zone(c, 7);
	}
	return sdt;
}

// TrackCarCameraMover::Update 0x80092fb8 with ChangeCameraMover's CameraDataItems: the eye spline's
// two points are both the placed eye (+0x55c / +0x56c), so the eye stays put. The FOV is the zoom
// spline (+0x338; +0x6c 0: no dolly zoom) at 31 x the car's progress from CameraDataItems +0x0c to
// +0x10 in track percent (Car +0x7e8), clamped to 0..1 (0x800932a4): zone 6's 32 points are all
// g_InitJumpZoom (20 degrees); zone 7's run 20 - 0.25 k (g_JumpZoomAdj), from the car's percent as
// the zone began to zone 6's far point, so the view closes in to 12.25 degrees. The look is the car raised
// 0.2 (+0x84) and moved across by +-0.4 (+0x88), each x the distance x tan(FOV / 2), across along
// (eye - car) x up. The spring (+0x5c / +0x60 0) and the car-space offset (+0x78.. 0) do nothing.
bool jumpcam_view(const float carPos[3], float eye[3], float look[3], uint16_t* fov) {
	if (s_j.zone != 6 && s_j.zone != 7)
		return false;
	memcpy(eye, s_j.eye, sizeof s_j.eye);
	float zoom = 20.0f;  // g_InitJumpZoom r13-0x7a9c
	if (s_j.zone == 7) {
		const float span = s_j.pctTo - s_j.pctFrom;
		float t = span != 0.0f ? (track_percent(carPos) - s_j.pctFrom) / span : 0.0f;
		t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
		zoom -= 0.25f * (t * 31.0f);  // g_JumpZoomAdj r13-0x7a98; DAT_80271614
	}
	*fov = (uint16_t)(zoom * 65536.0f / 360.0f);
	float d[3] = { eye[0] - carPos[0], eye[1] - carPos[1], eye[2] - carPos[2] };
	float dist = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
	if (dist < 1.0f)
		dist = 1.0f;
	const float t = tanf(zoom * 0.5f * 3.14159265f / 180.0f) * dist;
	d[0] /= dist, d[1] /= dist;
	look[0] = carPos[0] + d[1] * s_j.side * t;  // (d x (0, 0, 1)) = (dy, -dx, 0)
	look[1] = carPos[1] - d[0] * s_j.side * t;
	look[2] = carPos[2] + 0.2f * t;
	return true;
}
