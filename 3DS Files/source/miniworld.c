// miniworld -- the front end's 3D backdrop (TASKS.md #93 stage 1). New for NFSUG-3DS.
//
// What retail draws behind the main menu (Speed.elf, the GameCube debug build):
// - GarageMainScreen::HandleRender 0x800bee60 draws its PLATFORM only when MiniWorldEnabled
//   (0x803c123c) is 0. It is 1, so the scene is FrontEndMiniWorld (0x8033d0e0): an endless road
//   that scrolls under the car, plus the sky (StuffSky 0x801772c0, DrawSky 0x803c1d0c = 1).
// - The camera is SelectCarCameraMover's (ctor 0x800942e8). The GameMainMenuScreen ctor
//   (0x800c0b10) calls SetDramaticMode(0) (0x800952fc), which puts the mover in mode 1 with
//   dramatic camera 0, so Update (0x80094788) builds the view from DramaticCameraData[0]
//   (0x803099d4, its values copied from 0x802716ac.. by the ctor).
// - Before the main menu (the PC's profile screen, whose ctor 0x417700 puts the car on the
//   backdrop too) nothing has called SetDramaticMode, so the mover is still in the ctor's mode 3,
//   the orbit, at its defaults: behind the car and to its left, 1 m up (the PC's profile screen
//   shows exactly that view).
// - The car (stage 2): the GameMainMenuScreen ctor builds its RideInfo from the FE_SKYLINE preset
//   (BuildRideInfoFromPreset 0x800c0400); carbuild.c (#93 step B) builds its models from that
//   ride the way CarRenderInfo's ctor and Render (0x80171cdc) do, and main.c hands them here. RenderFrontEndCar (0x80174c98) puts it at
//   (x, 0, wheel 0's radius - its z + CarShadowElevationFE 0.02), and Render adds 0.01, with no
//   rotation: it faces +X, down the road. It is lit by the front end's rig (model3d_light_fe).
// - The camera moves as SelectCarCameraMover::Update (0x80094788) moves it: the orbit (mode 3)
//   turned by CarOrbiter's events, the blends of SetDramaticMode and the drive-on camera; the car
//   drives on at the first load (GarageMainScreen::HandleTick 0x800bdadc, TriggerDriveOn
//   0x800bda04) and its wheels roll with the road and the drive (UpdateRenderingCarParameters
//   0x800be950). miniworld_input maps L/R and the C-stick to CarOrbiter's orbit events.
// - The car's shine (stage 3): the specular and the reflection of ps_Model mode 7 (model3d.c). The
//   reflection reads TheOnlyEnvMap's sphere map, built each frame (envmap.c) from six faces
//   around a camera 0.95 m over the car (EnvMapEyeOffset 0x8034bf24) that hold only the road:
//   MiniWorld::SetupRenderParameters (0x800bb6b4) gives the env views (10..15) the "_Y" segment
//   models and NumVisibleSegmentsEnv (r13-0x7464, 1) segments a side.
// - The car's shadow (stage 3): CarRenderInfo::Render's simple grid under %s_SHADOWFE, drawn
//   before the car (tools/car_pack.py shadow_model has the retail details).
// - The neon (#70): the same grid's second layer under %s_NEON, in the neon part's colour
//   pulsing on the RealTimer (carrender.c's neon_colour), drawn after the shadow.
// - The light flares (stage 3, flares.c): the road's overhead lights after the road
//   (MiniWorld::RenderFlares 0x800bba60, flareType 0) and, in each env face, before its road
//   (RenderFlaresFrontEndMiniWorld, flareType 1); the car's headlights and brake lights after the
//   car (RenderFEFlares 0x80175514).
// - The car change (#93 step D): GarageMainScreen::HandleTick's states 0..2 with GarageCarLoader
//   (carloader.c): the camera swings to the drive-off spot (MoveToCarDriveOffCamera 0x800954f4),
//   the car drives off (TriggerDriveOff 0x800bd950) while the next one loads, then the new car
//   drives on; a car of the same type is swapped in place. The swap remakes the models from the
//   new build (FrontEndRenderingCar::ReInit).
// - The idle auto-rotate (HandleTick's tail): on the car-select screens (dramatic mode 4), 30 s
//   without input turn the orbit at 0.15 a tick, and from 30 s more on it also rocks up and down.
// The drive sounds 0x53/0x54/0x55 (EAXFrontEnd's PlayDriveOnSnd / EndDriveOnSnd): ugengine.c.
#include "miniworld.h"

#include <citro3d.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "carloader.h"
#include "carrender.h"
#include "dbglog.h"
#include "envmap.h"
#include "flares.h"
#include "model3d.h"
#include "ugengine.h"

static Model3D* s_road;
static Model3D* s_roadEnv;  // the "_Y" segments, the env views' (FE_ROAD_Y.NFSC)
static EnvMap* s_env;
static Model3D* s_sky;
// The car (carrender.c: CarRenderInfo's models, wheel table, shadow and neon grids).
static CarRender* s_cr;
static bool s_carHidden; // GarageMainScreen +0x98 (JustSetCarVisibility)
// The car's place: x is the drive-on's (s_drive.x), z the ride height (CarBuild.rideHeight; the
// Skyline's is 0.3266 - 0.1463 + 0.02 + 0.01).
static float s_carOrigin[3] = { 0.0f, 0.0f, 0.2103f };
static const float k_carRot[3][3] = { { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f } };

// GarageMainScreen's drive (HandleTick 0x800bdadc): state +0xe8, x +0xec, t +0xfc; dx is
// +0x100, the x step this frame that the wheels roll by.
static struct {
	int state;  // 0 the camera to the drive-off spot, 1 driving off, 2 waiting for the next car,
	            // 3 driving on, 4 parked
	float x, prevX, dx, t;
	float accel, v0, x0;  // +0xf0, +0xf4, +0xf8: x = 0.5 a t^2 + v0 t + x0 while driving off
} s_drive;

// GarageMainScreen +0x120, the dramatic mode SetDramaticMode was last given (-1: none yet).
static int s_dramatic = -1;

// The idle auto-rotate's globals (r13-relative): ContinueAutoRotateTimer r13-0x57c4 (the last
// input), r13-0x57c0 (the rocking's phase), AutoRotateCarMode r13-0x7498 (1 at boot),
// AutoRotateLongDelay r13-0x7490 (0 at boot). RealTimer times, here osGetTime() milliseconds.
static struct {
	u64 lastInput, phase;
	bool on, longDelay;
} s_ar = { 0, 0, true, false };

static void mover_init(void);
static void car_set(const CarBuild* car);
static void autorotate_reset(void);
static void autorotate_tick(void);
static void drive_on(void);
static void drive_tick(float dt);
static void mover_update(float dt);

static void wlog(const char* fmt, ...) {
	char b[300];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	dbglog_line("miniworld: ", b);
}

// ---- MiniWorld (FrontEndMiniWorld) ----------------------------------------------------------
// The tunables, r13-relative in the SDA (r13 = 0x803c86c0); their initial values.
#define MW_SPEED_KMH 50.0f        // MiniWorld_Speed (r13-0x747c): Init's current and target
#define MW_SPEED_CHANGE 10.0f     // SpeedChange (r13-0x7478), km/h per second
#define MW_POSITION_Y 0.0f        // PositionY (r13-0x7474)
#define MW_POSITION_Z 0.291f      // PositionZ (r13-0x7470)
#define MW_VISIBLE_MAIN 2         // NumVisibleSegmentsMain (r13-0x746c)
#define MW_VISIBLE_ENV 1          // NumVisibleSegmentsEnv (r13-0x7464)
#define MW_WRAP 200.0f            // param[0], from 0x802741cc: two sets of 100 m
#define MW_SEGMENT 100.0f         // 0x80274218 / 0x8027421c

static struct {
	float wrap;     // param[0]
	float pos;      // param[1]
	float step;     // param[2], last frame's distance
	float speed;    // param[3], km/h
	float target;   // param[4], km/h: SetMiniWorldCarSpeedFast/Cruising/Slow set 50/20/1
	float seconds;  // RealTimer in seconds (ticks x 0.00025)
} s_mw;

static void env_log(const char* s) {
	dbglog_line("miniworld: ", s);
}

static void car_log(const char* line) {
	dbglog_line("miniworld: ", line);
}

