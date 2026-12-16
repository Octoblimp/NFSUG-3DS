// racescene -- what a race shows on the top screen (TASKS.md #67). New for NFSUG-3DS.
//
// Retail (Speed.elf, the GameCube debug build):
// - GameFlowLoadingTrackSpecificPart1 (0x80049bb0) opens TRACKS\TRACKB<track>.LZC and
//   TrackStreamer::Init (0x80043110) the region stream TRACKS\STREAM<TrackInfo +0x40>.BUN; here
//   trackworld.c loads tools/track_pack.py's sections of that stream.
// - CalculateRacerPositions (0x80020d34) puts each racer on the grid (trackworld_grid); the car
//   faces the marker's bAngle: forward (cos, sin), its x axis.
// - The player's car is carsim.c's (PhysicsMover / RealDriver, #61) on the road's topology
//   (trackworld_elevation); the camera is drivecam.c's DriveCameraMover (Update 0x80097698) with
//   the car's collision bounding box (collision.c, CarCollisionBody). L + R + SELECT (PORT; it was
//   SELECT before the remappable controls, controls.h) swaps to retail's DebugWorldCameraMover (ctor 0x80095d80, Update 0x80096650, JoyHandler 0x8009619c;
//   CM_DEBUG_WORLD), which then takes the pad; the car gets no input while it is on.
// PORT: the driving buttons are controls.h's bindings (the defaults below; Options > Controller >
// Controller Setup remaps them, retail's PC_Keyboard_Config.fng): circle pad or D-pad left /
// right steer, A throttle, B brake (reverse from a standstill), Y e-brake, R / L shift up / down
// (manual box: the profile's transmission, UserProfile +0xb8), X look back, D-pad down reset
// (RacingJoyHandler's event 0x99), ZR or D-pad up nitrous (event 0xab, held; D-pad up for the
// original 3DS, which has no ZR). The POV is Player +0x24 =
// cPlayerSettings +4, the Options' Favorite Drive Camera (SetOptionsMenuSettings 0x800c2964:
// UserProfile +0x98[+0xa8]); the driving style Player +0x22 = cPlayerSettings +2 (Stability
// Control), which Player::InitForRace 0x80031c0c puts in the car (CarState +0x3bc).
// PORT: the debug camera's buttons (retail's are JoyE's debug pad, events 0x4e..0x61): the D-pad
// is MOVE_FWD / MOVE_BACK / MOVE_LEFT / MOVE_RIGHT, the circle pad TURN_LEFT / TURN_RIGHT /
// TURN_UP / TURN_DOWN (past half way), L and R MOVE_DOWN / MOVE_UP, A TURBO, X SUPER_TURBO,
// Y SLOW. Its analog events (ROTATE_LEFTRIGHT etc.) go through JoyE's response graph, built at
// run time, so the circle pad sends the digital ones. It starts 8 m behind and 3 m above the
// player's car, looking at it.
// The race itself is race.c's Race, run as RaceCoordinator runs it for a quick race (InitForRace
// 0x80020740: Race::Init(0), then RCStateLoadingCallback 0x800216fc -- at least 2 s of RealTimer
// and the streamer idle -- leaves for RCStateRaceInProgressCallback 0x80021d10 with the race at
// stage 3, the countdown; no flyby and no pre-race state). Each world step: the cars' track path
// coordinates (Car::Move's TrackPathCoordinate::UpdatePosition), Race::Update, AdvanceWorldTime.
// Once every human finished and its delay ran out, TheRaceHasFinished 0x800228fc
// (SimulateRaceFinish, NotifyTheRaceIsOver). The opponents' cars (opponents.c) stand on their grid
// slots and race as RacingCars, driven by the AI (aidriver.c). The traffic cars (picked by
// opponents.c) are traffic.c's: the TrafficTeleporter places and re-places them, their
// TrafficController drives them, the TrafficMover moves them until a collision hands them to the
// car physics (the "traffic" section below). The intro NIS (nis.c) plays before the countdown; the
// pause menu and the post-race screens are main.c's. Not ported: the ReplayManager and its
// RCStateInstantReplay / AutoReplay states, which the PC game never reaches (no replay row in
// any of its menus, no replay text in its language files).
// The resets: the reset zones (DetectWrongWay), the roof / stuck reset (PleaseResetMeLater) and
// the reset button all end in Player::HandleReset: ResetToRoutePoint on the player's track route
// (trackroute.c, the RealController's DrivingLocation), else the nearest track path point; the
// car then blinks for 2 s (hidden on odd frames, never damped).
// Every car collides with the track and the other cars (collworld.c, one CollWorld). A reset car
// (the player's or an AI's) blinks for 2 s.
// The wheels steer and ride their suspension in the model (CalculateWheelMatrices).
// The cars are lit by elSetupLights' ShaperLightsIG rig and the track's light packs (tracklights.c).
// Not ported: CalculateRacerPositions' drag head start (a drag race, TheRaceParameters +0x60: each
// human moved along the track path by +0xe0 / +0x118 less the smallest). SetupDragRace 0x800c3e88
// copies +0xe0 from cDragOptions word 0xc, which no options row sets (QROptionsScreen draws laps,
// races, catch-up, traffic, AI skill) and no career event writes, so the shift is always 0.
// The player's slot is its start position's (InitCars); the grid z is the road's (topology.c
// GetElevation).
#include "racescene.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "carparts.h"
#include "carrender.h"
#include "carshadow.h"
#include "skids.h"
#include "smear.h"
#include "trails.h"
#include "flares.h"
#include "carsim.h"
#include "collision.h"
#include "collworld.h"
#include "dbglog.h"
#include "drivecam.h"
#include "model3d.h"
#include "race.h"
#include "racestats.h"
#include "style.h"
#include "aidriver.h"
#include "rideinfo.h"
#include "trackinfo.h"
#include "trackpath.h"
#include "trackroute.h"
#include "envmap.h"
#include "skyrender.h"
#include "tracklights.h"
#include "trackworld.h"
#include "worldflares.h"
#include "ugengine.h"
#include "mixmgr.h"
#include "ambstream.h"
#include "traffic.h"
#include "trafficinter.h"
#include "drift.h"
#include "nis.h"
#include "display.h"
#include "particles.h"
#include "controls.h"
#include "worldobj.h"
#include "smokeable.h"
#include "cardamage.h"
#include "jumpcam.h"
#include "lanrace.h"
#include "testinput.h" // last: routes the hid calls through the test hook

#define CAM_ASPECT (400.0f / 240.0f)
#define CAM_NEAR 0.5f      // the Camera ctor's NearZ / FarZ (0x800884e4: 0x80270c40 / 0x80270c44)
#define CAM_FAR 10000.0f
// PORT (#81): the stereo eyes (racescene_set_stereo): the far distance's separation in pixels
// across the panel's 400, and the screen plane's distance in metres.
static float s_stereoPxInf, s_stereoScreen = STEREO_FOCUS_MIN;
#define BANGLE_TO_RAD (float)(2.0 * M_PI / 65536.0)

static bool s_ready;
// TheOnlyEnvMap (eInitEnvMap) for the race: the cars' reflection (ps_Model mode 7, carenv.v.pica).
static EnvMap* s_env;
// NFSUG-3DS (#56): the wet road's reflection picture (docs/retail_wet_road.md): eView 4's render
// target 6, drawn each frame from the player's camera and captured (cCaptureBuffer 0x802e6160).
// PORT: drawn straight into a projection-mode texture. Its x is the tilted clip x (the top
// screen's 240), its y the 400; s = 0.5 x + 0.5 w, t = 0.5 y + 0.5 w (wetroad.v.pica).
#define WET_W 128
#define WET_H 256
static C3D_Tex s_wetTex;
static C3D_RenderTarget* s_wetTarget;
// The rear-view mirror's picture (RVM view 3, DisplayRVMs 0x80006aa4): RGBA8 so main.c can put
// RVM_MASK's shape into its alpha. The 192 x 64 GameCube rect is 3:1; the texture's 4:1 is
// squeezed to it when drawn.
#define RVM_W 256
#define RVM_H 64
#define RVM_ASPECT 3.0f
static C3D_Tex s_rvmTex;
static C3D_RenderTarget* s_rvmTarget;
static bool s_rvmTexOk, s_rvmOn, s_rvmDrawn;
static bool s_wetTexOk;
static const float s_wetST[4] = { 0.5f, 0.5f, 0.5f, 0.5f };
// The cars, in the race's input order (AddRacingCars 0x800361bc: the player, then the AI in
// InitCars' order, start position 1..4).
static CarRender* s_car[RACE_MAX_CARS];
static float s_carRot[RACE_MAX_CARS][3][3];
static float s_carOrigin[RACE_MAX_CARS][3];
static float s_ground[RACE_MAX_CARS];
static float s_seconds;
static char s_status[96];

// RaceCoordinator's state (+0x00; RCState: 1 loading, 4 race in progress, 8 post race) and the
// race (r13 - 0x7a50), its clocks and what it reads from each car.
enum { RC_LOADING = 1, RC_PRE_RACE = 2, RC_RACE_IN_PROGRESS = 4, RC_POST_RACE = 8 };
static int s_rcState, s_rcNext;
// The intro NIS (#104, nis.c): InitForRace's PreRace state (2, stage 1) and the
// IntroNisCameraCoordinator. s_introWanted: main.c's (not on a restart).
static bool s_introWanted = true, s_nisOn, s_nisSkip, s_nisCamOn;
// The intro's people after its camera has handed off: IntroNisCameraCoordinator lives on (its
// clock through the countdown and past the GO) until IsNisFinished 0x8008b5c0, the scene's end
// frame; its dtor 0x8008b3bc ClearCohort's them. The flag girl waves the GO at the go frame.
static bool s_nisTail;
// UpdateAnimatedCars 0x800874e8: each car's last posed x, y (CarAnimationStates +0x8 / +0xc, set
// once posed, +0x10): the wheels roll the distance from it.
static float s_nisPrev[8][2];
static bool s_nisPrevOk[8];
static float s_nisSteerMax[8], s_nisRolled[8];  // the log's: the biggest steer (degrees), metres rolled
static int s_hudMode;  // Player +0x20 (player_hud_button)
static bool s_introCrowd; // #100: this race's start had the intro NIS (its people), for CROWD
static float s_nisEye[3], s_nisLook[3], s_nisUp[3];
static u16 s_nisFov;
static int s_carStart[8];      // each car's grid position (1..4): its ZPM_Car<n>
// #104's ending NIS (EndingNisCameraCoordinator): on from the finish through the post-race
// screens; each car's ZPM_Car<n> in it (SetCarAnimationPositions' finishing order), 0 none.
static bool s_endOn;
static int s_endSec;  // the ending NIS's section, 0 none (the post-race ambience's index)
static int s_endSlot[8];
static char s_nisDir[96];      // the race's game folder, the track number and its start line marker
static int s_nisTrack, s_nisMarker;
static float s_gridPos[8][3];  // each car's grid slot, z on the road
static u16 s_gridAng[8];
static float s_rcLoadingSecs;  // RealTimer since RCStateLoadingCallback's entry
static Race s_race;
static RaceClock s_clock;
static RaceStats s_stats;  // FEDatabase's cFinishedRaceStats (0x8033c510)
static float s_playerRep;  // the player's DriverInfo +0x730 (racescene_set_player_reputation)
static bool s_dbgAutoDrive;  // PORT test hook (racescene_debug_auto_drive)
static bool s_dbgMotionBlur;  // PORT test hook (racescene_debug_motion_blur)
static bool s_dbgLightStreaks;  // PORT test hook (racescene_debug_light_streaks)
static bool s_dbgWorldEnvMap;   // PORT test hook (racescene_debug_world_env_map)
static int s_dbgNis;  // PORT test hook (racescene_debug_nis): the intro NIS scene, 0 picked
static float s_dbgFinishSecs;  // PORT test hook (racescene_debug_finish_after)
// The opponents' AIDriver / AICarController / PsychoDriver (aidriver.c, TASKS.md #62) and what
// they read off the world (AiWorld: WorldTimer, the GO, TheDifficultyInfo).
static AiWorld s_aiWorld;
static AiCar s_ai[RACE_MAX_CARS];
// PORT test hook (DebugAutoDrive, the user 2026-11-25: "use the built-in AI driving"): outside
// drag races the player's car is driven by a racer's AIDriver (slot 0, Car +0x24 == 3) until it
// finishes; s_playerAiDriving: this frame's controls are the AI's (no CarSimInput).
static AiCar s_playerAi;
static bool s_playerAiOn, s_playerAiDriving, s_playerAiGo;
static float s_smearDt;  // racescene_update's dt, for the motion blur (smear.c)
static float s_playerBrake;  // the player's brake this frame (RealDriver +0x1c0), for the brake lights
static AiAvoidable s_playerAv;  // the player's car as the AI sees it (Avoidable, Car::Car)
static bool s_aiOn[RACE_MAX_CARS], s_aiDone[RACE_MAX_CARS];
static int s_oppSkill[RACE_MAX_CARS], s_oppClass[RACE_MAX_CARS];
static float s_oppTheoTop[RACE_MAX_CARS];  // RideInfo::GetTheoreticalTopSpeed (Race's AI top speed)
static RiMiscStats s_misc[RACE_MAX_CARS];  // RideInfo::ComputeMiscStats (the results' fallbacks)
static const u8* s_difficulty;
// PORT diagnostics: the first non-finite state of an AI car, and where in the step it appeared.
static bool s_aiNanLogged[RACE_MAX_CARS];
static int s_aiFrame;
static RaceCarInput s_in[RACE_MAX_CARS];
static TrackPathCoord s_tpc[RACE_MAX_CARS];
// The player's RealController (Car +0x2c; SetControlMode(1) 0x800242ac), its route part: what
// Car::GetRoute / GetRoutePoint answer (trackroute.c).
static TrackRouteLocation s_route;
static FuturePoints s_routeFp;  // RealController +0x44
static bool s_routeOn;
static int s_carClass;
static float s_topSpeed;    // RideInfo::GetTheoreticalTopSpeed (DriftManager's bonus zones)
static float s_lastStepDt;  // the last race step's seconds (UpdateDriftScore's pass at the finish)
static float drift_finish_cb(void* ctx);
static void drift_lap_pos_cb(void* ctx, int lap, int pos) {
	(void)ctx;
	drift_set_lap_pos(lap, pos);
}
static bool s_drag;
static int s_jumpSlider = 0x80, s_track;  // TheRaceParameters +0x122 (the Jump Cameras slider), the track
// The catch-up rubber band's player side (aidriver.c decide_boost_factor): the options, and
// Player::UpdateGameState 0x80031370's speed ratio (Player +0xa8 Average(10), +0xac the 1 s timer).
static bool s_catchUpOpt;  // TheRaceParameters +0x128
static int s_trafficOpt;   // +0x10
static AiAverage s_speedRatio;
static int s_speedRatioTimer;
static int s_dragLaneState = 2;  // DragController +0x4e4 (drag_steer)
static int s_dragLane = -1;
static int s_dragLanesLeft, s_dragLanesRight;  // PORT: lanes beside the drag lane (drag_steer; the test hook's dodge)
static int s_numCars;

// The player's car (driver 0): its physics, the chase camera and the collision body whose box
// the camera reads. s_cvBuf is a copy of the car's collision volumes (GEOMETRY.BIN 0x80034020),
// which coll_load keeps using.
static CarSim s_sim;
static bool s_simOn;
static DriveCam s_dcam;
static DriveCamCar s_dcar;
static CollCarBody s_body;
// The player car against the track (collworld.c: World::DoTimestepCollisions for the one car, the
// TrackPolygonCollisionBodies of the topology). Off without a hull (s_bodyOn). The CollWorld is in
// s_big (below).
static bool s_collOn;
static bool s_bodyOn;
static u8* s_cvBuf;
static TopoCoord s_probeCoord;   // the wheels' TopologyCoordinate (14 KB: static)
static TopoCoord s_groundCoord;  // the shadow's
// The opponents' cars (index 1.. as s_car): each its own PhysicsMover from its RideInfo's
// CarPhysicsInfo (ri_build_cpi of the QrOpponent's car type and spec), as InitCars builds every
// racer's Car. Their driver is the AI (aidriver.c: AIDriver / PsychoDriver, opponents_pre).
static CarSim s_oppSim[RACE_MAX_CARS];
static bool s_oppOn[RACE_MAX_CARS];
// #96c, a race over the local wireless link (racescene_set_net): every opponent is a puppet --
// another console's car, driven here on its owner's pad and pulled toward the pose its owner
// sends (carsim_net_pull, NFSU2-3DS #321c's). Puppets are ghosts to the other cars (CollWorld's
// ghost[]), have no AIDriver (only an Avoidable, as the player's), and the race holds on the grid
// until the server's START (racescene_net_go).
static bool s_netWanted, s_netOn, s_netHold;
static bool s_netPuppet[RACE_MAX_CARS], s_netGot[RACE_MAX_CARS], s_netLeft[RACE_MAX_CARS];
static CarSimInput s_netIn[RACE_MAX_CARS];
static AiAvoidable s_netAv[RACE_MAX_CARS];
static int s_netFinishMs[RACE_MAX_CARS];  // the owner's FINISH, ms after START (-1 none)
static u32 s_netScore[RACE_MAX_CARS];     // a drift race's points (the state's, then FINISH's)
static CarSimInput s_netPin;              // this console's pad this frame (racescene_net_own)
static int s_driver[RACE_MAX_CARS];       // car slot -> the event's driver (0 the player)
// Each opponent's CarCollisionBody (COLL_DRIVER_AI) and its car's collision volumes buffer, as
// the player's s_body / s_cvBuf; it is car slot i of the race's one CollWorld (s_big->coll, the
// player's slot 0), so the cars collide with the track and with each other (cars_step).
static CollCarBody s_oppBody[RACE_MAX_CARS];
static bool s_oppCollOn[RACE_MAX_CARS];
static u8* s_oppCvBuf[RACE_MAX_CARS];
// PORT: the race's large state on the heap, from racescene_load to racescene_free (the CollWorld
// 225 KB, the opponents' TopologyCoordinates 118 KB), so the front end does not carry it in .bss.
typedef struct {
	CollWorld coll;  // World's collision state: car slot k is driver k's car, RACE_MAX_CARS + i traffic car i
	TopoCoord oppProbe[RACE_MAX_CARS];   // each opponent's wheels' TopologyCoordinate
	TopoCoord oppGround[RACE_MAX_CARS];  // and its shadow's
	// The traffic (the "traffic" section below): the TrafficTeleporter, each traffic car's
	// TrafficController + TrafficMover, its Car (CarSim) and its wheels' TopologyCoordinate.
	TrafficWorld traffic;
	TrafficCar tcar[TRAFFIC_MAX];
	CarSim tsim[TRAFFIC_MAX];
	TopoCoord tProbe[TRAFFIC_MAX];
	TopoCoord nisCoord;  // the intro NIS's cars' road
} RaceBig;
_Static_assert(RACE_MAX_CARS + TRAFFIC_MAX <= CW_MAX_CARS, "collworld needs a car slot per racer and traffic car");
_Static_assert(TRAFFIC_MAX <= TRAFFIC_CARS, "traffic.c's list holds every traffic car");
static RaceBig* s_big;
static float s_oppOdo[RACE_MAX_CARS];
static bool s_debugCam;
static const u8* s_trackInfo;  // NFSUG-3DS (#63): the race's TrackInfo (GLOBALB, resident), for the track map
static bool s_manual;
static bool s_nosStopped;  // the finish's StopNitrous done
static int s_direction;      // TheRaceParameters +0xc (DAT_802f56dc)
static float s_lastOdo;
static bool s_resetLater;    // Car +0x864: PleaseResetMeLater
static bool s_wrongWay;      // Player +0x48c: DetectWrongWay's answer
static bool s_inWrongWayZone;  // Player +0x100: in a WRONG_WAY zone
static bool s_poofed[RACE_MAX_CARS];       // Car +0x890: BlinkBlinkPoof 0x800268b4 (never cleared)
static int s_blinkStart[RACE_MAX_CARS];   // Car +0x86c: StartBlinking's WorldTimer (0 or 0x7fffffff: none)
static float s_blinkLen[RACE_MAX_CARS];   // Car +0x870 (index: driver, as s_car)
static u32 s_frames;

// PORT: where the frame goes, summed over the log period (svcGetSystemTick).
static struct {
	u64 step, sim, page, world, cars;
	u32 n;
} s_prof;
static u64 s_fStep, s_fPage, s_fWorld, s_fCars, s_fSound;  // PORT (#105): the last frame's parts
static u64 s_fSoundAmb, s_fSoundUg;                         // PORT (#105): two of s_fSound's
static inline float ticks_ms(u64 t) {
	return (float)t * 1000.0f / (float)SYSCLOCK_ARM11;
}

// DebugWorldCameraMover: Eye / Look (statics 0x80309aa4 / 0x80309ab4) and the mover's +0x2c..+0x3e.
static struct {
	float eye[3], look[3];
	float up;        // +0x2c MOVE_UP / MOVE_DOWN: +-7.5 (0x8027187c / 0x80271874)
	float fwd;       // +0x30 MOVE_FWD / MOVE_BACK: +-30 (0x80271880 / 0x80271884), level
	float in;        // +0x34 INOUT: along the view
	float strafe;    // +0x38 MOVE_LEFT / MOVE_RIGHT: +-30
	s16 yawRate;     // +0x3c TURN_LEFT / TURN_RIGHT: +-11000 a second
	s16 pitchRate;   // +0x3e TURN_UP / TURN_DOWN: +-11000
	bool turbo, superTurbo, slow;  // r13-0x7578, -0x7574, -0x7570
} s_cam;

#define DBG_TURBO 3.06f        // DebugWorldCameraMover::TurboSpeed (0x803c113c)
#define DBG_SUPER_TURBO 7.16f  // ::SuperTurboSpeed (0x803c1140)
#define DBG_SLOW 0.05f         // ::SlowSpeed (0x803c1144)
#define DBG_LOOK_DIST 20.0f    // 0x802718ac
#define DBG_FOV 0x32dc         // Update's Camera +0xc4 (FieldOfView) when not StopUpdating

static void rlog(const char* fmt, ...) {
	char b[300];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	dbglog_line("racescene: ", b);
}

static void smear_say(const char* m) {
	rlog("%s", m);
}

static void env_log(const char* s) {
	dbglog_line("racescene: env map: ", s);
}

static void car_log(const char* s) {
	dbglog_line("racescene: ", s);
}

// bFixATan(x, y): the bAngle of (x, y).
static u16 batan(float x, float y) {
	return (u16)(int)(atan2f(y, x) / BANGLE_TO_RAD);
}

// Wheel::CheckTerrain's TopologyCoordinate::GetElevation for carsim.c. A miss stays a miss:
// retail then reads an elevation of -10000 and the wheel touches nothing.
static bool ground_probe(void* user, const float p[3], CarSimGround* out) {
	bool hit = false;
	const TopoCoord* tc = (const TopoCoord*)user;
	out->z = trackworld_elevation((TopoCoord*)user, p, &out->terrain, out->n, &hit);
	// MobileTopologyCoordinate::GetElevation 0x8017dc38 (Wheel::CheckTerrain 0x80193fcc): the
	// flat-topped world objects over the coordinate's box.
	const float box[4] = { tc->inMin[0], tc->inMin[1], tc->inMax[0], tc->inMax[1] };
	out->z = worldobj_mobile_elevation(box, out->z, p, &out->terrain, out->n, &hit);
	out->hit = hit;
	return hit;
}

// What DriveCameraMover reads from the Car, from the sim.
// CarState::CalculateWheelMatrices 0x8006c334's steer and suspension travel for a simulated
// car's model (PhysicsMover::UpdateCar 0x800824d0 sets CarState +0x372 and +0x2fc).
static void wheels_from_sim(CarRender* cr, const CarSim* c) {
	float lift[4];
	for (int k = 0; k < 4; k++)
		lift[k] = carsim_wheel_compression(c, k);
	carrender_set_wheels(cr, carsim_steer_angle(c), lift);
}

static void fill_drivecam_car(void) {
	carsim_target(&s_sim, s_dcar.target);
	carsim_position(&s_sim, s_dcar.pos);
	carsim_velocity(&s_sim, s_dcar.vel);
	carsim_accel(&s_sim, s_dcar.accel);
	carsim_matrix4(&s_sim, s_dcar.mat);
	s_dcar.heading = carsim_heading(&s_sim);
	s_dcar.wheelsOnGround = carsim_wheels_on_ground(&s_sim);
	s_dcar.speed = carsim_forward_speed(&s_sim);
	s_dcar.driverMode = 0;  // Car +0x3fc: Player::InitForRace copies Player +0x22 (0 by default)
}

// The player's car as retail's race makes it: RideInfo's CarPhysicsInfo (ri_build_cpi from the
// FECarConfig), the PhysicsMover on the grid at its rest height (held until the race is on),
// the CarCollisionBody (its box is GetCarSpaceBoundingBox for the camera) and the
// DriveCameraMover (Player::ChangeCameraMover).
// What the player's controller reads off its Car (TrackRouteCar).
static void fill_route_car(TrackRouteCar* rc) {
	float p[3], v[3], r[3][3];
	carsim_position(&s_sim, p);
	carsim_velocity(&s_sim, v);
	carsim_rotation(&s_sim, r);
	rc->pos[0] = p[0];
	rc->pos[1] = p[1];
	rc->vel[0] = v[0];
	rc->vel[1] = v[1];
	rc->fwd[0] = r[0][0];
	rc->fwd[1] = r[0][1];
	rc->speed = carsim_speed(&s_sim);
	rc->coord = &s_tpc[0];
	rc->carClass = s_carClass;
	rc->halfWidth = (s_body.bbMax[1] - s_body.bbMin[1]) * 0.5f;  // GetCarSpaceBoundingBox
}

// TriggerCarTerrainEffects 0x800271ec's backfire: the upgrade spec's turbo level (path 3,
// GetUpgradeLevel 0x8017d29c, RideInfo +0x08 + 4 x 3) plus 0.5 with its junkman turbo (RideInfo
// +0x40, JunkmanPart[3]); the flame needs 2. Car +0x818: armed by a drop in the revs.
static float s_backfireLvl[RACE_MAX_CARS];
static bool s_backfireArm[RACE_MAX_CARS];

// CarDamage (cardamage.c) per racer, from its CarBuild's setup (the Car ctor makes one for every
// racer; NULL here: a car with no build).
static CarDamage s_dmg[RACE_MAX_CARS];
static bool s_dmgOn[RACE_MAX_CARS];
// The damaged windows' textures (carbuild_window_textures: WINDOW_DAMAGE0..2, WINDOW2_DAMAGE0..2)
// and the bytes they were loaded from (racescene_load takes racescene_set_window_textures' blob;
// racescene_free frees both).
static Model3D* s_winTex;
static CarBlob s_winBlob, s_winPending;

void racescene_set_window_textures(CarBlob b) {
	free(s_winPending.data);
	s_winPending = b;
}

static void window_textures_load(void) {
	s_winBlob = s_winPending;
	s_winPending = (CarBlob){ NULL, 0 };
	s_winTex = s_winBlob.len ? model3d_load_mem("damaged windows", s_winBlob.data, s_winBlob.len) : NULL;
}

static void window_textures_free(void) {
	model3d_free(s_winTex);
	s_winTex = NULL;
	free(s_winBlob.data);
	s_winBlob = (CarBlob){ NULL, 0 };
}

static bool s_dbgDamageFull;  // racescene_debug_damage_full

void racescene_debug_damage_full(bool on) {
	s_dbgDamageFull = on;
}

static bool s_dbgCrash, s_dbgCrashDone;  // racescene_debug_crash_cam

void racescene_debug_crash_cam(bool on) {
	s_dbgCrash = on;
}

static void damage_apply(int i);

static void damage_init(int i, const CarBuild* car) {
	s_dmgOn[i] = car != NULL;
	if (car)
		cardamage_init(&s_dmg[i], car->dmgBox, car->dmgMark, car->dmgHave);
	if (car && s_dbgDamageFull && cardamage_enabled()) {
		// PORT test hook (DebugDamage=2): every racer as SetDamageToFull leaves a totalled car.
		cardamage_full(&s_dmg[i]);
		s_dmg[i].visible = true;
		damage_apply(i);
	}
}

static float backfire_level(const u8* spec) {
	s32 l, j;
	memcpy(&l, spec + 4 * 3, 4);
	memcpy(&j, spec + 4 * (11 + 3), 4);
	return (float)l + (j != 0 ? 0.5f : 0.0f);
}

static void player_car_init(const QrRaceEvent* ev, const CarBuild* car) {
	s_simOn = s_bodyOn = false;
	s_backfireLvl[0] = 0.0f;
	s_backfireArm[0] = false;
	s_dmgOn[0] = false;
	if (!ev->carTypeInfo || !ev->carConfig || !ev->carName) {
		rlog("the player's car has no CarTypeInfo / FECarConfig -- no physics, the debug camera");
		s_debugCam = true;
		return;
	}
	static u8 cpi[0x2b0];
	s8 cls = 0;
	ri_build_cpi(ev->carTypeInfo, ev->carConfig + 0x2e0, cpi, &cls);
	s_backfireLvl[0] = backfire_level(ev->carConfig + 0x2e0);
	damage_init(0, car);
	if (s_dbgAutoDrive) {
		// PORT test hook (DebugAutoDrive): a stock car gets a turbo gauge's curve (CarPhysicsInfo
		// +0x224, the gauge only: the torque table already holds it) and a 2 s, 2-shot nitrous
		// (+0x2a0 / +0x2a4 / +0x2ac), so the HUD's turbo and nitrous show in the tests.
		float f;
		memcpy(&f, cpi + 0x224 + 4 * 6, 4);
		if (!(f > 0.0f)) {
			f = 0.1f;
			memcpy(cpi + 0x224 + 4 * 6, &f, 4);
		}
		memcpy(&f, cpi + 0x2a0, 4);
		if (!(f > 0.0f)) {
			const float t = 2.0f, q = 0.5f;
			const int n = 2;
			memcpy(cpi + 0x2a0, &t, 4);
			memcpy(cpi + 0x2a4, &n, 4);
			memcpy(cpi + 0x2ac, &q, 4);
		}
	}
	carsim_init(&s_sim, cpi, ev->carTypeInfo);
	carsim_set_car_class(&s_sim, cls);
	s_carClass = cls;
	s_topSpeed = ri_theoretical_top_speed(ev->carTypeInfo, ev->carConfig + 0x2e0);
	ri_misc_stats(ev->carTypeInfo, ev->carConfig + 0x2e0, &s_misc[0]);
	carsim_set_top_speed(&s_sim, s_topSpeed);
	carsim_set_racer(&s_sim, true);  // Car +0x24 1, a human
	topo_coord_init(&s_probeCoord);
	topo_coord_init(&s_groundCoord);
	const u16 ang = batan(s_carRot[0][0][0], s_carRot[0][0][1]);
	const float at[3] = { s_carOrigin[0][0], s_carOrigin[0][1], s_ground[0] + carsim_rest_height(&s_sim) };
	carsim_place(&s_sim, at, ang);
	carsim_set_race_state(&s_sim, RACE_STAGE_NONE);
	carsim_set_hold(&s_sim, true);
	// SetupDragRace 0x800c3d20 stores 1 in the player's DriverInfo +0x37 (0x802f577f), which the
	// DragDriver ctor 0x80065170 hands SetManualTransmission: a drag race is always manual.
	s_manual = ev->transmission == 1 || ev->raceType == QR_DRAG;
	carsim_set_driving_style(&s_sim, ev->drivingStyle);  // Player::InitForRace: Car +0x3fc = Player +0x22
	s_nosStopped = false;
	s_direction = ev->direction;
	s_simOn = true;
	rlog("the player's car: class %d, rest height %.3f, %s box", cls, (double)carsim_rest_height(&s_sim),
		s_manual ? "manual" : "automatic");

	// CarCollisionBody: the car's own collision volumes, else the stock box.
	if (car && car->cv.data && car->cv.len) {
		s_cvBuf = (u8*)malloc(car->cv.len);
		if (s_cvBuf) {
			memcpy(s_cvBuf, car->cv.data, car->cv.len);
			rlog("collision volumes: %d", coll_load(s_cvBuf, car->cv.len));
		}
	}
	u8 en[CP_NUM_SLOTS];
	const CarPart* ride[CP_NUM_SLOTS];
	memcpy(ride, ev->playerParts, sizeof(ride));
	cp_update_parts_enabled(ev->carName, cp_hash(ev->carName), ride, NULL, en);
	float cog[3];
	memcpy(cog, cpi, sizeof(cog));  // CarPhysicsInfo +0x00 (host-endian floats)
	s_bodyOn = coll_car_body_init(&s_body, coll_cv_hash(ev->carTypeInfo, (const CarPart* const*)ride, en),
		coll_default_cv_hash(ev->carTypeInfo), cog, COLL_DRIVER_HUMAN);
	memset(&s_dcar, 0, sizeof(s_dcar));
	s_collOn = false;
	if (s_bodyOn && coll_world_set_car(&s_big->coll, 0, &s_body)) {
		s_collOn = true;
		memcpy(s_dcar.bbMin, s_body.bbMin, sizeof(s_dcar.bbMin));
		memcpy(s_dcar.bbMax, s_body.bbMax, sizeof(s_dcar.bbMax));
	}
	rlog("car-space box %.2f %.2f %.2f .. %.2f %.2f %.2f", (double)s_dcar.bbMin[0], (double)s_dcar.bbMin[1],
		(double)s_dcar.bbMin[2], (double)s_dcar.bbMax[0], (double)s_dcar.bbMax[1], (double)s_dcar.bbMax[2]);
	fill_drivecam_car();
	drivecam_init(&s_dcam, ev->carTypeInfo + 0xb50, ev->cameraPov, &s_dcar);  // Player +0x24
	s_lastOdo = carsim_odometer(&s_sim);
	s_resetLater = false;
	s_wrongWay = s_inWrongWayZone = false;
	s_blinkStart[0] = 0;
}

