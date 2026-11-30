// UG1's PC graphics settings and the profile's config file "<name>.cfg" (TASKS.md #100).
//
// Speed.exe keeps them in 22 ints at 0x700e6c..0x700ebc (BPP .. SOUNDENABLE; PERFORMANCE is apart
// at 0x736334). The key table at 0x700ec0 (12-byte entries: name, variable, 0) names them in the
// order below; 0x41c7a0 writes them into the profile's "<name>.cfg" ("KEY: value" a line, the file
// 0x41c420 opens under CSIDL_COMMON_APPDATA\NFS Underground) and 0x41c680 reads them back. The
// same file holds the controller maps; this port keeps any line it does not know as it was read.
//
// The presets: FUN_00410ed0(level), the Graphics screen's high / medium / low and the first
// run's pick (FUN_00410a00, a benchmark on the PC); then FUN_00410ce0 clamps each value to what
// the card can do (the caps at 0x701040..). The 3DS has one GPU: no caps.
//
// What reads them on the PC (the renderer, 0x409580 / 0x408f00 / 0x40a580):
//   ENVMAP          0 none; 1..3 the env map's face schedule (0x702aac's periods 6, 4, 1)
//   WORLDENVMAP     the world drawn into the env map's faces
//   SHADOW          0x56dc30: 0 nothing; 1 the grid (shadow and neon layers); 2 also the hull
//                   shadow pushed along the sun (carshadow.c)
//   HEADLIGHTS      the player's headlight on the world: 0x408f00 adds view 7 (the projector), 0x409580
//                   tags the scenery in it (0x4468a0 with 0x409090); racescene headlight_set
//   ROADREFLECTION  0 none; 1 the reflection view, flares only; 2 the world and the cars too
//   MOTIONBLUR, LIGHTSTREAKS  the full-screen passes (0x40cd40 / 0x409b70)
//   LIGHTGLOW       the light flares (0x544f30, 0x570c70), main and reflected views
//   ANIMATEDTEXTURE the world's texture animations (0x545ea0)
//   PARTICLESYSTEMS the particle systems (0x404110)
//   CROWD           0: no world model hung on a parent node (WorldModel render 0x591e40: the intro
//                   NIS's people), and the HUD's countdown (DetermineHudFeatures 0x42e620)
//   WorldLOD        < 2: every other particle dropped (0x402d30's toggle 0x78eb98; particles.c)
//                   and 0x736128 = 2: DrawAScenery 0x445ec0 swaps a LOD-0 pick for the next
//                   model loaded (PORT: not done, the packs bake no such geometry)
//   CarLOD          0: 0x734608 / 0x73460c = 1, 0x56dc30's body / wheel LOD search starts at
//                   1: no car at LOD A (carrender_set_min_lod)
// CARLIGHTING, DAMAGE, FOG and DEPTHOFFIELD are read by nothing but the presets, the screens and
// the file: they do nothing on the PC either.
#pragma once
#include <3ds.h>
#include <stdbool.h>

enum {
	GFX_BPP, GFX_RES, GFX_PERFORMANCE, GFX_ENVMAP, GFX_WORLDENVMAP, GFX_SHADOW, GFX_HEADLIGHTS,
	GFX_CARLIGHTING, GFX_DAMAGE, GFX_CROWD, GFX_ROADREFLECTION, GFX_FOG, GFX_MOTIONBLUR,
	GFX_LIGHTSTREAKS, GFX_LIGHTGLOW, GFX_ANIMATEDTEXTURE, GFX_PARTICLESYSTEMS, GFX_DEPTHOFFIELD,
	GFX_WORLDLOD, GFX_CARLOD, GFX_SOUNDPERF, GFX_SOUNDENABLE,
	// PORT: stereoscopic 3D, which the PC does not have (NFSU2-3DS display.h's stereo fields, in
	// the same file under their own keys; a file without them reads the defaults). The presets
	// leave them alone.
	GFX_STEREO,       // 0 Off: the top screen is drawn once, the slider ignored
	GFX_STEREOSTYLE,  // DISPLAY_STEREO_INTO or DISPLAY_STEREO_POP
	GFX_STEREODEPTH,  // 0..DISPLAY_STEREO_STEPS: the far distance's separation at full slider
	GFX_STEREOFOCUS,  // 0..DISPLAY_STEREO_STEPS: how far ahead the screen's plane sits
	GFX_STEREOHUD,    // 0..DISPLAY_STEREO_STEPS: how far the HUD stands out of the screen
	GFX_COUNT
};

// PORT: the stereo settings' range and their meaning (NFSU2-3DS stereo.h, the same numbers).
// Into Screen: the screen's plane at the focus, the far distance behind it. Pop Out: the plane
// STEREO_POP_EXTRA m further, the far distance's separation cut by the same ratio, so the car
// and the road near it stand out of the glass.
#define DISPLAY_STEREO_INTO  0
#define DISPLAY_STEREO_POP   1
#define DISPLAY_STEREO_STEPS 10
#define STEREO_PX_PER_DEPTH  1.2f   // pixels of the far distance's separation a depth step
#define STEREO_FOCUS_MIN     1.2f   // the screen's plane at focus 0, in metres
#define STEREO_FOCUS_STEP    0.8f   // and further a focus step (5.2 m at the default 5: the car)
#define STEREO_PX_PER_HUD    1.0f   // the HUD's separation a HUD step
#define STEREO_POP_EXTRA     15.0f

typedef struct {
	s32 v[GFX_COUNT];
} DisplaySettings;

// What every draw reads: the profile's, or the first-run pick with none.
extern DisplaySettings g_display;
#define GFX(k) (g_display.v[GFX_##k])

// PORT: RES is the top screen's resolution here (topres.h), not one of the PC's five modes:
// 0 Auto (800 x 240 with the 3D slider off, 400 x 240 with it on), 1 400 x 240. A file's other
// values (a PC mode) read as Auto, and the presets leave it alone.
#define DISPLAY_RES_AUTO 0
#define DISPLAY_RES_400  1

// The top preset level (FUN_00410ed0 reads 3 and up as 3).
#define DISPLAY_LEVEL_MAX 3

// PORT: the first run's level. The PC benchmarks the card (FUN_00410a00); here it is 2, the
// level whose effects this port drew before the settings were read (the env map's schedule 2,
// the wet road with the cars in it, both shadows, the flares).
#define DISPLAY_FIRST_RUN_LEVEL 2

// The variables' initial values (0x700e6c..; PERFORMANCE 0).
void display_default(DisplaySettings* d);

// FUN_00410ed0: the preset for `level`, which also sets PERFORMANCE.
void display_apply_level(DisplaySettings* d, int level);

// The defaults, then the first-run preset. What g_display holds until a profile's file is read.
void display_first_run(DisplaySettings* d);

// 0x41c680's half: "<pcprof_dir>/<name>.cfg" into g_display. With no file, g_display takes the
// first-run pick (the PC's state for a new profile). True when the file was read.
bool display_load(const char* name);
// PORT: at boot, RES from the last profile read or written ("<save dir>/BOOTRES.TXT"), so Auto's
// 800 x 240 holds from the first screen on.
void display_boot_res(void);
// PORT test hook (main.c DebugGfx=KEY:value): one setting by its file key; false if none such.
bool display_set_key(const char* key, s32 value);

// 0x41c7a0's half: g_display out to "<name>.cfg", the lines it did not know after the keys.
bool display_save(const char* name);

// One line for the log: the level and every value.
void display_describe(const DisplaySettings* d, char* out, int outSize);