// The car, from carbuild.c's outputs (carrender_create parses them into the models' own memory:
// the caller frees them after), in place of the last one; NULL for none. Called between frames
// (C3D_FRAME_SYNCDRAW has waited for the GPU), so the old models can go. NFSUG-3DS: the models
// and their draw are carrender.c's, shared with the race (racescene.c).
static void car_set(const CarBuild* car) {
	carrender_free(s_cr);
	s_cr = carrender_create(car, car_log);
	if (!s_cr)
		wlog("no car on the backdrop (carbuild.c built none; its lines above say why)");
	else
		s_carOrigin[2] = carrender_ride_height(s_cr);
	flares_set_car(s_cr ? car->flares.data : NULL, s_cr ? car->flares.len : 0);
}

static char s_gameDir[160];  // for the drive sounds' bank

static bool s_loadParked;  // miniworld_load_parked: the car is already there

bool miniworld_load_parked(const char* gameDir, const CarBuild* car) {
	s_loadParked = true;
	const bool ok = miniworld_load(gameDir, car);
	s_loadParked = false;
	return ok;
}

bool miniworld_load(const char* gameDir, const CarBuild* car) {
	snprintf(s_gameDir, sizeof s_gameDir, "%s", gameDir);
	char p[300];
	snprintf(p, sizeof(p), "%s/FRONTEND/FE_ROAD.NFSC", gameDir);
	s_road = model3d_load(p);
	snprintf(p, sizeof(p), "%s/FRONTEND/FE_SKYDOME.NFSC", gameDir);
	s_sky = model3d_load(p);
	if (!s_road || !s_sky) {
		wlog("FE_ROAD/FE_SKYDOME missing (tools/stage.py packs them) -- no backdrop");
		miniworld_free();
		return false;
	}
	// The reflection: the env views' road and TheOnlyEnvMap (eInitEnvMap).
	snprintf(p, sizeof(p), "%s/FRONTEND/FE_ROAD_Y.NFSC", gameDir);
	s_roadEnv = model3d_load(p);
	if (!s_roadEnv)
		wlog("FE_ROAD_Y.NFSC missing (tools/stage.py packs it) -- the car reflects nothing");
	else if (!s_env)
		s_env = envmap_create(env_log);
	if (!flares_load(gameDir, NULL, 0))
		wlog("FE_FLARES.NFSC missing (tools/stage.py packs it) -- no light flares");
	car_set(car);
	// MiniWorld::Init 0x800bae3c.
	s_mw.wrap = MW_WRAP;
	s_mw.pos = 0.0f;
	s_mw.step = 0.0f;
	s_mw.speed = s_mw.target = MW_SPEED_KMH;
	s_mw.seconds = 0.0f;
	mover_init();
	// The first load counts as a car change (LoadRideInfo: no current car), so HandleTick's
	// state 4 -> 2 -> TriggerDriveOn: the car drives on as soon as it is there.
	// PORT (user, 2026-11-25): back from a race (miniworld_load_parked), retail's garage car never
	// left: it is parked (state 4, x 0) with no drive-on.
	if (s_cr && s_loadParked) {
		s_drive.state = 4;
		s_drive.t = 0.0f;
		s_drive.x = s_drive.prevX = s_drive.dx = 0.0f;
		s_carOrigin[0] = 0.0f;
		autorotate_reset();
		wlog("car: parked (back from a race)");
	} else if (s_cr)
		drive_on();
	wlog("road and sky loaded; %d batch(es) without their texture",
		model3d_missing_batches(s_road) + model3d_missing_batches(s_sky));
	return true;
}

void miniworld_free(void) {
	envmap_destroy(s_env);
	s_env = NULL;
	model3d_set_car_env(NULL, NULL);
	model3d_free(s_roadEnv);
	s_roadEnv = NULL;
	model3d_free(s_road);
	model3d_free(s_sky);
	carrender_free(s_cr);
	s_cr = NULL;
	s_road = s_sky = NULL;
	flares_free();
}

bool miniworld_ready(void) {
	return s_road && s_sky;
}

void miniworld_update(float dt) {
	if (!miniworld_ready())
		return;
	s_mw.seconds += dt;
	// UpdateGarageCarLoaders (FEngUpdate 0x80103a6c), once a frame.
	carloader_update();
	// MiniWorld::Update 0x800bb2d4 (TweakSpeed 0: the speed eases to its target).
	float v = s_mw.speed;
	if (v > s_mw.target) {
		s_mw.speed = v - MW_SPEED_CHANGE * dt;
		if (s_mw.speed < s_mw.target)
			s_mw.speed = s_mw.target;
	} else if (v < s_mw.target) {
		s_mw.speed = v + MW_SPEED_CHANGE * dt;
		if (s_mw.speed > s_mw.target)
			s_mw.speed = s_mw.target;
	}
	// A slow wobble on the speed: bSin(t x 0.2 + 117) x 3 + bSin(t x 0.125 + 51) x 2, t the
	// real time in seconds (0x802741d8..0x802741ec), faded out between 20 and 5 km/h.
	const float w = sinf(s_mw.seconds * 0.2f + 117.0f) * 3.0f + 2.0f * sinf(s_mw.seconds * 0.125f + 51.0f);
	float add = w;
	if (v < 20.0f)
		add = v >= 5.0f ? w * ((v - 5.0f) / 15.0f) : 0.0f;
	v += add;
	const float ms = v * 1000.0f / 3600.0f;
	s_mw.step = ms * dt;
	s_mw.pos += s_mw.step;
	while (s_mw.pos > s_mw.wrap)
		s_mw.pos -= s_mw.wrap;
	drive_tick(dt);
	autorotate_tick();
	mover_update(dt);
	// UpdateRenderingCarParameters 0x800be950: the wheels roll by the car's x step this frame
	// plus the road's, over the radius. The road moves under the car towards -X, so the car rolls
	// towards +X, a turn about +Y the right-handed way: bWare's RotY with a positive angle.
	carrender_roll(s_cr, s_drive.dx + s_mw.step);
}

