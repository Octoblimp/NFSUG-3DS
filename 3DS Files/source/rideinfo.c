/* NFSUG-3DS rideinfo.c -- new for UG1 (TASKS.md #93 / #70): FECarConfig::SetDefaults and the
 * performance measure it stores, and the garage's ratings and reputation (GarageMain.fng). See
 * rideinfo.h for the retail functions.
 *
 * GLOBALB is the PC's (little-endian, as the 3DS is), so CarTypeInfo and its
 * CompleatCarPhysicsInfo (+0x110, 0x8b0 bytes) are read as stored. The GC computes in single
 * precision (some steps fused, fmadds); this is plain float C, so a figure can differ from retail's
 * in the last bits (tools/src/rideinfo_test.c measures it against a PC save).
 */
#include "rideinfo.h"
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "carparts.h"
#include "dbglog.h"

#define CTI_SIZE  0xc90 // CarTypeInfo (CarTypeInfoArray stride, Speed.elf 0x8018a9e0)
#define CCPI      0x110 // CarTypeInfo +0x110: CompleatCarPhysicsInfo; its first 0x2b0 bytes are the
                        // base CarPhysicsInfo
#define CPI_SIZE  0x2b0 // CarPhysicsInfo (RideInfo +0x60)
#define ACCEL_N   64    // RideInfo's acceleration Table (+0x410): n = 0x40, as SetDefaults
                        // 0x800b9f50's inlined RideInfo ctor sets it
#define RAW_N     0x4b  // MakeAccelerationTable's aAccel_4665[75]

// Speed.elf constants (read from the ELF): 1.0 0x80284ff0, 12.0 0x80284ff4, 9.0 0x80285e40,
// 3.0 0x80285e4c, the speed step 0x80285e54 / 0x8028622c, 9.549304 (60 / 2pi) 0x80286238, the
// acceleration table's top speed 0x80286228.
#define SPEED_STEP 1.3410818576812744f // 3 mph in m/s
#define RAD_TO_RPM 9.549304008483887f
#define TOP_SPEED  98.34600067138672f  // 220 mph in m/s

// PerformanceClassRange (Speed.elf): {0, 280, 390, 500}.
static const float k_perfClassRange[4] = {0.0f, 280.0f, 390.0f, 500.0f};

typedef union {
	float f;
	s32 i;
} Word;

// Byte offsets into the CarPhysicsInfo being built (cpi) and the CarTypeInfo copy (cti).
#define CF(o) cpi[(o) >> 2].f
#define CI(o) cpi[(o) >> 2].i
#define TF(o) cti[(o) >> 2].f            // CarTypeInfo field
#define PF(o) cti[(CCPI + (o)) >> 2].f   // CompleatCarPhysicsInfo field
#define PW(o) (&cti[(CCPI + (o)) >> 2])

// PhysicsUpgradeSpecification::GetUpgradeLevel 0x8017d29c: UpgradeLevel[k] (k 11..21 reach the
// JunkmanPart words, as the Build* functions read them: +0x2c is JunkmanPart[0]).
static s32 spec_word(const u8* spec, int k) {
	s32 v;
	memcpy(&v, spec + 4 * k, 4);
	return v;
}

static void spec_set(u8* spec, int k, s32 v) {
	memcpy(spec + 4 * k, &v, 4);
}

// The Build* functions apply a record only for a level of 1..3 (`level - 1U < 3`).
static bool upgraded(s32 level) {
	return (u32)(level - 1) < 3u;
}

// fctiwz: truncation, saturating, NaN -> INT_MIN.
static int ppc_ftoi(float f) {
	if (f != f)
		return INT_MIN;
	if (f >= 2147483648.0f)
		return INT_MAX;
	if (f <= -2147483648.0f)
		return INT_MIN;
	return (int)f;
}

// ---- Table (TableBase / Table) ----------------------------------------------------------------

typedef struct {
	int n;
	float min, max, mult;
	const float* data;
} Table;

// TableBase::CalcIndexMultiplier 0x8025ee8c.
static void table_calc_mult(Table* t) {
	t->mult = (float)(t->n - 1) / (t->max - t->min);
}

// TableBase::SetMinMax 0x8025e494.
static void table_set_min_max(Table* t, float mn, float mx) {
	t->min = mn;
	t->max = mx;
	table_calc_mult(t);
}

// Table::GetValue 0x8018fc7c.
static float table_get(const Table* t, float x) {
	const float f = t->mult * (x - t->min);
	const int i = ppc_ftoi(f);
	if (i < 0)
		return t->data[0];
	if (i < t->n - 1) {
		float fi = (float)i;
		if (f < fi)
			fi -= 1.0f;
		const float frac = f - fi;
		return (1.0f - frac) * t->data[i] + frac * t->data[i + 1];
	}
	return t->data[t->n - 1];
}

// ---- CompleatCarPhysicsInfo::BuildCarPhysicsInfo 0x8017d2a8 ------------------------------------

// BuildSuspensionInfo 0x8017d358 (upgrade path 1).
static void build_suspension(const Word* cti, Word* cpi, const u8* spec) {
	const s32 l = spec_word(spec, 1);
	if (!upgraded(l))
		return;
	const int r = l * 0x50 + 0x6e0;
	memcpy(&cpi[0x170 >> 2], PW(r), 0x20);
	memcpy(&cpi[0x190 >> 2], PW(r + 0x20), 0x20);
	for (int k = 0; k < 2; k++)
		CF(0x18 + k * 0x30) += PF(r + 0x44); // front wheels
	for (int k = 0; k < 2; k++)
		CF(0x78 + k * 0x30) += PF(r + 0x48); // rear wheels
	CF(0x8) -= PF(r + 0x40);                 // centre of gravity
}

// BuildTireInfo 0x8017d42c (path 7; JunkmanPart[7] at +0x48).
static void build_tire(const Word* cti, Word* cpi, const u8* spec) {
	const s32 l = spec_word(spec, 7);
	if (upgraded(l)) {
		const int r = l * 0x40 + 0x570;
		memcpy(&cpi[0xd0 >> 2], PW(r), 0x20);
		memcpy(&cpi[0xf0 >> 2], PW(r + 0x20), 0x20);
	}
	if (spec_word(spec, 18) != 0)
		for (int k = 0; k < 2; k++) {
			CF(0xdc + k * 0x20) += PF(0x830 + 4 * k);
			CF(0xe0 + k * 0x20) += PF(0x838 + 4 * k);
		}
}

// BuildAeroInfo 0x8017d4f8 (paths 10 then 9).
static void build_aero(const Word* cti, Word* cpi, const u8* spec) {
	static const int k_base[2] = {0x6c0, 0x690};
	static const int k_path[2] = {10, 9};
	for (int j = 0; j < 2; j++) {
		const s32 l = spec_word(spec, k_path[j]);
		if (!upgraded(l))
			continue;
		const int r = l * 0x10 + k_base[j];
		CF(0x264) += PF(r);
		CF(0x268) += PF(r + 4);
		CF(0x26c) += PF(r + 8);
	}
}

// BuildControlInfo 0x8017d5d0 (path 8; JunkmanPart[8] at +0x4c).
static void build_control(const Word* cti, Word* cpi, const u8* spec) {
	const s32 l = spec_word(spec, 8);
	if (upgraded(l)) {
		const int r = l * 0x10 + 0x6f0;
		cpi[0x274 >> 2] = *PW(r);
		cpi[0x27c >> 2] = *PW(r + 8);
		cpi[0x278 >> 2] = *PW(r + 4);
	}
	if (spec_word(spec, 19) != 0)
		CF(0x274) += PF(0x82c);
}

