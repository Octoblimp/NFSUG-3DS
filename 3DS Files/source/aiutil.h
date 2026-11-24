// aiutil -- the small bWare / misc helpers the AI drivers are built on: Table, Graph, Average,
// PidError (Speed.elf misc/Table.cpp, misc/Average.cpp, misc/PidError.cpp), bATan, RadianWrap and
// the bNormalize behaviour the AI code relies on. New for NFSUG-3DS (TASKS.md #62).
#pragma once
#include <stdbool.h>
#include <stdint.h>

// ---- Table (TableBase: +0 n, +4 min, +8 max, +0xc mult; Table: +0x10 data) ----
typedef struct {
	int n;
	float min, max, mult;
	const float* data;
} AiTable;

// TableBase::SetMinMax 0x8025e494: mult = (n - 1) / (max - min).
void ai_table_init(AiTable* t, const float* data, int n, float min, float max);
// Table::GetValue 0x8018fc7c: linear between the entries, clamped to the ends.
float ai_table_value(const AiTable* t, float x);

// ---- Graph (+0 points, +4 count): Graph::GetValue 0x8018fd78 ----
float ai_graph_value(const float (*pts)[2], int n, float x);

// ---- Average (AverageBase +1 n, +2 count, +3 index, +8 sum, +0xc average, +0x10 data) ----
#define AI_AVERAGE_MAX 10
typedef struct {
	uint8_t n, count, idx;
	float sum, avg;
	float data[AI_AVERAGE_MAX];
} AiAverage;

void ai_average_init(AiAverage* a, int n);        // Average::Average(int) 0x80190064
void ai_average_record(AiAverage* a, float v);    // Average::Record 0x801901ec
void ai_average_reset(AiAverage* a, float v);     // Average::Reset 0x80190290
static inline bool ai_average_full(const AiAverage* a) { return a->count == a->n; }

// ---- PidError (0x84 bytes: +0 the dt window, +0x28 the integral's, +0x50 the derivative's,
// +0x78 the integral scale, +0x7c the error, +0x80 the previous one) ----
typedef struct {
	AiAverage dt, integ, deriv;
	float scale;
	float p, prev;
} AiPid;

// PsychoDriver's ctor 0x80063194 builds each: three Averages, +0x78 = 30, +0x7c = +0x80 = 0.
void ai_pid_init(AiPid* p, int nDt, int nInteg, int nDeriv, float scale);
// PidError::Record 0x8019071c (error, dt, no derivative, no integral).
void ai_pid_record(AiPid* p, float err, float dt, bool noDeriv, bool noInteg);
void ai_pid_reset(AiPid* p, float v);             // PidError::Reset 0x80190884
void ai_pid_reset_integral(AiPid* p, float v);    // ResetIntegral 0x801908c8
void ai_pid_reset_derivative(AiPid* p, float v);  // ResetDerivative 0x80190904
// The inlined integral term (PsychoDriver::Drive 0x80063b50, CalcThrottleAndBrake 0x80064a18):
// integral window sum x its count / (scale x the dt window's sum), 0 while the window is empty.
float ai_pid_integral(const AiPid* p);
static inline float ai_pid_derivative(const AiPid* p) { return p->deriv.avg; }

// ---- angles ----
// bATan(float x, float y) 0x80167ddc: atan2(y, x) as a bWare angle (65536 to the turn).
uint16_t ai_batan(float x, float y);
// RadianWrap(unsigned short) 0x80063138: the angle in radians, wrapped to -pi..pi.
float ai_radian_wrap(uint16_t a);
// bCos / bSin of a bWare angle. PORT: the libm functions for bWare's tables.
float ai_bcos(uint16_t a);
float ai_bsin(uint16_t a);

// ---- vectors ----
// bNormalize(bVector2*, const bVector2*) 0x8016b8d4: a vector of length 5e-11 or less becomes
// (1, 0). PORT: sqrtf for the frsqrte refinement.
void ai_normalize2(float out[2], const float v[2]);
// bNormalize(bVector3*, const bVector3*, float) -- scaled to `len`; the same (1, 0, 0) fallback.
void ai_normalize3_len(float out[3], const float v[3], float len);
void ai_normalize3(float out[3], const float v[3]);
float ai_dist2(const float a[2], const float b[2]);  // 2D distance
float ai_dist3(const float a[3], const float b[3]);  // bDistBetween 0x8016b84c