// ---- SelectCarCameraMover -------------------------------------------------------------------
// SelectCarCameraData, 13 floats: [0] X rotation, [1] Z rotation, [2] distance (added to the
// translation's z), [3] bank, [4] field of view, [5..7] translation, [8] unused, [9..11] the
// look-at point. All angles in degrees.
#define CD_N 13
// DramaticCameraData (0x803099d4), copied by the ctor from 0x802716ac..
static const float k_dramatic[4][CD_N] = {
	{ 87.239f, 223.068f, 3.19f, 6.626f, 68.466f, 0.736f, 0.92f, 0.0f, 0.0f, 0.0f, -0.92f, 0.859f },
	{ 91.656f, 45.276f, 4.172f, 6.626f, 30.92f, 2.147f, 0.491f, 1.104f, 0.0f, 0.0f, -0.061f, 1.166f },
	{ 87.239f, 213.129f, 4.294f, 6.626f, 30.92f, 1.84f, 0.552f, 1.472f, 0.0f, 0.613f, -0.123f, 0.736f },
	{ 90.27f, 113.684f, 6.0f, 0.0f, 41.238f, 0.0f, 0.75f, 0.0f, 0.0f, -1.207f, -1.084f, 0.774f },
};
// The orbit's defaults: the ctor's (0x80271690..), SetDramaticMode(4)'s goal (0x802717ac..) and
// the drive cameras' (SetWatchCarDriveOnCamera 0x800956ac).
static const float k_orbit[CD_N] = {
	93.0f, 115.0f, 6.0f, 0.0f, 45.0f, 0.0f, 0.75f, 0.0f, 0.0f, 0.0f, 0.0f, 0.75f,
};
// PartCameraInfoTable (0x802bb65c, 0x21 rows of 0x30): the CAR_PART_ID, then the shot
// CarOrbiter::SetLookatPart 0x800bbe34 hands SetDesiredPartLookAtOrientation 0x80094fd0: X, Z,
// distance, bank, field of view, translation, look-at. FindPartCameraInfo 0x800bbdf8 takes the
// first row with the slot (0x27 has two; the second is never reached).
static const struct {
	int slot;
	float v[11];
} k_partCamera[0x21] = {
	{ 0x10, { 87.239f, 176.687f, 6.0f, 0.0f, 19.939f, -3.108f, 0.708f, 0.462f, 0.0f, -0.215f, 0.523f } },
	{ 0x27, { 92.761f, 159.018f, 6.0f, 0.0f, 14.356f, 0.0f, 0.75f, 0.0f, 1.656f, 0.491f, 0.307f } },
	{ 0x01, { 87.508f, 259.029f, 6.0f, 0.0f, 42.675f, 0.0f, 1.0f, 0.0f, 0.061f, -0.368f, 0.599f } },
	{ 0x02, { 88.869f, 112.096f, 6.0f, 0.0f, 40.985f, 0.0f, 1.0f, 0.0f, -0.061f, -0.575f, 0.76f } },
	{ 0x0a, { 84.185f, 314.585f, 6.0f, 0.0f, 40.985f, 0.0f, 1.0f, 0.0f, 0.215f, 0.031f, 1.015f } },
	{ 0x0b, { 96.074f, 19.877f, 6.0f, 0.0f, 36.554f, 2.454f, 1.595f, -0.307f, -0.061f, 1.718f, 0.491f } },
	{ 0x06, { 96.074f, 301.292f, 6.0f, 0.0f, 51.429f, 0.0f, 1.0f, 0.0f, 1.104f, -0.491f, 0.859f } },
	{ 0x08, { 93.046f, 250.339f, 6.0f, 0.0f, 45.0f, 0.0f, 1.0f, 0.0f, -0.061f, -0.613f, 0.575f } },
	{ 0x07, { 98.282f, 242.591f, 6.0f, 0.0f, 35.015f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f } },
	{ 0x11, { 91.656f, 37.546f, 6.0f, 0.0f, 15.46f, 0.0f, 0.75f, 0.0f, 3.129f, 0.613f, 0.307f } },
	{ 0x0c, { 103.804f, 289.325f, 6.0f, 0.0f, 34.339f, 0.0f, 1.0f, 0.0f, -0.096f, -0.161f, 0.611f } },
	{ 0x0f, { 83.077f, 96.292f, 6.0f, 0.0f, 30.638f, 0.0f, 1.0f, 0.0f, -0.646f, -0.456f, 0.585f } },
	{ 0x74, { 94.969f, 302.057f, 6.0f, 0.0f, 49.24f, 0.0f, 1.0f, 0.0f, 1.104f, -0.491f, 0.859f } },
	{ 0x73, { 95.867f, 302.965f, 6.0f, 0.0f, 40.486f, 0.0f, 1.0f, 0.0f, 0.031f, 0.277f, 0.546f } },
	{ 0x0d, { 88.797f, 283.017f, 6.0f, 0.0f, 37.203f, 0.0f, 1.0f, 0.0f, 1.043f, 0.0f, 0.736f } },
	{ 0x0e, { 86.756f, 111.284f, 6.0f, 0.0f, 30.0f, 0.0f, 1.0f, 0.0f, 1.2f, -1.077f, 1.262f } },
	{ 0x14, { 97.477f, 251.446f, 6.0f, 0.0f, 30.638f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f } },
	{ 0x15, { 107.446f, 110.769f, 6.0f, 0.0f, 45.9576f, 0.0f, 1.0f, 0.0f, -1.754f, -0.031f, 1.0f } },
	{ 0x16, { 98.585f, 221.53f, 6.0f, 0.0f, 24.369f, 0.0f, 1.0f, 0.0f, 0.031f, 0.092f, 0.338f } },
	{ 0x17, { 94.154f, 321.231f, 6.0f, 0.0f, 27.692f, 0.0f, 1.0f, 0.0f, -0.031f, -0.4f, 0.523f } },
	{ 0x18, { 91.154f, 127.385f, 6.0f, 0.0f, 36.554f, 0.0f, 1.0f, 0.0f, -1.446f, 0.646f, 0.546f } },
	{ 0x19, { 94.154f, 57.6f, 6.0f, 0.0f, 36.554f, 0.0f, 1.0f, 0.0f, -0.4f, 0.338f, 0.4f } },
	{ 0x13, { 114.261f, 286.687f, 6.0f, 0.0f, 37.546f, 0.0f, 1.0f, 0.0f, 1.534f, 0.184f, 0.798f } },
	{ 0x1e, { 108.554f, 299.077f, 6.0f, 0.0f, 49.846f, 0.0f, 0.75f, 0.0f, 0.462f, -0.585f, 0.462f } },
	{ 0x26, { 104.908f, 119.264f, 6.0f, 0.0f, 34.233f, 0.061f, 0.92f, 0.061f, -0.798f, -0.429f, 0.552f } },
	{ 0x29, { 85.031f, 219.754f, 6.0f, 0.0f, 25.399f, 0.061f, 0.92f, 0.061f, 0.613f, -0.429f, 0.552f } },
	{ 0x28, { 82.822f, 72.883f, 6.0f, 0.0f, 34.233f, 0.061f, 0.92f, 0.061f, -0.798f, 0.736f, 0.552f } },
	{ 0x25, { 111.534f, 258.405f, 6.0f, 0.0f, 35.338f, 0.0f, 0.75f, 0.0f, 0.859f, -0.307f, 0.368f } },
	{ 0x27, { 87.239f, 176.687f, 6.0f, 0.0f, 12.147f, 0.0f, 0.75f, 0.0f, 1.963f, -0.245f, 0.368f } },
	{ 0x1f, { 92.104f, 224.82f, 7.496f, 0.0f, 35.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f } },
	{ 0x20, { 84.0f, 51.8f, 7.496f, 0.0f, 35.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f } },
	{ 0x21, { 90.505f, 314.778f, 7.496f, 0.0f, 35.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f } },
	{ 0x22, { 88.092f, 133.88f, 7.496f, 0.0f, 35.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f } },
};
#define ORBIT_RATE 60.0f       // 0x80271728: the speeds are per 1/60 s
#define ORBIT_X_MAX 140.0f     // 0x80271738
#define ORBIT_X_MIN 85.0f      // 0x8027173c
#define ORBIT_DIST 6.0f        // 0x80271740, the distance's min and max both
#define BLEND_PER_DEG 0.0055f  // FindAnimationTime 0x800957a8 (0x80271814)
#define BLEND_MIN 0.3f         // 0x80271818
#define DRIVE_TIME 1.5f        // HandleTick's states 1 and 3

enum { MV_BLEND, MV_DRAMATIC, MV_WATCH_CAR, MV_ORBIT, MV_HOLD, MV_MAGAZINE };
static struct {
	int mode;                                 // +0x2c
	int idx;                                  // +0x30, the dramatic camera
	float cur[CD_N], start[CD_N], goal[CD_N]; // +0x38, +0x6c, +0xa0
	float vSpeed, hSpeed;                     // +0x140, +0x144
	float elapsed, T;                         // +0x148, +0x14c
	float lookX;                              // +0x150, the driving car's x
	bool lookingAt;                           // +0x34, a part is looked at
	float look[CD_N];                         // +0xd4..+0x100, its shot ([8] unused)
	float mag[CD_N];                          // +0x108..+0x134, mode 5's shot (SetMagazineOrientation)
	// PORT: the yaw L/R and the tilt the C-stick give the dramatic shots (retail has no orbit there), and
	// the last input sent, as the scanner sends an event only on a change.
	float yaw, pitch, inH, inV;
	bool inAny;
} s_mv;

static float wrap360(float a) {
	while (a >= 360.0f)
		a -= 360.0f;
	while (a < 0.0f)
		a += 360.0f;
	return a;
}

// The ctor 0x800942e8: mode 3, the orbit at its defaults.
static void mover_init(void) {
	memset(&s_mv, 0, sizeof(s_mv));
	s_mv.mode = MV_ORBIT;
	s_mv.idx = 4;
	memcpy(s_mv.cur, k_orbit, sizeof(k_orbit));
}