// The engine and ECU records (BuildEngineInfo's two identical arms).
static void engine_add(const Word* cti, Word* cpi, int r) {
	CF(0x1f0) += PF(r);
	CF(0x1f4) += PF(r + 4);
	CF(0x1f8) += PF(r + 8);
	CF(0x1fc) += PF(r + 0xc);
	for (int k = 0; k < 9; k++)
		CF(0x200 + 4 * k) += PF(r + 0x10 + 4 * k); // TorqueCurveTable
	for (int k = 0; k < 3; k++)
		CF(0x248 + 4 * k) += PF(r + 0x34 + 4 * k); // EngineBrakingTable
}

// BuildEngineInfo 0x8017d658 (paths 2, 5, 3, 4; JunkmanPart[2..5] at +0x34..+0x40).
static void build_engine(const Word* cti, Word* cpi, const u8* spec) {
	s32 l = spec_word(spec, 2);
	if (upgraded(l))
		engine_add(cti, cpi, l * 0x40 + 0x360);
	l = spec_word(spec, 5);
	if (upgraded(l))
		engine_add(cti, cpi, l * 0x40 + 0x420);
	l = spec_word(spec, 3);
	if (upgraded(l))
		memcpy(&cpi[0x224 >> 2], PW(l * 0x30 + 0x4f0), 0x24); // TurboTorqueCurve
	for (int k = 0; k < 9; k++)
		CF(0x200 + 4 * k) += CF(0x224 + 4 * k);
	for (int k = 0; k < 9; k++) {
		if (spec_word(spec, 13) != 0)
			CF(0x200 + 4 * k) += PF(0x840 + 4 * k);
		if (spec_word(spec, 16) != 0)
			CF(0x200 + 4 * k) += PF(0x864 + 4 * k);
		if (spec_word(spec, 14) != 0) {
			CF(0x200 + 4 * k) += PF(0x888 + 4 * k);
			CF(0x224 + 4 * k) += PF(0x888 + 4 * k);
		}
	}
	l = spec_word(spec, 4);
	if (upgraded(l))
		memcpy(&cpi[0x2a0 >> 2], PW(l * 0x10 + 0x660), 0x10); // NitrousInfo
	if (spec_word(spec, 15) != 0)
		CF(0x2ac) += PF(0x828);
}

// BuildDrivetrainInfo 0x8017da4c (path 6; JunkmanPart[6] at +0x44).
static void build_drivetrain(const Word* cti, Word* cpi, const u8* spec) {
	const s32 l = spec_word(spec, 6);
	if (upgraded(l)) {
		const int r = l * 0x40 + 0x2a0;
		for (int o = 0; o < 0x18; o += 4)
			cpi[(0x1b0 + o) >> 2] = *PW(r + o);
		cpi[0x1cc >> 2] = *PW(r + 0x1c);
		memcpy(&cpi[0x1d0 >> 2], PW(r + 0x20), 0x20); // GearRatios[8]
		// NumGears: the non-zero ratios from GearRatios[2], at most 6. NFSUG-3DS: retail stores
		// the count into the record's +0x18 first (the CompleatCarPhysicsInfo itself) and copies
		// it from there; GLOBALB is read-only here, and the count is the same every time.
		s32 n = 0;
		if (PF(r + 0x28) != 0.0f) {
			int g = 2;
			const float* p = &PW(r + 0x28)->f;
			do {
				g++;
				n++;
				if (7 < g)
					break;
				p++;
			} while (*p != 0.0f);
		}
		CI(0x1c8) = n;
	}
	if (spec_word(spec, 17) != 0)
		cpi[0x1c0 >> 2] = *PW(0x824); // TorqueSplit
}

// BuildBodyInfo 0x8017d950 (path 0; JunkmanPart[0] at +0x2c).
static void build_body(const Word* cti, Word* cpi, const u8* spec) {
	float f = 1.0f;
	const s32 l = spec_word(spec, 0);
	if (upgraded(l)) {
		const int r = l * 0x10 + 0x2a0;
		f = PF(r);
		CF(0x0) += PF(r + 4);
		CF(0x160) = PF(r + 8);
	}
	if (spec_word(spec, 11) != 0)
		f -= PF(0x820);
	CF(0x110) = PF(0x110) * f; // mass
	// bIdentity(+0x120), then the inertia diagonal from the dimensions (+0x114..+0x11c).
	for (int k = 0; k < 16; k++)
		CF(0x120 + 4 * k) = (k % 5) == 0 ? 1.0f : 0.0f;
	const float m = CF(0x110);
	const float f2 = CF(0x114) * CF(0x114);
	const float f3 = CF(0x118) * CF(0x118);
	const float f4 = CF(0x11c) * CF(0x11c);
	CF(0x148) = ((f2 + f3) * m) / 12.0f;
	CF(0x120) = ((f3 + f4) * m) / 12.0f;
	CF(0x134) = ((f2 + f4) * m) / 12.0f;
}

static void build_car_physics_info(const Word* cti, Word* cpi, const u8* spec) {
	memcpy(cpi, PW(0), CPI_SIZE);
	build_suspension(cti, cpi, spec);
	build_tire(cti, cpi, spec);
	build_aero(cti, cpi, spec);
	build_control(cti, cpi, spec);
	build_engine(cti, cpi, spec);
	build_drivetrain(cti, cpi, spec);
	build_body(cti, cpi, spec);
}

// ---- MakeAccelerationTable 0x8018d1e8 ----------------------------------------------------------

// CalculateShiftPoints 0x800767cc (PC Speed.exe 0x46d1c0). Its r13-0x7754 flag (0x803c0f6c) is
// .sdata initialised to 1 and only read (0x80076888; the PC's 0x700030 likewise), so every gear
// but the last takes the optimal shift: from halfway between idle and the red line, in 50 RPM
// steps, the first RPM where the next gear's torque at the wheels beats this gear's; the red line
// minus 100 when none does. Gear 1 (neutral, never read) gets ShiftUpPoint of the way from idle to
// the red line, the last gear the red line. Only the up-shift RPMs (its third argument) are kept.
static void calc_shift_points(const Word* cpi, const Table* torque, float shift[10]) {
	const float idle = CF(0x1f0), red = CF(0x1f4);
	const int n = CI(0x1c8);
	shift[0] = 0.0f;
	shift[1] = CF(0x1b0) * (red - idle) + idle;
	int g = 2;
	for (; g < n + 1 && g < 9; g++) {
		const float r = CF(0x1d0 + 4 * g), rNext = CF(0x1d0 + 4 * (g + 1));
		float rpm = (idle + red) * 0.5f;
		bool found = false;
		for (; rpm < red; rpm = rpm + 50.0f) {
			const float t = table_get(torque, rpm);
			float tNext = 0.0f;
			if (fabsf(r) > 9.999999747378752e-06f)
				tNext = (table_get(torque, (rpm * rNext) / r) * rNext) / r;
			if (tNext > t) {
				found = true;
				break;
			}
		}
		shift[g] = found ? rpm : red - 100.0f;
	}
	if (g < 10)
		shift[g] = red;
}

