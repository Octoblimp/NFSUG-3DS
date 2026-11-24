/* NFSUG-3DS host test for `3DS Files/source/carsim.c` (TASKS.md #61): a stock UG1 car from
 * GLOBALB (ri_set_defaults -> ri_build_cpi) on race 1001's TopologyTree at the grid's forward
 * slot 0. It settles the car, runs 10 s of full throttle (mph, RPM and gear each second, against
 * the garage ratings and the CarPhysicsInfo's own drag-limited top speed), brakes to a stop,
 * steers, and checks the state for NaNs throughout.
 *
 * build (msys2 gcc, from the repo root):
 *   gcc -O2 -Wall -ffp-contract=off -Itools/src/host -I"3DS Files/source" tools/src/carsim_test.c \
 *     "3DS Files/source/carsim.c" "3DS Files/source/topology.c" "3DS Files/source/rideinfo.c" \
 *     "3DS Files/source/carparts.c" "3DS Files/source/jdlz.c" -lm -o carsim_test
 * run:
 *   carsim_test ["PC Files" [CARNAME]]
 */
#include "carparts.h"
#include "carsim.h"
#include "jdlz.h"
#include "rideinfo.h"
#include "topology.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void dbglog_line(const char* tag, const char* line) {
	printf("%s%s\n", tag, line);
}

static u8* load_lzc(const char* path, u32* len) {
	FILE* f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	const long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	u8* d = (u8*)malloc((size_t)n);
	if (!d || fread(d, 1, (size_t)n, f) != (size_t)n) {
		fclose(f);
		free(d);
		return NULL;
	}
	fclose(f);
	u8* out = NULL;
	u32 outLen = 0, used = 0;
	const bool ok = jdlz_decompress(d, (size_t)n, 0, &out, &outLen, &used);
	free(d);
	if (!ok)
		return NULL;
	*len = outLen;
	return out;
}

static s32 rd32(const u8* p) {
	s32 v;
	memcpy(&v, p, 4);
	return v;
}

static float rdf(const u8* p) {
	float v;
	memcpy(&v, p, 4);
	return v;
}

// ---- the probe: topology.c's GetElevation under the suspension mount

static TopoCoord s_coord;
static int s_probes, s_misses;
static float s_lastZ, s_firstMiss[3];

// Test only: where TRACKB has no road (the car ran straight off the course), the probe answers
// a level plane at the last road height, so the timed runs can go on; the count is printed.
static bool probe(void* user, const float p[3], CarSimGround* out) {
	TopoCoord* tc = (TopoCoord*)user;
	bool hit = false;
	out->z = topo_get_elevation(tc, p, &out->terrain, out->n, &hit);
	s_probes++;
	if (hit) {
		s_lastZ = out->z;
	} else {
		if (!s_misses++)
			memcpy(s_firstMiss, p, sizeof s_firstMiss);
		out->z = s_lastZ;
		out->n[0] = out->n[1] = 0.0f;
		out->n[2] = 1.0f;
		out->terrain = 1;
	}
	out->hit = true;
	return true;
}

// ---- checks

static int s_nan;

static bool finite3(const float* v, int n) {
	for (int i = 0; i < n; i++)
		if (!isfinite(v[i]))
			return false;
	return true;
}

static void check_nan(const CarSim* c, const char* where) {
	bool ok = finite3(c->pos, 3) && finite3(&c->R[0][0], 9) && finite3(c->P, 3) && finite3(c->L, 3) &&
	          isfinite(c->engW) && isfinite(c->clutch);
	for (int i = 0; i < 4; i++)
		ok = ok && isfinite(c->wheel[i].w) && isfinite(c->susp[i].x) && finite3(c->wheel[i].F, 3);
	if (!ok && s_nan++ < 5)
		printf("  NaN / inf in the state %s\n", where);
}

static void step(CarSim* c, const CarSimInput* in, float t, const char* where) {
	const float dt = 1.0f / 60.0f;
	for (float e = 0.0f; e < t - 1e-4f; e += dt) {
		carsim_update(c, in, probe, &s_coord, dt);
		check_nan(c, where);
	}
}