// SetDesiredOrientation 0x80095134 without its mode: start = current, FindBestAngleGoal 0x80095d18
// (X, Z and the bank to whichever of goal, goal +- 360 is nearest), FindAnimationTime.
static void mover_set_goal(const float* goal) {
	memcpy(s_mv.start, s_mv.cur, sizeof(s_mv.start));
	memcpy(s_mv.goal, goal, sizeof(s_mv.goal));
	static const int angles[3] = { 0, 1, 3 };
	for (int k = 0; k < 3; k++) {
		const int i = angles[k];
		float best = s_mv.goal[i];
		if (fabsf(best + 360.0f - s_mv.start[i]) < fabsf(best - s_mv.start[i]))
			best += 360.0f;
		if (fabsf(s_mv.goal[i] - 360.0f - s_mv.start[i]) < fabsf(best - s_mv.start[i]))
			best = s_mv.goal[i] - 360.0f;
		s_mv.goal[i] = best;
	}
	s_mv.elapsed = 0.0f;
	const float d = fabsf(s_mv.goal[0] - s_mv.start[0]) + fabsf(s_mv.goal[1] - s_mv.start[1]) +
	                2.0f * fabsf(s_mv.goal[4] - s_mv.start[4]);
	s_mv.T = d * BLEND_PER_DEG;
	if (s_mv.T < BLEND_MIN)
		s_mv.T = BLEND_MIN;
}

// Modes 0 and 2: s = (sin(u x 180 - 90) + 1) / 2 over the blend's time, Z and the bank wrapped.
// Returns true when the blend is through.
static bool mover_blend(float dt) {
	s_mv.elapsed += dt;
	float u = s_mv.elapsed / s_mv.T;
	if (u > 1.0f)
		u = 1.0f;
	const float s = (sinf((u * 180.0f - 90.0f) * (float)M_PI / 180.0f) + 1.0f) * 0.5f;
	for (int i = 0; i < CD_N; i++)
		s_mv.cur[i] = s_mv.start[i] + (s_mv.goal[i] - s_mv.start[i]) * s;
	s_mv.cur[1] = wrap360(s_mv.cur[1]);
	s_mv.cur[3] = wrap360(s_mv.cur[3]);
	return u >= 1.0f;
}

// MoveNonOrbitValuesToDefault 0x80095818: the bank to 0 at 75 deg/s, the field of view to 45 at
// 50 deg/s, the translation to (0, 0.75, 0) and the look-at to (0, 0, 0.75) at 2.2 per second,
// in steps sized so that all of them get there together (FindNumberOfSteps..; done here as one
// shared fraction of what is left, the same straight lines).
static void mover_non_orbit_to_default(float dt) {
	float bank = s_mv.cur[3];
	if (bank > 180.0f)
		bank -= 360.0f;
	float dt3[3], dl3[3], tl = 0.0f, ll = 0.0f;
	for (int k = 0; k < 3; k++) {
		dt3[k] = k_orbit[5 + k] - s_mv.cur[5 + k];
		dl3[k] = k_orbit[9 + k] - s_mv.cur[9 + k];
		tl += dt3[k] * dt3[k];
		ll += dl3[k] * dl3[k];
	}
	const float df = k_orbit[4] - s_mv.cur[4];
	float need = fabsf(bank) / 75.0f;
	if (fabsf(df) / 50.0f > need)
		need = fabsf(df) / 50.0f;
	if (sqrtf(tl) / 2.2f > need)
		need = sqrtf(tl) / 2.2f;
	if (sqrtf(ll) / 2.2f > need)
		need = sqrtf(ll) / 2.2f;
	const float f = need <= dt ? 1.0f : dt / need;
	s_mv.cur[3] = wrap360(bank - bank * f);
	s_mv.cur[4] += df * f;
	for (int k = 0; k < 3; k++) {
		s_mv.cur[5 + k] += dt3[k] * f;
		s_mv.cur[9 + k] += dl3[k] * f;
	}
}

// SelectCarCameraMover::Update 0x80094788 (no zoom: the distance's clamp is 6..6).
static void mover_update(float dt) {
	switch (s_mv.mode) {
	case MV_BLEND:
		if (mover_blend(dt))
			s_mv.mode = MV_HOLD;
		break;
	case MV_DRAMATIC:
		memcpy(s_mv.cur, k_dramatic[s_mv.idx], sizeof(s_mv.cur));
		break;
	case MV_WATCH_CAR:
		mover_blend(dt);
		s_mv.cur[9] = s_mv.lookX;
		break;
	case MV_ORBIT: {
		const float f = dt * ORBIT_RATE;
		s_mv.cur[1] = wrap360(s_mv.cur[1] + s_mv.hSpeed * f);
		s_mv.cur[0] += s_mv.vSpeed * f;
		if (s_mv.cur[0] > ORBIT_X_MAX)
			s_mv.cur[0] = ORBIT_X_MAX;
		if (s_mv.cur[0] < ORBIT_X_MIN)
			s_mv.cur[0] = ORBIT_X_MIN;
		s_mv.cur[2] = ORBIT_DIST;
		mover_non_orbit_to_default(dt);
		break;
	}
	default:  // MV_HOLD
		break;
	}
	// PORT: the dramatic shots' yaw, at the orbit's rate.
	if (s_mv.mode == MV_DRAMATIC) {
		s_mv.yaw = wrap360(s_mv.yaw + s_mv.inH * ORBIT_RATE * dt);
		// PORT: and its tilt, over the orbit's own range around its default (85..140 about 93).
		s_mv.pitch += s_mv.inV * ORBIT_RATE * dt;
		if (s_mv.pitch > ORBIT_X_MAX - k_orbit[0])
			s_mv.pitch = ORBIT_X_MAX - k_orbit[0];
		if (s_mv.pitch < ORBIT_X_MIN - k_orbit[0])
			s_mv.pitch = ORBIT_X_MIN - k_orbit[0];
	}
}

// SetHRotateSpeed 0x80094f98 / SetVRotateSpeed 0x80094f7c: ignored while watching the driving
// car, else the speed is held and the mode becomes the orbit (which ends a blend).
static void mover_set_speeds(float h, float v) {
	if (s_mv.mode == MV_WATCH_CAR)
		return;
	s_mv.hSpeed = h;
	s_mv.vSpeed = v;
	s_mv.mode = MV_ORBIT;
}

// SetDesiredOrientation 0x80095134 with the 11 values of a shot: mode 0, start and goal from the
// current, the shot over the goal's [0..7] and [9..11] ([8] stays the last goal's), then
// FindBestAngleGoal and FindAnimationTime (mover_set_goal).
static void mover_set_orientation(const float v[11]) {
	float goal[CD_N];
	memcpy(goal, v, 8 * sizeof(float));
	goal[8] = s_mv.goal[8];
	memcpy(goal + 9, v + 8, 3 * sizeof(float));
	goal[12] = s_mv.cur[12];
	mover_set_goal(goal);
	s_mv.mode = MV_BLEND;
}

// LookAtCurrentPart 0x80095044: while a part is looked at, the blend to its shot.
static void mover_look_at_current_part(void) {
	if (!s_mv.lookingAt)
		return;
	float v[11];
	memcpy(v, s_mv.look, 8 * sizeof(float));
	memcpy(v + 8, s_mv.look + 9, 3 * sizeof(float));
	mover_set_orientation(v);
}

// CarOrbiter::SetLookatPart 0x800bbe34: the slot's row of PartCameraInfoTable (none: nothing),
// then SetDesiredPartLookAtOrientation 0x80094fd0: the shot kept (+0xd4..+0x100), +0x34 = 1, and
// LookAtCurrentPart unless the camera watches the driving car (mode 2; NoLongerWatchDrivingCar
// looks then).
static void orbiter_set_lookat_part(int slot) {
	for (int i = 0; i < 0x21; i++) {
		if (k_partCamera[i].slot != slot)
			continue;
		memcpy(s_mv.look, k_partCamera[i].v, 8 * sizeof(float));
		s_mv.look[8] = 0.0f;
		memcpy(s_mv.look + 9, k_partCamera[i].v + 8, 3 * sizeof(float));
		s_mv.lookingAt = true;
		if (s_mv.mode != MV_WATCH_CAR)
			mover_look_at_current_part();
		wlog("camera: looks at part slot 0x%x over %.2f s", slot, s_mv.T);
		return;
	}
}

// CarPartIDOfLastLookatPart (r13-0x748c, 0x803c1234; -1 at boot): the slot UpdateForAutorotate looks
// at again. CarPartOfLastLookatPart (r13-0x7488) is the part, which CarOrbiter::SetLookatPart
// does not read.
static int s_lastLookatSlot = -1;