// Opponent car i (driver k's QrOpponent): its PhysicsMover on its grid slot at its rest height,
// held until the race is on (Race::SetRaceStage's PhysicsMover hold, as the player's).
static void opponent_car_init(int i, const QrOpponent* o, const CarBuild* car) {
	s_oppOn[i] = false;
	s_oppCollOn[i] = false;
	s_aiOn[i] = s_aiDone[i] = false;
	s_dmgOn[i] = false;
	s_blinkStart[i] = 0;
	s_poofed[i] = false;
	if (!o->cti)
		return;
	static u8 cpi[0x2b0];
	s8 cls = 0;
	ri_build_cpi(o->cti, o->spec, cpi, &cls);
	s_backfireLvl[i] = backfire_level(o->spec);
	damage_init(i, car);
	s_backfireArm[i] = false;
	carsim_init(&s_oppSim[i], cpi, o->cti);
	carsim_set_car_class(&s_oppSim[i], cls);
	s_oppClass[i] = cls;
	s_oppTheoTop[i] = ri_theoretical_top_speed(o->cti, o->spec);
	ri_misc_stats(o->cti, o->spec, &s_misc[i]);
	carsim_set_top_speed(&s_oppSim[i], s_oppTheoTop[i]);
	carsim_set_racer(&s_oppSim[i], true);  // Car +0x24 3, an AI racer
	s_oppSkill[i] = o->skill;  // DriverInfo +0x72d (GetSkillLevel)
	topo_coord_init(&s_big->oppProbe[i]);
	topo_coord_init(&s_big->oppGround[i]);
	const u16 ang = batan(s_carRot[i][0][0], s_carRot[i][0][1]);
	const float at[3] = { s_carOrigin[i][0], s_carOrigin[i][1], s_ground[i] + carsim_rest_height(&s_oppSim[i]) };
	carsim_place(&s_oppSim[i], at, ang);
	carsim_set_race_state(&s_oppSim[i], RACE_STAGE_NONE);
	carsim_set_hold(&s_oppSim[i], true);
	s_oppOdo[i] = carsim_odometer(&s_oppSim[i]);
	s_oppOn[i] = true;
	// CarCollisionBody::__ct 0x80071FE4 for the AI racer: its car's volumes, the BODY / WIDE_BODY
	// part's CV (RideInfo::GetCollisionVolumeNameHash 0x8018A540), else the stock box.
	if (car && car->cv.data && car->cv.len && !s_oppCvBuf[i]) {
		s_oppCvBuf[i] = (u8*)malloc(car->cv.len);
		if (s_oppCvBuf[i]) {
			memcpy(s_oppCvBuf[i], car->cv.data, car->cv.len);
			coll_load(s_oppCvBuf[i], car->cv.len);
		}
	}
	const CarPart* ride[CP_NUM_SLOTS];
	memcpy(ride, o->parts, sizeof(ride));
	u8 en[CP_NUM_SLOTS];
	cp_update_parts_enabled((const char*)o->cti, cp_hash((const char*)o->cti), ride, NULL, en);
	float cog[3];
	memcpy(cog, cpi, sizeof(cog));  // CarPhysicsInfo +0x00
	if (coll_car_body_init(&s_oppBody[i], coll_cv_hash(o->cti, (const CarPart* const*)ride, en),
			coll_default_cv_hash(o->cti), cog, COLL_DRIVER_AI)) {
		s_oppCollOn[i] = coll_world_set_car(&s_big->coll, i, &s_oppBody[i]);
	}
	rlog("%s's car: class %d, rest height %.3f", o->name, cls, (double)carsim_rest_height(&s_oppSim[i]));
}

static bool car_is_blinking(int i);

// An AI car's reset (PleaseResetMeLater, AccidentRecovery's request): Car::ResetToRoutePoint
// 0x800266f8 at speed 0 onto its controller's current route point (the race direction's sign,
// along 0, side 0, blink: Car::Move 0x80024c28 passes 1), else the nearest racing route's
// point; then AICarController::JustReset 0x8004ad20. The track path coordinate's reset near the
// point: tp_coord_update finds the same coordinate from the new position.
static void opponent_reset(int i) {
	CarSim* c = &s_oppSim[i];
	AiCar* a = &s_ai[i];
	TrackRoute* route = a->loc.route;
	TrackRoutePoint* pt = a->loc.point;
	if (!route || !pt) {
		float best = 1e30f;
		const TrackRouteManager* m = tr_manager();
		for (int r = 0; m && r < m->numRacing; r++) {
			TrackRoutePoint* q = tr_route_find_closest_point(m->racing[r], c->pos, 999999.0f, 0, a->coord.dist);
			if (!q)
				continue;
			const float dx = q->pos[0] - c->pos[0], dy = q->pos[1] - c->pos[1];
			if (dx * dx + dy * dy < best) {
				best = dx * dx + dy * dy;
				pt = q;
				route = m->racing[r];
			}
		}
	}
	c->resetRequest = false;
	if (!pt)
		return;
	const float sign = s_direction ? -1.0f : 1.0f;
	float at[3];
	tr_point_get_forward_position3(pt, at, 0.0f, 0.0f);
	at[2] = pt->pos[2];
	carsim_reset(c, at, batan(pt->fwd[0] * sign, pt->fwd[1] * sign), 0.0f, ground_probe, &s_big->oppProbe[i]);
	c->resetRequest = false;
	if (s_oppCollOn[i])
		coll_world_reset_car(&s_big->coll, i);  // the teleport drops its witnesses
	s_blinkStart[i] = s_clock.timer;  // StartBlinking 0x800268f8 (2 s, 0x8026a200)
	s_blinkLen[i] = 2.0f;
	ai_just_reset(a);
	rlog("AI car %d: ResetToRoutePoint route %d point %d", i, pt->route, route ? tr_point_index(route, pt) : -1);
}

// AnimationMover::GetDATAtFrame 0x80181e30 on the train engine: the track distance (a fresh
// TrackPathCoordinate's ResetPosition, +0x14) of where it is at `frame`.
static float train_dat_at_frame(float frame) {
	float p[3];
	if (!tp_ready() || !worldobj_train_engine_pos_at(frame, p))
		return 0.0f;
	TrackPathCoord c;
	tp_coord_init(&c);
	tp_coord_reset(&c, p);
	return c.dist;
}

// Car::TriggerEvents 0x80026c04's 0x10006 (the drag tracks' train), each frame the player's car is
// in the trigger (r13 - 0x7504 is 1: a human driver's car). The crossing is TrainCar +0x8c, the
// engine's track distance at frame 52 (TrainCar ctor 0x80183ce8, 0x802859e8). The car gets there
// in HowLongForThisCarToCoverThisDistance; the train gets a head start by the car's lane: on a
// forwards traffic lane (11..16; else the nearest one, GetNearestTrafficLane) (lane - 11) x 0.15 +
// 1.2 s (0x8026a274 / 0x8026a278), else -1. The engine's AnimationMover +0x58 becomes the wait,
// and SetTrainInMotion starts it once the wait is up or the car is within 50 m (0x8026a27c).
static void train_trigger_events(void) {
	static float s_crossDist;
	static bool s_crossSet;
	if (!worldobj_train_triggered() || !s_simOn) {
		if (!worldobj_train_triggered())
			s_crossSet = false;  // PORT: computed again for the next race (the TrainCar ctor's)
		return;
	}
	if (!s_crossSet) {
		s_crossDist = train_dat_at_frame(52.0f);
		s_crossSet = true;
	}
	const float d = tp_compare_distances(s_crossDist, s_tpc[0].dist);
	const float eta = ai_how_long_to_cover(&s_sim, d);
	int lane = s_drag ? s_dragLane : -1;  // the controller's lane (vtable +0x40)
	if (!tr_is_forwards_traffic_lane(lane)) {
		const TrackRoutePoint* pt = s_routeOn ? tr_location_point(&s_route) : NULL;  // vtable +0x38
		if (pt) {
			float p[3];
			carsim_position(&s_sim, p);
			lane = tr_get_nearest_traffic_lane(p, pt, s_direction, 0xff, 0xff);
		}
	}
	const float lead = tr_is_forwards_traffic_lane(lane) ? (float)(lane - 11) * 0.15f + 1.2f : -1.0f;
	if (!(0.0f <= eta))
		return;
	worldobj_train_set_delay(eta - lead);
	static int s_lastLog = -1;
	if (s_frames / 30 != s_lastLog) {
		s_lastLog = (int)(s_frames / 30);
		rlog("train trigger: crossing %.1f m ahead, the car there in %.2f s, the train's lead %.2f s (lane %d)",
		     (double)d, (double)eta, (double)lead, lane);
	}
	if (eta <= lead || d < 50.0f)
		worldobj_train_start();
}

// AICarController::Think's TrackPathManager::FindResetZone 0x80041394 on the car's coordinate and
// Car::MaybeResetToTrackPathZone 0x8002664c (as maybe_reset_to_zone does the player's): a
// RESET_TO_POINT zone puts the car on its point at 8 m/s (r13 - 0x7b08), blinking (ResetToPosition
// 0x800265b0); any other asks PleaseResetMeLater (opponent_reset after the move).
static void opponent_reset_zone(int i) {
	const TrackPathZone* z = tp_find_reset_zone(&s_tpc[i], s_direction);
	if (!z)
		return;
	CarSim* c = &s_oppSim[i];
	if (!(z->resetBelowZ == 0.0f || c->pos[2] < z->resetBelowZ))
		return;
	if (z->type != TPZ_RESET_TO_POINT) {
		rlog("AI car %d: reset zone -> PleaseResetMeLater", i);
		c->resetRequest = true;
		return;
	}
	const float at[3] = { z->resetPos[0], z->resetPos[1], 0.0f };
	carsim_reset(c, at, batan(z->resetDir[0], z->resetDir[1]), 8.0f, ground_probe, &s_big->oppProbe[i]);
	c->resetRequest = false;
	if (s_oppCollOn[i])
		coll_world_reset_car(&s_big->coll, i);
	s_blinkStart[i] = s_clock.timer;
	s_blinkLen[i] = 2.0f;
	ai_just_reset(&s_ai[i]);
	rlog("AI car %d: reset zone (to its point)", i);
}

// The AI racers' setup once the routes are ready: AIDriver::AIDriver 0x80067f78 per opponent
// (its car class's driving line, DriverInfo's skill, its place in the round robin), the
// start-line state (EnableStartLineState) until the GO.
static void opponents_ai_init(void) {
	memset(&s_aiWorld, 0, sizeof s_aiWorld);
	s_aiWorld.tick = AI_TICKS_PER_SECOND;  // PORT: a start tick of 0 reads as "not started"
	s_aiWorld.direction = s_direction;
	s_aiWorld.difficulty = s_difficulty;
	s_aiWorld.seed = 0x1234567u;  // PORT: World::Random's seed (the sequence differs, not its spread)
	if (tr_ready())
		traffic_choose_primary_spots(&s_aiWorld);  // the World ctor's TrafficTeleporter (0x8001e504)
	s_aiWorld.racing = true;
	s_aiWorld.drag = s_drag;
	s_aiWorld.trainEntity = 0x24cebc53u;  // bStringHash("XO_Train_EngineA_1b_3001")
	s_aiWorld.trainDatAtFrame = train_dat_at_frame;
	{
		const u16 sc = s_trackInfo ? (u16)(s_trackInfo[0xb8] | s_trackInfo[0xb9] << 8) : 0xffffu;
		s_aiWorld.shortcutSecs = sc == 0xffffu ? -1 : (int)sc;  // TrackInfo +0xb8
	}
	s_aiWorld.laps = s_race.params.laps;  // TheRaceParameters +0x30
	s_aiWorld.catchUp = s_catchUpOpt;
	s_aiWorld.pointToPoint = s_race.params.pointToPoint != 0;
	s_aiWorld.traffic = s_trafficOpt;
	s_aiWorld.numPlayers = s_race.params.numPlayers;
	s_aiWorld.trackLength = tp_manager()->length;
	s_aiWorld.playerWeight = 1.0f;  // RaceParameters::InitWithDefaults 0x80033128
	s_aiWorld.startPercent = s_race.startBoundary >= 0 ? s_race.boundary[(int)s_race.startBoundary] : 0.0f;
	// The AvoidableList in the cars' order: the player's car first (its collision body's box), then
	// each AI car's (ai_init registers it).
	int n = 0;
	s_playerAiOn = s_playerAiDriving = s_playerAiGo = false;
	if (s_simOn && s_dbgAutoDrive && !s_drag && tr_ready()) {
		// The test hook's AI driver registers the car's Avoidable as a racer's (no human's).
		const int skill = s_numCars > 1 && s_oppOn[1] ? s_oppSkill[1] : 0;
		ai_init(&s_playerAi, &s_aiWorld, &s_sim, s_sim.carClass, skill, n++, 0.0f);
		if (s_bodyOn)
			ai_set_bounding_box(&s_playerAi, s_body.bbMin, s_body.bbMax);
		s_playerAi.carNumber = 100;
		ai_set_start_line(&s_playerAi, true);
		s_playerAiOn = true;
		rlog("DebugAutoDrive: the player's car is driven by the AI (class %d, skill %d)", s_sim.carClass, skill);
	} else if (s_simOn) {
		ai_avoidable_init(&s_playerAv, &s_sim, NULL, AI_DRIVER_HUMAN, s_bodyOn ? s_body.bbMin : NULL,
		                  s_bodyOn ? s_body.bbMax : NULL, &s_tpc[0].dist);
		ai_world_add_avoidable(&s_aiWorld, &s_playerAv);
	}
	for (int i = 1; i < s_numCars && i < RACE_MAX_CARS; i++) {
		if (!s_oppOn[i] || !tr_ready())
			continue;
		if (s_netPuppet[i]) {  // #96c: another console's car, as the AI sees a human's
			ai_avoidable_init(&s_netAv[i], &s_oppSim[i], NULL, AI_DRIVER_HUMAN, s_oppCollOn[i] ? s_oppBody[i].bbMin : NULL,
			                  s_oppCollOn[i] ? s_oppBody[i].bbMax : NULL, &s_tpc[i].dist);
			ai_world_add_avoidable(&s_aiWorld, &s_netAv[i]);
			rlog("net car %d: a puppet (driver %d)", i, s_driver[i]);
			continue;
		}
		ai_init(&s_ai[i], &s_aiWorld, &s_oppSim[i], s_oppClass[i], s_oppSkill[i], n++, 0.0f);
		if (s_oppCollOn[i])
			ai_set_bounding_box(&s_ai[i], s_oppBody[i].bbMin, s_oppBody[i].bbMax);
		s_ai[i].carNumber = 100 + i;  // DriverInfo +0x01 (Car +0xa)
		ai_set_start_line(&s_ai[i], true);
		s_aiOn[i] = true;
		s_aiNanLogged[i] = false;
		rlog("AI car %d: init at %.1f %.1f %.1f, half width %.2f, track %.1f m, class %d skill %d, collision %s, "
		     "nitrous %.2f s", i, (double)s_oppSim[i].pos[0], (double)s_oppSim[i].pos[1], (double)s_oppSim[i].pos[2],
		     (double)s_ai[i].halfWidth, (double)s_ai[i].coord.dist, s_oppClass[i], s_oppSkill[i],
		     s_oppCollOn[i] ? "on" : "off", (double)s_oppSim[i].nosTime);
	}
	s_aiWorld.numRacers = n;
	// Race::SetInitialRoutesForAI 0x80037834 (Race::Init): each AI racer, in the race's order, on
	// its grid slot's route -- TrackInfo +0xa8 s16[direction x 4 + GetStartPositionIndex(start)]
	// (0x8003e494: start 3 -> 0, 1 -> 1, 2 -> 2, 4 -> 3).
	{
		bool first = true;
		for (int i = 1; i < s_numCars && i < RACE_MAX_CARS; i++) {
			if (!s_aiOn[i])
				continue;
			static const int k_index[5] = { 0, 1, 2, 0, 3 };
			const int sp = s_carStart[i] >= 1 && s_carStart[i] <= 4 ? k_index[s_carStart[i]] : 0;
			const int at = 0xa8 + 2 * (sp + (s_direction ? 4 : 0));
			const int route = s_trackInfo ? (int)(s16)(s_trackInfo[at] | s_trackInfo[at + 1] << 8) : -1;
			const int set = ai_set_initial_route(&s_ai[i], route, first);
			first = false;
			rlog("AI car %d: initial route %d (grid route %d, start %d)", i, set, route, s_carStart[i]);
		}
	}
	s_aiFrame = 0;
	rlog("AI: %d racers (difficulty info %s)", n, s_difficulty ? "found" : "missing");
}

// PORT: a log line per AI car (position, speed, route point, action, controls).
static bool car_finite(const CarSim* c) {
	for (int k = 0; k < 3; k++)
		if (!isfinite(c->pos[k]) || !isfinite(c->vel[k]) || !isfinite(c->L[k]))
			return false;
	for (int r = 0; r < 3; r++)
		for (int k = 0; k < 3; k++)
			if (!isfinite(c->R[r][k]))
				return false;
	return true;
}
static void ai_nan_check(int i, const char* where) {
	const CarSim* c = &s_oppSim[i];
	const AiCar* a = &s_ai[i];
	if (s_aiNanLogged[i])
		return;
	const AiPid* tp = &a->pd.throttlePid;
	const bool ctl = isfinite(c->drvThr) && isfinite(c->drvBrake) && isfinite(c->drvEBrake) &&
	                 isfinite(a->pd.desired) && isfinite(tp->p) && isfinite(tp->integ.sum) &&
	                 isfinite(tp->deriv.avg) && isfinite(tp->dt.sum) && isfinite(a->pd.throttle) &&
	                 isfinite(a->pd.brake);
	if (car_finite(c) && ctl)
		return;
	s_aiNanLogged[i] = true;
	rlog("AI car %d: non-finite %s, frame %d, stage %d: pos %.2f %.2f %.2f vel %.2f %.2f %.2f L %.2f %.2f %.2f "
	     "R00 %.2f, thr %.2f brk %.2f eb %.2f steer %u gear %d, pd thr %.2f brk %.2f steer %d, wheels %d, "
	     "coord %.1f, hold %d, raceState %d",
	     i, where, s_aiFrame, s_race.stage, (double)c->pos[0], (double)c->pos[1], (double)c->pos[2],
	     (double)c->vel[0], (double)c->vel[1], (double)c->vel[2], (double)c->L[0], (double)c->L[1],
	     (double)c->L[2], (double)c->R[0][0], (double)c->drvThr, (double)c->drvBrake, (double)c->drvEBrake,
	     (unsigned)c->steerU16, c->drvDesired, (double)a->pd.throttle, (double)a->pd.brake, a->pd.steer,
	     c->wheelsDown, (double)a->coord.dist, c->hold, c->raceState);
	rlog("  desired %.2f time %.2f, tpid p %.3f integ %.3f/%d dt %.4f/%d deriv %.3f, route %d point %d, "
	     "action %d have %d, speed %.3f fwd %.3f, startLine %d jstop %d, signpost %d, skill %d, boost %.2f",
	     (double)a->pd.desired, (double)a->pd.desiredTime, (double)tp->p, (double)tp->integ.sum, tp->integ.count,
	     (double)tp->dt.sum, tp->dt.count, (double)tp->deriv.avg, a->loc.route ? a->loc.route->number : -1,
	     ai_route_point(a), a->action.type, a->haveAction, (double)c->speed, (double)c->fwd, a->pd.startLine,
	     a->pd.jstop, a->signpostChosen, a->skill, (double)a->boost);
}

static void opponents_log(void) {
	for (int i = 1; i < s_numCars && i < RACE_MAX_CARS; i++) {
		if (!s_aiOn[i])
			continue;
		const AiCar* a = &s_ai[i];
		const CarSim* c = &s_oppSim[i];
		rlog("AI car %d: %.1f %.1f %.1f, %.1f mph, gear %d, wheels %d, route %d point %d, action %d, lat %.2f, "
		     "thr %.2f brk %.2f, track %.1f m, contacts resolved %d, boost %.3f (car %.3f, dist %.3f pos %.3f speed %.3f, rank %d vs %d, ratio %.2f)",
		     i, (double)c->pos[0], (double)c->pos[1], (double)c->pos[2], (double)(c->speed * 2.23694f),
		     carsim_gear(c), c->wheelsDown, a->loc.route ? a->loc.route->number : -1, ai_route_point(a),
		     a->action.type, (double)ai_lateral_error(a), (double)a->pd.throttle, (double)a->pd.brake,
		     (double)a->coord.dist, s_oppCollOn[i] ? s_big->coll.car[i].total.resolutions : -1, (double)a->boost,
		     (double)a->carBoost, (double)a->boostDist, (double)a->boostPos, (double)a->boostSpeed, a->rank, s_aiWorld.playerRank, (double)s_aiWorld.playerSpeedRatio);
	}
}

// ---- traffic (TASKS.md #62: traffic.c, docs/retail_traffic.md) ---------------------------------
//
// AddTrafficCars 0x800c1ad0 (opponents.c) picked the cars and main.c built their models
// (racescene_set_traffic_cars). Each gets its Car as the race makes a traffic car:
// - Its CarPhysicsInfo: RideInfo::RebuildPhysicsInfo 0x8018a974 (ri_build_cpi) of its car type
//   with an all-zero PhysicsUpgradeSpecification. AddTrafficCars' RideInfo ctor (inlined at
//   0x800c1bbc) zeroes UpgradeLevel[11] and JunkmanPart[11]. Init 0x80188e54, SetStockParts
//   0x80189034 and SetRandomPaint 0x80189fd0 write no spec word, and the DriverInfo ctor 0x8018c41c
//   copies the ride (RideInfo::operator= 0x8025e4c0). ri_set_defaults(gb, len, cfg, type, 0) leaves
//   the same all-zero spec at cfg +0x2e0, so a traffic car's physics are its car type's stock car's.
// - Its CarCollisionBody (COLL_DRIVER_TRAFFIC: the polytope is shared, not cloned): car slot
//   RACE_MAX_CARS + i of the CollWorld.
// - Its TrafficController and TrafficTeleporter::PlaceNewCar (traffic_add_car).
// World::DoTimestep 0x8001f600 runs AvoidableUpdate, then TrafficTeleporter::DoTimestep (0x8001f7cc),
// then every car's Think (the racers', the traffic's, the players') and Drive, then the moves, the
// collisions and FinishMovement. So: traffic_pre after AvoidableUpdate, traffic_think_all after
// the racers' ai_step, traffic_steps in the CollWorld step, then traffic_post. A TrafficMover car
// moves by traffic_move and goes to the car physics (traffic_to_physics) on its first contact.
// NFSUG-3DS: a car with no spot yet (traffic_movement NONE: parked, collisions off) is not drawn.
// Retail never makes such a car, and whether it draws a disabled one (Car +0x4b0 = 0) is not
// checked. Not added: a HUD map marker for traffic (racescene_map_car covers the racers).
static const CarBuild* s_trafficBuild[TRAFFIC_MAX];
static int s_numTrafficBuild;
static int s_numTraffic;                // s_big->tcar[0 .. s_numTraffic - 1], traffic.c's list order
static CarRender* s_tCar[TRAFFIC_MAX];  // its model (NULL: none built)
static float s_tRot[TRAFFIC_MAX][3][3];
static float s_tOrigin[TRAFFIC_MAX][3];
static float s_tGround[TRAFFIC_MAX];
static float s_tOdo[TRAFFIC_MAX];
static int s_tType[TRAFFIC_MAX];  // CarTypeInfo +0xc50 (the traffic sounds)
static CollCarBody s_tBody[TRAFFIC_MAX];
static bool s_tBodyOn[TRAFFIC_MAX], s_tCollOn[TRAFFIC_MAX];
static u8* s_tCvBuf[TRAFFIC_MAX];
static bool s_tNanLogged[TRAFFIC_MAX];
static int s_trafficGoSeen;  // s_race.trafficGo when traffic_pre last looked

// The players and the other cars as the TrafficTeleporter reads them (World +0x2c0, the Players'
// cars; the World's car list), current before each DoTimestep.
static void traffic_fill_players(void) {
	TrafficWorld* t = &s_big->traffic;
	t->numPlayers = 0;
	if (s_simOn) {
		TrafficPlayer* p = &t->player[0];
		p->sim = &s_sim;
		p->coord = &s_tpc[0];  // Car +0x7d8
		p->route = s_routeOn ? tr_location_route(&s_route) : NULL;  // Car::GetRoute(false)
		p->point = s_routeOn ? tr_location_point(&s_route) : NULL;
		p->direction = s_direction;
		if (s_routeOn) {  // RealController vtable +0x8c: GetDirectionWithRespectToTrack 0x801afae4
			TrackRouteCar rc;
			fill_route_car(&rc);
			p->direction = tr_location_direction(&rc);
		}
		p->wrongWay = s_wrongWay;  // Player +0x48c
		p->index = 0;              // Player +0x10
		p->line = s_drag ? s_dragLane : -1;  // the DragController's lane (vtable +0x44), 11..16
		t->numPlayers = 1;
	}
	t->numOthers = 0;
	for (int i = 1; i < s_numCars && i < RACE_MAX_CARS && t->numOthers < TRAFFIC_OTHERS; i++) {
		if (!s_oppOn[i])
			continue;
		t->other[t->numOthers].dist = &s_tpc[i].dist;  // Car +0x7ec
		t->other[t->numOthers].pos = s_oppSim[i].pos;  // Car +0x5c
		t->other[t->numOthers].active = true;          // Car +0x4b0
		t->other[t->numOthers].poofed = &s_poofed[i];  // +0x890
		t->numOthers++;
	}
}

// What the renderer reads off traffic car i. PORT: the shadow's ground comes through the wheels'
// TopologyCoordinate (the racers have a second one; 14 KB a car saved).
static void traffic_read_pose(int i) {
	const CarSim* c = &s_big->tsim[i];
	carsim_target(c, s_tOrigin[i]);
	carsim_rotation(c, s_tRot[i]);
	float p[3];
	carsim_position(c, p);
	bool hit = false;
	const float gz = trackworld_elevation(&s_big->tProbe[i], p, NULL, NULL, &hit);
	s_tGround[i] = hit ? gz : p[2] - carsim_rest_height(c);
}

// Once, after opponents_ai_init (the AvoidableList: the player, the racers, then the traffic).
static void traffic_load(const QrRaceEvent* ev) {
	s_numTraffic = 0;
	const int want = ev->numTraffic < TRAFFIC_MAX ? ev->numTraffic : TRAFFIC_MAX;
	if (want <= 0 || !tr_ready()) {
		rlog("traffic: none (%s)", want <= 0 ? "no traffic cars" : "no track routes");
		return;
	}
	TrafficWorld* t = &s_big->traffic;
	// TheRaceParameters +0xc, +0x10 (the traffic option), +0x14 (0.5: InitWithDefaults 0x80033128,
	// DAT_8026ad64; SetupCircuit 0x800c2d84 stores DAT_80275b44 at 0x800c2e1c), the drag race and
	// +0x124 (the AI skill).
	traffic_init(t, &s_aiWorld, &s_race, s_trackInfo, s_direction, ev->traffic, 0.5f, s_drag, ev->aiSkill);
	t->log = car_log;
	traffic_fill_players();
	for (int k = 0; k < want; k++) {
		const QrTraffic* q = &ev->trafficCars[k];
		if (!q->cti)
			continue;
		const int i = s_numTraffic;
		CarSim* c = &s_big->tsim[i];
		static u8 cpi[0x2b0];
		static const u8 spec[RI_SPEC_SIZE];  // all zero (above)
		s8 cls = 0;
		ri_build_cpi(q->cti, spec, cpi, &cls);
		carsim_init(c, cpi, q->cti);
		carsim_set_car_class(c, cls);
		topo_coord_init(&s_big->tProbe[i]);
		// CarCollisionBody::__ct 0x80071FE4: the car's volumes (its BODY part's CV), else the stock box.
		const CarBuild* car = k < s_numTrafficBuild ? s_trafficBuild[k] : NULL;
		if (car && car->cv.data && car->cv.len && !s_tCvBuf[i]) {
			s_tCvBuf[i] = (u8*)malloc(car->cv.len);
			if (s_tCvBuf[i]) {
				memcpy(s_tCvBuf[i], car->cv.data, car->cv.len);
				coll_load(s_tCvBuf[i], car->cv.len);
			}
		}
		const CarPart* ride[CP_NUM_SLOTS];
		memcpy(ride, q->parts, sizeof(ride));
		u8 en[CP_NUM_SLOTS];
		cp_update_parts_enabled((const char*)q->cti, cp_hash((const char*)q->cti), ride, NULL, en);
		float cog[3];
		memcpy(cog, cpi, sizeof(cog));  // CarPhysicsInfo +0x00
		s_tBodyOn[i] = coll_car_body_init(&s_tBody[i], coll_cv_hash(q->cti, (const CarPart* const*)ride, en),
			coll_default_cv_hash(q->cti), cog, COLL_DRIVER_TRAFFIC);
		s_tCollOn[i] = s_tBodyOn[i] && coll_world_set_car(&s_big->coll, RACE_MAX_CARS + i, &s_tBody[i]);
		s_tCar[i] = car ? carrender_create(car, car_log) : NULL;
		TrafficCar* tc = &s_big->tcar[i];
		traffic_add_car(t, tc, c, cls, q->number, 0.0f, s_tCollOn[i] ? s_tBody[i].bbMin : NULL,
			s_tCollOn[i] ? s_tBody[i].bbMax : NULL, ground_probe, &s_big->tProbe[i]);
		traffic_take_teleported(tc);  // the load's placement: the CollWorld is fresh
		s_tNanLogged[i] = false;
		s_numTraffic++;
		traffic_read_pose(i);
		s_tOdo[i] = carsim_odometer(c);
		s_tType[i] = (int)(q->cti[0xc50] | q->cti[0xc51] << 8 | q->cti[0xc52] << 16 | (u32)q->cti[0xc53] << 24);
		rlog("traffic car %d (%s): class %d, collision %s, model %s", q->number, q->car, cls,
			s_tCollOn[i] ? "on" : "off", s_tCar[i] ? "built" : "none");
	}
	s_aiWorld.numTraffic = t->numCars;
	s_trafficGoSeen = s_race.trafficGo;
	rlog("traffic: %d car(s), density %d, %s, %d CrossTrafficEmitters -- PlaceNewCar placed %d (%d ambient), "
		"%d wait for the teleporter", t->numCars, ev->traffic, s_drag ? "drag track" : "race track",
		tr_manager()->numEmitters, t->placedAtLoad, t->ambientPlaced, t->notPlacedAtLoad);
}

// World::DoTimestep after AvoidableUpdate: TrafficTeleporter::DoTimestep. A teleported car's
// collision state goes (as an AI car's reset drops its witnesses).
static void traffic_pre(float dt) {
	if (!s_numTraffic)
		return;
	// SetRaceStage(3 / 4)'s pass over the traffic cars, at the step after the stage changed (PORT).
	if (s_trafficGoSeen != s_race.trafficGo) {
		s_trafficGoSeen = s_race.trafficGo;
		traffic_set_race_stage(&s_big->traffic);
		rlog("traffic: race stage %d -- the traffic cars active, on the TrafficMover", s_race.stage);
	}
	traffic_fill_players();
	traffic_step_teleporter(&s_big->traffic, dt);
	for (int i = 0; i < s_numTraffic; i++) {
		TrafficCar* tc = &s_big->tcar[i];
		if (!traffic_take_teleported(tc))
			continue;
		if (s_tCollOn[i])
			coll_world_reset_car(&s_big->coll, RACE_MAX_CARS + i);
		s_tOdo[i] = carsim_odometer(tc->sim);
	}
}

// Each traffic car's Car::Think + Drive (after the racers': World +0x1c.., then +0x24..), with
// CheckForMajorCollisions' inputs from the last step.
static void traffic_think_all(float dt) {
	const u64 t0 = svcGetSystemTick();
	for (int i = 0; i < s_numTraffic; i++) {
		TrafficCar* tc = &s_big->tcar[i];
		int n = 0;
		float j = 0.0f;
		if (s_tCollOn[i])
			coll_world_car_collisions(&s_big->coll, RACE_MAX_CARS + i, &n, &j);
		traffic_set_collisions(tc, n, j);
		traffic_think(&s_big->traffic, tc, dt);
	}
	s_prof.sim += svcGetSystemTick() - t0;
}

static void cw_traffic_move(void* ctx, float dt) {  // CarCollisionBody::Move's Car::Move: TrafficMover::Move
	traffic_move((TrafficCar*)ctx, dt);
}

