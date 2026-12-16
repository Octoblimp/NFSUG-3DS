// drivetarget -- retail's DriveTarget (Speed.elf 0x8005bf50..0x8005e9f0). New for NFSUG-3DS
// (TASKS.md #62); see drivetarget.h. EstimateScore, CalculateMaxSpeed and the
// FillWith/BlendWithCurrentAcceleration helpers (the avoidable / pass code's) are aidriver.c's.
#include "drivetarget.h"

#include <math.h>
#include <string.h>

#include "aiutil.h"

// DriveTarget::DriveTarget 0x8005bf50.
void dt_init(DriveTarget* dt) {
	memset(dt, 0, sizeof *dt);
	for (int i = 0; i < DT_MAX_POINTS; i++)
		dt->route[i] = -1;
	dt->lastToCheck = -1;  // the ctor's Clear
}

static void store(DriveTarget* dt, int i, const float p[3], int route, int point, int line) {
	dt->pts[i][0] = p[0];
	dt->pts[i][1] = p[1];
	dt->pts[i][2] = p[2];
	dt->route[i] = (int8_t)route;
	dt->point[i] = (int16_t)point;
	dt->line[i] = (int8_t)line;
}

// DriveTarget::Clear(Car*, float) 0x8005c1a4.
void dt_clear(DriveTarget* dt, float dist, const DtCar* car) {
	if (dt->count == 0) {
		dt->length = 0.0f;
	} else if (fabsf(dist) <= 0.001f || dist < 0.0f) {
		dt->count = 0;
		dt->length = 0.0f;
	} else {
		int i = 0;
		for (; i < dt->count; i++) {
			const float dx = dt->pts[i][0] - car->pos[0], dy = dt->pts[i][1] - car->pos[1];
			if (car->vel[0] * dx + car->vel[1] * dy > 0.0f)
				break;
		}
		if (i == dt->count) {
			dt->count = 0;
			dt->length = 0.0f;
		} else {
			if (i > 0)
				dt_shift_left(dt, i, false);
			float p[3];
			const int j = dt_interpolate_point(dt, dist, car, p);
			if (j >= 0 && j < dt->count - 1) {
				const int route = dt->route[j], point = dt->point[j], line = dt->line[j];
				dt->count = j + 1;
				dt_add_point(dt, p, route, point, line, false, NULL);
				dt_recalculate_length(dt);
			} else if (j == -1) {
				const int f = dt_get_first_point(dt, car);
				const int route = dt->route[f], point = dt->point[f], line = dt->line[f];
				dt->count = 0;
				dt_add_point(dt, p, route, point, line, false, NULL);
				dt_recalculate_length(dt);
			}
		}
	}
	// +0x194 / +0x198 / +0x19c zeroed: the caches (see drivetarget.h).
	dt->lastToCheck = -1;
	dt->clamped = false;
}

// DriveTarget::InterpolatePoint 0x8005c400.
int dt_interpolate_point(const DriveTarget* dt, float dist, const DtCar* car, float out[3]) {
	const int n = dt->count;
	if (n == 0)
		return -1;
	if (n == 1) {
		const float d[3] = {dt->pts[0][0] - car->pos[0], dt->pts[0][1] - car->pos[1], dt->pts[0][2] - car->pos[2]};
		float u[3];
		ai_normalize3(u, d);
		for (int k = 0; k < 3; k++)
			out[k] = car->pos[k] + u[k] * dist;
		return 0;
	}
	float acc[DT_MAX_POINTS];
	const int f = dt_get_first_point(dt, car);
	acc[f] = ai_dist3(dt->pts[f], car->pos);
	int i = f;
	if (acc[f] < dist) {
		i = f + 1;
		while (i < n) {
			acc[i] = acc[i - 1] + ai_dist3(dt->pts[i], dt->pts[i - 1]);
			if (dist <= acc[i])
				break;
			i++;
		}
	}
	const int last = n - 1;
	if (i > last) {
		const float d[3] = {dt->pts[last][0] - dt->pts[last - 1][0], dt->pts[last][1] - dt->pts[last - 1][1],
		                    dt->pts[last][2] - dt->pts[last - 1][2]};
		float u[3];
		ai_normalize3(u, d);
		const float r = dist - acc[last];
		for (int k = 0; k < 3; k++)
			out[k] = dt->pts[last][k] + u[k] * r;
		return last;
	}
	const float* base;
	float b;
	int ret;
	if (f < i) {
		base = dt->pts[i - 1];
		b = acc[i - 1];
		ret = i - 1;
	} else {
		base = car->pos;
		b = 0.0f;
		ret = -1;
	}
	const float t = (dist - b) / (acc[i] - b);
	for (int k = 0; k < 3; k++)
		out[k] = base[k] + (dt->pts[i][k] - base[k]) * t;
	return ret;
}