// GarageMainScreen::SetLookatPart 0x800bd8a0: the auto-rotate starts over (timer now, LongDelay 0,
// mode 0), both rotate speeds 0 (DAT_802746bc), the slot remembered, CarOrbiter::SetLookatPart.
void miniworld_set_lookat_part(int slot) {
	if (!miniworld_ready())
		return;
	autorotate_reset();
	mover_set_speeds(0.0f, 0.0f);
	s_lastLookatSlot = slot;
	orbiter_set_lookat_part(slot);
}

// GarageMainScreen::StopLookingAtParts 0x800bd918: the auto-rotate starts over, then
// SelectCarCameraMover::StopLookingAtParts 0x800950ac: while a part is looked at, the blend back
// to X 93 (0x8027177c), the current Z, distance 6 (0x80271780), bank 0 (0x80271774), field of view
// 45 (0x80271784), translation (0, 0.75, 0) (0x80271778), look-at (0, 0, 0.75); +0x34 = 0.
void miniworld_stop_looking_at_parts(void) {
	autorotate_reset();
	if (!s_mv.lookingAt)
		return;
	const float v[11] = { 93.0f, s_mv.cur[1], 6.0f, 0.0f, 45.0f, 0.0f, 0.75f, 0.0f, 0.0f, 0.0f, 0.75f };
	mover_set_orientation(v);
	s_mv.lookingAt = false;
	wlog("camera: stops looking at parts over %.2f s", s_mv.T);
}

void miniworld_update_for_autorotate(void) {
	// UpdateForAutorotate 0x800bd070: while AutoRotateCarMode is on,
	// GarageMainScreen::OnUpgradeScreenNotification 0x800bd6d0 sets both rotate speeds to 0
	// (0x802746b8) and, with the mode still on, CarOrbiter::SetLookatPart(r13-0x748c, r13-0x7488).
	// Then AutoRotateLongDelay 1, AutoRotateCarMode 0, ContinueAutoRotateTimer = now (r13-0x5510).
	if (s_ar.on) {
		mover_set_speeds(0.0f, 0.0f);
		orbiter_set_lookat_part(s_lastLookatSlot);
	}
	s_ar.longDelay = true;
	s_ar.on = false;
	s_ar.lastInput = osGetTime();
}

void miniworld_update_for_autorotate2(void) {
	// UpdateForAutorotate2 0x800bd0b8: AutoRotateLongDelay 1, AutoRotateCarMode 0,
	// ContinueAutoRotateTimer = now (r13-0x5510).
	s_ar.longDelay = true;
	s_ar.on = false;
	s_ar.lastInput = osGetTime();
}

void miniworld_set_dramatic_mode(int mode) {
	if (!miniworld_ready())
		return;
	// GarageMainScreen::SetDramaticMode 0x800be784: +0x120 = mode, and the auto-rotate starts over
	// (AutoRotateLongDelay 0, the timer from now, AutoRotateCarMode 0).
	s_dramatic = mode;
	autorotate_reset();
	// CarOrbiter::SetDramaticMode 0x800bbeac: the road at Fast (50, 0x80274144) behind dramatic
	// camera 0, else at Cruising (20, 0x80274148).
	s_mw.target = mode == 0 ? 50.0f : 20.0f;
	if (mode != 4) {
		if (mode < 0 || mode > 3)
			return;
		s_mv.idx = mode;
		s_mv.mode = MV_DRAMATIC;
		memcpy(s_mv.cur, k_dramatic[mode], sizeof(s_mv.cur));
		s_mv.yaw = s_mv.pitch = 0.0f;  // PORT: a new screen's shot starts where retail puts it
		wlog("camera: dramatic %d", mode);
	} else if (s_mv.mode == MV_DRAMATIC) {
		s_mv.yaw = s_mv.pitch = 0.0f;
		mover_set_goal(k_orbit);
		s_mv.mode = MV_BLEND;
		s_mv.idx = 4;
		wlog("camera: dramatic -> the orbit over %.2f s", s_mv.T);
	}
}

// CarOrbiter::HandleJoyEvent 0x800bbf10. Retail turns the orbit only on the car-select screens
// (orbiter[3] == 4); the port lets the profile screen's orbit turn too (PORT), and on the
// dramatic shots turns the whole shot around the car instead (PORT).
#define CSTICK_FULL 140.0f  // the New 3DS C-stick's reach, as NFSU2-3DS reads it
#define CSTICK_DEAD 0.08f
void miniworld_input(u32 held, int cx, int cy) {
	if (!miniworld_ready())
		return;
	// GarageMainScreen::HandleTick puts the magazine's shot back every tick while one is shown, so an
	// orbit event has no effect there.
	if (s_mv.mode == MV_MAGAZINE)
		return;
	// ORBIT_LEFT / ORBIT_RIGHT (0x3a / 0x3b): H = -+v/255, full on. LEFTRIGHT / UPDOWN (0x40 /
	// 0x41) from the C-stick: H = -(v - 128)/128, V = -(v - 128)/128 with v = 0x80 + x and
	// 0x80 - y, so right turns Z down and up raises the camera; v is a byte, so 1/128 steps.
	float sx = (float)cx / CSTICK_FULL, sy = (float)cy / CSTICK_FULL;
	if (fabsf(sx) < CSTICK_DEAD)
		sx = 0.0f;
	if (fabsf(sy) < CSTICK_DEAD)
		sy = 0.0f;
	// PORT (the user, 2026-11-13: "C-Stick should be able to move the camera up and down, not left
	// and right like L + R"): the C-stick gives V only, L/R give H; retail's stick gives both.
	(void)sx;
	float h = 0.0f, v = roundf(sy * 128.0f) / 128.0f;
	if (held & KEY_R)
		h += 1.0f;
	if (held & KEY_L)
		h -= 1.0f;
	h = h > 1.0f ? 1.0f : h < -1.0f ? -1.0f : h;
	v = v > 1.0f ? 1.0f : v < -1.0f ? -1.0f : v;
	// Every orbit event (sent while a key or the stick is held) puts the auto-rotate off and
	// restarts its timer.
	if (h != 0.0f || v != 0.0f)
		autorotate_reset();
	if (h == s_mv.inH && v == s_mv.inV)
		return;
	if (!s_mv.inAny && (h != 0.0f || v != 0.0f))
		wlog("camera: turned by %s (%s)", (held & (KEY_L | KEY_R)) ? "L/R" : "the C-stick",
			s_mv.mode == MV_DRAMATIC ? "PORT: the dramatic shot around the car" : "the orbit");
	s_mv.inAny = s_mv.inAny || h != 0.0f || v != 0.0f;
	autorotate_reset();  // the release is an orbit event too
	s_mv.inH = h;
	s_mv.inV = v;
	if (s_mv.mode != MV_DRAMATIC)
		mover_set_speeds(h, v);
}

// PORT: the dramatic shot turned around the car's resting point by the yaw. A larger Z turns
// the orbit's eye clockwise seen from above, so the shot turns by minus the yaw.
// Then tilted by the pitch: the eye moves up or down around the target (C-stick up raises it),
// kept under 80 degrees and above the car's floor.
static void dramatic_pitch(float eye[3], const float target[3]) {
	if (s_mv.mode != MV_DRAMATIC || s_mv.pitch == 0.0f)
		return;
	const float d[3] = { eye[0] - target[0], eye[1] - target[1], eye[2] - target[2] };
	const float flat = sqrtf(d[0] * d[0] + d[1] * d[1]), r = sqrtf(flat * flat + d[2] * d[2]);
	if (flat < 1e-4f)
		return;
	const float deg = (float)M_PI / 180.0f;
	float elev = atan2f(d[2], flat) + s_mv.pitch * deg;
	if (elev > 80.0f * deg)
		elev = 80.0f * deg;
	const float floorZ = s_carOrigin[2] + 0.2f;
	if (target[2] + r * sinf(elev) < floorZ)
		elev = asinf(fmaxf(-1.0f, fminf(1.0f, (floorZ - target[2]) / r)));
	const float k = r * cosf(elev) / flat;
	eye[0] = target[0] + d[0] * k;
	eye[1] = target[1] + d[1] * k;
	eye[2] = target[2] + r * sinf(elev);
}

