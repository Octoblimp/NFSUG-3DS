/* NFSUG-3DS ugengine.c -- new for UG1 (TASKS.md #75): the player car's engine sound. See
 * ugengine.h for the retail functions it follows. */
#include "ugengine.h"

#include <stdarg.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "aems.h"
#include "audio.h"
#include "dbglog.h"
#include "drivecam.h"
#include "fespeech.h"
#include "mix3d.h"
#include "mixmgr.h"
#include "rideinfo.h"
#include "trackpath.h"
#include "trackworld.h"

// EAXMixMgr::AdjustVolume (mixmgr.c): every sound's volume through its car channel's level.
static bool s_postRace;
static void mix_streams(void);
static int mixv(int vol, int ch) { return mixmgr_car(vol < 0 ? 0 : vol > 0x7fff ? 0x7fff : vol, ch); }
// The tuner classes' AdjustVolume (EAXTunerCar, EAXSkids, EAXTurbo, EAXRoadNoise; the AI engines,
// shifting and nitrous through the same virtual) also give 0 in the race coordinator's PostRace (8).
static int tunerv(int vol, int ch) { return s_postRace ? 0 : mixv(vol, ch); }

static void elog(const char* fmt, ...) {
	char b[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	dbglog_line("UGEngine: ", b);
}

// g_nArrayQ15PowerTable 0x802c123c (512 words, 32767 down to 0: an equal-power fade) and the
// word after it (the next table's first, 32767), which UpdateEngineVol reads at rotation 0.
static const s16 k_q15[513] = {
	32767,32766,32766,32765,32764,32763,32761,32759,32757,32754,32751,32748,32744,32740,32736,32732,
	32727,32722,32716,32711,32705,32698,32692,32685,32677,32670,32662,32654,32645,32636,32627,32618,
	32608,32598,32588,32577,32566,32555,32543,32531,32519,32507,32494,32481,32467,32454,32439,32425,
	32410,32395,32380,32365,32349,32333,32316,32299,32282,32265,32247,32229,32211,32192,32173,32154,
	32134,32115,32094,32074,32053,32032,32011,31989,31967,31945,31922,31900,31876,31853,31829,31805,
	31781,31756,31731,31706,31680,31654,31628,31602,31575,31548,31521,31493,31465,31437,31408,31379,
	31350,31321,31291,31261,31231,31200,31169,31138,31106,31074,31042,31010,30977,30944,30911,30877,
	30844,30810,30775,30740,30705,30670,30634,30599,30562,30526,30489,30452,30415,30377,30339,30301,
	30263,30224,30185,30145,30106,30066,30026,29985,29945,29904,29862,29821,29779,29737,29694,29651,
	29608,29565,29522,29478,29434,29389,29345,29300,29254,29209,29163,29117,29071,29024,28977,28930,
	28883,28835,28787,28739,28690,28641,28592,28543,28493,28443,28393,28343,28292,28241,28190,28139,
	28087,28035,27983,27930,27877,27824,27771,27717,27663,27609,27555,27500,27445,27390,27335,27279,
	27223,27167,27111,27054,26997,26940,26882,26825,26767,26708,26650,26591,26532,26473,26414,26354,
	26294,26234,26173,26112,26051,25990,25929,25867,25805,25743,25680,25618,25555,25492,25428,25365,
	25301,25237,25172,25108,25043,24978,24912,24847,24781,24715,24649,24582,24516,24449,24382,24314,
	24247,24179,24111,24042,23974,23905,23836,23767,23697,23628,23558,23488,23417,23347,23276,23205,
	23134,23062,22991,22919,22847,22774,22702,22629,22556,22483,22409,22336,22262,22188,22114,22039,
	21965,21890,21815,21740,21664,21589,21513,21437,21360,21284,21207,21130,21053,20976,20898,20821,
	20743,20665,20587,20508,20429,20351,20272,20192,20113,20033,19953,19873,19793,19713,19632,19552,
	19471,19390,19308,19227,19145,19063,18981,18899,18817,18734,18652,18569,18486,18402,18319,18235,
	18151,18068,17983,17899,17815,17730,17645,17560,17475,17390,17304,17219,17133,17047,16961,16875,
	16788,16702,16615,16528,16441,16354,16267,16179,16091,16004,15916,15827,15739,15651,15562,15474,
	15385,15296,15206,15117,15028,14938,14848,14759,14669,14578,14488,14398,14307,14217,14126,14035,
	13944,13853,13761,13670,13578,13486,13394,13302,13210,13118,13026,12933,12841,12748,12655,12562,
	12469,12376,12283,12189,12096,12002,11908,11814,11720,11626,11532,11438,11343,11249,11154,11059,
	10964,10869,10774,10679,10584,10488,10393,10297,10202,10106,10010,9914,9818,9722,9626,9529,
	9433,9336,9240,9143,9046,8950,8853,8756,8658,8561,8464,8367,8269,8172,8074,7976,
	7879,7781,7683,7585,7487,7389,7291,7193,7094,6996,6898,6799,6700,6602,6503,6404,
	6306,6207,6108,6009,5910,5811,5711,5612,5513,5414,5314,5215,5115,5016,4916,4817,
	4717,4617,4518,4418,4318,4218,4118,4018,3918,3818,3718,3618,3518,3418,3318,3217,
	3117,3017,2917,2816,2716,2616,2515,2415,2314,2214,2113,2013,1912,1812,1711,1610,
	1510,1409,1309,1208,1107,1007,906,805,705,604,503,402,302,201,100,0,
	32767,
};

// GetAemsCarIndex 0x80134384: CarTypeInfo +0xc50 -> the AEMS car index.
static int aems_car_index(int carType) {
	static const s8 k_map[20] = { 0xf, 5, 0x11, 6, 10, 0xe, 4, 1, 0xd, 0,
		                          2, 3, 7, 8, 9, 0xb, 0xc, 0x10, 0x12, 0x13 };
	return carType >= 0 && carType < 20 ? k_map[carType] : 0;
}
// gncarclassmap 0x802bed50.
static const u8 k_classMap[20] = { 3, 2, 2, 2, 2, 0, 0, 3, 2, 2, 0, 3, 1, 1, 0, 2, 0, 0, 2, 1 };

static u32 rd32(const u8* p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static s16 rd16(const u8* p) { return (s16)(p[0] | p[1] << 8); }
static float rdf(const u8* p) { float f; u32 w = p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; memcpy(&f, &w, 4); return f; }

static struct {
	AemsBank* eng;
	AemsBank* exh;
	AemsInst inst;
	int cls, level;          // +0x1e78, +0x1e80
	u8 set[100];             // CarTypeInfo +0x9c0 + level x 100 (+0x1e90), a copy
	float gain;
	float rpm, maxRpm, thr, avgThr;
	u16 rel;
	unsigned logN;
} s_e;

static void fx_stop(void);
static void world_stop(void);
static void traffic_stop(void);
static void amb_stop(void);
static void trolley_stop(void);
static void amb_start(const char* gameDir, int track, bool reverse, bool drift);

bool ugengine_running(void) { return s_e.inst != NULL; }

void ugengine_stop(void) {
	world_stop();
	fx_stop();
	if (s_e.inst) {
		aemsRelease(s_e.inst);
		s_e.inst = NULL;
	}
	if (s_e.eng) aemsUnload(s_e.eng);
	if (s_e.exh) aemsUnload(s_e.exh);
	s_e.eng = s_e.exh = NULL;
}

bool ugengine_start(const char* gameDir, const u8* cti, const u8* spec, float gain) {
	if (!cti)
		return false;
	const int type = (int)(cti[0xc50] | cti[0xc51] << 8 | cti[0xc52] << 16 | (u32)cti[0xc53] << 24);
	const int cls = k_classMap[aems_car_index(type)];
	int level = 0;
	if (spec) {
		level = (int)(spec[8] | spec[9] << 8 | spec[10] << 16 | (u32)spec[11] << 24);  // path 2
		if (level < 0) level = 0;
		if (level > 3) level = 3;
	}
	s_e.gain = gain;
	audioSetBusVolume(AUDIO_BUS_ENGINE, gain);
	ugengine_fe_free();  // the race's memory: the garage's FE_MB goes
	if (s_e.inst && s_e.cls == cls && s_e.level == level)
		return true;
	ugengine_stop();
	char path[256];
	snprintf(path, sizeof path, "%s/SOUND/CAR_%d/ENG_UG_%d/C%dU%d_M0_ENG_MB.AEM", gameDir, cls, level, cls, level);
	s_e.eng = aemsLoad(path, AUDIO_BUS_ENGINE);
	snprintf(path, sizeof path, "%s/SOUND/CAR_%d/ENG_UG_%d/C%dU%d_M0_EXH_MB.AEM", gameDir, cls, level, cls, level);
	s_e.exh = aemsLoad(path, AUDIO_BUS_ENGINE);
	if (!s_e.eng && !s_e.exh) {
		elog("car type %d: class %d level %d -- %s missing, no engine sound", type, cls, level, path);
		return false;
	}
	s_e.cls = cls;
	s_e.level = level;
	memcpy(s_e.set, cti + 0x9c0 + level * 100, sizeof s_e.set);
	// InitializeEngine 0x8013f348: { 0, class (0..7), level (0..4), +0x240 (0..3), 0 ... }.
	int32_t p[19] = { 0 };
	p[1] = cls;
	p[2] = level;
	s_e.inst = aemsCreate(aemsClass("PLAYER_CAR"), p);
	s_e.rpm = s_e.maxRpm = 0.0f;
	s_e.thr = s_e.avgThr = 0.0f;
	s_e.rel = 0;
	elog("car type %d: class %d level %d, eng %s exh %s, vols %d/%d, rot %d/%d, pitch %d, load %.2f",
	     type, cls, level, s_e.eng ? "ok" : "-", s_e.exh ? "ok" : "-", rd16(s_e.set + 10),
	     rd16(s_e.set + 0xc), rd16(s_e.set + 0x3c), rd16(s_e.set + 0x3e), rd16(s_e.set + 0x52),
	     (double)rdf(s_e.set + 0x4c));
	return s_e.inst != NULL;
}

void ugengine_set(float rpm, float maxRpm, float throttle, u16 relAngle) {
	s_e.rpm = rpm;
	s_e.maxRpm = maxRpm;
	s_e.thr = throttle;
	s_e.rel = relAngle;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// ---- the car's effects (EAXTunerCar's EAX_CarFX family) ----------------------------------------
// Banks: LoadInGameSoundBanks 0x80132aa4's queue for the player's car (the engine folder's
// SHIFTING_*, NOS\NITROUS_0n, TURBO\TURBO_0n<A..D>, SKIDS\SKID_PAV / SKIDS_DRIFT). Each effect's
// settings are the engine block's (Initialize__9EAX_CarFX 0x8013bdec: +0x1e8c = CarTypeInfo
// +0x9c0, + level x 100), the turbo's with the turbo level (+0x1e88, upgrade path 3).
static struct {
	bool on;
	AemsBank* bank[4];        // shifting, nitrous, turbo, skids
	u8 turboSet[100];
	float turboCurve[9], turboMax, idle, max;
	// EAXShifting (+0x1c78): its instances and BeginUp/DownShift's pending Play.
	AemsInst shiftDis, shiftEng, shiftPlay;
	int gear;
	float shiftT, shiftAt, shiftEngageAt, shiftRpm;  // +0x220's clock, +0x1ca4, the engage, +0x1c60
	float lastShift;                  // MixUpdate: the last upshift engage (shiftT)
	int shiftSample;                                 // +0x1ca0: 1 up, 2 down (0 = none pending)
	// EAXNitrous (+0x10b0).
	AemsInst nos;
	bool nosOn, nosStopping;
	// EAXTurbo (+0x1160).
	AemsInst spool, blow;
	int turboState;                  // +0x1190
	float boost, drop[3];            // +0x1164 and the Average at +0x1168
	float spoolV, ratio, capT;       // +0x2b0, +0x2b4, the full-spool dip's clock
	// EAXSkids (+0x160c front, +0x1610 rear).
	AemsInst skid[2];
	bool drift, tireUp;  // the skid tables' [drift][tire upgrade level > 1]
	// EAXTires (GenerateSkidNoise): per side (right, left) the Averages, squeal timers, smooths.
	float avgF[2][5], avgB[2][5], sqT[2];
	int avgFN[2], avgBN[2], sideI[2], backT[2], skidOut[3];
	float grip[4], vloc[2], pedal;
	bool tground[4];
	int terr[4];
	// This frame's car.
	bool nitro;
	float speed, yaw, slip[4][2];
	int newGear;
	u32 rng;
} s_fx;

static void fx_release(AemsInst* i) {
	if (*i) {
		aemsRelease(*i);
		*i = NULL;
	}
}

// ---- UpdateEngineVol's extras: dyn-load, the post-shift swell, the spark chatter's duck --------
// cInterpLine (Initialize 0x8014a868, Update): a line from -> to over ms; value +0x84, done +0x88.
typedef struct {
	float from, to, ms, t, v;
	bool done;
} Interp;
static void interp_init(Interp* l, float from, float to, float ms) {
	l->from = from;
	l->to = to;
	l->ms = ms;
	l->t = 0.0f;
	l->done = ms <= 0.0f;
	l->v = l->done ? to : from;
}
static void interp_update(Interp* l, float dt) {
	if (l->done)
		return;
	l->t += dt * 1000.0f;
	if (l->t >= l->ms) {
		l->v = l->to;
		l->done = true;
	} else
		l->v = l->from + (l->to - l->from) * (l->t / l->ms);
}

static struct {
	float clock;               // +0x220
	int pov;                   // the drive camera's POV type (2 bumper)
	bool thrOn;                // +0x1e94
	float relT;                // +0x1e98: when the throttle was let go
	float pressT;              // +0x1e9c: when it was pressed (MixUpdate)
	float stopT;               // MixUpdate's under-6-mph latch (+0x1ea0), 0 = clear
	float raceTime;            // the race's clock (Race +0x14), ugengine_race_time
	float gr[8];               // CarPhysicsInfo +0x1d0: the gear ratios (0 R, 1 N, 2 first)
	// Dyn-load (+0x161c interp, +0x17c0 value, +0x17c8 offset, +0x17cc state).
	Interp dyn;
	float dynV;
	int dynAdd, dynState;
	int shiftEvent;            // fx_shift's: 1 the upshift engage, 2 a downshift
	// The post-shift swell (+0x1bd0, UpdateGearShiftState 1 -> 2).
	Interp swell;
	// EAXSparkChatter (+0xff8): state +0x1000, timer +0xffc, the duck interp +0x1020.
	AemsBank* chatBank;
	int chatIdx, chatState, chatLast;  // +0x10ac, +0x1000, iLastSparkChatter
	float chatTimer;
	Interp duck;
	int nChat;
	u32 rng;
} s_x;

static float x_rand(float m) {  // bRandom(float): 0..m
	s_x.rng = s_x.rng * 1664525u + 1013904223u;
	return (float)(s_x.rng >> 8) * (1.0f / 16777216.0f) * m;
}

void ugengine_set_pov(int povType) { s_x.pov = povType; }

static void x_stop(void) {
	if (s_x.chatBank) aemsUnload(s_x.chatBank);
	memset(&s_x, 0, sizeof s_x);
}

static void x_start(const char* gameDir, const u8* cpi) {
	x_stop();
	memcpy(s_x.gr, cpi + 0x1d0, sizeof s_x.gr);
	s_x.rng = 0x1234567u;
	s_x.duck.done = true;
	s_x.duck.v = 1.0f;
	s_x.swell.done = true;
	s_x.dyn.done = true;
	// The bank index (+0x10ac): szAfterMarketBanks 0x802beea0 type 8 index 1 at the engine level
	// (path 2): SparkChatter_00 at levels 0..1, _01 at 2..3.
	s_x.chatIdx = s_e.level >= 2;
	char path[256];
	snprintf(path, sizeof path, "%s/SOUND/CAR_%d/ENG_UG_%d/SPARKCHATTER_%02d.AEM", gameDir, s_e.cls, s_e.level,
	         s_x.chatIdx);
	s_x.chatBank = aemsLoad(path, AUDIO_BUS_ENGINE);
	elog("engine fx: dyn ramp %.3f drop %.3f add %.1f mix %.3f cruise %d ms, swell %.3f over %d ms, chatter %s",
	     (double)rdf(s_e.set + 0x40), (double)rdf(s_e.set + 0x44), (double)rdf(s_e.set + 0x48),
	     (double)rdf(s_e.set + 0x4c), (u16)rd16(s_e.set + 0x50), (double)rdf(s_e.set + 0x20), rd16(s_e.set + 0x1c),
	     s_x.chatBank ? "ok" : "-");
}

// UpdateAccel 0x801427f4 (PORT: the flag from the throttle over 0.1, not its press / release
// events) and the clock.
static void x_accel(float dt) {
	s_x.clock += dt;
	const bool on = s_e.thr > 0.1f;
	if (s_x.thrOn && !on) s_x.relT = s_x.clock;
	if (!s_x.thrOn && on) s_x.pressT = s_x.clock;
	s_x.thrOn = on;
}

// MixUpdate 0x801427f4's mix types: flat out (10) and stopped (11).
static void x_mix(float nrpm, int gear) {
	const float mph = s_fx.speed * 2.237f;
	// Flat out: the throttle held (pressed after its last release) 6 s, 6 s since a shift, over 6000
	// RPM in fifth or higher (gear 6; 0 R, 1 N), over 150 mph.
	if (s_x.thrOn && s_x.pressT > s_x.relT && s_x.clock > s_x.pressT + 6.0f && s_fx.shiftT > s_fx.lastShift + 6.0f &&
	    nrpm > 6000.0f && gear >= 6 && mph > 150.0f)
		mixmgr_set(MIX_FLAT_OUT, -1.0f, false);
	else
		mixmgr_end(MIX_FLAT_OUT);
	// Stopped: under 6 mph latches the time; 3 s on, with the race over 3 s old.
	if (mph < 6.0f) {
		if (s_x.stopT == 0.0f)
			s_x.stopT = s_x.clock > 0.0f ? s_x.clock : 1e-6f;
	} else
		s_x.stopT = 0.0f;
	if (s_x.stopT != 0.0f && s_x.clock > s_x.stopT + 3.0f && s_x.raceTime > 3.0f)
		mixmgr_set(MIX_STOPPED, -1.0f, false);
	else
		mixmgr_end(MIX_STOPPED);
}

void ugengine_race_time(float secs) { s_x.raceTime = secs; }
void ugengine_post_race(bool on) { s_postRace = on; }

// MixUpdate's type 7: SetMixType(7, DAT_8027f518 -1: its own fade-in) / EndMixType(7).
void ugengine_jump_zone(int zone) {
	if (zone == 6 || zone == 7)
		mixmgr_set(MIX_7, -1.0f, false);
	else
		mixmgr_end(MIX_7);
}

// GenerateRampUpTime 0x8013fb1c: settings +0x40 / |the gear's ratio| x 1000 (N: first's; under
// 0.01: first's).
static float dyn_ramp(int gear) {
	float r = __builtin_fabsf(gear == 1 || gear < 0 || gear > 7 ? s_x.gr[2] : s_x.gr[gear]);
	if (r < 0.01f) r = __builtin_fabsf(s_x.gr[2]);
	return r > 0.0f ? rdf(s_e.set + 0x40) / r * 1000.0f : 0.0f;
}

static float dyn_min_rpm(int gear) { return gear < 4 ? 5000.0f : 6000.0f; }  // DYN_LD_MIN_RPM

static void dyn_resume(int gear) {  // ResumeInit
	s_x.dynState = 1;
	interp_init(&s_x.dyn, s_x.dynV, 1.0f, dyn_ramp(gear) * (1.0f - s_x.dynV));
}

// DynLoadUpdate (EAXTunerCar vtable +0x11c) and the shift hooks (ShiftPauseInit at the upshift's
// engage, DownShiftRevInit on the downshift).
static void x_dyn(float nrpm, int gear, float dt) {
	if (s_x.shiftEvent == 1 && s_x.dynState != 2 && nrpm >= dyn_min_rpm(gear)) {
		s_x.dynState = 2;  // ShiftPauseInit: hold
		interp_init(&s_x.dyn, s_x.dynV, s_x.dynV, 0.0f);
	} else if (s_x.shiftEvent == 2 && s_x.dynState != 5 && s_x.dynV <= 0.65f) {
		s_x.dynState = 5;  // DownShiftRevInit: to 0.65 over DOWN_SHIFTING_REV_RAMP_TIME 215 ms
		interp_init(&s_x.dyn, s_x.dynV, 0.65f, 215.0f);
	}
	s_x.shiftEvent = 0;
	interp_update(&s_x.dyn, dt);
	s_x.dynV = s_x.dyn.v;
	s_x.dynAdd = (int)(rdf(s_e.set + 0x48) * s_x.dynV);
	switch (s_x.dynState) {
	case 0:
		dyn_resume(gear);
		break;
	case 2: {  // ShiftResumeInit
		const float ramp = dyn_ramp(gear);
		float from = s_x.dynV - rdf(s_e.set + 0x44);
		from = from < 0 ? 0 : from > 1 ? 1 : from;
		s_x.dynState = 1;
		interp_init(&s_x.dyn, from, 1.0f, ramp - ramp * from);
		break;
	}
	case 3:  // ShouldResume
		if (nrpm >= dyn_min_rpm(gear) && s_x.thrOn) dyn_resume(gear);
		break;
	case 5:
		if (s_x.dyn.done) s_x.dynState = 0;
		break;
	default:  // ShouldCruise -> CruiseInit
		if (nrpm < dyn_min_rpm(gear) || (!s_x.thrOn && s_x.clock > s_x.relT + 0.5f)) {
			float from = s_x.dynV > 0.7f ? s_x.dynV - 0.1f : s_x.dynV;
			from = from < 0 ? 0 : from > 1 ? 1 : from;
			s_x.dynState = 3;
			interp_init(&s_x.dyn, from, 0.0f, (u16)rd16(s_e.set + 0x50) * from);
		}
		break;
	}
}

static float slope(float x, float x0, float x1, float y0, float y1);

// UpdateBlipFX 0x8013c1d4 / EAXSparkChatter::Play 0x8013bee4: FX_SPARKCHATTER { sample, volume,
// pitch 0x1000, azimuth, rotation, rpm, MPH, 0 }, a one-shot released at once.
static void x_chatter(float nrpm, int rot, float dt) {
	static const int k_min[2] = { 0x4650, 0x6978 }, k_max[2] = { 0x7b0c, 0x7fff };  // MIN / MAX_VOL_BLIP
	static const int k_duckMs[2] = { 300, 120 };  // BLIP_ENGINE_DUCK_RAMP_TIME
	interp_update(&s_x.duck, dt);
	if (s_x.thrOn || nrpm <= 2000.0f) {
		s_x.chatState = 0;
		s_x.chatTimer = 0.0f;
	} else if (s_x.chatState == 0) {
		s_x.chatState = 1;
		s_x.chatTimer = x_rand(1.45f) + 0.25f;
	} else if (s_x.chatState == 2) {
		// x SparkChatterFrequentySlope 0x80342664 (the static init 0x80158e58: 2 at 2000 rpm to 1
		// at 8000): the blips come closer together as the revs rise. (SparkChatterIntensitySlope,
		// 0 .. 127 over the same revs, is updated in Play 0x8013bf3c and its value dropped.)
		s_x.chatState = 1;
		s_x.chatTimer = (x_rand(1.0f) * 1.45f + 0.05f) * slope(nrpm, 2000.0f, 8000.0f, 2.0f, 1.0f);
	} else if ((s_x.chatTimer -= dt) < 0.0f) {
		const int i = s_x.chatIdx;
		const float f = nrpm >= 3000.0f ? nrpm / 9000.0f : 0.0f;
		const int vol = (int)((k_min[i] + x_rand((float)(k_max[i] - k_min[i]))) * f);
		s_x.chatState = 2;
		s_x.chatLast = (s_x.chatLast + 1) % 5;
		int32_t p[8] = { s_x.chatLast, clampi(vol, 0, 0x7fff), 0x1000, 0, clampi(rot, 0, 0x400),
			             clampi((int)nrpm, 0, 10000), clampi((int)(s_fx.speed * 2.237f), 0, 250), 0 };
		AemsInst one = aemsCreate(aemsClass("FX_SPARKCHATTER"), p);
		if (one) {
			aemsRelease(one);
			s_x.nChat++;
		}
		interp_init(&s_x.duck, 0.4f, 1.0f, (float)k_duckMs[i]);
	}
}

static void fx_stop(void) {
	x_stop();
	fx_release(&s_fx.shiftDis);
	fx_release(&s_fx.shiftEng);
	fx_release(&s_fx.shiftPlay);
	fx_release(&s_fx.nos);
	fx_release(&s_fx.spool);
	fx_release(&s_fx.blow);
	fx_release(&s_fx.skid[0]);
	fx_release(&s_fx.skid[1]);
	for (int k = 0; k < 4; k++)
		if (s_fx.bank[k]) aemsUnload(s_fx.bank[k]);
	memset(&s_fx, 0, sizeof s_fx);
}

static int spec_level(const u8* spec, int path) {
	if (!spec)
		return 0;
	const u8* p = spec + path * 4;
	return clampi((int)(p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24), 0, 3);
}

void ugengine_fx_start(const char* gameDir, const u8* cti, const u8* spec, int turboLetter, bool drift) {
	fx_stop();
	if (!s_e.inst || !cti)
		return;
	static const char* const k_shift[3] = { "SML", "MED", "LRG" };
	char path[256];
	// The engine folder's shifting bank: SML at level 0, MED at 1..2, LRG at 3 (as staged).
	const int sz = s_e.level == 0 ? 0 : s_e.level == 3 ? 2 : 1;
	snprintf(path, sizeof path, "%s/SOUND/CAR_%d/ENG_UG_%d/SHIFTING_%s_MB.AEM", gameDir, s_e.cls, s_e.level,
	         k_shift[sz]);
	s_fx.bank[0] = aemsLoad(path, AUDIO_BUS_ENGINE);
	// The queue's type 8 index 0 at the nitrous level (path 4): szAfterMarketBanks 0x802beea0 gives
	// nitrous_00 at levels 0..1, _01 at 2..4 (Speed.exe's table is the same).
	snprintf(path, sizeof path, "%s/SOUND/NOS/NITROUS_%02d_MB.AEM", gameDir, spec_level(spec, 4) >= 2);
	s_fx.bank[1] = aemsLoad(path, AUDIO_BUS_ENGINE);
	// Initialize 0x8013aaf4: a turbo only when the CarPhysicsInfo's TurboTorqueCurve (+0x224, nine
	// floats) has a value above 0; +0x1198 = its peak / 0.25.
	u8 cpi[0x2b0];
	static const u8 k_stock[RI_SPEC_SIZE];
	ri_build_cpi(cti, spec ? spec : k_stock, cpi, NULL);
	x_start(gameDir, cpi);
	memcpy(&s_fx.idle, cpi + 0x1f0, 4);
	memcpy(&s_fx.max, cpi + 0x1f8, 4);
	memcpy(s_fx.turboCurve, cpi + 0x224, sizeof s_fx.turboCurve);
	for (int k = 0; k < 9; k++)
		if (s_fx.turboCurve[k] > s_fx.turboMax) s_fx.turboMax = s_fx.turboCurve[k];
	const int turboLevel = spec_level(spec, 3);
	if (s_fx.turboMax > 0.0f) {
		// The queue's type 0xe: index DriverInfo +0x42d (RideInfo +0x425, FECarConfig +0x0c) clamped
		// to 0..3, the turbo level (path 3); szTurboLoadBanks 0x802bef6c[index x 5 + level]: 00 at
		// levels 0..1, 01 at 2, 02 at 3..4, and index 0 has no letter (then A, B, C; D is unused).
		static const char* const k_letter[4] = { "", "A", "B", "C" };
		const int li = turboLetter < 0 ? 0 : turboLetter > 3 ? 3 : turboLetter;
		snprintf(path, sizeof path, "%s/SOUND/TURBO/TURBO_%02d%s_MB.AEM", gameDir,
		         turboLevel <= 1 ? 0 : turboLevel == 2 ? 1 : 2, k_letter[li]);
		s_fx.bank[2] = aemsLoad(path, AUDIO_BUS_ENGINE);
		memcpy(s_fx.turboSet, cti + 0x9c0 + turboLevel * 100, sizeof s_fx.turboSet);
	}
	snprintf(path, sizeof path, "%s/SOUND/SKIDS/%s%s_MB.AEM", gameDir, drift ? "SKIDS_DRIFT" : "SKID_PAV",
	         spec_level(spec, 7) >= 2 ? "2" : "");
	s_fx.bank[3] = aemsLoad(path, AUDIO_BUS_ENGINE);
	s_fx.drift = drift;
	s_fx.tireUp = spec_level(spec, 7) >= 2;
	s_fx.gear = -1;
	s_fx.on = true;
	s_fx.rng = 0x2545f491u;
	// InitializeSkids 0x8013cf90 + Play__8EAXSkids 0x8013ca60: two FX_SKID instances, idle.
	if (s_fx.bank[3])
		for (int k = 0; k < 2; k++) {
			int32_t p[14] = { 0 };
			p[7] = drift;
			p[8] = p[9] = p[10] = 0x1000;
			s_fx.skid[k] = aemsCreate(aemsClass("FX_SKID"), p);
		}
	elog("fx: shift %s, nitrous %s, turbo %s (peak %.1f, level %d, letter %d), skids %s%s", s_fx.bank[0] ? "ok" : "-",
	     s_fx.bank[1] ? "ok" : "-", s_fx.bank[2] ? "ok" : "-", (double)s_fx.turboMax, turboLevel, turboLetter,
	     s_fx.bank[3] ? "ok" : "-", drift ? " (drift)" : "");
}

void ugengine_fx_set(int gear, bool nitro, float speed, float yaw, const float slip[4][2]) {
	s_fx.newGear = gear;
	s_fx.nitro = nitro;
	s_fx.speed = speed;
	s_fx.yaw = yaw;
	memcpy(s_fx.slip, slip, sizeof s_fx.slip);
}

// EAXShifting's one-shots (PlayDisengageSnd 0x8013e1f4, PlayEngageSnd 0x8013e480, Play 0x8013e648):
// FX_SHIFTING_01 { sample, volume, pitch 0x1000, azimuth, disengage, flag }.
static void shift_play(AemsInst* slot, int sample, int vol, int dis) {
	fx_release(slot);
	int32_t p[6] = { clampi(sample, 0, 2), tunerv(vol, MIX_CAR_ENGINE), 0x1000, 0, dis, 0 };
	*slot = aemsCreate(aemsClass("FX_SHIFTING_01"), p);
}

// PlayDisengageSnd / PlayEngageSnd: SHIFTING_ATTACK_VOL (r13-0x6e88, 0x5208) x
// ShiftingAttackVolSlope 0x803425f4 >> 15 (the static init 0x80158dbc: 26000 at 4000 rpm to 32767
// at 7000). Both play only from 7000 rpm (0x8027f2fc), where the Slope is at its top.
static int shift_attack(float nrpm) {
	return (int)(0x5208 * (int)slope(nrpm, 4000.0f, 7000.0f, 26000.0f, 32767.0f)) >> 15;
}

static void fx_shift(float nrpm, float dt) {
	s_fx.shiftT += dt;
	const int g = s_fx.newGear;
	if (s_fx.gear >= 2 && g > s_fx.gear) {
		// BeginUpShift 0x8013e914: from 3000 up; the pending Play after settings +0x24 s.
		if (nrpm >= 3000.0f) {
			s_fx.shiftRpm = nrpm;
			s_fx.shiftSample = 1;
			s_fx.shiftAt = s_fx.shiftT + rdf(s_e.set + 0x24);
			// UpdateGearShiftState's 1 -> 2 (the RPM drop's line, settings +0x16 ms) engages.
			s_fx.shiftEngageAt = s_fx.shiftT + rd16(s_e.set + 0x16) * 0.001f;
			if (nrpm >= 7000.0f)  // DAT_8027f2fc
				shift_play(&s_fx.shiftDis, 1, shift_attack(nrpm), 1);
		}
	} else if (s_fx.gear >= 3 && g >= 2 && g < s_fx.gear) {
		// BeginDownShift 0x8013e9c8: the pending Play after settings +0x38 s.
		s_fx.shiftRpm = nrpm;
		s_fx.shiftSample = 2;
		s_fx.shiftAt = s_fx.shiftT + rdf(s_e.set + 0x38);
		s_fx.shiftEngageAt = 0.0f;
		// PORT: DownShiftRevInit runs at the state machine's 3 -> 4; here at the downshift.
		s_x.shiftEvent = 2;
	}
	s_fx.gear = g;
	if (s_fx.shiftEngageAt > 0.0f && s_fx.shiftT >= s_fx.shiftEngageAt) {
		s_fx.shiftEngageAt = 0.0f;
		if (s_fx.shiftRpm >= 7000.0f)  // DAT_8027f314 on +0x1c60
			shift_play(&s_fx.shiftEng, 0, shift_attack(s_fx.shiftRpm), 0);
		// The same step's ShiftPauseInit and the post-shift swell: settings +0x20 -> 0 over +0x1c ms.
		s_x.shiftEvent = 1;
		s_fx.lastShift = s_fx.shiftT;
		// UpdateGearShiftState 1: ReceiveTrigger(Env_ShiftAttack) on the engine's channel.
		mixmgr_envelope(MIX_CAR_ENGINE, &mix_env_shift_attack, mix_env_shift_attack.v1, mix_env_shift_attack.v2);
		interp_init(&s_x.swell, rdf(s_e.set + 0x20), 0.0f, rd16(s_e.set + 0x1c));
	}
	if (s_fx.shiftSample && s_fx.shiftT > s_fx.shiftAt) {
		// Play: settings +8 x the power table at 512 - (0.1 + 0.9 x RPM 1500..8000) x 512.
		float f = (nrpm - 1500.0f) / 6500.0f;
		f = f < 0 ? 0 : f > 1 ? 1 : f;
		const int idx = clampi((int)(512.0f - (f * 0.9f + 0.1f) * 512.0f), 0, 511);
		shift_play(&s_fx.shiftPlay, s_fx.shiftSample, (rd16(s_e.set + 8) * 0x7fff >> 15) * k_q15[idx] >> 15, 0);
		s_fx.shiftSample = 0;
	}
}

// UpdateNitrous 0x8013c7fc / EAXNitrous Play 0x8013c4c4, Stop 0x8013c67c, Update 0x8013c718:
// FX_NITROUS_01 { variant, volume (settings +6), pitch 0x1000, rotation, stop }.
static void fx_nitrous(int rot) {
	int32_t p[5] = { 0, tunerv(rd16(s_e.set + 6), MIX_CAR_NITROUS), 0x1000, rot, 0 };
	if (!s_fx.nosOn && s_fx.nitro) {
		fx_release(&s_fx.nos);
		s_fx.nos = aemsCreate(aemsClass("FX_NITROUS_01"), p);
		s_fx.nosOn = true;
		s_fx.nosStopping = false;
		mixmgr_set(MIX_NITROUS, -1.0f, false);
	} else if (s_fx.nosOn && !s_fx.nitro) {
		mixmgr_end(MIX_NITROUS);
		p[4] = 1;
		if (s_fx.nos) aemsSetMemberData(s_fx.nos, p);
		s_fx.nosOn = false;
		s_fx.nosStopping = true;
	} else if (s_fx.nos) {
		p[4] = s_fx.nosStopping;
		aemsSetMemberData(s_fx.nos, p);
		if (s_fx.nosStopping && aemsRefCount(s_fx.nos) < 2)
			fx_release(&s_fx.nos);
	}
}

// UpdateTurboFX 0x8013df58, EAXTurbo UpdateSpool 0x8013db60 / PlaySpl 0x8013d8f4 / PlayBlowoff
// 0x8013d4c4: FX_TURBO_01 { sample, volume, pitch, azimuth, rotation, RPM }.
static void fx_turbo(float nrpm, int rot, float dt) {
	// UpdateCarPhysics 0x80142a84: +0x1164 = GetTurboBoost / (peak / 0.25), its drop averaged.
	// PORT: carsim has no turbo pressure; the curve at this RPM x the throttle.
	float x = s_fx.max > s_fx.idle ? (s_e.rpm - s_fx.idle) / (s_fx.max - s_fx.idle) * 8.0f : 0.0f;
	x = x < 0 ? 0 : x > 8 ? 8 : x;
	const int i = x >= 8 ? 7 : (int)x;
	const float boost = (s_fx.turboCurve[i] + (s_fx.turboCurve[i + 1] - s_fx.turboCurve[i]) * (x - i)) * s_e.thr;
	const float nb = boost / (s_fx.turboMax / 0.25f);
	s_fx.drop[2] = s_fx.drop[1];
	s_fx.drop[1] = s_fx.drop[0];
	s_fx.drop[0] = s_fx.boost - nb;
	s_fx.boost = nb;
	// PORT: the Average's value as the three frames' total, on this 0..0.25 scale.
	const float drop = s_fx.drop[0] + s_fx.drop[1] + s_fx.drop[2];
	const float cap0 = rdf(s_fx.turboSet + 0x10);
	// UpdateSpool (per 60 Hz frame in retail; dt-scaled here).
	const float fr = dt * 60.0f;
	if (s_fx.boost <= 0.01f)
		s_fx.spoolV -= 0.5f * fr;
	else
		s_fx.spoolV += s_fx.boost * fr;
	if (s_fx.spoolV < 0) s_fx.spoolV = 0;
	if (s_fx.spoolV > cap0) s_fx.spoolV = cap0;
	float rf = (nrpm - 1000.0f) / 100.0f;
	rf = rf < 0 ? 0 : rf > 1 ? 1 : rf;
	const float cap = cap0 * (rf * 0.6f + 0.4f);
	if (s_fx.spoolV > cap) s_fx.spoolV = cap;
	s_fx.ratio = cap0 > 0.0f ? s_fx.spoolV / cap0 : 0.0f;
	int vol = (int)(s_fx.ratio * 32767.0f) * rd16(s_fx.turboSet) >> 15;
	// At the cap the whine dips: the power table at 0 for 1 s, then to 307.2 over 2 s.
	if (cap > 0.0f && s_fx.spoolV >= cap) {
		s_fx.capT += dt;
		const float t = s_fx.capT < 1.0f ? 0.0f : s_fx.capT > 3.0f ? 307.2f : (s_fx.capT - 1.0f) * 153.6f;
		vol = vol * k_q15[(int)t] >> 15;
	} else
		s_fx.capT = 0.0f;
	int32_t p[6] = { 0, tunerv(vol, MIX_CAR_TURBO), clampi((int)(s_fx.ratio * 1024.0f), 0, 0x2000), 0, rot,
		             clampi((int)nrpm, 0, 10000) };
	if (!s_fx.spool)
		s_fx.spool = aemsCreate(aemsClass("FX_TURBO_01"), p);
	else
		aemsSetMemberData(s_fx.spool, p);
	// The blow-off: armed once the load (+0x1f10) passes r13-0x6fe0 (PORT: 50, not read), fired
	// when the boost falls by more than 0.2's share, done when its instance is.
	if (s_fx.blow && aemsRefCount(s_fx.blow) < 2)
		fx_release(&s_fx.blow);
	if (s_fx.turboState == 0) {
		if (s_e.avgThr > 50.0f) s_fx.turboState = 1;
	} else if (s_fx.turboState == 1) {
		if (drop > 0.2f * 0.25f) {
			s_fx.turboState = 2;
			int sample = 1;
			if (s_fx.ratio > 0.75f) {  // DAT_8027f298
				s_fx.rng = s_fx.rng * 1664525u + 1013904223u;
				sample = 2 + (int)(s_fx.rng >> 31);
			}
			int32_t b[6] = { sample, tunerv((int)(rd16(s_fx.turboSet + 4) * s_fx.ratio), MIX_CAR_TURBO), 0xfff, 0,
				             rot, clampi((int)nrpm, 0, 10000) };
			fx_release(&s_fx.blow);
			s_fx.blow = aemsCreate(aemsClass("FX_TURBO_01"), b);
			s_fx.spoolV = 0.0f;  // ResetSpool
		}
	} else if (!s_fx.blow)
		s_fx.turboState = 0;
}

// UpdateSkidFX 0x8013d14c / EAXSkids::Update 0x8013cc60: FX_SKID { three volumes, the forward,
// side and back skids (0..0x400), the azimuth, the drift flag, 0x1000 x 3, |yaw| deg, MPH, 0 }.
// The skids come from EAXTires::GenerateSkidNoise 0x8014374c, per side (right = wheels FR RR into
// +0x160c, left = FL RL into +0x1610). Its tables are [drift][tire upgrade level > 1].
static const float k_fwdSens[4] = { 1.81f, 1.81f, 0.64f, 0.64f };    // gfTireForwardSkidSensitiviy
static const float k_maxFwd[4] = { 11.0f, 11.0f, 12.3f, 12.3f };     // gfMaxForwardSkid
static const float k_minFwd[4] = { 0.64f, 0.64f, 1.9f, 1.9f };       // gfMinForwardSkid
static const float k_backSens[4] = { 1.21f, 1.21f, 0.76f, 0.76f };   // gfTireBackSkidSensitiviy
static const float k_maxBack[4] = { 9.0f, 9.0f, 13.5f, 13.5f };      // gfMaxBackSkid
static const float k_minBack[4] = { 0.57f, 0.57f, 1.73f, 1.73f };    // gfMinBackSkid
static const float k_sqUse[4] = { 0.55f, 0.29f, 0.5f, 0.5f };        // gfTractionUsageForSqual
static const float k_sqTime[4] = { 0.15f, 0.15f, 0.12f, 0.12f };     // gfTimeBeforeSqualBegins
static const int k_sqInc[4] = { 29, 22, 20, 20 };                    // giMaxIncrementOnSquals
static const float k_sideMix[4] = { 0.85f, 0.85f, 0.419f, 0.419f };  // gfSideSkid_TRACTION_VS_SLIP_Mix
static const float k_backMix[4] = { 0.65f, 0.65f, 0.775f, 0.775f };  // gfBackSkid_TRACTION_VS_SLIP_Mix
static const float k_yawStart[4] = { 0.25f, 0.25f, 0.31f, 0.31f };   // SIDE_SKID_STARTING_YAW_ANGLE
static const float k_yawPeak[4] = { 0.4f, 0.4f, 0.6f, 0.6f };        // SIDE_SKID_PEAK_YAW_ANGLE
// giSqualReleaseFactor 60, giMaxIncrementOnBackTraction 30, giBackReleaseFactor 39 (all four);
// gfSideSkid_RLBalance 0.5 (all four).

// smooth<int> 0x80143... : toward the target by at most `inc` up / `rel` down.
static int skid_smooth(int cur, int target, int inc, int rel) {
	if (target > cur) return cur + inc < target ? cur + inc : target;
	return cur - rel > target ? cur - rel : target;
}

// Average::Record with 5 samples; the mean of those recorded.
static float skid_avg(float* ring, int* n, float v) {
	ring[*n % 5] = v;
	(*n)++;
	const int c = *n < 5 ? *n : 5;
	float s = 0;
	for (int i = 0; i < c; i++) s += ring[i];
	return s / c;
}

static void fx_skids(float dt) {
	const int t = (s_fx.drift ? 2 : 0) + s_fx.tireUp;  // param_1[10] * 4 + param_1[0xb] * 8
	static const int k_side[2][2] = { { 1, 2 }, { 0, 3 } };  // right FR RR, left FL RL
	// GetTireParameters: each side's slip (Car +0x370) over its wheels on the ground.
	float sx[2] = { 0, 0 }, sy[2] = { 0, 0 };
	for (int k = 0; k < 2; k++)
		for (int j = 0; j < 2; j++) {
			const int w = k_side[k][j];
			if (!s_fx.tground[w]) continue;
			sx[k] += s_fx.slip[w][0];
			sy[k] += s_fx.slip[w][1];
		}
	const float lat = __builtin_fabsf(s_fx.vloc[1]);
	const float rev = s_fx.vloc[0] <= 0.0f ? __builtin_fabsf(s_fx.vloc[0]) : 0.0f;
	// The yaw slopes (RegYawAngleToSideSkidTable / DriftYawAngleToSideSkidTable): 0..1 over
	// STARTING..PEAK at the upgrade level, the drift race's row for drift.
	const float ayaw = __builtin_fabsf(s_fx.yaw);
	const float ys = (ayaw - k_yawStart[t]) / (k_yawPeak[t] - k_yawStart[t]);
	const float yawSkid = (ys < 0 ? 0 : ys > 1 ? 1 : ys) * (1.0f - k_sideMix[t]);
	const bool pedal = s_fx.pedal > 0.15f;  // max(CarDriver +0x1bc, +0x1c0) > DAT_8027fc48
	int out[2][3];
	for (int k = 0; k < 2; k++) {
		// Forward: the positive slip x sensitivity, clamped, averaged, 0..1024.
		float f = sx[k] > 0.0f ? sx[k] * k_fwdSens[t] : 0.0f;
		if (f < k_minFwd[t]) f = k_minFwd[t];
		if (f > k_maxFwd[t]) f = k_maxFwd[t];
		const float fa = skid_avg(s_fx.avgF[k], &s_fx.avgFN[k], f);
		out[k][0] = (int)((fa - k_minFwd[t]) * 1024.0f / (k_maxFwd[t] - k_minFwd[t]));
		// The squeal: the side's larger traction use above gfTractionUsageForSqual for
		// gfTimeBeforeSqualBegins, above 0.5 m/s.
		int sq = 0;
		if (s_fx.speed > 0.5f) {
			const float g0 = s_fx.grip[k_side[k][0]], g1 = s_fx.grip[k_side[k][1]];
			if (g0 > k_sqUse[t] || g1 > k_sqUse[t]) {
				s_fx.sqT[k] += dt;
				if (s_fx.sqT[k] > k_sqTime[t])
					sq = (int)(((g0 > g1 ? g0 : g1) - k_sqUse[t]) * 1024.0f / (1.0f - k_sqUse[t]));
			} else
				s_fx.sqT[k] = 0.0f;
		}
		// Side: the sideways speed share x the squeal, smoothed, plus the yaw slope; the side away
		// from the yaw at gfSideSkid_RLBalance.
		s_fx.sideI[k] = skid_smooth(s_fx.sideI[k], (int)(lat * k_sideMix[t] * (float)sq), k_sqInc[t], 60);
		float side = yawSkid * 1024.0f + (float)s_fx.sideI[k];
		if (k == 0 ? s_fx.yaw <= 0.0f : s_fx.yaw > 0.0f) side *= 0.5f;
		out[k][1] = (int)side;
		// Back: slip y when the slip x is negative, clamped, 0..1024, averaged; mixed with the
		// reversing speed x the squeal (both only on a brake).
		float b = sx[k] < 0.0f ? __builtin_fabsf(sy[k] * k_backSens[t]) : 0.0f;
		if (b < k_minBack[t]) b = k_minBack[t];
		if (b > k_maxBack[t]) b = k_maxBack[t];
		int ba = (int)skid_avg(s_fx.avgB[k], &s_fx.avgBN[k],
		                       (float)(int)((b - k_minBack[t]) * 1024.0f / (k_maxBack[t] - k_minBack[t])));
		int bt = (int)(rev * k_backMix[t] * (float)sq);
		if (!pedal) ba = bt = 0;
		s_fx.backT[k] = skid_smooth(s_fx.backT[k], bt, 30, 39);
		out[k][2] = (int)((float)ba * (1.0f - k_backMix[t])) + (int)((float)s_fx.backT[k] * k_backMix[t]);
	}
	// EAXSkids::Update: MASTER_SKID_VOL x SKID_FWD / BCK / SIDE_VOL (0x7fff each) >> 15, x
	// SKID_QUIET_TERRAIN_TYPE_SCALE (0x2d3b) on the quiet terrains (8, 9, 14, 15, 22).
	for (int k = 0; k < 2; k++) {
		if (!s_fx.skid[k])
			continue;
		const int tt = s_fx.terr[k_side[k][0]];
		int vol = 0x7fff * 0x7fff >> 15;
		if (tt == 8 || tt == 9 || tt == 14 || tt == 15 || tt == 22) vol = vol * 0x2d3b >> 15;
		vol = tunerv(vol, MIX_CAR_SKIDS);
		int32_t p[14] = { vol, vol, vol, clampi(out[k][0], 0, 0x400), clampi(out[k][1], 0, 0x400),
			              clampi(out[k][2], 0, 0x3ff), 0, s_fx.drift, 0x1000, 0x1000, 0x1000,
			              clampi((int)(ayaw * 57.2957763671875f), 0, 180), clampi((int)(s_fx.speed * 2.237f), 0, 1000),
			              0 };
		aemsSetMemberData(s_fx.skid[k], p);
	}
	s_fx.skidOut[0] = out[0][0] > out[1][0] ? out[0][0] : out[1][0];
	s_fx.skidOut[1] = out[0][1] > out[1][1] ? out[0][1] : out[1][1];
	s_fx.skidOut[2] = out[0][2] > out[1][2] ? out[0][2] : out[1][2];
}

void ugengine_fx_tires(const float grip[4], const bool ground[4], const int terrain[4], const float vloc[2],
                       float pedal) {
	for (int w = 0; w < 4; w++) {
		s_fx.grip[w] = __builtin_fabsf(grip[w]);
		s_fx.tground[w] = ground[w];
		s_fx.terr[w] = terrain[w];
	}
	s_fx.vloc[0] = vloc[0];
	s_fx.vloc[1] = vloc[1];
	s_fx.pedal = pedal;
}

static void fx_update(float nrpm, int rot, float dt) {
	if (!s_fx.on)
		return;
	if (s_fx.bank[0]) fx_shift(nrpm, dt);
	if (s_fx.bank[1]) fx_nitrous(rot);
	if (s_fx.bank[2]) fx_turbo(nrpm, rot, dt);
	if (s_fx.bank[3]) fx_skids(dt);
	if (s_e.logN % 300 == 1)
		elog("fx: gear %d nos %d turbo %d spool %.2f, skids %d %d %d yaw %d", s_fx.gear, s_fx.nosOn, s_fx.turboState,
		     (double)s_fx.ratio, s_fx.skidOut[0], s_fx.skidOut[1], s_fx.skidOut[2],
		     (int)(__builtin_fabsf(s_fx.yaw) * 57.3f));
}

// ---- the world's sounds: road noise, wind, collisions, the AI racers' engines --------------------
// Banks: LoadInGameSoundBanks's IG_GLOBAL part (ROADNOISE_00_MB, WIND_00_MB, IMPACT_MB, SCRAPE_MB)
// and, for each AI racer, its class / level's ENG / EXH (EAXAITunerCar runs the same PLAYER_CAR
// class as the player's car with its own class and level).
#define UG_AI_MAX  4
#define UG_COLL_MAX 6
#define UG_BANKS_MAX 6

typedef struct {
	int witness;
	float start;          // the Collision's start: a new one in the same witness slot is another
	bool seen, carHit, impactDone;
	bool inited;          // Initialize has run (+0x204)
	int type;            // +0x348 GetSurfaceType (Initialize's)
	int car;              // +0x334, -1 none
	float normal0[3];     // +0x228 Collision +0x54 at Initialize
	AemsInst impact, scrape;
	AemsInst roll;        // stSmokableCollision +0x378: a WATER_DRUM's roll (FX_ROADNOISE 3)
	int smoke;            // stSmokableCollision: the Smokeable's slot, -1 another kind
	float point[3];       // where it began (the roll's 3D mix)
	float fade;           // SetUpCollisionEnding's scrape fade (cInterpLine 1 -> 0), 1 = none
	int sample;
	int32_t scrapeP[5];  // the scrape's last member data
} UgColl;

static struct {
	bool on;
	AemsBank* road;
	AemsBank* wind;
	AemsBank* impact;
	AemsBank* scrape;
	// The listener (the camera's eye and its bearing) and the player's car.
	float eye[3];
	u16 eyeYaw;
	float pos[3], vel[3];
	u16 heading;
	int terrain[4];
	bool ground[4];
	// EAXRoadNoise (left: wheels FL / RL, right: FR / RR).
	AemsInst roadLoop[2], roadTrans[2];
	int loop[2], lastTerrain[2];
	bool lastGround[2];
	// EAXS_WindNoise.
	AemsInst windInst;
	// stSoundCollision / EAXCollision.
	UgColl coll[UG_COLL_MAX];
	int impCounter[5];    // r13-0x6f20 / -0x6f1c / -0x6f18 / -0x6f14 / -0x6f10's round robins
	// BeginImpact's LastImpactNormal 0x80342718 / LastImpactPosition 0x80342728 (Collision +0x54 /
	// +0x24 of the last impact begun).
	float lastImpN[3], lastImpP[3];
	int smkCounter[11];   // GetSmokaebleImpactSndMapping's, r13-0x6f54 .. -0x6f2c
	// EAXAITunerCar.
	struct {
		bool on;
		int cls, level;
		u8 set[100];
		AemsInst inst;
		float rpm, maxRpm, thr, avgThr, pos[3];
		int stagger;      // +0x1f50
		float dist;       // the last frame's distance (CalcDist's +0x88), < 0 none yet
	} ai[UG_AI_MAX];
	struct {
		int cls, level;
		AemsBank* eng;
		AemsBank* exh;
	} bank[UG_BANKS_MAX];
	int nBanks, staggerNext;
	unsigned logN;
} s_w;

#define UG_TRAFFIC_MAX 8
static struct {
	AemsBank* env;
	struct {
		bool seen;
		int type;
		float pos[3], vel[3];
		AemsInst horn, driveBy;
		int hornId;
		float hornStart, hornLen;  // +0x2f4, +0x2ec
		float hornEnd;             // +0x2f8: when the last honk ended
		float lastCheck;           // +0x30c: the last failed 30% roll
		float lastDriveBy;         // +0x2f0
	} car[UG_TRAFFIC_MAX];
	float clock;                   // +0x220 (the race's time)
	float lastHonk;                // r13-0x6fec: any traffic car's last honk
	float pvel[3];                 // the player's velocity (Car +0x6c)
	u32 rng;
	int honks, driveBys;
	bool paused;                   // ugengine_mute: the pause menu is up
} s_tr;

static void bo_stop(void);

static void world_stop(void) {
	for (int k = 0; k < 2; k++) {
		fx_release(&s_w.roadLoop[k]);
		fx_release(&s_w.roadTrans[k]);
	}
	fx_release(&s_w.windInst);
	for (int k = 0; k < UG_COLL_MAX; k++) {
		fx_release(&s_w.coll[k].impact);
		fx_release(&s_w.coll[k].scrape);
		fx_release(&s_w.coll[k].roll);
	}
	for (int k = 0; k < UG_AI_MAX; k++)
		fx_release(&s_w.ai[k].inst);
	bo_stop();
	traffic_stop();
	trolley_stop();
	amb_stop();
	if (s_w.road) aemsUnload(s_w.road);
	if (s_w.wind) aemsUnload(s_w.wind);
	if (s_w.impact) aemsUnload(s_w.impact);
	if (s_w.scrape) aemsUnload(s_w.scrape);
	for (int k = 0; k < s_w.nBanks; k++) {
		if (s_w.bank[k].eng) aemsUnload(s_w.bank[k].eng);
		if (s_w.bank[k].exh) aemsUnload(s_w.bank[k].exh);
	}
	memset(&s_w, 0, sizeof s_w);
}

void ugengine_world_start(const char* gameDir, int track, bool reverse, bool drift) {
	world_stop();
	ugengine_fe_free();
	char path[256];
	// The traffic's horns and drive-bys, the lampposts and the tunnel woosh (ENV_COMMON's
	// ENV_STATIC) and the level's sound objects (ENV_<city>, also ENV_STATIC: PORT, loaded as
	// ENV_STATIC_LVL so the two stay apart). LoadInGameSoundBanks queues neither (type 3 indices 1
	// and 0) in a drift race (0x802f5734 / r13-0x7a58).
	if (!drift) {
		snprintf(path, sizeof path, "%s/SOUND/IG_GLOBAL/ENV_COMMON_MB.AEM", gameDir);
		s_tr.env = aemsLoad(path, AUDIO_BUS_SFX);
	}
	amb_start(gameDir, track, reverse, drift);
	s_tr.rng = 0x1234567u;
	snprintf(path, sizeof path, "%s/SOUND/IG_GLOBAL/ROADNOISE_00_MB.AEM", gameDir);
	s_w.road = aemsLoad(path, AUDIO_BUS_ENGINE);
	// LoadInGameSoundBanks' type 3 (szEnviroBanks 0x802bee44): WIND_00_MB (index 2) while the
	// player's engine level (upgrade path 2) is under 2, else WIND_01_MB (index 3).
	snprintf(path, sizeof path, "%s/SOUND/IG_GLOBAL/WIND_%02d_MB.AEM", gameDir, s_e.inst && s_e.level >= 2);
	s_w.wind = aemsLoad(path, AUDIO_BUS_ENGINE);
	snprintf(path, sizeof path, "%s/SOUND/IG_GLOBAL/IMPACT_MB.AEM", gameDir);
	s_w.impact = aemsLoad(path, AUDIO_BUS_ENGINE);
	snprintf(path, sizeof path, "%s/SOUND/IG_GLOBAL/SCRAPE_MB.AEM", gameDir);
	s_w.scrape = aemsLoad(path, AUDIO_BUS_ENGINE);
	for (int k = 0; k < 2; k++) {
		s_w.loop[k] = -1;
		s_w.lastTerrain[k] = -1;
	}
	// Initialize__14EAXS_WindNoise 0x8014e268: one FX_WIND, silent until the first update.
	if (s_w.wind) {
		int32_t p[7] = { 0, 0, 0x1000, 0, 0, 0, 0 };
		s_w.windInst = aemsCreate(aemsClass("FX_WIND"), p);
	}
	s_w.on = true;
	elog("world: road %s, wind %s, impact %s, scrape %s, env %s", s_w.road ? "ok" : "-", s_w.wind ? "ok" : "-",
	     s_w.impact ? "ok" : "-", s_w.scrape ? "ok" : "-", s_tr.env ? "ok" : "-");
}

void ugengine_world_set(const float eye[3], const float carPos[3], const float carVel[3], u16 heading,
                        const int terrain[4], const bool ground[4]) {
	memcpy(s_w.eye, eye, sizeof s_w.eye);
	memcpy(s_w.pos, carPos, sizeof s_w.pos);
	memcpy(s_w.vel, carVel, sizeof s_w.vel);
	s_w.heading = heading;
	// The listener faces the player's car (the chase camera's look).
	s_w.eyeYaw = drivecam_batan(carPos[0] - eye[0], carPos[1] - eye[1]);
	memcpy(s_w.terrain, terrain, sizeof s_w.terrain);
	memcpy(s_w.ground, ground, sizeof s_w.ground);
}

// EAXS_3DMixer::Update3DMix's azimuth (0 ahead, clockwise) of a world point from the listener.
static int world_azim(const float p[3]) {
	const u16 b = drivecam_batan(p[0] - s_w.eye[0], p[1] - s_w.eye[1]);
	return (u16)(s_w.eyeYaw - b);
}
// EAXS_3DMixer::GenerateDistanceRolloff (mix3d.c) for a point with the sound's mix control: the
// distance from the listener (the camera's eye) and the azimuth from it facing the car.
static float world_mix(const float p[3], const Mix3dCtl* mc) {
	const float dx = p[0] - s_w.eye[0], dy = p[1] - s_w.eye[1], dz = p[2] - s_w.eye[2];
	const float d = sqrtf(dx * dx + dy * dy + dz * dz);
	return (float)mix3d_rolloff(mc, d, (u16)world_azim(p)) / 32767.0f;
}
static float world_dist(const float p[3]) {
	const float dx = p[0] - s_w.pos[0], dy = p[1] - s_w.pos[1];
	return sqrtf(dx * dx + dy * dy);
}

// Slope (a linear clamp): y0 at x0 .. y1 at x1.
static float slope(float x, float x0, float x1, float y0, float y1) {
	if (x <= x0) return y0;
	if (x >= x1) return y1;
	return y0 + (y1 - y0) * (x - x0) / (x1 - x0);
}

// ---- EAXRoadNoise (Update 0x801403f8, Play 0x80140fbc, PlayTransition 0x80140a54) ----
// GetSndLoopIDForTerrainType.
static int road_loop_for(int t) {
	switch (t) {
	case 1: case 3: return 5;
	case 2: case 13: return 4;
	case 7: case 25: case 26: return 7;
	case 8: case 10: case 15: return 0;
	case 11: case 12: return 2;
	case 14: return 3;
	case 16: return 1;
	default: return -1;
	}
}
// RoadNoiseVolumes 0x802c1ea0.
static const int k_roadVol[16] = { 12000, 29500, 32000, 24000, 22500, 20000, 20000, 32500,
	                               32767, 32767, 32767, 32767, 32767, 20000, 22500, 20000 };
// GetRoadNoiseTransitionVol.
static int road_trans_vol(int id) { return id <= 1 ? 0x3c8c : id <= 3 ? 26000 : 0x7fff; }
// RoadNoiseVolumeCurve (a Graph over MPH).
static float road_graph(float mph) {
	static const float k_x[5] = { 0, 60, 100, 150, 175 }, k_y[5] = { 0, 28000, 32500, 24500, 18000 };
	if (mph <= 0) return 0;
	for (int k = 1; k < 5; k++)
		if (mph < k_x[k])
			return k_y[k - 1] + (k_y[k] - k_y[k - 1]) * (mph - k_x[k - 1]) / (k_x[k] - k_x[k - 1]);
	return k_y[4];
}

static void road_update(void) {
	const float mph = s_fx.speed * 2.237f;
	static const int k_wheels[2][2] = { { 0, 3 }, { 1, 2 } };  // FL RL | FR RR
	int loop[2];
	bool ground[2];
	int terrain[2];
	for (int s = 0; s < 2; s++) {
		const int a = k_wheels[s][0], b = k_wheels[s][1];
		ground[s] = s_w.ground[a] || s_w.ground[b];
		terrain[s] = s_w.ground[a] ? s_w.terrain[a] : s_w.terrain[b];
		loop[s] = road_loop_for(terrain[s]);
	}
	// AlterOppositSide: both sides on loop 5 -> the right one plays 6.
	if (loop[0] == 5 && loop[1] == 5)
		loop[1] = 6;
	for (int s = 0; s < 2; s++) {
		const int a = k_wheels[s][0], b = k_wheels[s][1];
		// EAXTires::GenerateRoadNoise 0x801442a4: the side's slip (GetTireParameters: its wheels on
		// the ground, x and y summed) as a length x 0.01, up to 0.15 more volume and 0.2 more pitch;
		// the side's mean traction use x 0.15 (up to 0.15) more pitch. Retail's volumes differ by
		// side: the right x 1.1, the left x the mean traction use x 0.1 (up to 0.1) more.
		float sx = 0.0f, sy = 0.0f;
		if (s_fx.tground[a]) sx += s_fx.slip[a][0], sy += s_fx.slip[a][1];
		if (s_fx.tground[b]) sx += s_fx.slip[b][0], sy += s_fx.slip[b][1];
		const float sl = __builtin_sqrtf(sx * sx + sy * sy) * 0.01f;
		const float use = (s_fx.grip[a] + s_fx.grip[b]) * 0.5f;
		float vol = (float)((int)road_graph(mph) * 0x7fff >> 15);
		vol += vol * (sl < 0.15f ? sl : 0.15f);
		vol += vol * (s ? 0.1f : (use * 0.1f < 0.1f ? use * 0.1f : 0.1f));
		if (vol > 32000.0f) vol = 32000.0f;
		float pitch = slope(mph, 0, 100, 1500, 4500);  // RoadNoiseSpeedToPitch
		pitch += pitch * (sl < 0.2f ? sl : 0.2f);
		pitch += pitch * (use * 0.15f < 0.15f ? use * 0.15f : 0.15f);
		if (pitch > 6000.0f) pitch = 6000.0f;
		// The side sits beside the car (the 3D mixer's wheel positions): 1 m to its side.
		const float hc = __builtin_cosf(s_w.heading * (6.2831853f / 65536.0f));
		const float hs = __builtin_sinf(s_w.heading * (6.2831853f / 65536.0f));
		const float side = s ? -1.0f : 1.0f;  // left is +90 deg (counter-clockwise) of the heading
		const float sp[3] = { s_w.pos[0] - hs * side, s_w.pos[1] + hc * side, s_w.pos[2] };
		const int az = world_azim(sp);
		// A terrain change on a grounded side: the OffOf transition of the old, else the OnTo of
		// the new.
		if (ground[s] && s_w.lastGround[s] && terrain[s] != s_w.lastTerrain[s] && s_w.lastTerrain[s] >= 0) {
			const int old = s_w.lastTerrain[s], nw = terrain[s];
			int id = old == 11 || old == 16 ? 1 : -1;
			if (id < 0) {
				if (nw == 11 || nw == 16) id = 0;
				else if (nw == 14) {
					s_fx.rng = s_fx.rng * 1664525u + 1013904223u;
					id = 2 + (int)(s_fx.rng >> 31);
				}
			}
			if (id >= 0 && s_w.road) {
				const int tv = (int)slope(mph, 12, 60, 20000, 32767) * road_trans_vol(id) >> 15;
				int32_t p[6] = { id, mixmgr_duck(tunerv(tv, MIX_CAR_ROAD)), clampi((int)slope(mph, 12, 60, 3600, 4400), 0, 0x1fff), az, 1, 0 };
				fx_release(&s_w.roadTrans[s]);
				s_w.roadTrans[s] = aemsCreate(aemsClass("FX_ROADNOISE"), p);
			}
		}
		if (s_w.roadTrans[s] && aemsRefCount(s_w.roadTrans[s]) < 2)
			fx_release(&s_w.roadTrans[s]);
		s_w.lastTerrain[s] = terrain[s];
		s_w.lastGround[s] = ground[s];
		// The loop: -1 releases it; another loop is another instance.
		if (loop[s] != s_w.loop[s]) {
			fx_release(&s_w.roadLoop[s]);
			s_w.loop[s] = loop[s];
			// SendEnvelopeToMixer: a new loop swells the road's channel, 40% over 1 s, back over 2 s.
			if (loop[s] >= 0) {
				static const MixEnvelope k_roadEnv = { 1, { 0, 1000, 2000, 0, 0 }, 40.0f, 0.0f };
				mixmgr_envelope(MIX_CAR_ROAD, &k_roadEnv, k_roadEnv.v1, k_roadEnv.v2);
			}
		}
		if (loop[s] < 0 || !s_w.road)
			continue;
		const int lv = ground[s] ? (int)vol * k_roadVol[loop[s]] >> 15 : 0;
		const int rumble = terrain[s] == 8 || terrain[s] == 9;
		// Update__12EAXRoadNoisef: after the duck, the bumper view (+0x284 == 2) x 8000 >> 15.
		int dv = mixmgr_duck(tunerv(lv, MIX_CAR_ROAD));
		if (s_x.pov == 2) dv = dv * 8000 >> 15;
		int32_t p[6] = { loop[s], dv, clampi((int)pitch, 0, 0x1fff), az, 0, rumble };
		if (!s_w.roadLoop[s])
			s_w.roadLoop[s] = aemsCreate(aemsClass("FX_ROADNOISE"), p);
		else
			aemsSetMemberData(s_w.roadLoop[s], p);
	}
}

// ---- stSoundCollision / EAXCollision ----
// nImpactVolumes 0x802c1ed0 by surface type.
static const int k_impVol[8] = { 0x7fff, 20000, 22500, 20000, 0x7fff, 22500, 20000, 28500 };

static bool coll_busy(const UgColl* c) {
	return c->impact || c->scrape || c->roll || c->seen;
}

// EAXCollision::CreatCollisionSample 0x8014709c: the sound of the Collision (witness, start), made
// on its first report. PORT: a free slot; the oldest is not stolen.
static UgColl* coll_find(int witness, float start, int smoke) {
	for (int k = 0; k < UG_COLL_MAX; k++) {
		UgColl* c = &s_w.coll[k];
		if (coll_busy(c) && c->witness == witness && c->start == start && c->fade >= 1.0f)
			return c;
	}
	for (int k = 0; k < UG_COLL_MAX; k++) {
		UgColl* c = &s_w.coll[k];
		if (!coll_busy(c)) {
			memset(c, 0, sizeof *c);
			c->witness = witness;
			c->start = start;
			c->smoke = smoke;
			c->fade = 1.0f;
			return c;
		}
	}
	return NULL;
}

// GetSmokaebleImpactSndMapping 0x801465ac: SmokeableCategory -> an IMPACT_SMOKABLE sample, each
// category's round robin (pre-incremented, so the first is base + 1).
static int smoke_sample(int cat) {
	static const s8 k_base[17] = { 13, 0, 11, 28, 3, 22, 6, 13, 13, 16, 16, 16, 8, 13, 13, 25, 19 };
	static const s8 k_n[17] = { 3, 3, 2, 1, 3, 3, 2, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 };
	// The counter each uses: NONE / PARKING_METER / ROAD_SIGN_METAL / METAL_SMALL / METAL_BIG share
	// the default's (-0x6f50), ROAD_SIGN_WOOD / MARKET_STALL / SANDWICH_BOARD -0x6f4c.
	static const s8 k_ctr[17] = { 0, 1, 2, 3, 4, 5, 6, 0, 0, 7, 7, 7, 8, 0, 0, 9, 10 };
	if (cat < 0 || cat >= 17)
		return 8;
	int* ctr = &s_w.smkCounter[k_ctr[cat]];
	*ctr = (*ctr + 1) % k_n[cat];
	return k_base[cat] + *ctr;
}

// ImpactSlopeSensitivity 0x80281214, by GetSurfaceType (stCarOnCarCollision 0 / 1,
// stWorldCollision 2..5, stSmokableCollision 7).
static const float k_impSens[8] = { 12.0f, 1.0f, 1.0f, 1.0f, 17.0f, 13.0f, 1.0f, 7.0f };

// BeginImpact 0x80148e4c's last lines: where the last impact began.
static void last_impact(const float n[3], const float p[3]) {
	memcpy(s_w.lastImpN, n, sizeof s_w.lastImpN);
	memcpy(s_w.lastImpP, p, sizeof s_w.lastImpP);
}

void ugengine_collision_smoke(int witness, float start, float dv, const float point[3], int smoke, int category,
                              bool awake, bool* rolled, bool player) {
	if (!s_w.on || !s_w.impact)
		return;
	UgColl* c = coll_find(witness, start, smoke);
	if (!c)
		return;
	c->seen = true;
	if (c->impactDone)
		return;
	// GenImpactIntensity 0x801491dc: the impulse sum x GetMassInverse (the speed it gave the
	// smokeable) over SmokeImpulseScale (UpdateTweaker 0x8014744c: 0 .. 1 over 0 .. 3 m/s) with
	// ImpactSlopeSensitivity[GetSurfaceType] on its top (stSmokableCollision's type is 7: 7):
	// 0 .. 21 m/s, x 127.
	const int inten = (int)(slope(dv, 0.0f, 3.0f * k_impSens[7], 0.0f, 1.0f) * 127.0f);
	// ShouldBeginImpact 0x80149088: with the player involved (+0x34c bit 0,
	// GetCollisionObjectsDescription 0x80146400) or over 9, when no other sound of the same
	// smokeable has begun its impact.
	if (!player && inten <= 9)
		return;
	for (int k = 0; k < UG_COLL_MAX; k++)
		if (&s_w.coll[k] != c && coll_busy(&s_w.coll[k]) && s_w.coll[k].smoke == smoke && s_w.coll[k].impactDone)
			return;
	c->impactDone = true;
	memcpy(c->point, point, sizeof c->point);
	static const float k_none[3] = { 0, 0, 0 };  // PORT: its Collision +0x54 is not passed
	last_impact(k_none, point);
	const int az = world_azim(point);
	const float g = world_mix(point, &k_mc_SmokableCollisionObj);
	// BeginImpact 0x80148e4c with the smokable's virtuals: SetImpactSampleIndex (the category's
	// sample), GetImpactVolume (GetImpactSmokableVolumes: 0x7fff for all, x nImpactVolumes[7]).
	const int sample = smoke_sample(category);
	const int vol = (int)(k_impVol[7] * g);
	int32_t p[5] = { mixmgr_amp(mixv(vol, MIX_CAR_IMPACT)), 0x1000, az, clampi(sample, 0, 0x32), clampi(inten, 0, 0x7f) };
	c->sample = sample;
	if (vol > 0)
		c->impact = aemsCreate(aemsClass("IMPACT_SMOKABLE"), p);
	elog("impact: smokeable %d, category %d, sample %d, dv %.1f, intensity %d, vol %d", smoke, category, sample,
	     (double)dv, inten, vol);
	// BeginImpact__19stSmokableCollision 0x8014a620: a WATER_DRUM, once per smokeable (+0x49c),
	// rolls: FX_ROADNOISE sample 3 (one-shot) at nBarrelSplashVol (r13-0x6e74, 0x55f0). With a car
	// involved (+0x34c bit 4, always here) x BarrelImpulseScale (16000 .. 32767 over 15 .. 60) of
	// the car's mph (+0x338, Initialize 0x80147810: speed x 2.237) >> 15.
	// PORT: the player's mph, also for another car's hit.
	if (category == 5 && awake && rolled && !*rolled && s_w.road) {
		*rolled = true;
		const int scale = (int)slope(s_fx.speed * 2.237f, 15.0f, 60.0f, 16000.0f, 32767.0f);
		const int bv = (0x55f0 * scale) >> 15;
		int32_t r[6] = { 3, mixv((int)(bv * g), MIX_CAR_IMPACT), 0x1000, az, 1, 0 };
		fx_release(&c->roll);
		c->roll = aemsCreate(aemsClass("FX_ROADNOISE"), r);
	}
}

static float dot3f(const float a[3], const float b[3]) {
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

// stWorldCollision::ShouldBeginImpact 0x80149fd8's own tests, for a Collision about a car:
// - a floorish hit (|n.z| over 0.707, 0x8027fed8) with the last impact's normal (cos over 0.95,
//   0x8027fec0) within 1 m (0x8027fecc) of where it began is the same bounce;
// - while a type-5 sound (a slow wall hit) of the same car lives, a hit whose normal is within
//   0.8 (0x8027fedc) of that sound's is part of it.
// (The base's "no impact begun" is impactDone.)
static bool world_should_begin(const UgColl* c, const float n[3], const float point[3]) {
	if (c->car < 0)
		return true;
	if (dot3f(s_w.lastImpN, n) > 0.95f && __builtin_fabsf(n[2]) > 0.707f) {
		const float d[3] = { point[0] - s_w.lastImpP[0], point[1] - s_w.lastImpP[1], point[2] - s_w.lastImpP[2] };
		if (dot3f(d, d) < 1.0f)
			return false;
	}
	for (int k = 0; k < UG_COLL_MAX; k++) {
		const UgColl* o = &s_w.coll[k];
		if (o == c || !coll_busy(o) || o->smoke >= 0 || o->carHit || o->type != 5 || o->car != c->car)
			continue;
		if (__builtin_fabsf(dot3f(n, o->normal0)) > 0.8f)
			return false;
	}
	return true;
}

// SetImpactSampleIndex: stCarOnCarCollision 0x80149c50 (0 -> 9..11, 1 -> 5..8) and
// stWorldCollision 0x80149f14 (3 -> 0..2, 4 -> 9..11, 2 / 5 / 6 -> 5..8), each a round robin
// (pre-incremented).
static int impact_sample(bool carHit, int type) {
	int* r;
	int n, base;
	if (carHit) {
		if (type == 0) r = &s_w.impCounter[0], n = 3, base = 9;
		else if (type == 1) r = &s_w.impCounter[1], n = 4, base = 5;
		else return 0;
	} else {
		if (type == 3) r = &s_w.impCounter[2], n = 3, base = 0;
		else if (type == 4) r = &s_w.impCounter[4], n = 3, base = 9;
		else if (type == 2 || type == 5 || type == 6) r = &s_w.impCounter[3], n = 4, base = 5;
		else return 0;
	}
	*r = (*r + 1) % n;
	return base + *r;
}

void ugengine_collision(int witness, float start, float impulseSum, float scrape, const float point[3],
                        const UgCollInfo* info) {
	if (!s_w.on || (!s_w.impact && !s_w.scrape))
		return;
	UgColl* c = coll_find(witness, start, -1);
	if (!c)
		return;
	if (!c->inited) {  // Initialize 0x80147810 (the first StartCollisionSample)
		c->inited = true;
		c->carHit = info->carHit;
		c->type = info->type;
		c->car = info->car;
		memcpy(c->normal0, info->normal, sizeof c->normal0);
	}
	const bool carHit = c->carHit;
	c->seen = true;
	const int az = world_azim(point);
	const float g = world_mix(point, &k_mc_NormalCollisionsObj);
	// BeginImpact 0x80148e4c, once per Collision (ShouldBeginImpact).
	if (!c->impactDone && s_w.impact && impulseSum > 1.5f  // PORT: no smaller (wall rubs spam voices)
	    && (carHit || world_should_begin(c, info->normal, point))) {
		c->impactDone = true;
		last_impact(info->normal, point);
		const int type = c->type & 7;
		const int sample = impact_sample(carHit, type);
		// GenImpactIntensity 0x80148468: WallImpulseScale / CarImpulseScale (0 .. 1 over 0 .. 3)
		// with ImpactSlopeSensitivity[GetSurfaceType] (+0x348) on its top, over the Collision's
		// impulse sum (+0x48), x 127: a glancing hit 0 .. 36 (a car) / 0 .. 51 (the world), a
		// head-on one 0 .. 3.
		const int inten = (int)(slope(impulseSum, 0.0f, 3.0f * k_impSens[type], 0.0f, 1.0f) * 127.0f);
		const int vol = (int)(k_impVol[type] * g);
		int32_t p[5] = { mixmgr_amp(mixv(vol, MIX_CAR_IMPACT)), 0x1000, az, clampi(sample, 0, 0x32), clampi(inten, 0, 0x7f) };
		c->sample = sample;
		if (vol > 0)
			c->impact = aemsCreate(aemsClass("IMPACT_WORLD"), p);
		// BeginMixerEnvelope (ShouldBeginMixerEnvelope 0x801487f0, stCarOnCarCollision 0x80149934
		// type 0, stWorldCollision 0x8014a3f4 type 4): with the player involved, about a car going
		// 80 mph or more (0x8027fe60), intensity over 119: the impacts' channel swells and the car's
		// own ducks.
		if (info->player && info->car >= 0 && info->mph >= 80.0f && inten > 0x77 && type == (carHit ? 0 : 4)) {
			mixmgr_envelope(MIX_CAR_IMPACT, &mix_env_fast_attack, 35.0f, mix_env_fast_attack.v2);
			static const int k_duck[7] = { 1, 2, 3, 4, 5, 6, 8 };
			for (int k = 0; k < 7; k++)
				mixmgr_envelope(k_duck[k], &mix_env_duck, -50.0f, mix_env_duck.v2);
		}
		elog("impact: %s type %d (car %d%s), sample %d, impulse %.1f, intensity %d, vol %d", carHit ? "car" : "world",
		     type, info->car, info->player ? ", the player's" : "", sample, (double)impulseSum, inten, vol);
	}
	// BeginScrape 0x801485dc once ShouldBeginScrape 0x80148738 finds the Collision's scrape (+0x34)
	// at WallScrapeScale's x0 (UpdateTweaker: 0 .. 1 over 0 .. 40); GenScrapeIntensity 0x8014854c
	// is that Slope x 127, GenScrapeVolume nScrapeVolume (r13-0x6e78, 0x36b0). PORT: x0 is 0, so
	// retail starts one for any scrape; a scrape of 0 starts none here.
	if (s_w.scrape && !carHit) {
		const int inten = (int)(slope(scrape, 0.0f, 40.0f, 0.0f, 1.0f) * 127.0f);
		int32_t p[5] = { mixv((int)(0x36b0 * g), MIX_CAR_IMPACT), 0x1000, az, 0, clampi(inten, 0, 0x7f) };
		memcpy(c->scrapeP, p, sizeof c->scrapeP);
		if (!c->scrape && scrape > 0.0f)
			c->scrape = aemsCreate(aemsClass("SCRAPE_WORLD"), p);
		else if (c->scrape)
			aemsSetMemberData(c->scrape, p);
	}
}

static void coll_update(float dt) {
	for (int k = 0; k < UG_COLL_MAX; k++) {
		UgColl* c = &s_w.coll[k];
		if (c->impact && aemsRefCount(c->impact) < 2)
			fx_release(&c->impact);
		// Update__19stSmokableCollision 0x8014a454: the roll until it ends, its volume kept with
		// AdjustVolume (the distance).
		if (c->roll) {
			if (aemsRefCount(c->roll) < 2)
				fx_release(&c->roll);
			else {
				int32_t r[6] = { 3, mixv((int)(0x55f0 * world_mix(c->point, &k_mc_SmokableCollisionObj)), MIX_CAR_IMPACT), 0x1000,
				                 world_azim(c->point), 1, 0 };
				aemsSetMemberData(c->roll, r);
			}
		}
		// Not reported this frame: the Collision is over. SetUpCollisionEnding fades the scrape out
		// (PORT: 0.25 s), then EndScrape.
		if (!c->seen && c->scrape) {
			c->fade -= dt / 0.25f;
			if (c->fade <= 0.0f)
				fx_release(&c->scrape);
			else {
				int32_t p[5];
				memcpy(p, c->scrapeP, sizeof p);
				p[0] = (int)(p[0] * c->fade);
				aemsSetMemberData(c->scrape, p);
			}
		}
		c->seen = false;
	}
}

// ---- EAXAITunerCar (Initialize 0x80137f1c, UpdateEngineVol 0x80138048, SetEngineVol 0x8013826c) ----
static bool ai_bank(const char* gameDir, int cls, int level) {
	if (cls == s_e.cls && level == s_e.level && (s_e.eng || s_e.exh))
		return true;
	for (int k = 0; k < s_w.nBanks; k++)
		if (s_w.bank[k].cls == cls && s_w.bank[k].level == level)
			return true;
	if (s_w.nBanks >= UG_BANKS_MAX)
		return false;
	char path[256];
	snprintf(path, sizeof path, "%s/SOUND/CAR_%d/ENG_UG_%d/C%dU%d_M0_ENG_MB.AEM", gameDir, cls, level, cls, level);
	AemsBank* eng = aemsLoad(path, AUDIO_BUS_ENGINE);
	snprintf(path, sizeof path, "%s/SOUND/CAR_%d/ENG_UG_%d/C%dU%d_M0_EXH_MB.AEM", gameDir, cls, level, cls, level);
	AemsBank* exh = aemsLoad(path, AUDIO_BUS_ENGINE);
	if (!eng && !exh)
		return false;
	s_w.bank[s_w.nBanks].cls = cls;
	s_w.bank[s_w.nBanks].level = level;
	s_w.bank[s_w.nBanks].eng = eng;
	s_w.bank[s_w.nBanks].exh = exh;
	s_w.nBanks++;
	return true;
}

void ugengine_ai_start(const char* gameDir, int slot, const u8* cti, const u8* spec) {
	if (slot < 0 || slot >= UG_AI_MAX || !cti)
		return;
	fx_release(&s_w.ai[slot].inst);
	s_w.ai[slot].on = false;
	const int type = (int)(cti[0xc50] | cti[0xc51] << 8 | cti[0xc52] << 16 | (u32)cti[0xc53] << 24);
	const int cls = k_classMap[aems_car_index(type)];
	const int level = spec_level(spec, 2);
	if (!ai_bank(gameDir, cls, level)) {
		elog("AI %d: class %d level %d -- no engine bank", slot, cls, level);
		return;
	}
	s_w.ai[slot].on = true;
	s_w.ai[slot].dist = -1.0f;
	s_w.ai[slot].cls = cls;
	s_w.ai[slot].level = level;
	memcpy(s_w.ai[slot].set, cti + 0x9c0 + level * 100, sizeof s_w.ai[slot].set);
	// Initialize: +0x1f50 = (r13-0x7068 + 500) % 2000, a pitch offset per car.
	s_w.staggerNext = (s_w.staggerNext + 500) % 2000;
	s_w.ai[slot].stagger = s_w.staggerNext;
	s_w.ai[slot].avgThr = 0.0f;
	elog("AI %d: car type %d, class %d level %d, pitch +%d (%d bank pair(s) of its own)", slot, type, cls, level,
	     s_w.ai[slot].stagger, s_w.nBanks);
}

void ugengine_ai_set(int slot, float rpm, float maxRpm, float throttle, const float pos[3]) {
	if (slot < 0 || slot >= UG_AI_MAX)
		return;
	s_w.ai[slot].rpm = rpm;
	s_w.ai[slot].maxRpm = maxRpm;
	s_w.ai[slot].thr = throttle;
	memcpy(s_w.ai[slot].pos, pos, sizeof s_w.ai[slot].pos);
}

static void ai_update(float dt) {
	for (int i = 0; i < UG_AI_MAX; i++) {
		if (!s_w.ai[i].on)
			continue;
		// PORT: voices are few on the 3DS: an AI engine plays within 100 m of the player's car and
		// stops past 130.
		const float d = world_dist(s_w.ai[i].pos);
		if (d > 130.0f) {
			fx_release(&s_w.ai[i].inst);
			s_w.ai[i].dist = d;
			continue;
		}
		if (!s_w.ai[i].inst && d > 100.0f) {
			s_w.ai[i].dist = d;
			continue;
		}
		const u8* set = s_w.ai[i].set;
		const float nrpm = s_w.ai[i].maxRpm > 0.0f ? s_w.ai[i].rpm / s_w.ai[i].maxRpm * 10000.0f : 0.0f;
		const float k = dt >= 0.1f ? 1.0f : dt / 0.1f;
		s_w.ai[i].avgThr += (s_w.ai[i].thr * 100.0f - s_w.ai[i].avgThr) * k;
		// RotationUpdate 0x80137fe0: the settings' fixed rotation (+0x3c).
		const int rot = clampi(rd16(set + 0x3c), 0, 0x400);
		// UpdateEngineVol: the layers by the power table; +0x17c8 (the 3D mixer's volume, its
		// GenerateDistanceRolloff with st3DMCTL_AIEngines) as a gain.
		const float g = world_mix(s_w.ai[i].pos, &k_mc_AIEngines);
		const int eng = (int)((rd16(set + 10) * k_q15[(0x400 - rot) >> 1] >> 15) * g);
		const int exh = (int)((rd16(set + 0xc) * k_q15[rot >> 1] >> 15) * g);
		int32_t p[19] = { 0 };
		p[1] = s_w.ai[i].cls;
		p[2] = s_w.ai[i].level;
		p[4] = p[5] = clampi((int)(nrpm * 0.1024f), 0, 0x400);
		p[6] = p[7] = clampi((int)(s_w.ai[i].avgThr * 1024.0f * 0.01f), 0, 0x400);
		p[8] = tunerv(eng, MIX_CAR_AI);
		p[9] = tunerv(exh, MIX_CAR_AI);
		p[16] = rot;
		p[17] = clampi(world_azim(s_w.ai[i].pos), 0, 0x10000);
		// (settings +0x52 + 16383) x the Doppler (+0xcc) - 0x3fff + the car's offset. The Doppler
		// is GenerateDopplerFactor's: the distance's change over the frame, st3DMCTL_AIEngines' 1.2.
		const float rate = s_w.ai[i].dist >= 0.0f && dt > 0.0f ? (d - s_w.ai[i].dist) / dt : 0.0f;
		s_w.ai[i].dist = d;
		const float dop = mix3d_doppler(&k_mc_AIEngines, rate);
		p[18] = clampi((int)((rd16(set + 0x52) + 16383) * dop) - 0x3fff + s_w.ai[i].stagger, -0x3fff, 0x3fff);
		if (!s_w.ai[i].inst)
			s_w.ai[i].inst = aemsCreate(aemsClass("PLAYER_CAR"), p);
		else
			aemsSetMemberData(s_w.ai[i].inst, p);
	}
}

// EAXTrafficCar (0x80139e20 Update, 0x8013a154 UpdateDriveBy): each traffic car's horn and its
// drive-by whoosh, ENV_STATIC instances of IG_GLOBAL's ENV_COMMON_MB. No traffic road noise:
// retail never plays one (the ctor 0x801392ec zeroes the +0x310 handle and nothing creates it;
// EndPlayingRoadnoise only runs from ~EAXTrafficCar; TRAFFIC_ROADNOISE's Slope is never read).
static void traffic_stop(void) {
	for (int i = 0; i < UG_TRAFFIC_MAX; i++) {
		fx_release(&s_tr.car[i].horn);
		fx_release(&s_tr.car[i].driveBy);
	}
	if (s_tr.env) aemsUnload(s_tr.env);
	memset(&s_tr, 0, sizeof s_tr);
}

static float tr_rand(void) {
	s_tr.rng = s_tr.rng * 1664525u + 1013904223u;
	return (float)(s_tr.rng >> 8) / 16777216.0f;
}

// IsLargeTrafficCarType 0x801392a8.
static bool tr_large(int t) { return t == 0x16 || t == 0x18 || t == 0x1a || t == 0x1b || (t >= 0x1e && t <= 0x20); }

static float dot2n(const float a[2], const float b[2]) {
	const float la = sqrtf(a[0] * a[0] + a[1] * a[1]), lb = sqrtf(b[0] * b[0] + b[1] * b[1]);
	return la > 1e-4f && lb > 1e-4f ? (a[0] * b[0] + a[1] * b[1]) / (la * lb) : 0.0f;
}

// ---- The level's sounds (#75) ------------------------------------------------------------------
// The level sound objects (CreateLVLSoundObjects 0x8014b740: bridge warnings and fountains on the
// city bank ENV_<city>_MB), the sound spheres (TRACKB's EventManager triggers 0x10007 through
// Car::TriggerEvents 0x80026c04 and EAXTunerCar::ProcessSoundSphere 0x8013a9c4: lampposts,
// pillars, intersections) and the tunnel (Refl_Update 0x80141230: the woosh and the engine's
// reflection off the walls).
// Speed.elf's audio tweaks (their defaults at 0x803c1818..0x803c1878; the code reads them
// through r13).
#define REFL_VOL 0x7fff            // r13-0x6e98
#define TUNNEL_WOOSH_VOL 0x55f0    // r13-0x6e60
#define BRIDGE_SOUND_VOL 0x5fb4    // r13-0x6e68 BridgeSoundVolume
#define BRIDGE_MASTER_VOL 0x7fff   // r13-0x6e54 gfBridgeMasterVolume
#define FOUNTAIN_SOUND_VOL 0x57e4  // r13-0x6e64 FountainSoundVolume
#define FOUNTAIN_MASTER_VOL 0x7fff // r13-0x6e50 gfFountainMasterVolume
#define AMB_OBJ_MAX 12
#define AMB_SPHERE_MAX 1536
#define EVENT_SOUND_SPHERE 0x10007u

enum { AMB_BRIDGE, AMB_FOUNTAIN };
// The bridge warnings 0x80280048 / 0x80280054, the fountains 0x80280060..0x802800c4 and track
// 1201's 0x802800c8.
static const float k_bridgePos[2][3] = { { 1429, -983, 50 }, { 1397, -838, 51 } };
static const float k_fountainPos[9][3] = { { 204, 480, 47 },   { 513, 586, 52 },     { 702, 141, 52 },
	                                       { 830, 46, 54 },    { 981, -1649, 21 },   { 1459, -229, 56 },
	                                       { 1641, -1754, 44 }, { 1677, 754, 58 },   { 1809, -1341, 49 } };
static const float k_fountain1201[3] = { -761.0f, -28.7f, 0.0f };

typedef struct {
	float pos[3], radius;
	u32 type;   // bStringHash of LAMPPOST / PILLAR / INTERSECTION
	u32 flags;  // the directions it fires in (bit = DAT_802f56dc)
	bool inside;  // PORT: the car was inside it last update
} AmbSphere;

// EAXS_VerticalCylinder (EAXS_Lamppost / EAXS_Pillar): two slots used in turn.
typedef struct {
	struct {
		AemsInst inst;
		bool used;   // +0x208 (retail keeps the slot's instance until the slot is reused)
		int key;     // +0x20c: the trigger that started it
		int id, vol, pitch;
		float pos[3];
	} slot[2];
	int cur;   // +0x42c
	int side;  // +0x08
} AmbCylinder;

static struct {
	AemsBank* city;
	struct {
		int type;
		float pos[3];
		AemsInst inst;
	} obj[AMB_OBJ_MAX];
	int nObj;
	AmbSphere* sph;
	int nSph, dir;
	AmbCylinder lamp, pillar;
	float sphereR;  // EAXCar +0x23c (the last sphere's)
	// EAXS_WindNoise's intersection sweep (SetupSoundSphere 0x8014ec2c, Update 0x8014e3b8).
	struct {
		int mode;                                 // +0x04
		float n[2][3];                            // +0x6c / +0x7c: the sources' own places
		float m[2][3];                            // +0x2c / +0x3c: where they sound from
		float st[2][3];                           // +0x8c / +0x9c: the step per update
		float d[2];                               // +0xac / +0xb0
		float t[2];                               // +0xb4 / +0xb8: ms
		float el[2];                              // +0xc4 / +0xc8: ms
		bool back[2];                             // +0xbc / +0xc0
	} ws;
	// The tunnel.
	bool refl;           // +0x1988
	AemsInst reflInst;   // +0x1ab0
	float reflT;         // +0x1994's cInterpLine (0 to 1 over 500 ms)
	int ratio;           // +0x1980
	int wooshFlag;       // +0x198c: the zone's data[0]
	AemsInst woosh;      // +0x1ab4
	int wooshId;
	float wooshInterp;   // +0x1a20's value
	int nSpheres, nWoosh, nTunnel;
} s_am;

static u32 bstring_hash(const char* s) {
	u32 h = 0xffffffffu;
	while (*s) h = h * 33u + (u8)*s++;
	return h;
}

// (amb_mix, the linear stand-in, is gone: world_mix with the sound's mix control, mix3d.c.)

static void amb_create(int track) {
	s_am.nObj = 0;
	const bool bridges = track == 1001 || track == 1104;
	const bool fountains = track == 1001 || (track >= 1003 && track <= 1008) || (track >= 1102 && track <= 1109);
	if (bridges)
		for (int i = 0; i < 2; i++) {
			s_am.obj[s_am.nObj].type = AMB_BRIDGE;
			memcpy(s_am.obj[s_am.nObj++].pos, k_bridgePos[i], sizeof k_bridgePos[i]);
		}
	if (fountains)
		for (int i = 0; i < 9; i++) {
			s_am.obj[s_am.nObj].type = AMB_FOUNTAIN;
			memcpy(s_am.obj[s_am.nObj++].pos, k_fountainPos[i], sizeof k_fountainPos[i]);
		}
	if (track == 1201) {
		s_am.obj[s_am.nObj].type = AMB_FOUNTAIN;
		memcpy(s_am.obj[s_am.nObj++].pos, k_fountain1201, sizeof k_fountain1201);
	}
	// PORT: track 1004's plane (PlaneSOB on XO_PlaneA_1b_01), the drag train (TrainSoundObject)
	// and the trolleys (TrolleySoundObject) hang off animated world objects the port does not
	// have; their sounds are the stream manager's (plane, train) or ENV_<city>'s 0 / 1 (trolley).
}

// LoaderEventManager 0x8019d7e0's trigger records (0x36003, 0x20 bytes each): the sound spheres.
static void amb_load_spheres(const u8* d, u32 len) {
	s_am.nSph = 0;
	for (u32 off = 0; d && off + 8 <= len;) {
		const u32 id = rd32(d + off), n = rd32(d + off + 4);
		if (n > len - off - 8)
			break;
		if (id == 0x80036000u) {
			for (u32 o = off + 8; o + 8 <= off + 8 + n;) {
				const u32 cid = rd32(d + o), cn = rd32(d + o + 4);
				if (cn > off + 8 + n - o - 8)
					break;
				if (cid == 0x36003u) {
					const u32 a = (o + 8 + 15) & ~15u;  // 16-aligned in the file
					const u32 cnt = a <= o + 8 + cn ? (o + 8 + cn - a) / 32 : 0;
					if (!s_am.sph)
						s_am.sph = (AmbSphere*)malloc(sizeof(AmbSphere) * AMB_SPHERE_MAX);
					for (u32 k = 0; k < cnt && s_am.sph && s_am.nSph < AMB_SPHERE_MAX; k++) {
						const u8* r = d + a + 32 * k;
						if (rd32(r + 4) != EVENT_SOUND_SPHERE)
							continue;
						AmbSphere* s = &s_am.sph[s_am.nSph++];
						s->type = rd32(r + 8);
						s->flags = rd32(r + 12);
						s->pos[0] = rdf(r + 16);
						s->pos[1] = rdf(r + 20);
						s->pos[2] = rdf(r + 24);
						s->radius = rdf(r + 28);
						s->inside = false;
					}
				}
				o += 8 + cn;
			}
		}
		off += 8 + n;
	}
}

static void cyl_release(AmbCylinder* c) {
	for (int k = 0; k < 2; k++)
		fx_release(&c->slot[k].inst);
	memset(c, 0, sizeof *c);
}

// SetupSoundSphere__13EAXS_Lamppost 0x8014d6c4 / __11EAXS_Pillar 0x8014dc80.
static void cyl_setup(AmbCylinder* c, bool pillar, int key, const float pos[3], float speed) {
	for (int k = 0; k < 2; k++)
		if (c->slot[k].used && c->slot[k].key == key)
			return;
	const int s = c->cur;
	c->cur = (c->cur + 1) & 1;
	fx_release(&c->slot[s].inst);
	c->slot[s].used = false;
	c->slot[s].key = key;
	memcpy(c->slot[s].pos, pos, sizeof c->slot[s].pos);
	// bRandom(1000) % 5 (the switch keeps every value); the pillar's own sample is 8.
	const int id = pillar ? 8 : (int)(tr_rand() * 1000.0f) % 5;
	const int az = clampi(world_azim(pos), 0, 0xffff);
	int side = az > 0x7fff ? 0xffff - az : az;
	c->side = (0x3fff - (side & 0x3fff)) * 2;
	float sp = speed > 40.0f ? 40.0f : speed;
	sp = sp < 18.0f ? 18.0f : sp;
	float f = sp / 50.0f;
	// The pillar's threshold is 1.5 (0x80280170), so its pitch is always 0: a voice at rate 0 is
	// silent and never ends, so it is not made at all here.
	if (f < (pillar ? 1.5f : 0.125f))
		f = 0.0f;
	const int pitch = (int)(f * 4096.0f);
	// The sound shape's curve (GetCurveOutput 0x80144cc4, table 0: 1 - x).
	const int curve = mix3d_curve(0, (sp - 18.0f) / 22.0f);
	const int mixVol = (int)(world_mix(pos, &k_mc_Lamppost) * 32767.0f);  // st3DMCTL_Lamppost: kind 0, no roll-off
	const int vol = (curve * c->side >> 15) * mixVol >> 15;
	c->slot[s].vol = vol;
	c->slot[s].pitch = pitch;
	c->slot[s].id = id;
	if ((pillar ? (vol * c->side) >> 15 : vol) == 0 || (pillar && pitch == 0))
		return;
	int32_t p[5] = { id, pillar ? 0 : mixv(vol, MIX_CAR_WORLD), clampi(pitch, 0, 0x1fa0), az, 0 };
	c->slot[s].inst = aemsCreate(aemsClass("ENV_STATIC"), p);
	c->slot[s].used = c->slot[s].inst != NULL;
	s_am.nSpheres++;
}

// EAXS_VerticalCylinder::Update 0x8014d398 / UpdateCSISParams 0x8014d434.
static void cyl_update(AmbCylinder* c) {
	for (int k = 0; k < 2; k++) {
		AemsInst* in = &c->slot[k].inst;
		if (!*in)
			continue;
		if (aemsRefCount(*in) < 2) {
			fx_release(in);  // the one-shot is done (the slot stays used)
			continue;
		}
		const int vol = ((c->slot[k].vol * 0x3fff) >> 15) * c->side >> 15;
		int32_t p[5] = { c->slot[k].id, mixmgr_amp(mixv(vol, MIX_CAR_WORLD)), clampi(c->slot[k].pitch, 0, 0x1fa0),
			             clampi(world_azim(c->slot[k].pos), 0, 0xffff), 0 };
		aemsSetMemberData(*in, p);
	}
}

// SetupSoundSphere__14EAXS_WindNoise 0x8014ec2c: an intersection pulls the wind's two sources out
// to its sides. PORT: the route point's direction as the car's heading.
static void wind_sphere(const float centre[3], float speed) {
	if (s_am.ws.mode == 1 || speed < 18.8f)
		return;
	float T = speed > 70.0f ? 70.0f : speed;
	T = T < 2.0f ? 2.0f : T;
	s_am.ws.mode = 1;
	const int a = s_w.heading;
	int u7 = a + 0x3fff;
	if (u7 > 0xffff) u7 = a + 0x4001;
	int u4 = a - 0x3fff;
	if (u4 < 0) u4 = a - 0x4001;
	const float R = s_am.sphereR;
	float tgt[2][3];
	const int ang[2] = { u7 & 0xffff, u4 & 0xffff };
	for (int k = 0; k < 2; k++) {
		const float r = ang[k] * (2.0f * (float)M_PI / 65536.0f);
		tgt[k][0] = R * cosf(r) + centre[0];
		tgt[k][1] = R * sinf(r) + centre[1];
		tgt[k][2] = centre[2];
		memcpy(s_am.ws.m[k], s_am.ws.n[k], sizeof s_am.ws.m[k]);
		float l = 0;
		for (int j = 0; j < 3; j++) {
			s_am.ws.st[k][j] = tgt[k][j] - s_am.ws.m[k][j];
			l += s_am.ws.st[k][j] * s_am.ws.st[k][j];
		}
		s_am.ws.d[k] = sqrtf(l) + 1.0f;
	}
	// Retail crosses the two: source 0's time from source 1's distance and back.
	s_am.ws.t[0] = s_am.ws.d[1] / T * 1000.0f;
	s_am.ws.t[1] = s_am.ws.d[0] / T * 1000.0f;
	for (int k = 0; k < 2; k++) {
		const float inv = s_am.ws.t[k] > 1e-3f ? 1.0f / s_am.ws.t[k] : 0.0f;
		for (int j = 0; j < 3; j++) s_am.ws.st[k][j] *= inv;
		s_am.ws.el[k] = 0.0f;
		s_am.ws.back[k] = false;
	}
}

// EAXS_WindNoise::Update's sphere part: each source glides by its step per update; once its time
// is up it heads back to its own place, and when both are back the sweep ends.
static void wind_sweep(float dtMs) {
	if (s_am.ws.mode != 1)
		return;
	for (int k = 0; k < 2; k++) {
		if (s_am.ws.el[k] > s_am.ws.t[k]) {
			if (!s_am.ws.back[k]) {
				float l = 0;
				for (int j = 0; j < 3; j++) {
					s_am.ws.st[k][j] = s_am.ws.n[k][j] - s_am.ws.m[k][j];
					l += s_am.ws.st[k][j] * s_am.ws.st[k][j];
				}
				l = sqrtf(l);
				s_am.ws.t[k] *= s_am.ws.d[k] > 1e-3f ? l / s_am.ws.d[k] : 0.0f;
				const float inv = s_am.ws.t[k] > 1e-3f ? 1.0f / s_am.ws.t[k] : 0.0f;
				for (int j = 0; j < 3; j++) s_am.ws.st[k][j] *= inv;
				s_am.ws.d[k] = l;
				s_am.ws.back[k] = true;
				s_am.ws.el[k] = 0.0f;
			} else if (s_am.ws.back[k ^ 1])
				s_am.ws.mode = 0;
		}
		for (int j = 0; j < 3; j++) s_am.ws.m[k][j] += s_am.ws.st[k][j];
	}
	for (int k = 0; k < 2; k++) s_am.ws.el[k] += dtMs;
}

// Car::TriggerEvents 0x80026c04 (the player's car): the triggers around pos + vel x 0.15
// (emTriggerEvents 0x8019e060, a linear search here instead of the AABB tree), each sound
// sphere to EAXTunerCar::ProcessSoundSphere.
static void sphere_update(void) {
	if (!s_am.nSph)
		return;
	const float q[3] = { s_w.pos[0] + s_w.vel[0] * 0.15f, s_w.pos[1] + s_w.vel[1] * 0.15f,
		                 s_w.pos[2] + s_w.vel[2] * 0.15f };
	static u32 hLamp, hPillar, hInter;
	if (!hLamp) {
		hLamp = bstring_hash("LAMPPOST");
		hPillar = bstring_hash("PILLAR");
		hInter = bstring_hash("INTERSECTION");
	}
	const float speed = s_fx.speed;
	for (int i = 0; i < s_am.nSph; i++) {
		AmbSphere* s = &s_am.sph[i];
		const float dx = fabsf(q[0] - s->pos[0]), dy = fabsf(q[1] - s->pos[1]), dz = fabsf(q[2] - s->pos[2]);
		const bool in = dx * dx + dy * dy + dz * dz < s->radius * s->radius && ((s->flags >> (s_am.dir & 0x3f)) & 1);
		// PORT: a sphere fires as the car enters it. Retail's trigger fires every update inside it,
		// and with several lampposts overlapping the two slots evict each other and restart each
		// frame; the slots' own check (same sphere) is what retail relies on.
		const bool enter = in && !s->inside;
		s->inside = in;
		if (!enter)
			continue;
		s_am.sphereR = 14.01f;  // DAT_8027f134
		if (s->type == hInter) {
			if (s->radius > 13.99f)
				wind_sphere(s->pos, speed);
		} else if (s->type == hLamp)
			cyl_setup(&s_am.lamp, false, i, s->pos, speed);
		else if (s->type == hPillar)
			cyl_setup(&s_am.pillar, true, i, s->pos, speed);
	}
	cyl_update(&s_am.lamp);
	cyl_update(&s_am.pillar);
}

// UpdateSoundObjects 0x8014b628: each object's Update (SoundObject::Update 0x8014be5c: 3D mix,
// play when audible, end when not, then its member data).
static void amb_objects_update(void) {
	for (int i = 0; i < s_am.nObj; i++) {
		const bool bridge = s_am.obj[i].type == AMB_BRIDGE;
		const float mix = world_mix(s_am.obj[i].pos, bridge ? &k_mc_BridgeWarningySndObj : &k_mc_FountainSndObj);
		const int mv = (int)(mix * 32767.0f);
		AemsInst* in = &s_am.obj[i].inst;
		if (mv < 1) {
			fx_release(in);  // EndSnd
			continue;
		}
		if (!*in && s_am.city) {
			// PlaySnd: bridge 2, fountain 3, looping.
			int32_t p[5] = { bridge ? 2 : 3, 0, 0, 0, 1 };
			*in = aemsCreate(aemsClass("ENV_STATIC_LVL"), p);
		}
		if (!*in)
			continue;
		int32_t p[5];
		p[0] = bridge ? 2 : 3;
		p[3] = clampi(world_azim(s_am.obj[i].pos), 0, 0xffff);
		if (bridge) {
			// The 3D mixer's Doppler (+0xc0): st3DMCTL_BridgeWarningySndObj's scale is 0, so 1.
			p[2] = clampi((int)(mix3d_doppler(&k_mc_BridgeWarningySndObj,
				mix3d_range_rate(s_am.obj[i].pos, NULL, s_w.pos, s_w.vel)) * 4097.0f), 0, 0x1fa0);
			p[1] = mixv((mv * BRIDGE_SOUND_VOL >> 15) * BRIDGE_MASTER_VOL >> 15, MIX_CAR_WORLD);
		} else {
			p[2] = 0x1001;
			p[1] = mixv((mv * FOUNTAIN_SOUND_VOL >> 15) * FOUNTAIN_MASTER_VOL >> 15, MIX_CAR_WORLD);
		}
		p[4] = 1;
		aemsSetMemberData(*in, p);
	}
}

// ---- TrolleySoundObject (ctor 0x8014bf40, Update 0x8014bffc) ----
// CreateSoundObject 0x8014b28c makes one for a WorldObject whose SoundHash (WorldObjectInfo +0x6c)
// is "TrolleySoundObject": the running trolley. ENV_<city>'s 1 is its engine loop (PlaySnd
// 0x8014c514), 0 its bell (PlayBellSnd 0x8014c5e8), mixed by st3DMCTL_TrolleySndObj 0x802c2460
// (+0x38 / +0x3c: 20..160 m).
#define TROLLEY_MAX 4
#define TROLLEY_SOUND_VOL 0x57e4  // r13-0x6e70 TrolleySoundVolume
#define TROLLEY_BELL_VOL 0x5014   // r13-0x6e6c TrolleyBellSoundVolume
#define TROLLEY_MASTER_VOL 0x7fff // r13-0x6e58 gfTrolleyMasterVolume
#define TROLLEY_BELL_DIST 80.0f   // +0x204 (DAT_802800ec)
static struct {
	AemsInst eng[TROLLEY_MAX], bell[TROLLEY_MAX];
	float fade[TROLLEY_MAX];      // +0x268 the bell's cInterpLine (+0x2ec its value)
	bool fading[TROLLEY_MAX];     // +0x2f4
	int bells;
} s_trl;

static void trolley_stop(void) {
	for (int i = 0; i < TROLLEY_MAX; i++) {
		fx_release(&s_trl.eng[i]);
		fx_release(&s_trl.bell[i]);
	}
	memset(&s_trl, 0, sizeof s_trl);
}

void ugengine_trolleys(int n, const float pos[][3], const float vel[][3], int nCars, const float cars[][3],
                       float dt) {
	if (!s_w.on || !s_am.city)
		return;
	if (n > TROLLEY_MAX)
		n = TROLLEY_MAX;
	for (int i = n; i < TROLLEY_MAX; i++) {
		fx_release(&s_trl.eng[i]);
		fx_release(&s_trl.bell[i]);
	}
	for (int i = 0; i < n; i++) {
		const float* p = pos[i];
		// SoundObject::Update 0x8014be5c: the 3D mix (+0x58 volume, +0x54 azimuth, +0xc0 Doppler);
		// silent, the sounds end (EndSnd).
		const int mv = (int)(world_mix(p, &k_mc_TrolleySndObj) * 32767.0f);
		if (mv < 1) {
			fx_release(&s_trl.eng[i]);
			fx_release(&s_trl.bell[i]);
			s_trl.fading[i] = false;
			continue;
		}
		const int az = clampi(world_azim(p), 0, 0xffff);
		// GenerateDopplerFactor: st3DMCTL_TrolleySndObj's scale is 0, so no shift.
		const int pitch = clampi((int)(mix3d_doppler(&k_mc_TrolleySndObj, mix3d_range_rate(p, vel[i], s_w.pos, s_w.vel)) * 4097.0f),
		                         0, 0x1fa0);
		if (!s_trl.eng[i]) {
			int32_t q[5] = { 1, 0, 0xfff, 0, 1 };
			s_trl.eng[i] = aemsCreate(aemsClass("ENV_STATIC_LVL"), q);
		}
		if (s_trl.eng[i]) {
			const int v = (mv * TROLLEY_SOUND_VOL >> 15) * TROLLEY_MASTER_VOL >> 15;
			int32_t q[5] = { 1, mixv(v, MIX_CAR_WORLD), pitch, az, 1 };
			aemsSetMemberData(s_trl.eng[i], q);
		}
		// The bell: a racer within 80 m and inside 45 degrees of where the trolley heads (the
		// heading in x / y; bSin(45 deg + pi / 2) the cone's cosine).
		float h[2] = { vel[i][0], vel[i][1] };
		const float hl = sqrtf(h[0] * h[0] + h[1] * h[1]);
		bool ahead = false;
		if (hl > 1e-4f) {
			h[0] /= hl;
			h[1] /= hl;
			for (int c = 0; c < nCars; c++) {
				const float d[2] = { cars[c][0] - p[0], cars[c][1] - p[1] };
				const float dl = sqrtf(d[0] * d[0] + d[1] * d[1]);
				if (dl > TROLLEY_BELL_DIST || dl < 1e-4f)
					continue;
				const float dd = (d[0] * h[0] + d[1] * h[1]) / dl;
				if (dd > 0.0f && dd > 0.70710678f) {
					ahead = true;
					if (!s_trl.bell[i]) {  // PlayBellSnd
						int32_t q[5] = { 0, 0, 0xfff, 0, 1 };
						s_trl.bell[i] = aemsCreate(aemsClass("ENV_STATIC_LVL"), q);
						s_trl.fade[i] = 1.0f;
						s_trl.fading[i] = false;
						s_trl.bells++;
						elog("trolley %d: the bell (a car %.0f m ahead)", i, (double)dl);
					}
				}
			}
		}
		if (!ahead && s_trl.bell[i] && !s_trl.fading[i])
			s_trl.fading[i] = true;  // cInterpLine 1 -> 0 over 200 (PORT: ms)
		if (s_trl.fading[i]) {
			s_trl.fade[i] -= dt / 0.2f;
			if (s_trl.fade[i] <= 0.0f) {  // EndBellSnd
				s_trl.fading[i] = false;
				fx_release(&s_trl.bell[i]);
			}
		}
		if (s_trl.bell[i]) {
			const int v = (int)((float)(mv * TROLLEY_BELL_VOL >> 15) * s_trl.fade[i]);
			int32_t q[5] = { 0, mixv(v, MIX_CAR_WORLD), pitch, az, 1 };
			aemsSetMemberData(s_trl.bell[i], q);
		}
	}
}

// ---- The tunnel (EAXTunerCar) ----
// ShouldPlayTunnelWoosh 0x80141db0: over 45 mph, heading within 0.8 of the route's way and the
// zone's woosh flag. PORT: the route point's direction as the car's velocity.
static bool tunnel_should_woosh(void) {
	if (s_fx.speed * 2.237f < 45.0f)
		return false;
	const float ang = s_w.heading * (2.0f * (float)M_PI / 65536.0f);
	const float fwd[2] = { cosf(ang), sinf(ang) };
	if (dot2n(fwd, s_w.vel) < 0.8f)
		return false;
	return s_am.wooshFlag == 1;
}

static void tunnel_woosh(int id, int vol) {
	fx_release(&s_am.woosh);  // DestroyTunnelWoosh
	s_am.wooshInterp = 1.0f;
	s_am.wooshId = id;
	int32_t p[5] = { id, mixv(vol, MIX_CAR_WORLD), 0x1000, 0, 0 };
	s_am.woosh = aemsCreate(aemsClass("ENV_STATIC"), p);
	s_am.nWoosh++;
}

static void refl_destroy(void) {
	if (s_am.refl)
		mixmgr_end(MIX_TUNNEL);  // DestroyReflection 0x8014179c: EndMixType(4)
	fx_release(&s_am.reflInst);
	s_am.refl = false;
}

// Refl_Update 0x80141230, after the engine's own member data `eng` (SetEngineVol's).
static void tunnel_update(const int32_t eng[19], float nrpm, float dt) {
	if (!s_w.on || !s_tr.env)
		return;
	const TrackPathZone* z = NULL;
	bool found = false;
	for (;;) {
		z = tp_find_zone(s_w.pos, 0x20, z);  // TUNNEL
		if (!z)
			break;
		if (z->resetBelowZ != 0.0f && z->resetBelowZ < s_w.pos[2])
			continue;  // a tunnel under the road the car is on
		found = true;
		break;
	}
	if (found) {
		if (!s_am.refl) {
			s_am.wooshFlag = z->data[0];
			if (tunnel_should_woosh())
				tunnel_woosh(0xb, TUNNEL_WOOSH_VOL);  // PlayTunnelEntranceSnd
			// InitializeReflection 0x80141830 / Create_Reflection 0x801415dc: another PLAYER_CAR,
			// fading in over 500 ms; SetMixType(4), the tunnel's mix.
			mixmgr_set(MIX_TUNNEL, -1.0f, false);
			s_am.refl = true;
			s_am.reflT = 0.0f;
			int32_t p[19] = { 0 };
			p[1] = clampi(s_e.cls, 0, 7);
			p[2] = clampi(s_e.level, 0, 4);
			s_am.reflInst = aemsCreate(aemsClass("PLAYER_CAR"), p);
			s_am.nTunnel++;
		}
		// The walls to the camera's right and left: the reflection comes from the nearer.
		const float a = sinf(s_w.eyeYaw * (2.0f * (float)M_PI / 65536.0f));
		const float b = cosf(s_w.eyeYaw * (2.0f * (float)M_PI / 65536.0f));
		const float f[2] = { b, a };  // the camera's forward
		const float d1v[2] = { f[1], -f[0] }, d2v[2] = { -f[1], f[0] };
		float o1[2], o2[2];
		const bool h1 = tp_zone_get_intercept(z, o1, s_w.pos, d1v);
		const bool h2 = tp_zone_get_intercept(z, o2, s_w.pos, d2v);
		if (h1 && h2) {
			const float d1 = sqrtf((s_w.pos[0] - o1[0]) * (s_w.pos[0] - o1[0]) + (s_w.pos[1] - o1[1]) * (s_w.pos[1] - o1[1]));
			const float d2 = sqrtf((s_w.pos[0] - o2[0]) * (s_w.pos[0] - o2[0]) + (s_w.pos[1] - o2[1]) * (s_w.pos[1] - o2[1]));
			if (d1 + d2 > 1e-4f)
				s_am.ratio = (int)(d2 / (d1 + d2) * 1024.0f);
		}
	} else if (s_am.refl) {
		if (s_am.wooshFlag == 1 && tunnel_should_woosh()) {
			// PlayTunnelExitSnd: x REFL_VELOCITY_ROLLOFF (0.15 at 30 mph .. 1 at 170 mph).
			const float r = slope(s_fx.speed * 2.237f, 30.0f, 170.0f, 0.15f, 1.0f);
			tunnel_woosh(0xc, (int)(TUNNEL_WOOSH_VOL * r));
		}
		refl_destroy();  // DestroyReflection 0x8014179c
	}
	// UpdateTunnelWoosh 0x80141ba8: EndTunnelWoosh restarts its 150 ms fade every update the
	// woosh should not play, so it only dips by one update's step; it ends with its sample.
	if (s_am.woosh) {
		if (!tunnel_should_woosh())
			s_am.wooshInterp = 1.0f - (dt >= 0.15f ? 1.0f : dt / 0.15f);
		if (aemsRefCount(s_am.woosh) < 2)
			fx_release(&s_am.woosh);  // DestroyTunnelWoosh: the sample is done
		else {
			int32_t p[5] = { s_am.wooshId, mixv((int)(TUNNEL_WOOSH_VOL * s_am.wooshInterp), MIX_CAR_WORLD), 0x1000,
				             0, 0 };
			aemsSetMemberData(s_am.woosh, p);
		}
	}
	// Refl_UpdateParams 0x80141edc. PORT: the chase view's exhaust volume (+0x21c; +0x218 in mix
	// mode 2), the pitch's +0x1158 term as 0.
	if (s_am.refl && s_am.reflInst) {
		s_am.reflT += dt / 0.5f;
		if (s_am.reflT > 1.0f) s_am.reflT = 1.0f;
		int32_t p[19] = { 0 };
		p[1] = clampi(s_e.cls, 0, 7);
		p[2] = clampi(s_e.level, 0, 4);
		p[9] = clampi((int)((REFL_VOL * eng[9] >> 15) * s_am.reflT), 0, 0x7fff);
		p[5] = clampi((int)(nrpm * 0.1024f), 0, 0x400);
		p[7] = 0x400;
		p[16] = clampi(eng[16], 0, 0x400);
		p[17] = clampi(0xbfff - (int)(s_am.ratio * (1.0f / 1024.0f) * 32767.0f), 0, 0x10000);
		p[18] = clampi(rd16(s_e.set + 0x52) - 300, -0x3fff, 0x3fff);
		aemsSetMemberData(s_am.reflInst, p);
	}
}

static void amb_start(const char* gameDir, int track, bool reverse, bool drift) {
	char path[256];
	snprintf(path, sizeof path, "%s/SOUND/IG_GLOBAL/ENV_CHINA01_MB.AEM", gameDir);
	if (!drift) s_am.city = aemsLoadAs(path, AUDIO_BUS_SFX, "ENV_STATIC_LVL");
	amb_create(track);
	u32 len = 0;
	const u8* tb = trackworld_trackb(&len);
	amb_load_spheres(tb, len);
	s_am.dir = reverse ? 1 : 0;
	elog("world: city %s; track %d: %d sound object(s), %d sound sphere(s)", s_am.city ? "ok" : "-", track, s_am.nObj,
	     s_am.nSph);
}

static void amb_stop(void) {
	for (int i = 0; i < AMB_OBJ_MAX; i++)
		fx_release(&s_am.obj[i].inst);
	cyl_release(&s_am.lamp);
	cyl_release(&s_am.pillar);
	fx_release(&s_am.woosh);
	fx_release(&s_am.reflInst);
	if (s_am.city) aemsUnload(s_am.city);
	free(s_am.sph);
	memset(&s_am, 0, sizeof s_am);
}

// ---- EAXS_WindNoise (Update 0x8014e3b8, UpdateCSISParams 0x8014ea10) ----
// Two sources (1 - ratio) x 65 m from the car, 0x500 + ratio x 19200 either side of its heading;
// an intersection's sound sphere sweeps them out to its sides (wind_sphere / wind_sweep).
static void wind_update(float dt) {
	if (!s_w.windInst)
		return;
	float sp = s_fx.speed;
	sp = sp < 2.0f ? 2.0f : sp > 57.95f ? 57.95f : sp;
	const float ratio = sp / 58.0f;
	float off = (1.0f - ratio) * 65.0f;
	if (off < s_am.sphereR)
		off = s_am.sphereR * 1.01f;
	const float ang = (0x500 + ratio * 19200.0f) * (2.0f * (float)M_PI / 65536.0f);
	const float h = s_w.heading * (2.0f * (float)M_PI / 65536.0f);
	const float fx = cosf(h), fy = sinf(h);
	for (int k = 0; k < 2; k++) {
		const float a = k ? -ang : ang;
		s_am.ws.n[k][0] = s_w.pos[0] + off * (cosf(a) * fx - sinf(a) * fy);
		s_am.ws.n[k][1] = s_w.pos[1] + off * (sinf(a) * fx + cosf(a) * fy);
		s_am.ws.n[k][2] = s_w.pos[2];
	}
	wind_sweep(dt * 1000.0f);
	int vol[2], az[2];
	for (int k = 0; k < 2; k++) {
		const float* src = s_am.ws.mode == 1 ? s_am.ws.m[k] : s_am.ws.n[k];
		// The 3D mixer's volume (st3DMCTL_Wind 1..65 m) x 11000 / 32767 (the in-car flags clear);
		// PORT: r13-0x6e48 is 1.
		vol[k] = clampi((int)(ratio * 11000.0f * world_mix(src, &k_mc_Wind)), 0, 0x7fff);
		az[k] = clampi(world_azim(src), 0, 0xffff);
	}
	// UpdateCSISParams: AdjustVolume, then AdjustVolDuckForMusic on both.
	int32_t p[7] = { 0, mixmgr_duck(mixv(vol[0], MIX_CAR_WIND)), 0x1000, az[0], mixmgr_duck(mixv(vol[1], MIX_CAR_WIND)), az[1],
		             clampi((int)(ratio * 1040.0f), 0, 0x410) };
	aemsSetMemberData(s_w.windInst, p);
}

// IsPlayerCarInRange 0x801394dc: within 30 m, ahead of the traffic car (inside 40 degrees of its
// travel; 115 in the bumper / hood view, not ported) and not driving the same way (inside 20).
static bool tr_in_range(int i) {
	const float* p = s_tr.car[i].pos;
	const float to[2] = { s_w.pos[0] - p[0], s_w.pos[1] - p[1] };
	const float dz = s_w.pos[2] - p[2];
	if (to[0] * to[0] + to[1] * to[1] + dz * dz > 30.0f * 30.0f)
		return false;
	const float* tv = s_tr.car[i].vel;
	if (dot2n(to, tv) < cosf(40.0f * (float)M_PI / 180.0f))
		return false;
	const float ang = s_w.heading * (2.0f * (float)M_PI / 65536.0f);
	const float fwd[2] = { cosf(ang), sinf(ang) };
	return dot2n(fwd, tv) <= cosf(20.0f * (float)M_PI / 180.0f);
}

// GetPlayerSpeedRelativeToUs 0x8013a054: |the player's velocity - ours| in x, y.
static float tr_rel_speed(int i) {
	const float dx = s_w.vel[0] - s_tr.car[i].vel[0], dy = s_w.vel[1] - s_tr.car[i].vel[1];
	return sqrtf(dx * dx + dy * dy);
}

// The 3D mixer's Doppler factor (+0xcc; GenerateDopplerFactor 0x80145fb0 with
// st3DMCTL_TrafficCar's scale 0.5). PORT: the listener is the player's car.
static float tr_doppler(int i) {
	return mix3d_doppler(&k_mc_TrafficCar, mix3d_range_rate(s_tr.car[i].pos, s_tr.car[i].vel, s_w.pos, s_w.vel));
}

// CSIS_UpdateHOnk 0x80139c84: azimuth, the Doppler pitch, the volume through the mixer.
// r13-0x6e84 is TRAFFIC_HORN_VOLUME (0x6590; +0x2d0 as 1); the 3D mixer's volume with st3DMCTL_TrafficCar.
static void tr_horn_params(int i, int32_t p[5]) {
	p[1] = mixv((int)(0x6590 * world_mix(s_tr.car[i].pos, &k_mc_TrafficCar)), MIX_CAR_WORLD);
	p[2] = clampi((int)(tr_doppler(i) * 4096.0f), 0, 0x1fa0);
	p[3] = clampi(world_azim(s_tr.car[i].pos), 0, 0xffff);
	p[4] = 0;
}

static void traffic_update(float dt) {
	if (s_tr.paused)
		return;  // ugengine_mute: nothing new while the pause menu is up
	s_tr.clock += dt;
	if (!s_tr.env)
		return;
	for (int i = 0; i < UG_TRAFFIC_MAX; i++) {
		if (!s_tr.car[i].seen) {
			fx_release(&s_tr.car[i].horn);
			fx_release(&s_tr.car[i].driveBy);
			continue;
		}
		s_tr.car[i].seen = false;
		const float now = s_tr.clock;
		// UpdateDriveBy: within 5 m, more than 25 m/s apart and 3 s since the last.
		const float rel = tr_rel_speed(i);
		if (!s_tr.car[i].driveBy) {
			const float* p = s_tr.car[i].pos;
			const float dx = s_w.pos[0] - p[0], dy = s_w.pos[1] - p[1];
			if (dx * dx + dy * dy < 25.0f && rel > 25.0f && now > s_tr.car[i].lastDriveBy + 3.0f) {
				float f = (rel - 25.0f) / 75.0f;
				f = f < 0 ? 0 : f > 1 ? 1 : f;
				// TRAFFIC_MIN_WOOSH_VOLUME (r13-0x6e7c, 0x3a98) to TRAFFIC_MAX_WOOSH_VOLUME (-0x6e80, 0x6784).
				int32_t q[5];
				q[0] = (int)(tr_rand() * 3.0f);
				if (q[0] > 2) q[0] = 2;
				q[1] = mixmgr_amp(mixv((int)(0x3a98 + f * (0x6784 - 0x3a98)), MIX_CAR_WORLD));
				q[2] = clampi((int)(f * 1100.0f) + 0xd48, 0, 0x1fa0);
				q[3] = clampi(world_azim(p), 0, 0xffff);
				q[4] = 0;
				s_tr.car[i].driveBy = aemsCreate(aemsClass("ENV_STATIC"), q);
				s_tr.car[i].lastDriveBy = now;
				s_tr.driveBys++;
			}
		} else if (rel <= 25.0f || aemsRefCount(s_tr.car[i].driveBy) < 2)
			fx_release(&s_tr.car[i].driveBy);
		// Update: the horn.
		if (!s_tr.car[i].horn) {
			if (now > s_tr.car[i].hornEnd + 3.0f && now > s_tr.car[i].lastCheck + 3.0f &&
			    sqrtf(s_w.vel[0] * s_w.vel[0] + s_w.vel[1] * s_w.vel[1] + s_w.vel[2] * s_w.vel[2]) > 25.0f &&
			    tr_in_range(i)) {
				if (tr_rand() < 0.3f || now > s_tr.lastHonk + 5.0f) {
					// CSIS_BeginHonk: horn 5 / 6, a large car's 7.
					int32_t q[5];
					tr_horn_params(i, q);
					q[0] = tr_large(s_tr.car[i].type) ? 7 : 5 + (tr_rand() < 0.5f ? 0 : 1);
					s_tr.car[i].hornId = q[0];
					s_tr.car[i].horn = aemsCreate(aemsClass("ENV_STATIC"), q);
					s_tr.car[i].hornStart = s_tr.lastHonk = now;
					s_tr.car[i].hornLen = 1.2f + tr_rand() * 2.8f;
					s_tr.honks++;
				} else
					s_tr.car[i].lastCheck = now;
			}
		} else if (now < s_tr.car[i].hornStart + s_tr.car[i].hornLen) {
			int32_t q[5];
			tr_horn_params(i, q);
			q[0] = s_tr.car[i].hornId;
			aemsSetMemberData(s_tr.car[i].horn, q);
		} else {
			// EndCarHonk / CSIS_EndHonk.
			fx_release(&s_tr.car[i].horn);
			s_tr.car[i].hornEnd = now;
		}
	}
}

void ugengine_traffic_set(int slot, int carType, const float pos[3], const float vel[3]) {
	if (slot < 0 || slot >= UG_TRAFFIC_MAX)
		return;
	s_tr.car[slot].seen = true;
	s_tr.car[slot].type = carType;
	memcpy(s_tr.car[slot].pos, pos, sizeof s_tr.car[slot].pos);
	memcpy(s_tr.car[slot].vel, vel, sizeof s_tr.car[slot].vel);
}

// ---- EAXTunerCar's bottom-out and jump-landing thumps ---------------------------------------------
// IMPACT_WORLD one-shots, { volume, pitch 0x1000, azimuth (+0x60), sample, intensity }:
// - BottomOutPlay 0x8013b600, from SFXMessage 5 (TriggerCarTerrainEffects' BOTTOM_OUT, every racer;
//   EAXAITunerCar::SFXMessage forwards to it): BOTTOM_OUT_VOL 0x55f0, sample bRandom(3), intensity
//   (BOTTOM_OUT x 32767) x 127 / 32767. A new one releases the last (+0x28c).
// - LandJumpPlay 0x8013b3fc (+0x290), the human player's only: JUMP_LANDING_VOL 0x6784, sample 12
//   (12 + bRandom(1)), intensity level x 127.
// Both made with AdjustVolume on channel 10 and kept at their volume on channel 7 by
// BottomOutUpdate 0x8013b828 each frame until they end. PORT: AdjustVolume's x (+0x64 >> 15), the
// car's 3D mix volume, is 1 for the player and the AI engines' distance mix for an opponent.
#define UG_BO_CARS (1 + UG_AI_MAX)
static struct {
	AemsInst bo[UG_BO_CARS], land;
	int32_t boP[UG_BO_CARS][5], landP[5];  // their member data (+0x28c / +0x290's blocks)
	bool air;           // +0x298: airborne
	float airT;         // +0x29c: its time (s)
	float ratio[2];     // this frame's front suspensions over their bump stops
	u32 rng;
	int nBo, nLand;
} s_bo;

static int bo_rand(int n) {  // bRandom(int): 0 .. n - 1
	s_bo.rng = s_bo.rng * 1664525u + 1013904223u;
	return (int)((s_bo.rng >> 8) % (u32)n);
}

static float bo_gain(int car) {
	if (car <= 0)
		return 1.0f;
	return world_mix(s_w.ai[car - 1].pos, &k_mc_AIEngines);
}

void ugengine_bottom_out(int car, float intensity) {
	if (!s_w.on || !s_w.impact || car < 0 || car >= UG_BO_CARS)
		return;
	fx_release(&s_bo.bo[car]);
	if (s_bo.rng == 0)
		s_bo.rng = 0x3c6ef372u;
	const float g = bo_gain(car);
	const int sample = bo_rand(3);
	const u32 v = (u32)(int)(intensity * 32767.0f);
	const int inten = (int)((float)v * 127.0f / 32767.0f);
	const float* pos = car == 0 ? s_w.pos : s_w.ai[car - 1].pos;
	int32_t* p = s_bo.boP[car];
	p[0] = tunerv((int)(0x55f0 * g), MIX_CAR_AI);
	p[1] = 0x1000;
	p[2] = clampi(world_azim(pos), 0, 0xffff);
	p[3] = clampi(sample, 0, 0x32);
	p[4] = clampi(inten, 0, 0x7f);
	s_bo.bo[car] = aemsCreate(aemsClass("IMPACT_WORLD"), p);
	s_bo.nBo++;
	elog("bottom out: car %d, sample %d, intensity %d", car, sample, inten);
}

void ugengine_fx_susp(const float ratio[2]) {
	s_bo.ratio[0] = ratio[0];
	s_bo.ratio[1] = ratio[1];
}

// JumpLandingIntensity 0x80342610 (0.4 .. 1 over 0.4 .. 1).
static void bo_land(float level) {
	fx_release(&s_bo.land);
	int32_t* p = s_bo.landP;
	p[0] = tunerv(0x6784, MIX_CAR_AI);
	p[1] = 0x1000;
	p[2] = clampi(world_azim(s_w.pos), 0, 0xffff);
	p[3] = 12 + bo_rand(1);
	p[4] = clampi((int)(level * 127.0f), 0, 0x7f);
	s_bo.land = aemsCreate(aemsClass("IMPACT_WORLD"), p);
	s_bo.nLand++;
	elog("jump landing: level %.2f (ratios %.2f %.2f)", (double)level, (double)s_bo.ratio[0], (double)s_bo.ratio[1]);
}

static void bo_keep(AemsInst* i, int32_t p[5], int vol) {
	if (!*i)
		return;
	p[0] = tunerv(vol, MIX_CAR_IMPACT);
	aemsSetMemberData(*i, p);
	if (aemsRefCount(*i) < 2)
		fx_release(i);
}

static void bo_update(float dt) {
	if (!s_w.impact)
		return;
	// The landing: airborne while no wheel is down (its time from 0); both front wheels down after
	// more than 0.1 s in the air: the two front suspensions' JumpLandingIntensity, halved.
	int down = 0;
	for (int w = 0; w < 4; w++)
		down += s_w.ground[w];
	if (down == 0) {
		if (!s_bo.air) {
			s_bo.air = true;
			s_bo.airT = 0.0f;
		}
		s_bo.airT += dt;
	}
	if (s_w.ground[0] && s_w.ground[1] && s_bo.air && s_bo.airT > 0.1f) {
		float sum = 0.0f;
		for (int w = 0; w < 2; w++)
			sum += slope(__builtin_fabsf(s_bo.ratio[w]), 0.4f, 1.0f, 0.4f, 1.0f);
		bo_land(sum * 0.5f);
		s_bo.air = false;
		s_bo.airT = 0.0f;
	}
	if (down == 1 && s_bo.air) {
		s_bo.air = false;
		s_bo.airT = 0.0f;
	}
	for (int k = 0; k < UG_BO_CARS; k++)
		if (s_bo.bo[k])
			bo_keep(&s_bo.bo[k], s_bo.boP[k], (int)(0x55f0 * bo_gain(k)));
	bo_keep(&s_bo.land, s_bo.landP, 0x6784);
}

static void bo_stop(void) {
	if (s_bo.nBo || s_bo.nLand)
		elog("world: bottom-outs %d, jump landings %d", s_bo.nBo, s_bo.nLand);
	for (int k = 0; k < UG_BO_CARS; k++)
		fx_release(&s_bo.bo[k]);
	fx_release(&s_bo.land);
	memset(&s_bo, 0, sizeof s_bo);
}

static void world_update(float dt) {
	if (!s_w.on)
		return;
	if (s_w.road) road_update();
	if (s_tr.env)
		sphere_update();
	wind_update(dt);
	amb_objects_update();
	coll_update(dt);
	bo_update(dt);
	ai_update(dt);
	traffic_update(dt);
	if (++s_w.logN % 300 == 1) {
		int ai = 0, coll = 0;
		for (int i = 0; i < UG_AI_MAX; i++) ai += s_w.ai[i].inst != NULL;
		for (int i = 0; i < UG_COLL_MAX; i++) coll += s_w.coll[i].impact || s_w.coll[i].scrape;
		elog("world: road loops %d/%d (terrain %d/%d), wind %s, AI engines %d, collisions %d, traffic honks %d "
		     "drive-bys %d", s_w.loop[0], s_w.loop[1], s_w.lastTerrain[0], s_w.lastTerrain[1],
		     s_w.windInst ? "on" : "-", ai, coll, s_tr.honks, s_tr.driveBys);
		int objs = 0;
		for (int i = 0; i < s_am.nObj; i++) objs += s_am.obj[i].inst != NULL;
		elog("world: sound objects %d/%d, sphere sounds %d, wind sweep %d, tunnel %s (entered %d, wooshes %d, "
		     "flag %d, ratio %d)", objs, s_am.nObj, s_am.nSpheres, s_am.ws.mode, s_am.refl ? "in" : "out",
		     s_am.nTunnel, s_am.nWoosh, s_am.wooshFlag, s_am.ratio);
	}
}


void ugengine_update(float dt) {
	if (s_e.inst) {
		// UpdateCarPhysics 0x80142a84 / UpdateRPM: rpm / max x 10000 (state 0: no shift curve).
		const float nrpm = s_e.maxRpm > 0.0f ? s_e.rpm / s_e.maxRpm * 10000.0f : 0.0f;
		// UpdateTorque: state 0 averages the throttle (x 100) into +0x1f10. PORT: Average's
		// window as a ~0.1 s smoothing.
		const float k = dt >= 0.1f ? 1.0f : dt / 0.1f;
		s_e.avgThr += (s_e.thr * 100.0f - s_e.avgThr) * k;
		// RotationUpdate 0x80142734: the angle folded to 0..0x7fff, >> 5. UpdatePov 0x80142a2c sets
		// +0x288 for the drive camera (mover type 1 / 0x11) and +0x284 from the Camera's +0x24
		// (PORT: taken as the POV type): the bumper's is settings +0x3e, the others' + settings +0x3c.
		int rot = s_e.rel;
		if (rot > 0x7fff) rot = 0xffff - rot;
		rot >>= 5;
		rot = s_x.pov == 2 ? rd16(s_e.set + 0x3e) : rot + rd16(s_e.set + 0x3c);
		rot = clampi(rot, 0, 0x400);
		const int gear = s_fx.newGear;
		x_accel(dt);
		x_mix(nrpm, gear);
		mixmgr_update(dt);
		mix_streams();
		x_dyn(nrpm, gear, dt);
		if (s_x.chatBank) x_chatter(nrpm, rot, dt);
		// UpdateEngineVol 0x8013f4bc.
		// PORT: at rotation 0 retail reads the word past the table (32767), so the engine layer
		// flips full / silent as the chase camera wobbles about 0; the table's own end (0) here.
		float eng = (float)(rd16(s_e.set + 10) * k_q15[rot ? (0x400 - rot) >> 1 : 511] >> 15);
		float exh = (float)(rd16(s_e.set + 0xc) * k_q15[rot >> 1] >> 15);
		if (s_x.dynAdd) {
			eng += s_x.dynAdd;
			exh += s_x.dynAdd;
		}
		if (s_x.dynV != 0.0f) {
			const float mix = rdf(s_e.set + 0x4c);
			if (s_x.pov == 2) {
				const float d = eng - exh;
				if (d > 0.0f) {
					const float inc = s_x.dynV * mix * d;
					eng += inc;
					exh *= inc / eng + 1.0f;
				}
			} else {
				const float d = exh - eng;
				if (d > 0.0f) eng += s_x.dynV * mix * d;
			}
		}
		if (!s_x.swell.done) {  // the post-shift swell (+0x1bd0)
			interp_update(&s_x.swell, dt);
			eng += eng * s_x.swell.v;
			exh += exh * s_x.swell.v;
		}
		if (s_x.pov != 2 && s_x.duck.v < 1.0f) {  // the spark chatter's duck (+0x10a4)
			eng *= s_x.duck.v;
			exh *= s_x.duck.v;
		}
		// SetEngineVol 0x801424b4.
		int32_t p[19] = { 0 };
		p[1] = s_e.cls;
		p[2] = s_e.level;
		p[4] = p[5] = clampi((int)(nrpm * 0.1024f), 0, 0x400);
		p[6] = p[7] = clampi((int)(s_e.avgThr * 1024.0f * 0.01f), 0, 0x400);
		p[8] = tunerv((int)eng, MIX_CAR_ENGINE);
		p[9] = tunerv((int)exh, MIX_CAR_ENGINE);
		p[16] = rot;
		p[17] = 0;  // the azimuth: the player's car is straight ahead of the listener
		p[18] = clampi(rd16(s_e.set + 0x52), -0x3fff, 0x3fff);
		aemsSetMemberData(s_e.inst, p);
		tunnel_update(p, nrpm, dt);
		fx_update(nrpm, rot, dt);
		if (++s_e.logN % 300 == 1 || (s_e.logN <= 60 && s_e.logN % 5 == 0))  // PORT: every 300 frames (#104: the start)
			elog("rpm %d load %d eng %d exh %d rot %d (pov %d), dyn %d/%.2f, chatter %d, %d voice(s), %d "
			     "instance(s)", p[4], p[6], p[8], p[9], p[16], s_x.pov, s_x.dynState, (double)s_x.dynV, s_x.nChat,
			     aemsVoicesPlaying(), aemsLiveInstances());
	}
	world_update(dt);
	aemsUpdate(dt);
}

// EAXFrontEnd's drive-on sounds (FE_MB's FEDriveOn): per car index (GarageMainScreen +0x10c, two
// so the car driving off and the one driving on overlap) its idle (0x53), drive-on (0x54) and
// drive-off (0x55). FE_MB is loaded on the first use in the front end and freed when a race starts
// (ugengine_start / ugengine_world_start) or by ugengine_fe_free.
static const int k_driveOnVol[3] = { 5000, 23500, 23500 };  // DriveOnVolumes 0x802c1ef0
static struct {
	AemsBank* bank;
	bool tried;
	AemsInst inst[2][3];
	bool ending[2][3];
	int id[2][3];       // the instance's sample (member data [0])
	float endT[2][3];   // EndDriveOnSnd's cInterpLine (300 ms) left
	int idx;            // the shown car's index, 0 / 1
	bool shown;         // a car was on show last frame
} s_fd;

static void fe_destroy(int car, int st) {
	fx_release(&s_fd.inst[car][st]);
	s_fd.ending[car][st] = false;
}

static AemsInst s_feLoop[2];  // EAXFrontEnd +0x26c, +0x270 (sample 0x12)

void ugengine_fe_free(void) {
	fx_release(&s_feLoop[0]);
	fx_release(&s_feLoop[1]);
	for (int c = 0; c < 2; c++)
		for (int s = 0; s < 3; s++)
			fx_release(&s_fd.inst[c][s]);
	if (s_fd.bank) aemsUnload(s_fd.bank);
	memset(&s_fd, 0, sizeof s_fd);
}

// GetDriveOnIndexOffsetForCarType 0x801375c8: the class's first sample.
static int fe_class_offset(int carType) {
	switch (k_classMap[aems_car_index(carType)]) {
	case 0: return 3;
	case 1: return 9;
	case 3: return 6;
	default: return 0;
	}
}

static bool fe_bank(const char* gameDir) {
	if (!s_fd.bank && !s_fd.tried) {
		s_fd.tried = true;
		char path[256];
		snprintf(path, sizeof path, "%s/SOUND/FE/FE_MB.AEM", gameDir);
		s_fd.bank = aemsLoad(path, AUDIO_BUS_SFX);
		elog("FE: FE_MB %s", s_fd.bank ? "ok" : "missing -- no drive-on sounds");
	}
	return s_fd.bank != NULL;
}

// PlayDriveOnSnd 0x80137648.
static void fe_play(int st, int car, int carType) {
	fe_destroy(car, st);
	int32_t p[4] = { clampi(st + fe_class_offset(carType), 0, 0x32), 0, 0, 0 };
	s_fd.id[car][st] = p[0];
	s_fd.inst[car][st] = aemsCreate(aemsClass("FEDriveOn"), p);
}

// EndDriveOnSnd 0x801377b0: destroyed once its 300 ms cInterpLine is done (UpdateDriveOn).
static void fe_end(int st, int car) {
	if (s_fd.inst[car][st] && !s_fd.ending[car][st]) {
		s_fd.ending[car][st] = true;
		s_fd.endT[car][st] = 0.3f;
	}
}

void ugengine_fe_ui(const char* gameDir, int trigger) {
	if (trigger < 0x12 || trigger > 0x52 || !fe_bank(gameDir))
		return;
	const int idx = trigger - 0x12;
	// AdjustVolume(0x7fff, global channel 5), then the FE volume (+0x64; PORT: full, the SFX bus
	// carries the options' volume).
	int vol = mixmgr_global(0x7fff, MIX_G_FE);
	if (vol <= 0)
		vol = 12500;  // as fesound.c: the race types leave channel 5 at 0
	if (vol > 0x7fff)
		vol = 0x7fff;
	int32_t p[4] = { idx < 0 ? 0 : idx > 0x4b ? 0x4b : idx, vol, 0x1000, 0 };
	int refs = 0;
	if (trigger <= 0x26) {
		AemsInst* slot = &s_feLoop[idx == 0x12 ? 1 : 0];
		fx_release(slot);  // PORT: retail overwrites the pointer; the last one is let go here
		p[0] = idx;
		*slot = aemsCreate(aemsClass("PlayFrontEndSample_loop"), p);
		refs = *slot ? aemsRefCount(*slot) : 0;
	} else {
		AemsInst i = aemsCreate(aemsClass("PlayFrontEndSample"), p);
		if (i) {
			refs = aemsRefCount(i);
			aemsRelease(i);
		}
	}
	elog("FE: PlayUISoundFX 0x%x -> %s sample %d (%s)", trigger,
	     trigger <= 0x26 ? "PlayFrontEndSample_loop" : "PlayFrontEndSample", p[0],
	     refs >= 2 ? "FE_MB answered" : "no module in FE_MB answered");
}

void ugengine_fe_drive(const char* gameDir, bool on, int carType) {
	if (!fe_bank(gameDir))
		return;
	if (on) {
		// TriggerDriveOn 0x800bda04: the new car (the other index) idles and drives on.
		s_fd.idx ^= 1;
		fe_play(0, s_fd.idx, carType);
		fe_play(1, s_fd.idx, carType);
	} else {
		// TriggerDriveOff 0x800bd950.
		fe_end(0, s_fd.idx);
		fe_play(2, s_fd.idx, carType);
	}
	elog("FE: %s, car type %d, index %d, sample %d", on ? "FE_DriveON" : "FE_DriveOff", carType, s_fd.idx + 1,
	     fe_class_offset(carType) + (on ? 1 : 2));
}

// UpdateDriveOn 0x801373e4. PORT: the FE volume (+0x64) and master (+0x10) as full; the SFX bus
// carries the options' volume.
static void fe_update(float dt) {
	for (int c = 0; c < 2; c++)
		for (int s = 0; s < 3; s++) {
			if (!s_fd.inst[c][s])
				continue;
			if (s_fd.ending[c][s])
				s_fd.endT[c][s] -= dt;
			if (aemsRefCount(s_fd.inst[c][s]) < 2 || (s_fd.ending[c][s] && s_fd.endT[c][s] <= 0.0f)) {
				fe_destroy(c, s);
				continue;
			}
			int32_t p[4] = { s_fd.id[c][s], k_driveOnVol[s], 0x1000, 0 };
			aemsSetMemberData(s_fd.inst[c][s], p);
		}
}

void ugengine_fe(const char* gameDir, const u8* cti, float dt) {
	if (s_e.inst)
		ugengine_stop();  // back from a race
	if (cti && !s_fd.shown && fe_bank(gameDir)) {
		// PORT: the car already on show as the garage opens idles (retail starts the idle only
		// with a drive-on).
		const int type = (int)(cti[0xc50] | cti[0xc51] << 8 | cti[0xc52] << 16 | (u32)cti[0xc53] << 24);
		bool idling = false;
		for (int c = 0; c < 2; c++)
			idling |= s_fd.inst[c][0] && !s_fd.ending[c][0];
		if (!idling)
			fe_play(0, s_fd.idx, type);
	} else if (!cti && s_fd.shown)
		for (int c = 0; c < 2; c++)
			fe_end(0, c);  // the garage left: the idle stops
	s_fd.shown = cti != NULL;
	fe_update(dt);
	fespeech_mix();
	mixmgr_update(dt);
	mix_streams();
	aemsUpdate(dt);
}

// The global channels the streams read (EAXS_MusicStream / EAXS_SpeechStream's AdjustVolume), and
// the music's duck and amp.
static void mix_streams(void) {
	// UpdateMasterVolume 0x8014f67c's duck and amp from the Music Volume setting (retail on each
	// volume change; every frame here, which comes to the same).
	mixmgr_master_volume(audioGetBusVolume(AUDIO_BUS_IG_MUSIC));
	audioSetMixLevels(mixmgr_global(0x7fff, MIX_G_MUSIC) / 32767.0f,
	                  mixmgr_global(0x7fff, MIX_G_SPEECH) / 32767.0f);
}

void ugengine_mute(bool mute) {
	audioSetBusVolume(AUDIO_BUS_ENGINE, mute ? 0.0f : s_e.gain);
	// EnterPauseMenu / ExitPauseMenu: SetGlobalMixType(8) / EndGlobalMixType(8).
	if (mute)
		mixmgr_set_global(MIX_PAUSE, -1.0f);
	else
		mixmgr_end_global(MIX_PAUSE);
	mixmgr_update(0.0f);
	mix_streams();
	// The traffic's horns and drive-bys are on the SFX bus, which the pause menu's own sounds use:
	// pausing ends each (EndCarHonk, as the honk's time running out) and starts none until the
	// race goes on (user, 2026-11-25: the horns kept sounding over the pause menu).
	s_tr.paused = mute;
	if (mute)
		for (int i = 0; i < UG_TRAFFIC_MAX; i++) {
			if (s_tr.car[i].horn)
				s_tr.car[i].hornEnd = s_tr.clock;
			fx_release(&s_tr.car[i].horn);
			fx_release(&s_tr.car[i].driveBy);
		}
}