// Fills out[ACCEL_N] (the RideInfo table's data) and returns the speed the integration stopped at
// (RideInfo +0x42c).
static float make_acceleration_table(const Word* cpi, Table* out, float* outData) {
	const float split = CF(0x1c0);
	const float radius = (1.0f - split) * CF(0x20) + split * CF(0x80);
	const float fd = (1.0f - split) * CF(0x1b8) + split * CF(0x1bc);
	const float mass = CF(0x110);
	// The torque curve (TorqueCurveTable, idle .. max RPM); CalculateShiftPoints builds the same.
	Table torque = {9, 0, 0, 0, &cpi[0x200 >> 2].f};
	table_set_min_max(&torque, CF(0x1f0), CF(0x1f8));
	float shift[10];
	calc_shift_points(cpi, &torque, shift);
	static float s_accel[RAW_N]; // aAccel_4665 (a static in retail too)
	const int lastGear = CI(0x1c8) + 2;
	float v = 0.0f;
	int g = 2, i = 0;
	for (; i < RAW_N; i++) {
		const float rpm = ((v / radius) * fd) * CF(0x1d0 + 4 * g) * RAD_TO_RPM;
		if (g < 10 && !(rpm < shift[g])) {
			g++;
			if (lastGear <= g)
				break;
		}
		// The torque at the RPM before the shift, through the gear after it, as retail.
		const float t = table_get(&torque, rpm);
		s_accel[i] = (((t * fd) * CF(0x1d0 + 4 * g)) / radius) / mass;
		v += SPEED_STEP;
	}
	// The last value written and everything after it become 0.
	for (int k = i - 1 < 0 ? 0 : i - 1; k < RAW_N; k++)
		s_accel[k] = 0.0f;
	Table raw = {RAW_N, 0, 0, 0, s_accel};
	table_set_min_max(&raw, 0.0f, TOP_SPEED);
	for (int k = 0; k < out->n; k++)
		outData[k] = table_get(&raw, 0.0f + ((float)k * (TOP_SPEED - 0.0f)) / (float)(out->n - 1));
	out->data = outData;
	out->min = 0.0f;
	out->max = TOP_SPEED;
	table_calc_mult(out);
	return v;
}

// ---- RideInfo::RebuildPhysicsInfo 0x8018a974 (PC Speed.exe 0x57f2b0) ---------------------------

// The RideInfo it leaves: CarPhysicsInfo (+0x60) in cpi, the acceleration Table (+0x410) in
// accel (its data in accelData[ACCEL_N]).
static float rebuild(const u8* ctiBytes, u8 spec[RI_SPEC_SIZE], s8* perfClass, Word* cpi, Table* accel,
                     float* accelData) {
	static Word cti[CTI_SIZE / 4];
	memcpy(cti, ctiBytes, CTI_SIZE);
	*perfClass = -1; // RideInfo::Init 0x80188e54 leaves +0x424 at 0xff
	spec_set(spec, 10, 0);
	spec_set(spec, 9, 0);
	const float frac = (float)(spec_word(spec, 7) + spec_word(spec, 0) + spec_word(spec, 1)) / 9.0f;
	build_car_physics_info(cti, cpi, spec);
	// PORT: the drift-race MiscCarTunings arm (TheMiscCarTunings, by mass band) runs only when
	// !(TheRaceParameters +0x60 || r13-0x7a54 drag race) && (r13-0x76f8 || TheRaceParameters +0x64
	// || r13-0x7a58 drift race); all are 0 in the front end, the only caller here.
	const float f6 = 1.0f * frac;
	CF(0x264) = f6 * (TF(0x7d0) + TF(0x800)) + CF(0x264);
	CF(0x268) = f6 * (TF(0x7d4) + TF(0x804)) + CF(0x268);
	CF(0x26c) = f6 * (TF(0x7d8) + TF(0x808)) + CF(0x26c);
	const s32 aero = ppc_ftoi(frac * 3.0f);
	spec_set(spec, 9, aero);
	spec_set(spec, 10, aero);
	*accel = (Table){ACCEL_N, 0, 0, 0, accelData};
	make_acceleration_table(cpi, accel, accelData);
	s32 usage;
	memcpy(&usage, ctiBytes + 0xc54, 4);
	if (usage != 0) {
		*perfClass = 3;
		return 0.0f; // +0x428 keeps Init's value (0.0, 0x80285cdc)
	}
	float v = accel->min, perf = 0.0f;
	const float cd = CF(0x260), mass = CF(0x110);
	for (;;) {
		if (accel->max < v)
			break;
		const float a = table_get(accel, v);
		const float drag = ((v * v) * cd) / mass;
		if (a < drag)
			break;
		perf = (a - drag) * SPEED_STEP + perf;
		v = v + SPEED_STEP;
	}
	if (perf <= k_perfClassRange[3]) {
		int i = 3;
		do {
			i--;
			if (i < 0)
				goto noClass;
		} while (perf <= k_perfClassRange[i]);
		*perfClass = (s8)(3 - i);
	} else
		*perfClass = 0;
noClass:
	// PORT: ComputeMiscStats 0x8018ae78 (RebuildPhysicsInfo(true)) fills +0x430..+0x440, which
	// SetDefaults does not keep, so it is not run.
	return perf;
}

float ri_rebuild_physics(const u8* ctiBytes, u8 spec[RI_SPEC_SIZE], s8* perfClass) {
	Word cpi[CPI_SIZE / 4];
	float data[ACCEL_N];
	Table accel;
	return rebuild(ctiBytes, spec, perfClass, cpi, &accel, data);
}

void ri_build_cpi(const u8* ctiBytes, const u8 specIn[RI_SPEC_SIZE], u8 out[CPI_SIZE], s8* perfClass) {
	u8 spec[RI_SPEC_SIZE];
	memcpy(spec, specIn, RI_SPEC_SIZE);
	Word cpi[CPI_SIZE / 4];
	float data[ACCEL_N];
	Table accel;
	s8 cls;
	rebuild(ctiBytes, spec, &cls, cpi, &accel, data);
	memcpy(out, cpi, CPI_SIZE);
	if (perfClass) *perfClass = cls;
}

// ---- The garage's ratings (GarageMainScreen::UpdateCarStatisticsBars 0x800bd730) ----------------

// The physics extrema, .sdata at r13-0x6940..-0x6914 (r13 = 0x803c86c0), with their initial
// values: [min, max] of suspension, tyres, control, mass, nitrous, and a performance pair
// (140, 771) CheckPhysicsExtrema does not touch. PC Speed.exe 0x6f0d30: the same values.
static float s_ext[12] = {1000.0f, 0.0f, 1000.0f, 0.0f, 1000.0f, 0.0f,
                          1000.0f, 0.0f, 1000.0f, 0.0f, 140.0f, 771.0f};
enum { EXT_SUSP = 0, EXT_TYRE = 2, EXT_CTRL = 4, EXT_MASS = 6, EXT_NOS = 8 };

// The rating ranges, .sdata r13-0x4c74..-0x4c60 (PC 0x6b5bc4): top speed in mph 128..207, the
// acceleration sum 136..562, and the nitrous shares of the acceleration (0.2) and top speed
// (0.175) ratings.
#define TS_MIN    128.0f
#define TS_MAX    207.0f
#define ACC_MIN   136.0f
#define ACC_MAX   562.0f
#define ACC_NOS   0.2f
#define TS_NOS    0.175f
#define MPH       2.236999988555908f  // 0x80285f0c (m/s to mph)
#define ACC_SPEED 44.702728271484375f // 0x80285f1c: 100 mph in m/s
#define RATING_LO 0.029999999329447746f // 0x80285f10 / 0x80285f3c / 0x80285f64