static void dramatic_yaw(float eye[3], float target[3], float up[3]) {
	if (s_mv.mode != MV_DRAMATIC || s_mv.yaw == 0.0f)
		return;
	const float a = -s_mv.yaw * (float)M_PI / 180.0f, c = cosf(a), s = sinf(a);
	float* v[3] = { eye, target, up };
	for (int k = 0; k < 3; k++) {
		const float x = v[k][0], y = v[k][1];
		v[k][0] = x * c - y * s;
		v[k][1] = x * s + y * c;
	}
}

// ---- GarageMainScreen's drive-off and drive-on ----------------------------------------------
// The drive cameras (SelectCarCameraMover). SetDesiredOrientation 0x80095134 takes eleven
// values for the goal's [0..7] and [9..11] (mode 0, then each caller sets mode 2); every one is a
// no-op in mode 1, the dramatic shots.

// MoveToCarDriveOffCamera 0x800954f4: to X max(95, now), Z 55, distance 6, field of view 45,
// translation (0, 0.75, 0), look-at (0, 0, 0.75) (0x802717c4..0x802717d8), over twice the blend
// time; speeds 0.
static void mover_drive_off_camera(void) {
	if (s_mv.mode == MV_DRAMATIC)
		return;
	const float goal[CD_N] = { s_mv.cur[0] > 95.0f ? s_mv.cur[0] : 95.0f, 55.0f, 6.0f, 0.0f, 45.0f, 0.0f,
		0.75f, 0.0f, s_mv.goal[8], 0.0f, 0.0f, 0.75f };
	mover_set_goal(goal);
	s_mv.mode = MV_WATCH_CAR;
	s_mv.hSpeed = s_mv.vSpeed = 0.0f;
	s_mv.T += s_mv.T;
}

// SetWatchCarDriveOffCamera 0x80095600: X 115, Z 0, distance 6, field of view 45, translation
// (0, 0.75, 0), look-at (0, 0, 0.75) (0x802717dc..0x802717ec), over 3.2 times the blend time
// (0x802717f0); speeds 0.
static void mover_watch_drive_off(void) {
	if (s_mv.mode == MV_DRAMATIC)
		return;
	const float goal[CD_N] = { 115.0f, 0.0f, 6.0f, 0.0f, 45.0f, 0.0f, 0.75f, 0.0f, s_mv.goal[8], 0.0f, 0.0f, 0.75f };
	mover_set_goal(goal);
	s_mv.mode = MV_WATCH_CAR;
	s_mv.hSpeed = s_mv.vSpeed = 0.0f;
	s_mv.T *= 3.2f;
}

// TriggerDriveOn 0x800bda04: x from -15, SetWatchCarDriveOnCamera 0x800956ac (unless dramatic:
// every mover call is a no-op in mode 1) snaps to the orbit's defaults (its elapsed = T) and
// watches the car. The auto-rotate starts over. Its sounds: 0x53 (idle) and 0x54 for the new car.
static void drive_on(void) {
	s_drive.state = 3;
	s_drive.t = 0.0f;
	s_drive.x = s_drive.prevX = -15.0f;
	s_drive.dx = 0.0f;
	autorotate_reset();
	if (s_mv.mode != MV_DRAMATIC) {
		mover_set_goal(k_orbit);
		s_mv.elapsed = s_mv.T;
		s_mv.mode = MV_WATCH_CAR;
	}
	ugengine_fe_drive(s_gameDir, true, carloader_current_type());
	wlog("car: drives on (TriggerDriveOn)");
}

// TriggerDriveOff 0x800bd950: x = 0, a = 22.2222 (0x802746c0), v0 = x0 = t = 0; the auto-rotate
// starts over; SetWatchCarDriveOffCamera. Its sounds: EndDriveOnSnd 0x53, PlayDriveOnSnd 0x55.
static void drive_off(void) {
	s_drive.x = 0.0f;
	s_drive.accel = 22.2222f;
	s_drive.v0 = s_drive.x0 = s_drive.t = 0.0f;
	autorotate_reset();
	mover_watch_drive_off();
	ugengine_fe_drive(s_gameDir, false, carloader_current_type());
	wlog("car: drives off (TriggerDriveOff)");
}

// States 1 and 2: t += dt, x = 0.5 (0x80274700) a t^2 + v0 t + x0.
static void drive_off_step(float dt) {
	s_drive.t += dt;
	s_drive.x = s_drive.accel * 0.5f * s_drive.t * s_drive.t + s_drive.v0 * s_drive.t + s_drive.x0;
}

// SwitchToTheNextLoadedRideInfo, then FrontEndRenderingCar::ReInit with the loaded ride: the
// models from the loaded car's build.
static void car_switch(void) {
	CarBuild b;
	const bool ok = carloader_switch(&b);
	car_set(ok ? &b : NULL);
	carbuild_free(&b);
}

// GarageMainScreen::HandleTick 0x800bdadc's drive (+0x108, "the car drives", is 1: the ctor
// 0x800bd0d4 sets it). Every tick ends with SetDrivingCarLookAt(x) and the x step for the wheels.
//   0: MakeSureCameraIsLookingAtCar 0x800955b0 (mode 2 unless dramatic); once
//      IsCameraAtDriveOffPosition 0x800955c8 (dramatic, or mode 2 with the blend through),
//      TriggerDriveOff and state 1;
//   1: driving off; past 1.5 s (0x80274704), state 2;
//   2: the next car loaded: switch to it and, its type differing, TriggerDriveOn (state 3), else
//      state 4. Not loaded yet: with a current car of another type, keep driving off;
//   3: x = ((sin(t / 1.5 x 45 + 225) + 1) / 0.292893) x -15, from -15 to 0 easing out; then
//      NoLongerWatchDrivingCar 0x80095758 (unless dramatic: the orbit, speeds 0, LookAtCurrentPart),
//      x = 0, state 4;
//   4: parked. A load running: no current car or the same type -> state 2, else
//      MoveToCarDriveOffCamera and state 0. None running and one loaded: switch to it in place.
static void drive_tick(float dt) {
	// PORT: with a magazine shown the car is invisible until the cover is set (SetRenderingCar-
	// Invisible), so the magazine's car is swapped in place: the drive-off would take the camera
	// off the magazine's shot (MoveToCarDriveOffCamera) and leave the car out of it. Seen with a
	// PC profile's magazines, whose cars are not the garage's current car.
	if (s_mv.mode == MV_MAGAZINE) {
		if (!carloader_loading() && carloader_next_loaded()) {
			car_switch();
			wlog("car: the magazine's car -- swapped in place");
		}
		s_drive.state = 4;
		s_drive.x = s_drive.prevX = s_drive.dx = 0.0f;
		s_mv.lookX = 0.0f;
		s_carOrigin[0] = 0.0f;
		return;
	}
	switch (s_drive.state) {
	case 0:
		if (s_mv.mode != MV_DRAMATIC)
			s_mv.mode = MV_WATCH_CAR;
		if (s_mv.mode == MV_DRAMATIC || s_mv.T <= s_mv.elapsed) {
			drive_off();
			s_drive.state = 1;
		}
		break;
	case 1:
		drive_off_step(dt);
		if (s_drive.t > DRIVE_TIME)
			s_drive.state = 2;
		break;
	case 2:
		if (carloader_next_loaded()) {
			const bool differ = carloader_types_differ();
			car_switch();
			if (differ)
				drive_on();
			else {
				s_drive.state = 4;
				wlog("car: same car type -- swapped in place");
			}
		} else if (carloader_have_current() && carloader_types_differ())
			drive_off_step(dt);
		break;
	case 3:
		s_drive.t += dt;
		if (s_drive.t <= DRIVE_TIME)
			s_drive.x = ((sinf((s_drive.t / DRIVE_TIME * 45.0f + 225.0f) * (float)M_PI / 180.0f) + 1.0f) /
			             0.292893f) * -15.0f;
		else {
			if (s_mv.mode != MV_DRAMATIC) {
				s_mv.mode = MV_ORBIT;
				s_mv.hSpeed = s_mv.vSpeed = 0.0f;
				s_mv.inH = s_mv.inV = 0.0f;  // a held L/R sends again
				mover_look_at_current_part();  // a part looked at: back to its shot
			}
			s_drive.state = 4;
			s_drive.x = 0.0f;
		}
		break;
	default:  // 4
		if (carloader_loading()) {
			if (!carloader_have_current() || !carloader_types_differ())
				s_drive.state = 2;
			else {
				mover_drive_off_camera();
				s_drive.state = 0;
				wlog("car: the camera to the drive-off spot (MoveToCarDriveOffCamera)");
			}
		} else if (carloader_next_loaded()) {
			car_switch();
			wlog("car: swapped in place");
		}
		break;
	}
	s_mv.lookX = s_drive.x;
	s_drive.dx = s_drive.x - s_drive.prevX;
	s_drive.prevX = s_drive.x;
	s_carOrigin[0] = s_drive.x;
}

