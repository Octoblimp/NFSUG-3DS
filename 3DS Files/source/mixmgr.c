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
