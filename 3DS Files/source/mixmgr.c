/* NFSUG-3DS mixmgr.c -- new for UG1: EAXMixMgr (mixmgr.h; docs/retail_mixer.md).
 *
 * Retail (SpeedPS.elf):
 *   EAXChannel (0x150 bytes): +0 the level, +4 the volume AdjustVolume uses, +0x34 the envelope's
 *     cInterpLine (value +0xb8), +0xc0 the mix fade's (value +0x144, done +0x148).
 *   ReceiveMixEvent 0x8014f018      level = the type's; the fade line from old - new to 0
 *   ReceiveEnvelopeEvent 0x8014f0b8 GenerateEnvelope 0x8014f240's stages from the envelope's value
 *   UpdateChannel 0x8014f414        volume = (level + fade) x (1 + envelope / 100), at most 0x7fff
 *   AdjustVolume 0x8014f520         vol x volume >> 15
 * The mixer has a car mixer per player (11 channels each) and one global (8); one player here.
 * PORT: AdjustVolume's g_AdjustVolPause (the pause menu) and AdjustRaceStateVolume (the race
 * coordinator's loading and pause states) are the callers' own mutes (ugengine_mute, audioSfxHold).
 */
#include "mixmgr.h"

#include <stdio.h>
#include <string.h>

#include "dbglog.h"

typedef struct {
	int prio;
	float in, out;  // the fade-in (+4) and fade-out (+8), seconds
	int car[MIX_CAR_CHANNELS];
	int glob[MIX_GLOBAL_CHANNELS];
} MixType;

// MixTypes as InitializeEnvelopes 0x80150060 fills them (the table is .bss; what it leaves is 0).
// InitializeMixes 0x8014ff90 would fill a -1 level from the last column; none is -1.
static const MixType k_types[MIX_TYPES] = {
	{ 0, 1.5f, 1.5f, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 16358 }, { 0, 0, 0, 0, 0, 0, 0, 32767 } },
	{ 1, 1.5f, 1.5f, { 0, 23700, 9000, 16500, 32700, 28500, 9000, 32767, 25000, 10000, 0 },
	  { 0, 26500, 20000, 12000, 10000, 0, 0, 0 } },
	{ 1, 1.5f, 1.5f, { 16358, 26500, 15000, 18000, 26000, 32767, 28500, 32500, 23500, 32700, 16358 },
	  { 0, 1000, 5000, 6000, 31500, 0, 0, 0 } },
	{ 1, 1.5f, 1.5f, { 0, 20000, 19000, 14000, 31500, 30500, 25000, 32767, 28500, 31000, 16358 },
	  { 16358, 29500, 15000, 11000, 28000, 0, 0, 0 } },
	{ 5, 0.1f, 0.3f, { 0, 24500, 22000, 12500, 28500, 20000, 20000, 28500, 20000, 28000, 0 },
	  { 0, 29500, 8000, 10000, 27500, 0, 0, 0 } },
	{ 10, 0.0f, 0.5f, { 0, 24000, 32767, 18000, 12000, 31500, 32500, 28000, 25000, 32500, 16358 },
	  { 16358, 29500, 6000, 6000, 28500, 0, 0, 32767 } },
	{ 0, 0.0f, 0.0f, { 0 }, { 0 } },
	{ 50, 0.0f, 0.2f, { 0, 25500, 9000, 12000, 24000, 16000, 32500, 32500, 24000, 29000, 0 },
	  { 0, 29500, 8000, 11000, 26500, 0, 0, 0 } },
	{ 100, 0.0f, 0.0f, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 16358 }, { 0, 22500, 0, 0, 0, 12500, 0, 32767 } },
	{ 101, 0.75f, 1.0f, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 16358 }, { 0, 9800, 0, 0, 0, 13500, 32767, 32767 } },
	{ 3, 5.0f, 0.5f, { 16358, 22500, 8000, 14000, 18000, 14000, 32767, 32767, 29500, 32700, 16358 },
	  { 16358, 29500, 8000, 20000, 32500, 0, 0, 0 } },
	{ 2, 4.0f, 3.0f, { 16358, 22000, 9000, 7000, 16000, 15000, 13000, 28500, 30500, 24000, 16358 },
	  { 16358, 29500, 20000, 15000, 26500, 0, 0, 0 } },
};

// The envelopes InitializeEnvelopes sets: { type, t1..t5 (ms), v1, v2 }.
const MixEnvelope mix_env_fast_attack = { 1, { 0, 100, 400, 0, 0 }, 30.0f, 0.0f };
const MixEnvelope mix_env_duck = { 2, { 0, 100, 400, 0, 0 }, -25.0f, 0.0f };
const MixEnvelope mix_env_shift_attack = { 1, { 0, 100, 550, 0, 0 }, 30.0f, 0.0f };