// HandlingUpgradeWeights (Speed.elf 0x80286288, PC 0x6b5bf4): tyres, control, suspension, mass,
// the drive split.
static const float k_handlingWeights[5] = {0.2549999952316284f, 0.22499999403953552f,
                                           0.26499998569488525f, 0.29499998688697815f,
                                           0.10000000149011612f};

// The `m - v < 0 ? m : v` and `M - v < 0 ? v : M` pairs CheckPhysicsExtrema widens with.
static void ext_widen(int k, float v) {
	s_ext[k] = s_ext[k] - v < 0.0f ? s_ext[k] : v;
	s_ext[k + 1] = s_ext[k + 1] - v < 0.0f ? v : s_ext[k + 1];
}

// CheckPhysicsExtrema 0x8018d488 on a CompleatCarPhysicsInfo (CarTypeInfo +0x110): the stock
// values and the three upgrade levels' records (and the junkman parts) of each rating input.
static void check_physics_extrema(const Word* cti) {
	const float h = 0.5f, w0 = 0.6499999761581421f, w1 = 0.3499999940395355f; // 0x80286258..64
	ext_widen(EXT_SUSP, ((PF(0x174) + PF(0x180)) * h + (PF(0x194) + PF(0x1a0)) * h) * h);
	ext_widen(EXT_TYRE, ((PF(0xdc) + 0.0f + PF(0xe0) + 0.0f) * h +
	                     (PF(0xfc) + 0.0f + PF(0x100) + 0.0f) * h) * h);
	ext_widen(EXT_CTRL, PF(0x274) * w0 + PF(0x278) * w1);
	// The mass pair, and the nitrous minimum reset to 0.0 (0x8028625c) on every call: so the
	// minimum ends up from the last car alone, as retail.
	const float mass = PF(0x110);
	s_ext[EXT_MASS] = s_ext[EXT_MASS] - mass < 0.0f ? s_ext[EXT_MASS] : mass;
	s_ext[EXT_NOS] = 0.0f;
	s_ext[EXT_MASS + 1] = s_ext[EXT_MASS + 1] - mass < 0.0f ? mass : s_ext[EXT_MASS + 1];
	for (int l = 0; l < 3; l++) {
		const int s = 0x50 * l;
		ext_widen(EXT_SUSP, ((PF(0x734 + s) + PF(0x740 + s)) * h + (PF(0x754 + s) + PF(0x760 + s)) * h) * h);
	}
	for (int l = 0; l < 3; l++) {
		const int t = 0x40 * l;
		ext_widen(EXT_TYRE, ((PF(0x5bc + t) + PF(0x830) + PF(0x5c0 + t) + PF(0x838)) * h +
		                     (PF(0x5dc + t) + PF(0x834) + PF(0x5e0 + t) + PF(0x83c)) * h) * h);
	}
	for (int l = 0; l < 3; l++)
		ext_widen(EXT_CTRL, (PF(0x700 + 0x10 * l) + PF(0x82c)) * w0 + PF(0x704 + 0x10 * l) * w1);
	for (int l = 0; l < 3; l++)
		ext_widen(EXT_MASS, PF(0x110) * (PF(0x2b0 + 0x10 * l) - PF(0x820)));
	for (int l = 0; l < 3; l++)
		ext_widen(EXT_NOS, PF(0x670 + 0x10 * l) * (PF(0x67c + 0x10 * l) + PF(0x828)));
}

void ri_check_physics_extrema(const u8* globalB, u32 len) {
	// LoaderCarInfo 0x80187160: each CarTypeInfo of the chunk, in order, with usage +0xc54 == 0.
	static Word cti[CTI_SIZE / 4];
	int n = 0;
	for (u32 o = 0; o + 8 <= len;) {
		u32 id, size;
		memcpy(&id, globalB + o, 4);
		memcpy(&size, globalB + o + 4, 4);
		if (o + 8 + size > len)
			break;
		if (id == 0x34600) // CarInfo; the records start after the chunk's alignment padding
			for (u32 r = o + 8 + size % CTI_SIZE; r + CTI_SIZE <= o + 8 + size; r += CTI_SIZE) {
				memcpy(cti, globalB + r, CTI_SIZE);
				if (cti[0xc54 >> 2].i == 0) {
					check_physics_extrema(cti);
					n++;
				}
			}
		o += 8 + size;
	}
	char b[256];
	snprintf(b, sizeof b,
	         "CheckPhysicsExtrema: %d car types; suspension %.4f..%.4f tyres %.4f..%.4f control "
	         "%.4f..%.4f mass %.2f..%.2f nitrous %.4f..%.4f",
	         n, (double)s_ext[0], (double)s_ext[1], (double)s_ext[2], (double)s_ext[3], (double)s_ext[4],
	         (double)s_ext[5], (double)s_ext[6], (double)s_ext[7], (double)s_ext[8], (double)s_ext[9]);
	dbglog_line("", b);
}

// (x - min) / (max - min) over extrema pair k.
static float ext_norm(int k, float x) {
	return (x - s_ext[k]) / (s_ext[k + 1] - s_ext[k]);
}

static float clamp_rating(float r) {
	if (r - RATING_LO < 0.0f)
		r = RATING_LO;
	if (1.0f - r < 0.0f)
		r = 1.0f;
	return r;
}

void ri_ratings(const u8* cti, const u8 specIn[RI_SPEC_SIZE], float* accelR, float* topSpeedR,
                float* handlingR) {
	u8 spec[RI_SPEC_SIZE];
	memcpy(spec, specIn, RI_SPEC_SIZE);
	Word cpi[CPI_SIZE / 4];
	float data[ACCEL_N];
	Table accel;
	s8 cls;
	// Each rating rebuilds the RideInfo first when +0x424 is -1; the result is the same RideInfo.
	rebuild(cti, spec, &cls, cpi, &accel, data);
	const float cd = CF(0x260), mass = CF(0x110);
	const float nos = CF(0x2a0) * (CF(0x2ac) + 0.0f); // RideInfo +0x300 x (+0x30c + 0)
	// GetAccelRating 0x8018bd64: the excess acceleration over drag summed to 100 mph, with the
	// nitrous level (spec UpgradeLevel[6]) and amount.
	float sum = 0.0f;
	for (float v = 0.0f; v < ACC_SPEED; v = v + SPEED_STEP) {
		const float a = table_get(&accel, v);
		const float drag = ((v * v) * cd) / mass;
		if (a < drag)
			break;
		sum = (a - drag) * SPEED_STEP + sum;
	}
	*accelR = clamp_rating(((float)spec_word(spec, 6) / 3.0f) * 0.07999999821186066f +
	                       (1.0f - (ACC_NOS + 0.07999999821186066f)) * ((sum - ACC_MIN) / (ACC_MAX - ACC_MIN)) +
	                       ACC_NOS * ext_norm(EXT_NOS, nos));
	// GetTheoreticalTopSpeed 0x8018bcc0: the first 3 mph step where drag passes the acceleration.
	float v = accel.min, tts;
	for (;;) {
		tts = v;
		if (!(v <= accel.max) || !(((v * v) * cd) / mass <= table_get(&accel, v)))
			break;
		v = v + SPEED_STEP;
	}
	// GetTopSpeedRating 0x8018bc20.
	*topSpeedR = clamp_rating((1.0f - TS_NOS) * ((tts * MPH - TS_MIN) / (TS_MAX - TS_MIN)) +
	                          TS_NOS * ext_norm(EXT_NOS, nos));
	// GetHandlingRating 0x8018bedc: tyres, control, suspension, mass, the drive split, weighted.
	float t[5];
	t[0] = ext_norm(EXT_TYRE, (((CF(0xdc) + 0.0f) + CF(0xe0) + 0.0f) * 0.5f +
	                           ((CF(0xfc) + 0.0f) + CF(0x100) + 0.0f) * 0.5f) * 0.5f);
	t[1] = ext_norm(EXT_CTRL, CF(0x274) * 0.6499999761581421f + CF(0x278) * 0.3499999940395355f);
	t[3] = 1.0f - ext_norm(EXT_MASS, mass);
	t[2] = ext_norm(EXT_SUSP, ((CF(0x174) + CF(0x180)) * 0.5f + (CF(0x194) + CF(0x1a0)) * 0.5f) * 0.5f);
	const float split = CF(0x1c0);
	t[4] = split <= 0.6000000238418579f ? (split + 0.20000000298023224f) / 0.800000011920929f
	                                    : (1.0f - split) / 0.4000000059604645f;
	float h = 0.0f;
	for (int k = 0; k < 5; k++)
		h = t[k] * k_handlingWeights[k] + h;
	*handlingR = clamp_rating(h);
}

