/* NFSUG-3DS host test for `3DS Files/source/drivecam.c`: retail's DriveCameraMover driven by a
 * synthetic car (no physics) through four cases -- standing, a launch to and cruise at 30 m/s in a
 * straight line, a steady turn, a hard stop -- printing each second where the eye sits relative to
 * the car, in car space (+x ahead, +y left, +z up).
 *
 * The CameraInfo is a GOLF-like one built here (GLOBALB.BUN's 0x34600 record +0xb50 holds the real
 * ones). The topology is a flat ground plane (two triangles at z = 0, its TopoCoord filled by hand
 * so SetInterestBBox keeps it), and each case is run again with none to show what changes.
 *
 * build (msys2 gcc, from the repo root):
 *   gcc -O2 -Itools/src/host -I"3DS Files/source" tools/src/drivecam_test.c \
 *     "3DS Files/source/drivecam.c" "3DS Files/source/topology.c" -lm -o drivecam_test
 * run:
 *   drivecam_test
 */
#include "drivecam.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define PI 3.14159265358979f
#define HZ 60

// CameraInfo: s32 count (+0), split-screen count (+4), the POVs at +0x10 (split screen +0x60).
static uint8_t s_info[0xb0];

static void put_pov(int i, int16_t type, uint16_t angle, float fwd, float height, float lat) {
	uint8_t* p = s_info + 0x10 + i * 0x10;
	memcpy(p, &type, 2);
	memcpy(p + 2, &angle, 2);
	memcpy(p + 4, &fwd, 4);
	memcpy(p + 8, &height, 4);
	memcpy(p + 0xc, &lat, 4);
}

static void build_info(void) {
	const int32_t n = 5;
	memcpy(s_info, &n, 4);
	memcpy(s_info + 4, &n, 4);
	// The GOLF's (CarTypeInfo +0xb50) view-mode-1 POVs.
	put_pov(0, 0, 0, -5.8f, 1.9f, 0.0f);
	put_pov(1, 1, 0, -4.7f, 1.9f, 0.0f);
	put_pov(2, 2, 500, 0.716f, 0.79f, 0.0f);
	put_pov(3, 3, 0, -0.195f, 0.805f, -0.44f);
	put_pov(4, 4, 3040, -5.8f, 3.45f, 0.0f);
	for (int i = 0; i < 5; i++)
		memcpy(s_info + 0x60 + i * 0x10, s_info + 0x10 + i * 0x10, 0x10);
}

static void flat_tri(TrackPolygon* t, float x0, float y0, float x1, float y1, float x2, float y2) {
	memset(t, 0, sizeof(*t));
	const float v[3][2] = { { x0, y0 }, { x1, y1 }, { x2, y2 } };
	t->bbMin[0] = t->bbMax[0] = x0;
	t->bbMin[1] = t->bbMax[1] = y0;
	for (int k = 0; k < 3; k++) {
		t->v[k][0] = v[k][0];
		t->v[k][1] = v[k][1];
		t->v[k][2] = 0.0f;
		for (int e = 0; e < 2; e++) {
			if (v[k][e] < t->bbMin[e])
				t->bbMin[e] = v[k][e];
			if (v[k][e] > t->bbMax[e])
				t->bbMax[e] = v[k][e];
		}
	}
	t->n[2] = 1.0f;  // counter-clockwise seen from above
	t->d = 0.0f;
	t->nverts = 3;
	t->flags = 0;
	t->terrain = 1;
}

// A wall across x = wx (normal +x, towards a car ahead of it), flag 2 (a wall) and terrain 1.
static void wall_tri(TrackPolygon* t, const float a[3], const float b[3], const float c[3]) {
	memset(t, 0, sizeof(*t));
	memcpy(t->v[0], a, 12);
	memcpy(t->v[1], b, 12);
	memcpy(t->v[2], c, 12);
	t->bbMin[0] = t->bbMax[0] = a[0];
	t->bbMin[1] = fminf(a[1], fminf(b[1], c[1]));
	t->bbMax[1] = fmaxf(a[1], fmaxf(b[1], c[1]));
	t->n[0] = 1.0f;
	t->d = a[0];
	t->nverts = 3;
	t->flags = 2;
	t->terrain = 1;
}

static void add_wall(TopoCoord* c, float wx) {
	const float v0[3] = { wx, -50, -10 }, v1[3] = { wx, 50, -10 }, v2[3] = { wx, 50, 50 }, v3[3] = { wx, -50, 50 };
	wall_tri(&c->poly[c->n], v0, v1, v2);
	wall_tri(&c->poly[c->n + 1], v0, v2, v3);
	c->order[c->n] = c->n;
	c->order[c->n + 1] = c->n + 1;
	c->n += 2;
	c->nFlag2 += 2;
}

