/*
 * nis.h -- the race intro NIS (TASKS.md #104): NisSceneManager (0x80086698..0x80087cc4), the
 * IntroNisCameraCoordinator (0x8008b1a0..0x8008b5f0) and AnimationControllerCameraMover
 * (0x8009cfc4..0x8009d784), from GLOBAL/NIS.BIN (tools/nis_pack.py: the W1..W38 scenes' camera
 * cuts and car moves, sampled per anim frame, and the NisSceneMapper).
 *
 * A scene is laid at the start line (FindNisStartingMatrix 0x80087cc4: the Forward/Backward
 * StartLine marker, its ground elevation, eRotateZ by the marker's angle). Its frames run 30 a
 * second (r13-0x764c): the camera cuts one after another at 1x, the cars at 0.5x (15 frames a
 * second, CarAnimationStates' CAnimCtrl +0x5C); the cars stop at the scene's cars-done frame
 * (+0x6C, FinishCarMovements), the countdown runs to the GO frame (+0x68) and the NIS ends at
 * +0x64.
 * The ending NIS (LoadEndingNis 0x80086cd4, EndingNisCameraCoordinator 0x8008b790..0x8008b9cc)
 * plays behind the post-race screens: its cars by finishing order, its camera replayed from
 * header +0x78 once its cuts end.
 * The scene's people -- its NISCrowd and NISFlagGirl WorldObjects (LaunchCohort(section)) -- are
 * crowd.c's, loaded by nis_begin and freed by nis_end.
 * Not yet: the scene's DJ and props (NISdj / NISProp: TRACKB 1001 places none),
 * the two cars' look-ahead controller (CarAnimationStates[1]: the front wheels' steer, +0x3b2).
 */
#ifndef NFSUG_NIS_H
#define NFSUG_NIS_H

#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

#include "model3d.h"

// GLOBAL/NIS.BIN into memory (once a race; nis_free with the race). False without it.
bool nis_load(const char* gameDir);
void nis_free(void);

// LoadIntroNis 0x80086890 for one player: the NisSceneMapper's list by the race's car count and
// the player's grid position (1..4), a random entry of it. Returns the scene's section (2301..),
// 0 for none. `rnd` is World::Random's draw, any int.
int nis_pick_intro(int numCars, int playerStart, int rnd);

// LoadEndingNis 0x80086cd4 for one player: `racingCars` Race +0x24, `won` the player's RacingCar
// +0xc (finish rank) == 1, `track` TheRaceParameters' track number. The mapper's win (10) / loss
// (11) list, a random entry; the defaults 0x912 / 0x913 / 0x916 otherwise.
int nis_pick_ending(int racingCars, bool won, int track, int rnd);

// SetupNisScene 0x80086e58 for `section` (nis_pick_intro's): the starting matrix from the start
// line marker (reverse: the BackwardStartLine whose param is `markerParam`, as Race's boundaries
// pick it) and the road's elevation at it. False if the scene or its marker is missing; the NIS
// is then off.
bool nis_begin(int section, bool reverse, int markerParam);
void nis_end(void);
bool nis_active(void);
// The scene is an ending one (header +0x60).
bool nis_ending(void);

// The scene's frames (30 a second): the cars' done frame (+0x6C), GO (+0x68), the end (+0x64).
int nis_cars_done_frame(void);
int nis_go_frame(void);
int nis_end_frame(void);

// IntroNisCameraCoordinator::Update / AnimationControllerCameraMover::Update: advances the scene
// by `dt` seconds. nis_time is the coordinator's +0x2c (seconds).
void nis_update(float dt);
float nis_time(void);
// JumpToCountDown 0x8008b480: the scene's clock to the cars-done frame, if before it.
void nis_jump_to_countdown(void);

// The camera mover's view, while a cut plays: eye (z: the smoothed road under it + the anim's
// height), look-at point and up, and the FOV as a bAngle (Camera +0xc4: 2 atan(36.01 / 2 s) of
// the cut's focal length s; 0 leaves the FOV alone). False once the cuts are done.
bool nis_camera(float eye[3], float look[3], float up[3], u16* fov);

// UpdateAnimatedCars 0x800874e8: grid position `start` (1..4, ZPM_Car<start>)'s pose: x, y and
// the heading (bAngle, bATan of the matrix's x axis). False if the scene moves no such car or the
// cars are done.
bool nis_car(int start, float pos[2], u16* heading);
// The heading `ahead` seconds on in the same anim (UpdateAnimatedCars' second CAnimCtrl, made
// AdvanceAnimTime'd 1 s ahead by CreateCarAnimationControllers 0x80087260; held at the end).
bool nis_car_heading_ahead(int start, float ahead, u16* heading);

// #104: the scene's people (crowd.c) at their clock, laid on the starting matrix, in view of `vp`
// and `light` from `eye`. Between model3d_begin / _end, after C3D_FrameBegin.
void nis_draw_crowd(const C3D_Mtx* vp, const float eye[3], const Model3DLight* light);
// How many people the scene has; how many the last draw drew and its skinning's milliseconds.
int nis_crowd_stats(int* inView, float* skinMs);

#endif