float ri_theoretical_top_speed(const u8* cti, const u8 specIn[RI_SPEC_SIZE]) {
	u8 spec[RI_SPEC_SIZE];
	memcpy(spec, specIn, RI_SPEC_SIZE);
	Word cpi[CPI_SIZE / 4];
	float data[ACCEL_N];
	Table accel;
	s8 cls;
	rebuild(cti, spec, &cls, cpi, &accel, data);
	const float cd = CF(0x260), mass = CF(0x110);
	float v = accel.min, tts;
	for (;;) {
		tts = v;
		if (!(v <= accel.max) || !(((v * v) * cd) / mass <= table_get(&accel, v)))
			break;
		v = v + SPEED_STEP;
	}
	return tts;
}

// ---- RideInfo::ComputeMiscStats 0x8018c0bc ------------------------------------------------------

// RideInfo +0x430..+0x440 (offsets below are the CarPhysicsInfo's, RideInfo +0x60): the peak power
// over the torque curve in 50 RPM steps (torque x RPM / 7.12), then a 1/60 s run from rest in the
// first gear: each frame the RPM at the wheels; at the gear's shift point less 100 RPM
// (r13-0x7770, 0x803c0f50) a shift frame -- no drive, the clutch (ClutchSpeed 0x802b6f44: -3 while
// engaged, +1.5 once out) moves -- else the torque through the gear; the drag (+0x260) always.
// Retail's quirk kept: the shift flag clears every other frame (`or. r29, r0, r0` at 0x8018c2a0
// re-tests it only while clear), so shift and drive frames alternate until the clutch is back at 1.
// 0-60 is the time to 60 mph x 1.2; the quarter mile the time and speed at 400.5 m.
void ri_misc_stats(const u8* ctiBytes, const u8 specIn[RI_SPEC_SIZE], RiMiscStats* out) {
	u8 spec[RI_SPEC_SIZE];
	memcpy(spec, specIn, RI_SPEC_SIZE);
	Word cpi[CPI_SIZE / 4];
	float data[ACCEL_N];
	Table accel;
	s8 cls;
	rebuild(ctiBytes, spec, &cls, cpi, &accel, data);
	Table torque = {9, 0, 0, 0, &cpi[0x200 >> 2].f};
	table_set_min_max(&torque, CF(0x1f0), CF(0x1f8));
	out->hp = 0.0f;
	out->hpRpm = 0.0f;
	for (float rpm = CF(0x1f0); rpm < CF(0x1f8); rpm = rpm + 50.0f) {
		const float p = (table_get(&torque, rpm) * rpm) / 7.119999885559082f;
		if (out->hp < p) {
			out->hp = p;
			out->hpRpm = rpm;
		}
	}
	out->zeroToSixty = out->quarterTime = out->quarterSpeed = 0.0f;
	const float split = CF(0x1c0);
	const float fd = (1.0f - split) * CF(0x1b8) + split * CF(0x1bc);
	const float radius = (1.0f - split) * CF(0x20) + split * CF(0x80);
	const float mass = CF(0x110), cd = CF(0x260);
	float shift[10];
	calc_shift_points(cpi, &torque, shift);
	const float dt = 0.01666666753590107f;
	float v = 0.0f, t = 0.0f, x = 0.0f, clutch = 1.0f;
	bool engaged = true, shifting = false;
	int g = 2;
	// PORT: bounded (retail runs until all three are set; a car that never makes 400.5 m would hang).
	for (int frame = 0; frame < 60 * 600; frame++) {
		const float ratio = g < 10 ? CF(0x1d0 + 4 * g) : 0.0f;
		const float rpm = (v / radius) * fd * ratio * RAD_TO_RPM;
		shifting = !shifting && g < 10 && !(rpm < shift[g] + -100.0f);
		float a;
		if (shifting) {
			clutch = (engaged ? -3.0f : 1.5f) * dt + clutch;
			if (clutch <= 0.0f) {
				clutch = 0.0f;
				engaged = false;
			} else if (clutch >= 1.0f) {
				clutch = 1.0f;
				engaged = true;
				shifting = false;
				g++;
			}
			a = 0.0f;
		} else
			a = (((table_get(&torque, rpm) * fd) * ratio) / radius) / mass;
		t = t + dt;
		a = a - ((v * v) * cd) / mass;
		x = x + (v * dt + a * 0.5f * dt * dt);
		v = a * dt + v;
		if (out->zeroToSixty == 0.0f && 60.0f <= v * 2.236999988555908f)
			out->zeroToSixty = t * 1.2000000476837158f;
		if (out->quarterTime == 0.0f && 400.5f <= x) {
			out->quarterTime = t;
			out->quarterSpeed = v;
		}
		if (out->zeroToSixty != 0.0f && out->quarterTime != 0.0f && out->quarterSpeed != 0.0f)
			break;
	}
}

// ---- CalculateRideReputationPoints 0x801b5c9c -----------------------------------------------

// UpgradeInfo (0x20 bytes): type, cost for levels 1..3 (+0x04..+0x0c), rep for levels 1..4
// (+0x10..+0x1c), all s32. CreateUpgradeInfoTable 0x801b4634 (from LoaderCareerChunk 0x801b4f14,
// chunk 0x80034A00's 0x34A01) byte-swaps them on the GC; FRONTB's are little-endian, as here.
// UpgradeInfoTable[type] (type < 0x20) points at the record of that type.
static s32 s_upgradeRep[0x20][4];
static s32 s_upgradeCost[0x20][3];
static bool s_upgradeSet[0x20];

