/* NFSUG-3DS: new for UG1 (2026-11-12, TASKS.md #31; the jukebox's half 2026-11-15, #52). See
 * femusic.h. */
#include "femusic.h"

#include <3ds.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "audio.h"
#include "brandom.h"
#include "dbglog.h"

#define SONGS FEMUSIC_SONGS
#define STREAMS 32 // room for the bank's streams (27 in the PC's)
#define MODE_SONG 99 // the stream manager's +0x114 for a song asked by id (PlayByStreamID)

// Songs (Speed.elf 0x802c1efc; Speed.exe 0x6f4d08 has the same): title, artist, album, genre
// ("FE", else "IG": UserProfile::Default's playability).
static const struct {
	const char* title;
	const char* artist;
	const char* album;
	bool fe;
} k_songs[SONGS] = {
	{ "\"Doomsday\"", "Overseer", "Wreckage", false },
	{ "\"Born Too Slow\"", "The Crystal Method", "Legion of Boom", false },
	{ "\"Out of Control\"", "Rancid", "Indestructible", false },
	{ "\"Two-Lane Blacktop\"", "Rob Zombie", "Past, Present & Future", false },
	{ "\"Kimosabe\"", "BT", "", false },
	{ "\"The Only\"", "Static-X", "Shadow Zone", false },
	{ "\"Broken Promises\"", "Element Eighty", "Element Eighty", false },
	{ "\"Fortress Europe\"", "Asian Dub Foundation", "Enemy of the Enemy", false },
	{ "\"Invisible\"", "Hotwire", "The Routine", false },
	{ "\"And the Hero Will Drown\"", "Story of the Year", "Page Avenue", false },
	{ "\"The Wonders of You\"", "Andy Hunter", "Exodus", false },
	{ "\"Action Radius\"", "Junkie XL", "Big Sounds of the Drags", false },
	{ "\"Quarter\"", "Fuel", "Natural Selection", false },
	{ "\"Sucked In\"", "Jerk", "When Pure is Defiled", false },
	{ "\"Snapshot\"", "Fluke", "Puppy", false },
	{ "\"Ride\"", "lostprophets", "Start Something", false },
	{ "\"Supermoves\"", "Overseer", "Wreckage", false },
	{ "\"Glitterball\"", "FC Kahuna", "Machine Says Yes", false },
	{ "\"Swallow\"", "Blindside", "About a Burning Fire", false },
	{ "\"Get Low\"", "Lil Jon & the Eastside Boyz", "Kings of Crunk", true },
	{ "\"Smashing the Gas (Get Faster)\"", "Mystikal", "Need for Speed Exclusive", true },
	{ "\"Who's Who\"", "Dilated Peoples", "Neighborhood Watch", true },
	{ "\"Keep It Coming\"", "Nate Dogg", "Need for Speed Exclusive", true },
	{ "\"Body Rock\"", "X-ecutioners", "", true },
	{ "\"Need For Speed\"", "Petey Pablo", "Need for Speed Exclusive", true },
	{ "\"24's\"", "T.I.", "Trap Muzik", true },
};

static struct {
	int song;        // into k_songs
	u8 playability;  // 1 front end, 2 in race, 3 both, 0 off
} s_trax[SONGS];

static char s_ast[300];
static u32 s_offset[STREAMS];
static int s_streams;
static bool s_ok;
static u32 s_feMask;   // DAT_8031d09c: the front-end songs not yet played this round (bit song + 1)
static u32 s_igMask;   // DAT_8031d0a0: the race's
static u32 s_feLast, s_igLast; // r13 -0x7104 / -0x7100: the masks InitEATraxMasks made last
static int s_mode;     // UserProfile +0x68 (DAT_8031d098): 0 SEQUENTIAL, 1 RANDOM
static int s_track;    // the stream manager's +0x11c, into s_trax
static int s_songAsked = -1; // +0x114 == 99: the song PlayByStreamID asked for, -1: the playlist
static int s_playing = -1;   // the song streaming, -1: none
static int s_playingEntry;   // its s_trax entry, -1 for the jukebox's song
static bool s_confirmed;     // it has started playing (the playlist moved on for it)
static bool s_noRaceMusic;   // a drift or drag race is on: no EA Trax (femusic_set_no_race_music)
static bool s_inGame;        // DAT_803067ec != 3: the race's mask (s_igMask) is the playlist
static int s_newSong = -1;   // EAXSound +0xc4: UpdateSongInfo's song for GetNewSongInfo
// PORT (the user's request): back in the front end after a race, the first song is a random one
// of those still to play (retail goes on SEQUENTIAL from the stream manager's index). Boot keeps
// retail's order, so the title screen always starts with the first entry ("Get Low"). Set on the
// switch back from the race's playlist; cleared once a front-end playlist song is playing.
static bool s_feShuffle = false;

static void mlog(const char* fmt, ...) {
	char b[220];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	dbglog_line("femusic: ", b);
}