// A hand-filled TopologyCoordinate whose out box covers everything, so SetInterestBBox keeps its list.
static void flat_ground(TopoCoord* c) {
	const float R = 100000.0f;
	flat_tri(&c->poly[0], -R, -R, R, -R, R, R);
	flat_tri(&c->poly[1], -R, -R, R, R, -R, R);
	c->order[0] = 0;
	c->order[1] = 1;
	c->n = c->nRoad = 2;
	c->nFlag2 = c->nFlag8 = 0;
	c->cached = -1;
	c->inMin[0] = c->inMin[1] = c->outMin[0] = c->outMin[1] = -1e6f;
	c->inMax[0] = c->inMax[1] = c->outMax[0] = c->outMax[1] = 1e6f;
}

// The synthetic car: a point moving on the ground with a heading (radians) and a slip angle (the
// velocity's direction is heading - slip).
typedef struct {
	float x, y, heading, slip, speed, accelFwd, yawRate;
} Sim;

static void car_from_sim(DriveCamCar* car, const Sim* s, float latAccel) {
	memset(car, 0, sizeof(*car));
	const float c = cosf(s->heading), sn = sinf(s->heading);
	car->pos[0] = s->x;
	car->pos[1] = s->y;
	car->pos[2] = 0.5f;  // the body's centre, half a metre over the road
	memcpy(car->target, car->pos, sizeof(car->pos));
	const float vd = s->heading - s->slip;
	car->vel[0] = cosf(vd) * s->speed;
	car->vel[1] = sinf(vd) * s->speed;
	// World acceleration: along the nose, plus the turn's pull to the left.
	car->accel[0] = c * s->accelFwd - sn * latAccel;
	car->accel[1] = sn * s->accelFwd + c * latAccel;
	car->mat[0][0] = c;  // forward
	car->mat[0][1] = sn;
	car->mat[1][0] = -sn;  // left
	car->mat[1][1] = c;
	car->mat[2][2] = 1.0f;  // up
	car->mat[3][3] = 1.0f;  // row 3 (0, 0, 0, 1): see DriveCamCar.mat
	float h = s->heading / (2.0f * PI);
	h -= floorf(h);
	car->heading = (uint16_t)(int)(h * 65536.0f);
	car->wheelsOnGround = 4;
	car->speed = s->speed;
	car->driverMode = 0;
	car->bbMin[0] = -2.0f;
	car->bbMin[1] = -0.85f;
	car->bbMin[2] = 0.0f;
	car->bbMax[0] = 2.1f;
	car->bbMax[1] = 0.85f;
	car->bbMax[2] = 1.45f;
}

static void car_space(const DriveCamCar* car, const float p[3], float out[3]) {
	const float d[3] = { p[0] - car->pos[0], p[1] - car->pos[1], p[2] - car->pos[2] };
	for (int r = 0; r < 3; r++)
		out[r] = d[0] * car->mat[r][0] + d[1] * car->mat[r][1] + d[2] * car->mat[r][2];
}

enum { STAND, STRAIGHT, TURN, STOP, NCASES };
static DriveCam s_cam;
static float s_wall = 0.0f;  // a wall this far behind the start (0: none)
static const char* const k_names[NCASES] = { "standing", "straight (launch to 30 m/s, cruise)", "steady turn",
                                             "hard stop" };

