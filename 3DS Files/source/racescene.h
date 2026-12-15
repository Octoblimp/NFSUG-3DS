// racescene -- what a race shows on the top screen: the track's streamed world (trackworld.c),
// the drivers' cars on the starting grid (carrender.c) and the camera (TASKS.md #67). New for
// NFSUG-3DS; see racescene.c.
#pragma once
#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

#include "carbuild.h"
#include "carsim.h"
#include "quickrace.h"
#include "race.h"
#include "racestats.h"

// GameFlowLoadingTrackSpecificPart1 (Speed.elf 0x80049bb0) for the event's track: its TRACKB and
// region stream (TrackInfo +0x40, "L1RA"), then each driver's car from `cars[k]` (driver k: [0]
// the player, [1..] ev's opponents; carbuild.c's outputs, the caller may free them after; NULL
// entries get no car) on its start position's grid slot. False when the world cannot load.
// TheDifficultyInfo for the AI racers (qr_difficulty_info); set before racescene_load.
void racescene_set_difficulty(const u8* info);
// RaceStarter::Setup*'s DriverInfo +0x730 for the player: CalculateRideReputationPoints of its ride
// (ri_reputation), the stats' style multiplier (FinishedRaceStatsEntry +0xc0 = max(it, 1)).
void racescene_set_player_reputation(float stars);
// The traffic cars' models (ev->trafficCars[i], built like the opponents'), set before
// racescene_load; the array is read during the load only (NULL entries get no car).
void racescene_set_traffic_cars(const CarBuild* const traffic[], int n);
// The damaged windows' textures (carbuild_window_textures) for the next racescene_load, which
// takes `b` over; racescene_free frees it.
void racescene_set_window_textures(CarBlob b);
// PORT test hook (DebugDamage=2): every racer starts fully damaged and shown.
void racescene_debug_damage_full(bool on);
// PORT test hook (DebugDamage=3): CheckForWildCollision's crash camera asked for 5 s into a race
// that is not a drag, as a hard two-car hit would.
void racescene_debug_crash_cam(bool on);
bool racescene_load(const char* gameDir, const QrRaceEvent* ev, const CarBuild* const cars[]);
void racescene_free(void);
bool racescene_ready(void);

// One frame: `dt` seconds, the pad after hidScanInput(). Moves the camera and pages the world.
void racescene_update(float dt, u32 held);

// Draws the frame on `top` (the target the caller began; it has a depth buffer). Leaves citro3d
// state changed: call C2D_Prepare() before drawing 2D after it.
// eyeSide: 0 for one view; in stereo -1 for the left eye then +1 for the right, the eyes set by
// racescene_set_stereo (second: the right eye's pass reuses the wet road's and the env map's
// pictures).
void racescene_draw(C3D_RenderTarget* top, int eyeSide, bool second);
// The rear-view mirror (HUD bit 0x1000): on / off each frame, the look-back button held, and the
// picture racescene_draw made this frame (NULL: none) with its render target.
void racescene_set_mirror(bool on);
bool racescene_looking_back(void);
C3D_Tex* racescene_mirror(C3D_RenderTarget** target);

// PORT (#81): the stereo eyes for racescene_draw: the far distance's separation in pixels across
// the panel's 400 (display.h's 3-D Depth x the slider) and the screen plane's distance in metres
// (3-D Focus; Pop Out's further).
void racescene_set_stereo(float pxInf, float screen);