// cInterpLine with its stages (AddStage: from, to, ms; linear).
typedef struct {
	float from[5], to[5], ms[5];
	int n, cur;
	float t, v;
	bool done;
} Line;

static void line_set(Line* l, float v) {
	memset(l, 0, sizeof *l);
	l->v = v;
	l->done = true;
}
static void line_add(Line* l, float from, float to, float ms) {
	if (l->n >= 5)
		return;
	l->from[l->n] = from;
	l->to[l->n] = to;
	l->ms[l->n] = ms;
	if (l->n == 0) {
		l->cur = 0;
		l->t = 0.0f;
		l->v = from;
		l->done = false;
	}
	l->n++;
}
static void line_update(Line* l, float dt) {
	if (l->done)
		return;
	l->t += dt * 1000.0f;
	while (l->cur < l->n && l->t >= l->ms[l->cur]) {
		l->t -= l->ms[l->cur];
		l->v = l->to[l->cur];
		l->cur++;
	}
	if (l->cur >= l->n) {
		l->done = true;
		return;
	}
	const int c = l->cur;
	l->v = l->from[c] + (l->to[c] - l->from[c]) * (l->t / l->ms[c]);
}

typedef struct {
	int level, vol;
	Line env, fade;
} Chan;

// g_nArrayQ15PowerTable 0x802c123c: 32767 x cos(i / 511 x pi / 2), as stored.
static const short k_pow[512] = {
	32767, 32766, 32766, 32765, 32764, 32763, 32761, 32759, 32757, 32754, 32751, 32748, 32744, 32740, 32736, 32732,
	32727, 32722, 32716, 32711, 32705, 32698, 32692, 32685, 32677, 32670, 32662, 32654, 32645, 32636, 32627, 32618,
	32608, 32598, 32588, 32577, 32566, 32555, 32543, 32531, 32519, 32507, 32494, 32481, 32467, 32454, 32439, 32425,
	32410, 32395, 32380, 32365, 32349, 32333, 32316, 32299, 32282, 32265, 32247, 32229, 32211, 32192, 32173, 32154,
	32134, 32115, 32094, 32074, 32053, 32032, 32011, 31989, 31967, 31945, 31922, 31900, 31876, 31853, 31829, 31805,
	31781, 31756, 31731, 31706, 31680, 31654, 31628, 31602, 31575, 31548, 31521, 31493, 31465, 31437, 31408, 31379,
	31350, 31321, 31291, 31261, 31231, 31200, 31169, 31138, 31106, 31074, 31042, 31010, 30977, 30944, 30911, 30877,
	30844, 30810, 30775, 30740, 30705, 30670, 30634, 30599, 30562, 30526, 30489, 30452, 30415, 30377, 30339, 30301,
	30263, 30224, 30185, 30145, 30106, 30066, 30026, 29985, 29945, 29904, 29862, 29821, 29779, 29737, 29694, 29651,
	29608, 29565, 29522, 29478, 29434, 29389, 29345, 29300, 29254, 29209, 29163, 29117, 29071, 29024, 28977, 28930,
	28883, 28835, 28787, 28739, 28690, 28641, 28592, 28543, 28493, 28443, 28393, 28343, 28292, 28241, 28190, 28139,
	28087, 28035, 27983, 27930, 27877, 27824, 27771, 27717, 27663, 27609, 27555, 27500, 27445, 27390, 27335, 27279,
	27223, 27167, 27111, 27054, 26997, 26940, 26882, 26825, 26767, 26708, 26650, 26591, 26532, 26473, 26414, 26354,
	26294, 26234, 26173, 26112, 26051, 25990, 25929, 25867, 25805, 25743, 25680, 25618, 25555, 25492, 25428, 25365,
	25301, 25237, 25172, 25108, 25043, 24978, 24912, 24847, 24781, 24715, 24649, 24582, 24516, 24449, 24382, 24314,
	24247, 24179, 24111, 24042, 23974, 23905, 23836, 23767, 23697, 23628, 23558, 23488, 23417, 23347, 23276, 23205,
	23134, 23062, 22991, 22919, 22847, 22774, 22702, 22629, 22556, 22483, 22409, 22336, 22262, 22188, 22114, 22039,
	21965, 21890, 21815, 21740, 21664, 21589, 21513, 21437, 21360, 21284, 21207, 21130, 21053, 20976, 20898, 20821,
	20743, 20665, 20587, 20508, 20429, 20351, 20272, 20192, 20113, 20033, 19953, 19873, 19793, 19713, 19632, 19552,
	19471, 19390, 19308, 19227, 19145, 19063, 18981, 18899, 18817, 18734, 18652, 18569, 18486, 18402, 18319, 18235,
	18151, 18068, 17983, 17899, 17815, 17730, 17645, 17560, 17475, 17390, 17304, 17219, 17133, 17047, 16961, 16875,
	16788, 16702, 16615, 16528, 16441, 16354, 16267, 16179, 16091, 16004, 15916, 15827, 15739, 15651, 15562, 15474,
	15385, 15296, 15206, 15117, 15028, 14938, 14848, 14759, 14669, 14578, 14488, 14398, 14307, 14217, 14126, 14035,
	13944, 13853, 13761, 13670, 13578, 13486, 13394, 13302, 13210, 13118, 13026, 12933, 12841, 12748, 12655, 12562,
	12469, 12376, 12283, 12189, 12096, 12002, 11908, 11814, 11720, 11626, 11532, 11438, 11343, 11249, 11154, 11059,
	10964, 10869, 10774, 10679, 10584, 10488, 10393, 10297, 10202, 10106, 10010, 9914, 9818, 9722, 9626, 9529,
	9433, 9336, 9240, 9143, 9046, 8950, 8853, 8756, 8658, 8561, 8464, 8367, 8269, 8172, 8074, 7976,
	7879, 7781, 7683, 7585, 7487, 7389, 7291, 7193, 7094, 6996, 6898, 6799, 6700, 6602, 6503, 6404,
	6306, 6207, 6108, 6009, 5910, 5811, 5711, 5612, 5513, 5414, 5314, 5215, 5115, 5016, 4916, 4817,
	4717, 4617, 4518, 4418, 4318, 4218, 4118, 4018, 3918, 3818, 3718, 3618, 3518, 3418, 3318, 3217,
	3117, 3017, 2917, 2816, 2716, 2616, 2515, 2415, 2314, 2214, 2113, 2013, 1912, 1812, 1711, 1610,
	1510, 1409, 1309, 1208, 1107, 1007, 906, 805, 705, 604, 503, 402, 302, 201, 100, 0,
};