// Runs one case; prints a line a second when `print`, and returns the largest eye difference
// against `ref` (the same case's eyes from an earlier run), storing its own eyes in `out`.
#define MAXS 12
static float run_case(int which, bool ground, bool print, int pov, float out[MAXS][3], const float ref[MAXS][3],
                      float standVel) {
	Sim s = { 0 };
	int secs = 6;
	switch (which) {
	case STAND:
		s.speed = standVel;
		secs = 4;
		break;
	case STRAIGHT:
		s.speed = 0.0f;
		secs = 10;
		break;
	case TURN:
		s.speed = 30.0f;
		s.yawRate = 0.5f;          // 60 m radius
		s.slip = 3.0f * PI / 180;  // the nose 3 degrees inside the velocity
		secs = 6;
		break;
	case STOP:
		s.speed = 30.0f;
		secs = 6;
		break;
	}
	DriveCamCar car;
	car_from_sim(&car, &s, 0.0f);
	DriveCam* const cam = &s_cam;
	drivecam_init(cam, s_info, pov, &car);
	if (ground)
		flat_ground(&cam->coord);
	if (ground && s_wall)
		add_wall(&cam->coord, -s_wall);
	const float dt = 1.0f / HZ;
	float worst = 0.0f;
	for (int f = 1; f <= secs * HZ; f++) {
		const float t = f * dt;
		float lat = 0.0f;
		bool lookBack = false;
		switch (which) {
		case STRAIGHT:
			s.accelFwd = s.speed < 30.0f ? 6.0f : 0.0f;
			lookBack = t > 8.0f && t <= 9.0f;
			break;
		case TURN:
			lat = s.speed * s.yawRate;
			break;
		case STOP:
			s.accelFwd = s.speed > 0.0f ? -9.0f : 0.0f;
			break;
		default:
			break;
		}
		s.speed += s.accelFwd * dt;
		if (which == STRAIGHT && s.speed > 30.0f)
			s.speed = 30.0f;
		if (which == STOP && s.speed < 0.0f) {
			s.speed = 0.0f;
			s.accelFwd = 0.0f;
		}
		s.heading += s.yawRate * dt;
		const float vd = s.heading - s.slip;
		s.x += cosf(vd) * s.speed * dt;
		s.y += sinf(vd) * s.speed * dt;
		car_from_sim(&car, &s, lat);
		drivecam_update(cam, &car, dt, lookBack);
		if (f % HZ)
			continue;
		const int sec = f / HZ;
		float eye[3], at[3], up[3], e[3];
		drivecam_look(cam, eye, at, up);
		car_space(&car, eye, e);
		if (out)
			memcpy(out[sec - 1], e, sizeof(e));
		if (ref)
			for (int k = 0; k < 3; k++) {
				const float d = fabsf(e[k] - ref[sec - 1][k]);
				if (!(d <= worst))
					worst = d;
			}
		if (print) {
			float ad[3], a[3];
			for (int k = 0; k < 3; k++)
				ad[k] = at[k] - eye[k] + car.pos[k];
			car_space(&car, ad, a);
			printf("  t %2d s  speed %5.1f  eye (%7.3f %7.3f %6.3f)  look (%6.3f %6.3f %6.3f)  lag %6.3f/%6.3f%s\n", sec,
			       s.speed, e[0], e[1], e[2], a[0], a[1], a[2], cam->lag, cam->lagTarget, lookBack ? "  [look back]" : "");
		}
	}
	return worst;
}

int main(void) {
	build_info();
	static float eyes[NCASES][MAXS][3];
	printf("DriveCameraMover, GOLF POV 0 (far: 5.8 back, 1.9 up), 60 Hz, flat ground; eye and look direction in car "
	       "space (+x ahead, +y left, +z up)\n");
	for (int c = 0; c < NCASES; c++) {
		printf("%s%s\n", k_names[c], c == STAND ? " (velocity exactly 0)" : "");
		run_case(c, true, true, 0, eyes[c], NULL, 0.0f);
	}
	printf("standing, velocity 1e-4 m/s along the nose\n");
	run_case(STAND, true, true, 0, NULL, NULL, 1e-4f);
	printf("no topology (empty TopoCoord): largest eye difference from the flat-ground runs\n");
	for (int c = 0; c < NCASES; c++)
		printf("  %-36s %.6f m\n", k_names[c], run_case(c, false, false, 0, NULL, eyes[c], 0.0f));
	printf("standing (velocity 1e-4) with a wall 4 m behind the car (flag 2: MinDistToWall 0.7)\n");
	s_wall = 4.0f;
	run_case(STAND, true, true, 0, NULL, NULL, 1e-4f);
	s_wall = 0.0f;
	printf("the other POVs, at 2 s of the straight case (eye in car space, fov, near, car hidden, dash)\n");
	for (int p = 1; p < 5; p++) {
		float e[MAXS][3];
		run_case(STRAIGHT, true, false, p, e, NULL, 0.0f);
		// The car still heads along +x at the end, so world directions are car-space ones.
		float eye[3], at[3], up[3];
		drivecam_look(&s_cam, eye, at, up);
		printf("  POV %d  eye (%7.3f %7.3f %6.3f)  look (%6.3f %6.3f %6.3f)  up (%6.3f %6.3f %6.3f)  fov 0x%04x  near %.1f"
		       "  car hidden %d  dash %d\n",
		       p, e[1][0], e[1][1], e[1][2], at[0] - eye[0], at[1] - eye[1], at[2] - eye[2], up[0], up[1], up[2],
		       drivecam_fov(&s_cam), s_cam.nearZ, s_cam.carNotToRender, s_cam.renderDash);
	}
	return 0;
}
