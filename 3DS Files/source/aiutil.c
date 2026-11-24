// aiutil -- Table, Graph, Average, PidError and the angle / vector helpers of the AI drivers
// (Speed.elf). New for NFSUG-3DS (TASKS.md #62); see aiutil.h.
#include "aiutil.h"

#include <math.h>
#include <string.h>

// TableBase::SetMinMax 0x8025e494 (min +4, max +8, then CalcIndexMultiplier 0x8025ee8c).
void ai_table_init(AiTable* t, const float* data, int n, float min, float max) {
	t->n = n;
	t->min = min;
	t->max = max;
	t->mult = (float)(n - 1) / (max - min);
	t->data = data;
}

// Table::GetValue 0x8018fc7c.
float ai_table_value(const AiTable* t, float x) {
	const float f = t->mult * (x - t->min);
	const int i = (int)f;
	if (i < 0)
		return t->data[0];
	if (i < t->n - 1) {
		float fl = (float)i;
		if (f < fl)
			fl -= 1.0f;
		const float u = f - fl;
		return (1.0f - u) * t->data[i] + u * t->data[i + 1];
	}
	return t->data[t->n - 1];
}

// Graph::GetValue 0x8018fd78.
float ai_graph_value(const float (*pts)[2], int n, float x) {
	if (n > 1) {
		if (x <= pts[0][0])
			return pts[0][1];
		if (pts[n - 1][0] <= x)
			return pts[n - 1][1];
		for (int i = 0; i < n - 1; i++) {
			const float x0 = pts[i][0];
			if (x0 <= x && x < pts[i + 1][0]) {
				const float dx = pts[i + 1][0] - x0;
				const float y0 = pts[i][1];
				if (fabsf(dx) > 1e-6f)  // DAT_80286fc8
					return ((x - x0) / dx) * (pts[i + 1][1] - y0) + y0;
				return (pts[i + 1][1] - y0) * 0.5f + y0;
			}
		}
	}
	return pts[0][1];
}

// Average::Average(int) 0x80190064 (AverageBase(4, n)): sum and average 0, the data zeroed.
void ai_average_init(AiAverage* a, int n) {
	memset(a, 0, sizeof *a);
	if (n > AI_AVERAGE_MAX)
		n = AI_AVERAGE_MAX;  // PORT: retail news the array; the AI's windows are 4, 5 and 10
	a->n = (uint8_t)n;
}

// Average::Record 0x801901ec.
void ai_average_record(AiAverage* a, float v) {
	if (a->count < a->n)
		a->count++;
	a->sum = a->sum + v;
	a->sum = a->sum - a->data[a->idx];
	a->data[a->idx] = v;
	a->idx++;
	a->avg = a->sum / (float)a->count;
	if (a->n <= a->idx)
		a->idx = 0;
}

// Average::Reset 0x80190290: every slot v, the count 0, the sum v x n (the average is kept).
void ai_average_reset(AiAverage* a, float v) {
	for (int i = 0; i < a->n; i++)
		a->data[i] = v;
	a->count = 0;
	a->sum = v * (float)a->n;
}

void ai_pid_init(AiPid* p, int nDt, int nInteg, int nDeriv, float scale) {
	ai_average_init(&p->dt, nDt);
	ai_average_init(&p->integ, nInteg);
	ai_average_init(&p->deriv, nDeriv);
	p->scale = scale;
	p->p = 0.0f;
	p->prev = 0.0f;
}

// PidError::Record 0x8019071c.
void ai_pid_record(AiPid* p, float err, float dt, bool noDeriv, bool noInteg) {
	const float old = p->p;
	p->p = err;
	const float d = err - old;
	p->prev = old;
	float integ = 0.0f;
	if (!noInteg)
		integ = dt * (d * 0.5f + old);  // DAT_8028705c
	float deriv = 0.0f;
	if (!noDeriv)
		deriv = d / dt;
	ai_average_record(&p->dt, dt);
	ai_average_record(&p->integ, integ);
	ai_average_record(&p->deriv, deriv);
}

// PidError::ResetIntegral 0x801908c8.
void ai_pid_reset_integral(AiPid* p, float v) {
	p->p = 0.0f;
	p->prev = v;
	ai_average_reset(&p->integ, v);
}

// PidError::ResetDerivative 0x80190904.
void ai_pid_reset_derivative(AiPid* p, float v) {
	p->p = 0.0f;
	p->prev = v;
	ai_average_reset(&p->deriv, v);
}

// PidError::Reset 0x80190884.
void ai_pid_reset(AiPid* p, float v) {
	ai_pid_reset_integral(p, v);
	ai_pid_reset_derivative(p, v);
}

float ai_pid_integral(const AiPid* p) {
	if (p->integ.count == 0)
		return 0.0f;
	return (p->integ.sum * (float)p->integ.count) / (p->scale * p->dt.sum);
}

// bATan 0x80167ddc. PORT: atan2f for bWare's octant approximation.
uint16_t ai_batan(float x, float y) {
	return (uint16_t)(int32_t)(atan2f(y, x) * (32768.0f / 3.14159265f));
}

// RadianWrap 0x80063138.
float ai_radian_wrap(uint16_t a) {
	float r = (float)a * 9.58738019e-05f;  // DAT_8026e71c
	if (r > 3.14159012f)
		r -= 6.28318024f;
	else if (r < -3.14159012f)
		r += 6.28318024f;
	return r;
}

float ai_bcos(uint16_t a) { return cosf((float)a * (6.28318531f / 65536.0f)); }
float ai_bsin(uint16_t a) { return sinf((float)a * (6.28318531f / 65536.0f)); }

void ai_normalize2(float out[2], const float v[2]) {
	const float l2 = v[0] * v[0] + v[1] * v[1];
	if (l2 > 5e-11f) {
		const float l = sqrtf(l2);
		out[0] = v[0] / l;
		out[1] = v[1] / l;
	} else {
		out[1] = 0.0f;
		out[0] = 1.0f;
	}
}

void ai_normalize3_len(float out[3], const float v[3], float len) {
	const float l2 = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
	if (l2 > 5e-11f) {
		const float k = len / sqrtf(l2);
		out[0] = v[0] * k;
		out[1] = v[1] * k;
		out[2] = v[2] * k;
	} else {
		out[0] = len;
		out[1] = 0.0f;
		out[2] = 0.0f;
	}
}

void ai_normalize3(float out[3], const float v[3]) { ai_normalize3_len(out, v, 1.0f); }

float ai_dist2(const float a[2], const float b[2]) {
	const float dx = a[0] - b[0], dy = a[1] - b[1];
	return sqrtf(dx * dx + dy * dy);
}

float ai_dist3(const float a[3], const float b[3]) {
	const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
	return sqrtf(dx * dx + dy * dy + dz * dz);
}