static void cw_traffic_to_physics(void* ctx) {  // Contact::Resolve's SetToPhysicsMode
	TrafficCar* tc = (TrafficCar*)ctx;
	if (traffic_movement(tc) == TRAFFIC_MOVE_KINEMATIC) {
		// PORT diagnostic: the nearest car along the track (the player is car 0) when a contact hands
		// a traffic car to the car physics.
		const float d = tc->ai.coord.dist;
		int near = -1;
		float best = 1e9f;
		for (int i = 0; i < s_numCars && i < RACE_MAX_CARS; i++) {
			const float c = fabsf(tp_compare_distances(d, s_tpc[i].dist));
			if (c < best) {
				best = c;
				near = i;
			}
		}
		for (int i = 0; i < s_numTraffic; i++) {
			const TrafficCar* o = &s_big->tcar[i];
			if (o == tc || !o->placed)
				continue;
			const float c = fabsf(tp_compare_distances(d, o->ai.coord.dist));
			if (c < best) {
				best = c;
				near = 100 + i;
			}
		}
		rlog("traffic: car %d to the car physics at %.0f m, frame %d -- nearest %s %d, %.1f m along", tc->index,
			(double)d, s_aiFrame, near >= 100 ? "traffic car" : "racer", near >= 100 ? near - 100 : near,
			(double)best);
	}
	traffic_to_physics(tc);
}

// The traffic cars' part of the CollWorld step: by Car +0x28's mover (traffic_movement).
static void traffic_steps(CwCarStep st[CW_MAX_CARS]) {
	for (int i = 0; i < s_numTraffic; i++) {
		TrafficCar* tc = &s_big->tcar[i];
		CwCarStep* s = &st[RACE_MAX_CARS + i];
		const int mv = traffic_movement(tc);
		if (mv == TRAFFIC_MOVE_NONE)
			continue;  // NullMover: it stays put, collisions off
		s->sim = tc->sim;
		s->in = NULL;  // the PsychoDriver set the controls (no RealDriver)
		s->probe = ground_probe;
		s->user = &s_big->tProbe[i];
		if (mv == TRAFFIC_MOVE_KINEMATIC) {
			s->move = cw_traffic_move;
			s->toPhysics = cw_traffic_to_physics;
			s->ctx = tc;
		}
	}
}

// After the step: the poses and the wheels' roll; a first non-finite state is logged.
static void traffic_post(void) {
	for (int i = 0; i < s_numTraffic; i++) {
		CarSim* c = &s_big->tsim[i];
		if (!s_tNanLogged[i] && !car_finite(c)) {
			s_tNanLogged[i] = true;
			rlog("traffic car %d: non-finite state, frame %d, mover %d", i, s_aiFrame,
				traffic_movement(&s_big->tcar[i]));
		}
		traffic_read_pose(i);
		const float odo = carsim_odometer(c);
		if (s_tCar[i])
			carrender_roll(s_tCar[i], odo - s_tOdo[i]);
		s_tOdo[i] = odo;
	}
}

// PORT: every 300 frames, with the AI's lines.
static void traffic_log(void) {
	if (!s_numTraffic)
		return;
	const TrafficWorld* t = &s_big->traffic;
	int kin = 0, phys = 0, none = 0;
	for (int i = 0; i < s_numTraffic; i++) {
		const int mv = traffic_movement(&s_big->tcar[i]);
		kin += mv == TRAFFIC_MOVE_KINEMATIC;
		phys += mv == TRAFFIC_MOVE_PHYSICS;
		none += mv == TRAFFIC_MOVE_NONE;
	}
	rlog("traffic: %d TrafficMover, %d physics, %d parked; teleporter %d rounds, %d teleports (%d ambient), "
		"%d failed", kin, phys, none, t->rounds, t->teleports, t->ambientTeleports, t->failures);
	// Each car's mover (K TrafficMover, P PhysicsMover / MellowMover, - NullMover) and mph.
	char line[160];
	int n = 0;
	for (int i = 0; i < s_numTraffic && n < (int)sizeof(line) - 16; i++) {
		const int mv = traffic_movement(&s_big->tcar[i]);
		n += snprintf(line + n, sizeof(line) - (size_t)n, " %d:%c%.0f", i,
			mv == TRAFFIC_MOVE_KINEMATIC ? 'K' : mv == TRAFFIC_MOVE_PHYSICS ? 'P' : '-',
			(double)(s_big->tsim[i].speed * 2.23694f));
	}
	rlog("traffic: cars%s", line);
	// MaybeHonkAndOrBlinkHeadlights' bursts at the player, and the cars honking / flashing now.
	{
		int bursts = 0, horn = 0, lights = 0;
		for (int i = 0; i < s_numTraffic; i++) {
			const AiCar* ai = &s_big->tcar[i].ai;
			bursts += ai->hbCount;
			horn += ai->hornOn;
			lights += ai->brightLights;
		}
		rlog("traffic: %d honk / flash burst(s) at the player; now %d horn(s), %d flashing", bursts, horn, lights);
	}
	// The traffic intersections: each one's baton and incoming cars; the cars obeying one.
	if (tint_count() > 0) {
		int obey = 0, stopped = 0;
		for (int i = 0; i < s_numTraffic; i++) {
			const AiAction* x = &s_big->tcar[i].ai.action;
			if (s_big->tcar[i].ai.haveAction && x->type == AI_ACTION_OBEY_INTERSECTIONS) {
				obey++;
				stopped += x->oiStopped;
			}
		}
		n = 0;
		for (int k = 0; k < tint_count() && n < (int)sizeof(line) - 24; k++) {
			const TrafficIntersection* ti = tint_get(k);
			int inc = 0;
			for (int c = 0; c < TI_MAX_CARS; c++)
				inc += ti->in[c].on != 0;
			n += snprintf(line + n, sizeof(line) - (size_t)n, " %d:b%d/%d", k, (int)ti->baton, inc);
		}
		rlog("traffic: %d intersection(s), %d car(s) obeying one (%d stopped):%s", tint_count(), obey, stopped, line);
	}
}

// elSetupLights for a model at `pos` in this pass's view (s_lightBasis: the camera's right, down,
// forward for the ShaperLightsIG rig) with the track's lights that reach it (tracklights.c).
static float s_lightBasis[3][3];
static const Model3DLight* light_at(const float pos[3], Model3DLight* buf) {
	Model3DPointLight pts[MODEL3D_MAX_POINT_LIGHTS];
	const int n = tracklights_query(pos, pts);
	model3d_light_ig(buf, s_lightBasis[0], s_lightBasis[1], s_lightBasis[2], pts, n);
	return buf;
}

static void light_basis(const float r[3], const float dn[3], const float f[3]) {
	memcpy(s_lightBasis[0], r, sizeof(float) * 3);
	memcpy(s_lightBasis[1], dn, sizeof(float) * 3);
	memcpy(s_lightBasis[2], f, sizeof(float) * 3);
}

static void traffic_draw(const C3D_Mtx* vp, float H, const float eye[3], const float fwd[3]) {
	for (int i = 0; i < s_numTraffic; i++) {
		const TrafficCar* tc = &s_big->tcar[i];
		if (!s_tCar[i] || !tc->placed || traffic_movement(tc) == TRAFFIC_MOVE_NONE)
			continue;
		carrender_pick_lod(s_tCar[i], H, eye, fwd, s_tOrigin[i]);
		Model3DLight cl;
		carrender_draw(s_tCar[i], vp, (const float (*)[3])s_tRot[i], s_tOrigin[i], s_tGround[i], eye,
			light_at(s_tOrigin[i], &cl), NULL, s_seconds);
	}
}

static void traffic_free(void) {
	for (int i = 0; i < TRAFFIC_MAX; i++) {
		if (s_tBodyOn[i])
			coll_car_body_free(&s_tBody[i]);
		s_tBodyOn[i] = s_tCollOn[i] = false;
		if (s_tCvBuf[i]) {
			coll_unload(s_tCvBuf[i]);
			free(s_tCvBuf[i]);
			s_tCvBuf[i] = NULL;
		}
		carrender_free(s_tCar[i]);
		s_tCar[i] = NULL;
	}
	s_numTraffic = 0;
}

// The opponents' half of Car::Move before the move: the AI's Think and PsychoDriver::Drive set
// the controls (ai_step). cars_step then moves them (the PhysicsMover without RealDriver::Drive)
// and opponents_post reads off what the race and the renderer need. False: no step this frame.
// Player::UpdateGameState 0x80031370..0x800314e4: every second the player's speed over its route
// point's line speed for its car class (GetSpeedRatio 0x80031bd4 reads the mean).
static void player_speed_ratio_update(float dt) {
	s_speedRatioTimer -= (int)(dt * 4000.0f);
	if (s_speedRatioTimer >= 0)
		return;
	const TrackRoute* route = s_routeOn ? tr_location_route(&s_route) : NULL;  // Car::GetRoute(true)
	if (route && s_simOn) {
		const TrackRoutePoint* pt = tr_location_point(&s_route);  // GetRoutePoint(true)
		const int cls = s_carClass;
		float v = 1.0f;  // DAT_8026ac10
		if (pt && (route->lineInfo[cls].unk30[0] || route->lineInfo[cls].unk30[1])) {
			const float line = (float)pt->lineSpeed[cls];  // +0x6a + class
			if (line > 0.0f)
				v = s_sim.speed / line;  // Car +0x3d0
			else
				v = s_sim.speed < 0.01f ? 0.0f : 1.0f;  // DAT_8026ac18
		}
		ai_average_record(&s_speedRatio, v);
	}
	s_speedRatioTimer = 4000;  // 0xfa0
}

// The Avoidable of CollWorld car slot `slot` (0 the player, 1.. the AI racers, RACE_MAX_CARS + i
// traffic car i), NULL for none.
static const AiAvoidable* slot_avoidable(int slot) {
	if (slot == 0)
		return s_simOn ? &s_playerAv : NULL;
	if (slot > 0 && slot < RACE_MAX_CARS)
		return s_oppCollOn[slot] ? &s_ai[slot].self : NULL;
	const int t = slot - RACE_MAX_CARS;
	if (t >= 0 && t < TRAFFIC_MAX)
		return s_tCollOn[t] ? &s_big->tcar[t].ai.self : NULL;
	return NULL;
}

// The racer's Collisions for AIActionGetUnstuck, each classified as AIAction::
// GetCollisionClassification 0x8004fdac: the last contact point in car space (CarState::WorldToCar
// 0x8006c228: the offset from the car with z 0, on the forward and left rows) against the body's
// car-space box (GetCarSpaceBoundingBox: CollisionBody +0xe4 / +0xf4) x 0.95 (0x8026d1ac): with
// x strictly inside the box's [1] range, 0 when y > 0 else 1; outside it, 3 when x > 0 else 2.
// (Retail compares the forward coordinate with the box's second axis; kept.)
static void ai_collisions(AiCar* a, int slot, const CarSim* c, const CollCarBody* b) {
	CwCarColl cc[AI_MAX_COLL];
	a->nColl = b ? coll_world_car_collision_list(&s_big->coll, slot, cc, AI_MAX_COLL) : 0;
	for (int i = 0; i < a->nColl; i++) {
		const float dx = cc[i].point[0] - c->pos[0], dy = cc[i].point[1] - c->pos[1];
		const float px = dx * c->R[0][0] + dy * c->R[0][1];
		const float py = dx * c->R[1][0] + dy * c->R[1][1];
		int cls;
		if (px < b->bbMax[1] * 0.95f && px > b->bbMin[1] * 0.95f)
			cls = py > 0.0f ? 0 : 1;
		else
			cls = px > 0.0f ? 3 : 2;
		a->collAge[i] = cc[i].age;
		a->collClass[i] = cls;
	}
}

// The car's Collisions with other cars from the last step (IJustGotHit's
// GetMostImportantNearbyCollidingAvoidable).
static void opponent_hits(AiCar* a, int slot) {
	int other[AI_MAX_HITS];
	float j[AI_MAX_HITS];
	const int n = s_oppCollOn[slot] ? coll_world_car_hits(&s_big->coll, slot, other, j, AI_MAX_HITS) : 0;
	a->numHits = 0;
	for (int k = 0; k < n; k++) {
		const AiAvoidable* av = slot_avoidable(other[k]);
		if (!av)
			continue;
		a->hitAv[a->numHits] = av;
		a->hitImpulse[a->numHits] = j[k];
		a->numHits++;
	}
}

static bool opponents_pre(float dt) {
	// PORT: the frame time comes from osGetTime's milliseconds, so two frames can land in the same
	// one; retail's World timer never steps 0. A 0 step would put 0 / 0 into the PsychoDriver's
	// PID derivatives (PidError::Record divides by dt) and NaN the AI cars at the GO.
	if (!(dt > 0.0f))
		return false;
	const int stage = s_race.stage;
	ai_world_tick(&s_aiWorld, dt);
	s_aiFrame++;
	static int s_aiLogFrame;
	if (s_aiWorld.canStart && (++s_aiLogFrame == 30 || s_aiLogFrame == 90 || s_aiLogFrame == 180 || s_aiLogFrame % 900 == 0))
		opponents_log();  // PORT: 0.5, 1.5 and 3 s after the GO, then every 15 s
	if (!s_aiWorld.canStart && stage >= RACE_STAGE_RACING) {
		s_aiLogFrame = 0;
		// Race::CanAICarsStartDriving 0x80037524: the GO.
		s_aiWorld.canStart = true;
		s_aiWorld.raceStartTick = s_aiWorld.tick;
		for (int i = 1; i < s_numCars && i < RACE_MAX_CARS; i++)
			if (s_aiOn[i])
				ai_set_start_line(&s_ai[i], false);
	}
	if (stage >= RACE_STAGE_RACING)
		player_speed_ratio_update(dt);
	s_aiWorld.raceTime = (uint32_t)s_race.raceTime;  // Race +0x14
	s_aiWorld.secsToGo = race_seconds_until_go(&s_race);
	s_aiWorld.havePlayer = false;
	for (int k = 0; k < s_race.numCars; k++)
		if (s_race.cars[k].car == 0) {
			s_aiWorld.havePlayer = true;
			s_aiWorld.playerProgress = s_race.cars[k].progress;
			s_aiWorld.playerRank = s_race.cars[k].rank;
		}
	s_aiWorld.playerSpeed = s_simOn ? s_sim.speed : 0.0f;
	s_aiWorld.playerSpeedRatio = s_speedRatio.avg;
	ai_avoidables_update(&s_aiWorld);  // World::DoTimestep's AvoidableUpdate, before the cars move
	traffic_pre(dt);                   // TrafficTeleporter::DoTimestep
	for (int i = 1; i < s_numCars && i < RACE_MAX_CARS; i++) {
		if (!s_oppOn[i])
			continue;
		CarSim* c = &s_oppSim[i];
		carsim_set_race_state(c, stage);
		carsim_set_hold(c, stage < RACE_STAGE_RACING || s_endOn);
		carsim_set_idle(c, stage < RACE_STAGE_COUNTDOWN || s_endOn);  // SetMovementMode(0) in a NIS
		carsim_set_blinking(c, car_is_blinking(i));
		const u64 t0 = svcGetSystemTick();
		if (s_aiOn[i]) {
			AiCar* a = &s_ai[i];
			const float dx = c->pos[0] - s_in[0].pos[0], dy = c->pos[1] - s_in[0].pos[1], dz = c->pos[2] - s_in[0].pos[2];
			a->closestPlayer = sqrtf(dx * dx + dy * dy + dz * dz);  // World::GetDistanceToClosestPlayer
			if (!s_aiDone[i])
				for (int k = 0; k < s_race.numCars; k++)
					if (s_race.cars[k].car == i && s_race.cars[k].finishReason != 0) {
						s_aiDone[i] = true;
						ai_finish(a);  // RacingCar +0x10 set (FinishCar)
						rlog("AI car %d finished -- EndOfRace", i);
					}
			for (int k = 0; k < s_race.numCars; k++)
				if (s_race.cars[k].car == i) {
					a->lapsDone = s_race.cars[k].lapsDone;  // Car +0x1c +9
					a->progress = s_race.cars[k].progress;  // +0x14
					a->rank = s_race.cars[k].rank;          // +0x0a
				}
			// The Collisions of the car's body from the last step (ShortTermCanUseNitrousRightNow).
			a->wallContact = s_oppCollOn[i] && coll_world_car_touches_wall(&s_big->coll, i);
			a->wallHit = s_oppCollOn[i] && coll_world_car_hit_wall(&s_big->coll, i, 0.2f, 10.0f);
			ai_collisions(a, i, c, s_oppCollOn[i] ? &s_oppBody[i] : NULL);
			opponent_hits(a, i);
			int nosTotal, nosLeft, nosStart, nosNow;
			carsim_nitrous_timers(c, &nosTotal, &nosLeft, &nosStart, &nosNow);
			const bool nosWas = nosStart != 0 && nosStart != 0x7fffffff;
			ai_nan_check(i, "before the AI step");
			a->zoneCheck = false;
			ai_step(a, dt);
			ai_nan_check(i, "after ai_step");
			if (a->zoneCheck)
				opponent_reset_zone(i);
			carsim_set_boost(c, a->carBoost);  // Car +0x400 (PhysicsMover::SetBoost at the move)
			carsim_nitrous_timers(c, &nosTotal, &nosLeft, &nosStart, &nosNow);
			const bool nosIs = nosStart != 0 && nosStart != 0x7fffffff;
			if (nosIs != nosWas)  // PORT: the AI's burns, for the log
				rlog("AI car %d: nitrous %s, %.1f mph, gear %d, %.2f s left, lap %d, track %.1f m", i,
				     nosIs ? "on" : "off", (double)(c->speed * 2.23694f), carsim_gear(c),
				     (double)nosLeft * 0.00025, a->lapsDone, (double)a->coord.dist);
			if (a->haveAction && a->action.type != a->lastLoggedAction) {  // PORT: the AI's decisions
				rlog("AI car %d: action %s -> %s, %.1f mph, track %.1f m (player %.1f m)", i,
				     a->lastLoggedAction < 0 ? "none" : ai_action_name(a->lastLoggedAction),
				     ai_action_name(a->action.type), (double)(c->speed * 2.23694f), (double)a->coord.dist,
				     (double)s_tpc[0].dist);
				a->lastLoggedAction = a->action.type;
			}
		}
		s_prof.sim += svcGetSystemTick() - t0;
	}
	traffic_think_all(dt);  // the traffic cars' Think + Drive, after the racers'
	return true;
}

// CarDamage::ApplyDamage 0x8019d1c8's effects for racer i: each item whose level changed and is
// not 0 triggers its CarEffect (the table's +0x1c: CARFX_BREAK_*, the radiator DAM_RADIATOR) at
// BreakableCarDamageIntensities 0x802c5900[level] (0, 0.1, 0.4, 1), param 0. EAXSound::PlayGlass
// (level 1) is empty in retail, and so is the environment-map switch (+0x18,
// BodyDamage::SetEnvironmentMapping 0x8019cbb4). UpdateCarReplacementTextures 0x801709e4 then gives each window
// (items 8..13) its DamagedWindowHashes / DamagedWindow2Hashes texture for its level: 0 its own
// WINDOW / WINDOW2, 1..3 WINDOW_DAMAGE0..2 / WINDOW2_DAMAGE0..2.
static void damage_apply(int i) {
	static const u8 k_fx[CARDMG_ITEMS] = { 14, 15, 16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28, 6 };
	static const float k_in[4] = { 0.0f, 0.1f, 0.4f, 1.0f };
	if (i < 0 || i >= RACE_MAX_CARS || !s_dmgOn[i])
		return;
	int lv[CARDMG_ITEMS];
	const uint32_t ch = cardamage_apply(&s_dmg[i], lv);
	for (int k = 0; k < CARDMG_ITEMS; k++)
		if ((ch >> k & 1) && lv[k])
			particles_car_effect(i, k_fx[k], k_in[lv[k]], 0, NULL);
	static const char* const k_winName[2][3] = {
		{ "WINDOW_DAMAGE0", "WINDOW_DAMAGE1", "WINDOW_DAMAGE2" },
		{ "WINDOW2_DAMAGE0", "WINDOW2_DAMAGE1", "WINDOW2_DAMAGE2" },
	};
	int swapped = 0, missing = 0;
	for (int w = 0; w < 6; w++) {
		const int k = CARDMG_WINDOW_FRONT + w;
		if (!(ch >> k & 1))
			continue;
		for (int g = 0; g < 2; g++) {
			const C3D_Tex* t = lv[k] ? model3d_texture(s_winTex, cp_hash(k_winName[g][lv[k] - 1])) : NULL;
			const int nb = carrender_set_window(s_car[i], 1 + 6 * g + w, t);
			swapped += nb;
			missing += nb && lv[k] && !t;
		}
	}
	if (swapped)
		rlog("damage: car %d's windows retextured (%d batches%s)", i, swapped,
		     missing ? ", some damaged textures not loaded" : "");
	if (ch)
		rlog("damage: car %d's breakables 0x%08lx (changed 0x%04lx), damage %.2f", i,
		     (unsigned long)s_dmg[i].items, (unsigned long)ch, (double)cardamage_visible_total(&s_dmg[i]));
}

// CollWorld's damageHook: CarCollisionBody::AddDamage 0x80072828 puts the contact in the car's
// frame (the RigidBody's transposed orientation) and adds |J| x 0.013 there; AddDamage ends with
// ApplyDamage.
static void damage_hook(void* ctx, int slot, float impulse, const float r[3]) {
	(void)ctx;
	if (slot < 0 || slot >= RACE_MAX_CARS || !s_dmgOn[slot] || !s_big->coll.car[slot].sim)
		return;
	float R[3][3];
	carsim_rotation(s_big->coll.car[slot].sim, R);
	float l[3];
	for (int k = 0; k < 3; k++)
		l[k] = R[k][0] * r[0] + R[k][1] * r[1] + R[k][2] * r[2];
	const int was = (int)(cardamage_visible_total(&s_dmg[slot]) * 10.0f);
	cardamage_add(&s_dmg[slot], l, impulse);
	const int now = (int)(cardamage_visible_total(&s_dmg[slot]) * 10.0f);
	if (now != was)
		rlog("damage: car %d at %.2f (|J| %.1f at %.2f %.2f)", slot,
		     (double)cardamage_visible_total(&s_dmg[slot]), (double)impulse, (double)l[0], (double)l[1]);
	damage_apply(slot);
}

void racescene_set_damage(bool on) {  // ToggleDamage 0x800cceac
	cardamage_set_enabled(on);
	rlog("damage: %s", on ? "on" : "off");
	for (int i = 0; i < RACE_MAX_CARS; i++)
		damage_apply(i);
}

// A drag race's Race::Update 0x80036c58 reads Car +0x85c (totalled: CheckForWildCollision, the
// CollWorld's flag, which also heats the engine to 1.5) and Car::IsEngineBlown for car `i`.
static void drag_flags(int i, CarSim* c) {
	if (!s_drag)
		return;
	if (s_big->coll.totalled[i]) {
		s_big->coll.totalled[i] = false;
		// CheckForWildCollision 0x8006d404: SetVisibleDamageEnabled(1), whose RethinkDamage breaks
		// what the car's damage has reached. (Its other arm, the wild collision and the crash
		// camera: collworld.c and jump_cam_step.)
		if (s_dmgOn[i] && !s_dmg[i].visible) {
			s_dmg[i].visible = true;
			damage_apply(i);
		}
		if (!s_in[i].dragOut) {
			s_in[i].dragOut = true;
			carsim_total(c);
			rlog("drag: car %d totalled (CheckForWildCollision)", i);
		}
	}
	const bool blown = carsim_engine_blown(c);
	if (blown && !s_in[i].engineBlown)
		rlog("drag: car %d's engine blew (heat %.2f)", i, (double)carsim_engine_heat(c));
	s_in[i].engineBlown = blown;
}

// ---- #100: the particle effects' triggers (particles.c) ------------------------------------------

static float s_smokeTime[RACE_MAX_CARS][4];  // Car +0x898: each wheel's time smoking
static int s_pfxRaceType;                     // TheRaceParameters' type (NOS_BLOWOFF's < 4)
static float s_fxDt;                          // this frame's step

static float clamp01(float x) {
	return x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x;
}

// TimesForSmokeIntensity 0x8026b4e4: the smoke grows with the time the wheel has slid.
static float smoke_time_scale(float t) {
	return t < 0.15f ? 0.0f : t < 0.7f ? 0.25f : t < 2.0f ? 0.5f : t < 4.0f ? 0.75f : 1.0f;
}

// TriggerCarTerrainEffects 0x800271ec for car slot i after its step (World::DoTimestep: cars
// within 150 m of the player). Not ported: the visible-damage smoke (0x80027954: CarDamage's
// GetVisibleTotalDamage, 0 unless DAT_802f571c is on, which only a drag race's pause Damage row
// sets; the port greys that row). Flat tyres never fire in retail: Car +0x855 / +0x854 are only
// zeroed by the constructor.
static void car_fx(int i, CarSim* c, const float p[3], TopoCoord* coord) {
	if (GFX(PARTICLESYSTEMS) <= 0 || i < 0 || i >= RACE_MAX_CARS)
		return;
	float pp[3];
	carsim_position(&s_sim, pp);
	const float dx = p[0] - pp[0], dy = p[1] - pp[1], dz = p[2] - pp[2];
	const float dist = i == 0 ? 0.0f : sqrtf(dx * dx + dy * dy + dz * dz);
	if (dist >= 150.0f) {
		memset(s_smokeTime[i], 0, sizeof s_smokeTime[i]);
		return;
	}
	PCarFrame f;
	memcpy(f.rot, s_carRot[i], sizeof f.rot);
	memcpy(f.pos, p, sizeof f.pos);
	carsim_velocity(c, f.vel);
	CarSimSkidIn si[4];
	for (int w = 0; w < 4; w++) {
		carsim_wheel_skid_in(c, w, &si[w]);
		memcpy(f.wheel[w], si[w].gpt, sizeof f.wheel[w]);
	}
	particles_car_frame(i, &f);
	const float dt = s_fxDt;
	int down = 0;
	for (int w = 0; w < 4; w++) {
		if (!si[w].onGround)
			continue;
		down++;
		const int t = si[w].terrain >= 0 && si[w].terrain < PTERRAIN_COUNT ? si[w].terrain : 0;
		const float sx = carsim_wheel_slip(c, w), sy = carsim_wheel_slip_lat(c, w);
		const float slip = sqrtf(sx * sx + sy * sy);
		float mn, mx;
		const bool has = particles_terrain_range(t, PTE_SKID_SMOKE, &mn, &mx);
		if (slip <= mn)
			s_smokeTime[i][w] = 0.0f;
		else {
			s_smokeTime[i][w] += dt;
			if (has) {
				const float in = clamp01((slip - mn) / (mx - mn) * smoke_time_scale(s_smokeTime[i][w]));
				if (in > 0.0f)
					particles_car_effect(i, PFX_SKID_SMOKE, in, 0x50000 + (w << 16) + t, NULL);
			}
		}
		// TIRE_SPEW: the rear wheels within 40 m, spinning (slip.x) over the terrain's minimum.
		if (dist < 40.0f && w >= 2 && particles_terrain_range(t, PTE_TIRE_SPEW, &mn, &mx) && sx > mn) {
			const float in = clamp01((sx - mn) / (mx - mn));
			if (in > 0.0f) {
				float iv[3];
				for (int k = 0; k < 3; k++)
					iv[k] = sx * f.rot[0][k] + sy * f.rot[1][k] + f.vel[k];
				particles_car_effect(i, PFX_TIRE_SPEW, in, 0x50000 + (w << 16) + t, iv);
			}
		}
	}
	// DRIVE_OVER / DRIVE_OVER2 with three wheels down: the terrain under the car by its speed (mph)
	// between each one's min and max, the overlap of the two taken off the one that starts later.
	if (down > 2) {
		int terr = 0;
		bool hit = false;
		trackworld_elevation(coord, p, &terr, NULL, &hit);
		if (terr < 0 || terr >= PTERRAIN_COUNT)
			terr = 0;
		const float mph = fabsf(carsim_forward_speed(c)) * 2.23694f;
		float mn1, mx1, mn2, mx2, d1 = 0.0f, d2 = 0.0f;
		if (particles_terrain_range(terr, PTE_DRIVE_OVER, &mn1, &mx1))
			d1 = clamp01((mph - mn1) / (mx1 - mn1));
		if (particles_terrain_range(terr, PTE_DRIVE_OVER2, &mn2, &mx2))
			d2 = clamp01((mph - mn2) / (mx2 - mn2));
		if (d1 + d2 > 0.0f) {
			const float over = d1 + d2 - 1.0f;
			if (over > 0.0f) {
				if (mn2 <= mn1)
					d2 = d2 - 2.0f * over < 0.0f ? 0.0f : d2 - 2.0f * over;
				else
					d1 = d1 - 2.0f * over < 0.0f ? 0.0f : d1 - 2.0f * over;
			}
			if (d1 > 0.0f)
				particles_car_effect(i, PFX_DRIVE_OVER, d1, terr, NULL);
			if (d2 > 0.0f)
				particles_car_effect(i, PFX_DRIVE_OVER2, d2, terr, NULL);
		}
		// BOTTOM_OUT (0x8002774c): this frame's ground penalties (CarState +0x2ec) across the
		// terrain's range. Retail also sends the car's audio SFXMessage 5 (the bottom-out thump).
		float mn, mx;
		particles_terrain_range(terr, PTE_BOTTOM_OUT, &mn, &mx);
		if (mx > mn) {
			const float bo = clamp01((carsim_bottom_out(c) - mn) / (mx - mn));
			if (bo > 0.0f) {
				particles_car_effect(i, PFX_BOTTOM_OUT, bo, terr, NULL);
				ugengine_bottom_out(i, bo);
			}
		}
	}
	// The visible damage's smoke (0x80027954, CarDamage Car +0x850): over 0.9 (0x8026a310)
	// DAM_ENGINE at 1; else the radiator at level 3 (GetDamageAmount) and over 0.65 (0x8026a314)
	// DAM_RADIATOR at 1. 0 unless the pause menu's Damage is on.
	if (s_dmgOn[i]) {
		const float vt = cardamage_visible_total(&s_dmg[i]);
		if (vt > 0.9f)
			particles_car_effect(i, PFX_DAM_ENGINE, 1.0f, 0, NULL);
		else if (cardamage_item_level(&s_dmg[i], CARDMG_RADIATOR) == 3 && vt > 0.65f)
			particles_car_effect(i, PFX_DAM_RADIATOR, 1.0f, 0, NULL);
	}
	if (carsim_nitrous_on(c))
		particles_car_effect(i, PFX_NITRO, 1.0f, 0, NULL);
	// The backfire (0x80027a20): with the clutch out (CarState +0x394 == 1) on a car with turbo
	// level 2, the revs (+0x39c) under half the rev range arm it (Car +0x818); back over
	// 3/4 of it, NITRO's flame at level / 3.5. (The debug rpm override r13-0x781c is its 100.)
	if (carsim_clutch_state(c) == 1 && s_backfireLvl[i] >= 2.0f) {
		const float rpm = carsim_rpm(c), range = carsim_rev_range(c);
		if (s_backfireArm[i]) {
			if (rpm >= range * 0.75f) {
				particles_car_effect(i, PFX_NITRO, s_backfireLvl[i] / 3.5f, 1, NULL);
				s_backfireArm[i] = false;
			}
		} else if (rpm <= range * 0.5f)
			s_backfireArm[i] = true;
	}
	if (carsim_nitrous_on(c) && s_pfxRaceType < 4)
		particles_car_effect(i, PFX_NOS_BLOWOFF, 1.0f, 0, NULL);
	// The engine's smoke (0x80027c24, a physics-moved car: Car +0x28 == 1, every racer here): the
	// heat (Engine +0x8c) over HeatPenaltyThreshold 0x803c0f58 (0.7) steams DAM_RADIATOR at
	// (heat - 0.7) / 0.3; a blown engine (+0x94) adds DAM_ENGINE at 1. Only a drag race heats.
	const float heat = carsim_engine_heat(c);
	if (heat > 0.7f) {
		static bool said;
		if (!said)
			rlog("effects: car %d's radiator steams (heat %.2f)", i, (double)heat);
		said = true;
		particles_car_effect(i, PFX_DAM_RADIATOR, (heat - 0.7f) / (1.0f - 0.7f), 0, NULL);
	}
	if (carsim_engine_blown(c))
		particles_car_effect(i, PFX_DAM_ENGINE, 1.0f, 0, NULL);
}