// UpdateMasterVolume 0x8014f67c's results (+0x4528 the duck, +0x452c the amp). Kept apart from the
// mix types (Initialize does not touch them).
static int s_duck = 0x7fff, s_amp = 0x7fff;
static bool s_noDuck;  // TheRaceParameters +0x60 / +0x64, bIsDriftRace / bIsDragRace

static struct {
	Chan car[MIX_CAR_CHANNELS], glob[MIX_GLOBAL_CHANNELS];
	int cur, prev;
	bool active[MIX_TYPES];
	bool init;
} s_m;

static void chan_init(Chan* c) {  // EAXChannel::Initialize 0x8014efc4
	c->level = c->vol = 0x3fe6;
	line_set(&c->env, 0.0f);
	line_set(&c->fade, 0.0f);
}

static void chan_mix(Chan* c, int level, float fade) {  // ReceiveMixEvent
	const int old = c->level;
	c->level = level;
	memset(&c->fade, 0, sizeof c->fade);
	line_add(&c->fade, (float)(old - level), 0.0f, fade * 1000.0f);
	if (fade <= 0.0f)
		line_set(&c->fade, 0.0f);
}

static void chan_update(Chan* c, float dt) {  // UpdateChannel
	line_update(&c->env, dt);
	line_update(&c->fade, dt);
	float v = (float)c->level;
	if (!c->fade.done)
		v += c->fade.v;
	int vol = (int)(v * (c->env.v * 0.01f + 1.0f));
	c->vol = vol > 0x7fff ? 0x7fff : vol < 0 ? 0 : vol;
}

static void ensure(void) {
	if (!s_m.init)
		mixmgr_init(MIX_PAUSE);  // LoadAemsFrontEnd 0x80134620: the front end's
}

void mixmgr_init(int type) {
	// UpdateMasterVolume's race test (PORT: from the race type the mix starts with).
	s_noDuck = type == MIX_DRIFT || type == MIX_DRAG;
	memset(&s_m, 0, sizeof s_m);
	s_m.init = true;
	for (int k = 0; k < MIX_CAR_CHANNELS; k++)
		chan_init(&s_m.car[k]);
	for (int k = 0; k < MIX_GLOBAL_CHANNELS; k++)
		chan_init(&s_m.glob[k]);
	mixmgr_set_global(type, -1.0f);
	mixmgr_update(0.0f);
}

