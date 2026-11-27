/* NFSUG-3DS: new for UG1 (2026-11-25, TASKS.md #97). The race ambience: retail's
 * EAXS_AmbStereoStream (a stereo bed per zone of the city, two channels that crossfade) and
 * EAXS_AmbMonoStream (a point source placed in some zones), from STRM_AMB_Stereo_MB and
 * STRM_AMB_MonoPoint_MB. ambstream.c has the retail notes. */
#pragma once

#include <stdbool.h>

// Reads the two stream banks' offset tables (the .abk / .ast pairs). At boot; false (and the
// races stay without ambience) when a bank is missing.
bool ambstream_init(const char* stereoAbk, const char* stereoAst, const char* monoAbk, const char* monoAst);

// The special streams' bank (STRM_SpecialStream_MB, #98). At boot; false when it is missing.
bool ambstream_special_init(const char* abk, const char* ast);

// A drag race's special stream (ProcessSpecialStreams): 0 the player's engine blew, 1 the player's
// car is totalled, 3 the train (track 1201) at the GO. Each plays once a race; others are ignored.
void ambstream_special(int id);
// Each frame before ambstream_update: track 1004's plane where it is now (worldobj_plane_pos), NULL
// none. Within 150 m of the listener it plays its flyover (special stream ID 4, #106).
void ambstream_set_plane(const float pos[3]);
// Each frame: the drag train's TrainSoundObject where it is (worldobj_sounding), NULL none. In a
// drag race on track 1201 it plays special stream ID 3 once it is within 350 m (TrainSoundObject).
void ambstream_set_train(const float pos[3]);

// A race starts (EAXSound::StartingRace 0x80133fac: the track picks the game mode, which picks the
// zone tables). raceType is the quick race's QR_* (trackinfo.h).
void ambstream_race_start(int track, int raceType);

// Each frame of the race: the drivable section the view is in (trackworld_drivable_section, -1
// none), the listener (the camera's eye), the player's car and its speed (m/s, Car +0x3d0).
void ambstream_update(float dt, int section, const float eye[3], const float car[3], float speed);

// The pause menu holds the ambience where it is (EAXSound::EnterPauseMenu).
void ambstream_pause(bool paused);

// The race is over and its world goes: the ambience stops.
void ambstream_stop(void);

// The intro NIS's beds (#104, ProcessRace's states 2..4): the race's NIS scene (its section,
// 2301..) and opponent count, after ambstream_race_start; then the pre-race's start (stream ID 0),
// the countdown's (ID 4) and the GO (the zone's beds again). Without a scene the race starts on
// its zone's bed.
void ambstream_set_intro(int nisSection, int opponents);
void ambstream_pre_race(void);
void ambstream_countdown(void);
void ambstream_go(void);
// RaceCoordinator state 8 (ProcessRaceStage 0x80150d60, EnterPostRace): the ending NIS's section (0
// none) and the player's finish rank; the win (ID 1) or loss (ID 2) bed until ambstream_stop.
void ambstream_post_race(int nisSection, int rank);