static u32 rd32(const u8* p) {
	return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

void femusic_init_masks(bool force) {
	u32 fe = 0, ig = 0;
	for (int i = 0; i < SONGS; i++) {
		const u32 bit = 1u << (s_trax[i].song + 1);
		if (s_trax[i].playability == 1 || s_trax[i].playability == 3)
			fe |= bit;
		if (s_trax[i].playability == 2 || s_trax[i].playability == 3)
			ig |= bit;
	}
	if (force || s_feMask == 0 || s_feLast != fe) {
		s_feMask = fe;
		s_feLast = fe;
	}
	if (force || s_igMask == 0 || s_igLast != ig) {
		s_igMask = ig;
		s_igLast = ig;
	}
}

bool femusic_init(const char* abkPath, const char* astPath) {
	s_ok = false;
	// UserProfile::Default (0x800b756c): entry i is song i, playability from its genre.
	for (int i = 0; i < SONGS; i++) {
		s_trax[i].song = i;
		s_trax[i].playability = k_songs[i].fe ? 1 : 2;
	}
	femusic_init_masks(false);
	s_track = 0;
	if (!audioAvailable()) {
		mlog("no DSP, no music");
		return false;
	}
	FILE* f = fopen(abkPath, "rb");
	u8 b[0x400];
	const size_t n = f ? fread(b, 1, sizeof(b), f) : 0;
	if (f)
		fclose(f);
	if (n < 0x1E4 || memcmp(b, "ABKC", 4) != 0) {
		mlog("%s: %s, no music", abkPath, f ? "not an ABKC stream bank" : "not found");
		return false;
	}
	const u32 count = rd32(b + 0x1E0);
	if (count == 0 || count > STREAMS || 0x1E4 + count * 12 > n) {
		mlog("%s: %lu streams at 0x1E0 -- not the layout read here, no music", abkPath, (unsigned long)count);
		return false;
	}
	for (u32 i = 0; i < count; i++)
		s_offset[i] = rd32(b + 0x1E4 + i * 12 + 4);
	s_streams = (int)count;
	FILE* a = fopen(astPath, "rb");
	if (!a) {
		mlog("%s: not found, no music", astPath);
		return false;
	}
	fclose(a);
	snprintf(s_ast, sizeof(s_ast), "%s", astPath);
	s_ok = true;
	int fe = 0;
	for (int i = 0; i < SONGS; i++)
		fe += s_trax[i].playability & 1;
	mlog("%d streams; EA Trax defaults: %d front-end songs", s_streams, fe);
	return true;
}

// EAXS_MusicStream::StartStream (0x8015671c): from the track index on, the first song still in
// the mask -- the front end's, or the race's when the game flow is not in the front end; the
// mask refills when it is empty (TestPlayMask). PORT: RANDOM starts at a random entry.
static int pick(void) {
	if (!s_feMask || !s_igMask)
		femusic_init_masks(false);
	const u32 mask = s_inGame ? s_igMask : s_feMask;
	int from = s_mode == 1 ? b_random(SONGS) : s_track;
	if (!s_inGame && s_feShuffle) {
		// Each song still in the mask equally likely (a random start entry would favour the song
		// after the longest run of race-only entries). The clock, not b_random: same at every boot.
		int n = 0;
		for (int t = 0; t < SONGS; t++)
			if (mask & (1u << (s_trax[t].song + 1)))
				n++;
		if (n > 0) {
			int k = (int)(((u64)osGetTime() ^ (svcGetSystemTick() >> 8)) % (u64)n);  // RTC ms: the tick alone repeats in Azahar
			for (int t = 0; t < SONGS; t++)
				if ((mask & (1u << (s_trax[t].song + 1))) && k-- == 0) {
					from = t;
					break;
				}
		}
	}
	for (int k = 0; k < SONGS; k++) {
		const int t = (from + k) % SONGS;
		if (mask & (1u << (s_trax[t].song + 1))) {
			s_track = t;
			return t;
		}
	}
	return -1;
}

static bool stream_song(int song, int entry) {
	const int stream = song + 1;
	if (stream < 1 || stream >= s_streams) {
		mlog("song %d: no stream %d in the bank", song, stream);
		return false;
	}
	if (!audioMusicPlayEa(AUDIO_MUSIC_A, s_ast, s_offset[stream], AUDIO_BUS_FE_MUSIC, false))
		return false;
	s_playing = song;
	s_playingEntry = entry;
	s_confirmed = false;
	return true;
}

void femusic_start(void) {
	if (!s_ok || s_playing >= 0)
		return;
	if (s_inGame && s_noRaceMusic) {
		mlog("a drift or drag race: no EA Trax (EAXS_MusicStream::EnterPreRace 0x801564d0, game modes 0x13..0x1a)");
		return;
	}
	if (s_songAsked >= 0) {
		// Mode 99: the asked song if either mask still has it, else nothing (the mode stays).
		const int song = s_songAsked;
		if (!((s_feMask | s_igMask) & (1u << (song + 1)))) {
			mlog("%s - %s: not in the songs still to play this round -- nothing plays (StartStream "
				"0x8015671c, mode 99)", k_songs[song].artist, k_songs[song].title);
			return;
		}
		if (stream_song(song, -1))
			s_songAsked = -1; // +0x114 back from +0x118
		return;
	}
	const int t = pick();
	if (t < 0) {
		mlog("no %s song to play (EA Trax: none set to %s)", s_inGame ? "in-race" : "front-end",
		     s_inGame ? "In Race or All" : "Front End or All");
		return;
	}
	stream_song(s_trax[t].song, t);
}

void femusic_stop(void) {
	if (s_playing < 0)
		return;
	audioMusicStop(AUDIO_MUSIC_A);
	s_playing = -1;
}

static bool s_paused;  // the pause menu's hold

void femusic_pause(bool paused) {
	if (s_paused == paused)
		return;
	s_paused = paused;
	audioMusicPause(AUDIO_MUSIC_A, paused);
	mlog("music %s (the pause menu)", paused ? "held" : "resumed");
}

void femusic_restart(void) {
	femusic_stop();
	femusic_start();
}

void femusic_play_song(int song) {
	if (song < 0 || song >= SONGS)
		return;
	femusic_stop(); // PauseFEMusic("EATRAX_SCREEN"): StopMusicStream
	s_songAsked = song;
	femusic_start();
}

void femusic_update(void) {
	if (s_playing < 0 || audioMusicStarting(AUDIO_MUSIC_A))
		return;
	const int song = s_playing;
	if (audioMusicFailed(AUDIO_MUSIC_A)) {
		mlog("%s (stream %d): %s -- no music", k_songs[song].title, song + 1,
			audioMusicStartBreakdown(AUDIO_MUSIC_A));
		s_playing = -1;
		s_ok = false;
		return;
	}
	if (!s_confirmed) {
		// Playing: for a playlist song TestPlayMask takes its bit and StartStream moves the index
		// on; for the jukebox's song (mode 99) no bit is taken and the index becomes song + 1.
		// Done here and not at the ask, so a start a movie calls off at once (StartFEMusic after
		// each boot movie, StopFEMusic as the next opens) leaves the playlist where it was.
		s_confirmed = true;
		s_newSong = song;  // UpdateSongInfo
		if (s_playingEntry >= 0) {
			if (s_inGame) {
				s_igMask &= ~(1u << (song + 1));
			} else {
				s_feMask &= ~(1u << (song + 1));
				s_feShuffle = false;
			}
			s_track = (s_playingEntry + 1) % SONGS;
		} else {
			s_track = (song + 1) % SONGS;
		}
		mlog("now playing %s - %s (stream %d%s, %s playlist; %s)", k_songs[song].artist,
			k_songs[song].title, song + 1, s_playingEntry < 0 ? ", the jukebox's" : "",
			s_inGame ? "in-race" : "front-end", audioMusicStartBreakdown(AUDIO_MUSIC_A));
		return;
	}
	if (!s_paused && audioMusicFinished(AUDIO_MUSIC_A)) {
		s_playing = -1;
		femusic_start(); // the next song
	}
}

void femusic_set_in_game(bool inGame) {
	if (s_inGame != inGame)
		mlog("the %s playlist from the next song", inGame ? "in-race" : "front-end");
	if (s_inGame && !inGame)
		s_feShuffle = true;
	s_inGame = inGame;
}

void femusic_set_no_race_music(bool on) {
	s_noRaceMusic = on;
}

bool femusic_in_game(void) {
	return s_inGame;
}

int femusic_take_new_song(void) {
	const int s = s_newSong;
	s_newSong = -1;
	return s;
}

int femusic_entry_song(int i) {
	return i >= 0 && i < SONGS ? s_trax[i].song : 0;
}

int femusic_entry_playability(int i) {
	return i >= 0 && i < SONGS ? s_trax[i].playability : 0;
}

void femusic_set_entry(int i, int song, int playability) {
	if (i < 0 || i >= SONGS || song < 0 || song >= SONGS)
		return;
	s_trax[i].song = song;
	s_trax[i].playability = (u8)playability;
}

int femusic_track_mode(void) {
	return s_mode;
}

void femusic_set_track_mode(int mode) {
	s_mode = mode;
}

uint32_t femusic_fe_remaining(void) {
	return s_feMask;
}

uint32_t femusic_ig_remaining(void) {
	return s_igMask;
}

void femusic_set_remaining(uint32_t fe, uint32_t ig) {
	s_feMask = fe;
	s_igMask = ig;
}

const char* femusic_title(int song) {
	return song >= 0 && song < SONGS ? k_songs[song].title : "";
}

const char* femusic_artist(int song) {
	return song >= 0 && song < SONGS ? k_songs[song].artist : "";
}

const char* femusic_album(int song) {
	return song >= 0 && song < SONGS ? k_songs[song].album : "";
}
