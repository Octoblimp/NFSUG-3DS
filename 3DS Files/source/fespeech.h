/* NFSUG-3DS: new for UG1 (2026-11-24, TASKS.md #75). The front end's speech: the career's
 * spoken lines, streamed from the PC's SpeechStreams/STRM_English_Speech_MB.ast as it ships (the
 * PC has only the English .ast; the other languages' banks have no streams beside them).
 *
 * Retail (Speed.elf):
 *   - EAXSound::PlaySpeechStream 0x80131168 (event, a, b): event 0x59 takes its stream from
 *     n800SpeechRemap[(a - 1) * 2 + b] (a > 0, b < 2), else 0; every other event is played as it
 *     is (EAXS_StreamManager::PlaySpeechStream 0x80152494, -1: PlayByChannelID). With the music
 *     playing it also sets the global mix to 9 (the music under the voice; audio.c's duck).
 *   - EAXSound::StopSpeechStream 0x801310b0.
 *   - Every caller is a front-end screen (no speech in races): ChooseCareerCarScreen,
 *     UndergroundBriefScreen, UndergroundJunkmanGiveth / SamanthaGiveth, PlayPreRaceSpeech /
 *     PlayPostRaceSpeech_Results, SoundImplementer::PlaySpecialSound (the history speech),
 *     GaragePerfTuner, MagazineScreen.
 *   - The bank: Sound/STRMBANK/STRM_English_Speech_MB.abk, a u32 count then 12-byte records whose
 *     +4 is the stream's byte offset in the .ast (the count at 0x1D0 here, 0x1E0 in the music's
 *     bank: fespeech_init finds the table and checks each offset is an SCHl).
 *   - The streams: 95 channels (gnSpeech_CHMap 0x802c0c0c gives each one's stream count, 277 in
 *     all), each channel's streams after the ones before it. PlayByChannelID picks one not played
 *     this round, at random (InitializeNextStream 0x80153058); event 0x59 plays the remap's. */
#pragma once

#include <stdbool.h>

// Reads the bank; false (and no speech) when it or the stream file is missing.
bool fespeech_init(const char* abkPath, const char* astPath);
// PlaySpeechStream(event, a, b): a new line stops the one playing.
void fespeech_play(int event, int a, int b);
// StopSpeechStream.
void fespeech_stop(void);
bool fespeech_playing(void);
// UpdateGlobalMixes 0x80131110: ends the speech's mix (type 9) once the line is done. Each frame.
void fespeech_mix(void);
int fespeech_streams(void);