static void print_state(const CarSim* c, const char* tag) {
	printf("  %-8s z %8.3f  up.z %.4f  fwd %7.2f mph  rpm %6.0f  gear %d  wheels %d  comp %+.3f %+.3f "
	       "%+.3f %+.3f  damp %d\n",
	       tag, c->pos[2], c->R[2][2], c->fwd * 2.237f, carsim_rpm(c), carsim_gear(c), c->wheelsDown,
	       carsim_wheel_compression(c, 0), carsim_wheel_compression(c, 1), carsim_wheel_compression(c, 2),
	       carsim_wheel_compression(c, 3), c->damping);
}

// The CarPhysicsInfo's own top speed: where the best gear's wheel force (full torque, no clutch
// or tyre losses) meets the drag Cd v^2 the sim applies at full throttle.
static float theoretical_top(const u8* cpi, float* topGearOut) {
	const float split = rdf(cpi + 0x1c0);
	const float radius = (1.0f - split) * rdf(cpi + 0x20) + split * rdf(cpi + 0x80);
	const float fd = (1.0f - split) * rdf(cpi + 0x1b8) + split * rdf(cpi + 0x1bc);
	const float idle = rdf(cpi + 0x1f0), red = rdf(cpi + 0x1f4), mx = rdf(cpi + 0x1f8);
	const float cd = rdf(cpi + 0x260);
	const int n = rd32(cpi + 0x1c8);
	float top = 0.0f;
	for (float v = 1.0f; v < 150.0f; v += 0.1f) {
		float best = 0.0f;
		int bg = 0;
		for (int g = 2; g <= n + 1 && g < 8; g++) {
			const float r = rdf(cpi + 0x1d0 + 4 * g);
			const float rpm = v / radius * fd * r * 9.5493f;
			if (rpm > red)
				continue;
			float x = (rpm - idle) / (mx - idle) * 8.0f;
			if (x < 0.0f)
				x = 0.0f;
			const int i = (int)x;
			const float tq = i >= 8 ? rdf(cpi + 0x220) : rdf(cpi + 0x200 + 4 * i) * (1 - (x - i)) + rdf(cpi + 0x204 + 4 * i) * (x - i);
			const float f = tq * r * fd / radius;
			if (f > best) {
				best = f;
				bg = g;
			}
		}
		if (best < cd * v * v)
			break;
		top = v;
		*topGearOut = (float)bg;
	}
	return top;
}

