/* NFSUG-3DS: new for UG1 (2026-11-24, TASKS.md #75). See fespeech.h. */
#include "fespeech.h"

#include <3ds.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"
#include "dbglog.h"
#include "mixmgr.h"

#define STREAMS 320  // room for the bank's streams (277 in the PC's English bank)
#define EV_REMAP 0x59  // the magazine lines, by stream (n800SpeechRemap)

#define CHANNELS 95  // LoadFrontEndSoundBanks 0x801328a4: AddStream(4, 0x5f, ...)

static bool s_ok;
static int s_streams;
static u32* s_offset;
static char s_ast[160];
static int s_playing = -1;

// gnSpeech_CHMap (Speed.elf 0x802c0c0c, pnSpeechChannelMaps[0]): each event's (channel's) stream
// count; channel c's streams follow the channels before it (277 in all, the bank's count).
static const u8 k_chCount[CHANNELS] = {
	1, 7, 5, 1, 8, 2, 1, 5, 4, 5, 2, 6, 3, 2, 1, 6, 6, 5, 5, 7, 1, 1, 6, 3, 2, 3, 4, 4, 2, 4, 2, 3,
	2, 1, 2, 2, 2, 2, 1, 3, 3, 5, 1, 4, 6, 3, 3, 3, 4, 3, 3, 3, 3, 3, 3, 3, 3, 3, 1, 3, 3, 4, 1, 1,
	1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 3, 1, 1, 1, 3, 3, 1, 1, 23, 4, 5, 3, 4, 2,
};
static u16 s_chFirst[CHANNELS];
static u32 s_chPlayed[CHANNELS];  // the channel's play list: the streams played this round

// n800SpeechRemap (Speed.elf 0x802be6f4): event 0x59's stream in its channel by (a - 1) * 2 + b
// (a: GetMagazineSpeechIx / GetCareerMagIndex, b: 0 the map's brief, 1 the magazine screen).
static const s8 k_remap[76] = {
	-1, -1, 0, 1, -1, -1, -1, -1, -1, 2, -1, 3, -1, 4, -1, -1, -1, -1, -1, -1, 5, 6, 7, 8, 9, 10,
	-1, -1, -1, 11, -1, 12, 13, 14, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
	-1, -1, -1, -1, -1, -1, -1, 15, -1, -1, -1, -1, -1, -1, -1, -1, 16, 17, 18, 19, -1, 20, 21, 22,
	-1, -1,
};