void mixmgr_set(int type, float fade, bool force) {
	ensure();
	if (type < 0 || type >= MIX_TYPES || s_m.cur == type)
		return;
	if (!(type == 0 || force || k_types[s_m.cur].prio <= k_types[type].prio))
		return;
	s_m.prev = s_m.cur;
	s_m.cur = type;
	s_m.active[type] = true;
	if (fade < 0.0f)
		fade = k_types[type].in;
	char b[64];
	snprintf(b, sizeof b, "type %d -> %d over %.2f s", s_m.prev, type, (double)fade);
	dbglog_line("Mix: ", b);
	for (int k = 0; k < MIX_CAR_CHANNELS; k++)
		chan_mix(&s_m.car[k], k_types[type].car[k], fade), chan_update(&s_m.car[k], 0.0f);
	for (int k = 0; k < MIX_GLOBAL_CHANNELS; k++)
		chan_mix(&s_m.glob[k], k_types[type].glob[k], fade), chan_update(&s_m.glob[k], 0.0f);
}

void mixmgr_end(int type) {
	ensure();
	if (type < 0 || type >= MIX_TYPES || !s_m.active[type])
		return;
	s_m.active[type] = false;
	if (s_m.cur != type)
		return;
	int best = 0;
	for (int k = 0; k < MIX_TYPES; k++)
		if (s_m.active[k] && k_types[best].prio < k_types[k].prio)
			best = k;
	mixmgr_set(best, k_types[type].out, true);
}

void mixmgr_set_global(int type, float fade) { mixmgr_set(type, fade, true); }
void mixmgr_end_global(int type) { mixmgr_end(type); }

void mixmgr_envelope(int ch, const MixEnvelope* e, float v1, float v2) {
	ensure();
	if (ch <= 0 || ch >= MIX_CAR_CHANNELS)
		return;
	// GenerateEnvelope: the stages start from the envelope's value now.
	Line* l = &s_m.car[ch].env;
	const float start = l->v;
	memset(l, 0, sizeof *l);
	if (e->type == 1 || e->type == 2) {
		line_add(l, start, v1, (float)e->t[0]);
		line_add(l, v1, v1, (float)e->t[1]);
		line_add(l, v1, v2, (float)e->t[2]);
		line_add(l, v2, v2, (float)e->t[3]);
		line_add(l, v2, 0.0f, (float)e->t[4]);
	} else if (e->type == 3 || e->type == 4)
		line_add(l, start, v1, (float)e->t[0]);
	else if (e->type == 5)
		line_add(l, start, 0.0f, (float)e->t[0]);
	else
		line_set(l, 0.0f);
	line_update(l, 0.0f);
}

void mixmgr_update(float dt) {
	ensure();
	for (int k = 0; k < MIX_CAR_CHANNELS; k++)
		chan_update(&s_m.car[k], dt);
	for (int k = 0; k < MIX_GLOBAL_CHANNELS; k++)
		chan_update(&s_m.glob[k], dt);
}

int mixmgr_car(int vol, int ch) {
	ensure();
	if (ch <= 0 || ch >= MIX_CAR_CHANNELS)
		return vol;
	return vol * s_m.car[ch].vol >> 15;
}

int mixmgr_global(int vol, int ch) {
	ensure();
	if (ch <= 0 || ch >= MIX_GLOBAL_CHANNELS)
		return vol;
	return vol * s_m.glob[ch].vol >> 15;
}

int mixmgr_type(void) {
	ensure();
	return s_m.cur;
}

void mixmgr_master_volume(float music) {
	// +0x4530: the Music Volume setting (cAudioSettings +8) x 32767, 0 in a drift or drag race.
	int m = s_noDuck ? 0 : (int)(music * 32767.0f);
	int idx = (int)((float)m * 512.0f / 32767.0f);
	idx = idx < 0 ? 0 : idx > 0x1ff ? 0x1ff : idx;
	const int duck = 0x7fff - k_pow[0x1ff - idx], amp = (m * 0x2a0f >> 15) + 22000;
	if (duck != s_duck || amp != s_amp) {
		char b[64];
		snprintf(b, sizeof b, "music %d: duck %d, amp %d", m, duck, amp);
		dbglog_line("Mix: ", b);
	}
	s_duck = duck;
	s_amp = amp;
}

int mixmgr_duck(int vol) {
	return s_duck * vol >> 15;  // AdjustVolDuckForMusic 0x8014ff5c
}

int mixmgr_amp(int vol) {
	return s_amp * vol >> 15;  // AdjustVolAmpForMusic 0x8014ff74
}

int mixmgr_q15pow(int i) {
	return i < 0 ? 0x7fff : i > 0x1ff ? 0 : k_pow[i];
}