// ---- the idle auto-rotate (HandleTick's tail) --------------------------------------------------

// What TriggerDriveOff/On, SetDramaticMode and every CarOrbiter orbit event (HandleJoyEvent
// 0x800bbf10) do: AutoRotateLongDelay 0, the timer from now, AutoRotateCarMode 0.
static void autorotate_reset(void) {
	s_ar.lastInput = osGetTime();
	s_ar.longDelay = false;
	s_ar.on = false;
}

// Idle when more than 30 s (0x80274738; 120, 0x80274734, after an upgrade screen) have passed
// since the timer. While off or not idle the phase follows the clock; going idle while off turns
// it on and restarts both, so the first 30 s turn flat and the rocking starts once idle again.
// On, on the car-select screens (dramatic mode 4): a part looked at, LookAtCurrentPart (each tick);
// SetHRotateSpeed(0.15) and SetVRotateSpeed(clamp(sin(fmod(phase s, 29) / 29 x 360 deg), +-0.5)
// x 0.05) (0x8027473c..0x80274750); both are ignored while the camera watches the driving car.
static void autorotate_tick(void) {
	const u64 now = osGetTime();
	if (s_mv.mode == MV_MAGAZINE) {  // HandleTick with a magazine: r13-0x7498 0, the timers now
		s_ar.on = false;
		s_ar.lastInput = s_ar.phase = now;
		return;
	}
	const bool idle = (float)(now - s_ar.lastInput) / 1000.0f > (s_ar.longDelay ? 120.0f : 30.0f);
	if (!s_ar.on || !idle)
		s_ar.phase = now;
	if (!s_ar.on && idle) {
		s_ar.on = true;
		s_ar.phase = s_ar.lastInput = now;
		if (s_dramatic == 4)
			wlog("camera: idle 30 s -- the auto-rotate");
	}
	if (s_dramatic == 4 && s_ar.on && s_mv.lookingAt) {
		mover_look_at_current_part();  // 0x800be238
		return;
	}
	if (s_dramatic == 4 && s_ar.on && s_mv.mode != MV_WATCH_CAR) {
		float v = sinf(fmodf((float)(now - s_ar.phase) / 1000.0f, 29.0f) / 29.0f * 360.0f * 0.0174533f);
		v = v > 0.5f ? 0.5f : v < -0.5f ? -0.5f : v;
		s_mv.hSpeed = 0.15f;
		s_mv.vSpeed = v * 0.05f;
		s_mv.mode = MV_ORBIT;
	}
}

// CreateCameraMatrix 0x80094df8: M = Rz([1]) Rx([0]) T([5], [6], [7] + [2]) (bWare's row
// vectors, v M), and the eye is the translation of M's inverse; then the view looks from there
// at [9..11] with world up (0, 0, 1) turned about the view axis by the bank
// (ComputeBankedUpVector 0x80090cfc: eCreateAxisRotationMatrix, then eMulVector's v M, which is
// a turn of minus the angle).
static void camera_from_data(const float* cd, float eye[3], float target[3], float up[3]) {
	const float d2r = (float)M_PI / 180.0f;
	const float cz = cosf(cd[1] * d2r), sz = sinf(cd[1] * d2r);
	const float cx = cosf(cd[0] * d2r), sx = sinf(cd[0] * d2r);
	// R = Rz Rx, rows: Rz = [c s 0; -s c 0; 0 0 1], Rx = [1 0 0; 0 c s; 0 -s c].
	const float R[3][3] = {
		{ cz, sz * cx, sz * sx },
		{ -sz, cz * cx, cz * sx },
		{ 0.0f, -sx, cx },
	};
	const float t[3] = { cd[5], cd[6], cd[7] + cd[2] };
	for (int j = 0; j < 3; j++)
		eye[j] = -(t[0] * R[j][0] + t[1] * R[j][1] + t[2] * R[j][2]);
	target[0] = cd[9];
	target[1] = cd[10];
	target[2] = cd[11];
	float f[3] = { target[0] - eye[0], target[1] - eye[1], target[2] - eye[2] };
	const float fl = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
	for (int k = 0; k < 3; k++)
		f[k] /= fl;
	// Rodrigues, angle -bank about f, applied to (0, 0, 1).
	const float a = -cd[3] * d2r, c = cosf(a), s = sinf(a);
	const float z[3] = { 0.0f, 0.0f, 1.0f };
	const float fz = f[2];
	const float cr[3] = { f[1] * z[2] - f[2] * z[1], f[2] * z[0] - f[0] * z[2], f[0] * z[1] - f[1] * z[0] };
	for (int k = 0; k < 3; k++)
		up[k] = z[k] * c + cr[k] * s + f[k] * fz * (1.0f - c);
}

// CreateViewMatricies 0x800056c4: C_MTXPerspective(fov x viewport/screen height, width x 0.75
// / height, NearZ, FarZ). The camera's angle is the vertical one. NFSUG-3DS / PORT: the aspect
// is the top screen's own, 400 / 240, not retail's width x 0.75 / height (1.25 here), which drew
// the scene a third too wide on the 3DS's panel (the user: "the top screen is clearly in 4:3
// stretched to 16:10"). The vertical angle stays retail's, so the wider screen shows more at
// the sides (Hor+). NearZ 0.5 and FarZ 10000 are the Camera ctor's (0x800884e4, from
// 0x80270c40/0x80270c44).
#define CAM_ASPECT (400.0f / 240.0f)
#define CAM_NEAR 0.5f
#define CAM_FAR 10000.0f

// Each wheel: [RotZ(180)] RotY(spin) T(pos) in the car's space (row vectors), then the car's.
// The road's flares at each segment's translation (MiniWorld::RenderFlares 0x800bba60).
static void road_flares(const FlareView* v, const float* segX, int n) {
	float t[2 * MW_VISIBLE_MAIN + 1][3];
	for (int k = 0; k < n; k++) {
		t[k][0] = segX[k];
		t[k][1] = MW_POSITION_Y;
		t[k][2] = MW_POSITION_Z;
	}
	flares_draw_road(v, (const float(*)[3])t, n);
}

static void norm3f(float v[3]) {
	const float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
	if (l > 0.0f)
		for (int k = 0; k < 3; k++)
			v[k] /= l;
}

// MiniWorld::Render (0x800bb828) for an env view: 2 x 1 + 1 of the "_Y" segments, laid out as the
// main view's, black where the road is not (envmap.c clears each face). eDisplayFrame's env
// views draw RenderFlaresFrontEndMiniWorld (flareType 1) before the scenery; an env face's H is
// 256 (its 256 x 256 viewport's, 90 degrees).
static void draw_env_face(void* ctx, const C3D_Mtx* vp, const float eye[3], const float fwd[3],
		const float up[3]) {
	(void)ctx;
	const int nvis = MW_VISIBLE_ENV;
	const unsigned u = (unsigned)(s_mw.pos / s_mw.wrap * 2.0f);
	const float start = (s_mw.pos - (float)u * MW_SEGMENT) - (float)nvis * MW_SEGMENT;
	C3D_Mtx mvp[2 * MW_VISIBLE_ENV + 1];
	float segX[2 * MW_VISIBLE_ENV + 1];
	for (int k = 0; k < nvis * 2 + 1; k++)
		segX[k] = -(start + (float)k * MW_SEGMENT);
	model3d_begin();
	FlareView fv = { .vp = vp, .h = 256.0f, .type = FLARE_VIEW_ENV };
	for (int k = 0; k < 3; k++) {
		fv.eye[k] = eye[k];
		fv.fwd[k] = fwd[k];
		fv.down[k] = -up[k];
	}
	// Mtx_LookAt's right: forward x up.
	fv.right[0] = fwd[1] * up[2] - fwd[2] * up[1];
	fv.right[1] = fwd[2] * up[0] - fwd[0] * up[2];
	fv.right[2] = fwd[0] * up[1] - fwd[1] * up[0];
	norm3f(fv.right);
	road_flares(&fv, segX, nvis * 2 + 1);
	for (int k = 0; k < nvis * 2 + 1; k++) {
		C3D_Mtx seg;
		Mtx_Identity(&seg);
		Mtx_Translate(&seg, segX[k], MW_POSITION_Y, MW_POSITION_Z, true);
		Mtx_Multiply(&mvp[k], vp, &seg);
		model3d_draw(s_roadEnv, &mvp[k], MODEL3D_OPAQUE);
	}
	for (int k = 0; k < nvis * 2 + 1; k++)
		model3d_draw(s_roadEnv, &mvp[k], MODEL3D_BLENDED);
}