static void slog(const char* fmt, ...) {
	char b[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	dbglog_line("fespeech: ", b);
}

static u32 rd32(const u8* p) {
	return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static bool is_schl(FILE* a, u32 off) {
	u8 m[4];
	return fseek(a, (long)off, SEEK_SET) == 0 && fread(m, 1, 4, a) == 4 && memcmp(m, "SCHl", 4) == 0;
}

bool fespeech_init(const char* abkPath, const char* astPath) {
	s_ok = false;
	s_streams = 0;
	if (!audioAvailable()) {
		slog("no DSP, no speech");
		return false;
	}
	FILE* f = fopen(abkPath, "rb");
	static u8 b[0x1400];
	const size_t n = f ? fread(b, 1, sizeof b, f) : 0;
	if (f)
		fclose(f);
	if (n < 0x200 || memcmp(b, "ABKC", 4) != 0) {
		slog("%s: %s, no speech", abkPath, f ? "not an ABKC stream bank" : "not found");
		return false;
	}
	FILE* a = fopen(astPath, "rb");
	if (!a) {
		slog("%s: not found, no speech", astPath);
		return false;
	}
	// The table: a count, then {u32, offset, u32} records, the first at offset 0 and rising.
	int at = -1;
	u32 count = 0;
	for (u32 o = 0x100; o + 4 + 24 <= n && at < 0; o += 4) {
		const u32 c = rd32(b + o);
		if (c < 2 || c > STREAMS || o + 4 + c * 12 > n)
			continue;
		if (rd32(b + o + 4 + 4) != 0 || rd32(b + o + 4 + 12 + 4) == 0)
			continue;
		bool rising = true;
		for (u32 i = 1; i < c && rising; i++)
			rising = rd32(b + o + 4 + i * 12 + 4) > rd32(b + o + 4 + (i - 1) * 12 + 4);
		if (rising && is_schl(a, 0) && is_schl(a, rd32(b + o + 4 + 12 + 4)) &&
		    is_schl(a, rd32(b + o + 4 + (c - 1) * 12 + 4))) {
			at = (int)o;
			count = c;
		}
	}
	fclose(a);
	if (at < 0) {
		slog("%s: no stream table found, no speech", abkPath);
		return false;
	}
	free(s_offset);
	s_offset = malloc(count * sizeof(u32));
	if (!s_offset)
		return false;
	for (u32 i = 0; i < count; i++)
		s_offset[i] = rd32(b + at + 4 + i * 12 + 4);
	s_streams = (int)count;
	int first = 0;
	for (int c = 0; c < CHANNELS; c++) {
		s_chFirst[c] = (u16)first;
		s_chPlayed[c] = 0;
		first += k_chCount[c];
	}
	if (first != s_streams)
		slog("the channels' %d streams are not the bank's %d -- not the layout read here", first, s_streams);
	snprintf(s_ast, sizeof s_ast, "%s", astPath);
	s_ok = true;
	slog("%d streams (table at 0x%x)", s_streams, at);
	return true;
}

void fespeech_play(int event, int a, int b) {
	if (!s_ok)
		return;
	if (event < 0 || event >= CHANNELS || !k_chCount[event]) {
		slog("event %d: no channel", event);
		return;
	}
	const int n = k_chCount[event];
	int idx;
	if (event == EV_REMAP) {
		// PlayByStreamID: the remap's stream of channel 0x59.
		idx = (a > 0 && (unsigned)b < 2 && (a - 1) * 2 + b < 76) ? k_remap[(a - 1) * 2 + b] : -1;
	} else {
		// PlayByChannelID -> InitializeNextStream 0x80153058: a stream of the channel not played
		// this round, at random; the round starts again when all have played
		// (ResetChannelPlayList 0x80153838). PORT: a random pick among the unplayed, where retail
		// scans down then up from a random start.
		if ((s_chPlayed[event] & ((1u << n) - 1)) == ((1u << n) - 1))
			s_chPlayed[event] = 0;
		int left = 0;
		for (int k = 0; k < n; k++)
			left += !(s_chPlayed[event] & (1u << k));
		int r = left > 1 ? rand() % left : 0;
		idx = 0;
		for (int k = 0; k < n; k++)
			if (!(s_chPlayed[event] & (1u << k)) && r-- == 0) {
				idx = k;
				break;
			}
		s_chPlayed[event] |= 1u << idx;
	}
	const int stream = idx >= 0 && idx < n ? s_chFirst[event] + idx : -1;
	if (stream < 0 || stream >= s_streams) {
		slog("event %d (%d, %d): no stream", event, a, b);
		return;
	}
	if (!audioMusicPlayEa(AUDIO_MUSIC_SPEECH, s_ast, s_offset[stream], AUDIO_BUS_SPEECH, false)) {
		slog("event %d: stream %d did not start", event, stream);
		return;
	}
	s_playing = stream;
	slog("event %d: stream %d (variant %d of %d)", event, stream, idx + 1, n);
	// PlaySpeechStream 0x80131168: with the speech setting over 0.2 (DAT_8027ebfc), the speech's mix
	// (type 9, its own 0.75 s fade-in): the music down to 9800, the speech up from the front end's 0.
	// UpdateGlobalMixes ends it once the speech is done (fespeech_mix).
	if (audioGetBusVolume(AUDIO_BUS_SPEECH) > 0.2f)
		mixmgr_set_global(MIX_SPEECH, -1.0f);
}

void fespeech_stop(void) {
	if (s_playing >= 0)
		audioMusicStop(AUDIO_MUSIC_SPEECH);
	s_playing = -1;
}

bool fespeech_playing(void) {
	if (s_playing >= 0 && !audioMusicIsPlaying(AUDIO_MUSIC_SPEECH))
		s_playing = -1;
	return s_playing >= 0;
}

void fespeech_mix(void) {
	// UpdateGlobalMixes 0x80131110 (EAXSound::Update): EndGlobalMixType(9) when the global type is 9
	// and IsSpeechDone.
	if (mixmgr_type() == MIX_SPEECH && !fespeech_playing())
		mixmgr_end_global(MIX_SPEECH);
}

int fespeech_streams(void) {
	return s_streams;
}
