/* NFSUG-3DS: new for UG1 (2026-11-12, TASKS.md #31). See fesound.h. */
#include "fesound.h"

#include <3ds.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"
#include "dbglog.h"
#include "eaxa.h"
#include "mixmgr.h"

#define TRIGGERS 18 // EAXCommon's triggers, 0..0x11

static int s_clipOf[TRIGGERS]; // trigger -> bank clip (BNKl entry), -1: none
static bool s_ok;
static void (*s_frontend)(int trigger);

// EAXCommon::Play's AdjustVolume: the mix's global channel 5 (the front end's and the pause
// menu's 12500). PORT: the race types leave channel 5 at 0, which would silence the post-race
// screens' sounds; those (a level of 0) play at the front end's 12500.
static float fe_gain(void) {
	int v = mixmgr_global(0x7fff, MIX_G_FE);
	if (v <= 0)
		v = 12500;
	return v / 32767.0f;
}

static void slog(const char* fmt, ...) {
	char b[200];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	dbglog_line("fesound: ", b);
}

static uint32_t rd32(const u8* p) {
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

// GetCommonSound (Speed.elf 0x800db404): FrontendSoundEvent -> eMenuSoundTriggers, -1 for none.
static int get_common_sound(int event) {
	switch (event) {
	case FE_SOUND_MENU_LEFT: return 2;
	case FE_SOUND_MENU_RIGHT: return 3;
	case FE_SOUND_MENU_UP: return 0;
	case FE_SOUND_MENU_DOWN: return 1;
	case FE_SOUND_MENU_SELECT: return 4;
	case FE_SOUND_MENU_BACK: return 5;
	case FE_SOUND_MENU_START: return 4;
	case FE_SOUND_BROWSER_LEFT: return 2;
	case FE_SOUND_BROWSER_RIGHT: return 3;
	case FE_SOUND_SLIDER_LEFT: return 9;
	case FE_SOUND_SLIDER_RIGHT: return 8;
	case FE_SOUND_SUMMON_DIALOG:
	case FE_SOUND_SUMMON_HELP: return 10;
	default: return -1;
	}
}

bool fesound_load(const char* path) {
	s_ok = false;
	for (int i = 0; i < TRIGGERS; i++)
		s_clipOf[i] = -1;
	if (!audioAvailable()) {
		slog("%s: no DSP, the menus are silent", path);
		return false;
	}
	const u64 t0 = osGetTime();
	FILE* f = fopen(path, "rb");
	if (!f) {
		slog("%s: not found, the menus are silent", path);
		return false;
	}
	fseek(f, 0, SEEK_END);
	const long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	u8* d = size > 0 ? malloc((size_t)size) : NULL;
	const bool rd = d && fread(d, 1, (size_t)size, f) == (size_t)size;
	fclose(f);
	if (!rd) {
		slog("%s: unreadable", path);
		free(d);
		return false;
	}
	// The ABKC container's own header is not decoded; its one BNKl is found by its tag (0x480 in
	// FE_COMMON_MB.abk).
	size_t bnk = 0;
	while (bnk + 4 <= (size_t)size && memcmp(d + bnk, "BNKl", 4))
		bnk += 4;
	const size_t blen = (size_t)size - bnk;
	const int n = bnk + 4 <= (size_t)size ? ea_bnk_count(d + bnk, blen) : -1;
	if (n <= 0) {
		slog("%s: no BNKl sound bank", path);
		free(d);
		return false;
	}
	audioSfxBankFree(AUDIO_FEBANK_COMMON);
	int sounds = 0;
	u32 bytes = 0;
	for (int i = 0; i < n; i++) {
		EaStreamHeader h;
		s16* pcm = NULL;
		if (ea_bnk_entry(d + bnk, blen, i, &h) && h.channels == 1 && h.version == 2 && h.samples &&
				h.samples < 1000000) {
			pcm = linearAlloc(h.samples * sizeof(s16));
			EaxaChannel ch = { 0, 0 };
			if (pcm && eaxa_decode(&ch, d + bnk + h.dataOffset, blen - h.dataOffset, pcm, 1, (int)h.samples) < 0) {
				slog("entry %d: data runs past the file", i);
				linearFree(pcm);
				pcm = NULL;
			}
		}
		if (audioSfxBankAddPcm(AUDIO_FEBANK_COMMON, pcm, pcm ? h.samples : 0, pcm ? h.rate : 0) != i) {
			slog("entry %d: no bank slot", i);
			break;
		}
		if (pcm) {
			sounds++;
			bytes += h.samples * sizeof(s16);
		}
	}
	// The bank's PlayCommonSample table (EAXCommon::Play hands it the trigger): at 0x360 in
	// FE_COMMON_MB.abk, a u32 count then 12-byte records whose +4 is the 1-based sound (the BNKl
	// entry) -- triggers 0..11 play entries 1..12. Read where it was found; when it does not read
	// as that table, trigger t plays entry t + 1, what it holds.
	int fromTable = 0;
	const u32 cnt = size >= 0x364 ? rd32(d + 0x360) : 0;
	if (cnt > 0 && cnt <= TRIGGERS && 0x364 + cnt * 12 <= (u32)size) {
		for (u32 t = 0; t < cnt; t++) {
			const u32 e = rd32(d + 0x364 + t * 12 + 4);
			if (e > 0 && (int)e < n) {
				s_clipOf[t] = (int)e;
				fromTable++;
			}
		}
	}
	if (!fromTable)
		for (int t = 0; t < TRIGGERS && t + 1 < n; t++)
			s_clipOf[t] = t + 1;
	free(d);
	s_ok = sounds > 0;
	slog("%s: %d of %d entries decoded, %lu KB PCM16, triggers from %s, %llu ms", path, sounds, n,
		(unsigned long)(bytes / 1024), fromTable ? "the bank's table" : "entry order",
		(unsigned long long)(osGetTime() - t0));
	return s_ok;
}

static bool s_navMute;
void fesound_mute_nav(bool on) {
	s_navMute = on;
}

void fesound_event(int event) {
	if (s_navMute && event >= FE_SOUND_MENU_LEFT && event <= FE_SOUND_MENU_DOWN)
		return;  // PORT: the touch screen's walk to a tapped item (main.c touch_keys)
	const int t = get_common_sound(event);
	if (!s_ok || t < 0 || t >= TRIGGERS || s_clipOf[t] < 0)
		return;
	// PORT: the bank entries' own tags 0x06 (90) and 0x13 (127) are not read; every sound plays at
	// the mix's level on the SFX bus, centred.
	audioSfxBankPlay(AUDIO_FEBANK_COMMON, s_clipOf[t], AUDIO_BUS_SFX, fe_gain(), 0.0f);
}

void fesound_trigger(int trigger) {
	if (trigger >= 0 && trigger < TRIGGERS) {
		if (s_ok && s_clipOf[trigger] >= 0)
			audioSfxBankPlay(AUDIO_FEBANK_COMMON, s_clipOf[trigger], AUDIO_BUS_SFX, fe_gain(), 0.0f);
		return;
	}
	// EAXSound::PlayUISoundFX 0x80130fb0: 0x12..0x52 go to EAXFrontEnd (FE_MB).
	if (trigger <= 0x52 && s_frontend)
		s_frontend(trigger);
}

void fesound_set_frontend(void (*play)(int trigger)) {
	s_frontend = play;
}