// The race (race.c), for the HUD: NULL when no race is loaded. racescene_loading: still in
// RaceCoordinator's loading state (before the countdown).
const Race* racescene_race(void);
bool racescene_loading(void);
// #104: the finish's loading state before the post-race screens while the ending NIS's area
// streams in (RCStateLoadingCallback's Loading.fng).
bool racescene_finish_loading(void);
// Under the finish's loading screen: frees the traffic cars' models and the live effects.
void racescene_finish_release(void);
// PORT (#105): the last frame's update, paging, world draw, cars draw and race sounds ms, then
// the sounds' ambience (out[5]: the world objects' sounds and ambstream) and ugengine_update
// (out[6]).
void racescene_frame_ms(float out[7]);
// PORT (#80): the frame before this one's passes (draws / tris / CPU ms, both eyes), for the
// late 30 FPS slot lines: that frame's GPU is the one that ran late.
void racescene_last_frame_passes(char* b, int n);
// PORT, a test hook (nfsug_config.txt DebugFinishRace): `secs` > 0 after GO the race ends as
// SimulateRaceFinish ends it. Set after racescene_load.
void racescene_debug_finish_after(float secs);
// PORT test hook (DebugAutoDrive): the player's car drives itself, full throttle along the route.
void racescene_debug_auto_drive(bool on);
// PORT test hook (DebugMotionBlur=1): the motion blur (smear.c) on whatever MOTIONBLUR says.
void racescene_debug_motion_blur(bool on);
// PORT test hook (DebugLightStreaks=1): the light streaks (trails.c) on whatever LIGHTSTREAKS says.
void racescene_debug_light_streaks(bool on);
void racescene_debug_world_env_map(bool on);
// PORT test hook (DebugNis=N): every fresh race's intro NIS is scene N (2301..2338), not LoadIntroNis's pick.
void racescene_debug_nis(int section);
// PORT, a test hook (nfsug_config.txt DebugCountdownStep): `secs` > 0 replaces the countdown's
// seconds per number (Race +0x0c). Set after racescene_load, before the countdown starts.
// The intro NIS before the countdown (#104): on for a fresh race, off for a restart (retail
// restarts in place). Before racescene_load.
void racescene_set_intro_nis(bool on);
// The Jump Cameras slider (TheRaceParameters +0x122, 0 off .. 255): jumpcam.c's thresholds.
void racescene_set_jump_cam(int slider);
void racescene_debug_countdown_step(float secs);
// RaceCoordinator's post-race state (8): the race has finished and its loading wait has run.
bool racescene_post_race(void);
// The finished race's cFinishedRaceStats, once TheRaceHasFinished has run; NULL before.
const RaceStats* racescene_stats(void);

// The line the bottom screen shows under the race (the drivable section and the camera mode).
const char* racescene_status(void);
// DetectWrongWay's answer for the player (Player +0x48c): the HUD's wrong-way warning.
bool racescene_wrong_way(void);
// #100 (CROWD): this race's start has the intro NIS's people drawn (the starter counts down):
// CROWD on and the intro played. DetermineHudFeatures' countdown bit is off then.
bool racescene_intro_crowd(void);
// The HUD's (main.c hud_*): the player's car (GetHudCar 0x800ad94c; NULL with no car), whether
// the debug world camera is on (DetermineHudFeatures 0x8002e480 gives the HUD nothing for mover
// types 2..4) and whether the transmission is manual.
const CarSim* racescene_player_sim(void);
bool racescene_debug_camera(void);
// Player +0x20, the HUD mode the HUD button cycles (0 full, 1 the map, 3 the gauges, 2 none).
int racescene_hud_mode(void);
bool racescene_manual(void);
// The pause menu's options (MU_PauseOptions_PC.fng): the player's transmission, driving style
// (stability control) and drive camera POV, live.
void racescene_set_manual(bool on);
void racescene_set_driving_style(int style);
// The pause menu's Damage row (a drag race's; ToggleDamage 0x800cceac): CarDamage on / off, then
// every racer's RethinkDamage.
void racescene_set_damage(bool on);
int racescene_camera_pov(void);
void racescene_set_camera_pov(int pov);

// NFSUG-3DS (#63): what the HUD track map (trackmap.c) reads. The race's TrackInfo record; the
// World timer (ticks, 4000 a second); the player view's camera direction and lookback angle
// (false: the debug camera, no car); and car i's position, heading and forward axis (0 the player,
// then the AI racers; false: no such car).
const u8* racescene_track_info(void);
int racescene_world_timer(void);
bool racescene_map_camera(float dir[3], u16* lookback);
int racescene_num_cars(void);
bool racescene_map_car(int i, float pos[3], u16* heading, float fwd[3]);

// #96c, a race over the local wireless link. racescene_set_net before racescene_load: every
// opponent is another console's car (a puppet: its owner's pad, pulled toward the pose its owner
// sends; a ghost to the other cars), no intro NIS, 1 s countdown steps, and the grid holds after
// the load until racescene_net_go (the server's START). racescene_net_slot: the car slot of the
// event's driver k (opponent k - 1), -1 none. racescene_net_waiting: loaded and held.
struct LanRaceState;
void racescene_set_net(bool on);
int racescene_net_slot(int driverIndex);
bool racescene_net_waiting(void);
void racescene_net_go(void);
// A state from a puppet's owner, `age` seconds old; this console's own car (false: none).
void racescene_net_state(int slot, const struct LanRaceState* st, float age);
bool racescene_net_own(struct LanRaceState* st);
// The puppet's console left (it brakes and stays), or finished (`ms` after START, a drift score).
void racescene_net_left(int slot);
void racescene_net_finish(int slot, u32 ms, u32 score);
// This console's finish time, ms after the GO (-1 not finished).
int racescene_own_finish_ms(void);