bool ri_upgrade_info_init(const u8* frontB, u32 len) {
	memset(s_upgradeSet, 0, sizeof s_upgradeSet);
	int n = 0;
	for (u32 o = 0; o + 8 <= len;) {
		u32 id, size;
		memcpy(&id, frontB + o, 4);
		memcpy(&size, frontB + o + 4, 4);
		if (o + 8 + size > len)
			break;
		if (id == 0x80034A00u) { // the career chunk: walk its children
			o += 8;
			continue;
		}
		if (id == 0x34A01u)
			for (u32 r = 0; r + 0x20 <= size; r += 0x20) {
				u32 type;
				memcpy(&type, frontB + o + 8 + r, 4);
				if (type < 0x20) {
					memcpy(s_upgradeRep[type], frontB + o + 8 + r + 0x10, 16);
					memcpy(s_upgradeCost[type], frontB + o + 8 + r + 0x04, 12);
					s_upgradeSet[type] = true;
				}
				n++;
			}
		o += 8 + size;
	}
	char b[64];
	snprintf(b, sizeof b, "CreateUpgradeInfoTable: %d upgrade infos", n);
	dbglog_line("", b);
	return n > 0;
}

// UpgradeInfo::GetRep 0x801b45d0: levels 1..4, 0 otherwise. PORT: 0 for a type FRONTB lacks
// (retail would read through a null pointer).
static s32 get_rep(u32 type, int level) {
	if (type >= 0x20 || !s_upgradeSet[type] || level < 1 || level > 4)
		return 0;
	return s_upgradeRep[type][level - 1];
}

s32 ri_upgrade_cost(int type, int level) {
	// FindUpgradeInfo 0x801b44e8 (NULL above 0x1f) + UpgradeInfo::GetCost 0x801b457c: levels 1..3,
	// 0 otherwise. PORT: 0 for a type FRONTB lacks, as GetCarPartCost answers for no record.
	if (type < 0 || type >= 0x20 || !s_upgradeSet[type] || level < 1 || level > 3)
		return 0;
	return s_upgradeCost[type][level - 1];
}

// ReputationTable (Speed.elf 0x802c78e8, 0xcc bytes): {upgrade type, part slot, which levels count
// towards the 1 / 2 / 3 totals (bits 1, 2, 4)}, ended by type -1.
static const s32 k_repTable[][3] = {
	{2, 0x0f, 6}, {3, 0x11, 7}, {4, 0x73, 6}, {5, 0x0a, 7}, {6, 0x0d, 4}, {8, 0x0b, 7},
	{9, 0x01, 7}, {0xb, 0x02, 7}, {0xc, 0x08, 7}, {0xd, 0x07, 6}, {0xe, 0x74, 7}, {0xa, 0x0e, 4},
	{0xf, 0x06, 7}, {0, 0x1e, 7}, {1, 0x00, 7}, {7, 0x00, 7},
};

// HasDecals 0x801b5c40: any part in slots a..b.
static bool has_decals(const CarPart* const parts[CP_NUM_SLOTS], int a, int b) {
	for (int s = a; s <= b; s++)
		if (parts[s])
			return true;
	return false;
}

float ri_reputation(const CarPart* const parts[CP_NUM_SLOTS]) {
	const int n = (int)(sizeof k_repTable / sizeof k_repTable[0]);
	float l1 = 0.0f, l2 = 0.0f, l3 = 0.0f; // 0x8028a174
	for (int k = 0; k < n; k++) {
		const u32 t = (u32)k_repTable[k][0];
		if (k_repTable[k][2] & 1)
			l1 = l1 + (float)get_rep(t, 1);
		if (k_repTable[k][2] & 2)
			l2 = l2 + (float)get_rep(t, 2);
		if (k_repTable[k][2] & 4)
			l3 = l3 + (float)get_rep(t, 3);
	}
	float pts = 0.0f;
	for (int k = 0; k < n; k++) {
		const u32 t = (u32)k_repTable[k][0];
		int level = 0;
		if (t == 7) { // the vinyls: the highest level of slots 0x1f..0x22
			for (int s = 0x1f; s < 0x23; s++)
				if (parts[s] && level < parts[s]->level)
					level = parts[s]->level;
		} else if (t == 1) { // the decals, by which slots hold one
			level = has_decals(parts, 0x3b, 0x40) ? 3 : has_decals(parts, 0x53, 0x70) ? 2
			      : has_decals(parts, 0x43, 0x50) ? 1 : 0;
		} else {
			const CarPart* p = parts[k_repTable[k][1]]; // RideInfo::GetPart 0x8018a054
			if (!p)
				continue;
			level = p->level;
		}
		// The vinyls and decals add only with a level; a part adds GetRep(level), 0 at level 0.
		if (level != 0 || (t != 7 && t != 1))
			pts = pts + (float)get_rep(t, level);
	}
	// 0..2 stars up to the level-1 total, 2..4 to the level-2 total, 4..5 to the level-3 total.
	float r;
	if (l1 <= pts) {
		if (l2 <= pts)
			r = (pts - l2) / (l3 - l2) + 4.0f;
		else {
			r = (pts - l1) / (l2 - l1);
			r = r + r + 2.0f;
		}
	} else
		r = pts / l1 + pts / l1;
	return r > 5.0f ? 5.0f : r; // 0x8028a188
}

// ---- FECarConfig::SetDefaults 0x800b9f50 (PC Speed.exe 0x4acb90) -------------------------------

typedef struct {
	u32 carHash; // GetCarTypeNameHash 0x801889b4: bStringHash(CarTypeInfo +0x20), 0 for type 0x23
	const char* name;
	const CarPart* parts[CP_NUM_SLOTS];
} Ride;

// FindPartWithLevel 0x801153a8: the first of the car's parts in `slot` at `level`.
static const CarPart* find_part_with_level(const Ride* r, int slot, u32 level) {
	for (const CarPart* p = cp_get_part(r->carHash, slot, 0, NULL, CP_ANY_LEVEL); p;
	     p = cp_get_part(r->carHash, slot, 0, p, CP_ANY_LEVEL))
		if (p->level == level)
			return p;
	return NULL;
}

// RideInfo::SetUpgradePart 0x80188fb4.
static void set_upgrade_part(Ride* r, int slot, u32 level) {
	const CarPart* p = find_part_with_level(r, slot, level);
	if (!p) {
		if (slot == 0x12)
			p = cp_get_part(CP_CAR_PLATES, 0x12, 0, NULL, CP_ANY_LEVEL);
		if (!p)
			return;
	}
	r->parts[slot] = p;
}

// RideInfo::SetStockParts 0x80189034 (PC 0x57d340).
static void set_stock_parts(Ride* r) {
	for (int s = 0; s < CP_NUM_SLOTS; s++) {
		if ((u32)(s - 0x1f) <= 3u || s == 0xc || s == 6)
			continue;
		if (s == 0x10) { // the brakes come from the BRAKES pack
			const u32 brakes = cp_hash("BRAKES");
			const CarPart* p = cp_get_part(brakes, 0x10, 0, NULL, CP_ANY_LEVEL);
			while (p && p->level != 0)
				p = cp_get_part(brakes, 0x10, 0, p, CP_ANY_LEVEL);
			r->parts[0x10] = p;
		} else
			set_upgrade_part(r, s, 0);
	}
	// The stock decals (the r13-0x71b4..-0x7174 format strings), set even when the car has none.
	static const struct {
		int slot;
		const char* fmt;
	} k_decals[] = {
		{0x14, "%s_DECAL_FRONT_WINDOW_WIDE_MEDIUM"}, {0x15, "%s_DECAL_REAR_WINDOW_WIDE_MEDIUM"},
		{0x16, "%s_DECAL_LEFT_DOOR_RECT_MEDIUM"},    {0x17, "%s_DECAL_RIGHT_DOOR_RECT_MEDIUM"},
		{0x18, "%s_DECAL_LEFT_QUARTER_RECT_MEDIUM"}, {0x19, "%s_DECAL_RIGHT_QUARTER_RECT_MEDIUM"},
		{0x13, "%s_DECAL_HOOD_RECT_MEDIUM"},
	};
	for (size_t k = 0; k < sizeof k_decals / sizeof k_decals[0]; k++) {
		char b[0x100];
		snprintf(b, sizeof b, k_decals[k].fmt, r->name); // FEngHashString 0x801014b4
		r->parts[k_decals[k].slot] = cp_get_part(r->carHash, k_decals[k].slot, cp_hash(b), NULL,
		                                         CP_ANY_LEVEL);
	}
}