static float v3dot(const float a[3], const float b[3]) {
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static void v3norm(float a[3]) {  // bNormalize: a zero vector stays zero
	const float l = sqrtf(v3dot(a, a));
	if (l > 0.0f)
		for (int k = 0; k < 3; k++)
			a[k] /= l;
}

// What stSoundCollision::Initialize 0x80147810 reads (ugengine.h's UgCollInfo) for Collision x of
// witness `wi` (car slots in a / b, -1 a track body).
static void coll_sound_info(const CwWitness* x, const CwWitnessInfo* wi, bool player, UgCollInfo* ci) {
	const CarSim* ca = wi->a >= 0 ? s_big->coll.car[wi->a].sim : NULL;
	const CarSim* cb = wi->b >= 0 ? s_big->coll.car[wi->b].sim : NULL;
	memset(ci, 0, sizeof *ci);
	memcpy(ci->normal, x->collNormal, sizeof ci->normal);
	ci->player = player;
	ci->carHit = ca && cb;
	// +0x334: the one car; of two, the player's, else the faster (the second on a tie).
	ci->car = -1;
	if (ca && cb) {
		if (player)
			ci->car = wi->a == 0 ? wi->a : wi->b;
		else
			ci->car = carsim_speed(ca) <= carsim_speed(cb) ? wi->b : wi->a;
	} else if (ca || cb)
		ci->car = ca ? wi->a : wi->b;
	if (ci->car >= 0)
		ci->mph = carsim_speed(s_big->coll.car[ci->car].sim) * 2.237f;  // 0x8027fe08
	if (ci->carHit) {
		// stCarOnCarCollision::GetSurfaceType 0x80149990: two cars moving along each other (their
		// level headings' cos over 0.707, 0x8027fe9c) and each hit near its line of travel (where
		// the Collision began, from the car, at a cos over 0.8 with its velocity, 0x8027fea0):
		// 0; moving along each other otherwise 1; crossing 0.
		float va[3], vb[3];
		carsim_velocity(ca, va);
		carsim_velocity(cb, vb);
		float ha[3] = { va[0], va[1], 0.0f }, hb[3] = { vb[0], vb[1], 0.0f };
		v3norm(ha);
		v3norm(hb);
		ci->type = 0;
		if (fabsf(v3dot(ha, hb)) > 0.707f) {
			float pa[3], pb[3];
			carsim_position(ca, pa);
			carsim_position(cb, pb);
			float ra[3], rb[3];
			for (int q = 0; q < 3; q++) {
				ra[q] = x->collStartPoint[q] - pa[q];
				rb[q] = x->collStartPoint[q] - pb[q];
			}
			v3norm(ra);
			v3norm(rb);
			v3norm(va);
			v3norm(vb);
			ci->type = fabsf(v3dot(ra, va)) > 0.8f && fabsf(v3dot(rb, vb)) > 0.8f ? 0 : 1;
		}
		return;
	}
	// stWorldCollision::GetSurfaceType 0x80149d10: a wallish hit (|n.z| at most 0.707,
	// 0x8027feb0) is 4 with the car's velocity along the normal over 1.80175 m/s (0x8027feb8),
	// else 5; a floorish one 2 with the car's up axis under 0.1 high (on its side or roof,
	// 0x8027feb4), 3 upright (over 0.707), else 4. No car: 4.
	ci->type = 4;
	if (ci->car < 0)
		return;
	const CarSim* c = s_big->coll.car[ci->car].sim;
	if (fabsf(x->collNormal[2]) <= 0.707f) {
		float v[3];
		carsim_velocity(c, v);
		ci->type = fabsf(v3dot(x->collNormal, v)) > 1.80175f ? 4 : 5;
	} else if (c->R[2][2] < 0.1f)  // R[2]: the up axis
		ci->type = 2;
	else if (c->R[2][2] > 0.707f)
		ci->type = 3;
}

// Collision::AddImpulse 0x8006cca0's effects, within 50 m of the player: a scrape over the
// terrain's ScrapeMin (intensity across its range, inheriting the slower body's velocity) and an
// impact whose impulse is over ImpactMin.
static void coll_fx_hook(void* ctx, int ta, int tb, const float p[3], const float j[3], float scrape,
	const float vel[3]) {
	(void)ctx;
	if (GFX(PARTICLESYSTEMS) <= 0)
		return;
	float pp[3];
	carsim_position(&s_sim, pp);
	const float dx = p[0] - pp[0], dy = p[1] - pp[1], dz = p[2] - pp[2];
	if (dx * dx + dy * dy + dz * dz >= 50.0f * 50.0f)
		return;
	const int t = particles_collision_terrain(ta, tb);
	float mn, mx;
	particles_terrain_range(t, PTE_SCRAPE, &mn, &mx);
	if (mn < scrape) {
		const float in = fabsf(mx - mn) > 1e-6f ? clamp01((scrape - mn) / (mx - mn)) : 0.0f;
		particles_terrain_effect(PTE_SCRAPE, t, in, p, vel);
	}
	particles_terrain_range(t, PTE_IMPACT, &mn, &mx);
	const float jl = sqrtf(j[0] * j[0] + j[1] * j[1] + j[2] * j[2]);
	if (mn < jl)
		particles_terrain_effect(PTE_IMPACT, t, clamp01((jl - mn) / (mx - mn)), p, NULL);
}

// #96c: the results over the link, by each owner's word -- a puppet's finish time (or a drift
// race's points) as its console sent it, this console's own as the race has it; a car whose
// owner never sent FINISH goes after those that did, in the race's order. Ranks follow.
static void net_rerank(void) {
	const bool drift = s_race.params.drift;
	const int laps = s_race.laps > 0 && s_race.laps <= 10 ? s_race.laps : 10;
	int key[RACE_MAX_CARS];   // 0 its finish known, 1 not
	long val[RACE_MAX_CARS];  // ticks (lower first) or -points
	for (int j = 0; j < s_stats.count && j < RACE_MAX_CARS; j++) {
		RaceStatsEntry* e = &s_stats.e[j];
		const int slot = e->car;
		const bool puppet = slot > 0 && slot < RACE_MAX_CARS && s_netPuppet[slot];
		key[j] = 1;
		val[j] = j;
		if (puppet && s_netFinishMs[slot] >= 0) {
			key[j] = 0;
			if (drift) {
				val[j] = -(long)s_netScore[slot];
				e->lapScoreSum[laps] = (int)s_netScore[slot];
			} else {
				val[j] = (long)s_netFinishMs[slot] * 4;
				e->raceTime = s_netFinishMs[slot] * 4;
			}
			e->status = RACE_FINISH_COMPLETED;
		} else if (!puppet && e->status == RACE_FINISH_COMPLETED) {
			key[j] = 0;
			val[j] = drift ? -(long)e->lapScoreSum[laps] : (long)e->raceTime;
		}
	}
	for (int a = 1; a < s_stats.count && a < RACE_MAX_CARS; a++)  // insertion sort, stable
		for (int b = a; b > 0; b--) {
			const bool swap = key[b] < key[b - 1] || (key[b] == 0 && key[b - 1] == 0 && val[b] < val[b - 1]);
			if (!swap)
				break;
			RaceStatsEntry t = s_stats.e[b];
			s_stats.e[b] = s_stats.e[b - 1];
			s_stats.e[b - 1] = t;
			int tk = key[b]; key[b] = key[b - 1]; key[b - 1] = tk;
			long tv = val[b]; val[b] = val[b - 1]; val[b - 1] = tv;
		}
	for (int j = 0; j < s_stats.count && j < RACE_MAX_CARS; j++) {
		s_stats.e[j].rank = j + 1;
		for (int k = 0; k < s_race.numCars; k++)
			if (s_race.cars[k].car == s_stats.e[j].car)
				s_race.cars[k].finishRank = (int8_t)(j + 1);
		rlog("net results: %d. car %d (%s) %ld", j + 1, s_stats.e[j].car,
		     key[j] ? "no word from its console" : "finished", drift ? -val[j] : (long)s_stats.e[j].raceTime);
	}
}

// The opponents' half of Car::Move after the move: an AI car's reset request, then what the race
// and the renderer read off each car, as player_post does.
static void opponents_post(void) {
	for (int i = 1; i < s_numCars && i < RACE_MAX_CARS; i++) {
		if (!s_oppOn[i])
			continue;
		CarSim* c = &s_oppSim[i];
		if (s_aiOn[i]) {
			ai_nan_check(i, "after the move");
			if (c->resetRequest)
				opponent_reset(i);
		}
		carsim_target(c, s_carOrigin[i]);
		carsim_rotation(c, s_carRot[i]);
		float p[3];
		carsim_position(c, p);
		bool hit = false;
		const float gz = trackworld_elevation(&s_big->oppGround[i], p, NULL, NULL, &hit);
		if (hit)
			s_ground[i] = gz;
		const float odo = carsim_odometer(c);
		if (s_car[i]) {
			carrender_roll(s_car[i], odo - s_oppOdo[i]);
			wheels_from_sim(s_car[i], c);
		}
		for (int w = 0; w < 4; w++) {  // Wheel::MaybeMakeSkids, each wheel after the step
			CarSimSkidIn si;
			carsim_wheel_skid_in(c, w, &si);
			skids_wheel(i, w, &si, &s_big->oppGround[i], p);
		}
		car_fx(i, c, p, &s_big->oppGround[i]);  // TriggerCarTerrainEffects (#100)
		s_oppOdo[i] = odo;
		memcpy(s_in[i].pos, p, sizeof(p));
		s_in[i].speed = carsim_forward_speed(c);
		s_in[i].odometer = odo;
		s_in[i].distance = carsim_distance(c);
		s_in[i].gear = carsim_gear(c);
		s_in[i].wheelsOnGround = carsim_wheels_on_ground(c);
		s_in[i].shiftBonus = carsim_shift_bonus(c);
		s_in[i].catchBoost = c->catchBoost;
		s_in[i].theoreticalTop = s_oppTheoTop[i];
		drag_flags(i, c);
	}
}

bool racescene_load(const char* gameDir, const QrRaceEvent* ev, const CarBuild* const cars[]) {
	racescene_free();
	window_textures_load();
	s_debugCam = false;
	s_frames = 0;
	smear_set_log(smear_say);
	trails_set_log(smear_say);
	memset(&s_prof, 0, sizeof(s_prof));
	CarRenderProf drop;  // the front end's car draws so far, not the race's
	carrender_prof_take(&drop);
	if (!ev || !ev->trackInfo) {
		rlog("no TrackInfo for the race -- no world");
		return false;
	}
	s_trackInfo = ev->trackInfo;
	// CarRenderInfo's SHADOWRAMP and SunTrackLoader's sun, for the hull shadow.
	carshadow_load(gameDir);
	carshadow_set_track(ev->trackInfo);
	skids_load();  // InitSkids (World's ctor): SKID_* from the same pack
	flares_use_textures(carshadow_pack());  // GLOBALB's light flare textures, for the cars' flares
	char stream[0x2a];
	memcpy(stream, ev->trackInfo + 0x40, 0x29);
	stream[0x29] = 0;
	rlog("track %d, stream %s, %s", ev->track, stream, ev->direction ? "reverse" : "forward");
	if (!s_big)
		s_big = (RaceBig*)calloc(1, sizeof(RaceBig));
	if (!s_big) {
		rlog("no memory for the race state (%u bytes)", (unsigned)sizeof(RaceBig));
		return false;
	}
	if (!trackworld_load(gameDir, ev->track, stream, ev->direction != 0, NULL))
		return false;
	{
		u32 tbLen = 0;
		const u8* tb = trackworld_trackb(&tbLen);
		worldflares_load(tb, tbLen);  // LoaderLightList's light flare packs (TRACKB 0x80135100)
		tracklights_load(tb, tbLen);  // and its light packs (0x80135000), elSetupLights' lights
		if (GFX(PARTICLESYSTEMS) > 0)
			particles_load(gameDir, tb, tbLen);  // #100: TRACKB's auto emitters, the textures
		worldobj_load(gameDir, stream, tb, tbLen, ev->direction != 0);  // #106: the cohort-0 world objects
		smokeable_load(gameDir, stream, tb, tbLen, ev->track, ev->direction != 0);  // #107: the signs, posts, cones
	}
	// TrackStreamer::Service 0x800440c8 -> NotifySkyLoader once the sky's section is in.
	// eInitEnvMap: the env views (10..15) around the player's car. StuffSky draws the
	// SkydomeEnvmapModel (0x72923c81) in them; the PC data has no such solid (no file in Tracks/,
	// Global/ or FrontEnd/ holds the hash), so PORT: the env faces draw the race's sky dome, and
	// no scenery (its reflection-view models, SceneryInfo NameHash[4], go to the wet road's picture).
	if (skyrender_load(gameDir, stream, ev->track) && !s_env)
		s_env = envmap_create(env_log);
	// #56: the wet road's picture (VRAM: 64 KB colour + 128 KB depth).
	if (!s_wetTarget) {
		s_wetTexOk = C3D_TexInitWithParams(&s_wetTex, NULL,
			(C3D_TexInitParams){ WET_W, WET_H, 0, GPU_RGB565, GPU_TEX_PROJECTION, true });
		if (s_wetTexOk) {
			C3D_TexSetFilter(&s_wetTex, GPU_LINEAR, GPU_LINEAR);
			C3D_TexSetWrap(&s_wetTex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
			s_wetTarget = C3D_RenderTargetCreateFromTex(&s_wetTex, GPU_TEXFACE_2D, 0, GPU_RB_DEPTH24_STENCIL8);
		}
		rlog("wet road: %s (%dx%d)", s_wetTarget ? "on" : "no VRAM -- dry roads", WET_W, WET_H);
	}
	// The rear-view mirror's picture (VRAM: 64 KB colour + 64 KB depth).
	if (!s_rvmTarget) {
		s_rvmTexOk = C3D_TexInitWithParams(&s_rvmTex, NULL,
			(C3D_TexInitParams){ RVM_W, RVM_H, 0, GPU_RGBA8, GPU_TEX_2D, true });
		if (s_rvmTexOk) {
			C3D_TexSetFilter(&s_rvmTex, GPU_LINEAR, GPU_LINEAR);
			C3D_TexSetWrap(&s_rvmTex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
			s_rvmTarget = C3D_RenderTargetCreateFromTex(&s_rvmTex, GPU_TEXFACE_2D, 0, GPU_RB_DEPTH24_STENCIL8);
		}
		rlog("rear-view mirror: %s (%dx%d)", s_rvmTarget ? "on" : "no VRAM -- no mirror", RVM_W, RVM_H);
	}
	s_rvmDrawn = false;

	// InitCars 0x80021128: CalculateRacerPositions(4, ...), then each start position p (DriverInfo
	// +3, 1..4) gets RacerStartLocation p - 1: the player's car (control mode 1), the opponents'
	// (3, AI). The race's inputs: the player first, then the AI by start position.
	int driver[RACE_MAX_CARS];
	s_numCars = 0;
	driver[s_numCars++] = 0;
	for (int p = 1; p <= 4; p++)
		for (int k = 1; k < ev->numDrivers && k <= ev->numOpponents && s_numCars < RACE_MAX_CARS; k++)
			if (ev->driverStart[k] == p)
				driver[s_numCars++] = k;
	for (int i = 0; i < s_numCars; i++) {
		const int k = driver[i];
		const int start = k == 0 ? ev->playerStart : ev->driverStart[k];
		const int slot = start >= 1 && start <= 4 ? start - 1 : 0;
		u16 ang = 0;
		float pos[3] = { 0, 0, 0 };
		if (!trackworld_grid(slot, pos, &ang))
			rlog("no grid slot %d -- the car is at the origin (no PC track lacks one)", slot);
		rlog("%s grid slot %d (start position %d): %.1f %.1f %.1f, bAngle %u",
			k == 0 ? "the player's" : ev->opponents[k - 1].name, slot, start, pos[0], pos[1], pos[2], ang);
		const float c = cosf((float)ang * BANGLE_TO_RAD), sn = sinf((float)ang * BANGLE_TO_RAD);
		const float rot[3][3] = { { c, sn, 0.0f }, { -sn, c, 0.0f }, { 0.0f, 0.0f, 1.0f } };
		memcpy(s_carRot[i], rot, sizeof(rot));
		s_car[i] = cars && cars[k] ? carrender_create(cars[k], car_log) : NULL;
		carrender_drop_fe_shadow(s_car[i]);  // in game: carshadow.c's hull shadow instead
		if (!s_car[i])
			rlog("no car for driver %d (carbuild.c built none; its lines above say why)", k);
		s_ground[i] = pos[2];
		s_carStart[i] = start;
		memcpy(s_gridPos[i], pos, sizeof(pos));
		s_gridAng[i] = ang;
		s_carOrigin[i][0] = pos[0];
		s_carOrigin[i][1] = pos[1];
		s_carOrigin[i][2] = pos[2] + carrender_ride_height(s_car[i]);
	}
	coll_world_init(&s_big->coll, NULL);  // the cars' bodies: player_car_init / opponent_car_init
	worldobj_coll_init(&s_big->coll);     // the world objects' (SetCollisionVolume)
	// #96c: a race over the link -- every opponent another console's puppet, a ghost to the cars.
	s_netOn = s_netWanted;
	s_netHold = s_netWanted;
	memset(s_netPuppet, 0, sizeof s_netPuppet);
	memset(s_netGot, 0, sizeof s_netGot);
	memset(s_netLeft, 0, sizeof s_netLeft);
	memset(s_netIn, 0, sizeof s_netIn);
	memset(&s_netPin, 0, sizeof s_netPin);
	memset(s_netScore, 0, sizeof s_netScore);
	for (int i = 0; i < RACE_MAX_CARS; i++) {
		s_driver[i] = i < s_numCars ? driver[i] : -1;
		s_netFinishMs[i] = -1;
		s_netPuppet[i] = s_netOn && i > 0 && i < s_numCars;
		if (i < CW_MAX_CARS)
			s_big->coll.ghost[i] = s_netPuppet[i];
	}
	s_big->coll.impulseHook = style_collision_hook;  // Collision::AddImpulse's style points
	s_big->coll.fxHook = coll_fx_hook;               // and its sparks and smoke (#100)
	s_big->coll.damageHook = damage_hook;           // CarDamage (cardamage.c)
	s_pfxRaceType = ev->raceType;
	memset(s_smokeTime, 0, sizeof s_smokeTime);
	player_car_init(ev, cars ? cars[0] : NULL);
	// EAXSound::StartingRace 0x80133fac: the mixer's race type (bIsDriftRace 1, bIsDragRace 2, else 3).
	mixmgr_init(ev->raceType == QR_DRIFT ? MIX_DRIFT : ev->raceType == QR_DRAG ? MIX_DRAG : MIX_RACE);
	ugengine_post_race(false);
	// EAXTunerCar::Initialize 0x8013aaf4 for the player's car (#75).
	if (s_simOn)
		if (ugengine_start(gameDir, ev->carTypeInfo, ev->carConfig + 0x2e0, 1.0f))
			ugengine_fx_start(gameDir, ev->carTypeInfo, ev->carConfig + 0x2e0, (s8)ev->carConfig[0x0c],
			                  ev->raceType == QR_DRIFT);
	if (s_simOn) {
		ugengine_world_start(gameDir, ev->track, ev->direction != 0, ev->raceType == QR_DRIFT);
		ambstream_race_start(ev->track, ev->raceType);  // EAXSound::StartingRace's game mode (#97)
	}
	for (int i = 1; i < s_numCars; i++) {
		opponent_car_init(i, &ev->opponents[driver[i] - 1], cars ? cars[driver[i]] : NULL);
		// EAXAITunerCar::Initialize 0x80137f1c for the AI racer.
		if (s_simOn && s_oppOn[i])
			ugengine_ai_start(gameDir, i - 1, ev->opponents[driver[i] - 1].cti, ev->opponents[driver[i] - 1].spec);
	}
	const float c = s_carRot[0][0][0], s = s_carRot[0][0][1];
	const float* pos = s_carOrigin[0];

	// PORT: the debug camera's start, behind and above the car.
	memset(&s_cam, 0, sizeof(s_cam));
	for (int k = 0; k < 3; k++)
		s_cam.look[k] = s_carOrigin[0][k];
	s_cam.eye[0] = pos[0] - 8.0f * c;
	s_cam.eye[1] = pos[1] - 8.0f * s;
	s_cam.eye[2] = s_ground[0] + 3.0f;
	s_seconds = 0;

	// TheRaceParameters as Race reads them (quickrace.h; RaceParameters::InitWithDefaults leaves
	// +0x1c, +0x20, +0x60 and +0x88 at 0 for a quick race).
	RaceParams rp;
	memset(&rp, 0, sizeof(rp));
	rp.direction = ev->direction;
	rp.goal = ev->field18;
	rp.goalTime = ev->goalTime;
	rp.pointToPoint = ev->pointToPoint;
	rp.laps = ev->laps;
	rp.numPlayers = ev->numPlayers;
	rp.finishParam = ev->dragLength;
	rp.online = s_netOn;  // the countdown's 1 s steps (#96c)
	rp.drag = ev->raceType == QR_DRAG;
	rp.drift = ev->raceType == QR_DRIFT;
	race_clock_reset(&s_clock);  // ResetWorldTime, as the race loads
	race_init(&s_race, &rp, &s_clock);
	rlog("Race: laps %d, goal %d, point-to-point %d, drag %d, %d boundaries (start %d finish %d):", s_race.laps,
		rp.goal, rp.pointToPoint, rp.drag, s_race.numBoundaries, s_race.startBoundary, s_race.finishBoundary);
	for (int i = 0; i < s_race.numBoundaries; i++)
		rlog("  boundary %d at %.3f%% of %.1f m", i, s_race.boundary[i], tp_manager()->length);
	// The cars on their grid slots, each driven by its PhysicsMover from here (the opponents' by
	// the AI, opponents_ai_init below).
	memset(s_in, 0, sizeof(s_in));
	for (int i = 0; i < s_numCars && i < RACE_MAX_CARS; i++) {
		tp_coord_init_at(&s_tpc[i], s_carOrigin[i]);
		s_in[i].isPlayer = i == 0;
		s_in[i].miscZeroToSixty = s_misc[i].zeroToSixty;
		s_in[i].miscQuarterTime = s_misc[i].quarterTime;
		s_in[i].miscQuarterSpeed = s_misc[i].quarterSpeed;
		if (i == 0)
			s_in[0].theoreticalTop = s_topSpeed;  // the results' drag fallback
		s_in[i].carClass = i == 0 ? s_carClass : 0;  // Race::Init reads only the first car's
		s_in[i].active = true;
		s_in[i].gear = 1;
		s_in[i].wheelsOnGround = 4;
		memcpy(s_in[i].pos, s_carOrigin[i], sizeof(s_carOrigin[i]));
		s_in[i].trackPercent = s_tpc[i].percent;
		s_in[i].trackDist = s_tpc[i].dist;
	}
	race_start(&s_race, s_in, s_numCars, RACE_STAGE_NONE);  // InitForRace: Race::Init(0)
	style_start(rp.drift, rp.drag);  // the Player's StylePointsAccumulator and MiscStyleManager
	if (rp.drift) {  // Player::InitForRace 0x80031ca0: DriftManager::Initialize
		drift_init(s_carClass, s_topSpeed);
		s_race.driftFinish = drift_finish_cb;
		s_race.driftLapPos = drift_lap_pos_cb;
		rlog("DriftManager: class %d, top speed %.1f m/s", s_carClass, (double)s_topSpeed);
	}
	// The player's controller (RealController ctor 0x801af120 over TrackedController 0x801aec54):
	// FindWhereIAm(true) from the grid.
	s_drag = rp.drag;
	s_catchUpOpt = ev->catchUp != 0;
	s_trafficOpt = ev->traffic;
	ai_average_init(&s_speedRatio, 10);
	s_speedRatioTimer = 0;
	// Every racer's Engine / DriveTrain reads the drag flag (heat, the nitrous kick, the perfect
	// shift), and the CollWorld's CheckForWildCollision totals cars in one.
	carsim_set_drag(&s_sim, s_drag, ev->aiSkill);
	carsim_set_drift(&s_sim, ev->raceType == QR_DRIFT, ev->aiSkill);  // the player only (no drift AI)
	for (int i = 1; i < s_numCars && i < RACE_MAX_CARS; i++)
		carsim_set_drag(&s_oppSim[i], s_drag, ev->aiSkill);
	s_big->coll.drag = s_drag;
	s_dragLaneState = 2;  // DragController::__ct: +0x4e4 = 2
	s_dragLane = -1;
	memset(s_big->coll.totalled, 0, sizeof s_big->coll.totalled);
	memset(s_big->coll.crash, 0, sizeof s_big->coll.crash);
	memset(s_big->coll.wild, 0, sizeof s_big->coll.wild);
	s_big->coll.seed = &s_aiWorld.seed;  // World::Random's
	s_dbgCrashDone = false;
	s_routeOn = false;
	if (s_simOn && tr_ready()) {
		tr_set_race_parameters(s_direction, s_drag);
		TrackRouteCar rc;
		fill_route_car(&rc);
		s_route.fp = &s_routeFp;
		tr_location_init(&s_route, &rc);
		s_routeOn = true;
		const TrackRoutePoint* pt = tr_location_point(&s_route);
		rlog("the player's route: %d, point %d, line %d", pt ? pt->route : -1,
			pt ? tr_point_index(tr_location_route(&s_route), pt) : -1, tr_location_line(&s_route));
	}
	opponents_ai_init();
	traffic_load(ev);  // after the racers' Avoidables (the traffic's go after them)
	// InitForRace 0x80020740: PreRace (2) when the intro NIS plays, else RaceInProgress (4) at
	// stage 3. RCStateLoading's LoadIntroNis 0x80086890 picks the scene; the coordinator's ctor
	// 0x8008b1a0 sets the countdown's step from its frames: ((GO - cars done) / 30) / 3.
	// PORT: not on a restart (main.c), nor in a drag race (its two lanes), nor in a drift race (the
	// user, 2026-12-15: a drift race starts on the drift chase camera, with no walking crowd).
	if (s_nisTail)
		nis_end();
	s_nisOn = s_nisSkip = s_nisCamOn = s_introCrowd = s_nisTail = false;
	memset(s_nisPrevOk, 0, sizeof(s_nisPrevOk));
	s_hudMode = 0;  // a new Player: cPlayerSettings' full HUD
	snprintf(s_nisDir, sizeof s_nisDir, "%s", gameDir);
	s_nisTrack = ev->track;
	s_track = ev->track;
	fp_set_track(ev->track);  // the InvalidLaneChange tables' key
	jumpcam_reset();
	s_nisMarker = ev->dragLength;
	s_endOn = false;
	if (s_introWanted && !s_netOn && s_simOn && !s_drag && ev->raceType != QR_DRIFT && nis_load(gameDir)) {
		topo_coord_init(&s_big->nisCoord);
		const int sec = s_dbgNis > 0 ? s_dbgNis : nis_pick_intro(s_numCars, ev->playerStart, rand());
		if (sec && nis_begin(sec, ev->direction != 0, ev->dragLength)) {
			s_nisOn = s_introCrowd = true;
			const float step = (float)(nis_go_frame() - nis_cars_done_frame()) / 30.0f / 3.0f;
			if (step > 0.1f)
				s_race.countdownStep = step;
			rlog("intro NIS %d: the countdown's step %.2f s", sec, (double)s_race.countdownStep);
			ambstream_set_intro(sec, s_numCars - 1);  // ProcessRace state 2's stream index: the opponents
		}
	}
	if (!s_nisOn)
		nis_free();
	s_rcState = RC_LOADING;
	s_rcNext = s_nisOn ? RC_PRE_RACE : RC_RACE_IN_PROGRESS;  // InitForRace's +0x14 and +0x18
	s_rcLoadingSecs = 0.0f;
	s_ready = true;
	return true;
}

static void reset_to_position(const float pos[3], u16 angle, float speed, bool blink);

// UpdateAnimatedCars 0x800874e8 (grid false): each car at its ZPM_Car<start position>'s pose,
// ResetToPosition with the physics off; FinishCarMovements (grid true): back on the grid slots.
// PORT: the cars stand on the road under the anim's x, y (the anims' heights are the grid's).
static void nis_pose_cars(bool grid) {
	for (int i = 0; i < s_numCars && i < 8; i++) {
		const int slot = s_endOn ? s_endSlot[i] : s_carStart[i];
		float p[3];
		u16 a;
		if (grid) {
			float ap[2];
			u16 aa;
			if (nis_car(s_carStart[i], ap, &aa))
				rlog("intro NIS: car %d (ZPM_Car%d) ends at %.1f %.1f bAngle %u, its grid slot %.1f %.1f bAngle %u; "
				     "steered up to %.1f deg, its wheels rolled %.1f m", i,
					s_carStart[i], (double)ap[0], (double)ap[1], aa, (double)s_gridPos[i][0], (double)s_gridPos[i][1],
					s_gridAng[i], (double)s_nisSteerMax[i], (double)s_nisRolled[i]);
			s_nisSteerMax[i] = s_nisRolled[i] = 0.0f;
			memcpy(p, s_gridPos[i], sizeof(p));
			a = s_gridAng[i];
		} else {
			if (!nis_car(slot, p, &a))
				continue;
			// UpdateAnimatedCars: the fronts steer at the anim's heading 1 s on (DAT_80270a44) less
			// the car's (CarState +0x372, bAngle); the wheels turn by the x, y distance since the
			// last pose over each one's radius (more than DAT_80270a5c squared, not at the anim's
			// end, dt > 0), with no suspension travel (+0x2fc 0).
			u16 ahead = a;
			nis_car_heading_ahead(slot, 1.0f, &ahead);
			if (s_car[i]) {
				static const float kNoLift[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
				if (s_nisPrevOk[i]) {
					const float dx = p[0] - s_nisPrev[i][0], dy = p[1] - s_nisPrev[i][1];
					const float d2 = dx * dx + dy * dy;
					if (d2 > 5e-11f) {
						carrender_roll(s_car[i], sqrtf(d2));
						s_nisRolled[i] += sqrtf(d2);
					}
				}
				const u16 steer = (u16)(ahead - a);
				carrender_set_wheels(s_car[i], steer, kNoLift);
				const float deg = fabsf((float)(s16)steer * (360.0f / 65536.0f));
				if (deg > s_nisSteerMax[i])
					s_nisSteerMax[i] = deg;
			}
			s_nisPrev[i][0] = p[0];
			s_nisPrev[i][1] = p[1];
			s_nisPrevOk[i] = true;
			p[2] = s_gridPos[i][2] + 1.0f;
			bool hit = false;
			const float gz = trackworld_elevation(&s_big->nisCoord, p, NULL, NULL, &hit);
			p[2] = hit ? gz : s_gridPos[i][2];
		}
		CarSim* c = i == 0 ? (s_simOn ? &s_sim : NULL) : (s_oppOn[i] ? &s_oppSim[i] : NULL);
		s_ground[i] = p[2];
		if (c) {
			const float at[3] = { p[0], p[1], p[2] + carsim_rest_height(c) };
			if (grid && i == 0) {
				reset_to_position(at, a, 0.0f, false);
				continue;
			}
			carsim_place(c, at, a);
			carsim_target(c, s_carOrigin[i]);
			carsim_rotation(c, s_carRot[i]);
			memcpy(s_in[i].pos, at, sizeof(at));
			if (s_collOn)
				coll_world_reset_car(&s_big->coll, i);
		} else {
			const float cs = cosf((float)a * BANGLE_TO_RAD), sn = sinf((float)a * BANGLE_TO_RAD);
			const float rot[3][3] = { { cs, sn, 0.0f }, { -sn, cs, 0.0f }, { 0.0f, 0.0f, 1.0f } };
			memcpy(s_carRot[i], rot, sizeof(rot));
			s_carOrigin[i][0] = p[0];
			s_carOrigin[i][1] = p[1];
			s_carOrigin[i][2] = p[2] + carrender_ride_height(s_car[i]);
		}
	}
}

// RCStateLoadingCallback's message 1 into the post-race state (0x800216fc) and the post-race
// state's message 1 (RCStatePostRaceCallback 0x80022978): LoadEndingNis, ActivateLoadedNis, then
// EndingNisCameraCoordinator's ctor 0x8008b790 -- SetupNisScene (SetCarAnimationPositions: the
// cars by finishing order; one player not first: the player is ZPM_Car1, the rest move up), the
// player's camera on the scene, MakeAllTrafficCarsDisappear. PORT: no drag race (as the intro).
static void ending_nis_setup(void) {
	if (s_nisTail) {
		nis_end();
		s_nisTail = false;
	}
	s_endOn = false;
	s_endSec = 0;
	memset(s_nisPrevOk, 0, sizeof(s_nisPrevOk));  // the cars jump to the ending's poses
	if (!s_simOn || s_drag || !nis_load(s_nisDir))
		return;
	topo_coord_init(&s_big->nisCoord);
	const RacingCar* pc = race_car(&s_race, 0);
	const int pRank = pc ? pc->finishRank : 0;
	const int sec = nis_pick_ending(s_race.numCars, pRank == 1, s_nisTrack, rand());
	if (!sec || !nis_begin(sec, s_direction != 0, s_nisMarker)) {
		nis_free();
		return;
	}
	memset(s_endSlot, 0, sizeof s_endSlot);
	for (int k = 0; k < s_race.numCars; k++) {
		const RacingCar* rc = &s_race.cars[k];
		if (rc->car < 0 || rc->car >= 8)
			continue;
		int slot = rc->finishRank;  // GetCarFinishingOrderRespectingOnlineOrdering, 1-based
		if (pRank > 1)
			slot = rc->car == 0 ? 1 : (slot >= pRank ? slot : slot + 1);
		s_endSlot[rc->car] = slot >= 1 && slot <= 4 ? slot : 0;
	}
	if (s_numTraffic > 0)
		traffic_make_all_disappear(&s_big->traffic);
	s_endOn = s_nisOn = true;
	s_endSec = sec;
	s_nisSkip = false;
	rlog("ending NIS %d: the player P%d; ZPM_Car slots %d %d %d %d", sec, pRank, s_endSlot[0], s_endSlot[1],
	     s_endSlot[2], s_endSlot[3]);
}

// One world step of the race (World::DoTimestep's part): the cars' track positions, the
// coordinator's state, Race::Update, then AdvanceWorldTime.
static void race_step(float dt) {
	s_lastStepDt = dt;
	race_clock_prepare(&s_clock, dt);
	for (int i = 0; i < s_numCars && i < RACE_MAX_CARS; i++) {
		tp_coord_update(&s_tpc[i], s_in[i].pos);
		s_in[i].trackPercent = s_tpc[i].percent;
		s_in[i].trackDist = s_tpc[i].dist;
	}
	if (s_rcState == RC_LOADING) {
		// RCStateLoadingCallback: the world loaded synchronously (racescene_load), so the streamer
		// is idle; after 2 s (DAT_80269dec) the loading screen goes and the next state begins, the
		// race at stage 3 (the exit message's SetRaceStage(+0x18)).
		s_rcLoadingSecs += dt;
		// IsLoadingInProgress: the ending NIS's sections (PORT: the camera's, at most 10 s more).
		const bool streaming = s_endOn && s_rcNext == RC_POST_RACE && s_rcLoadingSecs < 12.0f &&
		                       trackworld_current_pending() > 0;
		// #96c: over the link, the grid holds until the server's START (racescene_net_go).
		const bool netHold = s_netOn && s_netHold && s_rcNext == RC_RACE_IN_PROGRESS;
		if (s_rcLoadingSecs > 2.0f && !streaming && !netHold) {
			if (s_rcNext == RC_POST_RACE && s_endOn)
				rlog("RaceCoordinator: loading done after %.1f s -- post-race, the ending NIS", (double)s_rcLoadingSecs);
			if (s_rcNext == RC_POST_RACE) {  // ProcessRaceStage state 8: EnterPostRace
				const RacingCar* pc = race_car(&s_race, 0);
				ambstream_post_race(s_endOn ? s_endSec : 0, pc ? pc->finishRank : 0);
				// RCStatePostRaceCallback 0x80022978 message 1: every car's CarDamage (Car +0x850)
				// SetDamageToZero and SetVisibleDamageEnabled(0), so the ending NIS and the
				// post-race screens show the cars whole.
				for (int i = 0; i < s_numCars && i < RACE_MAX_CARS; i++)
					if (s_dmgOn[i]) {
						cardamage_zero(&s_dmg[i]);
						damage_apply(i);
						s_dmg[i].visible = false;
					}
			}
			if (s_rcNext == RC_RACE_IN_PROGRESS) {
				race_set_stage(&s_race, RACE_STAGE_COUNTDOWN);
				rlog("RaceCoordinator: loading done -- race in progress, countdown");
			} else if (s_rcNext == RC_PRE_RACE) {
				race_set_stage(&s_race, RACE_STAGE_PRERACE);
				rlog("RaceCoordinator: loading done -- pre-race, the intro NIS");
				ambstream_pre_race();  // EnterPreRace
			}
			s_rcState = s_rcNext;
		}
	}
	if (s_rcState == RC_PRE_RACE) {
		// RCStatePreRaceCallback: the IntroNisCameraCoordinator's clock; at the cars-done frame
		// (or its skip, message 4) FinishCarMovements, stage 3 and RaceInProgress.
		nis_update(dt);
		if (s_nisSkip || nis_time() >= (float)nis_cars_done_frame() / 30.0f) {
			rlog("intro NIS: %s at %.2f s -- the cars on the grid, countdown", s_nisSkip ? "skipped" : "cars done",
				(double)nis_time());
			nis_jump_to_countdown();
			nis_pose_cars(true);
			race_set_stage(&s_race, RACE_STAGE_COUNTDOWN);
			ambstream_countdown();  // EnterRaceCountDown
			s_rcState = RC_RACE_IN_PROGRESS;
		} else
			nis_pose_cars(false);
	} else if (s_nisOn && s_rcState == RC_RACE_IN_PROGRESS) {
		// The cuts play on through the countdown; RaceInProgress's JumpToCountDown each tick.
		// PORT: the drive camera at the GO at the latest.
		nis_update(dt);
		nis_jump_to_countdown();
		if (s_race.stage >= RACE_STAGE_RACING || nis_time() >= (float)nis_end_frame() / 30.0f || !s_nisCamOn) {
			rlog("intro NIS: done at %.2f s (%s) -- the drive camera; its people until frame %d", (double)nis_time(),
				s_race.stage >= RACE_STAGE_RACING ? "GO" : s_nisCamOn ? "its end" : "its cuts are over", nis_end_frame());
			s_nisOn = s_nisCamOn = false;
			s_nisTail = true;
		}
	} else if (s_nisTail) {
		// Update 0x8008b5f0: the clock on (the countdown's jump, then dt); IsNisFinished at the end
		// frame -> the coordinator deleted (RCStateRaceInProgressCallback), its cohort cleared.
		nis_update(dt);
		nis_jump_to_countdown();
		if (nis_time() >= (float)nis_end_frame() / 30.0f || s_rcState != RC_RACE_IN_PROGRESS) {
			rlog("intro NIS: its people cleared at %.2f s (frame %d)", (double)nis_time(), nis_end_frame());
			nis_end();
			s_nisTail = false;
		}
	}
	s_nisSkip = false;
	if (s_race.params.drift)
		s_in[0].driftScore = drift_player_score();  // UpdateDriftScore reads the DRIFT total
	const int stageWas = s_race.stage;
	race_update(&s_race);
	// FinishCar's BlinkBlinkPoof 0x800268b4 for a knocked-out AI car: StartBlinking(2 s,
	// 0x8026a204), then +0x890 (IsPoofed) for good: hidden once the blink is over, and its body
	// no longer touches the other cars (CarCollisionBody::IsBlinking 0x80075a50).
	for (int i = 1; i < s_numCars && i < RACE_MAX_CARS; i++)
		if (s_race.vanish[i] && !s_poofed[i]) {
			s_poofed[i] = true;
			s_oppSim[i].poofed = true;
			s_blinkStart[i] = s_clock.timer;
			s_blinkLen[i] = 2.0f;
			rlog("AI car %d: BlinkBlinkPoof (knocked out)", i);
		}
	if (stageWas < RACE_STAGE_RACING && s_race.stage >= RACE_STAGE_RACING)
		ambstream_go();  // ProcessRace state 4: the zone beds
	if (s_dbgFinishSecs > 0.0f && s_rcState == RC_RACE_IN_PROGRESS && s_race.stage == RACE_STAGE_RACING &&
	    race_ticks_to_seconds(s_clock.timer - s_race.goTime) >= s_dbgFinishSecs) {
		rlog("PORT test hook: DebugFinishRace -- the race ends now (SimulateRaceFinish)");
		race_finish(&s_race);
		s_dbgFinishSecs = 0.0f;
	}
	if (s_rcState == RC_RACE_IN_PROGRESS && race_post_race_due(&s_race)) {
		// TheRaceHasFinished 0x800228fc: MarkTheEndOfTime (the ReplayManager's, not ported: the
		// PC game has no replays), SimulateRaceFinish (race_finish), FEDatabase NotifyTheRaceIsOver
		// 0x800b87ec's cFinishedRaceStats::Construct (its high scores: main.c
		// race_commit_high_scores), then the post-race state through loading.
		race_finish(&s_race);
		RaceStatsDrift dr;  // Player +0xa3c and the accumulator's DRIFT bests
		for (int l = 1; l <= 10; l++)
			dr.lapPos[l - 1] = drift_lap_pos(l);
		dr.bestPoints = style_moment_best_points(STYLE_DRIFT);
		dr.bestDur = style_moment_best_dur(STYLE_DRIFT);
		if (style_debug_apply() > 0)
			rlog("PORT test hook: DebugStylePoints -- %d style points in all now", style_race_points());
		racestats_construct(&s_stats, &s_race, s_race.params.drift ? &dr : NULL);
		if (s_netOn)
			net_rerank();
		for (int i = 0; i < s_stats.count; i++)  // Construct 0x800ba2f8 / 0x800ba30c: the human's
			if (s_stats.e[i].player == 0) {
				s_stats.e[i].stylePoints = (float)style_race_points();
				s_stats.e[i].styleMult = s_playerRep > 1.0f ? s_playerRep : 1.0f;  // 0x802740e8
				rlog("FinishedRaceStatsEntry: style points %d, reputation multiplier %.2f",
				     (int)s_stats.e[i].stylePoints, (double)s_stats.e[i].styleMult);
			}
		for (int i = 0; i < s_stats.count; i++)
			rlog("FinishedRaceStatsEntry: car %d rank %d status %d, top %.1f m/s, avg %.1f m/s, 0-60 %.2f s, "
			     "quarter %.2f s at %.1f m/s",
			     s_stats.e[i].car, s_stats.e[i].rank, s_stats.e[i].status,
			     (double)s_stats.e[i].topSpeed, (double)s_stats.e[i].avgSpeed,
			     (double)s_stats.e[i].zeroToSixty * 0.00025, (double)s_stats.e[i].quarterTime * 0.00025,
			     (double)s_stats.e[i].quarterSpeed);
		if (s_race.params.drift && !s_netOn)  // CalculateUnofficialResultsRace's AddFakeDrifter(100..102)
			for (int id = 100; id < 103; id++)
				racestats_add_fake_drifter(&s_stats, id, drift_leaderboard_pos(id));
		const RacingCar* rc = race_car(&s_race, 0);
		rlog("RaceCoordinator: the race has finished -- P%d, %.2f s; %d drivers in the results",
			rc ? rc->finishRank : 0, rc ? race_ticks_to_seconds(rc->raceTime) : 0.0f, s_stats.count);
		s_rcState = RC_LOADING;
		s_rcNext = RC_POST_RACE;
		s_rcLoadingSecs = 0.0f;
		ending_nis_setup();
	}
	if (s_endOn) {
		// EndingNisCameraCoordinator::Update 0x8008b9cc (the post-race state's camera coordinator,
		// made at its message 1): the camera's clock, UpdateAnimatedCars. Under the loading screen
		// the cars stand at the scene's first frame (FindNisSceneOriginPosition: the streamer's
		// position is the scene's).
		if (s_rcState == RC_POST_RACE)
			nis_update(dt);
		nis_pose_cars(false);
	}
	race_clock_advance(&s_clock);
}

const Race* racescene_race(void) {
	return s_ready ? &s_race : NULL;
}

void racescene_set_player_reputation(float stars) {
	s_playerRep = stars;
}

void racescene_set_difficulty(const u8* info) {
	s_difficulty = info;
}

// The traffic cars' models for the next racescene_load (traffic_load, the "traffic" section).
void racescene_set_traffic_cars(const CarBuild* const traffic[], int n) {
	memset(s_trafficBuild, 0, sizeof s_trafficBuild);
	s_numTrafficBuild = n < 0 ? 0 : n > TRAFFIC_MAX ? TRAFFIC_MAX : n;
	for (int i = 0; i < s_numTrafficBuild; i++)
		s_trafficBuild[i] = traffic ? traffic[i] : NULL;
	rlog("traffic: %d car model(s) handed over", s_numTrafficBuild);
}

void racescene_debug_auto_drive(bool on) {
	s_dbgAutoDrive = on;
}

void racescene_debug_motion_blur(bool on) {
	s_dbgMotionBlur = on;
}

void racescene_debug_light_streaks(bool on) {
	s_dbgLightStreaks = on;
}

void racescene_debug_world_env_map(bool on) {
	s_dbgWorldEnvMap = on;
}

void racescene_debug_nis(int section) {
	s_dbgNis = section;
}

void racescene_debug_finish_after(float secs) {
	s_dbgFinishSecs = secs;
}

// #96c: the race over the link.
void racescene_set_net(bool on) {
	s_netWanted = on;
}

int racescene_net_slot(int driverIndex) {
	for (int i = 1; i < s_numCars && i < RACE_MAX_CARS; i++)
		if (s_driver[i] == driverIndex)
			return i;
	return -1;
}

bool racescene_net_waiting(void) {
	return s_ready && s_netOn && s_netHold && s_rcState == RC_LOADING && s_rcLoadingSecs > 2.0f;
}

void racescene_net_go(void) {
	if (s_netOn && s_netHold) {
		s_netHold = false;
		rlog("net: START -- the countdown");
	}
}

// A state from car `slot`'s owner, `age` seconds old: its pad for the puppet's RealDriver, and the
// pull toward its pose run on as far as the age (at most 0.25 s). NFSU2-3DS #321c's pull: the
// first state or one past 60 m away snaps; past 6 m half; else 0.35 of the pose, 0.7 of the motion.
void racescene_net_state(int slot, const LanRaceState* st, float age) {
	if (!s_ready || slot < 1 || slot >= s_numCars || slot >= RACE_MAX_CARS || !s_netPuppet[slot] || s_netLeft[slot])
		return;
	CarSimInput* in = &s_netIn[slot];
	memset(in, 0, sizeof *in);
	in->steer = (float)st->steer / 32767.0f;
	in->throttle = (float)st->thr / 255.0f;
	in->brake = (float)st->brake / 255.0f;
	in->ebrake = (st->flags & LANRACE_ST_EBRAKE) ? 1.0f : 0.0f;
	in->nitrous = (st->flags & LANRACE_ST_NITROUS) != 0;
	s_netScore[slot] = st->score;
	if (age < 0.0f)
		age = 0.0f;
	if (age > 0.25f)
		age = 0.25f;
	float pos[3];
	for (int k = 0; k < 3; k++)
		pos[k] = st->pos[k] + st->vel[k] * age;
	CarSim* c = &s_oppSim[slot];
	const float dx = pos[0] - c->pos[0], dy = pos[1] - c->pos[1], dz = pos[2] - c->pos[2];
	const float d2 = dx * dx + dy * dy + dz * dz;
	float k = 0.35f, kv = 0.7f;
	if (!s_netGot[slot] || d2 > 60.0f * 60.0f)
		k = kv = 1.0f;
	else if (d2 > 6.0f * 6.0f) {
		k = 0.5f;
		kv = 1.0f;
	}
	if (!s_netGot[slot])
		rlog("net car %d: first state (%.1f m off)", slot, (double)sqrtf(d2));
	s_netGot[slot] = true;
	carsim_net_pull(c, pos, st->fwd, st->up, st->vel, st->w, k, kv);
}

bool racescene_net_own(LanRaceState* st) {
	if (!s_ready || !s_simOn)
		return false;
	memset(st, 0, sizeof *st);
	const CarSim* c = &s_sim;
	for (int k = 0; k < 3; k++) {
		st->pos[k] = c->pos[k];
		st->fwd[k] = c->R[0][k];
		st->up[k] = c->R[2][k];
		st->vel[k] = c->v[k];
		st->w[k] = c->w[k];
	}
	const CarSimInput* in = &s_netPin;
	const float steer = in->steer < -1.0f ? -1.0f : in->steer > 1.0f ? 1.0f : in->steer;
	st->steer = (int16_t)(steer * 32767.0f);
	st->thr = (uint8_t)(clamp01(in->throttle) * 255.0f + 0.5f);
	st->brake = (uint8_t)(clamp01(in->brake) * 255.0f + 0.5f);
	st->flags = (in->ebrake > 0.5f ? LANRACE_ST_EBRAKE : 0) | (in->nitrous ? LANRACE_ST_NITROUS : 0) |
	            (in->manual ? LANRACE_ST_MANUAL : 0) | (car_is_blinking(0) ? LANRACE_ST_BLINKING : 0);
	const RacingCar* rc = race_car(&s_race, 0);
	if (rc && rc->finishReason != 0)
		st->flags |= LANRACE_ST_FINISHED;
	st->gear = (int8_t)carsim_gear(c);
	st->rpm = (uint16_t)(c->displayRpm > 0.0f ? c->displayRpm : 0.0f);
	st->lap = rc && rc->lapsDone > 0 ? (uint8_t)rc->lapsDone : 0;
	const float ds = s_race.params.drift ? drift_player_score() : 0.0f;
	st->score = ds > 0.0f ? (u32)ds : 0;
	return true;
}

void racescene_net_left(int slot) {
	if (slot < 1 || slot >= RACE_MAX_CARS || !s_netPuppet[slot])
		return;
	s_netLeft[slot] = true;
	memset(&s_netIn[slot], 0, sizeof s_netIn[slot]);
	s_netIn[slot].brake = 1.0f;
	rlog("net car %d: its console left -- it stops", slot);
}

void racescene_net_finish(int slot, u32 ms, u32 score) {
	if (slot < 1 || slot >= RACE_MAX_CARS || !s_netPuppet[slot])
		return;
	s_netFinishMs[slot] = (int)ms;
	s_netScore[slot] = score;
	rlog("net car %d: finished in %u ms (score %u)", slot, (unsigned)ms, (unsigned)score);
}

int racescene_own_finish_ms(void) {
	const RacingCar* rc = s_ready ? race_car(&s_race, 0) : NULL;
	if (!rc || rc->finishReason == 0 || s_race.stage < RACE_STAGE_RACING)
		return -1;
	return rc->raceTime / 4;  // 4000 ticks a second
}

void racescene_set_intro_nis(bool on) {
	s_introWanted = on;
}

void racescene_set_jump_cam(int slider) {
	s_jumpSlider = slider;
}

// Car::FinishMovement's jump camera (jumpcam.c), on last frame's car. Returns the world's
// timestep: World::GetTimestep's dt x the time scale (0.4 in zones 6 and 7).
static float jump_cam_step(float dt) {
	if (!s_simOn)
		return dt;
	JumpCamCar c;
	memset(&c, 0, sizeof c);
	carsim_position(&s_sim, c.pos);
	carsim_velocity(&s_sim, c.vel);
	c.speed = carsim_speed(&s_sim);
	c.wheelsOnGround = carsim_wheels_on_ground(&s_sim);
	c.restHeight = carsim_rest_height(&s_sim);
	c.downforce = s_sim.info.mass > 0.0f ? 0.3f * c.speed * (s_sim.info.a1 + s_sim.info.a2) / s_sim.info.mass : 0.0f;
	c.wild = s_sim.dampMode == 1;
	c.slider = s_jumpSlider;
	// RequestZone: not a drift race (TheRaceParameters +0x64 / r13-0x7a58) or a smokeshow (+0x68 /
	// r13-0x7a5c: none here), the coordinator Racing (4), no NIS (one player here). PORT: nor with
	// the debug camera on.
	c.allowed = !s_race.params.drift && s_rcState == RC_RACE_IN_PROGRESS && !s_nisOn && !s_debugCam;
	c.track = s_track;
	c.route = s_routeOn ? tr_location_route(&s_route) : NULL;
	c.point = s_routeOn ? tr_location_point(&s_route) : NULL;
	c.line = s_carClass;
	c.backwards = s_route.direction == 1;
	const int was = jumpcam_zone();
	// CheckForWildCollision's crash camera (collworld.c's `crash`): the player's car (a human's)
	// in a hard two-car hit (35 or more) that put it in DampeningMode 1, not in a drift race (the
	// jump camera's `allowed`). When IsJumpCamAvailable passes and RequestZone(6) takes it, the
	// car's damage goes to full and shows (SetDamageToFull 0x8006d96c,
	// SetVisibleDamageEnabled(1)); else CleanUpJumpCam (nothing kept here).
	for (int i = 0; i < CW_MAX_CARS; i++)
		if (s_big->coll.wild[i]) {
			s_big->coll.wild[i] = false;
			rlog("wild collision: car %d in DampeningMode 1", i);
		}
	if (s_dbgCrash && !s_dbgCrashDone && race_ticks_to_seconds(s_race.raceTime) >= 5.0f) {
		s_dbgCrashDone = true;  // PORT test hook (DebugDamage=3)
		s_big->coll.crash[0] = true;
		carsim_set_dampen_mode(&s_sim, 1);  // as the wild collision would
		c.wild = true;
		rlog("PORT test hook: DebugDamage=3 -- a hard two-car hit for car 0");
	}
	const bool crash = s_big->coll.crash[0];
	memset(s_big->coll.crash, 0, sizeof s_big->coll.crash);
	if (crash) {
		if (!jumpcam_crash(&c)) {
			rlog("crash camera: refused (zone %d, slider %d, allowed %d)", jumpcam_zone(), c.slider, (int)c.allowed);
		} else {
			rlog("crash camera: car 0's damage to full");
			if (s_dmgOn[0]) {
				cardamage_full(&s_dmg[0]);
				s_dmg[0].visible = true;
				damage_apply(0);
			}
		}
	}
	const int clears = jumpcam_clears();
	const float sdt = jumpcam_update(&c, dt);
	// ClearZone 0x8002d8d8: a car in DampeningMode 1 (Car +0x38) not totalled (+0x85c) leaving
	// zone 6 or 7 gets SetDamageToZero (RepairAllDamage, RethinkDamage) and
	// SetVisibleDamageEnabled(0): the crash camera's full damage lasts only for the shot.
	if (jumpcam_clears() != clears && s_sim.dampMode == 1 && !s_in[0].dragOut && s_dmgOn[0]) {
		cardamage_zero(&s_dmg[0]);
		damage_apply(0);
		s_dmg[0].visible = false;
	}
	const int zone = jumpcam_zone();
	if (zone != was)
		ugengine_jump_zone(zone);  // MixUpdate: mix type 7 in zones 6 and 7
	return sdt;
}

void racescene_debug_countdown_step(float secs) {  // PORT test hook
	if (secs > 0.0f) {
		s_race.countdownStep = secs;
		rlog("PORT test hook: DebugCountdownStep -- %.2f s per countdown number", secs);
	}
}

// RCStatePostRaceCallback 0x80022978's message 1 resumes the post-race screens (main.c); its
// zeroing of the cars' damage is at EnterPostRace above, its camera movers ending_nis_setup's.
bool racescene_post_race(void) {
	return s_ready && s_rcState == RC_POST_RACE;
}

const RaceStats* racescene_stats(void) {
	return s_ready && (s_rcState == RC_POST_RACE || s_rcNext == RC_POST_RACE) ? &s_stats : NULL;
}

void racescene_frame_ms(float out[7]) {
	out[4] = ticks_ms(s_fSound);
	out[5] = ticks_ms(s_fSoundAmb);
	out[6] = ticks_ms(s_fSoundUg);
	out[0] = ticks_ms(s_fStep);
	out[1] = ticks_ms(s_fPage);
	out[2] = ticks_ms(s_fWorld);
	out[3] = ticks_ms(s_fCars);
}

bool racescene_loading(void) {
	return s_ready && s_rcState == RC_LOADING && s_rcNext != RC_POST_RACE;
}

bool racescene_finish_loading(void) {
	return s_ready && s_rcState == RC_LOADING && s_rcNext == RC_POST_RACE;
}

// PORT (the user, 2026-11-26: a finished race goes to the loading screen and frees what only the
// race used, then the ending NIS and the post-race screens).
// Under the finish's loading screen: the traffic cars' models (MakeAllTrafficCarsDisappear hid
// them; their sim and collision stay until racescene_free) and the live effects. The track, the
// racers' cars, the sky and the world objects stay: the ending NIS and the results draw them.
void racescene_finish_release(void) {
	if (!s_ready)
		return;
	int n = 0;
	for (int i = 0; i < TRAFFIC_MAX; i++)
		if (s_tCar[i]) {
			carrender_free(s_tCar[i]);
			s_tCar[i] = NULL;
			n++;
		}
	particles_kill_all();
	rlog("finish: %d traffic model(s) and the live effects freed", n);
}

void racescene_free(void) {
	carrender_set_grid(true);  // the front end's car keeps its grid
	carrender_set_in_game(false);
	carrender_set_min_lod(0);
	nis_free();
	s_nisOn = s_nisCamOn = s_endOn = s_nisTail = false;
	memset(s_nisPrevOk, 0, sizeof(s_nisPrevOk));
	ugengine_stop();
	ugengine_post_race(false);
	mixmgr_init(MIX_PAUSE);  // back to the front end's mix (LoadAemsFrontEnd)
	ambstream_stop();
	flares_free();  // before carshadow_free: it borrows carshadow's pack
	worldflares_free();
	tracklights_free();
	skids_free();
	trails_free();
	smear_free();
	carshadow_free();
	particles_free();  // KillAllActiveEffects (CleanupAfterRace), then the textures
	worldobj_free();
	smokeable_free();  // before trackworld_free: its hulls are in the TRACKB
	s_collOn = false;
	if (s_bodyOn)
		coll_car_body_free(&s_body);
	s_bodyOn = false;
	if (s_cvBuf) {
		coll_unload(s_cvBuf);
		free(s_cvBuf);
		s_cvBuf = NULL;
	}
	s_simOn = false;
	for (int i = 0; i < RACE_MAX_CARS; i++) {
		if (s_oppCollOn[i])
			coll_car_body_free(&s_oppBody[i]);
		s_oppCollOn[i] = false;
		if (s_oppCvBuf[i]) {
			coll_unload(s_oppCvBuf[i]);
			free(s_oppCvBuf[i]);
			s_oppCvBuf[i] = NULL;
		}
	}
	memset(s_oppOn, 0, sizeof(s_oppOn));
	traffic_free();
	envmap_destroy(s_env);
	model3d_set_wet(NULL, NULL);
	if (s_wetTarget)
		C3D_RenderTargetDelete(s_wetTarget);
	s_wetTarget = NULL;
	if (s_wetTexOk)
		C3D_TexDelete(&s_wetTex);
	s_wetTexOk = false;
	if (s_rvmTarget)
		C3D_RenderTargetDelete(s_rvmTarget);
	s_rvmTarget = NULL;
	if (s_rvmTexOk)
		C3D_TexDelete(&s_rvmTex);
	s_rvmTexOk = false;
	s_rvmOn = s_rvmDrawn = false;
	s_env = NULL;
	model3d_set_car_env(NULL, NULL);
	skyrender_free();
	trackworld_free();
	for (int i = 0; i < RACE_MAX_CARS; i++) {
		carrender_free(s_car[i]);
		s_car[i] = NULL;
	}
	window_textures_free();
	s_numCars = 0;
	s_ready = false;
	free(s_big);
	s_big = NULL;
}

bool racescene_ready(void) {
	return s_ready;
}

// JoyHandler (0x8009619c), digital events: pressed sets the value, released clears it.
static void cam_input(u32 held) {
	circlePosition cp;
	hidCircleRead(&cp);
	const int half = 0x9c / 2;  // the circle pad's reach is about 0x9c
	s_cam.yawRate = cp.dx < -half ? 11000 : cp.dx > half ? (s16)0xd508 : 0;      // TURN_LEFT / TURN_RIGHT
	s_cam.pitchRate = cp.dy > half ? 11000 : cp.dy < -half ? (s16)0xd508 : 0;    // TURN_UP / TURN_DOWN
	s_cam.up = (held & KEY_R) ? 7.5f : (held & KEY_L) ? -7.5f : 0.0f;            // MOVE_UP / MOVE_DOWN
	if (held & (KEY_DUP | KEY_DDOWN)) {                                          // MOVE_FWD / MOVE_BACK
		s_cam.fwd = (held & KEY_DUP) ? 30.0f : -30.0f;
		s_cam.in = 0.0f;
	} else
		s_cam.fwd = s_cam.in = 0.0f;
	s_cam.strafe = (held & KEY_DLEFT) ? 30.0f : (held & KEY_DRIGHT) ? -30.0f : 0.0f;  // MOVE_LEFT / _RIGHT
	s_cam.turbo = (held & KEY_A) != 0;
	s_cam.superTurbo = (held & KEY_X) != 0;
	s_cam.slow = (held & KEY_Y) != 0;
}

// The speed scale Update gives a move: SuperTurbo, else Turbo, then Slow; x the frame time.
static float cam_scale(float v, float dt) {
	v *= s_cam.superTurbo ? DBG_SUPER_TURBO : s_cam.turbo ? DBG_TURBO : 1.0f;
	v *= dt;
	if (s_cam.slow)
		v *= DBG_SLOW;
	return v;
}

// DebugWorldCameraMover::Update (0x80096650), less the marker jump and JumpToPosition (debug
// menu tweakers).
static void cam_update(float dt) {
	float d[3] = { s_cam.look[0] - s_cam.eye[0], s_cam.look[1] - s_cam.eye[1], s_cam.look[2] - s_cam.eye[2] };
	u32 yaw = batan(d[0], d[1]);
	// Update reads +0x3c as an int: either rate (the s16s at +0x3c and +0x3e), or +0x2c.
	if (s_cam.yawRate || s_cam.pitchRate || s_cam.up != 0.0f) {
		yaw = (yaw + (u32)(int)((float)s_cam.yawRate * dt)) & 0xffff;
		const float horiz = sqrtf(d[0] * d[0] + d[1] * d[1]);
		u32 pitch = ((u32)batan(horiz, d[2]) + (u32)(int)((float)s_cam.pitchRate * dt)) & 0xffff;
		if (pitch - 0x3ff7u < 0x4009u)
			pitch = 0x3ff6;
		if (((pitch - 0x8000u) & 0xffff) < 0x400au)
			pitch = 0xc00a;
		s_cam.eye[2] += cam_scale(s_cam.up, dt);
		const float cp = cosf((float)pitch * BANGLE_TO_RAD) * DBG_LOOK_DIST;
		s_cam.look[0] = cp * cosf((float)yaw * BANGLE_TO_RAD) + s_cam.eye[0];
		s_cam.look[1] = cp * sinf((float)yaw * BANGLE_TO_RAD) + s_cam.eye[1];
		s_cam.look[2] = sinf((float)pitch * BANGLE_TO_RAD) * DBG_LOOK_DIST + s_cam.eye[2];
	}
	if (s_cam.fwd != 0.0f) {
		const float v = cam_scale(s_cam.fwd, dt);
		const float x = cosf((float)yaw * BANGLE_TO_RAD) * v, y = sinf((float)yaw * BANGLE_TO_RAD) * v;
		s_cam.eye[0] += x;
		s_cam.look[0] += x;
		s_cam.eye[1] += y;
		s_cam.look[1] += y;
	}
	if (s_cam.in != 0.0f) {
		const float v = cam_scale(s_cam.in, dt);
		float e[3] = { s_cam.look[0] - s_cam.eye[0], s_cam.look[1] - s_cam.eye[1], s_cam.look[2] - s_cam.eye[2] };
		const float l = sqrtf(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
		for (int k = 0; k < 3 && l > 0.0f; k++) {
			s_cam.eye[k] += e[k] / l * v;
			s_cam.look[k] += e[k] / l * v;
		}
	}
	if (s_cam.strafe != 0.0f) {
		const float v = cam_scale(s_cam.strafe, dt);
		const u32 a = (yaw + 0x4000) & 0xffff;
		const float x = cosf((float)a * BANGLE_TO_RAD) * v, y = sinf((float)a * BANGLE_TO_RAD) * v;
		s_cam.eye[0] += x;
		s_cam.look[0] += x;
		s_cam.eye[1] += y;
		s_cam.look[1] += y;
	}
}

// Car::IsBlinking 0x80026914: StartBlinking's WorldTimer (+0x86c) is set and less than its
// length (+0x870) has gone by (ticks x 0.00025, 0x8026a210).
static bool car_is_blinking(int i) {
	if (s_blinkStart[i] == 0 || s_blinkStart[i] == 0x7fffffff)
		return false;
	return (float)(s_clock.timer - s_blinkStart[i]) * 0.00025f < s_blinkLen[i];
}

// ActualReadJoystickData 0x800124d4's PADClamp 0x801e2f48: the GameCube stick's inner 15 of its
// 72 reach reads 0 and the rest is scaled to the full range, so a stick resting a little off centre
// steers nothing. PORT: the same share of the circle pad's 150 reach. Without it the circle pad's
// resting offset steered the car: at low speed the steering's range turns it past DoSteering's
// 1 degree snap to 0, at high speed (a narrow range) it stays under it.
#define STICK_REACH 150
#define STICK_DEAD (STICK_REACH * 15 / 72)
static float stick_clamp(int v) {
	const int a = v < 0 ? -v : v;
	if (a <= STICK_DEAD)
		return 0.0f;
	const float f = (float)(a - STICK_DEAD) / (float)(STICK_REACH - STICK_DEAD);
	return v < 0 ? -f : f;
}

// RealDriver's JoyHandler values from the pad (PORT: the buttons in the header comment).
static void drive_input(u32 held, u32 down, CarSimInput* in) {
	memset(in, 0, sizeof(*in));
	circlePosition cp;
	hidCircleRead(&cp);
	float st = -stick_clamp(cp.dx);  // left is +
	static int s_logged;  // the pad's resting reading, once a run (a worn pad sits off 0)
	if (s_logged < 1 && !held) {
		s_logged++;
		rlog("pad: circle pad at rest %d %d (dead zone %d)", cp.dx, cp.dy, STICK_DEAD);
	}
	if (held & controls_keys(CTL_STEER_LEFT))
		st = 1.0f;
	else if (held & controls_keys(CTL_STEER_RIGHT))
		st = -1.0f;
	in->steer = st > 1.0f ? 1.0f : st < -1.0f ? -1.0f : st;
	in->throttle = (held & controls_keys(CTL_THROTTLE)) ? 1.0f : 0.0f;
	in->brake = (held & controls_keys(CTL_BRAKE)) ? 1.0f : 0.0f;
	in->ebrake = (held & controls_keys(CTL_EBRAKE)) ? 1.0f : 0.0f;
	in->shiftUp = (down & controls_keys(CTL_SHIFT_UP)) != 0;
	in->shiftDown = (down & controls_keys(CTL_SHIFT_DOWN)) != 0;
	// PORT: the buttons (retail: JoyE's event 0xab). Player::RacingJoyHandler 0x80032c40 turns the
	// press into Player +0x124's toggle in a smokeshow (TheRaceParameters +0x68 / r13 -0x7a5c); no
	// nitrous in a drift race (+0x64 / r13 -0x7a58). A drag race keeps it (and its x1.5 kick,
	// carsim's engine_total).
	in->nitrous = (held & controls_keys(CTL_NITROUS)) != 0 && !s_race.params.drift;
}

static void handle_reset(void);

// Player +0x2c: the drive camera POVs ChangeCameraMover cycles through (cPlayerSettings, as main.c's
// Favorite Drive Camera table: bumper, hood, close and far chase).
static const int k_povList[4] = { 0, 1, 2, 4 };

// Player::RacingJoyHandler 0x80032c40, joy event 0x75 (change camera) on its press:
// CycleDriveCameraPovType 0x8002db30 -- the next of Player +0x2c's four POVs after the current one
// (povType % 5), wrapping after the fourth; outside a drift race the fourth (the far chase) is
// skipped; a POV past 5, or 3, is 0; the camera mover takes it when the car's CameraInfo has it
// (GetPov). Retail gates the press on the camera mover being the drive camera; PORT: also the race
// in progress, no NIS, not the debug camera.
static void player_camera_button(u32 down) {
	if (!(down & controls_keys(CTL_CAMERA)) || !s_simOn || s_debugCam || s_nisOn ||
	    s_rcState != RC_RACE_IN_PROGRESS)
		return;
	int at = -1;
	for (int i = 0; i < 4; i++)
		if (k_povList[i] == s_dcam.povType % 5)
			at = i;
	at++;
	if (at > 3)
		at = 0;
	if (!s_race.params.drift && at == 3)
		at = 0;
	int pov = k_povList[at];
	if (pov > 5 || pov == 3)
		pov = 0;
	DriveCamPov p;
	if (drivecam_get_pov(s_dcam.cameraInfo, pov, &p))
		drivecam_set_pov(&s_dcam, pov);
	rlog("camera: change camera -- POV %d%s", pov, s_dcam.povType == pov ? "" : " (the car has none)");
}

// Player +0x20, the HUD mode CycleHud 0x8002e210 steps (joy event 0xaa, RacingJoyHandler with
// Player +0x4c set): one player's list is { 0, 1, 3, 2 } (0x8026aa18): full, the map alone, the
// gauges alone, none (DetermineHudFeatures 0x8002e480's racing branch; main.c hud_features).
static void player_hud_button(u32 down) {
	if (!(down & controls_keys(CTL_HUD)) || !s_simOn || s_debugCam || s_nisOn)
		return;
	static const int k_list[4] = { 0, 1, 3, 2 };
	int at = 0;
	for (int i = 0; i < 4; i++)
		if (k_list[i] == s_hudMode)
			at = i;
	s_hudMode = k_list[(at + 1) % 4];
	rlog("HUD: cycle -- mode %d", s_hudMode);
}

int racescene_hud_mode(void) {
	return s_hudMode;
}

// A drag race's player car is steered by a DragController (DragController::__ct 0x80061d20, its
// DragDriver takes the pad's throttle / brakes): EnableCrazyOtherNewDragRaceSteering (hold mode).
// The JoyHandler 0x800655xx: holding a steer sets the state (+0x4e4) 0 / 1, each Think
// (0x80061f70) then ChangeLaneNumber(-6 / +6) (0x800620cc): from the nearest traffic lane, up to
// six lanes that way that CanChangeDrivingLine allows -- the outermost lane. Letting go sets state 2:
// LockOnToNearestTrafficLane (0x80062040) every Think. No change before the car has gone
// MinDistanceBeforeSteeringAllowed (2 m, Car +0x3b4). PORT: AICarController's drive-to-target is a
// pursuit of the lane 15..30 m ahead, the lanes are picked by their offset.

// PORT test hook (DebugAutoDrive in a drag race): dodge the traffic as a player would, by holding
// left / right (drag_steer's states 0 / 1) while a traffic car is in the lane ahead, toward the
// side that has a lane and the fewer cars ahead; let go (the nearest lane) once it is clear. The
// look-ahead grows with speed (oncoming cars close fast).
static float autodrive_dodge(void) {
	static int side;     // +1 left, -1 right, 0 none
	static float hold;   // seconds the current dodge is kept at least
	float v[3], p[3];
	carsim_velocity(&s_sim, v);
	carsim_position(&s_sim, p);
	const float sp = sqrtf(v[0] * v[0] + v[1] * v[1]);
	if (hold > 0.0f)
		hold -= 1.0f / 60.0f;
	if (sp < 2.0f)
		return side = 0, 0.0f;
	const float fx = v[0] / sp, fy = v[1] / sp;
	const float look = fminf(30.0f + 2.5f * sp, 170.0f);
	const TrafficWorld* t = &s_big->traffic;
	bool threat = false;
	int busy[2] = { 0, 0 };  // cars ahead in the left / right lanes
	for (int i = 0; i < t->numCars; i++) {
		const TrafficCar* tc = t->car[i];
		if (!tc || !tc->placed || tc->mode == TRAFFIC_MOVE_NONE || !tc->sim)
			continue;
		const float* q = tc->mode == TRAFFIC_MOVE_KINEMATIC ? tc->mvPos : tc->sim->pos;
		const float dx = q[0] - p[0], dy = q[1] - p[1];
		const float ahead = dx * fx + dy * fy, lat = dx * -fy + dy * fx;  // lat > 0: left
		if (ahead < -3.0f || ahead > look)
			continue;
		if (fabsf(lat) < 2.6f)
			threat = true;
		else if (fabsf(lat) < 7.5f && ahead < look * 0.6f)
			busy[lat > 0.0f ? 0 : 1]++;
	}
	if (!threat && hold <= 0.0f)
		return side = 0, 0.0f;
	if (threat && side == 0) {
		const bool canL = s_dragLanesLeft > 0, canR = s_dragLanesRight > 0;
		if (canL && (!canR || busy[0] < busy[1] || (busy[0] == busy[1] && s_dragLanesLeft >= s_dragLanesRight)))
			side = 1;
		else if (canR)
			side = -1;
		if (side != 0) {
			hold = 1.0f;
			rlog("DebugAutoDrive: dodge %s (busy %d / %d, lanes %d / %d)", side > 0 ? "left" : "right", busy[0],
			     busy[1], s_dragLanesLeft, s_dragLanesRight);
		}
	}
	return (float)side;
}

static void drag_steer(CarSimInput* in) {
	if (!s_routeOn)
		return;
	TrackRoute* route = tr_location_route(&s_route);
	TrackRoutePoint* pt = tr_location_point(&s_route);
	if (!route || !pt)
		return;
	TrackRouteCar rc;
	fill_route_car(&rc);
	// PORT (the user, 2026-11-24): the race's way along the route (the track path's direction,
	// DetectWrongWay's), not the car's: spun round by a crash, the car's own direction led the
	// pursuit back to the start line with WRONG WAY up.
	int dir = tr_location_direction(&rc);
	const TrackRoutePoint* ahead = tr_route_get_relative_point(route, pt, true);
	const TrackRoutePoint* behind = ahead ? pt : tr_route_get_relative_point(route, pt, false);
	if (!ahead)
		ahead = pt;
	if (behind && ahead != behind) {
		const float fx = ahead->pos[0] - behind->pos[0], fy = ahead->pos[1] - behind->pos[1];
		dir = fx * s_tpc[0].dir[0] + fy * s_tpc[0].dir[1] >= 0.0f ? 0 : 1;
	}
	float p[3], v[3];
	carsim_position(&s_sim, p);
	carsim_velocity(&s_sim, v);
	const float sp = sqrtf(v[0] * v[0] + v[1] * v[1]);
	const float sgn = dir == 1 ? -1.0f : 1.0f;  // the travel's right in the route's forward frame
	const int want = carsim_distance(&s_sim) < 2.0f ? 2 : in->steer > 0.3f ? 0 : in->steer < -0.3f ? 1 : 2;
	if (want != s_dragLaneState || s_dragLane < 0) {
		s_dragLaneState = want;
		rlog("drag steering: state %d", want);
	}
	const int first = dir == 1 ? TR_LINE_TRAFFIC_BWD : TR_LINE_TRAFFIC_FWD;
	int lane = tr_get_nearest_traffic_lane(p, pt, dir, 0xff, 0xff);
	if (lane < 0)
		return;
	if (s_dragLaneState != 2) {
		float best = -1e9f;
		for (int l = first; l < first + 6; l++) {
			if (!route->hasLine[l])
				continue;
			const float side = sgn * tr_point_get_forwards_driving_line_offset(pt, l);
			const float score = s_dragLaneState == 0 ? -side : side;  // 0: left, 1: right
			if (score > best) {
				best = score;
				lane = l;
			}
		}
	}
	s_dragLane = lane;
	s_dragLanesLeft = s_dragLanesRight = 0;
	const float mine = sgn * tr_point_get_forwards_driving_line_offset(pt, lane);
	for (int l = first; l < first + 6; l++) {
		if (!route->hasLine[l] || l == lane)
			continue;
		const float side = sgn * tr_point_get_forwards_driving_line_offset(pt, l);
		if (side < mine - 0.5f)
			s_dragLanesLeft++;
		else if (side > mine + 0.5f)
			s_dragLanesRight++;
	}
	// The pursuit point: the route point >= 15 m (0.5 s, up to 30 m) ahead, at the lane's offset.
	const float look = sp * 0.5f < 15.0f ? 15.0f : sp * 0.5f > 30.0f ? 30.0f : sp * 0.5f;
	const TrackRoutePoint* q = pt;
	for (int n = 0; n < 64; n++) {
		const float dx = q->pos[0] - p[0], dy = q->pos[1] - p[1];
		if (dx * dx + dy * dy >= look * look)
			break;
		const TrackRoutePoint* nx = tr_route_get_relative_point(route, q, dir != 1);
		if (!nx)
			break;
		q = nx;
	}
	float t[3];
	tr_point_get_forward_position3(q, t, 0.0f, tr_point_get_forwards_driving_line_offset(q, lane));
	const float tx = t[0] - p[0], ty = t[1] - p[1];
	const float tl = sqrtf(tx * tx + ty * ty);
	in->steer = 0.0f;
	if (sp > 1.0f && tl > 0.1f) {
		const float c = (v[0] * ty - v[1] * tx) / (sp * tl);
		in->steer = c * 4.0f > 1.0f ? 1.0f : c * 4.0f < -1.0f ? -1.0f : c * 4.0f;
		if (v[0] * tx + v[1] * ty < 0.0f)  // PORT: the point behind (facing the wrong way): full lock
			in->steer = c < 0.0f ? -1.0f : 1.0f;
	}
}

// The player's car before the move: the race's stage gates it (below stage 4 the driver is held
// on the grid; the countdown's 2..3 is the mover's start-line lurch) and RealDriver's controls
// go in `in`. False: no car (the debug camera's world).
static bool player_pre(u32 held, u32 down, CarSimInput* in, float dt) {
	if (!s_simOn)
		return false;
	const int stage = s_race.stage;
	carsim_set_race_state(&s_sim, stage);
	carsim_set_hold(&s_sim, stage < RACE_STAGE_RACING || s_endOn);
	carsim_set_idle(&s_sim, stage < RACE_STAGE_COUNTDOWN || s_endOn);  // PORT: no revving in a NIS (#104)
	carsim_set_blinking(&s_sim, car_is_blinking(0));
	if (s_debugCam)
		memset(in, 0, sizeof(*in));
	else
		drive_input(held, down, in);
	s_playerAiDriving = false;
	if (s_playerAiOn && s_race.finishFrame[0] == 0 && dt > 0.0f) {  // a 0 step NaNs the PID (opponents_pre)
		AiCar* a = &s_playerAi;
		if (stage >= RACE_STAGE_RACING && !s_playerAiGo) {  // Race::CanAICarsStartDriving's GO
			ai_set_start_line(a, false);
			s_playerAiGo = true;
		}
		for (int k = 0; k < s_race.numCars; k++)
			if (s_race.cars[k].car == 0) {
				a->lapsDone = s_race.cars[k].lapsDone;
				a->progress = s_race.cars[k].progress;
				a->rank = s_race.cars[k].rank;
			}
		a->wallContact = s_bodyOn && coll_world_car_touches_wall(&s_big->coll, 0);
		a->wallHit = s_bodyOn && coll_world_car_hit_wall(&s_big->coll, 0, 0.2f, 10.0f);
		ai_collisions(a, 0, &s_sim, s_bodyOn ? &s_body : NULL);
		ai_step(a, dt);
		// No nitrous in a drift race (drive_input never sets it there; retail has no AI racer in
		// one): the test hook's AI starts its own burns, so they stop here.
		if (s_race.params.drift && carsim_nitrous_on(&s_sim))
			carsim_stop_nitrous(&s_sim);
		s_playerAiDriving = true;
		if (s_sim.resetRequest && stage >= RACE_STAGE_RACING) {  // the AI's PleaseResetMeLater
			rlog("DebugAutoDrive: the AI asked for a reset");
			s_sim.resetRequest = false;
			handle_reset();
			ai_just_reset(a);
		}
	}
	if (s_dbgAutoDrive && stage >= RACE_STAGE_RACING) {
		// PORT test hook: steer the velocity at the route's centre 25 m ahead, throttle up to
		// 32 m/s (~72 mph) -- drag races, and any race the AI cannot drive (no routes).
		float v[3], p[3];
		carsim_velocity(&s_sim, v);
		carsim_position(&s_sim, p);
		const float sp = sqrtf(v[0] * v[0] + v[1] * v[1]);
		in->throttle = sp < 32.0f || s_drag ? 1.0f : 0.0f;  // a drag race: flat out
		in->steer = 0.0f;
		// Stuck (the path's centre line can be a median: trees, kerbs; or pinned against a
		// barrier, still creeping at a few mph): under 3 m/s for 3 s, or under 5 m of track
		// progress in 5 s, the reset button, as a player would.
		static float stuck, noProgress, progressFrom;
		stuck = sp < 3.0f ? stuck + 1.0f / 60.0f : 0.0f;
		const float dist = s_tpc[0].dist;
		if (noProgress == 0.0f || fabsf(dist - progressFrom) > 5.0f) {
			progressFrom = dist;
			noProgress = 1.0f / 60.0f;
		} else
			noProgress += 1.0f / 60.0f;
		if (stuck > 3.0f || noProgress > 5.0f) {
			rlog("DebugAutoDrive: %s -- reset", stuck > 3.0f ? "under 3 m/s for 3 s" : "under 5 m of progress in 5 s");
			stuck = noProgress = 0.0f;
			handle_reset();
			if (s_playerAiOn)
				ai_just_reset(&s_playerAi);
		}
		if (s_playerAiDriving)
			goto auto_done;  // the AI's controls, not the steering below
		if (sp > 2.0f && s_tpc[0].closest) {
			TrackPathCoord la = s_tpc[0];
			tp_coord_update_dist(&la, s_tpc[0].dist + 25.0f, 0.0f);
			const float tx = la.pos[0] - p[0], ty = la.pos[1] - p[1];
			const float tl = sqrtf(tx * tx + ty * ty);
			if (tl > 0.1f) {
				const float c = (v[0] * ty - v[1] * tx) / (sp * tl);
				in->steer = c * 2.5f > 1.0f ? 1.0f : c * 2.5f < -1.0f ? -1.0f : c * 2.5f;
			}
		}
		// In a drift race, the e-brake into a hard turn above 15 m/s, so the car slides (the
		// DRIFT moment's test); elsewhere nitrous held above 20 m/s (the burn and the gauge).
		if (s_race.params.drift)
			in->ebrake = sp > 15.0f && fabsf(in->steer) > 0.6f ? 1.0f : 0.0f;
		else
			in->nitrous = sp > 20.0f;
		// A drag race's box is manual: up-shift at the gear's optimal rpm (the perfect shift).
		// Not out of neutral: the GO's SetLowGear does that (a player's pad does not either).
		if (s_race.params.drag) {
			const int g = carsim_gear(&s_sim);
			static int wait;
			if (wait > 0)
				wait--;
			else if (g >= 2 && carsim_rpm(&s_sim) >= carsim_optimal_shift_up(&s_sim, g) - 50.0f) {
				in->shiftUp = true;
				wait = 30;
			}
		}
	}
auto_done:
	if (s_drag && !s_debugCam && stage >= RACE_STAGE_RACING) {
		if (s_dbgAutoDrive)
			in->steer = autodrive_dodge();  // the test hook: dodge traffic, else the nearest lane
		drag_steer(in);
	}
	in->manual = s_manual;
	// Player::SetFinishedRacing 0x8002b534 (0x8002b6c4): StopNitrous once the player has finished.
	if (s_race.finishFrame[0] != 0) {
		// Race::FinishCar 0x800368b0 (0x80036a84): Player::SetInputMode(0), the pad no longer
		// drives. PORT (the user's request, 2026-11-14: "Car should be on emergency brake (e-brake)
		// when race ends, just like UG2"): the car then holds the e-brake, no throttle or steering.
		// Retail UG1 instead hands the car to the AI (Car::SetControlMode(3), 0x80036a90) with
		// AIActionEndOfRace (0x80055e08), which steers along the route at desired speed 0 and
		// never sets the e-brake (its CleanUp's SetJStop(false) 0x80055fec is the only call).
		const bool manual = in->manual;
		memset(in, 0, sizeof(*in));
		in->manual = manual;
		in->ebrake = 1.0f;
		if (!s_nosStopped) {
			carsim_stop_nitrous(&s_sim);
			s_nosStopped = true;
			rlog("the player finished at %.1f mph -- pad off, e-brake on (PORT, as UG2)",
			     (double)(s_sim.speed * 2.23694f));
		}
	}
	return true;
}

// Car::Think 0x8002491c, Car +0x464 for every car that moves this frame: CalculateDraftFactor
// 0x80024864 sums carsim_draft_from over the World's other cars (the racers, then the traffic),
// stopping at 0.9 (s__fff_f_8026a054) and clamped to it. A kinematic traffic car is at its
// TrafficMover's x, y, moving at its speed along its heading.
static void drafts_update(const CwCarStep st[CW_MAX_CARS]) {
	float pos[CW_MAX_CARS][3], vel[CW_MAX_CARS][3];
	bool on[CW_MAX_CARS];
	for (int k = 0; k < CW_MAX_CARS; k++) {
		on[k] = false;
		const CarSim* c = NULL;
		const TrafficCar* tc = NULL;
		if (k < RACE_MAX_CARS) {
			if (k == 0)
				c = st[0].sim;
			else if (k < s_numCars && s_oppOn[k])
				c = &s_oppSim[k];
		} else if (k - RACE_MAX_CARS < s_numTraffic) {
			tc = &s_big->tcar[k - RACE_MAX_CARS];
			if (!tc->placed || !tc->sim || tc->mode == TRAFFIC_MOVE_NONE)
				continue;
			if (tc->mode == TRAFFIC_MOVE_KINEMATIC) {
				pos[k][0] = tc->mvPos[0];
				pos[k][1] = tc->mvPos[1];
				pos[k][2] = tc->sim->pos[2];
				vel[k][0] = cosf(tc->mvHeading) * tc->mvSpeed;
				vel[k][1] = sinf(tc->mvHeading) * tc->mvSpeed;
				vel[k][2] = 0.0f;
				on[k] = true;
				continue;
			}
			c = tc->sim;
		}
		if (!c)
			continue;
		carsim_position(c, pos[k]);
		carsim_velocity(c, vel[k]);
		on[k] = true;
	}
	for (int k = 0; k < CW_MAX_CARS; k++) {
		if (!st[k].sim || !on[k])
			continue;
		float f = 0.0f;
		for (int o = 0; o < CW_MAX_CARS && f < 0.9f; o++)
			if (o != k && on[o])
				f += carsim_draft_from(pos[k], pos[o], vel[o]);
		carsim_set_draft(st[k].sim, f < 0.9f ? f : 0.9f);
	}
	// PORT: the log, once a second while the player drafts
	static int s_draftLog;
	if (st[0].sim && st[0].sim->draft > 0.0f && ++s_draftLog % 60 == 1)
		rlog("draft: player %.2f at %.1f mph", (double)st[0].sim->draft, (double)(st[0].sim->speed * 2.23694f));
}

// World::DoTimestep for every car at once (collworld.c coll_world_multi_step): each car's
// CarCollisionBody::Move (the player's with RealDriver::Drive's `pin`; an AI car's controls were
// set by ai_step; an opponent with no AI stands, zero controls), then DoTimestepCollisions over
// the track and the other cars, then each Car::FinishMovement. A car with no hull just moves.
// `pin` NULL: the player's car does not step; `opp` false: the opponents do not.
static void cars_step(float dt, const CarSimInput* pin, bool opp) {
	static const CarSimInput s_stand;  // all zero
	CwCarStep st[CW_MAX_CARS];
	memset(st, 0, sizeof st);
	if (pin) {
		st[0].sim = &s_sim;
		st[0].in = s_playerAiDriving ? NULL : pin;  // NULL: the test hook's AI drives
		st[0].probe = ground_probe;
		st[0].user = &s_probeCoord;
	}
	if (opp)
		for (int i = 1; i < s_numCars && i < CW_MAX_CARS; i++) {
			if (!s_oppOn[i])
				continue;
			st[i].sim = &s_oppSim[i];
			st[i].in = s_aiOn[i] ? NULL : s_netPuppet[i] ? &s_netIn[i] : &s_stand;  // NULL: no RealDriver::Drive
			st[i].probe = ground_probe;
			st[i].user = &s_big->oppProbe[i];
		}
	if (opp)
		traffic_steps(st);  // car slots RACE_MAX_CARS.. by each traffic car's mover
	drafts_update(st);
	const u64 t0 = svcGetSystemTick();
	// PORT: a long frame in steps no car crosses more than CW_STEP_REACH in (collworld.h): one
	// step of a 3DS race frame let the player through the construction site's barrier. The logs
	// below read the frame's contacts, so each step's stats are gathered into the last's.
	if (dt > 0.1f)
		dt = 0.1f;  // as coll_world_multi_step
	const int n = coll_world_substeps(st, dt);
	const float sdt = dt / (float)n;
	CwStats ws0, cs0[CW_MAX_CARS];
	// The world objects' bodies where their movers put them (World::DoTimestepMove's
	// WorldObjectCollisionBody::Move; PORT: their anims advance once a frame, worldobj_update).
	worldobj_coll_sync(&s_big->coll, dt);
	for (int i = 0; i < n; i++) {
		smokeable_pre_step(&s_big->coll, st, sdt);  // ConvertToSmokeable: the virgins the cars reach
		coll_world_multi_step(&s_big->coll, st, sdt);
		smokeable_update(&s_big->coll, sdt, s_sim.pos);  // Smokeable::Move
		CwStats* ws = &s_big->coll.stats;
		if (i == 0) {
			ws0 = *ws;
			for (int k = 0; k < CW_MAX_CARS; k++)
				cs0[k] = s_big->coll.car[k].stats;
			continue;
		}
		for (int k = -1; k < CW_MAX_CARS; k++) {  // -1: the world's
			CwStats* sum = k < 0 ? &ws0 : &cs0[k];
			const CwStats* now = k < 0 ? ws : &s_big->coll.car[k].stats;
			sum->tests += now->tests;
			sum->contacts += now->contacts;
			sum->crowbarFails += now->crowbarFails;
			if (now->resolutions) {
				sum->resolutions += now->resolutions;
				sum->carHits += now->carHits;
				sum->lastT = now->lastT;
				sum->lastRec = now->lastRec;
				sum->lastOther = now->lastOther;
				memcpy(sum->lastNormal, now->lastNormal, sizeof sum->lastNormal);
				memcpy(sum->lastJ, now->lastJ, sizeof sum->lastJ);
			}
			if (now->maxJ > sum->maxJ)
				sum->maxJ = now->maxJ;
			sum->bodies = now->bodies;
			sum->witnesses = now->witnesses;
		}
	}
	if (n > 1) {
		s_big->coll.stats = ws0;
		for (int k = 0; k < CW_MAX_CARS; k++)
			s_big->coll.car[k].stats = cs0[k];
	}
	s_prof.sim += svcGetSystemTick() - t0;
	// PORT: the log takes the first frame of each run of car-vs-car contact frames.
	static bool s_hitWas;
	const CwStats* ws = &s_big->coll.stats;
	const bool hitNow = ws->carHits > 0;
	if (hitNow && !s_hitWas)
		for (int k = 0; k < CW_MAX_CARS; k++) {
			const CwStats* cs = &s_big->coll.car[k].stats;
			if (cs->carHits && cs->lastOther > k)
				rlog("car-vs-car: car %d and car %d, %d contact(s) resolved, impulse %.2f", k, cs->lastOther,
				     cs->carHits, (double)cs->maxJ);
		}
	s_hitWas = hitNow;
}

// The player's car after the move: what the race, the renderer and the camera read.
static void player_post(float dt, u32 held) {
	if (!s_simOn)
		return;
	// PORT: the log takes the first frame of each run of contact frames.
	static bool s_collWas;
	const CwStats* cs = &s_big->coll.car[0].stats;
	const bool collNow = s_collOn && cs->resolutions;
	if (collNow && !s_collWas)
		rlog("collision: %d contact(s) resolved (%d with cars), track polygon %d, impulse %.2f, %.1f mph",
		     cs->resolutions, cs->carHits, cs->lastRec, (double)cs->maxJ,
		     (double)(carsim_forward_speed(&s_sim) * 2.23694f));
	s_collWas = collNow;
	carsim_target(&s_sim, s_carOrigin[0]);
	carsim_rotation(&s_sim, s_carRot[0]);
	float p[3];
	carsim_position(&s_sim, p);
	bool hit = false;
	const float gz = trackworld_elevation(&s_groundCoord, p, NULL, NULL, &hit);
	if (hit)
		s_ground[0] = gz;
	// Car::LandSharkDetector 0x800296e0: in a collision (CollisionBody +0x1a), all four wheels down
	// (Car +0x3c8) and the road at the car's spot (GetElevation of Car +0x518, a hit) more than
	// 0.25 m (DAT_8026a45c) above the car's position (Car +0x64): the car is under the road.
	if (hit && s_collOn && carsim_wheels_on_ground(&s_sim) == 4 && p[2] + 0.25f < gz) {
		int n = 0;
		float mx = 0.0f;
		coll_world_car_collisions(&s_big->coll, 0, &n, &mx);
		if (n) {
			rlog("LandSharkDetector: the road is %.2f m above the car -- PleaseResetMeLater", (double)(gz - p[2]));
			s_resetLater = true;
		}
	}
	const float odo = carsim_odometer(&s_sim);
	if (s_car[0]) {
		carrender_roll(s_car[0], odo - s_lastOdo);
		wheels_from_sim(s_car[0], &s_sim);
	}
	for (int w = 0; w < 4; w++) {  // Wheel::MaybeMakeSkids, each wheel after the step
		CarSimSkidIn si;
		carsim_wheel_skid_in(&s_sim, w, &si);
		skids_wheel(0, w, &si, &s_groundCoord, p);
	}
	car_fx(0, &s_sim, p, &s_groundCoord);  // TriggerCarTerrainEffects (#100)
	s_lastOdo = odo;
	memcpy(s_in[0].pos, p, sizeof(p));
	s_in[0].speed = carsim_forward_speed(&s_sim);
	s_in[0].odometer = odo;
	s_in[0].distance = carsim_distance(&s_sim);
	s_in[0].gear = carsim_gear(&s_sim);
	s_in[0].wheelsOnGround = carsim_wheels_on_ground(&s_sim);
	s_in[0].shiftBonus = carsim_shift_bonus(&s_sim);
	drag_flags(0, &s_sim);
	// ProcessSpecialStreams' drag branch (#98): the player's totalled car, else its blown engine,
	// and track 1201's train, while racing.
	if (s_drag && s_race.stage == RACE_STAGE_RACING) {
		if (s_in[0].dragOut)
			ambstream_special(1);
		else if (s_in[0].engineBlown)
			ambstream_special(0);
		ambstream_special(3);
	}
	// MovementDousingAndRoofReset's PleaseResetMeLater (PleaseResetMeLater 0x80026864 sets
	// Car +0x864 for every driver but a drag race's AI).
	if (carsim_reset_requested(&s_sim))
		s_resetLater = true;
	// Car::Move 0x800249b0 after the mover: LandSharkDetector (above), then +0x864: a human
	// driver gets Player::HandleReset (this frame's roof / stuck request, or a reset zone's from
	// the last UpdateGameState).
	if (s_resetLater) {
		rlog("PleaseResetMeLater -> Player::HandleReset");
		handle_reset();
	}
	fill_drivecam_car();
	const float shakeT = s_dcam.shakeOn ? s_dcam.shakeT : 1.0f;
	drivecam_update(&s_dcam, &s_dcar, dt, !s_debugCam && (held & controls_keys(CTL_LOOK_BACK)));
	if (s_dcam.shakeOn && s_dcam.shakeT < shakeT)
		rlog("camera shake: %.2f for %.2f s", sqrtf(s_dcam.shakeDir[0] * s_dcam.shakeDir[0] + s_dcam.shakeDir[1] * s_dcam.shakeDir[1] + s_dcam.shakeDir[2] * s_dcam.shakeDir[2]), s_dcam.shakeDur);
}

// Car::ResetToPosition 0x800265b0: ResetCore (carsim_reset; for the human, Player::JustReset
// 0x800328b0 resets the camera mover: DriveCameraMover::ResetState), the track path coordinate,
// then StartBlinking(2 s, 0x8026a1f8) or StopBlinking.
static void reset_to_position(const float pos[3], u16 angle, float speed, bool blink) {
	carsim_reset(&s_sim, pos, angle, speed, ground_probe, &s_probeCoord);
	if (s_collOn)
		coll_world_reset_car(&s_big->coll, 0);  // the teleport drops its witnesses
	s_resetLater = false;  // ResetCore's CarState::ResetCar
	float p[3];
	carsim_position(&s_sim, p);
	tp_coord_update(&s_tpc[0], p);
	carsim_target(&s_sim, s_carOrigin[0]);
	carsim_rotation(&s_sim, s_carRot[0]);
	memcpy(s_in[0].pos, p, sizeof(p));
	s_lastOdo = carsim_odometer(&s_sim);
	fill_drivecam_car();
	drivecam_reset(&s_dcam, &s_dcar);
	if (blink) {  // StartBlinking 0x800268f8 (2 s, 0x8026a1f8)
		s_blinkStart[0] = s_clock.timer;
		s_blinkLen[0] = 2.0f;
	} else
		s_blinkStart[0] = 0;  // StopBlinking 0x80026908
	rlog("reset to %.1f %.1f %.1f, bAngle %u, %.1f m/s", (double)p[0], (double)p[1], (double)p[2], angle,
		(double)speed);
}

// Car::ResetToRoutePoint 0x800266f8 (route, point, speed, direction sign, along, side, blink,
// and its last flag, which sets Car +0x868 = 2: left out, nothing here reads it): the point's
// GetForwardPosition(along, side) standing at the point's z (+0x8), the track path coordinate
// reset near the point by its GetDistanceAroundTrack, ResetCore facing the point's forward heading
// times the sign, UpdatePosition, then the controller's SetCurrentRoute(route, point, -1) (vtable
// +0x2c) and its vtable +0x6c (TrackedController::JustReset 0x801af054: empty), then
// StartBlinking(2 s, 0x8026a200).
static void reset_to_route_point(TrackRoute* route, TrackRoutePoint* pt, float speed, float sign, float along,
	float side, bool blink) {
	if (!route || !pt)
		return;
	const float dist = tr_point_get_distance_around_track(pt);
	float at[3];
	tr_point_get_forward_position3(pt, at, along, side);
	at[2] = pt->pos[2];
	tp_coord_reset_near(&s_tpc[0], pt->pos, dist);
	const u16 ang = batan(pt->fwd[0] * sign, pt->fwd[1] * sign);
	reset_to_position(at, ang, speed, blink);  // ResetCore, UpdatePosition, the blink
	TrackRouteCar rc;
	fill_route_car(&rc);
	tr_location_set_current_route(&s_route, &rc, route, pt, -1);
	rlog("ResetToRoutePoint: route %d, point %d, side %.2f", pt->route, tr_point_index(route, pt), (double)side);
}

// Player::HandleReset 0x80032510 for a quick race (no drift, the player's zone not 6 / 7).
// With a route (Car::GetRoute(1), the controller's), ResetToRoutePoint at the current speed
// along the track path (Car +0x3cc times the nose's dot with the path's direction, each at least
// 0, at most RollingResetSpeed 8, r13 - 0x7b08), the sign -1 for a reverse race (TheRaceParameters
// +0xc), along 0, and the side 0 or, in a drag race, the nearest traffic lane's offset; blink and
// flag on (the controller's vtable +0x44(1) before it is a getter, GetCurrentDrivingLineNumber). Without one,
// the nearest TrackPathPoint (TheTrackPathManager +0x10 / +0x14) with topology under it
// (HasTopology 0x8003c8d0), at speed 0, facing the track path coordinate's direction (Car +0x7f0).
static void handle_reset(void) {
	if (s_race.params.drift)
		drift_notify_reset();  // HandleReset 0x80032584: DriftManager::NotifyPlayerReset
	TrackRoute* route = s_routeOn ? tr_location_route(&s_route) : NULL;
	if (route) {
		TrackRoutePoint* pt = tr_location_point(&s_route);
		float r[3][3];
		carsim_rotation(&s_sim, r);
		float dot = r[0][0] * s_tpc[0].dir[0] + r[0][1] * s_tpc[0].dir[1];
		float fwd = carsim_forward_speed(&s_sim);
		if (fwd < 0.0f)
			fwd = 0.0f;
		if (dot < 0.0f)
			dot = 0.0f;
		float speed = fwd * dot;
		if (speed > 8.0f)
			speed = 8.0f;
		const float sign = s_direction ? -1.0f : 1.0f;
		float side = 0.0f;
		if (s_drag && pt) {
			TrackRouteCar rc;
			fill_route_car(&rc);
			const int dir = tr_location_direction(&rc);
			float p[3];
			carsim_position(&s_sim, p);
			int lane = tr_get_nearest_traffic_lane(p, pt, dir, 0xff, 0xff);
			if (dir == 1)
				lane = tr_make_driving_line_number_backwards(lane);
			if (lane != -1)
				side = tr_point_get_forwards_driving_line_offset(pt, lane);
		}
		reset_to_route_point(route, pt, speed, sign, 0.0f, side, true);
		return;
	}
	const TrackPathManager* m = tp_manager();
	float p[3];
	carsim_position(&s_sim, p);
	const TrackPathPoint* best = NULL;
	float bestD = 0.0f;  // 0x8026acb0
	for (int i = 0; m && i < m->numPoints; i++) {
		const TrackPathPoint* q = &m->points[i];
		const float dy = p[1] - q->pos[1], dx = p[0] - q->pos[0], d2 = dx * dx + dy * dy;
		const float d = d2 > 5e-11f ? sqrtf(d2) : 0.0f;  // 0x8026acbc
		if (!best || d < bestD) {
			// HasTopology: GetElevation from z 99999.1 (0x8026b68c), its hit flag.
			const float at[3] = { q->pos[0], q->pos[1], 99999.1f };
			bool hit = false;
			trackworld_elevation(&s_groundCoord, at, NULL, NULL, &hit);
			if (hit) {
				best = q;
				bestD = d;
			}
		}
	}
	if (!best) {
		rlog("HandleReset: no track path point has topology -- no reset");
		s_resetLater = false;
		return;
	}
	const float at[3] = { best->pos[0], best->pos[1], 0.0f };
	reset_to_position(at, batan(s_tpc[0].dir[0], s_tpc[0].dir[1]), 0.0f, true);
}

// Car::MaybeResetToTrackPathZone 0x8002664c: when the zone's +0x14 is 0 or the car (Car +0x64)
// is below it, a RESET_TO_POINT zone puts the car on its point, facing its heading, at
// RollingResetSpeed (8, r13 - 0x7b08), blinking; any other asks PleaseResetMeLater. True when
// it did either.
static bool maybe_reset_to_zone(const TrackPathZone* z) {
	float p[3];
	carsim_position(&s_sim, p);
	if (!(z->resetBelowZ == 0.0f || p[2] < z->resetBelowZ))
		return false;
	if (z->type == TPZ_RESET_TO_POINT) {
		const float at[3] = { z->resetPos[0], z->resetPos[1], 0.0f };
		rlog("reset zone (to its point)");
		reset_to_position(at, batan(z->resetDir[0], z->resetDir[1]), 8.0f, true);
	} else {
		rlog("reset zone -> PleaseResetMeLater");
		s_resetLater = true;  // PleaseResetMeLater 0x80026864
	}
	return true;
}

// Player::DetectWrongWay 0x80031a38, from Player::UpdateGameState 0x800312f4 after the world
// step, which keeps its answer in Player +0x48c and hands it back as `wasWrong`. The heading
// wanted is the track path coordinate's direction (Car +0x7f0), or a WRONG_WAY zone's (then
// Player +0x100 is set); a NO_WRONG_WAY zone, or a reset zone that reset the car, answers no. The
// car is going the wrong way when its heading (Car +0x3b0) is more than 0x4e37 off the wanted
// one (0x71c less once it already was), and, above 10 mph (0x8026ac2c, Car +0x3cc x 2.237), so
// is its velocity's heading (Car +0x6c) -- while it was not yet, only with all four wheels down.
static bool detect_wrong_way(int direction, bool wasWrong) {
	const u16 carH = carsim_heading(&s_sim);
	u16 want = batan(s_tpc[0].dir[0], s_tpc[0].dir[1]);
	s_inWrongWayZone = false;
	const TrackPathZone* z = tp_find_wrong_way_or_reset_zone(&s_tpc[0], direction);
	if (z) {
		if (z->type == TPZ_NO_WRONG_WAY)
			return false;
		if (z->type == TPZ_WRONG_WAY) {
			want = batan(z->resetDir[0], z->resetDir[1]);
			s_inWrongWayZone = true;
		} else if ((z->type == TPZ_RESET || z->type == TPZ_RESET_TO_POINT) && maybe_reset_to_zone(z))
			return false;
	}
	u16 d = (u16)(want - carH);
	if (d > 0x8000)
		d = (u16)-d;
	if (wasWrong)
		d = (u16)(d + 0x71c);
	if (d <= 0x4e37)
		return false;
	if (fabsf(carsim_forward_speed(&s_sim) * 2.237f) <= 10.0f)
		return wasWrong;
	float v[3];
	carsim_velocity(&s_sim, v);
	d = (u16)(want - batan(v[0], v[1]));
	if (d > 0x8000)
		d = (u16)-d;
	if (wasWrong)
		d = (u16)(d + 0x71c);
	if (d <= 0x4e37)
		return false;
	if (!wasWrong && carsim_wheels_on_ground(&s_sim) < 4)
		return false;
	return true;
}

// Player::UpdateGameState's DetectWrongWay for a racing player (LandSharkDetector 0x800296e0 runs
// in the car's update, after the ground elevation).
static void player_resets(int direction) {
	if (!s_simOn || s_rcState != RC_RACE_IN_PROGRESS)
		return;
	const bool was = s_wrongWay;
	s_wrongWay = detect_wrong_way(direction, s_wrongWay);
	if (s_wrongWay != was)
		rlog("DetectWrongWay: %s", s_wrongWay ? "wrong way" : "right way again");
}

// Player::IsAllowedToReset 0x8003216c for a quick race. The player's zone (Player +0x60) is the
// race's, whose GameStatePlayerZoneTable 0x803c0c34 byte is 0, and no NIS plays (the button is
// read only from the race stage on, after the intro NIS);
// then |velocity| (Car +0x3d0) x 2.237 (0x8026ac5c) must be at most 60 mph (0x8026ac60) and the
// car not blinking. The last gate (TheRaceParameters +0x90 set and less than 5 s of race time)
// never applies: SetupCircuit 0x800c2d84 clears +0x90.
static bool player_allowed_to_reset(void) {
	if (carsim_speed(&s_sim) * 2.237f > 60.0f)
		return false;
	return !car_is_blinking(0);
}

// Player::RacingJoyHandler 0x80032c40, joy event 0x99 (the reset button) on its press: not for a
// human car (Car +0x24 == 1) whose driver is held (RealDriver +0x250: the grid), then
// IsAllowedToReset, then HandleReset. PORT: the button is the D-pad down (header comment).
static void player_reset_button(u32 down) {
	if (!s_simOn || s_debugCam || s_rcState != RC_RACE_IN_PROGRESS || !(down & controls_keys(CTL_RESET)))
		return;
	if (s_race.stage < RACE_STAGE_RACING)
		return;
	if (!player_allowed_to_reset()) {
		rlog("reset button: not allowed (%.1f mph%s)", (double)(carsim_speed(&s_sim) * 2.237f),
			car_is_blinking(0) ? ", blinking" : "");
		return;
	}
	rlog("reset button -> Player::HandleReset");
	handle_reset();
}

// What the style moments and DriftManager read from the player's car this frame.
static bool fill_style_input(StyleInput* inp, float dt) {
	const RacingCar* rc = race_car(&s_race, 0);
	if (!rc)
		return false;
	StyleInput in;
	memset(&in, 0, sizeof in);
	in.race = &s_race;
	in.rc = rc;
	in.finished = s_race.finishFrame[0] != 0;  // Player +0x58
	in.dt = dt;
	in.wheelsDown = carsim_wheels_on_ground(&s_sim);
	in.speed = carsim_speed(&s_sim);
	in.fwdSpeed = carsim_forward_speed(&s_sim);
	float v[3], p[3], rot[3][3];
	carsim_velocity(&s_sim, v);
	in.vel[0] = v[0];
	in.vel[1] = v[1];
	in.heading = carsim_heading(&s_sim);
	carsim_rotation(&s_sim, rot);
	in.upZ = rot[2][2];
	in.yawRate = s_sim.w[2];
	carsim_position(&s_sim, p);
	in.height = p[2] - s_sim.info.cg[2] - s_ground[0];  // Car +0x64 - CarPhysicsInfo +8 - GetElevation
	int n = 0;
	float mx = 0.0f;
	if (s_collOn)
		coll_world_car_collisions(&s_big->coll, 0, &n, &mx);
	in.collisions = n;
	in.blinking = car_is_blinking(0);
	in.pos[0] = s_tpc[0].pos[0];
	in.pos[1] = s_tpc[0].pos[1];
	in.direction = s_direction;
	in.nosStart = s_sim.nosStart;
	in.coll = s_collOn ? &s_big->coll : NULL;
	for (int i = 0; i < s_numCars && i < RACE_MAX_CARS; i++)
		in.carBlink[i] = car_is_blinking(i);
	in.drift = s_race.params.drift;
	for (int i = 0; i < 4; i++)
		in.terrain[i] = s_sim.wheel[i].terrain;
	in.wrongWay = s_wrongWay;
	*inp = in;
	return true;
}

// Player::UpdateGameState's MiscStyleManager::Update, DriftManager::Update (a drift race) and
// StylePointsAccumulator::Update (0x80031658 / 0x80031690 / 0x800316d4) for the player's car,
// after the race's step (style.c, drift.c).
static void player_style(float dt) {
	if (!s_simOn || s_rcState != RC_RACE_IN_PROGRESS)
		return;
	StyleInput in;
	if (!fill_style_input(&in, dt))
		return;
	style_update(&in, true);
	if (in.drift && drift_take_reset_request()) {
		rlog("DriftManager::DetectWrongWay: 4 s the wrong way -> Player::HandleReset");
		handle_reset();
	}
}

// RacingCar::UpdateDriftScore(true)'s DriftManager pass as the player finishes (race.c).
static float drift_finish_cb(void* ctx) {
	(void)ctx;
	StyleInput in;
	if (!s_simOn || !fill_style_input(&in, s_lastStepDt))
		return drift_player_score();
	in.finished = false;  // Player +0x58 is set after UpdateDriftScore
	const float s = drift_finish(&in);
	rlog("DriftManager: the player finished -- DRIFT %.0f points", (double)s);
	return s;
}

void racescene_update(float dt, u32 held) {
	if (!s_ready)
		return;
	dt = jump_cam_step(dt);
	s_smearDt += dt;
	const u32 down = hidKeysDown();
	// PORT: L + R + SELECT, on the real buttons (a developer's camera, not a binding).
	const bool debugCombo = (down & KEY_SELECT) && (held & KEY_L) && (held & KEY_R);
	if (!debugCombo) {
		player_camera_button(down);
		player_hud_button(down);
	}
	if (debugCombo && s_simOn) {
		s_debugCam = !s_debugCam;
		if (s_debugCam) {  // the debug camera starts where the chase camera is
			float up[3];
			drivecam_look(&s_dcam, s_cam.eye, s_cam.look, up);
		}
		rlog("camera: %s", s_debugCam ? "debug (DebugWorldCameraMover)" : "chase (DriveCameraMover)");
	}
	s_seconds += dt;
	s_fxDt = dt;
	u64 t0 = svcGetSystemTick();
	if (s_rcState == RC_PRE_RACE && (down & KEY_A))
		s_nisSkip = true;  // PORT: A skips the intro NIS (RaceCoordinator message 4)
	player_reset_button(down);  // the joy handler runs before the car moves
	CarSimInput pin;
	const bool pOn = player_pre(held, down, &pin, dt);
	s_netPin = pOn ? pin : (CarSimInput){ 0 };  // #96c: racescene_net_own's pad
	s_playerBrake = !pOn ? 0.0f : s_playerAiDriving ? s_playerAi.pd.brake : pin.brake;
	const bool oOn = opponents_pre(dt);
	cars_step(dt, pOn ? &pin : NULL, oOn);
	player_post(dt, held);
	if (oOn) {
		opponents_post();
		traffic_post();
	}
	race_step(dt);
	if (GFX(PARTICLESYSTEMS) > 0)
		particles_update(dt);  // World::DoTimestep -> WorldEffects' DoTimeStep (#100)
	{
		// World::DoTimestep: the movers (#106). Car::TriggerEvents 0x80026c04 asks emTriggerEvents at
		// the car's position + velocity x 0.15 (DAT_8026a24c).
		float tp[3];
		if (s_simOn) {
			float v[3];
			carsim_velocity(&s_sim, v);
			for (int c = 0; c < 3; c++)
				tp[c] = s_in[0].pos[c] + v[c] * 0.15f;
		}
		worldobj_update(dt, s_simOn ? tp : NULL);
	}
	train_trigger_events();
	{
		WoAnimState e, t;
		s_aiWorld.trainOn = worldobj_train(&e, &t);
		if (s_aiWorld.trainOn) {
			s_aiWorld.trainEngine = (AiAnimState){ e.playing, e.frame, e.end, e.speed };
			s_aiWorld.trainTail = (AiAnimState){ t.playing, t.frame, t.end, t.speed };
			s_aiWorld.trainDelay = worldobj_train_delay();
		}
	}
	if (s_routeOn && s_rcState == RC_RACE_IN_PROGRESS) {  // RealController::Think's route part
		TrackRouteCar rc;
		fill_route_car(&rc);
		tr_location_think(&s_route, &rc);
		static float logT;
		if ((logT += dt) >= 5.0f) {  // PORT: the player's route point and its look-ahead
			logT = 0.0f;
			const TrackRoutePoint* pt = tr_location_point(&s_route);
			rlog("the player's route: %d, point %d, line %d; future points %d (%.1f .. %.1f m)", pt ? pt->route : -1,
			     pt ? tr_point_index(tr_location_route(&s_route), pt) : -1, tr_location_line(&s_route), s_routeFp.count,
			     s_routeFp.count ? (double)s_routeFp.fp[0].dist : 0.0,
			     s_routeFp.count ? (double)s_routeFp.fp[s_routeFp.count - 1].dist : 0.0);
		}
	}
	player_resets(s_direction);
	player_style(dt);
	s_fStep = svcGetSystemTick() - t0;
	s_prof.step += s_fStep;
	float eye[3];
	const bool dbg = s_debugCam || !s_simOn;
	if (dbg) {
		cam_input(held);
		cam_update(dt);
		memcpy(eye, s_cam.eye, sizeof(eye));
	} else {
		drivecam_eye(&s_dcam, eye);
		float look[3], cp[3];
		u16 jfov;
		carsim_position(&s_sim, cp);
		jumpcam_view(cp, eye, look, &jfov);  // ChangeCameraMover 0xf / 0x10 in zones 6 and 7
	}
	// AnimationControllerCameraMover::Update: the intro NIS's cut, while one plays.
	s_nisCamOn = s_nisOn && nis_camera(s_nisEye, s_nisLook, s_nisUp, &s_nisFov);
	if (s_nisCamOn && (int)(nis_time() * 2.0f) != (int)((nis_time() - dt) * 2.0f)) {
		float cp[3];
		carsim_position(&s_sim, cp);
		rlog("%s NIS %.1f s: eye %.1f %.1f %.1f look %.2f %.2f %.2f up z %.2f fov %u; the player's car %.1f %.1f %.1f",
			s_endOn ? "ending" : "intro", (double)nis_time(), (double)s_nisEye[0], (double)s_nisEye[1], (double)s_nisEye[2],
			(double)(s_nisLook[0] - s_nisEye[0]), (double)(s_nisLook[1] - s_nisEye[1]),
			(double)(s_nisLook[2] - s_nisEye[2]), (double)s_nisUp[2], s_nisFov, (double)cp[0], (double)cp[1],
			(double)cp[2]);
	}
	if (s_nisCamOn && !dbg)
		memcpy(eye, s_nisEye, sizeof(eye));
	t0 = svcGetSystemTick();
	if (s_simOn) {
		float sp[3], sv[3];
		carsim_position(&s_sim, sp);
		carsim_velocity(&s_sim, sv);
		trackworld_set_stream_position(sp, sv);
	}
	trackworld_update(eye);
	s_fPage = svcGetSystemTick() - t0;
	s_prof.page += s_fPage;
	const u64 tSound = svcGetSystemTick();
	s_fSoundAmb = 0;
	// EAXTunerCar::Update 0x80142ca8 (#75): the engine's RPM, load and its angle to the listener
	// (the camera's eye; 0 = the eye right behind the car).
	if (s_simOn) {
		float sp[3];
		carsim_position(&s_sim, sp);
		const u16 bearing = batan(sp[0] - eye[0], sp[1] - eye[1]);
		ugengine_set(carsim_rpm(&s_sim), s_sim.info.max, s_sim.drvThr,
		             (u16)(carsim_heading(&s_sim) - bearing));
		ugengine_set_pov(s_dcam.povType);
		float slip[4][2];
		for (int w = 0; w < 4; w++) {
			slip[w][0] = carsim_wheel_slip(&s_sim, w);
			slip[w][1] = carsim_wheel_slip_lat(&s_sim, w);
		}
		ugengine_fx_set(carsim_gear(&s_sim), carsim_nitro_flag(&s_sim), carsim_speed(&s_sim), carsim_yaw(&s_sim),
		                slip);
		{
			float grip[4], vloc[2] = { 0, 0 }, wv[3], R[4][4];
			bool tg[4];
			int tt[4];
			for (int w = 0; w < 4; w++) {
				CarSimSkidIn si;
				carsim_wheel_skid_in(&s_sim, w, &si);
				grip[w] = si.gripUse;
				tg[w] = si.onGround;
				tt[w] = si.terrain;
			}
			carsim_velocity(&s_sim, wv);
			carsim_matrix4(&s_sim, R);
			const float lx = wv[0] * R[0][0] + wv[1] * R[0][1] + wv[2] * R[0][2];
			const float ly = wv[0] * R[1][0] + wv[1] * R[1][1] + wv[2] * R[1][2];
			const float lz = wv[0] * R[2][0] + wv[1] * R[2][1] + wv[2] * R[2][2];
			const float l = sqrtf(lx * lx + ly * ly + lz * lz);
			if (l > 0.0f) {
				vloc[0] = lx / l;
				vloc[1] = ly / l;
			}
			ugengine_fx_tires(grip, tg, tt, vloc, s_sim.drvEBrake > s_sim.drvBrake ? s_sim.drvEBrake : s_sim.drvBrake);
		}
		int terrain[4];
		bool ground[4];
		for (int w = 0; w < 4; w++) {
			terrain[w] = s_sim.wheel[w].terrain;
			ground[w] = s_sim.wheel[w].onGround;
		}
		float sv[3];
		carsim_velocity(&s_sim, sv);
		ugengine_world_set(eye, sp, sv, carsim_heading(&s_sim), terrain, ground);
		{  // BottomOutUpdate's landing: Suspension +0x1c over CarPhysicsInfo +0x170 + 0x20 w +0x14
			const float m0 = s_sim.susp[0].info[5], m1 = s_sim.susp[2].info[5];
			const float r[2] = { m0 > 0.0f ? s_sim.susp[0].x / m0 : 0.0f, m1 > 0.0f ? s_sim.susp[1].x / m1 : 0.0f };
			ugengine_fx_susp(r);
		}
		// EAXTrafficCar: the placed traffic cars.
		for (int i = 0; i < s_numTraffic; i++)
			if (s_big->tcar[i].placed) {
				float tp[3], tv[3];
				carsim_position(&s_big->tsim[i], tp);
				carsim_velocity(&s_big->tsim[i], tv);
				ugengine_traffic_set(i, s_tType[i], tp, tv);
			}
		for (int i = 1; i < s_numCars; i++)
			if (s_oppOn[i]) {
				float op[3];
				carsim_position(&s_oppSim[i], op);
				ugengine_ai_set(i - 1, carsim_rpm(&s_oppSim[i]), s_oppSim[i].info.max, s_oppSim[i].drvThr, op);
			}
		// TrolleySoundObject (#106): the running trolley's engine and bell.
		{
			float tp[4][3], tv[4][3], rc[RACE_MAX_CARS][3];
			const int nt = worldobj_sounding("TrolleySoundObject", tp, tv, 4);
			if (nt > 0) {
				int nc = 0;
				carsim_position(&s_sim, rc[nc++]);
				for (int i = 1; i < s_numCars && nc < RACE_MAX_CARS; i++)
					if (s_oppOn[i])
						carsim_position(&s_oppSim[i], rc[nc++]);
				ugengine_trolleys(nt, (const float(*)[3])tp, (const float(*)[3])tv, nc, (const float(*)[3])rc, dt);
			}
		}
		const u64 tAmb = svcGetSystemTick();
		// EAXS_AmbStereoStream / EAXS_AmbMonoStream: the zone's ambience (#97); PlaneSoundObject's
		// flyover and TrainSoundObject's stream (#106).
		{
			float pp[3];
			ambstream_set_plane(worldobj_plane_pos(pp) ? pp : NULL);
			// Every train car and the engine have a TrainSoundObject; the nearest one is the train's.
			float tp[8][3], tv[8][3];
			const int ntr = worldobj_sounding("TrainSoundObject", tp, tv, 8);
			int near = -1;
			float nd = 0.0f;
			for (int i = 0; i < ntr; i++) {
				const float dx = tp[i][0] - eye[0], dy = tp[i][1] - eye[1], dz = tp[i][2] - eye[2];
				const float d2 = dx * dx + dy * dy + dz * dz;
				if (near < 0 || d2 < nd)
					near = i, nd = d2;
			}
			ambstream_set_train(near >= 0 ? tp[near] : NULL);
		}
		ambstream_update(dt, trackworld_drivable_section(), eye, sp, carsim_speed(&s_sim));
		s_fSoundAmb = svcGetSystemTick() - tAmb;
		// EAXCollision: the live Collisions whose last impulse came within AddImpulse's range of the
		// player (StartCollisionSample: under 50 m across, 0x8026f0b8, and 100 m, 0x8026f0c0);
		// stSoundCollision ends one whose last impulse is r13-0x7814 old: PORT 0.25 s.
		const CollWorld* cw = &s_big->coll;
		float pp[3];
		carsim_position(&s_sim, pp);
		for (int n = coll_world_witness_count(cw) - 1; n >= 0; n--) {
			const int k = coll_world_witness_at(cw, n);
			CwWitnessInfo wi;
			if (k < 0 || !coll_world_witness_info(cw, k, &wi) || !wi.collision)
				continue;
			const CwWitness* x = &cw->witness[k];
			if (cw->clock - x->collLastImpulse > 0.25f)
				continue;
			const float dx = x->collPoint[0] - pp[0], dy = x->collPoint[1] - pp[1], dz = x->collPoint[2] - pp[2];
			if (dx * dx + dy * dy >= 50.0f * 50.0f || dx * dx + dy * dy + dz * dz >= 100.0f * 100.0f)
				continue;
			const bool player = wi.a == 0 || wi.b == 0;  // IsPlayerInvolved: a car with a Player
			if (wi.smoke >= 0) {  // GetCollisionSoundType 0x801464a8: 2, a smokeable
				CwSmoke* sm = &s_big->coll.smoke[wi.smoke];
				const float mi = sm->threshold != 0.0f ? 0.0f : sm->massInv;  // GetMassInverse
				ugengine_collision_smoke(k, x->collStart, x->collImpulseSum * mi, x->collPoint, wi.smoke,
				                         sm->category, sm->threshold == 0.0f, &sm->rolled, player);
				continue;
			}
			UgCollInfo ci;
			coll_sound_info(x, &wi, player, &ci);
			ugengine_collision(k, x->collStart, x->collImpulseSum, x->collScrape, x->collPoint, &ci);
		}
	}
	ugengine_race_time(race_ticks_to_seconds(s_race.raceTime));
	ugengine_post_race(s_rcState == RC_POST_RACE);
	const u64 tUg = svcGetSystemTick();
	ugengine_update(dt);
	const u64 tEnd = svcGetSystemTick();
	s_fSoundUg = tEnd - tUg;
	s_fSound = tEnd - tSound;
	const int sec = trackworld_drivable_section();
	const char* cam = dbg ? "debug camera" : "chase camera";
	if (sec >= 0)
		snprintf(s_status, sizeof(s_status), "Section %c%d  (%s)", 'A' - 1 + sec / 100, sec % 100, cam);
	else
		snprintf(s_status, sizeof(s_status), "No drivable section  (%s)", cam);
	// PORT: the car and the frame's breakdown in the log every 300 frames.
	if (++s_frames % 300 == 0) {
		const float n = s_prof.n ? (float)s_prof.n : 1.0f;
		if (s_simOn) {
			float p[3];
			carsim_position(&s_sim, p);
			const TrackRoutePoint* rp = s_routeOn ? tr_location_point(&s_route) : NULL;
			rlog("car at %.1f %.1f %.1f, %.1f mph, gear %d, rpm %.0f, wheels down %d, odometer %.1f m, route %d point %d",
				(double)p[0], (double)p[1], (double)p[2], (double)(carsim_forward_speed(&s_sim) * 2.23694f),
				carsim_gear(&s_sim), (double)carsim_rpm(&s_sim), carsim_wheels_on_ground(&s_sim),
				(double)carsim_odometer(&s_sim), rp ? rp->route : -1,
				rp ? tr_point_index(tr_location_route(&s_route), rp) : -1);
			if (s_drag)
				rlog("drag: heat %.2f, shift bonus %.2f, lane %d (state %d)", (double)carsim_engine_heat(&s_sim),
				     (double)carsim_shift_bonus(&s_sim), s_dragLane, s_dragLaneState);
			opponents_log();
		}
		traffic_log();
		rlog("frame ms (mean of %u): update %.2f (physics %.2f), paging %.2f, world draw %.2f, cars draw %.2f",
			(unsigned)s_prof.n, (double)(ticks_ms(s_prof.step) / n), (double)(ticks_ms(s_prof.sim) / n),
			(double)(ticks_ms(s_prof.page) / n), (double)(ticks_ms(s_prof.world) / n),
			(double)(ticks_ms(s_prof.cars) / n));
		if (s_big && s_big->coll.total.tests)
			rlog("collisions so far: %d tests, %d contacts, %d resolved (%d car-vs-car), %d crowbar failures; peak "
			     "%d track bodies, %d witnesses", s_big->coll.total.tests, s_big->coll.total.contacts,
			     s_big->coll.total.resolutions, s_big->coll.total.carHits, s_big->coll.total.crowbarFails,
			     s_big->coll.total.bodies, s_big->coll.total.witnesses);
		CarRenderProf cp;
		Model3DStats ms;
		carrender_prof_take(&cp);
		model3d_stats_take(&ms);
		rlog("cars draw ms: grids %.2f, body opaque %.2f, wheels %.2f, body blended %.2f; per frame %.0f draws, "
		     "%.0f lit binds, %.0f combiners, %.0f material sets, %.0f lit calls",
			(double)(ticks_ms(cp.grid) / n), (double)(ticks_ms(cp.bodyOpaque) / n), (double)(ticks_ms(cp.wheels) / n),
			(double)(ticks_ms(cp.bodyBlended) / n), (double)(ms.draws / n),
			(double)(ms.binds / n), (double)(ms.tevs / n), (double)(ms.mats / n), (double)(ms.lits / n));
		rlog("cars' LODs (car draws per frame): A %.1f, B %.1f, C %.1f, D %.1f, not drawn %.1f",
			(double)cp.drawnAt[0] / n, (double)cp.drawnAt[1] / n, (double)cp.drawnAt[2] / n,
			(double)cp.drawnAt[3] / n, (double)cp.culled / n);
		memset(&s_prof, 0, sizeof(s_prof));
	}
}

// Player +0x48c (DetectWrongWay), which the HUD's wrong-way warning shows.
bool racescene_intro_crowd(void) {
	return s_introCrowd && GFX(CROWD) != 0;
}

bool racescene_wrong_way(void) {
	return s_ready && s_wrongWay;
}

// NFSUG-3DS: what the HUD reads off the player (main.c hud_*): GetHudCar's Car (Player +4) and
// whether the camera is the debug world camera (Player +0x25c's mover type 2).
const CarSim* racescene_player_sim(void) {
	return s_ready && s_simOn ? &s_sim : NULL;
}

bool racescene_debug_camera(void) {
	return s_debugCam;
}

bool racescene_manual(void) {
	return s_manual;
}

// The pause menu's options (main.c, PauseOptionsMenu): ToggleTransmission 0x800ccd94's
// RealDriver::SetManualTransmission, ToggleHandling's driving style (Player +0x22, Car +0x3fc) and
// ScrollDriveCamera 0x800cc5a4's Player::SetCameraMoverPovType (when the car's CameraInfo has the
// POV: GetPov).
void racescene_set_manual(bool on) {
	s_manual = on;
	rlog("pause options: %s transmission", on ? "manual" : "automatic");
}

void racescene_set_driving_style(int style) {
	if (s_ready)
		carsim_set_driving_style(&s_sim, style);
	rlog("pause options: driving style %d", style);
}

int racescene_camera_pov(void) {
	return s_ready ? s_dcam.povType : -1;
}

void racescene_set_camera_pov(int pov) {
	if (!s_ready)
		return;
	DriveCamPov p;
	if (drivecam_get_pov(s_dcam.cameraInfo, pov, &p))
		drivecam_set_pov(&s_dcam, pov);
	rlog("pause options: camera POV %d%s", pov, s_dcam.povType == pov ? "" : " (the car has none)");
}

const char* racescene_status(void) {
	return s_ready ? s_status : "";
}

static void norm3(float v[3]) {
	const float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
	if (l > 0.0f)
		for (int k = 0; k < 3; k++)
			v[k] /= l;
}

// ShouldCarBeRendered's IsCarBlinkingOrPoofed 0x8017540c for car i: no NIS camera (cars blink
// only after a reset, once the intro NIS is over), not poofed (nothing poofs in a race; see
// collworld.c IsBlinking), and when IsBlinkingInView and the world
// clock moved this frame (WorldTimeElapsed > 0.001, 0x80283218) the car is hidden on odd frames
// (eFrameCounter & 1; PORT: the race scene's frame count).
static bool car_blinked_out(int i) {
	const bool poofed = i >= 0 && i < RACE_MAX_CARS && s_poofed[i];
	if (!car_is_blinking(i) || !(fabsf(s_clock.elapsed) > 0.001f))
		return poofed;
	return (s_frames & 1) != 0;
}

// An env view's frame: StuffSky's envmap model (PORT: the sky dome, see racescene_load), then
// with WORLDENVMAP eDisplayFrame's (0x8000474c) StuffScenery for cull flag 0x1000 (with
// EnableMinimalEnvMap 0): the env runs track_pack.py packs, at the faces' 90 degrees (H = 256).
// Then eRenderWorldLightFlares(view, 1), the env views' flares (with LIGHTGLOW).
// NFSUG-3DS (#100, HEADLIGHTS; docs/retail_headlights.md): eView 8's projector, eUpdateHeadlightCamera
// 0x80004300 for player 1 in a race: from the car's position + 2 x its forward row (Car +0x8c) +
// 4 x its up row (+0xac, DAT_80266550), looking along forward with z lowered 0.8 (DAT_8026655c),
// world up (0, 0, 1); FOV 0x390a, near 1, far 100 (DAT_80266558 / _60). The texture rows are
// C_MTXLightPerspective(.., 0.5, -0.5, 0.5, 0.5) x that view: s = 0.5 x / (q tan) + 0.5,
// t = -0.5 y / (q tan') + 0.5, q the depth along forward.
// PORT: the FOV taken as the horizontal one and the beam 4:3 (the view's aspect, +0x10c, not
// traced); the fade (GC HEADLIGHTFADE, not in the PC data) full from 2 m to 70 m, 0 by 100.
#define HL_FOV   0x390a
#define HL_NEAR  1.0f
#define HL_FAR   100.0f
#define HL_BEAM  0x28eefa9cu // GLOBALB's HEADLIGHTS (the PC's; the GC's is HEADLIGHTS2)
#define HL_RGB   0x00C0A4A4u // headlight_red / _green / _blue 0x803c0a00: (164, 164, 192)
static int s_hlLogged;

static void hl_norm(float v[3]) {
	const float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
	if (l > 1e-6f)
		for (int k = 0; k < 3; k++)
			v[k] /= l;
}

static void hl_cross(const float a[3], const float b[3], float o[3]) {
	o[0] = a[1] * b[2] - a[2] * b[1];
	o[1] = a[2] * b[0] - a[0] * b[2];
	o[2] = a[0] * b[1] - a[1] * b[0];
}

static float hl_dot(const float a[3], const float b[3]) {
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

// The projector for this frame into model3d and trackworld, or off.
static void headlight_set(bool on) {
	const C3D_Tex* beam = on ? model3d_texture(carshadow_pack(), HL_BEAM) : NULL;
	if (on && !beam && !s_hlLogged++)
		rlog("no HEADLIGHTS texture in FE_FLARES.NFSC -- no headlight (restage FRONTEND)");
	if (!beam || !s_car[0]) {
		model3d_set_headlight(NULL, NULL, NULL, 0);
		trackworld_set_headlight(NULL);
		return;
	}
	const float (*R)[3] = (const float (*)[3])s_carRot[0];
	float eye[3], f[3], r[3], u[3];
	for (int k = 0; k < 3; k++) {
		eye[k] = s_carOrigin[0][k] + 2.0f * R[0][k] + 4.0f * R[2][k];
		f[k] = R[0][k];
	}
	f[2] -= 0.8f;
	hl_norm(f);
	static const float up[3] = { 0.0f, 0.0f, 1.0f };
	hl_cross(f, up, r);
	hl_norm(r);
	hl_cross(r, f, u);
	const float tx = tanf(0.5f * (float)HL_FOV * BANGLE_TO_RAD), ty = tx * 0.75f;
	const float sx = 0.5f / tx, sy = -0.5f / ty;
	float rows[3][4];
	for (int k = 0; k < 3; k++) {
		rows[0][k] = sx * r[k] + 0.5f * f[k];
		rows[1][k] = sy * u[k] + 0.5f * f[k];
		rows[2][k] = f[k];
	}
	for (int j = 0; j < 3; j++)
		rows[j][3] = -(rows[j][0] * eye[0] + rows[j][1] * eye[1] + rows[j][2] * eye[2]);
	static const float fade[3] = { 0.5f, 1.0f / 30.0f, HL_FAR / 30.0f };
	model3d_set_headlight(beam, (const float (*)[4])rows, fade, HL_RGB);
	static u32 frames;
	if (++frames % 300 == 0)
		rlog("headlight: %lu batch draws lit in the last 300 views", (unsigned long)model3d_headlight_take());
	// The volume: x <= q tx, -x <= q tx, y <= q ty, -y <= q ty, q >= near, q <= far.
	float pl[6][4];
	for (int k = 0; k < 3; k++) {
		pl[0][k] = tx * f[k] - r[k];
		pl[1][k] = tx * f[k] + r[k];
		pl[2][k] = ty * f[k] - u[k];
		pl[3][k] = ty * f[k] + u[k];
		pl[4][k] = f[k];
		pl[5][k] = -f[k];
	}
	for (int j = 0; j < 6; j++)
		pl[j][3] = -hl_dot(pl[j], eye);
	pl[4][3] -= HL_NEAR;
	pl[5][3] += HL_FAR;
	trackworld_set_headlight((const float (*)[4])pl);
}

static void draw_env_face(void* ctx, const C3D_Mtx* vp, const float eye[3], const float fwd[3],
		const float up[3]) {
	(void)ctx;
	model3d_begin();
	skyrender_draw(vp);
	if (!GFX(WORLDENVMAP) && !s_dbgWorldEnvMap)
		return;
	model3d_resume();
	trackworld_draw_env(vp, eye, 256.0f);
	if (!GFX(LIGHTGLOW))
		return;
	FlareView fv = { .vp = vp, .h = 256.0f, .type = FLARE_VIEW_ENV };
	for (int k = 0; k < 3; k++) {
		fv.eye[k] = eye[k];
		fv.fwd[k] = fwd[k];
		fv.down[k] = -up[k];
	}
	// Mtx_LookAt's right: forward x up (miniworld.c's env faces).
	fv.right[0] = fwd[1] * up[2] - fwd[2] * up[1];
	fv.right[1] = fwd[2] * up[0] - fwd[0] * up[2];
	fv.right[2] = fwd[0] * up[1] - fwd[1] * up[0];
	norm3(fv.right);
	worldflares_draw(&fv);
}

// NFSUG-3DS (PORT, #80 performance): each pass's draw calls, indices (the vertex shader's work)
// and the CPU's time submitting it, per frame over 300 (both eyes in stereo). Azahar runs the
// same work as the 3DS, so its counts say which pass weighs most on the GPU.
enum { PP_ENV, PP_REFL, PP_SKY, PP_WORLD, PP_SHADOW, PP_CARS, PP_TRAFFIC, PP_CROWD, PP_PARTICLES,
	PP_FLARES, PP_SMEAR, PP_N };
static const char* const kPassName[PP_N] = { "env faces", "reflection", "sky", "world", "shadows",
	"cars", "traffic", "crowd", "particles", "flares", "motion blur" };
static struct {
	u32 draws, idx;
	u64 ticks;
} s_pass[PP_N];
// The current frame's and the last frame's own figures (#80): a late 30 FPS slot names what the
// frame whose GPU ran late drew.
static struct {
	u32 draws, idx;
	u64 ticks;
} s_passCur[PP_N], s_passLast[PP_N];
static Model3DStats s_passAt;
static u64 s_passT;
static int s_passFrames;

static void pass_start(void) {
	model3d_stats_peek(&s_passAt);
	s_passT = svcGetSystemTick();
}

static void pass_mark(int p) {
	Model3DStats m;
	model3d_stats_peek(&m);
	const u64 t = svcGetSystemTick();
	s_pass[p].draws += m.draws - s_passAt.draws;
	s_pass[p].idx += m.idx - s_passAt.idx;
	s_pass[p].ticks += t - s_passT;
	s_passCur[p].draws += m.draws - s_passAt.draws;
	s_passCur[p].idx += m.idx - s_passAt.idx;
	s_passCur[p].ticks += t - s_passT;
	s_passAt = m;
	s_passT = t;
}

static void pass_log(void) {
	if (++s_passFrames < 300)
		return;
	char b[400];
	int o = snprintf(b, sizeof(b), "passes a frame (draws / tris / CPU ms):");
	u32 draws = 0, idx = 0;
	for (int p = 0; p < PP_N && o < (int)sizeof(b); p++) {
		draws += s_pass[p].draws;
		idx += s_pass[p].idx;
		o += snprintf(b + o, sizeof(b) - o, " %s %u / %u / %.2f%s", kPassName[p],
			(unsigned)(s_pass[p].draws / 300), (unsigned)(s_pass[p].idx / 900),
			(double)(ticks_ms(s_pass[p].ticks) / 300.0f), p + 1 < PP_N ? "," : "");
	}
	rlog("%s; total %u / %u", b, (unsigned)(draws / 300), (unsigned)(idx / 900));
	memset(s_pass, 0, sizeof(s_pass));
	s_passFrames = 0;
}

void racescene_last_frame_passes(char* b, int n) {
	int o = 0;
	u32 draws = 0, idx = 0;
	b[0] = 0;
	for (int p = 0; p < PP_N && o < n; p++) {
		draws += s_passLast[p].draws;
		idx += s_passLast[p].idx;
		if (s_passLast[p].draws)
			o += snprintf(b + o, n - o, "%s%s %u / %u / %.2f", o ? ", " : "", kPassName[p],
				(unsigned)s_passLast[p].draws, (unsigned)(s_passLast[p].idx / 3),
				(double)ticks_ms(s_passLast[p].ticks));
	}
	if (o < n)
		snprintf(b + o, n - o, "; total %u / %u", (unsigned)draws, (unsigned)(idx / 3));
}

void racescene_set_stereo(float pxInf, float screen) {
	s_stereoPxInf = pxInf;
	s_stereoScreen = screen > 0.0f ? screen : STEREO_FOCUS_MIN;
}

// ---- the rear-view mirror ----------------------------------------------------------------------
// FEngHud::SetHudFeatures 0x800b6560: HUD bit 0x1000 (Player::DetermineHudFeatures 0x8002ec48: the
// display settings' mirror byte, not while looking back) makes the RearViewMirrorCameraMover
// (Player::SetRearViewMirrorCameraMover 0x8002b6e0) for view 3; main.c turns it on and off.
void racescene_set_mirror(bool on) {
	if (on != s_rvmOn)
		rlog("rear-view mirror %s", on ? "on" : "off");
	s_rvmOn = on;
	if (!on)
		s_rvmDrawn = false;
}

// Player +0x490: the look-back button is held (RacingJoyHandler 0x80032e7c).
bool racescene_looking_back(void) {
	return s_ready && s_simOn && s_dcam.lookbackTarget > 0.0f;
}

C3D_Tex* racescene_mirror(C3D_RenderTarget** target) {
	if (!s_rvmDrawn || !s_rvmTarget)
		return NULL;
	if (target)
		*target = s_rvmTarget;
	return &s_rvmTex;
}

// RearViewMirrorCameraMover::Update 0x8009293c: the player's car matrix turned to look out of its
// back, RVMOffsetInCar (0, 0.5, 0) added in the view (the eye half a metre up the car), the
// camera's FOV 0x4e20 (Camera +0xc4, across) and its near / far 0.75 / 192 (+0xbc / +0xc0,
// 0x802715d8). The view's picture: the scenery, the other cars, the traffic and their lights.
// PORT: drawn once a frame for both eyes, no reflection, shadows, particles or crowd.
static void rvm_draw(void) {
	s_rvmDrawn = false;
	if (!s_rvmOn || !s_rvmTarget || !s_simOn || s_debugCam || s_nisCamOn || !s_car[0])
		return;
	const u64 t0 = svcGetSystemTick();
	const float (*R)[3] = (const float (*)[3])s_carRot[0];
	float pos[3], eye[3], look[3], up[3];
	carsim_position(&s_sim, pos);
	for (int k = 0; k < 3; k++) {
		up[k] = R[2][k];
		eye[k] = pos[k] + 0.5f * R[2][k];
		look[k] = eye[k] - R[0][k];
	}
	const float fovx = (float)0x4e20 * BANGLE_TO_RAD;
	const float fovy = 2.0f * atanf(tanf(fovx * 0.5f) / RVM_ASPECT);
	C3D_Mtx proj, view, vp;
	Mtx_Persp(&proj, fovy, RVM_ASPECT, 0.75f, 192.0f, false);
	Mtx_LookAt(&view, FVec3_New(eye[0], eye[1], eye[2]), FVec3_New(look[0], look[1], look[2]),
		FVec3_New(up[0], up[1], up[2]), false);
	Mtx_Multiply(&vp, &proj, &view);
	float f[3] = { look[0] - eye[0], look[1] - eye[1], look[2] - eye[2] };
	norm3(f);
	float r[3] = { f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0] };
	norm3(r);
	const float dn[3] = { f[1] * r[2] - f[2] * r[1], f[2] * r[0] - f[0] * r[2], f[0] * r[1] - f[1] * r[0] };
	light_basis(r, dn, f);
	const float H = carrender_calc_h(fovx);
	trackworld_set_lod_view(eye, H);
	C3D_FrameDrawOn(s_rvmTarget);
	model3d_begin();
	model3d_clear(0xFF000000u);
	skyrender_draw(&vp);
	headlight_set(GFX(HEADLIGHTS) != 0);
	trackworld_set_far_cull(192.0f);
	trackworld_draw(&vp);
	trackworld_set_far_cull(0.0f);
	headlight_set(false);
	worldobj_draw(&vp, eye);
	for (int i = 1; i < s_numCars; i++)
		if (s_car[i] && !car_blinked_out(i)) {
			carrender_pick_lod(s_car[i], H, eye, f, s_carOrigin[i]);
			Model3DLight cl;
			carrender_draw(s_car[i], &vp, (const float (*)[3])s_carRot[i], s_carOrigin[i], s_ground[i], eye,
				light_at(s_carOrigin[i], &cl), NULL, s_seconds);
		}
	traffic_draw(&vp, H, eye, f);
	if (GFX(LIGHTGLOW) != 0) {
		FlareView fv = { .vp = &vp, .h = H, .type = FLARE_VIEW_MAIN };
		memcpy(fv.eye, eye, sizeof(fv.eye));
		memcpy(fv.right, r, sizeof(fv.right));
		memcpy(fv.down, dn, sizeof(fv.down));
		memcpy(fv.fwd, f, sizeof(fv.fwd));
		for (int i = 1; i < s_numCars; i++)
			if (s_car[i] && !car_blinked_out(i))
				carrender_draw_flares(s_car[i], &fv, (const float (*)[3])s_carRot[i], s_carOrigin[i], false,
					s_ai[i].pd.brake);
		for (int i = 0; i < s_numTraffic; i++) {
			const TrafficCar* tc = &s_big->tcar[i];
			if (s_tCar[i] && tc->placed && traffic_movement(tc) != TRAFFIC_MOVE_NONE)
				carrender_draw_flares(s_tCar[i], &fv, (const float (*)[3])s_tRot[i], s_tOrigin[i], true,
					tc->ai.pd.brake);
		}
	}
	model3d_end();
	s_rvmDrawn = true;
	static int s_rvmLog;
	if (s_rvmLog++ % 300 == 0)
		rlog("rear-view mirror: drawn in %.2f ms", (double)(svcGetSystemTick() - t0) / (double)SYSCLOCK_ARM11 * 1000.0);
}

void racescene_draw(C3D_RenderTarget* top, int eyeSide, bool second) {
	if (!s_ready)
		return;
	if (!second) {
		memcpy(s_passLast, s_passCur, sizeof(s_passLast));
		memset(s_passCur, 0, sizeof(s_passCur));
	}
	pass_start();
	carrender_set_grid(GFX(SHADOW) != 0);  // SHADOW 0: no grid, no neon (0x56dc30)
	carrender_set_in_game(true);
	carrender_set_min_lod(GFX(CARLOD) == 0 ? 1 : 0);  // CarLOD 0: never LOD A (0x40a580)
	particles_set_world_lod(GFX(WORLDLOD));           // WorldLOD < 2: half the particles
	trackworld_set_lod_swap(GFX(WORLDLOD) < 2);        // WorldLOD < 2: LOD-0 scenery swapped (0x736128 = 2)
	// The debug camera: ComputeBankedUpVector with no bank, world up (0, 0, 1). The chase camera:
	// DriveCameraMover's view matrix and its FOV (DriveCameraFovTable).
	float eye[3], look[3], up[3] = { 0.0f, 0.0f, 1.0f };
	u16 fov = DBG_FOV;
	if (s_debugCam || !s_simOn) {
		memcpy(eye, s_cam.eye, sizeof(eye));
		memcpy(look, s_cam.look, sizeof(look));
	} else if (s_nisCamOn) {
		memcpy(eye, s_nisEye, sizeof(eye));
		memcpy(look, s_nisLook, sizeof(look));
		memcpy(up, s_nisUp, sizeof(up));
		fov = s_nisFov ? s_nisFov : drivecam_fov(&s_dcam);
	} else {
		drivecam_look(&s_dcam, eye, look, up);
		fov = drivecam_fov(&s_dcam);
		float cp[3];
		carsim_position(&s_sim, cp);
		u16 jfov;
		if (jumpcam_view(cp, eye, look, &jfov)) {  // the TrackCarCameraMover of zones 6 and 7: world up
			up[0] = up[1] = 0.0f, up[2] = 1.0f;
			fov = jfov;  // g_InitJumpZoom's 20 degrees
		}
	}
	C3D_Mtx proj, view, vp;
	C3D_Mtx monoProj, monoVp;
	Mtx_PerspTilt(&monoProj, (float)fov * BANGLE_TO_RAD, CAM_ASPECT, CAM_NEAR, CAM_FAR, false);
	// PORT (#81, stereoscopic 3D): each eye's projection, its screen plane at the 3-D Focus. As
	// NFSU2-3DS stereo_eye: a point at depth z sits 200 iod (1/screen - 1/z) / tanHalfX pixels
	// apart across the panel's 400, so the eyes' offset is what puts the far distance pxInf apart
	// whatever the camera's FOV (the jump camera's 20 degrees as the chase camera's).
	const float tanHalfX = tanf((float)fov * BANGLE_TO_RAD * 0.5f) * CAM_ASPECT;
	const float iod = (float)eyeSide * s_stereoPxInf * s_stereoScreen * tanHalfX / 200.0f;
	if (iod != 0.0f)
		Mtx_PerspStereoTilt(&proj, (float)fov * BANGLE_TO_RAD, CAM_ASPECT, CAM_NEAR, CAM_FAR, iod, s_stereoScreen, false);
	else
		proj = monoProj;
	Mtx_LookAt(&view, FVec3_New(eye[0], eye[1], eye[2]), FVec3_New(look[0], look[1], look[2]),
		FVec3_New(up[0], up[1], up[2]), false);
	Mtx_Multiply(&vp, &proj, &view);
	Mtx_Multiply(&monoVp, &monoProj, &view);

	// TheOnlyEnvMap from the player's car + EnvMapEyeOffset (0, 0, 0.95) (0x80283654), turned to
	// this view's camera, as miniworld_draw; the cars read it at their normal in view space.
	// The PC's ENVMAP setting (#100, 0x409580 / 0x40ad60): 0 none, 1..3 its face schedule.
	// WORLDENVMAP 1 draws the world's env models into the faces too (draw_env_face).
	if (s_env && s_car[0] && GFX(ENVMAP) > 0) {
		const float envEye[3] = { s_carOrigin[0][0], s_carOrigin[0][1], s_carOrigin[0][2] + 0.95f };
		if (!second) {
			// PORT: in 3-D every other pass is drawn twice, so ENVMAP 3 (all six faces every
			// frame, ~25k more triangles than 2) takes the GameCube's schedule (level 2).
			const int lvl = eyeSide != 0 && GFX(ENVMAP) > 2 ? 2 : GFX(ENVMAP);
			static int s_envLogged = -1;
			if (lvl != GFX(ENVMAP) && s_envLogged != lvl) {
				rlog("env map: ENVMAP %d drawn at level %d in 3-D", GFX(ENVMAP), lvl);
				s_envLogged = lvl;
			}
			envmap_set_level(lvl);
			envmap_render_with(s_env, draw_env_face, NULL, eye, envEye);
		}
		float viewRot[3][3];
		float b[3] = { eye[0] - look[0], eye[1] - look[1], eye[2] - look[2] };
		norm3(b);
		memcpy(viewRot[2], b, sizeof(b));
		// Mtx_LookAt's: right = up x back, then up = back x right.
		float x[3] = { up[1] * b[2] - up[2] * b[1], up[2] * b[0] - up[0] * b[2], up[0] * b[1] - up[1] * b[0] };
		norm3(x);
		memcpy(viewRot[0], x, sizeof(x));
		viewRot[1][0] = b[1] * x[2] - b[2] * x[1];
		viewRot[1][1] = b[2] * x[0] - b[0] * x[2];
		viewRot[1][2] = b[0] * x[1] - b[1] * x[0];
		model3d_set_car_env(envmap_sphere(s_env), viewRot);
	} else
		model3d_set_car_env(NULL, NULL);
	pass_mark(PP_ENV);
	// The camera's frame (bWare's right, down, forward) for the front end's light rig.
	float f[3] = { look[0] - eye[0], look[1] - eye[1], look[2] - eye[2] };
	norm3(f);
	float r[3] = { f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0] };
	norm3(r);
	const float dn[3] = { f[1] * r[2] - f[2] * r[1], f[2] * r[0] - f[0] * r[2], f[0] * r[1] - f[1] * r[0] };
	if (!second)
		rvm_draw();  // (sets its own light basis)
	// elSetupLights in a race: the ShaperLightsIG rig and the track's lights, per model (light_at).
	light_basis(r, dn, f);
	Model3DLight light;  // the rig alone, for the NIS crowd
	model3d_light_ig(&light, r, dn, f, NULL, 0);  // view 3 (eDisplayFrame draws the RVM views before the player's)
	u64 t0 = svcGetSystemTick();
	trackworld_set_lod_view(eye, carrender_calc_h((float)fov * BANGLE_TO_RAD));
	// #56, eDisplayFrame's reflection pass (view 4, before the main views): the same camera into
	// the wet road's picture -- the reflection scenery (StuffScenery with 0x800), then
	// RenderCarReflections (the player's car at LOD D, mirrored). Cleared to black (PORT: the
	// view's clear). Then RenderFlares(view, 1): every car's headlights and brake lights as
	// flareType 2, mirrored in its ground (flares.c). eRenderWorldLightFlares(view, 2) first: the
	// streetlights' glow mirrored in the road under them (worldflares.c).
	// One picture for both eyes, from the middle (monoVp).
	// The PC's settings (#100, 0x409580): ROADREFLECTION 0 no reflection view; 1 the view with the
	// flares only; 2 the scenery and the cars too (0x446730, 0x570950). LIGHTGLOW the flares, in
	// this view and the main one (0x544f30, 0x570c70).
	const int refl = GFX(ROADREFLECTION);
	const bool glow = GFX(LIGHTGLOW) != 0;
	// 0x409580: LIGHTSTREAKS with LIGHTGLOW on puts the main view's flare pass into the streak
	// buffer (0x409b70, trails.c).
	if (!second)
		trails_frame(glow && (GFX(LIGHTSTREAKS) != 0 || s_dbgLightStreaks), s_smearDt);
	if (s_wetTarget && refl > 0 && !second) {
		C3D_Mtx vp = monoVp;
		C3D_FrameDrawOn(s_wetTarget);
		model3d_begin();
		model3d_clear(0xFF000000u);
		if (refl > 1) {
			trackworld_draw_reflection(&vp);
			if (s_car[0] && !car_blinked_out(0))
			{
				Model3DLight cl;
				carrender_draw_reflection(s_car[0], &vp, (const float (*)[3])s_carRot[0], s_carOrigin[0], eye,
					light_at(s_carOrigin[0], &cl));
			}
		}
		FlareView rfv = { .vp = &vp, .h = carrender_calc_h((float)fov * BANGLE_TO_RAD), .type = FLARE_VIEW_REFLECT };
		memcpy(rfv.eye, eye, sizeof(rfv.eye));
		memcpy(rfv.right, r, sizeof(rfv.right));
		memcpy(rfv.down, dn, sizeof(rfv.down));
		memcpy(rfv.fwd, f, sizeof(rfv.fwd));
		if (glow)
			worldflares_draw(&rfv);
		for (int i = 0; i < s_numCars && glow; i++)
			if (s_car[i] && !car_blinked_out(i)) {
				rfv.plane = s_ground[i];
				carrender_draw_flares(s_car[i], &rfv, (const float (*)[3])s_carRot[i], s_carOrigin[i], false,
					i == 0 ? s_playerBrake : s_ai[i].pd.brake);
			}
		for (int i = 0; i < s_numTraffic && glow; i++) {
			const TrafficCar* tc = &s_big->tcar[i];
			if (s_tCar[i] && tc->placed && traffic_movement(tc) != TRAFFIC_MOVE_NONE) {
				rfv.plane = s_tGround[i];
				carrender_draw_flares(s_tCar[i], &rfv, (const float (*)[3])s_tRot[i], s_tOrigin[i], true,
					tc->ai.pd.brake);
			}
		}
		model3d_end();
	}
	pass_mark(PP_REFL);
	C3D_FrameDrawOn(top);
	model3d_begin();
	// eDisplayFrame 0x80004fc0: StuffSky before StuffScenery.
	skyrender_draw(&vp);
	pass_mark(PP_SKY);
	model3d_set_wet(s_wetTarget && refl > 0 ? &s_wetTex : NULL, s_wetST);
	// HEADLIGHTS (Speed.exe 0x408f00 adds view 7 only when 0x700e80 != 0; 0x409580 then tags).
	headlight_set(GFX(HEADLIGHTS) != 0);
	trackworld_draw(&vp);
	headlight_set(false);
	worldobj_draw(&vp, eye);
	smokeable_draw(&vp, eye);
	model3d_set_wet(NULL, NULL);
	pass_mark(PP_WORLD);
	s_fWorld = svcGetSystemTick() - t0;
	s_prof.world += s_fWorld;
	t0 = svcGetSystemTick();
	// Render's LOD choice (carrender_pick_lod): H from the view's FOV (CreateViewMatricies,
	// CalculateH), the camera's position and forward.
	const float H = carrender_calc_h((float)fov * BANGLE_TO_RAD);
	int px[RACE_MAX_CARS] = { 0 };
	for (int i = 0; i < s_numCars; i++)
		if (s_car[i])
			px[i] = carrender_pick_lod(s_car[i], H, eye, f, s_carOrigin[i]);
	// Camera +0x274 (DriveCameraMover::Update: set when the POV is not outside, Bumper / in car):
	// the player's car is not drawn.
	const bool hidePlayer = !s_debugCam && s_dcam.carNotToRender;
	// Render's fancy shadow (carshadow.c), each car's from its hull (Car +0x3c) and the topology
	// that follows it (Car +0x518), before the cars.
	carshadow_begin(&vp, eye);
	skids_draw(eye, f, H);  // RenderSkids, on the road under the shadows
	if (!second) {  // CalcBurnout's launch, as it starts and ends
		static int lastBurn;
		const int burn = carsim_burnout(&s_sim);
		if ((burn != 0) != (lastBurn != 0))
			rlog("burnout: %s (%d grip swaps)", burn ? "started" : "over", burn);
		lastBurn = burn;
	}
	if (s_frames % 300 == 299 && !second) {
		int ns, nseg, nd;
		skids_stats(&ns, &nseg, &nd);  // (both eyes' passes counted in stereo)
		int pp, pg, pd;
		particles_stats(&pp, &pg, &pd);
		rlog("particles: %d live in %d group(s), %d drawn last frame", pp, pg, pd);
		rlog("skids: %d set(s), %d segment(s), %d drawn", ns, nseg, nd);
		int wl, wd;
		worldobj_stats(&wl, &wd);
		rlog("world objects: %d, %d drawn last frame", wl, wd);
		Model3DPointLight tl[MODEL3D_MAX_POINT_LIGHTS];
		rlog("track lights at the player's car: %d", tracklights_query(s_carOrigin[0], tl));
		rlog("steering: last yaw-control contact %.1f s ago (top speed %.1f m/s)",
			s_sim.yawHitAt >= 0.0f ? (double)(s_sim.clock - s_sim.yawHitAt) : -1.0, (double)s_sim.theoTop);
		rlog("wheels' terrain / road noise: %d %.3f, %d %.3f, %d %.3f, %d %.3f", s_sim.wheel[0].terrain,
			(double)s_sim.wheel[0].noise, s_sim.wheel[1].terrain, (double)s_sim.wheel[1].noise, s_sim.wheel[2].terrain,
			(double)s_sim.wheel[2].noise, s_sim.wheel[3].terrain, (double)s_sim.wheel[3].noise);
		int sn, sl, sk, sd;
		smokeable_stats(&sn, &sl, &sk, &sd);
		rlog("smokeables: %d spawners, %d live, %d knocked loose, %d drawn", sn, sl, sk, sd);
		rlog("wet road: %lu batch draw(s), %lu reflected flare(s) in 300 frames",
			(unsigned long)model3d_wet_take(), (unsigned long)flares_reflect_take());
		rlog("world light flares: %lu submitted in 300 frames (section %d)", (unsigned long)worldflares_take(),
			trackworld_drivable_section());
	}
	for (int i = 0; i < s_numCars; i++) {
		if (!s_car[i] || car_blinked_out(i) || (i == 0 && hidePlayer))
			continue;
		const CollCarBody* b = i == 0 ? (s_bodyOn ? &s_body : NULL) : (s_oppCollOn[i] ? &s_oppBody[i] : NULL);
		// Speed.exe 0x56dc30 draws this hull shadow only at SHADOW 2 (1 < 0x700e7c); 1 keeps the
		// grid and the neon (carrender_set_grid).
		if (!b || (i > 0 && !s_oppOn[i]) || GFX(SHADOW) < 2)
			continue;
		float p[3];
		carsim_position(i == 0 ? &s_sim : &s_oppSim[i], p);
		carshadow_draw(b->prim, (const float (*)[3])s_carRot[i], p, i == 0 ? &s_groundCoord : &s_big->oppGround[i],
			carrender_lod(s_car[i]), px[i]);
		if (i == 0 && s_frames == 30 && !second)
			rlog("car shadow: %d point(s), LOD %d, %d px", carshadow_last_count(), carrender_lod(s_car[i]), px[i]);
	}
	carshadow_end();
	pass_mark(PP_SHADOW);
	for (int i = 0; i < s_numCars; i++)
		if (s_car[i] && !car_blinked_out(i) && !(i == 0 && hidePlayer)) {
			Model3DLight cl;
			carrender_draw(s_car[i], &vp, (const float (*)[3])s_carRot[i], s_carOrigin[i], s_ground[i], eye,
				light_at(s_carOrigin[i], &cl), NULL, s_seconds);
		}
	pass_mark(PP_CARS);
	traffic_draw(&vp, H, eye, f);  // the traffic cars (the "traffic" section)
	pass_mark(PP_TRAFFIC);
	// #104: the NIS scene's people (WorldObjects, drawn with the world's other models).
	// CROWD 0 (#100): Speed.exe's WorldModel render 0x591e40 returns for a model whose SpaceNode
	// (+0x60) hangs on a parent (+0xe8) -- the NIS scene's people, placed from its starting
	// matrix; the cohort's props (worldobj.c) have none and still draw.
	if ((s_nisOn || s_nisTail) && GFX(CROWD) != 0) {
		nis_draw_crowd(&vp, eye, &light);
		if (s_frames % 60 == 59 && !second) {
			int seen = 0;
			float ms = 0.0f;
			const int n = nis_crowd_stats(&seen, &ms);
			if (n)
				rlog("NIS crowd: %d people, %d in view, skinned in %.2f ms", n, seen, (double)ms);
		}
	}
	pass_mark(PP_CROWD);
	// eDisplayFrame: RenderEffects(view) after RenderCars (#100).
	if (GFX(PARTICLESYSTEMS) > 0) {
		if (!second)
			particles_set_eye(eye);  // UpdateInterestPoints: the view's camera
		particles_draw(&vp, eye, r, dn, f);
	}
	pass_mark(PP_PARTICLES);
	// RenderFlares 0x801755c8 (after the cars): each car ShouldCarBeRendered passes, up to 99,
	// its headlights and brake lights (CarRenderInfo::RenderFlare 0x801717cc).
	FlareView fv = { .vp = &vp, .h = H, .type = FLARE_VIEW_MAIN };
	memcpy(fv.eye, eye, sizeof(fv.eye));
	memcpy(fv.right, r, sizeof(fv.right));
	memcpy(fv.down, dn, sizeof(fv.down));
	memcpy(fv.fwd, f, sizeof(fv.fwd));
	// The PC's LIGHTSTREAKS (0x409580 / 0x409b70): the flare pass into the streak buffer, then
	// the buffer added over the view (trails.c).
	const int teye = second ? 1 : 0;
	const bool streak = glow && trails_begin(top, teye);
	if (streak)
		model3d_resume();
	// eDisplayFrame 0x80005078: eRenderWorldLightFlares(view, 0) in the player's view.
	if (glow)
		worldflares_draw(&fv);
	for (int i = 0; i < s_numCars && glow; i++)
		if (s_car[i] && !car_blinked_out(i) && !(i == 0 && hidePlayer))
			carrender_draw_flares(s_car[i], &fv, (const float (*)[3])s_carRot[i], s_carOrigin[i], false,
				i == 0 ? s_playerBrake : s_ai[i].pd.brake);
	for (int i = 0; i < s_numTraffic && glow; i++) {
		const TrafficCar* tc = &s_big->tcar[i];
		if (s_tCar[i] && tc->placed && traffic_movement(tc) != TRAFFIC_MOVE_NONE)
			carrender_draw_flares(s_tCar[i], &fv, (const float (*)[3])s_tRot[i], s_tOrigin[i], true, tc->ai.pd.brake);
	}
	if (streak) {
		trails_end(top, teye);
		model3d_resume();
	}
	pass_mark(PP_FLARES);
	s_fCars = svcGetSystemTick() - t0;
	s_prof.cars += s_fCars;
	if (!second)
		s_prof.n++;
	model3d_end();
	// eDisplayFrame: eMotionBlurEffect over the player's view once it is drawn (smear.c), the
	// PC's MOTIONBLUR setting (#100, 0x40cd40). Its camera: this frame's eye and basis (r, up
	// from dn, f); the nitrous look: the player's bottle burning.
	if (!second) {
		const float upv[3] = { -dn[0], -dn[1], -dn[2] };
		const bool mblur = GFX(MOTIONBLUR) != 0 || s_dbgMotionBlur;
		smear_update(mblur && !s_debugCam, s_smearDt, eye, r, upv, f,
			s_simOn && carsim_nitrous_on(&s_sim));
		s_smearDt = 0.0f;
		if (s_frames % 300 == 150) {
			float k, t;
			int st;
			smear_debug(&k, &t, &st);
			if (mblur)
				rlog("motion blur: speed factor %.2f, nitrous ramp %.1f (state %d)", (double)k, (double)t, st);
		}
	}
	smear_draw(top);
	pass_mark(PP_SMEAR);
	if (!second)
		pass_log();
}

// ---- what the HUD track map reads (trackmap.c, NFSUG-3DS #63) ----------------------------------

const u8* racescene_track_info(void) {
	return s_ready ? s_trackInfo : NULL;
}

int racescene_world_timer(void) {
	return s_clock.timer;
}

// TrackMap::GetCameraDirection 0x801a0910 reads the player view's Camera: its Direction
// (CameraParams +0x50, which Camera::SetCameraMatrix 0x800886cc sets to the view matrix's third
// column, normalised -- the way the camera looks, in the world) and the DriveCameraMover's
// GetLookbackAngle (+0x44). False when the view's mover is not the DriveCameraMover (the port's
// debug camera) or there is no car.
bool racescene_map_camera(float dir[3], u16* lookback) {
	if (!s_ready || !s_simOn || s_debugCam)
		return false;
	float d[3] = { s_dcam.view[0][2], s_dcam.view[1][2], s_dcam.view[2][2] };
	const float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
	if (!(l > 0.0f))
		return false;
	for (int k = 0; k < 3; k++)
		dir[k] = d[k] / l;
	*lookback = s_dcam.lookbackAngle;
	return true;
}

int racescene_num_cars(void) {
	return s_ready ? s_numCars : 0;
}

// Car i (0 the player, then the AI racers): Car +0x5c, +0x3b0 and the matrix's forward row
// (+0x8c). False when there is no such car. PORT: TrackMap::Render's two per-car tests (+0x4b0,
// +0x894) are read as "the car is in the race", which every car the port builds is.
bool racescene_map_car(int i, float pos[3], u16* heading, float fwd[3]) {
	if (!s_ready || i < 0 || i >= s_numCars || i >= RACE_MAX_CARS || !s_car[i])
		return false;
	const CarSim* c = i == 0 ? (s_simOn ? &s_sim : NULL) : (s_oppOn[i] ? &s_oppSim[i] : NULL);
	if (c) {
		float m[4][4];
		carsim_position(c, pos);
		carsim_matrix4(c, m);
		*heading = carsim_heading(c);
		for (int k = 0; k < 3; k++)
			fwd[k] = m[0][k];
	} else {
		for (int k = 0; k < 3; k++) {
			pos[k] = s_carOrigin[i][k];
			fwd[k] = s_carRot[i][0][k];
		}
		*heading = batan(fwd[0], fwd[1]);
	}
	return true;
}