// DriveTarget::GetLateralOffset 0x8005c6f4.
float dt_get_lateral_offset(const DriveTarget* dt, const float pos[3]) {
	const int n = dt->count;
	if (n < 1)
		return 0.0f;
	if (n == 1)
		return ai_dist3(pos, dt->pts[0]);
	float a[3], seg[3];
	for (int k = 0; k < 3; k++) {
		a[k] = pos[k] - dt->pts[0][k];
		seg[k] = dt->pts[1][k] - dt->pts[0][k];
	}
	if (a[0] * seg[0] + a[1] * seg[1] + a[2] * seg[2] > 0.0f && n > 2) {
		int i = 2;
		while (i < n) {
			float q[3], s[3];
			for (int k = 0; k < 3; k++) {
				q[k] = pos[k] - dt->pts[i - 1][k];
				s[k] = dt->pts[i][k] - dt->pts[i - 1][k];
			}
			if (!(q[0] * s[0] + q[1] * s[1] + q[2] * s[2] > 0.0f))
				break;
			memcpy(a, q, sizeof a);
			memcpy(seg, s, sizeof seg);
			i++;
		}
	}
	// seg x (0, 0, 1) = (seg.y, -seg.x, 0): to the right of the segment.
	const float c[3] = {seg[1], -seg[0], 0.0f};
	float nrm[3];
	ai_normalize3(nrm, c);
	return nrm[0] * a[0] + nrm[1] * a[1] + nrm[2] * a[2];
}

// DriveTarget::AddPointToTarget(bVector3*, s8, short, s8, bool, Car*) 0x8005caa0.
bool dt_add_point(DriveTarget* dt, const float p[3], int route, int point, int line, bool checkSpacing,
                  const DtCar* car) {
	const int n = dt->count;
	if (n >= DT_MAX_POINTS)
		return false;
	bool ok = true;
	if (n < 1) {
		if (car) {
			const float d = ai_dist2(p, car->pos);
			ok = 1.0f <= d && (dt_is_point_ahead_of_car(car, 0.0f, p) || 20.0f < d);
		}
	} else {
		const float* last = dt->pts[n - 1];
		const float d = ai_dist2(p, last);
		ok = 1.0f <= d;
		if (checkSpacing) {
			if (!ok)
				return ok;
			if (d < 20.0f) {
				const float* prev = NULL;
				if (n < 2) {
					if (car)
						prev = car->pos;
				} else {
					prev = dt->pts[n - 2];
				}
				if (prev)
					ok = 0.0f <= (last[0] - prev[0]) * (p[0] - last[0]) + (last[1] - prev[1]) * (p[1] - last[1]);
			}
		}
	}
	if (ok) {
		store(dt, n, p, route, point, line);
		if (n > 0)
			dt->length = dt->length + ai_dist3(p, dt->pts[n - 1]);
		dt->count = n + 1;
	}
	return ok;
}