// RideInfo::SetRandomPaint 0x80189fd0: the first paint in the database (any car), no vinyl.
static void set_random_paint(Ride* r) {
	r->parts[0x1e] = cp_get_part(0, 0x1e, 0, NULL, CP_ANY_LEVEL);
	for (int s = 0x1f; s < 0x23; s++)
		r->parts[s] = NULL;
}

static void put32(u8* p, u32 v) {
	memcpy(p, &v, 4);
}

bool ri_set_defaults(const u8* globalB, u32 globalBLen, u8* cfg, int type, u32 handle) {
	const u8* cti = cp_car_type_info_at(globalB, globalBLen, type);
	if (!cti)
		return false;
	static Ride r; // RideInfo is about 0x720 bytes on retail's stack
	memset(&r, 0, sizeof r);
	r.name = (const char*)cti; // GetCarTypeName 0x80188ad4: +0x00
	char base[0x21];
	memcpy(base, cti + 0x20, 0x20);
	base[0x20] = 0;
	r.carHash = type == 0x23 ? 0 : cp_hash(base);
	put32(cfg + 0x344, handle);
	// RideInfo::Init(type, 1, 0, 0) 0x80188e54: no parts, the spec zeroed (SetDefaults' loop),
	// +0x424 = +0x425 = 0xff. The composite skin and wheel names (DUMMY_SKIN1 / DUMMY_WHEEL1) are
	// not part of the config.
	u8 spec[RI_SPEC_SIZE];
	memset(spec, 0, sizeof spec);
	set_stock_parts(&r);
	set_random_paint(&r);
	u32 paint;
	memcpy(&paint, cti + 0xc5c, 4); // the car's base paint
	const CarPart* p = cp_get_part(0, 0x1e, paint, NULL, CP_ANY_LEVEL);
	if (p)
		r.parts[0x1e] = p;
	// NFSUG-3DS: SetPart runs UpdatePartsEnabled after each part; with no body kit (slot 6 is
	// skipped above) it rewrites no part, and the enabled flags are not part of the config.
	s8 perfClass;
	const float perf = ri_rebuild_physics(cti, spec, &perfClass); // GetPerformanceMeasure(false)
	memcpy(cfg + 0x338, &perf, 4);
	// PresetCarSlot::FillWithRide 0x800b9b2c.
	cp_fill_config(cfg, r.name, r.parts);
	memcpy(cfg + 0x2e0, spec, RI_SPEC_SIZE);
	cfg[0xc] = 0xff; // RideInfo +0x425
	const float zero = 0.0f; // 0x802740dc
	memcpy(cfg + 0x340, &zero, 4);
	return true;
}

bool ri_stock_parts(const u8* globalB, u32 globalBLen, int type, const CarPart* parts[CP_NUM_SLOTS]) {
	const u8* cti = cp_car_type_info_at(globalB, globalBLen, type);
	if (!cti)
		return false;
	static Ride r;
	memset(&r, 0, sizeof r); // RideInfo::Init(type, 1, 0, 0) 0x80188e54: no parts
	r.name = (const char*)cti;
	char base[0x21];
	memcpy(base, cti + 0x20, 0x20);
	base[0x20] = 0;
	r.carHash = type == 0x23 ? 0 : cp_hash(base);
	set_stock_parts(&r);
	memcpy(parts, r.parts, sizeof r.parts);
	return true;
}

void ri_set_upgrade_part(u32 carHash, const CarPart* parts[CP_NUM_SLOTS], int slot, u32 level) {
	static Ride r;
	r.carHash = carHash;
	r.name = "";
	memcpy(r.parts, parts, sizeof r.parts);
	set_upgrade_part(&r, slot, level);
	parts[slot] = r.parts[slot];
}

// ---- The career's trade-in (UndergroundTradeCarScreen, GC Speed.elf) ---------------------------

// The performance pair of the physics extrema (s_ext[10], [11]: 140, 771) GetPerformanceMeasure(true)
// 0x8018a8b8 scales by, to 0..10 (0x80285e2c).
float ri_perf_scaled(float perf) {
	return (perf - s_ext[10]) * 10.0f / (s_ext[11] - s_ext[10]);
}