int main(int argc, char** argv) {
	const char* pc = argc > 1 ? argv[1] : "PC Files";
	const char* want = argc > 2 ? argv[2] : NULL;
	char p[512];
	u32 gbLen = 0, tbLen = 0;
	snprintf(p, sizeof p, "%s/Global/GlobalB.lzc", pc);
	u8* gb = load_lzc(p, &gbLen);
	if (!gb || !cp_init(gb, gbLen)) {
		fprintf(stderr, "GLOBALB or its car parts missing\n");
		return 1;
	}
	ri_check_physics_extrema(gb, gbLen);
	const u8* cti = NULL;
	int type = -1;
	for (int t = 0; t < 128 && !cti; t++) {
		const u8* r = cp_car_type_info_at(gb, gbLen, t);
		if (!r || !r[0x40] || rd32(r + 0xc54) != 0)
			continue;
		if (want && strcmp((const char*)r, want) != 0)
			continue;
		cti = r;
		type = t;
	}
	if (!cti) {
		fprintf(stderr, "no player car %s\n", want ? want : "");
		return 1;
	}
	static u8 cfg[CP_CONFIG_SIZE];
	if (!ri_set_defaults(gb, gbLen, cfg, type, 0)) {
		fprintf(stderr, "SetDefaults failed\n");
		return 1;
	}
	u8 spec[RI_SPEC_SIZE], cpi[0x2b0];
	memcpy(spec, cfg + 0x2e0, RI_SPEC_SIZE);
	s8 cls = 0;
	ri_build_cpi(cti, spec, cpi, &cls);
	float ra, rt, rhd;
	ri_ratings(cti, cfg + 0x2e0, &ra, &rt, &rhd);
	float topGear = 0.0f;
	const float top = theoretical_top(cpi, &topGear);
	printf("car %s (type %d, class %d): mass %.3f t, %d gears, split %.2f, idle %.0f red %.0f max %.0f, "
	       "Cd %.5f, governor %.1f\n",
	       (const char*)cti, type, cls, rdf(cpi + 0x110), rd32(cpi + 0x1c8), rdf(cpi + 0x1c0),
	       rdf(cpi + 0x1f0), rdf(cpi + 0x1f4), rdf(cpi + 0x1f8), rdf(cpi + 0x260), rdf(cpi + 0x290));
	printf("  tyres front: MaxSlip %.4f MaxLoad %.3f ForceScale %.3f Static %.3f Dynamic %.3f\n", rdf(cpi + 0xd0),
	       rdf(cpi + 0xd4), rdf(cpi + 0xd8), rdf(cpi + 0xdc), rdf(cpi + 0xe0));
	printf("  garage ratings: accel %.3f  top speed %.3f  handling %.3f; drag-limited top speed %.1f mph "
	       "(gear %d)\n",
	       ra, rt, rhd, top * 2.237f, (int)topGear);

	snprintf(p, sizeof p, "%s/Tracks/TRACKB1001.lzc", pc);
	u8* tb = load_lzc(p, &tbLen);
	if (!tb || !topo_load(tb, tbLen)) {
		fprintf(stderr, "TRACKB1001 or its topology missing\n");
		return 1;
	}
	topo_coord_init(&s_coord);

	static CarSim car;
	CarSim* c = &car;
	carsim_init(c, cpi, cti);
	carsim_set_car_class(c, cls);
	// Race 1001's forward slot 0.
	const float g0[3] = {1685.4f, -456.4f, 64.5f};
	const float road = topo_get_elevation(&s_coord, g0, NULL, NULL, NULL);
	s_lastZ = road;
	const float rh = carsim_rest_height(c);
	const float start[3] = {g0[0], g0[1], road + rh};
	printf("road %.3f at the slot; rest height %.3f (wheel radius %.3f, mount %.3f below the CG)\n", road, rh,
	       c->wheel[0].radius, c->info.cg[2] - c->wheel[0].pos[2]);

	CarSimInput in;
	memset(&in, 0, sizeof in);

	// 1. Settle: dropped from 0.3 m over its rest height as a car in the air (CarState's wheel
	// count 0, so DampingSuitability lets gravity act until the car is at rest on its springs).
	printf("settle: dropped from 0.3 m, no input:\n");
	const float drop[3] = {start[0], start[1], start[2] + 0.3f};
	carsim_place(c, drop, 3112);
	c->wheelsDown = 0;
	for (int i = 0; i < 6; i++) {
		step(c, &in, 0.25f, "settling");
		char tag[16];
		snprintf(tag, sizeof tag, "t %.2f", 0.25f * (i + 1));
		print_state(c, tag);
	}
	float tgt[3];
	carsim_target(c, tgt);
	printf("  rest: CG %.3f m over the road (rest height %.3f), car origin %.3f, drift %.4f m, damping %d\n",
	       c->pos[2] - road, rh, tgt[2] - road, hypotf(c->pos[0] - start[0], c->pos[1] - start[1]), c->damping);
	carsim_place(c, start, 3112);

	// 2. Full throttle, 10 s.
	printf("full throttle:\n");
	in.throttle = 1.0f;
	float t60 = -1.0f, t = 0.0f;
	for (int s = 1; s <= 10; s++) {
		for (int f = 0; f < 60; f++) {
			carsim_update(c, &in, probe, &s_coord, 1.0f / 60.0f);
			check_nan(c, "under throttle");
			t += 1.0f / 60.0f;
			if (t60 < 0.0f && c->fwd * 2.237f >= 60.0f)
				t60 = t;
		}
		char tag[16];
		snprintf(tag, sizeof tag, "t %2d s", s);
		print_state(c, tag);
	}
	printf("  0-60 mph %.2f s; %.1f mph after 10 s; odometer %.1f m\n", t60, c->fwd * 2.237f, carsim_odometer(c));
	if (s_misses)
		printf("  off TRACKB's road from (%.1f, %.1f): %d of %d probes answered by the level plane\n",
		       s_firstMiss[0], s_firstMiss[1], s_misses, s_probes);

	// 3. Brake to a stop.
	printf("brake:\n");
	in.throttle = 0.0f;
	in.brake = 1.0f;
	const float od0 = carsim_odometer(c), v0 = c->fwd * 2.237f;
	float tb2 = 0.0f;
	while (c->fwd > 0.3f && tb2 < 20.0f) {
		carsim_update(c, &in, probe, &s_coord, 1.0f / 60.0f);
		check_nan(c, "braking");
		tb2 += 1.0f / 60.0f;
	}
	printf("  %.1f mph to %.2f mph in %.2f s over %.1f m\n", v0, c->fwd * 2.237f, tb2, carsim_odometer(c) - od0);
	in.brake = 0.0f;
	step(c, &in, 1.0f, "stopped");
	print_state(c, "stopped");
	// Holding the brake at a standstill is reverse (DoThrottleBrakeReverse); throttle again
	// brings first back.
	in.brake = 1.0f;
	step(c, &in, 3.0f, "reversing");
	print_state(c, "reverse");
	in.brake = 0.0f;
	in.throttle = 1.0f;
	step(c, &in, 2.0f, "forward again");
	print_state(c, "forward");
	in.throttle = 0.0f;

	// 4. Steering: from the slot again, up to ~40 mph, then full left for 2 s.
	printf("steer:\n");
	carsim_place(c, start, 3112);
	in.throttle = 1.0f;
	while (c->fwd * 2.237f < 40.0f && t < 100.0f) {
		carsim_update(c, &in, probe, &s_coord, 1.0f / 60.0f);
		check_nan(c, "steer run-up");
		t += 1.0f / 60.0f;
	}
	in.throttle = 0.5f;
	in.steer = 1.0f;
	const u16 h0 = carsim_heading(c);
	for (int k = 1; k <= 4; k++) {
		step(c, &in, 0.5f, "steering");
		const float dh = (float)(s16)(u16)(carsim_heading(c) - h0) * 360.0f / 65536.0f;
		printf("  t %.1f s: heading %+7.2f deg, wheel steer %.2f / %.2f deg, %.1f mph, yaw rate %+.3f rad/s\n",
		       0.5f * k, dh, carsim_wheel_steer(c, 0) * 57.2958f, carsim_wheel_steer(c, 1) * 57.2958f,
		       c->fwd * 2.237f, c->w[2]);
	}
	in.steer = -1.0f;
	step(c, &in, 1.0f, "steering right");
	printf("  then right 1 s: heading %+7.2f deg from the start of the turn\n",
	       (float)(s16)(u16)(carsim_heading(c) - h0) * 360.0f / 65536.0f);

	// 5. Resets (Car::ResetCore with PutFlatOnTrack): back to the slot, given z 0 (the reset
	// works z out from the four wheels' ground), at the reset zones' 8 m/s and at 0, then 2 s
	// of coasting from each.
	printf("reset:\n");
	in.throttle = 0.0f;
	in.steer = 0.0f;
	const float speeds[2] = {8.0f, 0.0f};
	for (int k = 0; k < 2; k++) {
		const float at[3] = {g0[0], g0[1], 0.0f};
		carsim_reset(c, at, 3112, speeds[k], probe, &s_coord);
		check_nan(c, "reset");
		printf("  to the slot at %.0f m/s: CG %.3f over the road (rest height %.3f), fwd %.2f m/s, heading %u, "
		       "up.z %.4f\n",
		       speeds[k], c->pos[2] - road, rh, c->fwd, carsim_heading(c), c->R[2][2]);
		step(c, &in, 2.0f, "after a reset");
		print_state(c, "  +2 s");
	}

	printf("%s: %d NaN states\n", s_nan ? "FAIL" : "ok", s_nan);
	return s_nan ? 1 : 0;
}