// Update 0x80094788: mode 5 renders from +0x108 (the magazine's shot) in place of +0x38.
static const float* mover_data(void) {
	return s_mv.mode == MV_MAGAZINE ? s_mv.mag : s_mv.cur;
}

void miniworld_set_magazine_orientation(const float cd[13]) {
	s_mv.mode = MV_MAGAZINE;
	memcpy(s_mv.mag, cd, sizeof s_mv.mag);
}

void miniworld_reset_after_magazine(void) {
	if (s_mv.mode == MV_MAGAZINE)
		wlog("camera: ResetAfterMagazine -- the orbit");
	s_mv.mode = MV_ORBIT;
}

void miniworld_draw(C3D_RenderTarget* top) {
	if (!miniworld_ready())
		return;
	float eye[3], target[3], up[3];
	camera_from_data(mover_data(), eye, target, up);
	dramatic_yaw(eye, target, up);
	dramatic_pitch(eye, target);
	// TheOnlyEnvMap, from the car + EnvMapEyeOffset (0, 0, 0.95) (0x80283654), turned to this
	// view's camera; then back to the top screen. The car reads it at its normal in this view's
	// space (carenv.v.pica): the view's right, up and back in the world.
	if (s_env && s_cr && top) {
		const float envEye[3] = { s_carOrigin[0], s_carOrigin[1], s_carOrigin[2] + 0.95f };
		envmap_render_with(s_env, draw_env_face, NULL, eye, envEye);
		C3D_FrameDrawOn(top);
		float b[3] = { eye[0] - target[0], eye[1] - target[1], eye[2] - target[2] };
		const float bl = sqrtf(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);
		float viewRot[3][3];
		for (int k = 0; k < 3; k++)
			viewRot[2][k] = b[k] / bl;
		// Mtx_LookAt's: right = up x back, then up = back x right.
		const float* z = viewRot[2];
		float x[3] = { up[1] * z[2] - up[2] * z[1], up[2] * z[0] - up[0] * z[2], up[0] * z[1] - up[1] * z[0] };
		const float xl = sqrtf(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
		for (int k = 0; k < 3; k++)
			viewRot[0][k] = x[k] / xl;
		viewRot[1][0] = z[1] * viewRot[0][2] - z[2] * viewRot[0][1];
		viewRot[1][1] = z[2] * viewRot[0][0] - z[0] * viewRot[0][2];
		viewRot[1][2] = z[0] * viewRot[0][1] - z[1] * viewRot[0][0];
		model3d_set_car_env(envmap_sphere(s_env), viewRot);
	} else
		model3d_set_car_env(NULL, NULL);
	C3D_Mtx proj, view, vp;
	Mtx_PerspTilt(&proj, C3D_AngleFromDegrees(mover_data()[4]), CAM_ASPECT, CAM_NEAR,
		CAM_FAR, false);
	Mtx_LookAt(&view, FVec3_New(eye[0], eye[1], eye[2]), FVec3_New(target[0], target[1], target[2]),
		FVec3_New(up[0], up[1], up[2]), false);
	Mtx_Multiply(&vp, &proj, &view);

	model3d_begin();
	// The sky: SkydomeLocalWorld (0x8034c1a8), identity in the front end (SkyInitModel
	// 0x80177054 finds no scenery instance for it there).
	// PORT: a magazine's cover is its background picture (DummyMagazineBack.fng's MagazineBack),
	// the car, then the cover (main.c run_magazine_screen draws the picture first): no sky or road
	// over the picture.
	const bool mag = s_mv.mode == MV_MAGAZINE;
	if (!mag)
		model3d_draw(s_sky, &vp, MODEL3D_OPAQUE);

	// MiniWorld::SetupRenderParameters 0x800bb6b4 and Render 0x800bb828, main view: 2 x 2 + 1
	// segments 100 m apart, the first at (pos - u x 100) - 2 x 100 with u = floor(pos / 100),
	// each drawn at (-x, PositionY, PositionZ) -- the road runs towards -X, so the car drives
	// towards +X. Both segment sets are the same "_A" models (MiniWorld::Init).
	const int nvis = MW_VISIBLE_MAIN;
	const unsigned u = (unsigned)(s_mw.pos / s_mw.wrap * 2.0f);
	const float start = (s_mw.pos - (float)u * MW_SEGMENT) - (float)nvis * MW_SEGMENT;
	C3D_Mtx seg[5], mvp[5];
	float segX[5];
	for (int k = 0; k < nvis * 2 + 1; k++) {
		segX[k] = -(start + (float)k * MW_SEGMENT);
		Mtx_Identity(&seg[k]);
		Mtx_Translate(&seg[k], segX[k], MW_POSITION_Y, MW_POSITION_Z, true);
		Mtx_Multiply(&mvp[k], &vp, &seg[k]);
		if (!mag)
			model3d_draw(s_road, &mvp[k], MODEL3D_OPAQUE);
	}
	for (int k = 0; !mag && k < nvis * 2 + 1; k++)
		model3d_draw(s_road, &mvp[k], MODEL3D_BLENDED);

	// The camera's frame (bWare's: right, down, forward): forward, right = forward x up,
	// down = forward x right. The car's lights (ShaperLightsFE) and the flares take it.
	float f[3] = { target[0] - eye[0], target[1] - eye[1], target[2] - eye[2] };
	norm3f(f);
	float r[3] = { f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0] };
	norm3f(r);
	const float d[3] = { f[1] * r[2] - f[2] * r[1], f[2] * r[0] - f[0] * r[2], f[0] * r[1] - f[1] * r[0] };
	// CalculateH (0x80005654): 256 / tan(fov / 2), the camera's vertical angle.
	FlareView fv = { .vp = &vp, .type = FLARE_VIEW_MAIN };
	fv.h = 256.0f / tanf(mover_data()[4] * (float)M_PI / 360.0f);
	for (int k = 0; k < 3; k++) {
		fv.eye[k] = eye[k];
		fv.right[k] = r[k];
		fv.down[k] = d[k];
		fv.fwd[k] = f[k];
	}
	// eDisplayFrame: the scenery (flushed, 0x80005008), then the road's flares
	// (MiniWorld::RenderFlares, flareType 0), then RenderFrontEndCars (0x800052a0): the shadow's
	// strips before the car's parts, then its flares (RenderFEFlares 0x80175514).
	if (!mag)
		road_flares(&fv, segX, nvis * 2 + 1);
	// RenderFrontEndCars: carrender_draw (CarRenderInfo::Render's shadow grid, the neon layer
	// 0x80173c1c, the parts, the flares), the grids on the road (z 0) under the upright car.
	Model3DLight light;
	if (s_cr && !s_carHidden) {
		model3d_light_fe(&light, r, d, f);
		carrender_draw(s_cr, &vp, k_carRot, s_carOrigin, 0.0f, eye, &light, &fv, s_mw.seconds);
	}
	if (!mag)
		model3d_draw(s_sky, &vp, MODEL3D_BLENDED);
	model3d_end();
}

// SetMiniWorldCarSpeedCruising 0x800bae14: DAT_8033d0f0 (the road's target) = 0x80274148 (20).
void miniworld_set_car_speed_cruising(void) {
	s_mw.target = 20.0f;
}

void miniworld_set_car_visible(bool visible) {
	s_carHidden = !visible;
}

void miniworld_set_car_speed_slow(void) {
	s_mw.target = 1.0f; // 0x8027414c
}
