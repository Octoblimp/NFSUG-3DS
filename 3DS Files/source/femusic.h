/* NFSUG-3DS: new for UG1 (2026-11-12, TASKS.md #31). The front-end music: EA Trax's front-end
 * playlist, streamed from the PC's SNDSTREAMS/STRM_Music_UG0_MB.ast as it ships.
 *
 * Retail (Speed.elf):
 *   - When it plays: StartFEMusic 0x800dc0c4 (PlayFEMusic(-1) 0x80130ee0) is called by the movie
 *     player's teardown (RCMP_Manager::~RCMP_Manager 0x801bb48c) and StopFEMusic 0x800dc0ec by
 *     MovieStart 0x801bba38: the music plays whenever no movie does, from the title screen on
 *     (the user: "Get Low is always the starting music whenever you first get to the title
 *     screen (even before press enter shows up, which is a difference from UG2)").
 *   - What plays: the profile's EA Trax table (26 {song, playability} at UserProfile +0x310; the
 *     PC's +0x294), defaulted by UserProfile::Default 0x800b756c from the Songs table 0x802c1efc:
 *     a song whose genre is "FE" gets playability 1 (front end), "IG" 2 (in race); 3 is both, 0
 *     off. InitEATraxMasks 0x801354ac makes the masks of the songs still to play this round (bit
 *     song + 1): the front end's from playabilities 1 and 3 (DAT_8031d09c, UserProfile +0x6c on
 *     the PC), the race's from 2 and 3 (DAT_8031d0a0, +0x70). The front end plays the table in
 *     order from the stream manager's track index (+0x11c, starts at 0), each song in its mask
 *     once until all have played (TestPlayMask 0x801571d4 takes its bit; an empty mask refills),
 *     the index moving on after each (EAXS_MusicStream::StartStream 0x8015671c). Song s is
 *     stream s + 1.
 *   - The jukebox (EATraxScreen, main.c): PlayFEMusic(song) (PlayByStreamID 0x80156190) puts the
 *     stream manager in mode 99 with +0x11c = song; StartStream then plays stream song + 1 if
 *     its bit is in either mask, takes no bit, restores the mode and leaves the index at
 *     song + 1. Without the bit nothing plays and the mode stays 99.
 *   - Where a stream is: Sound/STRMBANK/STRM_Music_UG0_MB.abk, a u32 count at 0x1E0 (27) then
 *     12-byte records whose +4 is the stream's byte offset in the .ast.
 *   - The race's playlist: StartStream and TestPlayMask search and take bits from the race's mask
 *     (DAT_8031d0a0) instead whenever the game flow is not in the front end (DAT_803067ec != 3);
 *     the same track index serves both. The post-race screens are still the race's
 *     (EnterPostRace 0x8015646c: PlayFEMusic(-2) with the flow racing).
 *   - The chyron (Chyron.fng, main.c): when a song starts, StartStream calls UpdateSongInfo
 *     0x80131074, which hands the song's Songs record to GetNewSongInfo 0x80131050 once;
 *     MonitorChyron 0x800e7340 (cFEng::Service, every frame) summons the chyron with it.
 * PORT: the RANDOM track mode starts each search at a random entry (b_random) -- retail's RANDOM
 * is the stream's playback mode 1 (InitializeEATRAX 0x801562b0 copies +0x68 to +0x114; the
 * channel pick InitializeNextStream 0x80153058 draws Random), not traced to the song order. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define FEMUSIC_SONGS 26 // the Songs table and the EA Trax table (0x1a in retail's loops)

// Reads the stream bank; false (and no music) when it or the stream file is missing.
bool femusic_init(const char* abkPath, const char* astPath);
// StartFEMusic / PlayFEMusic(-1): starts the music if nothing is playing.
void femusic_start(void);
// StopFEMusic (and PauseFEMusic("EATRAX_SCREEN"), StopMusicStream).
void femusic_stop(void);
// EAXSound::EnterPauseMenu 0x80133c00 / ExitPauseMenu 0x80133c70: the stream manager's game
// state 4 holds the song where it is (and the next one does not start) until the menu closes.
void femusic_pause(bool paused);
// PlayFEMusic(-2): the music starts again (after a stop).
void femusic_restart(void);
// PlayFEMusic(song): the jukebox's song (mode 99), after a stop.
void femusic_play_song(int song);
// Every frame: moves the playlist on when a song ends.
void femusic_update(void);
// The game flow's side (DAT_803067ec == 3 or not): true plays the race's playlist (playability 2
// and 3), false the front end's (1 and 3). Takes effect at the next song.
void femusic_set_in_game(bool inGame);
bool femusic_in_game(void);
// EAXSound::StartingRace 0x80133fac gives a drift race (EAXSound +0x114 3) the stream manager's game
// mode 0x1a, and EAXS_MusicStream::EnterPreRace 0x801564d0 readies the race's song only for modes
// 1..0x12 (circuits and sprints): drift and drag races (modes 0x13..0x19) have no EA Trax. True while
// such a race runs: femusic_start plays nothing in game.
void femusic_set_no_race_music(bool on);
// GetNewSongInfo (0x80131050): the song that started playing since the last call, once; -1 none.
int femusic_take_new_song(void);

// InitEATraxMasks (0x801354ac); force: both masks refill whatever they hold.
void femusic_init_masks(bool force);

// The EA Trax table (UserProfile +0x294 on the PC): entry i's song and playability.
int femusic_entry_song(int i);
int femusic_entry_playability(int i);
void femusic_set_entry(int i, int song, int playability);
// The track mode (UserProfile +0x68; 0 SEQUENTIAL, 1 RANDOM) and the masks (+0x6c, +0x70).
int femusic_track_mode(void);
void femusic_set_track_mode(int mode);
uint32_t femusic_fe_remaining(void);
uint32_t femusic_ig_remaining(void);
void femusic_set_remaining(uint32_t fe, uint32_t ig);
// Songs (0x802c1efc): a song's title (in quotes, as the table has it), artist and album.
const char* femusic_title(int song);
const char* femusic_artist(int song);
const char* femusic_album(int song);