// DriveTarget::GetFirstPoint(float, bVector2*, bVector2*) 0x8005ceb4 (via 0x8005cdf4).
int dt_get_first_point(const DriveTarget* dt, const DtCar* car) {
	if (dt->count < 1)
		return 0;
	float vn[2];
	ai_normalize2(vn, car->vel);
	for (int i = 0; i < dt->count; i++) {
		const float d[2] = {dt->pts[i][0] - car->pos[0], dt->pts[i][1] - car->pos[1]};
		float u[2];
		ai_normalize2(u, d);
		if (0.0f < u[0] * vn[0] + u[1] * vn[1] && 16.0f < d[0] * d[0] + d[1] * d[1])  // r13 - 0x5994
			return i;
	}
	return dt->count - 1;
}

// DriveTarget::GetPoint 0x8005d00c.
void dt_get_point(const DriveTarget* dt, float t, float out[3]) {
	if (t - 0.0f < 0.0f)
		t = 0.0f;
	const float top = (float)(dt->count - 1);
	if (top - t < 0.0f)
		t = top;
	float fl = (float)(int)t;
	if (t < fl)
		fl = fl - 1.0f;
	const int i = (int)fl;
	if (t == fl) {
		memcpy(out, dt->pts[i], 3 * sizeof(float));
	} else {
		const float u = 1.0f - (t - fl);
		const float f = t - fl;
		for (int k = 0; k < 3; k++)
			out[k] = dt->pts[i][k] * u + dt->pts[i + 1][k] * f;  // bScaleAdd
	}
}

// DriveTarget::Resample 0x8005d158.
void dt_resample(DriveTarget* dt) {
	const int n = dt->count;
	if (n <= 2)
		return;
	const float step = 1.0f / (float)(n - 1);
	float graph[DT_MAX_POINTS][2];
	float total = 0.0f;
	for (int i = 0; i < n; i++) {
		if (i > 0)
			total = total + ai_dist3(dt->pts[i], dt->pts[i - 1]);
		graph[i][0] = total;
		graph[i][1] = (float)i;
	}
	float out[DT_MAX_POINTS][3];
	for (int i = 0; i < n; i++)
		dt_get_point(dt, ai_graph_value((const float (*)[2])graph, n, step * total * (float)i), out[i]);
	for (int i = 0; i < n; i++)
		memcpy(dt->pts[i], out[i], sizeof out[i]);
	dt->length = total;
}

// DriveTarget::ShiftLeft 0x8005e804.
void dt_shift_left(DriveTarget* dt, int n, bool recalc) {
	if (!(n < dt->count))
		return;
	for (int i = 0; i < dt->count - n; i++) {
		memcpy(dt->pts[i], dt->pts[i + n], sizeof dt->pts[i]);
		dt->route[i] = dt->route[i + n];
		dt->point[i] = dt->point[i + n];
		dt->line[i] = dt->line[i + n];
	}
	dt->count -= n;
	if (recalc)
		dt_recalculate_length(dt);
}

// DriveTarget::SetPoint 0x8005e8e8.
void dt_set_point(DriveTarget* dt, int i, const float p[3], int route, int point, int line) {
	if (i < 0 || i >= dt->count)
		return;
	store(dt, i, p, route, point, line);
	dt_recalculate_length(dt);
}

// DriveTarget::RecalculateLength 0x8005e978.
void dt_recalculate_length(DriveTarget* dt) {
	float l = 0.0f;
	for (int i = 1; i < dt->count; i++)
		l = l + ai_dist3(dt->pts[i], dt->pts[i - 1]);
	dt->length = l;
}

// IsPointAheadOfCar(bVector2*, Car*, float) 0x800581d0.
bool dt_is_point_ahead_of_car(const DtCar* car, float thresh, const float p[3]) {
	float d[2] = {p[0] - car->pos[0], p[1] - car->pos[1]};
	float v[2] = {car->vel[0], car->vel[1]};
	if (car->speed < 1.0f) {  // DAT_8026dd30
		v[0] = car->fwd[0];
		v[1] = car->fwd[1];
	}
	ai_normalize2(v, v);
	ai_normalize2(d, d);
	return thresh < v[0] * d[0] + v[1] * d[1];
}