// RideInfo::MatchVisualParts 0x8018b484: the trade-in car `r` (car type `type`, spec `spec`) takes
// what it can of the player's ride `pp` (car type `ptype`, CarTypeInfo name `pname`), slot by slot
// for the slots the player has a part in (slot 0x3a never): some as they are, some as the new car's
// part of the same level and kind, some cleared; the rest stay as SetStockParts left them.
static void match_visual_parts(Ride* r, int type, const u8 spec[RI_SPEC_SIZE], const char* pname, int ptype,
                               const CarPart* const pp[CP_NUM_SLOTS]) {
	const u32 playerHash = cp_hash(pname); // bStringHash(GetCarTypeName)
	const u32 carHash = cp_hash(r->name);
	for (int s = 0; s < CP_NUM_SLOTS; s++) {
		const CarPart* p = pp[s];
		if (!p || s == 0x3a)
			continue;
		const CarPart* set = NULL;
		if (s >= 0x3b) {
			// Copied: 0x3b..0x43, 0x4b, 0x53..0x58, 0x5b..0x60, 0x63, 0x64, 0x6b, 0x6c, 0x73, 0x74;
			// 0x75..0x77 cleared; the rest left.
			if ((s >= 0x44 && s <= 0x4a) || (s >= 0x4c && s <= 0x52) || s == 0x59 || s == 0x5a ||
			    s == 0x61 || s == 0x62 || (s >= 0x65 && s <= 0x6a) || (s >= 0x6d && s <= 0x72))
				continue;
			r->parts[s] = s >= 0x75 ? NULL : p;
			continue;
		}
		if (s == 0 || (s >= 3 && s <= 5) || s == 0xc || s == 0x12 || (s >= 0x1f && s <= 0x22))
			continue;
		if (s == 0x1e || s > 0x24) {
			r->parts[s] = p;
			continue;
		}
		if (s == 0xf || s == 0x11) { // an upgraded part stays; stock: the car's first
			if (p->level != 0)
				set = p;
			else
				set = cp_get_part(carHash, s, 0, NULL, CP_ANY_LEVEL);
		} else if (s == 0xb) {
			// The same level and kind; a narrow car (0, 1, 5) from a wide one takes kind 1.
			const bool flip = type >= 0 && (type < 2 || type == 5) && ptype > 1 && ptype != 5;
			for (const CarPart* q = cp_get_part(carHash, s, 0, NULL, CP_ANY_LEVEL); q;
			     q = cp_get_part(carHash, s, 0, q, CP_ANY_LEVEL))
				if ((flip ? q->group == 1 : q->group == p->group) && q->level == p->level) {
					set = q;
					break;
				}
		} else if (s <= 0xe) { // 1, 2, 6..0xa, 0xd, 0xe: the same level and kind
			for (const CarPart* q = cp_get_part(carHash, s, 0, NULL, CP_ANY_LEVEL); q;
			     q = cp_get_part(carHash, s, 0, q, CP_ANY_LEVEL))
				if (q->level == p->level && q->group == p->group) {
					set = q;
					break;
				}
		} else if (s == 0x10) { // the brakes at the spec's brake level (path 8)
			s32 level;
			memcpy(&level, spec + 4 * 8, 4);
			const u32 brakes = cp_hash("BRAKES");
			for (set = cp_get_part(brakes, 0x10, 0, NULL, CP_ANY_LEVEL); set && set->level != (u32)level;
			     set = cp_get_part(brakes, 0x10, 0, set, CP_ANY_LEVEL)) {
			}
		} else if (s <= 0x1d) {
			// The decals (r13-0x71b4..-0x7170): by the player's decal's size (+0x12: 2 wide, 1 small)
			// and, for the wide body's door and quarter slots, its body kit's kind.
			const bool wide = p->group == 2, notSmall = p->group != 1;
			const bool wide2 = pp[6] && pp[6]->group == 2;
			static const char* const k_wide[4] = { "LEFT_DOOR", "RIGHT_DOOR", "LEFT_QUARTER", "RIGHT_QUARTER" };
			char fmt[64];
			fmt[0] = 0;
			switch (s) {
			case 0x13: snprintf(fmt, sizeof fmt, "%%s_DECAL_HOOD_RECT_%s", notSmall ? "MEDIUM" : "SMALL"); break;
			case 0x14: snprintf(fmt, sizeof fmt, "%%s_DECAL_FRONT_WINDOW_WIDE_MEDIUM"); break;
			case 0x15: snprintf(fmt, sizeof fmt, "%%s_DECAL_REAR_WINDOW_WIDE_MEDIUM"); break;
			case 0x16: snprintf(fmt, sizeof fmt, "%%s_DECAL_LEFT_DOOR_RECT_MEDIUM"); break;
			case 0x17: snprintf(fmt, sizeof fmt, "%%s_DECAL_RIGHT_DOOR_RECT_MEDIUM"); break;
			case 0x18:
				snprintf(fmt, sizeof fmt, "%%s_DECAL_LEFT_QUARTER_RECT_%s", wide || notSmall ? "MEDIUM" : "SMALL");
				break;
			case 0x19:
				snprintf(fmt, sizeof fmt, "%%s_DECAL_RIGHT_QUARTER_RECT_%s", wide || notSmall ? "MEDIUM" : "SMALL");
				break;
			default:
				if (wide)
					snprintf(fmt, sizeof fmt, "%%s_WIDE%d_DECAL_%s_RECT_MEDIUM", wide2 ? 2 : 1, k_wide[s - 0x1a]);
				break;
			}
			if (fmt[0]) {
				char b[0x100];
				snprintf(b, sizeof b, fmt, r->name); // FEngHashString 0x801014b4
				set = cp_get_part(carHash, s, cp_hash(b), NULL, CP_ANY_LEVEL);
			}
		} else { // 0x23, 0x24: a vinyl; the car's own body vinyl becomes the new car's
			if (p->group != 0x11) {
				r->parts[s] = p;
				continue;
			}
			u32 want = 0;
			for (int k = 1; k <= 5 && !want; k++) {
				char b[12];
				snprintf(b, sizeof b, "_BODY_%d", k);
				if (p->hash == cp_hash_seeded(b, playerHash))
					want = cp_hash_seeded(b, carHash);
			}
			// GetCarPart(CarType 0x23): GetCarTypeNameHash gives 0 for it, so any car's.
			for (set = cp_get_part(0, 0x1f, want, NULL, CP_ANY_LEVEL); want && set;
			     set = cp_get_part(0, 0x1f, want, set, CP_ANY_LEVEL))
				if (set->group == 0x11)
					break;
			if (!want)
				set = NULL;
		}
		r->parts[s] = set; // SetPart, NULL when there is no match
	}
}

bool ri_make_trade_ride(const u8* globalB, u32 globalBLen, int type, const u8* playerCti,
                        const CarPart* const playerParts[CP_NUM_SLOTS], const u8 playerSpec[RI_SPEC_SIZE],
                        const CarPart* out[CP_NUM_SLOTS], u8 outSpec[RI_SPEC_SIZE], float* stockPerf,
                        float* tradeDiff) {
	const u8* cti = cp_car_type_info_at(globalB, globalBLen, type);
	if (!cti || !playerCti)
		return false;
	static Ride r;
	memset(&r, 0, sizeof r); // RideInfo::Init(type, 1, 0, 0); DUMMY_SKIN1 / DUMMY_WHEEL1
	r.name = (const char*)cti;
	char base[0x21];
	memcpy(base, cti + 0x20, 0x20);
	base[0x20] = 0;
	r.carHash = type == 0x23 ? 0 : cp_hash(base);
	set_stock_parts(&r);
	set_random_paint(&r);
	u32 paint;
	memcpy(&paint, cti + 0xc5c, 4);
	const CarPart* p = cp_get_part(0, 0x1e, paint, NULL, CP_ANY_LEVEL);
	if (p)
		r.parts[0x1e] = p;
	u8 spec[RI_SPEC_SIZE];
	memset(spec, 0, sizeof spec);
	s8 cls;
	const float stock = ri_rebuild_physics(cti, spec, &cls); // GetPerformanceMeasure(false) -> +0x72c
	memcpy(spec, playerSpec, RI_SPEC_SIZE);                    // the player's upgrades
	const float perf = ri_rebuild_physics(cti, spec, &cls);    // RebuildPhysicsInfo(true)
	int ptype;
	memcpy(&ptype, playerCti + 0xc50, 4);
	match_visual_parts(&r, type, spec, (const char*)playerCti, ptype, playerParts);
	// SetPart's UpdatePartsEnabled after the last part: the wide body's door and quarter decals.
	u8 en[CP_NUM_SLOTS];
	cp_update_parts_enabled(r.name, cp_hash(r.name), r.parts, NULL, en);
	u8 pspec[RI_SPEC_SIZE];
	memcpy(pspec, playerSpec, RI_SPEC_SIZE);
	const float playerPerf = ri_rebuild_physics(playerCti, pspec, &cls);
	memcpy(out, r.parts, sizeof r.parts);
	memcpy(outSpec, spec, RI_SPEC_SIZE);
	if (stockPerf)
		*stockPerf = stock;
	// CalcTradeCashDifferential 0x800d1328: (player's - the new car's scaled measure) x 3500
	// (0x802767e4); below 0 the trade costs money.
	if (tradeDiff)
		*tradeDiff = (ri_perf_scaled(playerPerf) - ri_perf_scaled(perf)) * 3500.0f;
	return true;
}

float ri_perf_unscaled(float scaled) {
	return scaled / 10.0f * (s_ext[11] - s_ext[10]) + s_ext[10];
}
