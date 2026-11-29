/* NFSUG-3DS main.c -- new for UG1 (TASKS.md #42, #43): the first boot to the main menu.
 *
 * Loads in the retail order recovered from the UG1 GameCube build (docs/retail_boot_flow.md):
 * LoadGlobalAChunks (Speed.elf 0x80048f8c) -> LoadCurrentLanguage (0x801b3f58) ->
 * LoadGlobalChunks (0x80048fe4) -> BeginGameFlowLoadingFrontEnd (0x80049338) and its parts ->
 * StartFEngFrontend (0x801039b0). Then the BootFlowManager screens run (#50, #87): the EA logo,
 * PSA and intro movies on the top screen, then LS_Splash_PC (press START). After them comes the
 * PC main menu, MU_Main_PC.fng, on the bottom screen (navigation below, the car above: standing
 * rule), where the D-pad moves between its options and a tap picks one (PORT: the PC mouse).
 * Choosing one logs "not yet"; nothing is faked.
 *
 * Each package's objects play their FEng scripts and message responses (fescript.c): the menu
 * labels fade in, the current button's highlight bar lights, the description blurb follows it.
 * Every script track plays (position, rotation, size, colour), so the panels slide in and the
 * circles turn, and FEColoredImage objects draw with their four corner colours (the blue boxes).
 *
 * What is PORT (no retail counterpart): the SD config file, the top-screen status panel, the
 * movies' fit to the top screen (madplay.c), the splash on the top screen and the UG1 logo on
 * the bottom screen during the boot screens (the user, 2026-11-12). The car
 * packs, speech and AEMS banks are #60/#75; each is logged and skipped.
 */
#include <3ds.h>
#include <citro2d.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "audio.h"
#include "buildstamp.h"
#include "carbuild.h"
#include "carloader.h"
#include "carparts.h"
#include "rideinfo.h"
#include "drift.h"
#include "dbglog.h"
#include "fescript.h"
#include "femusic.h"
#include "fespeech.h"
#include "ambstream.h"
#include "jumpcam.h"
#include "fesound.h"
#include "ffn.h"
#include "fontatlas.h"
#include "gpuwatch.h"
#include "modfs.h"
#include "controls.h"
#include "heapcfg.h"
#include "fng.h"
#include "jdlz.h"
#include "langbin.h"
#include "loadpump.h"
#include "madplay.h"
#include "lightmat.h"
#include "miniworld.h"
#include "model3d.h"
#include "pcprofile.h"
#include "display.h"
#include "particles.h"
#include "topres.h"
#include "quickrace.h"
#include "racescene.h"
#include "trackworld.h"
#include "brandom.h"
#include "trackinfo.h"
#include "trackmap.h"
#include "unlocks.h"
#include "magazine.h"
#include "ugengine.h"
#include "style.h"
#include "userprofile.h"
#include "texpack.h"
#include "wirelesstest.h" // #96a: the local wireless link's soak
#include "lanlobby.h" // #96b: the online rooms over it
#include "lannet.h"
#include "testinput.h" // last: routes the hid calls through the test hook

#define TOP_W 400.0f
#define TOP_H 240.0f
#define BOT_W 320.0f
#define BOT_H 240.0f

// The FEng canvas is 640x480 with its origin at the centre, +y down (NFSU2-3DS #27; the UG1
// packages use the same space: MU_Main's title sits at y=-182, its help line at y=+197).
// 0.5 maps it exactly onto the 320x240 bottom screen.
#define CANVAS_W 640.0f
#define CANVAS_H 480.0f
#define CANVAS_SCALE 0.5f

static void ulog(const char* fmt, ...) {
	char b[480];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	dbglog_line("", b);
}

static void mlog(const char* s) {  // modfs's log callback
	dbglog_line("", s);
}

// wireless.h's log (#96a), a printf: the link's lines into the debug log, less their newline.
static void wireless_log(const char* fmt, ...) {
	char b[480];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	size_t n = strlen(b);
	while (n && (b[n - 1] == '\n' || b[n - 1] == '\r'))
		b[--n] = '\0';
	dbglog_line("", b);
}

// ---- SD config (PORT) ----------------------------------------------------------------------
// nfsug_config.txt beside the .3dsx (or at the SD root for the CIA): "GameDir=/path".
// Default: /3ds/NFSUG for the .3dsx, /NFSUG for the CIA (the user, 2026-11-12).

static char g_gameDir[256];
// Mods= (modfs.h): no line = every folder in GameDir/mods; "a,b" those, a first; "off" none.
static char g_mods[256];
static bool g_modsSet;
// PORT, a test hook: "DebugProfileName=NAME" makes the profile screen's name entry take NAME
// instead of opening the keyboard applet (tools/run_azahar_test_profile.ps1). Logged when used.
static char g_dbgProfileName[PCPROF_NAME_MAX + 1];
static char g_dbgSaveLabel[UP_NAME_BYTES];  // DebugSaveLabel=: PC_LoadSave's label entry takes it (PORT)
// PORT, a test hook: "DebugFinishRace=N" ends each race N seconds after GO as SimulateRaceFinish
// does (racescene_debug_finish_after), so the post-race screens can be reached
// (tools/run_azahar_test_quickrace.ps1 -FinishRaceSecs). Logged when used.
static int g_dbgFinishRace;
// Test hook DebugTradeIn=<money>: Customize's A opens the career's garage (browser mode 1) on the
// career car (the chosen car copied in when the career has none) with that much money and every
// event marked won.
static int g_dbgTradeIn;
// Test hook DebugCareerWin=1: a career race counts as won whatever the finish (logged).
static int g_dbgCareerWin;
// Test hook DebugCareerEvent=N: the first career race from the map runs event N instead (logged).
static int g_dbgCareerEvent;
static int g_dbgAutoDrive;  // PORT test hook: DebugAutoDrive=1 (racescene_debug_auto_drive)
static int g_dbgMotionBlur;  // PORT test hook: DebugMotionBlur=1 (racescene_debug_motion_blur)
static int g_dbgLightStreaks;  // PORT test hook: DebugLightStreaks=1 (racescene_debug_light_streaks)
static int g_dbgWorldEnvMap;   // PORT test hook: DebugWorldEnvMap=1 (racescene_debug_world_env_map)
static char g_dbgGfx[8][24];   // PORT test hook: DebugGfx=KEY:value (a setting forced in races)
static int g_dbgGfxN;
// PORT (#80, performance): DebugGpuProbe=1 in nfsug_config.txt. In a race, from frame 600, the
// display settings are changed one at a time for 90 frames each (two rounds), and the GPU's mean
// over each window's last 60 frames is logged against the settings as chosen, so a hardware run
// says what each costs. The settings are put back after (and when the race ends).
static int g_dbgGpuProbe;
enum { GP_WIN = 90, GP_SKIP = 30, GP_ROUNDS = 2 };
static const struct {
	const char* name;
	int key, val;  // key < 0: the settings as chosen
} kGpuProbe[] = {
	{ "as chosen", -1, 0 },
	{ "ENVMAP 0", GFX_ENVMAP, 0 },
	{ "WORLDENVMAP 0", GFX_WORLDENVMAP, 0 },
	{ "ROADREFLECTION 0", GFX_ROADREFLECTION, 0 },
	{ "ROADREFLECTION 1", GFX_ROADREFLECTION, 1 },
	{ "HEADLIGHTS 0", GFX_HEADLIGHTS, 0 },
	{ "SHADOW 0", GFX_SHADOW, 0 },
	{ "PARTICLESYSTEMS 0", GFX_PARTICLESYSTEMS, 0 },
	{ "LIGHTGLOW 0", GFX_LIGHTGLOW, 0 },
	{ "LIGHTSTREAKS 0", GFX_LIGHTSTREAKS, 0 },
	{ "MOTIONBLUR 0", GFX_MOTIONBLUR, 0 },
	{ "RES 400 x 240", GFX_RES, DISPLAY_RES_400 },
};
enum { GP_STATES = (int)(sizeof(kGpuProbe) / sizeof(kGpuProbe[0])) };
static struct {
	bool on, done;
	int start;
	s32 saved[GFX_COUNT];
	float gpu, cpu;
	int n;
} s_gp;

static void gpuprobe_restore(void) {
	if (s_gp.on)
		memcpy(g_display.v, s_gp.saved, sizeof(s_gp.saved));
	s_gp.on = false;
}

// Called once a race frame, after the frame is out.
static void gpuprobe_frame(int frames) {
	if (!g_dbgGpuProbe || s_gp.done || frames < 600)
		return;
	if (!s_gp.on) {
		memcpy(s_gp.saved, g_display.v, sizeof(s_gp.saved));
		s_gp.on = true;
		s_gp.start = frames;
		ulog("GPU probe: %d settings x %d frames, %d rounds", GP_STATES, GP_WIN, GP_ROUNDS);
	}
	const int t = frames - s_gp.start;
	const int st = (t / GP_WIN) % GP_STATES, in = t % GP_WIN;
	if (t >= GP_WIN * GP_STATES * GP_ROUNDS) {
		gpuprobe_restore();
		s_gp.done = true;
		ulog("GPU probe: done, the settings put back");
		return;
	}
	if (in == 0) {
		memcpy(g_display.v, s_gp.saved, sizeof(s_gp.saved));
		if (kGpuProbe[st].key >= 0)
			g_display.v[kGpuProbe[st].key] = kGpuProbe[st].val;
		s_gp.gpu = s_gp.cpu = 0.0f;
		s_gp.n = 0;
	} else if (in >= GP_SKIP) {
		s_gp.gpu += C3D_GetDrawingTime();
		s_gp.cpu += C3D_GetProcessingTime();
		if (++s_gp.n == GP_WIN - GP_SKIP)
			ulog("GPU probe %d: %-18s GPU %.2f ms, CPU %.2f ms (mean of %d)", t / (GP_WIN * GP_STATES),
			     kGpuProbe[st].name, (double)(s_gp.gpu / s_gp.n), (double)(s_gp.cpu / s_gp.n), s_gp.n);
	}
}
static int g_dbgJumpCam = -1;  // PORT test hook: DebugJumpCam= forces the Jump Cameras slider (0..255)
static int g_dbgChyronEvery; // PORT test hook: DebugChyronEvery=N: the chyron again every N s
static int g_dbgChyronSong = -1; // PORT test hook: DebugChyronSong=N: every chyron shows song N
// PORT, a test hook: "DebugTraffic=N" (1..3) makes a quick race's traffic density N whatever the
// options say (tools/run_azahar_test_quickrace.ps1 -Traffic; the cross traffic of some tracks is
// enabled only at the higher densities). Logged when used.
static int g_dbgTraffic;
// PORT, a test hook: "DebugNis=N" plays intro NIS scene N (2301..2338) before every fresh race
// (run_azahar_test_quickrace.ps1 -Nis; the crowd's scenes, TASKS.md #104). Logged when used.
static int g_dbgNis;
// PORT: the DebugTrack / DebugTrackDir test hooks (every-track checks): quick races run that track
// number in that direction (0 forward, 1 reverse) whatever the track select says.
static int g_dbgTrack;
static int g_dbgTrackDir = -1;
// PORT, test hooks for screenshots (tools/run_azahar_test_quickrace.ps1 -HudCar / -CountdownStep):
// "DebugHudCar=N" makes the HUD follow the racing car N (an opponent, so the split times show
// without anyone driving the player's car); "DebugCountdownStep=S" sets the countdown's seconds
// per number (Race +0x0c, retail 0.9) so a number stays up long enough. Logged when used.
static int g_dbgHudCar;
static float g_dbgCountdownStep;
static float g_dbgStereo;  // DebugStereo= (test hook, #81): the 3D slider's value in races
// PORT, a setting (the user, 2026-11-14: "make the map just show the full map", as a UG1
// prototype had it): "FullTrackMap=1" gives the HUD's track map mode 5 -- one of retail's
// OnePlayerTrackMapModes (0x802c5940), the whole track north up (no rotation, zoom 1) -- instead
// of the options' default (mode 1, the tilted close view that turns with the car). Retail kept
// it behind the pause options' hidden Debug page ("Fullscreen TrackMap", ToggleTrackMapDebug
// 0x800ce9ac; Speed.exe 0x4c0270). It seeds the Display options' Track Map (g_optTrackMap), which
// offers mode 5 as an extra value.
static bool g_fullTrackMap;

// The Display options (Options > Display, TASKS.md #52). GC Speed.elf keeps the options screens'
// copies in cGlobalDisplaySettings (track map DAT_8031d058, units DAT_8031d05c, leader board
// DAT_8031d024) and the 1P player settings' bytes the HUD reads (0x802f57ee, 0x802f57ed,
// 0x802f57f1); the PC's are 0x7588ec, 0x7588f0, 0x7588d5 (Speed.exe). NFSUG-3DS: one variable
// each, read by the HUD directly. tGlobalDisplaySettings::ResetToDefaults: map mode 1 (3-D), MPH,
// leader board on. Saved in the profile's "<name>.opt" (opt_write, below).
static int g_optTrackMap = 1;     // 1 3-D, 3 2-D, 6 off; 5 the full map (PORT, see above)
static bool g_optMetric;          // KM/H
static bool g_optLeaderBoard = true;
// Options > Display > Setup Player HUD (HUDMenu on MU_OptionsHUD.fng, below): cDisplaySettings
// (GC 0x8031d020, ctor 0x800b691c: every toggle 1, the split time 0) keeps per player [0] / [1]
// Gauges +0x08 / +0x0c, Position +0x10 / +0x14, Lap Info +0x18 / +0x1c, Score +0x20 / +0x24 and
// the Split Time +0x30 / +0x34 (0 Race Leader, 1 Lap Record, 2 Best Lap, 3 Last Lap, 4 Off).
// The PC's are bytes 0x7588d6..0x7588dd and the words 0x7588e4 / 0x7588e8 (Speed.exe 0x4d5ca9..),
// all in the .opt. RaceStarter::SetOptionsMenuSettings 0x800c2964 turns player 1's into the HUD's
// settings mask (hud_settings) and split mode. NFSUG-3DS has one player; [1] is kept for the file.
enum { OPT_HUD_GAUGES, OPT_HUD_POSITION, OPT_HUD_LAPINFO, OPT_HUD_SCORE, OPT_HUD_TOGGLES };
static bool g_optHud[2][OPT_HUD_TOGGLES] = { { true, true, true, true }, { true, true, true, true } };
static int g_optSplitTime[2];
// The Car options (Options > Car): the profile's transmission (UserProfile +0xb8, GC
// DAT_8031d0c4, PC 0x758954), which ChooseTransmission 0x800cad34 also offers and sets, and its
// stability control (UserProfile +0xc8, GC DAT_8031d0d4, PC 0x758964: 0 on, 1 off), which
// RaceStarter::SetOptionsMenuSettings 0x800c2964 copies to cPlayerSettings +2 and
// Player::InitForRace 0x80031c0c to the car's driving style (Car +0x3fc, CarState +0x3bc). The
// UserProfile ctor (0x800b72e8) leaves both 0.
static int g_qrTransmission;      // 0 automatic, 1 manual
static int g_optStability;        // 0 on, 1 off
// The Audio options (Options > Audio): cAudioSettings, UserProfile +0x5c (GC DAT_8031d068; PC
// 0x7588fc): Volume, Speech and Movie, Music, Sound Effects, Car, Tire and three more floats, all
// 0.9 from the UserProfile ctor (0x800b72e8). Saved in the .opt.
enum { OPT_VOL_MASTER, OPT_VOL_SPEECH, OPT_VOL_MUSIC, OPT_VOL_SFX, OPT_VOL_ENGINE, OPT_VOL_TIRE, OPT_VOLS = 9 };
static float g_optVol[OPT_VOLS] = { 0.9f, 0.9f, 0.9f, 0.9f, 0.9f, 0.9f, 0.9f, 0.9f, 0.9f };
// The Camera options, from the UserProfile ctor (0x800b72e8): +0x98 the drive cameras' POVs
// {0 Far, 1 Close, 2 Bumper, 4} (PC 0x758938), +0xa8 player 1's index into them (1; PC 0x758948;
// SetOptionsMenuSettings 0x800c2964 hands POVs[index] to cPlayerSettings +4), +0xb4 Jump Cameras,
// a byte (0x80; PC 0x758951). Saved in the .opt.
static const int k_optDriveCamPov[4] = { 0, 1, 2, 4 };
static int g_optDriveCam = 1;
static int g_optJumpCam = 0x80;
// The Controller page's Force Feedback (PC UserProfile +0xac, 0x758970: the byte the page's
// 0x4d02c0, the pause menu's 0x4bf0d0 and RaceStarter 0x4b47b3 use; GC +0xd0, which the ctor
// 0x800b72e8 sets to 1). Saved in the .opt. PORT: no rumble on a 3DS, so it only goes to the file.
static bool g_optForceFeedback = true;

// EAXSound::UpdateVolumes 0x801317d0 (ReInitMasterVolumes 0x80131648: each sound module's
// UpdateMasterVolume). PORT: audio.c's buses (audio.h, NFSU2-3DS's mixer) take the settings
// straight as gains, music on both music buses; the modules' own use of them is not traced yet.
static void opt_apply_volumes(void) {
	audioSetBusVolume(AUDIO_BUS_MASTER, g_optVol[OPT_VOL_MASTER]);
	audioSetBusVolume(AUDIO_BUS_SPEECH, g_optVol[OPT_VOL_SPEECH]);
	audioSetBusVolume(AUDIO_BUS_FE_MUSIC, g_optVol[OPT_VOL_MUSIC]);
	audioSetBusVolume(AUDIO_BUS_IG_MUSIC, g_optVol[OPT_VOL_MUSIC]);
	audioSetBusVolume(AUDIO_BUS_SFX, g_optVol[OPT_VOL_SFX]);
	audioSetBusVolume(AUDIO_BUS_ENGINE, g_optVol[OPT_VOL_ENGINE]);
	audioSetBusVolume(AUDIO_BUS_TIRE, g_optVol[OPT_VOL_TIRE]);
}

// The options file, "<name>.opt" (Speed.exe 0x41c7a0 / 0x41c680; after qr_reset_options).
static void opt_write(const char* why);
// PORT (the user, 2026-11-28: HOME > Close from the post-race screens hung on "closing
// software"): once APT asks the app to close, the GPU is the HOME Menu's -- a frame or a GPU
// transfer waits for ever. app_closing() says so (DebugQuitPost= fakes it); app_quit_now() saves
// the options and leaves at once, with no more frames or loads.
static bool g_dbgForceClose;
// #96a (wirelesstest.h): WirelessTest=1 hosts the link soak, 2 joins; it runs in place of the
// game for WirelessTestSeconds (60) with WirelessTestConsoles (2) consoles.
static int g_wirelessTest, g_wirelessTestSeconds = 60, g_wirelessTestConsoles = 2;
static int g_dbgQuitPost;  // PORT test hook: DebugQuitPost=N acts as HOME > Close N frames into the post-race
static bool app_closing(void) {
	return g_dbgForceClose || aptShouldClose();
}
static void app_quit_now(const char* where);
static const char* qr_lang(u32 hash);
static void opt_read(void);
static u32 opt_get(u32 pc);
static void qr_reset_options(void);

static void trim(char* s) {
	size_t n = strlen(s);
	while (n && (s[n - 1] == '\r' || s[n - 1] == '\n' || s[n - 1] == ' ' || s[n - 1] == '\t'))
		s[--n] = '\0';
	size_t i = 0;
	while (s[i] == ' ' || s[i] == '\t')
		i++;
	if (i)
		memmove(s, s + i, n - i + 1);
}

static bool dir_has_data(const char* dir) {
	char p[300];
	snprintf(p, sizeof(p), "%s/GLOBAL/GLOBALA.BUN", dir);
	FILE* f = fopen(p, "rb");
	if (f)
		fclose(f);
	return f != NULL;
}

static void load_config(int argc, char** argv) {
	const bool homebrew = envIsHomebrew();
	// The launcher decides envIsHomebrew(): Azahar booting a .3dsx straight from a path reports
	// false. So the default is whichever of the two folders holds the data, the launch kind's own
	// folder first.
	const char* first = homebrew ? "/3ds/NFSUG" : "/NFSUG";
	const char* second = homebrew ? "/NFSUG" : "/3ds/NFSUG";
	snprintf(g_gameDir, sizeof(g_gameDir), "%s",
		dir_has_data(first) || !dir_has_data(second) ? first : second);
	char cfgPath[256] = "/nfsug_config.txt";
	if (homebrew && argc > 0 && argv && argv[0]) {
		const char* a = argv[0];
		if (!strncmp(a, "sdmc:", 5))
			a += 5;
		const char* slash = strrchr(a, '/');
		if (slash)
			snprintf(cfgPath, sizeof(cfgPath), "%.*s/nfsug_config.txt", (int)(slash - a), a);
	}
	FILE* f = fopen(cfgPath, "r");
	if (!f) {
		ulog("config: %s not found, GameDir=%s (default)", cfgPath, g_gameDir);
		return;
	}
	char line[300];
	while (fgets(line, sizeof(line), f)) {
		trim(line);
		if (!strncasecmp(line, "GameDir=", 8)) {
			char* v = line + 8;
			trim(v);
			size_t n = strlen(v);
			while (n > 1 && (v[n - 1] == '/' || v[n - 1] == '\\'))
				v[--n] = '\0';
			if (n)
				snprintf(g_gameDir, sizeof(g_gameDir), "%s", v);
		} else if (!strncasecmp(line, "Mods=", 5)) {
			char* v = line + 5;
			trim(v);
			snprintf(g_mods, sizeof(g_mods), "%s", v);
			g_modsSet = true;
		} else if (!strncasecmp(line, "DebugProfileName=", 17)) {
			char* v = line + 17;
			trim(v);
			snprintf(g_dbgProfileName, sizeof(g_dbgProfileName), "%.*s", PCPROF_NAME_MAX, v);
		} else if (!strncasecmp(line, "DebugSaveLabel=", 15)) {
			char* v = line + 15;
			trim(v);
			snprintf(g_dbgSaveLabel, sizeof(g_dbgSaveLabel), "%.*s", UP_NAME_BYTES - 1, v);
		} else if (!strncasecmp(line, "DebugFinishRace=", 16)) {
			g_dbgFinishRace = atoi(line + 16);
		} else if (!strncasecmp(line, "DebugStylePoints=", 17)) {
			char* v = line + 17;  // PORT test hook: style.c style_debug_set_credit
			trim(v);
			style_debug_set_credit(v);
			ulog("config: DebugStylePoints=%s (test hook: credited at each race's end)", v);
		} else if (!strncasecmp(line, "DebugFileInput=", 15)) {
			testinput_enable(atoi(line + 15) != 0);
		} else if (!strncasecmp(line, "DebugCareerWin=", 15)) {
			g_dbgCareerWin = atoi(line + 15);
		} else if (!strncasecmp(line, "DebugCareerEvent=", 17)) {
			g_dbgCareerEvent = atoi(line + 17);
		} else if (!strncasecmp(line, "DebugTradeIn=", 13)) {
			g_dbgTradeIn = atoi(line + 13);
		} else if (!strncasecmp(line, "DebugJumpCam=", 13)) {
			g_dbgJumpCam = atoi(line + 13);
		} else if (!strncasecmp(line, "WirelessTest=", 13)) {
			g_wirelessTest = atoi(line + 13);
		} else if (!strncasecmp(line, "WirelessTestSeconds=", 20)) {
			g_wirelessTestSeconds = atoi(line + 20);
		} else if (!strncasecmp(line, "WirelessTestConsoles=", 21)) {
			g_wirelessTestConsoles = atoi(line + 21);
		} else if (!strncasecmp(line, "DebugQuitPost=", 14)) {
			g_dbgQuitPost = atoi(line + 14);
		} else if (!strncasecmp(line, "DebugGpuProbe=", 14)) {
			g_dbgGpuProbe = atoi(line + 14);
		} else if (!strncasecmp(line, "DebugJumpHold=", 14)) {
			jumpcam_set_test_hold(atoi(line + 14) != 0);
		} else if (!strncasecmp(line, "DebugAutoDrive=", 15)) {
			g_dbgAutoDrive = atoi(line + 15);
		} else if (!strncasecmp(line, "DebugChyronEvery=", 17)) {
			g_dbgChyronEvery = atoi(line + 17);
		} else if (!strncasecmp(line, "DebugChyronSong=", 16)) {
			g_dbgChyronSong = atoi(line + 16);
		} else if (!strncasecmp(line, "DebugNis=", 9)) {
			g_dbgNis = atoi(line + 9);
		} else if (!strncasecmp(line, "DebugTraffic=", 13)) {
			g_dbgTraffic = atoi(line + 13);
			if (g_dbgTraffic < 0 || g_dbgTraffic > 3)
				g_dbgTraffic = 0;
		} else if (!strncasecmp(line, "DebugTrack=", 11)) {
			g_dbgTrack = atoi(line + 11);
		} else if (!strncasecmp(line, "DebugTrackDir=", 14)) {
			g_dbgTrackDir = atoi(line + 14) ? 1 : 0;
		} else if (!strncasecmp(line, "DebugUnlockAll=", 15)) {
			unl_set_unlock_everything(atoi(line + 15) != 0);
			if (unl_unlock_everything())
				ulog("config: DebugUnlockAll=1 (test hook: UnlockEverythingThatCanBeLocked set)");
		} else if (!strncasecmp(line, "DebugHudCar=", 12)) {
			g_dbgHudCar = atoi(line + 12);
		} else if (!strncasecmp(line, "DebugCountdownStep=", 19)) {
			g_dbgCountdownStep = (float)atof(line + 19);
		} else if (!strncasecmp(line, "DebugMotionBlur=", 16)) {
			g_dbgMotionBlur = atoi(line + 16);
			ulog("config: DebugMotionBlur=%d (test hook: the motion blur on in races)", g_dbgMotionBlur);
		} else if (!strncasecmp(line, "DebugLightStreaks=", 18)) {
			g_dbgLightStreaks = atoi(line + 18);
			ulog("config: DebugLightStreaks=%d (test hook: the light streaks on in races)", g_dbgLightStreaks);
		} else if (!strncasecmp(line, "DebugWorldEnvMap=", 17)) {
			g_dbgWorldEnvMap = atoi(line + 17);
			ulog("config: DebugWorldEnvMap=%d (test hook: the world in the env faces in races)", g_dbgWorldEnvMap);
		} else if (!strncasecmp(line, "DebugGfx=", 9)) {
			if (g_dbgGfxN < 8) {
				snprintf(g_dbgGfx[g_dbgGfxN], sizeof g_dbgGfx[0], "%s", line + 9);
				ulog("config: DebugGfx=%s (test hook: a display setting forced in races)", g_dbgGfx[g_dbgGfxN]);
				g_dbgGfxN++;
			}
		} else if (!strncasecmp(line, "DebugStereo=", 12)) {
			g_dbgStereo = (float)atof(line + 12);
		} else if (!strncasecmp(line, "FullTrackMap=", 13)) {
			g_fullTrackMap = atoi(line + 13) != 0;
		}
	}
	fclose(f);
	ulog("config: %s, GameDir=%s", cfgPath, g_gameDir);
	if (g_dbgProfileName[0])
		ulog("config: DebugProfileName=%s (test hook: the profile name entry takes it)", g_dbgProfileName);
	if (g_dbgFinishRace > 0)
		ulog("config: DebugFinishRace=%d (test hook: races end %d s after GO)", g_dbgFinishRace, g_dbgFinishRace);
	if (g_dbgCareerWin)
		ulog("config: DebugCareerWin=1 (test hook: career races count as won)");
	if (g_dbgCareerEvent > 0)
		ulog("config: DebugCareerEvent=%d (test hook: the first map race runs that event)", g_dbgCareerEvent);
	if (g_dbgTradeIn > 0)
		ulog("config: DebugTradeIn=%d (test hook: Customize opens the career garage with that money)", g_dbgTradeIn);
	if (g_dbgAutoDrive)
		ulog("config: DebugAutoDrive=1 (test hook: the player's car drives itself)");
	if (g_dbgChyronEvery > 0)
		ulog("config: DebugChyronEvery=%d (test hook: the chyron again every %d s)", g_dbgChyronEvery,
		     g_dbgChyronEvery);
	if (g_dbgNis > 0)
		ulog("config: DebugNis=%d (test hook: the intro NIS is scene %d)", g_dbgNis, g_dbgNis);
	if (g_dbgTraffic > 0)
		ulog("config: DebugTraffic=%d (test hook: quick races' traffic density %d)", g_dbgTraffic, g_dbgTraffic);
	if (g_dbgTrack > 0)
		ulog("config: DebugTrack=%d DebugTrackDir=%d (test hook: quick races run that track)", g_dbgTrack,
		     g_dbgTrackDir);
	if (g_dbgHudCar > 0)
		ulog("config: DebugHudCar=%d (test hook: the HUD follows racing car %d)", g_dbgHudCar, g_dbgHudCar);
	if (g_dbgStereo > 0.0f)
		ulog("config: DebugStereo=%.2f (test hook: the 3D slider in races)", g_dbgStereo);
	if (g_dbgCountdownStep > 0.0f)
		ulog("config: DebugCountdownStep=%.2f (test hook: countdown seconds per number)", g_dbgCountdownStep);
	if (g_fullTrackMap) {
		g_optTrackMap = 5;
		ulog("config: FullTrackMap=1 (the track map shows the whole track: mode 5)");
	}
}

static void game_path(char* out, size_t cap, const char* rel) {
	snprintf(out, cap, "%s/%s", g_gameDir, rel);
}

// ---- files ---------------------------------------------------------------------------------

static u8* read_file(const char* path, u32* len) {
	*len = 0;
	FILE* f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	u8* buf = n > 0 ? malloc((size_t)n) : NULL;
	if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) {
		free(buf);
		buf = NULL;
	}
	fclose(f);
	if (buf)
		*len = (u32)n;
	return buf;
}

// A .lzc is one JDLZ block around a chunk stream (docs/formats/lzc.md). Retail loads the .LZC and
// keeps the .BUN name (LoadGlobalChunks 0x80048fe4, BeginGameFlowLoadingFrontEnd 0x80049338).
static u8* read_lzc(const char* path, u32* len) {
	u32 clen = 0;
	u8* c = read_file(path, &clen);
	*len = 0;
	if (!c)
		return NULL;
	u8* out = NULL;
	u32 outLen = 0, used = 0;
	const bool ok = jdlz_decompress(c, clen, 0, &out, &outLen, &used);
	free(c);
	if (!ok) {
		free(out);
		return NULL;
	}
	*len = outLen;
	return out;
}

// ---- load state ----------------------------------------------------------------------------

typedef struct {
	const char* name;
	TexPack pack;
	u8* buf; // texpack_load_mem() points into it
	bool ok;
} Pack;

// PK_TRACKTEX (NFSUG-3DS #63): the race track's TRACKS/TEX%dTRACK.BIN (its TRACK%d_MAP).
enum { PK_GLOBALA, PK_LANGTEX, PK_GLOBALB, PK_DYNTEX, PK_HUDTEX, PK_FRONTB, PK_INGAMEB, PK_INGAMEBTEX, PK_TRACKTEX,
	PK_MAGTEX, // FRONTEND/MAGAZINE_TEXTURES.BIN while a magazine cover is up (MagazineScreen)
	PK_COUNT };
static int g_trackTexNum = -1;  // the track PK_TRACKTEX holds
static Pack g_packs[PK_COUNT];
static LangTable g_lang;
static bool g_langOk;
static u8* g_frontB; // FRONTB's chunks: the FEng packages live here
static u32 g_frontBLen;
static u8* g_globalB; // GLOBALB's: GenericDialog.fng, GenericOKDialog.fng, HELP_Generic.fng
static u32 g_globalBLen;
static u8* g_inGameB; // INGAMEB's: the race's packages (MU_Pause_PC.fng, the HUD, the post-race screens)
static u32 g_inGameBLen;
// The pause menu's options packages: MU_PauseOptionsSelector.fng and MU_PauseOptions_PC.fng are
// 0x30203 chunks (not compressed) of INGAMEB.BUN, not INGAMEB.LZC; pause_options_load copies
// their chunks here while the pause menu is open.
static u8* g_inGameBRaw;
static u32 g_inGameBRawLen;

#define STATUS_LINES 16
static char g_status[STATUS_LINES][64];
static int g_statusCount;

static void status(const char* fmt, ...) {
	char b[64];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	ulog("%s", b);
	if (g_statusCount < STATUS_LINES)
		snprintf(g_status[g_statusCount++], sizeof(g_status[0]), "%s", b);
}

static bool load_pack_file(int idx, const char* name, const char* rel) {
	char path[300];
	game_path(path, sizeof(path), rel);
	Pack* p = &g_packs[idx];
	p->name = name;
	p->ok = texpack_load(path, &p->pack);
	status("%s: %s (%d textures)", name, p->ok ? "ok" : "MISSING", p->ok ? p->pack.count : 0);
	return p->ok;
}

static bool load_pack_lzc(int idx, const char* name, const char* rel, u8** keep, u32* keepLen) {
	char path[300];
	game_path(path, sizeof(path), rel);
	Pack* p = &g_packs[idx];
	p->name = name;
	u32 len = 0;
	p->buf = read_lzc(path, &len);
	p->ok = p->buf && texpack_load_mem(p->buf, len, &p->pack);
	status("%s: %s (%d textures)", name, p->ok ? "ok" : (p->buf ? "NO TEXTURES" : "MISSING"),
		p->ok ? p->pack.count : 0);
	if (keep) {
		*keep = p->buf;
		*keepLen = len;
	}
	return p->ok;
}

// The front-end car's RideInfo (GameMainMenuScreen's ctor, BuildRideInfoFromPreset 0x800c0400:
// FE_SKYLINE), resolved at the FrontB load; carbuild.c builds its models for the backdrop.
static const CarPart* s_feRide[CP_NUM_SLOTS];
static char s_feCar[32];
static bool s_feRideOk;

static void carbuild_log(const char* line) {
	dbglog_line("", line);
}

static void wide_decals_load(const u8* d, u32 len); // the decal screens' (below)

// GameFlowState (GameFlowStateNames 0x802b67fc).
enum {
	GFS_NONE,
	GFS_LOADING_FRONTEND,
	GFS_UNLOADING_FRONTEND,
	GFS_IN_FRONTEND,
	GFS_LOADING_TRACK_COMMON,
	GFS_LOADING_TRACK_SPECIFIC,
	GFS_RACING,
	GFS_UNLOADING_TRACK_SPECIFIC,
	GFS_UNLOADING_TRACK_COMMON,
};

// The loading screen (#95; below).
static bool ld_open(int state);
static void ld_frame_at(int line);
#define ld_frame() ld_frame_at(__LINE__)  // the line names the load's step in the gap log
static void ld_close(void);
static void ld_pump_tick(void* ud);

static void load_retail_order(void) {
	char path[300];

	// LoadGlobalAChunks (0x80048f8c). GC links GLOBALA into the ELF; the PC ships it as a file.
	load_pack_file(PK_GLOBALA, "GLOBALA", "GLOBAL/GLOBALA.BUN");
	game_path(path, sizeof(path), "GLOBAL/GLOBALA.BUN");
	int fonts = ffn_load_file(path); // ConduitMdITC_TT21i
	// BootLoadingScreen (0x8004a040): loading_boot.fng -- not on the PC (see FRONTB below).

	// LoadCurrentLanguage (0x801b3f58) -> LoaderLanguage (0x801b4288). PC: LANGUAGES\ENGLISH.BIN.
	game_path(path, sizeof(path), "LANGUAGES/ENGLISH.BIN");
	g_langOk = langbin_load(path, &g_lang);
	fonts += ffn_load_file(path);
	status("ENGLISH: %s (%lu strings), %d fonts", g_langOk ? "ok" : "MISSING",
		g_langOk ? (unsigned long)g_lang.numStrings : 0ul, fonts);
	load_pack_file(PK_LANGTEX, "LANGTEX", "LANGUAGES/LANGUAGETEXTURES.BIN");

	// LoadGlobalChunks (0x80048fe4).
	load_pack_lzc(PK_GLOBALB, "GLOBALB", "GLOBAL/GLOBALB.LZC", &g_globalB, &g_globalBLen);
	// PORT: retail keeps the car packs resident from here; carbuild.c (#93 step B) reads them when
	// it builds a car instead, so only that car's parts sit in memory.
	ulog("CARS\\EXHAUST, BRAKES, PLATES packs -- read by carbuild when it builds a car (PORT)");
	load_pack_file(PK_DYNTEX, "DYNTEX", "GLOBAL/DYNTEX.BIN");
	// FEngPushPackage(PC_Loading.fng) on the idle list (Speed.exe 0x448650), Chyron.fng pushed and
	// popped: the port loads PC_Loading.fng when it is started (ld_open), Chyron.fng not yet.
	load_pack_file(PK_HUDTEX, "HUDTEX", "GLOBAL/HUDTEX.BIN");
	ulog("CARS\\TEXTURES.BIN, CARS\\WHEELS -- read by carbuild when it builds a car (PORT)");

	// BeginGameFlowLoadingFrontEnd (0x80049338; Speed.exe 0x448b77): FEngStartInteraction
	// (PC_Loading.fng, from GLOBALB). The GameCube's BootLoadingScreen (loading_boot.fng) has no PC
	// counterpart: Speed.exe only pops that package (0x4498a4), never pushes it.
	jdlz_set_pump(loadpump_poll);  // the loading screen's frames through FRONTB's JDLZ (#95)
	texpack_set_pump(loadpump_poll);  // and through its texture scan
	ld_open(GFS_LOADING_FRONTEND);
	ld_frame();
	// FRONTA.BUN is empty by design (docs/formats/empty_files.md), then FRONTB.LZC.
	load_pack_lzc(PK_FRONTB, "FRONTB", "FRONTEND/FRONTB.LZC", &g_frontB, &g_frontBLen);
	ld_frame();
	// The career's events (CreateEventDescTable 0x801b4778, from FRONTB's CareerChunk): what the
	// car unlocks read.
	if (g_frontB) {
		career_events_init(g_frontB, g_frontBLen);
		career_ladders_init(g_frontB, g_frontBLen);  // LoaderRankingLadders (FRONTB's 0x34A03)
	}
	// The same CareerChunk's UpgradeInfo records (CreateUpgradeInfoTable 0x801b4634): the
	// reputation GarageMain.fng's stars count.
	if (g_frontB)
		ri_upgrade_info_init(g_frontB, g_frontBLen);
	// TheWideDecalManager (LoaderWideDecals 0x80129764, FRONTB's chunk 0x30240): the decal slots a
	// wide body leaves on each car's doors and quarters.
	wide_decals_load(g_frontB, g_frontBLen);
	// The car part database (GLOBALB 0x80034602, LoaderCarInfo 0x80184fcc), read in place, and the
	// backdrop car's ride (FE_SKYLINE); its signature is the port's check against
	// tools/carparts.py --preset FE_SKYLINE (PORT).
	// A new profile's car configs (FECarConfig::SetDefaults) read GLOBALB's car types and parts.
	if (g_globalB && cp_init(g_globalB, g_globalBLen))
		up_set_car_types(g_globalB, g_globalBLen);
	// LoaderStyleRewardChunk (GLOBALB): the style rewards the unlock checks read.
	if (g_globalB)
		unl_init(g_globalB, g_globalBLen);
	if (g_globalB)
		mag_init(g_globalB, g_globalBLen);
	if (g_globalB && !style_load(g_globalB, g_globalBLen))
		ulog("style points: GLOBALB has no StyleMomentsInfo (0x34a07)");
	// LoaderTrackInfo 0x8003e034 (GLOBALB 0x34201): the Quick Race screens' tracks.
	if (g_globalB)
		ti_init(g_globalB, g_globalBLen);
	// #100: the Acid FX library (GLOBALB's effect definitions and LIBRARY emitters, read in place).
	particles_init(g_globalB, g_globalBLen);
	// LoaderCarInfo's CheckPhysicsExtrema pass: the ranges the stats bars' ratings normalise by.
	if (g_globalB)
		ri_check_physics_extrema(g_globalB, g_globalBLen);
	if (g_globalB && cp_count() > 0 && g_frontB) {
		int n;
		u32 sum;
		s_feRideOk = cp_resolve_preset(g_frontB, g_frontBLen, "FE_SKYLINE", s_feCar, s_feRide);
		if (s_feRideOk) {
			cp_signature(s_feRide, &n, &sum);
			ulog("carparts: FE_SKYLINE (%s) resolves %d parts, signature 0x%08lx", s_feCar, n,
			     (unsigned long)sum);
		} else
			ulog("carparts: FRONTB has no FE_SKYLINE preset");
	}
	// Part1 (0x800492d0) .. Part3 (0x80049230).
	ulog("FRONTEND\\ROAD_SEGMENT.BIN -- not yet (#55)");
	ulog("LoadLocalizedSpeech, LoadAemsFrontEnd -- not yet (#75)");
	// EndGameFlowLoadingFrontEnd (0x80049418) -> StartFEngFrontend (0x801039b0): the boot-flow
	// screens come first in retail.
}

// ---- FEng package ----------------------------------------------------------------------------

// FEHashUpper (UG1 Speed.elf 0x8010bfe0): seed -1, h = upper(c) + h*33. The FEng package chunk
// (0x30210) is {u32 FEHashUpper(package name), one JDLZ block} (docs/formats/frontend_formats.md).
static u32 fe_hash_upper(const char* s) {
	u32 h = 0xFFFFFFFFu;
	for (; *s; s++) {
		unsigned c = (unsigned char)*s;
		if (c >= 'a' && c <= 'z')
			c -= 32;
		h = c + h * 33u;
	}
	return h;
}

static u32 rd32le(const u8* p) {
	return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static void wr32le(u8* p, u32 v) {
	p[0] = (u8)v;
	p[1] = (u8)(v >> 8);
	p[2] = (u8)(v >> 16);
	p[3] = (u8)(v >> 24);
}

static const u8* find_package(const u8* d, u32 o, u32 end, u32 hash, u32* size, int depth) {
	while (o + 8 <= end) {
		const u32 id = rd32le(d + o), sz = rd32le(d + o + 4);
		if (o + 8 + sz > end)
			break;
		if (id == 0x30210u && sz > 4 && rd32le(d + o + 8) == hash) {
			*size = sz;
			return d + o + 8;
		}
		if ((id & 0x80000000u) && depth < 6) {
			const u8* r = find_package(d, o + 8, o + 8 + sz, hash, size, depth + 1);
			if (r)
				return r;
		}
		o += 8 + sz;
	}
	return NULL;
}

// The other package chunk, 0x30203: the package itself, not compressed ("FEn\xe7", then PkHd
// whose name is at +0x20). GLOBALA holds loading_boot.fng this way; GLOBALB holds Loading.fng,
// PC_Loading.fng, ScreenPrintf.fng and Chyron.fng (docs/formats/frontend_formats.md).
static const u8* find_raw_package(const u8* d, u32 o, u32 end, const char* name, u32* size, int depth) {
	while (o + 8 <= end) {
		const u32 id = rd32le(d + o), sz = rd32le(d + o + 4);
		if (o + 8 + sz > end)
			break;
		if (id == 0x30203u && sz > 0x30 && memcmp(d + o + 8, "FEn\xe7", 4) == 0 &&
		    memcmp(d + o + 16, "PkHd", 4) == 0 && strncasecmp((const char*)d + o + 16 + 0x20, name, 64) == 0) {
			*size = sz;
			return d + o + 8;
		}
		if ((id & 0x80000000u) && depth < 6) {
			const u8* r = find_raw_package(d, o + 8, o + 8 + sz, name, size, depth + 1);
			if (r)
				return r;
		}
		o += 8 + sz;
	}
	return NULL;
}

// PORT: four package layers, as FEng keeps a stack of packages: layer 0 the screen, layer 1 a
// dialog pushed over it (GenericDialog.fng, #92), layer 2 GarageMain.fng (GarageMainScreen's,
// drawn on the top screen over the backdrop; GM_LAYER), layer 3 MU_HorizontalBrowserBack.fng (the
// parts browser's backing, drawn on the bottom screen under the screen; HBB_LAYER), layer 4 the
// race's in-game package (MU_Pause_PC.fng; IG_LAYER), layer 5 a dialog over it (IGD_LAYER) and
// layer 6 the race's HUD (HUD_SingleRace.fng, drawn on the top screen over the race; HUD_LAYER),
// layer 7 the loading screen (PC_Loading.fng, over everything; LD_LAYER), layer 8 the EA Trax
// chyron (Chyron.fng, on the top screen over every screen; CHY_LAYER).
// Every per-package global below is one per
// layer and the names stand for the current layer's (g_layer), so the code that draws and runs a
// package is the same for all.
#define FE_LAYERS 10
#define IG_LAYER  4
#define IGD_LAYER 5
#define HUD_LAYER 6
#define LD_LAYER  7
#define CHY_LAYER 8
#define TMS_LAYER 9  // MU_TrackMapScroller.fng (the career map's track map)
// PORT: where the chyron's 640 x 480 canvas goes on the top screen (chy_draw): its left edge (the
// EA logo ~6 px from the screen's edge), and its top when the top screen's bottom is taken
// (GarageMain's stats and reputation bar; the splash's copyright line may be covered, the user,
// 2026-11-23): the chyron then sits in the
// top left corner (the logo ~4 px from the top) instead of the bottom left (run 2026-11-23).
#define CHY_LEFT      (-12.0f)
#define CHY_TOP_HIGH  (-190.0f)
static int g_layer;
static FngScreen* g_screenL[FE_LAYERS];
#define g_screen g_screenL[g_layer]
// The package each layer's g_screen came from (load_screen), e.g. for BaseNotify's help.
static char g_screenNameL[FE_LAYERS][48];

// What a screen's own code changes on its package's objects after loading it: FEngSetInvisible /
// FEngSetVisible (UG1 Speed.elf 0x801047d8 / 0x80104860) and FEngPrintf (0x801045ec). Cleared
// with each new package.
static bool g_objInvisibleL[FE_LAYERS][FNG_MAX_WIDGETS];
#define g_objInvisible g_objInvisibleL[g_layer]
// Retail's rule for the invisible bit (FEngine::RenderGroup 0x800fd7b0 draws a group's children
// unless the group's alpha is 0 or its flag 0x80000000 is set): a group's bit does not hide its
// children. Set on the HUD layer, whose code is ported with retail's FEngSetVisible /
// FEngSetInvisible (fe_set_visible_at). PORT: the other layers let a group's bit hide its
// children, which the menus' code relies on (not yet checked against retail).
static bool g_retailVisL[FE_LAYERS];
#define g_retailVis g_retailVisL[g_layer]
// PORT (the user, 2026-11-14: the bottom screen takes a HUD like NFSHP2-3DS's): the HUD package's
// objects that draw on the bottom screen (hud_place_objects), and which screen draw_screen is
// drawing on the HUD layer (-1 every object, 0 the top's, 1 the bottom's).
static bool s_hudBottom[FNG_MAX_WIDGETS];
// Which of the bottom screen's parts each bottom object is (hud_place_objects): 1 the lap block's
// backings, 2 its text, 3 the style points; g_hudGroup > 0 draws only that part's objects.
static u8 s_hudGroup[FNG_MAX_WIDGETS];
static int g_hudGroup;
// The lap text's widest box so far (screen pixels at scale 1), so the centred text does not
// shift as the times' digits change. Reset by hud_open.
static float s_hudTextW;

// PORT: the same for the loading screen (LD_LAYER): its Game_Tips group on the bottom screen.
static bool s_ldBottom[FNG_MAX_WIDGETS];
// PORT (the user, 2026-11-22: the loading background on the bottom screen too): PC_load, the
// package's backdrop, also goes on the bottom screen (cropped below its logo, ld_draw_bottom_bg)
// when a game tip shows; without one, black.
static int s_ldBoth = -1;
static int g_hudPass = -1;// PORT: a table per layer (retail keeps each FEString's text in the string); PostRaceResults.fng
// prints 16, PostRaceStats.fng up to 42.
#define MAX_TEXT_SETS 64
static struct {
	int widget;
	char text[128];
} g_textSetL[FE_LAYERS][MAX_TEXT_SETS];
#define g_textSet g_textSetL[g_layer]
static int g_textSetCountL[FE_LAYERS];
#define g_textSetCount g_textSetCountL[g_layer]
// FEngSetLanguageHash (0x80104154): the string a String object shows, by language hash; 0 none.
static u32 g_langSetL[FE_LAYERS][FNG_MAX_WIDGETS];
#define g_langSet g_langSetL[g_layer]
// FEngSetTextureHash (0x80104744): an image's texture in place of its own resource (0 = its own).
static u32 g_texSetL[FE_LAYERS][FNG_MAX_WIDGETS];
#define g_texSet g_texSetL[g_layer]
// The package's scripts and message responses (fescript.c), and the time they last ran.
static FeScripts g_fesL[FE_LAYERS];
#define g_fes g_fesL[g_layer]
static u64 g_fesLastL[FE_LAYERS];
#define g_fesLast g_fesLastL[g_layer]

// The front end's speech (fespeech.c) belongs to the screen that started it: SoundImplementer's
// dtor 0x800dbd78 and the speaking screens' dtors stop it (StopSpeechStream 0x801310b0). PORT: by
// layer -- a screen loaded or closed on the speaking screen's layer stops it.
static int s_speechLayer = -1;
static void speech_layer_closed(int layer) {
	if (s_speechLayer == layer) {
		fespeech_stop();
		s_speechLayer = -1;
	}
}
static void ug_screen_speech(const char* name);  // the history speech, below
static void ug_speak(int layer, int ev, int a, int b);
static bool ug_history_done(u32 flag);
static bool ug_history_play(int layer, u32 flag);
static bool ug_prerace_speech(int layer, int ev);
static int ug_junkman_reward_speech(int ev);
static int ug_samantha_reward_speech(int ev);
static int ug_magazine_speech_ix(int ev);
static bool ug_is_magazine_event(const u8* d);

static bool load_screen(const char* name) {
	if (!g_frontB && !g_globalB)
		return false;
	free(g_screen);
	g_screen = NULL;
	memset(g_objInvisible, 0, sizeof(g_objInvisible));
	g_textSetCount = 0;
	memset(g_langSet, 0, sizeof(g_langSet));
	memset(g_texSet, 0, sizeof(g_texSet));
	u32 size = 0;
	const u8* chunk = find_package(g_frontB, 0, g_frontBLen, fe_hash_upper(name), &size, 0);
	if (!chunk && g_globalB) // the dialogs are GLOBALB's (LoadGlobalChunks keeps it resident)
		chunk = find_package(g_globalB, 0, g_globalBLen, fe_hash_upper(name), &size, 0);
	if (!chunk && g_inGameB) // the race's (BeginGameFlowLoadingTrackCommon 0x8004985c loads it)
		chunk = find_package(g_inGameB, 0, g_inGameBLen, fe_hash_upper(name), &size, 0);
	const u8* raw = NULL;  // a 0x30203 package (not compressed): GLOBALB's loading screens
	if (!chunk && g_globalB)
		raw = find_raw_package(g_globalB, 0, g_globalBLen, name, &size, 0);
	if (!chunk && !raw && g_inGameBRaw)  // the pause menu's options (INGAMEB.BUN)
		raw = find_raw_package(g_inGameBRaw, 0, g_inGameBRawLen, name, &size, 0);
	if (!chunk && !raw) {
		status("%s: not in FRONTB, GLOBALB or INGAMEB", name);
		return false;
	}
	u8* pkg = NULL;
	u32 pkgLen = 0, used = 0;
	if (raw) {
		pkgLen = size;
	} else if (!jdlz_decompress(chunk, size, 4, &pkg, &pkgLen, &used)) {
		status("%s: JDLZ failed", name);
		return false;
	}
	g_screen = calloc(1, sizeof(FngScreen));
	const bool ok = g_screen && fng_parse(raw ? raw : pkg, pkgLen, g_screen);
	if (ok) {
		speech_layer_closed(g_layer);
		fes_start(&g_fes, g_screen);
		g_fesLast = osGetTime();
		snprintf(g_screenNameL[g_layer], sizeof g_screenNameL[g_layer], "%s", name);
		ug_screen_speech(name);  // SoundImplementer's ctor 0x800dbd14: PlaySpecialSound(0)
	}
	free(pkg);
	status("%s: %s (%d widgets)", name, ok ? "ok" : "PARSE FAILED", ok ? g_screen->widgetCount : 0);
	return ok;
}

// ---- layout ------------------------------------------------------------------------------------
// A widget's place on the canvas: its own position, turn and size as its scripts leave them
// (fescript.c, fes_data: SA first, then the position / rotation / size tracks), under every
// ancestor group's. NFSU2-3DS main.c resolveWorldPositions() (from UG2's FEngine::RenderObject /
// cFEngRender::MakeRenderMatrix): a group's frame is its position, then its turn
// (FEQuaternion::GetMatrix 0x8010d140) times its size; a child's point p lands at
// pos + pivot + R (size . p - pivot) (MakeRenderMatrix 0x800feca0: size, -pivot, the turn, +pivot,
// the position; drag_HUD_test's 3rdPersonNeedle turns about the dial's centre). Colour is
// the scripts' (widget_color). Laid out again every frame, since the tracks move things.

typedef struct {
	float x, y, depth;
	float sx, sy;  // the ancestors' scale along x and y (a string's size is multiplied by sy)
	float m[4];    // the ancestors' 2x2 times the object's own turn (m00, m01, m10, m11); an
	               // image's corners are pos + m (size . (+-0.5, +-0.5))
	u8 r, g, b, a;
	bool hidden;
} Placed;

static Placed g_placedL[FE_LAYERS][FNG_MAX_WIDGETS];
#define g_placed g_placedL[g_layer]
static int g_orderL[FE_LAYERS][FNG_MAX_WIDGETS];
#define g_order g_orderL[g_layer]
static int g_orderCountL[FE_LAYERS];
#define g_orderCount g_orderCountL[g_layer]

static int cmp_depth(const void* a, const void* b) {
	const float da = g_placed[*(const int*)a].depth, db = g_placed[*(const int*)b].depth;
	return da < db ? 1 : da > db ? -1 : 0; // furthest (largest depth) first
}

// The screen-plane 2x2 of a quaternion's matrix (fng.c's rotM).
static void quat_2x2(const float* q, float m[4]) {
	const float x = q[0], y = q[1], z = q[2], w = q[3];
	m[0] = 1.0f - 2.0f * (y * y + z * z);
	m[1] = 2.0f * (x * y - z * w);
	m[2] = 2.0f * (x * y + z * w);
	m[3] = 1.0f - 2.0f * (x * x + z * z);
}

static void mul_2x2(const float a[4], const float b[4], float o[4]) {
	const float r0 = a[0] * b[0] + a[1] * b[2], r1 = a[0] * b[1] + a[1] * b[3];
	const float r2 = a[2] * b[0] + a[3] * b[2], r3 = a[2] * b[1] + a[3] * b[3];
	o[0] = r0;
	o[1] = r1;
	o[2] = r2;
	o[3] = r3;
}

static void layout_screen(void) {
	const FngScreen* s = g_screen;
	g_orderCount = 0;
	for (int i = 0; i < s->widgetCount; i++) {
		const FngWidget* w = &s->widgets[i];
		Placed* p = &g_placed[i];
		const float* od = fes_data(&g_fes, i);
		float own[4], m[4] = { 1.0f, 0.0f, 0.0f, 1.0f };
		quat_2x2(&od[FES_ROT], own);
		// The object's own pivot: its centre lands at pos + pivot - R pivot.
		const float pvx = od[FES_PIVOT], pvy = od[FES_PIVOT + 1];
		float x = od[FES_POS] + pvx - (own[0] * pvx + own[1] * pvy);
		float y = od[FES_POS + 1] + pvy - (own[2] * pvx + own[3] * pvy);
		float d = od[FES_POS + 2];
		u32 r = w->hasColor ? w->colorR : 255, g = w->hasColor ? w->colorG : 255;
		u32 b = w->hasColor ? w->colorB : 255, a = w->hasColor ? w->colorA : 255;
		bool hidden = (w->hasFlags && (w->flags & 0x80000000u)) || g_objInvisible[i];
		int chain[64], n = 0;
		for (int cur = w->parentIndex; cur >= 0 && n < 64; cur = s->widgets[cur].parentIndex)
			chain[n++] = cur;
		// Innermost group first: x' = pos_g + R_g (size_g . x).
		for (int k = 0; k < n; k++) {
			const FngWidget* q = &s->widgets[chain[k]];
			const float* qd = fes_data(&g_fes, chain[k]);
			float frame[4];
			quat_2x2(&qd[FES_ROT], frame);
			const float gpx = qd[FES_PIVOT], gpy = qd[FES_PIVOT + 1];
			const float gox = gpx - (frame[0] * gpx + frame[1] * gpy), goy = gpy - (frame[2] * gpx + frame[3] * gpy);
			if (q->type == FNG_TYPE_GROUP) {
				frame[0] *= qd[FES_SIZE];
				frame[2] *= qd[FES_SIZE];
				frame[1] *= qd[FES_SIZE + 1];
				frame[3] *= qd[FES_SIZE + 1];
			}
			const float nx = qd[FES_POS] + gox + frame[0] * x + frame[1] * y;
			const float ny = qd[FES_POS + 1] + goy + frame[2] * x + frame[3] * y;
			x = nx;
			y = ny;
			d += qd[FES_POS + 2];
			mul_2x2(frame, m, m);
			if ((q->hasFlags && (q->flags & 0x80000000u)) || (!g_retailVis && g_objInvisible[chain[k]]))
				hidden = true;
		}
		for (int k = n - 1; k >= 0; k--) {
			const FngWidget* q = &s->widgets[chain[k]];
			if (q->type != FNG_TYPE_GROUP || !q->hasColor || (q->scriptTrackMask & FNG_TRACK_COLOR))
				continue;
			r = (r * q->colorR + 0x80) >> 8;
			g = (g * q->colorG + 0x80) >> 8;
			b = (b * q->colorB + 0x80) >> 8;
			a = (a * q->colorA + 0x80) >> 8;
		}
		p->x = x;
		p->y = y;
		p->depth = d;
		p->sx = sqrtf(m[0] * m[0] + m[2] * m[2]);
		p->sy = sqrtf(m[1] * m[1] + m[3] * m[3]);
		mul_2x2(m, own, p->m);
		p->r = (u8)r;
		p->g = (u8)g;
		p->b = (u8)b;
		p->a = (u8)a;
		p->hidden = hidden;
		// FEngine::RenderObject (Speed.elf 0x800fd980): an object goes to the sorter only when
		// its depth after its groups' frames is above 0 (0x8027a96c; cFEng::GetViewTransformation
		// 0x80102b3c is the identity). MU_Garage.fng's top-level TopMenu(116)/(112)/(110)/(72)
		// boxes and "Help" strings sit at depth 0, so retail never draws them.
		if (!hidden && w->type != FNG_TYPE_GROUP && d > 0.0f)
			g_order[g_orderCount++] = i;
	}
	qsort(g_order, g_orderCount, sizeof(int), cmp_depth);
}

// ---- menu options ------------------------------------------------------------------------------
// MU_Main's options are its String objects carrying 0x10000000 in the OP flags word (all eight
// menu entries do; no other String does), in canvas order top to bottom.

#define MAX_OPTIONS 16
static int g_options[MAX_OPTIONS];
static int g_optionCount;
static int g_selected;

static int cmp_option_y(const void* a, const void* b) {
	const float ya = g_placed[*(const int*)a].y, yb = g_placed[*(const int*)b].y;
	return ya < yb ? -1 : ya > yb ? 1 : 0;
}

static void find_options(void) {
	g_optionCount = 0;
	for (int i = 0; i < g_screen->widgetCount && g_optionCount < MAX_OPTIONS; i++) {
		const FngWidget* w = &g_screen->widgets[i];
		if (w->type == FNG_TYPE_STRING && w->hasFlags && (w->flags & 0x10000000u) &&
				!g_placed[i].hidden)
			g_options[g_optionCount++] = i;
	}
	qsort(g_options, g_optionCount, sizeof(int), cmp_option_y);
	g_selected = 0;
}

// ---- drawing -----------------------------------------------------------------------------------

static TexCache g_tex;

static C2D_Image find_image(u32 hash) {
	static const int order[] = { PK_FRONTB, PK_GLOBALB, PK_GLOBALA, PK_LANGTEX, PK_HUDTEX, PK_DYNTEX, PK_INGAMEB,
		PK_INGAMEBTEX, PK_MAGTEX };
	C2D_Image img = texcache_find(&g_tex, hash);
	if (img.tex)
		return img;
	for (size_t k = 0; k < sizeof(order) / sizeof(order[0]); k++) {
		const Pack* p = &g_packs[order[k]];
		if (!p->ok)
			continue;
		img = texcache_get(&g_tex, &p->pack, hash);
		if (img.tex)
			return img;
	}
	return img;
}

// Where the 640x480 canvas lands on the screen being drawn: its scale and the screen position of
// its top-left corner. The bottom screen and the menus use CANVAS_SCALE at 0,0; the splash
// (run_splash) is drawn larger on the top screen. g_minTextPx (PORT, 0 for none): the smallest
// height a string's digits are drawn at, in screen pixels.
static float g_canvasScale = CANVAS_SCALE, g_canvasLeft, g_canvasTop, g_minTextPx;
// PORT: a widening of x on top of the scale, for images only (the race bottom screen's lap
// backings stretched across it: hud_draw_bottom); 1 everywhere else.
static float g_canvasStretchX = 1.0f;
static float cx(float canvasX) { return (canvasX + CANVAS_W * 0.5f) * g_canvasScale * g_canvasStretchX + g_canvasLeft; }
static float cy(float canvasY) { return (canvasY + CANVAS_H * 0.5f) * g_canvasScale + g_canvasTop; }

// FEngFindObject (0x80104074): the package's object whose name hash (OP +4) is `hash`, or -1.
static int fe_find_object(u32 hash) {
	for (int i = 0; g_screen && i < g_screen->widgetCount; i++)
		if (g_screen->widgets[i].hasObjHash && g_screen->widgets[i].objHash == hash)
			return i;
	return -1;
}

// FEngSetInvisible / FEngSetVisible on FEngFindObject's result; like retail, an object the package
// does not have is passed over. Takes effect at the next layout_screen().
static void fe_set_visible(u32 hash, bool visible) {
	const int i = fe_find_object(hash);
	if (i >= 0)
		g_objInvisible[i] = !visible;
}

// FEngPrintf (0x801045ec) on a String: its text becomes the formatted string (a later print
// replaces an earlier one).
static void fe_vprintf_at(int i, const char* fmt, va_list ap) {
	if (i < 0 || g_screen->widgets[i].type != FNG_TYPE_STRING)
		return;
	int k = 0;
	while (k < g_textSetCount && g_textSet[k].widget != i)
		k++;
	if (k == g_textSetCount) {
		if (g_textSetCount >= MAX_TEXT_SETS) {
			ulog("FEngPrintf: more than %d printed strings on one screen -- object %d keeps its text", MAX_TEXT_SETS, i);
			return;
		}
		g_textSetCount++;
	}
	vsnprintf(g_textSet[k].text, sizeof(g_textSet[0].text), fmt, ap);
	g_textSet[k].widget = i;
}

static void fe_printf_at(int i, const char* fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	fe_vprintf_at(i, fmt, ap);
	va_end(ap);
}

static void fe_printf(u32 hash, const char* fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	fe_vprintf_at(fe_find_object(hash), fmt, ap);
	va_end(ap);
}

// FEngSetLanguageHash on a String: it shows language string `hash` again, dropping a FEngPrintf.
static void fe_set_language_at(int i, u32 hash) {
	if (i < 0 || g_screen->widgets[i].type != FNG_TYPE_STRING)
		return;
	for (int k = 0; k < g_textSetCount; k++)
		if (g_textSet[k].widget == i) {
			g_textSet[k] = g_textSet[--g_textSetCount];
			break;
		}
	g_langSet[i] = hash;
}

static const char* widget_text(const FngWidget* w) {
	const int idx = (int)(w - g_screen->widgets);
	for (int k = g_textSetCount - 1; k >= 0; k--)
		if (g_textSet[k].widget == idx)
			return g_textSet[k].text;
	const char* t = NULL;
	if (g_langSet[idx] && g_langOk)
		t = langbin_lookup(&g_lang, g_langSet[idx]);
	if (!t && w->hasStringHash && g_langOk)
		t = langbin_lookup(&g_lang, w->stringHash);
	if (!t && w->hasLiteralText)
		t = w->literalText;
	return t;
}

// FEngFont::RenderString (UG1 Speed.elf 0x80101bbc) draws each glyph from the font's atlas page:
// FONTCHAR u, v, width, height at the pen plus xoffset/yoffset, then advances by advancex.
// The justify bits are FEngFont::CalculateXOffset / CalculateYOffset (0x80102504 / 0x8010253c):
// 0x1 centre / 0x2 right, 0x4 centre / 0x8 bottom (fng.h).
// ---- pad icons ---------------------------------------------------------------------------------
// FEngFont::HandleJoyEventTexture (UG1 Speed.elf 0x801019f8): RenderString meets a '$', reads the
// name up to the next '$', asks GetJoyEventTexture (0x8017b58c: MapEventNameToJoyEvent, then the
// plugged-in pad type's scanner config, +0x18) for that button's texture, draws it at the pen at
// the texture's own size in the string's colour, and moves the pen on by its width.
// PORT: the packages carry GameCube/PC button art and none for this pad, so the icon is a cell of
// the 3DS button sheet, data/buttons3ds.bin (copied from NFSU2-3DS, where padSheetInit came from;
// drawn by NFSHP2-3DS's tools/buttons3ds_make.py, nothing in it is off a disc): 128 x 128 RGBA8,
// 26 x 28 cells, four a row, in the order A B X Y L R ZL ZR CPAD CSTICK DPAD SELECT START. It is
// drawn as tall as the font's line, in white at the string's alpha (the art has its own colours).
#include "buttons3ds_bin.h"
#define PAD_SHEET_PX 128
#define PAD_CELL_W 26
#define PAD_CELL_H 28
#define PAD_CELL_COLS 4
#define PAD_GLYPH_N 13
static C3D_Tex g_padTex;
static Tex3DS_SubTexture g_padSheetSub, g_padCellSub[PAD_GLYPH_N];
static C2D_Image g_padCell[PAD_GLYPH_N];
static int g_padState; // 0 untried, 1 up, -1 failed
enum { PAD_A, PAD_B, PAD_X, PAD_Y, PAD_L, PAD_R, PAD_ZL, PAD_ZR, PAD_CPAD, PAD_CSTICK, PAD_DPAD,
	PAD_SELECT, PAD_START };

static bool pad_sheet(void) {
	if (g_padState)
		return g_padState > 0;
	g_padState = -1;
	if (buttons3ds_bin_size != (size_t)PAD_SHEET_PX * PAD_SHEET_PX * 4 ||
			!texpack_upload_rgba(buttons3ds_bin, PAD_SHEET_PX, PAD_SHEET_PX, &g_padTex, &g_padSheetSub)) {
		ulog("pad icons: data/buttons3ds.bin did not upload -- $JOY_EVENT_ icons not drawn");
		return false;
	}
	C3D_TexSetFilter(&g_padTex, GPU_LINEAR, GPU_LINEAR);
	for (int k = 0; k < PAD_GLYPH_N; k++) {
		const float x0 = (float)((k % PAD_CELL_COLS) * PAD_CELL_W);
		const float y0 = (float)((k / PAD_CELL_COLS) * PAD_CELL_H);
		g_padCellSub[k] = (Tex3DS_SubTexture){ PAD_CELL_W, PAD_CELL_H, x0 / PAD_SHEET_PX,
			1.0f - y0 / PAD_SHEET_PX, (x0 + PAD_CELL_W) / PAD_SHEET_PX,
			1.0f - (y0 + PAD_CELL_H) / PAD_SHEET_PX };
		g_padCell[k] = (C2D_Image){ &g_padTex, &g_padCellSub[k] };
	}
	g_padState = 1;
	return true;
}

// The 3DS button a "$JOY_EVENT_<name>$" stands for, -1 for one this port has not bound (drawn as
// nothing, as before). `name` is the text between the dollars. The front end's own: FENG_SELECT
// is accept (A), FENG_CANCEL back (B), FENG_HELP the PC's context help (PORT: ZL, as NFSU2-3DS's
// help slot; the help screen itself is #94), the FENG_PAD_* the +Control Pad, the triggers L / R.
// FENG_BUTTON1 is X as on the GameCube: in ScannerConfigTable (Speed.elf 0x8029e138) its
// ButtonTexture is 0x9EDACBEF, a name differing from FENG_SELECT's 0x9EDACBD8 (A) and FENG_CANCEL's
// 0x9EDACBD9 (B) only in its last letter (the string hash adds the last character): 0xEF = 'X'
// (FENG_HELP's 0x9EDACBF1 = 'Z'). MU_Garage's CustomizeButton reads "$JOY_EVENT_FENG_BUTTON1$".
static int pad_glyph(const char* name, size_t n) {
	static const struct { const char* name; int cell; } map[] = {
		{ "JOY_EVENT_FENG_SELECT", PAD_A }, { "JOY_EVENT_FENG_CANCEL", PAD_B },
		{ "JOY_EVENT_FENG_BUTTON1", PAD_X },
		{ "JOY_EVENT_FENG_HELP", PAD_ZL }, { "JOY_EVENT_FENG_LTRIGGER", PAD_L },
		{ "JOY_EVENT_FENG_RTRIGGER", PAD_R }, { "JOY_EVENT_FENG_PAD_UP", PAD_DPAD },
		{ "JOY_EVENT_FENG_PAD_DOWN", PAD_DPAD }, { "JOY_EVENT_FENG_PAD_LEFT", PAD_DPAD },
		{ "JOY_EVENT_FENG_PAD_RIGHT", PAD_DPAD },
		// PORT (2026-11-23): the garage / colour picker help's orbit is the C-stick here
		// (miniworld_input); BUTTON2 / BUTTON3 (paint finishes) are the port's L / R (the colour
		// picker's key table); the transmission dialog's help uses the MENU_ pair (A / B).
		{ "JOY_EVENT_CARSEL_ORBIT_LEFTRIGHT", PAD_CSTICK },
		{ "JOY_EVENT_FENG_BUTTON2", PAD_L }, { "JOY_EVENT_FENG_BUTTON3", PAD_R },
		{ "JOY_EVENT_MENU_SELECT", PAD_A }, { "JOY_EVENT_MENU_CANCEL", PAD_B },
	};
	for (size_t k = 0; k < sizeof(map) / sizeof(map[0]); k++)
		if (strlen(map[k].name) == n && memcmp(map[k].name, name, n) == 0)
			return map[k].cell;
	return -1;
}

// The token at `s` (which points at a '$'): its name and length, and where the text resumes.
// HandleJoyEventTexture copies up to 64 characters, stopping at '$' or the end.
static const char* pad_token(const char* s, const char** name, size_t* n) {
	const char* e = s + 1;
	while (*e && *e != '$' && e - (s + 1) < 64)
		e++;
	*name = s + 1;
	*n = (size_t)(e - (s + 1));
	return *e == '$' ? e + 1 : e;
}

// An icon's width in font units: the cell's shape at the font's line height.
static float pad_width(const FfnFont* f) {
	return (float)ffn_line_height(f) * PAD_CELL_W / PAD_CELL_H;
}

// A string's width in font units, its pad icons counted (FEngFont::GetTextWidth's job; the plain
// run between tokens is ffn_text_width).
static float str_width(const FfnFont* f, const char* s) {
	float w = 0.0f;
	while (*s) {
		const char* d = strchr(s, '$');
		const size_t run = d ? (size_t)(d - s) : strlen(s);
		w += (float)ffn_text_width(f, s, run);
		if (!d)
			break;
		const char* name;
		size_t n;
		s = pad_token(d, &name, &n);
		if (pad_glyph(name, n) >= 0)
			w += pad_width(f);
	}
	return w;
}

// PORT: a turned string (draw_screen sets these for the chyron's "TRAX", turned 90 degrees down its
// tab): each glyph turns by g_textAngle about (g_textPivX, g_textPivY); 0 draws it flat.
static float g_textAngle, g_textPivX, g_textPivY;

static void draw_line(const FfnFont* f, const char* s, float x, float y, float scale, u32 justify,
		u32 color, float z) {
	C2D_Image page = find_image(ffn_hash(f));
	if (!page.tex || !s)
		return;
	const float w = str_width(f, s) * scale;
	const float h = (float)ffn_line_height(f) * scale;
	if (justify & 0x1)
		x -= w * 0.5f;
	else if (justify & 0x2)
		x -= w;
	if (justify & 0x4)
		y -= h * 0.5f;
	else if (justify & 0x8)
		y -= h;
	C2D_ImageTint tint;
	C2D_PlainImageTint(&tint, color, 1.0f);
	const u8* p = (const u8*)s;
	int prev = -1;
	while (*p) {
		if (*p == '$') {
			const char* name;
			size_t n;
			p = (const u8*)pad_token((const char*)p, &name, &n);
			const int cell = pad_glyph(name, n);
			if (cell >= 0 && pad_sheet()) {
				C2D_ImageTint it;
				C2D_PlainImageTint(&it, C2D_Color32(255, 255, 255, (color >> 24) & 0xFF), 0.0f);
				const float iw = pad_width(f) * scale;
				C2D_DrawImageAt(g_padCell[cell], x, y, z, &it, iw / PAD_CELL_W, h / PAD_CELL_H);
				x += iw;
			}
			prev = -1;
			continue;
		}
		u32 code = 0;
		ssize_t n = decode_utf8(&code, p);
		if (n <= 0) {
			code = *p;
			n = 1;
		}
		p += n;
		FfnGlyph g;
		if (ffn_glyph(f, code, &g)) {
			if (g.w && g.h) {
				// PORT: drawn smaller than the atlas (the bottom screen's half-size HUD: 0.45), a thin
				// glyph's quad can fall between pixel centres and draw nothing -- the leaderboard's
				// "-" (6 x 2 texels) came out 0.9 pixels tall and vanished. Minified, each quad takes
				// half a texel of the atlas's border on every side (every shipped font keeps glyphs
				// at least 1 texel apart and 1 in from the edge), so it always covers a pixel and the
				// filter still reads the stroke; the outermost sample is the gap texel's centre.
				// PORT: from fontatlas.c's repack, where the mip levels hold no other glyph's
				// edges (fontatlas.h); the page itself if it could not be made.
				C3D_Tex* gt = page.tex;
				u16 gu = g.u, gv = g.v;
				fontatlas_glyph(f, page.tex, &g, &gt, &gu, &gv);
				const float tw = (float)gt->width, th = (float)gt->height;
				const float pad = scale < 1.0f ? 0.5f : 0.0f;
				Tex3DS_SubTexture st = {
					(u16)(g.w + 2.0f * pad), (u16)(g.h + 2.0f * pad),
					(gu - pad) / tw, 1.0f - (gv - pad) / th,
					(gu + g.w + pad) / tw, 1.0f - (gv + g.h + pad) / th,
				};
				C2D_Image gi = { gt, &st };
				const float gx = x + (g.xoff - pad) * scale, gy = y + (g.yoff - pad) * scale;
				if (g_textAngle != 0.0f) {
					const C2D_DrawParams dp = {
						{ g_textPivX, g_textPivY, st.width * scale, st.height * scale },
						{ g_textPivX - gx, g_textPivY - gy },
						z,
						g_textAngle,
					};
					C2D_DrawImage(gi, &dp, &tint);
				} else {
					C2D_DrawImageAt(gi, gx, gy, z, &tint, scale, scale);
				}
			}
			x += (float)ffn_char_width(f, code, prev) * scale;
		}
		prev = (int)code;
	}
}

// FEngFont::GetLineWidth (0x80102138) with a String's wrap width (FEString +0x70, the Sw tag):
// the advances (kerning included) of the line from s, in the font's own units, up to a '^' / '\n'
// or the end. Past maxW the line ends at its last space with something before it -- that space
// is dropped, the next line starts after it -- else (one long word) after the glyph that passed
// maxW, as RenderString's hard break (0x80101bbc) does. 0 = no wrap. Returns the line's bytes;
// *next is where the following line starts (on the break character itself for '^' / '\n').
static size_t wrap_line(const FfnFont* f, const char* s, u32 maxW, const char** next) {
	const char* p = s;
	const char* space = NULL;
	float w = 0.0f, spaceW = 0.0f;
	int prev = -1;
	while (*p && *p != '^' && *p != '\n') {
		const char* at = p;
		if (*p == '$') {
			const char* name;
			size_t n;
			p = pad_token(p, &name, &n);
			if (pad_glyph(name, n) >= 0)
				w += pad_width(f);
			prev = -1;
		} else {
			u32 c = 0;
			ssize_t n = decode_utf8(&c, (const u8*)p);
			if (n <= 0) {
				c = (u8)*p;
				n = 1;
			}
			p += n;
			if (c == '\r')
				continue;
			if (c == ' ') {
				space = at;
				spaceW = w;
			}
			w += (float)ffn_char_width(f, c, prev);
			prev = (int)c;
		}
		if (maxW && w > (float)maxW) {
			if (space && spaceW > 0.0f) {
				*next = space + 1;
				return (size_t)(space - s);
			}
			*next = p;
			return (size_t)(p - s);
		}
	}
	*next = p;
	return (size_t)(p - s);
}

// FEngFont::RenderString (0x80101bbc): a '^' or '\n' is a line break ("Are you sure you want to
// delete^the profile named %s?"), and a String with a wrap width (maxW, font units) also breaks
// where wrap_line says. Each line is justified on its own; lines step down by the font's line
// height plus the leading (FEString +0x6c). The block is centred or bottomed by GetTextHeight
// (0x801023b4), which counts only the '^' / '\n' breaks -- so, as in retail, a centred string that
// wraps grows downwards.
static void draw_text_wrapped(const FfnFont* f, const char* s, float x, float y, float scale,
		u32 justify, u32 color, float z, u32 maxW, int leading) {
	if (!s || !f || (!maxW && !strchr(s, '^') && !strchr(s, '\n'))) {
		draw_line(f, s, x, y, scale, justify, color, z);
		return;
	}
	int breaks = 0;
	for (const char* c = s; *c; c++)
		breaks += *c == '^' || *c == '\n';
	const float pitch = ((float)ffn_line_height(f) + (float)leading) * scale;
	if (justify & 0x4)
		y -= pitch * breaks * 0.5f;
	else if (justify & 0x8)
		y -= pitch * breaks;
	char line[160];
	for (int row = 0; row < 64;) {
		const char* next;
		const size_t n = wrap_line(f, s, maxW, &next);
		snprintf(line, sizeof(line), "%.*s", (int)n, s);
		draw_line(f, line, x, y + pitch * row++, scale, justify, color, z);
		if (*next == '^' || *next == '\n') {
			if (!next[1]) // RenderString stops at a break with nothing after it
				break;
			next++;
		} else if (!*next) {
			break;
		}
		s = next;
	}
}

static void draw_text(const FfnFont* f, const char* s, float x, float y, float scale, u32 justify,
		u32 color, float z) {
	draw_text_wrapped(f, s, x, y, scale, justify, color, z, 0, 0);
}

static const FfnFont* widget_font(const FngWidget* w) {
	const FfnFont* f = w->hasFontRef ? ffn_find(w->fontNameHash) : NULL;
	return f;
}

// PORT (the user, 2026-11-12): on the boot screens the bottom screen shows the UG1 logo, centred.
// GLOBALB's white NFSU_LOGO (512x64); GLOBALA's chrome NFSU_LOGO_CHROME stands in if it is
// missing (the user tried the chrome one and wants the white one, 2026-11-12). Keys are the
// texture hash FEng uses (cFEng::LoadResources 0x8014d644: bStringHash of the upper-cased base
// name).
// Drawn at exactly half size on whole pixels: each screen pixel then samples the corner of four
// texels, so the bilinear filter averages a 2x2 block (a clean box filter). The earlier fit
// (0.5625) sampled unevenly and left the thin strokes jagged.
// Centred between y0 and y1 (the whole screen: 0, BOT_H).
static void draw_logo_bottom_in(float y0, float y1) {
	C2D_Image img = find_image(0xD62A60EBu); // NFSU_LOGO
	if (!img.tex)
		img = find_image(0xC5982DE8u); // NFSU_LOGO_CHROME
	if (!img.tex || y1 - y0 < 16.0f)
		return;
	const float w = img.subtex->width, h = img.subtex->height;
	float sc = fminf((BOT_W - 32.0f) / w, (y1 - y0 - 40.0f) / h);
	if (sc >= 0.5f && sc < 1.0f)
		sc = 0.5f;
	if (sc <= 0.0f)
		return;
	C2D_DrawImageAt(img, floorf((BOT_W - w * sc) * 0.5f), floorf(y0 + (y1 - y0 - h * sc) * 0.5f), 0.5f, NULL, sc, sc);
}

static void draw_logo_bottom(void) {
	draw_logo_bottom_in(0.0f, BOT_H);
}

// PORT (#93 stage 4; the user chose a still front-end backdrop, 2026-11-12): behind the
// bottom-screen menus, where the PC shows them over the 3D scene, FrontB's GRITTY_GRAF_BG
// (0x8C61B029) as retail lays it out for LS_Lang_Select_BG in LS_LangSelect.fng: centred, 680 x 520
// canvas units (it overscans the 640 x 480 canvas), FEColor white. The dimming is the port's, so
// the menu's text reads over it.
#define MENU_BG_DIM 0x60
static void draw_menu_bg(void) {
	C2D_Image img = find_image(0x8C61B029u); // GRITTY_GRAF_BG
	if (!img.tex)
		return;
	const float sw = 680.0f * CANVAS_SCALE, sh = 520.0f * CANVAS_SCALE;
	C2D_ImageTint tint;
	C2D_PlainImageTint(&tint, C2D_Color32(MENU_BG_DIM, MENU_BG_DIM, MENU_BG_DIM, 255), 1.0f);
	C2D_SetTintMode(C2D_TintMult);
	C2D_DrawImageAt(img, (BOT_W - sw) * 0.5f, (BOT_H - sh) * 0.5f, 0.5f, &tint,
		sw / img.subtex->width, sh / img.subtex->height);
}

// An object's colour as drawn: its own FEColor (as its scripts leave it, fescript.c) times its
// groups' (layout_screen's rule, now on the scripted values).
static u32 widget_color(int i) {
	u8 c[4];
	fes_color(&g_fes, i, c);
	u32 b = c[0], g = c[1], r = c[2], a = c[3];
	for (int cur = g_screen->widgets[i].parentIndex, n = 0; cur >= 0 && n < 64;
			cur = g_screen->widgets[cur].parentIndex, n++) {
		if (g_screen->widgets[cur].type != FNG_TYPE_GROUP)
			continue;
		fes_color(&g_fes, cur, c);
		b = (b * c[0] + 0x80) >> 8;
		g = (g * c[1] + 0x80) >> 8;
		r = (r * c[2] + 0x80) >> 8;
		a = (a * c[3] + 0x80) >> 8;
	}
	return a ? C2D_Color32(r, g, b, a) : 0;
}

// One FEng tick: the package's scripts advance by the time since the last one (capped, so a
// stall does not skip a fade).
static void fe_tick(void) {
	const u64 now = osGetTime();
	s32 ms = (s32)(now - g_fesLast);
	g_fesLast = now;
	if (ms > 100)
		ms = 100;
	fes_update(&g_fes, ms);
}

// A string drawn now: its text and font, NULL when it is not drawn.
static const char* drawn_string(int i, const FfnFont** font) {
	const FngWidget* w = &g_screen->widgets[i];
	if (w->type != FNG_TYPE_STRING || !widget_color(i))
		return NULL;
	const char* t = widget_text(w);
	// A "$JOY_EVENT_...$" in it is a pad icon (draw_text, HandleJoyEventTexture 0x801019f8).
	if (!t || !t[0])
		return NULL;
	*font = widget_font(w);
	return *font ? t : NULL;
}

// PORT, with g_minTextPx: how much each string grows (g_textGrow, 1 for none) and the canvas x
// it grows away from (g_textPivot). Strings on one line grow together, by the most any of them
// needs, away from the line's right end, so a line made of several strings keeps its spacing:
// the splash's "version no:" and "1.4.0" are two left-aligned strings 63 units apart, and growing
// each about its own left edge ran them into each other (the user saw it, 2026-11-12). The size
// is measured on a digit: the font's line height includes its leading.
static float g_textGrowL[FE_LAYERS][FNG_MAX_WIDGETS], g_textPivotL[FE_LAYERS][FNG_MAX_WIDGETS];
#define g_textGrow g_textGrowL[g_layer]
#define g_textPivot g_textPivotL[g_layer]
static void plan_text_growth(void) {
	static float right[FNG_MAX_WIDGETS];
	for (int k = 0; k < g_orderCount; k++) {
		const int i = g_order[k];
		const FngWidget* w = &g_screen->widgets[i];
		const Placed* p = &g_placed[i];
		const FfnFont* f = NULL;
		const char* t = drawn_string(i, &f);
		g_textGrow[i] = 1.0f;
		right[i] = p->x;
		if (!t || g_minTextPx <= 0.0f)
			continue;
		const float size = (w->hasSize ? fes_data(&g_fes, i)[FES_SIZE + 1] : 1.0f) * p->sy; // canvas units per font unit
		FfnGlyph digit;
		const float capH = (ffn_glyph(f, '0', &digit) ? (float)digit.h : 0.6f * ffn_line_height(f)) * size * g_canvasScale;
		if (capH > 0.0f && capH < g_minTextPx)
			g_textGrow[i] = g_minTextPx / capH;
		const float width = str_width(f, t) * size;
		const u32 j = w->hasJustify ? w->justify : 0;
		right[i] = p->x + width * ((j & 0x1) ? 0.5f : (j & 0x2) ? 0.0f : 1.0f);
	}
	for (int k = 0; k < g_orderCount; k++) {
		const int i = g_order[k];
		g_textPivot[i] = right[i];
		if (g_textGrow[i] <= 1.0f)
			continue;
		float grow = g_textGrow[i], pivot = right[i];
		for (int m = 0; m < g_orderCount; m++) {
			const int o = g_order[m];
			if (g_textGrow[o] > 1.0f && fabsf(g_placed[o].y - g_placed[i].y) < 2.0f) {
				if (g_textGrow[o] > grow)
					grow = g_textGrow[o];
				if (right[o] > pivot)
					pivot = right[o];
			}
		}
		g_textPivot[i] = pivot;
		g_textGrow[i] = grow;
	}
}

// String object i's pen x on the canvas and its scale in screen pixels per font unit, as
// draw_screen draws it (its size track's y, the chain's scale, then the PORT growth).
static void text_place(int i, float* x, float* scale) {
	const FngWidget* w = &g_screen->widgets[i];
	const Placed* p = &g_placed[i];
	const float grow = g_textGrow[i], pivot = g_textPivot[i];
	*scale = (w->hasSize ? fes_data(&g_fes, i)[FES_SIZE + 1] : 1.0f) * p->sy * g_canvasScale * grow;
	*x = pivot - (pivot - p->x) * grow;
}

// String object i's box on the bottom screen in screen pixels, with draw_text's justification.
// False when it is hidden or draws nothing.
static bool text_rect(int i, float r[4]) {
	if (i < 0 || g_placed[i].hidden)
		return false;
	const FngWidget* w = &g_screen->widgets[i];
	const FfnFont* f = NULL;
	const char* t = drawn_string(i, &f);
	if (!t || !f)
		return false;
	float x, scale;
	text_place(i, &x, &scale);
	float sx = cx(x), sy = cy(g_placed[i].y);
	const float tw = str_width(f, t) * scale;
	const float th = (float)ffn_line_height(f) * scale;
	const u32 j = w->hasJustify ? w->justify : 0;
	if (j & 0x1)
		sx -= tw * 0.5f;
	else if (j & 0x2)
		sx -= tw;
	if (j & 0x4)
		sy -= th * 0.5f;
	else if (j & 0x8)
		sy -= th;
	r[0] = sx;
	r[1] = sy;
	r[2] = sx + tw;
	r[3] = sy + th;
	return true;
}

// An image's size as drawn: its own (SA, then its size track), else its texture's.
static void image_size(int i, C2D_Image img, float* w, float* h) {
	const FngWidget* wd = &g_screen->widgets[i];
	const float* od = fes_data(&g_fes, i);
	const bool own = wd->hasSize || (wd->scriptTrackMask & FNG_TRACK_SIZE);
	*w = own ? od[FES_SIZE] : (img.subtex ? img.subtex->width : 16.0f);
	*h = own ? od[FES_SIZE + 1] : (img.subtex ? img.subtex->height : 16.0f);
}

// An image drawn centred on its position (NFSU2-3DS menuDrawRotatedImage()), its quad
// pos + m (size . (+-0.5, +-0.5)). m is a turn, a mirror, or both, times the groups' sizes:
// citro2d takes a turn about the centre, and a negative width or height mirrors the texture, so
// m's columns give the width (|column 0|), the height (|column 1|), the angle (column 0's) and
// the mirror (a negative determinant flips the height).
static void draw_placed_image(C2D_Image img, int i, const C2D_ImageTint* tint) {
	const Placed* p = &g_placed[i];
	float w, h;
	image_size(i, img, &w, &h);
	const float* m = p->m;
	const float c0x = m[0] * w, c0y = m[2] * w, c1x = m[1] * h, c1y = m[3] * h;
	const float sw = sqrtf(c0x * c0x + c0y * c0y) * g_canvasScale * g_canvasStretchX;
	const float sh = sqrtf(c1x * c1x + c1y * c1y) * g_canvasScale;
	if (sw < 0.01f || sh < 0.01f)
		return;
	const float det = c0x * c1y - c0y * c1x;
	const float ang = atan2f(c0y, c0x);
	if (fabsf(ang) < 1e-4f && det > 0.0f) {
		C2D_DrawImageAt(img, cx(p->x) - sw * 0.5f, cy(p->y) - sh * 0.5f, 0.5f, tint,
			sw / img.subtex->width, sh / img.subtex->height);
		return;
	}
	C2D_DrawParams dp = {
		{ cx(p->x), cy(p->y), sw, det < 0.0f ? -sh : sh },
		{ sw * 0.5f, sh * 0.5f },
		0.5f,
		ang,
	};
	C2D_DrawImage(img, &dp, tint);
}

static void draw_screen(void) {
	C2D_SetTintMode(C2D_TintMult);
	layout_screen();
	plan_text_growth();
	for (int k = 0; k < g_orderCount; k++) {
		const int i = g_order[k];
		const FngWidget* w = &g_screen->widgets[i];
		const Placed* p = &g_placed[i];
		if (g_hudPass >= 0 && (g_layer == HUD_LAYER || g_layer == LD_LAYER) &&
		    (g_layer == HUD_LAYER ? s_hudBottom[i] : s_ldBottom[i]) != (g_hudPass == 1))
			continue;  // PORT: drawn on the other screen (PC_load's bottom copy: ld_draw_bottom_bg)
		if (g_hudGroup > 0 && g_layer == HUD_LAYER && s_hudGroup[i] != g_hudGroup)
			continue;  // PORT: another part of the bottom screen (hud_draw_bottom)
		const u32 color = widget_color(i);
		if (!color)
			continue;
		if (w->type == FNG_TYPE_IMAGE && (w->hasResourceRef || g_texSet[i])) {
			C2D_Image img = find_image(g_texSet[i] ? g_texSet[i] : w->resourceHash);
			if (!img.tex)
				continue;
			C2D_ImageTint tint;
			C2D_PlainImageTint(&tint, color, 1.0f);
			draw_placed_image(img, i, &tint);
		} else if (w->type == FNG_TYPE_COLOREDIMAGE && w->hasResourceRef && w->hasVertexColors) {
			// cFEngRender::RenderCBVImage (0x800ff3f4): the quad's corners take the four
			// vertex colours (top-left, top-right, bottom-right, bottom-left), times the texture.
			// Like retail, the object's own colour is not applied (MakeRenderMatrix's colour goes
			// unused). PORT, as for every image here: plain modulate, 255 = 1.0, which gives the
			// PC's see-through boxes from WHITE16X16's alpha of 128.
			C2D_Image img = find_image(w->resourceHash);
			if (!img.tex)
				continue;
			static const int corner[4] = { C2D_TopLeft, C2D_TopRight, C2D_BotRight, C2D_BotLeft };
			C2D_ImageTint tint;
			for (int v = 0; v < 4; v++) {
				const u8* vc = w->vertexColors[v];
				tint.corners[corner[v]].color = C2D_Color32(vc[2], vc[1], vc[0], vc[3]);
				tint.corners[corner[v]].blend = 1.0f;
			}
			draw_placed_image(img, i, &tint);
		} else if (w->type == FNG_TYPE_STRING) {
			const FfnFont* f = NULL;
			const char* t = drawn_string(i, &f);
			if (!t)
				continue;
			float x, scale;
			text_place(i, &x, &scale);
			// FEng turns a string with its object (MakeRenderMatrix); PORT: only on the chyron's
			// layer so far (its "TRAX" runs down the tab), the other packages' strings stay flat.
			const float ang = g_layer == CHY_LAYER ? atan2f(p->m[2], p->m[0]) : 0.0f;
			if (fabsf(ang) > 0.01f) {
				g_textAngle = ang;
				g_textPivX = cx(x);
				g_textPivY = cy(p->y);
			}
			draw_text_wrapped(f, t, cx(x), cy(p->y), scale, w->hasJustify ? w->justify : 0, color, 0.5f,
				w->hasMaxWidth ? w->maxWidth : 0, w->hasLeading ? w->leading : 0);
			g_textAngle = 0.0f;
		}
	}
}

// GameMainMenuScreen::NotificationMessage (0x800c1198), the arms that drive the package:
//   0x35F8620B (UndergroundMode's INIT sends it as its fade ends, at 1400 ms): every button to
//     its "Idle" script, then the current button to "Highlight". Until then the buttons are in
//     INIT, and their MsgR skips HighLight while INIT is current (response 0x301);
//   0xABC08912 (a button was highlighted): the Description string gets that button's blurb
//     (GetBlurbHashFromName 0x800c1088) and fades in ("FadeIn").
static void main_menu_messages(void) {
	static const u32 buttons[] = { 0xD7BA6011u, 0xDE511657u, 0x11793157u, 0x70FBB1E4u,
		0x95AD096Bu, 0xA936C3A2u, 0xF20E404Au };
	static const struct { u32 button, blurb; } blurbs[] = {
		{ 0x95AD096Bu, 0x5522FF4Du }, { 0x14D83E4Eu, 0x547D3170u }, { 0x11793157u, 0xE4DB4839u },
		{ 0x70FBB1E4u, 0x38B97386u }, { 0xD7BA6011u, 0x17F9DEAEu }, { 0xA936C3A2u, 0x1E01BA04u },
		{ 0xDE511657u, 0x531C0CB9u }, { 0xF20E404Au, 0x76421903u },
	};
	u32 msg;
	int sender;
	while (fes_pop_game_message(&g_fes, &msg, &sender)) {
		if (msg == 0x35F8620Bu) {
			for (size_t k = 0; k < sizeof(buttons) / sizeof(buttons[0]); k++)
				fes_set_script(&g_fes, fe_find_object(buttons[k]), fe_hash_upper("Idle"), true);
			fes_set_script(&g_fes, g_fes.button, fe_hash_upper("Highlight"), true);
		} else if (msg == FES_MSG_HIGHLIGHT && sender >= 0) {
			const int desc = fe_find_object(fe_hash_upper("Description"));
			if (desc < 0)
				continue;
			u32 blurb = 0;
			for (size_t k = 0; k < sizeof(blurbs) / sizeof(blurbs[0]); k++)
				if (g_screen->widgets[sender].hasObjHash && blurbs[k].button == g_screen->widgets[sender].objHash)
					blurb = blurbs[k].blurb;
			g_langSet[desc] = blurb;
			fes_set_script(&g_fes, desc, fe_hash_upper("FadeIn"), true);
		}
	}
}

// PORT: the top screen shows the load status where the 3D backdrop's files are missing.
static void draw_status(void) {
	const FfnFont* f = ffn_find(ffn_name_hash("font_arial"));
	if (!f)
		f = ffn_at(0);
	if (!f)
		return;
	C2D_SetTintMode(C2D_TintMult);
	const u32 white = C2D_Color32(255, 255, 255, 255), grey = C2D_Color32(170, 170, 170, 255);
	draw_text(f, "NFSUG-3DS", 8, 6, 1.0f, 0, white, 0.5f);
	char b[96];
	snprintf(b, sizeof(b), "build %s", g_buildStamp);
	draw_text(f, b, 8, 26, 0.8f, 0, grey, 0.5f);
	for (int i = 0; i < g_statusCount; i++)
		draw_text(f, g_status[i], 8, 50 + i * 14.0f, 0.75f, 0, grey, 0.5f);
}

// ---- boot flow (#50, #87) -----------------------------------------------------------------------
// BootFlowManager (UG1 Speed.elf ctor 0x800ecafc, ChangeToNextBootFlowScreen 0x800ecd98) walks a
// table of FEng packages. These are the PC packages, so the table is the PC build's (Speed.exe
// BootFlowManager ctor 0x4de1e0; the NTSC/US table at 0x6fa1a4):
static const char* const k_bootFlowPC[] = {
	"DiscErrorPC.fng", "LS_EAlogo.fng", "LS_PSAMovie.fng", "LS_IntroFMV.fng", "LS_Splash_PC.fng",
	"MU_UG_NEwOrLoad_PC2.fng",
};
#define BOOT_COUNT ((int)(sizeof(k_bootFlowPC) / sizeof(k_bootFlowPC[0])))

// The movie screens. Their NotificationMessage handlers decide what ends each one:
//   EAlogoBumperScreen (0x800ed11c): only the movie's end (0xC3960EB9) -- the logo cannot be skipped;
//   PSAMovieScreen (0x800ed1ec), IntroFMVScreen (0x800ecfe4): the movie's end, PAD_ACCEPT
//   (0x406415E3) or PAD_START (0xB5AF2461).
// Movie names: EAlogoBumperScreen::CalculateBumperMovieFilename (0x800ed0dc) gives na_boot; the
// others are PSA and e3_title; CalculateMovieFilename (0x80102c94) builds "<dir>MOVIES\<name>"
// + ".mad". madplay.c fits each picture, without the letterbox bars it carries, over the whole
// top screen. cropTop/cropBottom (PORT) are the clip's fixed letterbox, cropped from its first
// frame: the rows that are black in every frame (tools/mad_check.py --bars: PSA 32/31, e3_title
// 48/48). e3_title's picture reaches into rows 48-55 on 8% of its frames, only as a dim edge of
// a row or two (54-55 on all but 29 frames), and leaves them black on the rest, so it is cropped
// at 56. na_boot has no fixed letterbox; madplay.c detects the one in its teaser.
typedef struct {
	const char* screen;
	const char* file;
	int cropTop, cropBottom;
	bool skippable;
	bool back;  // the back key ends it too (retail's TrailerScreen)
	u32 leadIn; // PORT: A / START before this frame jumps to it instead of ending the clip (0: none)
} MovieScreen;

static const MovieScreen k_movieScreens[] = {
	// PORT (the user, 2026-11-13: "make it so you can press A any time in a video to skip it,
	// different from retail but I prefer it (its also how UG2's port works)"): the EA logo too.
	// NA_BOOT's last second (from the black frame 340) is the opening of PSA.MAD, whose frame 0
	// carries straight on from it; skipping the logo outright made the PSA start mid-shot (the
	// user, 2026-11-23: "it still started mid-way into the PSA (right after ea games)"). So A
	// skips to that lead-in, and a second A ends the clip.
	{ "LS_EAlogo.fng", "MOVIES/NA_BOOT.MAD", 0, 0, true, false, 340 },
	{ "LS_PSAMovie.fng", "MOVIES/PSA.MAD", 32, 31, true },
	{ "LS_IntroFMV.fng", "MOVIES/E3_TITLE.MAD", 56, 56, true },
};
// Options > Game Trailers (run_options). NASCAR's fixed letterbox: rows 0-30 and the last 24
// (tools/mad_check.py --bars). Back ends it in retail (0x911AB364); A / START too (PORT, as above).
static const MovieScreen k_trailerScreen = { "TrailerMovie.fng", "MOVIES/NASCAR.MAD", 31, 24, true, true };

// The keys pressed this frame as an FEng screen gets them: none of the pad's while FEngine's pad
// input is off (fes_pad_input; the splash's "appear" script turns it off until "Press enter"
// has faded in). The touch screen stands in for the mouse, which FEngine::Update handles apart
// (ProcessMouseForPackage), so it stays.
static u32 fe_keys_down(void) {
	const u32 down = hidKeysDown();
	return fes_pad_input() ? down : (down & KEY_TOUCH);
}

// Once a frame: audio.c hands finished sound voices back, and the front-end playlist moves on.
// PORT: once a second, a music queue that fell to one block or ran dry is logged (a hitch in the
// music: the user heard one on 2026-11-13).
static void chy_service(void);
static void sound_tick(void) {
	audioUpdate();
	femusic_update();
	chy_service();
	static u64 last;
	const u64 now = osGetTime();
	if (now - last >= 1000) {
		last = now;
		int bufs;
		const int low = audioDebugMusicLow(&bufs);
		if (low <= 1)
			ulog("audio: music queue down to %d of %d blocks in the last second%s", low, bufs,
			     low == 0 ? " -- ran dry (a gap)" : "");
	}
}

// ---- GarageMainScreen's package: GarageMain.fng over the backdrop (TASKS.md #93) ----------------
// GC Speed.elf: GarageMainScreen ctor 0x800bd0d4, HandleTick 0x800bdadc, UpdateCarStatisticsBars
// 0x800bd730, DisplayReputation 0x800be4a0, SetCarType 0x800be7c8, NotificationMessage 0x800bf05c,
// HandleHideStats 0x800bef9c, HandleShowStats 0x800befcc, UpdateCarLogoVisible 0x800bf008;
// StatisticsBar ctor 0x800bc3c0, Init 0x800bc3ec, SetRealScaleFactor 0x800bc464,
// SetHypotheticalScale 0x800bc500, NoHypo 0x800bc57c; the ratings and the reputation are
// rideinfo.c's. PC Speed.exe: NotificationMessage 0x4b1dd0 (the same arms, offsets +4).
// FEngPushGarageMainPackage 0x80103c68 pushes it over a screen's own package when it is not pushed
// yet: GameMainMenuScreen's ctor (0x800c0d4c), MainMenuCarCustomize's (0x800d4ca8),
// OptionsMenu's; IntroFMVScreen's ctor (0x800ecfc8) pops it. The PC package lacks CarName_P1,
// 0x13C45E ("Cash: %d") and the BLUEPRINT image, so retail's calls on them do nothing there.
// The car itself (drive off / on, GarageCarLoader) is miniworld.c's and carloader.c's.
// PORT: it is FEng layer 2, drawn on the top screen over the backdrop (the menus are on the bottom
// screen), its 640x480 canvas at the bottom screen's scale (0.5) centred on the 400 pixels, so
// everything retail shows on a 4:3 screen shows here.

#define GM_LAYER          2
#define GM_MSG_HIDE_PKG   0x0AD4BBDCu // the rendering cars hidden (+0x8c = 1)
#define GM_MSG_HYPO_ON    0x00B7FC3Eu // +0x94 = 0: the hypothetical markers
#define GM_MSG_SHOW_PKG   0x18883F75u // the rendering cars shown (+0x8c = 0)
#define GM_MSG_HIDE_STATS 0x2401CD38u // +0x90 = 1
#define GM_MSG_LOGO_ON    0x56AA7E46u // +0x9c = 0
#define GM_MSG_LOGO_OFF   0x645E01DFu // +0x9c = 1
#define GM_MSG_SHOW_STATS 0x6C6603DFu // +0x90 = 0
#define GM_MSG_HYPO_OFF   0x8EFAA777u // +0x94 = 1
#define GM_STATS          0x03B7F8AEu // "Stats", the group of everything below the car
#define GM_LOGO           0xF80DBCAEu // "SecondaryCarLogo"
#define GM_CASH           0xD6E229BAu // "cashola"
#define GM_CREDZ          0x029566D7u // "credz"
#define GM_REP_DIM        0xFF0080C0u // DisplayReputation's colours (ARGB, FEngSetColor)
#define GM_REP_LIT        0xFFB7BF00u

typedef struct {   // StatisticsBar (0x18 bytes)
	int obj;       // +0x08 the bar (an image), -1 none
	int hypo;      // +0x0c the hypothetical marker, -1 none
	float left;    // +0x04 the bar's top-left x at Init
	float full;    // +0x10 its width at Init
	float cur;     // +0x14 its width now
} GmBar;

static struct {
	bool pushed;     // FEngIsPackagePushed("GarageMain.fng")
	int pkgHidden;   // +0x8c
	int statsHidden; // +0x90
	int noHypo;      // +0x94
	int logoHidden;  // +0x9c
	float rep;       // +0x74
	GmBar bar[3];    // +0xa0 acceleration, +0xb8 top speed, +0xd0 handling
	// GarageCarLoader::GetNewestRideInfo: the car the loader was last asked for, its parts, and
	// (for a car config's ride) its car type and upgrade spec. Retail rates the RideInfo and
	// counts its reputation every tick; the inputs only change with the ride, so here they are
	// worked out once per ride (the same figures).
	bool ride, haveSpec, rated;
	const u8* cti;
	u8 spec[RI_SPEC_SIZE];
	const CarPart* parts[CP_NUM_SLOTS];
	float rating[3];
	bool loggedPreset, cashPlaced;
} s_gm;
// The major front-end game mode (GC DAT_8033c38c, PC 0x777b4c), GameMainMenuScreen::
// NotificationMessage's: 0x20 Customize, 1 Underground. Only Customize is reachable so far.
static int g_majorMode;

// FEngSetColor(FEObject*, unsigned int) 0x801055e0: the ARGB word as FEColor (B, G, R, A here).
static void gm_set_color(int o, u32 argb) {
	if (o < 0)
		return;
	g_fes.obj[o].color[0] = (s32)(argb & 0xff);
	g_fes.obj[o].color[1] = (s32)(argb >> 8 & 0xff);
	g_fes.obj[o].color[2] = (s32)(argb >> 16 & 0xff);
	g_fes.obj[o].color[3] = (s32)(argb >> 24);
	// FEObject::SetColor 0x8010ee00 -> SetTrackValue 0x8010e964: every script of the object that
	// has a colour track gets the colour as that track's base (+0x18), so a script that runs
	// later (a highlight, say) keeps it.
	const FngWidget* w = &g_screen->widgets[o];
	for (int k = 0; k < w->scriptCount; k++) {
		FngScript* sc = &g_screen->scripts[w->firstScript + k];
		if (!sc->hasColor)
			continue;
		for (int c = 0; c < 4; c++)
			sc->colorBase[c] = g_fes.obj[o].color[c];
	}
}

// FEngSetScaleX / FEngSetScaleY 0x80105438 / 0x8010550c: an image's size becomes the scale times
// its texture's width (GetTextureInfo +0x44), a string's size the scale itself.
static void gm_set_scale(int o, float s) {
	if (o < 0)
		return;
	const FngWidget* w = &g_screen->widgets[o];
	float sw = s, sh = s;
	if (w->type == FNG_TYPE_IMAGE) {
		const C2D_Image img = find_image(g_texSet[o] ? g_texSet[o] : w->resourceHash);
		if (!img.tex)
			return;
		sw = s * (float)img.subtex->width;
		sh = s * (float)img.subtex->width; // ScaleY reads the same +0x44 field
	}
	g_fes.obj[o].data[FES_SIZE] = sw;
	g_fes.obj[o].data[FES_SIZE + 1] = sh;
}

// StatisticsBar::Init 0x800bc3ec: FEngGetSize's width and FEngGetTopLeft's x (an image's position
// is its centre: x - w x 0.5, 0x8027ba2c).
static void gm_bar_init(GmBar* b, u32 bar, u32 hypo) {
	b->obj = fe_find_object(bar);
	b->hypo = fe_find_object(hypo);
	b->full = b->left = b->cur = 0.0f;
	if (b->obj < 0)
		return;
	const float* d = fes_data(&g_fes, b->obj);
	b->full = d[FES_SIZE];
	b->left = d[FES_POS] - d[FES_SIZE] * 0.5f;
}

// StatisticsBar::SetRealScaleFactor 0x800bc464: the width becomes full x scale, the height kept,
// and FEngSetTopLeft puts the left edge back where Init found it (centre = left + w x 0.5).
static void gm_bar_scale(GmBar* b, float scale) {
	if (b->obj < 0)
		return;
	const float w = b->full * scale;
	g_fes.obj[b->obj].data[FES_SIZE] = w;
	g_fes.obj[b->obj].data[FES_POS] = w * 0.5f + b->left;
	b->cur = w;
}

// SetHypotheticalScale 0x800bc500: the marker shown, centred at left + full x scale.
static void gm_bar_hypo(GmBar* b, float scale) {
	if (b->hypo < 0)
		return;
	g_objInvisible[b->hypo] = false;
	g_fes.obj[b->hypo].data[FES_POS] = b->full * scale + b->left;
}

// NoHypo 0x800bc57c.
static void gm_bar_no_hypo(GmBar* b) {
	if (b->hypo >= 0)
		g_objInvisible[b->hypo] = true;
}

// HandleShowStats / HandleHideStats.
static void gm_show_stats(void) {
	if (s_gm.statsHidden == 0)
		fe_set_visible(GM_STATS, true);
}

static void gm_hide_stats(void) {
	fe_set_visible(GM_STATS, false);
}

// UpdateCarLogoVisible 0x800bf008.
static void gm_update_logo(void) {
	fe_set_visible(GM_LOGO, s_gm.logoHidden == 0);
}

// GetTranslatedString 0x29011436 ("Style" in front of the profile's style points) and the two
// prints the ctor and HandleTick make: "%s" with GetProfileName, "%s %d" with the style
// (UserProfile GC +0x28c, the state's UP_S_28C word).
static void gm_print_player(void) {
	fe_printf(fe_hash_upper("PlayerName_P1"), "%s", g_userProfile.name);
}

static void gm_print_style(void) {
	const char* t = g_langOk ? langbin_lookup(&g_lang, 0x29011436u) : NULL;
	fe_printf(fe_hash_upper("Style_P1"), "%s %d", t ? t : "", (int)rd32le(g_userProfile.state + UP_S_28C));
}

// The ratings of the newest ride, once per ride.
static void gm_rate(void) {
	if (s_gm.rated || !s_gm.haveSpec)
		return;
	ri_ratings(s_gm.cti, s_gm.spec, &s_gm.rating[0], &s_gm.rating[1], &s_gm.rating[2]);
	s_gm.rated = true;
	ulog("GarageMain: %s -- acceleration %.3f, top speed %.3f, handling %.3f, reputation %.3f",
	     (const char*)s_gm.cti, (double)s_gm.rating[0], (double)s_gm.rating[1], (double)s_gm.rating[2],
	     (double)s_gm.rep);
}

// UpdateCarStatisticsBars 0x800bd730. (DAT_80341308, the two-ride compare that rates another
// RideInfo for the bars, is 0 outside the parts browser's preview, so the bars and the markers
// rate the same ride.)
static void gm_update_stats_bars(void) {
	gm_print_style();
	if (s_gm.statsHidden == 0 && s_gm.ride) {
		gm_show_stats();
		if (!s_gm.haveSpec && !s_gm.loggedPreset) {
			s_gm.loggedPreset = true;
			ulog("GarageMain: the ratings of a preset car (its PhysicsUpgradeSpecification) -- not yet");
		}
		gm_rate();
		if (s_gm.rated)
			for (int k = 0; k < 3; k++)
				gm_bar_scale(&s_gm.bar[k], s_gm.rating[k]);
		for (int k = 0; k < 3; k++) {
			if (s_gm.noHypo == 0 && s_gm.rated)
				gm_bar_hypo(&s_gm.bar[k], s_gm.rating[k]);
			else if (s_gm.noHypo != 0)
				gm_bar_no_hypo(&s_gm.bar[k]);
		}
	} else
		gm_hide_stats();
}

// DisplayReputation 0x800be4a0 (constants 0x80274760..80): five stars and their "X" strings, then
// a ten-segment meter for the part-filled star. A star under 1 is dim at 0.75; from 1 to 2 (the
// star being earned) lit, its string lit, at 0.9; 2 and up lit at 0.75 with the string dim. The
// meter lights a segment while what is left of the part star is at least 0.15, 0.1 a segment.
static void gm_display_reputation(void) {
	if (s_gm.statsHidden != 0)
		return;
	const u32 lit = GM_REP_LIT;
	float rep = s_gm.rep, fill = 0.0f;
	for (int k = 0; k < 5; k++) {
		const int star = fe_find_object(0x58B092EFu + (u32)k);
		const int str = fe_find_object(0x775ADF8Eu + (u32)k);
		u32 strColor;
		float a, scale;
		if (rep < 1.0f) {
			a = 0.0f;
			if (0.0f < rep)
				fill = rep;
			strColor = GM_REP_DIM;
			scale = 0.75f;
		} else {
			strColor = lit;
			a = 255.0f;
			scale = 0.8999999761581421f;
			if (2.0f <= rep) {
				strColor = GM_REP_DIM;
				scale = 0.75f;
			}
		}
		const u32 starColor = a == 0.0f ? GM_REP_DIM : lit;
		rep = rep - 1.0f;
		gm_set_color(star, starColor);
		gm_set_color(str, strColor);
		gm_set_scale(star, scale);
		gm_set_scale(str, scale);
	}
	for (int k = 0; k < 10; k++) {
		gm_set_color(fe_find_object(0x3FC13FBEu + (u32)k), 0.15f <= fill ? lit : GM_REP_DIM);
		fill = fill - 0.1f;
	}
}

// PORT (the user, 2026-11-23): the cash line moves from the top right corner into the stats
// panel's bottom row, on PlayerName_P1's line at the row's left edge (under ACCELERATION), in the
// name's type size -- the row reads Bank, name, style. Once per push, from the laid-out positions.
static s32 career_money(void);
static const char* lang_text(u32 hash);
#define GM_CASH_LEFT 282.0f  // canvas units left of PlayerName_P1 (the ACCELERATION label's left)

static void gm_place_cash(void) {
	if (s_gm.cashPlaced)
		return;
	layout_screen();
	const int c = fe_find_object(GM_CASH), n = fe_find_object(fe_hash_upper("PlayerName_P1"));
	if (c < 0 || n < 0)
		return;
	const Placed* pc = &g_placed[c];
	const Placed* pn = &g_placed[n];
	if (pc->sx == 0.0f || pc->sy == 0.0f)
		return;
	float* d = g_fes.obj[c].data;
	d[FES_POS] += (pn->x - GM_CASH_LEFT - pc->x) / pc->sx;
	d[FES_POS + 1] += (pn->y - pc->y) / pc->sy;
	const float* nd = g_fes.obj[n].data;
	d[FES_SIZE] = nd[FES_SIZE] * pn->sx / pc->sx;
	d[FES_SIZE + 1] = nd[FES_SIZE + 1] * pn->sy / pc->sy;
	s_gm.cashPlaced = true;
	ulog("GarageMain: the cash line moved to the stats row (%.0f, %.0f), size x%.2f (PORT)",
	     (double)(pn->x - GM_CASH_LEFT), (double)pn->y, (double)d[FES_SIZE + 1]);
}

// HandleTick 0x800bdadc, its package side: the reputation of the newest ride, the cash line, the
// player name, then the bars and the stars.
static void gm_tick(void) {
	if (g_majorMode == 1) {
		// FECareerManager::GetTotalMoneyAvailable in 0x0013C45E's "%s" (as UndergroundMenuScreen's).
		char money[16];
		snprintf(money, sizeof money, "%d", (int)career_money());
		fe_printf(GM_CASH, lang_text(0x0013C45Eu), money);
		gm_place_cash();
	} else {
		fe_printf(GM_CASH, "%s", "");
		fe_set_visible(GM_CREDZ, false);
	}
	gm_print_player();
	gm_update_stats_bars();
	gm_display_reputation();
}

// NotificationMessage 0x800bf05c (PC 0x4b1dd0).
static void gm_message(u32 msg) {
	switch (msg) {
	case GM_MSG_HIDE_PKG: // HandleHidePackage: the rendering cars' +0x984 (the backdrop's car
	case GM_MSG_SHOW_PKG: // stays drawn here: nothing in the port's screens hides it)
		s_gm.pkgHidden = msg == GM_MSG_HIDE_PKG;
		break;
	case GM_MSG_HYPO_ON:
		s_gm.noHypo = 0;
		break;
	case GM_MSG_HYPO_OFF:
		s_gm.noHypo = 1;
		break;
	case GM_MSG_HIDE_STATS:
		s_gm.statsHidden = 1;
		gm_hide_stats();
		break;
	case GM_MSG_SHOW_STATS:
		s_gm.statsHidden = 0;
		gm_show_stats();
		break;
	case GM_MSG_LOGO_ON:
	case GM_MSG_LOGO_OFF:
		s_gm.logoHidden = msg == GM_MSG_LOGO_OFF;
		gm_update_logo();
		break;
	case 0xC98356BAu: // the tick
		gm_tick();
		break;
	default:
		break;
	}
}

// FEngSendMessageToPackage(msg, "GarageMain.fng"), from any screen.
static void gm_send(u32 msg) {
	if (!s_gm.pushed)
		return;
	const int was = g_layer;
	g_layer = GM_LAYER;
	gm_message(msg);
	g_layer = was;
}

// GarageCarLoader::LoadRideInfo's ride, as GetNewestRideInfo gives it from then on: its parts,
// and the car config's car type and spec when it came from one (NULL for a preset car).
static void gm_set_ride(const CarPart* const parts[CP_NUM_SLOTS], const u8* cti, const u8* spec) {
	s_gm.ride = true;
	memcpy(s_gm.parts, parts, sizeof s_gm.parts);
	s_gm.cti = cti;
	s_gm.haveSpec = cti && spec;
	if (s_gm.haveSpec)
		memcpy(s_gm.spec, spec, RI_SPEC_SIZE);
	s_gm.rated = false;
	s_gm.rep = ri_reputation(s_gm.parts); // CalculateRideReputationPoints(GetNewestRideInfo)
}

// SetCarType 0x800be7c8 (CarViewer::HackSetCarType): SecondaryCarLogo's texture is
// bStringHash(the car's name, bStringHash("SECONDARY_LOGO_")).
static void gm_set_car_type(const u8* cti) {
	if (!s_gm.pushed || !cti)
		return;
	const int was = g_layer;
	g_layer = GM_LAYER;
	const int o = fe_find_object(GM_LOGO);
	if (o >= 0)
		g_texSet[o] = cp_hash_seeded((const char*)cti, cp_hash("SECONDARY_LOGO_"));
	g_layer = was;
}

// FEngPushGarageMainPackage when it is not pushed, and the GarageMainScreen ctor's package side.
static void gm_push(void) {
	if (s_gm.pushed)
		return;
	const int was = g_layer;
	g_layer = GM_LAYER;
	if (load_screen("GarageMain.fng")) {
		s_gm.pushed = true;
		s_gm.cashPlaced = false;
		s_gm.pkgHidden = 0;
		s_gm.statsHidden = 1;
		s_gm.noHypo = 1;
		s_gm.logoHidden = 1;
		// CarName_P1 (FEngSetLanguageHash CAR_NAME_<car>) is not in the PC package.
		gm_print_player();
		gm_print_style();
		gm_bar_init(&s_gm.bar[0], 0xCD20936Bu, 0x19598EF7u); // ACCEL_BAR_P1
		gm_bar_init(&s_gm.bar[1], 0xC34FD0D6u, 0xE3507743u); // TOP_SPEED_BAR_P1
		gm_bar_init(&s_gm.bar[2], 0x0D178B58u, 0x595086E4u); // HANDLING_BAR_P1
		gm_hide_stats();
		gm_update_logo();
		gm_tick();
		ulog("GarageMain.fng pushed (FEngPushGarageMainPackage): bars %d %d %d", s_gm.bar[0].obj,
		     s_gm.bar[1].obj, s_gm.bar[2].obj);
	}
	g_layer = was;
}

// (IntroFMVScreen's ctor pops it again: the port's boot flow only reaches LS_IntroFMV.fng before
// the main menu, so there is nothing pushed to pop.)

// GarageMain.fng on the top screen, after the backdrop: its scripts tick, its game messages go to
// NotificationMessage, then the tick message (0xC98356BA) and the draw.
static void gm_draw(void) {
	if (!s_gm.pushed)
		return;
	const int was = g_layer;
	g_layer = GM_LAYER;
	fe_tick();
	u32 m;
	int from;
	while (fes_pop_game_message(&g_fes, &m, &from))
		gm_message(m);
	gm_message(0xC98356BAu);
	// The backdrop's depth buffer is still bound: the package draws over it whatever its depth.
	C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
	const float scale = g_canvasScale, left = g_canvasLeft, top = g_canvasTop;
	g_canvasScale = TOP_H / CANVAS_H;
	g_canvasLeft = (TOP_W - CANVAS_W * g_canvasScale) * 0.5f;
	g_canvasTop = 0.0f;
	draw_screen();
	g_canvasScale = scale;
	g_canvasLeft = left;
	g_canvasTop = top;
	g_layer = was;
}

// The top screen behind the front-end screens: retail's 3D backdrop (miniworld.c, #93), up from
// the first screen after the splash as on the PC, or the load status without its files; then
// GarageMain.fng over it once a screen has pushed it.
static u64 s_backdropTick;
static C3D_RenderTarget* s_topTarget;  // the top screen's (miniworld_draw binds it again)
// PORT (#81, stereoscopic 3D): the right eye's top screen. Races only (the front end, its
// loading screens and movies stay 2-D); linked to GFX_RIGHT while s_stereo.
static C3D_RenderTarget* s_topRight;
static bool s_stereo;

// The interocular distance for the slider (0: one view), in metres of the race world.
#define STEREO_IOD_MAX 0.3f

static void stereo_set(bool on) {
	if (!s_topRight || on == s_stereo)
		return;
	s_stereo = on;
	if (on)
		C3D_RenderTargetSetOutput(s_topRight, GFX_TOP, GFX_RIGHT,
		GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) |
		GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8) |
		GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO));
	else
		C3D_RenderTargetDetachOutput(s_topRight);
	topres_set_stereo(on);  // gfxSet3D, after leaving the 800 x 240 mode (topres.h)
	ulog("Stereo3D: %s", on ? "on" : "off");
}
static C3D_RenderTarget* s_botTarget;  // the bottom screen's (citro2d's)
static void draw_backdrop(void) {
	const u64 now = osGetTime();
	float dt = s_backdropTick ? (float)(now - s_backdropTick) / 1000.0f : 0.0f;
	s_backdropTick = now;
	if (dt > 0.1f)
		dt = 0.1f; // a stall (SD, applet, a movie in between) is not road travelled
	// Every screen that draws the backdrop has just called hidScanInput.
	circlePosition cs;
	hidCstickRead(&cs);
	miniworld_input(hidKeysHeld(), cs.dx, cs.dy);
	miniworld_update(dt);
	// #75: EAXFrontEnd's garage car sounds (miniworld's drive on / off play the rest).
	ugengine_fe(g_gameDir, s_gm.pushed && s_gm.ride && miniworld_ready() ? s_gm.cti : NULL, dt);
	if (miniworld_ready()) {
		miniworld_draw(s_topTarget);
		C2D_Prepare();
		C2D_SceneBegin(s_topTarget);
	} else
		draw_status();
	gm_draw();
}

// ---- Chyron: the EA Trax pop-up (Chyron.fng, GLOBALB; TASKS.md EA Trax) --------------------
// Retail: MonitorChyron 0x800e7340 (cFEng::Service, every frame) takes GetNewSongInfo 0x80131050
// (the Songs record StartStream's UpdateSongInfo left when a song started) and SummonChyron
// 0x800e72c4 pushes GetChyronPackageName 0x800e7260's package (Chyron.fng; the sponsor ones only
// with a sponsored stereo, DAT_8031d094) if it is not up, then Chyron::Start 0x800e7130:
// FEngPrintf TrackTitle (0xF5387816) the title, ArtistName (0x11DB9E17) the artist, AlbumTitle
// (0x48097852) the album, and ChyronGroup's "Show" script -- on the GameCube not before the first
// one has shown (bDidFirstStartDelay, r13 - 0x735c) while LS_Splash.fng is up. PORT (the user,
// 2026-11-23: it shows "the second the title screen shows up, before input is accepted", as on
// the PC, whose splash is LS_Splash_PC.fng): no such wait. NotificationMessage
// 0x800e7020 on each tick: past 5.2 s ("Hide" script on ChyronGroup, Hide 0x800e7228), past 6.2 s
// the package pops. PORT (the user, 2026-11-23): on the top screen, its own layer (CHY_LAYER)
// drawn over every screen's frame (frame_end) at the bottom left; where GarageMain.fng's stats
// and reputation bar fill the top screen's bottom, at the top left instead.
static struct {
	bool up;          // Chyron.fng pushed
	bool hidden;      // +0x40: Hide played
	bool shownOnce;   // bDidFirstStartDelay
	u64 t0;           // +0x3c: when Show started
	int song;         // the last song summoned (for the DebugChyronEvery test hook)
	bool haveSong;
} s_chy;

#define CHY_HIDE_S 5.2f  // DAT_80278ea4
#define CHY_POP_S  6.2f  // DAT_80278ea8

static void chy_close(void) {
	if (!s_chy.up)
		return;
	const int was = g_layer;
	g_layer = CHY_LAYER;
	free(g_screen);
	g_screen = NULL;
	g_layer = was;
	s_chy.up = false;
}

// PORT (the user, 2026-11-24: "Smashing the Gas (Get Faster)" ran past the bar): Chyron.fng's
// backing (group 0x9A04E142: the three 276.8-wide strips 0x8AC53617 / 0xE2A5C626 / 0x8AC53638 and
// the end cap group 0xE196) is a fixed width, and on the 3DS's smaller text a long title or artist
// overruns it. The strips grow to the right and the end cap moves with them by however far the
// widest line runs past the bar's right end (less an 8-unit margin), from the package's own
// widths kept when it was pushed. Canvas units; the lines are left-aligned in ChyronGroup.
static struct { int strip[3], cap; float x[3], w[3], capX; bool ok; } s_chyFit;

static void chy_fit_init(void) {
	static const u32 k_strip[3] = { 0x8AC53617u, 0xE2A5C626u, 0x8AC53638u };
	s_chyFit.ok = true;
	for (int k = 0; k < 3; k++) {
		const int o = s_chyFit.strip[k] = fe_find_object(k_strip[k]);
		if (o < 0) {
			s_chyFit.ok = false;
			return;
		}
		s_chyFit.x[k] = g_fes.obj[o].data[FES_POS];
		s_chyFit.w[k] = g_fes.obj[o].data[FES_SIZE];
	}
	s_chyFit.cap = fe_find_object(0x0000E196u);
	s_chyFit.capX = s_chyFit.cap >= 0 ? g_fes.obj[s_chyFit.cap].data[FES_POS] : 0.0f;
}

static void chy_fit(void) {
	if (!s_chyFit.ok)
		return;
	const int back = fe_find_object(0x9A04E142u);
	if (back < 0)
		return;
	static const u32 k_lines[3] = { 0xF5387816u, 0x11DB9E17u, 0x48097852u };
	float right = 0.0f;  // the widest line's right end, in ChyronGroup's frame
	for (int k = 0; k < 3; k++) {
		const int o = fe_find_object(k_lines[k]);
		if (o < 0)
			continue;
		const FngWidget* w = &g_screen->widgets[o];
		const char* t = widget_text(w);
		const FfnFont* f = widget_font(w);
		if (!t || !t[0] || !f)
			continue;
		const float size = w->hasSize ? g_fes.obj[o].data[FES_SIZE + 1] : 1.0f;
		const float r = g_fes.obj[o].data[FES_POS] + str_width(f, t) * size;
		if (r > right)
			right = r;
	}
	const float barRight = g_fes.obj[back].data[FES_POS] + s_chyFit.x[1] + s_chyFit.w[1] * 0.5f;
	float extra = right + 8.0f - barRight;
	if (extra < 0.0f)
		extra = 0.0f;
	for (int k = 0; k < 3; k++) {
		float* d = g_fes.obj[s_chyFit.strip[k]].data;
		d[FES_SIZE] = s_chyFit.w[k] + extra;
		d[FES_POS] = s_chyFit.x[k] + extra * 0.5f;
	}
	if (s_chyFit.cap >= 0)
		g_fes.obj[s_chyFit.cap].data[FES_POS] = s_chyFit.capX + extra;
	if (extra > 0.0f)
		ulog("Chyron: bar %.0f units longer for the title", (double)extra);
}

static void chy_summon(int song) {
	s_chy.song = song;
	s_chy.haveSong = true;
	const int was = g_layer;
	g_layer = CHY_LAYER;
	if (!s_chy.up) {
		g_retailVis = true;
		if (!load_screen("Chyron.fng")) {
			g_layer = was;
			return;
		}
		s_chy.up = true;
		chy_fit_init();
	}
	fe_printf(0xF5387816u, "%s", femusic_title(song));
	fe_printf(0x11DB9E17u, "%s", femusic_artist(song));
	fe_printf(0x48097852u, "%s", femusic_album(song));
	chy_fit();
	fes_set_script(&g_fes, fe_find_object(fe_hash_upper("ChyronGroup")), fe_hash_upper("Show"), true);
	g_layer = was;
	s_chy.shownOnce = true;
	s_chy.hidden = false;
	s_chy.t0 = osGetTime();
	ulog("Chyron: %s - %s (%s)", femusic_artist(song), femusic_title(song), femusic_album(song));
}

// MonitorChyron and the package's tick: once a frame (sound_tick).
static void chy_service(void) {
	int song = femusic_take_new_song();
	// The test hook: the last song's chyron again every N s.
	static u64 lastDbg;
	if (song < 0 && g_dbgChyronEvery > 0 && s_chy.haveSong && !s_chy.up &&
	    osGetTime() - lastDbg >= (u64)g_dbgChyronEvery * 1000u)
		song = s_chy.song;
	if (song >= 0 && g_dbgChyronSong >= 0)
		song = g_dbgChyronSong;  // the DebugChyronSong test hook
	if (song >= 0) {
		chy_summon(song);
		lastDbg = osGetTime();
	}
	if (!s_chy.up)
		return;
	const float t = (float)(osGetTime() - s_chy.t0) / 1000.0f;
	if (t > CHY_HIDE_S && !s_chy.hidden) {
		const int was = g_layer;
		g_layer = CHY_LAYER;
		fes_set_script(&g_fes, fe_find_object(fe_hash_upper("ChyronGroup")), fe_hash_upper("Hide"), true);
		g_layer = was;
		s_chy.hidden = true;
	} else if (t > CHY_POP_S && s_chy.hidden) {
		chy_close();
	}
}

// Over the frame's top screen, last (frame_end).
static void chy_draw(void) {
	if (!s_chy.up)
		return;
	const int was = g_layer;
	g_layer = CHY_LAYER;
	fe_tick();
	C2D_Prepare();
	const float scale = g_canvasScale, left = g_canvasLeft, top = g_canvasTop, minPx = g_minTextPx;
	g_canvasScale = TOP_H / CANVAS_H;
	g_canvasLeft = CHY_LEFT;
	g_canvasTop = s_gm.pushed && s_gm.statsHidden == 0 ? CHY_TOP_HIGH : 0.0f;
	g_minTextPx = 0.0f;
	for (int eye = 0; eye < (s_stereo ? 2 : 1); eye++) {
		C2D_SceneBegin(eye ? s_topRight : s_topTarget);
		C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
		draw_screen();
	}
	g_canvasScale = scale;
	g_canvasLeft = left;
	g_canvasTop = top;
	g_minTextPx = minPx;
	g_layer = was;
}

static void ol_pump(void);  // the online room's link (#96b), below
#define OL_PKG_CREATE "OL:CREATE"   // PORT (#96b): the Quick Race options' accept in major mode 8

// Every screen's C3D_FrameEnd: the chyron over it first.
// #30: gpuwatch (NFSU2-3DS's hang watchdog) gets a heartbeat here and names the lists queued.
static void frame_end(void) {
	ol_pump();  // PORT (#96b): a room's link and lobby, whatever screen is up
	chy_draw();
	gpuwatch_stage("C3D_FrameEnd");
	C3D_FrameEnd(0);
	gpuwatch_mark_queue();
	gpuwatch_frame();
	gpuwatch_stage("frame update");
	modfs_report(mlog);  // "mods: <file> read from <mod>", once a file
}

static void frame_begin(C3D_RenderTarget* top, C3D_RenderTarget* bot) {
	sound_tick();
	C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
	C2D_TargetClear(top, C2D_Color32(0, 0, 0, 255));
	C2D_TargetClear(bot, C2D_Color32(0, 0, 0, 255));
	C2D_SceneBegin(top);
}

// Returns false when the app is closing.
static bool run_movie_screen(const MovieScreen* m, C3D_RenderTarget* top, C3D_RenderTarget* bot) {
	char path[300];
	game_path(path, sizeof(path), m->file);
	MadPlayer mp;
	femusic_stop(); // MovieStart (0x801bba38) -> StopFEMusic
	if (!madplay_open(&mp, path, m->cropTop, m->cropBottom)) {
		ulog("%s: %s cannot play -- next screen", m->screen, m->file);
		femusic_start();
		return true;
	}
	ulog("%s: playing %s", m->screen, m->file);
	bool alive = false;
	while ((alive = aptMainLoop())) {
		hidScanInput();
		const u32 down = hidKeysDown();
		if (m->back && (down & KEY_B)) {
			ulog("%s: back -- next screen", m->screen);
			break;
		}
		if (m->skippable && (down & (KEY_A | KEY_START)) && m->leadIn && mp.curFrame < (int)m->leadIn) {
			ulog("%s: %s at frame %d -- on to the lead-in, frame %lu (PORT)", m->screen,
				(down & KEY_A) ? "PAD_ACCEPT" : "PAD_START", mp.curFrame, (unsigned long)m->leadIn);
			madplay_close(&mp);
			if (!madplay_open_at(&mp, path, m->cropTop, m->cropBottom, m->leadIn)) {
				ulog("%s: %s cannot play from frame %lu -- next screen", m->screen, m->file,
					(unsigned long)m->leadIn);
				femusic_start();
				return true;
			}
			continue;
		}
		if (m->skippable && (down & (KEY_A | KEY_START))) {
			ulog("%s: %s -- next screen%s", m->screen, (down & KEY_A) ? "PAD_ACCEPT" : "PAD_START",
				m == &k_movieScreens[0] ? " (PORT: retail's logo cannot be skipped)" : "");
			break;
		}
		if (!madplay_update(&mp)) {
			ulog("%s: movie finished -- next screen", m->screen);
			break;
		}
		frame_begin(top, bot);
		madplay_draw_fullscreen(&mp);
		C2D_SceneBegin(bot);
		draw_logo_bottom();
		C3D_FrameEnd(0);
		gpuwatch_mark_queue();
		gpuwatch_frame();
		gpuwatch_stage("movie");
	}
	madplay_close(&mp);
	femusic_start(); // RCMP_Manager::~RCMP_Manager (0x801bb48c) -> StartFEMusic
	return alive;
}

// SplashScreen::NotificationMessage (0x800ed974): PAD_ACCEPT or PAD_START plays front-end sound 7
// and goes to the next screen; with no input for 30 seconds (system ticks x 0.00025 > 30.0, from
// the screen's creation) MoveToBootFlowScreen (0x800ecdf8) goes back to LS_IntroFMV.fng, retail's
// attract loop. Returns 1 for next, 2 for the attract loop, 0 when the app is closing.
static int run_splash(C3D_RenderTarget* top, C3D_RenderTarget* bot) {
	if (!load_screen("LS_Splash_PC.fng"))
		return 1;
	// SplashScreen ctor. The package is the PC one, so this is the PC build's (Speed.exe 0x4df1e0);
	// the GC's (Speed.elf 0x800ed7a0) makes the same calls on its own package's objects.
	//   - hides 0x43D41F73 and 0xC4DF3FF2 (not in LS_Splash_PC: nothing happens);
	//   - shows mouse_click ("Press enter to continue") and mouse_button;
	//   - registers mouse_button with the PC mouse handler (0x4f5f80 / 0x4f5ed0): PORT, no mouse;
	//   - FEngPrintf's VERSION_DATA (0x00E8A57E) with the version string (0x449f20:
	//     "%d.%d.%d" of 1, 4 and a patch number at 0x734994 that nothing writes, so "1.4.0"). The
	//     package's own text is a placeholder, which is why the line read short;
	//   - hides LicenseBlurb (FEHashUpper("LicenseBlurb")): its "Licensed by Some Company" is a
	//     placeholder that no retail build shows;
	//   - sets start_click's language string to 0xEEEB248E (not in LS_Splash_PC: nothing happens).
	fe_set_visible(0x43D41F73u, false);
	fe_set_visible(0xC4DF3FF2u, false);
	fe_set_visible(0x13CF446Du, true);
	fe_set_visible(0x8C0BD743u, true);
	// PORT (the user, 2026-11-23: "version no. should always match the CIA version"): the CIA's
	// version (Makefile APP_VERSION_*, makerom -ver) instead of the PC build's 1.4.0.
	fe_printf(0x00E8A57Eu, "%d.%d.%d", APP_VERSION_MAJOR, APP_VERSION_MINOR, APP_VERSION_MICRO);
	fe_set_visible(fe_hash_upper("LicenseBlurb"), false);
	layout_screen();
	g_optionCount = 0;
	ulog("LS_Splash_PC: %d drawn widgets, version %s, LicenseBlurb %s", g_orderCount,
		g_textSetCount ? g_textSet[0].text : "(no VERSION_DATA)",
		fe_find_object(fe_hash_upper("LicenseBlurb")) >= 0 ? "hidden" : "not found");
	const u64 start = osGetTime();
	int r = 0;
	// The pads count only once "Press enter to continue" (mouse_click) has faded in: its
	// "appear" script (4.8 s, after Init and hide) sends FEngine 0x5D4CE32D (pads off) at 0 ms
	// and 0x59BED120 (pads on) at its end (fes_pad_input). The user noticed (2026-11-13).
	bool padsWere = true;
	while (aptMainLoop()) {
		hidScanInput();
		const u32 down = fe_keys_down();
		if (fes_pad_input() != padsWere) {
			padsWere = fes_pad_input();
			ulog("LS_Splash_PC: pad input %s after %llu ms", padsWere ? "on -- A/START now accepted" : "off",
				(unsigned long long)(osGetTime() - start));
		}
		if (down & (KEY_A | KEY_START)) {
			ulog("LS_Splash_PC: %s; front-end sound 7 (FE_SOUND_MENU_START)",
				(down & KEY_A) ? "PAD_ACCEPT" : "PAD_START");
			fesound_event(FE_SOUND_MENU_START);
			r = 1;
			break;
		}
		if (osGetTime() - start > 30000) {
			ulog("LS_Splash_PC: 30 s without input -- back to LS_IntroFMV.fng");
			r = 2;
			break;
		}
		fe_tick();
		u32 gm;
		int gs;
		while (fes_pop_game_message(&g_fes, &gm, &gs))
			; // SplashScreen::NotificationMessage only acts on the pad messages above
		frame_begin(top, bot);
		// PORT: the splash fills the top screen's width (640 canvas units to 400 pixels), centred
		// on what it draws -- canvas y about -170 (the version line) to 150 (the copyright) -- so the
		// background and the copyright are as large as the screen allows; the 480-unit canvas
		// would need 300 lines, and above and below that span it is empty. At that scale the
		// version line (size 0.5) would still be 5 pixels high, too small for its "1" and "." to
		// show, so strings here are drawn with digits at least 8 pixels high (about the copyright
		// line's size).
		g_canvasScale = TOP_W / CANVAS_W;
		g_canvasLeft = 0.0f;
		g_canvasTop = TOP_H * 0.5f - (-10.0f + CANVAS_H * 0.5f) * g_canvasScale;
		g_minTextPx = 8.0f;
		draw_screen();
		g_canvasScale = CANVAS_SCALE;
		g_canvasTop = g_minTextPx = 0.0f;
		C2D_SceneBegin(bot);
		draw_logo_bottom();
		frame_end();
	}
	return r;
}

// ---- profile create/load (#51) ------------------------------------------------------------------
// PCUserProfileScreen on MU_UG_NEwOrLoad_PC2.fng, the PC build's boot-flow profile screen (the
// user, 2026-11-12: the PC screen, with a PC save import later). Speed.exe has no symbols: create
// 0x4176a0 (malloc 0x28c; its unwind names it "PCUserProfileScreen"), ctor 0x417700, vtable
// 0x6cbc18, NotificationMessage 0x4183b0. The field offsets below are the screen object's.
//
// The package: a NewProfile string (0x38FC835A, the text entry, over the TEXT_ENTRY1 box) above a
// five-slot FEScrollList (+0x26c; slots Player_DATA_01..05 with their menubar1..5 buttons, built
// by 0x417e70), the Description blurb, and the mouse_over_U/D arrows. The list is Profiles.usr
// (pcprofile.c), most recently used first.
//
// PORT: the PC types the name into NewProfile with its own key handler (0x41f4d0 / 0x41f240: 12
// characters, a '|' cursor); here it is the 3DS keyboard applet, which also shows retail's two
// refusals (GenericOKDialog.fng in 0x4183b0) and stays up for another name. The PC mouse
// (0x418ac0 and the package's click responses) is the touch screen. Profile delete (message
// 0x1234DDD0, a GenericDialog.fng yes/no) is not yet (#92).

// PORT: the PC mouse on MU_Main, on the touch screen. A tap on an option's text (its box from
// text_rect, MAIN_TOUCH_PAD pixels more each way) makes it the current button and accepts it, as a
// click does: the same as the profile screen's taps. The option index, or -1.
#define MAIN_TOUCH_PAD 4.0f
static int main_menu_touched(const touchPosition* t) {
	for (int k = 0; k < g_optionCount; k++) {
		float r[4];
		if (text_rect(g_options[k], r) && t->px >= r[0] - MAIN_TOUCH_PAD &&
				t->px <= r[2] + MAIN_TOUCH_PAD && t->py >= r[1] - MAIN_TOUCH_PAD &&
				t->py <= r[3] + MAIN_TOUCH_PAD)
			return k;
	}
	return -1;
}

// The options' boxes, for the log (tools/run_azahar_test_input.ps1 taps them).
static void main_menu_log_targets(void) {
	char b[400];
	int n = 0;
	for (int k = 0; k < g_optionCount && n < (int)sizeof(b) - 32; k++) {
		float r[4];
		if (text_rect(g_options[k], r))
			n += snprintf(b + n, sizeof(b) - n, " opt%d=%d,%d,%d,%d", k + 1, (int)r[0], (int)r[1],
				(int)r[2], (int)r[3]);
		else
			n += snprintf(b + n, sizeof(b) - n, " opt%d=hidden", k + 1);
	}
	ulog("MU_Main: touch targets (x0,y0,x1,y1 px):%s", b);
}

// ---- GenericDialog.fng (#92) -------------------------------------------------------------------
// ConfirmDialog (UG1 Speed.elf PostProduce 0x800eb4a0, NotificationMessage 0x800eb5b0) on the
// PC's DialogConfig (Speed.exe 0x418c00 fills it, 0x4dc6e0 pushes GenericDialog.fng from GLOBALB):
//   text (to object 0x1E2640FA, or a formatted override: SetBlurbOverride 0x800eb408),
//   button 1 label + message (object 0xB8A7C6CC), button 2 label + message (0xB8A7C6CD),
//   the back message, the current button.
// INIT's 0x35F8620B: the current button to "Highlight", the other to "UnHighlight". A click on a
// button (0x0C407210) pops the dialog and sends that button's message to the screen below, with
// front-end sound 5; back (0x911AB364) does the same with the back message and sound 6, when
// there is one. PORT: the pad and touch stand in for FEng's button navigation and the mouse: the
// D-pad moves between the two buttons, A clicks the current one, B is back, a tap clicks one.
//
// GenericOKDialog.fng (also GLOBALB's) is OKDialog (UG1 Speed.elf PostProduce 0x800eba70,
// NotificationMessage 0x800ebb2c), pushed on the PC by 0x4dcbe0 with {text, label, message, back}:
// the text to 0x1E2640FA, the label to its one button 0xB8A7C6CC, which is current. INIT's
// 0x35F8620B lights it; its click pops the dialog and sends the message with sound 5; back always
// pops, sends the back message (unchecked) with sound 6. Both dialogs also send 0x7F6C5142 to the
// package below, which the profile screen (0x4183b0) has no arm for, so it is not sent here.
#define DLG_TEXT    0x1E2640FAu
#define DLG_BUTTON1 0xB8A7C6CCu
#define DLG_BUTTON2 0xB8A7C6CDu
#define FE_MSG_INIT_DONE 0x35F8620Bu
typedef struct {
	u32 text, label1, msg1, label2, msg2, back, current;
} DialogConfig;
// The dialog's layer: 1 over a front-end screen, IGD_LAYER over the race's pause menu.
static int g_dlgLayer = 1;
static struct {
	bool open;
	DialogConfig cfg;
	int button[2], cur;
	bool logged;
	bool ok; // GenericOKDialog.fng: one button, back always pops
	const char* pkg;
	// HELP_Generic.fng's InfoDialog (help_dialog_open): its pages, the current one, its messages.
	bool help;
	u32 pages[9];
	int pageCount, page, helpButton;
	u32 msgDone, msgBack;
} g_dlg;

// The string a button shows: the object itself, or (when the named object is a group) the
// first string inside it. PORT: retail sets the label on the named object (FEngSetLanguageHash).
static int dlg_label(int k) {
	const int b = g_dlg.button[k];
	if (b < 0 || g_screen->widgets[b].type == FNG_TYPE_STRING)
		return b;
	for (int i = 0; i < g_screen->widgetCount; i++)
		for (int c = g_screen->widgets[i].parentIndex; c >= 0; c = g_screen->widgets[c].parentIndex)
			if (c == b && g_screen->widgets[i].type == FNG_TYPE_STRING)
				return i;
	return b;
}

static void dlg_highlight(void) {
	for (int k = 0; k < 2; k++)
		if (g_dlg.button[k] >= 0)
			fes_set_script(&g_fes, g_dlg.button[k], fe_hash_upper(k == g_dlg.cur ? "Highlight" : "UnHighlight"), true);
}

// Pushes `pkg` over the current screen. `blurb` (may be NULL) replaces the text hash.
static bool dialog_open(const char* pkg, const DialogConfig* cfg, const char* blurb) {
	g_layer = g_dlgLayer;
	const bool ok = load_screen(pkg);
	if (ok) {
		g_dlg.cfg = *cfg;
		g_dlg.pkg = pkg;
		const int t = fe_find_object(DLG_TEXT);
		if (blurb)
			fe_printf_at(t, "%s", blurb);
		else if (t >= 0)
			g_langSet[t] = cfg->text;
		g_dlg.button[0] = fe_find_object(DLG_BUTTON1);
		g_dlg.button[1] = fe_find_object(DLG_BUTTON2);
		for (int k = 0; k < 2; k++)
			if (dlg_label(k) >= 0)
				g_langSet[dlg_label(k)] = k ? cfg->label2 : cfg->label1;
		g_dlg.cur = cfg->current == DLG_BUTTON1 ? 0 : 1;
		if (g_dlg.button[g_dlg.cur] >= 0)
			fes_set_current_button(&g_fes, g_dlg.button[g_dlg.cur]);
		layout_screen();
	}
	g_layer = 0;
	g_dlg.open = ok;
	g_dlg.logged = false;
	g_dlg.ok = false;
	g_dlg.help = false;
	return ok;
}

// ---- HELP_Generic.fng (InfoDialog) ------------------------------------------------------------
// UG1 Speed.elf InfoDialog: OpenModalDialog 0x800ebd78 pushes the package one layer up with
// control mask 0 below; PostProduce 0x800ebe14 copies the 0x38-byte InfoDialogConfig to +0x4c:
//   +0 the title -> "message_blurb" 0x1E2640FA, +4.. up to 9 pages -> "TheText" 0x02DD6385,
//   +0x24 the page count, +0x28 the button label -> "button" 0x532BDF3B, +0x2c the message sent
//   when the last page is accepted, +0x30 the one sent on back from the first page, +0x34 a
//   printf flag (pages are strings, not hashes; no caller here sets it).
// NotificationMessage 0x800ebf1c: accept (0x406415E3) goes to the next page, or on the last one
// pops the dialog and sends +0x2c to the package below; back (0x911AB364) goes to the previous
// page, or on the first pops and sends +0x30. Both pops play front-end sound 6. Callers build
// {0x00169268 "Help", text, count 1, 0x639 "OK"} and play sound 13 (SUMMON_HELP) first, e.g.
// OptionsMenu 0x800e0110. PORT: A is accept, B is back, a tap on "OK" is accept.
#define HELP_TITLE  0x00169268u // "Help"
#define HELP_PAGE   0x02DD6385u // TheText
#define HELP_BUTTON 0x532BDF3Bu // button
#define HELP_OK     0x00000639u // "OK"

static void dialog_pop(void);

static void help_dialog_page(void) {
	g_layer = g_dlgLayer;
	const int t = fe_find_object(HELP_PAGE);
	if (t >= 0)
		g_langSet[t] = g_dlg.pages[g_dlg.page];
	layout_screen();
	g_layer = 0;
}

// OpenModalDialog with {HELP_TITLE, pages, count, HELP_OK, done, back}.
static bool help_dialog_open(const u32* pages, int count, u32 msgDone, u32 msgBack) {
	const DialogConfig cfg = { HELP_TITLE, 0, 0, 0, 0, 0, 0 };
	fesound_event(FE_SOUND_SUMMON_HELP);
	if (!dialog_open("HELP_Generic.fng", &cfg, NULL))
		return false;
	g_dlg.help = true;
	g_dlg.pageCount = count < 1 ? 1 : count > 9 ? 9 : count;
	for (int k = 0; k < g_dlg.pageCount; k++)
		g_dlg.pages[k] = pages[k];
	g_dlg.page = 0;
	g_dlg.msgDone = msgDone;
	g_dlg.msgBack = msgBack;
	g_layer = g_dlgLayer;
	g_dlg.helpButton = fe_find_object(HELP_BUTTON);
	if (g_dlg.helpButton >= 0)
		g_langSet[g_dlg.helpButton] = HELP_OK;
	g_layer = 0;
	help_dialog_page();
	ulog("InfoDialog: HELP_Generic.fng, %d page(s), page 1 0x%08lX", g_dlg.pageCount, (unsigned long)pages[0]);
	return true;
}

// MenuScreen +0x38, the help text BaseNotify 0x80105aa4 opens on the help message (0xC519BFC3)
// when it is not 0. The ctor (0x801058fc) takes it from ScreenConstructorData +0xc: the screen
// table's (UG1 Speed.elf .data 0x802bd2cc, 0x14 a row: package, create function, 2 words, help).
// The rows with a help text; PORT: a package the port loads as a "_PC" one keys its GC name.
static const struct { const char* pkg; u32 help; } k_screenHelp[] = {
	{ "Keyboard.fng", 0x29415738u }, { "MU_GarageVinylGroup.fng", 0xBF7A0765u },
	{ "MU_GarageVinylBrowser.fng", 0xA4B14399u }, { "MU_GaragePartsChooseVisual.fng", 0x109D7775u },
	{ "MU_GarageRimsBrandBrowser.fng", 0x9C1C6F88u }, { "MU_GarageRimsStyleBrowser.fng", 0x9D518EB2u },
	{ "MU_GarageRimsBrowser.fng", 0xBEF2C61Cu }, { "MU_GaragePartsCategoryVisual.fng", 0x48BA708Fu },
	{ "MU_GaragePerformanceCategory.fng", 0x90C50253u }, { "MU_GaragePerformanceTuner.fng", 0xAE857053u },
	{ "MU_GaragePerformanceBrand.fng", 0x7E953C5Fu }, { "MU_PerformanceStats.fng", 0x9D4BEAA6u },
	{ "MU_GaragePresets.fng", 0xEAB74299u }, { "MU_MapScreen.fng", 0x3812F8FFu },
	{ "MU_GaragePaintMod.fng", 0x184B6203u }, { "MU_MainMenuCarCustomize.fng", 0x2FC5116Du },
	{ "MU_QuickRaceModeSelect.fng", 0x6ABA5801u }, { "EA_TRAX_Jukebox.fng", 0xF28BC702u },
	{ "EA_TRAX_Jukebox_Alpine.fng", 0xF28BC702u }, { "EA_TRAX_Jukebox_Kenwood.fng", 0xF28BC702u },
	{ "EA_TRAX_Jukebox_Audiobahn.fng", 0xF28BC702u }, { "MU_OptionsHUD.fng", 0xAB7D7638u },
	{ "MU_ScreenPos.fng", 0x9546EE6Du }, { "MU_MultiplayerCarSelect.fng", 0x6FE1C0B3u },
	{ "MU_UG_ChooseCareerCar.fng", 0x355685EEu }, { "MU_UG_TradeCareerCar.fng", 0x355685EEu },
	{ "MU_UG_MagazineScreen.fng", 0x1E3BBE86u }, { "MU_UG_MapScreen.fng", 0x3812F8FFu },
	{ "MU_UG_RankScreen.fng", 0x521C3FA4u }, { "MU_UG_StatsScreen.fng", 0x188BF576u },
	{ "MU_UG_UndergroundMenu.fng", 0x294A7808u }, { "MU_GarageDecals_Zone.fng", 0xC32B869Bu },
	{ "MU_GarageDecals_Size.fng", 0x1A88477Du }, { "MU_GarageDecals_Slot.fng", 0xC327A361u },
	{ "MU_GarageDecals_Brand.fng", 0x26EB7D26u }, { "MU_GarageAccessoriesCategory.fng", 0x3F8CAFDBu },
	{ "PerformanceSummary.fng", 0x9D4BEAA6u }, { "MU_GarageVinylLayerV2.fng", 0xBFCB57F5u },
	{ "MU_GarageVinylType.fng", 0x3C22373Au }, { "MU_OptionsSelector.fng", 0x9323F107u },
	{ "MU_Main.fng", 0xD6DFCF20u }, { "ColorPicker.fng", 0x7A2260ECu },
	{ "MU_OptionsController.fng", 0x2CC20582u }, { "MU_UG_NewOrLoad.fng", 0xB3BD4416u },
};

// BaseNotify's help: the InfoDialog with `pkg`'s table text; false (nothing opens) for none.
static bool screen_help(const char* pkg) {
	for (size_t k = 0; k < sizeof k_screenHelp / sizeof k_screenHelp[0]; k++)
		if (!strcasecmp(k_screenHelp[k].pkg, pkg)) {
			ulog("%s: help 0x%08lX", pkg, (unsigned long)k_screenHelp[k].help);
			return help_dialog_open(&k_screenHelp[k].help, 1, 0, 0);
		}
	ulog("%s: no help text (screen table)", pkg);
	return false;
}

// The InfoDialog's NotificationMessage for `down`; the message for the package below, 0 for none.
static u32 help_dialog_input(u32 down) {
	bool accept = (down & KEY_A) != 0;
	if ((down & KEY_TOUCH) && g_dlg.helpButton >= 0) {
		touchPosition tp;
		hidTouchRead(&tp);
		float r[4];
		g_layer = g_dlgLayer;
		const bool has = text_rect(g_dlg.helpButton, r);
		g_layer = 0;
		if (has && tp.px >= r[0] - MAIN_TOUCH_PAD && tp.px <= r[2] + MAIN_TOUCH_PAD &&
				tp.py >= r[1] - MAIN_TOUCH_PAD && tp.py <= r[3] + MAIN_TOUCH_PAD)
			accept = true;
	}
	if (accept) {
		if (g_dlg.page < g_dlg.pageCount - 1) {
			g_dlg.page++;
			help_dialog_page();
			return 0;
		}
		ulog("InfoDialog: accept -> message 0x%08lX", (unsigned long)g_dlg.msgDone);
		fesound_event(FE_SOUND_MENU_BACK);
		dialog_pop();
		return g_dlg.msgDone;
	}
	if (down & KEY_B) {
		if (g_dlg.page > 0) {
			g_dlg.page--;
			help_dialog_page();
			return 0;
		}
		ulog("InfoDialog: back -> message 0x%08lX", (unsigned long)g_dlg.msgBack);
		fesound_event(FE_SOUND_MENU_BACK);
		dialog_pop();
		return g_dlg.msgBack;
	}
	return 0;
}

// Speed.exe 0x4dcbe0: GenericOKDialog.fng with {text, label, message, back}. `blurb` as above.
static bool ok_dialog_open(u32 text, u32 label, u32 msg, u32 back, const char* blurb) {
	const DialogConfig cfg = { text, label, msg, 0, 0, back, DLG_BUTTON1 };
	const bool ok = dialog_open("GenericOKDialog.fng", &cfg, blurb);
	g_dlg.ok = ok;
	return ok;
}

// FEngQueuePackagePop: the dialog's layer goes.
static void dialog_pop(void) {
	g_layer = g_dlgLayer;
	free(g_screen);
	g_screen = NULL;
	g_layer = 0;
	g_dlg.open = false;
	g_dlg.help = false;
}

static void dialog_log_targets(void);

// One frame of the open dialog: its scripts, its messages, then `down`'s input. The message it
// sends to the screen below, 0 for none.
static u32 dialog_frame(u32 down) {
	if (!g_dlg.open)
		return 0;
	g_layer = g_dlgLayer;
	fe_tick();
	u32 m;
	int from;
	while (fes_pop_game_message(&g_fes, &m, &from))
		if (m == FE_MSG_INIT_DONE && from >= 0 && from == g_dlg.button[g_dlg.cur])
			dlg_highlight();
	g_layer = 0;
	if (g_dlg.help)
		return help_dialog_input(down);
	if (!g_dlg.logged) { // PORT: once INIT has faded both buttons in
		float r[4];
		g_layer = g_dlgLayer;
		const bool shown = text_rect(dlg_label(0), r) && (g_dlg.ok || text_rect(dlg_label(1), r));
		g_layer = 0;
		if (shown) {
			g_dlg.logged = true;
			dialog_log_targets();
		}
	}
	g_layer = g_dlgLayer;
	int click = -1;
	if (down & (KEY_LEFT | KEY_RIGHT | KEY_UP | KEY_DOWN)) {
		const int to = g_dlg.cur ^ 1;
		if (g_dlg.button[to] >= 0) {
			g_dlg.cur = to;
			fes_set_current_button(&g_fes, g_dlg.button[to]);
			dlg_highlight();
			fesound_event((down & (KEY_LEFT | KEY_UP)) ? FE_SOUND_MENU_LEFT : FE_SOUND_MENU_RIGHT);
		}
	}
	if (down & KEY_A)
		click = g_dlg.cur;
	if (down & KEY_TOUCH) {
		touchPosition tp;
		hidTouchRead(&tp);
		for (int k = 0; k < 2; k++) {
			float r[4];
			if (text_rect(dlg_label(k), r) && tp.px >= r[0] - MAIN_TOUCH_PAD &&
					tp.px <= r[2] + MAIN_TOUCH_PAD && tp.py >= r[1] - MAIN_TOUCH_PAD &&
					tp.py <= r[3] + MAIN_TOUCH_PAD)
				click = k;
		}
	}
	g_layer = 0;
	u32 send = 0;
	if (click >= 0) {
		send = click == 0 ? g_dlg.cfg.msg1 : g_dlg.cfg.msg2;
		ulog("%s: button %d -> message 0x%08lX", g_dlg.pkg, click + 1, (unsigned long)send);
		fesound_event(FE_SOUND_MENU_SELECT);
		dialog_pop();
	} else if ((down & KEY_B) && (g_dlg.ok || g_dlg.cfg.back)) {
		send = g_dlg.cfg.back;
		ulog("%s: back -> message 0x%08lX", g_dlg.pkg, (unsigned long)send);
		fesound_event(FE_SOUND_MENU_BACK);
		dialog_pop();
	}
	return send;
}

// Draws the open dialog over what is already drawn.
static void dialog_draw(void) {
	if (!g_dlg.open)
		return;
	g_layer = g_dlgLayer;
	draw_screen();
	g_layer = 0;
}

// The dialog's buttons' boxes, for the log (tools/run_azahar_test_input.ps1 -Mode delete taps them).
static void dialog_log_targets(void) {
	float a[4] = { 0 }, b[4] = { 0 };
	g_layer = g_dlgLayer;
	const bool ha = text_rect(dlg_label(0), a), hb = text_rect(dlg_label(1), b);
	g_layer = 0;
	if (g_dlg.ok) {
		ulog("%s: touch targets (x0,y0,x1,y1 px): button1=%d,%d,%d,%d%s", g_dlg.pkg, (int)a[0], (int)a[1],
			(int)a[2], (int)a[3], ha ? "" : "(hidden)");
		return;
	}
	ulog("%s: touch targets (x0,y0,x1,y1 px): button1=%d,%d,%d,%d%s button2=%d,%d,%d,%d%s", g_dlg.pkg,
		(int)a[0], (int)a[1], (int)a[2], (int)a[3], ha ? "" : "(hidden)", (int)b[0], (int)b[1],
		(int)b[2], (int)b[3], hb ? "" : "(hidden)");
}

#define PS_SLOTS 5
#define PS_NEW_PROFILE   0x38FC835Au // FEHashUpper("NewProfile")
#define PS_TEXT_ENTRY    0x70355AA6u // FEHashUpper("TEXT_ENTRY1")
#define PS_ARROW_UP      0xAA68BFD7u // FEHashUpper("mouse_over_U")
#define PS_ARROW_DOWN    0xAA68BFC6u // FEHashUpper("mouse_over_D")
#define PS_MSG_INIT_DONE 0x35F8620Bu // sent by the INIT scripts of Player_DATA_01 and NewProfile
#define PS_MSG_PAD_UP    0x72619778u
#define PS_MSG_PAD_DOWN  0x911C0A4Bu
#define PS_MSG_ACCEPT    0x406415E3u // PAD_ACCEPT
#define PS_MSG_CLICK     0x0C407210u // a mouse click on a button
#define PS_MSG_CREATE    0xD03DD189u // the text entry finished with a name
#define PS_MSG_DELETE    0x1234DDD0u
#define PS_MSG_DELETE_OK 0x12349990u // GenericDialog's OK: delete the current profile
#define PS_MSG_DIALOG_NO 0x12349000u // its Cancel (no arm in 0x4183b0)
#define PS_DELETE_ASK    0x2C8EC31Du // "Are you sure you want to delete^the profile named %s?"
#define PS_NOT_TRANSLATED 0xC01A6F63u // "Not Translated Properly", 0x418c00's fallback
#define PS_DELETE_FAILED 0xD58384EBu // "An error occured whilst deleting profile!"
#define FE_LABEL_OK      0x00000639u // "OK"
#define FE_LABEL_CANCEL  0x541389E5u // "Cancel"
#define PS_MSG_LISTED    0x12349770u // posted once the list is up: input on
#define PS_MSG_CREATED   0x12349880u // posted after a create: leave the screen
#define PS_MSG_LOADED    0x12349660u // posted after a load: leave the screen
#define PS_BLURB_LOAD    0x6B97052Du // "Load your existing profile"
#define PS_BLURB_NEW     0xA28E8717u // "Enter new profile here"
#define PS_TOO_MANY      0x797E05E6u // "Maximum number of profiles reached"
#define PS_EXISTS        0xE4BE358Du // "Profile already exists, please enter a new profile."
#define PS_LABEL_OK      0xDE02CF84u // the OK dialogs' button label (0x4183b0, 0x418cc0)
#define PS_NEW_PROFILE_TEXT 0x97A7ED57u // NewProfile's own string (0x416bb0 puts it back)
#define PS_CLICK_SCRIPT  0xE647B375u // the arrows' script for a click (their MsgR 0x0C407210)

typedef struct {
	PcProfiles list;            // +0x260, read by 0x41d140
	int rowText[PS_SLOTS];      // the scroll list's slots: Player_DATA_0N
	int rowBar[PS_SLOTS];       //   and their buttons, menubarN
	int top, cur, slot;         // +0x280 first item shown, +0x27c current item, +0x284 current slot
	bool listActive;            // +0x265: the list has the focus, else NewProfile
	bool refresh;               // +0x264: read the list again at the next tick
	bool input;                 // +0x25c
	int newProfile, textEntry, description, arrowUp, arrowDown;
	char entered[PCPROF_RECORD]; // the text entry's name (DAT_00777b74)
	u32 posted[8];              // FUN_004c96c0: messages to this screen, handled next frame
	int postedCount;
	bool done;
} ProfileScreen;

// The loaded or created profile's name.
static char g_profileName[PCPROF_RECORD];

static void ps_post(ProfileScreen* ps, u32 msg) {
	if (ps->postedCount < (int)(sizeof(ps->posted) / sizeof(ps->posted[0])))
		ps->posted[ps->postedCount++] = msg;
}

static const char* lang_text(u32 hash) {
	const char* t = g_langOk ? langbin_lookup(&g_lang, hash) : NULL;
	return t ? t : "";
}

// FEScrollList's slot highlight and unhighlight (0x4f8dd0 / 0x4f8ec0): the script on the slot's
// string and on its button.
static void ps_slot_script(ProfileScreen* ps, int slot, const char* script) {
	if (slot < 0 || slot >= PS_SLOTS)
		return;
	fes_set_script(&g_fes, ps->rowText[slot], fe_hash_upper(script), true);
	fes_set_script(&g_fes, ps->rowBar[slot], fe_hash_upper(script), true);
}

// FEScrollList refresh (0x4f9240): from the top item, each slot shows its item's name and is made
// visible (0x4f8fb0); the slots after the last item are hidden (0x4f6910). With no items it
// leaves the slots as they are.
static void ps_refresh(ProfileScreen* ps) {
	if (ps->list.count > 0) {
		for (int k = 0; k < PS_SLOTS; k++) {
			const int item = ps->top + k;
			const bool shown = item < ps->list.count;
			if (ps->rowText[k] >= 0)
				g_objInvisible[ps->rowText[k]] = !shown;
			if (ps->rowBar[k] >= 0)
				g_objInvisible[ps->rowBar[k]] = !shown;
			if (shown)
				fe_printf_at(ps->rowText[k], "%s", ps->list.names[item]);
		}
	}
	layout_screen();
}

// 0x4181e0: the list's items go (FUN_004f9340, which also resets the current and top items) and
// the five slot strings are emptied.
static void ps_clear_rows(ProfileScreen* ps) {
	ps->top = ps->cur = 0;
	for (int k = 0; k < PS_SLOTS; k++)
		fe_printf_at(ps->rowText[k], "%s", "");
}

// 0x418230: the items again from the list read last, the slots refreshed, the current slot lit.
static void ps_rebuild(ProfileScreen* ps) {
	ps_clear_rows(ps);
	ps_refresh(ps);
	ps_slot_script(ps, ps->slot, "Highlight");
}

// FEScrollList scroll (0x4f9060): the current item moves one step, the top item follows when it
// leaves the slots, and the lit slot moves unless it is at that end.
static void ps_scroll(ProfileScreen* ps, int dir) {
	if (ps->list.count <= 0)
		return;
	if (dir > 0) {
		if (ps->cur + 1 >= ps->list.count)
			return;
		ps->cur++;
		if (ps->cur - ps->top >= PS_SLOTS)
			ps->top++;
		if (ps->slot < PS_SLOTS - 1) {
			ps_slot_script(ps, ps->slot, "UnHighlight");
			ps->slot++;
			ps_slot_script(ps, ps->slot, "Highlight");
		}
	} else {
		if (ps->cur <= 0)
			return;
		ps->cur--;
		if (ps->cur < ps->top)
			ps->top = ps->cur;
		if (ps->slot > 0) {
			ps_slot_script(ps, ps->slot, "UnHighlight");
			ps->slot--;
			ps_slot_script(ps, ps->slot, "Highlight");
		}
	}
	ps_refresh(ps);
}

// 0x4183b0's PS_MSG_CREATE checks: fewer than 30 profiles (0x4187e9), and a new name (0x41886e).
// 0 when the name may be created, else the refusal's language hash.
static u32 ps_refusal(const PcProfiles* l, const char* name) {
	if (l->count > PCPROF_CREATE_MAX - 1)
		return PS_TOO_MANY;
	if (pcprof_has(l, name))
		return PS_EXISTS;
	return 0;
}

// PORT: printable ASCII without the characters a file name cannot hold (the name becomes
// "<name>_autosave.ugd"; on the PC, Windows refuses them when the file is written).
static const char* ps_bad_chars(const char* t) {
	for (const unsigned char* p = (const unsigned char*)t; *p; p++)
		if (*p < 0x20 || *p > 0x7e || strchr("\\/:*?\"<>|", *p))
			return "A profile name takes letters, numbers and plain symbols, but not \\ / : * ? \" < > |";
	return NULL;
}

// The keyboard turns down only what it must (PORT); the screen's own refusals come after it closes,
// in GenericOKDialog.fng as on the PC.
static SwkbdCallbackResult ps_swkbd_filter(void* user, const char** msg, const char* text, size_t len) {
	(void)user;
	(void)len;
	const char* why = ps_bad_chars(text);
	if (why) {
		*msg = why;
		return SWKBD_CALLBACK_CONTINUE;
	}
	return SWKBD_CALLBACK_OK;
}

// The text entry (0x418be0 -> 0x41f4d0; PORT: the keyboard applet). True with a name in
// ps->entered.
static bool ps_enter_name(ProfileScreen* ps) {
	if (g_dbgProfileName[0]) {
		snprintf(ps->entered, sizeof(ps->entered), "%s", g_dbgProfileName);
		ulog("MU_UG_NewOrLoad_PC2: name entry -- DebugProfileName \"%s\" (test hook) instead of the keyboard",
			ps->entered);
		const char* why = ps_bad_chars(ps->entered);
		if (why) {
			ulog("MU_UG_NewOrLoad_PC2: refused: %s", why);
			return false;
		}
		return true;
	}
	ulog("MU_UG_NewOrLoad_PC2: name entry -- keyboard up");
	SwkbdState kb;
	char name[PCPROF_NAME_MAX * 4 + 1];
	memset(name, 0, sizeof(name));
	swkbdInit(&kb, SWKBD_TYPE_NORMAL, 2, PCPROF_NAME_MAX);
	swkbdSetHintText(&kb, lang_text(PS_BLURB_NEW));
	swkbdSetValidation(&kb, SWKBD_NOTEMPTY_NOTBLANK, SWKBD_FILTER_CALLBACK, 0);
	swkbdSetFilterCallback(&kb, ps_swkbd_filter, NULL);
	const SwkbdButton b = swkbdInputText(&kb, name, sizeof(name));
	if (b != SWKBD_BUTTON_CONFIRM || !name[0]) {
		ulog("MU_UG_NewOrLoad_PC2: keyboard closed with no name (button %d, result %d)", (int)b,
			(int)swkbdGetResult(&kb));
		return false;
	}
	snprintf(ps->entered, sizeof(ps->entered), "%s", name);
	ulog("MU_UG_NewOrLoad_PC2: keyboard gave \"%s\"", ps->entered);
	return true;
}

// The profile's car configs through FECarConfig::BuildRide (0x800ba15c; cp_resolve_config): the
// career car (FECareerManager +0x0, set when +0x1384 is nonzero, IsCarCareerCar 0x800b90b0), which
// UndergroundMenuScreen's ctor (0x800f8394) hands the car viewer, and FEPlayerCarDB's customizable
// cars (+0x2038, 0x348 each, count +0x61d8). PORT: a check line only -- retail builds a ride when a
// screen needs one; `python tools/carparts.py --save <file>` prints the same.
static void log_profile_cars(const UserProfile* up) {
	const u8* career = up->state + UP_S_CAREER;
	char car[32];
	const CarPart* ride[CP_NUM_SLOTS];
	u32 skin, wheel, sum;
	int n;
	if (career[0x1384] | career[0x1385]) {
		if (cp_resolve_config(g_globalB, g_globalBLen, career, 0, car, ride, &skin, &wheel)) {
			cp_signature(ride, &n, &sum);
			ulog("FECarConfig: career car %s, %d parts, signature 0x%08lx", car, n, (unsigned long)sum);
		} else
			ulog("FECarConfig: career car type 0x%08lx not in GLOBALB", (unsigned long)rd32le(career + 8));
	} else
		ulog("FECarConfig: no career car yet (ChooseCareerCarScreen picks one) -- not yet");
	const u8* db = up->state + UP_S_CARDB;
	u32 count = rd32le(db + 0x61d8), total = 0, sigs = 0;
	int ok = 0;
	if (count > 20)
		count = 20;
	for (u32 i = 0; i < count; i++)
		if (cp_resolve_config(g_globalB, g_globalBLen, db + 0x2038 + i * CP_CONFIG_SIZE, 0, car, ride,
		                      &skin, &wheel)) {
			cp_signature(ride, &n, &sum);
			ok++;
			total += (u32)n;
			sigs += sum;
		}
	ulog("FECarConfig: %d of %lu customizable cars resolve, %lu parts, signatures sum 0x%08lx", ok,
	     (unsigned long)count, (unsigned long)total, (unsigned long)sigs);
}

// Profile create (0x41cf40) and load (0x41d030). Both first save the profile held before, when it
// is named (PC +0xd, 0x7588d1), then put the name first in Profiles.usr (0x41d2a0). Create resets
// the state (UserProfile::Default 0x800b756c), names it, turns autosave on (+0xeeec = 1) and writes
// "<name>_autosave.ugd" (0x41d8a0); load names it and reads that file back (0x41da40).
static void ps_use_profile(const char* name, bool create) {
	UserProfile* up = &g_userProfile;
	if (up->named) {
		ulog("MU_UG_NewOrLoad_PC2: saving \"%s\" first (0x41d8a0)", up->name);
		up_write_autosave(up);
		opt_write("the profile held before, 0x41c7a0");
	}
	if (create) {
		up_default(up);
		up_set_name(up, name);
		up->autoSave = true;
		qr_reset_options();  // 0x4aa670(0, 1), before the write below
	} else
		up_set_name(up, name);
	const bool listed = pcprof_put_front(name);
	snprintf(g_profileName, sizeof(g_profileName), "%s", name);
	ulog("MU_UG_NewOrLoad_PC2: %s \"%s\" -- Profiles.usr %s", create ? "created" : "loaded", name,
		listed ? "written" : "NOT WRITTEN");
	if (create) {
		up_write_autosave(up);
		controls_default();  // PORT (#116): a new profile's controls
		opt_write("profile created, 0x41cf40");
	} else {
		if (up_read_autosave(up))
			log_profile_cars(up);
		opt_read();  // 0x41c680; no file: the options stay as they were
	}
}

// Which slot's button `obj` is, or -1.
static int ps_slot_of(const ProfileScreen* ps, int obj) {
	for (int k = 0; k < PS_SLOTS; k++)
		if (obj >= 0 && ps->rowBar[k] == obj)
			return k;
	return -1;
}

static void ps_log_targets(const ProfileScreen* ps);

// 0x4183b0, PCUserProfileScreen::NotificationMessage; its per-frame arm (0xC98356BA) is ps_tick.
static void ps_message_inner(ProfileScreen* ps, u32 msg, int sender);

// The screen's sounds. FEng gives a pad message it handles its FrontendSoundEvent and the screen's
// NotifySoundMessage passes it on (ChooseUserProfile, the GC's profile screen: FilterSoundForMenu
// 0x801060b8, which keeps up/down/select). PORT: the PC screen moves its own highlight, so a move
// sounds when the highlight moved and select when the screen acted on it.
static void ps_message(ProfileScreen* ps, u32 msg, int sender) {
	const int cur = ps->cur;
	const bool list = ps->listActive;
	// Select sounds as the message arrives (FEng plays it before the screen acts), so before the
	// keyboard a NewProfile accept opens.
	if ((msg == PS_MSG_ACCEPT || msg == PS_MSG_CLICK) && ps->input)
		fesound_event(FE_SOUND_MENU_SELECT);
	ps_message_inner(ps, msg, sender);
	const bool moved = ps->cur != cur || ps->listActive != list;
	if (msg == PS_MSG_PAD_UP && moved)
		fesound_event(FE_SOUND_MENU_UP);
	else if (msg == PS_MSG_PAD_DOWN && moved)
		fesound_event(FE_SOUND_MENU_DOWN);
}

static void ps_message_inner(ProfileScreen* ps, u32 msg, int sender) {
	switch (msg) {
	case PS_MSG_INIT_DONE:
		ps_clear_rows(ps);
		ps->refresh = true;
		break;
	case PS_MSG_LISTED:
		ps_rebuild(ps);
		ps->input = true;
		ps_log_targets(ps);
		break;
	case PS_MSG_CREATED:
	case PS_MSG_LOADED:
		ps->done = true;
		break;
	case FES_MSG_HIGHLIGHT: {
		// A button was lit: its blurb fades in, and a slot's button makes that slot current
		// (0x418a00).
		if (sender < 0 || ps->description < 0)
			break;
		g_langSet[ps->description] = sender == ps->newProfile ? PS_BLURB_NEW : PS_BLURB_LOAD;
		fes_set_script(&g_fes, ps->description, fe_hash_upper("FadeIn"), true);
		const int slot = ps_slot_of(ps, sender);
		if (slot >= 0) {
			for (int k = 0; k < PS_SLOTS; k++)
				ps_slot_script(ps, k, "UnHighlight");
			ps->slot = slot;
			ps->cur = ps->top + slot;
			ps_slot_script(ps, slot, "Highlight");
		}
		ps->listActive = g_fes.button != ps->newProfile;
		ps_refresh(ps);
		break;
	}
	case PS_MSG_PAD_UP: {
		if (!ps->input || !ps->listActive)
			break;
		const int was = ps->cur;
		ps_scroll(ps, -1);
		if (ps->cur != was)
			break;
		// Up from the first profile: to NewProfile.
		ps->listActive = false;
		fes_set_script(&g_fes, ps->newProfile, fe_hash_upper("HighLight"), true);
		ps_slot_script(ps, ps->slot, "UnHighlight");
		ps_refresh(ps);
		fes_set_current_button(&g_fes, ps->newProfile); // 0x416f00
		break;
	}
	case PS_MSG_PAD_DOWN:
		if (!ps->input)
			break;
		if (ps->listActive) {
			ps_scroll(ps, +1);
			break;
		}
		if (ps->list.count <= 0)
			break;
		ps->listActive = true;
		fes_set_script(&g_fes, ps->newProfile, fe_hash_upper("UnHighLight"), true);
		ps_slot_script(ps, ps->slot, "Highlight");
		ps_refresh(ps);
		if (ps->description >= 0) {
			g_langSet[ps->description] = PS_BLURB_LOAD;
			fes_set_script(&g_fes, ps->description, fe_hash_upper("FadeIn"), true);
		}
		fes_set_current_button(&g_fes, ps->rowBar[ps->slot]); // 0x416f00
		break;
	case PS_MSG_ACCEPT:
	case PS_MSG_CLICK:
		if (!ps->input)
			break;
		if (!ps->listActive) {
			if (ps_enter_name(ps)) {
				fe_printf_at(ps->newProfile, "%s", ps->entered); // the entry shows the name
				ps_message(ps, PS_MSG_CREATE, ps->newProfile);
			}
		} else if (ps->list.count > 0) {
			ps_use_profile(ps->list.names[ps->cur], false);
			ps->input = false;
			ps_post(ps, PS_MSG_LOADED);
		}
		break;
	case PS_MSG_CREATE: {
		if (!ps->entered[0])
			break;
		const u32 why = ps_refusal(&ps->list, ps->entered);
		if (why) {
			// 0x416bb0: NewProfile shows its own string again, then 0x4dcbe0 pushes
			// GenericOKDialog.fng {the refusal, OK 0xDE02CF84, no message}.
			fe_set_language_at(ps->newProfile, PS_NEW_PROFILE_TEXT);
			ok_dialog_open(why, PS_LABEL_OK, 0, 0, NULL);
			ulog("MU_UG_NewOrLoad_PC2: \"%s\" refused -- GenericOKDialog.fng \"%s\"", ps->entered,
				lang_text(why));
			break;
		}
		ps_use_profile(ps->entered, true);
		ps_post(ps, PS_MSG_CREATED);
		break;
	}
	case PS_MSG_DELETE: {
		// 0x4183b0: only with the list focused, a current profile and a name at least one long;
		// then 0x418c00 formats the question with the name and pushes GenericDialog.fng (OK /
		// Cancel, Cancel current; back sends 0x541389E5, which nothing answers). PORT: retail
		// also tells PC_Menubar.fng (0x4f63a0); the menubar is not part of this port.
		if (!ps->listActive || ps->list.count <= 0 || !ps->list.names[ps->cur][0])
			break;
		const char* fmt = g_langOk ? langbin_lookup(&g_lang, PS_DELETE_ASK) : NULL;
		if (!fmt && g_langOk)
			fmt = langbin_lookup(&g_lang, PS_NOT_TRANSLATED);
		char blurb[160];
		snprintf(blurb, sizeof(blurb), fmt ? fmt : "%s", ps->list.names[ps->cur]);
		const DialogConfig cfg = { PS_DELETE_ASK, FE_LABEL_OK, PS_MSG_DELETE_OK, FE_LABEL_CANCEL,
			PS_MSG_DIALOG_NO, FE_LABEL_CANCEL, DLG_BUTTON2 };
		if (dialog_open("GenericDialog.fng", &cfg, blurb)) {
			ulog("MU_UG_NewOrLoad_PC2: delete \"%s\" -- GenericDialog.fng", ps->list.names[ps->cur]);
		}
		break;
	}
	case PS_MSG_DELETE_OK: {
		// 0x4183b0's 0x12349990 arm: 0x41d0b0 deletes the current profile (0x41dd60) and drops
		// the loaded one (0x41c420(0): nothing is loaded on this screen yet, #90); a failure
		// pushes GenericOKDialog.fng; the list is read again.
		char name[PCPROF_RECORD];
		snprintf(name, sizeof(name), "%s", ps->list.names[ps->cur]);
		if (pcprof_delete(name))
			ulog("MU_UG_NewOrLoad_PC2: deleted \"%s\" -- Profiles.usr written", name);
		else {
			// 0x418cc0: {0xD58384EB, OK, 0x12349000}. PORT: its back message is left unset on the
			// PC's stack; here there is none.
			ok_dialog_open(PS_DELETE_FAILED, PS_LABEL_OK, PS_MSG_DIALOG_NO, 0, NULL);
			ulog("MU_UG_NewOrLoad_PC2: deleting \"%s\" failed -- GenericOKDialog.fng \"%s\"", name,
				lang_text(PS_DELETE_FAILED));
		}
		ps->refresh = true;
		break;
	}
	default:
		break;
	}
}

// 0x4183b0's 0xC98356BA arm, every frame: with the refresh flag up the list is read again; with
// no profiles NewProfile takes the focus, else the first slot.
static void ps_tick(ProfileScreen* ps) {
	if (!ps->refresh)
		return;
	pcprof_read(&ps->list);
	if (ps->list.count < 1) {
		ps->listActive = false;
		ps_rebuild(ps);
		fes_set_script(&g_fes, ps->newProfile, fe_hash_upper("HighLight"), true);
	} else {
		ps->listActive = true;
		ps_rebuild(ps);
		ps->slot = 0; // 0x4189e0
		fes_set_script(&g_fes, ps->newProfile, fe_hash_upper("UnHighLight"), true);
		ps_slot_script(ps, ps->slot, "Highlight");
	}
	// PORT: on the PC the mouse gives the package its current button; here it is the object with
	// the focus, which brings in its blurb.
	fes_set_current_button(&g_fes, ps->listActive ? ps->rowBar[ps->slot] : ps->newProfile);
	ulog("MU_UG_NewOrLoad_PC2: %d profile%s in %s/Profiles.usr", ps->list.count,
		ps->list.count == 1 ? "" : "s", pcprof_dir());
	ps_post(ps, PS_MSG_LISTED);
	ps->refresh = false;
}

// Object `obj`'s box on the bottom screen as draw_screen places it (an image's SA position is its
// centre), in screen pixels. An object without a size gets `halfW` x `halfH` canvas units each
// way. False when it is not drawn.
static bool ps_rect(int obj, float halfW, float halfH, float r[4]) {
	if (obj < 0 || g_placed[obj].hidden)
		return false;
	const FngWidget* w = &g_screen->widgets[obj];
	const Placed* p = &g_placed[obj];
	if (w->type == FNG_TYPE_IMAGE && w->hasSize) {
		const float* od = fes_data(&g_fes, obj);
		const float sw = od[FES_SIZE], sh = od[FES_SIZE + 1];
		halfW = (fabsf(p->m[0] * sw) + fabsf(p->m[1] * sh)) * 0.5f;
		halfH = (fabsf(p->m[2] * sw) + fabsf(p->m[3] * sh)) * 0.5f;
	}
	const float x = cx(p->x), y = cy(p->y);
	const float hw = halfW * g_canvasScale * g_canvasStretchX, hh = halfH * g_canvasScale;
	r[0] = x - hw;
	r[1] = y - hh;
	r[2] = x + hw;
	r[3] = y + hh;
	return true;
}

static bool ps_touched(int obj, const touchPosition* t, float halfW, float halfH) {
	float r[4];
	return ps_rect(obj, halfW, halfH, r) && t->px >= r[0] && t->px <= r[2] && t->py >= r[1] &&
		t->py <= r[3];
}

// The touch targets' boxes, for the log (tools/run_azahar_test_profile.ps1 taps them).
static void ps_log_targets(const ProfileScreen* ps) {
	const struct { const char* name; int obj; float hw, hh; } t[] = {
		{ "arrowUp", ps->arrowUp, 16.0f, 16.0f }, { "arrowDown", ps->arrowDown, 16.0f, 16.0f },
		{ "entry", ps->textEntry, 200.0f, 14.0f }, { "row1", ps->rowBar[0], 200.0f, 12.0f },
		{ "row2", ps->rowBar[1], 200.0f, 12.0f }, { "row3", ps->rowBar[2], 200.0f, 12.0f },
	};
	char b[400];
	int n = 0;
	for (size_t k = 0; k < sizeof(t) / sizeof(t[0]) && n < (int)sizeof(b) - 48; k++) {
		float r[4];
		if (ps_rect(t[k].obj, t[k].hw, t[k].hh, r))
			n += snprintf(b + n, sizeof(b) - n, " %s=%d,%d,%d,%d", t[k].name, (int)r[0], (int)r[1],
				(int)r[2], (int)r[3]);
		else
			n += snprintf(b + n, sizeof(b) - n, " %s=hidden", t[k].name);
	}
	ulog("MU_UG_NewOrLoad_PC2: touch targets (x0,y0,x1,y1 px):%s", b);
}

// PORT: the PC mouse on the touch screen. A tap on a profile's row or on the entry box makes it
// the current button and accepts it, as a click does; a tap on an arrow scrolls.
static void ps_touch(ProfileScreen* ps, const touchPosition* t) {
	if (!ps->input)
		return;
	if (ps_touched(ps->arrowUp, t, 16.0f, 16.0f)) {
		ulog("MU_UG_NewOrLoad_PC2: touch %d,%d -- up arrow", t->px, t->py);
		fes_set_script(&g_fes, ps->arrowUp, PS_CLICK_SCRIPT, true);
		ps_message(ps, PS_MSG_PAD_UP, ps->arrowUp);
		return;
	}
	if (ps_touched(ps->arrowDown, t, 16.0f, 16.0f)) {
		ulog("MU_UG_NewOrLoad_PC2: touch %d,%d -- down arrow", t->px, t->py);
		fes_set_script(&g_fes, ps->arrowDown, PS_CLICK_SCRIPT, true);
		ps_message(ps, PS_MSG_PAD_DOWN, ps->arrowDown);
		return;
	}
	int target = -1;
	for (int k = 0; k < PS_SLOTS && k < ps->list.count - ps->top; k++)
		if (ps_touched(ps->rowBar[k], t, 200.0f, 12.0f))
			target = ps->rowBar[k];
	if (target < 0 && ps_touched(ps->textEntry, t, 200.0f, 14.0f))
		target = ps->newProfile;
	ulog("MU_UG_NewOrLoad_PC2: touch %d,%d -- %s", t->px, t->py,
		target < 0 ? "nothing" : target == ps->newProfile ? "entry box" : "a profile");
	if (target < 0)
		return;
	if (g_fes.button != target)
		fes_set_current_button(&g_fes, target);
	u32 m;
	int from;
	while (fes_pop_game_message(&g_fes, &m, &from))
		ps_message(ps, m, from);
	ps_message(ps, PS_MSG_CLICK, target);
}

// Returns false when the app is closing.
static bool run_profile_screen(const char* package, C3D_RenderTarget* top, C3D_RenderTarget* bot) {
	if (!load_screen(package)) {
		ulog("%s: cannot load -- next screen without a profile", package);
		return true;
	}
	static ProfileScreen ps;
	memset(&ps, 0, sizeof(ps));
	// The ctor (0x417700): the scroll list's five slots (0x417e70), their strings emptied
	// (0x4181e0), the text entry on NewProfile over TEXT_ENTRY1 (0x41f160), Description.
	for (int k = 0; k < PS_SLOTS; k++) {
		char n[32];
		snprintf(n, sizeof(n), "Player_DATA_0%d", k + 1);
		ps.rowText[k] = fe_find_object(fe_hash_upper(n));
		snprintf(n, sizeof(n), "menubar%d", k + 1);
		ps.rowBar[k] = fe_find_object(fe_hash_upper(n));
	}
	ps.newProfile = fe_find_object(PS_NEW_PROFILE);
	ps.textEntry = fe_find_object(PS_TEXT_ENTRY);
	ps.description = fe_find_object(fe_hash_upper("Description"));
	ps.arrowUp = fe_find_object(PS_ARROW_UP);
	ps.arrowDown = fe_find_object(PS_ARROW_DOWN);
	ps_clear_rows(&ps);
	ulog("MU_UG_NewOrLoad_PC2: objects NewProfile %d, TEXT_ENTRY1 %d, Description %d, slots %d/%d .. %d/%d, arrows %d %d",
		ps.newProfile, ps.textEntry, ps.description, ps.rowText[0], ps.rowBar[0], ps.rowText[4],
		ps.rowBar[4], ps.arrowUp, ps.arrowDown);
	// The ctor also puts the front-end car (DUMMY_SKIN1 / DUMMY_WHEEL1) on the backdrop: miniworld.c
	// draws the FE_SKYLINE preset (#93 stage 2) from boot, so it is there already. Swapping it for
	// the profile's own car is #60.
	ulog("MU_UG_NewOrLoad_PC2: front-end car -- FE_SKYLINE on the backdrop; the profile's own car not yet (#60)");
	if (ps.newProfile < 0 || ps.rowText[0] < 0 || ps.rowBar[0] < 0) {
		ulog("MU_UG_NewOrLoad_PC2: the package lacks NewProfile or the slots -- next screen without a profile");
		return true;
	}
	layout_screen();
	g_optionCount = 0;
	bool alive = false;
	while ((alive = aptMainLoop()) && !ps.done) {
		hidScanInput();
		const u32 down = fe_keys_down();
		fe_tick();
		// Last frame's posted messages, then the package's, then the tick and this frame's input.
		u32 posted[8];
		const int n = ps.postedCount;
		memcpy(posted, ps.posted, sizeof(posted));
		ps.postedCount = 0;
		for (int k = 0; k < n; k++)
			ps_message(&ps, posted[k], -1);
		u32 m;
		int from;
		while (fes_pop_game_message(&g_fes, &m, &from))
			ps_message(&ps, m, from);
		ps_tick(&ps);
		if (g_dlg.open) {
			// A dialog over the screen takes the input; what it answers goes to the screen
			// (FEngSendMessageToPackage).
			const u32 answer = dialog_frame(down);
			if (answer)
				ps_message(&ps, answer, -1);
		} else {
			if (down & KEY_UP)
				ps_message(&ps, PS_MSG_PAD_UP, -1);
			if (down & KEY_DOWN)
				ps_message(&ps, PS_MSG_PAD_DOWN, -1);
			if (down & KEY_A)
				ps_message(&ps, PS_MSG_ACCEPT, -1);
			if (down & KEY_X) { // PORT: the delete key
				// X stands in for PC_Menubar.fng's delete button: its click (0x0C407210) is
				// MENU_SELECT in MenuScreen::BaseNotifySound (Speed.elf 0x80105c40). (The PC's D
				// key sends 0x1234DDD0 straight to the screen, 0x4e6f00, with no sound.)
				fesound_event(FE_SOUND_MENU_SELECT);
				ps_message(&ps, PS_MSG_DELETE, -1);
			}
			if (down & KEY_ZL) // PORT: the help key ($JOY_EVENT_FENG_HELP$); BaseNotify's help
				screen_help("MU_UG_NewOrLoad.fng");
			if (down & KEY_TOUCH) {
				touchPosition t;
				hidTouchRead(&t);
				ps_touch(&ps, &t);
			}
		}
		while (fes_pop_game_message(&g_fes, &m, &from))
			ps_message(&ps, m, from);
		frame_begin(top, bot);
		draw_backdrop();
		C2D_SceneBegin(bot);
		draw_menu_bg();
		draw_screen();
		dialog_draw();
		frame_end();
	}
	if (ps.done)
		ulog("MU_UG_NewOrLoad_PC2: profile \"%s\" -- next screen", g_profileName);
	return alive;
}

static int boot_index(const char* name) {
	for (int i = 0; i < BOOT_COUNT; i++)
		if (!strcmp(k_bootFlowPC[i], name))
			return i;
	return BOOT_COUNT;
}

// Returns false when the app is closing.
static bool run_boot_flow(C3D_RenderTarget* top, C3D_RenderTarget* bot) {
	for (int i = 0; i < BOOT_COUNT;) {
		const char* name = k_bootFlowPC[i];
		const MovieScreen* m = NULL;
		for (size_t k = 0; k < sizeof(k_movieScreens) / sizeof(k_movieScreens[0]); k++)
			if (!strcmp(k_movieScreens[k].screen, name))
				m = &k_movieScreens[k];
		if (m) {
			if (!run_movie_screen(m, top, bot))
				return false;
			i++;
		} else if (!strcmp(name, "LS_Splash_PC.fng")) {
			const int r = run_splash(top, bot);
			if (!r)
				return false;
			i = r == 2 ? boot_index("LS_IntroFMV.fng") : i + 1;
		} else if (!strcmp(name, "DiscErrorPC.fng")) {
			// PORT: the PC's disc check screen, shown only when the CD is missing; there is no disc.
			ulog("DiscErrorPC.fng: no disc to check -- skipped");
			i++;
		} else {
			if (!run_profile_screen(name, top, bot))
				return false;
			i++;
		}
	}
	return true;
}

// ---- MU_HorizontalBrowserBack.fng: HorizontalBrowserBackScreen (TASKS.md #70) ----------------
// GC Speed.elf: ctor 0x801076e8, NotificationMessage 0x801077c8, SetupBreadCrumbs 0x80107a38,
// SetupLevelIcons 0x80107ab8, SetCustomizeColor 0x80107c0c, SetCarSelectColor 0x80107c84,
// HandleScreenTick 0x80107cfc, DimLevelIcon 0x80107d9c. The parts browser's backing: the header
// boxes, the upgrade level icon, the strip's arrows (ThumbnailScroller::UpdateArrowVisibility) and
// the "newly unlocked" icon (GarageManager::SetNewlyUnlocked 0x80115768). GarageScreen pushes it
// when it is not pushed (0x801158ec); GameMainMenuScreen's ctor pops it (0x800c0b10), so it stays
// up from the parts browser until the main menu, Customize included. PORT: its own package layer
// (HBB_LAYER), drawn on the bottom screen under the screen's package (PC pushes it with 0x10/0x11,
// as it pushes GarageMain.fng, the backdrop: Speed.exe 0x4bbe00, 0x504be0).
#define HBB_LAYER       3
#define HBB_LEVEL_ICON  0x12DFBC68u // UpgradeLevelIcon
#define HBB_UNLOCKED    0xF9095D3Cu // Unlocked_Icon
#define HBB_MSG_CUSTOMIZE_COLOR 0xE8E61AABu
#define HBB_MSG_CARSELECT_COLOR 0xA1F0E37Du
#define HBB_MSG_HIDE    0xA310E4C9u
#define HBB_MSG_SHOW    0xF7FBF050u
#define HBB_MSG_DIM     0x50FE5DB4u

static struct {
	bool pushed;
	bool hidden;    // FEngSetPackageVisibility
	u64 dimAt;      // +0x3c the RealTimer at DimLevelIcon
	bool dimmed;    // +0x40
	u32 iconColor;  // +0x44 UpgradeLevelIcon's colour at the ctor
	int crumbs;     // +0x48
} s_hbb;

// SetupBreadCrumbs 0x80107a38: Crumb_01..Crumb_0<+0x48> hidden, whatever the depth it is given
// (the PC package has no Crumb objects, so this finds none).
static void hbb_setup_crumbs(void) {
	for (int k = 1; k <= s_hbb.crumbs; k++) {
		char b[32];
		snprintf(b, sizeof b, "Crumb_0%d", k);
		fe_set_visible(fe_hash_upper(b), false);
	}
}

// SetupLevelIcons 0x80107ab8: level 0 hides UpgradeLevelIcon; 1..5 show it with
// UPGRADE_LEVEL_STOCK, _1, _2, _3, _UNIQUE. (GetCurrentLanguage 2 takes UPGRADE_LEVEL_STOCK_F and 4
// UPGRADE_LEVEL_UNIQUE_E; the port's text is English.)
static void hbb_setup_level_icons(int level) {
	static const char* const k_tex[] = { NULL, "UPGRADE_LEVEL_STOCK", "UPGRADE_LEVEL_1", "UPGRADE_LEVEL_2",
	                                     "UPGRADE_LEVEL_3", "UPGRADE_LEVEL_UNIQUE" };
	fe_set_visible(HBB_LEVEL_ICON, true);
	if (level == 0) {
		fe_set_visible(HBB_LEVEL_ICON, false);
		return;
	}
	const int o = fe_find_object(HBB_LEVEL_ICON);
	if (level >= 1 && level <= 5 && o >= 0)
		g_texSet[o] = cp_hash(k_tex[level]);
}

static void hbb_header_color(u32 argb) {
	gm_set_color(fe_find_object(fe_hash_upper("HeaderBox_1")), argb);
	gm_set_color(fe_find_object(fe_hash_upper("HeaderBox_2")), argb);
}

static u32 hbb_object_color(int o) { // FEngGetObjectColor + FEColor::operator unsigned long 0x8011481c
	if (o < 0)
		return 0;
	u32 c = 0;
	for (int k = 3; k >= 0; k--) {
		const s32 v = g_fes.obj[o].color[k];
		c = c << 8 | (u32)(v < 0 ? 0 : v > 255 ? 255 : v);
	}
	return c;
}

// NotificationMessage 0x801077c8.
static void hbb_message(u32 msg) {
	switch (msg) {
	case 0x1C2D8258u: case 0x1C2D8259u: case 0x1C2D825Au: case 0x1C2D825Bu:
	case 0x1C2D825Cu: case 0x1C2D825Du: case 0x1C2D825Eu:
		hbb_setup_crumbs();
		break;
	case 0x50FE8C15u: hbb_setup_level_icons(0); break;
	case 0x2CBD3C8Du: hbb_setup_level_icons(1); break;
	case 0x2CBD3C6Bu: hbb_setup_level_icons(2); break;
	case 0x2CBD3C6Cu: hbb_setup_level_icons(3); break;
	case 0x2CBD3C6Du: hbb_setup_level_icons(4); break;
	case 0x2CBD3C8Fu: hbb_setup_level_icons(5); break;
	case HBB_MSG_CUSTOMIZE_COLOR: // SetCustomizeColor
		hbb_header_color(0x9600FF00u);
		break;
	case HBB_MSG_CARSELECT_COLOR: // SetCarSelectColor
		hbb_header_color(0x6478ADC7u);
		break;
	case HBB_MSG_DIM: // DimLevelIcon: the icon at its colour word shifted right once
		if (!s_hbb.dimmed) {
			s_hbb.dimmed = true;
			gm_set_color(fe_find_object(HBB_LEVEL_ICON), s_hbb.iconColor >> 1);
		}
		s_hbb.dimAt = osGetTime();
		break;
	case HBB_MSG_HIDE:
	case HBB_MSG_SHOW:
		s_hbb.hidden = msg == HBB_MSG_HIDE;
		break;
	case 0xC98356BAu: // HandleScreenTick: back to its colour 0.5 s (0x8027be34, RealTimer x 0.00025
	                  // 0x8027be30) after the last dim
		if (s_hbb.dimmed && (float)(osGetTime() - s_hbb.dimAt) / 1000.0f > 0.5f) {
			s_hbb.dimmed = false;
			gm_set_color(fe_find_object(HBB_LEVEL_ICON), s_hbb.iconColor);
		}
		break;
	default:
		break;
	}
}

// FEngSendMessageToPackage(msg, "MU_HorizontalBrowserBack.fng"): nothing when it is not pushed.
static void hbb_send(u32 msg) {
	if (!s_hbb.pushed)
		return;
	const int was = g_layer;
	g_layer = HBB_LAYER;
	hbb_message(msg);
	g_layer = was;
}

// FEngPushPackage("MU_HorizontalBrowserBack.fng", 0, 0) and the ctor: UpgradeLevelIcon and
// Crumb_01..06 hidden, six crumbs, not dimmed, the icon's colour kept.
static void hbb_push(void) {
	if (s_hbb.pushed)
		return;
	const int was = g_layer;
	g_layer = HBB_LAYER;
	if (load_screen("MU_HorizontalBrowserBack.fng")) {
		memset(&s_hbb, 0, sizeof s_hbb);
		s_hbb.pushed = true;
		fe_set_visible(HBB_LEVEL_ICON, false);
		s_hbb.crumbs = 6;
		hbb_setup_crumbs();
		s_hbb.iconColor = hbb_object_color(fe_find_object(HBB_LEVEL_ICON));
		ulog("MU_HorizontalBrowserBack.fng pushed: %d objects", g_screen->widgetCount);
	}
	g_layer = was;
}

// FEngPopPackage("MU_HorizontalBrowserBack.fng").
static void hbb_pop(void) {
	if (!s_hbb.pushed)
		return;
	const int was = g_layer;
	g_layer = HBB_LAYER;
	free(g_screen);
	g_screen = NULL;
	g_layer = was;
	s_hbb.pushed = false;
	ulog("MU_HorizontalBrowserBack.fng popped");
}

// FEngFindObject("MU_HorizontalBrowserBack.fng", hash) + FEngSetVisible/Invisible.
static void hbb_set_visible(u32 hash, bool visible) {
	if (!s_hbb.pushed)
		return;
	const int was = g_layer;
	g_layer = HBB_LAYER;
	fe_set_visible(hash, visible);
	g_layer = was;
}

static void hbb_set_arrows(bool left, bool right) {
	hbb_set_visible(fe_hash_upper("Select_arrow_left"), left);
	hbb_set_visible(fe_hash_upper("Select_arrow_right"), right);
}

// The package's tick and its own messages, then drawn (on the bottom screen, the caller's scene).
static void hbb_draw(void) {
	if (!s_hbb.pushed)
		return;
	const int was = g_layer;
	g_layer = HBB_LAYER;
	fe_tick();
	u32 m;
	int from;
	while (fes_pop_game_message(&g_fes, &m, &from))
		hbb_message(m);
	hbb_message(0xC98356BAu);
	if (!s_hbb.hidden)
		draw_screen();
	g_layer = was;
}

// ---- ThumbnailScroller: a strip of thumbnails (MainMenuCarCustomize, GarageScreen) ------------
// GC Speed.elf: ctor 0x801061d4, AddNode 0x80106550, SetDesiredItem 0x80106720, SnapToItem
// 0x801067a4, Update 0x80106838, MoveObjectsTo 0x80106c74, thumbnail_scale 0x80106bc8,
// UpdateArrowVisibility 0x8010663c; moved by a tCubic1D (MakeCoeffs 0x801a4be4, GetVal 0x801a4c2c,
// GetdVal 0x801a4c4c, cPoint::SplineSeek 0x801a5340). PC: SetDesiredItem 0x4f8910, SnapToItem
// 0x4f8960, both ending in 0x4f87f0.

#define TS_MAX_NODES 104 // NFSUG-3DS: MU_GarageDecals_Brand.fng has 104 thumbnails

typedef struct {        // ThumbnailNode (0x28 bytes)
	u32 handle;         // +0x08
	int obj;            // +0x0c the thumbnail image (widget index)
	float offset;       // +0x10 its x along the strip
	u8 alpha;           // +0x14's alpha byte: the image's colour at AddNode
	bool locked;        // +0x18
	bool pulse;         // +0x1c
	float w, h;         // +0x20, +0x24 the image's size at AddNode
} TsNode;

typedef struct {        // tCubic1D (0x30 bytes)
	float val, dval;    // +0x00, +0x04
	float goal, dgoal;  // +0x08, +0x0c
	float a, b, c, d;   // +0x10..+0x1c: val(t) = ((a t + b) t + c) t + d
	float t, dur, end;  // +0x20, +0x24 (0.5, 0x8027bbfc), +0x28 (1, 0x8027bbf4)
	s16 state, keep;    // +0x2c (0 idle, 1 moving, 2 to start), +0x2e
} TsCubic;

typedef struct {        // ThumbnailScroller (MainMenuCarCustomize +0x48, GarageScreen +0x48)
	TsNode node[TS_MAX_NODES]; // its list
	int nodeCount, curNode;    // +0x08 (-1 none)
	TsCubic spline;            // +0x0c
	float cx, cy;              // +0x10, +0x14 the master image's centre (SetMasterObject)
	float width;               // +0x18 the strip so far
	u32 thumbHash;             // the ctor's thumbnail name, FEHashUpper'd (GetNextNode looks it up)
	int nextObj;               // +0x30 the next thumbnail to hand out (-1 none)
	float pulseT;              // +0x34
} TScroller;
static u64 s_tsLastMove; // r13-0x5774: SetDesiredItem's time (a global, kept across screens)

static void hbb_set_arrows(bool left, bool right);

// ThumbnailScroller::GetNextNode 0x801064d8: the package's next object with the thumbnails' name
// after widget `from` (-1: from the first).
static int ts_next_thumb(const TScroller* ts, int from) {
	for (int i = from + 1; i < g_screen->widgetCount; i++)
		if (g_screen->widgets[i].hasObjHash && g_screen->widgets[i].objHash == ts->thumbHash)
			return i;
	return -1;
}

// The ctor (0x801061d4; PC 0x4f8370): the master image's size and centre, the master and every
// thumbnail hidden; the spline's length 0.5 s and end 1.
static void ts_init(TScroller* ts, const char* master, const char* thumb) {
	memset(ts, 0, sizeof *ts);
	ts->curNode = -1;
	ts->spline.dur = 0.5f;
	ts->spline.end = 1.0f;
	ts->thumbHash = fe_hash_upper(thumb);
	const int m = fe_find_object(fe_hash_upper(master));
	if (m >= 0) {
		ts->cx = g_fes.obj[m].data[FES_POS];
		ts->cy = g_fes.obj[m].data[FES_POS + 1];
		g_objInvisible[m] = true;
	}
	ts->nextObj = ts_next_thumb(ts, -1);
	for (int o = ts->nextObj; o >= 0; o = ts_next_thumb(ts, o))
		g_objInvisible[o] = true;
}

// thumbnail_scale 0x80106bc8 (0x8027bc88..0x8027bc94): 1 at the strip's centre, 0 at +-320.
static float ts_thumb_scale(float x) {
	if (x >= -320.0f && x < 0.0f)
		return x / 320.0f + 1.0f;
	if (x >= 0.0f && x < 320.0f)
		return 1.0f - x / 320.0f;
	return 0.0f;
}

// FEngSetSize / FEngSetCenter / FEngSetColor's alpha on an image's FEObjData (0x80104e60..
// 0x801055e0: an image's position is its centre).
static void ts_set_size(int o, float w, float h) {
	g_fes.obj[o].data[FES_SIZE] = w;
	g_fes.obj[o].data[FES_SIZE + 1] = h;
}

static void ts_set_alpha(int o, int a) {
	g_fes.obj[o].color[3] = a;
}

// MoveObjectsTo 0x80106c74: each thumbnail at the master's centre plus the strip's position plus
// its own offset, shown only within +-200 (0x8027bc98/9c); scaled by thumbnail_scale about its
// bottom edge (FEngSetBottomRight keeps the full-size bottom), its alpha the cube of the scale
// times its own (70, 0x8027bca8, when locked).
static void ts_move_objects(TScroller* ts, float pos) {
	for (int k = 0; k < ts->nodeCount; k++) {
		const TsNode* n = &ts->node[k];
		const float x = ts->cx + (pos + n->offset);
		g_objInvisible[n->obj] = x < -200.0f || 200.0f < x;
		const float bottom = ts->cy + n->h * 0.5f;
		const float s = ts_thumb_scale(x);
		ts_set_size(n->obj, n->w * s, n->h * s);
		g_fes.obj[n->obj].data[FES_POS] = x;
		g_fes.obj[n->obj].data[FES_POS + 1] = bottom - n->h * s * 0.5f;
		ts_set_alpha(n->obj, (int)(s * s * s * (n->locked ? 70.0f : (float)n->alpha)));
	}
}

// tCubic1D::MakeCoeffs 0x801a4be4: from (val, dval) to (goal, dgoal) over t = 0..1.
static void ts_cubic_coeffs(TsCubic* c) {
	const float d = c->goal - c->val;
	c->c = c->dval;
	c->d = c->val;
	c->a = (c->dval + c->dgoal) - (d + d);
	c->b = (d * 3.0f - c->dgoal) - (c->dval + c->dval);
}

// cPoint::SplineSeek 0x801a5340 with no derivative clamps (Update passes 0, 0).
static void ts_spline_seek(TsCubic* c, float dt) {
	if (c->state == 2) {
		c->t = 0.0f;
		if (!c->keep)
			c->state = 1;
		ts_cubic_coeffs(c);
	} else if (c->state != 1)
		return;
	c->t += dt / c->dur;
	if (c->t < c->end) {
		const float t = c->t;
		c->val = ((c->a * t + c->b) * t + c->c) * t + c->d;
		c->dval = (c->a * 3.0f * t + (c->b + c->b)) * t + c->c;
	} else {
		c->state = 0;
		if (c->end >= 1.0f) {
			c->val = c->goal;
			c->dval = c->dgoal;
		}
	}
}

static int ts_find_node(const TScroller* ts, u32 handle) {
	for (int k = 0; k < ts->nodeCount; k++)
		if (ts->node[k].handle == handle)
			return k;
	return -1;
}

// The node's goal: the strip at minus its offset; a new goal starts the spline over.
static void ts_aim(TScroller* ts, int k) {
	ts->curNode = k;
	ts->spline.goal = -ts->node[k].offset;
	if (ts->spline.goal != ts->spline.val)
		ts->spline.state = 2;
}

// UpdateArrowVisibility 0x8010663c: MU_HorizontalBrowserBack.fng's Select_arrow_left/right, both
// hidden with fewer than two nodes, the right one hidden at the last node, the left one at the
// first.
static void ts_update_arrows(const TScroller* ts) {
	bool left = true, right = true;
	if (ts->nodeCount < 2)
		left = right = false;
	else if (ts->curNode == ts->nodeCount - 1)
		right = false;
	else if (ts->curNode == 0)
		left = false;
	hbb_set_arrows(left, right);
}

// SetDesiredItem 0x80106720: glide there (TriggerProperArrowAnimation 0x80106638 is an empty
// function), the arrows, the time.
static void ts_set_desired(TScroller* ts, u32 handle) {
	const int k = ts_find_node(ts, handle);
	if (k < 0)
		return;
	if (k != ts->curNode)
		ts_aim(ts, k);
	ts_update_arrows(ts);
	s_tsLastMove = osGetTime();
}

// SnapToItem 0x801067a4: jump there; the arrows either way.
static void ts_snap(TScroller* ts, u32 handle) {
	const int k = ts_find_node(ts, handle);
	if (k >= 0 && k != ts->curNode) {
		ts_aim(ts, k);
		ts->spline.state = 0;
		ts->spline.val = ts->spline.goal;
		ts->spline.dval = ts->spline.dgoal;
		ts_move_objects(ts, ts->spline.val);
	}
	ts_update_arrows(ts);
}

// ThumbnailScroller::Update 0x80106838, each tick. For 3 s (0x8027bc4c) after the last
// SetDesiredItem the strip follows the spline; after that the current thumbnail's neighbours fade
// to alpha 40 (2.5 a tick, 0x8027bc80/84). The current one, once centred (within +-3), pulses: a
// timer stepping 0.03 a tick (0x8027bc74) over 0..2 makes a triangle f, alpha = min(255,
// f x its alpha x 1.1 + 127.5) and size x (alpha / 255 x 0.03 + 0.97) -- for thumbnails that pulse.
// PORT: retail steps once per 60 Hz tick; here the steps are scaled by the frame's length, so the
// pulse and the fade keep retail's speed at the port's frame rate.
static void ts_update(TScroller* ts, float dt) {
	if (ts->curNode < 0)
		return;
	const float ticks = dt * 60.0f;
	const bool recent = (float)(osGetTime() - s_tsLastMove) / 1000.0f <= 3.0f;
	if (recent)
		ts_move_objects(ts, ts->spline.val);
	ts_spline_seek(&ts->spline, dt);
	if (ts->pulseT > 2.0f)
		ts->pulseT = 0.0f;
	const TsNode* n = &ts->node[ts->curNode];
	float a = 255.0f;
	const float x = g_fes.obj[n->obj].data[FES_POS];
	if (-3.0f < x && x < 3.0f) {
		if (ts->pulseT > 2.0f)
			ts->pulseT = 0.0f;
		float f = ts->pulseT;
		if (f > 1.0f)
			f = 2.0f - f;
		a = f * (float)n->alpha * 1.1f + 127.5f;
		if (a > 255.0f)
			a = 255.0f;
		const float s = (a / 255.0f) * 0.03f + 0.97f;
		if (n->pulse)
			ts_set_size(n->obj, s * n->w, s * n->h);
		ts->pulseT += 0.03f * ticks;
	}
	if (n->locked)
		a = 70.0f;
	if (!recent)
		for (int k = ts->curNode - 1; k <= ts->curNode + 1; k += 2) {
			if (k < 0 || k >= ts->nodeCount)
				continue;
			const int o = ts->node[k].obj;
			float na = (float)g_fes.obj[o].color[3] - 2.5f * ticks;
			if (na < 40.0f)
				na = 40.0f;
			ts_set_alpha(o, (int)na);
		}
	if (n->pulse)
		ts_set_alpha(n->obj, (int)a);
}

// AddNode 0x80106550: the next thumbnail takes the item; the strip grows by its width.
static int ts_add_node(TScroller* ts, u32 handle, bool locked, bool pulse) {
	if (ts->nextObj < 0 || ts->nodeCount >= TS_MAX_NODES)
		return -1;
	TsNode* n = &ts->node[ts->nodeCount++];
	const int o = ts->nextObj;
	n->handle = handle;
	n->obj = o;
	n->offset = ts->width;
	n->locked = locked;
	n->pulse = pulse;
	n->alpha = (u8)g_fes.obj[o].color[3];
	n->w = g_fes.obj[o].data[FES_SIZE];
	n->h = g_fes.obj[o].data[FES_SIZE + 1];
	ts->width += n->w;
	ts->nextObj = ts_next_thumb(ts, o);
	return o;
}

// ---- GarageManager and GarageScreen: the parts browser's first screen (TASKS.md #70) --------
// GC Speed.elf: GarageManager (TheGarageManager 0x803404bc): PushScreen 0x80114fdc, PopScreen
// 0x80115040, GetMsgForNumScreensInList 0x80114ea8, SetEditingCar 0x80115718, SyncActualToEditing
// 0x80115650, SetNewlyUnlocked 0x80115768; LaunchPartsBrowser 0x801157c0. GarageScreen
// (MU_Garage.fng): ctor 0x801158ec, AddCategory 0x80115cc0, ScrollPartsCategory 0x80115d4c,
// RedrawHeader 0x80115e20, MoveForwardPackage 0x80115e74, MoveBackPackage 0x80115ef0,
// NotificationMessage 0x80115f48. PC Speed.exe, the same steps: LaunchPartsBrowser 0x504990,
// PushScreen 0x504320, PopScreen 0x504390, GetMsgForNumScreensInList 0x504260, GarageScreen ctor
// 0x504be0 (vtable 0x6c0264), NotificationMessage 0x505330, AddCategory 0x5050d0, scroll
// 0x505130, forward 0x505200, back 0x505290, SetNewlyUnlocked 0x5048e0.
// Visual opens GarageChooseVisualCategoryScreen (below), Performance ChooseGaragePerfPath, the
// presets GaragePresetsScreen, the career's trade-in UndergroundTradeCarScreen.

#define GMGR_MAX_SCREENS 8
static struct {
	const char* screen[GMGR_MAX_SCREENS]; // the package list PushScreen adds to, newest last
	int count;
	u8* editing;      // +0x08 the FECarConfig being edited
	CarRide ride[2];  // +0x0c and +0x72c: BuildRide of it (SetEditingCar), the second the "actual"
	bool rideOk;
} s_gmgr;
// PORT: the first ride's spec (GarageManager +0x14), which PreviewPhysicsUpgrade sets; the car
// config's (+0x2e0) whenever the first ride is rebuilt from it.
static u8 s_gmgrPreviewSpec[0x58];
static int g_browserMode;       // DAT_80341308 (PC 0x745e40): 1 the career, 2 Customize; 0 after
static int s_lastPartsCategory; // LastChosenPartsCategory r13-0x7208 (PC 0x73571c), 0 at boot
static u8* s_profileCapture;    // UserProfileChangeChecker::ms_pCapturedBuffer r13-0x7398

// GetMsgForNumScreensInList 0x80114ea8: the depth's message to MU_HorizontalBrowserBack.fng.
static u32 gmgr_depth_msg(void) {
	return s_gmgr.count >= 0 && s_gmgr.count <= 6 ? 0x1C2D8258u + (u32)s_gmgr.count : 0;
}

static void gmgr_push_screen(const char* pkg) {
	if (s_gmgr.count < GMGR_MAX_SCREENS)
		s_gmgr.screen[s_gmgr.count++] = pkg;
	hbb_send(gmgr_depth_msg());
}

// PopScreen 0x80115040: the newest package (NULL when the list is empty).
static const char* gmgr_pop_screen(void) {
	if (!s_gmgr.count)
		return NULL;
	const char* pkg = s_gmgr.screen[--s_gmgr.count];
	hbb_send(gmgr_depth_msg());
	return pkg;
}

static void gmgr_set_newly_unlocked(bool on) {
	hbb_set_visible(HBB_UNLOCKED, on);
}

// SetEditingCar 0x80115718: the car config, and FECarConfig::BuildRide of it into both rides.
static void gmgr_set_editing_car(u8* cfg) {
	s_gmgr.editing = cfg;
	s_gmgr.rideOk = false;
	if (!cfg)
		return;
	memcpy(s_gmgrPreviewSpec, cfg + 0x2e0, sizeof s_gmgrPreviewSpec);
	const u8* info = cp_car_type_info(g_globalB, g_globalBLen, rd32le(cfg + 8));
	for (int k = 0; k < 2; k++) {
		CarRide* r = &s_gmgr.ride[k];
		memset(r, 0, sizeof *r);
		r->type = info ? (int)rd32le(info + 0xc50) : 0;
		u32 skin, wheel;
		s_gmgr.rideOk = cp_resolve_config(g_globalB, g_globalBLen, cfg, 0, r->car, r->ride, &skin, &wheel);
	}
	if (!s_gmgr.rideOk)
		ulog("GarageManager: car type 0x%08lx not in GLOBALB -- no ride", (unsigned long)rd32le(cfg + 8));
}

// SyncActualToEditing 0x80115650: the first ride takes the second's, and CarViewer::SetRideInfo
// (the second, reason 2): the loader, then GarageMainScreen::SetRideInfo (as cc_load_car).
static void gmgr_sync_actual_to_editing(void) {
	if (!s_gmgr.rideOk)
		return;
	s_gmgr.ride[0] = s_gmgr.ride[1];
	memcpy(s_gmgrPreviewSpec, s_gmgr.editing + 0x2e0, sizeof s_gmgrPreviewSpec);
	carloader_load(&s_gmgr.ride[1]);
	gm_set_ride(s_gmgr.ride[1].ride, cp_car_type_info(g_globalB, g_globalBLen, rd32le(s_gmgr.editing + 8)),
	            s_gmgr.editing + 0x2e0);
}

// LaunchPartsBrowser 0x801157c0 (PC 0x504990): the car-select camera, the car to edit, the
// screen it came from on the list, the mode. The package switch is the caller's (the screen's loop
// ends and run_garage_screen runs).
static void launch_parts_browser(int mode, u8* cfg, const char* fromPkg) {
	miniworld_set_dramatic_mode(4);
	gmgr_set_editing_car(cfg);
	gmgr_push_screen(fromPkg);
	g_browserMode = mode;
	const u8* info = cfg ? cp_car_type_info(g_globalB, g_globalBLen, rd32le(cfg + 8)) : NULL;
	ulog("LaunchPartsBrowser(%d, %s, %s -> MU_Garage.fng)", mode, info ? (const char*)info : "no car", fromPkg);
}

// UserProfileChangeChecker::Capture 0x800d7654 (PC: the ctor's 0x565b60 + 0x4ab120): the profile
// as it would be saved, once until IsDifferent releases it.
static void profile_capture(void) {
	if (s_profileCapture)
		return;
	s_profileCapture = (u8*)malloc(UP_STATE_SIZE);
	if (s_profileCapture)
		memcpy(s_profileCapture, g_userProfile.state, UP_STATE_SIZE);
}

// IsDifferent 0x800d76e8 (PC 0x4c9570): whether the profile changed since; releases the capture.
// True when nothing was captured.
static bool profile_is_different(void) {
	if (!s_profileCapture)
		return true;
	const bool diff = memcmp(s_profileCapture, g_userProfile.state, UP_STATE_SIZE) != 0;
	free(s_profileCapture);
	s_profileCapture = NULL;
	return diff;
}

#define GS_HEADER        0xFAC7F994u // GarageCategoryHeading
#define GS_STOCK_BUTTON  0x2C7D911Eu // CustomizeButton (FENG_BUTTON1)
#define GS_STOCK_LABEL   0xA936C3A2u // its label, PC_CHANGE_TO_STOCK
#define GS_MSG_LEFT      0x9120409Eu
#define GS_MSG_RIGHT     0xB5971BF1u
#define GS_MSG_ACCEPT    0x0C407210u
#define GS_MSG_BACK      0x911AB364u
#define GS_MSG_BUTTON1   0xC519BFC0u
#define GS_MSG_HELP      0xC519BFC3u
#define GS_MSG_MAKE_STOCK 0xAABBCCDDu
#define GS_MSG_SAVED     0x12341110u
#define GS_MSG_DONE      0x12342220u
#define GS_MAX_CATEGORIES 5

typedef struct {        // the category node (0x18 bytes)
	int id;             // +0x08 ePartsCategory
	u32 lang;           // +0x0c its name, a language hash
	bool newly;         // +0x10 newly unlocked
	const char* pkg;    // +0x14 the package it opens
} GsCategory;

static struct {
	TScroller ts;                          // +0x48 ("master_thumb", "thumb")
	GsCategory cat[GS_MAX_CATEGORIES];     // +0x40 list
	int count, cur;                        // +0x3c the current one
	bool backPending;                      // +0x84
	bool done;
	const char* to;                        // the package switched to
} s_gs;

// AddCategory 0x80115cc0: a thumbnail (not locked, pulsing) with its texture, and the node.
static void gs_add_category(int id, u32 lang, const char* tex, const char* pkg, bool newly) {
	if (s_gs.count >= GS_MAX_CATEGORIES)
		return;
	const int o = ts_add_node(&s_gs.ts, (u32)id, false, true);
	if (o >= 0 && tex)
		g_texSet[o] = cp_hash(tex);
	s_gs.cat[s_gs.count++] = (GsCategory){ id, lang, newly, pkg };
}

// RedrawHeader 0x80115e20: the category's name on GarageCategoryHeading, and its newly-unlocked
// icon.
static void gs_redraw_header(void) {
	const GsCategory* c = &s_gs.cat[s_gs.cur];
	fe_set_language_at(fe_find_object(GS_HEADER), c->lang);
	gmgr_set_newly_unlocked(c->newly);
}

// ScrollPartsCategory 0x80115d4c: the previous or next category, no wrap; the strip, the header
// and TranslateLeftRightIntoSound(msg, 8, 9).
static void gs_scroll(u32 msg) {
	const int was = s_gs.cur;
	if (msg == GS_MSG_LEFT && s_gs.cur > 0)
		s_gs.cur--;
	else if (msg == GS_MSG_RIGHT && s_gs.cur + 1 < s_gs.count)
		s_gs.cur++;
	if (s_gs.cur == was)
		return;
	ts_set_desired(&s_gs.ts, (u32)s_gs.cat[s_gs.cur].id);
	gs_redraw_header();
	fesound_event(msg == GS_MSG_LEFT ? FE_SOUND_BROWSER_LEFT : FE_SOUND_BROWSER_RIGHT);
	ulog("GarageScreen: category %d (%s)", s_gs.cat[s_gs.cur].id, s_gs.cat[s_gs.cur].pkg);
}

// The parts browser's screens the port has (run_parts_browser switches between them); a move to
// any other stays on the screen it came from and logs "not yet".
static bool parts_screen_ported(const char* pkg) {
	return pkg && (strcmp(pkg, "MU_Garage.fng") == 0 || strcmp(pkg, "MU_GaragePartsChooseVisual.fng") == 0 ||
	               strcmp(pkg, "MU_GaragePartsCategoryVisual.fng") == 0 ||
	               strcmp(pkg, "MU_GaragePartsBrowser.fng") == 0 ||
	               strcmp(pkg, "MU_GarageRimsBrandBrowser.fng") == 0 ||
	               strcmp(pkg, "MU_GarageRimsStyleBrowser.fng") == 0 ||
	               strcmp(pkg, "MU_GarageRimsBrowser.fng") == 0 ||
	               strcmp(pkg, "MU_GarageAccessoriesCategory.fng") == 0 ||
	               strcmp(pkg, "MU_GaragePaintMod.fng") == 0 || strcmp(pkg, "PC_ColorPicker.fng") == 0 ||
	               strcmp(pkg, "MU_GarageDecals_Zone.fng") == 0 || strcmp(pkg, "MU_GarageDecals_Size.fng") == 0 ||
	               strcmp(pkg, "MU_GarageDecals_Slot.fng") == 0 || strcmp(pkg, "MU_GarageDecals_Brand.fng") == 0 ||
	               strcmp(pkg, "MU_GarageVinylLayerV2.fng") == 0 || strcmp(pkg, "MU_GarageVinylType.fng") == 0 ||
	               strcmp(pkg, "MU_GarageVinylGroup.fng") == 0 || strcmp(pkg, "MU_GarageVinylBrowser.fng") == 0 ||
	               strcmp(pkg, "MU_GaragePerformanceCategory.fng") == 0 ||
	               strcmp(pkg, "MU_GaragePerformanceTuner.fng") == 0 ||
	               strcmp(pkg, "MU_GaragePerformanceBrand.fng") == 0 ||
	               strcmp(pkg, "MU_PerformanceStats.fng") == 0 || strcmp(pkg, "MU_GaragePresets.fng") == 0 ||
	               strcmp(pkg, "MU_UG_TradeCareerCar.fng") == 0 || strcmp(pkg, "MU_UG_TradeCarConfirm.fng") == 0);
}

// MoveForwardPackage 0x80115e74: the category is remembered; with a package, MU_Garage.fng goes on
// the list (presets: SetPresetBrowserModeSave 0x800f46d0 for 3, Load 0x800f46dc for 2) and the
// package is switched to.
// GaragePresetsScreen's PresetBrowserMode (r13-0x72e0): 0 store (category 3), 1 restore (2).
static int s_presetBrowserMode;

static void gs_move_forward(void) {
	const GsCategory* c = &s_gs.cat[s_gs.cur];
	s_lastPartsCategory = c->id;
	if (!c->pkg)
		return;
	if (!parts_screen_ported(c->pkg)) {
		ulog("GarageScreen: MoveForwardPackage -> %s%s -- not yet", c->pkg,
		     c->id == 3 ? " (presets: save)" : c->id == 2 ? " (presets: load)" : "");
		return;
	}
	if (c->id == 3)
		s_presetBrowserMode = 0; // SetPresetBrowserModeSave
	else if (c->id == 2)
		s_presetBrowserMode = 1; // SetPresetBrowserModeLoad
	gmgr_push_screen("MU_Garage.fng");
	s_gs.to = c->pkg;
	s_gs.done = true;
}

// MoveBackPackage 0x80115ef0: the icon off, the screen it came from popped and switched to, the
// mode 0.
static void gs_move_back(void) {
	gmgr_set_newly_unlocked(false);
	s_gs.to = gmgr_pop_screen();
	g_browserMode = 0;
	s_gs.done = true;
}

// NotificationMessage 0x80115f48 (PC 0x505330).
static void gs_message(u32 msg) {
	if (s_gs.backPending) {
		// MemCardCheck.fng is never pushed in the port.
		if (msg == 0xC98356BAu) {
			gs_move_back();
			s_gs.backPending = false;
		}
		return;
	}
	switch (msg) {
	case GS_MSG_MAKE_STOCK: { // FECarConfig::MakeStock 0x800b9f14 = SetDefaults(its car type, its handle)
		u8* cfg = s_gmgr.editing;
		const u8* info = cfg ? cp_car_type_info(g_globalB, g_globalBLen, rd32le(cfg + 8)) : NULL;
		if (info && ri_set_defaults(g_globalB, g_globalBLen, cfg, (int)rd32le(info + 0xc50), rd32le(cfg + 0x344)))
			ulog("GarageScreen: %s made stock", (const char*)info);
		gmgr_set_editing_car(cfg);
		gmgr_sync_actual_to_editing();
		break;
	}
	case GS_MSG_ACCEPT:
		gs_move_forward();
		break;
	case GS_MSG_SAVED: // FinishProfileAutoSave 0x800d79e4 is an empty function
	case GS_MSG_DONE:
		s_gs.backPending = true;
		break;
	case GS_MSG_BACK:
		if (profile_is_different()) {
			// StartProfileAutoSave(this, 0x12341110, 1); the PC's 0x4c96f0 writes the autosave
			// (0x41d8a0), then the config file (0x41c7a0), then sends 0x12341110 here.
			const bool ok = up_write_autosave(&g_userProfile);
			ulog("GarageScreen: the profile changed -- autosave %s", ok ? "written" : "NOT WRITTEN");
			opt_write("GarageScreen autosave, 0x4c96f0");
			gs_message(GS_MSG_SAVED);
		} else
			s_gs.backPending = true;
		break;
	case GS_MSG_LEFT:
	case GS_MSG_RIGHT:
		gs_scroll(msg);
		break;
	case GS_MSG_HELP: { // GC 0x80116178: HELP_Generic.fng (InfoDialog). PORT: the PC's own
		// context help (0x4dcfd0, PC_ContextHelp.fng) is #94, not this.
		// The text: the career's 0xBA52BDE1 (DAT_8033c38c 1), else by GarageManager::GetPrevScreen
		// 0x801150b4 (the newest listed package): MU_MainMenuCarCustomize.fng 0x73A2DBF9, others
		// 0x59679D4B (English reads the same for both).
		const char* prev = s_gmgr.count ? s_gmgr.screen[s_gmgr.count - 1] : NULL;
		const u32 text = g_majorMode == 1 ? 0xBA52BDE1u
			: prev && !strcasecmp(prev, "MU_MainMenuCarCustomize.fng") ? 0x73A2DBF9u : 0x59679D4Bu;
		help_dialog_open(&text, 1, 0, 0);
		break;
	}
	case GS_MSG_BUTTON1: // "change to stock", not in the career
		if (g_browserMode != 1) {
			const DialogConfig cfg = { 0x76F0458Fu, 0xF770u, GS_MSG_MAKE_STOCK, 0x61Cu, 0, 0, DLG_BUTTON2 };
			dialog_open("GenericDialog.fng", &cfg, NULL);
		}
		break;
	case 0xC98356BAu: { // the tick: ThumbnailScroller::Update (CheckForMouseButtonOver: no mouse)
		static u64 last;
		const u64 now = osGetTime();
		float dt = last ? (float)(now - last) / 1000.0f : 0.0f;
		last = now;
		if (dt > 0.1f)
			dt = 0.1f;
		ts_update(&s_gs.ts, dt);
		break;
	}
	default:
		break;
	}
}

// The frame loop the parts browser's category screens share (GarageScreen,
// GarageChooseVisualCategoryScreen): FEng hands the screen its pad messages (left, right, accept,
// back, FENG_BUTTON1, help; a screen ignores the ones it has no case for) and, every frame, the
// tick 0xC98356BA. Their NotifySoundMessage is FilterSoundForBrowser (0x801060d8), which drops
// the menu-move sounds only, so A and B sound MENU_SELECT and MENU_BACK. Runs until *done; false
// when the app is closing.
static bool parts_screen_loop(C3D_RenderTarget* top, C3D_RenderTarget* bot, void (*message)(u32),
                              const bool* done) {
	layout_screen();
	g_optionCount = 0;
	bool alive = false;
	while ((alive = aptMainLoop()) && !*done) {
		hidScanInput();
		const u32 down = fe_keys_down();
		fe_tick();
		u32 m;
		int from;
		while (fes_pop_game_message(&g_fes, &m, &from))
			message(m);
		if (g_dlg.open) {
			const u32 answer = dialog_frame(down);
			if (answer)
				message(answer);
		} else {
			if (down & KEY_LEFT)
				message(GS_MSG_LEFT);
			if (down & KEY_RIGHT)
				message(GS_MSG_RIGHT);
			if (down & KEY_A) {
				fesound_event(FE_SOUND_MENU_SELECT);
				message(GS_MSG_ACCEPT);
			}
			if (down & KEY_B) {
				fesound_event(FE_SOUND_MENU_BACK);
				message(GS_MSG_BACK);
			}
			if (down & KEY_X) // FENG_BUTTON1: the GameCube's X (ScannerConfigTable 0x8029e138, see pad_glyph)
				message(GS_MSG_BUTTON1);
			if (down & KEY_L) // the shoulders: 0x5073EF13 / 0xD9FEEC59 (the vinyl layer screen's swaps)
				message(0x5073EF13u);
			if (down & KEY_R)
				message(0xD9FEEC59u);
			if (down & KEY_ZL) { // PORT: the help key ($JOY_EVENT_FENG_HELP$)
				// The screen's own case first (GarageScreen's InfoDialog), then MenuScreen::
				// BaseNotify's: the screen table's text for the package, when it has one.
				message(GS_MSG_HELP);
				if (!g_dlg.open)
					screen_help(g_screenNameL[0]);
			}
		}
		message(0xC98356BAu);
		while (fes_pop_game_message(&g_fes, &m, &from))
			message(m);
		frame_begin(top, bot);
		draw_backdrop();
		C2D_SceneBegin(bot);
		draw_menu_bg();
		hbb_draw();
		draw_screen();
		dialog_draw();
		frame_end();
	}
	if (g_dlg.open)
		dialog_pop();
	return alive;
}

// FECareerManager's UnlockTeller (+0x1388): its flags at +4 (GC 0x80324a48, PC 0x760284), and
// whether any of the five words at +8..+0x18 is set or the flags have 0x1000 -- the "anything new"
// test GarageScreen's and GarageChooseVisualCategoryScreen's ctors make.
static u32 teller_flags(void) {
	return rd32le(g_userProfile.state + UP_S_CAREER + 0x1388 + 4);
}

static bool teller_any_new(void) {
	const u8* teller = g_userProfile.state + UP_S_CAREER + 0x1388;
	bool any = (teller_flags() & 0x1000) != 0;
	for (int k = 0; k < 5; k++)
		any = any || rd32le(teller + 8 + 4 * k) != 0;
	return any;
}

// ---- UnlockTeller's style-unlocked vinyl bits (GC Speed.elf, UnlockTeller.cpp) ----
// AddStyleRewards 0x800ac5c8 clears +0x08..+0x18 each post-race, then for each style reward the
// race's points newly reach: type 0 -> SetVinylGroupNewlyStyleUnlocked 0x801b932c (the group's bit
// GetVinylGroupUnlockBits 0x801b91d8 in +0x08 for groups 0..10, +0x0c for 11..), type 2 ->
// SetSingleVinylNewlyStyleUnlocked 0x801b9258 (StyleRewardToShiftBits 0x80351610, 85 entries that
// __static_initialization_and_destruction_0 0x801ba210 builds: {bStringHash(name), word, shift};
// word 0 / 1 / 2 is +0x10 / +0x14 / +0x18). IsSingleVinylNewlyUnlocked 0x801b986c reads them back,
// a car's <car>_BODY_<n> vinyl (IsBodyVinyl 0x801b9770) as ALLCARS_BODY_<n>.
static const struct { const char* name; u8 word, shift; } k_tellerShift[85] = {
	{ "ALLCARS_BODY_1", 0, 1 },
	{ "ALLCARS_BODY_2", 0, 2 },
	{ "ALLCARS_BODY_3", 0, 3 },
	{ "ALLCARS_BODY_4", 0, 4 },
	{ "ALLCARS_BODY_5", 0, 5 },
	{ "5ZIGEN", 0, 6 },
	{ "ADVANCEDCLUTCH", 0, 7 },
	{ "AEM", 0, 8 },
	{ "ALPINE", 0, 9 },
	{ "APEX", 0, 10 },
	{ "APEXI", 0, 11 },
	{ "AROSPEED", 0, 12 },
	{ "AUDIOBAHN", 0, 13 },
	{ "BBS", 0, 14 },
	{ "BILSTEIN", 0, 15 },
	{ "BORLA", 0, 16 },
	{ "BREMBO", 0, 17 },
	{ "DCSPORTS", 0, 18 },
	{ "EIBACHSPRINGS", 0, 19 },
	{ "ENKEI", 0, 20 },
	{ "GREDDY", 0, 21 },
	{ "HR", 0, 22 },
	{ "HKS", 0, 23 },
	{ "HPRACING", 0, 24 },
	{ "INJEN", 0, 25 },
	{ "JACKSONRACING", 0, 26 },
	{ "KNENGINEERING", 0, 27 },
	{ "KENWOOD", 0, 28 },
	{ "KEYSTONE", 0, 29 },
	{ "KONI", 0, 30 },
	{ "KONIG", 0, 31 },
	{ "KVRPERFORMANCE", 1, 1 },
	{ "KYB", 1, 2 },
	{ "MOMO", 1, 3 },
	{ "NEUSPEED", 1, 4 },
	{ "NITROUSEXPRESS", 1, 5 },
	{ "NOS", 1, 6 },
	{ "OZ", 1, 7 },
	{ "PIAA", 1, 8 },
	{ "PLASMAGLOW", 1, 9 },
	{ "RACINGHART", 1, 10 },
	{ "SCORPION", 1, 11 },
	{ "SKUNK2", 1, 12 },
	{ "SPARCO", 1, 13 },
	{ "STILLEN", 1, 14 },
	{ "STREETGLOW", 1, 15 },
	{ "EUROLITE", 1, 16 },
	{ "TOYOTIRES", 1, 17 },
	{ "TURBONETICS", 1, 18 },
	{ "TYC", 1, 19 },
	{ "VENOM", 1, 20 },
	{ "WILLWOOD", 1, 21 },
	{ "WOLFRACEWHEELS", 1, 22 },
	{ "YOKOHAMA", 1, 23 },
	{ "ABSDYNAMICS", 1, 24 },
	{ "CLUTCHMASTERS", 1, 25 },
	{ "HENSHINAUTO", 1, 26 },
	{ "JSPAMERICA", 1, 27 },
	{ "EXTREMEDIMENSIONS", 1, 28 },
	{ "KUMOTIRES", 1, 29 },
	{ "STUFF_VINYL", 1, 30 },
	{ "AUTOZONE_VINYL", 1, 31 },
	{ "HEIRO_VINYL", 2, 1 },
	{ "CUSTOM6", 2, 2 },
	{ "CUSTOM5", 2, 3 },
	{ "CUSTOM10", 2, 4 },
	{ "CUSTOM14", 2, 5 },
	{ "CUSTOM9", 2, 6 },
	{ "CUSTOM7", 2, 7 },
	{ "CUSTOM17", 2, 8 },
	{ "CUSTOM20", 2, 9 },
	{ "CUSTOM21", 2, 10 },
	{ "CUSTOM22", 2, 11 },
	{ "CUSTOM2", 2, 12 },
	{ "CUSTOM1", 2, 13 },
	{ "CUSTOM3", 2, 14 },
	{ "CUSTOM4", 2, 15 },
	{ "CUSTOM8", 2, 16 },
	{ "CUSTOM12", 2, 17 },
	{ "CUSTOM13", 2, 18 },
	{ "CUSTOM15", 2, 19 },
	{ "CUSTOM16", 2, 20 },
	{ "CUSTOM18", 2, 21 },
	{ "CUSTOM19", 2, 22 },
	{ "CUSTOM23", 2, 23 },
};

static u8* teller_base(void) {
	return g_userProfile.state + UP_S_CAREER + 0x1388;
}

static void teller_or(int off, u32 bits) {
	u8* t = teller_base();
	wr32le(t + off, rd32le(t + off) | bits);
}

// The AddStyleRewards clear of +0x08..+0x18.
static void teller_clear_style(void) {
	for (int off = 8; off <= 0x18; off += 4)
		wr32le(teller_base() + off, 0);
}

static int teller_shift_index(u32 hash) {
	static u32 s_hash[85];
	static bool s_built;
	if (!s_built) {
		for (int i = 0; i < 85; i++)
			s_hash[i] = cp_hash(k_tellerShift[i].name);
		s_built = true;
	}
	for (int i = 0; i < 85; i++)
		if (s_hash[i] == hash && k_tellerShift[i].word <= 2)
			return i;
	return -1;
}

static void teller_set_single_vinyl(u32 hash) {
	const int i = teller_shift_index(hash);
	if (i >= 0)
		teller_or(0x10 + 4 * k_tellerShift[i].word, 1u << (k_tellerShift[i].shift & 31));
}

// SetVinylGroupNewlyStyleUnlocked: the reward's key names a group (an unknown one is group 0, as
// retail's chain leaves it); LIGHTNINGHOODS (10) has level 1 only.
static void teller_set_vinyl_group(u32 hash, int level) {
	static const char* const k_names[15][3] = {
		{ "TEAR1", "TEAR2", "TEAR3" }, { "TEARHOODS1", "TEARHOODS2", "TEARHOODS3" },
		{ "STRIPES1", "STRIPES2", "STRIPES3" }, { "STRIPESHOOD1", "STRIPESHOOD2", NULL },
		{ "SPLASH1", "SPLASH2", "SPLASH3" }, { "MODERN1", "MODERN2", "MODERN3" },
		{ "MODERNHOOD1", "MODERNHOOD2", "MODERNHOOD3" }, { "FLAMES1", "FLAMES2", "FLAMES3" },
		{ "FLAMESHOOD1", "FLAMESHOOD2", "FLAMESHOOD3" }, { "LIGHTNING1", "LIGHTNING2", "LIGHTNING3" },
		{ "LIGHTNINGHOODS1", NULL, NULL }, { "FLAGS1", "FLAGS2", "FLAGS3" },
		{ "TRIBAL1", "TRIBAL2", "TRIBAL3" }, { "TRIBALHOOD1", "TRIBALHOOD2", "TRIBALHOOD3" },
		{ "WILD1", "WILD2", "WILD3" },
	};
	int g = 0;
	for (int k = 0; k < 15 && !g; k++)
		for (int l = 0; l < 3; l++)
			if (k_names[k][l] && cp_hash(k_names[k][l]) == hash) {
				g = k;
				break;
			}
	if (g == 10 && level >= 2)
		return;
	if (g < 0xb)
		teller_or(8, 1u << ((level + g * 3) & 31));
	else
		teller_or(0xc, 1u << ((level + (g - 0xb) * 3) & 31));
}

// IsBodyVinyl 0x801b9770: n (1..5) when `hash` is some car type's <car>_BODY_<n>, else 0.
static int teller_body_vinyl(u32 hash) {
	static const char* const k_body[5] = { "_BODY_1", "_BODY_2", "_BODY_3", "_BODY_4", "_BODY_5" };
	for (int t = 0; t <= 0x22; t++) {
		const u8* info = cp_car_type_info_at(g_globalB, g_globalBLen, t);
		if (!info)
			continue;
		char name[33];
		memcpy(name, info, 32);
		name[32] = 0;
		const u32 seed = cp_hash(name);
		for (int n = 0; n < 5; n++)
			if (hash == cp_hash_seeded(k_body[n], seed))
				return n + 1;
	}
	return 0;
}

// IsVinylNewlyUnlockedSingle 0x800f3174 -> IsSingleVinylNewlyUnlocked.
static bool teller_single_vinyl_newly(u32 hash) {
	const int n = teller_body_vinyl(hash);
	if (n) {
		char reward[16];
		snprintf(reward, sizeof reward, "ALLCARS_BODY_%d", n);
		hash = cp_hash(reward);
	}
	const int i = teller_shift_index(hash);
	return i >= 0 && (rd32le(teller_base() + 0x10 + 4 * k_tellerShift[i].word) & (1u << (k_tellerShift[i].shift & 31))) != 0;
}

// GarageScreen on MU_Garage.fng, after launch_parts_browser or back from a category screen.
// Returns false when the app is closing; *to is the package switched to (MoveBackPackage's popped
// one, or MoveForwardPackage's category screen).
static bool run_garage_screen(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	if (!load_screen("MU_Garage.fng"))
		return true;
	memset(&s_gs, 0, sizeof s_gs);
	ts_init(&s_gs.ts, "master_thumb", "thumb");
	// GarageMain.fng and MU_HorizontalBrowserBack.fng pushed when they are not; the stats shown,
	// the customize colours.
	gm_push();
	hbb_push();
	gm_send(GM_MSG_SHOW_STATS);
	hbb_send(HBB_MSG_CUSTOMIZE_COLOR);
	const u32 flags = teller_flags();
	const bool any = teller_any_new();
	const bool visualNew = (g_browserMode == 1 && (flags & 2)) || any;
	const bool perfNew = g_browserMode == 1 && (flags & 1);
	gs_add_category(0, 0x80F95BD3u, "BROWSER_VISUAL", "MU_GaragePartsChooseVisual.fng", visualNew);
	gs_add_category(1, 0x02D0E7F1u, "BROWSER_PERFORMANCE", "MU_GaragePerformanceCategory.fng", perfNew);
	if (g_browserMode != 1) {
		gs_add_category(2, 0xD730CA44u, "BROWSER_PRESETS", "MU_GaragePresets.fng", false);
		gs_add_category(3, 0xAC20C713u, "BROWSER_PRESETS", "MU_GaragePresets.fng", false);
	} else
		gs_add_category(4, 0x55DA25C5u, "BROWSER_TRADE_IN", "MU_UG_TradeCareerCar.fng", false);
	s_gs.cur = 0;
	for (int k = 0; k < s_gs.count; k++)
		if (s_gs.cat[k].id == s_lastPartsCategory)
			s_gs.cur = k;
	ts_snap(&s_gs.ts, (u32)s_gs.cat[s_gs.cur].id);
	gs_redraw_header();
	miniworld_stop_looking_at_parts(); // CarViewer::StopLookingAtParts(0) 0x800bf684
	profile_capture();
	fe_set_visible(GS_STOCK_BUTTON, g_browserMode != 1);
	fe_set_visible(GS_STOCK_LABEL, g_browserMode != 1);
	ulog("GarageScreen: MU_Garage.fng, mode %d, %d categories, category %d%s%s", g_browserMode, s_gs.count,
	     s_gs.cat[s_gs.cur].id, visualNew ? ", visual new" : "", perfNew ? ", performance new" : "");
	const bool alive = parts_screen_loop(top, bot, gs_message, &s_gs.done);
	*to = s_gs.to;
	if (s_gs.done)
		ulog("GarageScreen: -> %s", s_gs.to ? s_gs.to : "(none)");
	return alive;
}

// ---- GarageChooseVisualCategoryScreen: the Visual category's screen (TASKS.md #70) -----------
// GC Speed.elf (MU_GaragePartsChooseVisual.fng): CreateGarageVisualCategoryScreen 0x801162f4,
// ctor 0x8011641c, AddCategory 0x80116938, ScrollPartsCategory 0x801169c4, RedrawHeader 0x80116a98,
// MoveForwardPackage 0x80116b7c, MoveBackPackage 0x80116cf4, NotificationMessage 0x80116d38,
// NotifySoundMessage 0x8012eaf0 (FilterSoundForBrowser), ResetLastChosenVisualCategory 0x801177d0.
// GarageManager::PopAllScreensOfCertainName 0x801150e0.
// Body opens GarageCategoryVisual, Rims GarageRimsBrandBrowser, Accessories
// GarageChooseAccessoryCategoryScreen, Paint GaragePaintModScreen, Decals GarageDecalsZone, Vinyl
// GarageNewVinylScreen (below).

#define GV_HEADER  0x4AB1E821u // VisualCategoryHeading
#define GV_LOCKED  0xA8A3681Au // LockedIcon
#define GV_MAX_CATEGORIES 6

static int s_lastVisualPartsCategory; // LastChosenVisualPartsCategory r13-0x720c (0x803c14b4)
static int s_lastVisualCategory;      // LastChosenVisualCategory r13-0x7210 (0x803c14b0)

static struct {
	TScroller ts;                          // +0x48 ("master_thumb", "thumb")
	GsCategory cat[GV_MAX_CATEGORIES];     // +0x40 list (eVisualCategory, language, package, newly)
	int count, cur;                        // +0x3c the current one
	bool vinylLocked;                      // +0x84
	bool bodyLocked, accessoriesLocked, rimsLocked; // +0x88, +0x8c, +0x90: the ctor sets them 0
	bool done;
	const char* to;
} s_gv;

// GarageManager::PopAllScreensOfCertainName 0x801150e0: every entry of that name off the list
// (no message to MU_HorizontalBrowserBack.fng).
static void gmgr_pop_all_named(const char* pkg) {
	int n = 0;
	for (int k = 0; k < s_gmgr.count; k++)
		if (strcmp(s_gmgr.screen[k], pkg) != 0)
			s_gmgr.screen[n++] = s_gmgr.screen[k];
	s_gmgr.count = n;
}

// AddCategory 0x80116938: as GarageScreen's (a pulsing, unlocked thumbnail with its texture).
static void gv_add_category(int id, u32 lang, const char* tex, const char* pkg, bool newly) {
	if (s_gv.count >= GV_MAX_CATEGORIES)
		return;
	const int o = ts_add_node(&s_gv.ts, (u32)id, false, true);
	if (o >= 0 && tex)
		g_texSet[o] = cp_hash(tex);
	s_gv.cat[s_gv.count++] = (GsCategory){ id, lang, newly, pkg };
}

// Whether category `id` is locked (MoveForwardPackage's and RedrawHeader's test).
static bool gv_locked(int id) {
	return (id == 5 && s_gv.vinylLocked) || (id == 2 && s_gv.accessoriesLocked) ||
	       (id == 1 && s_gv.rimsLocked) || (id == 0 && s_gv.bodyLocked);
}

// RedrawHeader 0x80116a98: the category's name on VisualCategoryHeading, LockedIcon shown for a
// locked one, and the newly-unlocked icon.
static void gv_redraw_header(void) {
	const GsCategory* c = &s_gv.cat[s_gv.cur];
	fe_set_language_at(fe_find_object(GV_HEADER), c->lang);
	fe_set_visible(GV_LOCKED, gv_locked(c->id));
	gmgr_set_newly_unlocked(c->newly);
}

// ScrollPartsCategory 0x801169c4: as GarageScreen's (no wrap, sounds 8 / 9).
static void gv_scroll(u32 msg) {
	const int was = s_gv.cur;
	if (msg == GS_MSG_LEFT && s_gv.cur > 0)
		s_gv.cur--;
	else if (msg == GS_MSG_RIGHT && s_gv.cur + 1 < s_gv.count)
		s_gv.cur++;
	if (s_gv.cur == was)
		return;
	ts_set_desired(&s_gv.ts, (u32)s_gv.cat[s_gv.cur].id);
	gv_redraw_header();
	fesound_event(msg == GS_MSG_LEFT ? FE_SOUND_BROWSER_LEFT : FE_SOUND_BROWSER_RIGHT);
	ulog("GarageChooseVisualCategoryScreen: category %d (%s)", s_gv.cat[s_gv.cur].id, s_gv.cat[s_gv.cur].pkg);
}

// MoveForwardPackage 0x80116b7c: the category remembered; a locked one sounds trigger 7; else body
// resets LastChosenVisualCategory, rims look at the installed rim (CarViewer::SetLookAtPart), and
// with a package the category's trigger sounds (0x33 body, 0x34 rims, 0x35 accessories, 0x36 paint,
// 0x3d decals, 0x3e vinyl), this screen goes on the list and the package is switched to.
static int part_list_slot(int category); // the GarageCategoryVisual section's, below
static void gv_move_forward(void) {
	static const int k_trigger[GV_MAX_CATEGORIES] = { 0x33, 0x34, 0x35, 0x36, 0x3d, 0x3e };
	const GsCategory* c = &s_gv.cat[s_gv.cur];
	s_lastVisualPartsCategory = c->id;
	if (gv_locked(c->id)) {
		fesound_trigger(7);
		return;
	}
	if (c->id == 0)
		s_lastVisualCategory = 0; // ResetLastChosenVisualCategory
	else if (c->id == 1) // CarViewer::SetLookAtPart(FindPartListForCategory(7) slot, the installed rim, 0)
		miniworld_set_lookat_part(part_list_slot(7));
	if (!c->pkg)
		return;
	if (!parts_screen_ported(c->pkg)) {
		ulog("GarageChooseVisualCategoryScreen: MoveForwardPackage -> %s -- not yet", c->pkg);
		return;
	}
	fesound_trigger(c->id >= 0 && c->id < GV_MAX_CATEGORIES ? k_trigger[c->id] : 0);
	gmgr_push_screen("MU_GaragePartsChooseVisual.fng");
	s_gv.to = c->pkg;
	s_gv.done = true;
}

// MoveBackPackage 0x80116cf4: the newest entry popped, and MU_Garage.fng switched to.
static void gv_move_back(void) {
	gmgr_pop_screen();
	s_gv.to = "MU_Garage.fng";
	s_gv.done = true;
}

// NotificationMessage 0x80116d38: no FENG_BUTTON1 or help case.
static void gv_message(u32 msg) {
	switch (msg) {
	case GS_MSG_LEFT:
	case GS_MSG_RIGHT:
		gv_scroll(msg);
		break;
	case GS_MSG_ACCEPT:
		s_lastVisualPartsCategory = s_gv.cat[s_gv.cur].id;
		gv_move_forward();
		break;
	case GS_MSG_BACK:
		gv_move_back();
		break;
	case 0xC98356BAu: { // the tick: ThumbnailScroller::Update, CheckForMouseButtonOver (no mouse), RedrawHeader
		static u64 last;
		const u64 now = osGetTime();
		float dt = last ? (float)(now - last) / 1000.0f : 0.0f;
		last = now;
		if (dt > 0.1f)
			dt = 0.1f;
		ts_update(&s_gv.ts, dt);
		gv_redraw_header();
		break;
	}
	default:
		break;
	}
}

// GarageChooseVisualCategoryScreen on MU_GaragePartsChooseVisual.fng. Returns false when the app
// is closing; *to is the package switched to.
static bool run_visual_screen(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	if (!load_screen("MU_GaragePartsChooseVisual.fng"))
		return true;
	memset(&s_gv, 0, sizeof s_gv);
	ts_init(&s_gv.ts, "master_thumb", "thumb");
	// +0x84: in Customize, the vinyls are locked when none is (AreAnyVinylsUnlocked(false)).
	if (g_browserMode == 2) {
		const u8* info = s_gmgr.editing ? cp_car_type_info(g_globalB, g_globalBLen, rd32le(s_gmgr.editing + 8)) : NULL;
		s_gv.vinylLocked = !unl_any_vinyls_unlocked(g_userProfile.state, info ? (const char*)info : NULL);
	}
	hbb_push();
	hbb_send(HBB_MSG_CUSTOMIZE_COLOR);
	hbb_send(0x50FE8C15u); // the level icons, level 0
	const u32 flags = teller_flags();
	const bool vinylNew = teller_any_new();
	if (g_browserMode == 1) {
		gv_add_category(0, 0x001371ADu, "VISUAL_PART_BODY", "MU_GaragePartsCategoryVisual.fng", (flags & 0x8) != 0);
		gv_add_category(1, 0x001C1F5Au, "VISUAL_PART_RIMS", "MU_GarageRimsBrandBrowser.fng", (flags & 0x100) != 0);
		gv_add_category(2, 0xA12C3D13u, "VISUAL_PART_ACCESSORIES", "MU_GarageAccessoriesCategory.fng", (flags & 0x10) != 0);
		gv_add_category(3, 0x0377653Bu, "VISUAL_PART_PAINT", "MU_GaragePaintMod.fng", (flags & 0x20) != 0);
		gv_add_category(4, 0x56AB04CBu, "VISUAL_PART_DECALS", "MU_GarageDecals_Zone.fng", (flags & 0x40) != 0);
		gv_add_category(5, 0x03E871F1u, "VISUAL_PART_VINYL", "MU_GarageVinylLayerV2.fng", vinylNew);
	} else {
		if (!s_gv.bodyLocked)
			gv_add_category(0, 0x001371ADu, "VISUAL_PART_BODY", "MU_GaragePartsCategoryVisual.fng", false);
		if (!s_gv.rimsLocked)
			gv_add_category(1, 0x001C1F5Au, "VISUAL_PART_RIMS", "MU_GarageRimsBrandBrowser.fng", false);
		if (!s_gv.accessoriesLocked)
			gv_add_category(2, 0xA12C3D13u, "VISUAL_PART_ACCESSORIES", "MU_GarageAccessoriesCategory.fng", false);
		gv_add_category(3, 0x0377653Bu, "VISUAL_PART_PAINT", "MU_GaragePaintMod.fng", false);
		gv_add_category(4, 0x56AB04CBu, "VISUAL_PART_DECALS", "MU_GarageDecals_Zone.fng", false);
		if (!s_gv.vinylLocked)
			gv_add_category(5, 0x03E871F1u, "VISUAL_PART_VINYL", "MU_GarageVinylLayerV2.fng", vinylNew);
	}
	s_gv.cur = 0;
	for (int k = 0; k < s_gv.count; k++)
		if (s_gv.cat[k].id == s_lastVisualPartsCategory)
			s_gv.cur = k;
	ts_snap(&s_gv.ts, (u32)s_gv.cat[s_gv.cur].id);
	gv_redraw_header();
	miniworld_set_car_speed_cruising();
	gmgr_pop_all_named("MU_GarageVinylLayerV2.fng");
	gmgr_pop_all_named("MU_GaragePartsChooseVisual.fng");
	ulog("GarageChooseVisualCategoryScreen: mode %d, %d categories, category %d%s", g_browserMode, s_gv.count,
	     s_gv.cat[s_gv.cur].id, s_gv.vinylLocked ? ", vinyls locked (none unlocked)" : "");
	const bool alive = parts_screen_loop(top, bot, gv_message, &s_gv.done);
	*to = s_gv.to;
	if (s_gv.done)
		ulog("GarageChooseVisualCategoryScreen: -> %s", s_gv.to ? s_gv.to : "(none)");
	return alive;
}

// ---- GarageCategoryVisual: Visual's Body screen (TASKS.md #70) ---------------------------------
// GC Speed.elf (MU_GaragePartsCategoryVisual.fng): CreateGarageCategoryVisual 0x80116e08, ctor
// 0x80116ee8, AddPickable 0x801177dc, RedrawHeading 0x80117870, RefreshGrayedThumbsForWidebodyConflict
// 0x80117948, ScrollPickables 0x801179e0, GetNumPartsAvailable 0x80117ab4, AnyPartsToChooseFrom
// 0x80117b48, MoveForwardPackage 0x80117b78, MoveBackPackage 0x80117c44, NotificationMessage
// 0x80117c84, NotifySoundMessage 0x8012eba4 (FilterSoundForBrowser); FindPartListForCategory
// 0x8011627c on MapTable (0x80341318, 13 rows of 0x1c filled by the TU's static init 0x80129e90
// from 0x8027d7a4..; row 11 is built in code at 0x8012a368); IsWideBodyInstalled 0x80116e40;
// SetupPartsBrowser 0x8011a2a4. A pickable opens GaragePartsBrowser (below). Not yet: the
// career's list (mode 1: FECareerManager::IsUpgradeUnlocked and the unlock-teller bits), the
// wide-body clash's HELP_Generic.fng InfoDialog.

typedef struct {        // a MapTable row (ePickablePartCategory's part list)
	int category;       // +0x00 ePickablePartCategory
	u32 icon;           // +0x04 the thumbnail's texture hash
	const char* name;   // +0x08 the part name pattern (the parts browser's)
	int slot;           // +0x10 CAR_PART_ID (-1 none)
	u32 extraCar;       // +0x18 a second car type whose parts count too (0 none)
} PartList;

static const PartList k_partLists[13] = {
	{ 0x0, 0x739C4A1Bu, "_KIT%02d_FRONT_BUMPER", 0x01, 0 },
	{ 0x1, 0x015C767Cu, "_KIT%02d_REAR_BUMPER", 0x02, 0 },
	{ 0x2, 0x4E6C2AF9u, "_KIT%02d_SKIRT", 0x0a, 0 },
	{ 0x3, 0xBB034EA6u, "_KIT%02d_SPOILER", 0x0b, 0 },
	{ 0x4, 0x028F7092u, "_KIT%02d_HOOD", 0x08, 0 },
	{ 0x5, 0xF69AC384u, "_KIT%02d_HEADLIGHT", 0x0d, 0 },
	{ 0x6, 0x2CBB2D1Cu, "_KIT%02d_BRAKELIGHT", 0x0e, 0 },
	{ 0x7, 0x0294D2A3u, "_KIT%02d_WHEEL", 0x11, 0 },
	{ 0x8, 0x79165861u, "_KIT%02d_ROOF", 0x07, 0 },
	{ 0x9, 0x3F23165Cu, "WINDOW_TINT_STYLE%02d", 0x73, 0x7C1A7208u }, // its +0x14 is -1
	{ 0xa, 0x02929058u, "_KIT%02d_NEON", 0x74, 0x0019DD0Fu },
	{ 0xb, 0, "_KIT%02d_EXHAUST", 0x0f, 0xA5B28001u }, // icon: bStringHash("VISUAL_PART_MUFFLERTIP")
	{ 0xc, 0x945E9BC5u, "_KIT%02d_WIDE_BODY", 0x06, 0 },
};

// FindPartListForCategory 0x8011627c.
static const PartList* find_part_list(int category) {
	for (int k = 0; k < 13; k++)
		if (k_partLists[k].category == category)
			return &k_partLists[k];
	return NULL;
}

// FindPartListForCategory's list's CAR_PART_ID (+0x10), -1 for a category with no list.
static int part_list_slot(int category) {
	const PartList* l = find_part_list(category);
	return l ? l->slot : -1;
}

// GarageManager::GetInstalledPart 0x80115694: RideInfo::GetPart on the second ride (+0x72c).
static const CarPart* gmgr_installed_part(int slot) {
	return s_gmgr.rideOk && slot >= 0 && slot < CP_NUM_SLOTS ? s_gmgr.ride[1].ride[slot] : NULL;
}

// IsWideBodyInstalled 0x80116e40: 1 for the VAPOR wide body, 2 for the MANTIS one, else 0.
static int wide_body_installed(void) {
	const CarPart* p = gmgr_installed_part(find_part_list(0xc)->slot);
	if (!p)
		return 0;
	const u32 h = cp_hash(cp_name(p));
	return h == cp_hash("VAPOR") ? 1 : h == cp_hash("MANTIS") ? 2 : 0;
}

static u32 s_partsBrowserCar;  // SetupPartsBrowser: r13-0x7200, the car type hash
static int s_partsBrowserList; // r13-0x71fc, the ePickablePartCategory

#define GCV_HEADING 0xC9098DD7u // PartsCategoryHeading
#define GCV_LOCKED  0xA8A3681Au // LockedIcon
#define GCV_MAX     13

typedef struct {        // a pickable (0x1c bytes)
	int category;       // +0x08 ePickablePartCategory
	u32 lang;           // +0x0c
	const char* pkg;    // +0x10
	bool newly;         // +0x14
	bool locked;        // +0x18
} GcvPickable;

static struct {
	TScroller ts;               // +0x48 ("master_thumb", "thumb")
	GcvPickable pick[GCV_MAX];  // +0x40 the list
	int count, cur;             // +0x3c the current one
	u32 carHash;                // +0x84 bStringHash of the editing car's type name
	bool done;
	const char* to;
} s_gcv;

// AddPickable 0x801177dc: a pulsing, unlocked thumbnail with the list's icon.
static void gcv_add(int category, u32 tex, u32 lang, const char* pkg, bool locked, bool newly) {
	if (s_gcv.count >= GCV_MAX)
		return;
	const int o = ts_add_node(&s_gcv.ts, (u32)category, false, true);
	if (o >= 0 && tex)
		g_texSet[o] = tex;
	s_gcv.pick[s_gcv.count++] = (GcvPickable){ category, lang, pkg, newly, locked };
}

static int count_parts(u32 car, int slot) {
	int n = 0;
	for (const CarPart* p = cp_get_part(car, slot, 0, NULL, CP_ANY_LEVEL); p; p = cp_get_part(car, slot, 0, p, CP_ANY_LEVEL))
		n++;
	return n;
}

// GetNumPartsAvailable 0x80117ab4: CarPartDatabase::GetNumCarParts for the car (and the list's
// second car type).
static int gcv_parts_available(int category) {
	const PartList* l = find_part_list(category);
	if (!l || l->slot == -1)
		return 0;
	int n = count_parts(s_gcv.carHash, l->slot);
	if (l->extraCar)
		n += count_parts(l->extraCar, l->slot);
	return n;
}

// Front bumper, rear bumper and skirts clash with a wide body.
static bool gcv_wide_body_conflict(int category) {
	return category >= 0 && category < 3 && wide_body_installed();
}

// RefreshGrayedThumbsForWidebodyConflict 0x80117948: those three greyed while a wide body is on.
static void gcv_refresh_grayed(void) {
	const bool wide = wide_body_installed() != 0;
	for (int k = 0; k < s_gcv.count && k < s_gcv.ts.nodeCount; k++)
		if (s_gcv.pick[k].category >= 0 && s_gcv.pick[k].category < 3)
			s_gcv.ts.node[k].locked = wide;
}

// RedrawHeading 0x80117870: the level icons off, the pickable's name, LockedIcon, newly unlocked.
static void gcv_redraw_heading(void) {
	const GcvPickable* c = &s_gcv.pick[s_gcv.cur];
	hbb_send(0x50FE8C15u);
	fe_set_language_at(fe_find_object(GCV_HEADING), c->lang);
	fe_set_visible(GCV_LOCKED, c->locked);
	gmgr_set_newly_unlocked(c->newly);
}

// ScrollPickables 0x801179e0: no wrap, sounds 8 / 9.
static void gcv_scroll(u32 msg) {
	const int was = s_gcv.cur;
	if (msg == GS_MSG_LEFT && s_gcv.cur > 0)
		s_gcv.cur--;
	else if (msg == GS_MSG_RIGHT && s_gcv.cur + 1 < s_gcv.count)
		s_gcv.cur++;
	if (s_gcv.cur == was)
		return;
	ts_set_desired(&s_gcv.ts, (u32)s_gcv.pick[s_gcv.cur].category);
	gcv_redraw_heading();
	fesound_event(msg == GS_MSG_LEFT ? FE_SOUND_BROWSER_LEFT : FE_SOUND_BROWSER_RIGHT);
	ulog("GarageCategoryVisual: pickable %d (%d parts)", s_gcv.pick[s_gcv.cur].category,
	     gcv_parts_available(s_gcv.pick[s_gcv.cur].category));
}

// MoveForwardPackage 0x80117b78: a wide-body clash or no parts sounds trigger 7; else the pickable
// is remembered, SetupPartsBrowser, this screen goes on the list and the package is switched to.
static void gcv_move_forward(void) {
	const GcvPickable* c = &s_gcv.pick[s_gcv.cur];
	if (gcv_wide_body_conflict(c->category)) {
		fesound_trigger(7);
		return;
	}
	if (!c->pkg)
		return;
	if (!gcv_parts_available(c->category)) {
		fesound_trigger(7);
		return;
	}
	s_lastVisualCategory = c->category;
	s_partsBrowserCar = s_gcv.carHash;
	s_partsBrowserList = c->category;
	if (!parts_screen_ported(c->pkg)) {
		ulog("GarageCategoryVisual: MoveForwardPackage -> %s (pickable %d, %d parts) -- not yet", c->pkg,
		     c->category, gcv_parts_available(c->category));
		return;
	}
	gmgr_push_screen("MU_GaragePartsCategoryVisual.fng");
	s_gcv.to = c->pkg;
	s_gcv.done = true;
}

// NotificationMessage 0x80117c84.
static void gcv_message(u32 msg) {
	switch (msg) {
	case GS_MSG_LEFT:
	case GS_MSG_RIGHT:
		gcv_scroll(msg);
		break;
	case GS_MSG_ACCEPT: {
		const GcvPickable* c = &s_gcv.pick[s_gcv.cur];
		if (c->locked || !gcv_parts_available(c->category))
			return;
		if (gcv_wide_body_conflict(c->category))
			ulog("GarageCategoryVisual: wide body on -- the HELP_Generic.fng InfoDialog (0xDD070611, "
			     "0x16A674DE) not yet");
		else // CarViewer::SetLookAtPart(the list's slot, the installed part, 0) 0x80117d9c
			miniworld_set_lookat_part(part_list_slot(c->category));
		gcv_move_forward();
		break;
	}
	case GS_MSG_BACK: // MoveBackPackage 0x80117c44: PopScreen, and that package switched to
		s_gcv.to = gmgr_pop_screen();
		s_gcv.done = true;
		break;
	case 0xC98356BAu: { // the tick: ThumbnailScroller::Update, CheckForMouseButtonOver (no mouse)
		static u64 last;
		const u64 now = osGetTime();
		float dt = last ? (float)(now - last) / 1000.0f : 0.0f;
		last = now;
		if (dt > 0.1f)
			dt = 0.1f;
		ts_update(&s_gcv.ts, dt);
		break;
	}
	default: // 0xC519BFBF and the rest: nothing
		break;
	}
}

// GarageCategoryVisual on MU_GaragePartsCategoryVisual.fng. Returns false when the app is closing;
// *to is the package switched to.
static bool run_category_visual(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	if (g_browserMode == 1) {
		// The career's list asks FECareerManager::IsUpgradeUnlocked and the unlock teller per part.
		ulog("GarageCategoryVisual: the career's list (mode 1) -- not yet");
		*to = gmgr_pop_screen();
		return true;
	}
	if (!load_screen("MU_GaragePartsCategoryVisual.fng"))
		return true;
	memset(&s_gcv, 0, sizeof s_gcv);
	ts_init(&s_gcv.ts, "master_thumb", "thumb");
	hbb_send(HBB_MSG_CUSTOMIZE_COLOR);
	const u8* info = s_gmgr.editing ? cp_car_type_info(g_globalB, g_globalBLen, rd32le(s_gmgr.editing + 8)) : NULL;
	s_gcv.carHash = info ? cp_hash((const char*)info) : 0;
	// DAT_8032bf70: FEDatabase +0x1e93c, the profile's GC +0xef64 word (UP_S_EF64; 0 by default).
	const bool ef64 = rd32le(g_userProfile.state + UP_S_EF64) != 0;
	const bool customize = g_browserMode == 2;
	const u8* career = g_userProfile.state + UP_S_CAREER;
	static const char k_pkg[] = "MU_GaragePartsBrowser.fng";
	if (ef64 || customize || unl_any_owned_from_category(career, 0x01, customize))
		gcv_add(0x0, 0x739C4A1Bu, 0x3EA45DD2u, k_pkg, false, false);
	if (ef64 || customize || unl_any_owned_from_category(career, 0x02, customize))
		gcv_add(0x1, 0x015C767Cu, 0x0F456F53u, k_pkg, false, false);
	if (ef64 || customize || unl_any_owned_from_category(career, 0x0a, customize))
		gcv_add(0x2, 0x4E6C2AF9u, 0x661DE4F0u, k_pkg, false, false);
	if (ef64 || customize || unl_any_owned_from_category(career, 0x0b, customize))
		gcv_add(0x3, 0xBB034EA6u, 0xC93B73FDu, k_pkg, false, false);
	if (ef64 || customize || unl_any_owned_from_category(career, 0x08, customize))
		gcv_add(0x4, 0x028F7092u, 0x0016BD49u, k_pkg, false, false);
	if (ef64 || unl_any_owned_from_category(career, 0x07, customize))
		gcv_add(0x8, 0x79165861u, 0x90C81258u, k_pkg, false, false);
	if (unl_any_owned_from_category(career, 0x06, customize))
		gcv_add(0xc, 0x945E9BC5u, 0x0B4E4315u, k_pkg, false, false);
	if (!s_gcv.count) {
		*to = gmgr_pop_screen();
		return true;
	}
	s_gcv.cur = 0;
	for (int k = 0; k < s_gcv.count; k++)
		if (s_gcv.pick[k].category == s_lastVisualCategory) {
			s_gcv.cur = k;
			break;
		}
	gcv_refresh_grayed();
	ts_snap(&s_gcv.ts, (u32)s_gcv.pick[s_gcv.cur].category);
	gcv_redraw_heading();
	ulog("GarageCategoryVisual: mode %d, car 0x%08lx, %d pickables, pickable %d (%d parts), wide body %d",
	     g_browserMode, (unsigned long)s_gcv.carHash, s_gcv.count, s_gcv.pick[s_gcv.cur].category,
	     gcv_parts_available(s_gcv.pick[s_gcv.cur].category), wide_body_installed());
	const bool alive = parts_screen_loop(top, bot, gcv_message, &s_gcv.done);
	*to = s_gcv.to;
	if (s_gcv.done)
		ulog("GarageCategoryVisual: -> %s", s_gcv.to ? s_gcv.to : "(none)");
	return alive;
}

// ---- GarageChooseAccessoryCategoryScreen: Visual's Accessories screen (TASKS.md #70) -----------
// GC Speed.elf (MU_GarageAccessoriesCategory.fng): CreateGarageAccessoryCategoryScreen 0x80124068,
// ctor 0x801240a0, AddCategory 0x8012443c, ScrollPartsCategory 0x801244c8, RedrawHeader
// 0x801245a0, MoveForwardPackage 0x8012465c, MoveBackPackage 0x8012476c, NotificationMessage
// 0x801247c0, AnyPartsToChooseFrom 0x8012487c, GetNumPartsAvailable 0x801248ac, NotifySoundMessage
// 0x8012f36c (FilterSoundForBrowser). Each of the five opens GaragePartsBrowser on its list: neon
// (10), headlights (5), brake lights (6), the muffler tip (0xb), window tint (9). Not yet: the
// career's newly-unlocked bits (mode 1, DAT_80324a48).

#define GAC_HEADING 0x65FE7279u // AccessoryCategoryHeading
#define GAC_LOCKED  0xA8A3681Au // LockedIcon
#define GAC_MAX     5

typedef struct {        // a node (0x18 bytes)
	int id;             // +0x08 eAccessoryCategory
	u32 lang;           // +0x0c
	const char* pkg;    // +0x10
	bool newly;         // +0x14
} GacPickable;

static struct {
	TScroller ts;               // +0x48 ("master_thumb", "thumb")
	GacPickable pick[GAC_MAX];  // +0x40 the list
	int count, cur;             // +0x3c the current one
	u32 carHash;                // +0x84 bStringHash of the editing car's type name
	bool done;
	const char* to;
} s_gac;

// GarageChooseAccessoryCategoryScreen::LastChosen (r13-0x7160, 0x803c1560).
static int s_lastAccessoryCategory;

// AddCategory 0x8012443c: the node (texture when non-zero), then the list entry.
static void gac_add(int id, u32 lang, u32 tex, const char* pkg, bool newly) {
	if (s_gac.count >= GAC_MAX)
		return;
	const int o = ts_add_node(&s_gac.ts, (u32)id, false, true);
	if (o >= 0 && tex)
		g_texSet[o] = tex;
	s_gac.pick[s_gac.count++] = (GacPickable){ id, lang, pkg, newly };
}

// MoveForwardPackage's eAccessoryCategory -> ePickablePartCategory: 0 neon (10), 1 headlights (5),
// 2 brake lights (6), 3 the muffler tip (0xb), 4 window tint (9).
static int gac_list(int id) {
	static const int k[GAC_MAX] = { 10, 5, 6, 0xb, 9 };
	return id >= 0 && id < GAC_MAX ? k[id] : -1;
}

// GetNumPartsAvailable 0x801248ac: GetNumCarParts for the car (and the list's second car type).
static int gac_parts_available(int list) {
	const PartList* l = find_part_list(list);
	if (!l || l->slot == -1)
		return 0;
	int n = count_parts(s_gac.carHash, l->slot);
	if (l->extraCar)
		n += count_parts(l->extraCar, l->slot);
	return n;
}

// RedrawHeader 0x801245a0: the level icons off, newly unlocked (the career), the heading, LockedIcon
// hidden.
static void gac_redraw_header(void) {
	const GacPickable* c = &s_gac.pick[s_gac.cur];
	hbb_send(0x50FE8C15u);
	gmgr_set_newly_unlocked(c->newly && g_browserMode == 1);
	fe_set_language_at(fe_find_object(GAC_HEADING), c->lang);
	fe_set_visible(GAC_LOCKED, false);
}

// ScrollPartsCategory 0x801244c8: UpdateForAutorotate, then no wrap, sounds 8 / 9.
static void gac_scroll(u32 msg) {
	miniworld_update_for_autorotate();
	const int was = s_gac.cur;
	if (msg == GS_MSG_LEFT && s_gac.cur > 0)
		s_gac.cur--;
	else if (msg == GS_MSG_RIGHT && s_gac.cur + 1 < s_gac.count)
		s_gac.cur++;
	if (s_gac.cur == was)
		return;
	const GacPickable* c = &s_gac.pick[s_gac.cur];
	ts_set_desired(&s_gac.ts, (u32)c->id);
	gac_redraw_header();
	fesound_event(msg == GS_MSG_LEFT ? FE_SOUND_BROWSER_LEFT : FE_SOUND_BROWSER_RIGHT);
	ulog("GarageChooseAccessoryCategoryScreen: category %d (list %d, %d parts)", c->id, gac_list(c->id),
	     gac_parts_available(gac_list(c->id)));
}

// MoveForwardPackage 0x8012465c: LastChosen and both list globals (r13-0x71fc, r13-0x7210) =
// the list; SetupPartsBrowser only when it has parts, but the camera, PushScreen and the switch
// happen either way.
static void gac_move_forward(void) {
	const GacPickable* c = &s_gac.pick[s_gac.cur];
	s_lastAccessoryCategory = c->id;
	const int list = gac_list(c->id);
	if (list >= 0) {
		s_partsBrowserList = list;   // r13-0x71fc
		s_lastVisualCategory = list; // r13-0x7210
	}
	if (!c->pkg)
		return;
	if (gac_parts_available(s_lastVisualCategory) > 0)
		s_partsBrowserCar = s_gac.carHash; // SetupPartsBrowser 0x8011a2a4
	// CarViewer::SetLookAtPart(FindPartListForCategory(r13-0x7210) slot, the installed part, 0)
	miniworld_set_lookat_part(part_list_slot(s_lastVisualCategory));
	if (!parts_screen_ported(c->pkg)) {
		ulog("GarageChooseAccessoryCategoryScreen: MoveForwardPackage -> %s (list %d) -- not yet", c->pkg, list);
		return;
	}
	gmgr_push_screen("MU_GarageAccessoriesCategory.fng");
	s_gac.to = c->pkg;
	s_gac.done = true;
}

// NotificationMessage 0x801247c0.
static void gac_message(u32 msg) {
	switch (msg) {
	case GS_MSG_LEFT:
	case GS_MSG_RIGHT:
		gac_scroll(msg);
		break;
	case GS_MSG_ACCEPT:
		gac_move_forward();
		break;
	case GS_MSG_BACK: // MoveBackPackage 0x8012476c: PopScreen; LastChosen 0, both list globals 10
		s_gac.to = gmgr_pop_screen();
		s_lastAccessoryCategory = 0;
		s_partsBrowserList = 10;
		s_lastVisualCategory = 10;
		s_gac.done = true;
		break;
	case 0xC98356BAu: { // the tick: ThumbnailScroller::Update, CheckForMouseButtonOver (no mouse)
		static u64 last;
		const u64 now = osGetTime();
		float dt = last ? (float)(now - last) / 1000.0f : 0.0f;
		last = now;
		if (dt > 0.1f)
			dt = 0.1f;
		ts_update(&s_gac.ts, dt);
		break;
	}
	default:
		break;
	}
}

// GarageChooseAccessoryCategoryScreen on MU_GarageAccessoriesCategory.fng. Returns false when the
// app is closing; *to is the package switched to.
static bool run_accessory_category(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	if (!load_screen("MU_GarageAccessoriesCategory.fng"))
		return true;
	memset(&s_gac, 0, sizeof s_gac);
	ts_init(&s_gac.ts, "master_thumb", "thumb");
	hbb_send(HBB_MSG_CUSTOMIZE_COLOR);
	const u8* info = s_gmgr.editing ? cp_car_type_info(g_globalB, g_globalBLen, rd32le(s_gmgr.editing + 8)) : NULL;
	s_gac.carHash = info ? cp_hash((const char*)info) : 0;
	// DAT_8032bf70: the profile's GC +0xef64 word (UP_S_EF64).
	const bool ef64 = rd32le(g_userProfile.state + UP_S_EF64) != 0;
	const bool customize = g_browserMode == 2;
	const u8* career = g_userProfile.state + UP_S_CAREER;
	static const char k_pkg[] = "MU_GaragePartsBrowser.fng";
	const u32 tipTex = cp_hash("VISUAL_PART_MUFFLERTIP");
	if (g_browserMode == 1) {
		ulog("GarageChooseAccessoryCategoryScreen: the career's newly-unlocked bits (DAT_80324a48) -- not yet");
		gac_add(0, 0x0019DD0Fu, 0x02929058u, k_pkg, false);
		gac_add(1, 0x0483BC5Bu, 0xF69AC384u, k_pkg, false);
		gac_add(2, 0x3AA425F3u, 0x2CBB2D1Cu, k_pkg, false);
		gac_add(3, 0xA6343AECu, tipTex, k_pkg, false);
		gac_add(4, 0x1B088F15u, 0x3F23165Cu, k_pkg, false);
	} else {
		gac_add(0, 0x0019DD0Fu, 0x02929058u, k_pkg, false);
		if (ef64 || unl_any_owned_from_category(career, 0x0d, customize)) // AreAnyOwnedFromCategory
			gac_add(1, 0x0483BC5Bu, 0xF69AC384u, k_pkg, false);
		if (ef64 || unl_any_owned_from_category(career, 0x0e, customize))
			gac_add(2, 0x3AA425F3u, 0x2CBB2D1Cu, k_pkg, false);
		if (ef64 || unl_any_owned_from_category(career, 0x0f, customize))
			gac_add(3, 0xA6343AECu, tipTex, k_pkg, false);
		gac_add(4, 0x1B088F15u, 0x3F23165Cu, k_pkg, false);
	}
	s_gac.cur = 0; // LastChosen, else the first
	for (int k = 0; k < s_gac.count; k++)
		if (s_gac.pick[k].id == s_lastAccessoryCategory) {
			s_gac.cur = k;
			break;
		}
	ts_snap(&s_gac.ts, (u32)s_gac.pick[s_gac.cur].id);
	gac_redraw_header();
	ulog("GarageChooseAccessoryCategoryScreen: mode %d, car 0x%08lx, %d categories, category %d (list %d, %d parts)",
	     g_browserMode, (unsigned long)s_gac.carHash, s_gac.count, s_gac.pick[s_gac.cur].id,
	     gac_list(s_gac.pick[s_gac.cur].id), gac_parts_available(gac_list(s_gac.pick[s_gac.cur].id)));
	const bool alive = parts_screen_loop(top, bot, gac_message, &s_gac.done);
	*to = s_gac.to;
	if (s_gac.done)
		ulog("GarageChooseAccessoryCategoryScreen: -> %s", s_gac.to ? s_gac.to : "(none)");
	return alive;
}

// ---- GaragePartsBrowser: picking a part (TASKS.md #70) -------------------------------------
// GC Speed.elf: GaragePartsBrowser (MU_GaragePartsBrowser.fng): ctor 0x80118118, AddPickable
// 0x80117ea4, FindCarPart 0x80118a1c, IsPartLocked 0x80118a50, RedrawHeading 0x80118b74,
// ScrollPickables 0x80118f8c, MoveBackPackage 0x80119128, CanPlayerPurchasePart 0x80119168,
// IsInstallingPart 0x801191f4, IsOwnedPart 0x8011931c, IsBuyingPart 0x80119380,
// NotificationMessage 0x801199e4, NotifySoundMessage 0x8012ec58 (FilterSoundForBrowser); the TU's
// IsHatchBack 0x80117f70, IsMagicSpoilerSpecialCase 0x80117f90, IsMagicSpoilerToHide 0x801180a0,
// ClearDoorAndQuarterDecals 0x80119454, HasDoorOrQuarterDecals 0x801195bc, HasHoodDecals 0x8011982c,
// ClearHoodDecals 0x8011991c. GarageManager: GetMsgForUpgradeLevel 0x80114f60, PreviewPart
// 0x80115160, InstallPart 0x801151a8, BuyPart 0x801152b4, GetPreviewingPart 0x801156b8,
// IsPartInstalled 0x801156dc. GetCarPartCost 0x801b5fd8; FECareerManager::IsUpgradeUnlocked
// 0x801b6cd0 (career_is_upgrade_unlocked). The window tint and neon lists (9, 10) take car type
// 0x23's parts and GetLanguageForWindowTint 0x80118b0c / GetLanguageForNeon 0x80118b40. Not yet
// (logged): the career (mode 1: buying, the unlock teller's newly-unlocked parts) and the preview
// part's own effect on the built car (RideInfo +0x71c, which UpdatePartsEnabled reads for engine,
// caliper and hose parts; carbuild builds with none).

#define GPB_HEADING  0x42DB8D39u // PartsHeading
#define GPB_PRICE_G  0x7C5A7469u // PartsPriceGroup
#define GPB_PRICE    0x082D80BCu // PartsPrice
#define GPB_LOCKED   0xA8A3681Au // LockedIcon
#define GPB_LIST_IMG 0x65AF3061u // the image the list's icon goes to (not in the PC package)
#define GPB_MSG_INSTALL 0xF0AADEBBu
#define GPB_MSG_BUY     0x2F6484D0u
#define GPB_MSG_VINYLS  0x8084EFFAu // take the hood-clashing vinyls off
#define GPB_MAX TS_MAX_NODES

// GarageManager +0x728: the part PreviewPart last showed (ride[0]'s RideInfo +0x71c; InstallPart
// clears it).
static const CarPart* s_gmgrPreview;

// RideInfo::SetPart 0x8018a064 on a CarRide: the part, then UpdatePartsEnabled (which, with a
// wide body, rewrites the four wide door and quarter decal slots).
static void ride_set_part(CarRide* r, int slot, const CarPart* p) {
	if (slot < 0 || slot >= CP_NUM_SLOTS)
		return;
	r->ride[slot] = p;
	u8 en[CP_NUM_SLOTS];
	cp_update_parts_enabled(r->car, cp_hash(r->car), r->ride, NULL, en);
}

// CarViewer::SetRideInfo(ride, 2, 0): the loader, then GarageMainScreen::SetRideInfo (as
// gmgr_sync_actual_to_editing).
static void gmgr_show_ride(const CarRide* r) {
	carloader_load(r);
	gm_set_ride(r->ride, cp_car_type_info(g_globalB, g_globalBLen, rd32le(s_gmgr.editing + 8)),
	            r == &s_gmgr.ride[0] ? s_gmgrPreviewSpec : s_gmgr.editing + 0x2e0);
}

// PreviewPart 0x80115160: +0x728 = part, the first ride (+0x0c) takes it and is shown.
static void gmgr_preview_part(int slot, const CarPart* p) {
	if (!s_gmgr.rideOk)
		return;
	s_gmgrPreview = p;
	ride_set_part(&s_gmgr.ride[0], slot, p);
	gmgr_show_ride(&s_gmgr.ride[0]);
}

// CheckForMagazineTaskCompletion_VisualUpgrades 0x80128b5c (InstallPart's last call): the career
// car's ride (FECarConfig::BuildRide of career +0) and its reputation, whatever car was edited.
static void gmgr_check_visual_tasks(void) {
	u8* career = g_userProfile.state + UP_S_CAREER;
	char car[32];
	const CarPart* ride[CP_NUM_SLOTS];
	u32 skin, wheel;
	memset(ride, 0, sizeof ride);
	if (!cp_resolve_config(g_globalB, g_globalBLen, career, 0, car, ride, &skin, &wheel))
		return;
	mag_check_visual(career, ride, ri_reputation(ride));
}

// InstallPart 0x801151a8: +0x728 = 0; FECarConfig::BuildRide into the second ride (+0x72c), which
// takes the part; PresetCarSlot::FillWithRide writes it back to the car config; SyncActualToEditing.
// sync false: InstallPart(slot, part, true), the car config written but not synced (the car not
// reloaded; the next install's sync does it).
static void gmgr_install_part_ex(int slot, const CarPart* p, bool sync) {
	if (!s_gmgr.rideOk)
		return;
	s_gmgrPreview = NULL;
	CarRide* r = &s_gmgr.ride[1];
	u32 skin, wheel;
	if (!cp_resolve_config(g_globalB, g_globalBLen, s_gmgr.editing, 0, r->car, r->ride, &skin, &wheel))
		return;
	ride_set_part(r, slot, p);
	cp_fill_config(s_gmgr.editing, r->car, r->ride);
	if (sync)
		gmgr_sync_actual_to_editing();
	gmgr_check_visual_tasks();
}

static void gmgr_install_part(int slot, const CarPart* p) {
	gmgr_install_part_ex(slot, p, true);
}

// GetPreviewingPart 0x801156b8 (the first ride) / IsPartInstalled 0x801156dc (the second).
static const CarPart* gmgr_previewing_part(int slot) {
	return s_gmgr.rideOk && slot >= 0 && slot < CP_NUM_SLOTS ? s_gmgr.ride[0].ride[slot] : NULL;
}

static bool gmgr_is_part_installed(int slot, const CarPart* p) {
	return gmgr_installed_part(slot) == p;
}

// GetMsgForUpgradeLevel 0x80114f60: MU_HorizontalBrowserBack.fng's level icon message.
static u32 gmgr_msg_for_upgrade_level(int level) {
	static const u32 k[] = { 0x2CBD3C8Du, 0x2CBD3C6Bu, 0x2CBD3C6Cu, 0x2CBD3C6Du, 0x2CBD3C8Fu };
	return level >= 0 && level < 5 ? k[level] : 0x50FE8C15u;
}

static const u8 k_doorQuarterDecals[] = { 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x5b, 0x5c,
                                          0x5d, 0x5e, 0x5f, 0x60, 0x63, 0x64, 0x6b, 0x6c };

// HasDoorOrQuarterDecals 0x801195bc / ClearDoorAndQuarterDecals 0x80119454.
static bool has_door_or_quarter_decals(void) {
	for (size_t k = 0; k < sizeof k_doorQuarterDecals; k++)
		if (gmgr_installed_part(k_doorQuarterDecals[k]))
			return true;
	return false;
}

static void clear_door_and_quarter_decals(void) {
	for (size_t k = 0; k < sizeof k_doorQuarterDecals; k++)
		gmgr_install_part(k_doorQuarterDecals[k], NULL);
}

// HasHoodDecals 0x8011982c / ClearHoodDecals 0x8011991c: slots 0x3b..0x42.
static bool has_hood_decals(void) {
	for (int s = 0x3b; s <= 0x42; s++)
		if (gmgr_installed_part(s))
			return true;
	return false;
}

static void clear_hood_decals(void) {
	for (int s = 0x3b; s <= 0x42; s++)
		gmgr_install_part(s, NULL);
}

// FECarConfig::GetCarType 0x800ba134: the config's CarTypeInfo +0xc50 (-1 here for none).
static int config_car_type(const u8* cfg) {
	const u8* info = cfg ? cp_car_type_info(g_globalB, g_globalBLen, rd32le(cfg + 8)) : NULL;
	return info ? (int)rd32le(info + 0xc50) : -1;
}

// IsHatchBack 0x80117f70: car types 0, 1 and 5.
static bool is_hatchback(int type) {
	return (u32)type <= 1 || type == 5;
}

// IsMagicSpoilerSpecialCase 0x80117f90 / IsMagicSpoilerToHide 0x801180a0, on the career's car
// (FECareerManager's FECarConfig, the career's +0x00): a car that is no hatchback with a bought
// level-4 NOHATCHBACK spoiler hides its "<car>_STYLE03_SPOILER".
static bool is_magic_spoiler_to_hide(const CarPart* p) {
	const u8* career = g_userProfile.state + UP_S_CAREER;
	const int type = config_car_type(career);
	if (is_hatchback(type))
		return false;
	const u8* info = cp_car_type_info_at(g_globalB, g_globalBLen, type);
	if (!info)
		return false;
	const u32 car = cp_hash((const char*)info);
	bool special = false;
	for (const CarPart* q = cp_get_part(car, 0xb, 0, NULL, CP_ANY_LEVEL); q && !special;
	     q = cp_get_part(car, 0xb, 0, q, CP_ANY_LEVEL))
		special = q->level == 4 && q->x0c == cp_hash("NOHATCHBACK") && unl_has_bought_part(career, q);
	return special && p->hash == cp_hash_seeded("_STYLE03_SPOILER", car);
}

// GetCarPartCost 0x801b5fd8.
static s32 car_part_cost(const CarPart* p) {
	return p ? ri_upgrade_cost(unl_career_upgrade_of_slot(p->slot), p->level) : 0;
}

typedef struct {        // a pickable (0x1c bytes)
	const CarPart* part; // +0x0c
	bool levelOk;        // +0x14 the browser's flag for the part's level
	bool newly;          // +0x18
} GpbPickable;

static struct {
	TScroller ts;                // +0x48 ("master_thumb", "thumb")
	GpbPickable pick[GPB_MAX];   // +0x40 the list
	int count, cur;              // +0x3c the current one
	u32 title;                   // +0x38 the list's title (a language hash)
	bool levelOk[5];             // +0x84..+0x94 levels 0..4
	bool installed;              // +0x98: an install done, back on the next tick
	const PartList* list;
	bool ef64;
	bool done;
	const char* to;
} s_gpb;

static bool gpb_egg(int level) {
	return unl_easter_egg_unlocked(1, level); // EasterEggs::IsPartUnlocked 0x801b29b8
}

static bool gpb_upgrade_unlocked(int type, int level) {
	return unl_unlock_everything() ||
	       career_is_upgrade_unlocked(g_userProfile.state + UP_S_CAREER, type, level);
}

// IsPartLocked 0x80118a50 (r13-0x71f8, a flag nothing writes, reads 0).
static bool gpb_part_locked(const CarPart* p) {
	if (unl_unlock_everything() || !p)
		return false;
	if (!gpb_egg(p->level) && !(g_browserMode == 2 && s_gpb.ef64))
		return p->level > 4 || !s_gpb.levelOk[p->level];
	return false;
}

// IsOwnedPart 0x8011931c.
static bool gpb_owned(const CarPart* p) {
	return unl_unlock_everything() || s_gpb.ef64 || unl_has_bought_part(g_userProfile.state + UP_S_CAREER, p);
}

// AddPickable 0x80117ea4: the node (its handle the pickable), the list's icon as the texture
// (GENERICPLACEHOLDER when GetTextureInfo has none), not locked, pulsing.
static void gpb_add(const CarPart* p, u32 icon, bool levelOk, bool newly) {
	if (s_gpb.count >= GPB_MAX) {
		ulog("GaragePartsBrowser: more parts than the package's %d thumbnails -- %s dropped", GPB_MAX, cp_name(p));
		return;
	}
	const int o = ts_add_node(&s_gpb.ts, (u32)s_gpb.count + 1, false, true);
	if (o >= 0)
		g_texSet[o] = find_image(icon).tex ? icon : cp_hash("GENERICPLACEHOLDER");
	s_gpb.pick[s_gpb.count++] = (GpbPickable){ p, levelOk, newly };
}

// Tint2Language (0x8034155c, 0x13 pairs) and Neon2Language (0x803415f4, 0x19 pairs): filled by
// the TU's static init (0x8012a92c on) with {bStringHash(part name), language hash}.
typedef struct {
	const char* part;
	u32 lang;
} PartLang;

static const PartLang k_tint2Language[0x13] = {
	{ "WINDOW_TINT_STOCK", 0x03B83203u },          { "WINDSHIELD_TINT_L1_BLACK", 0x89946400u },
	{ "WINDSHIELD_TINT_L1_GREEN", 0x89F23A14u },   { "WINDSHIELD_TINT_L2_BLACK", 0xD68EA0C1u },
	{ "WINDSHIELD_TINT_L2_GREEN", 0xD6EC76D5u },   { "WINDSHIELD_TINT_L2_BLUE", 0x8A616C4Cu },
	{ "WINDSHIELD_TINT_L2_RED", 0x8050CA3Fu },     { "WINDSHIELD_TINT_L3_BLACK", 0x2388DD82u },
	{ "WINDSHIELD_TINT_L3_GREEN", 0x23E6B396u },   { "WINDSHIELD_TINT_L3_BLUE", 0x8CB694EDu },
	{ "WINDSHIELD_TINT_L3_RED", 0x8062E2C0u },     { "WINDSHIELD_TINT_L3_YELLOW", 0xC9D2B801u },
	{ "WINDSHIELD_TINT_L3_AQUA", 0x8CB61DCDu },    { "WINDSHIELD_TINT_L3_GRAPE", 0x23E6A3F4u },
	{ "WINDSHIELD_TINT_L3_ORANGE", 0xB3645F81u },  { "WINDSHIELD_TINT_L3_PINK", 0x8CBE3497u },
	{ "WINDSHIELD_TINT_L3_LIME", 0x8CBC02ECu },    { "WINDSHIELD_TINT_L3_LAVENDER", 0x6CF41096u },
	{ "WINDSHIELD_TINT_L3_GOLD", 0x8CB95E6Bu },
};

static const PartLang k_neon2Language[0x19] = {
	{ "NEON_NONE", 0x03B83203u },         { "NEON_RED", 0x05054A89u },          { "NEON_GREEN", 0x5AC2319Fu },
	{ "NEON_BLUE", 0xA5A5F5D6u },         { "NEON_ORANGE", 0xC5AF9EAAu },       { "NEON_YELLOW", 0xDC1DF72Au },
	{ "NEON_AQUA", 0xA5A57EB6u },         { "NEON_WHITE", 0x5BDE50CFu },        { "NEON_GRAPE", 0x5AC221FDu },
	{ "NEON_PINK", 0xA5AD9580u },         { "NEON_LIME", 0xA5AB63D5u },         { "NEON_LAVENDER", 0x3F0BBDFFu },
	{ "NEON_GOLD", 0xA5A8BF54u },         { "NEON_RED_PULSE", 0x5FB0F3D1u },    { "NEON_GREEN_PULSE", 0x7CC05367u },
	{ "NEON_BLUE_PULSE", 0x462A24DEu },   { "NEON_ORANGE_PULSE", 0x800C1CB2u }, { "NEON_YELLOW_PULSE", 0xB2FAD532u },
	{ "NEON_AQUA_PULSE", 0x54A4D5BEu },   { "NEON_WHITE_PULSE", 0x9F231697u },  { "NEON_GRAPE_PULSE", 0x1CD69245u },
	{ "NEON_PINK_PULSE", 0x79595C08u },   { "NEON_LIME_PULSE", 0xAF0FD61Du },   { "NEON_LAVENDER_PULSE", 0x6AD9A7C7u },
	{ "NEON_GOLD_PULSE", 0x1C8994DCu },
};

// GetLanguageForWindowTint 0x80118b0c / GetLanguageForNeon 0x80118b40: the part hash's language
// hash, 0 when it is not in the table.
static u32 part_lang_lookup(const PartLang* t, int n, u32 partHash) {
	for (int i = 0; i < n; i++)
		if (cp_hash(t[i].part) == partHash)
			return t[i].lang;
	return 0;
}

// RedrawHeading 0x80118b74. Strings: 0x8027c674 " (%s)", 0x8027c67c "%s%s", 0x8027c670 "",
// 0x8027c684 "%d".
static void gpb_redraw_heading(void) {
	const GpbPickable* c = &s_gpb.pick[s_gpb.cur];
	const CarPart* p = c->part;
	gmgr_set_newly_unlocked(c->newly && g_browserMode == 1);
	const char* installedLbl = lang_text(0xED56BE1Fu);
	const char* stockLbl = lang_text(0x03B83203u);
	const CarPart* inst = gmgr_installed_part(s_gpb.list->slot); // MapPickablePartsCategory2CarpartID
	const bool instStock = !inst || inst->level == 0;
	const bool curStock = !p || p->level == 0;
	const bool same = curStock ? instStock : (!instStock && p == inst);
	char suffix[0x40] = "";
	if (same)
		snprintf(suffix, sizeof suffix, " (%s)", installedLbl);
	const int heading = fe_find_object(GPB_HEADING);
	if (p) {
		// Tint and neon: the table's language string (the stock label for a part not in it).
		const char* name = cp_name(p);
		const int cat = s_gpb.list->category;
		if (cat == 9 || cat == 10) {
			const u32 lang = cat == 9 ? part_lang_lookup(k_tint2Language, 0x13, p->hash)
			                          : part_lang_lookup(k_neon2Language, 0x19, p->hash);
			name = lang_text(lang ? lang : 0x03B83203u);
		}
		if (cat == 0xc && p->level == 0)
			fe_set_language_at(heading, 0x44798138u);
		else
			fe_printf_at(heading, "%s%s", curStock ? stockLbl : name, suffix);
		hbb_send(gmgr_msg_for_upgrade_level(p->level));
	} else {
		hbb_send(0x50FE8C15u);
		fe_printf_at(heading, "%s%s", stockLbl, suffix);
	}
	const s32 cost = car_part_cost(p);
	// DAT_8033c38c (g_majorMode) 1 is the career's Underground mode.
	if (cost == 0 || g_majorMode != 1 || gpb_owned(p) || s_gpb.ef64)
		fe_set_visible(GPB_PRICE_G, false);
	else {
		fe_set_visible(GPB_PRICE_G, true);
		fe_printf(GPB_PRICE, "%d", (int)cost);
	}
	fe_set_visible(GPB_LOCKED, gpb_part_locked(p));
}

// ScrollPickables 0x80118f8c: no wrap; the level icon dims on a move that has somewhere to go.
static void gpb_scroll(u32 msg) {
	miniworld_update_for_autorotate();
	const int was = s_gpb.cur;
	if (msg == GS_MSG_LEFT) {
		if (s_gpb.cur != 0)
			hbb_send(HBB_MSG_DIM);
		if (s_gpb.cur > 0)
			s_gpb.cur--;
	} else if (msg == GS_MSG_RIGHT) {
		if (s_gpb.cur != s_gpb.count - 1)
			hbb_send(HBB_MSG_DIM);
		if (s_gpb.cur + 1 < s_gpb.count)
			s_gpb.cur++;
	}
	if (s_gpb.cur == was)
		return;
	const CarPart* p = s_gpb.pick[s_gpb.cur].part;
	ts_set_desired(&s_gpb.ts, (u32)s_gpb.cur + 1);
	gpb_redraw_heading();
	if (p->slot == 5)
		gmgr_preview_part(6, NULL);
	if (g_browserMode == 1 && gpb_part_locked(p))
		gmgr_preview_part(s_gpb.pick[0].part->slot, s_gpb.pick[0].part);
	else
		gmgr_preview_part(p->slot, p);
	fesound_event(msg == GS_MSG_LEFT ? FE_SOUND_BROWSER_LEFT : FE_SOUND_BROWSER_RIGHT);
	ulog("GaragePartsBrowser: %s (slot 0x%x, level %d)%s", cp_name(p), p->slot, p->level,
	     gpb_part_locked(p) ? ", locked" : "");
}

// MoveBackPackage 0x80119128: PopScreen and that package switched to.
static void gpb_move_back(void) {
	s_gpb.to = gmgr_pop_screen();
	s_gpb.done = true;
}

// IsInstallingPart 0x801191f4 (Customize): a body or wide body always; another part when it is
// not the installed one, else GenericOKDialog {0x368294c0, 0x639}.
static bool gpb_is_installing(const CarPart* p) {
	if (gpb_part_locked(p))
		return false;
	if (g_browserMode == 1) {
		ulog("GaragePartsBrowser: the career's install check (HasBoughtPart, OnlineDialogBox) -- not yet");
		return false;
	}
	if (g_browserMode != 2)
		return false;
	if ((u8)(p->slot - 5) < 2)
		return true;
	if (!gmgr_is_part_installed(p->slot, p))
		return true;
	ok_dialog_open(0x368294C0u, 0x639u, 0, 0, NULL);
	return false;
}

// IsBuyingPart 0x80119380: never in Customize.
static bool gpb_is_buying(const CarPart* p) {
	if (gpb_part_locked(p))
		return false;
	if (g_browserMode == 1)
		ulog("GaragePartsBrowser: buying (CanPlayerPurchasePart, FECareerManager) -- not yet");
	return false;
}

// The hood's clashing vinyl groups (+0x12): 1, 3, 6, 8, 10, 13.
static bool vinyl_clashes_with_hood(const CarPart* v) {
	if (!v)
		return false;
	switch (v->group) {
	case 1: case 3: case 6: case 8: case 10: case 13:
		return true;
	default:
		return false;
	}
}

// ConfirmDialog::OpenModalDialog on GenericDialog.fng: {text, label1, msg1, label2, no message, no
// back message, the first button current}.
static void gpb_confirm(u32 text, u32 label1, u32 msg, u32 label2) {
	const DialogConfig cfg = { text, label1, msg, label2, 0, 0, DLG_BUTTON1 };
	dialog_open("GenericDialog.fng", &cfg, NULL);
}

// NotificationMessage 0x801199e4, accept (0x0c407210).
static void gpb_accept(void) {
	miniworld_update_for_autorotate();
	const CarPart* p = s_gpb.pick[s_gpb.cur].part;
	if (gpb_part_locked(p)) {
		fesound_trigger(7);
		return;
	}
	if (s_gpb.list->category == 4) {
		const CarPart* hood = gmgr_previewing_part(8);
		if (hood && cp_hash(cp_name(hood)) != cp_hash("STOCK")) {
			bool clash = false;
			for (int s = 0x1f; s <= 0x22; s++)
				clash |= vinyl_clashes_with_hood(gmgr_installed_part(s));
			if (clash) {
				gpb_confirm(0x784216C7u, 0xF770u, GPB_MSG_VINYLS, 0x61Cu);
				return;
			}
			if (has_hood_decals()) {
				gpb_confirm(0x169B8024u, 0x639u, GPB_MSG_INSTALL, 0x541389E5u);
				return;
			}
		}
	}
	const bool installing = gpb_is_installing(p);
	const bool buying = gpb_is_buying(p);
	const u32 name = cp_hash(cp_name(p));
	const bool stockBody = name == cp_hash("STOCK BODY");
	const bool wide = name == cp_hash("VAPOR") || name == cp_hash("MANTIS");
	if (has_door_or_quarter_decals() && (wide || stockBody)) {
		gpb_confirm(0xF22E72BFu, 0x639u, GPB_MSG_INSTALL, 0x541389E5u);
		return;
	}
	if (!installing && !stockBody) {
		if (buying)
			gpb_confirm(0x39223856u, 0x639u, GPB_MSG_BUY, 0x541389E5u);
		return;
	}
	gpb_confirm(stockBody ? 0x9C1501E2u : 0x76D94941u, 0x639u, GPB_MSG_INSTALL, 0x541389E5u);
}

// 0xf0aadebb: the part goes on (a body first takes the wide body and its decals off; a wide body
// puts its quarter decals on and the door ones off; a hood takes the hood decals off).
static void gpb_install(void) {
	const CarPart* p = s_gpb.pick[s_gpb.cur].part;
	if (p->slot == 5) {
		gmgr_install_part(6, NULL);
		for (int s = 0x1a; s <= 0x1d; s++)
			gmgr_install_part(s, NULL);
		clear_door_and_quarter_decals();
	} else if (p->slot == 6) {
		const int type = config_car_type(s_gmgr.editing);
		const u8* info = cp_car_type_info_at(g_globalB, g_globalBLen, type);
		const char* car = info ? (const char*)info : "";
		char b[0x100];
		snprintf(b, sizeof b, "%s_DECAL_LEFT_QUARTER_RECT_MEDIUM", car); // FEngHashString
		const CarPart* l = cp_get_part(cp_hash(car), 0x18, cp_hash(b), NULL, CP_ANY_LEVEL);
		snprintf(b, sizeof b, "%s_DECAL_RIGHT_QUARTER_RECT_MEDIUM", car);
		const CarPart* r = cp_get_part(cp_hash(car), 0x19, cp_hash(b), NULL, CP_ANY_LEVEL);
		gmgr_install_part(0x18, l);
		gmgr_install_part(0x19, r);
		clear_door_and_quarter_decals();
	} else if (p->slot == 8)
		clear_hood_decals();
	gmgr_install_part(p->slot, p);
	ulog("GaragePartsBrowser: installed %s (slot 0x%x)", cp_name(p), p->slot);
	s_gpb.installed = true;
}

// NotificationMessage 0x801199e4.
static void gpb_message(u32 msg) {
	switch (msg) {
	case GS_MSG_HELP: {
		// BaseNotify's help with the ctor's +0x38 (0x8011818c): by ePickablePartCategory, front
		// bumper, rear bumper, skirts, spoiler, hood, headlights, taillights, -, roof scoop, window
		// tint, neon, muffler tips, wide body (7: none).
		static const u32 k[13] = { 0xA913299Au, 0xADA5E21Bu, 0xC83AF60Bu, 0x6301C2C5u, 0x087A4111u,
			0xE0283464u, 0x0895CAFCu, 0, 0x48014C20u, 0xB96901DDu, 0x087D60D7u, 0xBA209B97u,
			0x78B16B24u };
		const u32 text = s_partsBrowserList >= 0 && s_partsBrowserList < 13 ? k[s_partsBrowserList] : 0;
		ulog("GaragePartsBrowser: help, category %d, 0x%08lX", s_partsBrowserList, (unsigned long)text);
		if (text)
			help_dialog_open(&text, 1, 0, 0);
		break;
	}
	case GS_MSG_BACK:
		gmgr_sync_actual_to_editing();
		gpb_move_back();
		break;
	case GS_MSG_LEFT:
	case GS_MSG_RIGHT:
		gpb_scroll(msg);
		break;
	case GS_MSG_ACCEPT:
		gpb_accept();
		break;
	case GPB_MSG_INSTALL:
		gpb_install();
		break;
	case GPB_MSG_BUY: { // BuyPart (the career's only), InstallPart, RedrawHeading
		const CarPart* p = s_gpb.pick[s_gpb.cur].part;
		if (g_browserMode == 1)
			ulog("GaragePartsBrowser: FECareerManager::BuyPart -- not yet");
		gmgr_install_part(p->slot, p);
		gpb_redraw_heading();
		s_gpb.installed = true;
		break;
	}
	case GPB_MSG_VINYLS:
		for (int s = 0x1f; s <= 0x22; s++)
			if (vinyl_clashes_with_hood(gmgr_installed_part(s)))
				gmgr_install_part(s, NULL);
		break;
	case 0xC98356BAu: { // the tick: back after an install; ThumbnailScroller::Update
		if (s_gpb.installed && !s_gpb.done)
			gpb_move_back();
		static u64 last;
		const u64 now = osGetTime();
		float dt = last ? (float)(now - last) / 1000.0f : 0.0f;
		last = now;
		if (dt > 0.1f)
			dt = 0.1f;
		ts_update(&s_gpb.ts, dt);
		break;
	}
	default:
		break;
	}
}

// FEngSetAllObjectsInPackageVisibility("MU_HorizontalBrowserBack.fng", true).
static void hbb_show_all(void) {
	if (!s_hbb.pushed)
		return;
	const int was = g_layer;
	g_layer = HBB_LAYER;
	for (int i = 0; i < g_screen->widgetCount; i++)
		g_objInvisible[i] = false;
	g_layer = was;
}

// The ctor 0x80118118: the list SetupPartsBrowser chose (s_partsBrowserList) for the car
// (s_partsBrowserCar).
static bool run_parts_picker(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	const int list = s_partsBrowserList;
	if (g_browserMode == 1) {
		ulog("GaragePartsBrowser: the career's list (mode 1) -- not yet");
		*to = gmgr_pop_screen();
		return true;
	}
	if (!load_screen("MU_GaragePartsBrowser.fng"))
		return true;
	memset(&s_gpb, 0, sizeof s_gpb);
	ts_init(&s_gpb.ts, "master_thumb", "thumb");
	hbb_show_all();
	hbb_send(HBB_MSG_CUSTOMIZE_COLOR);
	static const u32 k_title[13] = { 0xA913299Au, 0xADA5E21Bu, 0xC83AF60Bu, 0x6301C2C5u, 0x087A4111u,
	                                 0xE0283464u, 0x0895CAFCu, 0,           0x48014C20u, 0xB96901DDu,
	                                 0x087D60D7u, 0xBA209B97u, 0x78B16B24u };
	s_gpb.title = list >= 0 && list < 13 ? k_title[list] : 0;
	s_gpb.list = find_part_list(list);
	const PartList* l = s_gpb.list;
	const u32 car = s_partsBrowserCar;
	// Neon (10, slot 0x74) and tint (9, slot 0x73): GetCarPart(CarType 0x23, ...), whose type name
	// hash is 0 (any car).
	const CarPart* first = l && list == 0xc && wide_body_installed() ? cp_get_part(car, 5, 0, NULL, CP_ANY_LEVEL)
	                       : list == 10                              ? cp_get_part(0, 0x74, 0, NULL, CP_ANY_LEVEL)
	                       : list == 9                               ? cp_get_part(0, 0x73, 0, NULL, CP_ANY_LEVEL)
	                       : l                                       ? cp_get_part(car, l->slot, 0, NULL, CP_ANY_LEVEL)
	                                                                 : NULL;
	if (!first) { // GarageCategoryVisual opens only a list with parts
		ulog("GaragePartsBrowser: list %d has no parts for car 0x%08lx", list, (unsigned long)car);
		*to = gmgr_pop_screen();
		return true;
	}
	// DAT_8032bf70: FEDatabase +0x1e93c, the profile's GC +0xef64 word (UP_S_EF64).
	s_gpb.ef64 = rd32le(g_userProfile.state + UP_S_EF64) != 0;
	const int up = unl_career_upgrade_of_slot(first->slot);
	bool lv1 = true, lv2 = false; // levels 1 and 2 by the first part's slot
	if (first->slot == 10 || (first->slot > 0 && first->slot < 3))
		lv1 = false;
	else if (first->slot > 0xc && first->slot < 0xf)
		lv2 = true;
	for (int lv = 0; lv < 5; lv++)
		s_gpb.levelOk[lv] = unl_unlock_everything() || s_gpb.ef64 || gpb_egg(lv) || gpb_upgrade_unlocked(up, lv) ||
		                    (lv == 1 && lv1) || (lv == 2 && lv2);
	const u8* career = g_userProfile.state + UP_S_CAREER;
	const int carType = config_car_type(s_gmgr.editing);
	// The car's own parts: not for tint and neon, whose parts are all the second car type's.
	for (const CarPart* p = list == 9 || list == 10 ? NULL : first; p; p = cp_get_part(car, l->slot, 0, p, CP_ANY_LEVEL)) {
		bool show = true;
		if (p->level == 4 && (!gpb_upgrade_unlocked(up, 4) || !unl_has_bought_part(career, p)))
			show = false;
		if (p->slot == 0xb && carType >= 0 && (carType < 2 || carType == 5) && p->x0c == cp_hash("NOHATCHBACK"))
			show = false;
		const bool egg = g_browserMode == 2 && gpb_egg(p->level);
		const bool owned = egg || p->level == 0 || unl_has_bought_part(career, p) || (s_gpb.ef64 && p->level < 4);
		if (g_browserMode != 1 && !owned && p->level > 1)
			show = false;
		if (show && p->slot == 0xb && p->level == 4)
			show = !is_magic_spoiler_to_hide(p);
		if (show) // the unlock teller's newly-unlocked level counts in the career only
			gpb_add(p, l->icon, p->level < 5 && s_gpb.levelOk[p->level], false);
	}
	if (l->extraCar)
		for (const CarPart* p = cp_get_part(l->extraCar, l->slot, 0, NULL, CP_ANY_LEVEL); p;
		     p = cp_get_part(l->extraCar, l->slot, 0, p, CP_ANY_LEVEL)) {
			const bool egg = g_browserMode == 2 && gpb_egg(p->level);
			if (egg || g_browserMode == 1 || p->level < 2 || (!gpb_part_locked(p) && gpb_owned(p)))
				gpb_add(p, l->icon, p->level < 5 && s_gpb.levelOk[p->level], false);
		}
	if (!s_gpb.count) {
		*to = gmgr_pop_screen();
		return true;
	}
	const CarPart* inst = gmgr_installed_part(list == 0xc ? 5 : l->slot);
	s_gpb.cur = 0;
	for (int k = 0; inst && k < s_gpb.count; k++)
		if (s_gpb.pick[k].part == inst) {
			s_gpb.cur = k;
			break;
		}
	ts_snap(&s_gpb.ts, (u32)s_gpb.cur + 1);
	gpb_redraw_heading();
	gmgr_preview_part(s_gpb.pick[s_gpb.cur].part->slot, s_gpb.pick[s_gpb.cur].part);
	const int img = fe_find_object(GPB_LIST_IMG);
	if (img >= 0)
		g_texSet[img] = l->icon;
	ulog("GaragePartsBrowser: list %d (slot 0x%x), car 0x%08lx, %d parts, levels %d%d%d%d%d, starts at %s", list,
	     l->slot, (unsigned long)car, s_gpb.count, s_gpb.levelOk[0], s_gpb.levelOk[1], s_gpb.levelOk[2],
	     s_gpb.levelOk[3], s_gpb.levelOk[4], cp_name(s_gpb.pick[s_gpb.cur].part));
	const bool alive = parts_screen_loop(top, bot, gpb_message, &s_gpb.done);
	*to = s_gpb.to;
	if (s_gpb.done)
		ulog("GaragePartsBrowser: -> %s", s_gpb.to ? s_gpb.to : "(none)");
	return alive;
}

// ---- GarageRimsBrandBrowser: the rim makers (TASKS.md #70) -----------------------------------
// GC Speed.elf (MU_GarageRimsBrandBrowser.fng): HackHackHack_GetRimsBrandHash 0x8011dca8,
// IsNFSUBrand 0x8011dd5c, ctor 0x8011de1c, ScrollPickables 0x8011e10c, AddPickable 0x8011e1e0,
// MoveForwardPackage 0x8011e290, MoveBackPackage 0x8011e2e8, RedrawHeading 0x8011e338,
// NotificationMessage 0x8011e410; IsBrandAlreadyInList 0x80129ac8. The Visual screen's Rims opens
// it; A opens GarageRimsStyleBrowser (below).

#define RB_HEADING 0x993AB8D6u // BrandHeading
#define RB_MAX 16              // the package's thumbnails

typedef struct {
	const CarPart* part; // +0x08 / +0x0c: the WHEEL_MANUFACTURERS part that started the brand
	u32 brand;           // +0x14: its brand hash (the NFSU group's for theirs)
} RbPickable;

static struct {
	TScroller ts;          // +0x48
	RbPickable pick[RB_MAX];
	int count, cur;        // +0x40 list, +0x3c current
	bool done;
	const char* to;
} s_rb;

// LastChosenRimBrand (r13-0x71d0: the brand's part, 0 none) and r13-0x71d4 (its brand hash, which
// GarageRimsBrowser::BuildPickablesList reads); DAT_8034130c, the part GarageRimsStyleBrowser reads.
static const CarPart* s_lastRimBrand;
static u32 s_lastRimBrandHash;
static const CarPart* s_rimBrandPart;

// The NFSU group: AUTOSTRADA, PIAA (0x8027cba4), SPARCO, STARK, VEILSIDE, VERSUS (and, for
// IsNFSUBrand, NFSU itself, 0x8027cbd0).
static bool rb_in_nfsu_group(u32 h, bool withNfsu) {
	static const char* const k[] = { "AUTOSTRADA", "PIAA", "SPARCO", "STARK", "VEILSIDE", "VERSUS", "NFSU" };
	for (int i = 0; i < (withNfsu ? 7 : 6); i++)
		if (h == cp_hash(k[i]))
			return true;
	return false;
}

// HackHackHack_GetRimsBrandHash 0x8011dca8: the group's brands become NFSU's.
static u32 rb_brand_hash(u32 h) {
	return rb_in_nfsu_group(h, false) ? cp_hash("NFSU") : h;
}

// AddPickable 0x8011e1e0: a node of the strip; texture VISUAL_PART_RIMS when the hash is 0.
static void rb_add(const CarPart* p, u32 tex, u32 brand) {
	if (s_rb.count >= RB_MAX) {
		ulog("GarageRimsBrandBrowser: more brands than the package's %d thumbnails -- %s dropped", RB_MAX, cp_name(p));
		return;
	}
	const int o = ts_add_node(&s_rb.ts, (u32)s_rb.count + 1, false, true);
	if (o >= 0) {
		g_texSet[o] = tex ? tex : cp_hash("VISUAL_PART_RIMS");
		if (!find_image(g_texSet[o]).tex)
			ulog("GarageRimsBrandBrowser: %s's texture 0x%08lx is not in the front end's packs", cp_name(p),
			     (unsigned long)g_texSet[o]);
	}
	s_rb.pick[s_rb.count++] = (RbPickable){ p, brand };
}

// RedrawHeading 0x8011e338: the level icons off; the newly-unlocked icon from the career's
// UnlockTeller::IsCareerPartNewlyUnlocked(3) 0x801b9dc8, which answers 0 for 3; the heading
// <part name>_BRAND_NAME (bStringHash("_BRAND_NAME", the part's hash)).
static void rb_redraw_heading(void) {
	const RbPickable* c = &s_rb.pick[s_rb.cur];
	hbb_send(0x50FE8C15u);
	gmgr_set_newly_unlocked(false);
	fe_set_language_at(fe_find_object(RB_HEADING), cp_hash_seeded("_BRAND_NAME", c->part->hash));
}

// ScrollPickables 0x8011e10c: no wrap, sounds 8 / 9.
static void rb_scroll(u32 msg) {
	const int was = s_rb.cur;
	if (msg == GS_MSG_LEFT && s_rb.cur > 0)
		s_rb.cur--;
	else if (msg == GS_MSG_RIGHT && s_rb.cur + 1 < s_rb.count)
		s_rb.cur++;
	if (s_rb.cur == was)
		return;
	ts_set_desired(&s_rb.ts, (u32)s_rb.cur + 1);
	rb_redraw_heading();
	fesound_event(msg == GS_MSG_LEFT ? FE_SOUND_BROWSER_LEFT : FE_SOUND_BROWSER_RIGHT);
	ulog("GarageRimsBrandBrowser: %s", cp_name(s_rb.pick[s_rb.cur].part));
}

// NotificationMessage 0x8011e410.
static void rb_message(u32 msg) {
	switch (msg) {
	case GS_MSG_LEFT:
	case GS_MSG_RIGHT:
		rb_scroll(msg);
		break;
	case GS_MSG_ACCEPT: { // the brand remembered, then MoveForwardPackage 0x8011e290
		const RbPickable* c = &s_rb.pick[s_rb.cur];
		s_lastRimBrand = c->part;
		s_lastRimBrandHash = c->brand;
		s_rimBrandPart = c->part;
		static const char k_pkg[] = "MU_GarageRimsStyleBrowser.fng";
		if (!parts_screen_ported(k_pkg)) {
			ulog("GarageRimsBrandBrowser: MoveForwardPackage -> %s (%s) -- not yet", k_pkg, cp_name(c->part));
			return;
		}
		gmgr_push_screen("MU_GarageRimsBrandBrowser.fng");
		s_rb.to = k_pkg;
		s_rb.done = true;
		break;
	}
	case GS_MSG_BACK: // MoveBackPackage 0x8011e2e8
		s_rimBrandPart = NULL;
		s_lastRimBrand = NULL;
		s_rb.to = gmgr_pop_screen();
		s_rb.done = true;
		break;
	case 0xC98356BAu: { // the tick: ThumbnailScroller::Update, CheckForMouseButtonOver (no mouse)
		static u64 last;
		const u64 now = osGetTime();
		float dt = last ? (float)(now - last) / 1000.0f : 0.0f;
		last = now;
		if (dt > 0.1f)
			dt = 0.1f;
		ts_update(&s_rb.ts, dt);
		break;
	}
	default:
		break;
	}
}

// GarageRimsBrandBrowser on MU_GarageRimsBrandBrowser.fng. Returns false when the app is closing;
// *to is the package switched to.
static bool run_rims_brand(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	if (!load_screen("MU_GarageRimsBrandBrowser.fng"))
		return true;
	memset(&s_rb, 0, sizeof s_rb);
	ts_init(&s_rb.ts, "master_thumb", "thumb");
	hbb_send(HBB_MSG_CUSTOMIZE_COLOR);
	gmgr_pop_all_named("MU_GarageRimsBrowser.fng");
	gmgr_pop_all_named("MU_GarageRimsStyleBrowser.fng");
	gmgr_pop_all_named("MU_GarageRimsBrandBrowser.fng");
	// Every part of car type WHEEL_MANUFACTURERS, one pickable per brand (HackHackHack_GetRimsBrandHash
	// folds the NFSU group into one): the texture VISUAL_RIMS_BRAND_<name>, or VISUAL_RIMS_BRAND_NFSU
	// for that group (GetTextureHashForBrand 0x80129a5c is called and its answer dropped).
	const u32 makers = cp_hash("WHEEL_MANUFACTURERS");
	const u32 texSeed = cp_hash("VISUAL_RIMS_BRAND_");
	for (const CarPart* p = cp_get_part(makers, CP_ANY_SLOT, 0, NULL, CP_ANY_LEVEL); p;
	     p = cp_get_part(makers, CP_ANY_SLOT, 0, p, CP_ANY_LEVEL)) {
		const u32 brand = rb_brand_hash(p->hash);
		bool have = false;
		for (int k = 0; k < s_rb.count; k++)
			have = have || s_rb.pick[k].brand == brand;
		if (have)
			continue;
		const u32 tex = cp_hash_seeded(rb_in_nfsu_group(p->hash, true) ? "NFSU" : cp_name(p), texSeed);
		rb_add(p, tex, brand);
	}
	if (!s_rb.count) {
		ulog("GarageRimsBrandBrowser: no WHEEL_MANUFACTURERS parts");
		*to = gmgr_pop_screen();
		return true;
	}
	s_rb.cur = 0;
	for (int k = 0; k < s_rb.count; k++)
		if (s_lastRimBrand && s_rb.pick[k].part == s_lastRimBrand) {
			s_rb.cur = k;
			break;
		}
	ts_snap(&s_rb.ts, (u32)s_rb.cur + 1);
	rb_redraw_heading();
	miniworld_set_car_speed_slow();
	ulog("GarageRimsBrandBrowser: %d brands, brand %s", s_rb.count, cp_name(s_rb.pick[s_rb.cur].part));
	const bool alive = parts_screen_loop(top, bot, rb_message, &s_rb.done);
	*to = s_rb.to;
	if (s_rb.done)
		ulog("GarageRimsBrandBrowser: -> %s", s_rb.to ? s_rb.to : "(none)");
	return alive;
}

// ---- GarageRimsStyleBrowser: a maker's rim styles (TASKS.md #70) -----------------------------
// GC Speed.elf (MU_GarageRimsStyleBrowser.fng): SetLevelIcon 0x8011e518, GetUpgradeEnumFomInt
// 0x8011e5d4, IsRimStyleLocked 0x8011e628, GetStockRim 0x8011e794, ctor 0x8011e7dc,
// ScrollPickables 0x8011ee2c, AddPickable 0x8011ef4c, MoveForwardPackage 0x8011f030,
// MoveBackPackage 0x8011f088, RedrawHeading 0x8011f1a0, NotificationMessage 0x8011f510.
// r13-0x71cc is read in five places and written nowhere, so it is 0: A always goes on to
// MU_GarageRimsBrowser.fng (the sizes), PartsPriceGroup and RimsSizeIcon stay hidden, and the
// install / buy dialogs and +0x84 (back to the brands after an install) are never reached.
// Not yet: the career's newly-unlocked level (UnlockTeller::GetNewlyUnlockedPartLevel 0x801ba0d0,
// mode 1 only).

#define RS_HEADING 0x4863E4C0u  // StyleHeading
#define RS_PRICE_G 0x7C5A7469u  // PartsPriceGroup
#define RS_SIZE    0xC53843DEu  // RimsSizeIcon
#define RS_MAX 20               // the package's thumbnails
#define RIM_SIZE_ATTR  0xEB0101E2u // the rim's size in inches (GetRimSizeIconHash's)
#define RIM_STYLE_ATTR 0x10C98090u // the style hash, also its thumbnail's texture
#define RIM_FIT_ATTR   0xCE7D8DB5u // matched against the car type's +0xdc byte

typedef struct {        // a pickable (0x3c bytes)
	u32 style;          // +0x08 / +0x0c the style hash
	char name[32];      // +0x14 the part's name up to its last space (empty for the NFSU group)
	const CarPart* part;// +0x34 the first part with the style
	bool newly;         // +0x38
} RsPickable;

static struct {
	TScroller ts;          // +0x48
	RsPickable pick[RS_MAX];
	int count, cur;        // +0x40 list, +0x3c current
	bool done;
	const char* to;
} s_rs;

// LastChosenRimStyle (r13-0x71c8, 0 none) and DAT_80341310 (the style GarageRimsBrowser reads; -1
// after a back).
static u32 s_lastRimStyle;
static u32 s_rimStyle = 0xFFFFFFFFu;

static s8 rim_attr_i(const CarPart* p, u32 attr) {
	return (s8)cp_attr(p, attr, 0); // GetAppliedAttributeIParam, a char
}

// IsRimStyleLocked 0x8011e628: never with the +0xef64 word; else locked unless the easter egg has the
// level, the level is under 2 or IsUpgradeUnlocked(3 rims, level), or everything is unlocked.
static bool rs_locked(const CarPart* p) {
	if (rd32le(g_userProfile.state + UP_S_EF64) != 0)
		return false;
	const bool egg = unl_easter_egg_unlocked(1, p->level);
	const bool upg = p->level < 2 || gpb_upgrade_unlocked(3, p->level);
	return !egg && !upg && !unl_unlock_everything();
}

// GetStockRim 0x8011e794: the car type's first rim (slot 0x11, any level).
static const CarPart* rs_stock_rim(void) {
	const u8* info = s_gmgr.editing ? cp_car_type_info(g_globalB, g_globalBLen, rd32le(s_gmgr.editing + 8)) : NULL;
	return info ? cp_get_part(cp_hash((const char*)info), 0x11, 0, NULL, CP_ANY_LEVEL) : NULL;
}

// SetLevelIcon 0x8011e518: levels 0..4 to the HBB's level icons; nothing for others.
static void rs_set_level_icon(const CarPart* p) {
	static const u32 k[5] = { 0x2CBD3C8Du, 0x2CBD3C6Bu, 0x2CBD3C6Cu, 0x2CBD3C6Du, 0x2CBD3C8Fu };
	if (p && p->level <= 4)
		hbb_send(k[p->level]);
}

// The car seen with the style: the stock rim while it is locked.
static void rs_preview(const CarPart* p) {
	gmgr_preview_part(0x11, rs_locked(p) ? rs_stock_rim() : p);
}

// AddPickable 0x8011ef4c: the node, its texture the style hash (VISUAL_PART_RIMS for 0).
static void rs_add(const CarPart* p, u32 style, const char* name, bool newly) {
	if (s_rs.count >= RS_MAX) {
		ulog("GarageRimsStyleBrowser: more styles than the package's %d thumbnails -- %s dropped", RS_MAX, cp_name(p));
		return;
	}
	const int o = ts_add_node(&s_rs.ts, (u32)s_rs.count + 1, false, true);
	if (o >= 0) {
		g_texSet[o] = style ? style : cp_hash("VISUAL_PART_RIMS");
		if (!find_image(g_texSet[o]).tex)
			ulog("GarageRimsStyleBrowser: %s's texture 0x%08lx is not in the front end's packs", cp_name(p),
			     (unsigned long)g_texSet[o]);
	}
	RsPickable* k = &s_rs.pick[s_rs.count++];
	memset(k, 0, sizeof *k);
	k->style = style;
	k->part = p;
	k->newly = newly;
	if (name)
		snprintf(k->name, sizeof k->name, "%s", name);
}

// RedrawHeading 0x8011f1a0: newly unlocked (career only); the heading "%s%s": the pickable's name
// (or the language string <style>_NAME when it has none), then " (%s)" with 0xed56be1f when it is
// the installed one (the same style, or for the NFSU group the same part); r13-0x71cc 0: the price
// group and the size icon hidden.
static void rs_redraw_heading(void) {
	const RsPickable* c = &s_rs.pick[s_rs.cur];
	gmgr_set_newly_unlocked(c->newly && g_browserMode == 1);
	const CarPart* inst = gmgr_installed_part(0x11);
	bool same;
	if (!rb_in_nfsu_group(c->part->x0c, true))
		same = inst && cp_attr(c->part, RIM_STYLE_ATTR, 0) == cp_attr(inst, RIM_STYLE_ATTR, 0);
	else
		same = inst && c->part->hash == inst->hash;
	char suffix[0x40] = "";
	if (same)
		snprintf(suffix, sizeof suffix, " (%s)", lang_text(0xED56BE1Fu));
	const char* name = c->name[0] ? c->name : lang_text(cp_hash_seeded("_NAME", c->style));
	fe_printf_at(fe_find_object(RS_HEADING), "%s%s", name, suffix);
	fe_set_visible(RS_PRICE_G, false);
	fe_set_visible(RS_SIZE, false);
}

// ScrollPickables 0x8011ee2c: no wrap; the level icon, the preview, the strip, the heading, sounds
// 8 / 9.
static void rs_scroll(u32 msg) {
	const int was = s_rs.cur;
	if (msg == GS_MSG_LEFT && s_rs.cur > 0)
		s_rs.cur--;
	else if (msg == GS_MSG_RIGHT && s_rs.cur + 1 < s_rs.count)
		s_rs.cur++;
	if (s_rs.cur == was)
		return;
	const RsPickable* c = &s_rs.pick[s_rs.cur];
	rs_set_level_icon(c->part);
	rs_preview(c->part);
	ts_set_desired(&s_rs.ts, (u32)s_rs.cur + 1);
	rs_redraw_heading();
	fesound_event(msg == GS_MSG_LEFT ? FE_SOUND_BROWSER_LEFT : FE_SOUND_BROWSER_RIGHT);
	ulog("GarageRimsStyleBrowser: %s (level %d%s)", c->name[0] ? c->name : cp_name(c->part), c->part->level,
	     rs_locked(c->part) ? ", locked" : "");
}

// NotificationMessage 0x8011f510 with r13-0x71cc 0.
static void rs_message(u32 msg) {
	switch (msg) {
	case GS_MSG_LEFT:
	case GS_MSG_RIGHT:
		rs_scroll(msg);
		break;
	case GS_MSG_ACCEPT: {
		const RsPickable* c = &s_rs.pick[s_rs.cur];
		if (rs_locked(c->part)) {
			fesound_trigger(7);
			return;
		}
		s_lastRimStyle = c->style;
		// MoveForwardPackage 0x8011f030: this screen on the list, DAT_80341310 = the style, the sizes.
		static const char k_pkg[] = "MU_GarageRimsBrowser.fng";
		s_rimStyle = c->style;
		if (!parts_screen_ported(k_pkg)) {
			ulog("GarageRimsStyleBrowser: MoveForwardPackage -> %s (style 0x%08lx) -- not yet", k_pkg,
			     (unsigned long)c->style);
			return;
		}
		gmgr_push_screen("MU_GarageRimsStyleBrowser.fng");
		s_rs.to = k_pkg;
		s_rs.done = true;
		break;
	}
	case GS_MSG_BACK: // MoveBackPackage 0x8011f088
		s_rimStyle = 0xFFFFFFFFu;
		s_rs.to = gmgr_pop_screen();
		s_rs.done = true;
		break;
	case 0xC98356BAu: { // the tick: ThumbnailScroller::Update, CheckForMouseButtonOver (no mouse)
		static u64 last;
		const u64 now = osGetTime();
		float dt = last ? (float)(now - last) / 1000.0f : 0.0f;
		last = now;
		if (dt > 0.1f)
			dt = 0.1f;
		ts_update(&s_rs.ts, dt);
		break;
	}
	default:
		break;
	}
}

// GarageRimsStyleBrowser on MU_GarageRimsStyleBrowser.fng. Returns false when the app is closing;
// *to is the package switched to.
static bool run_rims_style(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	const CarPart* brand = s_rimBrandPart; // DAT_8034130c
	if (!brand) {
		*to = gmgr_pop_screen();
		return true;
	}
	if (!load_screen("MU_GarageRimsStyleBrowser.fng"))
		return true;
	memset(&s_rs, 0, sizeof s_rs);
	ts_init(&s_rs.ts, "master_thumb", "thumb");
	hbb_send(HBB_MSG_CUSTOMIZE_COLOR);
	hbb_send(HBB_MSG_SHOW);
	const u8* career = g_userProfile.state + UP_S_CAREER;
	const bool ef64 = rd32le(g_userProfile.state + UP_S_EF64) != 0;
	const u8* info = s_gmgr.editing ? cp_car_type_info(g_globalB, g_globalBLen, rd32le(s_gmgr.editing + 8)) : NULL;
	const s8 fit = info ? (s8)info[0xdc] : 0; // CarTypeInfo +0xdc
	const s8 instSize = rim_attr_i(gmgr_installed_part(0x11), RIM_SIZE_ATTR);
	const bool brandNfsu = rb_in_nfsu_group(brand->hash, true);
	if (g_browserMode == 1)
		ulog("GarageRimsStyleBrowser: UnlockTeller::GetNewlyUnlockedPartLevel(0x11) (the career) -- not yet");
	const u32 wheels = cp_hash("WHEELS");
	for (const CarPart* p = cp_get_part(wheels, CP_ANY_SLOT, 0, NULL, CP_ANY_LEVEL); p;
	     p = cp_get_part(wheels, CP_ANY_SLOT, 0, p, CP_ANY_LEVEL)) {
		const bool bought = unl_has_bought_part(career, p);
		bool allow = true; // r13-0x71cc 0
		if (p->level == 4 && !bought)
			allow = false;
		if (unl_unlock_everything())
			allow = true;
		if (ef64 && (p->level < 4 || (p->level == 4 && bought)))
			allow = true;
		const bool egg = g_browserMode == 2 &&
		                 ((unl_easter_egg_unlocked(1, 2) && p->level == 1) || unl_easter_egg_unlocked(1, p->level));
		const bool include = allow || egg;
		const bool group = rb_in_nfsu_group(p->x0c, true) && brandNfsu;
		if (!group && p->x0c != brand->hash)
			continue;
		const u32 style = cp_attr(p, RIM_STYLE_ATTR, 0);
		// r13-0x71cc 0: the installed rim's size; and the car type's fit.
		const bool fits = rim_attr_i(p, RIM_SIZE_ATTR) == instSize && rim_attr_i(p, RIM_FIT_ATTR) == fit;
		bool have = false;
		for (int k = 0; k < s_rs.count; k++)
			have = have || s_rs.pick[k].style == style;
		if (have || !fits || !include)
			continue;
		if (group) {
			rs_add(p, style, NULL, false);
			continue;
		}
		// The name up to its last space.
		char name[32] = "";
		const char* n = cp_name(p);
		int sp = -1;
		for (int i = (int)strlen(n) - 1; i >= 0 && sp < 0; i--)
			if (n[i] == ' ')
				sp = i;
		for (int i = 0; i < sp && i < (int)sizeof name - 1; i++)
			name[i] = n[i];
		rs_add(p, style, name, false);
	}
	if (!s_rs.count) {
		ulog("GarageRimsStyleBrowser: no styles for %s (size %d, fit %d)", cp_name(brand), instSize, fit);
		*to = gmgr_pop_screen();
		return true;
	}
	s_rs.cur = 0;
	for (int k = 0; k < s_rs.count; k++)
		if (s_lastRimStyle && s_rs.pick[k].style == s_lastRimStyle) {
			s_rs.cur = k;
			break;
		}
	const RsPickable* c = &s_rs.pick[s_rs.cur];
	ts_snap(&s_rs.ts, (u32)s_rs.cur + 1);
	rs_set_level_icon(c->part);
	rs_preview(c->part);
	rs_redraw_heading();
	ulog("GarageRimsStyleBrowser: %s, %d styles (size %d, fit %d), style %s", cp_name(brand), s_rs.count, instSize, fit,
	     c->name[0] ? c->name : cp_name(c->part));
	const bool alive = parts_screen_loop(top, bot, rs_message, &s_rs.done);
	*to = s_rs.to;
	if (s_rs.done)
		ulog("GarageRimsStyleBrowser: -> %s", s_rs.to ? s_rs.to : "(none)");
	return alive;
}

// ---- GarageRimsBrowser: a rim style's sizes, installed from here (TASKS.md #70) ---------------
// GC Speed.elf (MU_GarageRimsBrowser.fng): ctor 0x8011fb28, BuildPickablesList 0x8011fbc8,
// CanPlayerPurchasePart 0x8011fec8, IsInstallingPart 0x8011ff68, IsBuyingPart 0x80120040,
// IsPartLocked 0x80120104 (calls EasterEggs::IsPartUnlocked and returns 0 either way),
// ScrollPickables 0x80120148, AddPickable 0x801202c4, MoveBackPackage 0x80120364, RedrawHeading
// 0x801203b0, NotificationMessage 0x80120598; GetRimSizeIconHash 0x8011f0d4, IsOwnedPart
// 0x800f1264. The ctor sets +0x84 = 1, so the car type's fit (attr 0xCE7D8DB5) is never checked:
// every size of the style is listed. Not yet (logged): the career (mode 1: HasBoughtPart, the
// money check, BuyPart and SetRimsBrandOwned 0x80129afc).

#define RM_HEADING 0x5962D557u  // RimHeading
#define RM_PRICE_G 0x7C5A7469u  // PartsPriceGroup
#define RM_PRICE   0x082D80BCu  // PartsPrice
#define RM_SIZE    0xC53843DEu  // RimsSizeIcon
#define RM_MAX 20               // the package's thumbnails

static struct {
	TScroller ts;              // +0x48
	const CarPart* pick[RM_MAX]; // the list at +0x40 (node +0x08 / +0x0c the part)
	int count, cur;            // +0x3c current
	bool installed;            // +0x88: back to the brands on the next tick
	bool done;
	const char* to;
} s_rm;

// GetRimSizeIconHash 0x8011f0d4: RIM_SIZE_15 .. RIM_SIZE_21, 0 for other sizes.
static u32 rim_size_icon_hash(int size) {
	if (size < 15 || size > 21)
		return 0;
	char b[16];
	snprintf(b, sizeof b, "RIM_SIZE_%d", size);
	return cp_hash(b);
}

// IsOwnedPart 0x800f1264: everything unlocked (r13-0x74a8) or bought.
static bool part_owned(const CarPart* p) {
	return unl_unlock_everything() || unl_has_bought_part(g_userProfile.state + UP_S_CAREER, p);
}

// The size icon: hidden for a size it has no texture for.
static void rm_set_size_icon(const CarPart* p) {
	const u32 icon = rim_size_icon_hash(rim_attr_i(p, RIM_SIZE_ATTR)); // +0x8c
	fe_set_visible(RM_SIZE, icon != 0);
	const int o = fe_find_object(RM_SIZE);
	if (icon && o >= 0)
		g_texSet[o] = icon;
}

// AddPickable 0x801202c4: the node, its texture the style hash (VISUAL_PART_RIMS for 0).
static void rm_add(const CarPart* p, u32 style) {
	if (s_rm.count >= RM_MAX) {
		ulog("GarageRimsBrowser: more sizes than the package's %d thumbnails -- %s dropped", RM_MAX, cp_name(p));
		return;
	}
	const int o = ts_add_node(&s_rm.ts, (u32)s_rm.count + 1, false, true);
	if (o >= 0)
		g_texSet[o] = style ? style : cp_hash("VISUAL_PART_RIMS");
	s_rm.pick[s_rm.count++] = p;
}

// RedrawHeading 0x801203b0: the part's name up to its last space ("%s", 0x8027cce4), the level
// icon, the price ("%d") unless in Customize or owned, the size icon.
static void rm_redraw_heading(void) {
	const CarPart* p = s_rm.pick[s_rm.cur];
	char name[32] = "";
	const char* n = cp_name(p);
	int sp = -1;
	for (int i = (int)strlen(n) - 1; i >= 0 && sp < 0; i--)
		if (n[i] == ' ')
			sp = i;
	for (int i = 0; i < sp && i < (int)sizeof name - 1; i++)
		name[i] = n[i];
	fe_printf(RM_HEADING, "%s", name);
	hbb_send(gmgr_msg_for_upgrade_level(p->level));
	if (g_browserMode == 2 || part_owned(p))
		fe_set_visible(RM_PRICE_G, false);
	else {
		fe_set_visible(RM_PRICE_G, true);
		fe_printf(RM_PRICE, "%d", (int)car_part_cost(p));
	}
	rm_set_size_icon(p);
}

// ScrollPickables 0x80120148: the size icon hidden, then no wrap; on a move the strip, the
// heading, the preview and sounds 8 / 9.
static void rm_scroll(u32 msg) {
	fe_set_visible(RM_SIZE, false);
	const int was = s_rm.cur;
	if (msg == GS_MSG_LEFT && s_rm.cur > 0)
		s_rm.cur--;
	else if (msg == GS_MSG_RIGHT && s_rm.cur + 1 < s_rm.count)
		s_rm.cur++;
	const CarPart* p = s_rm.pick[s_rm.cur];
	rm_set_size_icon(p);
	if (s_rm.cur == was)
		return;
	ts_set_desired(&s_rm.ts, (u32)s_rm.cur + 1);
	rm_redraw_heading();
	gmgr_preview_part(p->slot, p);
	fesound_event(msg == GS_MSG_LEFT ? FE_SOUND_BROWSER_LEFT : FE_SOUND_BROWSER_RIGHT);
	ulog("GarageRimsBrowser: %s (size %d, level %d)", cp_name(p), rim_attr_i(p, RIM_SIZE_ATTR), p->level);
}

// IsInstallingPart 0x8011ff68: always in Customize (mode 2); the career's checks are not yet.
static bool rm_is_installing(const CarPart* p) {
	(void)p;
	if (g_browserMode == 1) {
		ulog("GarageRimsBrowser: the career's install check (HasBoughtPart, IsPartInstalled) -- not yet");
		return false;
	}
	return g_browserMode == 2;
}

// IsBuyingPart 0x80120040: never in Customize.
static bool rm_is_buying(const CarPart* p) {
	(void)p;
	if (g_browserMode == 1)
		ulog("GarageRimsBrowser: buying (HasBoughtPart, CanPlayerPurchasePart) -- not yet");
	return false;
}

// NotificationMessage 0x80120598.
static void rm_message(u32 msg) {
	switch (msg) {
	case GS_MSG_LEFT:
	case GS_MSG_RIGHT:
		rm_scroll(msg);
		break;
	case GS_MSG_BACK: // MoveBackPackage 0x80120364: SyncActualToEditing(0), PopScreen
		gmgr_sync_actual_to_editing();
		s_rm.to = gmgr_pop_screen();
		s_rm.done = true;
		break;
	case GS_MSG_ACCEPT: {
		const CarPart* p = s_rm.pick[s_rm.cur];
		const bool installing = rm_is_installing(p);
		const bool buying = rm_is_buying(p);
		if (installing)
			gpb_confirm(0x76D94941u, 0x639u, GPB_MSG_INSTALL, 0x541389E5u);
		else if (buying)
			gpb_confirm(0x39223856u, 0x639u, GPB_MSG_BUY, 0x541389E5u);
		break;
	}
	case GPB_MSG_INSTALL: { // 0xf0aadebb: InstallPart (slot 5 twice, as retail), then back
		const CarPart* p = s_rm.pick[s_rm.cur];
		if (p->slot == 5)
			gmgr_install_part(5, p);
		gmgr_install_part(p->slot, p);
		ulog("GarageRimsBrowser: installed %s (slot 0x%x)", cp_name(p), p->slot);
		s_rm.installed = true;
		break;
	}
	case GPB_MSG_BUY: { // 0x2f6484d0 (the career's): InstallPart, BuyPart, SetRimsBrandOwned
		const CarPart* p = s_rm.pick[s_rm.cur];
		gmgr_install_part(p->slot, p);
		ulog("GarageRimsBrowser: BuyPart / SetRimsBrandOwned (the career) -- not yet");
		rm_redraw_heading();
		s_rm.installed = true;
		break;
	}
	case 0xC98356BAu: { // the tick: ThumbnailScroller::Update; after an install the brands
		static u64 last;
		const u64 now = osGetTime();
		float dt = last ? (float)(now - last) / 1000.0f : 0.0f;
		last = now;
		if (dt > 0.1f)
			dt = 0.1f;
		ts_update(&s_rm.ts, dt);
		if (s_rm.installed && !s_rm.done) {
			// FEngSwitchPackages, not a pop: GarageRimsBrandBrowser's ctor takes the three rim
			// packages off the list.
			s_rm.to = "MU_GarageRimsBrandBrowser.fng";
			s_rm.done = true;
		}
		break;
	}
	default:
		break;
	}
}

// GarageRimsBrowser on MU_GarageRimsBrowser.fng. Returns false when the app is closing; *to is the
// package switched to.
static bool run_rims_sizes(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	if (!load_screen("MU_GarageRimsBrowser.fng"))
		return true;
	memset(&s_rm, 0, sizeof s_rm);
	ts_init(&s_rm.ts, "master_thumb", "thumb");
	hbb_send(HBB_MSG_CUSTOMIZE_COLOR);
	// BuildPickablesList 0x8011fbc8: every WHEELS part with the chosen style (DAT_80341310); for a
	// brand outside the NFSU group its parts (x0c == r13-0x71d4) with a new name or part hash, for
	// the group the group's parts with a new name. +0x84 = 1: no fit check.
	const u32 style = s_rimStyle;
	const u32 brand = s_lastRimBrandHash;
	const bool brandNfsu = rb_in_nfsu_group(brand, true); // IsNFSUBrand 0x8011dd5c
	u32 names[RM_MAX], hashes[RM_MAX];
	int n = 0;
	const u32 wheels = cp_hash("WHEELS");
	for (const CarPart* p = cp_get_part(wheels, CP_ANY_SLOT, 0, NULL, CP_ANY_LEVEL); p && n < RM_MAX;
	     p = cp_get_part(wheels, CP_ANY_SLOT, 0, p, CP_ANY_LEVEL)) {
		if (cp_attr(p, RIM_STYLE_ATTR, 0) != style)
			continue;
		const u32 nh = cp_hash(cp_name(p));
		bool haveName = false, haveHash = false;
		for (int k = 0; k < n; k++) {
			haveName = haveName || names[k] == nh;
			haveHash = haveHash || hashes[k] == p->hash;
		}
		if (!brandNfsu) {
			if (p->x0c != brand || (haveName && haveHash))
				continue;
		} else if (!rb_in_nfsu_group(p->x0c, true) || haveName)
			continue;
		names[n] = nh;
		hashes[n] = brandNfsu ? 0 : p->hash; // the group's branch leaves its slot 0
		n++;
		rm_add(p, cp_attr(p, RIM_STYLE_ATTR, 0));
	}
	if (!s_rm.count) { // retail reads the empty list's head as a node
		ulog("GarageRimsBrowser: no sizes for style 0x%08lx (brand 0x%08lx)", (unsigned long)style,
		     (unsigned long)brand);
		*to = gmgr_pop_screen();
		return true;
	}
	s_rm.cur = 0; // the first node, not the installed rim
	const CarPart* p = s_rm.pick[0];
	ts_snap(&s_rm.ts, 1);
	rm_redraw_heading();
	gmgr_preview_part(p->slot, p);
	ulog("GarageRimsBrowser: %d sizes of style 0x%08lx, %s (size %d)", s_rm.count, (unsigned long)style, cp_name(p),
	     rim_attr_i(p, RIM_SIZE_ATTR));
	const bool alive = parts_screen_loop(top, bot, rm_message, &s_rm.done);
	*to = s_rm.to;
	if (s_rm.done)
		ulog("GarageRimsBrowser: -> %s", s_rm.to ? s_rm.to : "(none)");
	return alive;
}

// ---- GaragePaintModScreen: Visual's Paint screen (TASKS.md #70) ------------------------------
// GC Speed.elf (MU_GaragePaintMod.fng): ctor 0x8011d410, AddCategory 0x8011d6f0, ScrollPickables
// 0x8011d780, RedrawHeading 0x8011d854, MoveBackPackage 0x8011d91c, MoveForwardPackage 0x8011d964,
// NotificationMessage 0x8011d9c0, NotifySoundMessage 0x8012eee4 (FilterSoundForBrowser);
// GarageManager::GetInstalledPhysicsUpgradeLevel 0x8011562c, IsPerformanceUpgradeLocked 0x8011ade0,
// MapPhysicsUpgradeToCareerUpgrade 0x801b5858, FindPartWithLevel 0x801153a8. Each category opens
// the colour picker (ColorPicker, below) on its part: the body, the rims, the spoiler, the engine
// accent, the brake calipers, the muffler tip. Not yet: the career's newly-unlocked bit (mode 1,
// UnlockTeller::IsCareerPartNewlyUnlocked).

#define GPM_HEADING 0x79798547u // the category's name string
#define GPM_MAX     6

typedef struct {        // a node (0x14 bytes)
	int id;             // +0x08 the paint category
	u32 lang;           // +0x0c
	const char* pkg;    // +0x10
} GpmPickable;

static struct {
	TScroller ts;               // +0x48 ("master_thumb", "thumb")
	GpmPickable pick[GPM_MAX];  // +0x40 the list
	int count, cur;             // +0x3c the current one
	u32 carHash;                // the editing car's type name hash (FECarConfig::GetCarType)
	bool done;
	const char* to;
} s_gpm;

static int s_lastPaintCategory;   // GaragePaintModScreen::LastChosen r13-0x71d8 (0x803c14e4)
static int s_chosenPaintCategory; // ChosenPaintCategory r13-0x71dc, read by Is*Painting

// NFSUG-3DS: the GameCube's categories push "ColorPicker.fng"; the PC's push its own
// PC_ColorPicker.fng (Speed.exe 0x50c203..0x50c353), the package the PC data has.
static const char k_colorPickerPkg[] = "PC_ColorPicker.fng";

// DAT_8032bf70: the profile's GC +0xef64 word (UP_S_EF64; 0 by default).
static bool profile_ef64(void) {
	return rd32le(g_userProfile.state + UP_S_EF64) != 0;
}

// GetInstalledPhysicsUpgradeLevel 0x8011562c: PhysicsUpgradeSpecification::GetUpgradeLevel
// 0x8017d29c (UpgradeLevel[path]) on the installed ride's spec (GarageManager +0x734). PORT: the
// car config's spec (+0x2e0), which FECarConfig::BuildRide copies into the ride.
static int gmgr_physics_level(int path) {
	return s_gmgr.editing && path >= 0 ? (int)rd32le(s_gmgr.editing + 0x2e0 + 4 * path) : 0;
}

// MapPhysicsUpgradeToCareerUpgrade 0x801b5858: ePhysicsUpgradePath 0..10 -> eUpgradeTypes, -1.
static int map_physics_to_career_upgrade(int path) {
	static const s8 k[11] = { 0x10, 0x15, 0x12, 0x16, 0x18, 0x17, 0x13, 0x14, 0x11, 8, 5 };
	return path >= 0 && path < 11 ? k[path] : -1;
}

// IsPerformanceUpgradeLocked 0x8011ade0: never with unlock-all or (Customize and the ef64 word);
// else locked unless its easter egg (EasterEggs::IsPerfUnlocked, type 2) or the career unlocked it.
static bool perf_upgrade_locked(int path, int level) {
	if (unl_unlock_everything() || (g_browserMode == 2 && profile_ef64()))
		return false;
	if (unl_easter_egg_unlocked(2, level))
		return false;
	const int up = map_physics_to_career_upgrade(path);
	return !(up >= 0 && career_is_upgrade_unlocked(g_userProfile.state + UP_S_CAREER, up, level));
}

// FindPartWithLevel 0x801153a8: the car's first part in `slot` whose upgrade level is `level`.
static const CarPart* find_part_with_level(u32 car, int slot, int level) {
	for (const CarPart* p = cp_get_part(car, slot, 0, NULL, CP_ANY_LEVEL); p;
			p = cp_get_part(car, slot, 0, p, CP_ANY_LEVEL))
		if ((int)p->level == level)
			return p;
	return NULL;
}

// AddCategory 0x8011d6f0: the list entry, then the node (texture when non-zero, not locked).
static void gpm_add(int id, u32 lang, u32 tex, const char* pkg) {
	if (s_gpm.count >= GPM_MAX)
		return;
	s_gpm.pick[s_gpm.count++] = (GpmPickable){ id, lang, pkg };
	const int o = ts_add_node(&s_gpm.ts, (u32)id, false, true);
	if (o >= 0 && tex)
		g_texSet[o] = tex;
}

// RedrawHeading 0x8011d854: the level icon off, newly unlocked (the career's teller: not yet, so
// off), the category's name.
static void gpm_redraw_heading(void) {
	hbb_send(0x50FE8C15u);
	gmgr_set_newly_unlocked(false);
	if (s_gpm.count)
		fe_set_language_at(fe_find_object(GPM_HEADING), s_gpm.pick[s_gpm.cur].lang);
}

// ScrollPickables 0x8011d780: no wrap, sounds 8 / 9.
static void gpm_scroll(u32 msg) {
	const int was = s_gpm.cur;
	if (msg == GS_MSG_LEFT && s_gpm.cur > 0)
		s_gpm.cur--;
	else if (msg == GS_MSG_RIGHT && s_gpm.cur + 1 < s_gpm.count)
		s_gpm.cur++;
	if (s_gpm.cur == was)
		return;
	ts_set_desired(&s_gpm.ts, (u32)s_gpm.pick[s_gpm.cur].id);
	gpm_redraw_heading();
	fesound_event(msg == GS_MSG_LEFT ? FE_SOUND_BROWSER_LEFT : FE_SOUND_BROWSER_RIGHT);
	ulog("GaragePaintModScreen: category %d", s_gpm.pick[s_gpm.cur].id);
}

// MoveForwardPackage 0x8011d964: LastChosen, this screen on the list, the colour picker.
static void gpm_move_forward(void) {
	const GpmPickable* c = &s_gpm.pick[s_gpm.cur];
	if (!c->pkg)
		return;
	if (!parts_screen_ported(c->pkg)) {
		ulog("GaragePaintModScreen: MoveForwardPackage -> %s -- not yet", c->pkg);
		return;
	}
	s_lastPaintCategory = c->id;
	gmgr_push_screen("MU_GaragePaintMod.fng");
	s_gpm.to = c->pkg;
	s_gpm.done = true;
}

// NotificationMessage 0x8011d9c0, accept (0x0c407210): the chosen category; rims, the spoiler and
// the muffler tip need their part fitted (level not 0); the engine accent and the calipers need
// the engine / brake upgrade, or a fitted part, or the car's part at the upgrade's level (which
// is previewed); the body always goes on. Otherwise GenericOKDialog.fng says so.
static void gpm_accept(void) {
	s_chosenPaintCategory = s_gpm.count ? s_gpm.pick[s_gpm.cur].id : 0;
	const int id = s_chosenPaintCategory;
	int slot = 0;
	bool upgrade = false, ok = false;
	if (id == 4)
		slot = 0x11;
	else if (id == 2)
		slot = 0xb;
	else if (id == 5)
		slot = 0xf;
	else if (id == 8 || id == 0xb) {
		const int path = id == 8 ? 2 : 8, partSlot = id == 8 ? 0xc : 0x10;
		upgrade = true;
		ok = gmgr_physics_level(path) > 0;
		const CarPart* p = gmgr_installed_part(partSlot);
		if (!p) {
			p = find_part_with_level(s_gpm.carHash, partSlot, gmgr_physics_level(path));
			if (p && p->level != 0)
				gmgr_preview_part(partSlot, p);
			else
				p = NULL;
		}
		if (p && p->level != 0)
			ok = true;
	}
	if (upgrade ? ok : (slot == 0 || (gmgr_installed_part(slot) && gmgr_installed_part(slot)->level != 0))) {
		gpm_move_forward();
		return;
	}
	ulog("GaragePaintModScreen: category %d has no part to paint -- GenericOKDialog.fng", id);
	ok_dialog_open(0x1FE3A85Au, 0x639u, 0, 0, NULL);
}

static void gpm_message(u32 msg) {
	switch (msg) {
	case GS_MSG_LEFT:
	case GS_MSG_RIGHT:
		gpm_scroll(msg);
		break;
	case GS_MSG_ACCEPT:
		gpm_accept();
		break;
	case GS_MSG_BACK: // MoveBackPackage 0x8011d91c: PopScreen, LastChosen 0
		s_gpm.to = gmgr_pop_screen();
		s_lastPaintCategory = 0;
		s_gpm.done = true;
		break;
	case 0xC98356BAu: { // the tick: ThumbnailScroller::Update, CheckForMouseButtonOver (no mouse)
		static u64 last;
		const u64 now = osGetTime();
		float dt = last ? (float)(now - last) / 1000.0f : 0.0f;
		last = now;
		if (dt > 0.1f)
			dt = 0.1f;
		ts_update(&s_gpm.ts, dt);
		break;
	}
	default:
		break;
	}
}

// GaragePaintModScreen on MU_GaragePaintMod.fng. Returns false when the app is closing; *to is the
// package switched to.
static bool run_paint_mod(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	if (!load_screen("MU_GaragePaintMod.fng"))
		return true;
	memset(&s_gpm, 0, sizeof s_gpm);
	ts_init(&s_gpm.ts, "master_thumb", "thumb");
	hbb_push(); // FEngPushPackage("MU_HorizontalBrowserBack.fng") when it is not pushed
	hbb_send(HBB_MSG_CUSTOMIZE_COLOR);
	const u8* info = s_gmgr.editing ? cp_car_type_info(g_globalB, g_globalBLen, rd32le(s_gmgr.editing + 8)) : NULL;
	s_gpm.carHash = info ? cp_hash((const char*)info) : 0;
	const bool ef64 = profile_ef64();
	const u8* career = g_userProfile.state + UP_S_CAREER;
	if (g_browserMode == 1)
		ulog("GaragePaintModScreen: the career's newly-unlocked bit (IsCareerPartNewlyUnlocked) -- not yet");
	gpm_add(0, 0xA3B76154u, cp_hash("PAINT_MOD_BASE"), k_colorPickerPkg);
	gpm_add(4, 0xD223F84Au, cp_hash("PAINT_MOD_PART_RIMS"), k_colorPickerPkg);
	gpm_add(2, 0xA8D7E6EDu, cp_hash("PAINT_MOD_PART_SPOILER"), k_colorPickerPkg);
	if (gmgr_physics_level(2) > 1 && (ef64 || !perf_upgrade_locked(2, 2)))
		gpm_add(8, 0x4E875A92u, cp_hash("PAINT_MOD_PART_ENGINE_ACCENT"), k_colorPickerPkg);
	if (ef64 || !perf_upgrade_locked(8, 1))
		gpm_add(0xb, 0x87B7EB73u, cp_hash("PAINT_MOD_PART_BRAKE_CALIPERS"), k_colorPickerPkg);
	if (ef64 || career_is_upgrade_unlocked(career, 2, 2) || unl_easter_egg_unlocked(1, 2))
		gpm_add(5, 0xA6343AECu, cp_hash("PAINT_MOD_PART_MUFFLER_TIP"), k_colorPickerPkg);
	s_gpm.cur = 0; // LastChosen, else the first
	for (int k = 0; k < s_gpm.count; k++)
		if (s_gpm.pick[k].id == s_lastPaintCategory) {
			s_gpm.cur = k;
			break;
		}
	ts_snap(&s_gpm.ts, (u32)s_gpm.pick[s_gpm.cur].id);
	gpm_redraw_heading();
	ulog("GaragePaintModScreen: mode %d, %d categories (engine level %d, brakes %d), category %d", g_browserMode,
	     s_gpm.count, gmgr_physics_level(2), gmgr_physics_level(8), s_gpm.pick[s_gpm.cur].id);
	const bool alive = parts_screen_loop(top, bot, gpm_message, &s_gpm.done);
	*to = s_gpm.to;
	if (s_gpm.done)
		ulog("GaragePaintModScreen: -> %s", s_gpm.to ? s_gpm.to : "(none)");
	return alive;
}

// ---- The Performance screens: category, tuner, brand package (TASKS.md #70) -----------------
// GC Speed.elf: ChooseGaragePerfPath (MU_GaragePerformanceCategory.fng): ctor 0x8011ae8c,
// AddCategory 0x8011b0e0, ScrollPickables 0x8011b1a8, RedrawHeading 0x8011b27c,
// MoveForwardPackage 0x8011b36c, MoveBackPackage 0x8011b480, NotificationMessage 0x8011b4c0.
// GaragePerfTuner (MU_GaragePerformanceTuner.fng): ctor 0x8011b68c, dtor 0x8011bb64,
// IsUpgradeLocked 0x8011bc18, IsUpgradeInstallable 0x8011bc64, HasUpgradeBeenPurchasedAlready
// 0x8011bcf0, CanPlayerPurchaseUpgradeLevel 0x8011bdbc, AddLevel 0x8011be9c, ScrollPickables
// 0x8011bf20, RedrawHeading 0x8011c0a0, MoveBackPackage 0x8011c504, MoveForwardPackage
// 0x8011c558, NotificationMessage 0x8011c5a0. GaragePerfBrandPackage
// (MU_GaragePerformanceBrand.fng): ctor 0x8011c9b0, AddBrandPack 0x8011cb6c, ScrollPickables
// 0x8011cbe4, RedrawHeading 0x8011cd0c, MoveBackPackage 0x8011ce20, IsInstallingUpgrade
// 0x8011ce60, IsBuyingUpgrade 0x8011cec0, NotificationMessage 0x8011cf18. Every one's
// NotifySoundMessage is FilterSoundForBrowser. GarageManager: PreviewPhysicsUpgrade 0x80115488,
// InstallPhysicsUpgrade 0x80115558, BuyPhysicsUpgrade 0x801155ec (FECareerManager::
// BuyPerformanceUpgrade 0x801b7af8), SetInstalledTurboBrand 0x8011cf0c; GetBrakeForPerfUpgrade
// 0x801152f8, GetEngineForPerfUpgrade 0x80115448; the brand packages: FRONTB's chunks 0x34A09
// (LoaderPerfUpgradeLevelInfoChunk 0x801b52c8, GetPerfUpgradeLevelInfo 0x801b5220) and 0x34A0A
// (LoaderPerfUpgradePackageChunk 0x801b543c, GetPerfUpgradeDesc 0x801b5230); GetNameFromBrand
// 0x801b5288 ("BRAND_%d"). Not ported: the career's "newly unlocked" level
// (UnlockTeller::GetNewlyUnlockedPerformanceLevel, which needs the event's description), the
// tuner's first-visit speech (FECareerManager::HasDoneSomething / PlaySpeechStream). The magazine
// tasks: gmgr_install_physics (magazine.c mag_check_physics).

#define PERF_MAX_PATHS   9
#define PERF_MAX_LEVELS  4
#define PERF_MAX_PACKS   8
#define PERF_HEADING     0x02F66D5Au // the category's name
#define PERF_LOCKED_ICON 0xA8A3681Au // LockedIcon
#define PERF_MSG_INSTALL 0xF0AADEBBu // the install confirmation's yes
#define PERF_MSG_BUY     0x2F6484D0u // the buy confirmation's yes
#define PERF_BLURB_MS    1000        // 1.0 s (0x8027ca7c) of RealTimer ticks x 0.00025 (0x8027ca78)

static int s_perfPath;       // SetPerformanceTunerCategory: the path r13-0x71ec
static u32 s_perfLang;       //   and its name r13-0x71e8
static int s_perfBrandLevel; // SetPerfBrandLevel r13-0x71e4
static int s_lastPerfPath;   // ChooseGaragePerfPath's last chosen r13-0x7204
static int s_perfStatsState; // PerfStatsScreen's ePerfStatsTradeStates DAT_80341314

// A RideInfo as the trade-in hands it on: its parts (CarRide), its upgrade spec (+0x08) and its
// CarTypeInfo.
typedef struct {
	CarRide ride;
	u8 spec[RI_SPEC_SIZE];
	const u8* cti;
} TradeRide;

// CarTradeManager (r13-0x73c4, 0xe40 bytes: two RideInfos): +0x000 the player's career car, +0x720
// the car it is traded for. UndergroundTradeCarScreen makes it and fills it on accept;
// PerfStatsScreen's trade states show them; UndergroundTradeConfirmScreen trades and deletes it.
static struct {
	bool live;      // r13-0x73c4 != NULL
	TradeRide player, trade;
	float diff;     // the TradeableCar's +0xe58 (PORT: kept; ExecuteTrade works it out again, the same)
} s_ctm;

// FECarConfig::BuildRide 0x800ba15c (player 0) of car config `cfg` into `r`.
static bool trade_build_config_ride(const u8* cfg, TradeRide* r) {
	memset(r, 0, sizeof *r);
	r->cti = cp_car_type_info(g_globalB, g_globalBLen, rd32le(cfg + 8));
	if (!r->cti)
		return false;
	r->ride.type = (int)rd32le(r->cti + 0xc50);
	u32 skin, wheel;
	if (!cp_resolve_config(g_globalB, g_globalBLen, cfg, 0, r->ride.car, r->ride.ride, &skin, &wheel))
		return false;
	memcpy(r->spec, cfg + 0x2e0, RI_SPEC_SIZE);
	return true;
}

static u32 perf_rd16(const u8* p) {
	return (u32)p[0] | (u32)p[1] << 8;
}

// FRONTB's chunk `want` (its body; *size its length), or NULL.
static const u8* perf_find_chunk(const u8* d, u32 a, u32 b, u32 want, u32* at, u32* size) {
	while (a + 8 <= b) {
		const u32 id = rd32le(d + a), sz = rd32le(d + a + 4);
		if (a + 8 + sz > b)
			return NULL;
		if (id == want) {
			*at = a;
			*size = sz;
			return d + a + 8;
		}
		if (id & 0x80000000u) {
			const u8* p = perf_find_chunk(d, a + 8, a + 8 + sz, want, at, size);
			if (p)
				return p;
		}
		a += 8 + sz;
	}
	return NULL;
}

// The loaders' tables: each starts at (chunk + 0x17) & ~0xf, 16-byte records.
static const u8* perf_table(u32 id, int* count) {
	u32 at = 0, size = 0;
	*count = 0;
	if (!g_frontB || !perf_find_chunk(g_frontB, 0, g_frontBLen, id, &at, &size))
		return NULL;
	const u32 o = (at + 0x17) & ~0xFu;
	*count = (int)(size >> 4);
	if (o + (u32)*count * 16 > g_frontBLen)
		*count = (int)((g_frontBLen - o) / 16);
	return g_frontB + o;
}

// GetPerfUpgradeLevelInfo 0x801b5220: path's record {path, packs at level 1, 2, 3}, or NULL.
static const u8* perf_level_info(int path) {
	int n;
	const u8* t = perf_table(0x34A09u, &n);
	return t && path >= 0 && path < n ? t + 16 * path : NULL;
}

// GetPerfUpgradeDesc 0x801b5230: {u16 path, u16 level, u16 number, u8 brands, u8 brand[]}.
static const u8* perf_upgrade_desc(int path, int level, int number) {
	int n;
	const u8* t = perf_table(0x34A0Au, &n);
	for (int k = 0; t && k < n; k++) {
		const u8* r = t + 16 * k;
		if (perf_rd16(r) == path && perf_rd16(r + 4) == number && perf_rd16(r + 2) == level)
			return r;
	}
	return NULL;
}

// The editing car's type name hash (FECarConfig::GetCarType).
static u32 gmgr_car_hash(void) {
	const u8* info = s_gmgr.editing ? cp_car_type_info(g_globalB, g_globalBLen, rd32le(s_gmgr.editing + 8)) : NULL;
	return info ? cp_hash((const char*)info) : 0;
}

// GetBrakeForPerfUpgrade 0x801152f8: the "BRAKES" car's first slot-0x10 part at `level`.
static const CarPart* brake_for_perf_upgrade(int level) {
	return cp_get_part(cp_hash("BRAKES"), 0x10, 0, NULL, (u32)level);
}

// PreviewPhysicsUpgrade 0x80115488: the first ride's level; brakes and the engine preview their
// part and look at it; the stats are rebuilt from the first ride.
static void gmgr_preview_physics(int path, int level) {
	if (!s_gmgr.editing || path < 0 || path >= 11)
		return;
	wr32le(s_gmgrPreviewSpec + 4 * path, (u32)level);
	if (path == 8) {
		gmgr_preview_part(0x10, brake_for_perf_upgrade(level));
		miniworld_set_lookat_part(0x10);
	} else if (path == 2) {
		const CarPart* p = level > 0 ? find_part_with_level(gmgr_car_hash(), 0xc, level) : NULL;
		gmgr_preview_part(0xc, p);
		miniworld_set_lookat_part(0xc);
	} else if (s_gmgr.rideOk)
		gm_set_ride(s_gmgr.ride[0].ride, cp_car_type_info(g_globalB, g_globalBLen, rd32le(s_gmgr.editing + 8)),
		            s_gmgrPreviewSpec);
}

// InstallPhysicsUpgrade 0x80115558: the car config's level (brakes: their part too), the second
// ride rebuilt, SyncActualToEditing.
static void gmgr_install_physics(int path, int level) {
	if (!s_gmgr.editing || path < 0 || path >= 11)
		return;
	wr32le(s_gmgr.editing + 0x2e0 + 4 * path, (u32)level);
	if (path == 8)
		gmgr_install_part_ex(0x10, brake_for_perf_upgrade(level), false);
	gmgr_sync_actual_to_editing();
	mag_check_physics(g_userProfile.state + UP_S_CAREER);  // InstallPhysicsUpgrade's last call
}

// FECareerManager::GetTotalMoneyAvailable 0x801b6c78.
static s32 career_money(void) {
	return unl_unlock_everything() ? 1000000000 : (s32)rd32le(g_userProfile.state + UP_S_CAREER + 0x1374);
}

// BuyPhysicsUpgrade 0x801155ec -> FECareerManager::BuyPerformanceUpgrade 0x801b7af8 (the career
// only): the cost off the money (+0x1374) and onto the spent (+0x137c), the level bought
// (FECareerPurchasedParts::BuyPerformanceUpgrade 0x801b8c58: not for nitrous / the body's types).
static void gmgr_buy_physics(int path, int level) {
	if (g_browserMode != 1)
		return;
	u8* c = g_userProfile.state + UP_S_CAREER;
	const int up = map_physics_to_career_upgrade(path);
	const s32 cost = ri_upgrade_cost(up, level);
	wr32le(c + 0x1374, (u32)((s32)rd32le(c + 0x1374) - cost));
	wr32le(c + 0x137c, (u32)((s32)rd32le(c + 0x137c) + cost));
	if (up != 8 && up != 5 && up >= 0)
		unl_buy_upgrade(c, up, (u32)level);
}

// FECareerPurchasedParts::HasBoughtPerformanceUpgrade 0x801b8eb8.
static bool has_bought_perf_upgrade(int path, int level) {
	const int up = map_physics_to_career_upgrade(path);
	if (up == 8 || up == 5 || up < 0)
		return false;
	return level == 0 || unl_has_bought_upgrade(g_userProfile.state + UP_S_CAREER, up, (u32)level);
}

// SetInstalledTurboBrand 0x8011cf0c (car config +0xc) for a turbo package's brand.
static void gmgr_set_turbo_brand_of(int brand) {
	if (!s_gmgr.editing)
		return;
	s8 t = -1;
	switch (brand) {
	case 6: t = 0; break;
	case 0x14: t = 1; break;
	case 0x16: t = 2; break;
	case 0x2e: t = 3; break;
	case 0x32: t = 4; break;
	default: break;
	}
	s_gmgr.editing[0xc] = (u8)t;
}

// IsPerformanceUpgradeLocked for each of levels 1..3 (the category's lock icon and its accept).
static bool perf_all_levels_locked(int path) {
	return perf_upgrade_locked(path, 1) && perf_upgrade_locked(path, 2) && perf_upgrade_locked(path, 3);
}

// The stats screen from any of these screens (FENG_BUTTON1): MU_HorizontalBrowserBack.fng popped,
// GarageMain's 0x2401CD38, this screen on the list, the state 0, MU_PerformanceStats.fng.
static bool perf_open_stats(const char* fromPkg, const char** to) {
	if (!parts_screen_ported("MU_PerformanceStats.fng")) {
		ulog("%s: FENG_BUTTON1 -> MU_PerformanceStats.fng -- not yet", fromPkg);
		return false;
	}
	hbb_pop();
	gm_send(0x2401CD38u);
	gmgr_push_screen(fromPkg);
	s_perfStatsState = 0;
	*to = "MU_PerformanceStats.fng";
	return true;
}

// ---- PerfStatsScreen on MU_PerformanceStats.fng (ctor 0x8011a2e8, PC 0x5096e0) ----------------

// State 0 is the parts browser's X (the installed car). The trade-in states come from
// MU_UG_TradeCareerCar.fng: 1 the career car (CarTradeManager +0x000), 2 the car it is traded for
// (+0x720); accept moves 1 -> 2 -> MU_UG_TradeCarConfirm.fng, back 2 -> 1 -> the trade-in.
static struct {
	bool done;
	const char* to;
} s_pstat;

// cIllusionSlider (Init 0x801b3154, Draw 0x801b3530; IllSliderInitParams from the ctor: 12
// segments, min 0, max 1, floor 0.835, no hypothetical): Bar<n>_Top_b1.. lit to the value,
// Bar<n>_Bottom_b1.. to the value or the floor, whichever is more.
static void ps_draw_slider(int bar, float value) {
	const int n = 12;
	float cur = value;
	if (1.0f < cur)
		cur = 1.0f;
	if (cur <= 0.0f)
		cur = 0.0f;
	const float nf = (float)n + 0.05000000074505806f;
	int top = (int)(cur / 1.0f * nf);
	if (n < top)
		top = n;
	int bottom = (int)((cur < 0.8349999785423279f ? 0.8349999785423279f : cur) / 1.0f * nf);
	if (n < bottom)
		bottom = n;
	char b[32];
	for (int k = 1; k <= n; k++) {
		snprintf(b, sizeof b, "Bar%d_Top_b%d", bar, k);
		fe_set_visible(fe_hash_upper(b), k <= top);
		snprintf(b, sizeof b, "Bar%d_Bottom_b%d", bar, k);
		fe_set_visible(fe_hash_upper(b), k <= bottom);
	}
}

// SetupUpgrades 0x8011a9b8: Upgrade_<level>_<column> for levels 0..4 (4 = the unique part) and
// the nine paths in the grid's order (0x8027c784): bought green, else grey; the installed level,
// or a unique part fitted (the spec's JunkmanPart word, +0x2c + 4 x path), gold. (Language 2's
// stock icon Upgrade_Level_Stock_F and 4's Upgrade_Level_Unique_E: the port's text is English.)
static void ps_setup_upgrades(const u8* spec) {
	static const u8 k_order[9] = { 2, 6, 7, 5, 3, 8, 0, 1, 4 };
	char b[32];
	for (int level = 0; level < 5; level++)
		for (int col = 0; col < 9; col++) {
			snprintf(b, sizeof b, "Upgrade_%d_%d", level, col + 1);
			const int o = fe_find_object(fe_hash_upper(b));
			const int path = k_order[col];
			const int installed = (int)rd32le(spec + 4 * path);
			const u32 unique = rd32le(spec + 0x2c + 4 * path);
			gm_set_color(o, has_bought_perf_upgrade(path, level) ? 0xFF007116u : 0xFF808080u);
			if (level == installed || (level == 4 && unique != 0))
				gm_set_color(o, 0xFF8A6F02u);
		}
}

// SetupStats 0x8011abe0: the three ratings' sliders, then HorsePower, ZeroToSixty and QuarterMile
// (ComputeMiscStats' +0x430..+0x440; the PC's MU_PerformanceStats.fng has none of the three
// strings, so they print nowhere, as on the PC). Retail's "@ 3.1f" (no %) is kept.
static void ps_setup_stats(const u8* cti, const u8* spec) {
	float r[3];
	ri_ratings(cti, spec, &r[0], &r[1], &r[2]);
	for (int k = 0; k < 3; k++)
		ps_draw_slider(k + 1, r[k]);
	RiMiscStats m;
	ri_misc_stats(cti, spec, &m);
	fe_printf(fe_hash_upper("HorsePower"), "%s %d @ %d RPM", lang_text(0x0381A0D9u), (int)m.hp, (int)m.hpRpm);
	fe_printf(fe_hash_upper("ZeroToSixty"), "%s %2.1f", lang_text(0xCCBC22B3u), (double)m.zeroToSixty);
	const float speed = m.quarterSpeed * (g_optMetric ? 3.5999999046325684f : 2.236999988555908f);
	fe_printf(fe_hash_upper("QuarterMile"), "%s %2.1f @ 3.1f", lang_text(0x49FD5DCBu), (double)m.quarterTime,
	          (double)speed);
	ulog("PerfStatsScreen: acceleration %.3f, top speed %.3f, handling %.3f; %d hp @ %d RPM, 0-60 %.1f s, "
	     "quarter mile %.1f s @ %.1f %s",
	     (double)r[0], (double)r[1], (double)r[2], (int)m.hp, (int)m.hpRpm, (double)m.zeroToSixty,
	     (double)m.quarterTime, (double)speed, g_optMetric ? "km/h" : "mph");
}

// The ctor's (0x8011a2e8) and NewPerfState's (0x8011a820) ride for the state, the title
// (0xF980693D: 0x38EB5D03 the car's stats, 0x8BC92E99 the current car, 0x6BD4FB68 the trade-in),
// SetupUpgrades and SetupStats.
static void pstat_new_state(int state) {
	s_perfStatsState = state;
	const u8* spec = NULL;
	const u8* cti = NULL;
	u32 title = 0;
	if (state == 0 && s_gmgr.editing) {
		// GarageManager's second RideInfo (0x80340be8), the installed car. PORT: the car config's
		// spec (+0x2e0), which FECarConfig::BuildRide copies into it.
		spec = s_gmgr.editing + 0x2e0;
		cti = cp_car_type_info(g_globalB, g_globalBLen, rd32le(s_gmgr.editing + 8));
		title = 0x38EB5D03u;
	} else if ((state == 1 || state == 2) && s_ctm.live) {
		const TradeRide* r = state == 1 ? &s_ctm.player : &s_ctm.trade;
		spec = r->spec;
		cti = r->cti;
		title = state == 1 ? 0x8BC92E99u : 0x6BD4FB68u;
	}
	if (title)
		fe_set_language_at(fe_find_object(0xF980693Du), title);
	if (spec) {
		ps_setup_upgrades(spec);
		if (cti)
			ps_setup_stats(cti, spec);
	}
	if (state != 0)
		ulog("PerfStatsScreen: trade state %d, %s", state, cti ? (const char*)cti : "no ride");
}

// NotificationMessage 0x8011a8c4: back pops to the screen it came from (state 2: back to 1); accept
// moves the trade states on, from 2 to MU_UG_TradeCarConfirm.fng with this screen on the list.
static void pstat_message(u32 msg) {
	if (msg == GS_MSG_BACK) {
		if (s_perfStatsState == 2) {
			pstat_new_state(1);
		} else if (s_perfStatsState == 0 || s_perfStatsState == 1) {
			s_pstat.to = gmgr_pop_screen();
			s_pstat.done = true;
		}
	} else if (msg == GS_MSG_ACCEPT || msg == 0x406415E3u) {
		if (s_perfStatsState == 1) {
			pstat_new_state(2);
		} else if (s_perfStatsState == 2) {
			gmgr_push_screen("MU_PerformanceStats.fng");
			s_pstat.to = "MU_UG_TradeCarConfirm.fng";
			s_pstat.done = true;
		}
	}
}

static bool run_perf_stats(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	if (!load_screen("MU_PerformanceStats.fng"))
		return true;
	memset(&s_pstat, 0, sizeof s_pstat);
	// The ctor's language hashes: the legend; then the state's title and ride.
	fe_set_language_at(fe_find_object(0x87AD2B6Cu), 0x87AD2B6Cu);
	fe_set_language_at(fe_find_object(0x0371711Cu), 0x0371711Cu);
	fe_set_language_at(fe_find_object(0xED56BE1Fu), 0xAB0A1361u);
	pstat_new_state(s_perfStatsState);
	gm_send(GM_MSG_HIDE_STATS);
	const bool alive = parts_screen_loop(top, bot, pstat_message, &s_pstat.done);
	gm_send(GM_MSG_SHOW_STATS); // the dtor's
	*to = s_pstat.to;
	if (s_pstat.done)
		ulog("PerfStatsScreen: -> %s", s_pstat.to ? s_pstat.to : "(none)");
	return alive;
}

typedef struct {     // a node (0x18 bytes)
	int id;          // +0x08 the path, the level, or the pack's texture
	u32 lang;        // +0x0c its name (a pack: unused)
	const u8* desc;  // +0x0c a pack's PerfUpgradeDesc
	bool newly;      // +0x14
} PerfPickable;

static struct {
	TScroller ts;                    // +0x48 ("master_thumb", "thumb")
	PerfPickable pick[PERF_MAX_PACKS];
	int count, cur;                  // +0x3c the current one
	u64 scrolledAt;                  // +0x84 the RealTimer at the last scroll, 0 for none
	int chosen;                      // +0x90 the tuner's chosen level
	bool done;
	const char* to;
} s_perf;

static void perf_add(int id, u32 lang, u32 tex, const u8* desc, bool newly) {
	if (s_perf.count >= PERF_MAX_PACKS)
		return;
	s_perf.pick[s_perf.count++] = (PerfPickable){ id, lang, desc, newly };
	const int o = ts_add_node(&s_perf.ts, (u32)id, false, true);
	if (o >= 0 && tex)
		g_texSet[o] = tex;
}

static void perf_snap_to(int id) {
	s_perf.cur = 0;
	for (int k = 0; k < s_perf.count; k++)
		if (s_perf.pick[k].id == id) {
			s_perf.cur = k;
			break;
		}
	if (s_perf.count)
		ts_snap(&s_perf.ts, (u32)s_perf.pick[s_perf.cur].id);
}

// The ScrollPickables of all three: no wrap; the tuner and the packs dim the back arrow
// (0x50FE5DB4) when they can move and stop the auto-rotate. True when it moved.
static bool perf_scroll(u32 msg, bool dim) {
	const int was = s_perf.cur;
	if (dim)
		miniworld_update_for_autorotate();
	if (msg == GS_MSG_LEFT && s_perf.cur > 0) {
		if (dim)
			hbb_send(HBB_MSG_DIM);
		s_perf.cur--;
	} else if (msg == GS_MSG_RIGHT && s_perf.cur + 1 < s_perf.count) {
		if (dim)
			hbb_send(HBB_MSG_DIM);
		s_perf.cur++;
	}
	if (s_perf.cur == was)
		return false;
	ts_set_desired(&s_perf.ts, (u32)s_perf.pick[s_perf.cur].id);
	fesound_event(msg == GS_MSG_LEFT ? FE_SOUND_BROWSER_LEFT : FE_SOUND_BROWSER_RIGHT);
	return true;
}

static void perf_tick(void) {
	static u64 last;
	const u64 now = osGetTime();
	float dt = last ? (float)(now - last) / 1000.0f : 0.0f;
	last = now;
	if (dt > 0.1f)
		dt = 0.1f;
	ts_update(&s_perf.ts, dt);
}

// ---- ChooseGaragePerfPath ----

// RedrawHeading 0x8011b27c: the level icon off, newly unlocked, the name, the lock icon when no
// level is open.
static void pc_redraw_heading(void) {
	const PerfPickable* c = &s_perf.pick[s_perf.cur];
	hbb_send(0x50FE8C15u);
	gmgr_set_newly_unlocked(c->newly);
	fe_set_language_at(fe_find_object(PERF_HEADING), c->lang);
	fe_set_visible(PERF_LOCKED_ICON, perf_all_levels_locked(c->id));
}

// UnlockTeller::IsCareerPerfUpgradeNewlyUnlocked 0x801b9fb0: the path's teller flag.
static bool perf_newly_unlocked(int path) {
	static const u32 k[PERF_MAX_PATHS] = { 0x200000u, 0x4000000u, 0x800000u, 0x8000000u, 0x20000000u,
	                                       0x10000000u, 0x1000000u, 0x2000000u, 0x400000u };
	return path >= 0 && path < PERF_MAX_PATHS && (teller_flags() & k[path]) != 0;
}

// MoveForwardPackage 0x8011b36c: the path's sound, the tuner's category, the last chosen, this
// screen on the list, MU_GaragePerformanceTuner.fng.
static void pc_move_forward(void) {
	static const u8 k_sound[PERF_MAX_PATHS] = { 0x41, 0x49, 0x42, 0x43, 0x44, 0x48, 0x45, 0x46, 0x47 };
	const PerfPickable* c = &s_perf.pick[s_perf.cur];
	if (c->id >= 0 && c->id < PERF_MAX_PATHS)
		fesound_trigger(k_sound[c->id]);
	s_perfPath = c->id;
	s_perfLang = c->lang;
	s_lastPerfPath = c->id;
	gmgr_push_screen("MU_GaragePerformanceCategory.fng");
	s_perf.to = "MU_GaragePerformanceTuner.fng";
	s_perf.done = true;
}

static void pc_message(u32 msg) {
	switch (msg) {
	case GS_MSG_LEFT:
	case GS_MSG_RIGHT:
		if (perf_scroll(msg, false)) {
			pc_redraw_heading();
			ulog("ChooseGaragePerfPath: path %d", s_perf.pick[s_perf.cur].id);
		}
		break;
	case GS_MSG_ACCEPT: // every level locked: sound 7; else forward
		if (perf_all_levels_locked(s_perf.pick[s_perf.cur].id)) {
			fesound_trigger(7);
			ulog("ChooseGaragePerfPath: path %d locked", s_perf.pick[s_perf.cur].id);
		} else
			pc_move_forward();
		break;
	case GS_MSG_BACK: // MoveBackPackage 0x8011b480
		s_perf.to = gmgr_pop_screen();
		s_perf.done = true;
		break;
	case GS_MSG_BUTTON1:
		if (perf_open_stats("MU_GaragePerformanceCategory.fng", &s_perf.to))
			s_perf.done = true;
		break;
	case 0xC98356BAu:
		perf_tick();
		break;
	default:
		break;
	}
}

// ChooseGaragePerfPath on MU_GaragePerformanceCategory.fng.
static bool run_perf_category(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	if (!load_screen("MU_GaragePerformanceCategory.fng"))
		return true;
	memset(&s_perf, 0, sizeof s_perf);
	ts_init(&s_perf.ts, "master_thumb", "thumb");
	hbb_push();
	hbb_send(HBB_MSG_CUSTOMIZE_COLOR);
	static const struct { int id; u32 lang; const char* tex; } k[] = {
		{ 2, 0xBCE3A657u, "PERFORMANCE_ENGINE" }, { 6, 0xA4F13384u, "PERFORMANCE_TRANSMISSION" },
		{ 7, 0x88243AA3u, "PERFORMANCE_TIRES" }, { 5, 0xD3F2CF84u, "PERFORMANCE_ECU" },
		{ 3, 0x0DB62DE8u, "PERFORMANCE_TURBO" }, { 8, 0x549C1021u, "PERFORMANCE_BRAKES" },
		{ 0, 0x658C4F84u, "PERFORMANCE_WEIGHT_REDUCTION" }, { 1, 0x674389A7u, "PERFORMANCE_SUSPENSION" },
		{ 4, 0x49CB9B30u, "PERFORMANCE_NITROUS" },
	};
	for (size_t i = 0; i < sizeof k / sizeof k[0]; i++)
		perf_add(k[i].id, k[i].lang, cp_hash(k[i].tex), NULL, g_browserMode == 1 && perf_newly_unlocked(k[i].id));
	perf_snap_to(s_lastPerfPath);
	pc_redraw_heading();
	ulog("ChooseGaragePerfPath: mode %d, %d paths, path %d%s", g_browserMode, s_perf.count,
	     s_perf.pick[s_perf.cur].id, perf_all_levels_locked(s_perf.pick[s_perf.cur].id) ? " (locked)" : "");
	const bool alive = parts_screen_loop(top, bot, pc_message, &s_perf.done);
	*to = s_perf.to;
	if (s_perf.done)
		ulog("ChooseGaragePerfPath: -> %s", s_perf.to ? s_perf.to : "(none)");
	return alive;
}

// ---- GaragePerfTuner ----

// IsUpgradeLocked 0x8011bc18 (+0x8c, r13-0x71f4, is never set in retail).
static bool pt_locked(int level) {
	return !unl_unlock_everything() && perf_upgrade_locked(s_perfPath, level);
}

// HasUpgradeBeenPurchasedAlready 0x8011bcf0: Customize's easter egg, the ef64 word, everything
// unlocked, or the career bought it.
static bool pt_purchased(int level) {
	if ((g_browserMode == 2 && unl_easter_egg_unlocked(2, level)) || profile_ef64() || unl_unlock_everything())
		return true;
	return has_bought_perf_upgrade(s_perfPath, level);
}

// IsUpgradeInstallable 0x8011bc64: the next level only (unless the ef64 word or everything).
static bool pt_installable(int level) {
	if (profile_ef64() || unl_unlock_everything())
		return true;
	return gmgr_physics_level(s_perfPath) + 1 == level;
}

// CanPlayerPurchaseUpgradeLevel 0x8011bdbc: the career needs it unlocked and the money.
static bool pt_can_purchase(int level) {
	if (unl_unlock_everything() || g_browserMode != 1)
		return true;
	if (pt_locked(level))
		return false;
	return career_money() >= ri_upgrade_cost(map_physics_to_career_upgrade(s_perfPath), level);
}

// RedrawHeading 0x8011c0a0.
static void pt_redraw_heading(void) {
	static const char* const k_desc[PERF_MAX_PATHS] = {
		"MOD_DESC_WEIGHT_%d", "MOD_DESC_SUSP_%d", "MOD_DESC_ENG_EXHAUST_%d", "MOD_DESC_TURBO_%d",
		"MOD_DESC_NITROUS_%d", "MOD_DESC_ECU_FUEL_%d", "MOD_DESC_TRANS_%d", "MOD_DESC_TIRES_%d",
		"MOD_DESC_BRAKE_%d",
	};
	static const u8 k_type[PERF_MAX_PATHS] = { 0x10, 0x15, 0x12, 0x16, 0x18, 0x17, 0x13, 0x14, 0x11 };
	const PerfPickable* c = &s_perf.pick[s_perf.cur];
	const int level = c->id, installed = gmgr_physics_level(s_perfPath);
	gmgr_set_newly_unlocked(c->newly);
	fe_set_language_at(fe_find_object(0xD2DEF482u), s_perfLang);
	hbb_send(gmgr_msg_for_upgrade_level(level));
	char b[48];
	u32 desc = 0;
	if (level == 0)
		desc = cp_hash("MOD_DESC_STOCK"); // FEngHashString: bStringHash
	else if (s_perfPath >= 0 && s_perfPath < PERF_MAX_PATHS) {
		snprintf(b, sizeof b, k_desc[s_perfPath], level);
		desc = cp_hash(b);
	}
	const int blurb = fe_find_object(fe_hash_upper("UpgradeBlurb"));
	if (s_perf.scrolledAt) // blank until the scroll settles (the tick redraws)
		fe_printf_at(blurb, "%s", "");
	else
		fe_set_language_at(blurb, desc);
	char inst[40] = "";
	if (level == installed)
		snprintf(inst, sizeof inst, " (%s)", lang_text(0xED56BE1Fu));
	fe_printf(0xD5F43BE1u, "%s%s", lang_text(c->lang), inst);
	fe_set_language_at(fe_find_object(0x86466E4Fu), s_perfLang);
	fe_printf(0x4ECE101Au, "%d", installed);
	fe_set_visible(PERF_LOCKED_ICON, pt_locked(level));
	// The price: the career's Underground mode and a level not bought yet.
	const int type = s_perfPath >= 0 && s_perfPath < PERF_MAX_PATHS ? k_type[s_perfPath] : 0x11;
	if (g_majorMode == 1 && !pt_purchased(level)) {
		fe_set_visible(0x7C5A7469u, true);
		fe_printf(fe_hash_upper("PartsPrice"), "%d", (int)ri_upgrade_cost(type, level));
	} else
		fe_set_visible(0x7C5A7469u, false);
}

// MoveForwardPackage 0x8011c558: this screen on the list, MU_GaragePerformanceBrand.fng.
static void pt_move_forward(void) {
	gmgr_push_screen("MU_GaragePerformanceTuner.fng");
	s_perf.to = "MU_GaragePerformanceBrand.fng";
	s_perf.done = true;
}

// NotificationMessage 0x8011c5a0, accept.
static void pt_accept(void) {
	miniworld_update_for_autorotate();
	const int level = s_perf.pick[s_perf.cur].id, installed = gmgr_physics_level(s_perfPath);
	s_perf.chosen = level;
	if (level == 0 && installed != 0) { // back to stock: GenericDialog.fng
		const DialogConfig cfg = { 0x76D94941u, 0x639u, PERF_MSG_INSTALL, 0x541389E5u, 0, 0, DLG_BUTTON1 };
		dialog_open("GenericDialog.fng", &cfg, NULL);
		return;
	}
	s_perfBrandLevel = level;
	if (g_browserMode == 1 && level != 0 && pt_purchased(level) && installed != level) {
		pt_move_forward();
		return;
	}
	if (pt_locked(level)) {
		ulog("GaragePerfTuner: level %d locked", level);
		return;
	}
	u32 text;
	if (installed == level)
		text = 0x368294C0u; // already installed
	else if (!pt_can_purchase(level))
		text = 0x2C0344A3u; // not enough money
	else if (!pt_installable(level))
		text = level == 3 ? 0xE82E5FFCu : 0xE82E5FFBu; // the levels below first
	else {
		pt_move_forward();
		return;
	}
	ulog("GaragePerfTuner: level %d (installed %d) -- GenericOKDialog.fng 0x%08lx", level, installed,
	     (unsigned long)text);
	ok_dialog_open(text, 0x639u, 0, 0, NULL);
}

static void pt_message(u32 msg) {
	switch (msg) {
	case GS_MSG_LEFT:
	case GS_MSG_RIGHT:
		if (perf_scroll(msg, true)) {
			const int level = s_perf.pick[s_perf.cur].id;
			gmgr_preview_physics(s_perfPath, pt_locked(level) ? 0 : level);
			s_perf.scrolledAt = osGetTime();
			pt_redraw_heading();
			ulog("GaragePerfTuner: level %d", level);
		}
		break;
	case GS_MSG_ACCEPT:
		pt_accept();
		break;
	case GS_MSG_BACK: // SyncActualToEditing (the dtor's, below), MoveBackPackage 0x8011c504
		gm_send(0x8EFAA777u);
		s_perf.to = gmgr_pop_screen();
		s_perf.done = true;
		break;
	case GS_MSG_BUTTON1:
		if (perf_open_stats("MU_GaragePerformanceTuner.fng", &s_perf.to))
			s_perf.done = true;
		break;
	case PERF_MSG_INSTALL: // back to stock, confirmed
		gmgr_install_physics(s_perfPath, s_perf.chosen);
		ulog("GaragePerfTuner: installed level %d of path %d", s_perf.chosen, s_perfPath);
		pt_redraw_heading();
		break;
	case 0xC98356BAu:
		if (s_perf.scrolledAt && osGetTime() - s_perf.scrolledAt > PERF_BLURB_MS) {
			s_perf.scrolledAt = 0;
			pt_redraw_heading();
		}
		perf_tick();
		break;
	default:
		break;
	}
}

// GaragePerfTuner on MU_GaragePerformanceTuner.fng.
static bool run_perf_tuner(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	static const char* const k_tex[PERF_MAX_PATHS] = {
		"PERFORMANCE_WEIGHT_REDUCTION", "PERFORMANCE_SUSPENSION", "PERFORMANCE_ENGINE", "PERFORMANCE_TURBO",
		"PERFORMANCE_NITROUS", "PERFORMANCE_ECU", "PERFORMANCE_TRANSMISSION", "PERFORMANCE_TIRES",
		"PERFORMANCE_BRAKES",
	};
	static const u32 k_lang[PERF_MAX_LEVELS] = { 0x77F92738u, 0x9A08DD84u, 0x9A08DD85u, 0x9A08DD86u };
	*to = NULL;
	if (!load_screen("MU_GaragePerformanceTuner.fng"))
		return true;
	memset(&s_perf, 0, sizeof s_perf);
	ts_init(&s_perf.ts, "master_thumb", "thumb");
	hbb_push();
	hbb_send(HBB_MSG_CUSTOMIZE_COLOR);
	gm_send(0x00B7FC3Eu);
	const u32 tex = s_perfPath >= 0 && s_perfPath < PERF_MAX_PATHS ? cp_hash(k_tex[s_perfPath]) : 0;
	if (g_browserMode == 1) {
		ulog("GaragePerfTuner: the career's newly-unlocked level (GetNewlyUnlockedPerformanceLevel) -- not yet");
		for (int l = 0; l < PERF_MAX_LEVELS; l++)
			perf_add(l, k_lang[l], tex, NULL, false);
	} else {
		perf_add(0, k_lang[0], tex, NULL, false);
		for (int l = 1; l < PERF_MAX_LEVELS; l++)
			if (profile_ef64() || pt_purchased(l))
				perf_add(l, k_lang[l], tex, NULL, false);
	}
	const int installed = gmgr_physics_level(s_perfPath);
	perf_snap_to(installed);
	pt_redraw_heading();
	gmgr_preview_physics(s_perfPath, installed);
	// The ctor 0x8011b68c: the path's first-visit line in the career (DAT_80341308 1).
	static const u32 k_tunerHistory[PERF_MAX_PATHS] = { 0x4000, 0x400, 0x100, 0x2000, 0x200, 0x80, 0x1000, 0x800, 0x40 };
	if (g_browserMode == 1 && s_perfPath >= 0 && s_perfPath < PERF_MAX_PATHS)
		ug_history_play(g_layer, k_tunerHistory[s_perfPath]);
	ulog("GaragePerfTuner: mode %d, path %d, %d levels, installed %d", g_browserMode, s_perfPath, s_perf.count,
	     installed);
	const bool alive = parts_screen_loop(top, bot, pt_message, &s_perf.done);
	*to = s_perf.to;
	// The dtor: PreviewPart(0xc, 0), SyncActualToEditing.
	gmgr_sync_actual_to_editing();
	if (s_perf.done)
		ulog("GaragePerfTuner: -> %s", s_perf.to ? s_perf.to : "(none)");
	return alive;
}

// ---- GaragePerfBrandPackage ----

// RedrawHeading 0x8011cd0c: the pack's brands, one a line, and "<Kit> <n>".
static void pb_redraw_heading(void) {
	hbb_send(0x50FE8C15u);
	const u8* d = s_perf.count ? s_perf.pick[s_perf.cur].desc : NULL;
	char text[288] = "", b[48];
	for (int k = 0; d && k < d[6] && k < 9; k++) {
		snprintf(b, sizeof b, "BRAND_%d", d[7 + k]); // GetNameFromBrand: FEHashUpper
		snprintf(b, sizeof b, "%s\n", lang_text(fe_hash_upper(b)));
		strncat(text, b, sizeof text - strlen(text) - 1);
	}
	fe_printf(fe_hash_upper("UpgradeBlurb"), "%s", text);
	fe_printf(fe_hash_upper("PerformanceHeading"), "%s %d", lang_text(0x492B5951u), d ? (int)perf_rd16(d + 4) : 0);
}

// The pack's brands owned (FECareerPurchasedParts::SetBrandOwned 0x801b8bfc, and the career's
// brand word |= 1) and, for a turbo, the installed turbo brand.
static void pb_after_install(bool owned) {
	const u8* d = s_perf.pick[s_perf.cur].desc;
	for (int k = 0; d && k < d[6] && k < 9; k++) {
		const int brand = d[7 + k];
		if (owned)
			unl_set_brand_owned(g_userProfile.state + UP_S_CAREER, brand);
		if (s_perfPath == 3)
			gmgr_set_turbo_brand_of(brand);
	}
}

// IsInstallingUpgrade 0x8011ce60 / IsBuyingUpgrade 0x8011cec0.
static bool pb_installing(void) {
	return g_browserMode == 1 ? has_bought_perf_upgrade(s_perfPath, s_perfBrandLevel) : g_browserMode == 2;
}

static bool pb_buying(void) {
	return g_browserMode == 1 && !has_bought_perf_upgrade(s_perfPath, s_perfBrandLevel);
}

static void pb_back(void) {
	s_perf.to = gmgr_pop_screen();
	s_perf.done = true;
}

static void pb_message(u32 msg) {
	switch (msg) {
	case GS_MSG_LEFT:
	case GS_MSG_RIGHT:
		if (perf_scroll(msg, true)) {
			s_perf.scrolledAt = osGetTime();
			pb_redraw_heading();
			ulog("GaragePerfBrandPackage: pack %d", s_perf.cur + 1);
		}
		break;
	case GS_MSG_ACCEPT:
		if (pb_installing()) {
			const DialogConfig cfg = { 0x76D94941u, 0x639u, PERF_MSG_INSTALL, 0x541389E5u, 0, 0, DLG_BUTTON1 };
			dialog_open("GenericDialog.fng", &cfg, NULL);
		} else if (pb_buying()) {
			const DialogConfig cfg = { 0x39223856u, 0x639u, PERF_MSG_BUY, 0x541389E5u, 0, 0, DLG_BUTTON1 };
			dialog_open("GenericDialog.fng", &cfg, NULL);
		}
		break;
	case PERF_MSG_BUY: // bought: buy, install, the brands owned
		gmgr_buy_physics(s_perfPath, s_perfBrandLevel);
		pb_after_install(true); // PORT: before the install, whose sync then covers it
		gmgr_install_physics(s_perfPath, s_perfBrandLevel);
		ulog("GaragePerfBrandPackage: bought level %d of path %d (pack %d)", s_perfBrandLevel, s_perfPath,
		     s_perf.cur + 1);
		pb_back();
		break;
	case PERF_MSG_INSTALL:
		pb_after_install(false);
		gmgr_install_physics(s_perfPath, s_perfBrandLevel);
		ulog("GaragePerfBrandPackage: installed level %d of path %d (pack %d)", s_perfBrandLevel, s_perfPath,
		     s_perf.cur + 1);
		pb_back();
		break;
	case GS_MSG_BACK:
		gmgr_sync_actual_to_editing();
		pb_back();
		break;
	case 0xC98356BAu:
		if (s_perf.scrolledAt && osGetTime() - s_perf.scrolledAt > PERF_BLURB_MS) {
			s_perf.scrolledAt = 0;
			pb_redraw_heading();
		}
		perf_tick();
		break;
	default:
		break;
	}
}

// GaragePerfBrandPackage on MU_GaragePerformanceBrand.fng: the brand level's packs
// (GENERIC_LEVEL<n> thumbnails), the level previewed.
static bool run_perf_brand(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	if (!load_screen("MU_GaragePerformanceBrand.fng"))
		return true;
	memset(&s_perf, 0, sizeof s_perf);
	ts_init(&s_perf.ts, "master_thumb", "thumb");
	hbb_push();
	hbb_send(HBB_MSG_CUSTOMIZE_COLOR);
	const u8* info = perf_level_info(s_perfPath);
	if (!info) {
		ulog("GaragePerfBrandPackage: FRONTB has no PerfUpgradeLevelInfo (0x34A09) for path %d", s_perfPath);
		*to = gmgr_pop_screen();
		return true;
	}
	const int n = s_perfBrandLevel >= 1 && s_perfBrandLevel <= 3 ? (int)rd32le(info + 4 * s_perfBrandLevel) : 0;
	char b[32];
	for (int i = 1; i <= n; i++) {
		snprintf(b, sizeof b, "GENERIC_LEVEL%d", i);
		const u32 h = cp_hash(b);
		perf_add((int)h, 0, h, perf_upgrade_desc(s_perfPath, s_perfBrandLevel, i), false);
	}
	gmgr_preview_physics(s_perfPath, s_perfBrandLevel);
	perf_snap_to(0); // none has id 0: the first
	pb_redraw_heading();
	const u8* d = s_perf.count ? s_perf.pick[0].desc : NULL;
	ulog("GaragePerfBrandPackage: path %d level %d, %d packs (first: %d brands)", s_perfPath, s_perfBrandLevel,
	     s_perf.count, d ? d[6] : -1);
	const bool alive = parts_screen_loop(top, bot, pb_message, &s_perf.done);
	*to = s_perf.to;
	if (s_perf.done)
		ulog("GaragePerfBrandPackage: -> %s", s_perf.to ? s_perf.to : "(none)");
	return alive;
}

// ---- GaragePresetsScreen on MU_GaragePresets.fng (ctor 0x800f47c0) ---------------------------

// Store Custom Car (GarageScreen category 3, SetPresetBrowserModeSave 0x800f46d0: 0) and Restore
// Custom Car (2, SetPresetBrowserModeLoad 0x800f46dc: 1): PresetBrowserMode r13-0x72e0.
// s_presetBrowserMode: declared before gs_move_forward.

// FEPlayerCarDB::GetPresetByIndex 0x800b925c: the profile's ten PresetCarSlots (FEPlayerCarDB +8,
// 0x338 each; +0x00 set once one is stored, the rest an FECarConfig's first 0x338 bytes).
#define PRESET_SLOTS     10
#define PRESET_SLOT_SIZE 0x338
#define PRESET_MSG_SAVE  0x12345555u // the overwrite dialog's OK
#define PRESET_MSG_LOAD  0x12346666u // the restore dialog's OK
static u8* preset_slot(int i) {
	return i >= 0 && i < PRESET_SLOTS ? g_userProfile.state + UP_S_CARDB + 8 + i * PRESET_SLOT_SIZE : NULL;
}

static bool preset_used(int i) {
	const u8* s = preset_slot(i);
	return s && rd32le(s) != 0;
}

// PresetCarSlot::FillWithRide 0x800b9b2c of a ride built from `from` (a slot or a car config):
// the car, its parts, the spec, the +0x425 byte, and +0x00 = 1 (+0x04 is left).
static void preset_fill(u8* to, const u8* from) {
	if (!to || !from)
		return;
	memcpy(to + 8, from + 8, PRESET_SLOT_SIZE - 8);
	wr32le(to, 1);
}

static u32 post_car_model_hash(const u8* cti);

static struct {
	TScroller ts;
	int cur;
	bool done;
	const char* to;
} s_gps;

// Redraw 0x800f4920: ModeTitle (Store / Restore Custom Car), Presets the slot's car model name or
// 0x02B70ACE (empty).
static void gps_redraw(void) {
	fe_set_language_at(fe_find_object(0x0739B5A6u), s_presetBrowserMode == 0 ? 0xAC20C713u : 0xD730CA44u);
	const u8* s = preset_slot(s_gps.cur);
	const u8* cti = preset_used(s_gps.cur) ? cp_car_type_info(g_globalB, g_globalBLen, rd32le(s + 8)) : NULL;
	fe_set_language_at(fe_find_object(0xE64779E5u), cti ? post_car_model_hash(cti) : 0x02B70ACEu);
}

// ShowCurrentPreset 0x800f49e8: an empty slot hides the car; a stored one is the hypothetical ride
// (GarageManager +0x0c, PresetNode::MakeRide = FillRideWith(player 0)) and PreviewHypothetical
// shows it (CarViewer::SetRideInfo reason 2).
static void gps_show_current(void) {
	if (!preset_used(s_gps.cur)) {
		miniworld_set_car_visible(false);
		return;
	}
	const u8* s = preset_slot(s_gps.cur);
	const u8* cti = cp_car_type_info(g_globalB, g_globalBLen, rd32le(s + 8));
	CarRide* r = &s_gmgr.ride[0];
	memset(r, 0, sizeof *r);
	r->type = cti ? (int)rd32le(cti + 0xc50) : 0;
	u32 skin, wheel;
	if (!cti || !cp_resolve_config(g_globalB, g_globalBLen, s, 0, r->car, r->ride, &skin, &wheel)) {
		ulog("GaragePresetsScreen: slot %d's car 0x%08lx not in GLOBALB", s_gps.cur, (unsigned long)rd32le(s + 8));
		miniworld_set_car_visible(false);
		return;
	}
	memcpy(s_gmgrPreviewSpec, s + 0x2e0, sizeof s_gmgrPreviewSpec);
	carloader_load(r);
	gm_set_ride(r->ride, cti, s + 0x2e0);
	miniworld_set_car_visible(true);
}

// SavePreset 0x800f4c30: PresetNode::SavePreset (FillWithRide of the actual ride, GarageManager
// +0x72c, built from the car config), SyncActualToEditing, Redraw, the car shown.
static void gps_save(void) {
	if (!s_gmgr.editing)
		return;
	preset_fill(preset_slot(s_gps.cur), s_gmgr.editing);
	gmgr_sync_actual_to_editing();
	gps_redraw();
	miniworld_set_car_visible(true);
	const u8* cti = cp_car_type_info(g_globalB, g_globalBLen, rd32le(s_gmgr.editing + 8));
	ulog("GaragePresetsScreen: %s stored in slot %d", cti ? (const char*)cti : "?", s_gps.cur);
}

// LoadPreset 0x800f4c88: FEPlayerCarDB::SetCurrentCustomizingRide 0x800b8f4c (the customizable car
// of the preset's type becomes the current car and takes the preset: FillWithRide), SetEditingCar
// of it, SetActualRide (FillWithRide + BuildRide), SyncActualToEditing, Redraw.
static void gps_load(void) {
	const u8* s = preset_slot(s_gps.cur);
	u8* db = g_userProfile.state + UP_S_CARDB;
	u32 count = rd32le(db + 0x61d8);
	if (count > 20)
		count = 20;
	u8* cfg = NULL;
	for (u32 i = 0; i < count && !cfg; i++) // FindCustomizableCarByType
		if (rd32le(db + 0x2038 + i * CP_CONFIG_SIZE + 8) == rd32le(s + 8))
			cfg = db + 0x2038 + i * CP_CONFIG_SIZE;
	if (!cfg) {
		// PORT: retail reads the NULL's +0x344; the profile has every customizable car type, so a
		// stored preset always finds one.
		ulog("GaragePresetsScreen: no customizable car of slot %d's type 0x%08lx", s_gps.cur,
		     (unsigned long)rd32le(s + 8));
		return;
	}
	wr32le(db, rd32le(cfg + 0x344)); // SetCurrentCarHandle
	preset_fill(cfg, s);
	gmgr_set_editing_car(cfg);
	gmgr_sync_actual_to_editing();
	gps_redraw();
	const u8* cti = cp_car_type_info(g_globalB, g_globalBLen, rd32le(cfg + 8));
	ulog("GaragePresetsScreen: slot %d restored onto %s (handle 0x%08lx)", s_gps.cur, cti ? (const char*)cti : "?",
	     (unsigned long)rd32le(cfg + 0x344));
}

// PresetAction 0x800f4b08: restore asks first (a stored slot only); store saves an empty slot at
// once, else asks to overwrite. Both dialogs start on Cancel.
static void gps_action(void) {
	if (s_presetBrowserMode == 1) {
		if (preset_used(s_gps.cur)) {
			const DialogConfig cfg = { 0x86D59539u, 0x639u, PRESET_MSG_LOAD, 0x541389E5u, 0, 0, DLG_BUTTON2 };
			dialog_open("GenericDialog.fng", &cfg, NULL);
		}
	} else if (s_presetBrowserMode == 0) {
		if (!preset_used(s_gps.cur))
			gps_save();
		else {
			const DialogConfig cfg = { 0x56F12F8Fu, 0x639u, PRESET_MSG_SAVE, 0x541389E5u, 0, 0, DLG_BUTTON2 };
			dialog_open("GenericDialog.fng", &cfg, NULL);
		}
	}
}

// ScrollPreset 0x800f4a48: no wrap; the sound, the strip, the car, the names.
static void gps_scroll(u32 msg) {
	const int was = s_gps.cur;
	if (msg == GS_MSG_LEFT && s_gps.cur > 0)
		s_gps.cur--;
	else if (msg == GS_MSG_RIGHT && s_gps.cur + 1 < PRESET_SLOTS)
		s_gps.cur++;
	if (s_gps.cur == was)
		return;
	fesound_event(msg == GS_MSG_LEFT ? FE_SOUND_BROWSER_LEFT : FE_SOUND_BROWSER_RIGHT);
	ts_set_desired(&s_gps.ts, (u32)s_gps.cur);
	gps_show_current();
	gps_redraw();
	ulog("GaragePresetsScreen: slot %d%s", s_gps.cur, preset_used(s_gps.cur) ? "" : " (empty)");
}

// NotificationMessage 0x800f4d0c.
static void gps_message(u32 msg) {
	switch (msg) {
	case GS_MSG_LEFT:
	case GS_MSG_RIGHT:
		gps_scroll(msg);
		break;
	case 0x406415E3u:
	case GS_MSG_ACCEPT:
		gps_action();
		break;
	case PRESET_MSG_SAVE:
		gps_save();
		break;
	case PRESET_MSG_LOAD:
		gps_load();
		break;
	case GS_MSG_BACK:
		miniworld_set_car_visible(true);
		gmgr_sync_actual_to_editing();
		s_gps.to = gmgr_pop_screen();
		s_gps.done = true;
		break;
	case 0xC98356BAu: {
		static u64 last;
		const u64 now = osGetTime();
		float dt = last ? (float)(now - last) / 1000.0f : 0.0f;
		last = now;
		ts_update(&s_gps.ts, dt > 0.1f ? 0.1f : dt);
		break;
	}
	default:
		break;
	}
}

static bool run_presets(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	if (!load_screen("MU_GaragePresets.fng"))
		return true;
	memset(&s_gps, 0, sizeof s_gps);
	ts_init(&s_gps.ts, "master_thumb", "car_thumb");
	if (s_presetBrowserMode == 0)
		ulog("GaragePresetsScreen: the store mode's screen help 0xD2236188 (MenuScreen +0x38) -- not yet");
	int stored = 0;
	for (int k = 0; k < PRESET_SLOTS; k++) { // AddThumb 0x800f48a8: GENERIC_STOCK for each
		const int o = ts_add_node(&s_gps.ts, (u32)k, false, true);
		if (o >= 0)
			g_texSet[o] = cp_hash("GENERIC_STOCK");
		stored += preset_used(k);
	}
	ts_snap(&s_gps.ts, 0);
	gps_redraw();
	gps_show_current();
	fe_set_visible(0xA8A3681Au, false); // LockedIcon
	ulog("GaragePresetsScreen: %s mode, %d of %d slots stored, slot 0%s", s_presetBrowserMode ? "restore" : "store",
	     stored, PRESET_SLOTS, preset_used(0) ? "" : " (empty)");
	const bool alive = parts_screen_loop(top, bot, gps_message, &s_gps.done);
	*to = s_gps.to;
	if (s_gps.done)
		ulog("GaragePresetsScreen: -> %s", s_gps.to ? s_gps.to : "(none)");
	return alive;
}

// ---- The career's trade-in --------------------------------------------------------------------
// GC Speed.elf: UndergroundTradeCarScreen (MU_UG_TradeCareerCar.fng) ctor 0x800d14f4,
// BuildTradeableList 0x800d1960, Redraw 0x800d17dc, ScrollCars 0x800d1aac, NotificationMessage
// 0x800d1b8c; TradeableCar ctor 0x800d10f4, GetRide 0x800d12e4, MakeRideToMatchPlayer 0x800d133c
// (rideinfo.c); UndergroundTradeConfirmScreen (MU_UG_TradeCarConfirm.fng) ctor 0x800d1dd8,
// ExecuteTrade 0x800d1e94, NotificationMessage 0x800d1f2c; FECareerManager::CommitTradeCareerCar
// 0x801b7a1c. The career car (FECareerManager +0x0) is traded for another car type with the same
// upgrades and as many of its visual parts as fit; the difference in performance is paid or paid
// back.

#define UTC_MAX_CARS 0x23
#define UTC_CAR_NAME 0xD6D32016u // CarName: BRAND_NAME_<manufacturer>
#define UTC_LOGO     0xF80DBCAEu // SecondaryCarLogo
#define UTC_COST     0xA1545B3Fu // TradeInCost

typedef struct {     // TradeableCar (0xe5c bytes)
	const u8* cti;   // +0x728
	int type;        // its +0xc50
	bool built;      // +0xe54
	float stock;     // +0x72c the stock car's measure
	float diff;      // +0xe58 CalcTradeCashDifferential: below 0 the player pays
	TradeRide ride;  // +0x734
} TradeableCar;

static struct {
	TScroller ts;                     // +0x48 ("master_thumb", "thumb")
	TradeableCar car[UTC_MAX_CARS];   // +0x3c list
	int count, cur;                   // +0x44 the current one
	TradeRide player;                 // +0x84 BuildRide of the career car
	bool playerOk;
	bool done;
	const char* to;
} s_utc;

static u8* career_car_config(void) {
	return g_userProfile.state + UP_S_CAREER; // FECareerManager +0x0
}

// GetRide 0x800d12e4: MakeRideToMatchPlayer the first time.
static TradeRide* utc_get_ride(int k) {
	TradeableCar* c = &s_utc.car[k];
	if (!c->built) {
		c->ride.cti = c->cti;
		c->ride.ride.type = c->type;
		snprintf(c->ride.ride.car, sizeof c->ride.ride.car, "%s", (const char*)c->cti);
		if (!ri_make_trade_ride(g_globalB, g_globalBLen, c->type, s_utc.player.cti, s_utc.player.ride.ride,
		                        s_utc.player.spec, c->ride.ride.ride, c->ride.spec, &c->stock, &c->diff))
			ulog("UndergroundTradeCarScreen: car type %d not in GLOBALB", c->type);
		c->built = true;
		int n;
		u32 sum;
		cp_signature(c->ride.ride.ride, &n, &sum);
		ulog("TradeableCar: %s, stock measure %.1f, trade %+d, %d parts, signature 0x%08lx", (const char*)c->cti,
		     (double)c->stock, (int)c->diff, n, (unsigned long)sum);
	}
	return &c->ride;
}

// SetHypotheticalRide (GarageManager +0x0c) + PreviewHypothetical (CarViewer::SetRideInfo reason 2).
static void utc_preview(void) {
	if (!s_utc.count)
		return;
	const TradeRide* r = utc_get_ride(s_utc.cur);
	s_gmgr.ride[0] = r->ride;
	memcpy(s_gmgrPreviewSpec, r->spec, sizeof s_gmgrPreviewSpec);
	carloader_load(&s_gmgr.ride[0]);
	gm_set_ride(s_gmgr.ride[0].ride, r->cti, r->spec);
	miniworld_set_car_visible(true);
}

// Redraw 0x800d17dc: the brand, the car's secondary logo, and the cost (0xA430D0B7's format) or
// the money back (0x2F5EB93D's) as a whole number.
static void utc_redraw(void) {
	if (!s_utc.count)
		return;
	const TradeableCar* c = &s_utc.car[s_utc.cur];
	char b[64];
	snprintf(b, sizeof b, "BRAND_NAME_%s", (const char*)c->cti + 0xc0);
	fe_set_language_at(fe_find_object(UTC_CAR_NAME), cp_hash(b));
	snprintf(b, sizeof b, "SECONDARY_LOGO_%s", (const char*)c->cti); // GetSecondaryLogoHash
	const int logo = fe_find_object(UTC_LOGO);
	if (logo >= 0)
		g_texSet[logo] = cp_hash(b);
	const int d = (int)c->diff;
	if (0.0f <= c->diff) // 0x80276824
		fe_printf(UTC_COST, lang_text(0xA430D0B7u), d);
	else
		fe_printf(UTC_COST, lang_text(0x2F5EB93Du), -d);
}

// BuildTradeableList 0x800d1960: each CarTypeInfo that is selectable (+0x40), a player's car
// (+0xc54 == 0), unlocked in the career and not the career car's type. bList::AddSorted with
// CheckFlip 0x800d1910, which works out both cars' GetStockPerformanceMeasure but then compares the
// two nodes' addresses (subfc/adde on r29, r30): a new node goes before the first node at or above
// its address, so with the heap handing out rising addresses each goes first and the list ends up
// in falling car type order. The strip: CARSELECT_MANUFACTURER_<brand> (GetCarTypeLogoHash(t, 1)),
// pulsing but for types 0x10..0x13.
static void utc_build_list(void) {
	const u8* career = g_userProfile.state + UP_S_CAREER;
	const int careerType = s_utc.playerOk ? s_utc.player.ride.type : -1;
	int types[UTC_MAX_CARS], n = 0;
	for (int t = 0; t < UTC_MAX_CARS; t++) {
		const u8* cti = cp_car_type_info_at(g_globalB, g_globalBLen, t);
		if (!cti || !cti[0x40] || rd32le(cti + 0xc54) != 0)
			continue;
		if (!career_is_car_unlocked(career, rd32le(cti + 0xd0)) || t == careerType)
			continue;
		types[n++] = t;
	}
	s_utc.count = 0;
	char order[300];
	int len = 0;
	order[0] = 0;
	for (int k = n - 1; k >= 0; k--) {
		TradeableCar* c = &s_utc.car[s_utc.count++];
		memset(c, 0, sizeof *c);
		c->type = types[k];
		c->cti = cp_car_type_info_at(g_globalB, g_globalBLen, c->type);
		const bool pulse = !(c->type >= 0x10 && c->type <= 0x13);
		const int o = ts_add_node(&s_utc.ts, (u32)c->type, false, pulse);
		char b[64];
		snprintf(b, sizeof b, "CARSELECT_MANUFACTURER_%s", (const char*)c->cti + 0xc0);
		if (o >= 0)
			g_texSet[o] = cp_hash(b);
		if (len < (int)sizeof(order) - 20)
			len += snprintf(order + len, sizeof(order) - (size_t)len, " %s", (const char*)c->cti);
	}
	ulog("UndergroundTradeCarScreen: %d tradeable cars:%s", s_utc.count, order);
}

// ScrollCars 0x800d1aac: previous / next, no wrap; the sound, the ride, Redraw, the strip.
static void utc_scroll(u32 msg) {
	const int was = s_utc.cur;
	if (msg == GS_MSG_LEFT && s_utc.cur > 0)
		s_utc.cur--;
	else if (msg == GS_MSG_RIGHT && s_utc.cur + 1 < s_utc.count)
		s_utc.cur++;
	if (s_utc.cur == was)
		return;
	fesound_event(msg == GS_MSG_LEFT ? FE_SOUND_BROWSER_LEFT : FE_SOUND_BROWSER_RIGHT);
	utc_preview();
	utc_redraw();
	ts_set_desired(&s_utc.ts, (u32)s_utc.car[s_utc.cur].type);
	ulog("UndergroundTradeCarScreen: %s", (const char*)s_utc.car[s_utc.cur].cti);
}

// NotificationMessage 0x800d1b8c.
static void utc_message(u32 msg) {
	switch (msg) {
	case GS_MSG_BACK: // the manager deleted, SyncActualToEditing, PopScreen
		s_ctm.live = false;
		gmgr_sync_actual_to_editing();
		s_utc.to = gmgr_pop_screen();
		s_utc.done = true;
		break;
	case GS_MSG_LEFT:
	case GS_MSG_RIGHT:
		utc_scroll(msg);
		break;
	case GS_MSG_ACCEPT:
	case 0x406415E3u: {
		if (!s_utc.count)
			break;
		const TradeableCar* c = &s_utc.car[s_utc.cur];
		// GetTotalMoneyAvailable short of the cost: GenericOKDialog {0x444AD5E4, OK}.
		if (c->diff < 0.0f && (float)career_money() < -c->diff) {
			ulog("UndergroundTradeCarScreen: %s costs %d, the career has %ld -- GenericOKDialog.fng",
			     (const char*)c->cti, -(int)c->diff, (long)career_money());
			ok_dialog_open(0x444AD5E4u, 0x639u, 0, 0, NULL);
			break;
		}
		gmgr_push_screen("MU_UG_TradeCareerCar.fng");
		s_ctm.trade = *utc_get_ride(s_utc.cur);
		s_ctm.player = s_utc.player;
		s_ctm.diff = c->diff;
		s_perfStatsState = 1;
		s_utc.to = "MU_PerformanceStats.fng";
		s_utc.done = true;
		break;
	}
	case 0xC98356BAu: {
		static u64 last;
		const u64 now = osGetTime();
		float dt = last ? (float)(now - last) / 1000.0f : 0.0f;
		last = now;
		ts_update(&s_utc.ts, dt > 0.1f ? 0.1f : dt);
		break;
	}
	default:
		break;
	}
}

static bool run_trade_car(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	if (!load_screen("MU_UG_TradeCareerCar.fng"))
		return true;
	memset(&s_utc, 0, sizeof s_utc);
	ts_init(&s_utc.ts, "master_thumb", "thumb");
	// The ctor: BuildRide of the career car into +0x84; the manager made when there is none; the
	// list; the current car the manager's trade-in (back from the stats) or the first.
	s_utc.playerOk = trade_build_config_ride(career_car_config(), &s_utc.player);
	if (!s_utc.playerOk)
		ulog("UndergroundTradeCarScreen: the career car (type 0x%08lx) has no ride",
		     (unsigned long)rd32le(career_car_config() + 8));
	const bool had = s_ctm.live;
	s_ctm.live = true;
	utc_build_list();
	s_utc.cur = 0;
	if (had) // FindTradeableCarByType of the manager's +0x720 (the first when it is not there)
		for (int k = 0; k < s_utc.count; k++)
			if (s_utc.car[k].type == s_ctm.trade.ride.type)
				s_utc.cur = k;
	if (s_utc.count && s_utc.playerOk) {
		utc_preview();
		utc_redraw();
		ts_snap(&s_utc.ts, (u32)s_utc.car[s_utc.cur].type);
	} else
		ulog("UndergroundTradeCarScreen: nothing to trade for");
	// GarageMain.fng is up already (the parts browser pushed it); CarViewer::SetDramaticMode(4).
	miniworld_set_dramatic_mode(4);
	ulog("UndergroundTradeCarScreen: career car %s, money %ld, car %d of %d",
	     s_utc.playerOk ? s_utc.player.ride.car : "?", (long)career_money(), s_utc.cur, s_utc.count);
	const bool alive = parts_screen_loop(top, bot, utc_message, &s_utc.done);
	*to = s_utc.to;
	if (s_utc.done)
		ulog("UndergroundTradeCarScreen: -> %s", s_utc.to ? s_utc.to : "(none)");
	return alive;
}

static struct {
	int button[2], cur;
	bool done;
	const char* to;
} s_tcc;

static void tcc_highlight(void) {
	for (int k = 0; k < 2; k++)
		if (s_tcc.button[k] >= 0)
			fes_set_script(&g_fes, s_tcc.button[k], fe_hash_upper(k == s_tcc.cur ? "Highlight" : "UnHighlight"), true);
}

// PresetCarSlot::FillWithRide 0x800b9b2c of a trade ride: the car, its parts, the spec, +0x425
// (RideInfo::Init's 0xff: nothing sets it on the new ride), +0x00 = 1.
static void trade_fill_config(u8* cfg, const TradeRide* r) {
	cp_fill_config(cfg, (const char*)r->cti, r->ride.ride);
	memcpy(cfg + 0x2e0, r->spec, RI_SPEC_SIZE);
	cfg[0xc] = 0xff;
}

// ExecuteTrade 0x800d1e94: CommitTradeCareerCar(-CalcTradeCashDifferential) -- the career car
// becomes the trade-in, the cost off the money (+0x1374) and onto the spent (+0x137c), a refund the
// other way -- then SetActualRide (the editing car takes it too, BuildRide into the second ride) and
// SyncActualToEditing.
static void trade_execute(void) {
	u8* career = g_userProfile.state + UP_S_CAREER;
	const s32 amount = (s32)(-s_ctm.diff);
	trade_fill_config(career, &s_ctm.trade);
	wr32le(career + 0x1374, (u32)((s32)rd32le(career + 0x1374) - amount));
	wr32le(career + 0x137c, (u32)((s32)rd32le(career + 0x137c) + amount));
	if (s_gmgr.editing) {
		if (s_gmgr.editing != career)
			trade_fill_config(s_gmgr.editing, &s_ctm.trade);
		TradeRide built;
		if (trade_build_config_ride(s_gmgr.editing, &built)) {
			s_gmgr.ride[1] = built.ride;
			s_gmgr.rideOk = true;
		}
		gmgr_sync_actual_to_editing();
	}
	ulog("UndergroundTradeConfirmScreen: traded for %s, %s %ld, money now %ld", (const char*)s_ctm.trade.cti,
	     amount >= 0 ? "paid" : "got back", (long)(amount >= 0 ? amount : -amount),
	     (long)(s32)rd32le(career + 0x1374));
}

// NotificationMessage 0x800d1f2c: back pops to the stats; accept on button1 (OK) trades, deletes
// the manager and pops the stats' entry; either button then pops two more (OK: back to MU_Garage,
// Cancel: back to the trade-in).
static void tcc_message(u32 msg) {
	switch (msg) {
	case GS_MSG_BACK:
		s_tcc.to = gmgr_pop_screen();
		s_tcc.done = true;
		break;
	case GS_MSG_LEFT:
	case GS_MSG_RIGHT: { // FEng's button navigation between the two
		const int was = s_tcc.cur;
		s_tcc.cur = msg == GS_MSG_LEFT ? 0 : 1;
		if (s_tcc.cur != was && s_tcc.button[s_tcc.cur] >= 0) {
			fes_set_current_button(&g_fes, s_tcc.button[s_tcc.cur]);
			tcc_highlight();
			fesound_event(msg == GS_MSG_LEFT ? FE_SOUND_MENU_LEFT : FE_SOUND_MENU_RIGHT);
		}
		break;
	}
	case GS_MSG_ACCEPT:
	case 0x406415E3u:
		if (s_tcc.cur == 0) {
			trade_execute();
			s_ctm.live = false;
			gmgr_pop_screen();
		} else
			ulog("UndergroundTradeConfirmScreen: cancelled");
		gmgr_pop_screen();
		s_tcc.to = gmgr_pop_screen();
		s_tcc.done = true;
		break;
	default:
		break;
	}
}

static bool run_trade_confirm(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	if (!load_screen("MU_UG_TradeCarConfirm.fng"))
		return true;
	memset(&s_tcc, 0, sizeof s_tcc);
	// The ctor: message_blurb 0x14012D64, button1 OK (0x639), button2 Cancel (0x541389E5).
	fe_set_language_at(fe_find_object(DLG_TEXT), 0x14012D64u);
	s_tcc.button[0] = fe_find_object(DLG_BUTTON1);
	s_tcc.button[1] = fe_find_object(DLG_BUTTON2);
	fe_set_language_at(s_tcc.button[0], 0x639u);
	fe_set_language_at(s_tcc.button[1], 0x541389E5u);
	// PORT: the package's first button object (button2, Cancel) starts current, as FEng picks the
	// first in the list.
	s_tcc.cur = 1;
	if (s_tcc.button[1] >= 0)
		fes_set_current_button(&g_fes, s_tcc.button[1]);
	tcc_highlight();
	ulog("UndergroundTradeConfirmScreen: %s for %s, %+d", s_ctm.live ? (const char*)s_ctm.player.cti : "?",
	     s_ctm.live ? (const char*)s_ctm.trade.cti : "?", (int)s_ctm.diff);
	const bool alive = parts_screen_loop(top, bot, tcc_message, &s_tcc.done);
	*to = s_tcc.to;
	if (s_tcc.done)
		ulog("UndergroundTradeConfirmScreen: -> %s", s_tcc.to ? s_tcc.to : "(none)");
	return alive;
}

// ---- ColorPicker: picking a paint (TASKS.md #70) ---------------------------------------------
// GC Speed.elf (ColorPicker.fng; the PC's PC_ColorPicker.fng): ctor 0x800e9894, dtor 0x800e99cc,
// InitColorPicker 0x800e929c, InitColorTable 0x800e8e4c, ClearColorsFromTable 0x800e900c,
// SetupColorTable 0x800ea9c0, SetL1Colors 0x800ea888, RefreshStatusTable 0x800e8570,
// SyncVisibilitiesToStatusTable 0x800e86fc, SetupDefaultCursorPositions 0x800e91e0,
// GetDefaultCursorStartPos 0x800e8d9c, SetCursorToInstalledColor 0x800eb1b4, RepositionCursor
// 0x800eac00, ClampRowCol 0x800eafac, MoveCursor 0x800eb008, DebugShowColorName 0x800ea61c,
// ApplyCurrentColorChoice 0x800e9b24, NotificationMessage 0x800e9c10, MoveBackPackage 0x800ea6dc,
// GetColorElement 0x800ea73c / 0x800ea7e0, NotifySoundMessage 0x800f5328 (every sound plays);
// ColorElement::SetPart 0x800e74d4, GetPartColor 0x800e7394; MaterialCategoryManager
// (GetNumSelectionsForPaintMode 0x800e7604, GetStringHashForPaintModeSelectionNumber 0x800e7638,
// GetStringHashForMaterialCategory 0x800e7750, GetAvailableMaterialsForPaintMode 0x800e77fc,
// GetAvailableColorsForMaterialCategory 0x800e7a94); IsPaintLocked 0x800e7bd0, IsInstallingPaint
// 0x800e7df4, IsPaintLevel2/3Unlocked 0x800e7ea8 / 0x800e7f74, IsPaintUnlocked 0x800e8040,
// IsLevel2/3PaintsOwned 0x800e8160 / 0x800e8214, IsPaintOwned 0x800e82c8, BuyPaint 0x800e83b4,
// GetHighestUpgradeLevel 0x800e83f8. The debug cheats it reads (CheatToGetAllColors r13-0x7350,
// the colour cheats r13-0x7358 / -0x7354) are 0 in retail. Colouring a vinyl (paint mode 6, X on
// the vinyl layer screen): NUMREMAPCOLOURS selections of the VINYL material, each the next of the
// layer's four colour slots (0x2a / 0x2e / 0x32 / 0x36 + n), the four installed together. Not
// ported: the PC's mouse arrows (no mouse).

#define CPK_ROWS 6
#define CPK_COLS 10
#define CPK_MSG_UP       0x72619778u
#define CPK_MSG_DOWN     0x911C0A4Bu
#define CPK_MSG_LEFT     0x9120409Eu
#define CPK_MSG_RIGHT    0xB5971BF1u
#define CPK_MSG_ACCEPT   0x406415E3u // PAD_ACCEPT
#define CPK_MSG_BACK     0x911AB364u
#define CPK_MSG_PREV_MAT 0xC519BFC1u // the package's L2
#define CPK_MSG_NEXT_MAT 0xC519BFC2u // the package's R2
#define CPK_MSG_INSTALL  0x565AE191u
#define CPK_MSG_BUY      0x1C4C008Au
#define CPK_MSG_DONE     0x12345678u
#define CPK_BASE_COLOUR  0x13CA058Eu // BaseColour
#define CPK_MAT_HEADER   0x78F85065u // ColorCategoryHeader
#define CPK_LEVEL2_LOCKS 0xA16F9EC5u
#define CPK_LEVEL3_LOCKS 0xA3C4C766u
#define CPK_MAX_MATS     3
#define CPK_MAX_COLORS   64

// The vinyl screens' state (defined with them, below).
static int s_vinylOp;
static const CarPart* s_vinylChosen;
static int s_vinylSlot;
static u32 vinyl_icon_hash(const CarPart* p, int layer);

typedef struct {           // ColorElement (0x2c bytes)
	int obj;               // +0x08 its image, -1 when the package has none
	const CarPart* part;   // +0x0c
	s32 color[4];          // +0x10 FEColor (B, G, R, A)
	int row, col;          // +0x20 / +0x24
} CpkElement;

static struct {
	CpkElement el[CPK_ROWS][CPK_COLS]; // L1 row 0 (+0x58), L2 rows 1-2 (+0x210), L3 rows 3-5 (+0x580)
	u8 status[CPK_ROWS][CPK_COLS];     // +0xaa8 0 not unlocked, 1 unlocked, 2 owned
	const CarPart* chosen[4];          // +0x3c a selection's part
	int vbase;                         // +0x4c a vinyl's first colour slot
	int moveBack;                      // +0x50
	int shownMat;                      // +0x54
	int cursor, current;               // +0xaf0 Cursor, +0xaf4 CurrentColor
	u64 movedAt;                       // +0xaf8 the RealTimer at the last move
	int applied;                       // +0xafc
	int rows, cols;                    // +0xb00 / +0xb04
	int row, col;                      // +0xb08 / +0xb0c
	int slotA, slot;                   // +0xb10 / +0xb14 (the paints' slot, the slot painted)
	int mode;                          // +0xb18 ePaintMode
	int nsel, sel;                     // +0xb1c / +0xb20
	int mat;                           // +0xb24 the current material
	int mats[CPK_MAX_MATS], nmat;      // +0xb28 the materials, +0xb30 their count
	int defCol[CPK_MAX_MATS * 4];      // +0xb34
	int defRow[CPK_MAX_MATS * 4];      // +0xb74
	int installed;                     // +0xbb4
	bool done;
	const char* to;
} s_cpk;

static int s_cpkBusy; // r13-0x7340: a material change in progress

// FEngSetAllObjectsInPackageVisibility("MU_HorizontalBrowserBack.fng", on).
static void hbb_set_all_visible(bool on) {
	if (!s_hbb.pushed)
		return;
	const int was = g_layer;
	g_layer = HBB_LAYER;
	for (int i = 0; i < g_screen->widgetCount; i++)
		g_objInvisible[i] = !on;
	g_layer = was;
}

// FEngSetColor(obj, FEColor) with the colour as it is (FEColor's words; drawn clamped).
static void cpk_set_color(int o, const s32 c[4]) {
	if (o < 0)
		return;
	for (int k = 0; k < 4; k++)
		g_fes.obj[o].color[k] = c[k];
}

// IsUndergroundMode: the career (browser mode 1) or the Underground front end.
static bool underground_mode(void) {
	return g_browserMode == 1 || g_majorMode == 1;
}

static bool paint_egg(int level) { // EasterEggs::IsPartUnlocked 0x801b29b8 (type 1)
	return unl_easter_egg_unlocked(1, level);
}

static bool paint_career_unlocked(int level) { // FECareerManager::IsUpgradeUnlocked(0, level)
	return career_is_upgrade_unlocked(g_userProfile.state + UP_S_CAREER, 0, level);
}

// IsLevel2PaintsOwned / IsLevel3PaintsOwned: Customize with the egg, the ef64 word, the paints
// bought in the career (FEDatabase 0x80324a28 / 0x80324a29: career +0x136c / +0x136d), unlock-all.
static bool paint_level_owned(int level) {
	if (g_browserMode == 2 && paint_egg(level))
		return true;
	return profile_ef64() || g_userProfile.state[UP_S_CAREER + 0x136c + (level - 2)] != 0 || unl_unlock_everything();
}

// IsPaintLevel2Unlocked / IsPaintLevel3Unlocked.
static bool paint_level_unlocked(int level) {
	if (paint_egg(level) || profile_ef64() || unl_unlock_everything())
		return true;
	return paint_career_unlocked(level) || paint_egg(level);
}

// IsPaintUnlocked 0x800e8040: the part's level at most the highest unlocked.
static bool paint_unlocked(const CarPart* p) {
	if (paint_egg(p->level) || profile_ef64() || unl_unlock_everything())
		return true;
	int highest = 1;
	if (paint_career_unlocked(3) || paint_egg(3))
		highest = 3;
	else if (paint_career_unlocked(2) || paint_egg(2))
		highest = 2;
	return p->level <= highest;
}

// IsPaintOwned 0x800e82c8.
static bool paint_owned(const CarPart* p) {
	if ((g_browserMode == 2 && paint_egg(p->level)) || profile_ef64() || unl_unlock_everything() || p->level < 2)
		return true;
	return (p->level == 2 || p->level == 3) && paint_level_owned(p->level);
}

// IsPaintLocked 0x800e7bd0.
static bool paint_locked(const CarPart* p) {
	if (profile_ef64() || unl_unlock_everything() || !p || p->level < 2 || paint_egg(p->level))
		return false;
	const int up = unl_career_upgrade_of_slot(p->slot);
	if (up >= 0 && p->level <= 4 && career_is_upgrade_unlocked(g_userProfile.state + UP_S_CAREER, up, p->level))
		return false;
	if (up == 0 && (p->level < 2 || (p->level < 3 && paint_level_unlocked(2)) || paint_level_unlocked(3)))
		return false;
	return true;
}

// IsInstallingPaint 0x800e7df4: Customize always; the career a body paint it may fit.
static bool paint_installing(const CarPart* p) {
	if (!p || paint_locked(p))
		return false;
	if (g_browserMode == 1)
		return p->slot == 0x1e && (p->level < 2 || (p->level < 3 && paint_level_unlocked(2) && paint_owned(p)) ||
		                           (paint_level_unlocked(3) && paint_owned(p)));
	return g_browserMode == 2;
}

// GetHighestUpgradeLevel 0x800e83f8: the colour rows shown (1, 2 or 3).
static int cpk_highest(void) {
	const bool l2 = g_browserMode == 1 || paint_level_owned(2);
	const bool l3 = g_browserMode == 1 || paint_level_owned(3);
	if (l3 && (paint_career_unlocked(3) || paint_egg(3)))
		return 3;
	if (l2 && (paint_egg(2) || paint_career_unlocked(2)))
		return 2;
	return 1;
}

// Enum2BrandHashMap 0x8033f668 (static init 0x800f4ea4): eMaterialCategory -> bStringHash(name),
// the paint part's +0x0c; GetStringHashForMaterialCategory: its heading.
static const char* const k_cpkMatName[8] = { "GLOSS", "METAL", "PEARL", "CALIPER", "HOSE", "RIM", "MUFFLER", "VINYL" };
static const u32 k_cpkMatHeading[8] = { 0xD63E2BB0u, 0xA687AA13u, 0xD604BD5Eu, 0x92BE98C0u,
                                        0xD651F88Au, 0x2D4DAEE3u, 0x40A99FD9u, 0x3ABF7E22u };

// GetStringHashForPaintModeSelectionNumber 0x800e7638 (a vinyl: COLOUR 1..4, 0x92AF441F + n).
static u32 cpk_selection_string(int mode, int sel) {
	static const u32 k[6] = { 0xDC339C44u, 0xF1BD5749u, 0x343216E4u, 0xDB8099EBu, 0x9374C3E5u, 0xA6343AECu };
	if (mode == 6)
		return sel >= 0 && sel < s_cpk.nsel && sel < 4 ? 0x92AF441Fu + (u32)sel : 0;
	return mode >= 0 && mode < 6 && sel == 0 ? k[mode] : 0;
}

// GetAvailableMaterialsForPaintMode 0x800e77fc: the body and the spoiler GLOSS, then METAL and
// PEARL when level 2 / 3 paints are unlocked (Underground) or owned; one material for the rest.
static int cpk_materials(int mode, int* out) {
	int n = 0;
	if (mode == 0 || mode == 3) {
		const bool ug = underground_mode();
		const bool l2 = ug ? paint_level_unlocked(2) : paint_level_owned(2);
		const bool l3 = ug ? paint_level_unlocked(3) : paint_level_owned(3);
		out[n++] = 0;
		if (l2)
			out[n++] = 1;
		if (l3)
			out[n++] = 2;
	} else if (mode == 1)
		out[n++] = 5;
	else if (mode == 2)
		out[n++] = 4;
	else if (mode == 4)
		out[n++] = 3;
	else if (mode == 5)
		out[n++] = 6;
	else if (mode == 6)
		out[n++] = 7;
	return n;
}

// GetAvailableColorsForMaterialCategory 0x800e7a94: every car's (car type 0x23) paint (slot 0x1e)
// of the material, level 1 meaning below 2, levels 2 and 3 exactly.
static int cpk_colors(int mat, int level, const CarPart** out) {
	const u32 brand = cp_hash(k_cpkMatName[mat]);
	int n = 0;
	for (const CarPart* p = cp_get_part(0, 0x1e, 0, NULL, CP_ANY_LEVEL); p && n < CPK_MAX_COLORS;
			p = cp_get_part(0, 0x1e, 0, p, CP_ANY_LEVEL)) {
		if (p->x0c != brand)
			continue;
		if (level == 1 ? p->level < 2 : p->level == level)
			out[n++] = p;
	}
	return n;
}

// GetColorElement(row, col) 0x800ea73c.
static CpkElement* cpk_element(int row, int col) {
	return row >= 0 && row < CPK_ROWS && col >= 0 && col < CPK_COLS ? &s_cpk.el[row][col] : NULL;
}

// GetColorElement(hash) 0x800ea7e0: the element holding that paint.
static CpkElement* cpk_element_of(u32 hash) {
	for (int r = 0; r < CPK_ROWS; r++)
		for (int c = 0; c < CPK_COLS; c++)
			if (s_cpk.el[r][c].part && s_cpk.el[r][c].part->hash == hash)
				return &s_cpk.el[r][c];
	return NULL;
}

// GetPartColor 0x800e7394: the three alternate colour attributes when it has all of them, else
// RED / GREEN / BLUE; alpha 0xff.
static void cpk_part_color(const CarPart* p, s32 c[4]) {
	u32 r = 0xD99Au, g = 0x02DDC8F0u, b = 0x00136707u;
	if (cp_has_attr(p, 0x368A1A6Au) && cp_has_attr(p, 0x00BA7DC0u) && cp_has_attr(p, 0x07C4C1D7u)) {
		r = 0x368A1A6Au;
		g = 0x00BA7DC0u;
		b = 0x07C4C1D7u;
	}
	c[0] = (s32)cp_attr(p, b, 0);
	c[1] = (s32)cp_attr(p, g, 0);
	c[2] = (s32)cp_attr(p, r, 0);
	c[3] = 0xff;
}

// ColorElement::SetPart 0x800e74d4: the part's colour with each channel doubled (none: black,
// alpha kept), set on its image.
static void cpk_set_part(CpkElement* e, const CarPart* p) {
	e->part = p;
	if (!p) {
		e->color[0] = e->color[1] = e->color[2] = 0;
	} else {
		cpk_part_color(p, e->color);
		for (int k = 0; k < 3; k++)
			e->color[k] = (s32)((float)e->color[k] + (float)e->color[k]);
	}
	cpk_set_color(e->obj, e->color);
}

// InitColorTable 0x800e8e4c: COLORELEMENT_1..60 found, each its row and column, no part.
static void cpk_init_table(void) {
	for (int r = 0; r < CPK_ROWS; r++)
		for (int c = 0; c < CPK_COLS; c++) {
			CpkElement* e = &s_cpk.el[r][c];
			char b[32];
			snprintf(b, sizeof b, "COLORELEMENT_%d", r * CPK_COLS + c + 1);
			e->obj = fe_find_object(fe_hash_upper(b));
			if (e->obj >= 0 && g_screen->widgets[e->obj].type != FNG_TYPE_IMAGE)
				e->obj = -1; // FEngFindImage
			e->row = r;
			e->col = c;
			cpk_set_part(e, NULL);
		}
}

// RefreshStatusTable 0x800e8570.
static void cpk_refresh_status(void) {
	for (int r = 0; r < CPK_ROWS; r++)
		for (int c = 0; c < CPK_COLS; c++) {
			const CarPart* p = s_cpk.el[r][c].part;
			s_cpk.status[r][c] = !p || !paint_unlocked(p) ? 0 : paint_owned(p) ? 2 : 1;
		}
}

// SyncVisibilitiesToStatusTable 0x800e86fc: in the career the level 2 / 3 lock groups while
// those paints are not owned, an unlocked colour shown with its LOCKED_ICON_n (the PC package has
// none); elsewhere only owned colours are shown.
static void cpk_sync_visibilities(void) {
	const bool career = g_browserMode == 1;
	const bool l2 = career && !paint_level_owned(2), l3 = career && !paint_level_owned(3);
	fe_set_visible(CPK_LEVEL2_LOCKS, l2);
	fe_set_visible(CPK_LEVEL3_LOCKS, l3);
	for (u32 k = 0; k < 3; k++)
		fe_set_visible(0x9DB42E6Cu + k, l3);
	for (int r = 0; r < CPK_ROWS; r++)
		for (int c = 0; c < CPK_COLS; c++) {
			char b[32];
			snprintf(b, sizeof b, "LOCKED_ICON_%d", r * CPK_COLS + c + 1);
			const u32 lock = fe_hash_upper(b);
			const int s = s_cpk.status[r][c], o = s_cpk.el[r][c].obj;
			const bool shown = s == 2 || (career && s == 1);
			if (o >= 0)
				g_objInvisible[o] = !shown;
			fe_set_visible(lock, career && s == 1);
		}
}

// SetupColorTable 0x800ea9c0: the material's level 1 colours in row 0, level 2 in rows 1-2 when
// the highest level is 2 or more, level 3 in rows 3-5 when it is 3.
static void cpk_setup_table(int slotA, int slot) {
	for (int r = 0; r < CPK_ROWS; r++)
		for (int c = 0; c < CPK_COLS; c++)
			cpk_set_part(&s_cpk.el[r][c], NULL);
	s_cpk.slotA = slotA;
	s_cpk.slot = slot;
	const int mat = s_cpk.mat >= 0 && s_cpk.mat < s_cpk.nmat ? s_cpk.mats[s_cpk.mat] : -1;
	const int highest = cpk_highest();
	static const int k_first[4] = { 0, 0, 1, 3 }, k_rows[4] = { 0, 1, 2, 3 };
	for (int level = 1; level <= highest && level <= 3; level++) {
		const CarPart* list[CPK_MAX_COLORS];
		const int n = mat >= 0 ? cpk_colors(mat, level, list) : 0;
		for (int k = 0; k < n && k < k_rows[level] * CPK_COLS; k++)
			cpk_set_part(&s_cpk.el[k_first[level] + k / CPK_COLS][k % CPK_COLS], list[k]);
	}
	cpk_refresh_status();
	cpk_sync_visibilities();
}

// GetDefaultCursorStartPos 0x800e8d9c: the top row of the highest level; PEARL at least row 3,
// METAL at least row 1; column 0.
static void cpk_default_pos(int mat, int* row, int* col) {
	const int h = cpk_highest();
	*row = h == 2 ? 1 : h == 3 ? 3 : 0;
	*col = 0;
	if (mat == 2 && *row < 3)
		*row = 3;
	else if (mat == 1 && *row == 0)
		*row = 1;
}

// RepositionCursor 0x800eac00: the cursor on the element, CurrentColor twice its colour, and the
// price of an unowned level 2 / 3 paint.
static void cpk_reposition(void) {
	const CpkElement* e = cpk_element(s_cpk.row, s_cpk.col);
	if (!e || e->obj < 0 || s_cpk.cursor < 0)
		return;
	g_fes.obj[s_cpk.cursor].data[FES_POS] = g_fes.obj[e->obj].data[FES_POS]; // FEngGetCenter / SetCenter
	g_fes.obj[s_cpk.cursor].data[FES_POS + 1] = g_fes.obj[e->obj].data[FES_POS + 1];
	s32 c[4];
	for (int k = 0; k < 3; k++)
		c[k] = (s32)((float)e->color[k] + (float)e->color[k]);
	c[3] = e->color[3];
	cpk_set_color(s_cpk.current, c);
	if (e->row == 0) {
		fe_set_visible(0xE6871723u, false);
		fe_set_visible(0xE6871724u, false);
		fe_set_visible(0x7ABDA944u, false);
		fe_set_visible(0x7ABDA945u, false);
		fe_set_visible(0xE6871722u, false);
		fe_set_visible(0x7ABDA943u, false);
	} else if (e->row < 6) {
		const bool l2 = e->row < 3;
		const u32 price = l2 ? 0xE6871723u : 0xE6871724u, back = l2 ? 0x7ABDA944u : 0x7ABDA945u;
		fe_set_visible(0xE6871722u, false);
		fe_set_visible(l2 ? 0xE6871724u : 0xE6871723u, false);
		fe_set_visible(0x7ABDA943u, false);
		fe_set_visible(l2 ? 0x7ABDA945u : 0x7ABDA944u, false);
		const bool show = !paint_level_owned(l2 ? 2 : 3);
		fe_set_visible(price, show);
		fe_set_visible(back, show);
		if (show)
			fe_printf(price, "%d", (int)car_part_cost(e->part));
	}
}

// DebugShowColorName 0x800ea61c: 0x3a26931c hidden, CurrentColor the paint's RED / GREEN / BLUE.
static void cpk_show_color_name(void) {
	const CpkElement* e = cpk_element(s_cpk.row, s_cpk.col);
	const CarPart* p = e ? e->part : NULL;
	const s32 c[4] = { p ? (s32)cp_attr(p, cp_hash("BLUE"), 0) : 0, p ? (s32)cp_attr(p, cp_hash("GREEN"), 0) : 0,
	                   p ? (s32)cp_attr(p, cp_hash("RED"), 0) : 0, 0xff };
	fe_set_visible(0x3A26931Cu, false);
	cpk_set_color(s_cpk.current, c);
}

// SetCursorToInstalledColor 0x800eb1b4.
static void cpk_cursor_to_installed(void) {
	const CarPart* p = gmgr_installed_part(s_cpk.slot);
	const CpkElement* e = p ? cpk_element_of(p->hash) : NULL;
	s_cpk.row = e ? e->row : 0;
	s_cpk.col = e ? e->col : 0;
}

// ClampRowCol 0x800eafac.
static void cpk_clamp(void) {
	if (s_cpk.row < 0)
		s_cpk.row = 0;
	if (s_cpk.row >= s_cpk.rows)
		s_cpk.row = s_cpk.rows - 1;
	if (s_cpk.col < 0)
		s_cpk.col = 0;
	if (s_cpk.col >= s_cpk.cols)
		s_cpk.col = s_cpk.cols - 1;
}

// MoveCursor 0x800eb008: one step, clamped; onto an empty element one more; still empty: back.
static void cpk_move_cursor(u32 msg) {
	const int row = s_cpk.row, col = s_cpk.col;
	const int dr = msg == CPK_MSG_DOWN ? 1 : msg == CPK_MSG_UP ? -1 : 0;
	const int dc = msg == CPK_MSG_RIGHT ? 1 : msg == CPK_MSG_LEFT ? -1 : 0;
	const bool moved = dr || dc;
	s_cpk.row += dr;
	s_cpk.col += dc;
	cpk_clamp();
	const CpkElement* e = cpk_element(s_cpk.row, s_cpk.col);
	if (!e || !e->part) {
		s_cpk.row += dr;
		s_cpk.col += dc;
		cpk_clamp();
		e = cpk_element(s_cpk.row, s_cpk.col);
		if (!e || !e->part) {
			s_cpk.row = row;
			s_cpk.col = col;
		}
	}
	if (moved)
		cpk_reposition();
}

// ApplyCurrentColorChoice 0x800e9b24: 0x65 fits the paint (InstallPart), 100 previews it unless
// it is a level 2 / 3 paint not owned.
static void cpk_apply(int how) {
	const CpkElement* e = cpk_element(s_cpk.row, s_cpk.col);
	const CarPart* p = e ? e->part : NULL;
	if (!p)
		return;
	if (how == 0x65) {
		gmgr_install_part(s_cpk.slot, p);
		s_cpk.installed = 1;
		ulog("ColorPicker: installed %s (slot 0x%x)", cp_name(p), s_cpk.slot);
	} else if (how == 100) {
		bool ok = true;
		if (p->level == 2 && !paint_level_owned(2))
			ok = false;
		if (p->level == 3 && !paint_level_owned(3))
			ok = false;
		if (ok)
			gmgr_preview_part(s_cpk.slot, p);
	}
}

// Colouring a vinyl: the four chosen colours installed in the layer's colour slots (the first
// three InstallPart(..., true), the last one synced).
static bool cpk_vinyl(void) {
	return s_cpk.mode == 6 && s_vinylOp == 3; // IsColoringVinyl 0x800f02f4
}

static void cpk_vinyl_install_all(void) {
	for (int k = 0; k < 4; k++)
		gmgr_install_part_ex(s_cpk.vbase + k, s_cpk.chosen[k], k == 3);
	s_cpk.installed = 1;
	ulog("ColorPicker: vinyl colours installed (0x%x..0x%x: %s, %s, %s, %s)", s_cpk.vbase, s_cpk.vbase + 3,
	     s_cpk.chosen[0] ? cp_name(s_cpk.chosen[0]) : "none", s_cpk.chosen[1] ? cp_name(s_cpk.chosen[1]) : "none",
	     s_cpk.chosen[2] ? cp_name(s_cpk.chosen[2]) : "none", s_cpk.chosen[3] ? cp_name(s_cpk.chosen[3]) : "none");
}

// BuyPaint 0x800e83b4: the level's paints bought (FEDatabase 0x80324a28 / 0x80324a29).
static void cpk_buy(const CarPart* p) {
	if (p && (p->level == 2 || p->level == 3))
		g_userProfile.state[UP_S_CAREER + 0x136c + (p->level - 2)] = 1;
}

// The material's heading and the selection's string.
static void cpk_set_headings(void) {
	fe_set_language_at(fe_find_object(CPK_BASE_COLOUR), cpk_selection_string(s_cpk.mode, s_cpk.sel));
	if (s_cpk.mat >= 0 && s_cpk.mat < s_cpk.nmat)
		fe_set_language_at(fe_find_object(CPK_MAT_HEADER), k_cpkMatHeading[s_cpk.mats[s_cpk.mat]]);
}

// MoveBackPackage 0x800ea6dc: PopScreen and its package (colouring a vinyl:
// MU_GarageVinylLayerV2.fng).
static void cpk_move_back(void) {
	const char* pkg = gmgr_pop_screen();
	s_cpk.to = s_cpk.mode == 6 ? "MU_GarageVinylLayerV2.fng" : pkg;
	s_cpk.done = true;
}

// The cursor stored for the selection / material and the one for `sel` / `mat` restored.
static void cpk_store_cursor(int mat, int sel) {
	const int k = mat * s_cpk.nsel + sel;
	if (k >= 0 && k < CPK_MAX_MATS * 4) {
		s_cpk.defRow[k] = s_cpk.row;
		s_cpk.defCol[k] = s_cpk.col;
	}
}

static void cpk_load_cursor(int mat, int sel) {
	const int k = mat * s_cpk.nsel + sel;
	if (k >= 0 && k < CPK_MAX_MATS * 4) {
		s_cpk.row = s_cpk.defRow[k];
		s_cpk.col = s_cpk.defCol[k];
	}
}

// After a move: the preview waits 0.33 s; the colour shown is the paint's.
static void cpk_moved(void) {
	s_cpk.applied = 0;
	s_cpk.movedAt = osGetTime();
	cpk_show_color_name();
}

// NotificationMessage 0x800e9c10.
static void cpk_message(u32 msg) {
	switch (msg) {
	case CPK_MSG_BACK:
		if (s_cpk.sel - 1 < 0) {
			gmgr_sync_actual_to_editing();
			cpk_move_back();
			return;
		}
		cpk_store_cursor(s_cpk.mat, s_cpk.sel);
		s_cpk.sel--;
		cpk_load_cursor(s_cpk.mat, s_cpk.sel);
		cpk_reposition();
		cpk_moved();
		return;
	case CPK_MSG_ACCEPT: {
		CpkElement* e = cpk_element(s_cpk.row, s_cpk.col);
		if (!e || !e->part)
			return;
		const CarPart* p = e->part;
		if (s_cpk.sel + 1 < s_cpk.nsel) { // the next of a vinyl's colours
			s_cpk.chosen[s_cpk.sel] = p;
			cpk_apply(100);
			cpk_store_cursor(s_cpk.mat, s_cpk.sel);
			cpk_load_cursor(s_cpk.mat, s_cpk.sel + 1);
			cpk_reposition();
			cpk_moved();
			if (cpk_vinyl()) { // the next colour slot's table
				s_cpk.slot++;
				cpk_setup_table(s_cpk.slotA, s_cpk.slot);
			}
			cpk_cursor_to_installed();
			cpk_reposition();
		} else if (s_cpk.sel >= 0 && s_cpk.sel < 4)
			s_cpk.chosen[s_cpk.sel] = p;
		const bool install = paint_installing(p);
		const bool buy = !paint_owned(p) && g_browserMode == 1;
		if (install) {
			const DialogConfig cfg = { 0x1A99A17Fu, 0x639u, CPK_MSG_INSTALL, 0x541389E5u, 0, 0, DLG_BUTTON1 };
			dialog_open("GenericDialog.fng", &cfg, NULL);
		} else if (buy) {
			const u32 text = p->level == 2 ? 0x8B02A985u : p->level == 3 ? 0x77447E66u : 0x39223856u;
			const DialogConfig cfg = { text, 0x639u, CPK_MSG_BUY, 0x541389E5u, 0, 0, DLG_BUTTON1 };
			dialog_open("GenericDialog.fng", &cfg, NULL);
		}
		ulog("ColorPicker: A on %s (level %d)%s", cp_name(p), p->level, install ? ": install?" : buy ? ": buy?" : "");
		return;
	}
	case CPK_MSG_INSTALL:
		if (cpk_vinyl()) { // all four installed, then the next selection (its heading)
			cpk_vinyl_install_all();
			if (++s_cpk.sel < s_cpk.nsel) {
				fe_set_language_at(fe_find_object(CPK_BASE_COLOUR), cpk_selection_string(s_cpk.mode, s_cpk.sel));
				return;
			}
		} else
			cpk_apply(0x65);
		s_cpk.moveBack = 1;
		return;
	case CPK_MSG_DONE:
		if (cpk_vinyl())
			cpk_vinyl_install_all();
		else
			cpk_apply(0x65);
		cpk_move_back();
		return;
	case CPK_MSG_BUY: {
		if (cpk_vinyl()) {
			for (int k = 0; k < 4; k++)
				cpk_buy(s_cpk.chosen[k]);
			cpk_vinyl_install_all();
			if (++s_cpk.sel < s_cpk.nsel)
				fe_set_language_at(fe_find_object(CPK_BASE_COLOUR), cpk_selection_string(s_cpk.mode, s_cpk.sel));
		} else {
			const CpkElement* e = cpk_element(s_cpk.row, s_cpk.col);
			cpk_buy(e ? e->part : NULL);
			cpk_apply(100);
		}
		cpk_refresh_status();
		cpk_sync_visibilities();
		cpk_reposition();
		return;
	}
	case CPK_MSG_PREV_MAT:
	case CPK_MSG_NEXT_MAT: {
		if (s_cpk.nsel * s_cpk.nmat == 1 || s_cpk.nmat < 1 || s_cpkBusy)
			return;
		s_cpkBusy = 1;
		const int was = s_cpk.mat;
		if (msg == CPK_MSG_PREV_MAT) {
			if (--s_cpk.mat < 0)
				s_cpk.mat = s_cpk.nmat - 1;
		} else if (++s_cpk.mat >= s_cpk.nmat)
			s_cpk.mat = 0;
		cpk_store_cursor(was, s_cpk.sel);
		cpk_load_cursor(s_cpk.mat, s_cpk.sel);
		cpk_setup_table(s_cpk.slotA, s_cpk.slot);
		cpk_reposition();
		cpk_moved();
		s_cpkBusy = 0;
		fesound_trigger(0x3b); // PlayUISoundFX
		ulog("ColorPicker: material %s", k_cpkMatName[s_cpk.mats[s_cpk.mat]]);
		return;
	}
	case 0xC98356BAu: // the tick
		if ((float)(osGetTime() - s_cpk.movedAt) / 1000.0f > 0.33f && !s_cpk.applied) {
			cpk_apply(100); // RealTimer x 0.00025 (0x80279010) past 0.33 s (0x80279014)
			s_cpk.applied = 1;
		}
		if (s_cpk.mat != s_cpk.shownMat) {
			cpk_set_headings();
			s_cpk.shownMat = s_cpk.mat;
		}
		fe_set_visible(CPK_LEVEL2_LOCKS, !paint_level_owned(2));
		fe_set_visible(CPK_LEVEL3_LOCKS, !paint_level_owned(3));
		if (s_cpk.moveBack)
			cpk_move_back();
		return;
	case CPK_MSG_UP:
	case CPK_MSG_DOWN:
	case CPK_MSG_LEFT:
	case CPK_MSG_RIGHT:
		cpk_move_cursor(msg);
		cpk_moved();
		return;
	default:
		return;
	}
}

// InitColorPicker 0x800e929c: the browser backing hidden, the mode and slot from the chosen
// category (with BaseColour's string), the materials, the colours, the cursor on the fitted paint.
static void cpk_init(void) {
	cpk_init_table();
	memset(s_cpk.chosen, 0, sizeof s_cpk.chosen);
	s_cpk.vbase = 0;
	s_cpk.installed = 0;
	hbb_set_all_visible(false);
	s_cpk.rows = CPK_ROWS;
	s_cpk.cols = CPK_COLS;
	s_cpk.cursor = fe_find_object(fe_hash_upper("Cursor"));
	s_cpk.current = fe_find_object(fe_hash_upper("CurrentColor"));
	s_cpk.movedAt = 0;
	s_cpk.row = s_cpk.col = 0;
	s_cpk.applied = 1;
	int slot = 0x1e, vlayer = 0;
	u32 str = 0xA3B76154u;
	const bool painting = s_lastVisualPartsCategory == 3; // Is*Painting: the Visual category is paint
	const int cat = s_chosenPaintCategory;
	s_cpk.mode = 0;
	if (painting && cat == 2) {
		slot = 0x26, str = 0xA8D7E6EDu, s_cpk.mode = 3;
	} else if (painting && cat == 4) {
		slot = 0x29, str = 0xD223F84Au, s_cpk.mode = 1;
	} else if (painting && cat == 5) {
		slot = 0x28, str = 0xA6343AECu, s_cpk.mode = 5;
	} else if (painting && cat == 8) {
		slot = 0x25, str = 0x4E875A92u, s_cpk.mode = 2;
	} else if (painting && cat == 0xb) {
		slot = 0x27, str = 0x87B7EB73u, s_cpk.mode = 4;
	} else if (!painting && s_vinylOp == 3) { // IsVinylCategory && IsColoringVinyl
		s_cpk.mode = 6;
		vlayer = s_vinylSlot == 0x20 ? 3 : s_vinylSlot == 0x1f ? 4 : s_vinylSlot == 0x21 ? 2 : s_vinylSlot == 0x22 ? 1 : 0;
		slot = s_vinylSlot == 0x20 ? 0x2e : s_vinylSlot == 0x1f ? 0x2a : s_vinylSlot == 0x21 ? 0x32 : s_vinylSlot == 0x22 ? 0x36 : 0x1e;
		s_cpk.vbase = slot;
		for (int k = 0; k < 4; k++)
			s_cpk.chosen[k] = gmgr_installed_part(slot + k);
	} else if (!(painting && cat == 0))
		ulog("ColorPicker: not a paint category (%d / %d)", s_lastVisualPartsCategory, cat);
	if (s_cpk.mode != 6) // a vinyl's BaseColour keeps its string until the selection's is set
		fe_set_language_at(fe_find_object(CPK_BASE_COLOUR), str);
	s_cpk.movedAt = 0;
	s_cpk.applied = 1;
	s_cpk.nsel = 1; // GetNumSelectionsForPaintMode: 1 for modes 0..5
	if (s_cpk.mode == 6 && s_vinylChosen) { // the vinyl's NUMREMAPCOLOURS; its icon in the thumbnail
		s_cpk.nsel = (int)(s32)cp_attr(s_vinylChosen, cp_hash("NUMREMAPCOLOURS"), 0);
		if (s_cpk.nsel > 4) // PORT: chosen[] holds four (retail's +0x3c..+0x48)
			s_cpk.nsel = 4;
		const int o = fe_find_object(0x841B49F1u);
		if (o >= 0)
			g_texSet[o] = vinyl_icon_hash(s_vinylChosen, vlayer);
	} else if (s_cpk.mode == 6)
		s_cpk.nsel = 4;
	s_cpk.nmat = cpk_materials(s_cpk.mode, s_cpk.mats);
	if (s_cpk.nmat == 1) { // the GameCube package's material arrows (not in the PC's)
		fe_set_visible(0x5A418323u, false);
		fe_set_visible(0x718751D6u, false);
		fe_set_visible(0xDFB9B476u, false);
		fe_set_visible(0xC31FB618u, false);
	}
	s_cpk.mat = 0;
	s_cpk.sel = 0;
	memset(s_cpk.status, 0, sizeof s_cpk.status); // InitStatusTable
	cpk_setup_table(0x1e, slot);
	cpk_set_headings();
	if (s_cpk.mode != 6) { // not a vinyl: its thumbnail, box and layer string hidden
		fe_set_visible(0xFAC7F39Au, false);
		fe_set_visible(0x841B49F1u, false);
		fe_set_visible(0x86AE47D7u, false);
		fe_set_visible(0x7F52F045u, false);
	} else // "LAYER n" (0x032F461C)
		fe_printf(0x7F52F045u, "%s %i", lang_text(0x032F461Cu), vlayer ? vlayer : -1);
	if (s_cpk.nmat < 2) {
		fe_set_visible(0xDFB9B476u, false);
		fe_set_visible(0xC31FB618u, false);
		fe_set_visible(0xD0440103u, false);
		fe_set_visible(0xECDA84A5u, false);
	}
	fe_set_visible(0x8A3840B9u, false); // DebugPaintDisplayName
	if (s_cpk.nsel * s_cpk.nmat > 1) { // SetupDefaultCursorPositions
		memset(s_cpk.defRow, 0, sizeof s_cpk.defRow);
		memset(s_cpk.defCol, 0, sizeof s_cpk.defCol);
		for (int m = 0; m < s_cpk.nmat; m++) {
			int r, c;
			cpk_default_pos(s_cpk.mats[m], &r, &c);
			for (int s = s_cpk.sel; s < s_cpk.nsel; s++) {
				s_cpk.defRow[m * s_cpk.nsel + s] = r;
				s_cpk.defCol[m * s_cpk.nsel + s] = c;
			}
		}
	}
	cpk_cursor_to_installed();
	cpk_reposition();
	cpk_show_color_name();
	s_cpk.moveBack = 0;
	miniworld_set_lookat_part(slot); // CarViewer::SetLookAtPart(slot, 0, 0)
}

// ColorPicker on PC_ColorPicker.fng: the ctor (InitColorPicker, then the colour previewed), the
// pad (every move sounds: NotifySoundMessage passes them all), the dtor (r13-0x7340 cleared, the
// browser backing shown again). Returns false when the app is closing; *to is the package
// switched to.
static bool run_color_picker(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	if (!load_screen(k_colorPickerPkg))
		return true;
	memset(&s_cpk, 0, sizeof s_cpk);
	s_cpk.shownMat = -1;
	cpk_init();
	cpk_apply(100);
	int shown = 0;
	for (int r = 0; r < CPK_ROWS; r++)
		for (int c = 0; c < CPK_COLS; c++)
			shown += s_cpk.el[r][c].obj >= 0 && !g_objInvisible[s_cpk.el[r][c].obj];
	ulog("ColorPicker: mode %d, slot 0x%x, %d material(s) (%s), highest level %d, %d colours shown, cursor %d,%d (%s)",
	     s_cpk.mode, s_cpk.slot, s_cpk.nmat, s_cpk.nmat ? k_cpkMatName[s_cpk.mats[0]] : "-", cpk_highest(), shown,
	     s_cpk.row, s_cpk.col, s_cpk.el[s_cpk.row][s_cpk.col].part ? cp_name(s_cpk.el[s_cpk.row][s_cpk.col].part) : "none");
	layout_screen();
	g_optionCount = 0;
	bool alive = false;
	while ((alive = aptMainLoop()) && !s_cpk.done) {
		hidScanInput();
		const u32 down = fe_keys_down();
		fe_tick();
		u32 m;
		int from;
		while (fes_pop_game_message(&g_fes, &m, &from))
			cpk_message(m);
		if (g_dlg.open) {
			const u32 answer = dialog_frame(down);
			if (answer)
				cpk_message(answer);
		} else {
			static const struct { u32 key, msg; int sound; } k_pad[] = {
				{ KEY_UP, CPK_MSG_UP, FE_SOUND_MENU_UP },       { KEY_DOWN, CPK_MSG_DOWN, FE_SOUND_MENU_DOWN },
				{ KEY_LEFT, CPK_MSG_LEFT, FE_SOUND_MENU_LEFT }, { KEY_RIGHT, CPK_MSG_RIGHT, FE_SOUND_MENU_RIGHT },
				{ KEY_A, CPK_MSG_ACCEPT, FE_SOUND_MENU_SELECT }, { KEY_B, CPK_MSG_BACK, FE_SOUND_MENU_BACK },
				{ KEY_L, CPK_MSG_PREV_MAT, -1 },                { KEY_R, CPK_MSG_NEXT_MAT, -1 },
			};
			for (size_t k = 0; k < sizeof k_pad / sizeof k_pad[0] && !s_cpk.done && !g_dlg.open; k++)
				if (down & k_pad[k].key) {
					if (k_pad[k].sound >= 0)
						fesound_event(k_pad[k].sound);
					cpk_message(k_pad[k].msg);
				}
			if ((down & KEY_ZL) && !s_cpk.done && !g_dlg.open) // PORT: the help key; BaseNotify's help
				screen_help("ColorPicker.fng");
		}
		if (!s_cpk.done)
			cpk_message(0xC98356BAu);
		while (fes_pop_game_message(&g_fes, &m, &from))
			cpk_message(m);
		frame_begin(top, bot);
		draw_backdrop();
		C2D_SceneBegin(bot);
		draw_menu_bg();
		hbb_draw();
		draw_screen();
		dialog_draw();
		frame_end();
	}
	if (g_dlg.open)
		dialog_pop();
	s_cpkBusy = 0;
	hbb_set_all_visible(true);
	*to = s_cpk.to;
	if (s_cpk.done)
		ulog("ColorPicker: -> %s%s", s_cpk.to ? s_cpk.to : "(none)", s_cpk.installed ? " (paint fitted)" : "");
	return alive;
}

// ---- The decal screens: Visual's Decals (TASKS.md #70) ---------------------------------------
// GC Speed.elf: GarageDecalsZone (MU_GarageDecals_Zone.fng) ctor 0x80120994, AddPickable
// 0x80120cf0, ScrollPickables 0x80120d80, RedrawHeading 0x80120e54, MoveBackPackage 0x80121028,
// NotificationMessage 0x80121068; GarageDecalLayout (MU_GarageDecals_Size.fng) ctor 0x8012156c,
// AddPickable 0x80121758, ScrollPickables 0x801217e0, RedrawHeading 0x801218b4, MoveBackPackage
// 0x8012196c, NotificationMessage 0x801219ac; GarageDecalsSlot (MU_GarageDecals_Slot.fng) ctor
// 0x80121fe0, AddPickable 0x801229ec, ScrollPickables 0x80122a74, RedrawHeading 0x80122b48,
// MoveBackPackage 0x80122cb8, NotificationMessage 0x80122cf8, GetNumSlotsForWidebodySituation
// 0x80121e3c, GetWidebodyIconIndex 0x80121efc, GetWidebodySlotIcon 0x80121f8c; GarageDecalsBrand
// (MU_GarageDecals_Brand.fng) ctor 0x801233f0, dtor 0x80123738, Decalize 0x80123840, UnDecalize
// 0x801238c8, AddPickable 0x801238fc, ScrollPickables 0x80123994, RedrawHeading 0x80123a78,
// MoveBackPackage 0x80123c5c, NotificationMessage 0x80123c9c; GetPairFromList 0x80122e24,
// IsBlackDecal 0x80122e54, IsWhiteDecal 0x80122ec0, BuildDecalList 0x80122f48,
// DecalColorPair::IsOwnedBrand 0x801230b4, GetDecalZoneSetup 0x8012311c, BuildDecalZoneHash
// 0x80123158, InstallDecal 0x801232fc; HasLeftQuarterDecals 0x8011976c, HasRightQuarterDecals
// 0x801197cc; WideDecalManager (LoaderWideDecals 0x80129764, GetNumSlotsDoorForCarAndWidebody
// 0x8012989c, GetNumSlotsQPForCarAndWidebody 0x801298e0, GetDoorSlotMapping_Widebody1 / 2
// 0x80129924 / 0x8012996c); BrandManager (IsBrandMatch 0x801299b4, GetBrandEnumFromHash 0x801299f0,
// GetTextureHashForBrand 0x80129a5c, IsBrandOwned 0x80129b54 / 0x80129cb4);
// FECareerPurchasedParts::IsBrandOwned 0x801b8f28. DecalSetups (0x803416ec), BrandDatabase
// (0x80341de0) and WidebodySlotIconList_LD / _RD (0x803416bc / 0x803416d4) are built by the garage
// TU's static init 0x80129cdc; the tables below are its values (read by running that init).
// Zone -> (size) -> (slot) -> brand: each brand shows its decal on the car, X swaps black / white,
// A asks to install it. Not yet (logged): the career's newly-unlocked level
// (UnlockTeller::GetNewlyUnlockedPartLevel 0x801ba0d0).

#define GDZ_HEADING  0xC7982C82u // GarageDecalsHeading
#define GDZ_TITLE    0xD2DEF4E5u // ModeTitle(68)
#define GDZ_LOCKED   0xA8A3681Au // LockedIcon
#define GDB_COLOR    0x5B32EE7Cu // DecalColorText
#define GDB_BUTTON   0xAAB7EE36u // HelpIcon(211), the FENG_BUTTON1 glyph
#define GDB_MSG_INSTALL 0x5583D1CEu
#define GDB_MSG_REMOVE  0x7A45B5C5u // also the remove pickable's language and its dialog's text
#define GDB_MSG_CLEAR   0xE148EAA6u
#define GDL_MSG_CLEAR   0x928374ABu
#define GDZ_MSG_STOCK_HOOD 0x780885F9u

static int s_decalZone;   // ChosenDecalZone r13-0x71c4 (0x803c14fc): 0 windshield, 1 rear window,
                          // 2 left door, 3 right door, 4 left quarter, 5 right quarter, 6 hood
static int s_decalLayout; // ChosenDecalLayout r13-0x71c0
static int s_decalSlot;   // ChosenDecalSlot r13-0x71bc
static u32 s_decalBrand;  // ChosenDecalBrand r13-0x71b8
static int s_decalBrandTicks; // r13-0x7168: ticks since the brand screen last scrolled
// Decal_UseAllBrands r13-0x716c and DecalsToRemove_FirstSlot r13-0x7164: .sdata words that are 0
// and that nothing writes.
static const bool k_decalUseAllBrands = false;
static const int k_decalsToRemoveFirstSlot = 0;

typedef struct {           // DecalSetups row (0x20 bytes)
	int zone;              // +0x00 eDecalZone
	int zoneSlot;          // +0x04 the zone part's CAR_PART_ID
	int slot2;             // +0x08 a second CAR_PART_ID nothing here reads
	int firstDecal;        // +0x0c the zone's first decal CAR_PART_ID
	const char* name[2];   // +0x10 / +0x14 the zone part's name for layout 0 / 1 (with the car's)
	const char* wide[2];   // +0x18 / +0x1c the names with wide body 1 / 2
} DecalSetup;

static const DecalSetup k_decalSetups[7] = {
	{ 0, 0x14, 0x14, 0x43, { "%s_DECAL_FRONT_WINDOW_WIDE_MEDIUM", NULL }, { NULL, NULL } },
	{ 1, 0x15, 0x15, 0x4b, { "%s_DECAL_REAR_WINDOW_WIDE_MEDIUM", NULL }, { NULL, NULL } },
	{ 2, 0x16, 0x1a, 0x53, { "%s_DECAL_LEFT_DOOR_RECT_MEDIUM", NULL },
	  { "%s_WIDE1_DECAL_LEFT_DOOR_RECT_MEDIUM", "%s_WIDE2_DECAL_LEFT_DOOR_RECT_MEDIUM" } },
	{ 3, 0x17, 0x1b, 0x5b, { "%s_DECAL_RIGHT_DOOR_RECT_MEDIUM", NULL },
	  { "%s_WIDE1_DECAL_RIGHT_DOOR_RECT_MEDIUM", "%s_WIDE2_DECAL_RIGHT_DOOR_RECT_MEDIUM" } },
	{ 4, 0x18, 0x1c, 0x63, { "%s_DECAL_LEFT_QUARTER_RECT_MEDIUM", "%s_DECAL_LEFT_QUARTER_RECT_SMALL" },
	  { "%s_WIDE1_DECAL_LEFT_QUARTER_RECT_MEDIUM", "%s_WIDE2_DECAL_LEFT_QUARTER_RECT_MEDIUM" } },
	{ 5, 0x19, 0x1d, 0x6b, { "%s_DECAL_RIGHT_QUARTER_RECT_MEDIUM", "%s_DECAL_RIGHT_QUARTER_RECT_SMALL" },
	  { "%s_WIDE1_DECAL_RIGHT_QUARTER_RECT_MEDIUM", "%s_WIDE2_DECAL_RIGHT_QUARTER_RECT_MEDIUM" } },
	{ 6, 0x13, 0x13, 0x3b, { "%s_DECAL_HOOD_RECT_MEDIUM", "%s_DECAL_HOOD_RECT_SMALL" }, { NULL, NULL } },
};

typedef struct {           // BrandDataBaseElement (0x18 bytes)
	int brand;             // +0x00 eBRANDS
	const char* alias[3];  // +0x04..+0x0c bStringHash'd ("" hashes to 0xffffffff)
	const char* texture;   // +0x10 bStringHash'd
	const char* display;   // +0x14
} BrandEntry;

static const BrandEntry k_brands[68] = {
	{0, {"5ZIGEN", "5Zigen", "5zigen"}, "DECAL_ICON_5ZIGEN", "5ZIGEN"},
	{1, {"ABS", "ABS_DYNAMICS", "ABSDYNAMICS"}, "DECAL_ICON_ABS", "ABS DYNAMICS"},
	{2, {"ACT", "ADVANCEDCLUTCH", ""}, "DECAL_ICON_ACT", "ACT"},
	{3, {"AEM", "", ""}, "DECAL_ICON_AEM", "AEM"},
	{4, {"ALPINE", "", ""}, "DECAL_ICON_ALPINE", "ALPINE"},
	{5, {"APEX", "", ""}, "DECAL_ICON_APEX", "APEX"},
	{6, {"APEXI", "", ""}, "DECAL_ICON_APEXI", "APEXI"},
	{7, {"AROSPEED", "", ""}, "DECAL_ICON_AROSPEED", "AROSPEED"},
	{8, {"AUDIOBAHN", "", ""}, "DECAL_ICON_AUDIOBAHN", "AUDIOBAHN"},
	{9, {"BBS", "", ""}, "DECAL_ICON_BBS", "BBS"},
	{10, {"BILSTEIN", "", ""}, "DECAL_ICON_BILSTEIN", "BILSTEIN"},
	{11, {"BORLA", "", ""}, "DECAL_ICON_BORLA", "BORLA"},
	{12, {"BREMBO", "", ""}, "DECAL_ICON_BREMBO", "BREMBO"},
	{13, {"CLUTCHMASTERS", "", ""}, "DECAL_ICON_CLUTCHMASTERS", "CLUTCHMASTERS"},
	{14, {"RACINGHART", "RACING_HART", "RacingHart"}, "DECAL_ICON_RACINGHART", "RACINGHART"},
	{15, {"DC", "DC_SPORTS", "DCSPORTS"}, "DECAL_ICON_DC", "DCSPORTS"},
	{16, {"EIBACH", "EIBACHSPRINGS", ""}, "DECAL_ICON_EIBACH", "EIBACH"},
	{17, {"ENKEI", "", ""}, "DECAL_ICON_ENKEI", "ENKEI"},
	{18, {"EXTREMEDIMENSIONS", "EXTRDIMENSION", "EXTREMEDIMENSION"}, "DECAL_ICON_EXTREMEDIMENSIONS", "EXTREMEDIMENSIONS"},
	{19, {"GENERA", "TYC", ""}, "DECAL_ICON_TYC", "GENERA (TYC)"},
	{20, {"GREDDY", "", ""}, "DECAL_ICON_GREDDY", "GREDDY"},
	{21, {"HENSHIN", "HENSHINAUTO", ""}, "DECAL_ICON_HENSHIN", "HENSHIN_AUTO"},
	{22, {"HKS", "", ""}, "DECAL_ICON_HKS", "HKS"},
	{23, {"HOLLEY", "NOS", ""}, "DECAL_ICON_NOS", "HOLLEY"},
	{24, {"HP", "HPRACING", "HP_RACING"}, "DECAL_ICON_HPRACING", "HP"},
	{25, {"HNR", "", ""}, "DECAL_ICON_HANDR", "HNR"},
	{26, {"INJEN", "", ""}, "DECAL_ICON_INJEN", "INJEN"},
	{27, {"JACKSONRACING", "JACKSON_RACING", "JACKSON"}, "DECAL_ICON_JACKSON", "JACKSONRACING"},
	{28, {"JSP", "JSPAMERICA", ""}, "DECAL_ICON_JSP", "JSP"},
	{29, {"KNN", "", ""}, "", "KNN"},
	{30, {"KENWOOD", "", ""}, "DECAL_ICON_KENWOOD", "KENWOOD"},
	{31, {"KEYSTONE", "", ""}, "", "KEYSTONE"},
	{32, {"KONI", "", ""}, "DECAL_ICON_KONI", "KONI"},
	{33, {"KONIG", "", ""}, "DECAL_ICON_KONIG", "KONIG"},
	{34, {"KUMHO", "KUMO", ""}, "", "KUMHO"},
	{35, {"KVR", "KVRPERFORMANCE", ""}, "DECAL_ICON_KVR", "KVR"},
	{36, {"KYB", "", ""}, "DECAL_ICON_KYB", "KYB"},
	{37, {"MOMO", "", ""}, "DECAL_ICON_MOMO", "MOMO"},
	{38, {"NEUSPEED", "", ""}, "DECAL_ICON_NEUSPEED", "NEUSPEED"},
	{39, {"NITROUS_EXPRESS", "NX", "NITROUSEXPRESS"}, "DECAL_ICON_NX", "NITROUS_EXPRESS"},
	{40, {"OZ", "", ""}, "DECAL_ICON_OZ", "OZ"},
	{41, {"PIAA", "", ""}, "DECAL_ICON_PIAA", "PIAA"},
	{42, {"PLASMAGLOW", "PLASMA_GLOW", ""}, "DECAL_ICON_PLASMAGLOW", "PLASMAGLOW"},
	{43, {"SCORPION", "", ""}, "DECAL_ICON_SCORPION", "SCORPION"},
	{44, {"SKUNK2", "", ""}, "DECAL_ICON_SKUNK2", "SKUNK2"},
	{45, {"SPARCO", "", ""}, "DECAL_ICON_SPARCO", "SPARCO"},
	{46, {"STILLEN", "", ""}, "DECAL_ICON_STILLEN", "STILLEN"},
	{47, {"STREET_GLOW", "STREETGLOW", ""}, "DECAL_ICON_STREETGLOW", "STREETGLOW"},
	{48, {"TOUCAN", "", ""}, "", "TOUCAN"},
	{49, {"TOYOTIRES", "TOYO_TIRES", "TOYO"}, "DECAL_ICON_TOYO", "TOYO"},
	{50, {"TURBONETICS", "", ""}, "DECAL_ICON_TURBONETICS", "TURBONETICS"},
	{51, {"VENOM", "", ""}, "VINYL_ICON_VENOM", "VENOM"},
	{52, {"WILWOOD", "WILLWOOD", ""}, "DECAL_ICON_WILWOOD", "WILWOOD"},
	{53, {"WOLFRACE", "WOLFRACEWHEELS", ""}, "", "WOLFRACE"},
	{54, {"YOKOHAMA", "", ""}, "DECAL_ICON_YOKOHAMA", "YOKOHAMA"},
	{55, {"ACURA", "", ""}, "CARSELECT_MANUFACTURER_ACURA", "ACURA"},
	{56, {"DODGE", "", ""}, "CARSELECT_MANUFACTURER_DODGE", "DODGE"},
	{57, {"FORD", "", ""}, "CARSELECT_MANUFACTURER_FORD", "FORD"},
	{58, {"HONDA", "", ""}, "CARSELECT_MANUFACTURER_HONDA", "HONDA"},
	{59, {"HYUNDAI", "", ""}, "CARSELECT_MANUFACTURER_HYUNDAI", "HYUNDAI"},
	{60, {"MITSUBISHI", "", ""}, "CARSELECT_MANUFACTURER_MITSUBISHI", "MITSUBISHI"},
	{61, {"MAZDA", "", ""}, "CARSELECT_MANUFACTURER_MAZDA", "MAZDA"},
	{62, {"NISSAN", "", ""}, "CARSELECT_MANUFACTURER_NISSAN", "NISSAN"},
	{63, {"PEUGEOT", "", ""}, "CARSELECT_MANUFACTURER_PEUGEOT", "PEUGEOT"},
	{64, {"SUBARU", "", ""}, "CARSELECT_MANUFACTURER_SUBARU", "SUBARU"},
	{65, {"VOLKSWAGEN", "", ""}, "CARSELECT_MANUFACTURER_VOLKSWAGEN", "VOLKSWAGEN"},
	{66, {"TOYOTA", "", ""}, "CARSELECT_MANUFACTURER_TOYOTA", "TOYOTA"},
	{67, {"EUROLITE", "", ""}, "DECAL_ICON_EUROLITE", "EUROLITE"},
};

// HasLeftQuarterDecals 0x8011976c / HasRightQuarterDecals 0x801197cc: slots 0x63, 0x64 / 0x6b, 0x6c.
static bool has_left_quarter_decals(void) {
	return gmgr_installed_part(0x63) || gmgr_installed_part(0x64);
}

static bool has_right_quarter_decals(void) {
	return gmgr_installed_part(0x6b) || gmgr_installed_part(0x6c);
}

// The editing car's CarTypeInfo (FECarConfig::GetCarType then CarTypeInfoArray), NULL for none.
static const u8* decal_car_info(void) {
	return s_gmgr.editing ? cp_car_type_info(g_globalB, g_globalBLen, rd32le(s_gmgr.editing + 8)) : NULL;
}

// FEngHashString(fmt, the car's name): bVSPrintf, then bStringHash.
static u32 decal_name_hash(const char* fmt, const char* car) {
	char b[64];
	snprintf(b, sizeof b, fmt ? fmt : "", car);
	return cp_hash(b);
}

// GetDecalZoneSetup 0x8012311c.
static const DecalSetup* decal_zone_setup(int zone) {
	for (int k = 0; k < 7; k++)
		if (k_decalSetups[k].zone == zone)
			return &k_decalSetups[k];
	return NULL;
}

// BuildDecalZoneHash 0x80123158: for the chosen zone, its part's slot, its first decal slot, and
// the zone part's name hash (layout 1 picks +0x14 for the quarters and the hood) and the wide
// body's (doors and quarters with one fitted). Both 0 without a CarTypeInfo.
static void build_decal_zone_hash(int* zoneSlot, int* firstDecal, u32* h1, u32* h2) {
	const int wide = wide_body_installed();
	const DecalSetup* s = decal_zone_setup(s_decalZone);
	*zoneSlot = s ? s->zoneSlot : 0;
	*firstDecal = s ? s->firstDecal : 0;
	const char* n1 = "";
	const char* n2 = "";
	if (s && s_decalZone >= 0 && s_decalZone <= 6) {
		if (s_decalZone >= 2 && s_decalZone <= 5 && wide)
			n2 = s->wide[wide == 1 ? 0 : 1];
		if (s_decalZone <= 3)
			n1 = s->name[0];
		else
			n1 = s->name[s_decalLayout == 0 ? 0 : 1];
	}
	const u8* info = decal_car_info();
	*h1 = info ? decal_name_hash(n1, (const char*)info) : 0;
	*h2 = info ? decal_name_hash(n2, (const char*)info) : 0;
}

// InstallDecal 0x801232fc: the car's zone part (by BuildDecalZoneHash's first hash) installed when
// it is not, then the decal installed or previewed in the zone's slot.
static void install_decal(const CarPart* part, int zone, int slot, bool install) {
	const DecalSetup* s = decal_zone_setup(zone);
	if (!s)
		return;
	int zs, fd;
	u32 h1 = 0, h2 = 0;
	build_decal_zone_hash(&zs, &fd, &h1, &h2);
	const u8* info = decal_car_info();
	const CarPart* zp = cp_get_part(info ? cp_hash((const char*)info) : 0, s->zoneSlot, h1, NULL, CP_ANY_LEVEL);
	if (zp != gmgr_installed_part(s->zoneSlot)) {
		gmgr_install_part(s->zoneSlot, zp);
		ulog("InstallDecal: zone part %s (slot 0x%x)", zp ? cp_name(zp) : "none", s->zoneSlot);
	}
	if (install)
		gmgr_install_part(s->firstDecal + slot, part);
	else
		gmgr_preview_part(s->firstDecal + slot, part);
}

// The redraws' and accepts' lock tests: the career's door / hood decal upgrades
// (FECareerManager::IsUpgradeUnlocked(1, 2 / 3)), their easter eggs, or unlock-all.
static bool decal_doors_unlocked(void) {
	return career_is_upgrade_unlocked(g_userProfile.state + UP_S_CAREER, 1, 2) || unl_easter_egg_unlocked(1, 2) ||
	       unl_unlock_everything();
}

static bool decal_hood_unlocked(void) {
	return career_is_upgrade_unlocked(g_userProfile.state + UP_S_CAREER, 1, 3) || unl_easter_egg_unlocked(1, 3) ||
	       unl_unlock_everything();
}

// The tick's dt for ThumbnailScroller::Update, as the other parts screens take it.
static float decal_tick_dt(u64* last) {
	const u64 now = osGetTime();
	float dt = *last ? (float)(now - *last) / 1000.0f : 0.0f;
	*last = now;
	return dt > 0.1f ? 0.1f : dt;
}

typedef struct {        // a decal screen's node (0x14 / 0x18 bytes)
	u32 id;             // +0x08
	u32 lang;           // +0x10 (the brand screen's +0x14)
	bool newly;         // +0x14 (the zone screen's)
	const char* name;   // +0x0c (the brand screen's: its black part's name)
	struct DecalColorPair* pair; // +0x10 (the brand screen's)
} GdPickable;

#define GD_MAX 72

typedef struct {
	TScroller ts;               // +0x48 ("master_thumb", "thumb")
	GdPickable pick[GD_MAX];    // +0x40 the list
	int count, cur;             // +0x3c the current one
	u64 last;
	bool done;
	const char* to;
} GdScreen;

// AddPickable (each screen's): the node, its texture when non-zero, never locked.
static void gd_add(GdScreen* g, GdPickable pk, u32 tex) {
	if (g->count >= GD_MAX)
		return;
	g->pick[g->count++] = pk;
	const int o = ts_add_node(&g->ts, pk.id, false, true);
	if (o >= 0 && tex)
		g_texSet[o] = tex;
}

// The ctors' last step: the node whose id is `chosen`, else the first; SnapToItem.
static void gd_snap(GdScreen* g, u32 chosen) {
	g->cur = 0;
	for (int k = 0; k < g->count; k++)
		if (g->pick[k].id == chosen) {
			g->cur = k;
			break;
		}
	if (g->count)
		ts_snap(&g->ts, g->pick[g->cur].id);
}

// ScrollPickables (each screen's): no wrap; SetDesiredItem, the redraw, sounds 8 / 9. True when
// it moved.
static bool gd_scroll(GdScreen* g, u32 msg, void (*redraw)(void)) {
	const int was = g->cur;
	if (msg == GS_MSG_LEFT && g->cur > 0)
		g->cur--;
	else if (msg == GS_MSG_RIGHT && g->cur + 1 < g->count)
		g->cur++;
	if (g->cur == was)
		return false;
	ts_set_desired(&g->ts, g->pick[g->cur].id);
	redraw();
	fesound_event(msg == GS_MSG_LEFT ? FE_SOUND_BROWSER_LEFT : FE_SOUND_BROWSER_RIGHT);
	return true;
}

// MoveBackPackage (each screen's): PopScreen, switched to.
static void gd_move_back(GdScreen* g) {
	if (g->done)
		return; // PORT: FEng drops a screen's later switches once it has one
	g->to = gmgr_pop_screen();
	g->done = true;
}

static void gd_switch(GdScreen* g, const char* pkg) {
	if (g->done)
		return;
	g->to = pkg;
	g->done = true;
}

// ---- GarageDecalsZone

static GdScreen s_gdz;

static int gdz_level(u32 id, bool* locked) {
	*locked = false;
	if (id < 6) {
		if (id < 2)
			return 1;
		*locked = !decal_doors_unlocked();
		return 2;
	}
	if (id == 6) {
		*locked = !decal_hood_unlocked();
		return 3;
	}
	return 0;
}

// RedrawHeading 0x80120e54: newly unlocked (the career's), the zone's name, the upgrade level's
// icon, the lock.
static void gdz_redraw(void) {
	if (!s_gdz.count)
		return;
	const GdPickable* pk = &s_gdz.pick[s_gdz.cur];
	gmgr_set_newly_unlocked(pk->newly && g_browserMode == 1);
	fe_set_language_at(fe_find_object(GDZ_HEADING), pk->lang);
	bool locked;
	const int level = gdz_level(pk->id, &locked);
	hbb_send(gmgr_msg_for_upgrade_level(level));
	fe_set_visible(GDZ_LOCKED, locked);
}

// NotificationMessage 0x80121068, accept: a locked zone sounds trigger 7; else the zone is chosen,
// its layout / slot reset where the next screen skips them, the camera looks at the zone's part,
// and the hood asks first to put the stock hood back (a fitted hood with no decal zone).
static void gdz_accept(void) {
	if (!s_gdz.count)
		return;
	const u32 id = s_gdz.pick[s_gdz.cur].id;
	bool locked;
	gdz_level(id, &locked);
	if (locked) {
		fesound_trigger(7);
		ulog("GarageDecalsZone: zone %lu locked", (unsigned long)id);
		return;
	}
	s_decalZone = (int)id;
	const bool wide = wide_body_installed() != 0;
	bool next = true, brand = false; // the size screen when !next; else brand or slot
	int look = 0;
	switch (s_decalZone) {
	case 0:
	case 1:
		s_decalLayout = 0;
		s_decalSlot = 0;
		look = s_decalZone == 0 ? 0x14 : 0x15;
		brand = true;
		break;
	case 2:
	case 3:
		s_decalLayout = 0;
		look = s_decalZone == 2 ? 0x16 : 0x17;
		break;
	case 4:
	case 5:
		if (wide) {
			s_decalSlot = 0;
			s_decalLayout = 0;
		}
		look = s_decalZone == 4 ? 0x18 : 0x19;
		brand = next = wide;
		break;
	case 6:
		look = 0x13;
		next = false;
		break;
	default:
		break;
	}
	if (s_decalZone == 6) {
		const CarPart* hood = gmgr_previewing_part(8);
		if (hood && cp_hash(cp_name(hood)) != cp_hash("STOCK")) {
			const DialogConfig cfg = { 0x8C5249B2u, 0x639u, GDZ_MSG_STOCK_HOOD, 0x541389E5u, 0, 0, DLG_BUTTON1 };
			dialog_open("GenericDialog.fng", &cfg, NULL);
			ulog("GarageDecalsZone: hood %s is not stock -- asks to put the stock one back", cp_name(hood));
			return;
		}
	}
	miniworld_set_lookat_part(look); // CarViewer::SetLookAtPart(slot, the installed part, 0)
	gmgr_push_screen("MU_GarageDecals_Zone.fng");
	const char* pkg = !next ? "MU_GarageDecals_Size.fng" : brand ? "MU_GarageDecals_Brand.fng" : "MU_GarageDecals_Slot.fng";
	ulog("GarageDecalsZone: zone %d (wide body %d) -> %s", s_decalZone, wide_body_installed(), pkg);
	gd_switch(&s_gdz, pkg);
}

static void gdz_message(u32 msg) {
	switch (msg) {
	case GS_MSG_LEFT:
	case GS_MSG_RIGHT:
		if (gd_scroll(&s_gdz, msg, gdz_redraw))
			ulog("GarageDecalsZone: zone %lu", (unsigned long)s_gdz.pick[s_gdz.cur].id);
		break;
	case GS_MSG_ACCEPT:
		gdz_accept();
		break;
	case GS_MSG_BACK:
		gd_move_back(&s_gdz);
		break;
	case GDZ_MSG_STOCK_HOOD: { // the car's first hood named STOCK installed (none: no hood)
		const u8* info = decal_car_info();
		const u32 car = info ? cp_hash((const char*)info) : 0;
		const CarPart* p = cp_get_part(car, 8, 0, NULL, CP_ANY_LEVEL);
		if (p) {
			while (p && strcmp(cp_name(p), "STOCK") != 0)
				p = cp_get_part(car, 8, 0, p, CP_ANY_LEVEL);
			gmgr_install_part(8, p);
			ulog("GarageDecalsZone: the stock hood installed (%s)", p ? cp_name(p) : "none found");
		}
		break;
	}
	case 0xC98356BAu: // the tick: ThumbnailScroller::Update, CheckForMouseButtonOver (no mouse)
		ts_update(&s_gdz.ts, decal_tick_dt(&s_gdz.last));
		break;
	default:
		break;
	}
}

// GarageDecalsZone on MU_GarageDecals_Zone.fng. Returns false when the app is closing; *to is the
// package switched to.
static bool run_decals_zone(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	if (!load_screen("MU_GarageDecals_Zone.fng"))
		return true;
	memset(&s_gdz, 0, sizeof s_gdz);
	ts_init(&s_gdz.ts, "master_thumb", "thumb");
	hbb_push(); // FEngPushPackage("MU_HorizontalBrowserBack.fng") when it is not pushed
	hbb_send(HBB_MSG_CUSTOMIZE_COLOR);
	// In Customize (mode 2) the locked zones are left out; in the career they show, locked.
	const bool dropDoors = g_browserMode != 1 && !decal_doors_unlocked();
	const bool dropHood = g_browserMode != 1 && !decal_hood_unlocked();
	const int newLevel = 0; // UnlockTeller::GetNewlyUnlockedPartLevel(0x3a)
	if (g_browserMode == 1)
		ulog("GarageDecalsZone: UnlockTeller::GetNewlyUnlockedPartLevel(0x3a) (the career) -- not yet");
	const bool newly = g_browserMode == 1 && newLevel == 2;
	gd_add(&s_gdz, (GdPickable){ .id = 0, .lang = 0x46A798ACu }, cp_hash("DECAL_ZONE_WINDSHIELD"));
	gd_add(&s_gdz, (GdPickable){ .id = 1, .lang = 0x4B5A083Au }, cp_hash("DECAL_ZONE_REARWINDOW"));
	if (!dropDoors) {
		gd_add(&s_gdz, (GdPickable){ .id = 2, .lang = 0x542F8A37u, .newly = newly }, cp_hash("DECAL_ZONE_LEFTDOOR"));
		gd_add(&s_gdz, (GdPickable){ .id = 3, .lang = 0xFD12C62Au, .newly = newly }, cp_hash("DECAL_ZONE_RIGHTDOOR"));
		gd_add(&s_gdz, (GdPickable){ .id = 4, .lang = 0xDAF24433u, .newly = newly }, cp_hash("DECAL_ZONE_LEFTPANEL"));
		gd_add(&s_gdz, (GdPickable){ .id = 5, .lang = 0xA03CFE86u, .newly = newly }, cp_hash("DECAL_ZONE_RIGHTPANEL"));
	}
	if (!dropHood)
		gd_add(&s_gdz, (GdPickable){ .id = 6, .lang = 0xF2B1F5A3u, .newly = g_browserMode == 1 && newLevel == 3 },
		       cp_hash("DECAL_ZONE_HOOD"));
	gd_snap(&s_gdz, (u32)s_decalZone);
	gdz_redraw();
	ulog("GarageDecalsZone: mode %d, %d zones (doors %s, hood %s), zone %lu", g_browserMode, s_gdz.count,
	     decal_doors_unlocked() ? "unlocked" : "locked", decal_hood_unlocked() ? "unlocked" : "locked",
	     s_gdz.count ? (unsigned long)s_gdz.pick[s_gdz.cur].id : 0ul);
	const bool alive = parts_screen_loop(top, bot, gdz_message, &s_gdz.done);
	*to = s_gdz.to;
	if (s_gdz.done)
		ulog("GarageDecalsZone: -> %s", s_gdz.to ? s_gdz.to : "(none)");
	return alive;
}

// ---- GarageDecalLayout

static GdScreen s_gdl;
static bool s_gdlSwitch, s_gdlToBrand; // +0x84, +0x88: the clash dialog's switch on the next tick

// RedrawHeading 0x801218b4: level icon off, the zone's name in the title, the layout's name.
static void gdl_redraw(void) {
	hbb_send(0x50FE8C15u);
	const u32 title = s_decalZone == 4 ? 0xDAF24433u : s_decalZone == 5 ? 0xA03CFE86u : s_decalZone == 6 ? 0xF2B1F5A3u : 0;
	fe_set_language_at(fe_find_object(GDZ_TITLE), title);
	if (s_gdl.count)
		fe_set_language_at(fe_find_object(GDZ_HEADING), s_gdl.pick[s_gdl.cur].lang);
}

// NotificationMessage 0x801219ac, accept: the layout chosen, this screen on the list; when the
// zone has decals on its other layout (the zone part fitted names it), GenericDialog asks to
// clear them; else the slot screen, or for a quarter's layout 0 the brand screen (slot 0).
static void gdl_accept(void) {
	if (!s_gdl.count)
		return;
	s_decalLayout = (int)s_gdl.pick[s_gdl.cur].id;
	gmgr_push_screen("MU_GarageDecals_Size.fng");
	bool brand = true;
	if (s_decalZone >= 2 && s_decalZone <= 3)
		brand = false;
	else if (s_decalZone >= 4 && s_decalZone <= 5)
		brand = s_decalLayout == 0;
	else if (s_decalZone == 6)
		brand = false;
	const u8* info = decal_car_info();
	const char* car = info ? (const char*)info : ""; // GetCarTypeName(FECarConfig::GetCarType)
	bool clash = false;
	const char *med = NULL, *sm = NULL;
	int zoneSlot = 0;
	if (s_decalZone == 6 && has_hood_decals()) {
		med = k_decalSetups[6].name[0], sm = k_decalSetups[6].name[1], zoneSlot = 0x13;
	} else if (s_decalZone == 4 && has_left_quarter_decals()) {
		med = k_decalSetups[4].name[0], sm = k_decalSetups[4].name[1], zoneSlot = 0x18;
	} else if (s_decalZone == 5 && has_right_quarter_decals()) {
		med = k_decalSetups[5].name[0], sm = k_decalSetups[5].name[1], zoneSlot = 0x19;
	}
	if (zoneSlot) {
		const u32 hm = decal_name_hash(med, car), hs = decal_name_hash(sm, car);
		const CarPart* zp = gmgr_installed_part(zoneSlot);
		if (zp) {
			const int current = zp->hash != hm && zp->hash == hs ? 1 : 0;
			clash = s_decalLayout != current;
		}
	}
	if (clash) {
		const DialogConfig cfg = { 0x571DDDC6u, 0x639u, GDL_MSG_CLEAR, 0x541389E5u, 0, 0, DLG_BUTTON1 };
		dialog_open("GenericDialog.fng", &cfg, NULL);
		ulog("GarageDecalLayout: layout %d clashes with the zone's decals -- asks to clear them", s_decalLayout);
		return;
	}
	if (brand)
		s_decalSlot = 0;
	ulog("GarageDecalLayout: layout %d -> %s", s_decalLayout, brand ? "brand" : "slot");
	gd_switch(&s_gdl, brand ? "MU_GarageDecals_Brand.fng" : "MU_GarageDecals_Slot.fng");
}

static void gdl_message(u32 msg) {
	switch (msg) {
	case GS_MSG_LEFT:
	case GS_MSG_RIGHT:
		if (gd_scroll(&s_gdl, msg, gdl_redraw))
			ulog("GarageDecalLayout: layout %lu", (unsigned long)s_gdl.pick[s_gdl.cur].id);
		break;
	case GS_MSG_ACCEPT:
		gdl_accept();
		break;
	case GS_MSG_BACK:
		gd_move_back(&s_gdl);
		break;
	case GDL_MSG_CLEAR: { // the zone's 8 decal slots cleared; the next tick goes to the brand screen
		const int base = s_decalZone == 5 ? 0x6b : s_decalZone == 4 ? 0x63 : s_decalZone == 6 ? 0x3b : 0;
		for (int k = 0; k < 8; k++)
			gmgr_install_part(base + k, NULL);
		s_gdlToBrand = true;
		s_gdlSwitch = true;
		ulog("GarageDecalLayout: decal slots 0x%x..0x%x cleared", base, base + 7);
		break;
	}
	case 0xC98356BAu: // the tick: UpdateForAutorotate, ThumbnailScroller::Update, the dialog's switch
		miniworld_update_for_autorotate();
		ts_update(&s_gdl.ts, decal_tick_dt(&s_gdl.last));
		if (s_gdlSwitch) {
			if (s_gdlToBrand)
				s_decalSlot = 0;
			gd_switch(&s_gdl, s_gdlToBrand ? "MU_GarageDecals_Brand.fng" : "MU_GarageDecals_Slot.fng");
		}
		break;
	default:
		break;
	}
}

// GarageDecalLayout on MU_GarageDecals_Size.fng (the quarters and the hood).
static bool run_decals_layout(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	if (!load_screen("MU_GarageDecals_Size.fng"))
		return true;
	memset(&s_gdl, 0, sizeof s_gdl);
	s_gdlSwitch = s_gdlToBrand = false;
	ts_init(&s_gdl.ts, "master_thumb", "thumb");
	hbb_push();
	hbb_send(HBB_MSG_CUSTOMIZE_COLOR);
	if (s_decalZone == 4) {
		gd_add(&s_gdl, (GdPickable){ .id = 0, .lang = 0x8C1ED0AEu }, cp_hash("DECAL_LREAR_QP_LAYOUT2"));
		gd_add(&s_gdl, (GdPickable){ .id = 1, .lang = 0x8C1ED0AFu }, cp_hash("DECAL_LREAR_QP_LAYOUT1"));
	} else if (s_decalZone == 5) {
		gd_add(&s_gdl, (GdPickable){ .id = 0, .lang = 0x8C1ED0AEu }, cp_hash("DECAL_RREAR_QP_LAYOUT2"));
		gd_add(&s_gdl, (GdPickable){ .id = 1, .lang = 0x8C1ED0AFu }, cp_hash("DECAL_RREAR_QP_LAYOUT1"));
	} else if (s_decalZone == 6) {
		gd_add(&s_gdl, (GdPickable){ .id = 0, .lang = 0x8C1ED0AEu }, cp_hash("DECAL_HOOD_LAYOUT1"));
		gd_add(&s_gdl, (GdPickable){ .id = 1, .lang = 0x8C1ED0AFu }, cp_hash("DECAL_HOOD_LAYOUT2"));
	}
	gd_snap(&s_gdl, (u32)s_decalLayout);
	gdl_redraw();
	ulog("GarageDecalLayout: zone %d, %d layouts, layout %d", s_decalZone, s_gdl.count, s_decalLayout);
	const bool alive = parts_screen_loop(top, bot, gdl_message, &s_gdl.done);
	*to = s_gdl.to;
	if (s_gdl.done)
		ulog("GarageDecalLayout: -> %s", s_gdl.to ? s_gdl.to : "(none)");
	return alive;
}

// ---- WideDecalManager (TheWideDecalManager r13-0x576c): FRONTB's WideDecals chunk 0x30240, a
// count then 0x1c-byte records {+0x08 car type name hash, +0x0c / +0x0d the door slots with wide
// body 1 / 2, +0x0e / +0x0f the quarter slots, +0x10..+0x15 / +0x16..+0x1b each door slot's icon
// (1-based) with wide body 1 / 2}. LoaderWideDecals byte-swaps the count and the hash on the GC
// (the chunk is little-endian there too); the PC data is read in place.

#define WD_RECORD 0x1c
static const u8* s_wideDecals;
static int s_wideDecalCount;

static void wide_decals_load(const u8* d, u32 len) {
	s_wideDecals = NULL;
	s_wideDecalCount = 0;
	for (u32 o = 0; d && o + 8 <= len;) {
		const u32 id = rd32le(d + o), size = rd32le(d + o + 4);
		if (o + 8 + size > len)
			break;
		if (id == 0x30240 && size >= 4) {
			const int n = (int)rd32le(d + o + 8);
			if (n > 0 && 4 + (u32)n * WD_RECORD <= size) {
				s_wideDecals = d + o + 12;
				s_wideDecalCount = n;
			}
			break;
		}
		o += 8 + size;
	}
	ulog("WideDecals (0x30240): %d cars", s_wideDecalCount);
}

static const u8* wide_decals_for(u32 car) {
	for (int k = 0; k < s_wideDecalCount; k++)
		if (rd32le(s_wideDecals + k * WD_RECORD + 8) == car)
			return s_wideDecals + k * WD_RECORD;
	return NULL;
}

// GetNumSlotsForWidebodySituation 0x80121e3c: the door / quarter slot count for the editing car and
// wide body (-1 without a CarTypeInfo or for another zone).
static int wide_decal_slots(int wide, int zone) {
	const u8* info = decal_car_info();
	if (!info)
		return -1;
	const u8* r = wide_decals_for(cp_hash((const char*)info));
	if (zone >= 2 && zone <= 3)
		return r ? r[wide == 1 ? 0xc : 0xd] : 0;
	if (zone >= 4 && zone <= 5)
		return r ? r[wide == 1 ? 0xe : 0xf] : 0;
	return -1;
}

// GetWidebodySlotIcon 0x80121f8c: the door slot's icon (WidebodySlotIconList_LD / _RD at
// GetWidebodyIconIndex, the mapping less one).
static u32 wide_decal_slot_icon(int slot, bool wide1, bool left) {
	static const char* const k_ld[6] = { "DECAL_LEFTDOOR_SLOT1_WIDEBODY", "DECAL_LEFTDOOR_SLOT2_WIDEBODY",
		"DECAL_LEFTDOOR_SLOT3_WIDEBODY", "DECAL_LEFTDOOR_SLOT4_WIDEBODY", "DECAL_LEFTDOOR_SLOT5_WIDEBODY",
		"DECAL_LEFTDOOR_SLOT6_WIDEBODY" };
	static const char* const k_rd[6] = { "DECAL_RIGHTDOOR_SLOT1_WIDEBODY", "DECAL_RIGHTDOOR_SLOT2_WIDEBODY",
		"DECAL_RIGHTDOOR_SLOT3_WIDEBODY", "DECAL_RIGHTDOOR_SLOT4_WIDEBODY", "DECAL_RIGHTDOOR_SLOT5_WIDEBODY",
		"DECAL_RIGHTDOOR_SLOT6_WIDEBODY" };
	const u8* info = decal_car_info();
	const u8* r = info ? wide_decals_for(cp_hash((const char*)info)) : NULL;
	const int map = r && slot >= 0 && slot <= 5 ? r[(wide1 ? 0x10 : 0x16) + slot] : 0xff;
	const int i = map - 1;
	if (i < 0 || i > 5) { // PORT: retail reads past the six-entry list
		ulog("GarageDecalsSlot: no wide body icon for door slot %d (mapping %d)", slot, map);
		return 0;
	}
	return cp_hash(left ? k_ld[i] : k_rd[i]);
}

// ---- GarageDecalsSlot

static GdScreen s_gds;

// RedrawHeading 0x80122b48: level icon off, the zone (and layout)'s title, the slot's name.
static void gds_redraw(void) {
	hbb_send(0x50FE8C15u);
	u32 title = 0;
	switch (s_decalZone) {
	case 0: title = 0x1CDD513Bu; break;
	case 1: title = 0x45956EC9u; break;
	case 2: title = 0x27579DC6u; break;
	case 3: title = 0x43651CB9u; break;
	case 4: title = s_decalLayout == 0 ? 0xD71D9E40u : s_decalLayout == 1 ? 0xD71D9E41u : 0; break;
	case 5: title = s_decalLayout == 0 ? 0xA5E5C4F3u : s_decalLayout == 1 ? 0xA5E5C4F4u : 0; break;
	case 6: title = s_decalLayout == 0 ? 0x080E2FBEu : s_decalLayout == 1 ? 0x7C8AA0BFu : 0; break;
	default: break;
	}
	fe_set_language_at(fe_find_object(GDZ_TITLE), title);
	if (s_gds.count)
		fe_set_language_at(fe_find_object(GDZ_HEADING), s_gds.pick[s_gds.cur].lang);
}

static void gds_add(int i, u32 tex) {
	gd_add(&s_gds, (GdPickable){ .id = (u32)i, .lang = 0x6BC2ECF0u + (u32)i }, tex);
}

static void gds_add_named(int n, const char* fmt) {
	char b[40];
	for (int i = 0; i < n; i++) {
		snprintf(b, sizeof b, fmt, i + 1);
		gds_add(i, cp_hash(b));
	}
}

static void gds_message(u32 msg) {
	switch (msg) {
	case GS_MSG_LEFT:
	case GS_MSG_RIGHT:
		if (gd_scroll(&s_gds, msg, gds_redraw))
			ulog("GarageDecalsSlot: slot %lu", (unsigned long)s_gds.pick[s_gds.cur].id);
		break;
	case GS_MSG_ACCEPT: // the slot chosen, this screen on the list, the brand screen
		if (!s_gds.count)
			break;
		s_decalSlot = (int)s_gds.pick[s_gds.cur].id;
		gmgr_push_screen("MU_GarageDecals_Slot.fng");
		ulog("GarageDecalsSlot: slot %d -> brand", s_decalSlot);
		gd_switch(&s_gds, "MU_GarageDecals_Brand.fng");
		break;
	case GS_MSG_BACK:
		gd_move_back(&s_gds);
		break;
	case 0xC98356BAu: // the tick: ThumbnailScroller::Update, UpdateForAutorotate2
		ts_update(&s_gds.ts, decal_tick_dt(&s_gds.last));
		miniworld_update_for_autorotate2();
		break;
	default:
		break;
	}
}

// GarageDecalsSlot on MU_GarageDecals_Slot.fng: the doors' six slots (with a wide body, the
// WideDecals count and icons), a quarter's one or two, the hood's four or eight.
static bool run_decals_slot(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	if (!load_screen("MU_GarageDecals_Slot.fng"))
		return true;
	memset(&s_gds, 0, sizeof s_gds);
	ts_init(&s_gds.ts, "master_thumb", "thumb");
	hbb_push();
	hbb_send(HBB_MSG_CUSTOMIZE_COLOR);
	const int wide = wide_body_installed();
	int n = -2;
	if (s_decalZone == 2 || s_decalZone == 3) {
		const bool left = s_decalZone == 2;
		if (!wide)
			gds_add_named(6, left ? "DECAL_LEFTDOOR_SLOT%d" : "DECAL_RIGHTDOOR_SLOT%d");
		else {
			n = wide_decal_slots(wide, s_decalZone);
			if (n < 1)
				gd_move_back(&s_gds);
			for (int i = 0; i < n && i < 6; i++)
				gds_add(i, wide_decal_slot_icon(i, wide == 1, left));
		}
	} else if (s_decalZone == 4 || s_decalZone == 5) {
		const char* side = s_decalZone == 4 ? "L" : "R";
		char b[40];
		if (!wide) {
			if (s_decalLayout == 0) {
				snprintf(b, sizeof b, "DECAL_%sREAR_QP_L1_SLOT1", side);
				gds_add(0, cp_hash(b));
			} else if (s_decalLayout == 1) {
				for (int i = 0; i < 2; i++) {
					snprintf(b, sizeof b, "DECAL_%sREAR_QP_L2_SLOT%d", side, i + 1);
					gds_add(i, cp_hash(b));
				}
			}
		} else {
			n = wide_decal_slots(wide, s_decalZone);
			if (n < 1)
				gd_move_back(&s_gds);
			for (int i = 0; i < n && i < 2; i++) {
				snprintf(b, sizeof b, "DECAL_%sREAR_QP_L2_SLOT%d", side, i + 1);
				gds_add(i, cp_hash(b));
			}
		}
	} else if (s_decalZone == 6) {
		if (s_decalLayout == 0)
			gds_add_named(4, "DECAL_HOOD_L1_SLOT%d");
		else if (s_decalLayout == 1)
			gds_add_named(8, "DECAL_HOOD_L2_SLOT%d");
	}
	gd_snap(&s_gds, (u32)s_decalSlot);
	gds_redraw();
	ulog("GarageDecalsSlot: zone %d, layout %d, wide body %d%s, %d slots, slot %lu", s_decalZone, s_decalLayout,
	     wide, n >= -1 ? " (WideDecals)" : "", s_gds.count, s_gds.count ? (unsigned long)s_gds.pick[s_gds.cur].id : 0ul);
	const bool alive = parts_screen_loop(top, bot, gds_message, &s_gds.done);
	*to = s_gds.to;
	if (s_gds.done)
		ulog("GarageDecalsSlot: -> %s", s_gds.to ? s_gds.to : "(none)");
	return alive;
}

// ---- GarageDecalsBrand

typedef struct DecalColorPair { // DecalColorPair (0x1c bytes)
	bool black;                 // +0x08 the colour shown: 0 the white part, else the black
	u32 brand;                  // +0x0c the parts' brand (CarPart +0x0c)
	const CarPart* blackPart;   // +0x10
	const CarPart* whitePart;   // +0x14
} DecalColorPair;

#define GDB_MAX_PAIRS 72

static GdScreen s_gdb;
static struct {
	DecalColorPair pair[GDB_MAX_PAIRS]; // +0x84 the list BuildDecalList fills
	int nPairs;
	bool undecalize; // +0x8c: the dtor removes the slot's decal (installing)
	bool installed;  // +0x90: the zone part and the slot's decal were fitted at the ctor
	bool back;       // +0x94: the next tick moves back
	bool scrolled;   // +0x98: the preview follows 16 ticks after a scroll
} s_gdbx;

// BrandManager::IsBrandMatch 0x801299b4 / GetBrandEnumFromHash 0x801299f0.
static const BrandEntry* brand_entry(u32 brand) {
	for (int k = 0; k < 68; k++)
		for (int a = 0; a < 3; a++)
			if (cp_hash(k_brands[k].alias[a]) == brand)
				return &k_brands[k];
	return NULL;
}

// GetTextureHashForBrand 0x80129a5c (0 for a brand not in the database).
static u32 brand_texture(u32 brand) {
	const BrandEntry* e = brand_entry(brand);
	return e ? cp_hash(e->texture) : 0;
}

// BrandManager::IsBrandOwned 0x80129b54: eleven brands always; else FECareerPurchasedParts's brand
// table (GC +0xe10 + eBRANDS * 4, bits 0-1; the PC's career +0x1260, past its vtable word).
static bool brand_owned(u32 brand) {
	static const char* const k_always[11] = { "ALPINE", "AUDIOBAHN", "KENWOOD", "ABS", "JSP",
		"EXTREMEDIMENSION", "PIAA", "EUROLITE", "PLASMAGLOW", "STREETGLOW", "TYC" };
	for (int k = 0; k < 11; k++)
		if (brand == cp_hash(k_always[k]))
			return true;
	const BrandEntry* e = brand_entry(brand);
	if (!e)
		return false;
	return (rd32le(g_userProfile.state + UP_S_CAREER + 0x1260 + 4 * e->brand) & 3) != 0;
}

// IsBlackDecal 0x80122e54 / IsWhiteDecal 0x80122ec0: the part's hash is its brand's name with
// "_BLACK_DECAL" / "_WHITE_DECAL" (bStringHash seeded with the brand hash); EXTREMEDIMENSION's
// parts are EXTRDIMENSION_*_DECAL. (IsWhiteDecal also asks HasAppliedAttribute("Name") and drops
// the answer.)
static bool decal_is_colour(const CarPart* p, const char* suffix, const char* ed) {
	const u32 h = p->x0c == cp_hash("EXTREMEDIMENSION") ? cp_hash(ed) : cp_hash_seeded(suffix, p->x0c);
	return p->hash == h;
}

static bool decal_is_black(const CarPart* p) {
	return decal_is_colour(p, "_BLACK_DECAL", "EXTRDIMENSION_BLACK_DECAL");
}

static bool decal_is_white(const CarPart* p) {
	return decal_is_colour(p, "_WHITE_DECAL", "EXTRDIMENSION_WHITE_DECAL");
}

// BuildDecalList 0x80122f48: every decal part (car type 0x23, whose name hash is 0: any car; slot
// 0x3a) paired by brand, black and white.
static void build_decal_list(void) {
	s_gdbx.nPairs = 0;
	for (const CarPart* p = cp_get_part(0, 0x3a, 0, NULL, CP_ANY_LEVEL); p;
	     p = cp_get_part(0, 0x3a, 0, p, CP_ANY_LEVEL)) {
		DecalColorPair* pr = NULL;
		for (int k = 0; k < s_gdbx.nPairs; k++) // GetPairFromList 0x80122e24
			if (s_gdbx.pair[k].brand == p->x0c)
				pr = &s_gdbx.pair[k];
		if (!pr) {
			if (s_gdbx.nPairs >= GDB_MAX_PAIRS)
				continue;
			pr = &s_gdbx.pair[s_gdbx.nPairs++];
			*pr = (DecalColorPair){ .brand = p->x0c };
			if (decal_is_black(p))
				pr->blackPart = p;
			else if (decal_is_white(p))
				pr->whitePart = p;
		} else if (!pr->whitePart) {
			if (!decal_is_black(p) && decal_is_white(p))
				pr->whitePart = p;
		} else if (!pr->blackPart) {
			if (decal_is_black(p))
				pr->blackPart = p;
		}
	}
}

static const CarPart* pair_part(const DecalColorPair* pr) {
	return pr ? (pr->black ? pr->blackPart : pr->whitePart) : NULL;
}

// Decalize 0x80123840: the pair's shown colour (the part again by its hash) on the chosen zone,
// layout and slot; UnDecalize 0x801238c8: no decal there.
static void decalize(const DecalColorPair* pr, bool install) {
	if (!pr)
		return;
	const CarPart* p = pair_part(pr);
	if (!p) { // PORT: retail reads through the missing part
		ulog("GarageDecalsBrand: brand 0x%08lx has no %s decal", (unsigned long)pr->brand, pr->black ? "black" : "white");
		return;
	}
	install_decal(cp_get_part(0, 0x3a, p->hash, NULL, CP_ANY_LEVEL), s_decalZone, s_decalSlot, install);
}

static void undecalize(bool install) {
	install_decal(NULL, s_decalZone, s_decalSlot, install);
}

static bool gdb_cur_installed(const GdPickable* pk) {
	const DecalSetup* s = decal_zone_setup(s_decalZone);
	const CarPart* p = pair_part(pk->pair);
	return s && p && gmgr_is_part_installed(s->firstDecal + s_decalSlot, p);
}

// RedrawHeading 0x80123a78: level icon off; a brand's name ("%s%s" with " (Installed)" when its
// shown colour is fitted) or the remove's language; the colour line and its button only with a
// pair, the colour line naming the colour shown.
static void gdb_redraw(void) {
	hbb_send(0x50FE8C15u);
	if (!s_gdb.count)
		return;
	const GdPickable* pk = &s_gdb.pick[s_gdb.cur];
	if (!pk->lang) {
		char suffix[32] = "";
		if (gdb_cur_installed(pk)) {
			const char* t = g_langOk ? langbin_lookup(&g_lang, 0xED56BE1Fu) : NULL;
			snprintf(suffix, sizeof suffix, " (%s)", t ? t : "");
		}
		fe_printf(GDZ_HEADING, "%s%s", pk->name ? pk->name : "", suffix);
	} else
		fe_set_language_at(fe_find_object(GDZ_HEADING), pk->lang);
	fe_set_visible(GDB_COLOR, pk->pair != NULL);
	fe_set_visible(GDB_BUTTON, pk->pair != NULL);
	if (pk->pair)
		fe_set_language_at(fe_find_object(GDB_COLOR), pk->pair->black ? 0xA39F11F8u : 0x3CC939B4u);
}

static void gdb_accept(void) {
	if (!s_gdb.count)
		return;
	const GdPickable* pk = &s_gdb.pick[s_gdb.cur];
	if (pk->id == cp_hash("NONE")) { // REMOVE_DECAL_PICKABLE r13-0x5770
		const DialogConfig cfg = { GDB_MSG_REMOVE, 0x639u, GDB_MSG_REMOVE, 0x541389E5u, 0, 0, DLG_BUTTON1 };
		dialog_open("GenericDialog.fng", &cfg, NULL);
		ulog("GarageDecalsBrand: remove? (zone %d, slot %d)", s_decalZone, s_decalSlot);
		return;
	}
	if (gdb_cur_installed(pk)) {
		ulog("GarageDecalsBrand: %s already installed -- GenericOKDialog.fng", pk->name ? pk->name : "?");
		ok_dialog_open(0x368294C0u, 0x639u, 0, 0, NULL);
		return;
	}
	s_decalBrand = pk->id;
	const DialogConfig cfg = { 0x76D94941u, 0x639u, GDB_MSG_INSTALL, 0x541389E5u, 0, 0, DLG_BUTTON1 };
	dialog_open("GenericDialog.fng", &cfg, NULL);
	ulog("GarageDecalsBrand: install %s?", cp_name(pair_part(pk->pair)));
}

static void gdb_message(u32 msg) {
	switch (msg) {
	case GS_MSG_LEFT:
	case GS_MSG_RIGHT:
		if (gd_scroll(&s_gdb, msg, gdb_redraw)) {
			s_gdbx.scrolled = true;
			s_decalBrandTicks = 0;
			ulog("GarageDecalsBrand: %s", s_gdb.pick[s_gdb.cur].name ? s_gdb.pick[s_gdb.cur].name : "remove");
		}
		break;
	case GS_MSG_ACCEPT:
		gdb_accept();
		break;
	case GS_MSG_BACK:
		gd_move_back(&s_gdb);
		break;
	case GDB_MSG_INSTALL:
		if (s_gdb.count) {
			decalize(s_gdb.pick[s_gdb.cur].pair, true);
			ulog("GarageDecalsBrand: installed %s (zone %d, slot 0x%x)", cp_name(pair_part(s_gdb.pick[s_gdb.cur].pair)),
			     s_decalZone, decal_zone_setup(s_decalZone) ? decal_zone_setup(s_decalZone)->firstDecal + s_decalSlot : 0);
		}
		s_gdbx.back = true;
		s_gdbx.installed = true;
		break;
	case GDB_MSG_REMOVE:
		s_gdbx.back = true;
		s_gdbx.undecalize = true;
		break;
	case GS_MSG_BUTTON1: { // 0xC519BFC0: the other colour, previewed
		DecalColorPair* pr = s_gdb.count ? s_gdb.pick[s_gdb.cur].pair : NULL;
		if (!pr)
			break;
		pr->black = !pr->black;
		decalize(pr, false);
		ulog("GarageDecalsBrand: %s", cp_name(pair_part(pr)));
		break;
	}
	case GDB_MSG_CLEAR:
		for (int k = 0; k < 6; k++)
			gmgr_install_part(k_decalsToRemoveFirstSlot + k, NULL);
		break;
	case 0xC98356BAu: // the tick
		ts_update(&s_gdb.ts, decal_tick_dt(&s_gdb.last));
		miniworld_update_for_autorotate2();
		gdb_redraw();
		if (s_gdbx.back)
			gd_move_back(&s_gdb);
		s_decalBrandTicks++;
		if (s_gdbx.scrolled && s_decalBrandTicks >= 16 && !s_gdb.done) {
			const DecalColorPair* pr = s_gdb.count ? s_gdb.pick[s_gdb.cur].pair : NULL;
			if (pr)
				decalize(pr, false);
			else
				undecalize(false);
			s_gdbx.scrolled = false;
			s_decalBrandTicks = 0;
		}
		break;
	default:
		break;
	}
}

// GarageDecalsBrand on MU_GarageDecals_Brand.fng: the remove, then each decal brand the car's maker
// or the profile owns, its decal previewed on the car.
static bool run_decals_brand(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	if (!load_screen("MU_GarageDecals_Brand.fng"))
		return true;
	memset(&s_gdb, 0, sizeof s_gdb);
	memset(&s_gdbx, 0, sizeof s_gdbx);
	ts_init(&s_gdb.ts, "master_thumb", "thumb");
	int zoneSlot, firstDecal;
	u32 h1, h2;
	build_decal_zone_hash(&zoneSlot, &firstDecal, &h1, &h2);
	s_gdbx.installed = gmgr_installed_part(zoneSlot) && gmgr_installed_part(firstDecal + s_decalSlot);
	hbb_push();
	hbb_send(HBB_MSG_CUSTOMIZE_COLOR);
	const u8* info = decal_car_info();
	const u32 maker = info ? cp_hash((const char*)info + 0xc0) : 0; // CarTypeInfo::GetManufacturerName
	gd_add(&s_gdb, (GdPickable){ .id = cp_hash("NONE"), .lang = GDB_MSG_REMOVE }, cp_hash("GENERIC_REMOVE"));
	build_decal_list();
	const bool ef64 = profile_ef64();
	int shown = 0;
	for (int k = 0; k < s_gdbx.nPairs; k++) {
		DecalColorPair* pr = &s_gdbx.pair[k];
		const bool owned = pr->brand == maker || ef64 || brand_owned(pr->brand); // + IsOwnedBrand
		if (!owned && !k_decalUseAllBrands)
			continue;
		gd_add(&s_gdb, (GdPickable){ .id = pr->brand, .name = pr->blackPart ? cp_name(pr->blackPart) : NULL, .pair = pr },
		       brand_texture(pr->brand));
		shown++;
	}
	gd_snap(&s_gdb, s_decalBrand);
	gdb_redraw();
	if (s_gdb.count)
		decalize(s_gdb.pick[s_gdb.cur].pair, false);
	ulog("GarageDecalsBrand: zone %d, layout %d, slot %d (0x%x), %d decal brands, %d shown (maker %s), %s",
	     s_decalZone, s_decalLayout, s_decalSlot, firstDecal + s_decalSlot, s_gdbx.nPairs, shown,
	     info ? (const char*)info + 0xc0 : "-", s_gdb.count ? (s_gdb.pick[s_gdb.cur].name ? s_gdb.pick[s_gdb.cur].name : "remove") : "-");
	const bool alive = parts_screen_loop(top, bot, gdb_message, &s_gdb.done);
	// The dtor: the slot's decal removed after the remove dialog, then SyncActualToEditing (the
	// previews dropped).
	if (s_gdbx.undecalize) {
		undecalize(true);
		ulog("GarageDecalsBrand: decal removed (zone %d, slot %d)", s_decalZone, s_decalSlot);
	}
	gmgr_sync_actual_to_editing();
	*to = s_gdb.to;
	if (s_gdb.done)
		ulog("GarageDecalsBrand: -> %s", s_gdb.to ? s_gdb.to : "(none)");
	return alive;
}

// ---- The vinyl screens (TASKS.md #70) ---------------------------------------------------------
// GC Speed.elf. GarageNewVinylScreen (MU_GarageVinylLayerV2.fng): ctor 0x800f07fc,
// HandleLayerSelect 0x800f0888, RefreshSelectedLayer 0x800f08e8, RefreshHeader 0x800f09e8,
// RefreshVinylIcons 0x800f0a70, NotificationMessage 0x800f0b1c. GarageVinylTypeScreen
// (MU_GarageVinylType.fng): ctor 0x800f1b20, RedrawHeading 0x800f1fb0, OptionChosen 0x800f2060,
// NotificationMessage 0x800f2360. GarageVinylGroupScreen (MU_GarageVinylGroup.fng): ctor
// 0x800f2630, RedrawHeading 0x800f2fb4, OptionChosen 0x800f3064, NotificationMessage 0x800f3080.
// GarageVinylBrowserScreen (MU_GarageVinylBrowser.fng): ctor 0x800f31a8, dtor 0x800f38c4,
// RedrawHeading 0x800f3b08, OptionChosen 0x800f3cac, NotificationMessage 0x800f3f28. Helpers:
// ComputeVinylIconHash 0x800f0230, IsCompatibleBodyVinyl 0x800f0308, IsHiddenUnique 0x800f0444,
// IsSamanthaUnique 0x800f0610, FilterVinylPart 0x800f0734, GetDefaultVinylColors 0x800e90a4,
// IsAnySingleVinylFromGroupUnlocked 0x800f12c0, IsVinylGroupUnlocked 0x800f158c,
// IsVinylGroupUnlocked_AnyLevel 0x800f1830, IsVinylUnlocked 0x800f3db4; UnlockTeller's
// AreAny*Unlocked 0x801b9160.., IsVinylNewlyUnlockedByGroup 0x801b99b8. The type, group and
// browser screens are SideScrollScreens (AddPickable, StartPickables, the base's accept: with a
// package PushScreen(this) and switch; back: PopScreen), drawn with the decal screens' GdScreen.

static int s_vinylOp;                // CurrentVinylOperation r13-0x7318 (0x803c13a8): 3 colouring
static int s_vinylGroup;             // CurrentVinylGroup r13-0x7310 (eVinylGroups)
static const CarPart* s_vinylChosen; // CurrentlyChosenVinylPart r13-0x730c
static int s_vinylSlot = 0x1f;       // CurrentVinylLayer r13-0x7308: the layer's CAR_PART_ID (.sdata 0x1f)
static int s_vinylLayer;             // r13-0x7304: the layer selected, 0..3
static int s_vinylType;              // CurrentVinylType r13-0x7300 (eVinylTypes)
// CurrentVinylBrand (r13-0x7314) is never set by the game, so FilterVinylPart's brand match
// (0x13f365) never applies and is left out.

#define VL_MSG_REPLACE   0x4F022D6Cu // the layer's dialog: replace the vinyl
#define VL_MSG_REMOVE    0x7B8DD23Eu // remove it
#define VL_MSG_SWAP_NEXT 0x5073EF13u // L: swap with the layer after (CAR_PART_ID + 1)
#define VL_MSG_SWAP_PREV 0xD9FEEC59u // R: swap with the layer before
#define VT_MSG_CLEAR     0x423AF469u // the type screen's dialog: every layer's vinyl off
#define VT_MSG_STOCK_HOOD 0x780885F9u // its hood dialog: the stock hood on
#define VB_MSG_INSTALL   0x5EB8A6C7u
#define VB_MSG_BUY       0xC2ECDAEBu
#define VS_HEADING       0xC967097Du // the side-scroll screens' heading string
#define VS_LOCKED        0xA8A3681Au // LockedIcon
#define VB_PRICE_G       0x7C5A7469u // PartsPriceGroup
#define VB_PRICE         0x082D80BCu // PartsPrice

// The layer index's CAR_PART_ID (VINYL_LAYER_1 is the top one, 0x22) and its colours' first.
static int vinyl_slot_of_layer(int layer) {
	static const int k[4] = { 0x22, 0x21, 0x20, 0x1f };
	return layer >= 0 && layer < 4 ? k[layer] : s_vinylSlot;
}

static int vinyl_colour_slot(int slot) {
	switch (slot) {
	case 0x1f: return 0x2a;
	case 0x20: return 0x2e;
	case 0x21: return 0x32;
	case 0x22: return 0x36;
	default: return 0;
	}
}

// ComputeVinylIconHash: the group's icon (VINYL_ICON_HASHES 0x8033f6a8, filled by the static init
// 0x800f4fa8), else VINYL_LAYER_<layer>.
static u32 vinyl_icon_hash(const CarPart* p, int layer) {
	static const char* const k_icons[19] = { "VINYL_GROUP_TEAR", "VINYL_GROUP_TEAR_HOOD",
		"VINYL_GROUP_STRIPES", "VINYL_GROUP_STRIPES_HOOD", "VINYL_GROUP_SPLASH", "VINYL_GROUP_MODERN",
		"VINYL_GROUP_MODERN_HOOD", "VINYL_GROUP_FLAMES", "VINYL_GROUP_FLAMES_HOOD", "VINYL_GROUP_LIGHTNING",
		"VINYL_GROUP_LIGHTNING_HOOD", "VINYL_GROUP_FLAGS", "VINYL_GROUP_TRIBAL", "VINYL_GROUP_TRIBAL_HOOD",
		"VINYL_GROUP_WILD", "VINYL_GROUP_UNIQUES", "VINYL_GROUP_AEM", "VINYL_GROUP_BODY_VINYL",
		"VINYL_GROUP_MANUFACTURAR_LOGO" };
	u32 h = cp_hash("CAR_THUMB");
	if (layer >= 1 && layer <= 4) {
		char b[16];
		snprintf(b, sizeof b, "VINYL_LAYER_%d", layer);
		h = cp_hash(b);
	}
	if (p && p->group < 0x13)
		h = cp_hash(k_icons[p->group]);
	return h;
}

static bool vinyl_name_in(const CarPart* p, const char* const* names, int n) {
	for (int k = 0; k < n; k++)
		if (p->hash == cp_hash(names[k]))
			return true;
	return false;
}

static bool vinyl_hidden_unique(const CarPart* p) {
	static const char* const k[17] = { "SAMANTHA", "EDDIE", "JUNKMAN", "MELISSA", "DDAY", "CUSTOM33",
		"CUSTOM34", "CUSTOM30", "CUSTOM31", "CUSTOM32", "CUSTOM35", "CUSTOM11", "CUSTOM24", "CUSTOM27",
		"CUSTOM28", "CUSTOM29", "CUSTOM37" };
	return vinyl_name_in(p, k, 17);
}

static bool vinyl_samantha_unique(const CarPart* p) {
	static const char* const k[10] = { "CUSTOM1", "CUSTOM3", "CUSTOM4", "CUSTOM8", "CUSTOM12", "CUSTOM13",
		"CUSTOM15", "CUSTOM16", "CUSTOM18", "CUSTOM19" };
	return vinyl_name_in(p, k, 10);
}

static const char* vinyl_car_name(void) {
	const u8* info = decal_car_info();
	return info ? (const char*)info : NULL;
}

// IsCompatibleBodyVinyl (1..5, 0 none) and the style reward ALLCARS_BODY_<n> that unlocks it.
static bool vinyl_body_unlocked(const CarPart* p) {
	const int n = unl_compatible_body_vinyl(p, vinyl_car_name());
	if (n < 1 || n > 5)
		return false;
	char reward[16];
	snprintf(reward, sizeof reward, "ALLCARS_BODY_%d", n);
	return unl_style_reward_unlocked(g_userProfile.state, 2, cp_hash(reward), NULL);
}

static bool vinyl_owned(const CarPart* p) {
	return unl_is_owned_part(g_userProfile.state + UP_S_CAREER, p);
}

// IsVinylGroupUnlocked(group, level, false) at any level 1..3.
static bool vinyl_group_unlocked_any(int group) {
	for (int l = 1; l <= 3; l++)
		if (unl_vinyl_group_unlocked(g_userProfile.state, group, l))
			return true;
	return false;
}

// IsAnySingleVinylFromGroupUnlocked(group, false): uniques / manufacturer logos by their style
// reward or ownership, body vinyls by ALLCARS_BODY_<n>; any other group by the group's reward at
// a level some vinyl has.
static bool vinyl_any_single_unlocked(int group) {
	for (const CarPart* p = cp_get_part(0, 0x1f, 0, NULL, CP_ANY_LEVEL); p; p = cp_get_part(0, 0x1f, 0, p, CP_ANY_LEVEL)) {
		if (group == 0xf || group == 0x10) {
			if (p->group == group &&
			    (unl_style_reward_unlocked(g_userProfile.state, 2, p->hash, NULL) || vinyl_owned(p)))
				return true;
		} else if (group == 0x11) {
			if (p->group == 0x11 && vinyl_body_unlocked(p))
				return true;
		} else if (unl_vinyl_group_unlocked(g_userProfile.state, group, p->level))
			return true;
	}
	return false;
}

// IsVinylUnlocked: by the vinyl's group (its level), its own reward / ownership (uniques and
// logos), or the body vinyl's reward.
static bool vinyl_unlocked(const CarPart* p) {
	if (!p)
		return false;
	if (p->group == 0xf || p->group == 0x10)
		return unl_style_reward_unlocked(g_userProfile.state, 2, p->hash, NULL) || vinyl_owned(p);
	if (p->group == 0x11)
		return vinyl_body_unlocked(p);
	return unl_vinyl_group_unlocked(g_userProfile.state, p->group, p->level);
}

// UnlockTeller (career +0x1388): AreAnyVinylsFromTypeNewlyUnlocked and IsVinylNewlyUnlockedByGroup.
static u32 teller_word(int off) {
	return rd32le(g_userProfile.state + UP_S_CAREER + 0x1388 + off);
}

static bool vinyl_type_newly(int type) {
	switch (type) {
	case 0: return (teller_word(8) & 0x77C7E38Fu) || (teller_word(0xc) & 0xFFFFFC7Fu);
	case 1: return (teller_word(8) & 0x88381C70u) || (teller_word(0xc) & 0x380u);
	case 2: return (teller_word(0x14) & 0x3FFFFFFFu) != 0;
	case 3: return (teller_word(0x10) & 0x3Eu) != 0;
	case 4: return (teller_word(0x18) & 0xFFFFFEu) || (teller_word(0x14) & 0xC0000000u);
	default: return false;
	}
}

static bool vinyl_group_newly(int group, int level) {
	if (group == 10 && level == 3)
		return false;
	const int bit = group < 0xb ? level + group * 3 : level + (group - 0xb) * 3;
	return bit < 32 && (teller_word(group < 0xb ? 8 : 0xc) & (1u << bit)) != 0;
}

static bool vinyl_group_any_newly(int group) {
	return vinyl_group_newly(group, 1) || vinyl_group_newly(group, 2) || vinyl_group_newly(group, 3);
}

// GetDefaultVinylColors: VINYL_L1_COLOR02 / 01 / 03 / 04 (slot 0x1e) in the layer's four colours.
static void vinyl_default_colours(const CarPart* c[4]) {
	static const char* const k[4] = { "VINYL_L1_COLOR02", "VINYL_L1_COLOR01", "VINYL_L1_COLOR03", "VINYL_L1_COLOR04" };
	c[0] = c[1] = c[2] = c[3] = NULL;
	for (const CarPart* p = cp_get_part(0, 0x1e, 0, NULL, CP_ANY_LEVEL); p; p = cp_get_part(0, 0x1e, 0, p, CP_ANY_LEVEL))
		for (int i = 0; i < 4; i++)
			if (p->hash == cp_hash(k[i]))
				c[i] = p;
}

// The side-scroll screens' pickables: GdPickable with the lock and the next package.
typedef struct {
	u32 id;           // +0x08 (the type / group number, or the vinyl part)
	u32 lang;         // +0x0c
	const char* pkg;  // +0x10
	bool locked;      // +0x14
	bool newly;       // +0x18
	const CarPart* part;
} VsPickable;

#define VS_MAX GD_MAX
static GdScreen s_vs;            // the screen on now (only one runs at a time)
static VsPickable s_vsPick[VS_MAX];

// SideScrollScreen::AddPickable: the node with its texture (GENERICPLACEHOLDER when the packs have
// none).
static void vs_add(u32 tex, u32 lang, u32 id, const char* pkg, bool newly, bool locked, const CarPart* part) {
	if (s_vs.count >= VS_MAX)
		return;
	s_vsPick[s_vs.count] = (VsPickable){ id, lang, pkg, locked, newly, part };
	const u32 t = find_image(tex).tex ? tex : cp_hash("GENERICPLACEHOLDER");
	gd_add(&s_vs, (GdPickable){ .id = id, .lang = lang, .newly = newly }, t);
}

static VsPickable* vs_cur(void) {
	return s_vs.count ? &s_vsPick[s_vs.cur] : NULL;
}

// RedrawHeading of the type and group screens: the pickable's language, LockedIcon, newly.
static void vs_redraw_simple(void) {
	const VsPickable* pk = vs_cur();
	if (!pk)
		return;
	fe_set_language_at(fe_find_object(VS_HEADING), pk->lang);
	fe_set_visible(VS_LOCKED, pk->locked);
	gmgr_set_newly_unlocked(pk->newly && g_browserMode == 1);
}

static void vsc_init(void) {
	memset(&s_vs, 0, sizeof s_vs);
	memset(s_vsPick, 0, sizeof s_vsPick);
	ts_init(&s_vs.ts, "master_thumb", "thumb");
}

// SideScrollScreen's accept: with OptionChosen true and a package, PushScreen(this) and switch.
static void vs_accept_base(bool chosen, const char* self) {
	const VsPickable* pk = vs_cur();
	if (!chosen || !pk || !pk->pkg)
		return;
	gmgr_push_screen(self);
	gd_switch(&s_vs, pk->pkg);
}

// ---- GarageNewVinylScreen

#define VL_MARKER   0x9154922Eu // the selected layer's frame
#define VL_LAYER_0  0x9F9AB040u // the four layers' places (+1, +2, +3)
#define VL_HEADER   0x216AE52Du

static struct {
	int thumb[4];  // +0x3c VINYL_THUMB_1..4
	bool done;
	const char* to;
} s_vl;

static void vl_refresh(void) {
	// RefreshSelectedLayer: the frame to the layer's x (its y and z kept).
	const int m = fe_find_object(VL_MARKER), l = fe_find_object(VL_LAYER_0 + (u32)s_vinylLayer);
	if (m >= 0 && l >= 0)
		g_fes.obj[m].data[FES_POS] = g_fes.obj[l].data[FES_POS];
	// RefreshHeader
	static const u32 k_head[4] = { 0x109372FFu, 0x27B8F0DEu, 0x27B8F0DFu, 0xF76D07A1u };
	fe_set_language_at(fe_find_object(VL_HEADER), k_head[s_vinylLayer & 3]);
	// RefreshVinylIcons: each layer's previewed vinyl's icon.
	for (int k = 0; k < 4; k++)
		if (s_vl.thumb[k] >= 0)
			g_texSet[s_vl.thumb[k]] = vinyl_icon_hash(gmgr_previewing_part(vinyl_slot_of_layer(k)), k + 1);
}

static void vl_switch(const char* pkg) {
	if (s_vl.done)
		return;
	s_vl.to = pkg;
	s_vl.done = true;
}

// L / R: this layer's vinyl and colours swap with the next / previous one's (wrapping), when
// either has a vinyl.
static void vl_swap(u32 msg) {
	const int slot = vinyl_slot_of_layer(s_vinylLayer), col = vinyl_colour_slot(slot);
	int other = msg == VL_MSG_SWAP_NEXT ? slot + 1 : slot - 1;
	int ocol = msg == VL_MSG_SWAP_NEXT ? col + 4 : col - 4;
	if (other < 0x1f)
		other = 0x22;
	if (other > 0x22)
		other = 0x1f;
	if (ocol < 0x2a)
		ocol = 0x36;
	if (ocol > 0x36)
		ocol = 0x2a;
	const CarPart* a = gmgr_installed_part(slot);
	const CarPart* b = gmgr_installed_part(other);
	if (!a && !b)
		return;
	const CarPart* ca[4];
	const CarPart* cb[4];
	for (int k = 0; k < 4; k++) {
		ca[k] = gmgr_installed_part(col + k);
		cb[k] = gmgr_installed_part(ocol + k);
	}
	for (int k = 0; k < 4; k++)
		gmgr_install_part(ocol + k, ca[k]);
	gmgr_install_part(other, a);
	for (int k = 0; k < 4; k++)
		gmgr_install_part(col + k, cb[k]);
	gmgr_install_part(slot, b);
	ulog("GarageNewVinylScreen: layer 0x%x (%s) swapped with 0x%x (%s)", slot, a ? cp_name(a) : "none", other,
	     b ? cp_name(b) : "none");
}

static void vl_message(u32 msg) {
	switch (msg) {
	case GS_MSG_LEFT: // HandleLayerSelect(true): the layer before, clamped
	case GS_MSG_RIGHT:
		s_vinylLayer += msg == GS_MSG_LEFT ? -1 : 1;
		if (s_vinylLayer < 0)
			s_vinylLayer = 0;
		if (s_vinylLayer > 3)
			s_vinylLayer = 3;
		vl_refresh();
		ulog("GarageNewVinylScreen: layer %d", s_vinylLayer + 1);
		break;
	case GS_MSG_ACCEPT:
		s_vinylSlot = vinyl_slot_of_layer(s_vinylLayer);
		if (!gmgr_installed_part(s_vinylSlot)) {
			s_vinylOp = 0;
			gmgr_push_screen("MU_GarageVinylLayerV2.fng");
			vl_switch("MU_GarageVinylType.fng");
		} else {
			const DialogConfig cfg = { 0x897DC3D1u, 0x62AC06DBu, VL_MSG_REPLACE, 0x7758F62Du, VL_MSG_REMOVE, 0, DLG_BUTTON1 };
			dialog_open("GenericDialog.fng", &cfg, NULL);
			ulog("GarageNewVinylScreen: layer 0x%x has %s -- replace or remove?", s_vinylSlot,
			     cp_name(gmgr_installed_part(s_vinylSlot)));
		}
		break;
	case VL_MSG_REPLACE:
		s_vinylOp = 0;
		gmgr_push_screen("MU_GarageVinylLayerV2.fng");
		vl_switch("MU_GarageVinylType.fng");
		break;
	case VL_MSG_REMOVE: {
		const int col = vinyl_colour_slot(s_vinylSlot);
		gmgr_install_part(s_vinylSlot, NULL);
		for (int k = 0; k < 4; k++)
			gmgr_install_part(col + k, NULL);
		ulog("GarageNewVinylScreen: layer 0x%x removed", s_vinylSlot);
		break;
	}
	case GS_MSG_BUTTON1: { // X: colour the layer's vinyl (one with NUMREMAPCOLOURS)
		s_vinylSlot = vinyl_slot_of_layer(s_vinylLayer);
		s_vinylOp = 3;
		const CarPart* p = gmgr_installed_part(s_vinylSlot);
		if (p && (s32)cp_attr(p, cp_hash("NUMREMAPCOLOURS"), 0) > 0) {
			s_vinylChosen = p;
			fesound_trigger(0x28);
			ulog("GarageNewVinylScreen: colour %s (%lu colours)", cp_name(p),
			     (unsigned long)cp_attr(p, cp_hash("NUMREMAPCOLOURS"), 0));
			gmgr_push_screen("MU_GarageVinylLayerV2.fng");
			vl_switch(k_colorPickerPkg); // the GameCube's ColorPicker.fng; the PC's own package
		} else
			fesound_trigger(7);
		break;
	}
	case VL_MSG_SWAP_NEXT:
	case VL_MSG_SWAP_PREV:
		vl_swap(msg);
		break;
	case GS_MSG_BACK:
		hbb_set_all_visible(true);
		gmgr_pop_all_named("MU_GarageVinylType.fng");
		gmgr_pop_all_named("MU_GarageVinylGroup.fng");
		gmgr_pop_all_named("MU_GarageVinylBrowser.fng");
		gmgr_pop_all_named("MU_GarageVinylLayerV2.fng");
		gmgr_pop_all_named("ColorPicker.fng");
		vl_switch("MU_GaragePartsChooseVisual.fng");
		break;
	case 0xC98356BAu:
		vl_refresh();
		break;
	default:
		break;
	}
}

static bool run_vinyl_layer(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	if (!load_screen("MU_GarageVinylLayerV2.fng"))
		return true;
	memset(&s_vl, 0, sizeof s_vl);
	hbb_push();
	hbb_set_all_visible(false);
	for (int k = 0; k < 4; k++) {
		char b[16];
		snprintf(b, sizeof b, "VINYL_THUMB_%d", k + 1);
		s_vl.thumb[k] = fe_find_object(fe_hash_upper(b));
	}
	vl_refresh();
	ulog("GarageNewVinylScreen: layer %d; layers %s / %s / %s / %s", s_vinylLayer + 1,
	     gmgr_installed_part(0x22) ? cp_name(gmgr_installed_part(0x22)) : "-",
	     gmgr_installed_part(0x21) ? cp_name(gmgr_installed_part(0x21)) : "-",
	     gmgr_installed_part(0x20) ? cp_name(gmgr_installed_part(0x20)) : "-",
	     gmgr_installed_part(0x1f) ? cp_name(gmgr_installed_part(0x1f)) : "-");
	const bool alive = parts_screen_loop(top, bot, vl_message, &s_vl.done);
	*to = s_vl.to;
	if (s_vl.done)
		ulog("GarageNewVinylScreen: -> %s", s_vl.to ? s_vl.to : "(none)");
	return alive;
}

// ---- GarageVinylTypeScreen

static bool vt_any_layer(void) {
	return gmgr_installed_part(0x1f) || gmgr_installed_part(0x20) || gmgr_installed_part(0x21) ||
	       gmgr_installed_part(0x22);
}

static bool vt_any_unique_layer(void) {
	for (int s = 0x1f; s <= 0x22; s++) {
		const CarPart* p = gmgr_installed_part(s);
		if (p && p->group == 0xf)
			return true;
	}
	return false;
}

// OptionChosen: the type remembered; a locked one goes nowhere; the hood type asks first to put
// the stock hood back, uniques to clear the other layers, the others to clear a unique.
static bool vt_option_chosen(void) {
	const VsPickable* pk = vs_cur();
	if (!pk)
		return false;
	s_vinylType = (int)pk->id;
	if (pk->locked)
		return false;
	if (s_vinylType == 1) {
		const CarPart* hood = gmgr_installed_part(8);
		if (hood && cp_hash(cp_name(hood)) != cp_hash("STOCK")) {
			const DialogConfig cfg = { VT_MSG_STOCK_HOOD, 0xF770u, VT_MSG_STOCK_HOOD, 0x61Cu, 0, 0, DLG_BUTTON1 };
			dialog_open("GenericDialog.fng", &cfg, NULL);
			ulog("GarageVinylType: hood %s is not stock -- asks to put the stock one back", cp_name(hood));
			return false;
		}
	}
	if (s_vinylType == 3)
		s_vinylGroup = 0x11;
	else if (s_vinylType == 4)
		s_vinylGroup = 0xf;
	else if (s_vinylType == 2)
		s_vinylGroup = 0x10;
	if (s_vinylType == 4) {
		if (!vt_any_layer())
			return true;
		const DialogConfig cfg = { 0xAE3397D2u, 0x639u, VT_MSG_CLEAR, 0x541389E5u, 0, 0, DLG_BUTTON1 };
		dialog_open("GenericDialog.fng", &cfg, NULL);
		ulog("GarageVinylType: a unique needs the layers cleared -- asks");
		return false;
	}
	if (!vt_any_unique_layer())
		return true;
	const DialogConfig cfg = { 0x36DD79F4u, 0x639u, VT_MSG_CLEAR, 0x541389E5u, 0, 0, DLG_BUTTON1 };
	dialog_open("GenericDialog.fng", &cfg, NULL);
	ulog("GarageVinylType: a unique is on -- asks to clear it");
	return false;
}

static void vt_message(u32 msg) {
	// Every message: VT_MSG_CLEAR / the stock hood; the screen list left ending in the layer
	// screen (PopAllScreensOfCertainName of the group, layer and browser; PushScreen of the layer).
	if (msg == VT_MSG_CLEAR) {
		for (int s = 0x1f; s <= 0x22; s++)
			gmgr_install_part(s, NULL);
		ulog("GarageVinylType: layers cleared");
	}
	if (msg == VT_MSG_STOCK_HOOD) {
		const u8* info = decal_car_info();
		const u32 car = info ? cp_hash((const char*)info) : 0;
		const CarPart* p = cp_get_part(car, 8, 0, NULL, CP_ANY_LEVEL);
		while (p && strcmp(cp_name(p), "STOCK") != 0)
			p = cp_get_part(car, 8, 0, p, CP_ANY_LEVEL);
		if (p)
			gmgr_install_part(8, p);
		ulog("GarageVinylType: the stock hood installed (%s)", p ? cp_name(p) : "none found");
	}
	gmgr_pop_all_named("MU_GarageVinylGroup.fng");
	gmgr_pop_all_named("MU_GarageVinylLayerV2.fng");
	gmgr_pop_all_named("MU_GarageVinylBrowser.fng");
	gmgr_push_screen("MU_GarageVinylLayerV2.fng");
	switch (msg) {
	case GS_MSG_LEFT:
	case GS_MSG_RIGHT:
		if (gd_scroll(&s_vs, msg, vs_redraw_simple))
			ulog("GarageVinylType: type %lu", (unsigned long)vs_cur()->id);
		break;
	case GS_MSG_ACCEPT: {
		const bool chosen = vt_option_chosen();
		if (chosen)
			ulog("GarageVinylType: type %d, group %d -> %s", s_vinylType, s_vinylGroup, vs_cur()->pkg);
		vs_accept_base(chosen, "MU_GarageVinylType.fng");
		break;
	}
	case GS_MSG_BACK:
		gd_move_back(&s_vs);
		break;
	case 0xC98356BAu:
		ts_update(&s_vs.ts, decal_tick_dt(&s_vs.last));
		break;
	default:
		break;
	}
}

static bool run_vinyl_type(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	if (!load_screen("MU_GarageVinylType.fng"))
		return true;
	vsc_init();
	hbb_push();
	hbb_set_all_visible(true);
	hbb_send(0x50FE8C15u);
	static const struct { const char* tex; u32 lang; const char* pkg; int single; } k[5] = {
		{ "VINYL_GROUP_MANUFACTURAR_NAME", 0x0FE10F96u, "MU_GarageVinylGroup.fng", -1 },
		{ "VINYL_GROUP_MANUFACTURAR_HOOD_LOGO", 0x0FDB225Bu, "MU_GarageVinylGroup.fng", -1 },
		{ "VINYL_GROUP_MANUFACTURAR_LOGO", 0xD3F477DEu, "MU_GarageVinylBrowser.fng", 0x10 },
		{ "VINYL_GROUP_BODY_VINYL", 0x0FD7D6BFu, "MU_GarageVinylBrowser.fng", 0x11 },
		{ "VINYL_GROUP_UNIQUES", 0x916B1508u, "MU_GarageVinylBrowser.fng", 0xf },
	};
	static const int k_side[9] = { 0, 4, 2, 5, 7, 9, 0xb, 0xc, 0xe };
	static const int k_hood[6] = { 1, 3, 6, 8, 10, 0xd };
	for (int t = 0; t < 5; t++) {
		bool unlocked;
		if (k[t].single >= 0)
			unlocked = vinyl_any_single_unlocked(k[t].single);
		else {
			unlocked = false;
			const int* g = t == 0 ? k_side : k_hood;
			for (int i = 0; i < (t == 0 ? 9 : 6) && !unlocked; i++)
				unlocked = vinyl_group_unlocked_any(g[i]);
		}
		if (g_browserMode == 1) // the career: every type, the logo / body / unique ones locked
			vs_add(cp_hash(k[t].tex), k[t].lang, (u32)t, k[t].pkg, vinyl_type_newly(t), k[t].single >= 0 && !unlocked, NULL);
		else if (g_browserMode == 2 && unlocked)
			vs_add(cp_hash(k[t].tex), k[t].lang, (u32)t, k[t].pkg, vinyl_type_newly(t), false, NULL);
	}
	gd_snap(&s_vs, (u32)s_vinylType);
	vs_redraw_simple();
	ulog("GarageVinylType: mode %d, %d types, type %lu", g_browserMode, s_vs.count,
	     s_vs.count ? (unsigned long)vs_cur()->id : 0ul);
	const bool alive = parts_screen_loop(top, bot, vt_message, &s_vs.done);
	*to = s_vs.to;
	if (s_vs.done)
		ulog("GarageVinylType: -> %s", s_vs.to ? s_vs.to : "(none)");
	return alive;
}

// ---- GarageVinylGroupScreen

static void vg_message(u32 msg) {
	switch (msg) {
	case GS_MSG_LEFT:
	case GS_MSG_RIGHT:
		if (gd_scroll(&s_vs, msg, vs_redraw_simple))
			ulog("GarageVinylGroup: group %lu", (unsigned long)vs_cur()->id);
		break;
	case GS_MSG_ACCEPT: { // OptionChosen: the group remembered; not when locked
		const VsPickable* pk = vs_cur();
		if (!pk)
			break;
		s_vinylGroup = (int)pk->id;
		if (!pk->locked)
			ulog("GarageVinylGroup: group %d -> %s", s_vinylGroup, pk->pkg);
		vs_accept_base(!pk->locked, "MU_GarageVinylGroup.fng");
		break;
	}
	case GS_MSG_BACK:
		gd_move_back(&s_vs);
		break;
	case 0xC98356BAu:
		ts_update(&s_vs.ts, decal_tick_dt(&s_vs.last));
		vs_redraw_simple();
		break;
	default:
		break;
	}
}

static bool run_vinyl_group(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	if (!load_screen("MU_GarageVinylGroup.fng"))
		return true;
	vsc_init();
	hbb_push();
	hbb_set_all_visible(true);
	hbb_send(0x50FE8C15u);
	typedef struct { int group; const char* tex; u32 lang; } VgEntry;
	static const VgEntry k_hood[5] = {
		{ 1, "VINYL_GROUP_TEAR_HOOD", 0x20693E72u }, { 3, "VINYL_GROUP_STRIPES_HOOD", 0xBC76639Du },
		{ 6, "VINYL_GROUP_MODERN_HOOD", 0x43935E4Bu }, { 8, "VINYL_GROUP_FLAMES_HOOD", 0x38ABC72Bu },
		{ 0xd, "VINYL_GROUP_TRIBAL_HOOD", 0x4BE137A4u },
	};
	static const VgEntry k_side[9] = {
		{ 0, "VINYL_GROUP_TEAR", 0x695654A8u }, { 2, "VINYL_GROUP_STRIPES", 0x17019C53u },
		{ 4, "VINYL_GROUP_SPLASH", 0x16B5CE67u }, { 5, "VINYL_GROUP_MODERN", 0x08A07001u },
		{ 7, "VINYL_GROUP_FLAMES", 0x932768E1u }, { 9, "VINYL_GROUP_LIGHTNING", 0xF2173020u },
		{ 0xb, "VINYL_GROUP_FLAGS", 0x694EC516u }, { 0xc, "VINYL_GROUP_TRIBAL", 0x192D84DAu },
		{ 0xe, "VINYL_GROUP_WILD", 0x69580C2Cu },
	};
	const VgEntry* e = s_vinylType == 1 ? k_hood : s_vinylType == 0 ? k_side : NULL;
	const int n = s_vinylType == 1 ? 5 : s_vinylType == 0 ? 9 : 0;
	for (int i = 0; i < n; i++) {
		const bool unlocked = vinyl_group_unlocked_any(e[i].group);
		const bool newly = vinyl_group_any_newly(e[i].group);
		if (g_browserMode == 1)
			vs_add(cp_hash(e[i].tex), e[i].lang, (u32)e[i].group, "MU_GarageVinylBrowser.fng", newly, !unlocked, NULL);
		else if (g_browserMode == 2 && unlocked)
			vs_add(cp_hash(e[i].tex), e[i].lang, (u32)e[i].group, "MU_GarageVinylBrowser.fng", newly, false, NULL);
	}
	gd_snap(&s_vs, (u32)s_vinylGroup);
	vs_redraw_simple();
	ulog("GarageVinylGroup: mode %d, type %d, %d groups, group %lu", g_browserMode, s_vinylType, s_vs.count,
	     s_vs.count ? (unsigned long)vs_cur()->id : 0ul);
	const bool alive = parts_screen_loop(top, bot, vg_message, &s_vs.done);
	*to = s_vs.to;
	if (s_vs.done)
		ulog("GarageVinylGroup: -> %s", s_vs.to ? s_vs.to : "(none)");
	return alive;
}

// ---- GarageVinylBrowserScreen

static struct {
	const CarPart* saved[4]; // +0x84..+0x90 the layer's colours at the ctor
	bool installed;          // +0x94
	bool toLayer;            // r13-0x72e4: the next tick switches to the layer screen
	bool pending;            // r13-0x72e8: a preview due
	int ticks;               // r13-0x72ec: ticks since the selection changed
} s_vbx;

// FilterVinylPart: no hidden unique; manufacturer logos (0x10), this car's body vinyls (0x11),
// else the chosen group.
static bool vb_filter(const CarPart* p) {
	if (vinyl_hidden_unique(p))
		return false;
	if (s_vinylGroup == 0x10)
		return p->group == 0x10;
	if (s_vinylGroup == 0x11) {
		const int n = unl_compatible_body_vinyl(p, vinyl_car_name());
		return n >= 1 && n <= 5;
	}
	return p->group == s_vinylGroup;
}

static void vb_redraw(void) {
	const VsPickable* pk = vs_cur();
	if (!pk || !pk->part)
		return;
	const CarPart* p = pk->part;
	char suffix[0x20] = "";
	if (gmgr_is_part_installed(s_vinylSlot, p))
		snprintf(suffix, sizeof suffix, " (%s)", lang_text(0xED56BE1Fu));
	fe_printf(VS_HEADING, "%s%s", cp_name(p), suffix);
	hbb_send(gmgr_msg_for_upgrade_level(p->level));
	fe_set_visible(VS_LOCKED, pk->locked);
	if (g_browserMode == 2)
		fe_set_visible(VB_PRICE_G, false);
	else {
		fe_set_visible(VB_PRICE_G, true);
		fe_printf(VB_PRICE, "%d", (int)car_part_cost(p));
	}
	gmgr_set_newly_unlocked(pk->newly && g_browserMode == 1);
}

static void vb_message(u32 msg) {
	const VsPickable* was = vs_cur();
	const CarPart* before = was ? was->part : NULL;
	switch (msg) {
	case GS_MSG_LEFT:
	case GS_MSG_RIGHT:
		if (gd_scroll(&s_vs, msg, vb_redraw))
			ulog("GarageVinylBrowser: %s%s", cp_name(vs_cur()->part), vs_cur()->locked ? " (locked)" : "");
		break;
	case GS_MSG_ACCEPT: { // OptionChosen
		const VsPickable* pk = vs_cur();
		if (!pk)
			break;
		s_vinylChosen = pk->part;
		if (pk->locked && !unl_unlock_everything())
			break;
		if (gmgr_is_part_installed(s_vinylSlot, s_vinylChosen)) {
			ok_dialog_open(0x368294C0u, 0x639u, 0, 0, NULL);
			ulog("GarageVinylBrowser: %s already installed -- GenericOKDialog.fng", cp_name(s_vinylChosen));
		} else {
			const DialogConfig cfg = { 0x76D94941u, 0x639u, VB_MSG_INSTALL, 0x541389E5u, 0, 0, DLG_BUTTON1 };
			dialog_open("GenericDialog.fng", &cfg, NULL);
			ulog("GarageVinylBrowser: install %s?", cp_name(s_vinylChosen));
		}
		break;
	}
	case VB_MSG_INSTALL:
	case VB_MSG_BUY: {
		const CarPart* c[4];
		vinyl_default_colours(c);
		const int col = vinyl_colour_slot(s_vinylSlot);
		for (int k = 0; k < 4; k++)
			gmgr_install_part(col + k, c[k]);
		gmgr_install_part(s_vinylSlot, s_vinylChosen);
		// PORT: BuyPart (VB_MSG_BUY) -- no dialog of this screen sends it.
		s_vbx.toLayer = true;
		s_vbx.installed = true;
		ulog("GarageVinylBrowser: installed %s on layer 0x%x", s_vinylChosen ? cp_name(s_vinylChosen) : "none", s_vinylSlot);
		break;
	}
	case GS_MSG_BACK:
		gd_move_back(&s_vs);
		break;
	case 0xC98356BAu:
		ts_update(&s_vs.ts, decal_tick_dt(&s_vs.last));
		miniworld_update_for_autorotate2();
		s_vbx.ticks++;
		if (s_vbx.toLayer) {
			s_vbx.toLayer = false;
			gd_switch(&s_vs, "MU_GarageVinylLayerV2.fng");
		}
		vb_redraw();
		break;
	default:
		break;
	}
	const VsPickable* now = vs_cur();
	if (now && now->part != before) {
		s_vbx.ticks = 0;
		s_vbx.pending = true;
	}
	if (s_vbx.pending && s_vbx.ticks > 30 && now && !s_vs.done) {
		s_vbx.pending = false;
		gmgr_preview_part(s_vinylSlot, vinyl_unlocked(now->part) ? now->part : NULL);
	}
}

static bool run_vinyl_browser(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	*to = NULL;
	if (!load_screen("MU_GarageVinylBrowser.fng"))
		return true;
	vsc_init();
	memset(&s_vbx, 0, sizeof s_vbx);
	hbb_push();
	hbb_set_all_visible(true);
	hbb_send(0x50FE5DB4u);
	// The layer's colours saved; with none, the default ones on.
	const int col = vinyl_colour_slot(s_vinylSlot);
	for (int k = 0; k < 4; k++)
		s_vbx.saved[k] = col ? gmgr_installed_part(col + k) : NULL;
	if (col && !s_vbx.saved[0]) {
		const CarPart* c[4];
		vinyl_default_colours(c);
		for (int k = 0; k < 4; k++)
			gmgr_install_part(col + k, c[k]);
	}
	const int g = s_vinylGroup;
	const bool hood = g == 1 || g == 3 || g == 6 || g == 8 || g == 10 || g == 0xd;
	miniworld_set_lookat_part(hood ? 8 : 0x1f);
	const int layer = s_vinylSlot == 0x22 ? 1 : s_vinylSlot == 0x21 ? 2 : s_vinylSlot == 0x20 ? 3 : s_vinylSlot == 0x1f ? 4 : -1;
	const CarPart* first = NULL;
	int seen = 0;
	for (const CarPart* p = cp_get_part(0, 0x1f, 0, NULL, CP_ANY_LEVEL); p; p = cp_get_part(0, 0x1f, 0, p, CP_ANY_LEVEL)) {
		if (!first)
			first = p;
		if (!vb_filter(p))
			continue;
		seen++;
		const u32 icon = vinyl_icon_hash(p, layer);
		const u32 id = (u32)(uintptr_t)p;
		if (g == 0xf || g == 0x10) {
			const bool sam = vinyl_samantha_unique(p);
			const bool bought = sam && unl_has_bought_part(g_userProfile.state + UP_S_CAREER, p);
			// IsVinylNewlyUnlockedSingle, or a bought Samantha unique.
			const bool newly = teller_single_vinyl_newly(p->hash) || bought;
			if (sam && !bought)
				continue;
			if ((g_browserMode == 1 || g_browserMode == 2) &&
			    (unl_style_reward_unlocked(g_userProfile.state, 2, p->hash, NULL) || vinyl_owned(p)))
				vs_add(icon, 0, id, NULL, newly, false, p);
		} else if (g == 0x11) {
			const bool locked = !vinyl_body_unlocked(p);
			const bool newly = teller_single_vinyl_newly(p->hash);  // IsVinylNewlyUnlockedSingle
			if (g_browserMode == 1 || (g_browserMode == 2 && !locked))
				vs_add(icon, 0, id, NULL, newly, g_browserMode == 1 && locked, p);
		} else {
			const bool unlocked = unl_vinyl_group_unlocked(g_userProfile.state, p->group, p->level);
			const bool newly = vinyl_group_newly(p->group, p->level);
			if (g_browserMode == 1)
				vs_add(icon, 0, id, NULL, newly, !unlocked, p);
			else if (g_browserMode == 2 && unlocked)
				vs_add(icon, 0, id, NULL, newly, false, p);
		}
	}
	gd_snap(&s_vs, (u32)(uintptr_t)first);
	vb_redraw();
	if (s_vs.count)
		gmgr_preview_part(s_vinylSlot, vs_cur()->locked ? NULL : vs_cur()->part);
	ulog("GarageVinylBrowser: mode %d, type %d, group %d, layer 0x%x: %d vinyls match, %d shown, %s", g_browserMode,
	     s_vinylType, g, s_vinylSlot, seen, s_vs.count, s_vs.count ? cp_name(vs_cur()->part) : "-");
	const bool alive = parts_screen_loop(top, bot, vb_message, &s_vs.done);
	// The dtor: not installed -> the saved colours back (when there were any); SyncActualToEditing.
	if (!s_vbx.installed && col && s_vbx.saved[0])
		for (int k = 0; k < 4; k++)
			gmgr_install_part(col + k, s_vbx.saved[k]);
	gmgr_sync_actual_to_editing();
	*to = s_vs.to;
	if (s_vs.done)
		ulog("GarageVinylBrowser: -> %s", s_vs.to ? s_vs.to : "(none)");
	return alive;
}

// The parts browser from MU_Garage.fng on: each screen runs until it switches package, and the
// next one starts (FEngSwitchPackages). Returns false when the app is closing; *to is the first
// package outside the browser switched to (Customize's, from MU_Garage.fng's MoveBackPackage).
static bool run_parts_browser(C3D_RenderTarget* top, C3D_RenderTarget* bot, const char** to) {
	const char* pkg = "MU_Garage.fng";
	*to = NULL;
	for (;;) {
		const char* next = NULL;
		bool alive;
		if (strcmp(pkg, "MU_Garage.fng") == 0)
			alive = run_garage_screen(top, bot, &next);
		else if (strcmp(pkg, "MU_GaragePartsChooseVisual.fng") == 0)
			alive = run_visual_screen(top, bot, &next);
		else if (strcmp(pkg, "MU_GaragePartsCategoryVisual.fng") == 0)
			alive = run_category_visual(top, bot, &next);
		else if (strcmp(pkg, "MU_GarageAccessoriesCategory.fng") == 0)
			alive = run_accessory_category(top, bot, &next);
		else if (strcmp(pkg, "MU_GaragePaintMod.fng") == 0)
			alive = run_paint_mod(top, bot, &next);
		else if (strcmp(pkg, "PC_ColorPicker.fng") == 0)
			alive = run_color_picker(top, bot, &next);
		else if (strcmp(pkg, "MU_GarageDecals_Zone.fng") == 0)
			alive = run_decals_zone(top, bot, &next);
		else if (strcmp(pkg, "MU_GarageDecals_Size.fng") == 0)
			alive = run_decals_layout(top, bot, &next);
		else if (strcmp(pkg, "MU_GarageDecals_Slot.fng") == 0)
			alive = run_decals_slot(top, bot, &next);
		else if (strcmp(pkg, "MU_GarageDecals_Brand.fng") == 0)
			alive = run_decals_brand(top, bot, &next);
		else if (strcmp(pkg, "MU_GarageVinylLayerV2.fng") == 0)
			alive = run_vinyl_layer(top, bot, &next);
		else if (strcmp(pkg, "MU_GarageVinylType.fng") == 0)
			alive = run_vinyl_type(top, bot, &next);
		else if (strcmp(pkg, "MU_GarageVinylGroup.fng") == 0)
			alive = run_vinyl_group(top, bot, &next);
		else if (strcmp(pkg, "MU_GarageVinylBrowser.fng") == 0)
			alive = run_vinyl_browser(top, bot, &next);
		else if (strcmp(pkg, "MU_GaragePartsBrowser.fng") == 0)
			alive = run_parts_picker(top, bot, &next);
		else if (strcmp(pkg, "MU_GarageRimsBrandBrowser.fng") == 0)
			alive = run_rims_brand(top, bot, &next);
		else if (strcmp(pkg, "MU_GarageRimsStyleBrowser.fng") == 0)
			alive = run_rims_style(top, bot, &next);
		else if (strcmp(pkg, "MU_GarageRimsBrowser.fng") == 0)
			alive = run_rims_sizes(top, bot, &next);
		else if (strcmp(pkg, "MU_GaragePerformanceCategory.fng") == 0)
			alive = run_perf_category(top, bot, &next);
		else if (strcmp(pkg, "MU_GaragePerformanceTuner.fng") == 0)
			alive = run_perf_tuner(top, bot, &next);
		else if (strcmp(pkg, "MU_GaragePerformanceBrand.fng") == 0)
			alive = run_perf_brand(top, bot, &next);
		else if (strcmp(pkg, "MU_PerformanceStats.fng") == 0)
			alive = run_perf_stats(top, bot, &next);
		else if (strcmp(pkg, "MU_GaragePresets.fng") == 0)
			alive = run_presets(top, bot, &next);
		else if (strcmp(pkg, "MU_UG_TradeCareerCar.fng") == 0)
			alive = run_trade_car(top, bot, &next);
		else if (strcmp(pkg, "MU_UG_TradeCarConfirm.fng") == 0)
			alive = run_trade_confirm(top, bot, &next);
		else {
			*to = pkg;
			return true;
		}
		if (!alive)
			return false;
		if (!next)
			return true;
		pkg = next;
	}
}

// ---- MainMenuCarCustomize: the Customize car browser (TASKS.md #93 step D) -------------------
// GC Speed.elf: MainMenuCarCustomize ctor 0x800d4be4, BuildSelectableCarList 0x800d4d24, Redraw
// 0x800d4efc, ScrollCars 0x800d4f80, NotificationMessage 0x800d5074; its strip of car logos is a
// ThumbnailScroller ("car_thumb3", "car_thumb"; ts_*). The car on the top screen changes through CarViewer::SetRideInfo 0x800bf6ec ->
// GarageMainScreen::SetRideInfo 0x800be3a4 -> GarageCarLoader::LoadRideInfo (carloader.c), and
// GarageMainScreen::HandleTick drives the old car off and the new one on (miniworld.c); its
// package, GarageMain.fng (the stats bars and stars), is drawn over the backdrop (gm_*).
// A opens the parts browser (LaunchPartsBrowser, GarageScreen on MU_Garage.fng).

#define CC_CUSTOMIZE  0xA936C3A2u // MU_Main's Customize button
#define CC_SELECT_CAR 0xEE360ED5u // "SelectCar": the brand string, and the screen's current button
#define CC_SECONDARY  0xF80DBCAEu // "SecondaryCarLogo"
#define CC_MSG_LEFT   0x9120409Eu // the pad's left, ScrollCars' "previous"
#define CC_MSG_RIGHT  0xB5971BF1u // the pad's right, "next"
#define CC_MAX_CARS   20          // FEPlayerCarDB's configs (0x14; BuildSelectableCarList's bound)
#define CC_MAX_LIST   36          // and QRCarSelectScreen's 15 sponsor cars and the career car
#define CC_IDLE_MS    300         // CarSelectIdleBeforeLoadSeconds (r13-0x73c8, 0x803c12f8): 0.3

typedef struct {        // SelectableCar (0x734 bytes)
	const u8* info;     // +0x728 its CarTypeInfo (GLOBALB, little-endian)
	float perf;         // +0x72c FECarConfig +0x338
	u32 handle;         // +0x730 FECarConfig +0x344
	const u8* cfg;      // the FECarConfig BuildRide fills +0x08 (the RideInfo) from
} CcCar;

static struct {
	CcCar car[CC_MAX_LIST];   // the screen's +0x3c list, sorted (QR: then the sponsor and career cars)
	int carCount, cur;        // +0x44 the current car
	TScroller ts;             // +0x48 ("car_thumb3", "car_thumb")
	u64 loadAt;               // +0x84: when the car last changed, 0 for no load waiting
	bool back;
	bool parts;               // A: LaunchPartsBrowser
} s_cc;

static s16 cc_rd16(const u8* p) {
	return (s16)(p[0] | p[1] << 8);
}

// SortCarList 0x800d1044: a before b when a's key <= b's; the key is traffic-usage (+0xc54 == 2)
// first, then the unlock rank (+0xc58), then the better performance (+0x72c, compared pairwise),
// then the name (bStrCmp).
static bool cc_sort_le(const CcCar* a, const CcCar* b) {
	u32 ka = (rd32le(a->info + 0xc54) == 2 ? 0x1000000u : 0u) + (u32)(cc_rd16(a->info + 0xc58) * 0x10000);
	u32 kb = (rd32le(b->info + 0xc54) == 2 ? 0x1000000u : 0u) + (u32)(cc_rd16(b->info + 0xc58) * 0x10000);
	if (a->perf > b->perf)
		ka += 0x100;
	else if (a->perf < b->perf)
		kb += 0x100;
	if (strcmp((const char*)a->info, (const char*)b->info) > 0)
		ka += 1;
	return ka <= kb;
}

// IsCarUnlocked(CarTypeInfo*) 0x800d0ecc: unlocked from the start (+0xc58 == 0), by an easter egg
// (EasterEggs::IsCarUnlocked: none in the port), or by the career (FECareerManager::IsCarUnlocked,
// userprofile.c).
static bool cc_car_unlocked(const u8* info) {
	if (cc_rd16(info + 0xc58) == 0)
		return true;
	return career_is_car_unlocked(g_userProfile.state + UP_S_CAREER, rd32le(info + 0xd0));
}

static float cc_rdf(const u8* p) {
	const u32 v = rd32le(p);
	float f;
	memcpy(&f, &v, 4);
	return f;
}

// Redraw 0x800d4efc: the brand (BRAND_NAME_<manufacturer>, a language string) on SelectCar, and
// SECONDARY_LOGO_<car><suffix> on SecondaryCarLogo. GetBuildRegion is 0 on the PC (Speed.exe
// 0x4c2b00 reads 0x734998, which nothing writes), so no regional names (MX5, COUPE, TUSCANI,
// _HONDA).
static void cc_redraw(void) {
	const u8* info = s_cc.car[s_cc.cur].info;
	char b[64];
	snprintf(b, sizeof b, "BRAND_NAME_%s", (const char*)info + 0xc0);
	fe_set_language_at(fe_find_object(CC_SELECT_CAR), cp_hash(b));
	snprintf(b, sizeof b, "SECONDARY_LOGO_%s", (const char*)info);
	const int logo = fe_find_object(CC_SECONDARY);
	if (logo >= 0)
		g_texSet[logo] = cp_hash(b);
}

// CarViewer::SetRideInfo(the car's RideInfo, reason 1): FECarConfig::BuildRide, then the loader.
static void cc_load_car(void) {
	const CcCar* c = &s_cc.car[s_cc.cur];
	CarRide r;
	memset(&r, 0, sizeof r);
	r.type = (int)rd32le(c->info + 0xc50);
	u32 skin, wheel;
	if (!cp_resolve_config(g_globalB, g_globalBLen, c->cfg, 0, r.car, r.ride, &skin, &wheel)) {
		ulog("MainMenuCarCustomize: car type 0x%08lx not in GLOBALB -- no load", (unsigned long)rd32le(c->cfg + 8));
		return;
	}
	carloader_load(&r);
	// GarageMainScreen::SetRideInfo: the loader's newest ride from here on. Its CAR_NAME_ and
	// BLUEPRINT_ (CarName_P1, the blueprint image) and the mode-1 cash line are not in the PC
	// package.
	gm_set_ride(r.ride, c->info, c->cfg + 0x2e0);
}

// BuildSelectableCarList 0x800d4d24. FEPlayerCarDB (the profile's +0x08): its configs at +0x2038,
// 0x348 each, their count at +0x61d8, the current car's handle at +0x0 (GetCurrentCarHandle,
// major mode 2).
// `extras` (QRCarSelectScreen, NULL for MainMenuCarCustomize) adds the cars after the sort.
static void cc_build_list(const char* who, void (*extras)(void)) {
	u8* db = g_userProfile.state + UP_S_CARDB;
	u32 count = rd32le(db + 0x61d8);
	if (count > CC_MAX_CARS)
		count = CC_MAX_CARS;
	s_cc.carCount = 0;
	int locked = 0;
	for (u32 i = 0; i < count; i++) {
		const u8* cfg = db + 0x2038 + i * CP_CONFIG_SIZE;
		const u8* info = cp_car_type_info(g_globalB, g_globalBLen, rd32le(cfg + 8));
		if (!info)
			continue;
		if (!cc_car_unlocked(info)) {
			locked++;
			continue;
		}
		const CcCar c = { info, cc_rdf(cfg + 0x338), rd32le(cfg + 0x344), cfg };
		// bList::Sort with SortCarList, kept stable here.
		int k = s_cc.carCount++;
		while (k > 0 && !cc_sort_le(&s_cc.car[k - 1], &c)) {
			s_cc.car[k] = s_cc.car[k - 1];
			k--;
		}
		s_cc.car[k] = c;
	}
	if (extras)
		extras();
	char order[480];
	int len = 0;
	order[0] = 0;
	for (int k = 0; k < s_cc.carCount; k++) {
		const CcCar* c = &s_cc.car[k];
		const int t = (int)rd32le(c->info + 0xc50);
		const bool pulse = !(t == 0x13 || t == 0x11 || t == 0x12 || t == 0x10);
		const int o = ts_add_node(&s_cc.ts, c->handle, false, pulse);
		char b[64];
		snprintf(b, sizeof b, "CARSELECT_MANUFACTURER_%s", (const char*)c->info + 0xc0);
		if (o >= 0)
			g_texSet[o] = cp_hash(b);
		if (len < (int)sizeof(order) - 20)
			len += snprintf(order + len, sizeof(order) - (size_t)len, " %s", (const char*)c->info);
	}
	ulog("%s: %d cars (%d still locked, of %lu):%s", who, s_cc.carCount, locked, (unsigned long)count, order);
	const u32 handle = rd32le(db);
	s_cc.cur = 0;
	for (int k = 0; k < s_cc.carCount; k++)
		if (s_cc.car[k].handle == handle)
			s_cc.cur = k;
	if (s_cc.carCount) {
		wr32le(db, s_cc.car[s_cc.cur].handle);
		ts_snap(&s_cc.ts, s_cc.car[s_cc.cur].handle);
	}
}

// ScrollCars 0x800d4f80: the previous or next car, no wrap; its sound (TranslateLeftRightIntoSound
// 0x80106148: browser left 8 / right 9, MakeFrontendSound itself, past FilterSoundForBrowser),
// the profile's current car, HackSetCarType (GarageMain.fng's SecondaryCarLogo), the strip,
// Redraw, and the load timer.
static void cc_scroll(u32 msg) {
	const int was = s_cc.cur;
	if (msg == CC_MSG_LEFT && s_cc.cur > 0)
		s_cc.cur--;
	else if (msg == CC_MSG_RIGHT && s_cc.cur + 1 < s_cc.carCount)
		s_cc.cur++;
	if (s_cc.cur == was)
		return;
	fesound_event(msg == CC_MSG_LEFT ? FE_SOUND_BROWSER_LEFT : FE_SOUND_BROWSER_RIGHT);
	wr32le(g_userProfile.state + UP_S_CARDB, s_cc.car[s_cc.cur].handle);
	gm_set_car_type(s_cc.car[s_cc.cur].info);
	ts_set_desired(&s_cc.ts, s_cc.car[s_cc.cur].handle);
	cc_redraw();
	s_cc.loadAt = osGetTime();
	ulog("MainMenuCarCustomize: %s", (const char*)s_cc.car[s_cc.cur].info);
}

// NotificationMessage 0x800d5074.
static void cc_message(u32 msg) {
	if (msg == 0x911AB364u) { // back: FEngSwitchPackages to the main menu
		s_cc.back = true;
	} else if (msg == 0x0C407210u || msg == 0x406415E3u) { // accept
		if (s_cc.loadAt)
			cc_load_car();
		// GetCurrentCustomizableCar(FEPlayerCarDB) 0x800cbd2c: the config whose handle is the
		// current car's (+0x0; +0x4 in major mode 8), then LaunchPartsBrowser(2, it, this package,
		// "MU_Garage.fng", 0).
		u8* db = g_userProfile.state + UP_S_CARDB;
		u32 count = rd32le(db + 0x61d8);
		if (count > CC_MAX_CARS)
			count = CC_MAX_CARS;
		u8* cfg = NULL;
		for (u32 i = 0; i < count && !cfg; i++)
			if (rd32le(db + 0x2038 + i * CP_CONFIG_SIZE + 0x344) == rd32le(db))
				cfg = db + 0x2038 + i * CP_CONFIG_SIZE;
		if (g_dbgTradeIn > 0 && cfg) {
			u8* career = g_userProfile.state + UP_S_CAREER;
			if (!(career[0x1384] | career[0x1385])) {
				memcpy(career, cfg, CP_CONFIG_SIZE);
				career[0x1384] = 1;
			}
			wr32le(career + 0x1374, (u32)g_dbgTradeIn);
			// Every event won, so every car is unlocked (a fresh career has them all locked).
			memset(career + 0x34c, 2, 0x100);
			ulog("DebugTradeIn: the career garage on the career car, money %d", g_dbgTradeIn);
			launch_parts_browser(1, career, "MU_MainMenuCarCustomize.fng");
		} else
			launch_parts_browser(2, cfg, "MU_MainMenuCarCustomize.fng");
		s_cc.parts = true;
	} else if (msg == CC_MSG_LEFT || msg == CC_MSG_RIGHT) {
		cc_scroll(msg);
	} else if (msg == 0xC98356BAu) { // the tick
		static u64 last;
		const u64 now = osGetTime();
		float dt = last ? (float)(now - last) / 1000.0f : 0.0f;
		last = now;
		if (dt > 0.1f)
			dt = 0.1f;
		ts_update(&s_cc.ts, dt);
		if (s_cc.loadAt && now - s_cc.loadAt >= CC_IDLE_MS) {
			cc_load_car();
			s_cc.loadAt = 0;
		}
	}
}

// Returns CC_EXIT_QUIT when the app is closing, CC_EXIT_MENU back to the main menu, CC_EXIT_PARTS
// for the parts browser (launch_parts_browser has run).
#define CC_EXIT_QUIT  0
#define CC_EXIT_MENU  1
#define CC_EXIT_PARTS 2
static int run_customize_screen(C3D_RenderTarget* top, C3D_RenderTarget* bot) {
	if (!load_screen("MU_MainMenuCarCustomize.fng"))
		return CC_EXIT_MENU;
	memset(&s_cc, 0, sizeof s_cc);
	ts_init(&s_cc.ts, "car_thumb3", "car_thumb");
	// FEngSetButtonState(mouse_over_L / _R, off) and FEngSetCurrentButton(SelectCar).
	const int sel = fe_find_object(CC_SELECT_CAR);
	if (sel >= 0)
		fes_set_current_button(&g_fes, sel);
	cc_build_list("MainMenuCarCustomize", NULL);
	if (!s_cc.carCount) {
		ulog("MainMenuCarCustomize: no car to show -- back to the main menu");
		return CC_EXIT_MENU;
	}
	cc_load_car();
	// The ctor (0x800d4be4; PC 0x4c7d10): GarageMain.fng pushed when it is not (major mode 0x20,
	// not 4), and the PC ctor's three messages to it: the cars shown, the stats shown, the logo
	// shown (its dtor hides the logo again).
	g_majorMode = 0x20;
	gm_push();
	gm_send(GM_MSG_SHOW_PKG);
	gm_send(GM_MSG_SHOW_STATS);
	gm_send(GM_MSG_LOGO_ON);
	miniworld_set_dramatic_mode(4);
	cc_redraw();
	s_cc.loadAt = 0;
	layout_screen();
	g_optionCount = 0;
	bool alive = false;
	while ((alive = aptMainLoop()) && !s_cc.back && !s_cc.parts) {
		hidScanInput();
		const u32 down = fe_keys_down();
		fe_tick();
		u32 m;
		int from;
		while (fes_pop_game_message(&g_fes, &m, &from))
			cc_message(m);
		if (g_dlg.open) {  // HELP_Generic.fng over it
			dialog_frame(down);
		} else {
			if (down & KEY_LEFT)
				cc_message(CC_MSG_LEFT);
			if (down & KEY_RIGHT)
				cc_message(CC_MSG_RIGHT);
			if (down & KEY_A) {
				fesound_event(FE_SOUND_MENU_SELECT);
				cc_message(0x0C407210u);
			}
			if (down & KEY_B) {
				fesound_event(FE_SOUND_MENU_BACK);
				cc_message(0x911AB364u);
			}
			if (down & KEY_ZL) // PORT: the help key ($JOY_EVENT_FENG_HELP$); BaseNotify's help
				screen_help("MU_MainMenuCarCustomize.fng");
		}
		cc_message(0xC98356BAu);
		while (fes_pop_game_message(&g_fes, &m, &from))
			cc_message(m);
		frame_begin(top, bot);
		draw_backdrop();
		C2D_SceneBegin(bot);
		draw_menu_bg();
		hbb_draw(); // up when back from the parts browser (GameMainMenuScreen pops it)
		draw_screen();
		dialog_draw();
		frame_end();
	}
	if (g_dlg.open)
		dialog_pop();
	if (s_cc.back)
		ulog("MainMenuCarCustomize: back -- MU_Main_PC.fng");
	gm_send(GM_MSG_LOGO_OFF); // the PC dtor's message
	return !alive ? CC_EXIT_QUIT : s_cc.parts ? CC_EXIT_PARTS : CC_EXIT_MENU;
}

// The PC main menu. Speed.exe's counterpart of FEngGetMainMenuPackageName gives MU_Main_PC.fng;
// the GC's (0x8010019c) gives MU_Main.fng, which carries the console-only entries. `button`: the
// option to start on (0: the first).
static bool open_main_menu(u32 button) {
	const bool menu = load_screen("MU_Main_PC.fng");
	if (!menu)
		return false;
	layout_screen();
	find_options();
	ulog("MU_Main: MU_Main_PC.fng, %d drawn widgets, %d options", g_orderCount, g_optionCount);
	// GameMainMenuScreen ctor (0x800c0b10): FEngSetCurrentButton on the button of the current
	// major game mode, UndergroundMode (0xD7BA6011) by default -- the top option; back from a
	// mode's screen, that mode's.
	for (int k = 0; k < g_optionCount; k++)
		if (button && g_screen->widgets[g_options[k]].hasObjHash && g_screen->widgets[g_options[k]].objHash == button)
			g_selected = k;
	if (g_optionCount)
		fes_set_current_button(&g_fes, g_options[g_selected]);
	// The same ctor calls SetDramaticMode(0) (0x800952fc): the backdrop goes to dramatic camera 0.
	miniworld_set_dramatic_mode(0);
	// ... pops MU_HorizontalBrowserBack.fng (the parts browser's backing, up since GarageScreen),
	// and pushes GarageMain.fng when it is not pushed (0x800c0d4c); the PC ctor then sends it the
	// cars shown and the stats hidden.
	hbb_pop();
	gm_push();
	gm_send(GM_MSG_SHOW_PKG);
	gm_send(GM_MSG_HIDE_STATS);
	return true;
}

// ---- Options: the selector and the options pages (TASKS.md #52) -------------------------------
// GC Speed.elf: MU_Main's Options button (0x95AD096B) sets the major mode (DAT_8033c38c) to 0x10
// and switches to MU_OptionsSelector.fng (GameMainMenuScreen::NotificationMessage 0x800c1198).
// OptionsSelectorMenu (ctor 0x800e3850, GetBlurbHashFromName 0x800e38d8, GoBack 0x800e3a04,
// NotificationMessage 0x800e3a8c, SetPreviousButton 0x800e3e60) picks a category (r13 -0x7378)
// and switches to MU_Options.fng, OptionsMenu (ctor 0x800df0d8, NotificationMessage 0x800dfb00,
// Setup 0x800e2464, the category's Setup*, SetupOption 0x800e274c: a row's scroll and draw).
// The PC (Speed.exe) runs the same flow on MU_OptionsSelector_PC.fng (NotificationMessage
// 0x4d4610, the category in 0x735e20, the blurbs 0x4d44d0) and MU_Options_PC.fng (a row's name in
// OptionNametext_n, its value in OptionData_n; SetupSingleButton 0x4d1600, SetupSingleArrow
// 0x4d16d0). The port follows the PC packages. Audio, Camera, Car, Controller, Display, EA Trax
// (run_eatrax), Credits (run_credits), Saving Options and Game Trailers are ported.

#define OPT_MAIN_BUTTON 0x95AD096Bu  // MU_Main's Options
#define OPT_CAT_CAMERA 1
#define OPT_CAT_CAR 2
#define OPT_CAT_CONTROLLER 3
#define OPT_CAT_DISPLAY 4
#define OPT_CAT_EATRAX 6
#define OPT_CAT_SAVING 8
#define OPT_CAT_CREDITS 9
#define OPT_CAT_TRAILERS 10

static int g_optCategory;  // r13 -0x7378 (Speed.exe 0x735e20): 0 Audio ... 10 Game Trailers

// The selector's buttons: the category each picks (NotificationMessage 0x800e3a8c / 0x4d4610) and
// the PC's blurb (0x4d44d0; the GC's GetBlurbHashFromName has the console texts).
static const struct {
	const char* name;
	int category;
	u32 blurb;
} k_optButtons[] = {
	{ "Audio", 0, 0xBCBD65A2u }, { "Camera", 1, 0x57AF6019u }, { "Car", 2, 0xF7015F66u },
	{ "Controller", 3, 0x3105A734u }, { "Display", 4, 0xADB16706u }, { "EATrax", 6, 0x5C5DBD35u },
	{ "SavingOptions", 8, 0xDA207FFFu }, { "Credits", 9, 0x74B1A1FEu },
	{ "GameTrailers", 10, 0xB24C4236u },
};
#define OPT_BUTTONS ((int)(sizeof k_optButtons / sizeof k_optButtons[0]))

static int opt_button_index(int widget) {
	const FngWidget* w = widget >= 0 ? &g_screen->widgets[widget] : NULL;
	for (int k = 0; w && w->hasObjHash && k < OPT_BUTTONS; k++)
		if (w->objHash == fe_hash_upper(k_optButtons[k].name))
			return k;
	return -1;
}

// The selector's package messages (NotificationMessage 0x800e3a8c): 0x35F8620B (the INIT's end)
// puts every button on "Idle" and the current one on "Highlight"; 0xABC08912 (a button was
// highlighted) gives Description that button's blurb and fades it in.
static void opt_selector_messages(void) {
	u32 msg;
	int sender;
	while (fes_pop_game_message(&g_fes, &msg, &sender)) {
		if (msg == 0x35F8620Bu) {
			for (int k = 0; k < OPT_BUTTONS; k++)
				fes_set_script(&g_fes, fe_find_object(fe_hash_upper(k_optButtons[k].name)), fe_hash_upper("Idle"), true);
			fes_set_script(&g_fes, g_fes.button, fe_hash_upper("Highlight"), true);
		} else if (msg == FES_MSG_HIGHLIGHT && sender >= 0) {
			const int desc = fe_find_object(fe_hash_upper("Description"));
			const int k = opt_button_index(sender);
			if (desc < 0)
				continue;
			g_langSet[desc] = k >= 0 ? k_optButtons[k].blurb : 0;
			fes_set_script(&g_fes, desc, fe_hash_upper("FadeIn"), true);
		}
	}
}

// Returns -1 when the app is closing, 0 back to the main menu, 1 for the options page of
// g_optCategory, 2 for the EA Trax jukebox, 3 for Credits.
static int run_options_selector(C3D_RenderTarget* top, C3D_RenderTarget* bot) {
	if (!load_screen("MU_OptionsSelector_PC.fng"))
		return 0;
	// The PC ctor (0x4d43e0) hides GameTrailers in major modes 1, 2, 3, 4 and 5; from the main
	// menu (0x10) it stays.
	layout_screen();
	find_options();
	// SetPreviousButton 0x800e3e60: the current button is the last category's.
	for (int k = 0; k < g_optionCount; k++) {
		const int b = opt_button_index(g_options[k]);
		if (b >= 0 && k_optButtons[b].category == g_optCategory)
			g_selected = k;
	}
	if (g_optionCount)
		fes_set_current_button(&g_fes, g_options[g_selected]);
	ulog("OptionsSelectorMenu: MU_OptionsSelector_PC.fng, %d buttons", g_optionCount);
	int result = 0;
	bool alive = false, done = false;
	while ((alive = aptMainLoop()) && !done) {
		hidScanInput();
		const u32 raw = fe_keys_down();
		fe_tick();
		// HELP_Generic.fng over it takes the pad (FEngSetControlMask 0 below).
		const u32 down = g_dlg.open ? 0 : raw;
		if (g_dlg.open)
			dialog_frame(raw);
		if (g_optionCount) {
			const int was = g_selected;
			if (down & KEY_DOWN)
				g_selected = (g_selected + 1) % g_optionCount;
			if (down & KEY_UP)
				g_selected = (g_selected + g_optionCount - 1) % g_optionCount;
			if (g_selected != was) {
				fes_set_current_button(&g_fes, g_options[g_selected]);
				fesound_event((down & KEY_DOWN) ? FE_SOUND_MENU_DOWN : FE_SOUND_MENU_UP);
			}
			bool accept = (down & KEY_A) != 0;
			if (down & KEY_TOUCH) {  // PORT: the PC mouse, as on MU_Main
				touchPosition tp;
				hidTouchRead(&tp);
				const int k = main_menu_touched(&tp);
				if (k >= 0) {
					g_selected = k;
					fes_set_current_button(&g_fes, g_options[g_selected]);
					accept = true;
				}
			}
			if (accept) {
				fesound_event(FE_SOUND_MENU_SELECT);
				const int b = opt_button_index(g_options[g_selected]);
				if (b >= 0) {
					g_optCategory = k_optButtons[b].category;
					if (g_optCategory <= OPT_CAT_DISPLAY || g_optCategory == OPT_CAT_SAVING
						|| g_optCategory == OPT_CAT_TRAILERS) {
						result = 1;
						done = true;
					} else if (g_optCategory == OPT_CAT_EATRAX) {  // 0x4d46b7: the skin's package
						result = 2;
						done = true;
					} else if (g_optCategory == OPT_CAT_CREDITS) {  // 0xFD8A3B6D: Credits.fng
						result = 3;
						done = true;
					} else {
						ulog("OptionsSelectorMenu: %s -- its MU_Options_PC.fng page not yet", k_optButtons[b].name);
					}
				}
			}
		}
		if (down & KEY_B) {
			// 0x911AB364, then on the next tick (no profile change to save: UserProfileChangeChecker
			// not yet) GoBack 0x800e3a04: the category back to 0, MU_Main.fng.
			fesound_event(FE_SOUND_MENU_BACK);
			g_optCategory = 0;
			// PORT: the PC writes the options only on a profile switch, an autosave and at exit
			// (0x41c3d0); a 3DS can be switched off without the exit, so they go out here too.
			opt_write("PORT: leaving Options");
			ulog("OptionsSelectorMenu: back -- MU_Main_PC.fng");
			done = true;
		}
		if (down & KEY_ZL)  // PORT: the help key ($JOY_EVENT_FENG_HELP$); BaseNotify's help
			screen_help("MU_OptionsSelector.fng");
		opt_selector_messages();
		frame_begin(top, bot);
		draw_backdrop();
		C2D_SceneBegin(bot);
		draw_menu_bg();
		draw_screen();
		dialog_draw();
		frame_end();
	}
	if (g_dlg.open)
		dialog_pop();
	return !alive ? -1 : result;
}

// The Display page (SetupDisplay 0x800e3250; the PC's 0x4d32e0): title DISPLAY, then the rows
// 1 Track Map, 2 Units (value and arrows), 3 Setup Player HUD, 4 Configure Graphics Card (the
// PC's: sub-screens, no value), 5 Leader Board (value and arrows). The GC page has the HUD per
// player, colour calibration and the screen size instead of 3 and 4.
// The Car page (SetupCar 0x800e2f80; the PC's the same two rows, both with value and arrows):
// title CAR (0x6CDA5C36), 1 Transmission, 2 Stability Control.
// The Audio page (SetupAudio 0x800e2b9c; the PC's 0x4d1f00..: six rows, each with its volume
// slider, buttons and minus / plus, no OptionData): title AUDIO (0x0CC8D672), 1 Volume, 2 Speech
// and Movie Volume, 3 Music Volume, 4 Sound Effects Volume, 5 Car Volume, 6 Tire Volume. The GC
// page adds Audio Mode.
// The Camera page (SetupCamera 0x800e2e68; the PC's 0x4d270c..): title CAMERA (0xA928EAE9), 1
// Favorite Drive Camera (value and arrows), 2 Jump Cameras (the cSlider, buttons, no arrows).
// The Controller page (the PC's 0x4d2f60; the GC's SetupController 0x800e3088 has four rows):
// title 0x66E81A04, 1 0xB1EE5266 (a name; select switches to PC_Keyboard_Config.fng), 2 Force
// Feedback 0xC4DE788B (button, value and arrows; greyed and unselectable without a force-feedback
// device).
// The Saving Options page (the PC's 0x4d3b60; GC SetupSaveLoad 0x800e3554): title 0x767E408E,
// 1 0xA8F5EF7A and 2 0xC73CA184 (names and select buttons; each switches to PC_LoadSave.fng, 1
// saving, 2 loading).
// The Game Trailers page (the PC's 0x4d3f30; GC SetupTrailers 0x800e36bc has three movies):
// title 0x4853C106, 1 the trailer (select: TrailerMovie.fng).
enum { OPR_TRACKMAP, OPR_UNITS, OPR_HUD, OPR_GRAPHICS, OPR_LEADERBOARD, OPR_TRANSMISSION, OPR_STABILITY,
	OPR_DRIVECAM, OPR_JUMPCAM, OPR_CONFIGPAD, OPR_FORCEFEEDBACK, OPR_SAVE, OPR_LOAD, OPR_TRAILER,
	OPR_VOL0 };  // OPR_VOL0 + OPT_VOL_*: the volume rows

#define OPT_PAGE_ROWS 6  // the rows a page may use (MU_Options_PC.fng has 10)
static const struct {
	int category;
	u32 title;  // MenuTitle's language hash
	int rows;
	int row[OPT_PAGE_ROWS];
} k_optPages[] = {
	{ 0, 0x0CC8D672u, 6, { OPR_VOL0 + OPT_VOL_MASTER, OPR_VOL0 + OPT_VOL_SPEECH, OPR_VOL0 + OPT_VOL_MUSIC,
		OPR_VOL0 + OPT_VOL_SFX, OPR_VOL0 + OPT_VOL_ENGINE, OPR_VOL0 + OPT_VOL_TIRE } },
	{ OPT_CAT_CAMERA, 0xA928EAE9u, 2, { OPR_DRIVECAM, OPR_JUMPCAM } },
	{ OPT_CAT_CAR, 0x6CDA5C36u, 2, { OPR_TRANSMISSION, OPR_STABILITY } },
	{ OPT_CAT_DISPLAY, 0x2E5C4BD6u, 5, { OPR_TRACKMAP, OPR_UNITS, OPR_HUD, OPR_GRAPHICS, OPR_LEADERBOARD } },
	{ OPT_CAT_CONTROLLER, 0x66E81A04u, 2, { OPR_CONFIGPAD, OPR_FORCEFEEDBACK } },
	{ OPT_CAT_SAVING, 0x767E408Eu, 2, { OPR_SAVE, OPR_LOAD } },
	{ OPT_CAT_TRAILERS, 0x4853C106u, 1, { OPR_TRAILER } },
};

// The rows that are sub-screens (a name, no value or arrows), and the slider rows.
static bool opt_row_has_value(int row) {
	return row != OPR_HUD && row != OPR_GRAPHICS && row != OPR_JUMPCAM && row != OPR_CONFIGPAD &&
	       row != OPR_SAVE && row != OPR_LOAD && row != OPR_TRAILER && row < OPR_VOL0;
}

// The PC Controller page's +0x68: a force-feedback device among the two joystick slots
// (0x71d89c..0x71d8a0). PORT: the 3DS has none, so the row is greyed as on a PC without one.
static const bool k_optForceFeedbackDevice = false;

// What a page's select asked for once the page closes (the PC switches packages, 0x4f0800).
enum { OPT_SWITCH_NONE, OPT_SWITCH_TRAILER, OPT_SWITCH_HUD, OPT_SWITCH_SAVE, OPT_SWITCH_LOAD,
	OPT_SWITCH_GRAPHICS, OPT_SWITCH_CONTROLS };
static int s_optSwitch;
static int s_optReturnRow = -1;

// cVolSlider (Slider.cpp; the PC's at OptionsMenu +0x15c, 0x3c each): a row of bars. Init
// 0x801b3028 with the PC ctor's VolSliderInitParams (0x4ceda0..): base image VolSliderBase_<n>,
// bars VolSlider_<n>_1..10 ("%s%d"), no value string (""), min 0, max 1, step 0.1, the current
// value the setting's.
#define VS_BARS 10
typedef struct {
	int base;          // +0x04
	int bar[VS_BARS];  // the list at +0x30 (+0x38 the count)
	float max, min, cur, step;  // +0x10, +0x14, +0x18, +0x20
} VolSlider;
static VolSlider s_volSlider[OPT_VOLS];

static void vs_init(VolSlider* v, int n, float cur) {
	char b[32];
	snprintf(b, sizeof b, "VolSliderBase_%d", n);
	v->base = fe_find_object(fe_hash_upper(b));
	for (int k = 0; k < VS_BARS; k++) {
		snprintf(b, sizeof b, "VolSlider_%d_%d", n, k + 1);
		v->bar[k] = fe_find_object(fe_hash_upper(b));
	}
	v->min = 0.0f;
	v->max = 1.0f;
	v->step = 0.1f;
	v->cur = cur;
}

static void vs_vis(int i, bool vis) {  // FEngSetVisible / FEngSetInvisible on an image
	if (i >= 0)
		g_objInvisible[i] = !vis;
}

// Toggle__10cVolSlider 0x801b37f0: the base, the value string (none here) and every bar.
static void vs_toggle(VolSlider* v, bool vis) {
	vs_vis(v->base, vis);
	for (int k = 0; k < VS_BARS; k++)
		vs_vis(v->bar[k], vis);
}

// Draw__10cVolSlider 0x801b33f4: the first (int)(cur / max * (count + 0.05)) bars shown, the rest
// hidden.
static void vs_draw(const VolSlider* v) {
	const int n = (int)(v->cur / v->max * ((float)VS_BARS + 0.05f));
	for (int k = 0; k < VS_BARS; k++)
		vs_vis(v->bar[k], k < n);
}

// cSlider::SetCurValue 0x801b37c4: clamped to max, then to min.
static void vs_set(VolSlider* v, float x) {
	v->cur = x;
	if (v->cur > v->max)
		v->cur = v->max;
	if (v->cur < v->min)
		v->cur = v->min;
}

// cSlider (Slider.cpp): a handle image moved along a base image. Init__7cSlider 0x801b2f2c with the
// OptionsMenu ctor's SliderInitParams (0x800df0d8): the base (+0x04) and the handle (+0x08) by
// name, a value string (+0x0c; "blah", which the package does not have), +0x14 the min from the
// params' +0x10, +0x10 the max from +0x14, +0x18 the current value, +0x20 the step, +0x28 an edge
// margin, +0x24 the base's width less two margins.
typedef struct {
	int base, handle;            // +0x04, +0x08
	float max, min, cur, step;   // +0x10, +0x14, +0x18, +0x20
	float width, margin;         // +0x24, +0x28
} CSlider;
static CSlider s_jumpSlider;  // OptionsMenu +0x8c (the PC's +0x6c)

static void cs_init(CSlider* c, const char* base, const char* handle, float min, float max, float cur,
                    float step, float margin) {
	c->handle = fe_find_object(fe_hash_upper(handle));
	c->base = fe_find_object(fe_hash_upper(base));
	c->max = max;
	c->min = min;
	c->cur = cur;
	c->step = step;
	c->margin = margin;
	c->width = c->base >= 0 ? fes_data(&g_fes, c->base)[FES_SIZE] - (margin + margin) : 0.0f;
}

// Toggle__7cSliderb 0x801b3760: the base, the handle and the string.
static void cs_toggle(CSlider* c, bool vis) {
	vs_vis(c->base, vis);
	vs_vis(c->handle, vis);
}

// Draw__7cSlider 0x801b32fc: the handle's top-left x = width x (cur - min) / (max - min) - handle
// width x 0.5 + the base's left + margin, y the base's centre less half the handle's height
// (FEngSetTopLeft; a position is an object's centre, so the handle's half size goes back on). No
// "%d" string here.
static void cs_draw(CSlider* c) {
	if (c->base < 0 || c->handle < 0 || c->max == c->min)
		return;
	const float* bd = fes_data(&g_fes, c->base);
	float* hd = g_fes.obj[c->handle].data;
	const float bw = bd[FES_SIZE], bh = bd[FES_SIZE + 1], hw = hd[FES_SIZE], hh = hd[FES_SIZE + 1];
	const float left = bd[FES_POS] - bw * 0.5f, top = bd[FES_POS + 1] - bh * 0.5f;
	const float x = c->width * ((c->cur - c->min) / (c->max - c->min)) - hw * 0.5f + left + c->margin;
	const float y = top + bh * 0.5f - hh * 0.5f;
	hd[FES_POS] = x + hw * 0.5f;
	hd[FES_POS + 1] = y + hh * 0.5f;
}

static int opt_obj(const char* fmt, int n) {
	char b[32];
	snprintf(b, sizeof b, fmt, n);
	return fe_find_object(fe_hash_upper(b));
}

static void opt_show(const char* fmt, int n) {
	char b[32];
	snprintf(b, sizeof b, fmt, n);
	fe_set_visible(fe_hash_upper(b), true);
}

// A row's draw (the PC's 0x4d04b0, 0x4d0400, 0x4d0620, 0x4d0680, 0x4d0570, 0x4cff80, 0x4d0030):
// its name in OptionNametext_n, its value in OptionData_n (n: its place on the page, 1 up).
static void opt_draw_row(int row, int n) {
	const int name = opt_obj("OptionNametext_%d", n), data = opt_obj("OptionData_%d", n);
	switch (row) {
	case OPR_TRACKMAP:  // DrawTrackMap 0x800e1830 / 0x4d04b0
		fe_set_language_at(name, 0xD67D2086u);
		if (g_optTrackMap == 1)
			fe_set_language_at(data, 0x496817D5u);  // 3-D
		else if (g_optTrackMap == 3)
			fe_set_language_at(data, 0xEAF13F17u);  // 2-D
		else if (g_optTrackMap == 6)
			fe_set_language_at(data, 0x0000CCFAu);  // Off
		else  // PORT: mode 5, which retail's draw passes over; the debug page's word was a literal
			fe_printf_at(data, "Full Map");
		break;
	case OPR_UNITS:  // DrawUnits 0x800e1744 / 0x4d0400
		fe_set_language_at(name, 0x51735C50u);
		fe_set_language_at(data, g_optMetric ? 0x8569A25Fu : 0x8569AB44u);
		break;
	case OPR_HUD:  // 0x4d0620
		fe_set_language_at(name, 0x16175623u);
		break;
	case OPR_GRAPHICS:  // 0x4d0680
		fe_set_language_at(name, 0x3B35FF73u);
		break;
	case OPR_LEADERBOARD:  // DrawLeaderBoard 0x800e1948 / 0x4d0570
		fe_set_language_at(name, 0xA9877C52u);
		fe_set_language_at(data, g_optLeaderBoard ? 0x0000063Cu : 0x0000CCFAu);
		break;
	case OPR_TRANSMISSION:  // DrawTransmission 0x800e0fe0 / 0x4cff80: "Transmission:", Manual / Auto
		fe_set_language_at(name, 0x30003D27u);
		if (g_qrTransmission == 1)
			fe_set_language_at(data, 0x1B3A2485u);
		else if (g_qrTransmission == 0)
			fe_set_language_at(data, 0x61CB0720u);
		break;
	case OPR_STABILITY:  // DrawHandling 0x800e10d4 / 0x4d0030: "Stability Control:", On / Off
		fe_set_language_at(name, 0x15AA8262u);
		if (g_optStability == 0)
			fe_set_language_at(data, 0xE7286E8Du);
		else if (g_optStability == 1)
			fe_set_language_at(data, 0x9B3A5569u);
		break;
	case OPR_DRIVECAM:
		// DrawDriveCamera 0x800e0c64 / 0x4cfd00: "Favorite Drive Camera:", then POVs[index]: Far,
		// Close, Bumper Cam (POV 4 draws nothing).
		fe_set_language_at(name, 0xCADB45D2u);
		switch (k_optDriveCamPov[g_optDriveCam & 3]) {
		case 0:
			fe_set_language_at(data, 0x0000A618u);
			break;
		case 1:
			fe_set_language_at(data, 0x029248F5u);
			break;
		case 2:
			fe_set_language_at(data, 0xF7A348FAu);
			break;
		}
		break;
	case OPR_JUMPCAM:  // DrawJumpCamera 0x800e0d8c / 0x4cfdb0: "Jump Cameras:", the slider
		fe_set_language_at(name, 0xEE3EA0D4u);
		cs_draw(&s_jumpSlider);
		break;
	case OPR_CONFIGPAD:  // the PC Controller Setup's own draw of row 1 (0x4d3035..)
		fe_set_language_at(name, 0xB1EE5266u);
		break;
	case OPR_FORCEFEEDBACK:  // 0x4d0210: the name, then On (0x63C) / Off (0xCCFA) by 0x758970
		fe_set_language_at(name, 0xC4DE788Bu);
		fe_set_language_at(data, g_optForceFeedback ? 0x0000063Cu : 0x0000CCFAu);
		break;
	case OPR_SAVE:  // 0x4d0900
		fe_set_language_at(name, 0xA8F5EF7Au);
		break;
	case OPR_LOAD:  // 0x4d0940
		fe_set_language_at(name, 0xC73CA184u);
		break;
	case OPR_TRAILER:
		// 0x4d0ab0: 0x817D507C while 0x734998 is 0, else 0x34C9CC95 (GC DrawMovie1's). 0x734998
		// looks like the language (the selector's 0x4d4433 tells 1..5 apart); no instruction
		// stores to it directly, so it keeps its 0 (English).
		fe_set_language_at(name, 0x817D507Cu);
		break;
	default:
		if (row >= OPR_VOL0) {
			// DrawMasterVol .. DrawTireVol 0x800e018c.. / the PC's 0x4cf570, 0x4cf5e0, 0x4cf650,
			// 0x4cf6c0, 0x4cf730, 0x4cf7a0: the name, then the slider's Draw.
			static const u32 k_volName[] = { 0xD677FCF8u, 0x13B655C5u, 0x1283F74Eu, 0x3D5027D5u, 0xF4795683u,
				0x9A03C0A1u };
			fe_set_language_at(name, k_volName[row - OPR_VOL0]);
			vs_draw(&s_volSlider[row - OPR_VOL0]);
		}
		break;
	}
}

// A row's scroll for left (d -1, 0x9120409E), right (+1, 0xB5971BF1) and select (0, 0x0C407210).
static void opt_scroll_row(int row, int n, int d) {
	switch (row) {
	case OPR_TRACKMAP:
		// ScrollTrackMap 0x800e1c70 / 0x4d0760: left 1 -> 3 -> 6 -> 1, right the other way; any
		// other mode goes to 1. NFSUG-3DS: mode 5 (PORT) sits between 2-D and Off.
		if (!d)
			return;
		if (d < 0)
			g_optTrackMap = g_optTrackMap == 1 ? 3 : g_optTrackMap == 3 ? 5 : g_optTrackMap == 5 ? 6 : 1;
		else
			g_optTrackMap = g_optTrackMap == 1 ? 6 : g_optTrackMap == 6 ? 5 : g_optTrackMap == 5 ? 3 : 1;
		break;
	case OPR_UNITS:  // ToggleUnits 0x800e1bd4 / 0x4d06e0
		if (!d)
			return;
		g_optMetric = !g_optMetric;
		break;
	case OPR_HUD:
		// SwitchToHUDP1 0x800e1dc4 on select (0x0C407210): the row the page returns to (+0x410
		// into 0x8034c504), player 0 (r13 -0x5780; PC 0x72cd08), MU_OptionsHUD.fng (run_options
		// runs it, then reopens the page).
		if (d)
			return;
		s_optSwitch = OPT_SWITCH_HUD;
		return;
	case OPR_GRAPHICS:
		// 0x4d08b0 on select: 0x777cc4 = the row, then PC_graphics.fng (run_gfx_options, #100).
		if (!d)
			s_optSwitch = OPT_SWITCH_GRAPHICS;
		return;
	case OPR_CONFIGPAD:
		// 0x4d0350 on select: 0x735e2c = the input device (from 0x735e28's bits), 0x777cc4 = the
		// row, 0x72cd08 = 0x736344 = 0, then PC_Keyboard_Config.fng (run_controls_config; PORT: the
		// 3DS's buttons, controls.h).
		if (!d)
			s_optSwitch = OPT_SWITCH_CONTROLS;
		return;
	case OPR_FORCEFEEDBACK:
		// 0x4d02c0: left / right flip 0x758970 when the page found a force-feedback device (+0x68),
		// redraw, TranslateLeftRightIntoSound; select does nothing.
		if (!d || !k_optForceFeedbackDevice)
			return;
		g_optForceFeedback = !g_optForceFeedback;
		break;
	case OPR_SAVE:
	case OPR_LOAD:
		// 0x4d0a10 / 0x4d0a60 on select: 0x777b50 = 1 (save) / 0 (load), then PC_LoadSave.fng
		// (PCLoadSaveScreen, ctor 0x416d10: its title 0x40E8A107 saving, 0xAA3F09D8 loading).
		if (d)
			return;
		s_optSwitch = row == OPR_SAVE ? OPT_SWITCH_SAVE : OPT_SWITCH_LOAD;
		return;
	case OPR_TRAILER:
		// 0x4d0b20 on select: 0x735e24 = 0, then TrailerMovie.fng (run_options plays it).
		if (d)
			return;
		s_optSwitch = OPT_SWITCH_TRAILER;
		return;
	case OPR_LEADERBOARD:  // ToggleLeaderBoard 0x800e1d68 / 0x4d0820
		if (!d)
			return;
		g_optLeaderBoard = !g_optLeaderBoard;
		break;
	case OPR_TRANSMISSION:  // ToggleTransmission 0x800e11c8 / 0x4d00e0: 0 <-> 1 (any other stays)
		if (!d)
			return;
		g_qrTransmission = g_qrTransmission == 0 ? 1 : g_qrTransmission == 1 ? 0 : g_qrTransmission;
		break;
	case OPR_STABILITY:  // ToggleHandling 0x800e1284 / 0x4d0180: !value
		if (!d)
			return;
		g_optStability = g_optStability == 0;
		break;
	case OPR_DRIVECAM: {
		// ScrollDriveCamera1 0x800e0e00 / 0x4cfe10: the index left 2 <- 0, right 2 -> 0; the draw,
		// a sound when it changed.
		if (!d)
			return;
		const int was = g_optDriveCam;
		g_optDriveCam = d < 0 ? (g_optDriveCam - 1 < 0 ? 2 : g_optDriveCam - 1)
		                      : (g_optDriveCam + 1 > 2 ? 0 : g_optDriveCam + 1);
		opt_draw_row(row, n);
		if (was != g_optDriveCam)
			fesound_event(d < 0 ? FE_SOUND_MENU_LEFT : FE_SOUND_MENU_RIGHT);
		ulog("OptionsMenu: favorite drive camera %d (POV %d)", g_optDriveCam, k_optDriveCamPov[g_optDriveCam]);
		return;
	}
	case OPR_JUMPCAM: {
		// ScrollJumpCamera 0x800e0ee8 / 0x4cfec0: SetCurValue(cur -/+ step), the byte takes
		// (int)cur, the draw, a sound when it changed.
		if (!d)
			return;
		CSlider* c = &s_jumpSlider;
		const float was = c->cur;
		c->cur = was + (d < 0 ? -c->step : c->step);
		if (c->cur > c->max)  // SetCurValue__7cSliderf 0x801b37c4
			c->cur = c->max;
		if (c->cur < c->min)
			c->cur = c->min;
		g_optJumpCam = (int)c->cur & 0xff;
		opt_draw_row(row, n);
		if (was != c->cur)
			fesound_event(d < 0 ? FE_SOUND_MENU_LEFT : FE_SOUND_MENU_RIGHT);
		ulog("OptionsMenu: jump cameras %d", g_optJumpCam);
		return;
	}
	default:
		if (row >= OPR_VOL0) {
			// ScrollMasterVol .. ScrollTireVol 0x800e0574..: left / right move the slider a step,
			// the setting takes its value, EAXSound::UpdateVolumes, the draw; a sound only when
			// the value changed.
			VolSlider* v = &s_volSlider[row - OPR_VOL0];
			const float was = v->cur;
			if (d < 0)
				vs_set(v, was - v->step);
			else if (d > 0)
				vs_set(v, was + v->step);
			else
				return;
			g_optVol[row - OPR_VOL0] = v->cur;
			opt_apply_volumes();
			opt_draw_row(row, n);
			if (was != v->cur)
				fesound_event(d < 0 ? FE_SOUND_MENU_LEFT : FE_SOUND_MENU_RIGHT);
			ulog("OptionsMenu: volume %d = %.2f", row - OPR_VOL0, (double)v->cur);
		}
		return;
	}
	opt_draw_row(row, n);
	// TranslateLeftRightIntoSound(msg, 10, 11).
	fesound_event(d < 0 ? FE_SOUND_MENU_LEFT : FE_SOUND_MENU_RIGHT);
	ulog("OptionsMenu: track map %d, units %s, leader board %s, %s transmission, stability control %s, "
	     "force feedback %s", g_optTrackMap, g_optMetric ? "KM/H" : "MPH", g_optLeaderBoard ? "on" : "off",
	     g_qrTransmission ? "manual" : "automatic", g_optStability ? "off" : "on",
	     g_optForceFeedback ? "on" : "off");
}

// The rows a page cannot move to: the PC flags their button 0x4000000, which its navigation
// (0x4fa140) and mouse test (0x4eff20) pass over. Only the Controller page's Force Feedback
// without a device (0x4d2f60).
static bool opt_row_disabled(int row) {
	return row == OPR_FORCEFEEDBACK && !k_optForceFeedbackDevice;
}

// Returns false when the app is closing; true back to the selector.
// OptionsMenu's help text by category (UG1 Speed.elf 0x800e002c, the category at r13 -0x7378):
// Camera 0x7F81EB3B, Controller 0x002770D6, Display 0x77331A08, Saving 0x6580B9B5, Trailers
// 0x7A340C18, the rest (Audio, Car) 0x995EBAE4.
static u32 opt_help_text(int category) {
	switch (category) {
	case OPT_CAT_CAMERA: return 0x7F81EB3Bu;
	case OPT_CAT_CONTROLLER: return 0x002770D6u;
	case OPT_CAT_DISPLAY: return 0x77331A08u;
	case OPT_CAT_SAVING: return 0x6580B9B5u;
	case OPT_CAT_TRAILERS: return 0x7A340C18u;
	default: return 0x995EBAE4u;
	}
}

static bool run_options_page(C3D_RenderTarget* top, C3D_RenderTarget* bot) {
	if (!load_screen("MU_Options_PC.fng"))
		return true;
	// Setup 0x800e2464: every row's objects and every slider hidden (the PC package's names:
	// SetupSingleButton 0x4d1600 and SetupSingleArrow 0x4d16d0 show them again).
	static const char* const k_rowObjs[] = { "OptionData_%d", "OptionName_%d", "OptionNametext_%d",
		"SelectButton_%d", "LeftArrow_%d", "RightArrow_%d", "option_buttonL_%02d", "option_buttonR_%02d",
		"minus_%02d", "plus_%02d" };
	char b[32];
	for (int n = 1; n <= 10; n++)
		for (size_t k = 0; k < sizeof k_rowObjs / sizeof k_rowObjs[0]; k++) {
			snprintf(b, sizeof b, k_rowObjs[k], n);
			fe_set_visible(fe_hash_upper(b), false);
		}
	// The OptionsMenu ctor's cVolSlider inits (PC 0x4ceda0..), then Setup's Toggle(false) of each.
	for (int k = 0; k < OPT_VOLS; k++) {
		vs_init(&s_volSlider[k], k + 1, g_optVol[k]);
		vs_toggle(&s_volSlider[k], false);
	}
	for (int n = 1; n <= 5; n++) {
		snprintf(b, sizeof b, "SliderBase_%d", n);
		fe_set_visible(fe_hash_upper(b), false);
		snprintf(b, sizeof b, "Slider_%d", n);
		fe_set_visible(fe_hash_upper(b), false);
	}
	// The ctor's Jump Cameras cSlider (0x800df0d8: SliderBase_1 / Slider_1, min 0, max 255, step
	// 64, margin 10, the profile's byte), then Setup's Toggle(false).
	cs_init(&s_jumpSlider, "SliderBase_1", "Slider_1", 0.0f, 255.0f, (float)g_optJumpCam, 64.0f, 10.0f);
	cs_toggle(&s_jumpSlider, false);
	int page = -1;
	for (int k = 0; k < (int)(sizeof k_optPages / sizeof k_optPages[0]); k++)
		if (k_optPages[k].category == g_optCategory)
			page = k;
	if (page < 0) {  // every MU_Options_PC.fng category is ported (EA Trax and Credits have their own)
		ulog("OptionsMenu: category %d -- not a MU_Options_PC.fng page", g_optCategory);
		return true;
	}
	// The category's Setup*: MenuTitle (0xF3C04E76) gets its title; each row its name, and the
	// rows with a value their OptionData and arrows (SetupButtons / SetupArrows).
	fe_set_language_at(fe_find_object(0xF3C04E76u), k_optPages[page].title);
	const int rows = k_optPages[page].rows;
	int rowObj[OPT_PAGE_ROWS];
	for (int i = 0; i < rows; i++) {
		const int n = i + 1, row = k_optPages[page].row[i];
		opt_show("OptionName_%d", n);
		opt_show("OptionNametext_%d", n);
		if (opt_row_has_value(row)) {
			opt_show("OptionData_%d", n);
			opt_show("option_buttonR_%02d", n);
			opt_show("option_buttonL_%02d", n);
			opt_show("LeftArrow_%d", n);
			opt_show("RightArrow_%d", n);
		} else if (row >= OPR_VOL0) {  // the PC's SetupAudio: buttons, minus / plus, Toggle(true)
			opt_show("option_buttonR_%02d", n);
			opt_show("option_buttonL_%02d", n);
			opt_show("minus_%02d", n);
			opt_show("plus_%02d", n);
			vs_toggle(&s_volSlider[row - OPR_VOL0], true);
		} else if (row == OPR_JUMPCAM) {  // SetupCamera: the row's buttons, no arrows; Toggle(true)
			opt_show("option_buttonR_%02d", n);
			opt_show("option_buttonL_%02d", n);
			cs_toggle(&s_jumpSlider, true);
		} else if (row == OPR_SAVE || row == OPR_LOAD || row == OPR_TRAILER) {
			opt_show("SelectButton_%d", n);  // 0x4d3b60 / 0x4d3f30: name, name text, select button
		}
		rowObj[i] = opt_obj("OptionName_%d", n);
		opt_draw_row(row, n);
		if (opt_row_disabled(row)) {
			// 0x4d2f60 without a device: OptionName_2 flagged 0x4000000 (unselectable), its text,
			// value and arrows FEngSetColor'd 0xFF606060.
			static const char* const k_grey[] = { "OptionNametext_%d", "OptionData_%d", "LeftArrow_%d",
				"RightArrow_%d" };
			for (size_t k = 0; k < sizeof k_grey / sizeof k_grey[0]; k++)
				gm_set_color(opt_obj(k_grey[k], n), 0xFF606060u);
		}
	}
	// The row the page opens on: the first, or the one SwitchToHUDP1 left from (0x8034c504).
	int cur = s_optReturnRow >= 0 && s_optReturnRow < rows ? s_optReturnRow : 0;
	s_optReturnRow = -1;
	if (rowObj[cur] >= 0)
		fes_set_current_button(&g_fes, rowObj[cur]);
	layout_screen();
	ulog("OptionsMenu: MU_Options_PC.fng, category %d (%d rows): track map %d, units %s, leader board %s, %s "
	     "transmission, stability control %s, force feedback %s%s", g_optCategory, rows, g_optTrackMap,
	     g_optMetric ? "KM/H" : "MPH", g_optLeaderBoard ? "on" : "off", g_qrTransmission ? "manual" : "automatic",
	     g_optStability ? "off" : "on", g_optForceFeedback ? "on" : "off",
	     g_optCategory == OPT_CAT_CONTROLLER && !k_optForceFeedbackDevice ? " (greyed: no device)" : "");
	s_optSwitch = OPT_SWITCH_NONE;
	bool alive = false, done = false;
	while ((alive = aptMainLoop()) && !done) {
		hidScanInput();
		const u32 down = fe_keys_down();
		fe_tick();
		u32 m;
		int from;
		while (fes_pop_game_message(&g_fes, &m, &from)) {
		}
		if (g_dlg.open) {  // HELP_Generic.fng over the page (FEngSetControlMask 0 below it)
			dialog_frame(down);
		} else {
			if (down & (KEY_UP | KEY_DOWN)) {
				// The next row that can take the cursor (0x4fa140 passes over the 0x4000000 ones);
				// none: the cursor stays, silent.
				int to = cur;
				for (int k = 1; k < rows; k++) {
					const int c = (cur + ((down & KEY_DOWN) ? k : rows - k)) % rows;
					if (!opt_row_disabled(k_optPages[page].row[c])) {
						to = c;
						break;
					}
				}
				if (to != cur) {
					cur = to;
					if (rowObj[cur] >= 0)
						fes_set_current_button(&g_fes, rowObj[cur]);
					fesound_event((down & KEY_DOWN) ? FE_SOUND_MENU_DOWN : FE_SOUND_MENU_UP);
				}
			}
			if (down & (KEY_LEFT | KEY_RIGHT))
				opt_scroll_row(k_optPages[page].row[cur], cur + 1, (down & KEY_LEFT) ? -1 : 1);
			if (down & KEY_A)
				opt_scroll_row(k_optPages[page].row[cur], cur + 1, 0);
			if (s_optSwitch != OPT_SWITCH_NONE) {  // 0x4f0800: the page goes, the package after it comes
				if (s_optSwitch == OPT_SWITCH_HUD || s_optSwitch == OPT_SWITCH_SAVE
					|| s_optSwitch == OPT_SWITCH_LOAD || s_optSwitch == OPT_SWITCH_GRAPHICS)
					s_optReturnRow = cur;
				done = true;
			}
			if (down & KEY_B) {  // 0x911AB364: MU_OptionsSelector.fng
				fesound_event(FE_SOUND_MENU_BACK);
				ulog("OptionsMenu: back -- MU_OptionsSelector_PC.fng");
				done = true;
			}
			if (down & KEY_ZL) {  // 0xC519BFC3 (0x800e002c): HELP_Generic.fng with the page's help
				const u32 text = opt_help_text(g_optCategory);
				ulog("OptionsMenu: help -- category %d, 0x%08lX", g_optCategory, (unsigned long)text);
				help_dialog_open(&text, 1, 0, 0);
			}
		}
		frame_begin(top, bot);
		draw_backdrop();
		C2D_SceneBegin(bot);
		draw_menu_bg();
		draw_screen();
		dialog_draw();
		frame_end();
	}
	if (g_dlg.open)
		dialog_pop();
	return alive;
}

// ---- Options > EA Trax: the jukebox (TASKS.md #52) -------------------------------------------
// GC Speed.elf EATraxScreen: ctor 0x800e4148, dtor 0x800e3fe4, SetupList 0x800e4854, AddNewSlot
// 0x800e4be4, NotificationMessage 0x800e4228, NotifySoundMessage 0x800e43c8, GetPlaybilityString
// 0x800e43fc, HandleScrollHorizontal 0x800e4460, HandleScrollVertical 0x800e457c,
// HandleScrollTriggers 0x800e477c, GrabSong 0x800e4c70, StartSong 0x800e4cb0, ReInsertSong
// 0x800e4d00, SetSlotScript 0x800e4d94. Its list is a Scrollerina (ctor 0x80107018, Scroll
// 0x80107044, MoveSelected 0x80107190, Print 0x80107344; ScrollerSlot's Highlight 0x80106e80,
// UnHighlight 0x80106ef0, Show 0x80106f60, Hide 0x80106fbc): 4 slots over 26 datums, one per
// EA Trax table entry. The PC's (Speed.exe vtable 0x6c3e2c: ctor 0x4d4b10, SetupList 0x4d5970,
// NotificationMessage 0x4d5420, HandleScrollHorizontal 0x4d5580, the triggers 0x4d5910,
// ReInsertSong 0x4d5df0) is the same screen; its package is one of four by the profile's jukebox
// skin (UserProfile +0x64: OptionsSelectorMenu 0x4d46b7, the table 0x6fb6e8). PORT: the PC's
// mouse buttons (0x4d4bf0, 0xC98356BA's 0x4d5120) are not ported.

#define ETX_SLOTS 4
#define ETX_SLOT_OBJS 5
#define ETX_MSG_INIT  0x35F8620Bu
#define ETX_SEQUENTIAL 0x0197392Bu
#define ETX_RANDOM     0x1A4E8AD1u

typedef struct {
	int song;          // +0x10
	u8 playability;    // +0x14
	char number[8];    // its first string: "0%d" (0x80278b58) to 9, then "%d" (0x80278b5c)
} EtxDatum;

static struct {
	EtxDatum d[FEMUSIC_SONGS];         // the datum list (Scrollerina +8), in its order
	int cur, top, slot;                // +0x10 selected datum, +0x14 the top one, +0x18 the slot
	int obj[ETX_SLOTS][ETX_SLOT_OBJS]; // a slot's strings (AddNewSlot "%s%d")
	int backing[ETX_SLOTS];            // and its "trax_backing_0%d"
	bool grabbed;                      // EATraxScreen +0x3c
} s_etx;

static int s_etxLastSong;  // r13 -0x7364 (Speed.exe 0x735e30): the song the last up / down left

static const char* const k_etxPackages[] = { "EA_Trax_Jukebox.fng", "EA_Trax_Jukebox_Alpine.fng",
	"EA_Trax_Jukebox_Kenwood.fng", "EA_Trax_Jukebox_Audiobahn.fng" };  // Speed.exe 0x6fb6e8

// GetPlaybilityString: Off, Menu, Race, All.
static u32 etx_playability_hash(int p) {
	static const u32 k[4] = { 0x9CCE9F86u, 0x36A174A0u, 0x36A42006u, 0x9CCE64C4u };
	return p >= 0 && p < 4 ? k[p] : 0;
}

static void etx_number(int i) {
	snprintf(s_etx.d[i].number, sizeof s_etx.d[i].number, i < 9 ? "0%d" : "%d", i + 1);
}

// SetSlotScript / ScrollerSlot::Highlight / UnHighlight: the script on the slot's strings and
// on its backing.
static void etx_slot_script(int slot, const char* script) {
	if (slot < 0 || slot >= ETX_SLOTS)
		return;
	const u32 h = fe_hash_upper(script);
	for (int k = 0; k < ETX_SLOT_OBJS; k++)
		fes_set_script(&g_fes, s_etx.obj[slot][k], h, true);
	fes_set_script(&g_fes, s_etx.backing[slot], h, true);
}

// Scrollerina::Print: from the top datum each slot is shown and its strings get the datum's
// (number, artist, title, album, playability); the slots past the last datum are hidden.
static void etx_print(void) {
	for (int k = 0; k < ETX_SLOTS; k++) {
		const int i = s_etx.top + k;
		const bool shown = i < FEMUSIC_SONGS;
		for (int j = 0; j < ETX_SLOT_OBJS; j++)
			if (s_etx.obj[k][j] >= 0)
				g_objInvisible[s_etx.obj[k][j]] = !shown;
		if (s_etx.backing[k] >= 0)
			g_objInvisible[s_etx.backing[k]] = !shown;
		if (!shown)
			continue;
		const EtxDatum* d = &s_etx.d[i];
		fe_printf_at(s_etx.obj[k][0], "%s", d->number);
		fe_printf_at(s_etx.obj[k][1], "%s", femusic_artist(d->song));
		fe_printf_at(s_etx.obj[k][2], "%s", femusic_title(d->song));
		fe_printf_at(s_etx.obj[k][3], "%s", femusic_album(d->song));
		fe_printf_at(s_etx.obj[k][4], "%.15s", lang_text(etx_playability_hash(d->playability)));
	}
	layout_screen();
}

// Scrollerina::Scroll (move false) and MoveSelected (move true: the selected datum trades places
// with the next one that way): the selected datum steps, the top one follows when it leaves the
// slots, and the lit slot steps unless it is at that end. False at the list's end.
static bool etx_step(int dir, bool move) {
	const int to = s_etx.cur + dir;
	if (to < 0 || to >= FEMUSIC_SONGS)
		return false;
	if (move) {
		const EtxDatum t = s_etx.d[s_etx.cur];
		s_etx.d[s_etx.cur] = s_etx.d[to];
		s_etx.d[to] = t;
	}
	s_etx.cur = to;
	if (dir > 0 && s_etx.cur - s_etx.top + 1 > ETX_SLOTS)
		s_etx.top++;
	if (dir < 0 && s_etx.cur < s_etx.top)
		s_etx.top = s_etx.cur;
	const int slot = s_etx.slot + dir;
	if (slot >= 0 && slot < ETX_SLOTS) {
		etx_slot_script(s_etx.slot, "UnHighlight");
		s_etx.slot = slot;
		etx_slot_script(s_etx.slot, "Highlight");
	}
	return true;
}

// StartSong: a datum that is not off plays (PauseFEMusic("EATRAX_SCREEN"), PlayFEMusic(song)).
static void etx_start_song(const EtxDatum* d) {
	if (d->playability != 0)
		femusic_play_song(d->song);
}

// HandleScrollVertical: not grabbed, the list scrolls; grabbed, the datum moves, the datums are
// numbered again, the list printed, and the new slot (if it changed) gets "Grabbed". Then the
// arrows: UP hidden on the first datum, DOWN on the last, else both shown.
static void etx_vertical(int dir) {
	if (!s_etx.grabbed) {
		if (etx_step(dir, false))
			etx_print();
	} else {
		const int slot = s_etx.slot;
		etx_step(dir, true);
		for (int i = 0; i < FEMUSIC_SONGS; i++)
			etx_number(i);
		etx_print();
		if (slot != s_etx.slot)
			etx_slot_script(s_etx.slot, "Grabbed");
	}
	if (s_etx.cur == 0) {
		fe_set_visible(fe_hash_upper("UP_scrolling_arrow"), false);
	} else if (s_etx.cur == FEMUSIC_SONGS - 1) {
		fe_set_visible(fe_hash_upper("DOWN_scrolling_arrow"), false);
	} else {
		fe_set_visible(fe_hash_upper("UP_scrolling_arrow"), true);
		fe_set_visible(fe_hash_upper("DOWN_scrolling_arrow"), true);
	}
	layout_screen();
}

// HandleScrollHorizontal: the table entry of the selected datum's song gets its playability one
// step (left down from Off to All, right up from All to Off); the datum and its string follow,
// and InitEATraxMasks(force) makes the masks again.
static void etx_horizontal(int dir) {
	EtxDatum* d = &s_etx.d[s_etx.cur];
	int e = FEMUSIC_SONGS - 1;  // retail's search stops on the last entry
	for (int i = 0; i < FEMUSIC_SONGS; i++)
		if (femusic_entry_song(i) == d->song) {
			e = i;
			break;
		}
	int p = femusic_entry_playability(e) + dir;
	if (p < 0)
		p = 3;
	if (p > 3)
		p = 0;
	femusic_set_entry(e, femusic_entry_song(e), p);
	d->playability = (u8)p;
	etx_print();
	femusic_init_masks(true);
	ulog("EATraxScreen: %s - %s: %s", femusic_artist(d->song), femusic_title(d->song),
	     lang_text(etx_playability_hash(p)));
}

// HandleScrollTriggers: the track mode one step (it wraps 0..1) and TrackMode_Type shows it.
static void etx_triggers(int dir) {
	int m = femusic_track_mode() + dir;
	if (m < 0)
		m = 1;
	if (m > 1)
		m = 0;
	femusic_set_track_mode(m);
	fe_set_language_at(fe_find_object(fe_hash_upper("TrackMode_Type")), m == 0 ? ETX_SEQUENTIAL : ETX_RANDOM);
	ulog("EATraxScreen: track mode %s (the stream manager only tests it against 99: no effect on "
	     "what plays, as in retail)", m == 0 ? "SEQUENTIAL" : "RANDOM");
}

// FENG_BUTTON1: GrabSong ("Grab" on the slot), or ReInsertSong ("Release"; the datums' order
// and playabilities become the table, InitEATraxMasks(force)).
static void etx_grab(void) {
	if (!s_etx.grabbed) {
		etx_slot_script(s_etx.slot, "Grab");
		s_etx.grabbed = true;
		ulog("EATraxScreen: grabbed %s - %s", femusic_artist(s_etx.d[s_etx.cur].song),
		     femusic_title(s_etx.d[s_etx.cur].song));
		return;
	}
	etx_slot_script(s_etx.slot, "Release");
	s_etx.grabbed = false;
	for (int i = 0; i < FEMUSIC_SONGS; i++)
		femusic_set_entry(i, s_etx.d[i].song, s_etx.d[i].playability);
	femusic_init_masks(true);
	ulog("EATraxScreen: released %s - %s at %d", femusic_artist(s_etx.d[s_etx.cur].song),
	     femusic_title(s_etx.d[s_etx.cur].song), s_etx.cur + 1);
}

// The jukebox until its back. False when the app is closing.
static bool run_eatrax(C3D_RenderTarget* top, C3D_RenderTarget* bot) {
	const u32 skin = opt_get(0x64);
	const char* pkg = k_etxPackages[skin < 4 ? skin : 0];  // PORT: a skin past the table as 0
	if (!load_screen(pkg))
		return true;
	// The ctor: the track mode's name, UP_scrolling_arrow hidden, SetupList, PlayFEMusic(-1).
	memset(&s_etx, 0, sizeof s_etx);
	fe_set_language_at(fe_find_object(fe_hash_upper("TrackMode_Type")),
		femusic_track_mode() == 0 ? ETX_SEQUENTIAL : femusic_track_mode() == 1 ? ETX_RANDOM : 0);
	fe_set_visible(fe_hash_upper("UP_scrolling_arrow"), false);
	static const char* const k_slotObjs[ETX_SLOT_OBJS] = { "TrackNumber_DATA_0", "ArtistName_DATA_0",
		"TrackTitle_DATA_0", "AlbumTitle_DATA_0", "ToggleOnOff_0" };
	char b[32];
	for (int k = 0; k < ETX_SLOTS; k++) {
		for (int j = 0; j < ETX_SLOT_OBJS; j++) {
			snprintf(b, sizeof b, "%s%d", k_slotObjs[j], k + 1);
			s_etx.obj[k][j] = fe_find_object(fe_hash_upper(b));
		}
		snprintf(b, sizeof b, "trax_backing_0%d", k + 1);
		s_etx.backing[k] = fe_find_object(fe_hash_upper(b));
	}
	for (int i = 0; i < FEMUSIC_SONGS; i++) {
		s_etx.d[i].song = femusic_entry_song(i);
		s_etx.d[i].playability = (u8)femusic_entry_playability(i);
		etx_number(i);
	}
	etx_print();
	femusic_start();
	ulog("EATraxScreen: %s, track mode %d, first %s - %s (%s)", pkg, femusic_track_mode(),
	     femusic_artist(s_etx.d[0].song), femusic_title(s_etx.d[0].song),
	     lang_text(etx_playability_hash(s_etx.d[0].playability)));
	bool alive = false, done = false;
	while ((alive = aptMainLoop()) && !done) {
		hidScanInput();
		const u32 raw = fe_keys_down();
		fe_tick();
		// HELP_Generic.fng over it takes the pad (FEngSetControlMask 0 below).
		const u32 down = g_dlg.open ? 0 : raw;
		if (g_dlg.open)
			dialog_frame(raw);
		u32 m;
		int from;
		while (fes_pop_game_message(&g_fes, &m, &from)) {
			if (m == ETX_MSG_INIT) {  // the slot lit, the selected datum's song started
				etx_slot_script(s_etx.slot, "Highlight");
				etx_start_song(&s_etx.d[s_etx.cur]);
			}
		}
		if (down & (KEY_UP | KEY_DOWN)) {  // 0x72619778 / 0x911C0A4B
			fesound_event((down & KEY_DOWN) ? FE_SOUND_MENU_DOWN : FE_SOUND_MENU_UP);
			etx_vertical((down & KEY_DOWN) ? 1 : -1);
			const EtxDatum* d = &s_etx.d[s_etx.cur];
			if (s_etxLastSong != d->song || d->playability != 0)
				etx_start_song(d);
			s_etxLastSong = d->song;
		}
		if (down & (KEY_LEFT | KEY_RIGHT)) {  // 0x9120409E / 0xB5971BF1
			fesound_event((down & KEY_LEFT) ? FE_SOUND_MENU_LEFT : FE_SOUND_MENU_RIGHT);
			etx_horizontal((down & KEY_LEFT) ? -1 : 1);
		}
		if (down & (KEY_L | KEY_R)) {  // 0x5073EF13 / 0xD9FEEC59 (NotifySoundMessage: left / right)
			fesound_event((down & KEY_L) ? FE_SOUND_MENU_LEFT : FE_SOUND_MENU_RIGHT);
			etx_triggers((down & KEY_L) ? -1 : 1);
		}
		if (down & KEY_X)  // FENG_BUTTON1 0xC519BFC0 (the GameCube's X, see pad_glyph)
			etx_grab();
		if (down & KEY_B) {  // 0x911AB364: control mask 0xff, MU_OptionsSelector
			fesound_event(FE_SOUND_MENU_BACK);
			ulog("EATraxScreen: back -- MU_OptionsSelector_PC.fng");
			done = true;
		}
		if (down & KEY_ZL)  // PORT: the help key; BaseNotify's help (every skin's row: 0xF28BC702)
			screen_help("EA_TRAX_Jukebox.fng");
		frame_begin(top, bot);
		draw_backdrop();
		C2D_SceneBegin(bot);
		draw_menu_bg();
		draw_screen();
		dialog_draw();
		frame_end();
	}
	if (g_dlg.open)
		dialog_pop();
	// The dtor: InitEATraxMasks(force), PauseFEMusic("EATRAX_SCREEN") (a stop), PlayFEMusic(-2).
	femusic_init_masks(true);
	femusic_restart();
	return alive;
}

// ---- Options > Credits (TASKS.md #52) ---------------------------------------------------------
// GC Speed.elf: CreditsScreen (ctor 0x800e6de4, NotificationMessage 0x800e6e40, dtor 0x800f5250),
// CreditsScroller (ctor 0x800e69b4, BuildCredits 0x800e6abc, GetMaxY 0x800e6bf0, Tock 0x800e6c78,
// NotificationMessage 0x800e6d30) and CreditsLine (HandleSpecial 0x800e66b4, SetLanguageID
// 0x800e6854, Animate 0x800e68ec, PleaseResetMe 0x800e6970). The PC switches to the same
// Credits.fng (Speed.exe 0x6c23a0) from the selector's Credits button (0xFD8A3B6D, category 9).
// Every "NameLine" String of the package (20 in Credits.fng) is one line; the language's
// CREDITS_LINE_%05d labels are the text, handed out in turn as lines scroll off the top.
// The text is game data (English.bin); nothing of it is in the port.
// Not yet: the ctor's DAT_8033c500 = 9 (its readers not traced). The ctor's r13 -0x7138 = 1
// (FEngStartEPolyOverflows' flag: AddPoly may take more polys) has no counterpart here: this
// renderer has no poly budget.

#define CRED_MAX_LINES 32
#define CRED_MAX_LABELS 5000                  // BuildCredits: i < 5000 (40000-byte array)
#define CRED_START_Y 240.0f                   // 0x80278e4c
#define CRED_SPEED 30.0f                      // 0x80278e18: units a second
#define CRED_RESET_Y (-250.0f)                // 0x80278e1c, and GetMaxY's floor 0x80278e50
#define CRED_STEP 1.0f                        // 0x80278e54: up / down's Tock
#define CRED_SIZE_BIG 1.15f                   // 0x80278e0c
#define CRED_SIZE_SMALL 0.95f                 // 0x80278e10
#define CRED_SIZE_NAME 0.73f                  // 0x80278e14
#define CRED_COLOR_HEADER 0xA0CFE9F2u
#define CRED_COLOR_NAME 0xC8549AB4u
#define CRED_MSG_UP 0x72619778u
#define CRED_MSG_DOWN 0x911C0A4Bu
#define CRED_MSG_BACK 0x911AB364u

static struct {
	u32 hash[CRED_MAX_LABELS];  // +0x0
	int count;                  // +0x4
	int line[CRED_MAX_LINES];   // +0xc the list: the NameLine objects
	int lines;
	int paused;                 // +0x18 (nothing sets it)
	int index;                  // +0x1c the next label handed out
} s_cred;

// FEngGetSize's height for a String (0x801052fc): the size's y times FEngFont::GetTextHeight
// (0x801023b4): one line height, plus the leading and a line height for each '\n' or '^'; a
// trailing break adds no further line unless a glyph the font has follows it.
static float cred_height(int o) {
	const FngWidget* w = &g_screen->widgets[o];
	const FfnFont* f = widget_font(w);
	const char* t = widget_text(w);
	if (!f || !t)
		return 0.0f;
	const float lh = (float)ffn_line_height(f), lead = w->hasLeading ? (float)w->leading : 0.0f;
	float h = 0.0f;
	bool tail = true;
	for (const u8* p = (const u8*)t; *p;) {
		u32 c = 0;
		ssize_t n = decode_utf8(&c, p);
		if (n <= 0) {
			c = *p;
			n = 1;
		}
		p += n;
		FfnGlyph g;
		if (c == '\n' || c == '^') {
			tail = false;
			h += lead + lh;
		} else if (c != '\r' && ffn_glyph(f, c, &g)) {
			tail = true;
		}
	}
	if (tail)
		h += lh;
	return h * fes_data(&g_fes, o)[FES_SIZE + 1];
}

// FEngFont::CalculateYOffset for the line's justification: 0x4 half the height up, 0x8 all of it.
static float cred_y_offset(int o) {
	const FngWidget* w = &g_screen->widgets[o];
	const u32 j = w->hasJustify ? w->justify : 0;
	return (j & 0x4) ? -0.5f * cred_height(o) : (j & 0x8) ? -cred_height(o) : 0.0f;
}

// FEngGetTopLeft / FEngSetTopLeft's y on a String (0x80104bd0 / 0x80104f34): the position plus
// the y offset. Their x is kept (got and set again with the same text it does not move).
static float cred_top(int o) { return fes_data(&g_fes, o)[FES_POS + 1] + cred_y_offset(o); }
static void cred_set_top(int o, float y) { g_fes.obj[o].data[FES_POS + 1] = y - cred_y_offset(o); }

// CreditsLine::HandleSpecial: "$HEADERBIG$" / "$HEADERSMALL$" lines print the rest of the text at
// 1.15 / 0.95 in the header colour; any other line is a name, 0.73 in the name colour, and keeps
// its language hash (false). The font is CONDUITMDITC_TT21I either way, NameLine's own font.
static bool cred_special(int o, u32 hash) {
	char text[260];
	snprintf(text, sizeof text, "%s", lang_text(hash));  // GetLocalizedString(.., 0x100, ..)
	static const struct { const char* tag; float size; } k_tags[] = {
		{ "$HEADERBIG$", CRED_SIZE_BIG }, { "$HEADERSMALL$", CRED_SIZE_SMALL },
	};
	if (text[0] == '$')
		for (size_t k = 0; k < sizeof k_tags / sizeof k_tags[0]; k++) {
			const size_t n = strlen(k_tags[k].tag);
			if (strncmp(text, k_tags[k].tag, n) == 0) {
				gm_set_color(o, CRED_COLOR_HEADER);
				fe_printf_at(o, "%s", text + n);
				g_fes.obj[o].data[FES_SIZE] = g_fes.obj[o].data[FES_SIZE + 1] = k_tags[k].size;
				return true;
			}
		}
	gm_set_color(o, CRED_COLOR_NAME);
	g_fes.obj[o].data[FES_SIZE] = g_fes.obj[o].data[FES_SIZE + 1] = CRED_SIZE_NAME;
	return false;
}

// CreditsLine::SetLanguageID: the line shows label `hash` with its top at y, is made visible, and
// returns its height.
static float cred_set_label(int o, float y, u32 hash) {
	if (!cred_special(o, hash))
		fe_set_language_at(o, hash);
	cred_set_top(o, y);
	g_objInvisible[o] = false;  // FEngSetInvisible, then FEngSetVisible
	return cred_height(o);
}

// CreditsScroller::GetMaxY: the lowest bottom edge of all the lines, at least -250.
static float cred_max_y(void) {
	float y = CRED_RESET_Y;
	for (int k = 0; k < s_cred.lines; k++) {
		const int o = s_cred.line[k];
		const float b = cred_top(o) + cred_height(o);  // FEngGetBottomRight
		if (y < b)
			y = b;
	}
	return y;
}

// CreditsScroller::Tock: each line moves up 30 units a second; one whose top has passed -250
// (PleaseResetMe) takes the next label below the lowest line, the labels wrapping round.
static void cred_tock(float dt) {
	for (int k = 0; k < s_cred.lines; k++) {
		const int o = s_cred.line[k];
		if (!(cred_top(o) < CRED_RESET_Y)) {
			cred_set_top(o, cred_top(o) - dt * CRED_SPEED);  // Animate
			continue;
		}
		const u32 hash = s_cred.hash[s_cred.index++];
		cred_set_label(o, cred_max_y(), hash);
		if (s_cred.count <= s_cred.index)
			s_cred.index = 0;
	}
}

static bool run_credits(C3D_RenderTarget* top, C3D_RenderTarget* bot) {
	if (!load_screen("Credits.fng"))
		return true;
	// The CreditsScroller ctor and BuildCredits.
	memset(&s_cred, 0, sizeof s_cred);
	const u32 nameLine = fe_hash_upper("NameLine");
	for (int i = 0; i < g_screen->widgetCount && s_cred.lines < CRED_MAX_LINES; i++)
		if (g_screen->widgets[i].hasObjHash && g_screen->widgets[i].objHash == nameLine
			&& g_screen->widgets[i].type == FNG_TYPE_STRING)
			s_cred.line[s_cred.lines++] = i;
	char name[24];
	for (int i = 0; i < CRED_MAX_LABELS; i++) {
		snprintf(name, sizeof name, "CREDITS_LINE_%05d", i);  // FEngHashString: bStringHash
		const u32 h = cp_hash(name);
		if (g_langOk && langbin_lookup(&g_lang, h))  // IsLabelInDatabase 0x801b40d4
			s_cred.hash[s_cred.count++] = h;
	}
	if (s_cred.count == 0) {  // PORT: retail would read hash[0] of an empty array
		ulog("CreditsScreen: no CREDITS_LINE_ labels in the language -- the lines stay empty");
		s_cred.lines = 0;
	}
	float y = CRED_START_Y;
	for (int k = 0; k < s_cred.lines; k++) {
		y += cred_set_label(s_cred.line[k], y, s_cred.hash[s_cred.index++]);
		if (s_cred.index >= s_cred.count)  // PORT: fewer labels than lines
			s_cred.index = 0;
	}
	ulog("CreditsScreen: Credits.fng, %d lines, %d labels, the first lines end at y %.1f",
	     s_cred.lines, s_cred.count, (double)y);
	u64 last = osGetTime();
	bool alive = false, done = false;
	while ((alive = aptMainLoop()) && !done) {
		hidScanInput();
		const u32 down = fe_keys_down();
		fe_tick();
		// 0xC98356BA each tick: Tock by the world timestep (PrepareRealTimestep 0x801927f0: the
		// real time since the last frame, r13 -0x550c) unless paused.
		const u64 now = osGetTime();
		float dt = (float)(now - last) / 1000.0f;
		last = now;
		if (dt > 0.1f)  // PORT: as fe_tick, a stall does not jump the scroll
			dt = 0.1f;
		if (s_cred.paused == 0)
			cred_tock(dt);
		if (down & (KEY_UP | KEY_DOWN))  // CRED_MSG_UP / CRED_MSG_DOWN: a one-second step
			cred_tock(CRED_STEP);
		if (down & KEY_B) {  // CRED_MSG_BACK: FEngSwitchPackages MU_OptionsSelector.fng
			fesound_event(FE_SOUND_MENU_BACK);
			ulog("CreditsScreen: back at label %d of %d -- MU_OptionsSelector_PC.fng", s_cred.index,
			     s_cred.count);
			done = true;
		}
		frame_begin(top, bot);
		draw_backdrop();
		C2D_SceneBegin(bot);
		draw_menu_bg();
		draw_screen();
		frame_end();
	}
	return alive;
}

// ---- Options > Saving Options > Save Game / Load Game (TASKS.md #52) --------------------------
// PC-only (the GC saves to the memory card): PCLoadSaveScreen on PC_LoadSave.fng, Speed.exe ctor
// 0x416d10 (vtable 0x6cbcc0, NotificationMessage 0x417290). 0x777b50 = 1 save / 0 load (the
// Saving page's rows). The title (0x03C458C1) gets 0x40E8A107 "Save Game" / 0xAA3F09D8 "Load
// Game" (0x416bb0). Eight slots: button Save_0N (0xA6BADA8E + N-1), label GameID_0N (0x14B7EDC6
// +), date GameDate_0N (0x99CD0E17 +); 0x416fc0 fills them from the slot's header (0x41db70),
// "------------" (0x6cbcd0) in both when there is none. A click on slot N (+0x54 = N-1):
//   save (0x417210): the file there (0x41d0d0) -> GenericDialog "Overwrite Existing Save Game?"
//     0x4E20C880, OK -> 0x7E9D91DB, Cancel -> 0x1234CCC0, Cancel current; else, and on 0x7E9D91DB
//     (+0x64, the tick: 0x416f40), the label entry on GameID (0x41f160, 0x12 bytes); its end
//     0xD03DD189 -> 0x417060 writes the slot with the label (0x41d8a0) and then the autosave
//     ("auto"), refreshes; a failed write -> "Save Failed" 0xA959B6BE, Retry 0x039DF715 ->
//     0x7E9D91DB, Cancel.
//   load (0x4171a0): only when the file is there -> "Any unsaved changes ... continue?" 0xD36620FE,
//     OK -> 0x7E99F40C (0x417160: read the slot 0x41da40, then write the autosave), Cancel; a
//     failed read -> "Load Failed" 0xC1ED97CF, Retry -> 0x7E99F40C, Cancel.
// Back 0x911AB364 (major mode 1 / 8 / 0x10) -> FEngSwitchPackages back (the Options page).
// PORT: the keyboard applet is the label entry (DebugSaveLabel= in nfsug_config.txt stands in for
// it); the D-pad walks the slots, A clicks, B is back, a tap on a slot clicks it.
#define LS_MSG_SAVE_OK  0x7E9D91DBu
#define LS_MSG_LOAD_OK  0x7E99F40Cu
#define LS_MSG_CANCEL   0x1234CCC0u
#define LS_LABEL_RETRY  0x039DF715u

static void ls_fill_slot(int slot) {
	char label[UP_NAME_BYTES + 1], date[UP_DATE_BYTES + 1];
	if (!up_slot_header(g_userProfile.name, slot, label, date) || !label[0]) {
		snprintf(label, sizeof label, "------------");
		snprintf(date, sizeof date, "------------");
	}
	fe_printf_at(fe_find_object(0x14B7EDC6u + (u32)slot), "%s", label);
	fe_printf_at(fe_find_object(0x99CD0E17u + (u32)slot), "%s", date);
}

// 0x41f160's entry (PORT: the keyboard). True with a label.
static bool ls_enter_label(char out[UP_NAME_BYTES]) {
	if (g_dbgSaveLabel[0]) {
		snprintf(out, UP_NAME_BYTES, "%s", g_dbgSaveLabel);
		ulog("PC_LoadSave.fng: label entry -- DebugSaveLabel \"%s\" (test hook) instead of the keyboard", out);
		return true;
	}
	SwkbdState kb;
	char text[UP_NAME_BYTES * 4 + 1];
	swkbdInit(&kb, SWKBD_TYPE_NORMAL, 2, UP_NAME_BYTES - 1);
	swkbdSetHintText(&kb, qr_lang(0x40E8A107u));
	swkbdSetValidation(&kb, SWKBD_NOTEMPTY_NOTBLANK, 0, 0);
	if (swkbdInputText(&kb, text, sizeof text) != SWKBD_BUTTON_CONFIRM || !text[0]) {
		ulog("PC_LoadSave.fng: label entry closed with no label");
		return false;
	}
	snprintf(out, UP_NAME_BYTES, "%.*s", UP_NAME_BYTES - 1, text);
	return true;
}

static void ls_dialog(u32 text, u32 label1, u32 msg1, u32 current) {
	// The PC's config: {text, label 1, message 1, Cancel, message 2, back 1, current}; nothing takes
	// the back message 1, so B just closes it.
	const DialogConfig cfg = { text, label1, msg1, FE_LABEL_CANCEL, current == DLG_BUTTON2 ? LS_MSG_CANCEL : 0, 1,
		current };
	if (dialog_open("GenericDialog.fng", &cfg, NULL))
		ulog("PC_LoadSave.fng: GenericDialog.fng 0x%08lX", (unsigned long)text);
}

// Returns false when the app is closing.
static bool run_loadsave(C3D_RenderTarget* top, C3D_RenderTarget* bot, bool save) {
	if (!load_screen("PC_LoadSave.fng"))
		return true;
	fe_printf_at(fe_find_object(0x03C458C1u), "%s", qr_lang(save ? 0x40E8A107u : 0xAA3F09D8u));
	int button[UP_SLOTS], used = 0;
	for (int k = 0; k < UP_SLOTS; k++) {
		button[k] = fe_find_object(0xA6BADA8Eu + (u32)k);
		ls_fill_slot(k);
		used += up_slot_exists(g_userProfile.name, k);
	}
	int cur = 0;
	if (button[cur] >= 0)
		fes_set_current_button(&g_fes, button[cur]);
	layout_screen();
	ulog("PCLoadSaveScreen: PC_LoadSave.fng, %s, profile \"%s\", %d of %d slots used", save ? "save" : "load",
	     g_userProfile.name, used, UP_SLOTS);
	bool alive = false, done = false;
	int slot = 0;
	while ((alive = aptMainLoop()) && !done) {
		hidScanInput();
		const u32 raw = fe_keys_down();
		fe_tick();
		u32 m;
		int from;
		while (fes_pop_game_message(&g_fes, &m, &from)) {
		}
		const u32 down = g_dlg.open ? 0 : raw;
		u32 msg = g_dlg.open ? dialog_frame(raw) : 0;
		int click = -1;
		if (down & (KEY_UP | KEY_DOWN)) {
			cur = (cur + ((down & KEY_DOWN) ? 1 : UP_SLOTS - 1)) % UP_SLOTS;
			if (button[cur] >= 0)
				fes_set_current_button(&g_fes, button[cur]);
			fesound_event((down & KEY_DOWN) ? FE_SOUND_MENU_DOWN : FE_SOUND_MENU_UP);
		}
		if (down & KEY_A)
			click = cur;
		if (down & KEY_TOUCH) {  // PORT: the PC mouse
			touchPosition t;
			hidTouchRead(&t);
			for (int k = 0; k < UP_SLOTS; k++)
				if (ps_touched(fe_find_object(0x14B7EDC6u + (u32)k), &t, 140.0f, 10.0f)) {
					cur = click = k;
					if (button[k] >= 0)
						fes_set_current_button(&g_fes, button[k]);
				}
		}
		if (click >= 0) {
			fesound_event(FE_SOUND_MENU_SELECT);
			slot = click;
			const bool there = up_slot_exists(g_userProfile.name, slot);
			ulog("PC_LoadSave.fng: slot %d clicked (%s)", slot + 1, there ? "used" : "empty");
			if (save) {
				if (there)
					ls_dialog(0x4E20C880u, FE_LABEL_OK, LS_MSG_SAVE_OK, DLG_BUTTON2);
				else
					msg = LS_MSG_SAVE_OK;
			} else if (there)
				ls_dialog(0xD36620FEu, FE_LABEL_OK, LS_MSG_LOAD_OK, DLG_BUTTON2);
		}
		if (msg == LS_MSG_SAVE_OK) {
			char label[UP_NAME_BYTES];
			if (ls_enter_label(label)) {
				const bool ok = up_write_slot(&g_userProfile, slot, label);
				ulog("PC_LoadSave.fng: slot %d saved as \"%s\" -- %s", slot + 1, label, ok ? "ok" : "FAILED");
				if (ok) {
					up_write_autosave(&g_userProfile);
					ls_fill_slot(slot);
				} else
					ls_dialog(0xA959B6BEu, LS_LABEL_RETRY, LS_MSG_SAVE_OK, DLG_BUTTON1);
			}
		} else if (msg == LS_MSG_LOAD_OK) {
			const bool ok = up_read_slot(&g_userProfile, slot);
			ulog("PC_LoadSave.fng: slot %d loaded -- %s", slot + 1, ok ? "ok" : "FAILED");
			if (ok) {
				up_write_autosave(&g_userProfile);
				ls_fill_slot(slot);
			} else
				ls_dialog(0xC1ED97CFu, LS_LABEL_RETRY, LS_MSG_LOAD_OK, DLG_BUTTON1);
		}
		if (down & KEY_B) {
			fesound_event(FE_SOUND_MENU_BACK);
			ulog("PCLoadSaveScreen: back -- MU_Options_PC.fng (Saving)");
			done = true;
		}
		frame_begin(top, bot);
		draw_backdrop();
		C2D_SceneBegin(bot);
		draw_menu_bg();
		draw_screen();
		dialog_draw();
		frame_end();
	}
	if (g_dlg.open)
		dialog_pop();
	return alive;
}

// ---- Options > Display > Setup Player HUD (TASKS.md #52) -------------------------------------
// GC Speed.elf HUDMenu on MU_OptionsHUD.fng: ctor 0x800e5ea4 (the category 0x8034c500 = 4, then
// every Draw*), NotificationMessage 0x800e5f24, NotifySoundMessage 0x800e6018 (left 1, right 2),
// DrawTitle 0x800e6050, DrawGauges 0x800e60a4, DrawPosition 0x800e6148, DrawLapInfo 0x800e61ec,
// DrawSplitTime 0x800e6290, DrawScore 0x800e6394, Toggle* / ScrollSplitTime 0x800e6438..0x800e663c.
// PC Speed.exe: ctor 0x4d56a9, NotificationMessage 0x4d5be9, draws 0x4d5ca9.., toggles 0x4d5e69..
// The player is r13 -0x5780 (PC 0x72cd08); SwitchToHUDP1 makes it 0, the only one on a 3DS.
enum { HUDM_GAUGES, HUDM_POSITION, HUDM_LAPINFO, HUDM_SPLIT, HUDM_SCORE, HUDM_ROWS };
static const struct {
	u32 button, data;  // left / right on the button (its FEObject +0x10); the value's String
} k_hudMenuRow[HUDM_ROWS] = {
	{ 0x9F6A8DDCu, 0x9F6512F5u }, { 0xE21F6CF5u, 0xE219F20Eu }, { 0x503362A9u, 0x502DE7C2u },
	{ 0xF59A33DBu, 0xF594B8F4u }, { 0x1B150B3Cu, 0x1B0F9055u } };

// Draw*: On 0x63C / Off 0xCCFA; DrawSplitTime: Race Leader 0x6AEE5CCA, Lap Record 0x0988AA9E, Best
// Lap 0x5D645ACD, Last Lap 0x640DB893, Off 0xCCFA (FEngPrintf "%s" of the translated string).
static void hud_menu_draw(int row, int player) {
	static const u32 k_split[5] = { 0x6AEE5CCAu, 0x0988AA9Eu, 0x5D645ACDu, 0x640DB893u, 0x0000CCFAu };
	static const int k_toggle[HUDM_ROWS] = { OPT_HUD_GAUGES, OPT_HUD_POSITION, OPT_HUD_LAPINFO, -1,
		OPT_HUD_SCORE };
	u32 h;
	if (row == HUDM_SPLIT) {
		const int v = g_optSplitTime[player];
		if (v < 0 || v > 4)
			return;  // a value no case prints: the String keeps what it had
		h = k_split[v];
	} else
		h = g_optHud[player][k_toggle[row]] ? 0x0000063Cu : 0x0000CCFAu;
	fe_printf_at(fe_find_object(k_hudMenuRow[row].data), "%s", qr_lang(h));
}

// Returns false when the app is closing.
static bool run_hud_options(C3D_RenderTarget* top, C3D_RenderTarget* bot) {
	if (!load_screen("MU_OptionsHUD.fng"))
		return true;
	const int player = 0;
	// DrawTitle: 0x03C458C1 gets "Setup Player %d HUD" (0xB1DE8511) with the player + 1.
	char title[64];
	snprintf(title, sizeof title, "%s", qr_lang(0xB1DE8511u));
	char* pct = strstr(title, "%d");
	if (pct) {
		char rest[64];
		snprintf(rest, sizeof rest, "%s", pct + 2);
		snprintf(pct, sizeof title - (size_t)(pct - title), "%d%s", player + 1, rest);
	}
	fe_printf_at(fe_find_object(0x03C458C1u), "%s", title);
	for (int r = 0; r < HUDM_ROWS; r++)
		hud_menu_draw(r, player);
	// PORT: up / down walk the buttons top to bottom as the package draws them (Gauges, Position,
	// Lap Info, Split Time, Score; the package lists Split Time second, run 71).
	int order[HUDM_ROWS], n = 0;
	for (int r = 0; r < HUDM_ROWS; r++)
		if (fe_find_object(k_hudMenuRow[r].button) >= 0)
			order[n++] = r;
	int cur = 0;
	if (n)
		fes_set_current_button(&g_fes, fe_find_object(k_hudMenuRow[order[cur]].button));
	layout_screen();
	ulog("HUDMenu: MU_OptionsHUD.fng, %d buttons; gauges %d, position %d, lap info %d, split time %d, "
	     "score %d", n, g_optHud[player][OPT_HUD_GAUGES], g_optHud[player][OPT_HUD_POSITION],
	     g_optHud[player][OPT_HUD_LAPINFO], g_optSplitTime[player], g_optHud[player][OPT_HUD_SCORE]);
	bool alive = false, done = false;
	while ((alive = aptMainLoop()) && !done) {
		hidScanInput();
		const u32 raw = fe_keys_down();
		fe_tick();
		u32 m;
		int from;
		while (fes_pop_game_message(&g_fes, &m, &from)) {
		}
		// HELP_Generic.fng over it takes the pad (FEngSetControlMask 0 below).
		const u32 down = g_dlg.open ? 0 : raw;
		if (g_dlg.open)
			dialog_frame(raw);
		if (n && (down & (KEY_UP | KEY_DOWN))) {
			cur = (cur + ((down & KEY_DOWN) ? 1 : n - 1)) % n;
			fes_set_current_button(&g_fes, fe_find_object(k_hudMenuRow[order[cur]].button));
			fesound_event((down & KEY_DOWN) ? FE_SOUND_MENU_DOWN : FE_SOUND_MENU_UP);
		}
		if (n && (down & (KEY_LEFT | KEY_RIGHT))) {
			// Left 0x9120409E / right 0xB5971BF1 on the current button. A toggle flips either way;
			// ScrollSplitTime: left +1 (4 -> 0), right -1 (0 -> 4).
			const int row = order[cur];
			const bool left = (down & KEY_LEFT) != 0;
			switch (row) {
			case HUDM_GAUGES:   g_optHud[player][OPT_HUD_GAUGES] ^= true; break;
			case HUDM_POSITION: g_optHud[player][OPT_HUD_POSITION] ^= true; break;
			case HUDM_LAPINFO:  g_optHud[player][OPT_HUD_LAPINFO] ^= true; break;
			case HUDM_SCORE:    g_optHud[player][OPT_HUD_SCORE] ^= true; break;
			case HUDM_SPLIT: {
				int v = g_optSplitTime[player] + (left ? 1 : -1);
				g_optSplitTime[player] = v > 4 ? 0 : v < 0 ? 4 : v;
				break;
			}
			}
			hud_menu_draw(row, player);
			fesound_event(left ? FE_SOUND_MENU_LEFT : FE_SOUND_MENU_RIGHT);
			ulog("HUDMenu: gauges %d, position %d, lap info %d, split time %d, score %d",
			     g_optHud[player][OPT_HUD_GAUGES], g_optHud[player][OPT_HUD_POSITION],
			     g_optHud[player][OPT_HUD_LAPINFO], g_optSplitTime[player], g_optHud[player][OPT_HUD_SCORE]);
		}
		if (down & KEY_B) {  // 0x911AB364: FEngSwitchPackages MU_Options.fng
			fesound_event(FE_SOUND_MENU_BACK);
			ulog("HUDMenu: back -- MU_Options_PC.fng (Display)");
			done = true;
		}
		if (down & KEY_ZL)  // BaseNotify's help
			screen_help("MU_OptionsHUD.fng");
		frame_begin(top, bot);
		draw_backdrop();
		C2D_SceneBegin(bot);
		draw_menu_bg();
		draw_screen();
		dialog_draw();
		frame_end();
	}
	if (g_dlg.open)
		dialog_pop();
	return alive;
}

// ---- Options > Display > Configure Graphics Card (TASKS.md #100) ------------------------------
// The PC's two graphics screens (Speed.exe only; the GC has none). The settings are display.h's.
//
// PC_graphics.fng (FRONTB): ctor 0x414c40 (vtable 0x6cbe64), NotificationMessage 0x414f60,
// Refresh 0x414f00, ScrollResolution 0x415120, DrawResolution 0x4151c0. Left / right / select
// on the current button (its hash):
//   DefaultSetting 0xCBBD95E2: any of the three opens GenericDialog.fng {0xF581CB6D, 0x639 ->
//     0xE5707304, 0x541389E5 -> 0x33120188}; 0xE5707304 runs the auto-detect (FUN_00410a00: a
//     benchmark picks the level, then the preset) and Refresh.
//   Customize 0xA936C3A2: select switches to PC_customize_graphics.fng.
//   CardetailOption 0xF81C7981: the slider (CardetailSliderBase_1, bars CardetailSlider_1_1..3,
//     min 1, max 3, step 1; the ctor's value PERFORMANCE + 1, clamped) steps (0x415ba0), then the
//     preset FUN_00410ed0(value - 1) -- on select too. So the slider sets levels 0..2; only the
//     auto-detect gives 3.
//   ResolutionOption 0x823CE9AC: the mode index (from RES) steps through 0..4, wrapping, past the
//     modes the card can't do (0x71b7b0[]); DrawResolution shows Res_0<n + 1>, hides the others.
//     PORT (the user, 2026-11-26): the row picks the top screen's resolution instead -- Auto
//     (800 x 240 with the 3D slider off, 400 x 240 with it on) or 400 x 240 (topres.h); Res_01
//     shows it, the PC's other mode strings stay hidden.
// Back (0x911AB364): RES = the index, then MU_Options_PC.fng.
#define GFX_BTN_DEFAULT    0xCBBD95E2u
#define GFX_BTN_CUSTOMIZE  0xA936C3A2u
#define GFX_BTN_DETAIL     0xF81C7981u
#define GFX_BTN_RES        0x823CE9ACu
#define GFX_MSG_AUTODETECT 0xE5707304u
#define GFX_MSG_NO         0x33120188u

// The PC's slider (cVolSlider, as the Options page's): a base image and bars; Draw shows the
// first (int)(cur / max * (count + 0.05)) bars.
#define GFXS_BARS 4
typedef struct {
	int base, bar[GFXS_BARS], count;
	float min, max, cur, step;
} GfxSlider;

static void gfxs_init(GfxSlider* s, const char* base, const char* prefix, int count, float min,
		float max, float cur) {
	s->base = fe_find_object(fe_hash_upper(base));
	s->count = count < GFXS_BARS ? count : GFXS_BARS;
	for (int k = 0; k < GFXS_BARS; k++) {
		char b[48];
		snprintf(b, sizeof b, "%s%d", prefix, k + 1);
		s->bar[k] = k < s->count ? fe_find_object(fe_hash_upper(b)) : -1;
	}
	s->min = min;
	s->max = max;
	s->step = 1.0f;
	s->cur = cur > max ? max : cur < min ? min : cur;
}

static void gfxs_draw(const GfxSlider* s) {
	const int n = s->max > 0.0f ? (int)(s->cur / s->max * ((float)s->count + 0.05f)) : 0;
	for (int k = 0; k < s->count; k++)
		if (s->bar[k] >= 0)
			g_objInvisible[s->bar[k]] = k >= n;
}

// 0x415ba0 and its siblings: left -step, right +step, clamped to max then min; then Draw.
static void gfxs_scroll(GfxSlider* s, int d) {
	s->cur += (float)d * s->step;
	if (s->cur > s->max)
		s->cur = s->max;
	if (s->cur < s->min)
		s->cur = s->min;
	gfxs_draw(s);
}

// PORT: Res_01 shows the port's choice (display.h's DISPLAY_RES_*); Res_02..05 stay hidden.
static void gfx_res_draw(int res) {
	for (int k = 0; k < 5; k++) {
		char b[16];
		snprintf(b, sizeof b, "Res_%02d", k + 1);
		fe_set_visible(fe_hash_upper(b), k == 0);
	}
	const int o = fe_find_object(fe_hash_upper("Res_01"));
	if (o >= 0)
		fe_printf_at(o, "%s", res == DISPLAY_RES_400 ? "400x240"
			: topres_wide_supported() ? "Auto" : "Auto (400x240)");
}

static bool run_gfx_customize(C3D_RenderTarget* top, C3D_RenderTarget* bot);

// Returns false when the app is closing.
static bool run_gfx_options(C3D_RenderTarget* top, C3D_RenderTarget* bot) {
	// PORT: up / down walk the buttons top to bottom as the package places them.
	static const u32 k_order[] = { GFX_BTN_RES, GFX_BTN_DETAIL, GFX_BTN_CUSTOMIZE, GFX_BTN_DEFAULT };
	const int n = (int)(sizeof k_order / sizeof k_order[0]);
	int cur = 0;
	int res = GFX(RES);
	bool alive = true, done = false, reload = true;
	GfxSlider detail;
	while (alive && !done) {
		if (reload) {  // the ctor, or the package again after Customize's back
			reload = false;
			if (!load_screen("PC_graphics.fng"))
				return true;
			gfxs_init(&detail, "CardetailSliderBase_1", "CardetailSlider_1_", 3, 1.0f, 3.0f,
				(float)(GFX(PERFORMANCE) + 1));
			gfxs_draw(&detail);
			gfx_res_draw(res);
			fes_set_current_button(&g_fes, fe_find_object(k_order[cur]));
			layout_screen();
			char dsc[400];
			display_describe(&g_display, dsc, sizeof dsc);
			ulog("PCGraphicsScreen: PC_graphics.fng, detail %d, mode %d; %s", (int)detail.cur, res, dsc);
		}
		alive = aptMainLoop();
		if (!alive)
			break;
		hidScanInput();
		const u32 raw = fe_keys_down();
		fe_tick();
		u32 m;
		int from;
		while (fes_pop_game_message(&g_fes, &m, &from)) {
		}
		const u32 down = g_dlg.open ? 0 : raw;
		if (g_dlg.open && dialog_frame(raw) == GFX_MSG_AUTODETECT) {
			// FUN_00410a00, then Refresh (0x414f00). PORT: no benchmark; the first-run level.
			display_apply_level(&g_display, DISPLAY_FIRST_RUN_LEVEL);  // RES is left alone
			detail.cur = (float)(GFX(PERFORMANCE) + 1);
			gfxs_scroll(&detail, 0);
			layout_screen();
			ulog("PCGraphicsScreen: default settings -- level %d (PORT: the first-run pick)",
			     DISPLAY_FIRST_RUN_LEVEL);
		}
		if (down & (KEY_UP | KEY_DOWN)) {
			cur = (cur + ((down & KEY_DOWN) ? 1 : n - 1)) % n;
			fes_set_current_button(&g_fes, fe_find_object(k_order[cur]));
			fesound_event((down & KEY_DOWN) ? FE_SOUND_MENU_DOWN : FE_SOUND_MENU_UP);
		}
		const int d = (down & KEY_LEFT) ? -1 : (down & KEY_RIGHT) ? 1 : 0;
		const bool sel = (down & KEY_A) != 0;
		if (d || sel) {
			switch (k_order[cur]) {
			case GFX_BTN_DEFAULT: {
				// PORT: the dialog's back is No (0x33120188).
				const DialogConfig cfg = { 0xF581CB6Du, 0x639u, GFX_MSG_AUTODETECT, 0x541389E5u,
					GFX_MSG_NO, GFX_MSG_NO, DLG_BUTTON1 };
				fesound_event(FE_SOUND_SUMMON_DIALOG);
				dialog_open("GenericDialog.fng", &cfg, NULL);
				break;
			}
			case GFX_BTN_CUSTOMIZE:
				if (sel) {
					fesound_event(FE_SOUND_MENU_SELECT);
					if (!run_gfx_customize(top, bot))
						return false;
					reload = true;
				}
				break;
			case GFX_BTN_DETAIL:
				gfxs_scroll(&detail, d);
				display_apply_level(&g_display, (int)(detail.cur - 1.0f));
				layout_screen();
				if (d)
					fesound_event(d < 0 ? FE_SOUND_SLIDER_LEFT : FE_SOUND_SLIDER_RIGHT);
				ulog("PCGraphicsScreen: detail %d -- preset %ld", (int)detail.cur, (long)GFX(PERFORMANCE));
				break;
			case GFX_BTN_RES:
				// ScrollResolution, PORT: Auto <-> 400 x 240, applied at once (the next frame
				// switches the top screen; topres.h) so the change shows on the backdrop.
				if (d) {
					res = res == DISPLAY_RES_400 ? DISPLAY_RES_AUTO : DISPLAY_RES_400;
					g_display.v[GFX_RES] = res;
					gfx_res_draw(res);
					layout_screen();
					fesound_event(d < 0 ? FE_SOUND_MENU_LEFT : FE_SOUND_MENU_RIGHT);
					ulog("PCGraphicsScreen: resolution %s", res == DISPLAY_RES_400 ? "400 x 240" : "Auto");
				}
				break;
			}
		}
		if (down & KEY_B) {  // 0x911AB364: RES, then MU_Options_PC.fng
			g_display.v[GFX_RES] = res;
			fesound_event(FE_SOUND_MENU_BACK);
			ulog("PCGraphicsScreen: back -- MU_Options_PC.fng (Display)");
			done = true;
		}
		frame_begin(top, bot);
		draw_backdrop();
		C2D_SceneBegin(bot);
		draw_menu_bg();
		draw_screen();
		dialog_draw();
		frame_end();
	}
	if (g_dlg.open)
		dialog_pop();
	return alive;
}

// ---- Options > Controller > Controller Setup: the remappable controls (TASKS.md #116) ----------
// PC_Keyboard_Config.fng (FRONTB), PCControllerConfigScreen: ctor 0x4135b0 (vtable 0x6cbf14),
// NotificationMessage 0x414350, the device tabs 0x413a70, the keys' redraw 0x414680 (0x414830 per
// action and column), the selected key -> action / column 0x414010, the defaults 0x414930.
//   Select (0xC407210) on a key string: 0x414010 marks the action and column, starts the capture
//     (0x407b40) and hides the cursor (+0x1c alpha 0); each tick (0xC98356BA) checks the capture
//     and, once a key came, redraws every key (0x414680) and fades the cursor in again. Select on
//     a device tab (0x414620) switches to that device's package.
//   FENG_BUTTON0 (0xC519BFBF, the pad's Y): GenericDialog.fng {0xF581CB6D, 0x639 -> 0xEFEDCBA0,
//     0x541389E5}, current the first button; 0xEFEDCBA0 puts the device's defaults back (0x414930)
//     and redraws.
//   Back (0x911AB364): MU_Options_PC.fng again.
// PORT (controls.h): one device, the 3DS's buttons -- the keyboard tab names it, the other tabs
// get retail's "disabled" script (0x413a70 does that to the tabs past the devices found). Up /
// down walk the rows top to bottom, left / right the two columns; A captures (the next button
// pressed, START cancels), X clears the key (PORT: "Not Used"), Y the defaults dialog, B back,
// which saves "<name>.controls". START always pauses: the HUD row (ctl_hud_row) has its slot.
static const struct {
	const char* map;  // "<map>_map" / "<map>_map_2"
	int action;       // ControlAction, -1 Pause
} k_ctlRows[] = {
	{ "Steering_L", CTL_STEER_LEFT }, { "Steering_R", CTL_STEER_RIGHT }, { "Throttle", CTL_THROTTLE },
	{ "Brake", CTL_BRAKE }, { "Ebrake", CTL_EBRAKE }, { "Nitro", CTL_NITROUS },
	{ "Shift_up", CTL_SHIFT_UP }, { "Shift_down", CTL_SHIFT_DOWN }, { "Lookback", CTL_LOOK_BACK },
	{ "Cam_change", CTL_CAMERA }, { "Reset", CTL_RESET }, { "Hud_key", CTL_HUD },
};
#define CTL_ROWS ((int)(sizeof k_ctlRows / sizeof k_ctlRows[0]))
#define CTL_MSG_DEFAULTS 0xEFEDCBA0u

static int ctl_cell(int row, int col) {
	char b[40];
	snprintf(b, sizeof b, "%s_map%s", k_ctlRows[row].map, col ? "_2" : "");
	return fe_find_object(fe_hash_upper(b));
}

// 0x414680: every key's text. A capture's cell shows "..." (PORT: the PC hides the cursor).
static void ctl_draw(int capRow, int capCol) {
	for (int r = 0; r < CTL_ROWS; r++) {
		for (int c = 0; c < CONTROLS_COLS; c++) {
			const int o = ctl_cell(r, c);
			if (o < 0)
				continue;
			if (k_ctlRows[r].action < 0)
				fe_printf_at(o, "%s", c == 0 ? "START" : "");
			else if (r == capRow && c == capCol)
				fe_printf_at(o, "...");
			else
				fe_printf_at(o, "%s", controls_button_name(controls_get((ControlAction)k_ctlRows[r].action, c)));
		}
	}
}

static void ctl_hint(bool capturing) {
	const int o = fe_find_object(fe_hash_upper("Description"));
	if (o < 0)
		return;
	g_fes.obj[o].color[3] = 0xff;  // the package's alpha is 0 (the PC fades it in on a key)
	if (capturing)
		fe_printf_at(o, "Press the button for this action (START: cancel)");
	else
		fe_printf_at(o, "A: change  X: clear  Y: defaults  B: back  START pauses");
}

// PORT: retail leaves the HUD hotkey row below the panel (Hud_key_* at y 254, the PC's HUD key
// is fixed) and Pause in the last slot (START here, fixed too). The 3DS's HUD button is
// rebindable, so its row goes one row step below Reset (Reset - Camera change) and Pause goes.
// The label goes a row step below Reset's; each key string keeps its own offset from the label
// (Hud_key's strings sit on the label's y, Reset's 8 lower: their anchors differ).
static void ctl_hud_row(void) {
	static const char* const k_suffix[] = { "_text", "_map", "_map_2" };
	static const char* const k_rows[] = { "Hud_key", "Pause", "Reset", "Cam_change" };
	char a[40];
	int o[3][4];
	for (int k = 0; k < 3; k++)
		for (int r = 0; r < 4; r++) {
			snprintf(a, sizeof a, "%s%s", k_rows[r], k_suffix[k]);
			o[k][r] = fe_find_object(fe_hash_upper(a));
		}
	if (o[0][0] < 0 || o[0][2] < 0 || o[0][3] < 0)
		return;
	const float labelY = g_fes.obj[o[0][0]].data[FES_POS + 1];
	const float rY = g_fes.obj[o[0][2]].data[FES_POS + 1], cY = g_fes.obj[o[0][3]].data[FES_POS + 1];
	const float newY = rY + (rY - cY);
	for (int k = 0; k < 3; k++) {
		if (o[k][0] < 0 || o[k][2] < 0)
			continue;
		float* d = g_fes.obj[o[k][0]].data;
		d[FES_POS] = g_fes.obj[o[k][2]].data[FES_POS];
		d[FES_POS + 1] = newY + (k ? d[FES_POS + 1] - labelY : 0.0f);
		if (o[k][1] >= 0)
			g_objInvisible[o[k][1]] = true;
	}
}

// PORT: the PC's cursor is the mouse pointer object (0x4f65d0, its alpha +0x1c 0 while a key is
// captured); here the selected key's string is tinted instead, the rest keep the package colour.
static s32 s_ctlColor[CTL_ROWS][CONTROLS_COLS][4];
static void ctl_cursor(int row, int col, bool capturing) {
	for (int r = 0; r < CTL_ROWS; r++)
		for (int c = 0; c < CONTROLS_COLS; c++) {
			const int o = ctl_cell(r, c);
			if (o >= 0)  // gm_set_color, as the scripts keep the colour as their base
				gm_set_color(o, (u32)s_ctlColor[r][c][3] << 24 | (u32)s_ctlColor[r][c][2] << 16 |
				                    (u32)s_ctlColor[r][c][1] << 8 | (u32)s_ctlColor[r][c][0]);
		}
	gm_set_color(ctl_cell(row, col), capturing ? 0xFFFF6040u : 0xFFFFE080u);
	fes_set_current_button(&g_fes, ctl_cell(row, col));
}

// Returns false when the app is closing.
static bool run_controls_config(C3D_RenderTarget* top, C3D_RenderTarget* bot) {
	if (!load_screen("PC_Keyboard_Config.fng"))
		return true;
	// 0x413a70: the tabs. PORT: the one device.
	static const char* const k_tabs[] = { "joypad_text", "wheel_text", "device4_text", "device5_text", "device6_text" };
	for (size_t k = 0; k < sizeof k_tabs / sizeof k_tabs[0]; k++) {
		const int o = fe_find_object(fe_hash_upper(k_tabs[k]));
		if (o >= 0) {
			fes_set_script(&g_fes, o, fe_hash_upper("disabled"), true);
			fe_set_visible(fe_hash_upper(k_tabs[k]), false);
		}
	}
	const int kb = fe_find_object(fe_hash_upper("keyboard_text"));
	if (kb >= 0)
		fe_printf_at(kb, "NINTENDO 3DS");
	const int title = fe_find_object(fe_hash_upper("keyboard_config_title"));
	if (title >= 0 && qr_lang(0xB1EE5266u)[0])
		fe_printf_at(title, "%s", qr_lang(0xB1EE5266u));  // the Controller page's row name
	ctl_hud_row();
	for (int r = 0; r < CTL_ROWS; r++)
		for (int c = 0; c < CONTROLS_COLS; c++) {
			const int o = ctl_cell(r, c);
			if (o >= 0)
				memcpy(s_ctlColor[r][c], g_fes.obj[o].color, sizeof s_ctlColor[r][c]);
		}
	int row = 2, col = 0;  // Throttle
	int capRow = -1;
	bool capArmed = false;  // the capture waits for every button to be let go first
	ctl_draw(-1, -1);
	ctl_hint(false);
	ctl_cursor(row, col, capRow >= 0);
	layout_screen();
	char d[480];
	controls_describe(d, sizeof d);
	ulog("PCControllerConfigScreen: PC_Keyboard_Config.fng -- %s", d);
	bool alive = true, done = false;
	while (alive && !done) {
		alive = aptMainLoop();
		if (!alive)
			break;
		hidScanInput();
		const u32 raw = fe_keys_down();
		fe_tick();
		u32 m;
		int from;
		while (fes_pop_game_message(&g_fes, &m, &from)) {
		}
		if (capRow >= 0) {
			// 0x407b40's capture: the real buttons, whatever is bound.
			const u32 held = hidKeysHeld(), down = hidKeysDown();
			if (!capArmed) {
				capArmed = (held & ~KEY_TOUCH) == 0;
			} else if (down & KEY_START) {
				ulog("PCControllerConfigScreen: %s -- capture cancelled",
				     controls_action_key((ControlAction)k_ctlRows[capRow].action));
				capRow = -1;
			} else {
				const int b = controls_button_of(down);
				if (b >= 0) {
					const ControlAction a = (ControlAction)k_ctlRows[capRow].action;
					controls_bind(a, col, b);
					ulog("PCControllerConfigScreen: %s %s -> %s", controls_action_key(a),
					     col ? "secondary" : "primary", controls_button_name(b));
					fesound_event(FE_SOUND_MENU_SELECT);
					capRow = -1;
				}
			}
			if (capRow < 0) {
				ctl_draw(-1, -1);
				ctl_hint(false);
				ctl_cursor(row, col, capRow >= 0);
				layout_screen();
			}
		} else {
			const u32 down = g_dlg.open ? 0 : raw;
			if (g_dlg.open && dialog_frame(raw) == CTL_MSG_DEFAULTS) {
				controls_default();  // 0x414930, then 0x414680
				ctl_draw(-1, -1);
				layout_screen();
				ulog("PCControllerConfigScreen: default settings");
			}
			if (down & (KEY_UP | KEY_DOWN)) {
				do
					row = (row + ((down & KEY_DOWN) ? 1 : CTL_ROWS - 1)) % CTL_ROWS;
				while (k_ctlRows[row].action < 0);
				ctl_cursor(row, col, capRow >= 0);
				fesound_event((down & KEY_DOWN) ? FE_SOUND_MENU_DOWN : FE_SOUND_MENU_UP);
			}
			if (down & (KEY_LEFT | KEY_RIGHT)) {
				col ^= 1;
				ctl_cursor(row, col, capRow >= 0);
				fesound_event((down & KEY_LEFT) ? FE_SOUND_MENU_LEFT : FE_SOUND_MENU_RIGHT);
			}
			if (down & KEY_A) {
				capRow = row;
				capArmed = false;
				ctl_cursor(row, col, true);
				ctl_draw(capRow, col);
				ctl_hint(true);
				layout_screen();
				fesound_event(FE_SOUND_MENU_SELECT);
			}
			if (down & KEY_X) {
				const ControlAction a = (ControlAction)k_ctlRows[row].action;
				controls_bind(a, col, -1);
				ctl_draw(-1, -1);
				layout_screen();
				fesound_event(FE_SOUND_MENU_SELECT);
				ulog("PCControllerConfigScreen: %s %s cleared", controls_action_key(a), col ? "secondary" : "primary");
			}
			if (down & KEY_Y) {  // FENG_BUTTON0 0xC519BFBF
				const DialogConfig cfg = { 0xF581CB6Du, 0x639u, CTL_MSG_DEFAULTS, 0x541389E5u, 0, 0, DLG_BUTTON1 };
				fesound_event(FE_SOUND_SUMMON_DIALOG);
				dialog_open("GenericDialog.fng", &cfg, NULL);
			}
			if (down & KEY_B) {  // 0x911AB364: MU_Options_PC.fng
				fesound_event(FE_SOUND_MENU_BACK);
				if (g_userProfile.named)
					controls_save(g_userProfile.name);
				ulog("PCControllerConfigScreen: back -- MU_Options_PC.fng (Controller)");
				done = true;
			}
		}
		frame_begin(top, bot);
		draw_backdrop();
		C2D_SceneBegin(bot);
		draw_menu_bg();
		draw_screen();
		dialog_draw();
		frame_end();
	}
	if (g_dlg.open)
		dialog_pop();
	return alive;
}

// PC_customize_graphics.fng (GLOBALB): ctor 0x4155b0 (vtable 0x6cbcfc), dtor 0x415930 (the caps'
// clamp FUN_00410ce0), NotificationMessage 0x415970, Fill 0x4160b0 (on 0x361759DE), Apply
// 0x416a40 (on back), Toggle 0x416a10, DrawOnOff 0x4169b0.
// DrawOnOff: option i's on_option_<i + 1> visible and off_option_<i + 1> hidden when its value is
// non-zero, the other way round at 0. Left / right on a toggle row flip its value (select does
// nothing); on a slider row they step the slider. Back: Apply -- each toggle's value, each
// slider's (int) value -- then back to PC_graphics.fng.
// The sliders (cVolSlider, min 0, step 1, max the card's cap): car env map (Carenvmap*, 3 bars),
// road reflection (reflect_freq_*, 2), world detail (WorldGeometry*, 3), car shadow
// (car_shadow_*, 3). PORT: the 3DS has no caps; each max is the option's top value (3, 2, 3, 2)
// and no row is greyed (a cap of 0 greys it on the PC, 0x317ECC0E).
enum { GC_SLIDER_NONE = -1, GC_SLIDER_ENV, GC_SLIDER_REFL, GC_SLIDER_WORLD, GC_SLIDER_SHADOW, GC_SLIDERS };
static const struct {
	u32 button;  // the option's button (its name's hash)
	int key;     // display.h's
	int slider;
} k_gfxCustom[] = {
	{ 0x72E05B95u, GFX_ENVMAP, GC_SLIDER_ENV },           // car_env_option
	{ 0x40F25307u, GFX_WORLDENVMAP, GC_SLIDER_NONE },     // world_env_option
	{ 0xDF815D72u, GFX_SHADOW, GC_SLIDER_SHADOW },        // car_shadow_option
	{ 0x9E8CA9D6u, GFX_HEADLIGHTS, GC_SLIDER_NONE },      // car_headlight_option
	{ 0x99278529u, GFX_CROWD, GC_SLIDER_NONE },           // crowds_option
	{ 0xFF2E6B0Du, GFX_ROADREFLECTION, GC_SLIDER_REFL },  // reflect_frequency_option
	{ 0x8C99B2FDu, GFX_LIGHTSTREAKS, GC_SLIDER_NONE },    // light_trails_option
	{ 0x09B9CF87u, GFX_LIGHTGLOW, GC_SLIDER_NONE },       // light_glow_option
	{ 0x5D2AF1F3u, GFX_FOG, GC_SLIDER_NONE },             // fog_option
	{ 0xD9869C6Cu, GFX_ANIMATEDTEXTURE, GC_SLIDER_NONE }, // anim_texture_option
	{ 0x8DF2A852u, GFX_PARTICLESYSTEMS, GC_SLIDER_NONE }, // part_system_option
	{ 0xAE5C3F41u, GFX_MOTIONBLUR, GC_SLIDER_NONE },      // motion_blur_option
	{ 0x01F86C18u, GFX_CARLOD, GC_SLIDER_NONE },          // car_geometry_option
	{ 0x76C8DACAu, GFX_WORLDLOD, GC_SLIDER_WORLD },       // world_geometry_option
};
#define GC_OPTIONS ((int)(sizeof k_gfxCustom / sizeof k_gfxCustom[0]))

static void gfx_custom_onoff(const s32* val) {
	for (int i = 0; i < GC_OPTIONS; i++) {
		char b[24];
		snprintf(b, sizeof b, "on_option_%02d", i + 1);
		fe_set_visible(fe_hash_upper(b), val[i] != 0);
		snprintf(b, sizeof b, "off_option_%02d", i + 1);
		fe_set_visible(fe_hash_upper(b), val[i] == 0);
	}
}

static bool run_gfx_customize(C3D_RenderTarget* top, C3D_RenderTarget* bot) {
	if (!load_screen("PC_customize_graphics.fng"))
		return true;
	// PORT: up / down walk the rows top to bottom as the package places them. Fog's row is at
	// y 380, below the screen (fog does nothing on the PC: display.h), so it is left out.
	static const int k_order[] = { 0, 1, 2, 3, 12, 4, 13, 5, 6, 7, 9, 10, 11 };
	const int n = (int)(sizeof k_order / sizeof k_order[0]);
	s32 val[GC_OPTIONS];
	for (int i = 0; i < GC_OPTIONS; i++)
		val[i] = g_display.v[k_gfxCustom[i].key];
	GfxSlider sl[GC_SLIDERS];
	gfxs_init(&sl[GC_SLIDER_ENV], "CarenvmapSliderBase_1", "CarenvmapSlider_1_", 3, 0.0f, 3.0f,
		(float)GFX(ENVMAP));
	gfxs_init(&sl[GC_SLIDER_REFL], "reflect_freq_SliderBase_1", "reflect_freq_Slider_1_", 2, 0.0f,
		2.0f, (float)GFX(ROADREFLECTION));
	gfxs_init(&sl[GC_SLIDER_WORLD], "WorldGeometrySliderBase_1", "WorldGeometrySlider_1_", 3, 0.0f,
		3.0f, (float)GFX(WORLDLOD));
	gfxs_init(&sl[GC_SLIDER_SHADOW], "car_shadow_SliderBase_1", "car_shadow_Slider_1_", 3, 0.0f,
		2.0f, (float)GFX(SHADOW));
	for (int s = 0; s < GC_SLIDERS; s++)
		gfxs_draw(&sl[s]);
	gfx_custom_onoff(val);
	int cur = 0;
	fes_set_current_button(&g_fes, fe_find_object(k_gfxCustom[k_order[cur]].button));
	layout_screen();
	ulog("PCCustomizeGraphicsScreen: PC_customize_graphics.fng");
	bool alive = false, done = false;
	while ((alive = aptMainLoop()) && !done) {
		hidScanInput();
		const u32 down = fe_keys_down();
		fe_tick();
		u32 m;
		int from;
		while (fes_pop_game_message(&g_fes, &m, &from)) {
		}
		if (down & (KEY_UP | KEY_DOWN)) {
			cur = (cur + ((down & KEY_DOWN) ? 1 : n - 1)) % n;
			fes_set_current_button(&g_fes, fe_find_object(k_gfxCustom[k_order[cur]].button));
			fesound_event((down & KEY_DOWN) ? FE_SOUND_MENU_DOWN : FE_SOUND_MENU_UP);
		}
		const int d = (down & KEY_LEFT) ? -1 : (down & KEY_RIGHT) ? 1 : 0;
		if (d) {
			const int i = k_order[cur], s = k_gfxCustom[i].slider;
			if (s != GC_SLIDER_NONE) {
				gfxs_scroll(&sl[s], d);
				fesound_event(d < 0 ? FE_SOUND_SLIDER_LEFT : FE_SOUND_SLIDER_RIGHT);
			} else {
				val[i] ^= 1;  // 0x416a10
				gfx_custom_onoff(val);
				fesound_event(d < 0 ? FE_SOUND_MENU_LEFT : FE_SOUND_MENU_RIGHT);
			}
			layout_screen();
		}
		if (down & KEY_B) {  // 0x911AB364: Apply, then back to PC_graphics.fng
			for (int i = 0; i < GC_OPTIONS; i++) {
				const int s = k_gfxCustom[i].slider;
				g_display.v[k_gfxCustom[i].key] = s != GC_SLIDER_NONE ? (s32)sl[s].cur : val[i];
			}
			char dsc[400];
			display_describe(&g_display, dsc, sizeof dsc);
			ulog("PCCustomizeGraphicsScreen: back -- applied; %s", dsc);
			fesound_event(FE_SOUND_MENU_BACK);
			done = true;
		}
		frame_begin(top, bot);
		draw_backdrop();
		C2D_SceneBegin(bot);
		draw_menu_bg();
		draw_screen();
		frame_end();
	}
	return alive;
}

// MU_Main's Options: the selector and its pages until the selector's back. False when the app is
// closing.
static bool run_options(C3D_RenderTarget* top, C3D_RenderTarget* bot) {
	g_majorMode = 0x10;
	for (;;) {
		const int r = run_options_selector(top, bot);
		if (r <= 0)
			return r == 0;
		if (r == 2) {
			if (!run_eatrax(top, bot))
				return false;
			continue;
		}
		if (r == 3) {
			if (!run_credits(top, bot))
				return false;
			continue;
		}
		do {
			if (!run_options_page(top, bot))
				return false;
			// TrailerMovie.fng (TrailerScreen: GC ctor 0x800e4e38, PC 0x4d6010) gives its "Video"
			// movie the trailer's name by 0x735e24 (0: "NASCAR", the one the PC ships); 0x911AB364
			// (back) or 0xC3960EB9 switches to the Options page again (NotificationMessage
			// 0x800e4fa4).
			if (s_optSwitch == OPT_SWITCH_TRAILER && !run_movie_screen(&k_trailerScreen, top, bot))
				return false;
			// HUDMenu's back (0x911AB364) switches to MU_Options.fng again (its ctor set the
			// category, 0x8034c500, to 4: Display).
			if (s_optSwitch == OPT_SWITCH_HUD && !run_hud_options(top, bot))
				return false;
			// PC_graphics.fng's back (0x911AB364) switches to MU_Options_PC.fng again (Display).
			if (s_optSwitch == OPT_SWITCH_GRAPHICS && !run_gfx_options(top, bot))
				return false;
			// PC_Keyboard_Config.fng's back (0x911AB364) switches to MU_Options_PC.fng again.
			if (s_optSwitch == OPT_SWITCH_CONTROLS && !run_controls_config(top, bot))
				return false;
			// PC_LoadSave.fng's back (0x911AB364, major mode 0x10): FEngSwitchPackages back to the
			// Options page (Saving, the category unchanged).
			if ((s_optSwitch == OPT_SWITCH_SAVE || s_optSwitch == OPT_SWITCH_LOAD)
				&& !run_loadsave(top, bot, s_optSwitch == OPT_SWITCH_SAVE))
				return false;
		} while (s_optSwitch != OPT_SWITCH_NONE);
	}
}

// ---- Quick Race: the race-start screens (TASKS.md #67) ----------------------------------------
// GC Speed.elf: MU_Main's Quick Race button (0xDE511657) sets the major mode (DAT_8033c38c) to 2
// and switches to QRModeSelectScreen (GameMainMenuScreen::NotificationMessage 0x800c1774). Then:
// QRModeSelectScreen (MU_QuickRaceModeSelect.fng): ctor 0x800c5288, MaybeMakeGameModeAvailable
//   0x800c54f8, FindRaceMode 0x800c55b8 / 0x800c55ec, BuildModeList 0x800c5620, DrawRaceMode
//   0x800c5b34, NotificationMessage 0x800c5b7c, SetDescriptionText 0x800c5f00.
// QRCarSelectScreen (MU_QuickRaceCarSelect.fng): ctor 0x800c9db0, NotificationMessage 0x800ca770,
//   ChooseTransmission 0x800cad34, ScrollCars 0x800caecc, CanEditCurrentCar, IsCarCustomizable
//   0x800b9170; its car list is MainMenuCarCustomize's (cc_*, below the parts browser).
// QRTrackSelectScreen (MU_QuickRaceTrackSelect.fng): ctor 0x800c8104, FindTrack 0x800c8498,
//   AddTrack 0x800c84dc, CheckUsageFlags 0x800c857c, IsTrackLocked 0x800c85e4, SortTrackList
//   0x800c8644, BuildTrackList 0x800c8764, NewTrackWasSelected 0x800c89a0, RedrawHeader 0x800c89fc,
//   ScrollTracks 0x800c8fa8, DimReverseIcon 0x800c9074, UpdateDimmer 0x800c90e4,
//   NotificationMessage 0x800c93ac; MultiTrackSelector ctor 0x800c7b40 (the tournament's list,
//   hidden for every other race type); SelectableTrack's CalcIdentifier 0x800c7aec, CalcIconHash
//   0x800c7a98, CalcLanguageHash 0x800c7a6c.
// The options: the PC's MU_QuickRaceOptions_PC.fng (Speed.exe: NotificationMessage 0x4b8050,
//   Setup 0x4b8750, ShowSingleOption 0x4b8d50, the circuit's 0x4b8e60; per option a draw and a
//   scroll: laps 0x4b81f0 / 0x4b8560, catch-up 0x4b8310 / 0x4b8650, traffic 0x4b83c0 / 0x4b8690,
//   AI 0x4b84a0 / 0x4b86f0), pushed over the track select. The GC's MU_QuickRaceOptions.fng is the
//   console layout of the same options.
// RaceStarter::StartRace 0x800c4604 and its Setup* (quickrace.h) build the race; start_quick_race
// (quickrace.c) is where the race would load.
// cRaceOptions (cFrontendDatabase::GetOptions(eRaceType)): the PC keeps them in the profile's
// "<name>.opt" (not the .ugd; opt_write / opt_read), from the UserProfile ctor's resets on.

#define QR_MAIN_BUTTON 0xDE511657u // MU_Main's Quick Race
#define QR_MSG_ACCEPT  0x0C407210u
#define QR_MSG_PAD_ACCEPT 0x406415E3u
#define QR_MSG_BACK    0x911AB364u
#define QR_MSG_LEFT    0x9120409Eu
#define QR_MSG_RIGHT   0xB5971BF1u
#define QR_MSG_TICK    0xC98356BAu
#define QR_MSG_BUTTON1 0xC519BFC0u // FENG_BUTTON1 (the GameCube's X)
#define QR_MSG_HELP    0xC519BFC3u
#define QR_OPTS        14

static int g_qrRaceType;     // DAT_8033c508, eRaceType (0 circuit after boot)
static int g_qrD0cc = 1;     // UserProfile +0xc0 (DAT_8031d0cc)
static int g_qrField44 = 1;  // UserProfile +0xd0 (RaceParameters +0x4c)
static s32 g_qrOpts[QR_RACE_TYPES][QR_OPTS]; // cRaceOptions, per race type (words)
static bool g_qrOptsReset;

// The UserProfile ctor's resets: cRaceOptions::Reset 0x800b69c4 (circuit, sprint), cLapKOOptions
// 0x800b6a08, cFreeRunOptions 0x800b6a4c, cTournamentOptions 0x800b6a88, cDragOptions 0x800b6b14,
// cDriftOptions 0x800b6ad4. Words: [0] the cars (player and AI), [2] the track (-1 none yet), [3]
// its direction, [4] the laps, [5] the AI skill, [6] the traffic, [9] the mode is listed, [10]
// catch-up, [0xb] free run's / tournament's races / drag's length.
static void qr_reset_options(void) {
	static const s32 base[11] = { 4, 1, -1, 0, 2, 1, 1, 1, 0, 1, 1 };
	static const s32 freeRun[11] = { 1, 1, -1, 0, -1, 1, 1, 1, 0, 1, 0 };
	static const s32 drift[11] = { 1, 1, -1, 0, 2, 1, 0, 0, 0, 1, 0 };
	static const s32 tournament[11] = { 4, 1, -1, 0, 2, 1, 1, 1, 0, 1, 0 };
	static const s32 drag[11] = { 4, 1, -1, 0, 0, 1, 1, 0, 1, 1, 0 };
	memset(g_qrOpts, 0, sizeof g_qrOpts);
	memcpy(g_qrOpts[QR_CIRCUIT], base, sizeof base);
	memcpy(g_qrOpts[QR_SPRINT], base, sizeof base);
	memcpy(g_qrOpts[QR_LAPKO], base, sizeof base);
	g_qrOpts[QR_LAPKO][4] = 3;
	memcpy(g_qrOpts[QR_FREERUN], freeRun, sizeof freeRun);
	memcpy(g_qrOpts[QR_TOURNAMENT], tournament, sizeof tournament);
	g_qrOpts[QR_TOURNAMENT][0xb] = 3;
	memcpy(g_qrOpts[QR_DRAG], drag, sizeof drag);
	g_qrOpts[QR_DRAG][0xb] = 1;
	g_qrOpts[QR_DRAG][0xd] = 1;
	memcpy(g_qrOpts[QR_DRIFT], drift, sizeof drift);
	g_qrOptsReset = true;
	ulog("QuickRace: cRaceOptions reset (UserProfile ctor / Speed.exe 0x4aa670)");
}

// ---- The options file (TASKS.md #52) ----------------------------------------------------------
// Speed.exe 0x41c7a0 writes the config file "<name>.cfg" (0x41c420: the graphics settings and the
// controller maps; display.c, #100, keeps the lines it does not know) and then the options file "<name>.opt"
// (0x41e200, userprofile.c); 0x41c680 reads them back (0x41e330, then 0x4aac70 with 1). The PC
// runs 0x41c7a0 when a profile is created or loaded (the one held before first), on GarageScreen's
// autosave (0x4c96f0), on the post-race autosave (0x4c41e6) and at exit (0x41c3d0). The .opt
// bytes are the PC UserProfile's (up_opt_offset). s_optImage keeps the last bytes read or
// written, so what the port does not hold yet (the rest of Display and of cAudioSettings, the
// block at +0x294, the tournaments' track lists) goes back out as it came in.
static u8 s_optImage[UP_OPT_SIZE];

static void opt_put(u32 pc, u32 v) {
	wr32le(s_optImage + up_opt_offset(pc), v);
}
static u32 opt_get(u32 pc) {
	return rd32le(s_optImage + up_opt_offset(pc));
}

// The PC's seven cRaceOptions (0x4aa670 resets them; 0x4aac70 reads circuit, sprint, lap KO,
// free run, tournament, drag and drift in that order): 7 words, 4 bytes at +0x1c, then words 8...
static const u16 k_optRaceAt[QR_RACE_TYPES] = { 0xbc, 0xdc, 0xfc, 0x11c, 0x140, 0x1c4, 0x1f0 };
static const u8 k_optRaceWords[QR_RACE_TYPES] = { 8, 8, 8, 9, 0x21, 0xb, 8 };

// g_qrOpts[t][j]'s PC offset: words 0..6, then the four bytes (j 7..10), then word j - 3; 0 past
// the end of that type's options.
static u32 opt_race_field(int t, int j, bool* byte) {
	*byte = j >= 7 && j < 11;
	if (j < 7)
		return k_optRaceAt[t] + 4u * (u32)j;
	if (j < 11)
		return k_optRaceAt[t] + 0x1cu + (u32)(j - 7);
	const int w = j - 3;
	return w < k_optRaceWords[t] ? k_optRaceAt[t] + 4u * (u32)w : 0;
}

// 0x4aaad0: the PC UserProfile 0x7588c4 into the bytes.
static void opt_to_image(void) {
	const UserProfile* up = &g_userProfile;
	if (!g_qrOptsReset)
		qr_reset_options();  // the UserProfile ctor's, as the race screens would
	wr32le(s_optImage, 0);
	memcpy(s_optImage + 4, up->name, 13);
	s_optImage[up_opt_offset(0x11)] = g_optLeaderBoard ? 1 : 0;  // 0x7588d5 (draw 0x4d0570)
	for (int p = 0; p < 2; p++) {  // the HUD toggles 0x7588d6..0x7588dd, the split times 0x7588e4 / e8
		for (int k = 0; k < OPT_HUD_TOGGLES; k++)
			s_optImage[up_opt_offset(0x12 + 2u * (u32)k + (u32)p)] = g_optHud[p][k] ? 1 : 0;
		opt_put(0x20 + 4u * (u32)p, (u32)g_optSplitTime[p]);
	}
	opt_put(0x28, (u32)g_optTrackMap);                             // 0x7588ec
	opt_put(0x2c, g_optMetric ? 1u : 0u);                          // 0x7588f0 (0 MPH, draw 0x4d0400)
	for (int k = 0; k < OPT_VOLS; k++) {                            // 0x7588fc, cAudioSettings
		u32 b;
		memcpy(&b, &g_optVol[k], 4);
		opt_put(0x38 + 4u * (u32)k, b);
	}
	for (int k = 0; k < 4; k++)
		opt_put(0x74 + 4u * (u32)k, (u32)k_optDriveCamPov[k]);      // 0x758938
	opt_put(0x84, (u32)g_optDriveCam);                             // 0x758948
	s_optImage[up_opt_offset(0x8d)] = (u8)g_optJumpCam;            // 0x758951
	opt_put(0x90, (u32)g_qrTransmission);                          // 0x758954
	opt_put(0x98, (u32)g_qrD0cc);                                  // 0x75895c (the drag's, 0x4bcde0)
	opt_put(0xa0, (u32)g_optStability);                            // 0x758964
	opt_put(0xa8, (u32)g_qrField44);                               // 0x75896c (RaceStarter 0x4b4a61)
	s_optImage[up_opt_offset(0xac)] = g_optForceFeedback ? 1 : 0;  // 0x758970
	// EA Trax (femusic.c): the track mode 0x75892c, the masks of the songs still to play this
	// round 0x758930 / 0x758934, the table 0x758b58 (26 x {u32 song, u8 playability, 3 pad}). The
	// jukebox's skin (+0x64, 0x758928) goes back out as it came in.
	opt_put(0x68, (u32)femusic_track_mode());
	opt_put(0x6c, femusic_fe_remaining());
	opt_put(0x70, femusic_ig_remaining());
	for (int i = 0; i < FEMUSIC_SONGS; i++) {
		opt_put(0x294 + 8u * (u32)i, (u32)femusic_entry_song(i));
		s_optImage[up_opt_offset(0x298 + 8u * (u32)i)] = (u8)femusic_entry_playability(i);
	}
	for (int t = 0; t < QR_RACE_TYPES; t++)
		for (int j = 0; j < QR_OPTS; j++) {
			bool byte;
			const u32 pc = opt_race_field(t, j, &byte);
			if (!pc)
				continue;
			if (byte)
				s_optImage[up_opt_offset(pc)] = (u8)g_qrOpts[t][j];
			else
				opt_put(pc, (u32)g_qrOpts[t][j]);
		}
	opt_put(0xeeec, up->autoSave ? 1u : 0u);
}

// 0x4aac70 with 1: the bytes back into the UserProfile, then the sound settings applied (it hands
// +0x5c to the sound driver and +0x38 to EAXSound::UpdateVolumes 0x51cc10).
static void opt_from_image(void) {
	g_optLeaderBoard = s_optImage[up_opt_offset(0x11)] != 0;
	// PORT: an .opt the port wrote before it kept the HUD settings has every toggle of both players
	// 0 (player 2's cannot be changed on a 3DS); that one keeps the defaults.
	bool hudKept = false;
	for (u32 o = 0x12; o <= 0x19; o++)
		hudKept = hudKept || s_optImage[up_opt_offset(o)] != 0;
	for (int p = 0; p < 2 && hudKept; p++) {
		for (int k = 0; k < OPT_HUD_TOGGLES; k++)
			g_optHud[p][k] = s_optImage[up_opt_offset(0x12 + 2u * (u32)k + (u32)p)] != 0;
		const u32 st = opt_get(0x20 + 4u * (u32)p);
		g_optSplitTime[p] = st <= 4 ? (int)st : 0;  // PORT: a value the screen cannot show reads as 0
	}
	const int map = (int)opt_get(0x28);
	// PORT: a mode the screen cannot show reads as 3-D (retail keeps it; ScrollTrackMap 0x4d0760
	// turns any other mode into 3-D on the next press).
	g_optTrackMap = map == 1 || map == 3 || map == 5 || map == 6 ? map : 1;
	g_optMetric = opt_get(0x2c) != 0;
	for (int k = 0; k < OPT_VOLS; k++) {
		const u32 b = opt_get(0x38 + 4u * (u32)k);
		float v;
		memcpy(&v, &b, 4);
		if (v >= 0.0f && v <= 1.0f)  // PORT: a NaN or out-of-range volume is left as it was
			g_optVol[k] = v;
	}
	const int cam = (int)opt_get(0x84);
	g_optDriveCam = cam >= 0 && cam <= 2 ? cam : 0;  // 0x4b47a0 turns 3 into 0; PORT: others too
	g_optJumpCam = s_optImage[up_opt_offset(0x8d)];
	g_qrTransmission = opt_get(0x90) ? 1 : 0;
	g_qrD0cc = (int)opt_get(0x98);
	g_optStability = opt_get(0xa0) ? 1 : 0;
	g_qrField44 = (int)opt_get(0xa8);
	g_optForceFeedback = s_optImage[up_opt_offset(0xac)] != 0;
	// EA Trax. PORT: the table is taken only when it holds each song once with a playability
	// 0..3 (retail copies it as it is); an .opt the port wrote before it kept the table has
	// zeros there, so the profile keeps UserProfile::Default's table.
	bool seen[FEMUSIC_SONGS] = { false }, trax = true;
	for (int i = 0; i < FEMUSIC_SONGS && trax; i++) {
		const u32 song = opt_get(0x294 + 8u * (u32)i);
		const u8 pb = s_optImage[up_opt_offset(0x298 + 8u * (u32)i)];
		trax = song < FEMUSIC_SONGS && !seen[song] && pb <= 3;
		if (trax)
			seen[song] = true;
	}
	if (trax) {
		for (int i = 0; i < FEMUSIC_SONGS; i++)
			femusic_set_entry(i, (int)opt_get(0x294 + 8u * (u32)i),
				s_optImage[up_opt_offset(0x298 + 8u * (u32)i)]);
		femusic_set_track_mode(opt_get(0x68) == 1 ? 1 : 0);  // PORT: other values as SEQUENTIAL
		femusic_set_remaining(opt_get(0x6c), opt_get(0x70));
	} else {
		ulog("Options: the EA Trax table in the .opt is not a whole table -- the default one kept");
	}
	for (int t = 0; t < QR_RACE_TYPES; t++)
		for (int j = 0; j < QR_OPTS; j++) {
			bool byte;
			const u32 pc = opt_race_field(t, j, &byte);
			if (pc)
				g_qrOpts[t][j] = byte ? (s32)s_optImage[up_opt_offset(pc)] : (s32)opt_get(pc);
		}
	g_qrOptsReset = true;
	g_userProfile.autoSave = opt_get(0xeeec) != 0;
	opt_apply_volumes();
}

// 0x41c7a0's options half: the profile's options out to "<name>.opt".
static void opt_write(const char* why) {
	if (!g_userProfile.named) {
		ulog("Options: not written (%s) -- no profile named", why);
		return;
	}
	display_save(g_userProfile.name);  // the config file first, as 0x41c7a0
	opt_to_image();
	const bool ok = up_write_options(g_userProfile.name, s_optImage);
	ulog("Options: \"%s.opt\" %s (%s)", g_userProfile.name, ok ? "written" : "NOT WRITTEN", why);
}

// 0x41c680's options half (0x41e330, 0x4aac70 with 1).
static void opt_read(void) {
	display_load(g_userProfile.name);  // 0x41c680 reads the config file first (TASKS.md #100)
	controls_load(g_userProfile.name);  // PORT (#116): the remappable controls, "<name>.controls"
	if (up_read_options(g_userProfile.name, s_optImage)) {
		opt_from_image();
		ulog("Options: read -- track map %d, %s, leader board %s, volume %.2f, drive camera %d, "
		     "jump cameras %d, %s, stability %s", g_optTrackMap, g_optMetric ? "KM/H" : "MPH",
		     g_optLeaderBoard ? "on" : "off", (double)g_optVol[OPT_VOL_MASTER], g_optDriveCam,
		     g_optJumpCam, g_qrTransmission ? "manual" : "automatic", g_optStability ? "off" : "on");
	}
}

// GetTranslatedString: the language string, "" when there is none.
static const char* qr_lang(u32 hash) {
	const char* t = g_langOk ? langbin_lookup(&g_lang, hash) : NULL;
	return t ? t : "";
}

// FEObject flag 0x1 is FEng's own invisible bit (the one FEngSetInvisible / FEngSetVisible set and
// clear); MU_QuickRaceOptions_PC.fng authors it on the rows' strings and arrows, which
// ShowSingleOption makes visible. PORT: load_screen does not read it, so the Quick Race packages
// apply it here.
static void qr_apply_invisible_flags(void) {
	for (int i = 0; g_screen && i < g_screen->widgetCount; i++)
		if (g_screen->widgets[i].hasFlags && (g_screen->widgets[i].flags & 1u))
			g_objInvisible[i] = true;
}

// FEngPopPackage("GarageMain.fng"): the inverse of gm_push.
static void gm_pop(void) {
	if (!s_gm.pushed)
		return;
	const int was = g_layer;
	g_layer = GM_LAYER;
	free(g_screen);
	g_screen = NULL;
	g_layer = was;
	s_gm.pushed = false;
	ulog("GarageMain.fng popped");
}

static struct {
	const char* next; // the package FEngSwitchPackages goes to (ends the screen's loop)
} s_qr;

// ---- QRModeSelectScreen ----

typedef struct {        // a RaceMode node (BuildModeList's 0x20-byte list entries)
	int type;           // +0x08 eRaceType
	int state;          // +0x0c 0 available, 1 no tracks (MaybeMakeGameModeAvailable)
	u32 desc;           // +0x14 the description's language hash
	u32 label;          // the button's language hash
	int obj;            // +0x1c's object: the Mode_N string, its button
} QrMode;

static struct {
	QrMode mode[8];
	int count, cur;
	int desc;           // +0x48 Description (0x446044e3)
} s_qrm;

static int qrm_find_type(int type) {
	for (int k = 0; k < s_qrm.count; k++)
		if (s_qrm.mode[k].type == type)
			return k;
	return 0;
}

static int qrm_find_obj(int obj) {
	for (int k = 0; k < s_qrm.count; k++)
		if (s_qrm.mode[k].obj == obj)
			return k;
	return -1;
}

// DrawRaceMode 0x800c5b34 (= SetDescriptionText 0x800c5f00): the race type's description.
static void qrm_draw_race_mode(void) {
	if (s_qrm.count && s_qrm.desc >= 0)
		fe_set_language_at(s_qrm.desc, s_qrm.mode[qrm_find_type(g_qrRaceType)].desc);
}

// PORT: the PC package's tutorial prompt has the PC's key art (JoyButtons\PC\PC_tutorial.tga,
// PC_tutorial_01 / _02) under DRAG_TUTORIAL / DRIFT_TUTORIAL's "$JOY_EVENT_FENG_BUTTON2$" pad
// icon, which is the console prompt -- the PC art stays hidden so the two do not overlap.
static void qrm_hide_pc_keys(void) {
	fe_set_visible(fe_hash_upper("PC_tutorial_01"), false);
	fe_set_visible(fe_hash_upper("PC_tutorial_02"), false);
}

// BuildModeList 0x800c5620: Mode_1..8 hidden and off, then each listed mode (cRaceOptions [9]) in
// this order takes the next Mode_N -- visible, on -- and MaybeMakeGameModeAvailable 0x800c54f8:
// with no track for it (GetNumTracksAvailableForRaceType 0) the mode is state 1, grey (0xff606060)
// and its button off; then the label. Lap knockout and free run are left out in split screen
// (major mode 4).
static void qrm_build_mode_list(void) {
	static const struct { int type; u32 desc, label; } k_modes[] = {
		{ QR_CIRCUIT, 0xF167C5B0u, 0xD14B7FCDu }, { QR_SPRINT, 0x4467D81Du, 0x817E429Au },
		{ QR_DRAG, 0x330AEF9Bu, 0x8D9A96D8u },    { QR_DRIFT, 0x94690536u, 0x40ED9413u },
		{ QR_LAPKO, 0x33039093u, 0x7019FB10u },   { QR_FREERUN, 0x79C8E073u, 0xCC4E72B1u },
	};
	char b[32];
	for (int n = 1; n <= 8; n++) {
		snprintf(b, sizeof b, "Mode_%d", n);
		fe_set_visible(fe_hash_upper(b), false);
	}
	s_qrm.count = 0;
	char order[200];
	int len = 0;
	order[0] = 0;
	for (size_t k = 0; k < sizeof k_modes / sizeof k_modes[0]; k++) {
		const int t = k_modes[k].type;
		if (!g_qrOpts[t][9] || (g_majorMode == 4 && (t == QR_LAPKO || t == QR_FREERUN)))
			continue;
		if (g_majorMode == 8 && t == QR_FREERUN)  // PORT (#96b): online's Create Game races
			continue;
		snprintf(b, sizeof b, "Mode_%d", s_qrm.count + 1);
		QrMode* m = &s_qrm.mode[s_qrm.count++];
		m->type = t;
		m->desc = k_modes[k].desc;
		m->label = k_modes[k].label;
		m->obj = fe_find_object(fe_hash_upper(b));
		m->state = 0;
		fe_set_visible(fe_hash_upper(b), true);
		const int tracks = ti_num_available(t);
		if (tracks == 0) {
			m->state = 1;
			gm_set_color(m->obj, 0xff606060u);
		}
		fe_set_language_at(m->obj, m->label);
		if (len < (int)sizeof(order) - 40)
			len += snprintf(order + len, sizeof(order) - (size_t)len, " %s(%d tracks)", qr_lang(m->label), tracks);
	}
	ulog("QRModeSelectScreen: %d modes:%s", s_qrm.count, order);
	qrm_hide_pc_keys();
}

static bool s_qrViewerDrift;  // HackHackCoughGamemode 0x803c1308: 6 drift, 5 drag

static void qrm_message(u32 msg, int from) {
	if (msg == FES_MSG_HIGHLIGHT) {
		const int k = qrm_find_obj(from);
		if (k < 0)
			return;
		g_qrRaceType = s_qrm.mode[k].type;
		fe_set_visible(fe_hash_upper("RaceOptions"), true);
		fe_set_visible(fe_hash_upper("OptionsIcon"), true);
		qrm_hide_pc_keys();
		qrm_draw_race_mode();
	} else if (msg == QR_MSG_ACCEPT) {
		const QrMode* m = &s_qrm.mode[s_qrm.cur];
		g_qrRaceType = m->type;
		if (m->state != 0) {
			ulog("QRModeSelectScreen: %s has no track -- stays", qr_lang(m->label));
			return;
		}
		ulog("QRModeSelectScreen: %s -- MU_QuickRaceCarSelect.fng", qr_lang(m->label));
		s_qr.next = "MU_QuickRaceCarSelect.fng";
	} else if (msg == QR_MSG_BACK) {
		s_qr.next = "MU_Main.fng";
	} else if (msg == 0xC519BFC1u) {
		// 0x800c5b7c: on a drag or drift mode, HackHackCoughGamemode (0x803c1308) = the type and
		// MU_UG_MovieTheaterViewer.fng (UndergroundTheatreViewer, docs/retail_theatre.md).
		const int t = s_qrm.mode[s_qrm.cur].type;
		if (t == QR_DRAG || t == QR_DRIFT) {
			s_qrViewerDrift = t == QR_DRIFT;
			ulog("QRModeSelectScreen: %s's movie -- MU_UG_MovieTheaterViewer.fng", qr_lang(s_qrm.mode[s_qrm.cur].label));
			s_qr.next = "MU_UG_MovieTheaterViewer.fng";
		}
	} else if (msg == FE_MSG_INIT_DONE) {
		char b[32];
		for (int n = 1; n <= 8; n++) {
			snprintf(b, sizeof b, "Mode_%d", n);
			fes_set_script(&g_fes, fe_find_object(fe_hash_upper(b)), fe_hash_upper("Idle"), true);
		}
		fes_set_script(&g_fes, g_fes.button, fe_hash_upper("Highlight"), true);
	}
	// The tick's description fade (+0x44) only runs once something sets +0x44, which nothing in
	// the screen does.
}

// FEng's up / down between the buttons that are on (the modes with tracks).
static void qrm_keys(u32 down) {
	if (down & (KEY_UP | KEY_DOWN)) {
		int k = s_qrm.cur;
		for (int n = 0; n < s_qrm.count; n++) {
			k = (k + ((down & KEY_DOWN) ? 1 : s_qrm.count - 1)) % s_qrm.count;
			if (s_qrm.mode[k].state == 0)
				break;
		}
		if (k != s_qrm.cur && s_qrm.mode[k].state == 0) {
			s_qrm.cur = k;
			fes_set_current_button(&g_fes, s_qrm.mode[k].obj);
			fesound_event((down & KEY_DOWN) ? FE_SOUND_MENU_DOWN : FE_SOUND_MENU_UP);
		}
	}
	if (down & KEY_A) {
		fesound_event(FE_SOUND_MENU_SELECT);
		qrm_message(QR_MSG_ACCEPT, s_qrm.mode[s_qrm.cur].obj);
	}
	if (down & KEY_B) {
		fesound_event(FE_SOUND_MENU_BACK);
		qrm_message(QR_MSG_BACK, -1);
	}
	if (down & KEY_L) // PORT: the package's L2 (0xC519BFC1)
		qrm_message(0xC519BFC1u, -1);
	if (down & KEY_ZL) // PORT: the help key ($JOY_EVENT_FENG_HELP$); BaseNotify's help
		screen_help("MU_QuickRaceModeSelect.fng");
}

// The ctor 0x800c5288.
static bool qrm_enter(void) {
	if (!load_screen("MU_QuickRaceModeSelect.fng"))
		return false;
	qr_apply_invisible_flags();
	memset(&s_qrm, 0, sizeof s_qrm);
	// GarageMain_2P.fng is not pushed outside split screen; MU_HorizontalBrowserBack.fng popped.
	hbb_pop();
	char b[32];
	for (int n = 0; n < 3; n++) {
		snprintf(b, sizeof b, "split_screen_%d", n);
		fe_set_visible(fe_hash_upper(b), g_majorMode == 4);
	}
	gm_push();
	gm_send(GM_MSG_SHOW_PKG); // ShowAllCars
	miniworld_set_dramatic_mode(0);
	s_qrm.desc = fe_find_object(0x446044E3u);
	qrm_build_mode_list();
	if (!s_qrm.count)
		return false;
	s_qrm.cur = qrm_find_type(g_qrRaceType);
	g_qrRaceType = s_qrm.mode[s_qrm.cur].type;
	qrm_draw_race_mode();
	fes_set_current_button(&g_fes, s_qrm.mode[s_qrm.cur].obj);
	gm_send(GM_MSG_HIDE_STATS);
	return true;
}

// ---- QRCarSelectScreen ----


static void cc_build_list(const char* who, void (*extras)(void));
static void cc_load_car(void);
static void cc_redraw(void);

// FEPlayerCarDB's customizable config with this handle (FindCustomizableCarByHandle), NULL none.
static u8* qr_customizable_config(u32 handle) {
	u8* db = g_userProfile.state + UP_S_CARDB;
	u32 count = rd32le(db + 0x61d8);
	if (count > CC_MAX_CARS)
		count = CC_MAX_CARS;
	for (u32 i = 0; i < count; i++)
		if (rd32le(db + 0x2038 + i * CP_CONFIG_SIZE + 0x344) == handle)
			return db + 0x2038 + i * CP_CONFIG_SIZE;
	return NULL;
}

// The sponsor cars: FEPlayerCarDB +0x61dc, 16 bytes each {+0 the handle, +4 the preset's hash,
// +8 the major modes' mask, +0xc the style reward (-1 none)}, the count at +0x62cc.
#define QR_MAX_SPONSORS 15
static u8 s_qrSponsorCfg[QR_MAX_SPONSORS][CP_CONFIG_SIZE];

static int qr_sponsor_count(void) {
	const u32 n = rd32le(g_userProfile.state + UP_S_CARDB + 0x62cc);
	return n > QR_MAX_SPONSORS ? QR_MAX_SPONSORS : (int)n;
}

static const u8* qr_sponsor(int k) {
	return g_userProfile.state + UP_S_CARDB + 0x61dc + k * 16;
}

// IsSponsorCarUnlocked 0x800d0f5c: the mask has the major mode, and a style reward's car
// (+0xc >= 1) also needs that reward unlocked (the profile's +0x290 bytes, UserProfile 0) or its
// preset's easter egg (EasterEggs::IsPresetUnlocked; PORT: no easter eggs). PORT: the port's
// unlock-everything switch unlocks them too.
static bool qr_sponsor_unlocked(const u8* e, u32 mode) {
	if (!(rd32le(e + 8) & mode))
		return false;
	const s32 idx = (s32)rd32le(e + 12);
	if (idx < 1)
		return true;
	if (unl_unlock_everything())
		return true;
	return idx < unl_style_reward_count() && g_userProfile.state[UP_S_290 + idx] != 0;
}

// The sponsor car's ride as an FECarConfig (the port's cars are configs): BuildRideForPlayer
// 0x800b9288 -- BuildRideInfoFromPreset(+4) with DUMMY_SKIN1 / DUMMY_WHEEL1, an online sponsor
// car (mask 8) with its eleven upgrade levels (RideInfo +0x08 .. +0x30) at 2 -- then
// MakeRideSponsor 0x800ca44c: car types 3, 6 and 8 get paths 0..8 at level 2 (its three tables,
// copied from 0x80276148, are the same nine pairs) and RebuildPhysicsInfo. +0x338 is the stock
// car's measure (GetStockPerformanceMeasure, the SelectableCar's), +0x344 the sponsor's handle.
// NULL when FRONTB has no such preset or GLOBALB no such car (SponsorCarInfo::GetCarType
// 0x800b8e8c's -1).
static u8* qr_sponsor_config(int k, const u8** infoOut) {
	const u8* e = qr_sponsor(k);
	char car[32];
	const CarPart* parts[CP_NUM_SLOTS];
	if (!cp_resolve_preset_hash(g_frontB, g_frontBLen, rd32le(e + 4), car, parts))
		return NULL;
	u8* cfg = s_qrSponsorCfg[k];
	memset(cfg, 0, CP_CONFIG_SIZE);
	cp_fill_config(cfg, car, parts);
	const u8* info = cp_car_type_info(g_globalB, g_globalBLen, rd32le(cfg + 8));
	if (!info)
		return NULL;
	cfg[0xc] = 0xff;
	u8 spec[RI_SPEC_SIZE];
	memset(spec, 0, sizeof spec);
	s8 perfClass;
	const float stock = ri_rebuild_physics(info, spec, &perfClass);
	const int type = (int)rd32le(info + 0xc50);
	const int levels = rd32le(e + 8) == 8 ? 11 : (type == 3 || type == 6 || type == 8) ? 9 : 0;
	if (levels) {
		memset(spec, 0, sizeof spec);
		for (int p = 0; p < levels; p++)
			wr32le(spec + 4 * p, 2);
		ri_rebuild_physics(info, spec, &perfClass);
	}
	memcpy(cfg + 0x2e0, spec, RI_SPEC_SIZE);
	memcpy(cfg + 0x338, &stock, 4);
	wr32le(cfg + 0x344, rd32le(e));
	if (infoOut)
		*infoOut = info;
	return cfg;
}

// The career car (FECareerManager +0x0) when there is one (+0x1384, IsCarCareerCar 0x800b90b0).
static u8* qr_career_config(void) {
	u8* career = g_userProfile.state + UP_S_CAREER;
	return (career[0x1384] | career[0x1385]) ? career : NULL;
}

// The FECarConfig of the current car (FEPlayerCarDB +0x0), NULL for none: BuildRideForPlayer's
// three kinds -- a customizable car, a sponsor car, the career car.
static u8* qr_current_config(void) {
	const u32 handle = rd32le(g_userProfile.state + UP_S_CARDB);
	u8* cfg = qr_customizable_config(handle);
	if (cfg)
		return cfg;
	for (int k = 0; k < qr_sponsor_count(); k++)
		if (rd32le(qr_sponsor(k)) == handle)
			return qr_sponsor_config(k, NULL);
	u8* career = qr_career_config();
	return career && rd32le(career + 0x344) == handle ? career : NULL;
}

// BuildSelectableCarList 0x800ca034 after the sort: the unlocked sponsor cars (a mask-8 one, the
// online kind, first; the rest after), then the career car, neither sorted.
static void qrc_add_sponsor_and_career_cars(void) {
	int sponsors = 0;
	for (int k = 0; k < qr_sponsor_count() && s_cc.carCount < CC_MAX_LIST; k++) {
		const u8* e = qr_sponsor(k);
		if (!qr_sponsor_unlocked(e, (u32)g_majorMode))
			continue;
		const u8* info = NULL;
		u8* cfg = qr_sponsor_config(k, &info);
		if (!cfg) {
			ulog("QRCarSelectScreen: sponsor car %d's preset 0x%08lx -- no such car", k, (unsigned long)rd32le(e + 4));
			continue;
		}
		const CcCar c = { info, cc_rdf(cfg + 0x338), rd32le(cfg + 0x344), cfg };
		if (rd32le(e + 8) == 8) {
			memmove(&s_cc.car[1], &s_cc.car[0], sizeof(CcCar) * (size_t)s_cc.carCount);
			s_cc.car[0] = c;
			s_cc.carCount++;
		} else
			s_cc.car[s_cc.carCount++] = c;
		sponsors++;
	}
	u8* career = qr_career_config();
	const u8* info = career ? cp_car_type_info(g_globalB, g_globalBLen, rd32le(career + 8)) : NULL;
	if (info && s_cc.carCount < CC_MAX_LIST) {
		u8 spec[RI_SPEC_SIZE];
		memset(spec, 0, sizeof spec);
		s8 perfClass;
		const CcCar c = { info, ri_rebuild_physics(info, spec, &perfClass), rd32le(career + 0x344), career };
		s_cc.car[s_cc.carCount++] = c;
	}
	ulog("QRCarSelectScreen: %d of %d sponsor cars unlocked, %s", sponsors, qr_sponsor_count(),
	     info ? "and the career car" : "no career car");
}

// CanEditCurrentCar: IsCarCustomizable 0x800b9170 on the current car -- an FEPlayerCarDB
// config; the sponsor and career cars are not. ScrollCars shows OptionsIcon and Customize by it.
static bool qrc_can_edit_current_car(void) {
	return qr_customizable_config(rd32le(g_userProfile.state + UP_S_CARDB)) != NULL;
}

static void qrc_draw_edit_icons(void) {
	const bool can = qrc_can_edit_current_car();
	fe_set_visible(fe_hash_upper("OptionsIcon"), can);
	fe_set_visible(fe_hash_upper("Customize"), can);
}

// ScrollCars 0x800caecc: the previous or next car, no wrap; on a change its sound, then (for a
// car that is not traffic, CarTypeInfo +0xc54 == 0) the profile's current car, HackSetCarType and
// the load timer; DrawCarName and the strip.
static void qrc_scroll(u32 msg) {
	const int was = s_cc.cur;
	if (msg == CC_MSG_LEFT && s_cc.cur > 0)
		s_cc.cur--;
	else if (msg == CC_MSG_RIGHT && s_cc.cur + 1 < s_cc.carCount)
		s_cc.cur++;
	qrc_draw_edit_icons();
	if (s_cc.cur == was)
		return;
	fesound_event(msg == CC_MSG_LEFT ? FE_SOUND_BROWSER_LEFT : FE_SOUND_BROWSER_RIGHT);
	if (rd32le(s_cc.car[s_cc.cur].info + 0xc54) == 0) {
		wr32le(g_userProfile.state + UP_S_CARDB, s_cc.car[s_cc.cur].handle);
		gm_set_car_type(s_cc.car[s_cc.cur].info);
		s_cc.loadAt = osGetTime();
	}
	cc_redraw();
	ts_set_desired(&s_cc.ts, s_cc.car[s_cc.cur].handle);
	ulog("QRCarSelectScreen: %s", (const char*)s_cc.car[s_cc.cur].info);
}

// ChooseTransmission 0x800cad34: GenericDialog.fng, "Transmission:" with Auto (0x1A2826E1) and
// Manual (0x5F5E3886), the current one highlighted, no back.
static void qrc_choose_transmission(void) {
	const DialogConfig cfg = { 0x30003D27u, 0x61CB0720u, 0x1A2826E1u, 0x1B3A2485u, 0x5F5E3886u, 0xFFFFFFFFu,
		g_qrTransmission == 0 ? DLG_BUTTON1 : DLG_BUTTON2 };
	fesound_event(FE_SOUND_SUMMON_DIALOG);
	if (dialog_open("GenericDialog.fng", &cfg, NULL))
		ulog("QRCarSelectScreen: ChooseTransmission -- GenericDialog.fng");
}

// NotificationMessage 0x800ca770.
static void qrc_message(u32 msg, int from) {
	(void)from;
	if (msg == CC_MSG_LEFT || msg == CC_MSG_RIGHT) {
		qrc_scroll(msg);
	} else if (msg == QR_MSG_BUTTON1) {
		// SummonModScreen: LaunchPartsBrowser(2, the current car, this package), only for a car
		// CanEditCurrentCar allows.
		if (!qrc_can_edit_current_car())
			return;
		if (s_cc.loadAt)
			cc_load_car();
		fesound_event(14); // MakeFrontendSound 0xe: GetCommonSound has no case for it (silent)
		launch_parts_browser(2, qr_current_config(), "MU_QuickRaceCarSelect.fng");
		s_qr.next = "MU_Garage.fng";
	} else if (msg == QR_MSG_TICK) {
		static u64 last;
		const u64 now = osGetTime();
		float dt = last ? (float)(now - last) / 1000.0f : 0.0f;
		last = now;
		if (dt > 0.1f)
			dt = 0.1f;
		ts_update(&s_cc.ts, dt);
		if (s_cc.loadAt && now - s_cc.loadAt >= CC_IDLE_MS) {
			cc_load_car();
			s_cc.loadAt = 0;
		}
	} else if (msg == QR_MSG_HELP) {
		// The ctor (0x800c9f1c) keeps +0xa0: online (DAT_8033c38c 8) 0x6C40847C, else 0x4A9C06B2.
		const u32 text = g_majorMode == 8 ? 0x6C40847Cu : 0x4A9C06B2u;
		ulog("QRCarSelectScreen: help 0x%08lX", (unsigned long)text);
		help_dialog_open(&text, 1, 0, 0);
	} else if (msg == 0xED5A2448u) {
		g_qrD0cc = 3;
		s_qr.next = "MU_QuickRaceTrackSelect.fng";
	} else if (msg == 0x43211243u) {
		fe_set_visible(0x28EA5749u, true);
	} else if (msg == QR_MSG_BACK) {
		s_qr.next = "MU_QuickRaceModeSelect.fng";
	} else if (msg == 0x5F5E3886u) { // the dialog's Manual
		if (g_qrRaceType == QR_DRAG)
			g_qrD0cc = 1;
		else
			g_qrTransmission = 1;
		s_qr.next = "MU_QuickRaceTrackSelect.fng";
	} else if (msg == 0x1A2826E1u) { // Auto
		g_qrTransmission = 0;
		s_qr.next = "MU_QuickRaceTrackSelect.fng";
	} else if (msg == QR_MSG_ACCEPT || msg == QR_MSG_PAD_ACCEPT) {
		if (s_cc.loadAt) {
			cc_load_car();
			s_cc.loadAt = 0;
		}
		if (g_qrRaceType == QR_DRAG)
			s_qr.next = "MU_QuickRaceTrackSelect.fng";
		else
			qrc_choose_transmission();
	}
	if (s_qr.next && (msg == 0x5F5E3886u || msg == 0x1A2826E1u))
		ulog("QRCarSelectScreen: %s transmission -- MU_QuickRaceTrackSelect.fng", g_qrTransmission ? "manual" : "automatic");
}

static void qrc_keys(u32 down) {
	if (down & KEY_LEFT)
		qrc_message(CC_MSG_LEFT, -1);
	if (down & KEY_RIGHT)
		qrc_message(CC_MSG_RIGHT, -1);
	if (down & KEY_A) {
		fesound_event(FE_SOUND_MENU_SELECT);
		qrc_message(QR_MSG_ACCEPT, -1);
	}
	if (down & KEY_B) {
		fesound_event(FE_SOUND_MENU_BACK);
		qrc_message(QR_MSG_BACK, -1);
	}
	if (down & KEY_X) // FENG_BUTTON1: the GameCube's X (ScannerConfigTable 0x8029e138, see pad_glyph)
		qrc_message(QR_MSG_BUTTON1, -1);
	if (down & KEY_ZL) // PORT: the help key ($JOY_EVENT_FENG_HELP$)
		qrc_message(QR_MSG_HELP, -1);
}

// The ctor 0x800c9db0.
static bool qrc_enter(void) {
	if (!load_screen("MU_QuickRaceCarSelect.fng"))
		return false;
	qr_apply_invisible_flags();
	memset(&s_cc, 0, sizeof s_cc);
	ts_init(&s_cc.ts, "car_thumb3", "car_thumb");
	// FEngSetButtonState(mouse_over_L / _R, off): the PC's mouse arrows (no mouse here).
	const int sel = fe_find_object(CC_SELECT_CAR);
	if (sel >= 0)
		fes_set_current_button(&g_fes, sel);
	hbb_push();
	hbb_send(0x1C2D8258u);
	hbb_send(0x50FE8C15u);
	cc_build_list("QRCarSelectScreen", qrc_add_sponsor_and_career_cars);
	if (!s_cc.carCount) {
		ulog("QRCarSelectScreen: no car -- back to MU_QuickRaceModeSelect.fng");
		return false;
	}
	qrc_draw_edit_icons();
	cc_load_car(); // SetCurrentCarHandle, SetRideInfo
	if (g_majorMode != 4)
		gm_push();
	cc_redraw(); // DrawCarName: the same as MainMenuCarCustomize::Redraw
	miniworld_set_dramatic_mode(4);
	gm_send(GM_MSG_SHOW_STATS);
	gm_send(GM_MSG_LOGO_ON);
	fe_set_language_at(fe_find_object(0x5FD1F82Fu), 0x5ACA5FEBu); // "SELECT CAR"
	s_cc.loadAt = 0;
	return true;
}

// ---- QRTrackSelectScreen ----

#define QRT_MAX_TRACKS 64
#define QRT_TRACK_NAME 0x03C8F634u
#define QRT_LOCK       0xA8A3681Au
#define QRT_BEST       0x8B7E7E2Bu

typedef struct {        // SelectableTrack (0x18 bytes)
	const u8* ti;       // +0x08 its TrackInfo
	int dir;            // +0x14 0 forward, 1 reverse
	bool locked;        // +0x10 !FECareerManager::IsTrackUnlocked
	u32 id;             // CalcIdentifier
} QrTrack;

static struct {
	QrTrack t[QRT_MAX_TRACKS];
	int count, cur;     // +0x44 the current track
	TScroller ts;       // +0x48 ("track_thumb_master", "track_thumb")
	int dimmed;         // +0xa8
	u32 reverseColor;   // +0xac Track_Reverse's colour at the ctor
	u64 dimAt;          // +0xb0
	bool optionsOpen;
} s_qrt;

// IsTrackLocked 0x800c85e4: the node's lock, unless r13-0x73d0 (0 since the ctor) or the track's
// easter egg (EasterEggs::IsTrackUnlocked 0x801b292c, IsEasterEggUnlocked(4): none here).
static bool qrt_locked(const QrTrack* t) {
	return t->locked;
}

static int qrt_number(const QrTrack* t) {
	return ti_number(t->ti);
}

// CalcIdentifier 0x800c7aec / CalcIconHash 0x800c7a98 / CalcLanguageHash 0x800c7a6c:
// bStringHash of "[REVERSE_]TRACK_IMAGE_%d", "[REVERSE_]TRACK_%d_ICON", "[REVERSE_]TRACK_NAME_%d".
static u32 qrt_hash(const QrTrack* t, const char* fwd, const char* rev) {
	char b[48];
	snprintf(b, sizeof b, t->dir == 1 ? rev : fwd, qrt_number(t));
	return cp_hash(b);
}

// SortTrackList 0x800c8644: the sort group (+0xa0: 1 -> 2, 2 -> 4, else 0) plus 8 for reverse; a
// swaps past b only when its key is larger (bubble sort, so stable).
static int qrt_sort_key(const QrTrack* t) {
	const u32 g = ti_sort_group(t->ti);
	return (g == 1 ? 2 : g == 2 ? 4 : 0) + (t->dir == 1 ? 8 : 0);
}

// BuildTrackList 0x800c8764: every TrackInfo the race type has (IsTrackAvailableForRaceType) and
// CheckUsageFlags 0x800c857c passes (no reverse for a track with usage 8 -- the drift tracks;
// the HIN build's extra test is off), forward first, then reverse; sorted; each added to the strip
// with its icon (GENERICPLACEHOLDER when the icon is missing).
static void qrt_build_list(void) {
	s_qrt.count = 0;
	for (int dir = 0; dir < 2; dir++)
		for (int n = 0; n < ti_count() && s_qrt.count < QRT_MAX_TRACKS; n++) {
			const u8* ti = ti_nth(n);
			const int track = ti_number(ti);
			if (!ti_available(track, g_qrRaceType))
				continue;
			if ((ti_flags(ti) & 8u) && dir == 1)
				continue;
			// AddTrack 0x800c84dc: locked = !FECareerManager::IsTrackUnlocked 0x801b6ee8.
			QrTrack t = { ti, dir, false, 0 };
			t.locked = !(unl_unlock_everything() ||
			             career_is_track_unlocked(g_userProfile.state + UP_S_CAREER, track, dir));
			int k = s_qrt.count++;
			while (k > 0 && qrt_sort_key(&s_qrt.t[k - 1]) > qrt_sort_key(&t)) {
				s_qrt.t[k] = s_qrt.t[k - 1];
				k--;
			}
			s_qrt.t[k] = t;
		}
	char order[400];
	int len = 0, missing = 0;
	order[0] = 0;
	for (int k = 0; k < s_qrt.count; k++) {
		QrTrack* t = &s_qrt.t[k];
		t->id = qrt_hash(t, "TRACK_IMAGE_%d", "REVERSE_TRACK_IMAGE_%d");
		const int o = ts_add_node(&s_qrt.ts, t->id, false, true);
		u32 icon = qrt_hash(t, "TRACK_%d_ICON", "REVERSE_TRACK_%d_ICON");
		if (!find_image(icon).tex) {
			icon = cp_hash("GENERICPLACEHOLDER");
			missing++;
		}
		if (o >= 0)
			g_texSet[o] = icon;
		if (len < (int)sizeof(order) - 20)
			len += snprintf(order + len, sizeof(order) - (size_t)len, " %d%s%s", qrt_number(t), t->dir ? "R" : "",
			                t->locked ? "(locked)" : "");
	}
	ulog("QRTrackSelectScreen: %d tracks for race type %d (%d icons missing, %d thumbnails):%s", s_qrt.count,
	     g_qrRaceType, missing, s_qrt.ts.nodeCount, order);
}

// NewTrackWasSelected 0x800c89a0: the race type's options take the track and its direction.
static void qrt_new_track_selected(void) {
	const QrTrack* t = &s_qrt.t[s_qrt.cur];
	g_qrOpts[g_qrRaceType][2] = qrt_number(t);
	g_qrOpts[g_qrRaceType][3] = t->dir;
}

// IntToString2 (Timer::PrintToString's): n digits right to left, a leading zero as a space
// unless `lead`.
static void qr_int_to_string2(char* p, int v, int n, bool lead) {
	for (int k = n - 1; k >= 0; k--) {
		p[k] = (!lead && v % 10 == 0 && v < 10) ? ' ' : (char)('0' + v % 10);
		v /= 10;
	}
}

// Timer::PrintToString 0x80193254 with flags 0: ticks of 1/4000 s as "h:mm:ss", "m:ss.hh" or
// "ss.hh" (0 and 0x7fffffff print as no time).
static void qr_timer_string(char out[16], s32 t) {
	if (t == 0x7fffffff)
		t = 0;
	if (t < 0)
		t = -t;
	const int s = t / 4000, h = s / 3600, m = s % 3600 / 60, sec = s % 60;
	const int hund = ((t % 4000) >> 2) / 10;
	if (h) {
		strcpy(out, "--h:--:--");
		qr_int_to_string2(out, h, 2, false);
		qr_int_to_string2(out + 4, m, 2, true);
		qr_int_to_string2(out + 7, sec, 2, true);
	} else if (m) {
		strcpy(out, "--:--.--");
		qr_int_to_string2(out, m, 2, false);
		qr_int_to_string2(out + 3, sec, 2, true);
		qr_int_to_string2(out + 6, hund, 2, true);
	} else if (sec) {
		strcpy(out, "   --.--");
		qr_int_to_string2(out + 3, sec, 2, false);
		qr_int_to_string2(out + 6, hund, 2, true);
	} else {
		strcpy(out, "    0.--");
		qr_int_to_string2(out + 6, hund, 2, true);
	}
}

// HighScoresDatabase::FindHighScore 0x800b6bb0 (the profile's 0x140 records of 8 bytes: s16
// track, u8 laps, u8 direction, u32 the time in ticks or the drift score).
static const u8* qr_find_high_score(int track, int dir, int laps) {
	const u8* r = g_userProfile.state + UP_S_HISCORES;
	for (int k = 0; k < 0x140; k++, r += 8)
		if (cc_rd16(r) == track && r[3] == dir && r[2] == laps)
			return r;
	return NULL;
}

// RedrawHeader 0x800c89fc.
static void qrt_redraw_header(void) {
	const QrTrack* t = &s_qrt.t[s_qrt.cur];
	// TellTrackScrollerAboutNewTrack (MU_TrackMapScroller.fng's map) -- the package is not pushed.
	fe_set_language_at(fe_find_object(QRT_TRACK_NAME), qrt_hash(t, "TRACK_NAME_%d", "REVERSE_TRACK_NAME_%d"));
	const bool sprint = (ti_flags(t->ti) & TI_USE_SPRINT) != 0;
	char b[64];
	for (int n = 1; n <= 5; n++) {
		snprintf(b, sizeof b, "Sprint_BG_%d", n);
		fe_set_visible(fe_hash_upper(b), sprint);
	}
	fe_set_visible(fe_hash_upper("TrackLength"), sprint);
	if (sprint) {
		// The units (DAT_8031d05c, read at 0x800c8aec; Options > Display): 1 -- the length / 1000
		// and "KMs." (0xBCEA); else / 1600 and "Miles".
		char len[16];
		snprintf(len, sizeof len, "%3.1f", (double)((float)ti_length(t->ti) / (g_optMetric ? 1000.0f : 1600.0f)));
		fe_printf(fe_hash_upper("TrackLength"), "%s %s %s", qr_lang(0x79E8A895u), len,
		          qr_lang(g_optMetric ? 0x0000BCEAu : 0x03458A59u));
	}
	ts_set_desired(&s_qrt.ts, t->id);
	fe_set_visible(fe_hash_upper("Track_Reverse"), t->dir == 1);
	fe_set_visible(QRT_LOCK, qrt_locked(t));
	// The best: the last of FindHighScore(track, direction, laps 0..10) found; with none, the
	// TrackInfo's record. Drift tracks (usage 8) show points and laps.
	const u8* best = NULL;
	for (int laps = 0; laps < 11; laps++) {
		const u8* r = qr_find_high_score(qrt_number(t), t->dir, laps);
		if (r)
			best = r;
	}
	const bool drift = (ti_flags(t->ti) & TI_USE_DRIFT) != 0;
	char line[64], time[16];
	if (!drift) {
		s32 ticks;
		if (best)
			ticks = (s32)rd32le(best + 4);
		else // Timer::SetTime(record / 1000): (int)(s x 4000 + 0.5)
			ticks = (s32)(ti_record_ms(t->ti, t->dir) / 1000.0f * 4000.0f + 0.5f);
		qr_timer_string(time, ticks);
		snprintf(line, sizeof line, "%s %s", qr_lang(0xF2FD350Cu), time);
	} else if (best) {
		snprintf(line, sizeof line, "%s %lu (%d %s)", qr_lang(0xBD13DAD3u), (unsigned long)rd32le(best + 4),
		         (int)(s8)best[2], qr_lang(best[2] == 1 ? 0x5F160315u : 0x0000BF9Cu));
	} else {
		snprintf(line, sizeof line, "%s %lu (%d %s)", qr_lang(0xBD13DAD3u),
		         (unsigned long)ti_drift_score(t->ti, t->dir), 4, qr_lang(0x0000BF9Cu));
	}
	if (!qrt_locked(t)) {
		fe_set_visible(QRT_BEST, true);
		fe_printf(QRT_BEST, "%s", line);
	} else {
		fe_set_visible(QRT_BEST, false);
	}
	ulog("QRTrackSelectScreen: %d %s %s%s, \"%s\"", qrt_number(t), ti_name(t->ti), t->dir ? "reverse" : "forward",
	     qrt_locked(t) ? " (locked)" : "", line);
}

// DimReverseIcon 0x800c9074: Track_Reverse at its colour >> 1 until UpdateDimmer 0x800c90e4 puts
// it back 0.5 s after the last scroll.
static void qrt_dim_reverse_icon(void) {
	if (!s_qrt.dimmed) {
		s_qrt.dimmed = 1;
		gm_set_color(fe_find_object(fe_hash_upper("Track_Reverse")), s_qrt.reverseColor >> 1);
	}
	s_qrt.dimAt = osGetTime();
}

static void qrt_update_dimmer(void) {
	if ((float)(osGetTime() - s_qrt.dimAt) / 1000.0f > 0.5f && s_qrt.dimmed) {
		s_qrt.dimmed = 0;
		gm_set_color(fe_find_object(fe_hash_upper("Track_Reverse")), s_qrt.reverseColor);
	}
}

// ScrollTracks 0x800c8fa8: the previous or next track, no wrap.
static void qrt_scroll(u32 msg) {
	const int was = s_qrt.cur;
	if (msg == QR_MSG_LEFT && s_qrt.cur > 0)
		s_qrt.cur--;
	else if (msg == QR_MSG_RIGHT && s_qrt.cur + 1 < s_qrt.count)
		s_qrt.cur++;
	if (s_qrt.cur == was)
		return;
	fesound_event(msg == QR_MSG_LEFT ? FE_SOUND_BROWSER_LEFT : FE_SOUND_BROWSER_RIGHT);
	qrt_dim_reverse_icon();
	if (!qrt_locked(&s_qrt.t[s_qrt.cur]))
		qrt_new_track_selected();
	qrt_redraw_header();
}

// ---- MultiTrackSelector (the Quick Race tournament's track list, QRTrackSelectScreen +0x84) ----
// GC Speed.elf: ctor 0x800c7b40 (the desired count from cTournamentOptions +0x2c, o[0xb]),
// SetDesiredNumTracks 0x800c7bd4, AddTrack 0x800c7c30, SetHypotheticalTrack 0x800c7d48,
// SetupTournamentTracks 0x800c7d6c, RemoveEndTrack 0x800c7dc8, DrawSlotEmpty 0x800c7f2c,
// DrawTrackInSlot 0x800c7f80, Redraw 0x800c7fe8. The PC's (Speed.exe 0x4b9420.., the screen's
// NotificationMessage 0x4bb2b0 and its multi-track arm 0x4bb1c0) is the same list.
// Unreachable, as in retail: neither BuildModeList (GC 0x800c5620, PC 0x4b7400..) lists the
// tournament (eRaceType 4), so no Quick Race screen ever runs with it; kept for completeness.
#define MTS_MAX 8
static struct {
	int idx[MTS_MAX], laps[MTS_MAX], n;  // the bList: s_qrt.t indices and AddTrack's laps (+0x10)
	int desired;                         // +0xc
	int hyp;                             // +0x10 the hypothetical track (s_qrt.t index), -1 none
	bool confirm;                        // QRTrackSelectScreen +0xa4 (DoMultiTrackConfirm 0x800c9190)
} s_mts;
// cTournamentOptions +0x30: {track, direction, laps} per race (DAT_8031d1d4); the count is o[0xb].
static s32 s_qrTournTracks[MTS_MAX][3];

static void mts_slot_script(int slot, const char* script) {
	char b[24];
	snprintf(b, sizeof b, "MultiTrack_%d", slot + 1);
	const int o = fe_find_object(fe_hash_upper(b));
	if (o >= 0)
		fes_set_script(&g_fes, o, fe_hash_upper(script), true);
}

static int mts_slot_string(int slot) {
	char b[24];
	snprintf(b, sizeof b, "MULTITRACK_%d", slot + 1);  // FEngHashString: bStringHash
	return fe_find_object(cp_hash(b));
}

static void mts_redraw(void) {
	int k = 0;
	for (; k < s_mts.n; k++) {  // DrawTrackInSlot: the track's CalcLanguageHash
		const QrTrack* t = &s_qrt.t[s_mts.idx[k]];
		fe_set_language_at(mts_slot_string(k), qrt_hash(t, "TRACK_NAME_%d", "REVERSE_TRACK_NAME_%d"));
	}
	bool full = false;
	if (s_mts.hyp >= 0) {
		if (s_mts.desired <= k)
			full = true;
		else {
			const QrTrack* t = &s_qrt.t[s_mts.hyp];
			fe_set_language_at(mts_slot_string(k++), qrt_hash(t, "TRACK_NAME_%d", "REVERSE_TRACK_NAME_%d"));
		}
	}
	if (!full)
		for (; k < s_mts.desired; k++)
			fe_printf_at(mts_slot_string(k), "%s", "<empty>");  // DrawSlotEmpty
	for (; k < MTS_MAX; k++)
		fe_printf_at(mts_slot_string(k), "%s", "");
}

static void mts_add(int track, int laps) {
	if (s_mts.n >= MTS_MAX)
		return;
	mts_slot_script(s_mts.n, "UnHighlight");
	s_mts.idx[s_mts.n] = track;
	s_mts.laps[s_mts.n] = laps;
	s_mts.n++;
	mts_slot_script(s_mts.n, "Highlight");
	mts_redraw();
	ulog("MultiTrackSelector: AddTrack %d%s, %d laps -- %d of %d", qrt_number(&s_qrt.t[track]),
	     s_qrt.t[track].dir ? "R" : "", laps, s_mts.n, s_mts.desired);
}

static void mts_remove_end(void) {
	if (s_mts.n <= 0)
		return;
	mts_slot_script(s_mts.n, "UnHighlight");
	s_mts.n--;
	mts_slot_script(s_mts.n, "Highlight");
	mts_redraw();
	ulog("MultiTrackSelector: RemoveEndTrack -- %d of %d", s_mts.n, s_mts.desired);
}

static void mts_set_desired(int d) {
	if (d < s_mts.desired)
		while (d < s_mts.n)
			mts_remove_end();
	s_mts.desired = d;
}

static void mts_set_hypothetical(int track) {
	s_mts.hyp = track;
	mts_redraw();
}

// SetupTournamentTracks: the list into cTournamentOptions (at most 8).
static void mts_setup_tournament_tracks(void) {
	for (int k = 0; k < s_mts.n && k < MTS_MAX; k++) {
		const QrTrack* t = &s_qrt.t[s_mts.idx[k]];
		s_qrTournTracks[k][0] = qrt_number(t);
		s_qrTournTracks[k][1] = t->dir;
		s_qrTournTracks[k][2] = s_mts.laps[k];
	}
}

// HandleMultiTrackMsg 0x800c91ec (the tournament's accept, back and the dialog's cancel).
static void qrt_multi_track_msg(u32 msg) {
	const s32* o = g_qrOpts[QR_TOURNAMENT];
	if (msg == 0x78451234u) {  // the confirm dialog's cancel
		mts_remove_end();
		mts_set_hypothetical(s_qrt.cur);
	} else if (msg == QR_MSG_ACCEPT || msg == QR_MSG_PAD_ACCEPT) {
		if (s_mts.n != s_mts.desired) {
			mts_add(s_qrt.cur, (int)o[4]);  // DAT_8031d1b4: the tournament's laps
			if (s_mts.n != s_mts.desired)
				return;
		}
		s_mts.confirm = true;  // DoMultiTrackConfirm
	} else if (msg == QR_MSG_BACK) {
		if (s_mts.n == 0)
			s_qr.next = "MU_QuickRaceCarSelect.fng";
		else
			mts_remove_end();
	}
}

// ---- the options (MU_QuickRaceOptions_PC.fng, over the track select) ----

enum { QO_LAPS, QO_RACES, QO_CATCHUP, QO_TRAFFIC, QO_AI, QO_ACCEPT };

static struct {
	bool open;
	int kind[10];        // the shown rows' options, in slot order, then QO_ACCEPT
	int obj[10];         // their buttons: Option%dText, then the accept button (0x5B9D88B9)
	int count, cur;
} s_qro;

static void qro_draw_option(int slot) {
	const int kind = s_qro.kind[slot];
	const s32* o = g_qrOpts[g_qrRaceType];
	char b[32];
	snprintf(b, sizeof b, "Option%dTextString", slot + 1);
	const int label = fe_find_object(fe_hash_upper(b));
	snprintf(b, sizeof b, "Option%dData", slot + 1);
	const int data = fe_find_object(fe_hash_upper(b));
	static const u32 k_traffic[4] = { 0x896BCB4Du, 0xB6BD9C95u, 0x907C555Eu, 0xB672F15Au };
	static const u32 k_skill[3] = { 0xDBBB4E8Fu, 0xCAB262DEu, 0xDBBCF37Cu };
	switch (kind) {
	case QO_LAPS: // 0x4b81f0
		fe_set_language_at(label, 0x7675125Bu);
		fe_printf_at(data, "%d", (int)o[4]);
		break;
	case QO_RACES:
		fe_set_language_at(label, 0x379D6C40u);
		fe_printf_at(data, "%d", (int)o[0xb]);
		break;
	case QO_CATCHUP: // 0x4b8310
		fe_set_language_at(label, 0xF002B50Bu);
		fe_set_language_at(data, o[10] ? 0x0000063Cu : 0x0000CCFAu);
		break;
	case QO_TRAFFIC: // 0x4b83c0
		fe_set_language_at(label, 0x896EEC62u);
		fe_set_language_at(data, k_traffic[o[6] & 3]);
		break;
	case QO_AI: // 0x4b84a0
		fe_set_language_at(label, 0x86FBAACCu);
		fe_set_language_at(data, k_skill[o[5] >= 0 && o[5] < 3 ? o[5] : 1]);
		break;
	default:
		break;
	}
}

// The options' scrolls (left -1, right +1, wrapping): laps 1..10, races 3..8, catch-up on/off,
// traffic 0..3, AI skill 0..2.
static void qro_scroll(int slot, int d) {
	s32* o = g_qrOpts[g_qrRaceType];
	switch (s_qro.kind[slot]) {
	case QO_LAPS: o[4] = o[4] + d < 1 ? 10 : o[4] + d > 10 ? 1 : o[4] + d; break;
	case QO_RACES: o[0xb] = o[0xb] + d < 3 ? 8 : o[0xb] + d > 8 ? 3 : o[0xb] + d; break;
	case QO_CATCHUP: o[10] = !o[10]; break;
	case QO_TRAFFIC: o[6] = (o[6] + d + 4) % 4; break;
	case QO_AI: o[5] = (o[5] + d + 3) % 3; break;
	default: return;
	}
	fesound_event(d < 0 ? FE_SOUND_MENU_LEFT : FE_SOUND_MENU_RIGHT);
	qro_draw_option(slot);
}

static void qro_highlight(void) {
	fes_set_current_button(&g_fes, s_qro.obj[s_qro.cur]);
}

// FEngPushPackage(MU_QuickRaceOptions_PC.fng) and Setup 0x4b8750: Option1..9 Text and Data off
// and hidden, then the race type's options, each ShowSingleOption 0x4b8d50 (Text on; Text, Data,
// TextString and the four arrows visible) and drawn.
static void qro_open(void) {
	g_layer = 1;
	if (!load_screen("MU_QuickRaceOptions_PC.fng")) {
		g_layer = 0;
		return;
	}
	qr_apply_invisible_flags();
	fe_set_visible(0xA9464188u, false);
	fe_set_visible(0x13DCCC51u, false);
	char b[40];
	for (int n = 1; n <= 9; n++) {
		snprintf(b, sizeof b, "Option%dText", n);
		fe_set_visible(fe_hash_upper(b), false);
		snprintf(b, sizeof b, "Option%dData", n);
		fe_set_visible(fe_hash_upper(b), false);
	}
	static const int k_rows[QR_RACE_TYPES][6] = {
		{ QO_LAPS, QO_CATCHUP, QO_TRAFFIC, QO_AI, -1 },          // circuit (0x4b8e60)
		{ QO_CATCHUP, QO_TRAFFIC, QO_AI, -1 },                   // sprint
		{ QO_CATCHUP, QO_TRAFFIC, QO_AI, -1 },                   // lap knockout
		{ QO_TRAFFIC, -1 },                                      // free run
		{ QO_LAPS, QO_RACES, QO_CATCHUP, QO_TRAFFIC, QO_AI, -1 }, // tournament
		{ QO_TRAFFIC, QO_AI, -1 },                               // drag
		{ QO_LAPS, QO_AI, -1 },                                  // drift
	};
	static const char* const k_show[] = { "Option%dText", "Option%dData", "Option%dTextString", "Option%d_Arrow_L",
		"Option%d_arrow_r", "Option%d_Arrow_L_Button", "Option%d_Arrow_R_Button" };
	s_qro.count = 0;
	for (int k = 0; k < 6 && k_rows[g_qrRaceType][k] >= 0; k++) {
		const int slot = s_qro.count;
		// PORT (#96b): online's Create Game has no AI, so no AI skill or catch-up row.
		if (g_majorMode == 8 && (k_rows[g_qrRaceType][k] == QO_AI || k_rows[g_qrRaceType][k] == QO_CATCHUP))
			continue;
		s_qro.kind[slot] = k_rows[g_qrRaceType][k];
		for (size_t s = 0; s < sizeof k_show / sizeof k_show[0]; s++) {
			snprintf(b, sizeof b, k_show[s], slot + 1);
			fe_set_visible(fe_hash_upper(b), true);
		}
		snprintf(b, sizeof b, "Option%dText", slot + 1);
		s_qro.obj[slot] = fe_find_object(fe_hash_upper(b));
		qro_draw_option(slot);
		s_qro.count++;
	}
	s_qro.kind[s_qro.count] = QO_ACCEPT;
	s_qro.obj[s_qro.count] = fe_find_object(0x5B9D88B9u);
	s_qro.count++;
	s_qro.cur = 0;
	qro_highlight();
	layout_screen();
	g_layer = 0;
	s_qro.open = true;
	ulog("MU_QuickRaceOptions_PC.fng pushed: %d options for race type %d", s_qro.count - 1, g_qrRaceType);
}

static void qro_pop(void) {
	g_layer = 1;
	free(g_screen);
	g_screen = NULL;
	g_layer = 0;
	s_qro.open = false;
}

static void qr_draw_race_hud(const FfnFont* f, int numDrivers);
static void qr_draw_loading(const FfnFont* f);

// ---- the pause menu (MU_Pause_PC.fng, INGAMEB) -------------------------------------------------
// GC Speed.elf RaceCoordinator::RCStatePauseCallback 0x800220e0: message 1 (pause) runs
// World::BeginPause, TellPlayersToPause 0x80031f84 and FEngStartInteraction("MU_Pause.fng");
// message 2 FEngStopInteraction, TellPlayersToUnPause, World::EndPause; message 6 is the menu's
// choice (RCPostMessage(6, n)): 1 resume, 2 restart (NotifyRestartRace, the start-race screens,
// state 0 then message 8), 3 quit (NotifyExitRaceToFrontend, state 0 then message 10).
// The PC's package is MU_Pause_PC.fng (Speed.exe screen table 0x6f9f3c: ctor 0x4cd5b0 -> 0x4cd660,
// which hides 0xA9464188 / 0x13DCCC51). Setup 0x4cdea0 hides OptionName_1..5, then for modes 2, 3
// and 5 (0x4ce370; the GC's major mode for Quick Race is 2) shows OptionName_1..4 with
// GetLocalizedString (0x59fb80, fallback 0xC01A6F63): 1 "Resume Race" 0xF6601088, 2 "Restart"
// 0x80833FC2 (0x4cdb60), 3 "Options" 0xB34993C9 (0x4cda80), 4 "Leave Race" 0x2086FD56.
// NotificationMessage 0x4cd7b0: INIT (0x35F8620B) on the current button runs its "Highlight"; a
// click (0x0C407210) on OptionName_n runs its handler: 1 (0x4cdc40) resume; 2 (0x4cdcf0)
// MU_PauseConfirm.fng {0xE1A57D51, OK 0x639, 0xE1A57D51, Cancel 0x541389E5, 0, 0x7F9CCC8F,
// button 2}; 3 (0x4cdca0) the options; 4 (0x4cddb0) MU_PauseConfirm.fng {0x7D11E4D1, OK,
// 0x7E9CCC8F, Cancel, 0, 1, button 2}. Back (0xB5AF2461) resumes; the dialog's 0xE1A57D51 restarts,
// its 0x7E9CCC8F quits. A choice first starts the Screen group's (0x798C7EFF) "FadeOut" (0x4ce5f0)
// and acts on the tick (0xC98356BA) once it has run (0x4f6c80: the object's script is FadeOut and
// its time is within its length).
// Options opens MU_PauseOptionsSelector.fng (below). Not yet: the greyed rows (0x4cdb60 greys Restart online,
// 0x4cda80 greys Options on a player flag); the two-player restart text (0xB6583410) and the
// tournament's / career's quit texts (0x0A1048AB, 0x5FCA71B2, 0x7E9CCC8F); retail's back check
// 0x438840. PORT: the D-pad moves between the rows, A clicks, B / START is back, a tap clicks.
enum { PAUSE_NONE, PAUSE_RESUME, PAUSE_RESTART, PAUSE_QUIT };
static struct {
	bool open, fading;
	int row[4], cur, screenObj, choice;
} s_pause;

// 0x4f6c80: `obj`'s current script is `hash` and has not run past its length.
static bool fe_script_running(int obj, u32 hash) {
	if (obj < 0)
		return false;
	const int sc = g_fes.obj[obj].script;
	return sc >= 0 && g_screen->scripts[sc].hash == hash && g_fes.obj[obj].time <= (s32)g_screen->scripts[sc].len;
}

// ---- the pause menu's options (MU_PauseOptionsSelector.fng, MU_PauseOptions_PC.fng) ----------
// MU_Pause_PC's Options (Speed.exe 0x4cdca0) sets the category (0x777cb8; GC DAT_8033c4f8) to -1
// and switches to MU_PauseOptionsSelector.fng: PauseOptionsSelectorMenu (GC ctor 0x800d06b8, PC
// 0x4c2630, vtable 0x6c56b8) makes Debug (and Button_8) unselectable and invisible, and offline
// shows 0xCDA0A66D and makes it a button (online it greys it). Its NotificationMessage (GC
// 0x800d084c): a click (0x0C407210) on Audio 0x0272D751, Camera 0x541307A8, Car 0x00009955,
// Controller 0x7F007E43, Display 0x368A0075 or Hud 0x0000B120 (Debug 0x02A053C6, hidden) sets the
// category 0..5 (7) and pushes the options page (the PC's MU_PauseOptions_PC.fng, screen table
// 0x6f9f50: ctor 0x4bd8a0 -> 0x4bd900, vtable 0x6c56c8, NotificationMessage 0x4bdd10, Setup
// 0x4c0b60); back (0x911AB364) goes to MU_Pause.fng again.
// PauseOptionsMenu (GC 0x800cbab4 / 0x800cef40; the PC's Setup 0x4c0b60) hides rows 1..10 and the
// five sliders, then the category's Setup* shows its rows (SetupSingleButton: OptionName_n,
// OptionText_n and, with a value, OptionData_n; the PC's 0x4c13b0 and 0x4c1470 also the arrows and
// buttons) and DrawOptionTitle puts "MU_PAUSE_<category>" (FEHashUpper) in OptionTitle. Each row's
// name goes in OptionNametext_n ("%s%1d" with "OptionNametext_"), its value in OptionData_n. Left
// (0x9120409E) and right (0xB5971BF1) on OptionName_n run the row's handler, which changes the
// player's own settings live (and the profile's copy), redraws and sounds
// (TranslateLeftRightIntoSound(msg, 10, 11)). Back (0xB5AF2461; the PC's) goes to the selector.
// The rows (one player, offline; GC Setup*):
//   Audio      Master 0xD677FCF8, Music 0x1283F74E, Speech 0x13B655C5: cSliders, 0..1 by 0.1
//              (the PC's be230 / be0c0 / be3a0 set 0x7588fc / 0x758904 / 0x758900 and
//              UpdateVolumes); PORT: their SliderBase_4 / _5 / _3 by where the bases sit (rows 1,
//              2, 3), the ctor's names being lost in the PC decompile.
//   Camera     Favorite Drive Camera 0xCADB45D2 (ScrollDriveCamera 0x800cc5a4: the profile's
//              index 0..2, 0..3 in a drift race, and the player's POV from it, SetCameraMoverPovType
//              when the car has it; DrawDriveCamera prints the player's POV), Jump Cameras
//              0xEE3EA0D4 (Slider_1 on SliderBase_1, as the front end's).
//   Car        Transmission 0x30003D27 (ToggleTransmission 0x800ccd94: the player's RealDriver
//              SetManualTransmission, 0 <-> 1, not the profile), Stability Control 0x15AA8262
//              (ToggleHandling 0x800ccfa4: the player's driving style and the profile's). A drag
//              race has Damage 0x574DD47C alone (DrawDamage: On / Off by DAT_802f571c);
//              PORT: no car damage, so the row shows Off, greyed.
//   Controller Vibration 0x358CDBD4 (the PC's Force Feedback, 0x4bf0c0); PORT: greyed, as the
//              front end's, no rumble on a 3DS.
//   Display    Gauges 0x5E51CAB9 (ToggleGauges 0x800cd65c), then (not in a drag race) the Track
//              Map 0xD67D2086 (ScrollTrackMap 0x800cd7f0, the front end's row). Not here: the PC's
//              row 2 (PC_Customize_Graphics.fng, 0x4bf770; the 3DS has no such settings in a race)
//              and Rearview 0xD02C18BC (a bumper camera's mirror; the port draws none).
//   Hud        by race (SetupHud 0x800cfaac): Split Time 0xE6ADC177 (CycleSplitTime -1 / +1 over
//              0..4), Position 0xB97124D2, Leader Board 0xA9877C52, Lap Info 0xCD432BE5, Score
//              0x51493C59 -- drag: split, position, score; drift: all five; free run: split, lap
//              info on a track without TrackInfo +0x74 bit 4; +0x74 bit 4: split, position, leader
//              board, score; a time trial (RaceParameters +0x24 set): split, position, score;
//              else all five.
// PORT: the D-pad moves and changes (A also changes a row), B goes back, a tap on a selector row
// clicks it; the .opt is written when the options close.
enum { PO_NONE, PO_MASTER, PO_MUSIC, PO_SPEECH, PO_DRIVECAM, PO_JUMPCAM, PO_TRANSMISSION, PO_STABILITY,
	PO_DAMAGE, PO_VIBRATION, PO_GAUGES, PO_TRACKMAP, PO_SPLIT, PO_POSITION, PO_LEADERBOARD, PO_LAPINFO,
	PO_SCORE };
#define PO_ROWS 5
#define PO_CATEGORIES 6
static struct {
	int sub;               // 0 the pause menu, 1 the selector, 2 a category's page
	int category;          // 0 Audio .. 5 Hud
	int selObj[PO_CATEGORIES];
	int row[PO_ROWS], rowObj[PO_ROWS], rows, cur;
	CSlider vol[3];        // Master, Music, Speech
	bool changed;
} s_po;
static const QrRaceEvent* s_pauseEv;  // the race being paused (qr_run_race)

// Copies INGAMEB.BUN's 0x30203 package chunks named `names` (with their headers) into
// g_inGameBRaw, walking the file's chunks without reading the rest.
static void po_collect(FILE* f, u32 o, u32 end, int depth) {
	static const char* const names[] = { "MU_PauseOptionsSelector.fng", "MU_PauseOptions_PC.fng" };
	while (o + 8 <= end) {
		u8 h[8];
		if (fseek(f, (long)o, SEEK_SET) || fread(h, 1, 8, f) != 8)
			return;
		const u32 id = rd32le(h), sz = rd32le(h + 4);
		if (o + 8 + sz > end)
			return;
		if (id == 0x30203u && sz > 0x60) {
			u8 head[0x60];
			if (fread(head, 1, sizeof head, f) == sizeof head && memcmp(head, "FEn\xe7", 4) == 0) {
				for (size_t k = 0; k < sizeof names / sizeof names[0]; k++) {
					if (strncasecmp((const char*)head + 0x28, names[k], 0x38) != 0)
						continue;
					u8* grown = realloc(g_inGameBRaw, g_inGameBRawLen + 8 + sz);
					if (!grown)
						return;
					g_inGameBRaw = grown;
					memcpy(g_inGameBRaw + g_inGameBRawLen, h, 8);
					if (fseek(f, (long)(o + 8), SEEK_SET) == 0 &&
					    fread(g_inGameBRaw + g_inGameBRawLen + 8, 1, sz, f) == sz)
						g_inGameBRawLen += 8 + sz;
				}
			}
		} else if ((id & 0x80000000u) && depth < 6) {
			po_collect(f, o + 8, o + 8 + sz, depth + 1);
		}
		o += 8 + sz;
	}
}

static bool pause_options_load(void) {
	if (g_inGameBRaw)
		return true;
	char path[300];
	game_path(path, sizeof path, "GLOBAL/INGAMEB.BUN");
	FILE* f = fopen(path, "rb");
	if (!f) {
		ulog("MU_PauseOptions: %s missing", path);
		return false;
	}
	fseek(f, 0, SEEK_END);
	const long len = ftell(f);
	po_collect(f, 0, len > 0 ? (u32)len : 0, 0);
	fclose(f);
	ulog("MU_PauseOptions: INGAMEB.BUN's options packages, %lu bytes", (unsigned long)g_inGameBRawLen);
	return g_inGameBRaw != NULL;
}

static void pause_options_free(void) {
	free(g_inGameBRaw);
	g_inGameBRaw = NULL;
	g_inGameBRawLen = 0;
}

static const u32 k_poSelector[PO_CATEGORIES] = { 0x0272D751u, 0x541307A8u, 0x00009955u, 0x7F007E43u, 0x368A0075u,
	0x0000B120u };

static bool po_open_selector(void) {
	g_layer = IG_LAYER;
	if (!pause_options_load() || !load_screen("MU_PauseOptionsSelector.fng")) {
		g_layer = 0;
		return false;
	}
	fe_set_visible(fe_hash_upper("Button_8"), false);
	fe_set_visible(fe_hash_upper("Debug"), false);
	fe_set_visible(0xCDA0A66Du, true);  // offline
	for (int k = 0; k < PO_CATEGORIES; k++)
		s_po.selObj[k] = fe_find_object(k_poSelector[k]);
	if (s_po.category < 0 || s_po.category >= PO_CATEGORIES)
		s_po.category = 0;
	if (s_po.selObj[s_po.category] >= 0)
		fes_set_current_button(&g_fes, s_po.selObj[s_po.category]);
	layout_screen();
	g_layer = 0;
	s_po.sub = 1;
	ulog("MU_PauseOptionsSelector.fng: open (category %d)", s_po.category);
	return true;
}

static bool po_is_drag(void) {
	return s_pauseEv && s_pauseEv->raceType == QR_DRAG;
}

static bool po_is_drift(void) {
	return s_pauseEv && s_pauseEv->raceType == QR_DRIFT;
}

// The rows of category `c` (the GC Setup* above).
static int po_rows_for(int c, int row[PO_ROWS]) {
	int n = 0;
	switch (c) {
	case 0:
		row[n++] = PO_MASTER;
		row[n++] = PO_MUSIC;
		row[n++] = PO_SPEECH;
		break;
	case 1:
		row[n++] = PO_DRIVECAM;
		row[n++] = PO_JUMPCAM;
		break;
	case 2:
		if (po_is_drag()) {
			row[n++] = PO_DAMAGE;
		} else {
			row[n++] = PO_TRANSMISSION;
			row[n++] = PO_STABILITY;
		}
		break;
	case 3:
		row[n++] = PO_VIBRATION;
		break;
	case 4:
		row[n++] = PO_GAUGES;
		if (!po_is_drag())
			row[n++] = PO_TRACKMAP;
		break;
	default: {
		const u32 use = s_pauseEv && s_pauseEv->trackInfo ? rd32le(s_pauseEv->trackInfo + 0x74) : 0;
		row[n++] = PO_SPLIT;
		if (po_is_drag()) {
			row[n++] = PO_POSITION;
			row[n++] = PO_SCORE;
		} else if (s_pauseEv && s_pauseEv->raceType == QR_FREERUN) {
			if (s_pauseEv->trackInfo && !(use & 4))
				row[n++] = PO_LAPINFO;
		} else if (!po_is_drift() && (use & 4)) {
			row[n++] = PO_POSITION;
			row[n++] = PO_LEADERBOARD;
			row[n++] = PO_SCORE;
		} else if (!po_is_drift() && s_pauseEv && s_pauseEv->goalTime != 0 && s_pauseEv->goalTime != 0x7fffffff) {
			row[n++] = PO_POSITION;
			row[n++] = PO_SCORE;
		} else {
			row[n++] = PO_POSITION;
			row[n++] = PO_LEADERBOARD;
			row[n++] = PO_LAPINFO;
			row[n++] = PO_SCORE;
		}
		break;
	}
	}
	return n;
}

static bool po_row_disabled(int row) {
	return row == PO_DAMAGE || (row == PO_VIBRATION && !k_optForceFeedbackDevice);
}

static bool po_row_slider(int row) {
	return row == PO_MASTER || row == PO_MUSIC || row == PO_SPEECH || row == PO_JUMPCAM;
}

static const int k_poVol[3] = { OPT_VOL_MASTER, OPT_VOL_MUSIC, OPT_VOL_SPEECH };

static void po_draw_row(int row, int n) {
	const int name = opt_obj("OptionNametext_%d", n), data = opt_obj("OptionData_%d", n);
	u32 h = 0;
	switch (row) {
	case PO_MASTER:
	case PO_MUSIC:
	case PO_SPEECH: {
		static const u32 k_name[3] = { 0xD677FCF8u, 0x1283F74Eu, 0x13B655C5u };
		fe_set_language_at(name, k_name[row - PO_MASTER]);
		cs_draw(&s_po.vol[row - PO_MASTER]);
		return;
	}
	case PO_DRIVECAM:
		fe_set_language_at(name, 0xCADB45D2u);
		switch (racescene_camera_pov()) {
		case 0: h = 0x0000A618u; break;
		case 1: h = 0x029248F5u; break;
		case 2: h = 0xF7A348FAu; break;
		case 4: h = 0x02A79098u; break;
		default: fe_printf_at(data, "NOT DRAWING ANYTHING"); return;
		}
		break;
	case PO_JUMPCAM:
		fe_set_language_at(name, 0xEE3EA0D4u);
		cs_draw(&s_jumpSlider);
		return;
	case PO_TRANSMISSION:
		fe_set_language_at(name, 0x30003D27u);
		h = racescene_manual() ? 0x1B3A2485u : 0x61CB0720u;
		break;
	case PO_STABILITY:
		fe_set_language_at(name, 0x15AA8262u);
		h = g_optStability == 0 ? 0xE7286E8Du : 0x9B3A5569u;
		break;
	case PO_DAMAGE:
		fe_set_language_at(name, 0x574DD47Cu);
		h = 0x0000CCFAu;
		break;
	case PO_VIBRATION:
		fe_set_language_at(name, 0x358CDBD4u);
		h = g_optForceFeedback ? 0x0000063Cu : 0x0000CCFAu;
		break;
	case PO_GAUGES:
		fe_set_language_at(name, 0x5E51CAB9u);
		h = g_optHud[0][OPT_HUD_GAUGES] ? 0x0000063Cu : 0x0000CCFAu;
		break;
	case PO_TRACKMAP:
		opt_draw_row(OPR_TRACKMAP, n);
		return;
	case PO_SPLIT: {
		static const u32 k_split[5] = { 0x6AEE5CCAu, 0x0988AA9Eu, 0x5D645ACDu, 0x640DB893u, 0x0000CCFAu };
		fe_set_language_at(name, 0xE6ADC177u);
		if (g_optSplitTime[0] < 0 || g_optSplitTime[0] > 4)
			return;
		h = k_split[g_optSplitTime[0]];
		break;
	}
	case PO_POSITION:
		fe_set_language_at(name, 0xB97124D2u);
		h = g_optHud[0][OPT_HUD_POSITION] ? 0x0000063Cu : 0x0000CCFAu;
		break;
	case PO_LEADERBOARD:
		fe_set_language_at(name, 0xA9877C52u);
		h = g_optLeaderBoard ? 0x0000063Cu : 0x0000CCFAu;
		break;
	case PO_LAPINFO:
		fe_set_language_at(name, 0xCD432BE5u);
		h = g_optHud[0][OPT_HUD_LAPINFO] ? 0x0000063Cu : 0x0000CCFAu;
		break;
	case PO_SCORE:
		fe_set_language_at(name, 0x51493C59u);
		h = g_optHud[0][OPT_HUD_SCORE] ? 0x0000063Cu : 0x0000CCFAu;
		break;
	default:
		return;
	}
	fe_set_language_at(data, h);
}

// Left (d -1) / right (+1) on a row: its handler, the redraw, the sound.
static void po_scroll_row(int row, int n, int d) {
	if (!d || po_row_disabled(row))
		return;
	switch (row) {
	case PO_MASTER:
	case PO_MUSIC:
	case PO_SPEECH: {
		CSlider* c = &s_po.vol[row - PO_MASTER];
		const float was = c->cur;
		c->cur = was + (d < 0 ? -c->step : c->step);
		if (c->cur > c->max)
			c->cur = c->max;
		if (c->cur < c->min)
			c->cur = c->min;
		g_optVol[k_poVol[row - PO_MASTER]] = c->cur;
		opt_apply_volumes();
		po_draw_row(row, n);
		if (was != c->cur)
			fesound_event(d < 0 ? FE_SOUND_MENU_LEFT : FE_SOUND_MENU_RIGHT);
		ulog("MU_PauseOptions_PC.fng: volume %d = %.2f", k_poVol[row - PO_MASTER], (double)c->cur);
		s_po.changed = true;
		return;
	}
	case PO_JUMPCAM:
		opt_scroll_row(OPR_JUMPCAM, n, d);
		racescene_set_jump_cam(g_optJumpCam);  // TheRaceParameters +0x122
		s_po.changed = true;
		return;
	case PO_DRIVECAM: {
		const int top = po_is_drift() ? 3 : 2;
		int i = g_optDriveCam + d;
		if (i < 0)
			i = top;
		if (i > top)
			i = 0;
		g_optDriveCam = i;
		racescene_set_camera_pov(k_optDriveCamPov[i & 3]);
		break;
	}
	case PO_TRANSMISSION:
		racescene_set_manual(!racescene_manual());
		break;
	case PO_STABILITY:
		g_optStability = g_optStability == 0;
		racescene_set_driving_style(g_optStability);
		break;
	case PO_GAUGES:
		g_optHud[0][OPT_HUD_GAUGES] ^= true;
		break;
	case PO_TRACKMAP:
		opt_scroll_row(OPR_TRACKMAP, n, d);
		s_po.changed = true;
		return;
	case PO_SPLIT: {
		const int v = g_optSplitTime[0] + d;
		g_optSplitTime[0] = v > 4 ? 0 : v < 0 ? 4 : v;
		break;
	}
	case PO_POSITION:
		g_optHud[0][OPT_HUD_POSITION] ^= true;
		break;
	case PO_LEADERBOARD:
		g_optLeaderBoard = !g_optLeaderBoard;
		break;
	case PO_LAPINFO:
		g_optHud[0][OPT_HUD_LAPINFO] ^= true;
		break;
	case PO_SCORE:
		g_optHud[0][OPT_HUD_SCORE] ^= true;
		break;
	default:
		return;
	}
	s_po.changed = true;
	po_draw_row(row, n);
	fesound_event(d < 0 ? FE_SOUND_MENU_LEFT : FE_SOUND_MENU_RIGHT);
	ulog("MU_PauseOptions_PC.fng: row %d -- camera %d (POV %d), %s, stability %s, gauges %d, split %d, "
	     "position %d, leader board %d, lap info %d, score %d", row, g_optDriveCam, racescene_camera_pov(),
	     racescene_manual() ? "manual" : "automatic", g_optStability ? "off" : "on", g_optHud[0][OPT_HUD_GAUGES],
	     g_optSplitTime[0], g_optHud[0][OPT_HUD_POSITION], g_optLeaderBoard, g_optHud[0][OPT_HUD_LAPINFO],
	     g_optHud[0][OPT_HUD_SCORE]);
}

static bool po_open_page(int category) {
	g_layer = IG_LAYER;
	if (!load_screen("MU_PauseOptions_PC.fng")) {
		g_layer = 0;
		return false;
	}
	s_po.category = category;
	// Setup 0x4c0b60: rows 1..10 and the sliders hidden.
	static const char* const k_rowObjs[] = { "OptionData_%d", "OptionName_%d", "OptionNametext_%d",
		"OptionText_%d", "LeftArrow_%d", "RightArrow_%d", "option_buttonL_%02d", "option_buttonR_%02d",
		"minus_%02d", "plus_%02d" };
	char b[32];
	for (int n = 1; n <= 10; n++)
		for (size_t k = 0; k < sizeof k_rowObjs / sizeof k_rowObjs[0]; k++) {
			snprintf(b, sizeof b, k_rowObjs[k], n);
			fe_set_visible(fe_hash_upper(b), false);
		}
	for (int n = 1; n <= 5; n++) {
		snprintf(b, sizeof b, "SliderBase_%d", n);
		fe_set_visible(fe_hash_upper(b), false);
		snprintf(b, sizeof b, "Slider_%d", n);
		fe_set_visible(fe_hash_upper(b), false);
	}
	// The ctor's cSliders: Jump Cameras (SliderBase_1, 0..255 by 64, margin 10, the profile's
	// byte) and the three volumes (0..1 by 0.1, margin 10).
	cs_init(&s_jumpSlider, "SliderBase_1", "Slider_1", 0.0f, 255.0f, (float)g_optJumpCam, 64.0f, 10.0f);
	static const char* const k_volBase[3][2] = { { "SliderBase_4", "Slider_4" }, { "SliderBase_5", "Slider_5" },
		{ "SliderBase_3", "Slider_3" } };
	for (int k = 0; k < 3; k++)
		cs_init(&s_po.vol[k], k_volBase[k][0], k_volBase[k][1], 0.0f, 1.0f, g_optVol[k_poVol[k]], 0.1f, 10.0f);
	// DrawOptionTitle 0x800cedf8.
	static const char* const k_title[PO_CATEGORIES] = { "MU_PAUSE_AUDIO", "MU_PAUSE_CAMERA", "MU_PAUSE_CAR",
		"MU_PAUSE_CONTROLLER", "MU_PAUSE_DISPLAY", "MU_PAUSE_HUD" };
	fe_set_language_at(fe_find_object(fe_hash_upper("OptionTitle")), fe_hash_upper(k_title[category]));
	s_po.rows = po_rows_for(category, s_po.row);
	s_po.cur = -1;
	for (int i = 0; i < s_po.rows; i++) {
		const int n = i + 1, row = s_po.row[i];
		opt_show("OptionName_%d", n);
		opt_show("OptionNametext_%d", n);
		opt_show("OptionText_%d", n);
		opt_show("option_buttonL_%02d", n);
		opt_show("option_buttonR_%02d", n);
		if (po_row_slider(row)) {
			if (row == PO_JUMPCAM) {
				cs_toggle(&s_jumpSlider, true);
			} else {
				opt_show("minus_%02d", n);
				opt_show("plus_%02d", n);
				cs_toggle(&s_po.vol[row - PO_MASTER], true);
			}
		} else {
			opt_show("OptionData_%d", n);
			opt_show("LeftArrow_%d", n);
			opt_show("RightArrow_%d", n);
		}
		s_po.rowObj[i] = opt_obj("OptionName_%d", n);
		po_draw_row(row, n);
		if (po_row_disabled(row)) {
			static const char* const k_grey[] = { "OptionNametext_%d", "OptionData_%d", "LeftArrow_%d",
				"RightArrow_%d" };
			for (size_t k = 0; k < sizeof k_grey / sizeof k_grey[0]; k++)
				gm_set_color(opt_obj(k_grey[k], n), 0xFF606060u);
		} else if (s_po.cur < 0) {
			s_po.cur = i;
		}
	}
	if (s_po.cur < 0)
		s_po.cur = 0;
	if (s_po.rows && s_po.rowObj[s_po.cur] >= 0)
		fes_set_current_button(&g_fes, s_po.rowObj[s_po.cur]);
	layout_screen();
	g_layer = 0;
	s_po.sub = 2;
	ulog("MU_PauseOptions_PC.fng: category %d, %d rows (%d %d %d %d %d)", category, s_po.rows, s_po.row[0],
	     s_po.rows > 1 ? s_po.row[1] : 0, s_po.rows > 2 ? s_po.row[2] : 0, s_po.rows > 3 ? s_po.row[3] : 0,
	     s_po.rows > 4 ? s_po.row[4] : 0);
	return true;
}

static bool pause_open(void);

// One frame of the selector or a page. Back from the selector reopens MU_Pause_PC.fng.
static void pause_options_frame(u32 down) {
	g_layer = IG_LAYER;
	fe_tick();
	u32 m;
	int from;
	while (fes_pop_game_message(&g_fes, &m, &from)) {
	}
	if (s_po.sub == 1) {
		int to = -1;
		if (down & (KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT)) {
			const int step = (down & (KEY_DOWN | KEY_RIGHT)) ? 1 : PO_CATEGORIES - 1;
			to = (s_po.category + step) % PO_CATEGORIES;
			s_po.category = to;
			if (s_po.selObj[to] >= 0)
				fes_set_current_button(&g_fes, s_po.selObj[to]);
			fesound_event((down & (KEY_DOWN | KEY_RIGHT)) ? FE_SOUND_MENU_DOWN : FE_SOUND_MENU_UP);
		}
		int click = (down & KEY_A) ? s_po.category : -1;
		if (down & KEY_TOUCH) {
			touchPosition tp;
			hidTouchRead(&tp);
			for (int k = 0; k < PO_CATEGORIES; k++) {
				float r[4];
				if (s_po.selObj[k] >= 0 && text_rect(s_po.selObj[k], r) && tp.px >= r[0] - MAIN_TOUCH_PAD &&
				    tp.px <= r[2] + MAIN_TOUCH_PAD && tp.py >= r[1] - MAIN_TOUCH_PAD && tp.py <= r[3] + MAIN_TOUCH_PAD)
					click = k;
			}
		}
		g_layer = 0;
		if (click >= 0) {
			static const char* const k_name[PO_CATEGORIES] = { "Audio", "Camera", "Car", "Controller", "Display",
				"Hud" };
			ulog("MU_PauseOptionsSelector.fng: %s -- MU_PauseOptions_PC.fng", k_name[click]);
			fesound_event(FE_SOUND_MENU_SELECT);
			if (!po_open_page(click))
				po_open_selector();
		} else if (down & (KEY_B | KEY_START)) {
			ulog("MU_PauseOptionsSelector.fng: back -- MU_Pause_PC.fng");
			fesound_event(FE_SOUND_MENU_BACK);
			if (s_po.changed) {
				opt_write("PORT: leaving the pause menu's options");
				s_po.changed = false;
			}
			s_po.sub = 0;
			pause_open();
		}
		return;
	}
	if (s_po.rows && (down & (KEY_UP | KEY_DOWN))) {
		int to = s_po.cur;
		for (int k = 1; k < s_po.rows; k++) {
			const int c = (s_po.cur + ((down & KEY_DOWN) ? k : s_po.rows - k)) % s_po.rows;
			if (!po_row_disabled(s_po.row[c])) {
				to = c;
				break;
			}
		}
		if (to != s_po.cur) {
			s_po.cur = to;
			if (s_po.rowObj[to] >= 0)
				fes_set_current_button(&g_fes, s_po.rowObj[to]);
			fesound_event((down & KEY_DOWN) ? FE_SOUND_MENU_DOWN : FE_SOUND_MENU_UP);
		}
	}
	if (s_po.rows && (down & (KEY_LEFT | KEY_RIGHT | KEY_A)))
		po_scroll_row(s_po.row[s_po.cur], s_po.cur + 1, (down & KEY_LEFT) ? -1 : 1);
	g_layer = 0;
	if (down & (KEY_B | KEY_START)) {
		ulog("MU_PauseOptions_PC.fng: back -- MU_PauseOptionsSelector.fng");
		fesound_event(FE_SOUND_MENU_BACK);
		po_open_selector();
	}
}

static bool pause_open(void) {
	trackworld_trim("the pause menu");
	if (!g_inGameB)
		return false;
	g_layer = IG_LAYER;
	if (!load_screen("MU_Pause_PC.fng")) {
		g_layer = 0;
		return false;
	}
	fe_set_visible(0xA9464188u, false);
	fe_set_visible(0x13DCCC51u, false);
	// OptionName_1..4 and their labels. PORT: one table, not "0x1AEC7D09 + k": with the hash
	// computed from k, GCC indexed the labels by the hash and emitted &k_label[-0x1AEC7D09], an
	// absolute relocation past 0x10000000 that Azahar's 3DSX loader refuses ("Failed to load ROM").
	static const u32 k_row[4][2] = { { 0x1AEC7D09u, 0xF6601088u }, { 0x1AEC7D0Au, 0x80833FC2u },
		                             { 0x1AEC7D0Bu, 0xB34993C9u }, { 0x1AEC7D0Cu, 0x2086FD56u } };
	for (int k = 0; k < 4; k++) {
		s_pause.row[k] = fe_find_object(k_row[k][0]);
		if (s_pause.row[k] >= 0)
			g_langSet[s_pause.row[k]] = lang_text(k_row[k][1])[0] ? k_row[k][1] : 0xC01A6F63u;
	}
	fe_set_visible(0x1AEC7D0Du, false);
	s_pause.screenObj = fe_find_object(0x798C7EFFu);
	s_pause.cur = 0;
	s_pause.choice = PAUSE_NONE;
	s_pause.fading = false;
	if (s_pause.row[0] >= 0)
		fes_set_current_button(&g_fes, s_pause.row[0]);
	layout_screen();
	g_layer = 0;
	g_dlgLayer = IGD_LAYER;
	s_pause.open = true;
	ulog("MU_Pause_PC.fng: paused (rows %d %d %d %d, Screen %d)", s_pause.row[0], s_pause.row[1], s_pause.row[2],
	     s_pause.row[3], s_pause.screenObj);
	return true;
}

static void pause_close(void) {
	if (g_dlg.open)
		dialog_pop();
	g_layer = IG_LAYER;
	free(g_screen);
	g_screen = NULL;
	g_layer = 0;
	g_dlgLayer = 1;
	s_pause.open = false;
	if (s_po.changed)
		opt_write("PORT: leaving the pause menu's options");
	s_po.changed = false;
	s_po.sub = 0;
	pause_options_free();
}

static void pause_click(int k) {
	static const char* const k_name[4] = { "resume", "restart", "options", "leave race" };
	ulog("MU_Pause_PC.fng: %s", k_name[k]);
	fesound_event(FE_SOUND_MENU_SELECT);
	if (k == 0) {
		s_pause.choice = PAUSE_RESUME;
	} else if (k == 1) {
		const DialogConfig c = { 0xE1A57D51u, 0x639u, 0xE1A57D51u, 0x541389E5u, 0, 0x7F9CCC8Fu, DLG_BUTTON2 };
		dialog_open("MU_PauseConfirm.fng", &c, NULL);
	} else if (k == 2) {
		if (!po_open_selector())
			pause_open();
	} else {
		const DialogConfig c = { 0x7D11E4D1u, 0x639u, 0x7E9CCC8Fu, 0x541389E5u, 0, 1, DLG_BUTTON2 };
		dialog_open("MU_PauseConfirm.fng", &c, NULL);
	}
}

// One paused frame; what the menu chose once its FadeOut has run (PAUSE_NONE until then).
static int pause_frame(u32 down) {
	if (s_po.sub) {
		pause_options_frame(down);
		return PAUSE_NONE;
	}
	g_layer = IG_LAYER;
	fe_tick();
	u32 m;
	int from;
	while (fes_pop_game_message(&g_fes, &m, &from))
		if (m == FE_MSG_INIT_DONE && from >= 0 && from == s_pause.row[s_pause.cur])
			fes_set_script(&g_fes, from, fe_hash_upper("Highlight"), true);
	g_layer = 0;
	if (s_pause.choice) {
		g_layer = IG_LAYER;
		const u32 fade = fe_hash_upper("FadeOut");
		int act = PAUSE_NONE;
		if (!s_pause.fading) {
			fes_set_script(&g_fes, s_pause.screenObj, fade, true);
			s_pause.fading = true;
		} else if (!fe_script_running(s_pause.screenObj, fade)) {
			act = s_pause.choice;
		}
		g_layer = 0;
		return act;
	}
	if (g_dlg.open) {
		const u32 msg = dialog_frame(down);
		if (msg == 0xE1A57D51u)
			s_pause.choice = PAUSE_RESTART;
		else if (msg == 0x7E9CCC8Fu)
			s_pause.choice = PAUSE_QUIT;
		return PAUSE_NONE;
	}
	g_layer = IG_LAYER;
	if (down & (KEY_UP | KEY_DOWN)) {
		int to = s_pause.cur;
		for (int n = 0; n < 4; n++) {
			to = (to + ((down & KEY_DOWN) ? 1 : 3)) % 4;
			if (s_pause.row[to] >= 0)
				break;
		}
		if (to != s_pause.cur && s_pause.row[to] >= 0) {
			s_pause.cur = to;
			fes_set_current_button(&g_fes, s_pause.row[to]);
			fesound_event((down & KEY_DOWN) ? FE_SOUND_MENU_DOWN : FE_SOUND_MENU_UP);
		}
	}
	int click = -1;
	if (down & KEY_A)
		click = s_pause.cur;
	if (down & KEY_TOUCH) {
		touchPosition tp;
		hidTouchRead(&tp);
		for (int k = 0; k < 4; k++) {
			float r[4];
			if (s_pause.row[k] >= 0 && text_rect(s_pause.row[k], r) && tp.px >= r[0] - MAIN_TOUCH_PAD &&
			    tp.px <= r[2] + MAIN_TOUCH_PAD && tp.py >= r[1] - MAIN_TOUCH_PAD && tp.py <= r[3] + MAIN_TOUCH_PAD)
				click = k;
		}
	}
	g_layer = 0;
	if (click >= 0) {
		pause_click(click);
	} else if (down & (KEY_B | KEY_START)) {
		ulog("MU_Pause_PC.fng: back -- resume");
		fesound_event(FE_SOUND_MENU_BACK);
		s_pause.choice = PAUSE_RESUME;
	}
	return PAUSE_NONE;
}

static void pause_draw(void) {
	g_layer = IG_LAYER;
	draw_screen();
	g_layer = 0;
	dialog_draw();
}

// ---- the post-race screens (InGameB: PostRaceResults.fng, PostRaceMenu.fng) ---------------------
// GC Speed.elf RaceCoordinator::TheRaceHasFinished 0x800228fc makes cPostRaceScreenMgrInterface,
// whose cPostRaceScreenManager (ctor 0x800abd40) lists the screens in order: Results
// (PostRaceResults.fng; NeedToSeePostRaceResults 0x800abb08: always but career event 0), Style
// (StyleAnimator.fng: the player's style points, FinishedRaceStatsEntry +0xbc, non-zero and mode
// not 4), Rewards (RewardPopup.fng: RewardNotifier's list), Menu (PostRaceMenu.fng). The PC has the
// same names (Speed.exe 0x6fb98c..0x6fb998). RCStatePostRaceCallback 0x80022978's message 1 shows
// the first; ChangeToNextScreen 0x800aba18 / ChangeToPrevScreen 0x800aba90 switch packages.
// PostRaceResultsScreen (ctor 0x800a81ac): SetupRacers 0x800a855c and SetupRaceTimes 0x800a8f40
// (below); NotificationMessage 0x800a9d48: 0xB5AF2461 (when the Screen group's 0x798C7EFF FadeOut
// is not running) sets +0x3c; the tick (0xC98356BA) with +0x3c starts FadeOut (+0x40) and, once it
// has run, goes to the next screen.
// PostRaceMenuScreen (ctor 0x800a6a98): Setup 0x800a6b40 hides Button1..6 / Button_1..6, then for
// a quick race (mode 2, no event) Setup(params) 0x800a70c4 with DAT_8027243c: three buttons,
// Button1 "Quit" 0xBC92E0F8 (Quit 0x800a7230), Button2 0x03B7F8AE (ViewStats 0x800dd51c),
// Button3 "Restart" 0x80833FC2 (RestartRace 0x800a7580), each shown with its language hash.
// NotificationMessage 0x800a7b78: INIT (0x35F8620B) makes Button<count> current; a click
// (0x0C407210) runs the button's handler; MU_PostRaceConfirm.fng's 0x7E9CCC8F sets +0x44 (quit),
// 0xE1A57D51 +0x48 (restart); back (0x911AB364) +0x40 (the previous screen); ViewStats +0x54. The
// tick with one set starts FadeOut (+0x58), then once it has run: quit -> UserHasChosenToCommitResults,
// AreWeGivingARewardToPlayer's profile autosave, DoQuitRace 0x800a754c (RCPostMessage 10); restart
// -> DoRestartRace 0x800a7730 (NotifyRestartRace, the style rewards, RCPostMessage 8); stats ->
// PostRaceStats.fng; back -> ChangeToPrevScreen.
// The Style and Rewards screens and the style commit: below (post_open_style, post_open_rewards,
// post_commit_style). Not yet: the buttons' FEngSetButtonState, the career / tournament / drift / drag variants, the results'
// speech. PORT: the D-pad moves between the menu's buttons, A clicks, B is back, a tap clicks; on
// the results A, START or a tap is 0xB5AF2461.
enum { POST_NONE, POST_RESTART, POST_QUIT, POST_RESTART_EVENT, POST_NEXT_RACE };
// The career's race (major mode 1, DAT_8033c38c): the event's kind (EventDesc +4, FERaceEvent
// +0x58a0), -1 outside the career (set by ug_run_race).
static int g_postCareerKind = -1;

// ---- The career's tournament (FERaceEvent kind 1: +0x58a0 == 1) ----
// FERaceEvent keeps its tracks at +0 (FERaceEventTrack, 0xb0c each, at most 8; +0x5864 the count,
// +0x5860 the current one): a track's state at +0x14 (1 not run, 2 restarted, 3 the unofficial
// result: CalculateUnofficialResultsRace 0x801b8978, 4 committed) and its cFinishedRaceStats at
// +0x28. The EventDesc's tracks: +0x78, 4 bytes each {s16 track, s8 laps, s8 direction}, the count
// at +0x98 (the PC's FRONTB: events 6, 9, 14, 20, 30, 38, 48, 66, 69, 80, 92, 102, 3 or 4 tracks).
// PORT: the per-driver finish positions and the player's status stand in for the stats copy.
#define TOURN_MAX 8
static struct {
	bool active;
	int count, cur, numDrivers;
	int state[TOURN_MAX];
	int pos[TOURN_MAX][RACE_MAX_CARS];  // GetFinishPositionForDriver: by driver (0 the player)
	int status[TOURN_MAX];              // GetStatsForDriver(0) +8: the player's RACE_FINISH_*
	int page;                           // r13-0x74cc: the results' page (0 times, 1 points, 2 final)
} s_tourn;

// TournamentPointsTable 0x802c7458 {8, 6, 4, 2} (a position past 4 reads the next table's 0); a
// finish position of 0 counts as 1.
static int tourn_points(int t, int drv) {
	static const int k[4] = { 8, 6, 4, 2 };
	int p = s_tourn.pos[t][drv];
	if (p == 0)
		p = 1;
	return p >= 1 && p <= 4 ? k[p - 1] : 0;
}

// CalcTournamentPointsTotal 0x801b7f1c: the tracks with a result (state 3 / 4).
static int tourn_total(int drv) {
	int n = 0;
	for (int t = 0; t < s_tourn.count; t++)
		if (s_tourn.state[t] == 3 || s_tourn.state[t] == 4)
			n += tourn_points(t, drv);
	return n;
}

// GetDriverNumberByTournamentStanding 0x801b803c: a bubble sort by total, swapping only on a lower
// total (a tie keeps the lower driver first). order[k] = the driver standing k + 1.
static void tourn_standings(int* order) {
	int tot[RACE_MAX_CARS];
	const int n = s_tourn.numDrivers;
	for (int i = 0; i < n; i++) {
		order[i] = i;
		tot[i] = tourn_total(i);
	}
	for (int pass = 0; pass < n; pass++)
		for (int i = 0; i + 1 < n; i++)
			if (tot[i] < tot[i + 1]) {
				const int a = order[i], b = tot[i];
				order[i] = order[i + 1];
				tot[i] = tot[i + 1];
				order[i + 1] = a;
				tot[i + 1] = b;
			}
}

// HasEventBeenWon 0x801b8660 (unofficial): every track with a result the player finished, and the
// player first in the standings.
static bool tourn_won(void) {
	for (int t = 0; t < s_tourn.count; t++)
		if ((s_tourn.state[t] != 3 && s_tourn.state[t] != 4) || s_tourn.status[t] != RACE_FINISH_COMPLETED)
			return false;
	int order[RACE_MAX_CARS];
	tourn_standings(order);
	return s_tourn.numDrivers > 0 && order[0] == 0;
}

// The +0x59e0 vtable's +0x14 (more races to come; IsEventComplete is its inverse) and
// CanAdvanceToNextRace 0x801b82e4 (and the player finished this one).
static bool tourn_more_races(void) {
	return s_tourn.active && s_tourn.cur + 1 < s_tourn.count;
}

static bool tourn_can_advance(void) {
	return tourn_more_races() && s_tourn.status[s_tourn.cur] == RACE_FINISH_COMPLETED;
}

// HasEventUnofficiallyBeenWon 0x801b8de8: the player first, or a tournament's standings (PORT: or
// the DebugCareerWin hook).
static bool post_career_won(void) {
	if (g_dbgCareerWin)
		return true;
	if (s_tourn.active)
		return tourn_won();
	const Race* r = racescene_race();
	RacingCar* rc = r ? race_car((Race*)r, 0) : NULL;
	if (r && r->params.goal == 2 && r->params.goalTime != 0 && r->params.goalTime != RACE_TIMER_UNSET) {
		const int best = rc ? rc->bestSplit[r->finishBoundary] : 0;  // a time trial: the lap beaten
		return best != 0 && best != RACE_TIMER_UNSET && best < r->params.goalTime;
	}
	// A drift race too: HasEventBeenWon 0x801b8660's GetFinisher(1) finds the player's own entry
	// first (its race position, 1: the only car; the fake drifters come after it), so a finished
	// drift is won whatever the leaderboard says (the GC build's quirk, kept).
	return rc && rc->finishRank == 1;
}
enum { POST_SCREEN_NONE, POST_SCREEN_RESULTS, POST_SCREEN_MENU, POST_SCREEN_STATS, POST_SCREEN_STYLE,
	   POST_SCREEN_REWARDS };
enum { POST_CHOICE_QUIT = 1, POST_CHOICE_RESTART, POST_CHOICE_STATS, POST_CHOICE_BACK, POST_CHOICE_RESTART_EVENT,
	   POST_CHOICE_NEXT_RACE };
#define POST_MAX_BUTTONS 5
static struct {
	int screen, screenObj;
	bool advance, fading;  // results +0x3c / +0x40, menu: the choice and +0x58
	int button[POST_MAX_BUTTONS], count, cur;
	bool tourney;          // the menu's buttons are the tournament's (Quit, Stats, Restart Event, Restart Race, Continue)
	int choice;            // the menu's POST_CHOICE_*
	const RaceStats* stats;
	int numDrivers;
	int page;              // PostRaceStatsScreen +300: the racer shown (1..)
	int list[4], nList, pos; // cPostRaceScreenManager's packages (POST_SCREEN_*) and the current one
} s_post;
static const u8* s_postTrackInfo;  // the race's TrackInfo (GetTrackInfo(TheRaceParameters))
// Per race driver (0 the player, 1.. the opponents): what SetupRacers reads from its Car.
static struct {
	const char* name;     // Player::GetName (+0x34) / DriverInfo::GetName (+0x734)
	const u8* cti;        // its CarTypeInfo (GLOBALB)
	const CarPart* paint; // RideInfo part 0x1e
} s_postDriver[RACE_MAX_CARS];

static u32 post_obj(const char* fmt, int n) {
	char b[32];
	snprintf(b, sizeof b, fmt, n);
	return fe_hash_upper(b);
}

// GetCarModelNameHash 0x800d0d20 (PC 0x4c2a50): FEngHashString("CAR_MODEL_NAME_%s%s", the car's
// name, suffix); car type (CarTypeInfo +0xc50) 15 takes "_USA" at build region 0 (the PC's).
static u32 post_car_model_hash(const u8* cti) {
	char b[64];
	snprintf(b, sizeof b, "CAR_MODEL_NAME_%s%s", (const char*)cti, rd32le(cti + 0xc50) == 15 ? "_USA" : "");
	return cp_hash(b);
}

static QrOpponent s_driftFakes[OPP_MAX];  // the drift leaderboard's drivers 100.. (drift_setup_board)

// SetupRacers(4, numDrivers) 0x800a855c; a drift race SetupRacersDrift(4, 4) 0x800a8b0c: the
// DriftManager leaderboard's rows in order (the bList r13-0x59e0) -- "Pos%d" the place ("%2d"),
// "Name%d" its +0x18 name, "CarModel_%d" GetCarModelNameHash of its +0x1c car; no car colour.
static void post_setup_racers(void) {
	const RaceStats* st = s_post.stats;
	int i = 0;
	const Race* dr = racescene_race();
	if (dr && dr->params.drift) {
		DriftLbEntry lb[DRIFT_LB_MAX];
		const int n = drift_leaderboard(lb, DRIFT_LB_MAX);
		for (; i < n && i < 4; i++) {
			fe_printf(post_obj("Pos%d", i + 1), "%2d", i + 1);
			fe_printf(post_obj("Name%d", i + 1), "%s", lb[i].name ? lb[i].name : "");
			const u8* cti = lb[i].human ? s_postDriver[0].cti
			              : (lb[i].id >= 100 && lb[i].id < 100 + OPP_MAX) ? s_driftFakes[lb[i].id - 100].cti : NULL;
			fe_set_language_at(fe_find_object(post_obj("CarModel_%d", i + 1)), cti ? post_car_model_hash(cti) : 0);
			ulog("PostRaceResults.fng: SetupRacersDrift: %d %s (%s) %d", i + 1, lb[i].name ? lb[i].name : "?",
			     lb[i].car ? lb[i].car : "?", (int)lb[i].score);
		}
	} else
	for (; i < s_post.numDrivers && i < st->count && i < 4; i++) {
		const RaceStatsEntry* e = &st->e[i];
		const int k = e->car >= 0 && e->car < RACE_MAX_CARS ? e->car : 0;  // (a fake drifter: no)
		fe_printf(post_obj("Pos%d", i + 1), "%2d", e->rank);
		fe_printf(post_obj("Name%d", i + 1), "%s", s_postDriver[k].name ? s_postDriver[k].name : "");
		fe_set_visible(post_obj("Rep_%d", i + 1), false);  // shown only in career, for humans
		const int c = fe_find_object(post_obj("CarColor_%d", i + 1));
		if (c >= 0 && s_postDriver[k].paint) {
			s32 col[4];
			cpk_part_color(s_postDriver[k].paint, col);
			cpk_set_color(c, col);
		}
		if (s_postDriver[k].cti)
			fe_set_language_at(fe_find_object(post_obj("CarModel_%d", i + 1)), post_car_model_hash(s_postDriver[k].cti));
	}
	static const char* const k_hide[] = { "Name%d", "RacerColor_%d", "CarColor_%d", "Pos%d", "Position_%d",
		                                  "CarModel_%d", "Rep_%d", "Lead%d", "Back_%d", "Corner_%d",
		                                  "PointEarned_%d", "TotalPoints_%d" };
	for (; i < 4; i++)
		for (size_t h = 0; h < sizeof k_hide / sizeof k_hide[0]; h++)
			fe_set_visible(post_obj(k_hide[h], i + 1), false);
	// String 0x06E6C46C: 0x4F6B0D68 for a drag, else 0x70445B0C (the PC's package has no such
	// object; FEngFindString finds none and nothing is set).
	const Race* r = racescene_race();
	fe_set_language_at(fe_find_object(0x06E6C46Cu), r && r->params.drag ? 0x4F6B0D68u : 0x70445B0Cu);
}

// SetupRaceTimes(4, numDrivers) 0x800a8f40.
static void post_setup_race_times(void) {
	const RaceStats* st = s_post.stats;
	const int first = st->count > 0 ? st->e[0].raceTime : 0;
	for (int i = 0; i < s_post.numDrivers && i < st->count && i < 4; i++) {
		const RaceStatsEntry* e = &st->e[i];
		fe_set_visible(post_obj("PointEarned_%d", i + 1), false);
		fe_set_visible(post_obj("TotalPoints_%d", i + 1), false);
		fe_set_visible(post_obj("Lead%d", i + 1), true);
		fe_set_visible(post_obj("Time%d", i + 1), true);
		fe_set_visible(post_obj("BestLap_%d", i + 1), true);
		char t[RACE_TIME_TEXT];
		race_time_print(t, e->bestLap, 0);  // hidden in career (mode 1)
		fe_printf(post_obj("BestLap_%d", i + 1), "%s", t);
		const int o = fe_find_object(i ? post_obj("Lead%d", i + 1) : post_obj("Time%d", 1));
		if (e->status == RACE_FINISH_COMPLETED) {
			if (i == 0) {
				race_time_print(t, first, 0);
			} else {
				const int behind = e->raceTime - first;
				if ((float)behind * 0.00025f < 0.0f) {  // DAT_80272658 / DAT_8027265c
					fe_set_language_at(o, 0x61C9B7A2u);
					continue;
				}
				race_time_print(t, behind, 2);
			}
			fe_printf_at(o, "%s", t);
		} else {
			const u32 h = e->status == 7 ? 0xB7B75185u : e->status == 3 ? 0x5D82DBA2u : e->status == 6 ? 0x01E66364u
			            : e->status == 9 ? 0x1CE129E0u : e->status == 10 ? 0xA7DB717Fu : 0xD4293449u;
			fe_set_language_at(o, h);
		}
	}
}

// SetupTourneyPoints(4, numDrivers) 0x800a95d8: each driver's row (by this race's finish
// position) gets the race's points (0x5CF5F8BD "%s %d") and the total (0x8CC45AB2); the times go.
static void post_setup_tourney_points(void) {
	for (int i = 0; i < s_tourn.numDrivers && i < 4; i++) {
		fe_set_visible(post_obj("Lead%d", i + 1), false);
		fe_set_visible(post_obj("Time%d", i + 1), false);
		fe_set_visible(post_obj("BestLap_%d", i + 1), false);
		const int p = s_tourn.pos[s_tourn.cur][i];
		fe_set_visible(post_obj("PointEarned_%d", p), true);
		fe_printf(post_obj("PointEarned_%d", p), "%s %d", lang_text(0x5CF5F8BDu), tourn_points(s_tourn.cur, i));
		fe_set_visible(post_obj("TotalPoints_%d", p), true);
		fe_printf(post_obj("TotalPoints_%d", p), "%s %d", lang_text(0x8CC45AB2u), tourn_total(i));
	}
}

// SetupFinalTourneyPoints(4, numDrivers) 0x800a9810: the rows by total
// (SortPlayersByFinalTourneyPoints): position, name, car colour and model, total.
static void post_setup_final_tourney_points(void) {
	int order[RACE_MAX_CARS];
	tourn_standings(order);
	for (int k = 0; k < s_tourn.numDrivers && k < 4; k++) {
		const int drv = order[k];
		fe_set_visible(post_obj("Lead%d", k + 1), false);
		fe_set_visible(post_obj("Time%d", k + 1), false);
		fe_set_visible(post_obj("BestLap_%d", k + 1), false);
		fe_set_visible(post_obj("PointEarned_%d", k + 1), false);
		fe_printf(post_obj("Pos%d", k + 1), "%2d", k + 1);  // DAT_802725ec
		fe_printf(post_obj("Name%d", k + 1), "%s", s_postDriver[drv].name ? s_postDriver[drv].name : "");
		const int c = fe_find_object(post_obj("CarColor_%d", k + 1));
		if (c >= 0 && s_postDriver[drv].paint) {
			s32 col[4];
			cpk_part_color(s_postDriver[drv].paint, col);
			cpk_set_color(c, col);
		}
		if (s_postDriver[drv].cti)
			fe_set_language_at(fe_find_object(post_obj("CarModel_%d", k + 1)), post_car_model_hash(s_postDriver[drv].cti));
		fe_set_visible(post_obj("TotalPoints_%d", k + 1), true);
		fe_printf(post_obj("TotalPoints_%d", k + 1), "%s %d", lang_text(0x8CC45AB2u), tourn_total(drv));
	}
}

// SetupScoresDrift(4, 4) 0x800a9360: each row's PointEarned_n, TotalPoints_n and BestLap_n hidden,
// Lead%d and Time%d shown, both "%d" the leaderboard row's score (+0x10; the cr4 test is of a
// constant 1, so every row).
static void post_setup_scores_drift(void) {
	DriftLbEntry lb[DRIFT_LB_MAX];
	const int n = drift_leaderboard(lb, DRIFT_LB_MAX);
	for (int i = 0; i < 4; i++) {
		fe_set_visible(post_obj("PointEarned_%d", i + 1), false);
		fe_set_visible(post_obj("TotalPoints_%d", i + 1), false);
		fe_set_visible(post_obj("BestLap_%d", i + 1), false);
		fe_set_visible(post_obj("Lead%d", i + 1), true);
		fe_set_visible(post_obj("Time%d", i + 1), true);
		const int v = i < n ? (int)lb[i].score : 0;  // PORT: past the board's rows 0 (retail reads on)
		fe_printf(post_obj("Time%d", i + 1), "%d", v);
		fe_printf(post_obj("Lead%d", i + 1), "%d", v);
	}
}

// A drift race (TheRaceParameters +0x64): SetupScoresDrift in place of SetupRaceTimes.
static void post_setup_times_or_scores(void) {
	const Race* r = racescene_race();
	if (r && r->params.drift)
		post_setup_scores_drift();
	else
		post_setup_race_times();
}

// The results' page (the ctor 0x800a83b0's tail and NotificationMessage 0x800a9d48): 0 the race's
// times, 1 the race's points, 2 the event's final standings (the last race only).
static void post_setup_results_page(void) {
	if (s_tourn.page == 1) {
		post_setup_racers();
		post_setup_tourney_points();
	} else if (s_tourn.page == 2) {
		post_setup_final_tourney_points();
	} else {
		post_setup_racers();
		post_setup_times_or_scores();
	}
	ulog("PostRaceResults.fng: tournament page %d (race %d of %d)", s_tourn.page, s_tourn.cur + 1, s_tourn.count);
}

static void ug_postrace_speech(int ev);  // PlayPostRaceSpeech_Results, below

static void post_close_screen(void) {
	if (g_dlg.open)
		dialog_pop();
	speech_layer_closed(IG_LAYER);  // ~PostRaceResultsScreen 0x800a8510: StopSpeechStream
	g_layer = IG_LAYER;
	free(g_screen);
	g_screen = NULL;
	g_layer = 0;
	s_post.screen = POST_SCREEN_NONE;
}

static bool post_open_results(void) {
	g_layer = IG_LAYER;
	if (!load_screen("PostRaceResults.fng")) {
		g_layer = 0;
		return false;
	}
	if (s_tourn.active) {
		post_setup_results_page();
	} else {
		post_setup_racers();
		post_setup_times_or_scores();
	}
	s_post.screenObj = fe_find_object(0x798C7EFFu);
	s_post.advance = s_post.fading = false;
	layout_screen();
	// NotificationMessage 0x800a9d48: in the career (DAT_8033c38c 1), the event won
	// (HasEventUnofficiallyBeenWon), once Loading.fng is gone: PlayPostRaceSpeech_Results.
	if (g_postCareerKind >= 0 && post_career_won())
		ug_postrace_speech(-1);
	g_layer = 0;
	s_post.screen = POST_SCREEN_RESULTS;
	ulog("PostRaceResults.fng: %d drivers (Screen %d)", s_post.numDrivers, s_post.screenObj);
	for (int i = 0; i < s_post.stats->count && i < 4; i++) {
		const RaceStatsEntry* e = &s_post.stats->e[i];
		char t[RACE_TIME_TEXT], b[RACE_TIME_TEXT];
		race_time_print(t, e->raceTime, 0);
		race_time_print(b, e->bestLap, 0);
		ulog("PostRaceResults.fng: P%d driver %d status %d time [%s] best lap [%s]", e->rank, e->car, e->status, t, b);
	}
	return true;
}

static bool post_open_menu(void) {
	g_layer = IG_LAYER;
	if (!load_screen("PostRaceMenu.fng")) {
		g_layer = 0;
		return false;
	}
	for (int n = 1; n <= 6; n++) {
		fe_set_visible(post_obj("Button%d", n), false);
		fe_set_visible(post_obj("Button_%d", n), false);
	}
	// DAT_8027243c: {3, Quit 0xBC92E0F8, 0x03B7F8AE, Restart 0x80833FC2}; fewer than four buttons,
	// so TopBacking's "Init0%d" is not run.
	u32 k_label[POST_MAX_BUTTONS] = { 0xBC92E0F8u, 0x03B7F8AEu, 0x80833FC2u };
	s_post.count = 3;
	s_post.tourney = false;
	if (s_tourn.active) {
		// Setup 0x800a6b40, mode 1, a tournament: IsThereANextRace and CanAdvanceToNextRace give
		// five {Quit Event 0x5FCA71B2, View Stats, Restart Event 0x1269C0D9, Restart Race 0x4888E03E,
		// Continue Event 0x1C8DFAF9}; else four {Quit (0x2E4350C6; 0x3D82312B won as a Junkman /
		// Samantha event), View Stats, Restart Event, Restart Race}. Four or more: TopBacking's
		// "Init0<count>".
		static const u32 k5[5] = { 0x5FCA71B2u, 0x03B7F8AEu, 0x1269C0D9u, 0x4888E03Eu, 0x1C8DFAF9u };
		s_post.tourney = true;
		s_post.count = tourn_can_advance() ? 5 : 4;
		for (int n = 0; n < s_post.count; n++)
			k_label[n] = k5[n];
		if (s_post.count == 4)
			k_label[0] = post_career_won() && (g_postCareerKind == 2 || g_postCareerKind == 3) ? 0x3D82312Bu : 0x2E4350C6u;
		char init[16];
		snprintf(init, sizeof init, "Init0%d", s_post.count);
		const int tb = fe_find_object(fe_hash_upper("TopBacking"));
		if (tb >= 0)
			fes_set_script(&g_fes, tb, fe_hash_upper(init), true);
	} else if (g_postCareerKind >= 0) {
		// Mode 1, not a tournament (Setup 0x800a6b40): {3, 0x2E4350C6 (Quit), View Stats, Restart};
		// 0x3D82312B (Continue) when won and a Junkman / Samantha event. PORT: IsMagazineEvent and
		// AreThereTaskMagazinesWonButNotViewed (magazines) not yet.
		const bool cont = post_career_won() && (g_postCareerKind == 2 || g_postCareerKind == 3);
		k_label[0] = cont ? 0x3D82312Bu : 0x2E4350C6u;
	}
	for (int n = 0; n < s_post.count; n++) {
		fe_set_visible(post_obj("Button%d", n + 1), true);
		fe_set_visible(post_obj("Button_%d", n + 1), true);
		s_post.button[n] = fe_find_object(post_obj("Button%d", n + 1));
		fe_set_language_at(s_post.button[n], k_label[n]);
		if (!lang_text(k_label[n])[0])
			ulog("PostRaceMenu.fng: no language string 0x%08lX", (unsigned long)k_label[n]);
	}
	s_post.screenObj = fe_find_object(0x798C7EFFu);
	s_post.cur = s_post.count - 1;  // INIT: Button<count>
	if (s_post.button[s_post.cur] >= 0)
		fes_set_current_button(&g_fes, s_post.button[s_post.cur]);
	s_post.choice = 0;
	s_post.fading = false;
	layout_screen();
	g_layer = 0;
	s_post.screen = POST_SCREEN_MENU;
	if (s_post.tourney)
		ulog("PostRaceMenu.fng: the tournament's %d buttons (race %d of %d)", s_post.count, s_tourn.cur + 1,
		     s_tourn.count);
	ulog("PostRaceMenu.fng: buttons %d %d %d at y %.0f %.0f %.0f (Screen %d)", s_post.button[0], s_post.button[1],
	     s_post.button[2], s_post.button[0] >= 0 ? g_placed[s_post.button[0]].y : 0.0f,
	     s_post.button[1] >= 0 ? g_placed[s_post.button[1]].y : 0.0f,
	     s_post.button[2] >= 0 ? g_placed[s_post.button[2]].y : 0.0f, s_post.screenObj);
	return true;
}

// ---- RewardNotifier (cPostRaceScreenManager +0x0c; ctor 0x800ac93c) ----
// Built with the manager, before any screen: the list RewardPopup.fng pages through. An entry
// (0x108 bytes) is a title language hash (+0x08) and a text (+0x0c, 0xfc bytes, FEngSNPrintf of a
// localized format). Nothing is committed here: CommitWinEvent and the style commit
// (post_commit_style) do that.
#define RW_MAX 48
#define RW_TITLE_RACE  0x2CCB70AAu  // "Race Victory Reward"
#define RW_TITLE_STYLE 0x6A765215u  // "Style Reward"
static struct {
	int n, cur;  // +0x08 the current entry
	u32 title[RW_MAX];
	char text[RW_MAX][0xfc];
} s_rw;
static int g_postCareerEvent = -1;  // FERaceEvent +0x589c (desc +0): the career event's number
static int g_postCareerDiff = 1;    // DAT_80323a04: the career's difficulty
static bool g_postWonLatch;         // FERaceEvent +0x59dc: the purse and rewards already shown
                                    // (NotifyRestartCurrentRace 0x801b8400 after an unofficial win)
static const char* hud_ordinal(int n);  // GetLocalizedOrdinal 0x801b4220, below

static void rw_add(u32 title, const char* fmt, ...) {
	if (s_rw.n >= RW_MAX || !fmt || !fmt[0]) {
		ulog("RewardNotifier: entry dropped (%s)", s_rw.n >= RW_MAX ? "list full" : "no format text");
		return;
	}
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(s_rw.text[s_rw.n], sizeof s_rw.text[0], fmt, ap);
	va_end(ap);
	s_rw.title[s_rw.n] = title;
	ulog("RewardNotifier: entry %d [%s]", s_rw.n, s_rw.text[s_rw.n]);
	s_rw.n++;
}

// AddStyleRewards 0x800ac5c8: the rewards the race's points (UserProfile +0x28c plus
// (int)+0xbc x floor(+0xc0)) would unlock that are not unlocked yet, "Congratulations!^You have
// unlocked...^%s" (0x32F16F00) with each one's name. PORT: UnlockTeller's newly-unlocked vinyl
// bits (SetVinylGroupNewlyStyleUnlocked / SetSingleVinylNewlyStyleUnlocked, the garage's "new"
// markers) are not kept.
static void rw_add_style_rewards(const RaceStatsEntry* e) {
	teller_clear_style();
	if (!e)
		return;
	const int pts = (int)rd32le(g_userProfile.state + UP_S_28C) + (int)((float)(int)e->stylePoints * floorf(e->styleMult));
	u8 was[0x80], now[0x80];
	memcpy(was, g_userProfile.state + UP_S_290, sizeof was);
	memcpy(now, was, sizeof now);
	unl_style_rewards_to_buffer(now, pts);
	for (int i = 0; i < 0x80; i++)
		if (was[i] != now[i]) {
			rw_add(RW_TITLE_STYLE, lang_text(0x32F16F00u), lang_text(unl_style_reward_lang(i)));
			int type, level;
			u32 key;
			if (unl_style_reward_info(i, &type, &key, &level)) {
				if (type == 0)
					teller_set_vinyl_group(key, level);
				else if (type == 2)
					teller_set_single_vinyl(key);
				ulog("RewardNotifier: style reward %d (type %d, level %d) -- UnlockTeller +0x08 %08lx +0x0c %08lx +0x10 %08lx +0x14 %08lx +0x18 %08lx",
				     i, type, level, (unsigned long)rd32le(teller_base() + 8), (unsigned long)rd32le(teller_base() + 0xc),
				     (unsigned long)rd32le(teller_base() + 0x10), (unsigned long)rd32le(teller_base() + 0x14),
				     (unsigned long)rd32le(teller_base() + 0x18));
			}
		}
}

// AddMagazineTaskRewards 0x800ac81c: each task magazine (0xb..0x1a) won (its +1) and not viewed
// (DAT_8032bf40, the port's career MAG_VIEWED), TaskMagazineRewardLanguageHashes 0x802bb354's text;
// 0x17..0x1a (the online ones) are marked viewed here.
static void rw_add_magazine_tasks(u8* career) {
	static const u32 k_text[16] = { 0x08B85C11u, 0x08B85C12u, 0x08B85C13u, 0x08B85C14u, 0x08B85C15u, 0x08B85C16u,
		                            0x08B85C17u, 0x08B85C18u, 0x08B85C19u, 0x1FC3DE61u, 0x1FC3DE62u, 0x1FC3DE63u,
		                            0x04052B3Bu, 0x1FC3DE65u, 0x1FC3DE66u, 0x1FC3DE67u };
	if (!mag_task_won_not_viewed(career))
		return;
	for (int m = MAG_FIRST_TASK; m < MAG_FIRST_TASK + 16; m++)
		if (career[MAG_CAREER_BASE + m * MAG_SIZE + 1] && !career[MAG_VIEWED + m]) {
			rw_add(RW_TITLE_STYLE, "%s", lang_text(k_text[m - MAG_FIRST_TASK]));
			if ((unsigned)(m - 0x17) < 4)
				career[MAG_VIEWED + m] = 1;
		}
}

// AddDisplayEntry(RewardDesc*) 0x800ac148: {type, a, b} -> sprintf(GetLocalizedString(fmt),
// GetLocalizedString(key)).
static void rw_add_reward_desc(u32 type, u32 a, u32 b) {
	// UpgradeNameTable 0x802bb298.
	static const char* const k_upgrade[25] = { "PAINT", "DECALS", "MUFFLER_TIPS", "RIMS", "WINDOW_TINT", "SIDE_SKIRT",
		"HEAD_LIGHTS", "VINYLS", "SPOILERS", "FRONT_VALANCE", "TAIL_LIGHTS", "REAR_VALANCE", "HOODS", "ROOF_SCOOP",
		"NEON", "WIDE_BODY", "PERF_WEIGHT_REDUCTION", "PERF_BRAKES", "PERF_ENGINE_EXHAUST", "PERF_TRANSMISSION",
		"PERF_TIRES", "PERF_SUSPENSION", "PERF_TURBO", "PERF_ECU", "PERF_NOS" };
	// MapMagazineToName 0x802bb2fc: 11 {magazine, language hash} pairs (GetMagazineName 0x800ac114).
	static const u32 k_mag[11][2] = { { 0x16E178F5u, 0x50E70065u }, { 0x16E178F6u, 0x98F01A84u },
		{ 0x16E178F7u, 0x71372A28u }, { 0x16E178F8u, 0x0D74943Fu }, { 0x16E178F9u, 0xE93BB138u },
		{ 0x16E178FAu, 0xE90C59D7u }, { 0x16E178FBu, 0x024609F5u }, { 0x16E178FCu, 0x98F01A84u },
		{ 0x16E178FDu, 0xE93BB138u }, { 0xF31097C5u, 0x54EF0621u }, { 0xF31097C6u, 0x55B8D817u } };
	char k[64];
	u32 key = 0, fmt = 0;
	if (type == 0) {
		if (a < 25) {
			snprintf(k, sizeof k, "EVENT_REWARD_%s_LEVEL_%d", k_upgrade[a], (int)b);
			key = cp_hash(k);
		}
		fmt = a - 0x10 < 9 ? 0xA512F58Cu : a < 0x10 ? 0x43EEB333u : 0;
	} else if (type == 1) {
		for (int i = 0; i < 11; i++)
			if (k_mag[i][0] == a)
				key = k_mag[i][1];
		fmt = 0x7357569Fu;
	} else if (type == 2) {
		// GetCarTypeInfo(a): type 0xf (+0xc50) is "HYUNDAI" with the region's suffix, 0xe _USA but
		// in Europe. PORT: build region 0 (the PC's, as post_car_model_hash): _USA for both.
		const u8* cti = cp_car_type_info_at(g_globalB, g_globalBLen, (int)a);
		if (cti) {
			const u32 ct = rd32le(cti + 0xc50);
			snprintf(k, sizeof k, "EVENT_REWARD_CAR_%s%s", ct == 0xf ? "HYUNDAI" : (const char*)cti,
			         ct == 0xf || ct == 0xe ? "_USA" : "");
			key = cp_hash(k);
		}
		fmt = 0x32F16F00u;
	} else if (type == 3) {
		snprintf(k, sizeof k, "EVENT_REWARD_TRACK_%d%s", (int)a, b == 1 ? "_BACKWARD" : b == 0 ? "_FORWARD" : "");
		key = cp_hash(k);
		fmt = 0x32F16F00u;
	} else {
		return;  // 4: no entry
	}
	rw_add(RW_TITLE_RACE, fmt ? lang_text(fmt) : "", key ? lang_text(key) : "");
}

static bool post_career_won(void);
static bool tourn_more_races(void);

// RewardNotifier's ctor 0x800ac93c for this race (the career: major mode 1; else a quick race).
static void rw_build(const RaceStatsEntry* e) {
	memset(&s_rw, 0, sizeof s_rw);
	rw_add_style_rewards(e);
	if (g_postCareerKind < 0 || g_postCareerEvent < 0)
		return;
	u8* career = g_userProfile.state + UP_S_CAREER;
	const bool won = post_career_won() && !tourn_more_races();  // and IsEventComplete
	if (won)
		rw_add_magazine_tasks(career);
	const u8* d = career_event_desc(g_postCareerEvent);
	if (!d)
		return;
	if (won) {
		if (g_postWonLatch) {
			ulog("RewardNotifier: event %d's rewards already shown (+0x59dc)", g_postCareerEvent);
			return;
		}
		const int diff = g_postCareerDiff >= 0 && g_postCareerDiff <= 2 ? g_postCareerDiff : 1;
		u32 bits;
		memcpy(&bits, d + 0x28 + diff * 4, 4);  // AddPurseDisplayEntry 0x800ac380: (int) purse[difficulty]
		float purse;
		memcpy(&purse, &bits, 4);
		rw_add(RW_TITLE_RACE, lang_text(0x477A6F0Eu), (int)purse);
		bool unique = false;
		const int n = (int)rd32le(d + 0x74);
		for (int i = 0; i < n && i < 5; i++) {
			const u32 t = rd32le(d + 0x38 + 12 * i), a = rd32le(d + 0x3c + 12 * i), b = rd32le(d + 0x40 + 12 * i);
			if (t == 0 && b == 4)
				unique = true;
			else
				rw_add_reward_desc(t, a, b);
		}
		if (rd32le(d + 4) == 6) {  // AddDisplayEntry(RankDesc*) 0x800ac508: RankLabels 0x8027845c
			static const u32 k_rank[4] = { 0x280E96FEu, 0xD1B2B7ABu, 0xE55C93A9u, 0x90EF2B04u };
			const int rt = (s16)(d[0x34] | d[0x35] << 8), rank = (s16)(d[0x36] | d[0x37] << 8);
			char label[0x80];
			snprintf(label, sizeof label, "%s", rt >= 0 && rt < 4 ? lang_text(k_rank[rt]) : "");
			rw_add(RW_TITLE_RACE, lang_text(0x1258C9F5u), rank, hud_ordinal(rank), label);
		}
		if (unique) {  // AddUniqueEntry 0x800ac480
			char k[48];
			snprintf(k, sizeof k, "EVENT_REWARD_EVENT_%d_UNIQUE", g_postCareerEvent);
			rw_add(RW_TITLE_RACE, "%s", lang_text(cp_hash(k)));
		}
	} else {
		// HasEventUnofficiallyBeenCompleted 0x801b8a4c: every track run (state >= 3) -- a
		// tournament's last race, any other event's only one. AddTryAgainEntry 0x800ac404.
		bool done = true;
		for (int t = 0; s_tourn.active && t < s_tourn.count; t++)
			done = done && s_tourn.state[t] >= 3;
		if (done)
			rw_add(RW_TITLE_RACE, "%s", lang_text(0x91F8C75Du));
	}
}

// ---- RewardPopupScreen (RewardPopup.fng; ctor 0x800acbb8) ----
// SummonCurrentReward 0x800acbfc: RewardBlurb's AnimateIn restarted, RewardBlurbString the entry's
// text, Victory_Title its title. NotificationMessage 0x800acc7c: PAD_ACCEPT (0x406415E3, from
// BlackScreenBack's MsgR) MaybeNextReward 0x800ac0bc, else ChangeToNextScreen; PAD_BACK
// (0x911AB364) MaybePrevReward 0x800ac0e8, else ChangeToPrevScreen. PORT: A, START or a tap is
// accept, B back.
static void rw_summon(void) {
	g_layer = IG_LAYER;
	const int blurb = fe_find_object(0x7C34F6DBu);
	if (blurb >= 0)
		fes_set_script(&g_fes, blurb, 0x375CFFF5u, true);  // "AnimateIn"
	fe_printf(0xEB61DD92u, "%s", s_rw.text[s_rw.cur]);
	fe_set_language_at(fe_find_object(0xE4FD6AD0u), s_rw.title[s_rw.cur]);
	layout_screen();
	g_layer = 0;
	ulog("RewardPopup.fng: entry %d of %d", s_rw.cur + 1, s_rw.n);
}

static bool post_open_rewards(void) {
	if (s_rw.n <= 0)
		return false;
	g_layer = IG_LAYER;
	if (!load_screen("RewardPopup.fng")) {
		g_layer = 0;
		return false;
	}
	g_layer = 0;
	s_post.screen = POST_SCREEN_REWARDS;
	if (s_rw.cur < 0 || s_rw.cur >= s_rw.n)
		s_rw.cur = 0;
	rw_summon();
	return true;
}

// ---- StyleRewardAnimator (StyleAnimator.fng; ctor 0x800ad838) and its PostRaceStyleAnimator
// (+0x3c; ctor 0x800ad6a4, Update 0x800acf88, ShowRewardProgressBar 0x800ad4b4, SkipAnimation
// 0x800ad640). Each moment with points counts up (PostRaceStyleItem::Update 0x800acda4: blank
// 0.5 s, up to its points by 1.75 s, held until 2.55 s), then the multiplier (0.5 s), then the
// total (points x multiplier) counts up from 0.5 s to 3.0 s with the progress bar towards the next
// style reward. NotificationMessage 0x800ad8ac: PAD_ACCEPT skips to the end, or once there
// ChangeToNextScreen; PAD_BACK ChangeToPrevScreen. RealTimer ticks (4000 a second): PORT
// osGetTime's milliseconds.
#define STY_FLASHY 0x5BD334E6u
#define STY_CATEGORY 0xB0116B0Eu
#define STY_CATEGORY_POINTS 0x46409E4Bu
#define STY_COUNTING 0x5EB6CEF4u
#define STY_MULT_GROUP 0xBB462F64u
#define STY_MULT_HEADING 0xD3300807u
#define STY_MULT 0x618EB2D7u
#define STY_TOTAL_GROUP 0x1AC732CDu
#define STY_TOTAL 0x11BBE03Fu
#define STY_BAR 0x282D2C0Au
static struct {
	int n, cur, state;           // +0x08 state, +0x0c the current item
	u32 name[STYLE_MOMENTS];     // the items' moment names (language hashes)
	int pts[STYLE_MOMENTS];      // +0x4c each item's points
	u64 start, t1, t2;           // the item's start (+0x08), states 1 (+0x1c) and 2 (+0x20)
	int mult, sub, sum, profile; // +0x24, +0x28, +0x30, +0x34
} s_sty;

static void sty_flashy(u32 obj) {
	const int o = fe_find_object(obj);
	if (o >= 0)
		fes_set_script(&g_fes, o, STY_FLASHY, true);
}

static float sty_secs(u64 since) {
	return (float)(osGetTime() - since) * 0.001f;
}

// ShowRewardProgressBar: GetBoundingStyleRewards around `points`; the fraction between them (1 past
// the last reward), at least 0; RewardStyleBar SetSize(frac x 406, its height), SetTopLeft(-180, y).
static void sty_bar(int points) {
	const int o = fe_find_object(STY_BAR);
	if (o < 0)
		return;
	int next, prev;
	unl_bounding_style_rewards(points, &next, &prev);
	float frac = 1.0f;
	if (next >= 0) {
		const float nc = (float)unl_style_reward_cost(next);
		if (prev >= 0) {
			const float pc = (float)unl_style_reward_cost(prev);
			frac = ((float)points - pc) / (nc - pc);
		} else {
			frac = (float)points / nc;
		}
	}
	if (frac < 0.0f)
		frac = 0.0f;
	const float w = frac * 406.0f;
	g_fes.obj[o].data[FES_SIZE] = w;
	g_fes.obj[o].data[FES_POS] = -180.0f + w * 0.5f;  // an image's position is its centre
}

// PostRaceStyleItem::Start 0x800acd64.
static void sty_start_item(void) {
	s_sty.start = osGetTime();
	sty_flashy(STY_CATEGORY);
}

// PostRaceStyleItem::Update: the text and the value counted so far (0 outside the count-up and the
// hold); IsFinished 0x800acf2c past 2.55 s.
static int sty_item_update(char* buf, size_t len, bool* finished) {
	const float t = sty_secs(s_sty.start);
	const int pts = s_sty.pts[s_sty.cur];
	*finished = t > 2.55f;
	if (0.0f < t && t < 0.5f) {
		buf[0] = 0;
		return 0;
	}
	if (0.5f < t && t < 1.75f) {
		const int v = (int)((float)pts * (1.0f - (1.75f - t) / 1.25f) + 0.5f);
		snprintf(buf, len, "%d", v);
		return v;
	}
	snprintf(buf, len, "%d", pts);
	return 1.75f < t && t < 2.55f ? pts : 0;
}

// State 3 (SkipAnimation's target): everything at its final value.
static void sty_show_final(void) {
	const int total = s_sty.sum * s_sty.mult;
	fe_set_visible(STY_MULT_GROUP, true);
	fe_set_visible(STY_TOTAL_GROUP, true);
	fe_printf(STY_CATEGORY, "%s", lang_text(s_sty.name[s_sty.n - 1]));
	fe_printf(STY_CATEGORY_POINTS, "%d", s_sty.pts[s_sty.n - 1]);
	fe_printf(STY_COUNTING, "%d", s_sty.sum);
	fe_printf(STY_MULT, "%d", s_sty.mult);
	fe_printf(STY_TOTAL, "%d", total);
	sty_bar(total + s_sty.profile);
}

static void sty_update(void) {
	char buf[16];
	if (s_sty.state == 0) {
		bool fin;
		const int s = sty_item_update(buf, sizeof buf, &fin);
		const int item = s_sty.cur;
		if (fin) {
			s_sty.sub += s_sty.pts[item];
			if (item + 1 >= s_sty.n) {
				s_sty.state = 1;
				s_sty.t1 = osGetTime();
				sty_flashy(STY_MULT);
				sty_flashy(STY_MULT_HEADING);
			} else {
				s_sty.cur++;
				sty_start_item();
				sty_flashy(STY_COUNTING);
				sty_flashy(STY_CATEGORY);
			}
		}
		fe_printf(STY_CATEGORY, "%s", lang_text(s_sty.name[item]));
		fe_printf(STY_CATEGORY_POINTS, "%s", buf);
		fe_printf(STY_COUNTING, "%d", s_sty.sub + s);
		fe_set_visible(STY_MULT_GROUP, false);
		fe_set_visible(STY_TOTAL_GROUP, false);
		sty_bar(s_sty.profile);
	} else if (s_sty.state == 1) {
		fe_set_visible(STY_MULT_GROUP, true);
		fe_set_visible(STY_TOTAL_GROUP, false);
		fe_printf(STY_MULT, "%d", s_sty.mult);
		if (sty_secs(s_sty.t1) > 0.5f) {
			s_sty.t2 = osGetTime();
			s_sty.state = 2;
			sty_flashy(STY_TOTAL);
		}
		sty_bar(s_sty.profile);
	} else if (s_sty.state == 2) {
		const float t = sty_secs(s_sty.t2);
		const int total = s_sty.sum * s_sty.mult;
		fe_set_visible(STY_TOTAL_GROUP, true);
		if (0.0f < t && t < 0.5f) {
			snprintf(buf, sizeof buf, "%d", s_sty.sub);
		} else if (0.5f < t && t < 3.0f) {
			const int v = (int)((float)total * (1.0f - (3.0f - t) / 2.5f) + 0.5f);
			snprintf(buf, sizeof buf, "%d", v);
			sty_bar(v + s_sty.profile);
		} else {
			snprintf(buf, sizeof buf, "%d", total);
			s_sty.state = 3;
			sty_bar(total + s_sty.profile);
			sty_flashy(STY_TOTAL);
			ulog("StyleAnimator.fng: %d points x %d = %d (profile %d -> %d)", s_sty.sum, s_sty.mult, total,
			     s_sty.profile, s_sty.profile + total);
		}
		fe_printf(STY_TOTAL, "%s", buf);
	} else {
		sty_show_final();
	}
}

// NeedToSeePostRaceStyle 0x800abbd8: the player's (int)+0xbc is not 0.
static bool post_need_style(const RaceStatsEntry* e) {
	return e && (int)e->stylePoints != 0;
}

static bool post_open_style(void) {
	const RaceStatsEntry* e = s_post.stats ? racestats_for_driver(s_post.stats, 0) : NULL;
	if (!post_need_style(e))
		return false;
	memset(&s_sty, 0, sizeof s_sty);
	for (int t = 0; t < STYLE_MOMENTS; t++) {
		const int p = style_moment_enabled(t) ? (int)style_moment_total(t) : 0;
		if (p != 0) {
			s_sty.name[s_sty.n] = style_name(t);
			s_sty.pts[s_sty.n++] = p;
			s_sty.sum += p;
		}
	}
	if (s_sty.n == 0) {  // PORT: retail does not guard an empty list
		ulog("StyleAnimator.fng: %d style points but no moment has any -- skipped", (int)e->stylePoints);
		return false;
	}
	g_layer = IG_LAYER;
	if (!load_screen("StyleAnimator.fng")) {
		g_layer = 0;
		return false;
	}
	s_sty.mult = (int)e->styleMult;
	s_sty.profile = (int)rd32le(g_userProfile.state + UP_S_28C);
	fe_printf(0x996CA13Fu, "%s", g_userProfile.name);  // UserName
	sty_start_item();
	sty_update();
	layout_screen();
	g_layer = 0;
	s_post.screen = POST_SCREEN_STYLE;
	ulog("StyleAnimator.fng: %d moments, %d points (stats %d), multiplier %d, profile %d", s_sty.n, s_sty.sum,
	     (int)e->stylePoints, s_sty.mult, s_sty.profile);
	for (int i = 0; i < s_sty.n; i++)
		ulog("StyleAnimator.fng:   %s %d", lang_text(s_sty.name[i]), s_sty.pts[i]);
	return true;
}

// UserHasChosenToCommitResults 0x800a7378 (quit), DoRestartRace 0x800a7730 and DoNextRaceInEvent:
// the human's (int)+0xbc x floor(+0xc0), when above 0, onto UserProfile +0x28c (at least 0), then
// CommitUnlockStyleRewards 0x800b77b0 (UnlockStyleRewardsToBuffer into +0x290).
static void post_commit_style(void) {
	const RaceStatsEntry* e = s_post.stats ? racestats_for_driver(s_post.stats, 0) : NULL;
	if (!e)
		return;
	const float add = (float)(int)e->stylePoints * floorf(e->styleMult);
	if (!(add > 0.0f))
		return;
	int tot = (int)rd32le(g_userProfile.state + UP_S_28C) + (int)add;
	if (tot < 0)
		tot = 0;
	wr32le(g_userProfile.state + UP_S_28C, (u32)tot);
	unl_style_rewards_to_buffer(g_userProfile.state + UP_S_290, tot);
	ulog("PostRace: style points committed: +%d, profile total %d", (int)add, tot);
}

// cPostRaceScreenManager's list (the ctor 0x800abd40): Results, Style (NeedToSeePostRaceStyle),
// Rewards (NeedToSeePostRaceRewards 0x800abb58: the RewardNotifier list not empty), Menu.
// ChangeToNextScreen 0x800aba18 / ChangeToPrevScreen 0x800aba90: nothing past the end or before
// the root. PORT: a package that does not open is passed over in the same direction.
static bool post_open_kind(int kind) {
	return kind == POST_SCREEN_RESULTS ? post_open_results()
	     : kind == POST_SCREEN_STYLE   ? post_open_style()
	     : kind == POST_SCREEN_REWARDS ? post_open_rewards()
	                                   : post_open_menu();
}

static bool post_change_screen(int dir) {
	int p = s_post.pos + dir;
	if (p < 0 || p >= s_post.nList)
		return false;
	if (s_post.screen != POST_SCREEN_NONE)
		post_close_screen();
	for (; p >= 0 && p < s_post.nList; p += dir) {
		s_post.pos = p;
		if (post_open_kind(s_post.list[p]))
			return true;
	}
	s_post.pos = s_post.nList - 1;  // PORT: the menu as the last resort
	return post_open_menu();
}

// The race has reached its post-race state: the first screen of cPostRaceScreenManager's list.
static bool post_open(const RaceStats* st, int numDrivers) {
	if (!g_inGameB || !st)
		return false;
	trackworld_trim("the post-race screens");
	memset(&s_post, 0, sizeof s_post);
	s_post.stats = st;
	s_post.numDrivers = numDrivers;
	if (s_tourn.active) {
		// NotifyRaceIsOver 0x801b8384 -> CalculateUnofficialResultsRace: this track's result
		// (state 3). PORT: the results open on their first page (retail keeps r13-0x74cc).
		const int t = s_tourn.cur;
		s_tourn.state[t] = 3;
		s_tourn.status[t] = 0;
		memset(s_tourn.pos[t], 0, sizeof s_tourn.pos[t]);
		for (int i = 0; i < st->count && i < RACE_MAX_CARS; i++) {
			const RaceStatsEntry* e = &st->e[i];
			if (e->car >= 0 && e->car < RACE_MAX_CARS)
				s_tourn.pos[t][e->car] = e->rank;
			if (e->car == 0)
				s_tourn.status[t] = e->status;
		}
		s_tourn.numDrivers = numDrivers < RACE_MAX_CARS ? numDrivers : RACE_MAX_CARS;
		s_tourn.page = 0;
		int order[RACE_MAX_CARS];
		tourn_standings(order);
		ulog("Tournament: race %d of %d over: the player P%d (status %d), %d points this race, %d in all; "
		     "leader driver %d (%d)", t + 1, s_tourn.count, s_tourn.pos[t][0], s_tourn.status[t], tourn_points(t, 0),
		     tourn_total(0), order[0], tourn_total(order[0]));
	}
	g_dlgLayer = IGD_LAYER;
	// The ctor: the RewardNotifier first, then the list.
	const RaceStatsEntry* me = racestats_for_driver(st, 0);
	rw_build(me);
	s_post.list[s_post.nList++] = POST_SCREEN_RESULTS;
	if (post_need_style(me))
		s_post.list[s_post.nList++] = POST_SCREEN_STYLE;
	if (s_rw.n > 0)
		s_post.list[s_post.nList++] = POST_SCREEN_REWARDS;
	s_post.list[s_post.nList++] = POST_SCREEN_MENU;
	ulog("cPostRaceScreenManager: results%s%s, menu (style points %d x %.2f, %d reward entries)",
	     post_need_style(me) ? ", style" : "", s_rw.n > 0 ? ", rewards" : "", me ? (int)me->stylePoints : 0,
	     me ? (double)me->styleMult : 0.0, s_rw.n);
	s_post.pos = -1;
	if (post_change_screen(1))
		return true;
	g_dlgLayer = 1;
	return false;
}

static void post_close(void) {
	if (s_post.screen != POST_SCREEN_NONE)
		post_close_screen();
	g_dlgLayer = 1;
}

static void post_menu_click(int n) {
	fesound_event(FE_SOUND_MENU_SELECT);
	if (n == 0) {  // Quit 0x800a7230: mode 2's text 0x79DEE3E5
		ulog("PostRaceMenu.fng: quit");
		u32 text = 0x79DEE3E5u;
		if (g_postCareerKind >= 0)  // mode 1: 0xFA1FE73B (a tournament not won: 0x0A1048AB); a won
			                        // Junkman / Samantha event's 0x91E8B718
			text = post_career_won() && (g_postCareerKind == 2 || g_postCareerKind == 3) ? 0x91E8B718u
			     : s_tourn.active && !post_career_won()                                     ? 0x0A1048ABu
			                                                                                 : 0xFA1FE73Bu;
		const DialogConfig c = { text, 0x639u, 0x7E9CCC8Fu, 0x541389E5u, 0, 0, DLG_BUTTON2 };
		dialog_open("MU_PostRaceConfirm.fng", &c, NULL);
	} else if (n == 1) {  // ViewStats 0x800dd51c: +0x54 unless back (+0x40) is set
		ulog("PostRaceMenu.fng: view stats");
		if (!s_post.choice)
			s_post.choice = POST_CHOICE_STATS;
	} else if (s_post.tourney && n == 2) {  // RestartEvent 0x800a7610: 0x36E77D12 sets +0x50
		ulog("PostRaceMenu.fng: restart event");
		const DialogConfig c = { 0x5A1CD15Du, 0x639u, 0x36E77D12u, 0x541389E5u, 0, 0, DLG_BUTTON2 };
		dialog_open("MU_PostRaceConfirm.fng", &c, NULL);
	} else if (s_post.tourney && n == 4) {  // ContinueEvent 0x800a76a0: 0x64BF64D2 sets +0x4c
		ulog("PostRaceMenu.fng: continue event");
		const DialogConfig c = { 0x5DDB911Du, 0x639u, 0x64BF64D2u, 0x541389E5u, 0, 0, DLG_BUTTON2 };
		dialog_open("MU_PostRaceConfirm.fng", &c, NULL);
	} else {  // RestartRace 0x800a7580
		ulog("PostRaceMenu.fng: restart");
		const DialogConfig c = { 0xB6583410u, 0x639u, 0xE1A57D51u, 0x541389E5u, 0, 0, DLG_BUTTON2 };
		dialog_open("MU_PostRaceConfirm.fng", &c, NULL);
	}
}


// PostRaceStatsScreen (PostRaceStats.fng; ctor 0x800aa230), one racer's numbers a page. The ctor
// starts on the first Player's RacingCar finish position (Car +0x1c's +0x0c; 1 with no Player)
// and runs Init 0x800aa33c (its objects by name) and Setup 0x800aa5b4.
// NotificationMessage 0x800aa2a8: back (0x911AB364), a click (0x0C407210) or 0x406415E3 switch
// back to PostRaceMenu.fng (FEngSwitchPackages, no fade); left (0x9120409E) / right
// (0xB5971BF1) Scroll 0x800aa770 to the previous / next racer (no wrap; the move's sound,
// TranslateLeftRightIntoSound(msg, 1, 2), when the page changed).
// PORT: A, B, START or a tap goes back to the menu; the D-pad's left / right scroll.
// SetupDrift 0x800aa8f8: the racer's name and place, rows 1-2 shown, ShowLaps, DrawLapScores,
// DrawBestDriftScore (row 1), DrawLongestDrift (row 2), DrawOnlineReputation.
static int post_stats_page(void) {
	const Race* r = racescene_race();
	if (r)
		for (int i = 0; i < r->numCars && i < RACE_MAX_CARS; i++) {
			const RacingCar* rc = r->order[i];
			if (rc && r->input && r->input[rc->car].isPlayer)
				return rc->finishRank;
		}
	return 1;
}

static void post_stats_row(int k, bool visible) {  // DataName_<k+1> (+0xc0) / Data_<k+1> (+0xe8)
	fe_set_visible(post_obj("DataName_%d", k + 1), visible);
	fe_set_visible(post_obj("Data_%d", k + 1), visible);
}

// ShowLaps 0x800aab24 / HideLaps 0x800aaba4.
static void post_stats_laps(bool visible) {
	for (int n = 1; n <= 10; n++) {
		fe_set_visible(post_obj("LapNumber_%d", n), visible);
		fe_set_visible(post_obj("AllLapTimes_%d", n), visible);
		fe_set_visible(post_obj("PositionAfterEachLap_%d", n), visible);
	}
	for (int n = 1; n <= 5; n++)
		fe_set_visible(post_obj("TextBack_%d", n), visible);
	fe_set_visible(fe_hash_upper("AllLapTimesTitle"), visible);
	fe_set_visible(fe_hash_upper("PositionAfterEachLapTitle"), visible);
}

static void post_stats_name(int k, u32 hash) {
	fe_set_language_at(fe_find_object(post_obj("DataName_%d", k + 1)), hash);
}

static int post_stats_data(int k) {
	return fe_find_object(post_obj("Data_%d", k + 1));
}

// LocalizeFloat(buf, 8, fmt, v) then "%s %s" with the unit's language string. PORT: English
// (a '.' decimal point). The units flag (0x802f57ed, Options > Display): miles, mph (x 2.237,
// 0x8569AB44) and miles (/ 1600, 0x03458A59); metric, km/h (x 3.6, 0x8569A25F) and km (/ 1000,
// 0xBCEA).
static void post_stats_value(int k, float v, u32 unit) {
	char b[8];
	snprintf(b, sizeof b, "%3.2f", (double)v);
	fe_printf_at(post_stats_data(k), "%s %s", b, lang_text(unit));
}

// A speed in m/s, in the units flag's units.
static void post_stats_speed(int k, float mps) {
	post_stats_value(k, mps * (g_optMetric ? 3.6f : 2.237f), g_optMetric ? 0x8569A25Fu : 0x8569AB44u);
}

// DrawFinishTime 0x800aad04: flags 4 (zeros), or 0x61C9B7A2 for no time.
static void post_stats_finish_time(int k, const RaceStatsEntry* e) {
	post_stats_name(k, 0xF9D7F4C2u);
	if ((float)e->raceTime * 0.00025f <= 0.0f) {  // DAT_802727a0 / a4
		fe_set_language_at(post_stats_data(k), 0x61C9B7A2u);
		return;
	}
	char t[RACE_TIME_TEXT];
	race_time_print(t, e->raceTime, 4);
	fe_printf_at(post_stats_data(k), "%s", t);
}

// DrawTimeBehind 0x800aade4: the gap to the first entry (flags 2), 0x61C9B7A2 for the leader or no
// time, the status texts of SetupRaceTimes for a car that did not complete the race.
static void post_stats_time_behind(int k, const Race* r, const RacingCar* rc, const RaceStatsEntry* e) {
	post_stats_name(k, 0xAB44ED8Bu);
	const int o = post_stats_data(k);
	const int s = rc->finishReason;
	if (s == RACE_FINISH_COMPLETED) {
		if (rc != r->order[0] && (float)e->raceTime * 0.00025f > 0.0f) {  // DAT_802727b0 / b4
			char t[RACE_TIME_TEXT];
			race_time_print(t, e->raceTime - s_post.stats->e[0].raceTime, 2);
			fe_printf_at(o, "%s", t);
			return;
		}
		fe_set_language_at(o, 0x61C9B7A2u);
		return;
	}
	fe_set_language_at(o, s == 7 ? 0xB7B75185u : s == 3 ? 0x5D82DBA2u : s == 6 ? 0x01E66364u
	                      : s == 9 ? 0x1CE129E0u : s == 10 ? 0xA7DB717Fu : 0xD4293449u);
}

// DrawBestLapTime 0x800ab278.
static void post_stats_best_lap(int k, const RaceStatsEntry* e) {
	post_stats_name(k, 0xAE280D3Du);
	if ((float)e->bestLap * 0.00025f <= 0.0f) {  // DAT_802727c0 / c4
		fe_set_language_at(post_stats_data(k), 0x61C9B7A2u);
		return;
	}
	char t[RACE_TIME_TEXT];
	race_time_print(t, e->bestLap, 0);
	fe_printf_at(post_stats_data(k), "%s", t);
}

// DrawLapTimes 0x800aaf80: lap number ("%2d"), lap time (flags 0) and position after the lap
// ("%2d") for each lap (all of them for a car that completed the race, else the laps it did); a
// sprint track (TrackInfo +0x74 & 4) has one row, the race time, under title 0x174CC8DC. The rows
// after the last are hidden with TextBack_<row / 2 + 1>.
static void post_stats_lap_times(const RaceStatsEntry* e, bool sprint, int laps) {
	char t[RACE_TIME_TEXT];
	int n = 0;
	if (!sprint) {
		const int count = e->status != RACE_FINISH_COMPLETED ? e->lapsDone : laps;
		for (; n < count && n < 10; n++) {
			fe_printf(post_obj("LapNumber_%d", n + 1), "%2d", n + 1);
			race_time_print(t, e->lapTime[n + 1], 0);
			fe_printf(post_obj("AllLapTimes_%d", n + 1), "%s", t);
			fe_printf(post_obj("PositionAfterEachLap_%d", n + 1), "%2d", e->lapPos[n]);
		}
	} else {
		n = 1;
		fe_set_language_at(fe_find_object(fe_hash_upper("AllLapTimesTitle")), 0x174CC8DCu);
		race_time_print(t, e->raceTime, 0);
		fe_printf(post_obj("AllLapTimes_%d", 1), "%s", t);
		fe_printf(post_obj("PositionAfterEachLap_%d", 1), "%2d", e->lapPos[0]);
	}
	for (; n < 10; n++) {
		fe_set_visible(post_obj("LapNumber_%d", n + 1), false);
		fe_set_visible(post_obj("AllLapTimes_%d", n + 1), false);
		fe_set_visible(post_obj("PositionAfterEachLap_%d", n + 1), false);
		fe_set_visible(post_obj("TextBack_%d", n / 2 + 1), false);
	}
}

// DrawLapScores 0x800ab148: AllLapTimesTitle the lap score title (0xF0952942),
// PositionAfterEachLapTitle hidden; for laps 1..TheRaceParameters +0x30 the lap number ("%d",
// DAT_802725ec), the lap's score (+0xc8[lap], "%d" DAT_802725c8) and the place after it
// (+0x120[lap - 1], "%d"); the rows after hidden with TextBack_<row / 2 + 1>.
// NFSUG-3DS: retail has no cap at 10 laps (the objects end at 10); the port stops there.
static void post_stats_lap_scores(const RaceStatsEntry* e, int laps) {
	fe_set_language_at(fe_find_object(fe_hash_upper("AllLapTimesTitle")), 0xF0952942u);
	fe_set_visible(fe_hash_upper("PositionAfterEachLapTitle"), false);
	int n = 0;
	while (n < laps && n < 10) {
		n++;
		fe_printf(post_obj("LapNumber_%d", n), "%2d", n);
		fe_printf(post_obj("AllLapTimes_%d", n), "%d", e->lapScore[n]);
		fe_printf(post_obj("PositionAfterEachLap_%d", n), "%d", e->driftLapPos[n - 1]);
	}
	for (; n < 10; n++) {
		fe_set_visible(post_obj("LapNumber_%d", n + 1), false);
		fe_set_visible(post_obj("AllLapTimes_%d", n + 1), false);
		fe_set_visible(post_obj("PositionAfterEachLap_%d", n + 1), false);
		fe_set_visible(post_obj("TextBack_%d", n / 2 + 1), false);
	}
}

// DrawRacerName 0x800aac24 ("%s - %s": the name and the car model's text) and DrawFinishPos
// 0x800aacd0 ("0%d", DAT_80272790: the page).
static void post_stats_header(const RacingCar* rc, int page) {
	const int k = rc->car >= 0 && rc->car < RACE_MAX_CARS ? rc->car : 0;
	const char* model = s_postDriver[k].cti ? lang_text(post_car_model_hash(s_postDriver[k].cti)) : "";
	fe_printf(fe_hash_upper("RacerName"), "%s - %s", s_postDriver[k].name ? s_postDriver[k].name : "", model);
	fe_printf(fe_hash_upper("RaceFinishedPosition"), "0%d", page);
}

// Setup 0x800aa5b4 for page `page` (1..Race +0x24): HideLaps, every data row hidden, then
// SetupDrag / SetupDrift / SetupCircuit for Race +0x530 order[page - 1]; the mouse arrows
// (mouse_over_L / _R) hide at the first / last page.
static void post_stats_setup(int page) {
	const Race* r = racescene_race();
	post_stats_laps(false);
	for (int k = 0; k < 9; k++)
		post_stats_row(k, false);
	// NFSUG-3DS: retail reads order[page - 1] unchecked (page 0 when the player had no finish
	// position); the port keeps the page in range.
	const RacingCar* rc = r && page >= 1 && page <= r->numCars ? r->order[page - 1] : NULL;
	const RaceStatsEntry* e = rc && rc->rank >= 1 && rc->rank <= s_post.stats->count ? &s_post.stats->e[rc->rank - 1] : NULL;
	if (rc && e) {
		post_stats_header(rc, page);
		// TheRaceParameters +0x60 (or r13-0x7a54) a drag race, +0x64 (or r13-0x7a58) a drift race;
		// the port's RaceParams drag / drift.
		if (r->params.drag) {  // SetupDrag 0x800aa830
			for (int k = 0; k < 5; k++)
				post_stats_row(k, true);
			post_stats_finish_time(0, e);
			post_stats_time_behind(1, r, rc, e);
			post_stats_name(2, 0x5D304669u);  // DrawMaxSpeed 0x800ab35c
			post_stats_speed(2, e->topSpeed);
			post_stats_name(3, 0x680AC597u);  // DrawPerfectShiftRatio 0x800ab744
			fe_printf_at(post_stats_data(3), "%d/%d", e->perfectShifts, e->shifts);
			post_stats_name(4, 0x050B14E9u);  // DrawPercentage 0x800ab7c4
			char b[16];
			snprintf(b, sizeof b, "%3.1f", e->shifts > 0 ? (double)((float)e->perfectShifts / (float)e->shifts * 100.0f) : 0.0);
			fe_printf_at(post_stats_data(4), "%s%%", b);
		} else if (r->params.drift) {  // SetupDrift 0x800aa8f8
			post_stats_row(0, true);
			post_stats_row(1, true);
			post_stats_laps(true);
			post_stats_lap_scores(e, r->params.laps);
			post_stats_name(0, 0xD7D8CA79u);  // DrawBestDriftScore 0x800ab96c: +0x148, "%d"
			fe_printf_at(post_stats_data(0), "%d", e->bestDrift);
			// DrawLongestDrift 0x800ab8c0: LocalizeFloat(buf, 8, "%f", +0x14c), "%s %s" with 0x3DC85838.
			post_stats_name(1, 0x5C17EC47u);
			char b[8], wide[48];  // LocalizeFloat's 8 bytes: the text cut to 7 characters
			snprintf(wide, sizeof wide, "%f", (double)e->longestDrift);
			memcpy(b, wide, 7);
			b[7] = 0;
			fe_printf_at(post_stats_data(1), "%s %s", b, lang_text(0x3DC85838u));
			ulog("PostRaceStats.fng: SetupDrift -- best drift %d, longest [%s %s], laps %d, first lap %d (place %d)",
			     e->bestDrift, b, lang_text(0x3DC85838u), r->params.laps, e->lapScore[1], e->driftLapPos[0]);
		} else {  // SetupCircuit 0x800aa99c
			for (int k = 0; k < 5; k++)
				post_stats_row(k, true);
			post_stats_laps(true);
			const bool sprint = s_postTrackInfo && (rd32le(s_postTrackInfo + 0x74) & TI_USE_SPRINT);
			post_stats_lap_times(e, sprint, r->params.laps);
			int k = 0;
			post_stats_finish_time(k++, e);
			post_stats_time_behind(k++, r, rc, e);
			if (!sprint) {
				post_stats_row(5, true);
				post_stats_row(6, true);
				post_stats_best_lap(k++, e);
			}
			post_stats_name(k, 0x5D304669u);  // DrawMaxSpeed
			post_stats_speed(k++, e->topSpeed);
			post_stats_name(k, 0x5F38E63Eu);  // DrawAverageSpeed 0x800ab480
			post_stats_speed(k++, e->avgSpeed);
			post_stats_name(k, 0x96DD344Fu);  // DrawOdometer 0x800ab620
			post_stats_value(k++, e->distance / (g_optMetric ? 1000.0f : 1600.0f), g_optMetric ? 0xBCEAu : 0x03458A59u);
			if (!sprint) {
				post_stats_name(k, 0xADBFD917u);  // DrawNumLapsLed 0x800ab5a4
				fe_printf_at(post_stats_data(k), "%2d", e->lapsLed);
			}
		}
		// DrawOnlineReputation 0x800a8104: hides both.
		fe_set_visible(fe_hash_upper("Rep_WonLoss_Data_Title"), false);
		fe_set_visible(fe_hash_upper("Rep_WonLoss_Data"), false);
	}
	fe_set_visible(fe_hash_upper("mouse_over_L"), true);
	fe_set_visible(fe_hash_upper("mouse_over_R"), true);
	const int count = r ? r->numCars : 1;
	if (page == 1) {
		fe_set_visible(fe_hash_upper("mouse_over_L"), false);
		if (count == 1)
			fe_set_visible(fe_hash_upper("mouse_over_R"), false);
	} else if (page == count) {
		fe_set_visible(fe_hash_upper("mouse_over_R"), false);
	}
	if (e) {
		char t[RACE_TIME_TEXT];
		race_time_print(t, e->raceTime, 4);
		const float k = g_optMetric ? 3.6f : 2.237f;
		const char* u = g_optMetric ? "km/h" : "mph";
		ulog("PostRaceStats.fng: page %d -- P%d driver %d, time [%s], top %.1f %s, avg %.1f %s, %.0f m, laps led %d",
		     page, e->rank, e->car, t, (double)(e->topSpeed * k), u, (double)(e->avgSpeed * k), u,
		     (double)e->distance, e->lapsLed);
	}
}

static bool post_open_stats(void) {
	g_layer = IG_LAYER;
	if (!load_screen("PostRaceStats.fng")) {
		g_layer = 0;
		return false;
	}
	s_post.page = post_stats_page();
	post_stats_setup(s_post.page);
	s_post.screenObj = -1;
	layout_screen();
	g_layer = 0;
	s_post.screen = POST_SCREEN_STATS;
	return true;
}

// Scroll 0x800aa770 (0x9120409E the previous racer, 0xB5971BF1 the next; clamped to 1..Race +0x24).
static void post_stats_scroll(bool next) {
	const Race* r = racescene_race();
	const int count = r ? r->numCars : 1;
	const int was = s_post.page;
	s_post.page = next ? (was + 1 > count ? count : was + 1) : (was - 1 < 1 ? 1 : was - 1);
	g_layer = IG_LAYER;
	post_stats_setup(s_post.page);
	layout_screen();
	g_layer = 0;
	if (was != s_post.page)
		fesound_event(next ? FE_SOUND_MENU_RIGHT : FE_SOUND_MENU_LEFT);
}

// One frame of PostRaceStats.fng.
static void post_stats_frame(u32 down) {
	if (down & (KEY_A | KEY_B | KEY_START | KEY_TOUCH)) {
		ulog("PostRaceStats.fng: back to PostRaceMenu.fng");
		fesound_event((down & KEY_B) ? FE_SOUND_MENU_BACK : FE_SOUND_MENU_SELECT);
		post_close_screen();  // FEngSwitchPackages
		post_open_menu();
		return;
	}
	if (down & (KEY_LEFT | KEY_RIGHT))
		post_stats_scroll((down & KEY_RIGHT) != 0);
}

// One frame of the post-race screens: POST_RESTART / POST_QUIT once the menu's choice has faded
// out, else POST_NONE.
static int post_frame(u32 down) {
	g_layer = IG_LAYER;
	fe_tick();
	u32 m;
	int from;
	while (fes_pop_game_message(&g_fes, &m, &from))
		if (m == FE_MSG_INIT_DONE && s_post.screen == POST_SCREEN_MENU && from >= 0 && from == s_post.button[s_post.cur])
			fes_set_script(&g_fes, from, fe_hash_upper("Highlight"), true);
	const u32 fade = fe_hash_upper("FadeOut");
	if (s_post.screen == POST_SCREEN_RESULTS) {
		if (!s_post.advance && (down & (KEY_A | KEY_START | KEY_TOUCH)) && !fe_script_running(s_post.screenObj, fade)) {
			// 0xB5AF2461; a tournament's (FERaceEvent +0x58a0 1) pages first: 1 the points, 2 the
			// final standings when no race is left (else straight on), then on.
			if (s_tourn.active && s_tourn.page < 2 && (s_tourn.page == 0 || !tourn_more_races())) {
				s_tourn.page++;
				g_layer = IG_LAYER;
				post_setup_results_page();
				layout_screen();
				g_layer = 0;
				fesound_event(FE_SOUND_MENU_SELECT);
				return POST_NONE;
			}
			s_post.advance = true;
			ulog("PostRaceResults.fng: next");
		} else if (!s_post.advance && (down & KEY_B) && s_tourn.active && s_tourn.page > 0 &&
		           !fe_script_running(s_post.screenObj, fade)) {
			s_tourn.page--;  // 0x911AB364: the page before
			g_layer = IG_LAYER;
			post_setup_results_page();
			layout_screen();
			g_layer = 0;
			fesound_event(FE_SOUND_MENU_BACK);
			return POST_NONE;
		}
		if (s_post.advance) {
			if (!s_post.fading) {
				s_post.fading = true;
				fes_set_script(&g_fes, s_post.screenObj, fade, true);
			} else if (!fe_script_running(s_post.screenObj, fade)) {
				g_layer = 0;
				if (!post_change_screen(1))  // ChangeToNextScreen
					return POST_QUIT;
				return POST_NONE;
			}
		}
		g_layer = 0;
		return POST_NONE;
	}
	if (s_post.screen == POST_SCREEN_STATS) {
		g_layer = 0;
		post_stats_frame(down);
		return POST_NONE;
	}
	if (s_post.screen == POST_SCREEN_STYLE) {
		// The tick: Update; PAD_ACCEPT: state 3 -> ChangeToNextScreen, else SkipAnimation;
		// PAD_BACK: ChangeToPrevScreen.
		sty_update();
		layout_screen();
		g_layer = 0;
		if (down & (KEY_A | KEY_START | KEY_TOUCH)) {
			if (s_sty.state == 3) {
				if (!post_change_screen(1))
					return POST_QUIT;
			} else {
				s_sty.state = 3;  // SkipAnimation
				g_layer = IG_LAYER;
				sty_flashy(STY_TOTAL);
				sty_flashy(STY_MULT);
				g_layer = 0;
				ulog("StyleAnimator.fng: SkipAnimation");
			}
		} else if (down & KEY_B) {
			post_change_screen(-1);
		}
		return POST_NONE;
	}
	if (s_post.screen == POST_SCREEN_REWARDS) {
		g_layer = 0;
		if (down & (KEY_A | KEY_START | KEY_TOUCH)) {
			if (s_rw.cur + 1 < s_rw.n) {  // MaybeNextReward
				s_rw.cur++;
				rw_summon();
			} else if (!post_change_screen(1)) {
				return POST_QUIT;
			}
		} else if (down & KEY_B) {
			if (s_rw.cur > 0) {  // MaybePrevReward
				s_rw.cur--;
				rw_summon();
			} else {
				post_change_screen(-1);
			}
		}
		return POST_NONE;
	}
	if (s_post.choice) {
		int act = POST_NONE;
		if (!s_post.fading) {
			fes_set_script(&g_fes, s_post.screenObj, fade, true);
			s_post.fading = true;
		} else if (!fe_script_running(s_post.screenObj, fade)) {
			if (s_post.choice == POST_CHOICE_BACK) {
				g_layer = 0;  // ChangeToPrevScreen
				// PORT: retail's r13-0x74cc is past the last page here (the ctor then shows the
				// times and A does nothing); the port shows the last page.
				if (s_tourn.active)
					s_tourn.page = tourn_more_races() ? 1 : 2;
				if (!post_change_screen(-1)) {
					post_close_screen();
					post_open_menu();
				}
				return POST_NONE;
			}
			if (s_post.choice == POST_CHOICE_STATS) {  // PostRaceStats.fng
				g_layer = 0;
				post_close_screen();
				if (!post_open_stats())
					post_open_menu();
				return POST_NONE;
			}
			act = s_post.choice == POST_CHOICE_RESTART         ? POST_RESTART
			    : s_post.choice == POST_CHOICE_RESTART_EVENT ? POST_RESTART_EVENT
			    : s_post.choice == POST_CHOICE_NEXT_RACE     ? POST_NEXT_RACE
			                                                 : POST_QUIT;
			// The style points: DoQuitRace's UserHasChosenToCommitResults, DoRestartRace and
			// DoNextRaceInEvent (not DoRestartEvent).
			if (act != POST_RESTART_EVENT)
				post_commit_style();
			// NotifyRestartCurrentRace 0x801b8400: a restart after an unofficial win sets +0x59dc
			// (the purse and rewards are not listed again).
			if (act == POST_RESTART && g_postCareerKind >= 0 && post_career_won() && !tourn_more_races())
				g_postWonLatch = true;
			ulog("PostRaceMenu.fng: %s",
			     act == POST_RESTART         ? "DoRestartRace"
			     : act == POST_RESTART_EVENT ? "DoRestartEvent"
			     : act == POST_NEXT_RACE     ? "DoNextRaceInEvent"
			                                 : "DoQuitRace");
			// Quit: AreWeGivingARewardToPlayer 0x800a7b0c is true unless the next screen is a
			// Samantha / Junkman giveth (career), so StartProfileAutoSave(0x12347770, 2) runs
			// without UserProfileChangeChecker; the PC's step (0x4c41bb..) writes the autosave
			// (0x41d8a0) and the options (0x41c7a0), then 0x12347770 -> DoQuitRace. Restart saves nothing.
			if (act == POST_QUIT && g_userProfile.name[0]) {
				const bool ok = up_write_autosave(&g_userProfile);
				ulog("PostRaceMenu.fng: autosave %s", ok ? "written" : "NOT WRITTEN");
				opt_write("post-race autosave, 0x4c41e6");
			}
		}
		g_layer = 0;
		return act;
	}
	g_layer = 0;
	if (g_dlg.open) {
		const u32 msg = dialog_frame(down & ~KEY_TOUCH);  // PORT: drawn on the top screen
		if (msg == 0x7E9CCC8Fu)
			s_post.choice = POST_CHOICE_QUIT;
		else if (msg == 0xE1A57D51u)
			s_post.choice = POST_CHOICE_RESTART;
		else if (msg == 0x36E77D12u)
			s_post.choice = POST_CHOICE_RESTART_EVENT;
		else if (msg == 0x64BF64D2u)
			s_post.choice = POST_CHOICE_NEXT_RACE;
		return POST_NONE;
	}
	g_layer = IG_LAYER;
	if (down & (KEY_UP | KEY_DOWN)) {
		// FEng moves to the nearest button on screen in the pad's direction; Button1 (Quit) is the
		// lowest, so stepping by number ran the wrong way (the user, 2026-11-23: "controls are
		// inverted"). PORT: the nearest laid-out y above / below, wrapping to the far end.
		const bool dn = (down & KEY_DOWN) != 0;
		const float y0 = s_post.button[s_post.cur] >= 0 ? g_placed[s_post.button[s_post.cur]].y : 0.0f;
		int to = -1, wrap = -1;
		for (int n = 0; n < s_post.count; n++) {
			if (n == s_post.cur || s_post.button[n] < 0)
				continue;
			const float dy = g_placed[s_post.button[n]].y - y0;
			if ((dn ? dy > 0.0f : dy < 0.0f) &&
			    (to < 0 || fabsf(dy) < fabsf(g_placed[s_post.button[to]].y - y0)))
				to = n;
			if (wrap < 0 || (dn ? g_placed[s_post.button[n]].y < g_placed[s_post.button[wrap]].y
			                    : g_placed[s_post.button[n]].y > g_placed[s_post.button[wrap]].y))
				wrap = n;
		}
		if (to < 0)
			to = wrap;
		if (to >= 0 && to != s_post.cur) {
			s_post.cur = to;
			fes_set_current_button(&g_fes, s_post.button[to]);
			fesound_event((down & KEY_DOWN) ? FE_SOUND_MENU_DOWN : FE_SOUND_MENU_UP);
		}
	}
	int click = -1;
	if (down & KEY_A)
		click = s_post.cur;  // PORT: no touch -- the menu is on the top screen (post_draw)
	g_layer = 0;
	if (click >= 0) {
		post_menu_click(click);
	} else if (down & KEY_B) {
		ulog("PostRaceMenu.fng: back -- the results");
		fesound_event(FE_SOUND_MENU_BACK);
		s_post.choice = POST_CHOICE_BACK;
	}
	return POST_NONE;
}

// PORT (the user, 2026-11-22, TASKS #63: "post-race screens on the top screen, the bottom just the
// NFSUG logo"): the packages and their confirm dialog over the race on the top screen, at its
// canvas scale as GarageMain (gm_draw); the bottom screen draws draw_logo_bottom. The pad drives
// them as retail; the menu's touch targets are gone with them.
static void post_draw(void) {
	C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);  // the race's depth buffer is still bound
	const float scale = g_canvasScale, left = g_canvasLeft, top = g_canvasTop;
	g_canvasScale = TOP_H / CANVAS_H;
	g_canvasLeft = (TOP_W - CANVAS_W * g_canvasScale) * 0.5f;
	g_canvasTop = 0.0f;
	// PORT (the user, 2026-11-23: "standings" text on the left during the results): the packages
	// park objects left of their 640-wide canvas (PostRaceResults' Time2..4 at x -590, the
	// ConduitMdITC strings at -470, next_tag / quit_tag / DisplayMenuBar), which retail's 4:3
	// screen never shows; centred on the 400-wide top screen they fell in the left margin. Clip at
	// the canvas's left edge (retail's screen edge); the right side stays open, so the results
	// panel still reaches the screen's edge. The top screen's framebuffer is rotated: screen x
	// maps to framebuffer y = 400 - x.
	C2D_Flush();
	const int clipLeft = (int)g_canvasLeft;
	C3D_SetScissor(GPU_SCISSOR_NORMAL, 0, 0, 240, (400 - clipLeft) * topres_scale());  // fb pixels
	g_layer = IG_LAYER;
	draw_screen();
	g_layer = 0;
	C2D_Flush();
	C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);
	dialog_draw();
	g_canvasScale = scale;
	g_canvasLeft = left;
	g_canvasTop = top;
}

// ---- the race HUD (InGameB: HUD_SingleRace.fng, TASKS.md #63) -----------------------------------
// GC Speed.elf. Player::Player 0x8002a4a8 gives a one-player circuit or sprint race (not drag, not
// drift) "HUD_SingleRace.fng" and makes FEngHud (ctor 0x800b5dd8): FEngPushPackage, then (not drag)
// FEngSetAllObjectsInPackageVisibility 0x8010492c hides every object (ObjectVisibilitySetter on
// each object and each group's children), the HUD elements are made (each a HudElement: a list
// of the objects it registered, RegisterString / RegisterImage / RegisterObject 0x800ad9f8 /
// 0x800ada50 / 0x800adaa8, and a feature mask, +0x10 / +0x14), Online_DATA_01 / 02 are hidden, and
// SetHudFeatures(player, 0, 0xffffffff) then (0, 0) turn every element on and off once.
// Player::UpdateHud 0x8002f2d8, each frame: DetermineHudFeatures 0x8002e480 gives a 64-bit word
// (hi = r3, lo = r4: the element bits); when it differs from Player +0x4a0 / +0x4a4,
// FEngHud::SetHudFeatures 0x800b6560 toggles (HudElement::Toggle 0x800adafc: every registered
// object visible when (hi & mask hi) | (lo & mask lo), else invisible) each element whose bit
// changed; then FEngHud::Update 0x800b63f8 runs each element's Update, which does its work only
// while it is on.
// Ported elements: Tachometer, TurboMeter, RacePosition, LapCounter, WrongWIndi, RaceOverMessage,
// TrackMapWrapper (ctor 0x800b4ce0: TrackMapFinish, TrackMapStart and track_map_backing, which
// HUD_SingleRace does not have, so nothing; its Update 0x800b4e50 does nothing) and the TrackMap it
// stands for (trackmap.c), which Player::SetHudFeaturesTrackMap 0x8002f178 makes when lo bit 1
// comes on and deletes when it goes off, and Player::RenderTrackMap 0x80031ef8 draws after the
// package.
// Also ported: LeaderBoard, NitrousGauge, SplitTime, and the PC build's countdown element
// (Speed.exe 0x4a7f90, 321_Go: the GameCube build has none -- RaceCoordinator::
// DisplayCountdownNumber 0x80022008 is empty there).
// Also the DriftGauge (ctor 0x800b3e00; a drift race loads HUD_Drift.fng, which has its objects).
// Not yet (not made, so its objects stay hidden): SmokeShowGauges.
// PORT: FEng layer HUD_LAYER on the top screen over the race, its 640x480 canvas at the top
// screen's height (0.5), centred, as GarageMain.fng is drawn. The layer keeps retail's visibility
// rules (g_retailVis): a group's invisible bit does not hide its children, and FEngSetVisible /
// FEngSetInvisible reach a group's children (fe_set_visible_at).
// Not yet: the profile's cPlayerSettings (ResetToDefaults 0x80033b24's are used: HUD flags 0x755,
// +0..+3 zero) and the options' display bytes (TheRaceParameters +0x11c, a tGlobalDisplaySettings;
// its ResetToDefaults 0x80033cdc gives mirror 0x802f57ec 1, units 0x802f57ed (language != 0), 1P
// map mode 0x802f57ee 0 (which SetTrackMapMode turns into mode 1), leaderboard 0x802f57f1 2). The
// port takes the map mode's and the leaderboard's defaults and, until the options are ported, the
// mirror as off and the units as miles.

#define HUD_MAX_REG 24
typedef struct {
	int obj[HUD_MAX_REG];  // the bPNode list (+0 / +4) of registered objects
	int count;
	u32 maskHi, maskLo;    // +0x10 / +0x14
	u32 curHi, curLo;      // +0x18 / +0x1c
} HudElement;

// cPlayerSettings +0x10 (Player +0x30): ResetToDefaults' 0x755, then
// RaceStarter::SetOptionsMenuSettings 0x800c2964 sets or clears, from cDisplaySettings (player 1),
// 0x40 Gauges (+0x08), 0x100 Lap Info (+0x18), 0x10 Position (+0x10), 0x400 Score (+0x20) and
// 0x200 the Leader Board (+0x04; the port's g_optLeaderBoard).
static u32 hud_settings(void) {
	u32 s = 0x755u;
	const struct { bool on; u32 bit; } k[] = {
		{ g_optHud[0][OPT_HUD_GAUGES], 0x40 }, { g_optHud[0][OPT_HUD_LAPINFO], 0x100 },
		{ g_optHud[0][OPT_HUD_POSITION], 0x10 }, { g_optHud[0][OPT_HUD_SCORE], 0x400 },
		{ g_optLeaderBoard, 0x200 } };
	for (size_t i = 0; i < sizeof k / sizeof k[0]; i++)
		s = k[i].on ? s | k[i].bit : s & ~k[i].bit;
	return s;
}
#define HUD_SETTINGS hud_settings()

// CunningStunt (0x28 bytes): +8 continuous, +0xc points, +0x10 multiplier, +0x14 type, +0x18 when
// first drawn, +0x1c the name's hash, +0x24 cancelled.
typedef struct {
	bool cont;
	float points;
	int mult, type, at;
	u32 name;
	bool cancelled;
} HudStunt;

static struct {
	bool open;
	u32 hi, lo;              // FEngHud +0 / +4
	u32 playerHi, playerLo;  // Player +0x4a0 / +0x4a4
	HudElement tach, turbo, pos, lap, wrong, over, lb, nos, split, cd, sp, dg;
	// CunningStuntSpread (ctor 0x800b4e90; FEngHud +0x48): +0x34 Style_Points_Title, +0x38 SP_DATA,
	// +0x3c SP_Trick_Point, +0x40 SP_Trick_Type, +0x44 / +0x48 the total and the one shown,
	// +0x4c / +0x50 SP_Trick_Point's colour; +0x20 the stunts (CunningStunt, 0x28 bytes: +8
	// continuous, +0xc points, +0x10 multiplier, +0x14 type, +0x18 when first drawn, +0x1c the
	// name's hash, +0x24 cancelled), oldest first.
	int spTitle, spData, spPoint, spType;
	float spTotal, spShown;
	u32 spColor, spDriftColor;  // +0x4c / +0x50 (SetDriftPointsColor 0x800b5ab0 sets +0x50)
	HudStunt spList[16];
	int spCount;
	// DriftGauge (ctor 0x800b3e00; FEngHud +0x24; HUD_Drift.fng's objects): +0x84 SlowMessage,
	// +0x88 WrongWay_CountDown, +0x74 drift_multiplier_text, +0x70 SP_Trick_Point_02, +0x8c
	// Comment_DATA, +0x78 SpeedTrap_Speed_DATA, +0x7c SpeedUnits, +0x68 SP_DRIFT_TOTAL and +0x6c
	// Style_TotalDrift_Title (found, not registered), +0x90 SP_Drift_Point and +0x94 SP_Drift_Title
	// (found, hidden), +0x48 3rdperson_driftometer, +100 Angle_Indicator_DATA, +0x80
	// NextSpeeed_Trap_Indicator; +0x98 / +0x9c / +0xa0 Comment_DATA's, SP_Drift_Point's and
	// drift_multiplier_text's colours; +0xa4 the multiplier shown; +0xa8 / +0xac the countdown's
	// seconds and its start (nothing sets them: 0); +0xb4 / +0xb8 the message shown and when;
	// +0xbc the blink's base period (0.05 s); +0xc0 / +0xc4 the blink's last flip and phase;
	// +0x20 the DRIFT stunt (UpdateStylePoints 0x800b549c puts a drift race's DRIFT moments
	// there), +0x40 it is to be drawn.
	bool driftRace;          // TheRaceParameters +0x64 (DAT_802f5734) or r13-0x7a58
	int dgSlow, dgCount, dgMult, dgTrick2, dgComment, dgTrap, dgUnits, dgTotal, dgTotalTitle;
	int dgDriftPoint, dgDriftTitle, dgMeter, dgAngle, dgNext;
	u32 dgCommentColor, dgDriftColor, dgMultColor;
	int dgMultShown;
	float dgCountSecs;
	int dgCountAt;
	bool dgMsgOn;
	int dgMsgAt;
	int dgBlinkAt;
	bool dgBlink;
	HudStunt dgStunt;
	bool dgStuntOn;
	// NitrousGauge (ctor 0x800b267c): +0x78 SR_NOS_Text, +0x60 NOS_bar_6_1..6, +0x50 NOS_bar_4_1..4,
	// +0x48 NOS_bar_2_1..2, +0x44 NOS_bar_6_1's colour (the full bar).
	int nosText, nosBar6[6], nosBar4[4], nosBar2[2];
	u32 nosColor;
	// SplitTime (ctor 0x800af3cc): +0x20 SplitTimeText, +0x24 SplitTimeLapTime (not in
	// HUD_SingleRace), +0x28 shown, +0x2c WorldTimer when it zoomed in, +0x34 the split.
	int stText, stLap;
	bool stShown;
	int stAt, stSplit;
	// The countdown (PC Speed.exe 0x4a7f90; no GameCube counterpart): +0x20 321_Go.
	int cdObj;
	// LeaderBoard (ctor 0x800afa20): +0xf4 LBData_%d, +0x104 LeaderText_%d, +0x114 LBTextBacking_%d,
	// +0x124 LBBacking_%d; +0xf0 the rows (4); +0xe0 the slots shown, in row order; +0x20 the
	// slots (LBSlotData, 0x30: +0 the position, +8 the split, +0xc the name, +0x2c the car's
	// model name hash), one per race position.
	int lbData[4], lbText[4], lbTextBack[4], lbBack[4];
	int lbRows;
	int lbList[4];
	struct { int pos, split; char name[32]; u32 car; } lbSlot[RACE_MAX_CARS];
	int lbAt;                // +0x13c: WorldTimer when the view last changed
	bool lbNames, lbCars;    // +0x140 / +0x144: the driver names / car names shown
	bool lbCarsNext;         // +0x148: the car names come next
	// Tachometer (ctor 0x800ae158)
	int needle, tachImg, speed, units, gear, redline, shiftLight;
	bool noTach;             // +0x98: the car's LINES texture is missing
	// TurboMeter (ctor 0x800ae9dc): +0x20..+0x40
	int turboObj[9];
	// RacePosition (ctor 0x800add74)
	int posNumber, posNth, posRacers, posTime;
	int posRank;             // +0x24
	int posLapAt;            // +0x40: WorldTimer at the last lap
	int posShown;            // +0x44: the race time RaceTime shows
	// LapCounter (ctor 0x800aed74)
	int lapNumber, lapLaps, lapBest, lapCur, lapText;
	int lapAt;               // +0x44: WorldTimer at the last lap
	int lapShown;            // +0x48: the lap time CurrentLapTime shows
	// WrongWIndi (ctor 0x800b0ca0)
	int wwText, wwImage, wwCount;
	bool wwTextOn, wwImageOn;  // +0x2c / +0x30
	// RaceOverMessage (ctor 0x800b4988)
	int roMsg, roBack;
	bool roAnimated;         // +0x28
	// A drag race (TheRaceParameters +0x60 / bIsDragRace): drag_HUD_test.fng, FEngHud +0x30's
	// DragTachometer (ctor 0x800b0fdc; registered in `tach`) instead of the Tachometer, and +0x1c's
	// EngineTempGauge (ctor 0x800b22f8, `temp`).
	bool drag;
	int dtNeedle, dtTach, dtRedline, dtSpeed, dtUnits, dtGear, dtMsg, dtShiftLight;  // +0x20.. / +0x6c..
	int dtGearNow, dtGearLast;            // +0x80 / +0x7c
	bool dtZoom, dtGrind, dtNoBonus, dtLate, dtBlink;  // +0x84 / +0x88 / +0x8c / +0x90 / +0x98
	u32 dtGearColor, dtNeedleColor;       // +0xa8 / +0xac
	HudElement temp;
	int tmpText, tmpBar[8], tmpOver;      // +0x20, +0x24.., +0x50
	bool tmpBlink;                        // +0x54
} s_hud;

// FEngSetInvisible / FEngSetVisible 0x801047d8 / 0x80104860 by index: the object's invisible bit,
// and on a group each child's, all the way down.
static void fe_set_visible_at(int i, bool visible) {
	if (i < 0 || !g_screen)
		return;
	g_objInvisible[i] = !visible;
	if (g_screen->widgets[i].type != FNG_TYPE_GROUP)
		return;
	for (int j = 0; j < g_screen->widgetCount; j++)
		if (g_screen->widgets[j].parentIndex == i)
			fe_set_visible_at(j, visible);
}

static int hud_register(HudElement* e, const char* name) {
	const int o = fe_find_object(fe_hash_upper(name));
	if (o >= 0 && e->count < HUD_MAX_REG)
		e->obj[e->count++] = o;
	return o;
}

static bool hud_on(const HudElement* e) {
	return (e->curHi & e->maskHi) || (e->curLo & e->maskLo);
}

static void hud_toggle(HudElement* e, u32 hi, u32 lo) {
	e->curHi = hi;
	e->curLo = lo;
	const bool vis = (hi & e->maskHi) || (lo & e->maskLo);
	for (int k = 0; k < e->count; k++)
		fe_set_visible_at(e->obj[k], vis);
}

// FEngSetRotationZ 0x80104984: a turn of `deg` about z (DAT_8027ba24 degrees to radians) as the
// matrix [cos, sin; -sin, cos], which bMatrixToQuaternion 0x8016ac5c gives as (0, 0, sin a/2,
// cos a/2).
static void fe_set_rotation_z(int o, float deg) {
	if (o < 0)
		return;
	const float a = deg * 0.0174533f * 0.5f;
	float* q = &g_fes.obj[o].data[FES_ROT];
	q[0] = q[1] = 0.0f;
	q[2] = sinf(a);
	q[3] = cosf(a);
}

// GetLocalizedOrdinal 0x801b4220: OrdinalHashes 0x802c6e00 by n % 10 (10 has its own).
static const char* hud_ordinal(int n) {
	static const u32 k_ord[10] = { 0x7447C0E3u, 0xBC4CE12Fu, 0x63EB6A03u, 0xBD498562u, 0x46573B3Fu,
		0xBC4CAE38u, 0xBD383957u, 0xE2AB0284u, 0x438DA7C0u, 0xBCDD9448u };
	return qr_lang(n == 10 ? 0xBCDD9448u : k_ord[(unsigned)n % 10]);
}

// NFSUG-3DS: the player's car (0), or the DebugHudCar test hook's car (PORT).
static const RacingCar* hud_racing_car(const Race* r) {
	for (int k = 0; r && k < r->numCars; k++)
		if (r->cars[k].car == g_dbgHudCar)
			return &r->cars[k];
	return NULL;
}

// RaceParameters::IsFreeRun 0x80033f60: goal 1, no laps (+0x90 not ported: 0).
static bool hud_free_run(const Race* r) {
	return r->params.goal == 1 && r->params.laps == 0;
}

// Player::GetGaugeMode 0x8002f0cc: 0x40 for the camera mover types 1 (DriveCameraMover: the port's
// chase and bumper views), 0x11 and 0x13..0x16.
static u32 hud_gauge_mode(void) {
	return racescene_debug_camera() ? 0 : 0x40;
}

// Player::DetermineHudFeatures 0x8002e480 for the port's one player (r13-0x7aac 1; no NIS, no
// busted text, Player +0x60 0, the game flow racing).
static void hud_features(u32* hiOut, u32* loOut) {
	u32 hi = 0, lo = 0;
	const Race* r = racescene_race();
	// No car, or the camera mover a type 2..4 (the debug world camera): nothing. PORT: nothing
	// while racescene loads either (retail makes the HUD after the load).
	if (!r || !racescene_player_sim() || racescene_loading() || racescene_debug_camera()) {
		*hiOut = *loOut = 0;
		return;
	}
	const u32 S = HUD_SETTINGS;
	const bool drag = r->params.drag, drift = r->params.drift;
	if (r->stage == 1 || r->stage == 2) {
		lo = 0x2000000;
	} else if (r->stage == RACE_STAGE_COUNTDOWN) {
		lo = 0x2040000;
		if (S & 0x40) {
			lo |= hud_gauge_mode();
			hi = 0x40000;
			if (drag)
				lo |= 0x20000000;
		}
	} else if (r->finishFrame[0] != 0) {  // Player +0x58, the game flow 4
		lo = 0x40004;
	} else if (racescene_hud_mode() != 0) {
		// Player +0x20, the HUD button's mode (CycleHud; racescene.c): 1 the map alone (one player:
		// bit 1), 3 the gauges alone (GetGaugeMode, no nitrous gauge: hi 0), 2 nothing; each then
		// 0x4000 (the wrong-way element). The 0x4040000 a mode adds with 0x802f5748 set toggles
		// nothing the port's FEngHud has.
		const int m = racescene_hud_mode();
		lo = (m == 1 ? 1u : m == 3 ? hud_gauge_mode() : 0u) | 0x4000;
	} else {
		u32 v = 0x140000;  // Player +0x25c's vfunc +0x5c: not yet (0)
		if (g_optTrackMap != 6)  // the map mode byte (0x802f57ee) is not 6 (off)
			v |= 1;
		if (S & 0x100)
			v |= 0x508;
		if (S & 4)
			v |= 0x80;
		if (S & 0x10)
			v |= 0x200;
		const bool goalTimeSet = r->params.goalTime != 0 && r->params.goalTime != RACE_TIMER_UNSET;
		const bool leaderboardOption = g_optLeaderBoard;  // 0x802f57f1 (Options > Display)
		if ((S & 0x200) && !goalTimeSet && !hud_free_run(r) && leaderboardOption && !drag)
			v |= 0x800000;
		const bool mirrorOption = false;  // 0x802f57ec: not yet
		lo = v;
		if (mirrorOption)
			lo |= 0x1000;
		if (r->params.goal == 2 && !r->params.pointToPoint)
			lo &= ~0x200u;
		if ((r->numCars == 1 || hud_free_run(r)) && !drift)
			lo &= ~0x200u;
		if (S & 0x400)
			lo |= 0x20000;
		// Player +0x50 (cPlayerSettings +0x30, "scoring": 1 by default; ToggleScoring 0x80033bd4 is
		// the pause menu's, not ported) keeps it; a free run has none.
		if (hud_free_run(r))
			lo &= ~0x20000u;
		if (S & 0x40) {
			lo |= hud_gauge_mode();
			hi = 0x40000;
			if (drag)
				lo |= 0x20000000;
			else if (drift)
				lo |= 0x80000000u;
		} else
			lo &= ~hud_gauge_mode();
		lo |= 0x4000;
	}
	// PC Speed.exe's DetermineHudFeatures (0x42e620) ends with hi bit 0x20000, the countdown
	// element's, when its CROWD display option (0x700e8c; GFX(CROWD) here) is 0: with the
	// crowd on, the race starter at the line does the counting. The GameCube build has neither.
	// The port's crowd and starter are the intro NIS's people (#104), drawn with CROWD on
	// (racescene.c). PORT: with no intro played (a restart, a drag race: the port skips it there)
	// the HUD counts down whatever CROWD says, as nothing else would.
	const bool crowdDrawn = racescene_intro_crowd();
	if (!crowdDrawn)
		hi |= 0x20000;
	// PORT (the user, 2026-11-25): no nitrous gauge in a drift race, even for a car with nitrous
	// (retail's NitrousGauge::Update 0x800b2f54 hides its bars only for two players in a drift).
	if (drift && !drag)
		hi &= ~0x40000u;
	*hiOut = hi;
	*loOut = lo;
}

// FEngHud::SetHudFeatures 0x800b6560.
static void hud_set_features(u32 hi, u32 loIn) {
	const u32 lo = loIn & 0xFDFBFFFFu;
	const u32 ch = s_hud.lo ^ lo, chHi = s_hud.hi ^ hi;
	if (ch & 0x40) {
		hud_toggle(&s_hud.tach, hi, lo);
		hud_toggle(&s_hud.turbo, hi, lo);
	}
	if (ch & 0x200)
		hud_toggle(&s_hud.pos, hi, lo);
	if (ch & 0x20000000)
		hud_toggle(&s_hud.temp, hi, lo);  // FEngHud +0x1c: the EngineTempGauge
	if (chHi & 0x40000)
		hud_toggle(&s_hud.nos, hi, lo);  // the NitrousGauge
	if (ch & 0x80000000u)
		hud_toggle(&s_hud.dg, hi, lo);  // FEngHud +0x24: the DriftGauge
	if (ch & 4)
		hud_toggle(&s_hud.over, hi, lo);
	if (ch & 0x400)
		hud_toggle(&s_hud.lap, hi, lo);
	if (ch & 0x800000)
		hud_toggle(&s_hud.lb, hi, lo);  // FEngHud +0x3c: the LeaderBoard
	// StylePointsGroup: "Leaderboard_Off" without the leaderboard, "Init" (DAT_802722c0) with it.
	const int sp = fe_find_object(fe_hash_upper("StylePointsGroup"));
	const u32 script = fe_hash_upper((loIn & 0x800000) ? "Init" : "Leaderboard_Off");
	if (sp >= 0 && !fe_script_running(sp, script))
		fes_set_script(&g_fes, sp, script, true);
	if (ch & 0x80)
		hud_toggle(&s_hud.split, hi, lo);  // FEngHud +0x44: the SplitTime
	if (ch & 0x20000)
		hud_toggle(&s_hud.sp, hi, lo);  // FEngHud +0x48: the CunningStuntSpread
	if (ch & 0x4000)
		hud_toggle(&s_hud.wrong, hi, lo);
	// PC Speed.exe's SetHudFeatures (0x4a9540) toggles one more, last: FEngHud +0x58, the
	// countdown element, on hi bit 0x20000.
	if (chHi & 0x20000)
		hud_toggle(&s_hud.cd, hi, lo);
	s_hud.hi = hi;
	s_hud.lo = lo;
}

// Tachometer::Tachometer 0x800ae158 with ChooseLoadableTextures 0x80033f90 for the player's
// EngineInfo (CarPhysicsInfo +0x1f0: +4 red line, +8 max RPM).
static void hud_tach_textures(const CarSim* car, const char* seedName);
static u32 fe_get_color(int o);

static void hud_tach_init(const CarSim* car) {
	HudElement* e = &s_hud.tach;
	e->maskLo = 0x10000060;
	s_hud.needle = hud_register(e, "3rdPersonNeedle");
	s_hud.tachImg = hud_register(e, "3rdPersonTach");
	hud_register(e, "rpm_fill");
	s_hud.speed = hud_register(e, "3rdPersonSpeed");
	s_hud.units = hud_register(e, "3rdPersonSpeedUnits");
	hud_register(e, "3rdPersonShiftUp");
	s_hud.gear = hud_register(e, "3rdPersonGear");
	hud_register(e, "OptimalRPM");
	hud_register(e, "GearBkg");
	hud_register(e, "PerfectShift");
	hud_register(e, "MissedShift");
	s_hud.redline = hud_register(e, "Redline");
	s_hud.shiftLight = hud_register(e, "Shift_light");  // "PulseGreen" with 2+ players
	char b[16];
	for (int k = 1; k <= 10; k++) {
		snprintf(b, sizeof b, "RPM_%d", k);
		hud_register(e, b);
	}
	hud_register(e, "RPM_bar");
	hud_register(e, "RPM45Corner_Left");
	hud_register(e, "RPM45Corner_Right");
	hud_register(e, "Shift_light_back");
	s_hud.noTach = false;
	hud_tach_textures(car, "3RDPERSON_");
}

// ChooseLoadableTextures 0x80033f90: the dial's LINES and RED textures by the car's max RPM and
// red line ("3RDPERSONDRAG_" for a one-player drag), into 3rdPersonTach / Redline.
static void hud_tach_textures(const CarSim* car, const char* seedName) {
	if (!car)
		return;
	const u32 seed = cp_hash(seedName);
	const float max = car->info.max, red = car->info.red;
	u32 lines, redTex = 1;  // PORT: 1 for the red texture ChooseLoadableTextures leaves unset
	if (max >= 9500.0f) {
		lines = cp_hash_seeded("10500LINES", seed);
		redTex = cp_hash_seeded(red < 9000.0f ? "8500RED" : "9000RED", seed);
	} else if (max >= 8500.0f) {
		lines = cp_hash_seeded("9500LINES", seed);
		redTex = cp_hash_seeded(red < 8000.0f ? "7500RED" : "8000RED", seed);
	} else if (max >= 7500.0f) {
		lines = cp_hash_seeded("8500LINES", seed);
		if (red >= 7000.0f)
			redTex = cp_hash_seeded("7000RED", seed);
		else if (red >= 6500.0f)
			redTex = cp_hash_seeded("6500RED", seed);
		// else: retail returns before setting it (the caller's stack word: no such texture)
	} else {
		lines = cp_hash_seeded("7500LINES", seed);
		redTex = cp_hash_seeded(red < 6500.0f ? "6000RED" : "6500RED2", seed);
	}
	if (!find_image(lines).tex)
		s_hud.noTach = true;
	else if (s_hud.tachImg >= 0)
		g_texSet[s_hud.tachImg] = lines;
	if (s_hud.redline >= 0)
		g_texSet[s_hud.redline] = redTex;
	ulog("HUD: Tachometer -- max %.0f, red line %.0f: LINES 0x%08lX%s, RED 0x%08lX", (double)max, (double)red,
	     (unsigned long)lines, s_hud.noTach ? " (missing: tach hidden)" : "", (unsigned long)redTex);
}

// CalcAngleForRPM 0x800ae5a4.
static float hud_rpm_angle(float rpm, float max) {
	float f = rpm / max;
	if (f < 0.0f)
		f = 0.0f;
	if (f > 1.0f)
		f = 1.0f;
	float start = 45.0f, end = 225.0f;
	if (max < 10000.0f) {
		start = 44.0f;
		end = 215.0f;
		if (max >= 9000.0f) {
			start = 50.0f;
			end = 210.0f;
		}
	}
	const float span = end <= start ? (360.0f - start) + end : end - start;
	float a = f * span + start;
	if (a > 360.0f)
		a -= 360.0f;
	if (a < 0.0f)
		a = 360.0f - a;
	return a;
}

// Tachometer::Update 0x800ae680 (TestRPM 0x803c0ea4 is 100: the car's RPM).
static void hud_tach_update(const CarSim* car) {
	if (car && hud_on(&s_hud.tach)) {
		const bool metric = g_optMetric;  // 0x802f57ed (Options > Display)
		fe_printf_at(s_hud.units, "%s", qr_lang(metric ? 0x8569A25Fu : 0x8569AB44u));
		fe_printf_at(s_hud.speed, "%3d", (int)(fabsf(carsim_speed(car)) * (metric ? 3.6f : 2.237f)));
		// One player (TheRaceParameters +0x34 == 1): the needle; more: the RPM bar (not ported).
		fe_set_rotation_z(s_hud.needle, hud_rpm_angle(carsim_rpm(car), car->info.max));
		// GetLetterForGear 0x800ae568 (GearToLetter 0x802bb394). Its colour by Car +0x3e4: not
		// yet (the package's own).
		static const char k_gear[] = "RN1234567";
		const int g = carsim_gear(car);
		fe_printf_at(s_hud.gear, "%c", g >= 0 && g <= 8 ? k_gear[g] : (g == -1 ? 'A' : 'X'));
		// Shift_light: Player +0x23 (cPlayerSettings +3) 1 or 3 and the RPM past the optimal
		// shift less the gear's range x PerfectShiftSplit; +3 is ResetToDefaults' 0, so hidden.
		fe_set_visible_at(s_hud.shiftLight, false);
	}
	if (s_hud.noTach) {
		fe_set_visible_at(s_hud.tachImg, false);
		fe_set_visible_at(s_hud.redline, false);
	}
}

// DragTachometer::DragTachometer 0x800b0fdc (one player: DAT_802f5704 1, Shift_light; the
// two-player bar's DRAG_Shift_light is not ported).
static void hud_dragtach_init(const CarSim* car) {
	HudElement* e = &s_hud.tach;
	e->maskLo = 0x10000060;
	hud_register(e, "gear_fill");
	hud_register(e, "rpm_fill");
	hud_register(e, "Shift_light_back");
	hud_register(e, "speed_backing");
	s_hud.dtTach = hud_register(e, "3rdPersonTach");
	s_hud.dtRedline = hud_register(e, "Redline");
	s_hud.dtNeedle = hud_register(e, "3rdPersonNeedle");
	s_hud.dtGear = hud_register(e, "3rdPersonGear");
	s_hud.dtMsg = hud_register(e, "ShiftMessage");
	s_hud.dtUnits = hud_register(e, "3rdPersonSpeedUnits");
	s_hud.dtSpeed = hud_register(e, "3rdPersonSpeed");
	s_hud.dtShiftLight = hud_register(e, "Shift_light");
	char b[16];
	for (int k = 1; k <= 10; k++) {
		snprintf(b, sizeof b, "RPM_%d", k);
		hud_register(e, b);
	}
	hud_register(e, "RPM_bar");
	hud_register(e, "RPM45Corner_Left");
	hud_register(e, "RPM45Corner_Right");
	s_hud.tachImg = s_hud.dtTach;
	s_hud.redline = s_hud.dtRedline;
	s_hud.noTach = false;
	hud_tach_textures(car, "3RDPERSONDRAG_");
	if (car)
		ulog("HUD: DragTachometer -- CarHudInfo +4 %.1f +8 %.1f +0xc %.1f +0x10 %.1f", (double)car->hudAngle[0],
		     (double)car->hudAngle[1], (double)car->hudAngle[2], (double)car->hudAngle[3]);
	s_hud.dtGearNow = s_hud.dtGearLast = 1;  // +0x80 / +0x7c
	s_hud.dtGearColor = fe_get_color(s_hud.dtGear);
	s_hud.dtNeedleColor = fe_get_color(s_hud.dtNeedle);
}

// DragTachometer::CalcAngleForRPMDrag 0x800b2254 (one player): the car's CarHudInfo (CarTypeInfo
// +0xc00) +0xc / +0x10, from start to end round through 360 when end is the smaller.
static float hud_drag_angle(const CarSim* car, float rpm) {
	const float start = car->hudAngle[2], end = car->hudAngle[3];
	if (start == 0.0f && end == 0.0f)  // PORT: no CarTypeInfo -- the plain tach's sweep
		return hud_rpm_angle(rpm, car->info.max);
	float f = rpm / car->info.max;
	f = f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f;
	const float span = end <= start ? (360.0f - start) + end : end - start;
	float a = f * span + start;
	if (a > 360.0f)
		a -= 360.0f;
	return a >= -360.0f ? a : a + 360.0f;
}

static void hud_drag_msg(u32 lang) {  // FEngSetLanguageHash, "ZoomIn", FEngSetVisible
	fe_set_language_at(s_hud.dtMsg, lang);
	fes_set_script(&g_fes, s_hud.dtMsg, fe_hash_upper("ZoomIn"), true);
	fe_set_visible_at(s_hud.dtMsg, true);
}

static bool hud_drag_msg_done(void) {
	return !fe_script_running(s_hud.dtMsg, fe_hash_upper("ZoomIn"));
}

// DragTachometer::Update 0x800b1450 (TestRPM 0x803c0ea4 100: the car's RPM). Not yet: the gear
// grinding message (Car::IsGrindingGears: the manual clutch's), the gear letter's colour by Car
// +0x3e4 (orange 0xffff8000 when 0; the package's own here), the career tutorial flags (+0xb8 /
// +0xbc).
static void hud_dragtach_update(const CarSim* car, const Race* r) {
	if (!car)
		return;
	s_hud.dtGearNow = carsim_gear(car);
	const float rpm = carsim_rpm(car);
	if (hud_on(&s_hud.tach)) {
		const bool metric = g_optMetric;
		fe_printf_at(s_hud.dtUnits, "%s", qr_lang(metric ? 0x8569A25Fu : 0x8569AB44u));
		fe_printf_at(s_hud.dtSpeed, "%3d", (int)(fabsf(carsim_speed(car)) * (metric ? 3.6f : 2.237f)));
		fe_set_rotation_z(s_hud.dtNeedle, hud_drag_angle(car, rpm));
		const float bonus = carsim_shift_bonus(car);
		// The Redline blinks while the last shift was late (bonus < 0) and the RPM is past it.
		const u32 init = fe_hash_upper("Init");  // DAT_802722c0
		if (0.0f <= bonus || s_hud.dtLate || rpm <= car->info.red) {
			if (s_hud.dtBlink) {
				fes_set_script(&g_fes, s_hud.dtRedline, init, true);
				s_hud.dtBlink = false;
			}
		} else if (!s_hud.dtBlink) {
			fes_set_script(&g_fes, s_hud.dtRedline, fe_hash_upper("Blink"), true);
			s_hud.dtBlink = true;
		}
		static const char k_gear[] = "RN1234567";
		const int g = s_hud.dtGearNow;
		fe_printf_at(s_hud.dtGear, "%c", g >= 0 && g <= 8 ? k_gear[g] : 'X');
		gm_set_color(s_hud.dtGear, s_hud.dtGearColor);
		// A new gear with a bonus: 0x598b065 over 0.5, else 0x27d2dd45, zooming in.
		if (bonus <= 0.0f || 1.0f < bonus || s_hud.dtZoom || g == s_hud.dtGearLast) {
			if (s_hud.dtZoom && hud_drag_msg_done()) {
				if (!(r && r->finishFrame[0] != 0))  // Player +0x60 6 / 7: keep it
					s_hud.dtZoom = false;
				fe_set_visible_at(s_hud.dtMsg, false);
			}
		} else {
			hud_drag_msg(0.5f < bonus ? 0x0598B065u : 0x27D2DD45u);
			s_hud.dtZoom = true;
		}
		// An up-shift while racing that scored nothing (0x2303d76c) or was late (0x27d75cd8).
		if (r && r->stage == RACE_STAGE_RACING && s_hud.dtGearLast < g && s_hud.dtGearLast != 0 && !s_hud.dtZoom &&
		    !s_hud.dtGrind) {
			if (bonus == 0.0f && !s_hud.dtNoBonus) {
				hud_drag_msg(0x2303D76Cu);
				s_hud.dtNoBonus = true;
			} else if (bonus < 0.0f && !s_hud.dtLate) {
				hud_drag_msg(0x27D75CD8u);
				s_hud.dtLate = true;
			}
		} else {
			const bool fin = r && r->finishFrame[0] != 0;
			if (s_hud.dtNoBonus && hud_drag_msg_done()) {
				if (!fin)
					s_hud.dtNoBonus = false;
				fe_set_visible_at(s_hud.dtMsg, false);
			}
			if (s_hud.dtLate && hud_drag_msg_done()) {
				if (!fin)
					s_hud.dtLate = false;
				fe_set_visible_at(s_hud.dtMsg, false);
			}
		}
		// The needle's colour against the last gear's perfect-shift window (PerfectShiftSplit 0.95):
		// green inside it, blending to blue (0xff0080c0) over the 1500 RPM (DAT_802730a4) under it,
		// red past it.
		const int lg = s_hud.dtGearLast;
		const float range = carsim_perfect_shift_range(car, lg);
		const float opt = carsim_optimal_shift_up(car, lg);
		const float lo = opt - range * (0.95f * 0.5f);
		const float hi = range * (1.0f - 0.95f) + opt;
		const float blend = lo - 1500.0f;
		const u32 pulseGreen = fe_hash_upper("PulseGreen"), pulseBlue = fe_hash_upper("PulseBlue"),
		          pulseRed = fe_hash_upper("PulseRed");
		if (rpm < blend) {
			gm_set_color(s_hud.dtNeedle, s_hud.dtNeedleColor);
		} else if (rpm <= hi) {
			if (lo < rpm && g != 0) {
				gm_set_color(s_hud.dtNeedle, 0xff00ff00u);
				if (!fe_script_running(s_hud.dtShiftLight, pulseGreen))
					fes_set_script(&g_fes, s_hud.dtShiftLight, pulseGreen, true);
			} else if (g != 0) {
				if (!fe_script_running(s_hud.dtShiftLight, pulseBlue))
					fes_set_script(&g_fes, s_hud.dtShiftLight, pulseBlue, true);
				const float t = (rpm - blend) / 1500.0f;  // Blend 0x800b139c, each channel 0..255
				const u32 base = s_hud.dtNeedleColor;
				const float to[4] = { 255.0f, 0.0f, 128.0f, 192.0f };
				u32 out = 0;
				for (int k = 0; k < 4; k++) {
					const float from = (float)(base >> (24 - 8 * k) & 0xff);
					float v = t * (to[k] - from) + from;
					v = v < 0.0f ? 0.0f : v > 255.0f ? 255.0f : v;
					out |= (u32)(int)v << (24 - 8 * k);
				}
				gm_set_color(s_hud.dtNeedle, out);
			}
		} else if (g != 0 || car->info.red < rpm) {
			gm_set_color(s_hud.dtNeedle, 0xff800000u);
			if (!fe_script_running(s_hud.dtShiftLight, pulseRed))
				fes_set_script(&g_fes, s_hud.dtShiftLight, pulseRed, true);
		}
		// Shift_light: Player +0x23 (cPlayerSettings +3) 1 or 3 -- ResetToDefaults' 0, so hidden.
		fe_set_visible_at(s_hud.dtShiftLight, false);
	}
	s_hud.dtGearLast = s_hud.dtGearNow;
	if (s_hud.noTach) {
		fe_set_visible_at(s_hud.dtTach, false);
		fe_set_visible_at(s_hud.dtRedline, false);
	}
}

// EngineTempGauge::EngineTempGauge 0x800b22f8 (BuildTempBarImageList 0x800b2488: heat_1..8).
static void hud_temp_init(void) {
	HudElement* e = &s_hud.temp;
	e->maskLo = 0x20000000;
	hud_register(e, "heat_lines");
	hud_register(e, "heat_fill");
	s_hud.tmpText = hud_register(e, "EngineTemp");
	char b[16];
	for (int k = 0; k < 8; k++) {
		snprintf(b, sizeof b, "heat_%d", k + 1);
		s_hud.tmpBar[k] = hud_register(e, b);
	}
	hud_register(e, "tempnumbers");
	hud_register(e, "konopa-background(92)");
	hud_register(e, "konopa-backgroundRED(121)");
	s_hud.tmpOver = hud_register(e, "konopaoverheat(119)");
	s_hud.tmpBlink = false;
}

// EngineTempGauge::Update 0x800b24fc: EngineTemp prints the heat ("%f"), heat x 8 (DAT_80273160)
// bars lit; over 4, konopaoverheat shows and blinks (once started, "Blink" runs on).
static void hud_temp_update(const CarSim* car) {
	if (!car || !hud_on(&s_hud.temp))
		return;
	const float heat = carsim_engine_heat(car);
	fe_printf_at(s_hud.tmpText, "%f", (double)heat);
	int n = (int)(heat * 8.0f);
	fe_set_visible_at(s_hud.tmpOver, false);
	if (4 < n) {
		fe_set_visible_at(s_hud.tmpOver, true);
		if (!s_hud.tmpBlink) {
			fes_set_script(&g_fes, s_hud.tmpOver, fe_hash_upper("Blink"), true);
			s_hud.tmpBlink = true;
		}
	}
	if (n > 8)  // PORT: retail walks past its 8 (a totalled car's heat is 1.5)
		n = 8;
	for (int k = 0; k < 8; k++)
		fe_set_visible_at(s_hud.tmpBar[k], k < n);
}

// TurboMeter::CalcNeedleAngle 0x800aec48: (boost + 1) / 2 of the way from `start` to `end`
// (round through 360 when end is the smaller), in 0..360.
static float hud_turbo_needle(float boost, float start, float end) {
	const float f = (boost + 1.0f) * 0.5f;
	const float span = start < end ? end - start : (360.0f - start) + end;
	float a = f * span + start;
	if (a > 360.0f)
		a -= 360.0f;
	if (a < 0.0f)
		a = 360.0f - a;
	return a;
}

// TurboMeter::Update 0x800aeb34: GetTurboBoost 0x80029c1c (carsim_turbo_boost)'s has-turbo flag
// shows or hides the gauge's nine objects (SetTurboVisibility 0x800aecb0); the dial (+0x28,
// 3rdperson_TurboDial) turns to CalcNeedleAngle of the boost over 300..60 in a drag race
// (DAT_80272de0 / de4), else 30..219 (DAT_80272de8 / dec).
static void hud_turbo_update(void) {
	if (!hud_on(&s_hud.turbo))
		return;
	const CarSim* car = racescene_player_sim();
	bool has = false;
	const float boost = car ? carsim_turbo_boost(car, &has) : 0.0f;
	for (int k = 0; k < 9; k++)
		fe_set_visible_at(s_hud.turboObj[k], has);
	const Race* r = racescene_race();
	const bool drag = r && r->params.drag;
	fe_set_rotation_z(s_hud.turboObj[2], drag ? hud_turbo_needle(boost, 300.0f, 60.0f)
	                                         : hud_turbo_needle(boost, 30.0f, 219.0f));
	static const CarSim* logged;  // PORT: the log's check that the car has its turbo
	if (car && car != logged) {
		logged = car;
		ulog("HUD: turbo %s (TurboTorqueCurve peak %.3f)", has ? "shown" : "hidden (none)", (double)car->turboMax);
	}
}

// RacePosition::Update 0x800adef8.
static void hud_pos_update(const Race* r, const RacingCar* rc) {
	if (!hud_on(&s_hud.pos) || !rc)
		return;
	if (s_hud.driftRace) {
		// A drift race (DAT_802f5734 or r13-0x7a58): NumberRacers "/%d" 4, the place
		// DriftManager::GetLeaderBoardPos of the HUD car; the lap time isn't touched.
		const int pos = drift_player_pos();
		fe_printf_at(s_hud.posRacers, "/%d", 4);
		fe_printf_at(s_hud.posNth, "%s", hud_ordinal(pos));
		fe_printf_at(s_hud.posNumber, "%d", pos);
		return;
	}
	int racers = r->numCars;
	for (int k = 0; k < r->numCars; k++)
		if (r->order[k] && r->order[k]->finishReason == RACE_FINISH_KNOCKED_OUT)
			racers--;
	const int rank = rc->rank;
	fe_printf_at(s_hud.posNumber, "%d", rank);
	fe_printf_at(s_hud.posNth, "%s", hud_ordinal(rank));
	fe_printf_at(s_hud.posRacers, "/%d", racers);
	s_hud.posRank = rank;
	const int now = r->clock->timer;
	if (rc->lapCompleted)
		s_hud.posLapAt = now;
	if ((float)(now - s_hud.posLapAt) * 0.00025f >= 3.0f)
		s_hud.posShown = r->raceTime;
	char b[32];
	race_time_print(b, s_hud.posShown, 0);
	fe_printf_at(s_hud.posTime, "%s", b);
}

// FEngGetTopLeft's x and FEngGetSize's width for a String: its text's width times the size's x;
// the position is the left edge, the centre (justify 0x1) or the right edge (0x2).
static float hud_str_left(int o, float* width) {
	const FngWidget* w = &g_screen->widgets[o];
	const FfnFont* f = NULL;
	const char* t = widget_text(w);
	f = widget_font(w);
	const float sx = w->hasSize ? fes_data(&g_fes, o)[FES_SIZE] : 1.0f;
	*width = (t && f) ? str_width(f, t) * sx : 0.0f;
	const u32 j = w->hasJustify ? w->justify : 0;
	const float x = fes_data(&g_fes, o)[FES_POS];
	return (j & 0x1) ? x - *width * 0.5f : (j & 0x2) ? x - *width : x;
}

// FEngSetTopLeft's x for a String: the left edge back to its justified position.
static void hud_str_set_left(int o, float left) {
	float width;
	const float now = hud_str_left(o, &width);
	g_fes.obj[o].data[FES_POS] += left - now;
}

// LapCounter::Update 0x800aeee0.
static bool hud_timer_set(int t);
static void hud_lap_update(const Race* r, const RacingCar* rc) {
	if (!rc || !hud_on(&s_hud.lap))
		return;
	int lap = rc->lapsDone;
	if (!hud_free_run(r)) {
		fe_printf_at(s_hud.lapLaps, "/%2d", r->laps);
		fe_set_visible_at(s_hud.lapLaps, true);
	} else {
		fe_set_visible_at(s_hud.lapLaps, false);
		// LapText's left to LapNumber's right + 10 (0x80272ea0), its top kept.
		if (s_hud.lapNumber >= 0 && s_hud.lapText >= 0) {
			float w;
			const float left = hud_str_left(s_hud.lapNumber, &w);
			hud_str_set_left(s_hud.lapText, left + w + 10.0f);
		}
		if (lap > 0x62)
			lap = 0x62;
	}
	fe_printf_at(s_hud.lapNumber, "%2d", lap + 1);
	char b[32];
	const int now = r->clock->timer;
	const int start = rc->crossTime[r->startBoundary];  // GetLastStartLineCrossingTime 0x80035854
	if (r->params.goal == 2 && hud_timer_set(r->params.goalTime)) {
		// A lap time to beat (TheRaceParameters +0x90 0: no replay): the goal less this lap's time
		// (0x800af04c..0x800af104).
		if (hud_timer_set(start)) {
			race_time_print(b, r->params.goalTime - (now - start), 4);
			fe_printf_at(s_hud.lapCur, "%s", b);
		} else
			fe_set_language_at(s_hud.lapCur, 0x61C9B7A2u);
	} else if (start != 0 && start != RACE_TIMER_UNSET) {
		if (rc->lapCompleted) {
			s_hud.lapAt = now;
			s_hud.lapShown = rc->splitTime[r->finishBoundary];  // GetLastLapTime 0x8003588c
		}
		if ((float)(now - s_hud.lapAt) * 0.00025f > 3.0f)
			s_hud.lapShown = now - start;
		race_time_print(b, s_hud.lapShown, 4);
		fe_printf_at(s_hud.lapCur, "%s", b);
	} else
		fe_set_language_at(s_hud.lapCur, 0x61C9B7A2u);
	const int best = rc->bestSplit[r->finishBoundary];  // GetBestLapTime 0x800358a8
	if (best == 0)
		snprintf(b, sizeof b, "--:--:--");
	else
		race_time_print(b, best, 4);
	fe_printf_at(s_hud.lapBest, "%s", b);
}

// WrongWIndi::Update 0x800b0d70 (Player +0x48c: racescene_wrong_way).
static void hud_wrong_update(void) {
	if (!hud_on(&s_hud.wrong))
		return;
	const u32 fadeIn = fe_hash_upper("FadeIn"), fadeOut = fe_hash_upper("FadeOut"), blink = fe_hash_upper("Blink");
	fe_set_visible_at(s_hud.wwCount, false);
	fe_set_language_at(s_hud.wwText, 0x049A8AFCu);
	if (!racescene_wrong_way()) {
		if (s_hud.wwTextOn && !fe_script_running(s_hud.wwText, fadeOut)) {
			fes_set_script(&g_fes, s_hud.wwText, fadeOut, true);
			s_hud.wwTextOn = false;
		}
		if (s_hud.wwImageOn && !fe_script_running(s_hud.wwImage, fadeOut)) {
			fes_set_script(&g_fes, s_hud.wwImage, fadeOut, true);
			s_hud.wwImageOn = false;
		}
		if (!s_hud.wwTextOn) {
			if (!fe_script_running(s_hud.wwText, fadeOut))
				fe_set_visible_at(s_hud.wwText, false);
			if (!fe_script_running(s_hud.wwImage, fadeOut))
				fe_set_visible_at(s_hud.wwImage, false);
		}
		return;
	}
	if (!s_hud.wwTextOn && !fe_script_running(s_hud.wwText, fadeIn)) {
		fe_set_visible_at(s_hud.wwText, true);
		fes_set_script(&g_fes, s_hud.wwText, fadeIn, true);
		s_hud.wwTextOn = true;
	}
	if (!s_hud.wwImageOn && !fe_script_running(s_hud.wwImage, fadeIn)) {
		fe_set_visible_at(s_hud.wwImage, true);
		fes_set_script(&g_fes, s_hud.wwImage, fadeIn, true);
		s_hud.wwImageOn = true;
	}
	if (s_hud.wwTextOn && !fe_script_running(s_hud.wwText, fadeIn) && !fe_script_running(s_hud.wwText, blink))
		fes_set_script(&g_fes, s_hud.wwText, blink, true);
	if (s_hud.wwImageOn && !fe_script_running(s_hud.wwImage, fadeIn) && !fe_script_running(s_hud.wwImage, blink))
		fes_set_script(&g_fes, s_hud.wwImage, blink, true);
}

// FEngGetObjectColor 0x80105634 as an ARGB word (FEColor's operator unsigned long).
static u32 fe_get_color(int o) {
	if (o < 0)
		return 0;
	const s32* c = g_fes.obj[o].color;
	return (u32)(c[3] & 0xff) << 24 | (u32)(c[2] & 0xff) << 16 | (u32)(c[1] & 0xff) << 8 | (u32)(c[0] & 0xff);
}

static bool hud_timer_set(int t) {  // Timer::IsSet: not 0, not 0x7fffffff
	return t != 0 && t != RACE_TIMER_UNSET;
}

// NitrousGauge::SetStageVisibility 0x800b2858: NOS_bar_<n>_1..n found by name and shown or hidden.
static void hud_nos_stage_visibility(bool vis, int n) {
	char b[32];
	for (int k = 1; k <= n; k++) {
		snprintf(b, sizeof b, "NOS_bar_%d_%d", n, k);
		fe_set_visible_at(fe_find_object(fe_hash_upper(b)), vis);
	}
}

// NitrousGauge::SetStageAvailability 0x800b2914 with the CarState's nitrous Timers (+0x3ac the
// full charge, +0x3b4 what is left, +0x3b8 when the burn began; seconds at DAT_802731d0 0.00025):
// of the six bars, as many as whole sixths are left get the full colour (+0x44), the next one
// that colour at the part-sixth's share of alpha 0xc0, the rest alpha 0.
static void hud_nos_stage_availability(int capT, int remT, int startT, int now) {
	const float k = 0.00025f;
	const float cap = hud_timer_set(capT) ? (float)capT * k : 0.0f;
	if (cap == 0.0f)  // DAT_802731d4
		return;
	const float rem = hud_timer_set(remT) ? (float)remT * k : 0.0f;
	const bool burning = hud_timer_set(startT);
	const float left = burning ? rem - ((float)now * k - (float)startT * k) : rem;
	float frac = left / cap;
	if (frac < 0.0f)
		frac = 0.0f;
	const int n = (int)(frac * 6.0f) & 0xff;  // DAT_802731d8
	const float per = cap / 6.0f;
	float part = (left - per * (float)n) / per;
	if (part < 0.0f)
		part = 0.0f;
	int i = 5;
	// NFSUG-3DS: i >= 0 keeps a full charge over 6/6 (n > 6) inside the six bars.
	for (; i >= 6 - n && i >= 0; i--)
		gm_set_color(s_hud.nosBar6[i], s_hud.nosColor);
	if (n < 6 && part > 0.0f) {
		gm_set_color(s_hud.nosBar6[5 - n], (s_hud.nosColor & 0xFFFFFFu) | (u32)(int)(part * 192.0f) << 24);
		i--;
	}
	for (; i >= 0; i--)
		gm_set_color(s_hud.nosBar6[i], s_hud.nosColor & 0xFFFFFFu);
}

// NitrousGauge::Update 0x800b2f54. GetHudCar's nitrous (Car +0x20, the address of its +0x2a0 when
// it has one) with its Timer at Car +0x3ec above 0 shows SR_NOS_Text and the six-bar stage; else
// both are hidden. The four- and two-bar stages are always hidden, then the bars are filled.
// The Timers come from carsim.c's CarState (carsim_nitrous_timers), with the car sim's own clock as
// "now" (PORT: the per-car clock stands in for the WorldTimer, see carsim.c).
static void hud_nos_update(void) {
	if (!hud_on(&s_hud.nos))
		return;
	int total = 0, left = 0, start = 0, now = 0;
	const CarSim* car = racescene_player_sim();
	if (car)
		carsim_nitrous_timers(car, &total, &left, &start, &now);
	// Car +0x20 != -0x2a0 (a car) and the Timer at Car +0x3ec (CarState +0x3ac) above 0 s.
	const bool nitrous = car && (hud_timer_set(total) ? (float)total * 0.00025f : 0.0f) > 0.0f;
	static const CarSim* logged;  // PORT: the log's check that the car got its nitrous
	if (car && car != logged) {
		logged = car;
		ulog("HUD: nitrous %.2f s in %d shot(s), %.1f torque (timer %d)", car->nosTime, car->nosShots,
		     car->nosTorque, total);
	}
	fe_set_visible_at(s_hud.nosText, nitrous);
	hud_nos_stage_visibility(nitrous, 6);
	hud_nos_stage_visibility(false, 4);
	hud_nos_stage_visibility(false, 2);
	hud_nos_stage_availability(total, left, start, now);  // CarState +0x3ac, +0x3b4, +0x3b8
	// Two players (TheRaceParameters +0x34) with +0x64 or r13-0x7a58 set hide every stage: one here.
}

// cPlayerSettings +6 (Player +0x26): SetOptionsMenuSettings 0x800c2964 copies cDisplaySettings
// +0x30, player 1's Split Time (Options > Display > Setup Player HUD; 4 Off shows none).
#define HUD_SPLIT_MODE g_optSplitTime[0]

// SplitTime::ZoomIn 0x800af908: the first split since it was hidden zooms in, green when it is
// not behind (<= 0), red when it is, and starts the 3 s it stays.
static void hud_split_zoom_in(void) {
	if (s_hud.stShown)
		return;
	s_hud.stAt = racescene_world_timer();
	const char* script = (float)s_hud.stSplit * 0.00025f <= 0.0f ? "ZoominGreen" : "ZoominRed";
	fes_set_script(&g_fes, s_hud.stText, fe_hash_upper(script), true);
	fe_set_visible_at(s_hud.stText, true);
	s_hud.stShown = true;
}

// Timer::PrintToString(split, 2) into SplitTimeText (FEngPrintf "%s"), then ZoomIn.
static void hud_split_show(void) {
	char b[32];
	race_time_print(b, s_hud.stSplit, 2);
	fe_printf_at(s_hud.stText, "%s", b);
	if (!s_hud.stShown)
		ulog("HUD: split \"%s\" (mode %d)", b, HUD_SPLIT_MODE);
	hud_split_zoom_in();
}

// SplitTime::Update 0x800af494: on a frame the HUD car completes a lap or reaches a new boundary,
// the split the player's setting asks for (ShowRaceLeader 0x800af600, ShowLapRecord 0x800af800,
// ShowBestLap 0x800af708, ShowLastLap 0x800af874); on other frames, 3 s (DAT_80272eec) after it
// zoomed in, it is hidden.
static void hud_split_update(const Race* r, const RacingCar* rc) {
	fe_set_visible_at(s_hud.stLap, false);
	if (!hud_on(&s_hud.split))
		return;
	s_hud.stSplit = 0;  // +0x30 / +0x34
	if (!rc || (!rc->lapCompleted && !rc->newBoundary)) {
		if ((float)(racescene_world_timer() - s_hud.stAt) * 0.00025f > 3.0f) {
			fe_set_visible_at(s_hud.stText, false);
			fe_set_visible_at(s_hud.stLap, false);
			s_hud.stShown = false;
		}
		return;
	}
	const int lastLap = rc->splitTime[r->finishBoundary];  // GetLastLapTime 0x8003588c
	const int done = rc->lapsDone;
	switch (HUD_SPLIT_MODE) {
	case 0:  // the race leader's split, or the second car's when the HUD car leads
		if (r->numCars > 1) {
			const RacingCar* rival = rc->rank != 1 ? r->order[0] : r->order[1];
			s_hud.stSplit = race_calculate_split_time(r, rc, rival);
			if ((float)s_hud.stSplit * 0.00025f != 0.0f)
				hud_split_show();
		}
		break;
	case 1:  // the last lap's time
		if (rc->lapCompleted) {
			s_hud.stSplit = lastLap;
			hud_split_show();
		}
		break;
	case 2:  // the last lap against the race's best lap (+0x18); if it is the best, +0x84 + laps * 4
		if (rc->lapCompleted) {
			s_hud.stSplit = lastLap - r->bestLap;
			// NFSUG-3DS: done >= 1 keeps +0x84 + laps * 4 inside lapTime[] (+0x88).
			if ((float)s_hud.stSplit * 0.00025f == 0.0f && done >= 1 && done <= RACE_MAX_LAPS)
				s_hud.stSplit = rc->lapTime[done - 1] - r->bestLap;
			hud_split_show();
		}
		break;
	case 3:  // this lap against the one before: +0x88 + laps * 4 less +0x84 + laps * 4
		if (rc->lapCompleted && done > 1 && done < RACE_MAX_LAPS) {
			s_hud.stSplit = rc->lapTime[done] - rc->lapTime[done - 1];
			hud_split_show();
		}
		break;
	}
}

// PC Speed.exe's countdown (no GameCube counterpart). Race::GetCountdownNumberToDisplay as the PC
// build has it (0x434d10): after GO, 4 for one countdown step (+0xc) rather than the GameCube's
// 1 s (race_countdown_number); before it 3, 2, 1 a step each, then 4; 0 outside the countdown.
static int hud_cd_number(const Race* r) {
	const float k = 0.00025f, step = r->countdownStep;  // DAT_006cca38
	const int now = r->clock->timer;
	if (hud_timer_set(r->goTime))
		return step < (float)(now - r->goTime) * k ? 0 : 4;
	if (!hud_timer_set(r->countdownStart))
		return 0;
	const float e = (float)(now - r->countdownStart) * k;
	if (e < step)
		return 3;
	if (e < step + step)
		return 2;
	return e < step * 3.0f ? 1 : 4;  // DAT_006cc7ac
}

// Speed.exe 0x434dd0 (PC only): how far through the shown number's step the countdown is, 0..1.
static float hud_cd_fraction(const Race* r) {
	const float k = 0.00025f, step = r->countdownStep;
	const int now = r->clock->timer;
	if (step == 0.0f)
		return 0.0f;
	if (hud_timer_set(r->goTime)) {
		const float e = (float)(now - r->goTime) * k;
		return step <= e ? 1.0f : e / step;
	}
	if (!hud_timer_set(r->countdownStart))
		return 0.0f;
	const float e = (float)(now - r->countdownStart) * k;
	if (e < step)
		return e / step;
	if (e < step + step)
		return (e - step) / step;
	if (step * 3.0f <= e)
		return 0.0f;
	return (e - (step + step)) / step;
}

// The countdown element's Update (Speed.exe 0x4a8000): 321_Go shows the number ("%d", or the
// language string 0x2b9adc01 for GO), fading as it grows: alpha 255 * bSin(0x4000 + f * 0x4000)
// (cos f * 90 degrees) and FEngSetScaleX / Y 1 + 2f, the position set back as it was.
static void hud_cd_update(const Race* r) {
	if (!hud_on(&s_hud.cd) || s_hud.cdObj < 0)
		return;
	const int n = hud_cd_number(r);
	if (n == 0) {
		fe_set_visible_at(s_hud.cdObj, false);
		return;
	}
	fe_set_visible_at(s_hud.cdObj, true);
	if (n == 4)
		fe_set_language_at(s_hud.cdObj, 0x2B9ADC01u);
	else
		fe_printf_at(s_hud.cdObj, "%d", n);
	const float f = hud_cd_fraction(r);
	// (int)(f * -5898240) / 360 = -f * 16384, a bAngle; bSin's turn is 0x10000.
	const int a = 0x4000 - (int)(f * -5898240.0f) / 360;
	const int alpha = (int)(sinf((float)(a & 0xFFFF) * (6.2831853f / 65536.0f)) * 255.0f);
	gm_set_color(s_hud.cdObj, (u32)alpha << 24 | (fe_get_color(s_hud.cdObj) & 0xFFFFFFu));
	gm_set_scale(s_hud.cdObj, 2.0f * f + 1.0f);  // DAT_006b6b70, DAT_006cc7bc
}

// RaceOverMessage::Update 0x800b4afc (not drag).
// LeaderBoard::SortLists 0x800b0b2c: which slots the four rows show -- the leader first, then
// the cars just ahead of the player (nearest last), the player, and the cars just behind, as many
// as the rows hold, alternating ahead and behind (one row kept for the player).
static void hud_lb_sort(const Race* r, const RacingCar* me) {
	int above[RACE_MAX_CARS], below[RACE_MAX_CARS], na = 0, nb = 0;
	const int p = me->rank;  // +0xa
	s_hud.lbList[0] = 0;
	int left = s_hud.lbRows - 1;
	if (0 < left && 0 < r->numCars) {
		int up = p - 2, down = p;
		int i = 0;
		do {
			if (0 < up && 0 < left - 1 && na < RACE_MAX_CARS) {
				above[na++] = up--;
				left--;
			}
			if (down < r->numCars && 0 < left && nb < RACE_MAX_CARS) {
				below[nb++] = down++;
				left--;
			}
			i++;
		} while (i < r->numCars && 0 < left);
	}
	int n = 1;
	for (int k = na - 1; k >= 0 && n < 4; k--)  // NFSUG-3DS: n < 4 guards (the counts keep it so)
		s_hud.lbList[n++] = above[k];
	if (p - 1 != 0 && n < 4)
		s_hud.lbList[n++] = p - 1;
	for (int k = 0; k < nb && n < 4; k++)
		s_hud.lbList[n++] = below[k];
}

// LeaderBoard::SetupLists 0x800b0948: a slot per race position -- the position, the car's model
// name hash (GetCarModelNameHash), the name (a human's profile name, else DriverInfo::GetName)
// and, for a car still racing, its split to the player (Race::CalculateSplitTime, 0 otherwise).
static void hud_lb_setup(const Race* r, const RacingCar* me) {
	for (int i = 0; i < r->numCars && i < RACE_MAX_CARS; i++) {
		const RacingCar* c = r->order[i];
		if (!c)
			continue;
		const int d = c->car;  // the port's driver index: 0 the player
		s_hud.lbSlot[i].pos = i + 1;
		s_hud.lbSlot[i].car = (d >= 0 && d < RACE_MAX_CARS && s_postDriver[d].cti) ? post_car_model_hash(s_postDriver[d].cti) : 0;
		const char* nm = d == 0 ? g_userProfile.name : (d < RACE_MAX_CARS ? s_postDriver[d].name : NULL);
		snprintf(s_hud.lbSlot[i].name, sizeof s_hud.lbSlot[i].name, "%s", nm ? nm : "");
		s_hud.lbSlot[i].split = c->finishReason == RACE_FINISH_NONE ? race_calculate_split_time(r, c, me) : 0;
	}
	hud_lb_sort(r, me);
}

// The rows' views (DrawTimes 0x800b03e4, DrawPlayerNames 0x800b01c4, DrawCarNames 0x800b02d8):
// the player's row "SetPlayerColor" and its name; the others "Init" and their split
// (PrintToString(.., 2): "+" behind, "-" ahead) or the finish status's text, their names, or
// their cars' model names. PORT: SetScript without restarting a script already running (retail
// passes true each frame; the two scripts set a colour).
enum { LB_TIMES, LB_NAMES, LB_CARS };
static void hud_lb_draw(const Race* r, const RacingCar* me, int view) {
	const u32 player = fe_hash_upper("SetPlayerColor"), init = fe_hash_upper("Init");
	for (int k = 0; k < s_hud.lbRows && k < r->numCars; k++) {
		const int si = s_hud.lbList[k];
		if (si < 0 || si >= RACE_MAX_CARS)
			continue;
		const int row = s_hud.lbData[k];
		if (s_hud.lbSlot[si].pos == me->rank) {
			fes_set_script(&g_fes, s_hud.lbBack[k], player, false);
			fe_printf_at(row, "%s", s_hud.lbSlot[si].name);
			continue;
		}
		fes_set_script(&g_fes, s_hud.lbBack[k], init, false);
		if (view == LB_NAMES) {
			fe_printf_at(row, "%s", s_hud.lbSlot[si].name);
		} else if (view == LB_CARS) {
			fe_set_language_at(row, s_hud.lbSlot[si].car);
		} else {
			const int pos = s_hud.lbSlot[si].pos;
			const RacingCar* c = (pos >= 1 && pos <= r->numCars) ? r->order[pos - 1] : NULL;
			const int st = c ? c->finishReason : 0;
			if (st == 0) {
				char b[32];
				race_time_print(b, s_hud.lbSlot[si].split, 2);
				fe_printf_at(row, "%s", b);			} else {
				const u32 h = st == 7 ? 0xB7B75185u : st == 3 ? 0x5D82DBA2u : st == 6 ? 0x01E66364u
				            : st == 9 ? 0x1CE129E0u : st == 10 ? 0xA7DB717Fu : 0xD4293449u;
				fe_set_language_at(row, h);
			}
		}
	}
}

// A drift race's rows (DrawDriftScores 0x800b06b4, DrawDriftPlayerNames 0x800b07c4,
// DrawDriftCarNames 0x800b0890): LeaderBoard +0xf0 rows from DriftManager's sorted leaderboard
// (the slots +0x150, 0x30 each: score, human, name, car); a human's row "SetPlayerColor", the
// others "Init"; LeaderText_n the place, LBData_n the score ("%d", every row: the cr4 test is of
// the first index only), the name or the car's model name.
static void hud_lb_draw_drift(int view) {
	const u32 player = fe_hash_upper("SetPlayerColor"), init = fe_hash_upper("Init");
	DriftLbEntry lb[DRIFT_LB_MAX];
	const int n = drift_leaderboard(lb, DRIFT_LB_MAX);
	for (int k = 0; k < n && k < s_hud.lbRows; k++) {
		fes_set_script(&g_fes, s_hud.lbBack[k], lb[k].human ? player : init, false);
		const int row = s_hud.lbData[k];
		if (view == LB_NAMES) {
			fe_printf_at(row, "%s", lb[k].name ? lb[k].name : "");
		} else if (view == LB_CARS) {
			const u8* cti = lb[k].human ? s_postDriver[0].cti
			              : (lb[k].id >= 100 && lb[k].id < 100 + OPP_MAX) ? s_driftFakes[lb[k].id - 100].cti : NULL;
			fe_set_language_at(row, cti ? post_car_model_hash(cti) : 0);
		} else {
			fe_printf_at(row, "%d", (int)lb[k].score);
		}
		fe_printf_at(s_hud.lbText[k], "%d", k + 1);
	}
}

// LeaderBoard::Update 0x800afc30, one player: the slots, then the view -- the splits for 10 s
// (DAT_80272fb0), then the driver names for 2 s (DAT_80272fac), the splits again, the car names
// for 2 s, and round (WorldTimer x 0.00025); then the rows past the race's cars hidden. PORT: a
// drift race's rows come from DriftManager's leaderboard (hud_lb_draw_drift).
static void hud_lb_update(const Race* r, const RacingCar* rc) {
	if (!rc || !hud_on(&s_hud.lb))
		return;
	memset(s_hud.lbList, 0, sizeof s_hud.lbList);
	hud_lb_setup(r, rc);
	const int now = racescene_world_timer();
	const float since = (float)(now - s_hud.lbAt) * 0.00025f;  // DAT_80272fa8
	const bool drift = r->params.drift;
	if (!s_hud.lbCars) {
		if (!s_hud.lbNames) {
			if (10.0f < since) {
				s_hud.lbAt = now;
				if (!s_hud.lbCarsNext)
					s_hud.lbNames = true;
				else
					s_hud.lbCars = true;
			}
			if (!drift)
				hud_lb_draw(r, rc, LB_TIMES);
			else
				hud_lb_draw_drift(LB_TIMES);
		} else {
			if (2.0f < since) {
				s_hud.lbAt = now;
				s_hud.lbNames = false;
				s_hud.lbCarsNext = true;
			}
			if (!drift)
				hud_lb_draw(r, rc, LB_NAMES);
			else
				hud_lb_draw_drift(LB_NAMES);
		}
	} else {
		if (2.0f < since) {
			s_hud.lbAt = now;
			s_hud.lbCarsNext = false;
			s_hud.lbCars = false;
		}
		if (!drift)
			hud_lb_draw(r, rc, LB_CARS);
		else
			hud_lb_draw_drift(LB_CARS);
	}
	const int rows = drift ? drift_leaderboard(NULL, 0) : r->numCars;
	if (rows < 1) {
		fe_set_visible_at(s_hud.lbData[0], false);
		fe_set_visible_at(s_hud.lbTextBack[0], false);
		fe_set_visible_at(s_hud.lbText[0], false);
		fe_set_visible_at(s_hud.lbBack[0], false);
	}
	for (int k = rows < 0 ? 0 : rows; k < s_hud.lbRows; k++) {
		fe_set_visible_at(s_hud.lbData[k], false);
		fe_set_visible_at(s_hud.lbText[k], false);
		fe_set_visible_at(s_hud.lbTextBack[k], false);
		fe_set_visible_at(s_hud.lbBack[k], false);
	}
}

static void hud_over_update(const RacingCar* rc) {
	if (!rc || !hud_on(&s_hud.over))
		return;
	const u32 animate = fe_hash_upper("Animate");
	if (!fe_script_running(s_hud.roMsg, animate) && !s_hud.roAnimated) {
		fes_set_script(&g_fes, s_hud.roMsg, animate, true);
		fes_set_script(&g_fes, s_hud.roBack, animate, true);
		s_hud.roAnimated = true;
	}
	if (rc->finishReason == RACE_FINISH_KNOCKED_OUT)
		fe_printf_at(s_hud.roMsg, "%s", qr_lang(0xC246A543u));
	else
		fe_set_language_at(s_hud.roMsg, 0x1F98F615u);
}

// GetTextureInfo(hash, 1, 0) for the track map: the race's packs.
static const TexPackEntry* hud_find_texture(u32 hash) {
	static const int order[] = { PK_TRACKTEX, PK_INGAMEBTEX, PK_INGAMEB, PK_GLOBALB, PK_GLOBALA };
	for (size_t k = 0; k < sizeof(order) / sizeof(order[0]); k++) {
		const Pack* p = &g_packs[order[k]];
		const TexPackEntry* e = p->ok ? texpack_find(&p->pack, hash) : NULL;
		if (e)
			return e;
	}
	return NULL;
}

// Player::SetHudFeaturesTrackMap 0x8002f178 (one player, not be-the-cop): lo bit 1 on makes the
// TrackMap and sets its mode (SetTrackMapMode 0x8002e2fc with the 1P map byte, 0x802f57ee; the
// Player +0x20 == 1 case turns a 6 into 3 -- the default 0 is not 6); off deletes it.
static void hud_track_map_features(u32 oldLo, u32 lo) {
	if (!((oldLo ^ lo) & 1))
		return;
	if (!(lo & 1)) {
		trackmap_destroy();
		ulog("HUD: TrackMap deleted");
		return;
	}
	const int i = fe_find_object(fe_hash_upper("track_map_placeholder"));
	const FngWidget* w = i >= 0 ? &g_screen->widgets[i] : NULL;
	trackmap_create(w != NULL, w ? w->posX : 0.0f, w ? w->posY : 0.0f, w ? w->sizeW : 0.0f, w ? w->sizeH : 0.0f);
	// The 1P map mode byte (0x802f57ee): Options > Display's Track Map, mode 5 the port's full map.
	// The map draws on the bottom screen, opaque (hud_draw_bottom).
	trackmap_set_mode(g_optTrackMap);
	trackmap_set_opaque(true);
}

static void hud_close(void) {
	if (!s_hud.open)
		return;
	trackmap_destroy();
	trackmap_free_textures();
	const int was = g_layer;
	g_layer = HUD_LAYER;
	free(g_screen);
	g_screen = NULL;
	g_layer = was;
	s_hud.open = false;
}

// PORT (the user, 2026-11-14): the HUD over two screens, laid out as NFSHP2-3DS's
// (docs/formats/ingame_packages.md "The HUD on two screens"). The top screen keeps everything at
// retail's places but the lap block and the style points: the tach, speed, gear, turbo and
// nitrous (bottom right), the race position and the leaderboard under it (top right, as the PC),
// the split time and the messages in the middle. The bottom screen (the user, 2026-11-23) takes
// the lap block (1 its backings, 2 its text) and the style points (3, StylePointsGroup), over the
// front end's background, with the track map under them across the whole width (hud_draw_bottom).
// A group's children go with it.
static void hud_place_objects(void) {
	static const struct { const char* name; u8 group; } k_bottom[] = {
		{ "LapCounterBacking_1", 1 }, { "LapCounterBacking_2", 1 }, { "LapCounterBacking_3", 1 },
		{ "LapNumber", 2 }, { "NumberLaps", 2 }, { "LapText", 2 }, { "CurrentLapTime", 2 },
		{ "CurrentLapTimeText", 2 }, { "BestLapTime", 2 }, { "BestLapTimeText", 2 },
		{ "StylePointsGroup", 3 },
	};
	memset(s_hudBottom, 0, sizeof s_hudBottom);
	memset(s_hudGroup, 0, sizeof s_hudGroup);
	int n = 0;
	for (size_t k = 0; k < sizeof(k_bottom) / sizeof(k_bottom[0]); k++) {
		const int i = fe_find_object(fe_hash_upper(k_bottom[k].name));
		if (i >= 0 && i < FNG_MAX_WIDGETS) {
			s_hudBottom[i] = true;
			s_hudGroup[i] = k_bottom[k].group;
			n++;
		}
	}
	for (int i = 0; i < g_screen->widgetCount && i < FNG_MAX_WIDGETS; i++)
		for (int p = g_screen->widgets[i].parentIndex, d = 0; p >= 0 && d < 16; p = g_screen->widgets[p].parentIndex, d++)
			if (s_hudBottom[p]) {
				s_hudBottom[i] = true;
				s_hudGroup[i] = s_hudGroup[p];
				break;
			}
	ulog("HUD: %d of the package's objects on the bottom screen (lap block, style points)", n);
}

// DriftGauge::UpdateHypoMultiplier 0x800b461c: "Highlight" when it went up, then "X%d".
static void hud_dg_set_mult(int m) {
	if (s_hud.dgMultShown < m && s_hud.dgMult >= 0)
		fes_set_script(&g_fes, s_hud.dgMult, fe_hash_upper("Highlight"), true);
	if (s_hud.dgMultShown != m || m == 0)
		fe_printf_at(s_hud.dgMult, "X%d", m);
	s_hud.dgMultShown = m;
}

// FEngHud::FEngHud 0x800b5dd8 for player 0.
// PORT (#105): a font's repacked atlas (fontatlas.c) built now rather than on its first draw: the
// HUD's fonts and the chyron's (Chyron.fng's lines, ConduitMdITC TT21i) cost a 250 ms frame
// (Azahar) as the race's first frames drew them. Called while the loading screen is up.
static void font_prewarm(const FfnFont* f) {
	if (!f || ffn_glyph_count(f) <= 0)
		return;
	C2D_Image page = find_image(ffn_hash(f));
	FfnGlyph g;
	C3D_Tex* t;
	u16 u, v;
	if (page.tex && ffn_glyph_at(f, 0, &g))
		fontatlas_glyph(f, page.tex, &g, &t, &u, &v);
}

static void race_fonts_prewarm(void) {
	const u64 t0 = osGetTime();
	const int was = g_layer;
	g_layer = HUD_LAYER;
	if (g_screen)
		for (int i = 0; i < g_screen->widgetCount; i++)
			font_prewarm(widget_font(&g_screen->widgets[i]));
	g_layer = was;
	font_prewarm(ffn_find(ffn_name_hash("conduitmditc_tt21i")));
	ulog("HUD: fonts ready in %llu ms", (unsigned long long)(osGetTime() - t0));
}

static bool hud_open(void) {
	memset(&s_hud, 0, sizeof s_hud);
	s_hudTextW = 0.0f;
	if (!g_inGameB)
		return false;
	const int was = g_layer;
	g_layer = HUD_LAYER;
	// Player::Player 0x8002a4a8: a one-player drag race (TheRaceParameters +0x60 or bIsDragRace)
	// gets "drag_HUD_test.fng" (0x8026a61c), whose objects FEngHud does not hide first; a drift
	// race (+0x64 or r13-0x7a58) "HUD_Drift.fng"; any other "HUD_SingleRace.fng".
	const Race* race = racescene_race();
	s_hud.drag = race && race->params.drag;
	s_hud.driftRace = race && !race->params.drag && race->params.drift;
	const char* pkg = s_hud.drag ? "drag_HUD_test.fng" : s_hud.driftRace ? "HUD_Drift.fng" : "HUD_SingleRace.fng";
	if (!load_screen(pkg)) {
		g_layer = was;
		return false;
	}
	g_retailVis = true;
	if (!s_hud.drag)
		for (int i = 0; i < g_screen->widgetCount; i++)  // FEngSetAllObjectsInPackageVisibility(false)
			g_objInvisible[i] = true;
	if (s_hud.drag)
		hud_dragtach_init(racescene_player_sim());
	else
		hud_tach_init(racescene_player_sim());
	hud_temp_init();
	static const char* const k_turbo[9] = { "3rdperson_Turbofill", "3rdperson_Turbolines", "3rdperson_TurboDial",
		"3rdperson_TurboRed_1", "3rdperson_TurboRed_2", "TurboPSI", "TurboPSI_2", "TurboPlus", "TurboMinus" };
	s_hud.turbo.maskLo = 0x10000060;
	for (int k = 0; k < 9; k++)
		s_hud.turboObj[k] = hud_register(&s_hud.turbo, k_turbo[k]);
	HudElement* e = &s_hud.pos;
	e->maskLo = 0x200;
	s_hud.posNumber = hud_register(e, "RacePositionNumber");
	s_hud.posNth = hud_register(e, "RacePositionNth");
	s_hud.posRacers = hud_register(e, "NumberRacers");
	s_hud.posTime = hud_register(e, "RaceTime");
	hud_register(e, "TimeText");
	hud_register(e, "PositionBacking");
	s_hud.posRank = -1;
	e = &s_hud.over;
	e->maskLo = 4;
	s_hud.roMsg = hud_register(e, "RaceOverMessage");
	s_hud.roBack = hud_register(e, "RaceOverBacking");
	hud_register(e, "TopVignette");
	hud_register(e, "TopVignetteLine");
	hud_register(e, "BottomVignette");
	hud_register(e, "BottomVignetteLine");
	hud_toggle(e, 0, 0);
	e = &s_hud.lap;
	e->maskLo = 0x508;
	s_hud.lapNumber = hud_register(e, "LapNumber");
	s_hud.lapLaps = hud_register(e, "NumberLaps");
	s_hud.lapBest = hud_register(e, "BestLapTime");
	s_hud.lapCur = hud_register(e, "CurrentLapTime");
	hud_register(e, "BestLapTimeText");
	hud_register(e, "CurrentLapTimeText");
	s_hud.lapText = hud_register(e, "LapText");
	hud_register(e, "LapCounterBacking_1");
	hud_register(e, "LapCounterBacking_2");
	hud_register(e, "LapCounterBacking_3");
	// LeaderBoard::LeaderBoard 0x800afa20: each row's four objects registered and made visible.
	e = &s_hud.lb;
	e->maskLo = 0x800000;
	for (int k = 0; k < 4; k++) {
		char nm[32];
		snprintf(nm, sizeof nm, "LBData_%d", k + 1);
		s_hud.lbData[k] = hud_register(e, nm);
		fe_set_visible_at(s_hud.lbData[k], true);
		snprintf(nm, sizeof nm, "LBTextBacking_%d", k + 1);
		s_hud.lbTextBack[k] = hud_register(e, nm);
		fe_set_visible_at(s_hud.lbTextBack[k], true);
		snprintf(nm, sizeof nm, "LeaderText_%d", k + 1);
		s_hud.lbText[k] = hud_register(e, nm);
		fe_set_visible_at(s_hud.lbText[k], true);
		snprintf(nm, sizeof nm, "LBBacking_%d", k + 1);
		s_hud.lbBack[k] = hud_register(e, nm);
		fe_set_visible_at(s_hud.lbBack[k], true);
	}
	hud_register(e, "LeaderBoardFill");  // not in HUD_SingleRace
	hud_register(e, "LeaderBoardLine");
	s_hud.lbRows = 4;
	s_hud.lbAt = racescene_world_timer();
	// NitrousGauge::NitrousGauge 0x800b267c (nos_lines and nos_fill are not in HUD_SingleRace).
	e = &s_hud.nos;
	e->maskHi = 0x40000;
	hud_register(e, "nos_lines");
	hud_register(e, "nos_fill");
	s_hud.nosText = hud_register(e, "SR_NOS_Text");
	char nb[32];
	for (int k = 0; k < 6; k++) {
		snprintf(nb, sizeof nb, "NOS_bar_6_%d", k + 1);
		s_hud.nosBar6[k] = hud_register(e, nb);
	}
	for (int k = 0; k < 4; k++) {
		snprintf(nb, sizeof nb, "NOS_bar_4_%d", k + 1);
		s_hud.nosBar4[k] = hud_register(e, nb);
	}
	for (int k = 0; k < 2; k++) {
		snprintf(nb, sizeof nb, "NOS_bar_2_%d", k + 1);
		s_hud.nosBar2[k] = hud_register(e, nb);
	}
	s_hud.nosColor = fe_get_color(s_hud.nosBar6[0]);
	hud_toggle(e, 0, 0);
	// DriftGauge::DriftGauge 0x800b3e00 (made for every race; its objects are HUD_Drift's).
	e = &s_hud.dg;
	e->maskLo = 0x80000000u;
	s_hud.dgSlow = hud_register(e, "SlowMessage");
	s_hud.dgCount = hud_register(e, "WrongWay_CountDown");
	s_hud.dgMult = hud_register(e, "drift_multiplier_text");
	s_hud.dgTrick2 = hud_register(e, "SP_Trick_Point_02");
	s_hud.dgComment = hud_register(e, "Comment_DATA");
	s_hud.dgTrap = hud_register(e, "SpeedTrap_Speed_DATA");
	s_hud.dgUnits = hud_register(e, "SpeedUnits");
	s_hud.dgTotal = fe_find_object(fe_hash_upper("SP_DRIFT_TOTAL"));
	s_hud.dgTotalTitle = fe_find_object(fe_hash_upper("Style_TotalDrift_Title"));
	s_hud.dgDriftPoint = fe_find_object(fe_hash_upper("SP_Drift_Point"));
	s_hud.dgDriftTitle = fe_find_object(fe_hash_upper("SP_Drift_Title"));
	fe_set_visible_at(s_hud.dgDriftPoint, false);
	fe_set_visible_at(s_hud.dgDriftTitle, false);
	hud_register(e, "DriftSpeed_Backing");
	hud_register(e, "Angle_degrees");
	s_hud.dgMeter = hud_register(e, "3rdperson_driftometer");
	hud_register(e, "3rdperson_DriftAngle_Filler");
	hud_register(e, "3rdperson_DriftAngle_Meter");
	hud_register(e, "3rdperson_DriftAngle_Angle_degrees");
	hud_register(e, "90Degrees");
	hud_register(e, "45Degrees");
	hud_register(e, "0Degrees");
	s_hud.dgAngle = hud_register(e, "Angle_Indicator_DATA");
	s_hud.dgCommentColor = fe_get_color(s_hud.dgComment);
	s_hud.dgDriftColor = fe_get_color(s_hud.dgDriftPoint);
	s_hud.dgMultColor = fe_get_color(s_hud.dgMult);
	for (int k = 1; k <= 3; k++) {
		snprintf(nb, sizeof nb, "CurrentSpeed_Trap_Backing_0%d", k);
		hud_register(e, nb);
	}
	s_hud.dgNext = hud_register(e, "NextSpeeed_Trap_Indicator");
	// SetTrapSpeed 0x800b45a8 (0): "%3.1f" of mph (x 2.237) or "%3f" of km/h (x 3.6).
	fe_printf_at(s_hud.dgTrap, g_optMetric ? "%3f" : "%3.1f", 0.0);
	hud_dg_set_mult(0);
	// SplitTime::SplitTime 0x800af3cc (SplitTimeLapTime is not in HUD_SingleRace).
	e = &s_hud.split;
	e->maskLo = 0x80;
	s_hud.stText = hud_register(e, "SplitTimeText");
	s_hud.stLap = hud_register(e, "SplitTimeLapTime");
	// The countdown element's constructor (Speed.exe 0x4a7f90): maskHi 0x20000 (the PC's
	// little-endian +0x14), 321_Go registered, then Toggle(0, 0).
	e = &s_hud.cd;
	e->maskHi = 0x20000;
	s_hud.cdObj = hud_register(e, "321_Go");
	hud_toggle(e, 0, 0);
	// CunningStuntSpread::CunningStuntSpread 0x800b4e90 (maskLo 0x20000; Style_Point_Backing_1 and
	// the drift objects are not in HUD_SingleRace). SP_DATA starts at "%d" 0.
	e = &s_hud.sp;
	e->maskLo = 0x20000;
	hud_register(e, "Style_Point_Backing");
	hud_register(e, "Style_Point_Backing_02");
	hud_register(e, "Style_Point_Backing_03");
	s_hud.spTitle = hud_register(e, "Style_Points_Title");
	s_hud.spData = hud_register(e, "SP_DATA");
	s_hud.spPoint = hud_register(e, "SP_Trick_Point");
	s_hud.spType = hud_register(e, "SP_Trick_Type");
	hud_register(e, "Style_Point_Backing_1");
	hud_register(e, "SP_Drift_Point");
	hud_register(e, "SP_Trick_Point_02");
	hud_register(e, "SP_Drift_Title");
	hud_register(e, "Style_TotalDrift_Title");
	hud_register(e, "SP_DRIFT_TOTAL");
	s_hud.spColor = fe_get_color(s_hud.spPoint);
	s_hud.spDriftColor = s_hud.spColor;
	fe_printf_at(s_hud.spData, "%d", 0);
	e = &s_hud.wrong;
	e->maskLo = 0x4000;
	s_hud.wwText = hud_register(e, "WrongWayText");
	s_hud.wwImage = hud_register(e, "WrongWayImage");
	s_hud.wwCount = hud_register(e, "WrongWay_CountDown");
	fe_set_visible_at(s_hud.wwText, false);
	fe_set_visible_at(s_hud.wwImage, false);
	fe_set_visible_at(s_hud.wwCount, false);
	fe_set_visible_at(fe_find_object(fe_hash_upper("Online_DATA_01")), false);
	fe_set_visible_at(fe_find_object(fe_hash_upper("Online_DATA_02")), false);
	hud_set_features(0, 0xFFFFFFFFu);
	hud_set_features(0, 0);
	hud_place_objects();
	// PORT: the track map's textures, decoded now rather than when the map is made at the start.
	const u8* ti = racescene_track_info();
	if (ti)
		trackmap_load_textures(ti_number(ti), hud_find_texture);
	s_hud.open = true;
	ulog("HUD: %s (FEngHud) -- %d objects; registered: tach %d, engine temp %d, turbo %d, position %d, laps %d, "
	     "wrong way %d, race over %d, leaderboard %d, nitrous %d, split %d, countdown %d, drift gauge %d", pkg,
	     g_screen->widgetCount, s_hud.tach.count, s_hud.temp.count, s_hud.turbo.count, s_hud.pos.count, s_hud.lap.count,
	     s_hud.wrong.count, s_hud.over.count, s_hud.lb.count, s_hud.nos.count, s_hud.split.count, s_hud.cd.count,
	     s_hud.dg.count);
	ulog("HUD: settings 0x%03lX (Setup Player HUD), split mode %d", (unsigned long)HUD_SETTINGS, HUD_SPLIT_MODE);
	g_layer = was;
	return true;
}

// CunningStuntSpread::DrawStunt 0x800b580c: the points (a moment's own, without the multiplier;
// DRIFT's as they are) in `pointObj` (none: -1), the name in `typeObj`. Negative or cancelled:
// "%d" / "%dx%d" in 0xff800000; a drift race's DRIFT: "%d" in +0x50 (the bonus zone's colour);
// else "%+d" / "%+dx%d" in +0x4c.
static void hud_sp_draw_stunt(HudStunt* st, int typeObj, int pointObj) {
	const bool drift = st->name == 0xA46AAEA8u;  // DRIFT's hash (-0x5b955158)
	const float pts = st->points;
	const int mult = st->mult;
	const int v = (int)(drift ? pts : pts / (float)mult);
	const bool plain = mult < 2 || drift;
	bool plus = false;
	if (st->cancelled || pts < 0.0f) {  // DAT_80273770
		gm_set_color(pointObj, 0xFF800000u);
		gm_set_color(typeObj, 0xFF800000u);
	} else if (s_hud.driftRace && drift) {
		gm_set_color(pointObj, s_hud.spDriftColor);
		gm_set_color(typeObj, s_hud.spDriftColor);
	} else {
		plus = true;
		gm_set_color(pointObj, s_hud.spColor);
		gm_set_color(typeObj, s_hud.spColor);
	}
	if (plain)
		fe_printf_at(pointObj, plus ? "%+d" : "%d", v);
	else
		fe_printf_at(pointObj, plus ? "%+dx%d" : "%dx%d", v, mult);
	fe_set_language_at(typeObj, st->name);
	fe_set_visible_at(pointObj, true);
	fe_set_visible_at(typeObj, true);
	if (!hud_timer_set(st->at))
		st->at = racescene_world_timer();
}

static void hud_sp_remove(int k) {
	memmove(&s_hud.spList[k], &s_hud.spList[k + 1], (size_t)(s_hud.spCount - k - 1) * sizeof s_hud.spList[0]);
	s_hud.spCount--;
}

// FEUpdateStylePoints 0x800b4e54 (with feature 0x20000) -> UpdateStylePoints 0x800b549c: each
// moment the accumulator handed over (style.c) refreshes its stunt (points, multiplier unless done,
// drawn anew), else, with points, becomes a new one (at the end; at the front when negative).
// Then CunningStuntSpread::Update 0x800b5140: the race's total; the first stunt that is not
// continuous (else the first) drawn, and dropped once shown for 1 s (0.5 s with others waiting,
// DAT_8027373c / 80273740); SP_DATA's "Highlight" with the title's when the total changes.
static void hud_sp_update(void) {
	StyleHudMoment l[32];
	int n = style_take_hud_list(l, 32);
	if (!(s_hud.lo & 0x20000))
		n = 0;
	for (int i = 0; i < n; i++) {
		if (s_hud.driftRace && l[i].type == STYLE_DRIFT) {
			const float was = s_hud.dgStunt.points;  // DriftGauge +0x2c
			s_hud.dgStunt.cont = l[i].continuous;
			s_hud.dgStunt.points = l[i].points;
			s_hud.dgStunt.mult = l[i].mult;
			s_hud.dgStunt.type = l[i].type;
			s_hud.dgStunt.at = 0;
			s_hud.dgStunt.name = l[i].name;
			s_hud.dgStunt.cancelled = l[i].state == 4;
			s_hud.dgStuntOn = true;
			if (l[i].state == 4) {
				s_hud.dgStunt.points = was;
				fe_set_visible_at(s_hud.dgComment, false);  // HideNiftyDriftyMessage 0x800b450c
			}
			continue;
		}
		bool found = false;
		for (int k = 0; k < s_hud.spCount; k++)
			if (l[i].type == s_hud.spList[k].type && l[i].points != 0.0f) {  // DAT_80273754
				found = true;
				s_hud.spList[k].cancelled = l[i].state == 4;
				s_hud.spList[k].points = l[i].points;
				if (l[i].state != 3)
					s_hud.spList[k].mult = l[i].mult;
				s_hud.spList[k].at = 0;
				break;
			}
		if (found || l[i].points == 0.0f)
			continue;
		if (s_hud.spCount == (int)(sizeof s_hud.spList / sizeof s_hud.spList[0]))
			hud_sp_remove(0);  // PORT: a fixed list; the oldest goes
		int k = s_hud.spCount;
		if (l[i].points < 0.0f) {
			memmove(&s_hud.spList[1], &s_hud.spList[0], (size_t)s_hud.spCount * sizeof s_hud.spList[0]);
			k = 0;
		}
		s_hud.spCount++;
		s_hud.spList[k].cont = l[i].continuous;
		s_hud.spList[k].points = l[i].points;
		s_hud.spList[k].mult = l[i].mult;
		s_hud.spList[k].type = l[i].type;
		s_hud.spList[k].at = 0;
		s_hud.spList[k].name = l[i].name;
		s_hud.spList[k].cancelled = l[i].state == 4;
		ulog("HUD: style points -- moment %d (%s) %+d x%d", l[i].type, qr_lang(l[i].name), (int)l[i].points,
		     l[i].mult);
	}
	if (!hud_on(&s_hud.sp))
		return;
	s_hud.spTotal = (float)style_race_points();
	// A drift race: the DriftGauge's DRIFT stunt in SP_Drift_Title / SP_Drift_Point, drawn each frame
	// it came in; a cancelled one stays 1 s (DAT_8027373c).
	if (s_hud.driftRace) {
		fe_set_visible_at(s_hud.dgDriftTitle, false);
		fe_set_visible_at(s_hud.dgDriftPoint, false);
		if (s_hud.dgStuntOn) {
			hud_sp_draw_stunt(&s_hud.dgStunt, s_hud.dgDriftTitle, s_hud.dgDriftPoint);
			if (!s_hud.dgStunt.cancelled) {
				s_hud.dgStuntOn = false;
				s_hud.dgStunt.at = 0;
			} else if (1.0f < (float)(racescene_world_timer() - s_hud.dgStunt.at) * 0.00025f) {
				s_hud.dgStuntOn = false;
				s_hud.dgStunt.at = 0;
				fe_set_visible_at(s_hud.dgDriftTitle, false);
				fe_set_visible_at(s_hud.dgDriftPoint, false);
			}
		}
	}
	if (s_hud.spCount == 0) {
		fe_set_visible_at(s_hud.spPoint, false);
		fe_set_visible_at(s_hud.spType, false);
	} else {
		int k = 0;
		while (k < s_hud.spCount && s_hud.spList[k].cont)
			k++;
		if (k == s_hud.spCount)
			k = 0;
		// A drift race draws only the name (no SP_Trick_Point) and drops a continuous one at once.
		hud_sp_draw_stunt(&s_hud.spList[k], s_hud.spType, s_hud.driftRace ? -1 : s_hud.spPoint);
		const float el = (float)(racescene_world_timer() - s_hud.spList[k].at) * 0.00025f;
		const float lim = s_hud.spCount > 1 ? 0.5f : 1.0f;
		if (lim < el || (s_hud.spList[k].cont && s_hud.driftRace))
			hud_sp_remove(k);
	}
	if (s_hud.spShown != s_hud.spTotal) {
		s_hud.spShown = s_hud.spTotal;
		fe_printf_at(s_hud.spData, "%d", (int)s_hud.spTotal);
		fes_set_script(&g_fes, s_hud.spData, fe_hash_upper("Highlight"), true);
		fes_set_script(&g_fes, s_hud.spTitle, fe_hash_upper("Highlight"), true);
		ulog("HUD: style points total %d", (int)s_hud.spTotal);
	}
}

// ShowNiftyDriftyMessage 0x800b4530 (FEngHud's 0x800b4960): while the gauge is on, Comment_DATA
// shows the message's hash from now.
static void hud_dg_nifty(u32 hash) {
	if (!hud_on(&s_hud.dg))
		return;
	s_hud.dgMsgOn = true;
	s_hud.dgMsgAt = racescene_world_timer();
	fe_set_language_at(s_hud.dgComment, hash);
	fe_set_visible_at(s_hud.dgComment, true);
	ulog("HUD: drift message %s", qr_lang(hash));
}

// The localized "%d" format (0x4BD1D224: the next multiplier) with its first %d filled, as
// GetLocalizedString then FEngSNPrintf; any other % is left as it is.
static void hud_dg_format(char* out, size_t n, u32 hash, int v) {
	const char* f = qr_lang(hash);
	size_t o = 0;
	bool done = false;
	for (; f && *f && o + 1 < n; f++) {
		if (!done && f[0] == '%' && f[1] == 'd') {
			o += (size_t)snprintf(out + o, n - o, "%d", v);
			if (o >= n)
				o = n - 1;
			f++;
			done = true;
		} else
			out[o++] = *f;
	}
	out[o] = 0;
}

// DriftGauge::Update 0x800b41ec: SP_Trick_Point_02 hidden; UpdateDriftGauge 0x800b47bc (the slide's
// angle, GetYawAlways in degrees: 0 in reverse or going backwards, at most 90, in
// Angle_Indicator_DATA, the driftometer turned to it + 90); UpdateSlowMessage 0x800b4864
// (SlowMessage's "LosingMult" while the multiplier falls, "TooSlowToGain" while too slow to gain);
// UpdateBonusZone 0x800b4904 (the DRIFT points 0xffffff00, 0xffff8020 in a bonus zone); the points
// for the next multiplier in SpeedTrap_Speed_DATA ("----" and 0x7DD83946 at the top), blinking
// 0xff962020 while DRIFT has fewer (the period the points' ratio x 0.05 s, at most 0.5); the
// countdown (UpdateCountdown 0x800b4684: never set, so hidden); the message hidden after 2 s
// (UpdateDriftMessage 0x800b4734); and once DRIFT is done (state 3) its total in SP_DRIFT_TOTAL
// with "Highlight".
static void hud_dg_update(const CarSim* car) {
	const u32 nifty = drift_take_nifty();
	if (nifty)
		hud_dg_nifty(nifty);
	if (!hud_on(&s_hud.dg) || !car)
		return;
	const int now = racescene_world_timer();
	fe_set_visible_at(s_hud.dgTrick2, false);
	float ang = carsim_yaw_always(car) * 57.2958f;
	if (carsim_gear(car) == 0 || carsim_forward_speed(car) < 0.0f)
		ang = 0.0f;
	float a = fabsf(ang);
	if (90.0f < a)
		a = 90.0f;
	fe_printf_at(s_hud.dgAngle, "%d", (int)a);
	fe_set_rotation_z(s_hud.dgMeter, a + 90.0f);
	DriftHudState st;
	drift_hud_state(&st);
	const u32 losing = fe_hash_upper("LosingMult"), slow = fe_hash_upper("TooSlowToGain");
	if (st.dropping) {
		fe_set_visible_at(s_hud.dgSlow, true);
		if (!fe_script_running(s_hud.dgSlow, losing) && s_hud.dgSlow >= 0)
			fes_set_script(&g_fes, s_hud.dgSlow, losing, true);
	} else if (st.holding) {
		fe_set_visible_at(s_hud.dgSlow, true);
		if (!fe_script_running(s_hud.dgSlow, slow) && s_hud.dgSlow >= 0)
			fes_set_script(&g_fes, s_hud.dgSlow, slow, true);
	} else
		fe_set_visible_at(s_hud.dgSlow, false);
	s_hud.spDriftColor = st.bonusWheels - 1 == 0 ? 0xFFFFFF00u : 0xFFFF8020u;
	const int mp = st.multPoints;
	const int pts = (int)style_moment_points(STYLE_DRIFT);
	if (mp < 1) {
		fe_printf_at(s_hud.dgTrap, "%s", "----");
		fe_set_language_at(s_hud.dgNext, 0x7DD83946u);
		gm_set_color(s_hud.dgTrap, 0xFFFFFF00u);
	} else {
		fe_printf_at(s_hud.dgTrap, "%d", mp);
		char b[64];
		hud_dg_format(b, sizeof b, 0x4BD1D224u, drift_multiplier() + 1);
		fe_printf_at(s_hud.dgNext, "%s", b);
		bool keep = false;
		if (pts < mp) {
			float per = 0.5f;  // DAT_8027353c
			if (0 < pts) {
				per = (float)mp / (float)pts * 0.05f;  // +0xbc
				if (0.5f < per)
					per = 0.5f;
			}
			if ((float)(now - s_hud.dgBlinkAt) * 0.00025f <= per)
				keep = true;
			else {
				s_hud.dgBlink = !s_hud.dgBlink;
				s_hud.dgBlinkAt = now;
				if (s_hud.dgBlink) {
					gm_set_color(s_hud.dgTrap, 0xFF962020u);
					keep = true;
				}
			}
		}
		if (!keep)
			gm_set_color(s_hud.dgTrap, 0xFFFFFF00u);
	}
	if (s_hud.dgCountSecs <= 0.0f)
		fe_set_visible_at(s_hud.dgCount, false);
	else {
		const float left = s_hud.dgCountSecs - (float)(now - s_hud.dgCountAt) * 0.00025f;
		if (0.0f <= left)
			fe_printf_at(s_hud.dgCount, "%1.1f", (double)left);
		else {
			s_hud.dgCountSecs = 0.0f;
			fe_set_visible_at(s_hud.dgCount, false);
		}
	}
	if (!s_hud.dgMsgOn || 2.0f < (float)(now - s_hud.dgMsgAt) * 0.00025f)
		fe_set_visible_at(s_hud.dgComment, false);
	if (s_hud.driftRace && style_moment_state(STYLE_DRIFT) == 3) {
		fe_printf_at(s_hud.dgTotal, "%d", (int)style_moment_total(STYLE_DRIFT));
		if (s_hud.dgTotal >= 0)
			fes_set_script(&g_fes, s_hud.dgTotal, fe_hash_upper("Highlight"), true);
		if (s_hud.dgTotalTitle >= 0)
			fes_set_script(&g_fes, s_hud.dgTotalTitle, fe_hash_upper("Highlight"), true);
	}
}

// Player::UpdateHud 0x8002f2d8, then the package's scripts.
static void hud_update(void) {
	if (!s_hud.open)
		return;
	const int was = g_layer;
	g_layer = HUD_LAYER;
	u32 hi, lo;
	hud_features(&hi, &lo);
	if (hi != s_hud.playerHi || lo != s_hud.playerLo) {
		hud_track_map_features(s_hud.playerLo, lo);
		hud_set_features(hi, lo);
		s_hud.playerHi = hi;
		s_hud.playerLo = lo;
		ulog("HUD: features hi 0x%08lX lo 0x%08lX", (unsigned long)hi, (unsigned long)lo);
	}
	const Race* r = racescene_race();
	const RacingCar* rc = hud_racing_car(r);
	if (s_hud.drag)
		hud_dragtach_update(racescene_player_sim(), r);
	else
		hud_tach_update(racescene_player_sim());
	hud_temp_update(racescene_player_sim());
	hud_turbo_update();
	hud_nos_update();
	// DriftManager::Update's FEngHud::SetMultiplier 0x800b4940 (each frame of a drift race).
	if (s_hud.driftRace)
		hud_dg_set_mult(drift_multiplier());
	hud_dg_update(racescene_player_sim());
	if (r) {
		hud_pos_update(r, rc);
		hud_lap_update(r, rc);
		hud_lb_update(r, rc);
		hud_split_update(r, rc);
	hud_sp_update();
	}
	hud_over_update(rc);
	hud_wrong_update();
	if (r)
		hud_cd_update(r);
	fe_tick();
	g_layer = was;
}

// The package over the race on the top screen (the frame's top target bound), as gm_draw does.
static void hud_draw(void) {
	if (!s_hud.open)
		return;
	const int was = g_layer;
	g_layer = HUD_LAYER;
	C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
	const float scale = g_canvasScale, left = g_canvasLeft, top = g_canvasTop;
	g_canvasScale = TOP_H / CANVAS_H;
	g_canvasLeft = (TOP_W - CANVAS_W * g_canvasScale) * 0.5f;
	g_canvasTop = 0.0f;
	g_hudPass = 0;  // PORT: the top screen's objects (hud_place_objects)
	draw_screen();
	g_hudPass = -1;
	g_canvasScale = scale;
	g_canvasLeft = left;
	g_canvasTop = top;
	g_layer = was;
}

// PORT (the user, 2026-11-23): the race bottom screen. Over the front end's GRITTY_GRAF_BG (as
// the menus have it), along the top: with style points (CunningStuntSpread, lo 0x20000) the lap
// block at its retail place at half size (top-left) and the style points beside it (top-right);
// without them, the lap block across the whole width -- its backings stretched to it, its text
// bigger and centred. The track map fills the rest, the whole width. Only the package's own art.
// Bottom-screen pixels.
#define HUD_PAD     4.0f
#define HUD_LAP_MAX 1.0f   // the widened lap block's most scale (the canvas at 1:1)
#define HUD_LAP_H   64.0f  // and its most height

// The box of part g's shown objects at the current transform, or false.
static bool hud_group_box(int g, float b[4]) {
	bool any = false;
	for (int i = 0; i < g_screen->widgetCount && i < FNG_MAX_WIDGETS; i++) {
		if (s_hudGroup[i] != g || g_placed[i].hidden || !widget_color(i))
			continue;
		const FngWidget* w = &g_screen->widgets[i];
		float r[4];
		bool ok;
		if (w->type == FNG_TYPE_STRING)
			ok = text_rect(i, r);
		else if (w->type == FNG_TYPE_IMAGE && w->hasSize)
			ok = ps_rect(i, 0.0f, 0.0f, r);
		else
			continue;
		if (!ok)
			continue;
		if (!any) {
			memcpy(b, r, sizeof r);
			any = true;
		} else {
			b[0] = fminf(b[0], r[0]);
			b[1] = fminf(b[1], r[1]);
			b[2] = fmaxf(b[2], r[2]);
			b[3] = fmaxf(b[3], r[3]);
		}
	}
	return any;
}

static void hud_set_canvas(float scale, float stretch, float left, float top) {
	g_canvasScale = scale;
	g_canvasStretchX = stretch;
	g_canvasLeft = left;
	g_canvasTop = top;
}

static void hud_draw_group(int g) {
	g_hudGroup = g;
	draw_screen();
	g_hudGroup = 0;
}

// The lap block (and the style points) along the top; returns the band's bottom edge.
static float hud_draw_band(void) {
	const bool style = (s_hud.lo & 0x20000) != 0;
	const float half = BOT_H / CANVAS_H;
	hud_set_canvas(1.0f, 1.0f, 0.0f, 0.0f);
	layout_screen();
	float back[4], text[4], sp[4];
	const bool hasBack = hud_group_box(1, back), hasText = hud_group_box(2, text);
	const bool hasSp = style && hud_group_box(3, sp);
	if (!hasBack && !hasText)
		return 0.0f;
	if (!hasBack)
		memcpy(back, text, sizeof back);
	if (!hasText)
		memcpy(text, back, sizeof text);
	if (style) {
		// Retail's places at half size; the style points' top-right corner put at the band's.
		const float left = (BOT_W - CANVAS_W * half) * 0.5f;
		hud_set_canvas(half, 1.0f, left, 0.0f);
		hud_draw_group(1);
		hud_draw_group(2);
		float bottom = fmaxf(back[3], text[3]) * half;
		if (hasSp) {
			const float top = HUD_PAD - sp[1] * half, l = BOT_W - HUD_PAD - sp[2] * half;
			hud_set_canvas(half, 1.0f, l, top);
			hud_draw_group(3);
			bottom = fmaxf(bottom, (sp[3] - sp[1]) * half + HUD_PAD);
		}
		return bottom;
	}
	// No style points: as wide as the screen. One scale k for the height (and the text); the
	// backings' x widened on top of it to the screen's width; the text centred on it.
	const float y0 = fminf(back[1], text[1]);
	const float bh = fmaxf(back[3], text[3]) - y0;
	s_hudTextW = fmaxf(s_hudTextW, text[2] - text[0]);
	float k = fminf(HUD_LAP_MAX, HUD_LAP_H / fmaxf(bh, 1.0f));
	k = fminf(k, (BOT_W - 4.0f * HUD_PAD) / fmaxf(s_hudTextW, 1.0f));
	const float top = HUD_PAD - y0 * k;
	const float stretch = (BOT_W - 2.0f * HUD_PAD) / fmaxf((back[2] - back[0]) * k, 1.0f);
	hud_set_canvas(k, stretch, HUD_PAD - back[0] * k * stretch, top);
	hud_draw_group(1);
	const float tc = text[0] + s_hudTextW * 0.5f;
	hud_set_canvas(k, 1.0f, BOT_W * 0.5f - tc * k, top);
	hud_draw_group(2);
	return HUD_PAD + bh * k;
}

// PORT: the HUD's bottom-screen half (the bottom target bound): the background, the band, then
// RenderTrackMap (after FEngRender, eDisplayFrame, as retail) in the rest of the screen: its
// placeholder's height fitted to the room, its view widened to the room's width
// (trackmap_set_wide: more of the map either side, not stretched), centred. PORT (the user,
// 2026-11-24): with no map there (the drag strips have none), the UG1 logo in that room instead.
static void hud_draw_bottom(void) {
	if (!s_hud.open)
		return;
	const int was = g_layer;
	g_layer = HUD_LAYER;
	C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
	draw_menu_bg();
	const float scale = g_canvasScale, left = g_canvasLeft, top = g_canvasTop;
	g_hudPass = 1;
	const float y0 = hud_draw_band() + HUD_PAD;
	g_hudPass = -1;
	hud_set_canvas(scale, 1.0f, left, top);
	float box[4];
	if (trackmap_exists() && trackmap_box(box) && box[2] > box[0] && box[3] > box[1] && BOT_H - HUD_PAD - y0 > 16.0f) {
		const float x0 = HUD_PAD, x1 = BOT_W - HUD_PAD, y1 = BOT_H - HUD_PAD;
		const float s = (y1 - y0) / (box[3] - box[1]);
		const float wide = fmaxf(1.0f, (x1 - x0) / s / (box[2] - box[0]));
		const float ml = (x0 + x1) * 0.5f - (box[0] + box[2]) * 0.5f * s;
		const float mt = (y0 + y1) * 0.5f - (box[1] + box[3]) * 0.5f * s;
		C2D_Flush();
		trackmap_set_wide(wide);
		trackmap_render(s, ml, mt, BOT_W);
		trackmap_set_wide(1.0f);
		model3d_end();
		C2D_Prepare();
	} else {
		draw_logo_bottom_in(y0, BOT_H - HUD_PAD);
	}
	g_layer = was;
}

// ---- The loading screen (#95) ------------------------------------------------------------------
// LoadingScreen (Speed.elf 0x800ec0a0..0x800ecac8) and the game tips (GameTipInfo 0x800edb9c..
// 0x800ee160). The PC pushes PC_Loading.fng wherever the GameCube pushes Loading.fng
// (LoadGlobalChunks Speed.exe 0x448650, BeginGameFlowLoadingFrontEnd 0x448b77,
// BeginGameFlowLoadingTrackCommon 0x4492c5, BeginGameFlowUnloadingTrackSpecific 0x449a10,
// RCStateLoadingCallback 0x422eb0), and its screen table (0x6f9e74) gives PC_Loading.fng the
// LoadingScreen (CreateLoadingScreen 0x4dd230, ctor 0x4dd290, DisplayGameTip 0x4ddfa0).
// PC_Loading.fng has no ControllerConfigBG, LoadingText, LoadingBlinker, DragBlurb_LOADING,
// LoadingControllerImage or CButton_*: the FEngFindObject calls on them find nothing, as on the
// PC. What it shows is its own art (PC_load, the loading bar, animated by its scripts) and the
// game tip (Game_Tips: GAME_TIP_IMAGE, DragBlurb_A / _B).
// PORT: drawn as the HUD is (the 640x480 canvas at half size), the package on the top screen and
// its Game_Tips group on the bottom one, where the tip can be read. The load itself is not on a
// thread here: between the load's steps the port draws one frame of it (ld_frame), and the race's
// own loading state (RaceCoordinator's, while the track streams in) draws it every frame.

// GameTipInfo (0x24 bytes): GameTipInfoTable 0x802bc810 (Speed.exe 0x6fa290: the same 22).
typedef struct {
	const char* name;  // +0
	int tip;           // +4 eGameTips
	u32 texture;       // +8 the tip's picture (GLOBAL/DYNTEX.BIN); 0: the controller picture
	u32 text1, text2;  // +0xc / +0x10 DragBlurb_A's and DragBlurb_B's language hashes
	int priority;      // +0x14
	int maxShows;      // +0x18 (0: no limit)
	int shown;         // +0x1c
	bool enabled;      // +0x20
} GameTipInfo;

#define NUM_GAME_TIPS 22
static GameTipInfo s_gameTips[NUM_GAME_TIPS] = {
	{ "eGAME_TIP_NONE", 0, 0, 0, 0, 0, 0, 0, false },
	{ "eGAME_TIP_RANKINGS", 11, 0x76DEB8D4u, 0x76DEB8D4u, 0, 2, 0, 0, false },
	{ "eGAME_TIP_REPUTATION", 14, 0x6E708C62u, 0xCCC53962u, 0xCCC53963u, 2, 0, 0, false },
	{ "eGAME_TIP_VINYL", 15, 0x0EFDF5E9u, 0x0EFDF5E9u, 0, 2, 0, 0, false },
	{ "eGAME_TIP_PARTS_PAINT", 16, 0x17091E9Cu, 0x17091E9Cu, 0, 2, 0, 0, false },
	{ "eGAME_TIP_CUSTOM_HUD", 17, 0xFEFF161Au, 0xE699BCF2u, 0, 2, 0, 0, false },
	{ "eGAME_TIP_STABILITY", 18, 0xD89DE7ECu, 0x52607DCCu, 0, 2, 0, 0, false },
	{ "eGAME_TIP_CUSTOMIZE", 19, 0x8ADD839Au, 0x8ADD839Au, 0, 2, 0, 0, false },
	{ "eGAME_TIP_CONTROLLER", 1, 0, 0, 0, 2, 0, 0, false },
	{ "eGAME_TIP_UNLOCKS", 21, 0x84D8D976u, 0xAE71E1C1u, 0xAE71E1C2u, 2, 0, 0, false },
	{ "eGAME_TIP_TRADE_IN", 12, 0x4D2CC6BDu, 0x4D2CC6BDu, 0, 8, 0, 0, false },
	{ "eGAME_TIP_NEW_MODES", 20, 0x15879258u, 0x15879258u, 0, 9, 0, 0, false },
	{ "eGAME_TIP_DRIFT", 3, 0xFD2DC084u, 0x71548510u, 0, 9, 0, 0, false },
	{ "eGAME_TIP_DRAG", 4, 0x15852115u, 0x8C0D7BB5u, 0, 9, 0, 0, false },
	{ "eGAME_TIP_DDAY", 2, 0, 0x0DC41F98u, 0, 10, 1, 0, false },
	{ "eGAME_TIP_SAM_TRIAL", 5, 0xA9A879B3u, 0xA9A879B3u, 0, 10, 0, 0, false },
	{ "eGAME_TIP_JUNK_TRIAL", 6, 0xD698800Au, 0xD698800Au, 0, 10, 0, 0, false },
	{ "eGAME_TIP_KNOCKOUT", 7, 0xEB8C7FE5u, 0x00AC19A5u, 0x00AC19A6u, 10, 0, 0, false },
	{ "eGAME_TIP_TOURNAMENT", 9, 0x22EF9817u, 0x80E29CC4u, 0x80E29CC5u, 10, 0, 0, false },
	{ "eGAME_TIP_BUY_CAR", 10, 0xDF8E76DCu, 0xFD07AA5Cu, 0xFD07AA5Du, 10, 1, 0, false },
	{ "eGAME_TIP_UNIQUES", 13, 0x84A3F481u, 0x3D732541u, 0x3D732542u, 10, 0, 0, false },
	{ "eGAME_TIP_NITROUS", 8, 0x5EEA028Bu, 0xF22344FBu, 0xF22344FCu, 11, 8, 0, false },
};

// ClearAllGameTips 0x800edc54.
static void gametips_clear(void) {
	for (int i = 0; i < NUM_GAME_TIPS; i++)
		s_gameTips[i].enabled = false;
}

// FindGameTip 0x800edc1c: the entry whose eGameTips is `tip`.
static GameTipInfo* gametip_find(int tip) {
	for (int i = 0; i < NUM_GAME_TIPS; i++)
		if (s_gameTips[i].tip == tip)
			return &s_gameTips[i];
	return NULL;
}

// EnableGameTip 0x800edc7c.
static void gametip_enable(int tip) {
	GameTipInfo* t = gametip_find(tip);
	if (t)
		t->enabled = true;
}

// GameTipInfo::CalculateScore 0x800edbac (Speed.exe inlines it in 0x4df710): an enabled tip not
// shown its most times scores priority << 8 | (255 - times shown), others 0.
static float gametip_score(const GameTipInfo* t) {
	if (!t->enabled || (t->maxShows != 0 && t->shown >= t->maxShows))
		return 0.0f;
	return (float)(t->priority << 8 | (0xFF - t->shown));
}

// GetGameTipToShow 0x800ee160 (CalculateGameTipToDisplay 0x800edcac; Speed.exe 0x4df710): the
// best score above 0, the first of equal ones, and its count goes up (mod 255). NULL: none.
static GameTipInfo* gametip_to_show(void) {
	GameTipInfo* best = NULL;
	float bestScore = 0.0f;
	for (int i = 0; i < NUM_GAME_TIPS; i++) {
		const float s = gametip_score(&s_gameTips[i]);
		if (s > bestScore) {
			best = &s_gameTips[i];
			bestScore = s;
		}
	}
	if (best)
		best->shown = (best->shown + 1) % 0xFF;
	return best;
}

// GameTipHasUpgradedNitrous(1) 0x800edd80: the current car's nitrous level (PhysicsUpgrade path 4
// of its FECarConfig's spec, +0x2e0) above the highest seen (r13 - 0x7324) -- once per new level.
// IsCarCustomizable is true for every FEPlayerCarDB config (see qrc_draw_edit_icons).
static int s_tipNitrousSeen;
static bool gametip_has_upgraded_nitrous(const u8* cfg) {
	if (!cfg)
		return false;
	const int level = (int)rd32le(cfg + 0x2e0 + 4 * 4);
	if (s_tipNitrousSeen < level) {
		s_tipNitrousSeen = level;
		return true;
	}
	return false;
}

// EnableQuickRaceGameTips 0x800ede38 (RaceStarter::StartRace 0x800c46c4, the race type).
static void gametips_enable_quick_race(int raceType, const u8* cfg) {
	gametips_clear();
	if (raceType == QR_DRIFT) {
		gametip_enable(3);
		gametip_enable(0x14);
	}
	if (raceType == QR_DRAG) {
		gametip_enable(4);
		gametip_enable(0x14);
	}
	if (raceType == QR_LAPKO)
		gametip_enable(7);
	if (gametip_has_upgraded_nitrous(cfg))
		gametip_enable(8);
	if (raceType == QR_TOURNAMENT)
		gametip_enable(9);
	for (int t = 0xe; t <= 0x12; t++)
		gametip_enable(t);
}

// EnablePostRaceGameTips 0x800ee058 (the pause menu's Restart 0x800a5bd8; the post-race screens'
// UserHasChosenToCommitResults 0x800a751c). Not yet: its career branch (DAT_8033c38c == 1: an
// event won, a reward car), which a Quick Race never takes.
static void gametips_enable_post_race(void) {
	gametips_clear();
	for (int t = 0xe; t <= 0x12; t++)
		gametip_enable(t);
}

static struct {
	bool up;                 // the package is pushed (FEngIsPackagePushed)
	const GameTipInfo* tip;  // LoadingScreen +0x40
	u32 texture;             // +0x44 (PC +0x48): the tip's picture
	int gameTips;            // Game_Tips
} s_ld;

// HideLoadingTips 0x800ec45c (Speed.exe 0x4dd880): HideControllerConfig 0x800ec5f8 (none of its
// objects are in PC_Loading.fng; the texture handle +0x44 = 0), then Game_Tips invisible.
static void ld_hide_tips(void) {
	s_ld.texture = 0;
	fe_set_visible_at(s_ld.gameTips, false);
}

// ShowLoadingTip 0x800ec3f4, run by the texture's FinishLoadingControllerTextureCallback
// (0x800ec6ec; Speed.exe 0x4ddf60). PORT: DYNTEX.BIN, the tips' pack, stays loaded, so the picture
// is there at once.
static void ld_show_tip(void) {
	if (!s_ld.tip)
		return;
	if (s_ld.tip->texture == 0) {
		// NeedToSeeController: SetupControllerConfig 0x800ec2fc and ShowControllerConfig 0x800ec49c,
		// whose objects (LoadingControllerImage, CButton_*) PC_Loading.fng does not have.
		ulog("LoadingScreen: the controller picture's objects are not in PC_Loading.fng (as on the PC)");
		return;
	}
	fe_set_visible_at(s_ld.gameTips, true);
}

// LoadingScreen::DisplayGameTip 0x800ec738 as the PC's 0x4ddfa0 (whose drag tip text is
// 0x70C47A47 where the GameCube's is 0x5E7DE10D).
static void ld_display_game_tip(const GameTipInfo* t) {
	ld_hide_tips();
	if (!t)
		return;
	if (t->texture == 0) {
		// PrepToShowControllerConfig 0x800ec8c0 (PC 0x4de0e0): LOADING_CONTROLLER_PC on
		// Loading.fng's LoadingControllerImage, which is not pushed on the PC.
		ulog("LoadingScreen: tip %s needs the controller picture -- PC_Loading.fng has none", t->name);
	} else {
		s_ld.texture = t->texture;
		const int img = fe_find_object(0xA681F007u);  // GAME_TIP_IMAGE
		if (img >= 0)
			g_texSet[img] = t->texture;
		if (!find_image(t->texture).tex)
			ulog("LoadingScreen: tip %s's picture 0x%08lX is not in the loaded packs", t->name,
			     (unsigned long)t->texture);
	}
	fe_set_visible_at(fe_find_object(0xBE813131u), false);  // DragBlurb_LOADING (not in the PC's)
	if (t->texture == 0) {
		const int o = fe_find_object(0xBE813131u);
		fe_set_visible_at(o, true);
		fe_set_language_at(o, t->text1);
	} else {
		const int a = fe_find_object(0x30E5F8D4u), b = fe_find_object(0x30E5F8D5u);  // DragBlurb_A / _B
		fe_set_visible_at(b, true);
		fe_set_visible_at(a, true);
		u32 text = t->text1, text2 = t->text2;
		if (t->tip == 4) {  // eGAME_TIP_DRAG
			text = 0x70C47A47u;
			text2 = 0;
		}
		fe_set_language_at(a, text);
		if (text2 == 0)
			fe_printf_at(b, "%s", "");
		else
			fe_set_language_at(b, text2);
	}
	ld_show_tip();
}

// PORT diagnostic: a stretch of a load with no frame over 400 ms is logged, with the main.c line
// of the last step-frame before it and what ended it, so the next long CPU step can be pumped.
static u64 s_ldLastFrame;
static int s_ldLastLine;

// FEngStartInteraction("PC_Loading.fng") -> CreateLoadingScreen 0x800ec0cc -> LoadingScreen's
// ctor 0x800ec0f4 (Speed.exe 0x4dd290), in GameFlowState `state` (TheGameFlowManager).
static bool ld_open(int state) {
	if (s_ld.up)
		return true;
	const int was = g_layer;
	g_layer = LD_LAYER;
	memset(&s_ld, 0, sizeof s_ld);
	if (!load_screen("PC_Loading.fng")) {
		g_layer = was;
		return false;
	}
	s_ld.up = true;
	// PORT (user, 2026-11-23): the music stops on every loading screen; ld_close starts the next
	// EA Trax song (femusic_update has taken the stopped one off the playlist once it played).
	femusic_stop();
	chy_close();
	// The game flow's side for the next song (StartStream: DAT_803067ec == 3, the front end, plays
	// the front end's playlist; the race's states the race's).
	femusic_set_in_game(state == GFS_LOADING_TRACK_COMMON || state == GFS_LOADING_TRACK_SPECIFIC ||
	                    state == GFS_RACING);
	ulog("LoadingScreen: music stopped");
	g_retailVis = true;  // FEngSetVisible / FEngSetInvisible reach a group's children
	s_ld.gameTips = fe_find_object(0x164E7598u);  // Game_Tips
	memset(s_ldBottom, 0, sizeof s_ldBottom);
	s_ldBoth = -1;
	if (s_ld.gameTips >= 0) {
		s_ldBottom[s_ld.gameTips] = true;
		for (int i = 0; i < g_screen->widgetCount && i < FNG_MAX_WIDGETS; i++)
			for (int p = g_screen->widgets[i].parentIndex, d = 0; p >= 0 && d < 16;
			     p = g_screen->widgets[p].parentIndex, d++)
				if (p == s_ld.gameTips) {
					s_ldBottom[i] = true;
					break;
				}
	}
	fe_set_visible_at(fe_find_object(0x8CB1DA82u), false);  // ControllerConfigBG (not in the PC's)
	bool shown = false;
	switch (state) {
	case GFS_LOADING_FRONTEND:
	case GFS_UNLOADING_TRACK_SPECIFIC:
	case GFS_UNLOADING_TRACK_COMMON:
		// The GameCube shows 0xD62A60EB and 0x98BEBD28; neither package has them.
		shown = true;
		break;
	case GFS_UNLOADING_FRONTEND:
	case GFS_LOADING_TRACK_COMMON:
	case GFS_LOADING_TRACK_SPECIFIC:
		shown = true;
		s_ld.tip = gametip_to_show();
		break;
	case GFS_RACING:
		shown = true;
		break;
	default:
		break;
	}
	ld_display_game_tip(s_ld.tip);
	// With no tip the bottom stays black under the logo (the user, 2026-11-23).
	if (s_ld.tip)
		s_ldBoth = fe_find_object(fe_hash_upper("PC_load"));
	// LoadingText, ControllerConfigBG, 0x02716E8A, LoadingBlinker, LoadingBack.
	static const u32 k_shown[5] = { 0xA96C3902u, 0x8CB1DA82u, 0x02716E8Au, 0x06D91704u, 0xA962466Eu };
	for (int k = 0; k < 5; k++)
		fe_set_visible_at(fe_find_object(k_shown[k]), shown);
	ulog("LoadingScreen: PC_Loading.fng up (game flow state %d), tip %s, PC_load on both screens %s", state,
	     s_ld.tip ? s_ld.tip->name : "none", s_ldBoth >= 0 ? "yes" : "no");
	g_layer = was;
	// PORT: retail loads on a thread of its own and draws the screen every frame over it, so its
	// bar's looping INIT script never stops. The port loads on the main thread, so its frames are
	// pumped from inside the load (loadpump.h, from NFSU2-3DS).
	loadpump_take_stats(NULL, NULL, NULL);
	loadpump_arm(ld_pump_tick, NULL);
	s_ldLastFrame = 0;
	s_ldLastLine = 0;
	return true;
}

// FEngStopInteraction / FEngPopPackage("PC_Loading.fng"): RCStateLoadingCallback's message 2
// (0x800216fc; Speed.exe 0x422eb0), EndGameFlowLoadingFrontEnd 0x80049418.
// (RCStateLoadingCallback's TellLoadingScreenLoadingIsDone 0x800ecac8 sets the screen's +0x3c,
// which nothing reads -- IsLoadingScreenReadyToGo 0x800ecac0 is always 1 -- and the PC's
// 0x4de130 looks for Loading.fng, which it never pushes: not ported.)
static void ld_close(void) {
	if (!s_ld.up)
		return;
	const int was = g_layer;
	g_layer = LD_LAYER;
	free(g_screen);
	g_screen = NULL;
	g_layer = was;
	s_ld.up = false;
	{
		const Race* r = femusic_in_game() ? racescene_race() : NULL;
		femusic_set_no_race_music(r && (r->params.drift || r->params.drag));
	}
	femusic_start();
	int frames;
	u32 longest, drawMs;
	loadpump_take_stats(&frames, &longest, &drawMs);  // before loadpump_arm, which zeroes them
	loadpump_arm(NULL, NULL);
	ulog("LoadingScreen: PC_Loading.fng down (%d frames, longest gap %lu ms, %lu ms drawing)",
	     frames, (unsigned long)longest, (unsigned long)drawMs);
}

// The package's scripts (LoadingScreen::NotificationMessage 0x800ecab4 does nothing).
static void ld_tick(void) {
	if (!s_ld.up)
		return;
	const int was = g_layer;
	g_layer = LD_LAYER;
	fe_tick();
	u32 m;
	int from;
	while (fes_pop_game_message(&g_fes, &m, &from)) {
	}
	g_layer = was;
}

// PORT (the user, 2026-11-23: the background behind the tip, without the logo): PC_load's lower
// part, below the logo baked into PC_load.tga (on the top screen the logo and the bar reach about
// v 0.35), filling the bottom screen: v 0.37..0.79 and the centred u span of the screen's aspect.
static void ld_draw_bottom_bg(void) {
	if (s_ldBoth < 0)
		return;
	const FngWidget* w = &g_screen->widgets[s_ldBoth];
	if (w->type != FNG_TYPE_IMAGE || !w->hasResourceRef)
		return;
	C2D_Image img = find_image(g_texSet[s_ldBoth] ? g_texSet[s_ldBoth] : w->resourceHash);
	if (!img.tex)
		return;
	const float v0 = 0.37f, v1 = 0.79f;  // the picture ends about v 0.8 (run 77)
	const float uSpan = (v1 - v0) * ((float)BOT_W / BOT_H) * img.subtex->height / img.subtex->width;
	const float u0 = 0.5f - uSpan * 0.5f, u1 = 0.5f + uSpan * 0.5f;
	const Tex3DS_SubTexture* s = img.subtex;
	Tex3DS_SubTexture sub = *s;
	sub.left = s->left + (s->right - s->left) * u0;
	sub.right = s->left + (s->right - s->left) * u1;
	sub.top = s->top + (s->bottom - s->top) * v0;
	sub.bottom = s->top + (s->bottom - s->top) * v1;
	sub.width = (u16)(s->width * (u1 - u0) + 0.5f);
	sub.height = (u16)(s->height * (v1 - v0) + 0.5f);
	if (!sub.width || !sub.height)
		return;
	C2D_Image crop = { img.tex, &sub };
	C2D_ImageTint tint;
	C2D_PlainImageTint(&tint, widget_color(s_ldBoth), 1.0f);
	C2D_SetTintMode(C2D_TintMult);
	C2D_DrawImageAt(crop, 0.0f, 0.0f, 0.5f, &tint, (float)BOT_W / sub.width, (float)BOT_H / sub.height);
}

// One screen's part (`pass` 0 the top's, 1 the bottom's: Game_Tips), the target bound.
static void ld_draw(int pass) {
	if (!s_ld.up)
		return;
	const int was = g_layer;
	g_layer = LD_LAYER;
	C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
	const float scale = g_canvasScale, left = g_canvasLeft, top = g_canvasTop;
	g_canvasScale = TOP_H / CANVAS_H;
	g_canvasLeft = ((pass ? BOT_W : TOP_W) - CANVAS_W * g_canvasScale) * 0.5f;
	g_canvasTop = 0.0f;
	const int hudWas = g_hudPass;
	g_hudPass = pass;
	if (pass == 1)
		ld_draw_bottom_bg();
	draw_screen();
	g_hudPass = hudWas;
	// PORT (the user, 2026-11-14: "Need underground logo on bottom screen on loading screens
	// too"): with no game tip on the bottom screen, the boot screens' UG1 logo.
	if (pass == 1 && !s_ld.tip)
		draw_logo_bottom();
	g_canvasScale = scale;
	g_canvasLeft = left;
	g_canvasTop = top;
	g_layer = was;
}

// PORT: a frame of the loading screen alone, between two of the load's steps or pumped from
// inside one (loadpump.h). C3D_FrameBegin refuses inside a frame (a read from inside the race's
// draw) and, with NONBLOCK, while the GPU is still on the last one: then nothing is drawn.
static void ld_frame_flags(u8 flags, int line) {
	if (!s_ld.up || app_closing())  // closing: no GPU (app_closing)
		return;
	const u64 k0 = svcGetSystemTick();
	ld_tick();
	if (!C3D_FrameBegin(flags))
		return;
	if (s_ldLastFrame) {
		const u32 ms = (u32)((k0 - s_ldLastFrame) / (SYSCLOCK_ARM11 / 1000));
		if (ms > 400) {
			if (line)
				ulog("LoadingScreen: %lu ms without a frame, after main.c:%d, until main.c:%d",
				     (unsigned long)ms, s_ldLastLine, line);
			else
				ulog("LoadingScreen: %lu ms without a frame, after main.c:%d, until a pumped one",
				     (unsigned long)ms, s_ldLastLine);
		}
	}
	if (line)
		s_ldLastLine = line;
	C2D_TargetClear(s_topTarget, C2D_Color32(0, 0, 0, 255));
	C2D_TargetClear(s_botTarget, C2D_Color32(0, 0, 0, 255));
	C2D_Prepare();
	C2D_SceneBegin(s_topTarget);
	ld_draw(0);
	C2D_SceneBegin(s_botTarget);
	ld_draw(1);
	C3D_FrameEnd(0);
	gpuwatch_mark_queue();
	gpuwatch_frame();
	gpuwatch_stage("loading screen (a load under way)");
	modfs_report(mlog);
	s_ldLastFrame = svcGetSystemTick();  // a gap is the time the screen shows no new image
	loadpump_mark(s_ldLastFrame - k0);
}

static void ld_frame_at(int line) {
	sound_tick();
	ld_frame_flags(C3D_FRAME_SYNCDRAW, line);
}

// The pumped frame: without SYNCDRAW, as NFSU2-3DS found its vblank wait cost each pumped frame
// ~15 ms; the pump's LOADPUMP_MS spacing already keeps two swaps out of one vblank.
static void ld_pump_tick(void* ud) {
	(void)ud;
	ld_frame_flags(C3D_FRAME_NONBLOCK, 0);
}

// What a race ended with.
enum { QR_RACE_FAILED, QR_RACE_LEFT, QR_RACE_RESTART, QR_RACE_RESTART_EVENT, QR_RACE_NEXT_RACE };

// PORT (as NFSU2-3DS's worldEnter / worldExit and NFSHP2-3DS's UnloadFrontEnd): the linear heap
// (textures, vertices, the audio's buffers) is freed at every race load and unload, each step
// logged with what it gave back. Run 90: with the front end kept under the race the heap ran out
// mid-lap ("no linear memory"): the world vanished, the audio cracked, the garage car glitched.
static u32 s_linLast;
static void lin_step(const char* what) {
	const u32 f = (u32)linearSpaceFree();
	ulog("memory: %s -- linear %lu KB free (%+ld KB), heap %lu KB free", what, (unsigned long)(f >> 10),
	     s_linLast ? ((long)f - (long)s_linLast) / 1024 : 0L, (unsigned long)(heap_malloc_free() >> 10));
	s_linLast = f;
}

static bool s_feReleased;  // the front end's world is down (a race is loaded or loading)

// GameFlowManager::UnloadFrontend's share: the menus' textures (the screen cache and the parked
// pool, off while racing) and the garage's MiniWorld (its road, sky, env map and car). The race's
// own screens (pause, post-race) upload what they draw again.
static void fe_release_for_race(void) {
	if (s_feReleased)
		return;
	s_linLast = 0;
	lin_step("race load: start");
	texcache_free(&g_tex);
	fontatlas_free_all();
	texcache_pool_enable(false);
	lin_step("race load: menu textures freed");
	miniworld_free();
	lin_step("race load: garage world freed");
	s_feReleased = true;
}

// BeginGameFlowUnloadingTrackCommon's share: the race's packs (INGAMEB, its textures, the track's
// TEX%dTRACK.BIN) and the race's textures in the screen cache; then the garage again (its car comes
// back through the car loader, as on any car change).
static void fe_restore_after_race(void) {
	if (!s_feReleased)
		return;
	texcache_free(&g_tex);
	fontatlas_free_all();
	if (g_packs[PK_TRACKTEX].ok)
		texpack_free(&g_packs[PK_TRACKTEX].pack);
	g_packs[PK_TRACKTEX].ok = false;
	g_trackTexNum = -1;
	if (g_packs[PK_INGAMEBTEX].ok)
		texpack_free(&g_packs[PK_INGAMEBTEX].pack);
	g_packs[PK_INGAMEBTEX].ok = false;
	if (g_packs[PK_INGAMEB].ok)
		texpack_free(&g_packs[PK_INGAMEB].pack);
	g_packs[PK_INGAMEB].ok = false;
	free(g_packs[PK_INGAMEB].buf);
	g_packs[PK_INGAMEB].buf = NULL;
	g_inGameB = NULL;
	g_inGameBLen = 0;
	lin_step("race unload: race packs and textures freed");
	texcache_pool_enable(true);
	// The garage's car again (the user, 2026-11-23: no car on the track select after the results).
	CarBuild car;
	const bool built = carloader_build_current(&car);
	miniworld_load_parked(g_gameDir, built ? &car : NULL);
	carbuild_free(&car);
	lin_step("race unload: garage world loaded");
	s_feReleased = false;
}

// The race a Quick Race loads, from RaceStarter::StartRace's end to the front end's return. The
// player's car: FECarConfig::BuildRide (cp_resolve_config, player 0: DUMMY_SKIN1 / DUMMY_WHEEL1)
// and carbuild.c, as the front end builds the garage's car. Then start_quick_race (the world,
// racescene.c) and its frames until B.
// PORT: retail unloads the front end (GameFlowManager::UnloadFrontend) and runs the race in
// GameFlowManager's race states; here the front end stays loaded under the race and the race
// returns to the track select. START pauses (MU_Pause_PC.fng, above): Leave Race returns to the
// track select, Restart loads the same race again. Not yet: the results, the post-race flow.
// The loading screen (#95) is up from the start until the race's loading state ends.
static bool g_raceNoResults;  // NeedToSeePostRaceResults 0x800abb08 false: the results are skipped
static int s_raceFinishRank;  // the player's finish rank in the last race (0: did not finish)
static int s_raceBestLap;     // and its best lap (Timer ticks; 0 none): a time trial's win

// DriftManager::BuildLeaderBoard 0x80038b44 (SetupDriftRace 0x800c45d8, StartUndergroundModeRace
// 0x800c4c30): the player, then 4 - the drivers fake drifters 100.. with no car on the track -- a
// name, a car and a skill each (the quick race's GetFourRandomCharacterNames / PickRandomCarsOf-
// SomeSort / DecideAISkillLevel, the career's OpponentDescs), the AI scale from the player's
// performance measure, TheRaceParameters +0xa8 the gates' multiplier (quick race 1.0; the career's
// EventDesc +0x13c + difficulty x 4). PORT: the opponents come from AddAIOpponentCars' code
// (opponents.c), so its bRandom draws are those of a race with three opponents.
static void drift_setup_board(const QrRaceEvent* ev, const u8* info, const u8* cfg, const u8* desc, int diff, float aiMult) {
	DriftBoardSetup b;
	memset(&b, 0, sizeof b);
	b.playerId = 0;
	b.playerName = g_userProfile.name;
	b.playerCar = ev->carName;
	u8 spec[RI_SPEC_SIZE];
	memcpy(spec, cfg + 0x2e0, RI_SPEC_SIZE);
	s8 cls = 0;
	const float perf = ri_rebuild_physics(info, spec, &cls);
	b.playerClass = cls < 0 ? 0 : cls;
	b.playerPerf = ri_perf_scaled(perf);
	b.aiMult = aiMult;
	b.difficulty = qr_difficulty_info(g_globalB, g_globalBLen);
	int n = 0;
	memset(s_driftFakes, 0, sizeof s_driftFakes);
	if (desc)
		n = career_add_ai_opponents(g_globalB, g_globalBLen, g_frontB, g_frontBLen, desc, diff, info, cfg + 0x2e0,
		                            (const CarPart* const*)ev->playerParts, s_driftFakes);
	else
		n = qr_add_ai_opponents(g_globalB, g_globalBLen, DRIFT_LB_MAX - 1, ev->aiSkill, info, cfg + 0x2e0,
		                        (const CarPart* const*)ev->playerParts, s_driftFakes);
	if (n > DRIFT_LB_MAX - 1)
		n = DRIFT_LB_MAX - 1;
	b.numFakes = n;
	for (int i = 0; i < n; i++) {
		b.fakeName[i] = s_driftFakes[i].name;
		b.fakeCar[i] = s_driftFakes[i].car;
		b.fakeSkill[i] = s_driftFakes[i].skill;
	}
	drift_build_leaderboard(&b);
	ulog("DriftManager::BuildLeaderBoard: %s (class %d, measure %.2f) and %d drifters, gates x %.2f", b.playerName,
	     b.playerClass, (double)b.playerPerf, n, (double)aiMult);
	for (int i = 0; i < n; i++)
		ulog("  drifter %d: %s in the %s, skill %d", 100 + i, b.fakeName[i] ? b.fakeName[i] : "?", b.fakeCar[i],
		     b.fakeSkill[i]);
}

// NotifyTheRaceIsOver 0x800b87ec's CommitHighScoresPostRace for the player (GetDriverNumber(0)):
// its FinishedRaceStatsEntry -- +0xbc GetRaceStylePoints(false), +0xc0 max(DriverInfo +0x730, 1)
// (the ride's reputation). AddToOdometer (FEPlayerCarDB): not yet.
static void race_commit_high_scores(const QrRaceEvent* ev, int type) {
	const RaceStats* st = racescene_stats();
	const RaceStatsEntry* e = st ? racestats_for_driver(st, 0) : NULL;
	if (!e) {
		ulog("NotifyTheRaceIsOver: no stats for the player -- high scores not committed");
		return;
	}
	const HsRaceResult r = { e->rank,     e->status, e->bestLap, e->distance, e->stylePoints, e->styleMult,
		                     e->bestLapScore, e->lapsDone };
	hs_commit_post_race(type, ev->track, ev->direction, ev->laps, &r);
}

static bool apt_take_pause_request(void);  // HOME and sleep, by main

static int qr_run_race(const QrRaceEvent* ev, const u8* cfg, bool restart) {
	s_pauseEv = ev;
	// BeginGameFlowLoadingTrackCommon 0x8004985c (Speed.exe 0x4492c5): FEngStartInteraction
	// (PC_Loading.fng). A restart: RCStateLoadingCallback's message 1 (0x800216fc; Speed.exe
	// 0x422eb0) pushes it again, the game flow then racing.
	ld_open(restart ? GFS_RACING : GFS_LOADING_TRACK_COMMON);
	ld_frame();
	fe_release_for_race();
	CarBuild car;
	memset(&car, 0, sizeof car);
	bool built = false;
	// NFSUG-3DS: the race's cars with their four LODs (CarRenderInfo::Render picks one by the
	// car's size on screen; carrender_pick_lod), back to LOD A only for the front end below.
	carbuild_set_lods(4);
	memset(s_postDriver, 0, sizeof s_postDriver);
	s_postDriver[0].name = g_userProfile.name;
	s_postDriver[0].cti = ev->carTypeInfo;
	s_postTrackInfo = ev->trackInfo;
	for (int i = 0; i < ev->numOpponents && i + 1 < RACE_MAX_CARS; i++) {
		s_postDriver[i + 1].name = ev->opponents[i].name;
		s_postDriver[i + 1].cti = ev->opponents[i].cti;
		s_postDriver[i + 1].paint = ev->opponents[i].parts[0x1e];
	}
	if (cfg) {
		char name[32];
		const CarPart* ride[CP_NUM_SLOTS];
		u32 skin = 0, wheel = 0;
		racescene_set_player_reputation(0.0f);  // the DriverInfo ctor's 0 (0x8018c55c)
		if (cp_resolve_config(g_globalB, g_globalBLen, cfg, 0, name, ride, &skin, &wheel)) {
			s_postDriver[0].paint = ride[0x1e];
			// RaceStarter::Setup* (Circuit 0x800c3054 ..): DriverInfo +0x730 =
			// CalculateRideReputationPoints(ride) 0x801b5c9c, the style multiplier.
			const float rep = ri_reputation((const CarPart* const*)ride);
			racescene_set_player_reputation(rep);
			ulog("RaceStarter: the player's ride reputation %.2f", (double)rep);
			carbuild_set_log(carbuild_log);
			const u64 t0 = osGetTime();
			built = carbuild_build(g_gameDir, name, ride, skin, wheel, g_globalB, g_globalBLen, 128, &car);
			ulog("RaceStarter: player car %s %s in %lu ms", name, built ? "built" : "not built",
			     (unsigned long)(osGetTime() - t0));
			ld_frame();
		}
	}
	if (!built)
		ulog("RaceStarter: no player car -- the race loads without one");
	// The opponents' cars (their RideInfos: opponents.c), built the same way.
	static CarBuild oppCar[OPP_MAX];
	const CarBuild* cars[1 + OPP_MAX];
	memset(cars, 0, sizeof cars);
	cars[0] = built ? &car : NULL;
	for (int i = 0; i < ev->numOpponents && i < OPP_MAX; i++) {
		const QrOpponent* o = &ev->opponents[i];
		memset(&oppCar[i], 0, sizeof oppCar[i]);
		const u64 t0 = osGetTime();
		const bool ok = carbuild_build(g_gameDir, o->car, o->parts, o->skinHash, o->wheelHash, g_globalB, g_globalBLen,
		                               128, &oppCar[i]);
		ulog("RaceStarter: %s's car %s %s in %lu ms (heap %lu KB free, linear %lu KB)", o->name, o->car,
		     ok ? "built" : "not built", (unsigned long)(osGetTime() - t0), (unsigned long)(heap_malloc_free() >> 10),
		     (unsigned long)(linearSpaceFree() >> 10));
		cars[1 + i] = ok ? &oppCar[i] : NULL;
		ld_frame();
	}
	// The traffic cars (AddTrafficCars 0x800c1ad0, opponents.c): stock parts, the first paint, no
	// composite skin, so GetUsedCarTextureInfo 0x8018c6d4 gives their skin texture as <CAR>_SKIN1
	// (from CARS/TEXTURES.BIN; their own TEXTURES.BIN is empty). The skin number
	// (TrafficTeleporter::SwitchSkin 0x801ae3e8 -> Car::SwitchSkin 0x8016e50c, RideInfo +7) feeds
	// only GetSkinInfo 0x80188b24, whose result CarRenderInfo drops (0x8016eb90, 0x80172420); the
	// PC's GetUsedCarTextureInfo (Speed.exe 0x580b00) is the same, so _SKIN2.._SKIN6 stay unused
	// here as on GC (open question: no code path found that picks them).
	static CarBuild trafCar[TRAFFIC_MAX];
	const CarBuild* traffic[TRAFFIC_MAX];
	memset(traffic, 0, sizeof traffic);
	for (int i = 0; i < ev->numTraffic && i < TRAFFIC_MAX; i++) {
		const QrTraffic* t = &ev->trafficCars[i];
		memset(&trafCar[i], 0, sizeof trafCar[i]);
		const u64 t0 = osGetTime();
		const bool ok = carbuild_build(g_gameDir, t->car, t->parts, 0, 0, g_globalB, g_globalBLen, 128, &trafCar[i]);
		ulog("RaceStarter: traffic car %d %s %s in %lu ms (heap %lu KB free, linear %lu KB)", t->number, t->car,
		     ok ? "built" : "not built", (unsigned long)(osGetTime() - t0), (unsigned long)(heap_malloc_free() >> 10),
		     (unsigned long)(linearSpaceFree() >> 10));
		traffic[i] = ok ? &trafCar[i] : NULL;
		ld_frame();
	}
	racescene_set_traffic_cars(traffic, ev->numTraffic < TRAFFIC_MAX ? ev->numTraffic : TRAFFIC_MAX);
	carbuild_set_lods(1);
	// BeginGameFlowLoadingTrackCommon 0x8004985c: INGAMEA.BUN (empty by design), then INGAMEB.LZC
	// with INGAMEB.BUN its textures (InGameTextures: the HUD's). PORT: both stay loaded after the
	// race (retail unloads them in BeginGameFlowUnloadingTrackCommon).
	if (!g_inGameB)
		load_pack_lzc(PK_INGAMEB, "INGAMEB", "GLOBAL/INGAMEB.LZC", &g_inGameB, &g_inGameBLen);
	if (!g_packs[PK_INGAMEBTEX].ok)
		load_pack_file(PK_INGAMEBTEX, "INGAMEB.BUN", "GLOBAL/INGAMEB.BUN");
	// The track's own textures (GameFlowLoadingTrackSpecificPart4 0x80049a3c: TRACKS/TEX%dTRACK.BIN):
	// the port draws only its track map from it (the world's textures come with the staged
	// sections); one track's at a time.
	if (g_trackTexNum != ev->track) {
		if (g_packs[PK_TRACKTEX].ok)
			texpack_free(&g_packs[PK_TRACKTEX].pack);
		g_packs[PK_TRACKTEX].ok = false;
		char rel[48];
		snprintf(rel, sizeof rel, "TRACKS/TEX%dTRACK.BIN", ev->track);
		load_pack_file(PK_TRACKTEX, "TEXTRACK", rel);
		g_trackTexNum = ev->track;
	}
	racescene_set_difficulty(qr_difficulty_info(g_globalB, g_globalBLen));
	racescene_debug_auto_drive(g_dbgAutoDrive != 0);  // before the car is built (its test turbo / nitrous)
	racescene_debug_motion_blur(g_dbgMotionBlur != 0);
	racescene_debug_light_streaks(g_dbgLightStreaks != 0);
	racescene_debug_world_env_map(g_dbgWorldEnvMap != 0);
	for (int i = 0; i < g_dbgGfxN; i++) {
		char key[24];
		snprintf(key, sizeof key, "%s", g_dbgGfx[i]);
		char* c = strchr(key, ':');
		if (!c)
			continue;
		*c = 0;
		if (!display_set_key(key, atoi(c + 1)))
			ulog("DebugGfx: no setting %s", key);
	}
	racescene_debug_nis(g_dbgNis);
	ld_frame();
	racescene_set_intro_nis(!restart);  // InitForRace: the PreRace state on a fresh race
	racescene_set_jump_cam(g_dbgJumpCam >= 0 ? g_dbgJumpCam : g_optJumpCam);  // ScrollJumpCamera 0x800cc84c: TheRaceParameters +0x122
	const bool loaded = start_quick_race(g_gameDir, ev, cars);
	carbuild_free(&car);
	for (int i = 0; i < ev->numOpponents && i < OPP_MAX; i++)
		carbuild_free(&oppCar[i]);
	for (int i = 0; i < ev->numTraffic && i < TRAFFIC_MAX; i++)
		carbuild_free(&trafCar[i]);
	if (!loaded) {
		fe_restore_after_race();
		ld_close();
		return QR_RACE_FAILED;
	}
	ulog("RaceStarter: race running (START pauses)");
	// NotifyStartNewRace 0x800b89cc: CommitHighScoresPreRace, but not for the career's event 0
	// (g_raceNoResults: FEDatabase mode 1 with GetEventNumber 0).
	const int hsType = hs_race_type(ti_flags(ev->trackInfo));
	if (!g_raceNoResults)
		hs_commit_pre_race(hsType, false);
	racescene_debug_finish_after((float)g_dbgFinishRace);
	racescene_debug_auto_drive(g_dbgAutoDrive != 0);
	racescene_debug_countdown_step(g_dbgCountdownStep);
	if (!hud_open())
		ulog("HUD: no HUD_SingleRace.fng -- the race runs without it");
	race_fonts_prewarm();
	u64 last = osGetTime();
	apt_take_pause_request();  // a HOME press in the menus is not this race's
	int frames = 0, lastCount = -1, result = QR_RACE_LEFT;
	bool paused = false, post = false;
	int slowLogged = 0;  // PORT (#105): the slow-frame lines this race
	int postFrames = 0;  // DebugQuitPost's count
	float gpuMean = 0.0f, cpuMean = 0.0f;  // PORT (#80): the 5 s sums
	u64 tPrevEnd = 0;
	float frameAvg = 0.0f;  // the frame's running mean (ms)
	while (aptMainLoop()) {
		const u64 tA = svcGetSystemTick();
		hidScanInput();
		const u32 down = hidKeysDown(), held = hidKeysHeld();
		const u64 now = osGetTime();
		float dt = (float)(now - last) / 1000.0f;
		last = now;
		if (dt > 0.1f)
			dt = 0.1f;
		if (post) {
			if (g_dbgQuitPost > 0 && ++postFrames == g_dbgQuitPost) {
				ulog("RaceStarter: DebugQuitPost -- as HOME > Close, %d frames into the post-race", postFrames);
				g_dbgForceClose = true;
				break;
			}
			const int act = post_frame(down);
			if (act == POST_RESTART) {
				result = QR_RACE_RESTART;
				break;
			}
			if (act == POST_RESTART_EVENT || act == POST_NEXT_RACE) {  // RCPostMessage 9
				result = act == POST_RESTART_EVENT ? QR_RACE_RESTART_EVENT : QR_RACE_NEXT_RACE;
				break;
			}
			if (act == POST_QUIT)
				break;
		} else if (racescene_post_race()) {
			if (!g_raceNoResults)
				race_commit_high_scores(ev, hsType);
			if (g_raceNoResults) {  // the career's event 0: no results (NeedToSeePostRaceResults)
				ulog("RaceStarter: race over -- no post-race results for this event");
				break;
			}
			// RCStatePostRaceCallback's message 1: the post-race screens (the pause menu goes).
			if (paused) {
				pause_close();
				paused = false;
				ugengine_mute(false);
				ambstream_pause(false);
				audioSfxHold(false);
				model3d_pause_anims(false);
				femusic_pause(false);
			}
			const Race* pr = racescene_race();
			post = post_open(racescene_stats(), pr ? pr->numCars : 0);
			if (post) {  // PORT (user, 2026-11-23): the results open on a new EA Trax song
				femusic_set_no_race_music(false);
				femusic_stop();
				femusic_start();
				ulog("PostRace: music stopped -- next EA Trax song");
			}
			if (!post) {  // PORT: no InGameB packages: the race ends as START did before
				ulog("RaceStarter: no post-race packages -- back to the track select");
				break;
			}
		} else if (paused) {
			const int act = pause_frame(down);
			if (act != PAUSE_NONE) {
				pause_close();
				paused = false;
				ugengine_mute(false);
				ambstream_pause(false);
				audioSfxHold(false);
				model3d_pause_anims(false);
				femusic_pause(false);
				if (act == PAUSE_RESTART) {
					gametips_enable_post_race();  // FEng_PauseMenu::NotificationMessage 0x800a5bd8
					result = QR_RACE_RESTART;
					break;
				}
				if (act == PAUSE_QUIT) {
					hs_commit_pause_quit();  // NotifyExitRaceToFrontend(0)
					break;
				}
				ulog("RaceStarter: resumed");
			}
		} else if (((down & KEY_START) || apt_take_pause_request()) && !racescene_loading()) {
			if (!(down & KEY_START))
				ulog("RaceStarter: back from HOME / sleep -- paused");
			audioSfxHold(true);  // before the pause menu's own sounds
			paused = pause_open();
			if (!paused)
				audioSfxHold(false);
			ugengine_mute(paused);
			ambstream_pause(paused);
			model3d_pause_anims(paused);
			femusic_pause(paused);  // EAXSound::EnterPauseMenu: the EA Trax song holds
			if (!paused) {  // PORT: no pause package (INGAMEB missing): START leaves, as before
				ulog("RaceStarter: no MU_Pause_PC.fng -- START leaves");
				break;
			}
		}
		// PORT: after the finish the player's pad no longer drives (FinishCar's SetInputMode(0));
		// the AI driving the car home is not yet, so it coasts.
		const u64 tB = svcGetSystemTick();
		gpuwatch_stage("race update");
		if (!paused)
			racescene_update(dt, post ? 0 : held);
		const u64 tC = svcGetSystemTick();
		// PORT: the HUD stops with the post-race screens (retail's HUD there: not yet checked).
		if (!paused && !post)
			hud_update();
		const u64 tD = svcGetSystemTick();
		// RCStateLoadingCallback's message 2 (leaving the loading state): FEngStopInteraction
		// (PC_Loading.fng).
		// #104: the finish's loading state pushes it again while the ending NIS's area streams in
		// (RCStateLoadingCallback's message 1 into the post-race state). The results' song comes
		// with the post-race screens (below), not from ld_close.
		// PORT (the user, 2026-11-26): the finish always goes through the loading screen, which frees
		// what only the race used: the HUD (its screen, track map and their textures), the traffic
		// models and the live effects. The post-race screens upload what they draw.
		if (!s_ld.up && !post && racescene_finish_loading()) {
			s_linLast = 0;
			hud_close();
			texcache_free(&g_tex);
			fontatlas_free_all();
			lin_step("race finish: the HUD and its textures freed");
			racescene_finish_release();
			lin_step("race finish: traffic models and live effects freed");
			ld_open(GFS_RACING);
			ulog("RaceCoordinator: loading screen for the ending NIS");
		}
		if (s_ld.up && !racescene_loading() && !racescene_finish_loading()) {
			const bool finish = racescene_post_race();
			ld_close();
			if (finish)
				femusic_stop();
		}
		ld_tick();
		sound_tick();
		const u64 tE = svcGetSystemTick();
		// PORT (#81): the 3D slider; the loading screen (also drawn from inside the load) stays 2-D.
		const float slider = g_dbgStereo > 0.0f ? g_dbgStereo : osGet3DSliderState();
		stereo_set(slider > 0.0f && !s_ld.up);
		const float iod = s_stereo ? slider * STEREO_IOD_MAX : 0.0f;
		gpuwatch_stage("race C3D_FrameBegin (the last frame's GPU)");
		C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
		gpuwatch_stage("race draw");
		C2D_TargetClear(s_topTarget, C2D_Color32(0, 0, 0, 255));
		C2D_TargetClear(s_botTarget, C2D_Color32(0, 0, 0, 255));
		if (s_stereo)
			C2D_TargetClear(s_topRight, C2D_Color32(0, 0, 0, 255));
		for (int eye = 0; eye < (s_stereo ? 2 : 1); eye++) {
			C3D_RenderTarget* t = eye ? s_topRight : s_topTarget;
			racescene_draw(t, eye ? iod : -iod, eye == 1);
			C2D_Prepare();
			C2D_SceneBegin(t);
			if (s_ld.up)
				ld_draw(0);
			else if (!post)
				hud_draw();
			else
				post_draw();
		}
		C2D_SceneBegin(s_botTarget);
		const FfnFont* f = ffn_find(ffn_name_hash("font_arial"));
		if (!f)
			f = ffn_at(0);
		if (s_ld.up) {
			ld_draw(1);
		} else if (post) {
			draw_logo_bottom();
		} else if (paused) {
			pause_draw();
		} else if (s_hud.open) {
			hud_draw_bottom();
			if (f)
				qr_draw_loading(f);
		} else if (f) {
			C2D_SetTintMode(C2D_TintMult);
			const u32 white = C2D_Color32(255, 255, 255, 255), grey = C2D_Color32(170, 170, 170, 255);
			char b[96];
			snprintf(b, sizeof b, "%s  %s", ev->trackInfo ? ti_name(ev->trackInfo) : "?",
			         ev->direction ? "reverse" : "forward");
			draw_text(f, b, 8, 8, 0.9f, 0, white, 0.5f);
			draw_text(f, racescene_status(), 8, 30, 0.75f, 0, grey, 0.5f);
			qr_draw_race_hud(f, ev->numDrivers);
			draw_text(f, "Pad steer, A gas, B brake, Y e-brake, R/L shift", 8, 200, 0.6f, 0, grey, 0.5f);
			draw_text(f, "X look back, Down reset, SELECT camera, START pause", 8, 216, 0.6f, 0, grey, 0.5f);
		}
		const u64 tF = svcGetSystemTick();
		frame_end();
		const u64 tG = svcGetSystemTick();
		// PORT (#105): a frame over 40 ms and 1.5 x the running mean (end to end) and its parts, to
		// find the stutters the 5 s means hide. Not while loading or paused. "pre": the input and
		// the pause / post-race checks before the race's update.
		{
			const float k = 1000.0f / (float)SYSCLOCK_ARM11;
			const float total = tPrevEnd ? (float)(tG - tPrevEnd) * k : 0.0f;
			float rs[7];
			racescene_frame_ms(rs);
			int made = 0, evicted = 0;
			float makeMs = 0.0f;
			trackworld_frame_stats(&made, &makeMs, &evicted);
			const bool slow = total > 40.0f && total > frameAvg * 1.5f;
			if (total > 0.0f && !s_ld.up && !paused)
				frameAvg = frameAvg > 0.0f ? frameAvg + (total - frameAvg) * 0.05f : total;
			if (slow && !s_ld.up && !paused && !post && frames > 30 && slowLogged < 400) {
				slowLogged++;
				ulog("slow frame %d: %.1f ms (mean %.1f) -- gap %.1f, pre %.1f, update %.1f (step %.1f, paging %.1f: %d built (loader %.1f ms), sounds %.1f "
				     "(amb %.1f, ugengine %.1f), %d freed), hud %.1f, sound %.1f, draw %.1f (world %.1f, cars %.1f), end %.1f (GPU %.1f)",
				     frames, (double)total, (double)frameAvg, (double)((float)(tA - tPrevEnd) * k), (double)((float)(tB - tA) * k),
				     (double)((float)(tC - tB) * k), (double)rs[0], (double)rs[1], made, (double)makeMs, (double)rs[4], (double)rs[5], (double)rs[6], evicted,
				     (double)((float)(tD - tC) * k), (double)((float)(tE - tD) * k), (double)((float)(tF - tE) * k),
				     (double)rs[2], (double)rs[3], (double)((float)(tG - tF) * k), (double)C3D_GetDrawingTime());
			}
		}
		tPrevEnd = tG;
		if (++frames == 60)
			ulog("RaceStarter: 60 frames -- %s", racescene_status());
		// PORT: the frame's cost (citro3d's CPU processing and GPU drawing times), every 5 s.
		// The 5 s means too (one frame's figure swings): a probe window's are its own.
		gpuMean += C3D_GetDrawingTime();
		cpuMean += C3D_GetProcessingTime();
		if (frames % 300 == 0) {
			ulog("RaceStarter: frame %d -- CPU %.2f ms, GPU %.2f ms (5 s means: CPU %.2f, GPU %.2f)", frames,
			     (double)C3D_GetProcessingTime(), (double)C3D_GetDrawingTime(), (double)(cpuMean / 300.0f),
			     (double)(gpuMean / 300.0f));
			gpuMean = cpuMean = 0.0f;
		}
		if (!paused && !post && !s_ld.up)
			gpuprobe_frame(frames);
		else
			gpuprobe_restore();
		const Race* rr = racescene_race();
		const int cn = rr ? race_countdown_number(rr) : 0;
		if (rr && cn != lastCount) {
			ulog("RaceStarter: frame %d countdown %d (race stage %d)", frames, cn, rr->stage);
			lastCount = cn;
		}
	}
	if (app_closing())
		app_quit_now(post ? "the post-race screens" : paused ? "the pause menu" : "a race");
	stereo_set(false);  // the unload's screen and the front end are 2-D
	if (paused)
		pause_close();
	if (post)
		post_close();
	hud_close();
	// BeginGameFlowUnloadingTrackSpecific 0x80049ea0 (Speed.exe 0x449a10): FEngPushPackage
	// (PC_Loading.fng) while the track unloads; EndGameFlowLoadingFrontEnd 0x80049418 pops it.
	// PORT: a restart reloads (retail restarts in place), so the next load's screen comes instead.
	if (result != QR_RACE_RESTART) {
		ld_close();
		ld_open(GFS_UNLOADING_TRACK_SPECIFIC);
		ld_frame();
	}
	{
		RacingCar* fc = racescene_race() ? race_car((Race*)racescene_race(), 0) : NULL;
		s_raceFinishRank = fc && fc->finishReason == RACE_FINISH_COMPLETED ? fc->finishRank : 0;
		s_raceBestLap = fc ? fc->bestSplit[racescene_race()->finishBoundary] : 0;
	}
	gpuprobe_restore();  // PORT (#80): DebugGpuProbe's settings put back
	racescene_free();
	lin_step("race unload: world freed");
	if (result != QR_RACE_RESTART)
		fe_restore_after_race();
	ld_close();
	ulog("RaceStarter: race %s after %d frames",
	     result == QR_RACE_RESTART ? "restarted" : "left -- back to the track select", frames);
	return result;
}

// "m:ss.hh" for a race Timer (4000 ticks a second), as the HUD's times read.
static void race_time_text(char* b, size_t n, int ticks) {
	if (ticks < 0)
		ticks = 0;
	const int hund = (int)(race_ticks_to_seconds(ticks) * 100.0f + 0.5f);
	snprintf(b, n, "%d:%02d.%02d", hund / 6000, hund / 100 % 60, hund % 100);
}

// The race's numbers on the bottom screen: the countdown (Race::GetCountdownNumberToDisplay, which
// RaceCoordinator::DisplayCountdownNumber hands the FE), the lap, the position, the race time and
// the best lap. PORT: retail's HUD (the in-game FE packages, top screen) is not yet; these are
// plain text lines. Nothing is shown before the countdown (the loading state).
// PORT: "Loading..." in the middle of the bottom screen while the race loads with the HUD up and
// without the loading screen (PC_Loading.fng not found; ld_open). The countdown is the HUD's 321_Go (hud_cd_update).
static void qr_draw_loading(const FfnFont* f) {
	if (!racescene_race() || !racescene_loading())
		return;
	C2D_SetTintMode(C2D_TintMult);
	draw_text(f, "Loading...", 160, 160, 1.0f, 0x5, C2D_Color32(255, 255, 255, 255), 0.5f);
}

static void qr_draw_race_hud(const FfnFont* f, int numDrivers) {
	const Race* r = racescene_race();
	if (!r)
		return;
	const u32 white = C2D_Color32(255, 255, 255, 255), yellow = C2D_Color32(255, 214, 64, 255);
	char b[96], t[24];
	if (racescene_loading()) {
		draw_text(f, "Loading...", 160, 120, 1.0f, 0x5, white, 0.5f);
		return;
	}
	const int cn = race_countdown_number(r);
	if (cn >= 1 && cn <= 3) {
		snprintf(b, sizeof b, "%d", cn);
		draw_text(f, b, 160, 120, 2.5f, 0x5, yellow, 0.5f);
	} else if (cn == 4) {
		draw_text(f, "GO!", 160, 120, 2.5f, 0x5, yellow, 0.5f);
	}
	RacingCar* rc = race_car((Race*)r, 0);
	if (!rc)
		return;
	if (r->laps > 0) {
		int lap = rc->lap + 1;
		if (lap < 1)
			lap = 1;
		if (lap > r->laps)
			lap = r->laps;
		snprintf(b, sizeof b, "Lap %d / %d", lap, r->laps);
		draw_text(f, b, 8, 56, 0.8f, 0, white, 0.5f);
	}
	// Out of the cars in the race (Race +0x24): the player's and the opponents' that were built
	// (`numDrivers`, the event's drivers, counts the ones that were not too).
	(void)numDrivers;
	snprintf(b, sizeof b, "Position %d / %d", rc->finishRank ? rc->finishRank : (rc->rank ? rc->rank : 1),
	         r->numCars);
	draw_text(f, b, 8, 76, 0.8f, 0, white, 0.5f);
	race_time_text(t, sizeof t, rc->finishReason ? rc->raceTime : r->raceTime);
	snprintf(b, sizeof b, "Time %s", t);
	draw_text(f, b, 8, 96, 0.8f, 0, white, 0.5f);
	if (rc->bestSplit[r->finishBoundary] != RACE_TIMER_UNSET) {
		race_time_text(t, sizeof t, rc->bestSplit[r->finishBoundary]);
		snprintf(b, sizeof b, "Best lap %s", t);
		draw_text(f, b, 8, 116, 0.8f, 0, white, 0.5f);
	}
	if (rc->finishReason)
		draw_text(f, "Finished", 8, 136, 0.8f, 0, yellow, 0.5f);
	else if (racescene_wrong_way())  // PORT: text for the HUD's wrong-way warning (not yet)
		draw_text(f, "WRONG WAY", 8, 136, 0.8f, 0, C2D_Color32(255, 64, 64, 255), 0.5f);
}

// RaceStarter::RandomizePlayerStartPositions 0x800c27b0 (SetupCircuit, SetupSprint, SetupDragRace
// and SetupDriftRace end with it), one player (+0x34 == 1): with opponents (+0x38), the player's
// start position swaps with a random driver's, bRandom(players + opponents) -- 0 the player
// itself. The two-player branch is not ported (Quick Race has one player).
static void qr_randomize_start_positions(QrRaceEvent* ev) {
	if (ev->numPlayers != 1 || ev->numAI == 0)
		return;
	const int r = b_random(ev->numPlayers + ev->numAI);
	if (r >= ev->numDrivers) {
		// SetupDriftRace counts the opponents (+0x38) but adds none: retail's GetDriverInfo(r)
		// reads past the drivers it has, an entry the port does not keep.
		ulog("RandomizePlayerStartPositions: driver %d of %d is not there -- the player keeps position %d", r,
		     ev->numDrivers, ev->driverStart[0]);
		return;
	}
	const u8 t = ev->driverStart[0];
	ev->driverStart[0] = ev->driverStart[r];
	ev->driverStart[r] = t;
	ulog("RandomizePlayerStartPositions: bRandom(%d) = %d -- the player starts at position %d",
	     ev->numPlayers + ev->numAI, r, ev->driverStart[0]);
}

// The Quick Race tournament's race t: FERaceEvent +0x5860's {track, direction, laps}.
static void qr_tourn_track(QrRaceEvent* ev, int t) {
	ev->track = (int)s_qrTournTracks[t][0];
	ev->direction = (int)s_qrTournTracks[t][1];
	ev->laps = (int)s_qrTournTracks[t][2];
	ev->trackInfo = ti_get(ev->track);
	ev->pointToPoint = ev->trackInfo ? ti_point_to_point(ev->trackInfo) : 0;
	ev->stream = ev->trackInfo ? ti_region(ev->trackInfo) : NULL;
}

static void ug_event_traffic(QrRaceEvent* ev, const u8* info);

// RaceStarter::StartRace 0x800c4604 and the race type's Setup* (quickrace.h): TheRaceParameters
// from the options and the player's car, then the race load.
static bool qr_start_race(void) {
	const s32* o = g_qrOpts[g_qrRaceType];
	QrRaceEvent ev;
	memset(&ev, 0, sizeof ev);
	ev.raceType = g_qrRaceType;
	ev.track = (int)o[2];
	ev.direction = (int)o[3];
	if (g_dbgTrack > 0 && ti_get(g_dbgTrack))
		ev.track = g_dbgTrack;  // PORT: the DebugTrack test hook
	if (g_dbgTrackDir >= 0)
		ev.direction = g_dbgTrackDir;
	ev.trackInfo = ti_get(ev.track);
	ev.pointToPoint = ev.trackInfo ? ti_point_to_point(ev.trackInfo) : 0;
	ev.stream = ev.trackInfo ? ti_region(ev.trackInfo) : NULL;
	ev.numPlayers = 1;              // FEDatabase: one player
	ev.numAI = (int)o[0] - 1;
	ev.field44 = g_qrField44;
	ev.aiSkill = (int)o[5];
	ev.catchUp = (int)o[10];
	ev.traffic = (int)o[6];
	if (g_dbgTraffic > 0)
		ev.traffic = g_dbgTraffic;  // PORT: the DebugTraffic test hook
	ev.field18 = 1;
	ev.playerStart = 4;
	ev.player2Start = 3;
	ev.addAI = ev.addTraffic = true;
	ev.transmission = g_qrTransmission;
	ev.cameraPov = k_optDriveCamPov[g_optDriveCam & 3];  // cPlayerSettings +4
	ev.drivingStyle = g_optStability;  // SetOptionsMenuSettings 0x800c2964: cPlayerSettings +2
	switch (g_qrRaceType) {
	case QR_CIRCUIT: // SetupCircuit 0x800c2d84
		ev.laps = (int)o[4];
		break;
	case QR_SPRINT: // SetupSprint 0x800c30b0
		ev.laps = 1;
		break;
	case QR_LAPKO: // SetupLapKO 0x800c33d8
		ev.field18 = 3;
		ev.laps = 3;
		break;
	case QR_FREERUN: // SetupFreeRun 0x800c36fc
		ev.laps = 0;
		ev.playerStart = 2;
		ev.player2Start = 1;
		ev.numAI = 0;
		ev.freeRunOpt = (int)o[0xb];
		ev.addAI = false;
		break;
	case QR_DRAG: // SetupDragRace 0x800c3d20
		// +0x30 stays InitWithDefaults' 2 (0x80033168), which Race::Race makes 1 for a drag race:
		// one run to the finish line.
		ev.laps = 2;
		ev.dragLength = (int)o[0xb];
		ulog("RaceStarter: SetupDragRace's copy of the player's drag settings (+0x58) -- not yet");
		break;
	case QR_DRIFT: // SetupDriftRace 0x800c42dc
		ev.traffic = 0;
		ev.laps = (int)o[4];
		ev.playerStart = 1;
		ev.player2Start = 2;
		ev.addAI = ev.addTraffic = false;
		break;
	case QR_TOURNAMENT: {  // SetupTournament 0x800c39b8 / FERaceEvent::BuildFromQuickRace 0x801b8ab8
		int n = (int)o[0xb];
		if (n < 1)
			n = 1;
		if (n > TOURN_MAX)
			n = TOURN_MAX;
		memset(&s_tourn, 0, sizeof s_tourn);
		s_tourn.count = n;
		for (int t = 0; t < n; t++)
			s_tourn.state[t] = 1;
		qr_tourn_track(&ev, 0);
		ev.catchUp = 1;  // DAT_802f57f8 = 1 after the options' copy
		ulog("RaceStarter: SetupTournament: %d races", n);
		break;
	}
	default:
		ulog("RaceStarter: race type %d -- not a Quick Race type", g_qrRaceType);
		return false;
	}
	// BuildCurrentRideForPlayer(0): FEPlayerCarDB's current car (DUMMY_SKIN1 / DUMMY_WHEEL1).
	const u8* cfg = qr_current_config();
	gametips_enable_quick_race(g_qrRaceType, cfg);  // StartRace 0x800c46c4, after the Setup*
	ev.carHandle = rd32le(g_userProfile.state + UP_S_CARDB);
	ev.carConfig = cfg;
	const u8* info = cfg ? cp_car_type_info(g_globalB, g_globalBLen, rd32le(cfg + 8)) : NULL;
	ev.carName = info ? (const char*)info : NULL;
	ev.carTypeInfo = info;
	// The drivers' start positions: the player's DriverInfo (+3 = +0x48), then AddAIOpponentCars
	// (opponents.c; TheRaceParameters +0x38 of them): opponent i at i (AddDriverInfo in order).
	ev.numDrivers = 0;
	ev.driverStart[ev.numDrivers++] = ev.playerStart;
	ev.numOpponents = 0;
	char pname[32];
	u32 pskin = 0, pwheel = 0;
	const bool haveParts = cfg && cp_resolve_config(g_globalB, g_globalBLen, cfg, 0, pname, ev.playerParts, &pskin,
	                                                &pwheel);
	if (ev.addAI && ev.numAI > 0 && cfg && info) {
		if (haveParts)
			ev.numOpponents = qr_add_ai_opponents(g_globalB, g_globalBLen, ev.numAI, ev.aiSkill, info, cfg + 0x2e0,
			                                      (const CarPart* const*)ev.playerParts, ev.opponents);
		if (ev.numOpponents < ev.numAI)
			ulog("AddAIOpponentCars: %d of %d opponents", ev.numOpponents, ev.numAI);
	}
	for (int i = 0; i < ev.numOpponents && ev.numDrivers < 8; i++)
		ev.driverStart[ev.numDrivers++] = (u8)ev.opponents[i].start;
	// AddTrafficCars 0x800c1ad0 (opponents.c): its bRandom draws come here, before the start
	// positions; the traffic drivers have start position 0 and are not in the shuffle.
	ev.numTraffic = 0;
	if (ev.addTraffic && info) {
		int taken[1 + OPP_MAX];
		int nTaken = 0;
		taken[nTaken++] = (int)rd32le(info + 0xc50);
		for (int i = 0; i < ev.numOpponents; i++)
			taken[nTaken++] = ev.opponents[i].carType;
		ev.numTraffic = qr_add_traffic_cars(g_globalB, g_globalBLen, ev.trackInfo, ev.direction, ev.traffic, taken,
		                                    nTaken, ev.trafficCars);
	}
	if (g_qrRaceType == QR_DRIFT && cfg && info && haveParts)
		drift_setup_board(&ev, info, cfg, NULL, 0, 1.0f);  // +0xa8 = 1.0 (0x80275c00)
	if (g_qrRaceType == QR_CIRCUIT || g_qrRaceType == QR_SPRINT || g_qrRaceType == QR_DRAG || g_qrRaceType == QR_DRIFT)
		qr_randomize_start_positions(&ev);
	ev.playerStart = ev.driverStart[0];
	// The DriverInfo (reputation), SetOptionsMenuSettings and AddTrafficCars belong to the race
	// side; start_quick_race gets the event.
	// Restart (the pause menu's): NotifyRestartRace and the same race again. PORT: the race and its
	// cars load again from the same event (retail restarts in place: RCStatePauseCallback's message 8).
	int r;
	bool restart = false;
	s_tourn.active = g_qrRaceType == QR_TOURNAMENT;
	for (;;) {
		r = qr_run_race(&ev, cfg, restart);
		restart = true;
		if (r == QR_RACE_RESTART) {
			if (s_tourn.active)
				s_tourn.state[s_tourn.cur] = 2;
			continue;
		}
		if (s_tourn.active && (r == QR_RACE_RESTART_EVENT || r == QR_RACE_NEXT_RACE)) {
			// As the career's (ug_run_race): DoRestartEvent / DoNextRaceInEvent.
			const int from = s_tourn.cur;
			if (r == QR_RACE_RESTART_EVENT) {
				for (int t = 0; t < s_tourn.count; t++)
					s_tourn.state[t] = 1;
				s_tourn.cur = 0;
			} else if (s_tourn.cur + 1 < s_tourn.count) {
				s_tourn.cur++;
			}
			if (s_tourn.cur != from) {
				qr_tourn_track(&ev, s_tourn.cur);
				if (info)
					ug_event_traffic(&ev, info);
				restart = false;
			}
			ulog("Tournament: %s -> race %d of %d, track %d %s, %d laps",
			     r == QR_RACE_RESTART_EVENT ? "restart event" : "next race", s_tourn.cur + 1, s_tourn.count, ev.track,
			     ev.direction ? "reverse" : "forward", ev.laps);
			continue;
		}
		break;
	}
	if (s_tourn.active) {
		int order[RACE_MAX_CARS];
		tourn_standings(order);
		ulog("Tournament: left after race %d of %d: %d points, leader driver %d -- %s", s_tourn.cur + 1,
		     s_tourn.count, tourn_total(0), s_tourn.numDrivers > 0 ? order[0] : -1, tourn_won() ? "won" : "not won");
	}
	s_tourn.active = false;
	return r != QR_RACE_FAILED;
}

// The options' NotificationMessage 0x4b8050 and FEng's up / down between the shown rows and the
// accept button. Left / right scroll the current row's option; accept (the accept button's
// 0x0C407210) starts the race; back pops the options. The PC_Menubar help strings (0x1122aabb /
// 0x1122aacc on a highlight) are not ported.
static void qro_frame(u32 down) {
	g_layer = 1;
	fe_tick();
	u32 m;
	int from;
	while (fes_pop_game_message(&g_fes, &m, &from)) {
	}
	if (down & (KEY_UP | KEY_DOWN)) {
		s_qro.cur = (s_qro.cur + ((down & KEY_DOWN) ? 1 : s_qro.count - 1)) % s_qro.count;
		qro_highlight();
		fesound_event((down & KEY_DOWN) ? FE_SOUND_MENU_DOWN : FE_SOUND_MENU_UP);
	}
	if (down & (KEY_LEFT | KEY_RIGHT))
		qro_scroll(s_qro.cur, (down & KEY_LEFT) ? -1 : 1);
	g_layer = 0;
	if ((down & KEY_A) && s_qro.kind[s_qro.cur] == QO_ACCEPT && g_qrRaceType == QR_TOURNAMENT) {
		// PORT: the tournament's options are opened with X over the track list (retail reaches
		// them from no key on this screen); accept sends 0x828BB152 (SetDesiredNumTracks(o[0xb])).
		fesound_event(FE_SOUND_MENU_SELECT);
		const s32* o = g_qrOpts[QR_TOURNAMENT];
		ulog("MU_QuickRaceOptions_PC.fng: accept -- the tournament: %d races, %d laps", (int)o[0xb], (int)o[4]);
		qro_pop();
		mts_set_desired((int)o[0xb]);
		mts_redraw();
	} else if ((down & KEY_A) && s_qro.kind[s_qro.cur] == QO_ACCEPT && g_majorMode == 8) {
		// PORT (#96b): online's Create Game -- the game made in the room (run_online).
		fesound_event(FE_SOUND_MENU_SELECT);
		ulog("MU_QuickRaceOptions_PC.fng: accept -- Create Game");
		qro_pop();
		s_qr.next = OL_PKG_CREATE;
	} else if ((down & KEY_A) && s_qro.kind[s_qro.cur] == QO_ACCEPT) {
		fesound_event(FE_SOUND_MENU_SELECT);
		const s32* o = g_qrOpts[g_qrRaceType];
		ulog("MU_QuickRaceOptions_PC.fng: accept -- StartRace (laps %d, catch-up %d, traffic %d, AI %d)",
		     (int)o[4], (int)o[10], (int)o[6], (int)o[5]);
		if (!qr_start_race()) {
			// The race did not load: back to the track select, as the options' back.
			ulog("MU_QuickRaceOptions_PC.fng: no race -- popped, back to the track select");
			qro_pop();
		} else {
			// PORT: after the race, the track select again (retail: the post-race screens).
			qro_pop();
		}
	} else if (down & KEY_B) {
		fesound_event(FE_SOUND_MENU_BACK);
		ulog("MU_QuickRaceOptions_PC.fng: back -- popped");
		qro_pop();
	}
}

// QRTrackSelectScreen::NotificationMessage 0x800c93ac.
static void qrt_message(u32 msg, int from) {
	(void)from;
	const bool tourn = g_qrRaceType == QR_TOURNAMENT;
	if (s_mts.confirm) {  // +0xa4: the tick opens the confirm dialog; the rest wait
		if (msg != QR_MSG_TICK)
			return;
		s_mts.confirm = false;
		const DialogConfig c = { 0xC95EEC85u, 0x639u, 0x7E9D0307u, 0x541389E5u, 0x78451234u, 0x78451234u, DLG_BUTTON2 };
		ulog("QRTrackSelectScreen: the tournament's %d tracks -- GenericDialog.fng", s_mts.n);
		dialog_open("GenericDialog.fng", &c, NULL);
	}
	if (msg == QR_MSG_LEFT || msg == QR_MSG_RIGHT) {
		qrt_scroll(msg);
		if (tourn)
			mts_set_hypothetical(s_qrt.cur);
	} else if (msg == QR_MSG_BACK) {
		if (tourn)
			qrt_multi_track_msg(msg);
		else
			s_qr.next = "MU_QuickRaceCarSelect.fng";
	} else if (msg == QR_MSG_ACCEPT || msg == QR_MSG_PAD_ACCEPT) {
		if (qrt_locked(&s_qrt.t[s_qrt.cur])) {
			ulog("QRTrackSelectScreen: locked -- stays");
			return;
		}
		if (tourn)
			qrt_multi_track_msg(msg);
		else
			qro_open();
	} else if (msg == 0x78451234u) {
		if (tourn)
			qrt_multi_track_msg(msg);
	} else if (msg == 0x828BB152u) {
		mts_set_desired((int)g_qrOpts[QR_TOURNAMENT][0xb]);
		mts_redraw();
	} else if (msg == QR_MSG_BUTTON1) {
		if (tourn)  // PORT: X opens the tournament's options (laps, races, catch-up, traffic, AI)
			qro_open();
	} else if (msg == 0x7E9D0307u) {
		if (tourn)
			mts_setup_tournament_tracks();
		qr_start_race();
	} else if (msg == QR_MSG_HELP) {
		// 0x800c9704: the tournament (eRaceType 4) 0xC2DBCE3C "Select Location", the others 0xFA6E1231.
		const u32 text = g_qrRaceType == QR_TOURNAMENT ? 0xC2DBCE3Cu : 0xFA6E1231u;
		ulog("QRTrackSelectScreen: help 0x%08lX", (unsigned long)text);
		help_dialog_open(&text, 1, 0, 0);
	} else if (msg == QR_MSG_TICK) {
		static u64 last;
		const u64 now = osGetTime();
		float dt = last ? (float)(now - last) / 1000.0f : 0.0f;
		last = now;
		if (dt > 0.1f)
			dt = 0.1f;
		ts_update(&s_qrt.ts, dt);
		qrt_update_dimmer();
	}
}

static void qrt_keys(u32 down) {
	if (down & KEY_LEFT)
		qrt_message(QR_MSG_LEFT, -1);
	if (down & KEY_RIGHT)
		qrt_message(QR_MSG_RIGHT, -1);
	if (down & KEY_A) {
		fesound_event(FE_SOUND_MENU_SELECT);
		qrt_message(QR_MSG_ACCEPT, -1);
	}
	if (down & KEY_B) {
		fesound_event(FE_SOUND_MENU_BACK);
		qrt_message(QR_MSG_BACK, -1);
	}
	if (down & KEY_ZL) // PORT: the help key ($JOY_EVENT_FENG_HELP$)
		qrt_message(QR_MSG_HELP, -1);
	if (down & KEY_X)
		qrt_message(QR_MSG_BUTTON1, -1);
}

// The ctor 0x800c8104.
static bool qrt_enter(void) {
	if (!load_screen("MU_QuickRaceTrackSelect.fng"))
		return false;
	qr_apply_invisible_flags();
	memset(&s_qrt, 0, sizeof s_qrt);
	ts_init(&s_qrt.ts, "track_thumb_master", "track_thumb");
	// MultiTrackSelector ctor 0x800c7b40: the tournament's track list, hidden for the others.
	if (g_qrRaceType != QR_TOURNAMENT)
		fe_set_visible(0xB2189B5Fu, false);
	fe_set_visible(0xA9464188u, false);
	fe_set_visible(0x13DCCC51u, false);
	if (g_majorMode != 4)
		fe_set_visible(fe_hash_upper("SplitScreen"), false);
	ulog("QRTrackSelectScreen: MU_TrackMapScroller.fng (the track map) -- not yet");
	gm_pop(); // GarageMain.fng (and GarageMain_2P.fng, not pushed here)
	qrt_build_list();
	if (!s_qrt.count) {
		ulog("QRTrackSelectScreen: no track -- back to MU_QuickRaceCarSelect.fng");
		return false;
	}
	// The current track: the options' (FindTrack 0x800c8498), else the first.
	s32* o = g_qrOpts[g_qrRaceType];
	s_qrt.cur = 0;
	if (o[2] == -1) {
		o[2] = qrt_number(&s_qrt.t[0]);
		o[3] = 0;
	} else {
		for (int k = 0; k < s_qrt.count; k++)
			if (qrt_number(&s_qrt.t[k]) == o[2] && s_qrt.t[k].dir == o[3])
				s_qrt.cur = k;
	}
	ts_snap(&s_qrt.ts, s_qrt.t[s_qrt.cur].id);
	qrt_new_track_selected();
	// Track_Reverse's colour (the English build keeps its texture).
	s_qrt.reverseColor = hbb_object_color(fe_find_object(fe_hash_upper("Track_Reverse")));
	qrt_redraw_header();
	// The PC's ctor (0x4b9b40): the group's "Highlight" for a tournament, else "Hide".
	fes_set_script(&g_fes, fe_find_object(fe_hash_upper("MultiTrackSelect_Group")),
	               fe_hash_upper(g_qrRaceType == QR_TOURNAMENT ? "Highlight" : "Hide"), true);
	memset(&s_mts, 0, sizeof s_mts);
	s_mts.hyp = -1;
	if (g_qrRaceType == QR_TOURNAMENT) {  // the ctor: SetVisible, Redraw
		s_mts.desired = (int)g_qrOpts[QR_TOURNAMENT][0xb];
		if (s_mts.desired > MTS_MAX)
			s_mts.desired = MTS_MAX;
		mts_slot_script(0, "Highlight");
		mts_redraw();
		ulog("MultiTrackSelector: %d races, %d laps each", s_mts.desired, (int)g_qrOpts[QR_TOURNAMENT][4]);
	}
	ulog("QRTrackSelectScreen: HideAllCars -- not yet (the car stays on the top screen)");
	return true;
}

// One Quick Race screen until it switches package; the options or the transmission dialog over it
// when open. False when the app is closing.
static bool qr_loop(C3D_RenderTarget* top, C3D_RenderTarget* bot, void (*message)(u32, int), void (*keys)(u32)) {
	layout_screen();
	g_optionCount = 0;
	s_qr.next = NULL;
	bool alive = false;
	while ((alive = aptMainLoop()) && !s_qr.next) {
		hidScanInput();
		const u32 down = fe_keys_down();
		fe_tick();
		u32 m;
		int from;
		while (fes_pop_game_message(&g_fes, &m, &from))
			message(m, from);
		if (g_dlg.open) {
			const u32 answer = dialog_frame(down);
			if (answer && answer != 0xFFFFFFFFu)
				message(answer, -1);
		} else if (s_qro.open) {
			qro_frame(down);
		} else {
			keys(down);
		}
		message(QR_MSG_TICK, -1);
		while (fes_pop_game_message(&g_fes, &m, &from))
			message(m, from);
		frame_begin(top, bot);
		draw_backdrop();
		C2D_SceneBegin(bot);
		draw_menu_bg();
		hbb_draw();
		draw_screen();
		if (s_qro.open) {
			g_layer = 1;
			draw_screen();
			g_layer = 0;
		}
		dialog_draw();
		frame_end();
	}
	if (g_dlg.open)
		dialog_pop();
	if (s_qro.open)
		qro_pop();
	return alive;
}

// MU_Main's Quick Race: the screens by package name until one goes back to the main menu.
// False when the app is closing.
static bool run_quick_race(C3D_RenderTarget* top, C3D_RenderTarget* bot) {
	if (!g_qrOptsReset)
		qr_reset_options();
	g_majorMode = 2;
	const char* pkg = "MU_QuickRaceModeSelect.fng";
	for (;;) {
		bool alive = true, ok;
		ulog("QuickRace: %s", pkg);
		if (strcmp(pkg, "MU_UG_MovieTheaterViewer.fng") == 0) {
			// UndergroundTheatreViewer: ctor 0x800d2560 (GarageMain popped; GetLocalizedMovieFilename of
			// "DRIFT" or "ENG_DRAG" into FEMovie "carsel"), NotificationMessage 0x800d26e4 (accept,
			// back or the movie's end -> MU_QuickRaceModeSelect.fng), dtor 0x800d267c (GarageMain pushed:
			// qrm_enter does). The clips carry no letterbox (tools/mad_check.py --bars: 0/0).
			gm_pop();
			const MovieScreen m = { "MU_UG_MovieTheaterViewer.fng",
				                     s_qrViewerDrift ? "MOVIES/DRIFT.MAD" : "MOVIES/ENG_DRAG.MAD", 0, 0, true, true, 0 };
			alive = run_movie_screen(&m, top, bot);
			s_qr.next = "MU_QuickRaceModeSelect.fng";
		} else if (strcmp(pkg, "MU_QuickRaceModeSelect.fng") == 0) {
			ok = qrm_enter();
			alive = ok ? qr_loop(top, bot, qrm_message, qrm_keys) : true;
			if (!ok)
				s_qr.next = "MU_Main.fng";
		} else if (strcmp(pkg, "MU_QuickRaceCarSelect.fng") == 0) {
			ok = qrc_enter();
			alive = ok ? qr_loop(top, bot, qrc_message, qrc_keys) : true;
			if (ok)
				gm_send(GM_MSG_LOGO_OFF); // the dtor's message
			else
				s_qr.next = "MU_QuickRaceModeSelect.fng";
		} else if (strcmp(pkg, "MU_QuickRaceTrackSelect.fng") == 0) {
			ok = qrt_enter();
			alive = ok ? qr_loop(top, bot, qrt_message, qrt_keys) : true;
			if (!ok)
				s_qr.next = "MU_QuickRaceCarSelect.fng";
		} else if (strcmp(pkg, "MU_Garage.fng") == 0) {
			const char* to = NULL;
			alive = run_parts_browser(top, bot, &to);
			s_qr.next = to ? to : "MU_Main.fng";
		} else {
			return true; // MU_Main.fng
		}
		if (!alive)
			return false;
		pkg = s_qr.next;
	}
}

// ---- Online over local wireless (TASKS.md #96b) -----------------------------------------------
// PORT: UG1 has no LAN. Its online mode (major mode 8, DAT_8033c38c) went through EA's servers:
// an account, a login, MU_OnlineMenu.fng, a lobby of rooms (MU_OnlineGameModeSelect.fng), a room
// (MU_OnlineGameRoom.fng) with its players and their created games, a player's dialog
// (MU_OnlineGamesRoomDialog.fng: Join Game, Private Message, View Car) and a game's details
// (MU_Online4PlayerGameDialogueBox.fng: up to four racers, the track, the laps, Join / Cancel).
// The GC Speed.elf keeps only the dialogs' code (OnlineDialogBox, OnlineOKDialog) and the PC's
// Speed.exe has no symbols, so the flow here is the port's, on retail's packages and strings:
//   - the account, login, ranked game, rankings and news are left out (no servers);
//   - a room is a 3DS hosting the local wireless network (lanlobby.c's server, lannet.c's link,
//     up to four consoles); Create Room hosts one, the room list is the scan;
//   - the room lists its players; one with a created game shows its racers ("n/max"), and A on it
//     opens the game's details with Join Game; X is Create Game: the Quick Race mode, car, track
//     and options screens in major mode 8, without free run, the AI and catch-up;
//   - in a game the details stay up: the creator's Start Game starts the countdown (lanlobby's
//     five seconds), the others are ready once in, Cancel leaves (the creator's closes the game);
//   - SELECT CAR is the Quick Race car select alone.
// The race over the link is #96c; GO is noted and the game left.


#define OL_PKG_MENU "MU_OnlineMenu.fng"
#define OL_PKG_ROOMS "MU_OnlineGameModeSelect.fng"
#define OL_PKG_ROOM "MU_OnlineGameRoom.fng"
#define OL_BOX "MU_Online4PlayerGameDialogueBox.fng"
#define OL_ROOM_ROWS 6
#define OL_LIST_ROWS 10
#define OL_SCAN_MS 1500
#define OL_JOIN_MS 6000

static LanLobby g_lan;
static struct {
	bool init;
	bool lost;               // LAN_EV_SERVER_LOST since the room was entered
	bool up;                 // LAN_EV_SERVER_UP
	int refused;             // a LanResult + 1, 0 none
	int closed;              // a LanResult + 1, 0 none
	bool go;
	bool selectCarOnly;      // SELECT CAR: the car select alone
	bool box;                // the game's details on layer 1
	bool boxJoin;            // the details of a game not joined: Join Game
	u8 boxGame;
	int boxCur;              // 0 the first button, 1 Cancel
	int row;                 // the room's current row
	LanServer rooms[LAN_SCAN_MAX];
	int numRooms, roomCur;
	u64 scanAt;
} s_ol;

static void ol_log(const char* line) {
	ulog("lan: %s", line);
}

// Every frame (frame_end): the link's packets and the lobby's frame, then its events into s_ol.
static void ol_pump(void) {
	if (!s_ol.init || !g_lan.on)
		return;
	lannet_frame(&g_lan, (u32)osGetTime());
	LanEvent e;
	while (lanlobby_event(&g_lan, &e)) {
		switch (e.kind) {
		case LAN_EV_SERVER_UP:
			s_ol.up = true;
			break;
		case LAN_EV_SERVER_LOST:
			s_ol.lost = true;
			ulog("Online: the room's network went");
			break;
		case LAN_EV_ENTERED: {
			const LanGame* g = lanlobby_game(&g_lan, e.game);
			// PORT: UG1's games have no ready step; a racer is ready once in.
			if (g && g->creator != g_lan.self)
				lanlobby_set_ready(&g_lan, 1);
			ulog("Online: in game %u", e.game);
			break;
		}
		case LAN_EV_REFUSED:
			s_ol.refused = (int)e.result + 1;
			ulog("Online: refused, %d", (int)e.result);
			break;
		case LAN_EV_CLOSED:
			s_ol.closed = (int)e.result + 1;
			ulog("Online: out of game %u, %d", e.game, (int)e.result);
			break;
		case LAN_EV_GO:
			s_ol.go = true;
			break;
		default:
			break;
		}
	}
}

static void ol_init(void) {
	if (s_ol.init)
		return;
	lanlobby_init(&g_lan, lannet_wireless(wireless_log), ol_log);
	s_ol.init = true;
}

static const char* ol_name(void) {
	return g_userProfile.name[0] ? g_userProfile.name : "Player";
}

static int ol_count_bits(u8 m) {
	int n = 0;
	for (; m; m &= (u8)(m - 1))
		n++;
	return n;
}

// The game console c created, NULL none.
static const LanGame* ol_game_of_creator(int c) {
	for (int k = 0; k < g_lan.numGames; k++)
		if (g_lan.games[k].creator == c)
			return &g_lan.games[k];
	return NULL;
}

// The player's own car's name (QRCarSelectScreen's DrawCarName: "BRAND_NAME_<car>").
static const char* ol_own_car(void) {
	const u8* cfg = qr_current_config();
	const u8* info = cfg ? cp_car_type_info(g_globalB, g_globalBLen, rd32le(cfg + 8)) : NULL;
	if (!info)
		return "";
	char b[64];
	snprintf(b, sizeof b, "BRAND_NAME_%s", (const char*)info + 0xc0);
	const char* t = qr_lang(cp_hash(b));
	return t ? t : (const char*)info;
}

// A mode's name: the Quick Race mode select's labels (BuildModeList).
static u32 ol_mode_label(int mode) {
	switch (mode) {
	case QR_CIRCUIT: return 0xD14B7FCDu;
	case QR_SPRINT: return 0x817E429Au;
	case QR_LAPKO: return 0x7019FB10u;
	case QR_DRAG: return 0x8D9A96D8u;
	case QR_DRIFT: return 0x40ED9413u;
	default: return 0;
	}
}

static u32 ol_track_name(const LanSettings* s) {
	char b[48];
	snprintf(b, sizeof b, s->reverse ? "REVERSE_TRACK_NAME_%d" : "TRACK_NAME_%d", (int)s->track);
	return cp_hash(b);
}

// A note: GenericOKDialog.fng with a retail string (the online servers' messages).
static void ol_note(u32 text) {
	ulog("Online: note 0x%08lX \"%s\"", (unsigned long)text, qr_lang(text) ? qr_lang(text) : "?");
	ok_dialog_open(text, HELP_OK, 1, 1, NULL);
}

static void ol_note_text(const char* text) {
	ulog("Online: note \"%s\"", text);
	ok_dialog_open(0, HELP_OK, 1, 1, text);
}

// ---- MU_OnlineMenu.fng ----

static bool ol_menu_enter(void) {
	if (!load_screen(OL_PKG_MENU))
		return false;
	fe_set_visible(fe_hash_upper("RankedGame"), false);
	fe_set_visible(fe_hash_upper("RANKING"), false);
	fe_set_visible(fe_hash_upper("NEWS"), false);
	layout_screen();
	find_options();
	if (g_optionCount)
		fes_set_current_button(&g_fes, g_options[0]);
	gm_push();
	gm_send(GM_MSG_SHOW_PKG);
	gm_send(GM_MSG_HIDE_STATS);
	ulog("Online: MU_OnlineMenu.fng, %d options", g_optionCount);
	return true;
}

// The next package, NULL when the app is closing.
static const char* ol_menu_run(C3D_RenderTarget* top, C3D_RenderTarget* bot) {
	if (!ol_menu_enter())
		return "MU_Main.fng";
	const char* next = NULL;
	bool alive = false;
	while (!next && (alive = aptMainLoop())) {
		hidScanInput();
		const u32 raw = fe_keys_down();
		fe_tick();
		const u32 down = g_dlg.open ? 0 : raw;
		if (g_dlg.open)
			dialog_frame(raw);
		if (g_optionCount) {
			const int was = g_selected;
			if (down & KEY_DOWN)
				g_selected = (g_selected + 1) % g_optionCount;
			if (down & KEY_UP)
				g_selected = (g_selected + g_optionCount - 1) % g_optionCount;
			if (g_selected != was) {
				fes_set_current_button(&g_fes, g_options[g_selected]);
				fesound_event((down & KEY_DOWN) ? FE_SOUND_MENU_DOWN : FE_SOUND_MENU_UP);
			}
			bool accept = (down & KEY_A) != 0;
			if (down & KEY_TOUCH) {
				touchPosition tp;
				hidTouchRead(&tp);
				const int k = main_menu_touched(&tp);
				if (k >= 0) {
					g_selected = k;
					fes_set_current_button(&g_fes, g_options[g_selected]);
					accept = true;
				}
			}
			if (accept) {
				fesound_event(FE_SOUND_MENU_SELECT);
				const FngWidget* w = &g_screen->widgets[g_options[g_selected]];
				const u32 h = w->hasObjHash ? w->objHash : 0;
				if (h == fe_hash_upper("UnrankGame")) {
					next = OL_PKG_ROOMS;
				} else if (h == fe_hash_upper("SelectCar")) {
					s_ol.selectCarOnly = true;
					next = "MU_QuickRaceCarSelect.fng";
				} else if (h == fe_hash_upper("Online_Options")) {
					next = "OL:OPTIONS";
				}
			}
		}
		if (down & KEY_B) {
			fesound_event(FE_SOUND_MENU_BACK);
			next = "MU_Main.fng";
		}
		if (down & KEY_ZL)
			screen_help(OL_PKG_MENU);
		frame_begin(top, bot);
		draw_backdrop();
		C2D_SceneBegin(bot);
		draw_menu_bg();
		draw_screen();
		dialog_draw();
		frame_end();
	}
	if (g_dlg.open)
		dialog_pop();
	return alive ? next : NULL;
}

// ---- MU_OnlineGameModeSelect.fng: the rooms in range ----

static void ol_rooms_draw(void) {
	char b[40];
	for (int r = 0; r < OL_LIST_ROWS; r++) {
		snprintf(b, sizeof b, "RoomName_DATA%02d", r + 1);
		const int nm = fe_find_object(fe_hash_upper(b));
		snprintf(b, sizeof b, "PlayersRoom_DATA%02d", r + 1);
		const int pl = fe_find_object(fe_hash_upper(b));
		if (r < s_ol.numRooms) {
			const char* f = qr_lang(0xD1FC4E37u);  // "%s's room"
			char t[64];
			snprintf(t, sizeof t, f && strstr(f, "%s") ? f : "%s", s_ol.rooms[r].name);
			fe_printf_at(nm, "%s", t);
			fe_printf_at(pl, "%d/%d", s_ol.rooms[r].consoles, s_ol.rooms[r].maxConsoles);
		} else {
			fe_printf_at(nm, "%s", "");
			fe_printf_at(pl, "%s", "");
		}
	}
	if (s_ol.numRooms) {
		if (s_ol.roomCur >= s_ol.numRooms)
			s_ol.roomCur = s_ol.numRooms - 1;
		snprintf(b, sizeof b, "RoomName_DATA%02d", s_ol.roomCur + 1);
		fes_set_current_button(&g_fes, fe_find_object(fe_hash_upper(b)));
	}
}

static void ol_scan(void) {
	LanServer s[LAN_SCAN_MAX];
	const int n = lanlobby_scan(&g_lan, s, LAN_SCAN_MAX);
	const int was = s_ol.numRooms;
	s_ol.numRooms = n > 0 ? (n > OL_LIST_ROWS ? OL_LIST_ROWS : n) : 0;
	if (n > 0)
		memcpy(s_ol.rooms, s, sizeof(LanServer) * (size_t)s_ol.numRooms);
	if (s_ol.numRooms != was)
		ulog("Online: %d room(s) in range", s_ol.numRooms);
	ol_rooms_draw();
	s_ol.scanAt = osGetTime();
}

// Into a room: hosting one (scan < 0) or joining the scan's. False when it did not work.
static bool ol_enter_room(int scanIndex, C3D_RenderTarget* top, C3D_RenderTarget* bot) {
	s_ol.lost = s_ol.up = s_ol.go = false;
	s_ol.refused = s_ol.closed = 0;
	const u32 now = (u32)osGetTime();
	if (scanIndex < 0) {
		if (!lanlobby_host(&g_lan, ol_name(), now)) {
			ulog("Online: Create Room -- the network would not start");
			return false;
		}
		ulog("Online: Create Room -- hosting \"%s\"", g_lan.serverName);
		return true;
	}
	if (!lanlobby_join_server(&g_lan, scanIndex, ol_name(), now)) {
		ulog("Online: the room would not connect");
		return false;
	}
	// The welcome: the room's lists, this console's id.
	const u64 t0 = osGetTime();
	while (aptMainLoop() && !s_ol.up && !s_ol.lost && osGetTime() - t0 < OL_JOIN_MS) {
		hidScanInput();
		fe_tick();
		frame_begin(top, bot);
		draw_backdrop();
		C2D_SceneBegin(bot);
		draw_menu_bg();
		draw_screen();
		frame_end();
	}
	if (!s_ol.up) {
		ulog("Online: no welcome from the room");
		lanlobby_leave_server(&g_lan);
		return false;
	}
	ulog("Online: in the room as console %d", g_lan.self);
	return true;
}

static const char* ol_rooms_run(C3D_RenderTarget* top, C3D_RenderTarget* bot) {
	if (!load_screen(OL_PKG_ROOMS))
		return OL_PKG_MENU;
	fe_set_language_at(fe_find_object(fe_hash_upper("GameMode_DATA")), 0x35A90A97u);  // UNRANKED
	layout_screen();
	g_optionCount = 0;
	s_ol.numRooms = 0;
	s_ol.roomCur = 0;
	ol_rooms_draw();
	gm_push();
	gm_send(GM_MSG_SHOW_PKG);
	gm_send(GM_MSG_HIDE_STATS);
	ulog("Online: MU_OnlineGameModeSelect.fng");
	s_ol.scanAt = 0;
	const char* next = NULL;
	bool alive = false;
	while (!next && (alive = aptMainLoop())) {
		hidScanInput();
		const u32 raw = fe_keys_down();
		fe_tick();
		const u32 down = g_dlg.open ? 0 : raw;
		if (g_dlg.open)
			dialog_frame(raw);
		if (!g_dlg.open && osGetTime() - s_ol.scanAt >= OL_SCAN_MS)
			ol_scan();
		if (s_ol.numRooms && (down & (KEY_UP | KEY_DOWN))) {
			s_ol.roomCur = (s_ol.roomCur + ((down & KEY_DOWN) ? 1 : s_ol.numRooms - 1)) % s_ol.numRooms;
			ol_rooms_draw();
			fesound_event((down & KEY_DOWN) ? FE_SOUND_MENU_DOWN : FE_SOUND_MENU_UP);
		}
		if ((down & KEY_A) && s_ol.numRooms) {
			fesound_event(FE_SOUND_MENU_SELECT);
			const LanServer* r = &s_ol.rooms[s_ol.roomCur];
			if (r->consoles >= r->maxConsoles)
				ol_note(0x97A7C4AAu);  // "Sorry, the room is full."
			else if (ol_enter_room(r->scanIndex, top, bot))
				next = OL_PKG_ROOM;
			else
				ol_note(0xC09B7C5Au);  // "The room ... no longer exists."
		} else if (down & (KEY_X | KEY_SELECT)) {  // the footer's SELECT Create Room; X too
			fesound_event(FE_SOUND_MENU_SELECT);
			if (ol_enter_room(-1, top, bot))
				next = OL_PKG_ROOM;
			else
				ol_note(0x320BC274u);  // "Connection lost."
		} else if (down & KEY_B) {
			fesound_event(FE_SOUND_MENU_BACK);
			lanlobby_leave_server(&g_lan);  // the scan's network down
			next = OL_PKG_MENU;
		} else if (down & KEY_ZL) {
			screen_help(OL_PKG_ROOMS);
		}
		frame_begin(top, bot);
		draw_backdrop();
		C2D_SceneBegin(bot);
		draw_menu_bg();
		draw_screen();
		dialog_draw();
		frame_end();
	}
	if (g_dlg.open)
		dialog_pop();
	return alive ? next : NULL;
}

// ---- MU_OnlineGameRoom.fng and the game's details over it ----

// What the room shows, hashed (FNV-1a): the rows and the details are drawn again when it moves.
static u32 ol_mix(u32 h, const void* p, size_t n) {
	const u8* b = (const u8*)p;
	while (n--)
		h = (h ^ *b++) * 16777619u;
	return h;
}

static u32 ol_lists_sig(void) {
	u32 h = 2166136261u;
	h = ol_mix(h, g_lan.games, sizeof g_lan.games);
	h = ol_mix(h, &g_lan.numGames, sizeof g_lan.numGames);
	h = ol_mix(h, g_lan.name, sizeof g_lan.name);
	h = ol_mix(h, &g_lan.present, sizeof g_lan.present);
	h = ol_mix(h, &g_lan.inGame, sizeof g_lan.inGame);
	h = ol_mix(h, &s_ol.box, sizeof s_ol.box);
	h = ol_mix(h, &s_ol.boxJoin, sizeof s_ol.boxJoin);
	return h;
}

// The room's rows: the consoles in it, by id.
static int ol_room_consoles(int* out) {
	int n = 0;
	for (int c = 0; c < LAN_CONSOLES && n < OL_ROOM_ROWS; c++)
		if (g_lan.present & (1u << c))
			out[n++] = c;
	return n;
}

static void ol_room_draw(void) {
	int con[OL_ROOM_ROWS];
	const int n = ol_room_consoles(con);
	if (s_ol.row >= n)
		s_ol.row = n ? n - 1 : 0;
	char b[40];
	for (int r = 0; r < OL_ROOM_ROWS; r++) {
		const bool on = r < n;
		const int c = on ? con[r] : -1;
		const LanGame* g = on ? ol_game_of_creator(c) : NULL;
		snprintf(b, sizeof b, "PlayersName_DATA_%02d", r + 1);
		fe_printf(fe_hash_upper(b), "%s", on ? g_lan.name[c] : "");
		snprintf(b, sizeof b, "CarName_DATA_%02d", r + 1);
		fe_printf(fe_hash_upper(b), "%s", on && c == g_lan.self ? ol_own_car() : "");
		snprintf(b, sizeof b, "NumberOfPlayers_DATA_%02d", r + 1);
		if (g)
			fe_printf(fe_hash_upper(b), "%d/%d", ol_count_bits(g->members), g->set.maxPlayers);
		else
			fe_printf(fe_hash_upper(b), "%s", "");
		// Generic_DATA is the CAR column's other content (retail swaps the two); the mode is the
		// header strip's here.
		snprintf(b, sizeof b, "Generic_DATA_%02d", r + 1);
		fe_set_visible(fe_hash_upper(b), false);
		snprintf(b, sizeof b, "HighLight_%02d", r + 1);
		fe_set_visible(fe_hash_upper(b), on && r == s_ol.row);
	}
	// LOBBY TYPE GROUP's title (retail's lobby filter, set at run time): here the highlighted
	// row's game, its mode, or "Waiting for players..." when it has none.
	// Blank under the box, whose own title sits over it.
	const LanGame* hg = s_ol.row < n ? ol_game_of_creator(con[s_ol.row]) : NULL;
	const u32 hl = s_ol.box ? 0 : hg ? ol_mode_label(hg->set.mode) : 0xA8F7BF1Bu;
	fe_printf(fe_hash_upper("NumberOfPlayers_Title"), "%s", hl && qr_lang(hl) ? qr_lang(hl) : "");
	layout_screen();
}

static bool ol_room_enter(void) {
	if (!load_screen(OL_PKG_ROOM))
		return false;
	static const char* const k_hide[] = {
		"CHAT TITLE GROUP", "CHAT WINDOW GROUP", "Chat_Input_Region", "ChatBacking01", "ChatBacking02",
		"ChatBacking03", "ChatBacking04", "Chat_Input", "Rep_Title", "Disc_Title", "Connection_Title",
		// the footer's X Keyboard (the chat's)
		"ConduitMdITC_TT14i(165)", "ConduitMdITC_TT14i(166)",
	};
	for (size_t k = 0; k < sizeof k_hide / sizeof k_hide[0]; k++)
		fe_set_visible(fe_hash_upper(k_hide[k]), false);
	char b[40];
	for (int r = 1; r <= OL_ROOM_ROWS; r++) {
		snprintf(b, sizeof b, "Ping_Group_%02d", r);
		fe_set_visible(fe_hash_upper(b), false);
		snprintf(b, sizeof b, "Rep_DATA_%02d", r);
		fe_set_visible(fe_hash_upper(b), false);
		snprintf(b, sizeof b, "DISC_DATA_%02d", r);
		fe_set_visible(fe_hash_upper(b), false);
	}
	fe_set_language_at(fe_find_object(fe_hash_upper("RaceMode_Area_Title_2")), 0xF4CA33B4u);  // UNRANKED GAME
	const char* f = qr_lang(0xD1FC4E37u);  // "%s's room"
	char t[64];
	snprintf(t, sizeof t, f && strstr(f, "%s") ? f : "%s", g_lan.serverName);
	fe_printf(fe_hash_upper("RaceMode_Area_Title"), "%s", t);
	// Generic_DATA's column (the CAR column's other content) is not used; its title's "CAR" is
	// CarName_Title's already.
	fe_set_visible(fe_hash_upper("Generic_Title"), false);
	g_optionCount = 0;
	s_ol.row = 0;
	ol_room_draw();
	gm_push();
	gm_send(GM_MSG_SHOW_PKG);
	gm_send(GM_MSG_HIDE_STATS);
	ulog("Online: MU_OnlineGameRoom.fng, %s's room, %d console(s), car \"%s\" (handle %08lx)", g_lan.serverName,
		ol_count_bits(g_lan.present), ol_own_car(), (unsigned long)rd32le(g_userProfile.state + UP_S_CARDB));
	return true;
}

static void ol_box_draw(void) {
	const LanGame* g = lanlobby_game(&g_lan, s_ol.boxGame);
	g_layer = 1;
	char b[40];
	int order[LAN_CONSOLES], n = 0;
	if (g) {
		order[n++] = g->creator;
		for (int c = 0; c < LAN_CONSOLES; c++)
			if (c != g->creator && (g->members & (1u << c)))
				order[n++] = c;
	}
	for (int k = 0; k < 4; k++) {
		const int c = k < n ? order[k] : -1;
		snprintf(b, sizeof b, "PlayerName%02d", k + 1);
		fe_printf(fe_hash_upper(b), "%s", c >= 0 ? g_lan.name[c] : "");
		snprintf(b, sizeof b, "PlayerCarName%02d", k + 1);
		fe_printf(fe_hash_upper(b), "%s", c >= 0 && c == g_lan.self ? ol_own_car() : "");
		snprintf(b, sizeof b, "CarTitle%02d", k + 1);
		fe_set_visible(fe_hash_upper(b), c >= 0);
	}
	if (g) {
		fe_set_language_at(fe_find_object(fe_hash_upper("TrackNameData")), ol_track_name(&g->set));
		if (g->set.mode == QR_CIRCUIT || g->set.mode == QR_DRIFT || g->set.mode == QR_LAPKO)
			fe_printf(fe_hash_upper("LapsData"), "%d", g->set.laps);
		else
			fe_printf(fe_hash_upper("LapsData"), "%s", "1");
		const u32 ml = ol_mode_label(g->set.mode);
		if (ml)
			fe_set_language_at(fe_find_object(fe_hash_upper("GameOptionsTitle")), ml);
	}
	const int join = fe_find_object(fe_hash_upper("JoinGameTitle"));
	const bool creator = g && g->creator == g_lan.self && !s_ol.boxJoin;
	if (s_ol.boxJoin)
		fe_set_language_at(join, 0xCB006F6Cu);  // "Join Game"
	else if (g && g->countdown)
		fe_printf_at(join, "%d", g->countdown);
	else if (creator)
		fe_set_language_at(join, 0x4FC29DCAu);  // "Start Game"
	else
		fe_set_language_at(join, 0xA8F7BF1Bu);  // "Waiting for players..."
	fe_set_language_at(fe_find_object(fe_hash_upper("CancelGameTitle")), 0x49567BA9u);  // "Cancel"
	fes_set_current_button(&g_fes, fe_find_object(fe_hash_upper(s_ol.boxCur ? "CancelGameTitle" : "JoinGameTitle")));
	layout_screen();
	g_layer = 0;
}

static void ol_box_open(u8 game, bool join) {
	g_layer = 1;
	const bool ok = load_screen(OL_BOX);
	if (ok) {
		static const char* const k_hide[] = { "RepTitle%02d", "RepData%02d", "PingTitle%02d", "Ping_Group_%02d" };
		char b[40];
		for (size_t s = 0; s < sizeof k_hide / sizeof k_hide[0]; s++)
			for (int k = 1; k <= 4; k++) {
				snprintf(b, sizeof b, k_hide[s], k);
				fe_set_visible(fe_hash_upper(b), false);
			}
	}
	g_layer = 0;
	if (!ok)
		return;
	s_ol.box = true;
	s_ol.boxJoin = join;
	s_ol.boxGame = game;
	s_ol.boxCur = 0;
	ol_box_draw();
	ulog("Online: %s pushed, game %u (%s)", OL_BOX, game, join ? "join" : "in it");
}

static void ol_box_close(void) {
	if (!s_ol.box)
		return;
	g_layer = 1;
	free(g_screen);
	g_screen = NULL;
	g_layer = 0;
	s_ol.box = false;
}

// The box's buttons: 0 Join / Start, 1 Cancel.
static void ol_box_keys(u32 down) {
	const LanGame* g = lanlobby_game(&g_lan, s_ol.boxGame);
	if (down & (KEY_LEFT | KEY_RIGHT)) {
		s_ol.boxCur ^= 1;
		fesound_event((down & KEY_LEFT) ? FE_SOUND_MENU_LEFT : FE_SOUND_MENU_RIGHT);
		ol_box_draw();
	}
	int click = (down & KEY_A) ? s_ol.boxCur : -1;
	if (down & KEY_B)
		click = 1;
	if (click < 0)
		return;
	fesound_event(click ? FE_SOUND_MENU_BACK : FE_SOUND_MENU_SELECT);
	if (s_ol.boxJoin) {
		if (click == 0 && g) {
			s_ol.refused = 0;
			lanlobby_join_game(&g_lan, g->id, "");
			ulog("Online: Join Game %u", g->id);
		} else {
			ol_box_close();
		}
	} else if (click == 1) {
		ulog("Online: Cancel -- out of game %u", s_ol.boxGame);
		lanlobby_leave_game(&g_lan);
		ol_box_close();
	} else if (g && g->creator == g_lan.self && !g->countdown) {
		s_ol.refused = 0;
		lanlobby_start(&g_lan);
		ulog("Online: Start Game %u, %d racer(s)", g->id, ol_count_bits(g->members));
	}
}

// The room's frame: the lobby's events first.
static const char* ol_room_events(void) {
	if (s_ol.lost) {
		s_ol.lost = false;
		ol_box_close();
		lanlobby_leave_server(&g_lan);
		ol_note(0x172D3929u);  // "Lost Connection To Host"
		return OL_PKG_ROOMS;
	}
	if (s_ol.refused) {
		const LanResult r = (LanResult)(s_ol.refused - 1);
		s_ol.refused = 0;
		ol_box_close();
		ol_note(r == LAN_FULL ? 0x2FB9E887u           // "Sorry, this game is currently full."
		        : r == LAN_STARTED ? 0xBFDE26ECu      // "The host has already started this race!"
		        : r == LAN_NOT_ENOUGH ? 0x3FDE4E67u   // "There are not enough joined users ..."
		        : 0xD23A8F2Bu);                       // "The host has canceled this game ..."
		if (r == LAN_NOT_ENOUGH && g_lan.inGame)
			ol_box_open(g_lan.inGame, false);
	}
	if (s_ol.go) {
		s_ol.go = false;
		// The creator's game closes behind its GO, so a racer's LAN_GONE that came with it is
		// not a cancel.
		s_ol.closed = 0;
		const LanGo* go = lanlobby_go(&g_lan);
		ulog("Online: GO -- game %u, %d racers, mode %u, track %u, %u laps, seed %08lx", go->game, go->racers,
		     go->set.mode, go->set.track, go->set.laps, (unsigned long)go->seed);
		ol_box_close();
		lanlobby_leave_game(&g_lan);
		ol_note_text("PORT: the race over local wireless comes next (TASKS.md #96c).");
	}
	if (s_ol.closed) {
		const LanResult r = (LanResult)(s_ol.closed - 1);
		s_ol.closed = 0;
		if (s_ol.box && !s_ol.boxJoin) {
			ol_box_close();
			ol_note(r == LAN_REMOVED ? 0xD6A3D619u : 0xD23A8F2Bu);  // kicked / the host canceled
		}
	}
	if (g_lan.inGame && s_ol.box && s_ol.boxJoin) {
		s_ol.boxJoin = false;  // joined: the details stay as the game's
		s_ol.boxGame = g_lan.inGame;
	}
	return NULL;
}

static const char* ol_room_run(C3D_RenderTarget* top, C3D_RenderTarget* bot) {
	if (!ol_room_enter()) {
		lanlobby_leave_server(&g_lan);
		return OL_PKG_ROOMS;
	}
	// Back from Create Game: the details of the game made (OL_PKG_CREATE's).
	if (g_lan.inGame)
		ol_box_open(g_lan.inGame, false);
	const char* next = NULL;
	bool alive = false;
	u32 seen = 0;
	u8 seenPresent = 0xff;
	int seenGames = -1;
	while (!next && (alive = aptMainLoop())) {
		hidScanInput();
		const u32 raw = fe_keys_down();
		fe_tick();
		if (s_ol.box) {
			g_layer = 1;
			fe_tick();
			g_layer = 0;
		}
		next = ol_room_events();
		const u32 down = (g_dlg.open || next) ? 0 : raw;
		if (g_dlg.open)
			dialog_frame(raw);
		// The lists moved: the rows again (the details too).
		const u32 sig = ol_lists_sig();
		if (sig != seen) {
			seen = sig;
			if (g_lan.present != seenPresent || g_lan.numGames != seenGames)
				ulog("Online: the room: %d console(s), %d game(s)", ol_count_bits(g_lan.present), g_lan.numGames);
			seenPresent = g_lan.present;
			seenGames = g_lan.numGames;
			ol_room_draw();
			if (s_ol.box) {
				if (!lanlobby_game(&g_lan, s_ol.boxGame) && s_ol.boxJoin)
					ol_box_close();
				else
					ol_box_draw();
			}
		}
		if (s_ol.box) {
			ol_box_keys(down);
		} else if (down) {
			int con[OL_ROOM_ROWS];
			const int n = ol_room_consoles(con);
			if (n && (down & (KEY_UP | KEY_DOWN))) {
				s_ol.row = (s_ol.row + ((down & KEY_DOWN) ? 1 : n - 1)) % n;
				fesound_event((down & KEY_DOWN) ? FE_SOUND_MENU_DOWN : FE_SOUND_MENU_UP);
				ol_room_draw();
			}
			if ((down & KEY_A) && s_ol.row < n) {
				const LanGame* g = ol_game_of_creator(con[s_ol.row]);
				if (g && g->started) {
					ol_note(0xBFDE26ECu);
				} else if (g) {
					fesound_event(FE_SOUND_MENU_SELECT);
					ol_box_open(g->id, g_lan.inGame != g->id);
				}
			} else if (down & (KEY_X | KEY_SELECT)) {  // the footer's SELECT Create Game; X too
				fesound_event(FE_SOUND_MENU_SELECT);
				ulog("Online: Create Game -- the Quick Race screens in major mode 8");
				next = "MU_QuickRaceModeSelect.fng";
			} else if (down & KEY_B) {
				fesound_event(FE_SOUND_MENU_BACK);
				ulog("Online: out of the room");
				lanlobby_leave_server(&g_lan);
				next = OL_PKG_ROOMS;
			} else if (down & KEY_ZL) {
				screen_help(OL_PKG_ROOM);
			}
		}
		frame_begin(top, bot);
		draw_backdrop();
		C2D_SceneBegin(bot);
		draw_menu_bg();
		draw_screen();
		if (s_ol.box) {
			g_layer = 1;
			draw_screen();
			g_layer = 0;
		}
		dialog_draw();
		frame_end();
	}
	if (g_dlg.open)
		dialog_pop();
	ol_box_close();
	return alive ? next : NULL;
}

// Create Game's end (the options' accept, OL_PKG_CREATE): the game from the Quick Race options.
static void ol_create_from_qr(void) {
	const s32* o = g_qrOpts[g_qrRaceType];
	const u8* ti = ti_get((int)o[2]);
	LanSettings s;
	lanlobby_default_settings(&s, (u8)g_qrRaceType, (u16)o[2], ti ? ti_point_to_point(ti) : 0);
	s.reverse = o[3] ? 1 : 0;
	if (g_qrRaceType == QR_CIRCUIT || g_qrRaceType == QR_DRIFT)
		s.laps = (u8)o[4];
	s.traffic = g_qrRaceType == QR_DRIFT ? 0 : (u8)o[6];
	s.maxPlayers = LAN_CONSOLES;
	s_ol.refused = 0;
	lanlobby_create(&g_lan, &s, "");
	lanlobby_set_car(&g_lan, 0);
	ulog("Online: Create Game -- mode %u, track %u%s, %u laps, traffic %u", s.mode, s.track, s.reverse ? " reverse" : "",
	     s.laps, s.traffic);
	// The server's answer: in the game, before the room opens its details.
	const u64 t0 = osGetTime();
	while (!g_lan.inGame && !s_ol.refused && !s_ol.lost && osGetTime() - t0 < 2000 && aptMainLoop()) {
		ol_pump();
		svcSleepThread(16 * 1000000LL);
	}
}

// MU_Main's PLAY ONLINE: the screens by package name until one goes back to the main menu.
// False when the app is closing.
static bool run_online(C3D_RenderTarget* top, C3D_RenderTarget* bot) {
	if (!g_qrOptsReset)
		qr_reset_options();
	ol_init();
	const int was = g_majorMode;
	g_majorMode = 8;
	const char* pkg = OL_PKG_MENU;
	bool alive = true;
	while (alive) {
		ulog("Online: %s", pkg);
		const char* next = NULL;
		if (strcmp(pkg, OL_PKG_MENU) == 0) {
			s_ol.selectCarOnly = false;
			next = ol_menu_run(top, bot);
		} else if (strcmp(pkg, "OL:OPTIONS") == 0) {
			alive = run_options(top, bot);
			next = OL_PKG_MENU;
			g_majorMode = 8;
		} else if (strcmp(pkg, OL_PKG_ROOMS) == 0) {
			next = ol_rooms_run(top, bot);
		} else if (strcmp(pkg, OL_PKG_ROOM) == 0) {
			next = ol_room_run(top, bot);
		} else if (strcmp(pkg, OL_PKG_CREATE) == 0) {
			if (g_lan.on)
				ol_create_from_qr();
			next = g_lan.on ? OL_PKG_ROOM : OL_PKG_ROOMS;
		} else if (strcmp(pkg, "MU_QuickRaceModeSelect.fng") == 0 || strcmp(pkg, "MU_QuickRaceCarSelect.fng") == 0 ||
		           strcmp(pkg, "MU_QuickRaceTrackSelect.fng") == 0) {
			// Create Game (in the room), or SELECT CAR alone. The room's link keeps up: ol_pump in
			// frame_end.
			bool ok;
			if (pkg[12] == 'M') {
				ok = qrm_enter();
				alive = ok ? qr_loop(top, bot, qrm_message, qrm_keys) : true;
			} else if (pkg[12] == 'C') {
				ok = qrc_enter();
				alive = ok ? qr_loop(top, bot, qrc_message, qrc_keys) : true;
				if (ok)
					gm_send(GM_MSG_LOGO_OFF);
			} else {
				ok = qrt_enter();
				alive = ok ? qr_loop(top, bot, qrt_message, qrt_keys) : true;
			}
			next = ok ? s_qr.next : NULL;
			if (s_ol.selectCarOnly) {
				// The car chosen (accept) or not (back): the online menu again.
				if (!next || strcmp(next, "MU_QuickRaceCarSelect.fng") != 0)
					next = OL_PKG_MENU;
			} else if (!next || strcmp(next, "MU_Main.fng") == 0 || s_ol.lost) {
				next = g_lan.on ? OL_PKG_ROOM : OL_PKG_ROOMS;  // back out of Create Game
			}
		} else if (strcmp(pkg, "MU_Garage.fng") == 0) {
			const char* to = NULL;
			alive = run_parts_browser(top, bot, &to);
			next = to ? to : OL_PKG_MENU;
		} else {
			break;  // MU_Main.fng
		}
		if (!next)
			alive = false;
		pkg = next;
	}
	if (g_lan.on)
		lanlobby_leave_server(&g_lan);
	g_majorMode = was;
	return alive;
}

// ---- Underground (the career) ------------------------------------------------------------------
// GC Speed.elf. MU_Main's Underground (0xD7BA6011, GameMainMenuScreen::NotificationMessage
// 0x800c1198): major mode 1, then MU_UG_Explained.fng until event 0 (or 0x71) is won, else
// MU_UG_UndergroundMenu.fng. The screens:
//   UndergroundExplained 0x800c1884: accept resets the career, CommitEnterEvent(0) and the
//     opening movie (MU_UG_NewCareerFMV.fng); back to MU_Main.
//   UndergroundNewCareerFMV 0x800f5b98 / 0x800f5d90: the event's movie (EventDesc +0xac), "04_GUM_s"
//     before the first Customize, or a map pre-movie; its end starts the race, opens the parts
//     browser or goes back to the map's briefing.
//   RaceStarter::StartUndergroundModeRace 0x800c4768: TheRaceParameters from the EventDesc, the
//     player's car (the career car, or event 0's preset), AddAIOpponentCars' career branch
//     (opponents.c), AddTrafficCars, SwapAICarOutOfPlayersPosition.
//   After the race: NotifyExitRaceToFrontend 0x800b8ad4 (CommitWin / CommitLose) and
//     CalculateFirstFrontendScreenToSeeAfterQuitRace 0x800b8564.
//   UndergroundNewCareerExtroFMV 0x800f5ed8 / 0x800f60b0: the win ("%s_S" / "%s_E" for event 0)
//     or lose movie, then ChooseCareerCar, the map or the menu.
//   ChooseCareerCarScreen 0x800d27b4..0x800d2eb4, CommitChooseCareerCar 0x801b7a78.
//   UndergroundMenuScreen 0x800f8274..0x800f8858.
//   UndergroundMapScreen 0x800d2fc4..0x800d37ac and UndergroundBriefScreen 0x800d3be0..0x800d472c
//     (pushed over the map).
// FERaceEvent's event is s_ug.event here (DAT_8033c50c / DAT_8032bf6c's +0x589c), the difficulty
// s_ug.diff (DAT_80323a04).
// Not yet: speech (pre-race, history flags), game tips, the safety event, tournaments (only their
// first race runs), the time trial's timer, the rank / stats / magazine screens, the Samantha and
// magazine Giveth screens, the profile save dialog (Save autosaves).

#define UG_MAIN_BUTTON 0xD7BA6011u  // MU_Main's Underground
#define UG_PKG_RACE "UG:RACE"        // PORT: the state machine's race step (StartUndergroundModeRace)

static struct {
	int event;               // the current event's number
	int diff;                // DAT_80323a04: 0 easy, 1 medium, 2 hard
	bool customizeFmv;       // r13 -0x72d8: the first Customize's movie
	int mapPreMovie;         // r13 -0x72d4: an event's pre-movie from the map (0 none)
	u32 menuButton;          // r13 -0x72cc
	bool okShown;            // r13 -0x72c8: event 0x71's dialog
	bool won;                // HasEventBeenWon of the last race
} s_ug = { 0, 1, false, 0, 0xD6D4315Du, false, false };

static u8* ug_career(void) {
	return g_userProfile.state + UP_S_CAREER;
}

// ---- the front end's speech (fespeech.c) ----

static void ug_speak(int layer, int ev, int a, int b) {
	fespeech_play(ev, a, b);
	s_speechLayer = layer;
}

// FECareerManager +0x13a4: RecordHistory 0x801b7cbc / HasDoneSomething 0x801b7ccc.
static bool ug_history_done(u32 flag) {
	return (rd32le(ug_career() + 0x13a4) & flag) != 0;
}

// History2SpeechMap 0x802bc1f0 (GetSpeechForHistoryFlag 0x800dbf30): the flag's speech event.
static int ug_history_speech(u32 flag) {
	static const u32 k[25][2] = {
		{ 0x1, 62 }, { 0x2, 77 }, { 0x4, 63 }, { 0x8, 74 }, { 0x10, 84 }, { 0x20, 68 }, { 0x40, 64 },
		{ 0x80, 69 }, { 0x100, 70 }, { 0x200, 73 }, { 0x400, 79 }, { 0x800, 80 }, { 0x1000, 82 },
		{ 0x2000, 83 }, { 0x4000, 88 }, { 0x8000, 67 }, { 0x10000, 71 }, { 0x20000, 72 }, { 0x40000, 75 },
		{ 0x80000, 76 }, { 0x100000, 78 }, { 0x200000, 65 }, { 0x400000, 66 }, { 0x800000, 85 },
		{ 0x1000000, 81 },
	};
	for (int i = 0; i < 25; i++)
		if (k[i][0] == flag)
			return (int)k[i][1];
	return -1;
}

// Not done yet: say the flag's line and RecordHistory (the save keeps it).
static bool ug_history_play(int layer, u32 flag) {
	const int sp = ug_history_speech(flag);
	if (ug_history_done(flag) || sp < 0)
		return false;
	ug_speak(layer, sp, -1, -1);
	u8* c = ug_career();
	wr32le(c + 0x13a4, rd32le(c + 0x13a4) | flag);
	ulog("history speech: flag 0x%lx -> event %d", (unsigned long)flag, sp);
	return true;
}

// SoundImplementer::PlaySpecialSound 0x800dbfa8 (0, the screen opened): in the Underground
// (IsHistorySpeechIgnoringScreen 0x800db990: not the tuner or ChooseCareerCar, which say their own),
// the screen's history flag (Pkg2HistorySoundMap 0x8033f57c, built by the static init 0x800dc118;
// GetHistoryFlagForScreen 0x800dbefc: the first match) when not yet done.
static void ug_screen_speech(const char* name) {
	static const struct {
		const char* pkg;
		u32 flag;
	} k[] = {
		{ "MU_GarageAccessoriesCategory.fng", 0x1 }, { "MU_GarageRimsBrandBrowser.fng", 0x2 },
		{ "MU_GaragePartsCategoryVisual.fng", 0x4 }, { "MU_GaragePaintMod.fng", 0x8 },
		{ "MU_GarageVinylLayerV2.fng", 0x10 }, { "MU_GarageDecals_Zone.fng", 0x20 },
		{ "MU_GaragePerformanceTuner.fng", 0x40 }, { "MU_Garage.fng", 0x8000 },
		{ "MU_UG_MagazineScreen.fng", 0x10000 }, { "MU_UG_MapScreen.fng", 0x20000 },
		{ "MU_GaragePerformanceCategory.fng", 0x40000 }, { "MU_UG_RankScreen.fng", 0x80000 },
		{ "MU_UG_StatsScreen.fng", 0x100000 }, { "MU_UG_ChooseCareerCar.fng", 0x200000 },
		{ "MU_GaragePartsChooseVisual.fng", 0x800000 }, { "MU_UG_TradeCareerCar.fng", 0x1000000 },
	};
	if (!underground_mode() || strcmp(name, "MU_GaragePerformanceTuner.fng") == 0 ||
	    strcmp(name, "MU_UG_ChooseCareerCar.fng") == 0)
		return;
	for (size_t i = 0; i < sizeof k / sizeof k[0]; i++)
		if (strcmp(name, k[i].pkg) == 0) {
			ug_history_play(g_layer, k[i].flag);
			return;
		}
}

// Event2SpeechMap_PreRace 0x802bbfd0 (GetPreRaceSpeech 0x800dbc6c, 0x2d pairs; PlayPreRaceSpeech
// 0x800dbe7c: true when a line played).
static bool ug_prerace_speech(int layer, int ev) {
	static const s8 k[45][2] = {
		{ 78, 13 }, { 27, 0 }, { 43, 1 }, { 57, 2 }, { 94, 3 }, { 110, 4 }, { 3, 6 }, { 13, 7 }, { 25, 8 },
		{ 57, 9 }, { 93, -1 }, { 109, 11 }, { 1, 14 }, { 16, 15 }, { 19, 16 }, { 45, 17 }, { 59, 18 },
		{ 59, 19 }, { 80, 20 }, { 95, 21 }, { 7, 23 }, { 26, 25 }, { 68, 52 }, { 85, 29 }, { 97, 31 },
		{ 4, 33 }, { 11, 34 }, { 21, 35 }, { 46, 36 }, { 62, 37 }, { 76, 38 }, { 32, 40 }, { 37, 41 },
		{ 75, 42 }, { 96, 43 }, { 107, 44 }, { 6, 46 }, { 15, 47 }, { 47, 52 }, { 112, 61 }, { 77, 59 },
		{ 29, 90 }, { 36, 91 }, { 79, 92 }, { 108, 93 },
	};
	if (ev < 1)
		return false;
	for (int i = 0; i < 45; i++)
		if (k[i][0] == ev) {
			if (k[i][1] < 0)
				return false;
			ug_speak(layer, k[i][1], -1, -1);
			return true;
		}
	return false;
}

// Event2SpeechMap_PostRaceResults 0x802bc138 (GetPostRaceSpeech_Results 0x800dbcc0, 0xf pairs).
static void ug_postrace_speech(int ev) {
	static const s8 k[15][2] = {
		{ 110, 5 }, { 109, 12 }, { 106, 22 }, { 107, 45 }, { 76, 39 }, { 19, 49 }, { 22, 50 }, { 42, 51 },
		{ 50, 54 }, { 63, 55 }, { 65, 56 }, { 67, 57 }, { 73, 58 }, { 108, 94 }, { 59, 19 },
	};
	if (ev < 0)
		ev = s_ug.event;
	if (ev < 1)
		return;
	for (int i = 0; i < 15; i++)
		if (k[i][0] == ev) {
			ug_speak(g_layer, k[i][1], -1, -1);
			return;
		}
}

// GetJunkmanRewardSpeech 0x800d5294.
static int ug_junkman_reward_speech(int ev) {
	switch (ev) {
	case 7: return 0x18;
	case 0x1a: return 0x1a;
	case 0x44: return 0x1c;
	case 0x55: return 0x1e;
	case 0x61: return 0x20;
	default: return -1;
	}
}

// GetSamanthaRewardSpeech 0x800d5bb4.
static int ug_samantha_reward_speech(int ev) {
	switch (ev) {
	case 0xf: return 0x30;
	case 0x2f: return 0x35;
	case 0x44: return 0x35;
	case 0x4d: return 0x3c;
	default: return -1;
	}
}

// GetMagazineSpeechIx 0x800d3a6c.
static int ug_magazine_speech_ix(int ev) {
	switch (ev) {
	case 0x13: return 0xb;
	case 0x19: return 2;
	case 0x25: return 0x23;
	case 0x28: return 0xd;
	case 0x37: return 0x22;
	case 0x3b: return 0xc;
	case 0x56: return 0xd;
	case 0x66: return 0x25;
	case 0x70: return 0x11;
	default: return 0;
	}
}

// IsMagazineEvent 0x800b8520: a reward (+0x38, 0xc each, +0x74 of them) of type 1.
static bool ug_is_magazine_event(const u8* d) {
	const int n = (int)rd32le(d + 0x74);
	for (int i = 0; i < n && i < 5; i++)  // 5 rewards: the count follows them
		if (rd32le(d + 0x38 + i * 0xc) == 1)
			return true;
	return false;
}

static float ug_rdf(const u8* p) {
	float f;
	const u32 v = rd32le(p);
	memcpy(&f, &v, 4);
	return f;
}

// ShouldShowPreMovieInMap 0x800d3740.
static bool ug_premovie_in_map(int ev) {
	return ev == 7 || ev == 0xf || ev == 0x5c;
}

static void ug_autosave(const char* why) {
	const bool ok = up_write_autosave(&g_userProfile);
	ulog("Underground: profile autosave %s (%s)", ok ? "written" : "FAILED", why);
}

// A career movie screen: MOVIES/<name>.MAD over the whole top screen (the clips' letterbox is 32
// rows at the top and bottom: tools/mad_check.py --bars on 01_DAY, 02_FAN_s/_e, 04_GUM_s).
static bool ug_play_movie(const char* screen, const char* name, C3D_RenderTarget* top, C3D_RenderTarget* bot) {
	static char file[64];
	snprintf(file, sizeof file, "MOVIES/%s.MAD", name);
	const MovieScreen m = { screen, file, 32, 32, true, false, 0 };
	ulog("%s: movie %s", screen, name);
	return run_movie_screen(&m, top, bot);
}

// ---- UndergroundExplained ----

static void ugx_message(u32 msg, int from) {
	(void)from;
	if (msg == QR_MSG_ACCEPT || msg == QR_MSG_PAD_ACCEPT) {
		// EnableDDayGameTips (not yet), Reset, CommitEnterEvent(0), the movie.
		career_reset_public(ug_career());
		s_ug.event = 0;
		career_commit_enter(ug_career(), 0);
		ulog("UndergroundExplained: a new career -- event 0 entered, MU_UG_NewCareerFMV.fng");
		s_qr.next = "MU_UG_NewCareerFMV.fng";
	} else if (msg == QR_MSG_BACK) {
		s_qr.next = "MU_Main.fng";
	}
}

static void ugx_keys(u32 down) {
	if (down & KEY_A) {
		fesound_event(FE_SOUND_MENU_SELECT);
		ugx_message(QR_MSG_ACCEPT, -1);
	}
	if (down & KEY_B) {
		fesound_event(FE_SOUND_MENU_BACK);
		ugx_message(QR_MSG_BACK, -1);
	}
	if (down & KEY_ZL)
		screen_help("MU_UG_Explained.fng");
}

// ---- UndergroundNewCareerFMV / ExtroFMV ----

// The ctor 0x800f5b98 and the movie's end (0xC3960EB9) or accept (0x406415E3), 0x800f5d90.
static const char* ug_new_career_fmv(C3D_RenderTarget* top, C3D_RenderTarget* bot, bool* alive) {
	hbb_pop();
	gm_pop();
	const u8* d = career_event_desc(s_ug.event);
	char name[16] = "";
	if (s_ug.customizeFmv)
		snprintf(name, sizeof name, "04_GUM_s");
	else if (s_ug.mapPreMovie) {
		const u8* pd = career_event_desc(s_ug.mapPreMovie);
		if (pd && pd[0xac])
			snprintf(name, sizeof name, "%.12s", (const char*)pd + 0xac);
	} else if (d && d[0xac])
		snprintf(name, sizeof name, "%.12s", (const char*)d + 0xac);
	*alive = name[0] ? ug_play_movie("MU_UG_NewCareerFMV.fng", name, top, bot) : true;
	if (s_ug.customizeFmv) {
		// LaunchPartsBrowser(1, the career, ..., "MU_Garage.fng", back "MU_UG_UndergroundMenu.fng").
		s_ug.customizeFmv = false;
		launch_parts_browser(1, ug_career(), "MU_UG_UndergroundMenu.fng");
		return "MU_Garage.fng";
	}
	if (s_ug.mapPreMovie) {
		// 0xAABBDDCC to the map: MU_HorizontalBrowserBack.fng and the briefing.
		s_ug.mapPreMovie = 0;
		return "MU_UG_MapScreen.fng:brief";
	}
	return UG_PKG_RACE;
}

// The ctor 0x800f5ed8 and NotificationMessage 0x800f60b0.
static const char* ug_extro_fmv(C3D_RenderTarget* top, C3D_RenderTarget* bot, bool* alive) {
	gm_pop();
	hbb_pop();
	const u8* d = career_event_desc(s_ug.event);
	const u8* career = ug_career();
	char name[24] = "";
	if (d) {
		char base[13];
		if (s_ug.won) {
			snprintf(base, sizeof base, "%.12s", (const char*)d + 0xc4);
			if (s_ug.event == 0)
				snprintf(name, sizeof name, career[0x1384] == 0 ? "%s_S" : "%s_E", base);
			else
				snprintf(name, sizeof name, "%s", base);
		} else {
			snprintf(base, sizeof base, "%.12s", (const char*)d + 0xb8);
			snprintf(name, sizeof name, "%s", base);
		}
	}
	*alive = name[0] ? ug_play_movie("MU_UG_NewCareerExtroFMV.fng", name, top, bot) : true;
	if (s_ug.event == 0)
		return career[0x1384] == 0 ? "MU_UG_ChooseCareerCar.fng" : "MU_UG_MapScreen.fng";
	return "MU_UG_UndergroundMenu.fng";
}

// ---- The race (StartUndergroundModeRace) ----

static int event_visual_unique(const u8* d); // UndergroundSamanthaGiveth's, below

// CalculateFirstFrontendScreenToSeeAfterQuitRace 0x800b8564, quit type 0.
static const char* ug_after_race(void) {
	const u8* d = career_event_desc(s_ug.event);
	if (!d)
		return "MU_UG_UndergroundMenu.fng";
	if (s_ug.event == 0)
		return s_ug.won ? "MU_UG_NewCareerExtroFMV.fng" : "MU_Main.fng";
	const int kind = (int)rd32le(d + 4);
	if (s_ug.won && kind == 2)
		return "MU_UG_JunkmanGiveth.fng";
	if (s_ug.won && kind == 3 && event_visual_unique(d) >= 0)
		return "MU_UG_SamanthaGiveth.fng";
	if ((s_ug.won && d[0xc4]) || (!s_ug.won && d[0xb8]))
		return "MU_UG_NewCareerExtroFMV.fng";
	if (s_ug.won && (ug_is_magazine_event(d) || mag_task_won_not_viewed(ug_career())))
		return "MU_UG_MagazineGiveth.fng";
	return "MU_UG_UndergroundMenu.fng";
}

// StartUndergroundModeRace 0x800c4768's track: FERaceEvent +0x5860's {track, laps, direction}
// (GetTrackInfo; +0x6c the region, +0x69 point to point); the EventDesc's track t at +0x78 + t * 4.
static void ug_event_track(QrRaceEvent* ev, const u8* d, int t) {
	const u8* p = d + 0x78 + t * 4;
	ev->track = (s16)(p[0] | p[1] << 8);
	ev->laps = (s8)p[2];
	ev->direction = (s8)p[3];
	ev->trackInfo = ti_get(ev->track);
	ev->pointToPoint = ev->trackInfo ? ti_point_to_point(ev->trackInfo) : 0;
	ev->stream = ev->trackInfo ? ti_region(ev->trackInfo) : NULL;
}

// The track's traffic cars (none taken by the player's or an opponent's car type).
static void ug_event_traffic(QrRaceEvent* ev, const u8* info) {
	ev->numTraffic = 0;
	if (!ev->addTraffic)
		return;
	int taken[1 + OPP_MAX], nTaken = 0;
	taken[nTaken++] = (int)rd32le(info + 0xc50);
	for (int i = 0; i < ev->numOpponents; i++)
		taken[nTaken++] = ev->opponents[i].carType;
	ev->numTraffic = qr_add_traffic_cars(g_globalB, g_globalBLen, ev->trackInfo, ev->direction, ev->traffic, taken,
	                                     nTaken, ev->trafficCars);
}

// StartUndergroundModeRace 0x800c4768 and the race; then NotifyExitRaceToFrontend's commit.
// Returns the next package, NULL when the race could not load.
static const char* ug_run_race(void) {
	if (g_dbgCareerEvent > 0 && s_ug.event != 0 && career_event_desc(g_dbgCareerEvent)) {
		ulog("DebugCareerEvent: event %d runs instead of %d", g_dbgCareerEvent, s_ug.event);
		s_ug.event = g_dbgCareerEvent;
		g_dbgCareerEvent = 0;
		career_commit_enter(ug_career(), s_ug.event);
	}
	const u8* d = career_event_desc(s_ug.event);
	u8* career = ug_career();
	if (!d) {
		ulog("StartUndergroundModeRace: no event %d", s_ug.event);
		return "MU_UG_UndergroundMenu.fng";
	}
	const int type = (int)rd32le(d + 8), kind = (int)rd32le(d + 4);
	QrRaceEvent ev;
	memset(&ev, 0, sizeof ev);
	static const int k_qrType[6] = { QR_CIRCUIT, QR_DRAG, QR_SPRINT, QR_DRIFT, QR_CIRCUIT, QR_LAPKO };
	ev.raceType = type >= 0 && type < 6 ? k_qrType[type] : QR_CIRCUIT;
	// FERaceEvent +0x5860: the event's current track {track, laps, direction}.
	memset(&s_tourn, 0, sizeof s_tourn);
	int nTracks = (int)rd32le(d + 0x98);
	if (nTracks < 1)
		nTracks = 1;
	if (nTracks > TOURN_MAX)
		nTracks = TOURN_MAX;
	if (kind == 1) {  // SetEventDescription 0x801b7da4: the tracks, each state 1
		s_tourn.count = nTracks;
		for (int t = 0; t < nTracks; t++)
			s_tourn.state[t] = 1;
		ulog("StartUndergroundModeRace: a tournament of %d races", nTracks);
	}
	ug_event_track(&ev, d, 0);
	const u32 traffic = rd32le(d + 0x134);  // GetTrafficDensity 0x801b5800
	ev.traffic = traffic <= 3 ? (int)traffic : 0;
	ev.numPlayers = 1;
	ev.field44 = g_qrField44;
	ev.aiSkill = s_ug.diff;  // DAT_802f57f4
	ev.catchUp = 1;          // DAT_802f57f8
	ev.field18 = type == 4 ? 2 : type == 5 ? 3 : 1;
	ev.playerStart = 4;
	ev.player2Start = 3;
	ev.numAI = (int)rd32le(d + 0x128);
	if (type == 3)
		ev.numAI = 0;  // the drift: the leaderboard's racers 100..102 instead (drift_setup_board)
	ev.addAI = ev.numAI > 0;
	ev.addTraffic = type != 3;
	ev.transmission = g_qrTransmission;
	ev.cameraPov = k_optDriveCamPov[g_optDriveCam & 3];
	ev.drivingStyle = g_optStability;
	if (type == 4) {  // DAT_802f56f0 2; Timer::SetTime 0x8025e464 (x 4000 + 0.5) of +0x58b8 + difficulty
		const float secs = ug_rdf(d + 0x1c + s_ug.diff * 4);
		ev.goalTime = (int)(secs * 4000.0f + 0.5f);
		ulog("StartUndergroundModeRace: a time trial: a lap in %.2f s (%d ticks)", (double)secs, ev.goalTime);
	}
	// The player's car: the career car (FECarConfig::BuildRide), or the event's preset (+0xd0) with
	// DUMMY_SKIN1 / DUMMY_WHEEL1 (event 0's DDAY_INTEGRA).
	static u8 presetCfg[CP_CONFIG_SIZE];
	const u8* cfg = career;
	const u32 preset = rd32le(d + 0xd0);
	if (preset) {
		char car[32];
		const CarPart* parts[CP_NUM_SLOTS];
		if (cp_resolve_preset_hash(g_frontB, g_frontBLen, preset, car, parts)) {
			memset(presetCfg, 0, sizeof presetCfg);
			cp_fill_config(presetCfg, car, parts);
			presetCfg[0xc] = 0xff;
			cfg = presetCfg;
			ulog("StartUndergroundModeRace: the event's preset car 0x%08lx (%s)", (unsigned long)preset, car);
		} else
			ulog("StartUndergroundModeRace: preset 0x%08lx not in FRONTB -- the career car", (unsigned long)preset);
	}
	const u8* info = cp_car_type_info(g_globalB, g_globalBLen, rd32le(cfg + 8));
	ev.carHandle = rd32le(cfg + 0x344);
	ev.carConfig = cfg;
	ev.carName = info ? (const char*)info : NULL;
	ev.carTypeInfo = info;
	char pname[32];
	u32 pskin = 0, pwheel = 0;
	const bool haveParts = info && cp_resolve_config(g_globalB, g_globalBLen, cfg, 0, pname, ev.playerParts, &pskin,
	                                                 &pwheel);
	if (!haveParts) {
		ulog("StartUndergroundModeRace: no player car (type 0x%08lx)", (unsigned long)rd32le(cfg + 8));
		return "MU_UG_UndergroundMenu.fng";
	}
	ev.numOpponents = 0;
	if (ev.addAI)
		ev.numOpponents = career_add_ai_opponents(g_globalB, g_globalBLen, g_frontB, g_frontBLen, d, s_ug.diff, info,
		                                          cfg + 0x2e0, (const CarPart* const*)ev.playerParts, ev.opponents);
	ug_event_traffic(&ev, info);
	if (type == 3)  // TheRaceParameters +0xa8: EventDesc +0x13c [difficulty] (GC +0x130, 0x800c486c)
		drift_setup_board(&ev, info, cfg, d, s_ug.diff, ug_rdf(d + 0x13c + s_ug.diff * 4));
	// SwapAICarOutOfPlayersPosition 0x800c4c98: the opponent at the event's position (+0x138) takes
	// the player's, the player that one.
	const int swap = (int)rd32le(d + 0x138);
	for (int i = 0; i < ev.numOpponents; i++)
		if (ev.opponents[i].start == swap) {
			ev.opponents[i].start = ev.playerStart;
			ev.playerStart = (u8)swap;
			break;
		}
	ev.numDrivers = 0;
	ev.driverStart[ev.numDrivers++] = ev.playerStart;
	for (int i = 0; i < ev.numOpponents && ev.numDrivers < 8; i++)
		ev.driverStart[ev.numDrivers++] = (u8)ev.opponents[i].start;
	ulog("StartUndergroundModeRace: event %d (kind %d, type %d), track %d %s, %d laps, difficulty %d, %d opponents, "
	     "traffic %d, the player at %d", s_ug.event, kind, type, ev.track, ev.direction ? "reverse" : "forward", ev.laps,
	     s_ug.diff, ev.numOpponents, ev.traffic, ev.playerStart);
	g_raceNoResults = s_ug.event == 0;  // NeedToSeePostRaceResults: not for event 0
	g_postCareerKind = kind;
	g_postCareerEvent = s_ug.event;
	g_postCareerDiff = s_ug.diff;
	g_postWonLatch = false;
	s_tourn.active = kind == 1;
	int r;
	bool restart = false;
	for (;;) {
		s_raceFinishRank = 0;
		r = qr_run_race(&ev, cfg, restart);
		restart = true;
		if (r == QR_RACE_RESTART) {  // NotifyRestartCurrentRace 0x801b83dc: the track's state 2
			if (s_tourn.active)
				s_tourn.state[s_tourn.cur] = 2;
			continue;
		}
		if (s_tourn.active && (r == QR_RACE_RESTART_EVENT || r == QR_RACE_NEXT_RACE)) {
			const int from = s_tourn.cur;
			if (r == QR_RACE_RESTART_EVENT) {  // DoRestartEvent 0x800a78fc / NotifyRestartEvent 0x801b8424
				for (int t = 0; t < s_tourn.count; t++)
					s_tourn.state[t] = 1;
				s_tourn.cur = 0;
			} else {  // DoNextRaceInEvent 0x800a793c / NotifyChangeToNextRace 0x801b85a8 (PORT: no
				      // style points kept, so none committed)
				if (s_tourn.cur + 1 < s_tourn.count)
					s_tourn.cur++;
			}
			if (s_tourn.cur != from) {  // a new track: its own load (RCPostMessage 9)
				ug_event_track(&ev, d, s_tourn.cur);
				ug_event_traffic(&ev, info);
				restart = false;
			}
			ulog("Tournament: %s -> race %d of %d, track %d %s, %d laps",
			     r == QR_RACE_RESTART_EVENT ? "restart event" : "next race", s_tourn.cur + 1, s_tourn.count, ev.track,
			     ev.direction ? "reverse" : "forward", ev.laps);
			continue;
		}
		break;
	}
	g_raceNoResults = false;
	g_postCareerKind = -1;
	g_postCareerEvent = -1;
	g_postWonLatch = false;
	if (r == QR_RACE_FAILED) {
		s_tourn.active = false;
		ulog("StartUndergroundModeRace: the race did not load -- back to the menu");
		return "MU_UG_UndergroundMenu.fng";
	}
	// NotifyExitRaceToFrontend 0x800b8ad4: HasEventBeenWon (the player first; a tournament's:
	// every race finished and the player first in the standings).
	// A time trial (+0x58a4 4): the best lap set and under the time (stats +0x10 < DAT_802f56f4).
	if (s_tourn.active)
		s_ug.won = tourn_won();
	else if (ev.goalTime > 0)
		s_ug.won = s_raceBestLap != 0 && s_raceBestLap != RACE_TIMER_UNSET && s_raceBestLap < ev.goalTime;
	else
		s_ug.won = s_raceFinishRank == 1;
	if (ev.goalTime > 0)
		ulog("Underground: time trial: best lap %.2f s against %.2f s -- %s", (double)s_raceBestLap / 4000.0,
		     (double)ev.goalTime / 4000.0, s_ug.won ? "beaten" : "not beaten");
	if (s_tourn.active) {
		int order[RACE_MAX_CARS];
		tourn_standings(order);
		ulog("Tournament: left after race %d of %d: %d points, leader driver %d -- %s", s_tourn.cur + 1,
		     s_tourn.count, tourn_total(0), s_tourn.numDrivers > 0 ? order[0] : -1, s_ug.won ? "won" : "not won");
	}
	s_tourn.active = false;
	if (g_dbgCareerWin && !s_ug.won) {
		ulog("DebugCareerWin: finish rank %d counted as a win", s_raceFinishRank);
		s_ug.won = true;
	}
	if (s_ug.won) {
		const int purse = career_commit_win(career, s_ug.event);
		ulog("Underground: event %d won (purse %d)", s_ug.event, purse);
	} else {
		career_commit_lose(career, s_ug.event);
		ulog("Underground: event %d lost (finish rank %d)", s_ug.event, s_raceFinishRank);
	}
	career_recalculate_map_state(career);
	ug_autosave("after the race");
	return ug_after_race();
}

// ---- ChooseCareerCarScreen ----

#define UCC_MAX 0x23

static struct {
	TScroller ts;
	int type[UCC_MAX], count, cur;
	CarRide ride;
	bool commitWait;  // +0x84: the choice's speech (0x400000) playing; committed when it ends
} s_ucc;

// MakeRideFromCarType 0x800d2bf8: stock parts and the car's own paint (+0xc5c) in slot 0x1e.
static void ucc_preview(void) {
	const int t = s_ucc.type[s_ucc.cur];
	const u8* cti = cp_car_type_info_at(g_globalB, g_globalBLen, t);
	if (!cti)
		return;
	memset(&s_ucc.ride, 0, sizeof s_ucc.ride);
	s_ucc.ride.type = t;
	snprintf(s_ucc.ride.car, sizeof s_ucc.ride.car, "%s", (const char*)cti);
	ri_stock_parts(g_globalB, g_globalBLen, t, s_ucc.ride.ride);
	const CarPart* paint = cp_get_part(0, 0x1e, rd32le(cti + 0xc5c), NULL, CP_ANY_LEVEL);
	if (paint)
		s_ucc.ride.ride[0x1e] = paint;
	carloader_load(&s_ucc.ride);
	gm_set_ride(s_ucc.ride.ride, cti, NULL);
	miniworld_set_car_visible(true);
}

// Redraw 0x800d2e1c: "%s %d" of 0x4F4FCC33's text and the cost (+0xc7c); the secondary logo.
static void ucc_redraw(void) {
	const u8* cti = cp_car_type_info_at(g_globalB, g_globalBLen, s_ucc.type[s_ucc.cur]);
	if (!cti)
		return;
	fe_printf(0xD6CD544Eu, "%s %d", lang_text(0x4F4FCC33u), (int)rd32le(cti + 0xc7c));
	char b[64];
	snprintf(b, sizeof b, "SECONDARY_LOGO_%s", (const char*)cti);
	const int logo = fe_find_object(0xF80DBCAEu);
	if (logo >= 0)
		g_texSet[logo] = cp_hash(b);
}

static void ucc_commit(void);

static void ucc_message(u32 msg, int from) {
	(void)from;
	if (msg == CC_MSG_LEFT || msg == CC_MSG_RIGHT) {
		// ScrollCareerCars 0x800d2eb4: no wrap.
		const int was = s_ucc.cur;
		if (msg == CC_MSG_LEFT && s_ucc.cur > 0)
			s_ucc.cur--;
		else if (msg == CC_MSG_RIGHT && s_ucc.cur + 1 < s_ucc.count)
			s_ucc.cur++;
		if (s_ucc.cur == was)
			return;
		ucc_preview();
		ts_set_desired(&s_ucc.ts, (u32)s_ucc.type[s_ucc.cur]);
		ucc_redraw();
		fesound_event(msg == CC_MSG_LEFT ? FE_SOUND_BROWSER_LEFT : FE_SOUND_BROWSER_RIGHT);
	} else if (msg == QR_MSG_ACCEPT || msg == QR_MSG_PAD_ACCEPT) {
		if (!s_ucc.count || s_ucc.commitWait)
			return;
		// NotificationMessage 0x800d29a0: the first choice (0x200000 done, 0x400000 not) waits for
		// the intro's line to end, then says the choice's line (0x400000) and commits after it
		// (the tick, below; SetControlMask 0 meanwhile).
		if (ug_history_done(0x200000) && !ug_history_done(0x400000)) {
			if (fespeech_playing())
				return;
			if (ug_history_play(g_layer, 0x400000)) {
				s_ucc.commitWait = true;
				return;
			}
		}
		ucc_commit();
	} else if (msg == QR_MSG_TICK) {
		if (s_ucc.commitWait && !fespeech_playing()) {
			s_ucc.commitWait = false;
			ucc_commit();
		}
		static u64 last;
		const u64 now = osGetTime();
		const float dt = last ? (float)(now - last) / 1000.0f : 0.0f;
		last = now;
		ts_update(&s_ucc.ts, dt > 0.1f ? 0.1f : dt);
	}
}

// CommitChooseCareerCar, HideAllCars, the extro movie.
static void ucc_commit(void) {
	const int t = s_ucc.type[s_ucc.cur];
	const bool ok = career_commit_choose_car(ug_career(), t);
	ulog("ChooseCareerCarScreen: car type %d (%s) %s -- money %ld", t, s_ucc.ride.car,
	     ok ? "chosen" : "NOT chosen", (long)career_money());
	ug_autosave("the career car chosen");
	miniworld_set_car_visible(false);  // HideAllCars
	s_qr.next = "MU_UG_NewCareerExtroFMV.fng";
}

static void ucc_keys(u32 down) {
	if (s_ucc.commitWait)  // SetControlMask 0
		return;
	if (down & KEY_LEFT)
		ucc_message(CC_MSG_LEFT, -1);
	if (down & KEY_RIGHT)
		ucc_message(CC_MSG_RIGHT, -1);
	if (down & KEY_A) {
		fesound_event(FE_SOUND_MENU_SELECT);
		ucc_message(QR_MSG_ACCEPT, -1);
	}
}

// The ctor 0x800d27b4 and BuldCarList 0x800d2cb0: every CarTypeInfo that is selectable (+0x40), a
// player's car (+0xc54 == 0) and unlocked in the career. PORT: bList::Sort with SortCarList is
// approximated by the price (+0xc7c), then the car type.
static bool ucc_enter(void) {
	if (!load_screen("MU_UG_ChooseCareerCar.fng"))
		return false;
	memset(&s_ucc, 0, sizeof s_ucc);
	ts_init(&s_ucc.ts, "master_thumb", "thumb");
	const u8* career = ug_career();
	for (int t = 0; t < UCC_MAX; t++) {
		const u8* cti = cp_car_type_info_at(g_globalB, g_globalBLen, t);
		if (!cti || !cti[0x40] || rd32le(cti + 0xc54) != 0 || !career_is_car_unlocked(career, rd32le(cti + 0xd0)))
			continue;
		int k = s_ucc.count++;
		while (k > 0) {
			const u8* p = cp_car_type_info_at(g_globalB, g_globalBLen, s_ucc.type[k - 1]);
			if ((s32)rd32le(p + 0xc7c) <= (s32)rd32le(cti + 0xc7c))
				break;
			s_ucc.type[k] = s_ucc.type[k - 1];
			k--;
		}
		s_ucc.type[k] = t;
	}
	char order[300];
	int len = 0;
	order[0] = 0;
	for (int k = 0; k < s_ucc.count; k++) {
		const int t = s_ucc.type[k];
		const u8* cti = cp_car_type_info_at(g_globalB, g_globalBLen, t);
		const int o = ts_add_node(&s_ucc.ts, (u32)t, false, !(t >= 0x10 && t <= 0x13));
		char b[64];
		snprintf(b, sizeof b, "CARSELECT_MANUFACTURER_%s", (const char*)cti + 0xc0);
		if (o >= 0)
			g_texSet[o] = cp_hash(b);
		if (len < (int)sizeof(order) - 40)
			len += snprintf(order + len, sizeof(order) - (size_t)len, " %s(%d)", (const char*)cti,
			                (int)rd32le(cti + 0xc7c));
	}
	ulog("ChooseCareerCarScreen: %d cars:%s", s_ucc.count, order);
	if (!s_ucc.count)
		return false;
	ts_snap(&s_ucc.ts, (u32)s_ucc.type[0]);
	gm_push();
	ucc_preview();
	gm_send(GM_MSG_SHOW_PKG);
	miniworld_set_dramatic_mode(4);
	ucc_redraw();
	gm_send(GM_MSG_SHOW_STATS);
	gm_send(GM_MSG_LOGO_ON);
	ug_history_play(g_layer, 0x200000);  // the ctor's first-visit line
	return true;
}

// ---- UndergroundJunkmanGiveth (MU_UG_JunkmanGiveth.fng) ----
// GC Speed.elf: ctor 0x800d52f8, AddPickable 0x800d5558, ScrollPickables 0x800d55d0, RedrawHeading
// 0x800d57dc, MakeChoice 0x800d58e0, HideJunkman 0x800d594c, NotificationMessage 0x800d59b8,
// FindJunkmanGiveable 0x800d5258, LeaveUniqueRewardScreen 0x800d5824; FECareerManager::
// IsUniqueUnlocked 0x801b6e20 (IsUpgradeUnlocked(type, 4)), FECarConfig::IsUniqueInstalled 0x800ba17c
// / InstallUnique 0x800ba19c (the car config's JunkmanPart[path], +0x30c). A Junkman event won: the
// intro (Junkman's head and blurb) until accept, then a strip of the unique physics parts unlocked
// and not yet fitted; accept asks (GenericDialog 0x9DA49222), OK fits the part, autosaves and leaves.
// PORT: GetJunkmanRewardSpeech's speech not yet; the bars rate the preview ride (DAT_80341308's
// two-ride compare is not in the port's GarageMain).

#define JG_UPGRADE_NAME 0x0B7F2D7Cu  // JunkmanUpgradeName
#define JG_MSG_CHOSEN   0xF0AADEBBu  // the dialog's OK
#define JG_N 9

// JunkmanGiveables 0x802bbf08: {eUpgradeTypes, ePhysicsUpgradePath, the thumbnail, the name}.
static const struct { int type, path; u32 tex, name; } k_junkmanGiveables[JG_N] = {
	{ 0x10, 0, 0xEA57D2C4u, 0x658C4F84u }, { 0x11, 8, 0xBAA23A28u, 0x549C1021u },
	{ 0x12, 2, 0xC15C94E6u, 0xBCE3A657u }, { 0x13, 6, 0x01A29FFAu, 0xA4F13384u },
	{ 0x14, 7, 0x06E8E477u, 0x88243AA3u }, { 0x15, 1, 0x178475E7u, 0x674389A7u },
	{ 0x16, 3, 0x06EF789Cu, 0x0DB62DE8u }, { 0x17, 5, 0x502ABEEDu, 0xD3F2CF84u },
	{ 0x18, 4, 0x9701BDE4u, 0x49CB9B30u },
};

static struct {
	TScroller ts;    // +0x48 ("master_thumb", "car_thumb")
	int pick[JG_N];  // +0x40 the pickables (k_junkmanGiveables indices)
	int count, cur;  // +0x3c the current one
	bool intro;      // +0x90: the Junkman shown
	bool chosen;     // +0x84
	TradeRide car;   // the career car's ride
	bool carOk;
} s_jg;

static bool jg_installed(int path) {
	return rd32le(ug_career() + 0x30c + 4 * path) != 0;
}

// RedrawHeading: JunkmanUpgradeName in the current part's name.
static void jg_redraw(void) {
	if (s_jg.count)
		fe_set_language_at(fe_find_object(JG_UPGRADE_NAME), k_junkmanGiveables[s_jg.pick[s_jg.cur]].name);
}

// ScrollPickables' ride: BuildRide of the career car with the part's JunkmanPart set,
// RebuildPhysicsInfo, SetHypotheticalRide + PreviewHypothetical.
static void jg_preview(void) {
	if (!s_jg.count || !s_jg.carOk)
		return;
	u8 spec[RI_SPEC_SIZE];
	memcpy(spec, s_jg.car.spec, sizeof spec);
	wr32le(spec + 0x2c + 4 * k_junkmanGiveables[s_jg.pick[s_jg.cur]].path, 1);
	gm_set_ride(s_jg.car.ride.ride, s_jg.car.cti, spec);
}

// HideJunkman: blue_menu_backing, BorderFade and the button hint.
static void jg_hide_junkman(void) {
	s_jg.intro = false;
	fe_set_visible(0x3E3934ADu, false);
	fe_set_visible(0xE65A5489u, false);
	fe_set_visible(0x532BDF3Bu, false);
	ulog("UndergroundJunkmanGiveth: the Junkman hidden -- %d parts to pick from", s_jg.count);
}

// LeaveUniqueRewardScreen 0x800d5824: the event's movie (ExtroFMV), else MagazineGiveth when task
// magazines are won and not viewed (and that is not the screen leaving), else the menu.
static const char* jg_leave(void) {
	const u8* d = career_event_desc(s_ug.event);
	if (d && (d[0xc4] || d[0xb8]))
		return "MU_UG_NewCareerExtroFMV.fng";
	if (mag_task_won_not_viewed(ug_career()))
		return "MU_UG_MagazineGiveth.fng";
	return "MU_UG_UndergroundMenu.fng";
}

static void jg_message(u32 msg, int from) {
	(void)from;
	switch (msg) {
	case QR_MSG_LEFT:
	case QR_MSG_RIGHT: { // ScrollPickables: not while the Junkman is up; no wrap
		if (s_jg.intro || !s_jg.count)
			break;
		const int was = s_jg.cur;
		if (msg == QR_MSG_LEFT && s_jg.cur > 0)
			s_jg.cur--;
		else if (msg == QR_MSG_RIGHT && s_jg.cur + 1 < s_jg.count)
			s_jg.cur++;
		if (s_jg.cur == was)
			break;
		ts_set_desired(&s_jg.ts, (u32)k_junkmanGiveables[s_jg.pick[s_jg.cur]].type);
		jg_redraw();
		jg_preview();
		fesound_event(msg == QR_MSG_LEFT ? FE_SOUND_BROWSER_LEFT : FE_SOUND_BROWSER_RIGHT);
		ulog("UndergroundJunkmanGiveth: part type 0x%x", k_junkmanGiveables[s_jg.pick[s_jg.cur]].type);
		break;
	}
	case QR_MSG_ACCEPT:
	case QR_MSG_PAD_ACCEPT:
	case 0xC519BFC8u:
		if (s_jg.intro) {
			jg_hide_junkman();
			if (!s_jg.count) { // PORT: retail has no case for an empty list (all fitted)
				ulog("UndergroundJunkmanGiveth: nothing left to give -- leaving");
				s_qr.next = jg_leave();
			}
		} else if (!s_jg.chosen && s_jg.count) {
			const DialogConfig cfg = { 0x9DA49222u, 0x639u, JG_MSG_CHOSEN, 0x541389E5u, 0, 0, DLG_BUTTON1 };
			dialog_open("GenericDialog.fng", &cfg, NULL);
		}
		break;
	case JG_MSG_CHOSEN: { // MakeChoice: InstallUnique, then 0x12121212 (the autosave, 0x14141414, leave)
		const int k = s_jg.pick[s_jg.cur];
		wr32le(ug_career() + 0x30c + 4 * k_junkmanGiveables[k].path, 1);
		s_jg.chosen = true;
		ulog("UndergroundJunkmanGiveth: unique type 0x%x fitted (path %d)", k_junkmanGiveables[k].type,
		     k_junkmanGiveables[k].path);
		ug_autosave("the Junkman's part"); // StartProfileAutoSave(0x14141414, 2)
		s_qr.next = jg_leave();
		break;
	}
	case QR_MSG_TICK: {
		static u64 last;
		const u64 now = osGetTime();
		const float dt = last ? (float)(now - last) / 1000.0f : 0.0f;
		last = now;
		ts_update(&s_jg.ts, dt > 0.1f ? 0.1f : dt);
		break;
	}
	default: // back (0x911AB364) does nothing
		break;
	}
}

static void jg_keys(u32 down) {
	if (down & KEY_LEFT)
		jg_message(QR_MSG_LEFT, -1);
	if (down & KEY_RIGHT)
		jg_message(QR_MSG_RIGHT, -1);
	if (down & KEY_A) {
		fesound_event(FE_SOUND_MENU_SELECT);
		jg_message(QR_MSG_ACCEPT, -1);
	}
	if (down & KEY_ZL)
		screen_help("MU_UG_JunkmanGiveth.fng");
}

// The ctor.
static bool jg_enter(void) {
	if (!load_screen("MU_UG_JunkmanGiveth.fng"))
		return false;
	memset(&s_jg, 0, sizeof s_jg);
	ts_init(&s_jg.ts, "master_thumb", "car_thumb");
	s_jg.intro = true;
	const u8* career = ug_career();
	char order[160];
	int len = 0;
	order[0] = 0;
	for (int k = 0; k < JG_N; k++) {
		if (!career_is_upgrade_unlocked(career, k_junkmanGiveables[k].type, 4) || jg_installed(k_junkmanGiveables[k].path))
			continue;
		s_jg.pick[s_jg.count++] = k;
		const int o = ts_add_node(&s_jg.ts, (u32)k_junkmanGiveables[k].type, false, true);
		if (o >= 0)
			g_texSet[o] = k_junkmanGiveables[k].tex;
		len += snprintf(order + len, sizeof(order) - (size_t)len, " 0x%x", k_junkmanGiveables[k].type);
	}
	if (s_jg.count)
		ts_snap(&s_jg.ts, (u32)k_junkmanGiveables[s_jg.pick[0]].type);
	jg_redraw();
	hbb_push();
	gm_push();
	gm_send(GM_MSG_SHOW_STATS);
	gm_send(GM_MSG_HYPO_ON);
	s_jg.carOk = trade_build_config_ride(ug_career(), &s_jg.car);
	if (s_jg.carOk) {
		static CarRide ride;
		ride = s_jg.car.ride;
		carloader_load(&ride);
		gm_set_ride(ride.ride, s_jg.car.cti, s_jg.car.spec);
	}
	miniworld_set_car_visible(s_jg.carOk); // ShowAllCars
	miniworld_set_dramatic_mode(1);
	jg_preview();
	const int sp = ug_junkman_reward_speech(s_ug.event);
	if (sp >= 0)
		ug_speak(g_layer, sp, -1, -1);
	ulog("UndergroundJunkmanGiveth: event %d, %d parts:%s; speech %d", s_ug.event, s_jg.count, order, sp);
	return true;
}

// ---- UndergroundMagazineGiveth (MU_UG_MagazineGiveth.fng) and MagazineScreen (DummyMagazine.fng) ----
// GC Speed.elf: UndergroundMagazineGiveth ctor 0x800d6c40, AddPickable 0x800d6edc, ScrollPickables
// 0x800d6f5c, RedrawHeading 0x800d7008, MakeChoice 0x800d70c8, HideOverlay 0x800d70f4,
// NotificationMessage 0x800d7160; GetMagTitle 0x800f63b8 (MagTitleHashes 0x802bcb94),
// GetMagDescHash 0x800f6328 (MagazineDescriptionHashes 0x802bcb28). A won magazine event (or task
// magazines won and not viewed): an overlay until accept, then a strip of the magazines -- the
// task magazines won and not viewed, then the event's own (its last type-1 reward), each with
// STATUS_MAGAZINES_ICON -- with each one's title and blurb; accept marks it viewed and shows its
// cover (DummyMagazine.fng); back marks every one listed viewed, autosaves and leaves
// (LeaveUniqueRewardScreen). The first visit records the listed indices (StupidIndexSaver,
// r13-0x73a4); r13-0x73a8 is whether more than one was listed.
// MagazineScreen ctor 0x80124a5c, NotificationMessage 0x80124e58, MagazineScreenBack (the
// DummyMagazineBack.fng under it) 0x801253dc / 0x80125464, LoadMagazineTextures 0x80128288
// (MagazineTextureHandler 0x80341c20: +4 the background -> MagazineBack, +8 the name ->
// MagazineFront, +0xc the female -> MagazineChick, from FRONTEND/MAGAZINE_TEXTURES.BIN), the cover
// car from the magazine's PresetCarSlot, its headline (0xB6676A90) once the car and textures are
// in. PORT (the user's result-screen rule): the cover is drawn on the top screen over the car, the
// bottom shows the logo. The camera: ms_set_camera. The setup's bit 0: part 0xc at
// PhysicsUpgradeSpecification path 2's level, in ms_enter.

static const u32 k_magTitle[MAG_COUNT] = {
	0x8ECB3336u, 0x8ECB3337u, 0x034AE601u, 0x8ECB3339u, 0x8ECB333Au, 0x8ECB333Bu, 0x8ECB333Cu,
	0x8ECB333Du, 0x8ECB333Eu, 0x68319A26u, 0x68319A27u, 0x937E640Eu, 0x937E640Fu, 0x937E6410u,
	0x937E6411u, 0x937E6412u, 0x937E6413u, 0x937E6414u, 0x937E6415u, 0x937E6416u, 0x034AE5FEu,
	0x034AE5FFu, 0x034AE600u, 0x8ECB3338u, 0x034AE602u, 0x034AE603u, 0x034AE604u,
};
static const u32 k_magDesc[MAG_COUNT] = {
	0x38208033u, 0x38208034u, 0x38208035u, 0x38208036u, 0x38208037u, 0x38208038u, 0x38208039u,
	0x3820803Au, 0x3820803Bu, 0x3C3086C3u, 0x3C3086C4u, 0x3CD3B10Bu, 0x3CD3B10Cu, 0x3CD3B10Du,
	0x3CD3B10Eu, 0x3CD3B10Fu, 0x3CD3B110u, 0x3CD3B111u, 0x3CD3B112u, 0x3CD3B113u, 0xD749D29Bu,
	0xD749D29Cu, 0xD749D29Du, 0xD749D29Eu, 0xD749D29Fu, 0xD749D2A0u, 0xD749D2A1u,
};
// MagazineViewingSpeech 0x802be67c (speech event 0x59), by magazine index.
static const u8 k_magViewSpeech[MAG_COUNT] = {
	0x0b, 0x00, 0x02, 0x22, 0x0d, 0x23, 0x0c, 0x00, 0x0d, 0x25, 0x11, 0x24, 0x0c, 0x06,
	0x05, 0x1d, 0x06, 0x25, 0x10, 0x22, 0x23, 0x0d, 0x00, 0x0d, 0x25, 0x1d, 0x0d,
};

static u8 s_magSaved[MAG_COUNT]; // StupidIndexSaver
static int s_magSavedN;          // r13-0x73a4
static bool s_magMulti;          // r13-0x73a8: more than one listed
static bool s_magFromGiveth;     // r13-0x73a0
static u32 s_magHash;            // r13-0x73ac (MakeChoice) -> r13-0x7154 (the cover's)

static struct {
	TScroller ts;          // +0x3c
	int idx[MAG_COUNT];    // the pickables (+0x7c): {thumb hash, magazine index}
	u32 hash[MAG_COUNT];
	int count, cur;        // +0x78 the current one
	bool overlay;          // +0x84
	TradeRide car;
	bool carOk;
} s_mg;

// RedrawHeading.
static void mg_redraw(void) {
	fe_set_language_at(fe_find_object(0x82268DAAu), 0x731EEB7Bu);
	if (!s_mg.count) {
		fe_printf(0xB6640DCCu, "");
		return;
	}
	const int i = s_mg.idx[s_mg.cur];
	fe_set_language_at(fe_find_object(0xB6640DCCu), k_magTitle[i & 0xff]);
	fe_set_language_at(fe_find_object(0x8212CD62u), k_magDesc[i]);
}

static void mg_add(int i, u32 hash, bool save) {
	if (s_mg.count >= MAG_COUNT)
		return;
	if (save && s_magSavedN < MAG_COUNT)
		s_magSaved[s_magSavedN++] = (u8)i;
	s_mg.idx[s_mg.count] = i;
	s_mg.hash[s_mg.count++] = hash;
	const int o = ts_add_node(&s_mg.ts, hash, false, true);
	if (o >= 0)
		g_texSet[o] = cp_hash("STATUS_MAGAZINES_ICON");
}

// LeaveUniqueRewardScreen 0x800d5824 from the Giveth itself: the movie, else the menu (its task
// magazines are all viewed by now).
static const char* mg_leave(void) {
	const u8* d = career_event_desc(s_ug.event);
	if (d && (d[0xc4] || d[0xb8]))
		return "MU_UG_NewCareerExtroFMV.fng";
	return "MU_UG_UndergroundMenu.fng";
}

static void mg_message(u32 msg, int from) {
	(void)from;
	switch (msg) {
	case QR_MSG_LEFT:
	case QR_MSG_RIGHT: { // ScrollPickables: not under the overlay; no wrap
		if (s_mg.overlay || !s_mg.count)
			break;
		const int was = s_mg.cur;
		if (msg == QR_MSG_LEFT && s_mg.cur > 0)
			s_mg.cur--;
		else if (msg == QR_MSG_RIGHT && s_mg.cur + 1 < s_mg.count)
			s_mg.cur++;
		if (s_mg.cur == was)
			break;
		ts_set_desired(&s_mg.ts, s_mg.hash[s_mg.cur]);
		mg_redraw();
		fesound_event(msg == QR_MSG_LEFT ? FE_SOUND_BROWSER_LEFT : FE_SOUND_BROWSER_RIGHT);
		ulog("UndergroundMagazineGiveth: magazine %d", s_mg.idx[s_mg.cur]);
		break;
	}
	case QR_MSG_ACCEPT:
	case QR_MSG_PAD_ACCEPT:
	case 0xC519BFC8u:
		if (s_mg.overlay) { // HideOverlay: blue_menu_backing, BorderFade, the button hint
			s_mg.overlay = false;
			fe_set_visible(0x3E3934ADu, false);
			fe_set_visible(0xE65A5489u, false);
			fe_set_visible(0x532BDF3Bu, false);
			ulog("UndergroundMagazineGiveth: the overlay hidden -- %d magazine(s)", s_mg.count);
		} else if (s_mg.count) { // MakeChoice: viewed, the cover's hash; DummyMagazine.fng
			const int i = s_mg.idx[s_mg.cur];
			ug_career()[MAG_VIEWED + i] = 1;
			s_magHash = s_mg.hash[s_mg.cur];
			s_magFromGiveth = true;
			ulog("UndergroundMagazineGiveth: magazine %d chosen -- DummyMagazine.fng", i);
			s_qr.next = "DummyMagazine.fng";
		} else { // PORT: retail has no case for an empty list
			ulog("UndergroundMagazineGiveth: no magazine to show -- leaving");
			s_qr.next = mg_leave();
		}
		break;
	case 0x911AB364u: { // back: every listed one viewed, the autosave (0x14141414), leave
		u8* career = ug_career();
		for (int k = 0; k < s_magSavedN; k++)
			career[MAG_VIEWED + s_magSaved[k]] = 1;
		s_magSavedN = 0; // ClearStupidIndices
		s_magFromGiveth = false;
		ug_autosave("the magazines");
		s_qr.next = mg_leave(); // FinishProfileAutoSave, UnloadMagazineTexturePack, Leave...
		break;
	}
	case QR_MSG_TICK: {
		static u64 last;
		const u64 now = osGetTime();
		const float dt = last ? (float)(now - last) / 1000.0f : 0.0f;
		last = now;
		if (s_mg.count)
			ts_update(&s_mg.ts, dt > 0.1f ? 0.1f : dt);
		break;
	}
	default:
		break;
	}
}

static void mg_keys(u32 down) {
	if (down & KEY_LEFT)
		mg_message(QR_MSG_LEFT, -1);
	if (down & KEY_RIGHT)
		mg_message(QR_MSG_RIGHT, -1);
	if (down & KEY_A) {
		fesound_event(FE_SOUND_MENU_SELECT);
		mg_message(QR_MSG_ACCEPT, -1);
	}
	if (down & KEY_B) {
		fesound_event(FE_SOUND_MENU_BACK);
		mg_message(0x911AB364u, -1);
	}
	if (down & KEY_ZL)
		screen_help("MU_UG_MagazineGiveth.fng");
}

// The ctor.
static bool mg_enter(void) {
	if (!load_screen("MU_UG_MagazineGiveth.fng"))
		return false;
	memset(&s_mg, 0, sizeof s_mg);
	ts_init(&s_mg.ts, "master_thumb", "car_thumb");
	s_mg.overlay = true;
	const u8* career = ug_career();
	const bool save = s_magSavedN == 0;
	if (mag_task_won_not_viewed(career))
		for (int i = MAG_FIRST_TASK; i < MAG_COUNT; i++)
			if (career[MAG_CAREER_BASE + i * MAG_SIZE + 1] && !career[MAG_VIEWED + i])
				mg_add(i, mag_thumb_hash(i), save);
	// The event's (FERaceEvent +0x58d8): its last type-1 reward.
	const u8* d = career_event_desc(s_ug.event);
	u32 h = 0;
	const int n = d ? (int)rd32le(d + 0x74) : 0;
	for (int k = 0; k < n && k < 5; k++)
		if (rd32le(d + 0x38 + 12 * k) == 1)
			h = rd32le(d + 0x3c + 12 * k);
	if (h)
		mg_add(mag_career_index(h), h, save);
	s_magMulti = s_mg.count > 1;
	if (s_mg.count)
		ts_snap(&s_mg.ts, s_mg.hash[0]);
	mg_redraw();
	hbb_push();
	gm_push();
	gm_send(GM_MSG_HIDE_STATS);
	s_mg.carOk = trade_build_config_ride(ug_career(), &s_mg.car);
	if (s_mg.carOk) {
		static CarRide ride;
		ride = s_mg.car.ride;
		carloader_load(&ride);
		gm_set_ride(ride.ride, s_mg.car.cti, s_mg.car.spec);
	}
	miniworld_set_car_visible(s_mg.carOk); // ShowAllCars
	miniworld_set_dramatic_mode(4);
	char order[200];
	int len = 0;
	order[0] = 0;
	for (int k = 0; k < s_mg.count; k++)
		len += snprintf(order + len, sizeof(order) - (size_t)len, " %d", s_mg.idx[k]);
	ulog("UndergroundMagazineGiveth: event %d, %d magazine(s):%s%s", s_ug.event, s_mg.count, order,
	     save ? " (saved)" : "");
	return true;
}

// ---- MagazineScreen (DummyMagazine.fng over DummyMagazineBack.fng) ----

#define MAG_BACK_LAYER 1
#define MAG_HEADLINE 0xB6676A90u

static struct {
	u8* mag;           // r13-0x7158: SetCurrentMagazineToCareerMagazine
	bool shown;        // the textures and the car are in: the cover set
	u32 back, front, chick;
	CarRide ride;
	const u8* cti;
	u8 spec[RI_SPEC_SIZE];
	bool carOk;
} s_ms;

static bool ms_have(u32 tex) {
	return tex && g_packs[PK_MAGTEX].ok && texpack_find(&g_packs[PK_MAGTEX].pack, tex);
}

// The ctor.
// GetMagazineCameraStuff 0x801249c8 (the shown magazine, r13-0x7158, with +0x378 set) and
// GarageMainScreen::HandleTick's SetMagazineOrientation 0x800952b0 call: the shot's X / Z rotation
// +0x380 / +0x37c, distance +0x384, bank +0x398, field of view +0x394, translation +0x388..,
// look-at +0x39c... Without a camera the tick passes the debug tweak camera (.sbss, all 0), bank 0,
// field of view 45 and look-at (0, 0, 1).
static void ms_set_camera(const u8* m) {
	float cd[13] = { 0.0f, 0.0f, 0.0f, 0.0f, 45.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f };
	const bool has = m && rd32le(m + 0x378) != 0;
	if (has) {
		cd[0] = ug_rdf(m + 0x380);
		cd[1] = ug_rdf(m + 0x37c);
		cd[2] = ug_rdf(m + 0x384);
		cd[3] = ug_rdf(m + 0x398);
		cd[4] = ug_rdf(m + 0x394);
		for (int k = 0; k < 3; k++) {
			cd[5 + k] = ug_rdf(m + 0x388 + 4 * k);
			cd[9 + k] = ug_rdf(m + 0x39c + 4 * k);
		}
	}
	miniworld_set_magazine_orientation(cd);
	ulog("MagazineScreen: SetMagazineOrientation (%s): X %.1f Z %.1f distance %.2f bank %.1f fov %.1f, "
	     "translation %.2f %.2f %.2f, look-at %.2f %.2f %.2f",
	     has ? "GetMagazineCameraStuff" : "no camera -- the tweak defaults", (double)cd[0], (double)cd[1],
	     (double)cd[2], (double)cd[3], (double)cd[4], (double)cd[5], (double)cd[6], (double)cd[7],
	     (double)cd[9], (double)cd[10], (double)cd[11]);
}

static bool ms_enter(void) {
	memset(&s_ms, 0, sizeof s_ms);
	if (!load_screen("DummyMagazine.fng"))
		return false;
	u8* career = ug_career();
	const int ix = mag_career_index(s_magHash);
	s_ms.mag = mag_career_mag(career, ix);
	if (k_magViewSpeech[ix] > 0)
		ug_speak(0, 0x59, k_magViewSpeech[ix], 1);
	if (s_ms.mag[0]) {
		// LoadMagazineTextures: GetTextureInfo drops any the pack does not have.
		if (!g_packs[PK_MAGTEX].ok)
			load_pack_file(PK_MAGTEX, "MAGTEX", "FRONTEND/MAGAZINE_TEXTURES.BIN");
		s_ms.back = ms_have(rd32le(s_ms.mag + 0x348)) ? rd32le(s_ms.mag + 0x348) : 0;
		s_ms.front = ms_have(rd32le(s_ms.mag + 0x35c)) ? rd32le(s_ms.mag + 0x35c) : 0;
		s_ms.chick = ms_have(rd32le(s_ms.mag + 0x36c)) ? rd32le(s_ms.mag + 0x36c) : 0;
		miniworld_set_car_visible(false); // SetRenderingCarInvisible
		// FillRideWith(player 0) of the magazine's car; CarViewer::SetRideInfo (reason 2).
		s_ms.cti = cp_car_type_info(g_globalB, g_globalBLen, rd32le(s_ms.mag + 4 + 8));
		u32 skin, wheel;
		s_ms.ride.type = s_ms.cti ? (int)rd32le(s_ms.cti + 0xc50) : 0;
		s_ms.carOk = s_ms.cti && cp_resolve_config(g_globalB, g_globalBLen, s_ms.mag + 4, 0, s_ms.ride.car,
		                                           s_ms.ride.ride, &skin, &wheel);
		if (s_ms.carOk) {
			memcpy(s_ms.spec, s_ms.mag + 4 + 0x2e0, sizeof s_ms.spec);
			// 0x80124c08: the setup's bit 0 (magazine +0x450) -- the ride's
			// PhysicsUpgradeSpecification::GetUpgradeLevel(2), FindPartWithLevel(car type, 0xc,
			// level), and when there is one SetPart(0xc), RideInfo +0x71c = it, UpdatePartsEnabled.
			// (+0x71c, the previewed part, is not built by the port's carbuild: see the garage.)
			if (rd32le(s_ms.mag + 0x450) & 1) {
				const int level = (int)rd32le(s_ms.spec + 4 * 2);
				const CarPart* p = find_part_with_level(cp_hash((const char*)s_ms.cti), 0xc, level);
				if (p)
					ride_set_part(&s_ms.ride, 0xc, p);
				ulog("MagazineScreen: the setup's bit 0 -- part 0xc at path 2's level %d: %s", level,
				     p ? cp_name(p) : "none");
			}
			carloader_load(&s_ms.ride);
			gm_set_ride(s_ms.ride.ride, s_ms.cti, s_ms.spec);
		}
	}
	fe_set_visible(fe_hash_upper("MagazineFront"), false);
	fe_set_visible(fe_hash_upper("MagazineChick"), false);
	fe_set_visible(MAG_HEADLINE, false);
	hbb_pop(); // MU_HorizontalBrowserBack.fng popped
	g_layer = MAG_BACK_LAYER;
	if (load_screen("DummyMagazineBack.fng")) {
		fe_set_visible(fe_hash_upper("MagazineBack"), false);
		layout_screen();
	}
	g_layer = 0;
	layout_screen();
	ms_set_camera(s_ms.mag[0] ? s_ms.mag : NULL);
	ulog("MagazineScreen: magazine %d (0x%08lx)%s, back 0x%08lx front 0x%08lx chick 0x%08lx, car %s, "
	     "headline \"%s\"; speech %d",
	     ix, (unsigned long)s_magHash, s_ms.mag[0] ? "" : " NOT FILLED", (unsigned long)s_ms.back,
	     (unsigned long)s_ms.front, (unsigned long)s_ms.chick, s_ms.carOk ? s_ms.ride.car : "none",
	     s_ms.mag[0] ? (const char*)s_ms.mag + 0x3b0 : "", k_magViewSpeech[ix]);
	return true;
}

// The tick (0xC98356BA): once the textures and the car are in, the car shown, MagazineFront /
// MagazineChick textured, the headline (the car's name and the second line appended when +0x434 /
// +0x438), its scale, top left and colour; DummyMagazineBack's MagazineBack likewise.
static void ms_tick(void) {
	if (s_ms.shown || !s_ms.mag || !s_ms.mag[0] || carloader_loading())
		return;
	s_ms.shown = true;
	miniworld_set_car_visible(s_ms.carOk);
	const u8* m = s_ms.mag;
	if (s_ms.front) {
		const int o = fe_find_object(fe_hash_upper("MagazineFront"));
		if (o >= 0)
			g_texSet[o] = s_ms.front;
		fe_set_visible_at(o, true);
	}
	if (s_ms.chick) {
		const int o = fe_find_object(fe_hash_upper("MagazineChick"));
		if (o >= 0)
			g_texSet[o] = s_ms.chick;
		fe_set_visible_at(o, true);
	}
	char text[0x100];
	snprintf(text, sizeof text, "%s", (const char*)m + 0x3b0);
	if (rd32le(m + 0x434)) {
		strncat(text, s_ms.cti ? (const char*)s_ms.cti : "ERROR", sizeof text - strlen(text) - 1);
		if (rd32le(m + 0x438))
			strncat(text, (const char*)m + 0x3f0, sizeof text - strlen(text) - 1);
	}
	const int h = fe_find_object(MAG_HEADLINE);
	if (h >= 0) {
		fe_set_visible_at(h, true);
		float* od = g_fes.obj[h].data;
		od[FES_SIZE] = ug_rdf(m + 0x444);
		od[FES_SIZE + 1] = ug_rdf(m + 0x448);
		od[FES_POS] = ug_rdf(m + 0x43c); // FEngSetTopLeft (a left-justified string: its position)
		od[FES_POS + 1] = ug_rdf(m + 0x440);
		g_fes.obj[h].color[0] = m[0x44c];
		g_fes.obj[h].color[1] = m[0x44d];
		g_fes.obj[h].color[2] = m[0x44e];
		g_fes.obj[h].color[3] = 0xff;
		fe_printf_at(h, "%s", text);
	}
	g_layer = MAG_BACK_LAYER;
	if (g_screen && s_ms.back) {
		const int o = fe_find_object(fe_hash_upper("MagazineBack"));
		if (o >= 0)
			g_texSet[o] = s_ms.back;
		fe_set_visible_at(o, true);
	}
	g_layer = 0;
	ulog("MagazineScreen: the cover shown -- \"%s\" at %.0f,%.0f scale %.2f x %.2f", text,
	     (double)ug_rdf(m + 0x43c), (double)ug_rdf(m + 0x440), (double)ug_rdf(m + 0x444),
	     (double)ug_rdf(m + 0x448));
}

// The packages on the top screen's 640 x 480 canvas, as post_draw: the back, then the cover.
static void ms_draw_top(void) {
	const float scale = g_canvasScale, left = g_canvasLeft, top = g_canvasTop;
	g_canvasScale = TOP_H / CANVAS_H;
	g_canvasLeft = (TOP_W - CANVAS_W * g_canvasScale) * 0.5f;
	g_canvasTop = 0.0f;
	g_layer = MAG_BACK_LAYER;
	if (g_screen)
		draw_screen();
	g_layer = 0;
	draw_screen();
	g_canvasScale = scale;
	g_canvasLeft = left;
	g_canvasTop = top;
}

// Leaving (0x406415E3 accept / 0x911AB364 back): DummyMagazineBack.fng popped; from the Giveth
// with one listed, ClearStupidIndices and the autosave (0x14141414), then the menu; from the
// Giveth with more, back to it; else MU_UG_MagazineScreen.fng.
static const char* ms_leave(void) {
	miniworld_reset_after_magazine();  // HandleTick once r13-0x715c is clear: ResetAfterMagazine
	g_layer = MAG_BACK_LAYER;
	free(g_screen);
	g_screen = NULL;
	g_layer = 0;
	// PORT (free memory on every load): the cover's textures go with it.
	texcache_free(&g_tex);
	fontatlas_free_all();
	texcache_pool_flush();
	if (g_packs[PK_MAGTEX].ok)
		texpack_free(&g_packs[PK_MAGTEX].pack);
	g_packs[PK_MAGTEX].ok = false;
	if (!s_magFromGiveth)
		return "MU_UG_MagazineScreen.fng";
	if (!s_magMulti) {
		s_magSavedN = 0;
		ug_autosave("the magazine viewed");
		s_magFromGiveth = false;
		return "MU_UG_UndergroundMenu.fng";
	}
	return "MU_UG_MagazineGiveth.fng";
}

static const char* run_magazine_screen(C3D_RenderTarget* top, C3D_RenderTarget* bot, bool* alive) {
	if (!ms_enter())
		return ms_leave();
	const char* next = NULL;
	while ((*alive = aptMainLoop()) && !next) {
		hidScanInput();
		const u32 down = fe_keys_down();
		fe_tick();
		ms_tick();
		if (down & (KEY_A | KEY_B)) {
			fesound_event(down & KEY_A ? FE_SOUND_MENU_SELECT : FE_SOUND_MENU_BACK);
			next = ms_leave();
		}
		frame_begin(top, bot);
		draw_backdrop();
		ms_draw_top();
		C2D_SceneBegin(bot);
		draw_logo_bottom();
		frame_end();
	}
	ulog("MagazineScreen: -> %s", next ? next : "(closing)");
	return next;
}

// ---- UndergroundMagazineScreen (MU_UG_MagazineScreen.fng): the menu's magazine browser ----
// GC Speed.elf: ctor 0x800f6f4c, dtor 0x800f7018, NotificationMessage 0x800f7068, RefreshThumbs
// 0x800f63dc, Printf2Digits 0x800f633c ("%d", "0%d" under 10), HideAllCursorsButOne 0x800f61e0
// (Cursor01..08), GetMagazineIconHash 0x8013043c (CareerMagIx2ThumbIconHashMap 0x80342534, built by
// 0x8013047c), GetEventHashForMagazineThumb 0x800f6c90 -> EventHashForMagazineThumb (r13-0x7154,
// s_magHash here). A 2 x 4 grid of thumbs over the first 0x17 magazines (the online task magazines
// 13..16 are never listed): +0x3c the cursor 0..7, +0x40 the first thumb's magazine (steps of 2),
// +0x48 0x17. A filled magazine shows its icon, else the lock; the title and blurb are the
// cursor's (else "locked" 0xD1431C0B / 0x4207C198). Accept on a filled one opens its cover
// (DummyMagazine.fng, which comes back here); back goes to the menu. NotifySoundMessage answers 0:
// the screen plays its own PlayUISoundFX. Magazine_Tweak_ReceiveAllMagazines (r13-0x72d0) is 0 in
// retail and left out. Every message ends in RefreshThumbs (the first one arrives at once).
// PORT: MiniWorldEnabled (r13-0x7484) is saved and cleared by the ctor -- the port keeps the 3D
// backdrop on the top screen, which this screen does not draw over. Touching a thumb moves the
// cursor there and accepts.

#define MZ_TOTAL 0x17
#define MZ_CURSOR(k)   (0xB5261C7Eu + (u32)(k))
#define MZ_ICON(k)     (0xF1E6EA37u + (u32)(k)) // Mag_Icons_Header_01..08
#define MZ_LOCK(k)     (0x9DB42DF9u + (u32)(k))
#define MZ_NUMBER(k)   (0x44D080FCu + (u32)(k)) // Mag_Number_01..08
#define MZ_THUMB(k)    (0xBBE88515u + (u32)(k)) // MagThumb01..08 (the buttons)
#define MZ_THUMB8_CORNER 0x56CDC003u            // mag_corner_08
#define MZ_TITLE       0xF9BAAA4Eu              // Mag_Title_DATA
#define MZ_BLURB       0x3DF0D90Au              // Mag_blurb
#define MZ_MSG_UP      0x72619778u
#define MZ_MSG_DOWN    0x911C0A4Bu

static const char* const k_magIcon[MAG_COUNT] = {
	"MODIFIEDMAG", "SPORTCOMPACTCAR", "CHROM", "TURBOHIGHTECH", "IMPORTTUNER", "IMPORTRACER",
	"SUPERSTREET", "SPORTCOMPACTCAR", "IMPORTTUNER", "HOT", "STUFF", "AUTOPRESS", "SUPERSTREET",
	"MAXI", "OPTION", "ELABORARE", "MAXI", "HOT", "DUB", "TURBOHIGHTECH", "IMPORTRACER",
	"IMPORTTUNER", "SPORTCOMPACTCAR", "IMPORTTUNER", "HOT", "ELABORARE", "IMPORTTUNER",
};

static struct {
	int cur;   // +0x3c
	int top;   // +0x40
} s_mz;

static u32 mz_icon_hash(int i) {
	char b[40];
	snprintf(b, sizeof b, "MAG_ICONS_%s", k_magIcon[i]);
	return cp_hash(b);
}

static bool mz_filled(int i) {
	return i >= 0 && i < MAG_COUNT && mag_career_mag(ug_career(), i)[0];
}

static void mz_thumb(int k) {
	const int i = s_mz.top + k;
	const bool f = mz_filled(i);
	if (f) {
		const int o = fe_find_object(MZ_ICON(k));
		if (o >= 0)
			g_texSet[o] = mz_icon_hash(i);
	}
	fe_set_visible(MZ_ICON(k), f);
	fe_set_visible(MZ_LOCK(k), !f);
}

// RefreshThumbs.
static void mz_refresh(void) {
	for (int k = 0; k < 8; k++) {
		const int n = s_mz.top + k + 1;
		fe_printf(MZ_NUMBER(k), n < 10 ? "0%d" : "%d", n);
	}
	const int sel = s_mz.top + s_mz.cur;
	fe_set_language_at(fe_find_object(MZ_TITLE), mz_filled(sel) ? k_magTitle[sel & 0xff] : 0xD1431C0Bu);
	for (int k = 0; k < 8; k++) // HideAllCursorsButOne
		fe_set_visible(MZ_CURSOR(k), k == s_mz.cur);
	for (int k = 0; k < 7; k++)
		mz_thumb(k);
	if (s_mz.top == MZ_TOTAL - 7) { // the last row has one thumb
		fe_set_visible(MZ_ICON(7), false);
		fe_set_visible(MZ_LOCK(7), false);
		fe_set_visible(MZ_NUMBER(7), false);
		fe_set_visible(MZ_THUMB(7), false);
		fe_set_visible(MZ_THUMB8_CORNER, false);
	} else {
		fe_set_visible(MZ_NUMBER(7), true);
		fe_set_visible(MZ_THUMB(7), true);
		fe_set_visible(MZ_THUMB8_CORNER, true);
		mz_thumb(7);
	}
	fe_set_language_at(fe_find_object(MZ_BLURB), mz_filled(sel) ? k_magDesc[sel] : 0x4207C198u);
	layout_screen();
}

static void mz_arrows(bool hideUp, bool hideDown) {
	fe_set_visible(fe_hash_upper("mouse_over_U"), !hideUp);
	fe_set_visible(fe_hash_upper("mouse_over_D"), !hideDown);
}

static void mz_message(u32 msg, int from) {
	(void)from;
	const int last = MZ_TOTAL - 7; // the last first-thumb
	switch (msg) {
	case QR_MSG_BACK:
		fesound_trigger(5);
		s_qr.next = "MU_UG_UndergroundMenu.fng";
		break;
	case MZ_MSG_UP:
		if (s_mz.cur < 2) {
			if (s_mz.top > 1) {
				s_mz.top -= 2;
				fesound_trigger(0);
				break;
			}
		} else {
			s_mz.cur -= 2;
			fesound_trigger(0);
		}
		mz_arrows(s_mz.top < 2, false);
		break;
	case MZ_MSG_DOWN:
		if (s_mz.cur < 6 || s_mz.top >= last) {
			if (s_mz.cur == 5 && s_mz.top == last) {
				fesound_trigger(7);
			} else if (s_mz.cur < 6) {
				s_mz.cur += 2;
				fesound_trigger(1);
			}
			mz_arrows(false, s_mz.top == last || s_mz.top == last + 1);
		} else {
			s_mz.top += 2;
			if (s_mz.top > last + 1)
				s_mz.top = last + 1;
			else
				fesound_trigger(1);
		}
		break;
	case QR_MSG_LEFT:
		if (s_mz.cur & 1) {
			s_mz.cur--;
			fesound_trigger(2);
		}
		break;
	case QR_MSG_RIGHT:
		if (!(s_mz.cur & 1)) {
			if (s_mz.cur == 6 && s_mz.top == last) {
				fesound_trigger(7);
			} else {
				s_mz.cur++;
				fesound_trigger(3);
			}
		}
		break;
	case QR_MSG_ACCEPT:
	case QR_MSG_PAD_ACCEPT: {
		const int i = s_mz.top + s_mz.cur;
		const u32 h = mag_thumb_hash(i);
		s_magHash = h;
		if (!h)
			return;
		if (mz_filled(mag_career_index(h))) {
			fesound_trigger(4);
			s_magFromGiveth = false;
			ulog("UndergroundMagazineScreen: magazine %d -- DummyMagazine.fng", i);
			s_qr.next = "DummyMagazine.fng";
		} else {
			fesound_trigger(7);
			ulog("UndergroundMagazineScreen: magazine %d not won", i);
		}
		break;
	}
	case QR_MSG_TICK:
		return;
	default:
		break;
	}
	if (msg == MZ_MSG_UP || msg == MZ_MSG_DOWN || msg == QR_MSG_LEFT || msg == QR_MSG_RIGHT)
		ulog("UndergroundMagazineScreen: cursor %d, first %d (magazine %d)", s_mz.cur, s_mz.top,
		     s_mz.top + s_mz.cur);
	mz_refresh();
}

static void mz_keys(u32 down) {
	if (down & KEY_UP)
		mz_message(MZ_MSG_UP, -1);
	if (down & KEY_DOWN)
		mz_message(MZ_MSG_DOWN, -1);
	if (down & KEY_LEFT)
		mz_message(QR_MSG_LEFT, -1);
	if (down & KEY_RIGHT)
		mz_message(QR_MSG_RIGHT, -1);
	bool accept = (down & KEY_A) != 0;
	if (down & KEY_TOUCH) {
		touchPosition tp;
		hidTouchRead(&tp);
		for (int k = 0; k < 8; k++) {
			float r[4];
			if (ps_rect(fe_find_object(MZ_THUMB(k)), 30.0f, 36.0f, r) && tp.px >= r[0] && tp.px <= r[2] &&
			    tp.py >= r[1] && tp.py <= r[3]) {
				s_mz.cur = k;
				accept = true;
				break;
			}
		}
	}
	if (accept)
		mz_message(QR_MSG_ACCEPT, -1);
	if (down & KEY_B)
		mz_message(QR_MSG_BACK, -1);
	if (down & KEY_ZL)
		screen_help("MU_UG_MagazineScreen.fng");
}

// The ctor: LoadMagazineTexturePack, three objects hidden, the cursor at the first thumb, the up
// arrow hidden. Coming back from a cover builds it anew (cursor and first thumb 0), as retail.
static bool mz_enter(void) {
	if (!load_screen("MU_UG_MagazineScreen.fng"))
		return false;
	if (!g_packs[PK_MAGTEX].ok)
		load_pack_file(PK_MAGTEX, "MAGTEX", "FRONTEND/MAGAZINE_TEXTURES.BIN");
	fe_set_visible(0x017E83CCu, false);
	fe_set_visible(0x98861BEEu, false);
	fe_set_visible(0x98861BEFu, false);
	memset(&s_mz, 0, sizeof s_mz);
	fe_set_visible(fe_hash_upper("mouse_over_U"), false);
	int won = 0;
	for (int i = 0; i < MZ_TOTAL; i++)
		won += mz_filled(i);
	const C2D_Image icon = find_image(mz_icon_hash(0));
	ulog("UndergroundMagazineScreen: %d of %d magazines won; icon MAG_ICONS_%s %s", won, MZ_TOTAL,
	     k_magIcon[0], icon.tex ? "found" : "NOT FOUND");
	mz_refresh();
	return true;
}

// The dtor: UnloadMagazineTexturePack -- PORT: kept while a cover opened from here is up.
static void mz_leave(void) {
	if (s_qr.next && strcmp(s_qr.next, "DummyMagazine.fng") == 0)
		return;
	texcache_free(&g_tex);
	fontatlas_free_all();
	texcache_pool_flush();
	if (g_packs[PK_MAGTEX].ok)
		texpack_free(&g_packs[PK_MAGTEX].pack);
	g_packs[PK_MAGTEX].ok = false;
}

// ---- UndergroundRankScreen (MU_UG_RankScreen.fng): the menu's Rankings ----
// GC Speed.elf: ctor 0x800f7438, Redraw 0x800f74e0, ScrollRankCategory 0x800f76b0,
// NotificationMessage 0x800f77f4, NotifySoundMessage 0x800fb638 (FilterSoundForBrowser);
// FECareerManager::GetTheRightRankLadder 0x801b7bcc / GetRank 0x801b6bc8, GetRankLadderCharacterName
// 0x801b9078 (career_rank_ladder / career_get_rank / career_ladder_name in userprofile.c),
// RankCatHashes 0x802bcc00. The ctor pops MU_HorizontalBrowserBack.fng (the port never pushes it
// here), hides mouse_over_L and draws category +0x3c 0 (circuit). Redraw: RaceMode_DATA the
// category's name; rows 1..10 "%2d" and the ladder's racer (rank n is ladder[10 - n]), the player's
// profile name on the row of their rank; with no rank UNRANKED_GROUP shows and PlayerName_DATA_11
// is the player. Left / right step the category 0..3, no wrap, with the arrows and
// TranslateLeftRightIntoSound(msg, 1, 2); back to the menu.
// PORT: before any event is won GetTheRightRankLadder answers 0 and retail reads its rows from
// address 0; the port leaves the rows empty. The menu shows only after the first race anyway.

#define RK_MODE 0xA9205BD8u  // RaceMode_DATA
static const u32 k_rankCat[4] = { 0xECF60094u, 0xCFE84681u, 0xD61474FFu, 0x98A3371Au }; // RankCatHashes
static int s_rkCat;  // +0x3c

// Redraw.
static void rk_redraw(void) {
	const u8* career = ug_career();
	const u8* ladder = career_rank_ladder(career, s_rkCat);
	const int rank = career_get_rank(career, s_rkCat);
	fe_set_language_at(fe_find_object(RK_MODE), k_rankCat[s_rkCat]);
	char b[32];
	for (int n = 1; n <= 10; n++) {
		snprintf(b, sizeof b, "RANK_DATA_%02d", n);
		fe_printf(cp_hash(b), "%2d", n);
		snprintf(b, sizeof b, "PLAYERNAME_DATA_%02d", n);
		if (n == rank)
			fe_printf(cp_hash(b), "%s", g_userProfile.name);
		else
			fe_printf(cp_hash(b), "%s", ladder ? career_ladder_name((s8)ladder[10 - n]) : "");
	}
	fe_set_visible(0x212F91C3u, rank == -1);  // UNRANKED_GROUP
	if (rank == -1)
		fe_printf(0xB0D708C7u, "%s", g_userProfile.name);  // PlayerName_DATA_11
	layout_screen();
	ulog("UndergroundRankScreen: category %d, rank %d, ladder %s", s_rkCat, rank, ladder ? "found" : "none");
}

// ScrollRankCategory.
static void rk_scroll(u32 msg) {
	const int was = s_rkCat;
	if (msg == QR_MSG_LEFT && s_rkCat != 0)
		s_rkCat--;
	else if (msg == QR_MSG_RIGHT && s_rkCat != 3)
		s_rkCat++;
	fe_set_visible(fe_hash_upper("mouse_over_l"), s_rkCat != 0);
	fe_set_visible(fe_hash_upper("mouse_over_r"), s_rkCat != 3);
	if (s_rkCat != was) {
		rk_redraw();
		fesound_event(msg == QR_MSG_LEFT ? FE_SOUND_MENU_LEFT : FE_SOUND_MENU_RIGHT);
	}
}

static void rk_message(u32 msg, int from) {
	(void)from;
	if (msg == QR_MSG_LEFT || msg == QR_MSG_RIGHT) {
		rk_scroll(msg);
	} else if (msg == QR_MSG_BACK) {
		fesound_event(FE_SOUND_MENU_BACK);
		s_qr.next = "MU_UG_UndergroundMenu.fng";
	}
}

static void rk_keys(u32 down) {
	if (down & KEY_LEFT)
		rk_message(QR_MSG_LEFT, -1);
	if (down & KEY_RIGHT)
		rk_message(QR_MSG_RIGHT, -1);
	if (down & KEY_B)
		rk_message(QR_MSG_BACK, -1);
	if (down & KEY_ZL)
		screen_help("MU_UG_RankScreen.fng");
}

static bool rk_enter(void) {
	if (!load_screen("MU_UG_RankScreen.fng"))
		return false;
	s_rkCat = 0;
	fe_set_visible(fe_hash_upper("mouse_over_l"), false);
	rk_redraw();
	return true;
}

// ---- UndergroundStatsScreen (MU_UG_StatsScreen.fng): the menu's Statistics ----
// GC Speed.elf: ctor 0x800f78a0, ScrollStats 0x800f796c, DrawCurrentStats 0x800f7ab0,
// ClearAllStatsLines 0x800f7b28, AddStatsLine (float 0x800f7bbc "%3.2f", int 0x800f7c64 and uint
// 0x800f7cf8 "%d"), Draw{Circuit,Sprint,Drag,Drift,Global}Stats 0x800f7fa0 / 0x800f7d8c /
// 0x800f7e34 / 0x800f7ef8 / 0x800f8048, NotificationMessage 0x800f819c, NotifySoundMessage
// 0x800fb660 (FilterSoundForBrowser). Page +0x3c: 0 circuit, 1 sprint, 2 drag, 3 drift, 4 global;
// each clears the 10 rows and fills StatsType_DATA_n (a label) / Stats_DATA_n from the profile's
// HighScoresDatabase (hs_* in userprofile.c; CommitHighScoresPreRace / PostRace / PauseQuit are
// called by the race, qr_run_race). Global: starts, wins, losses, the win percentage x 100,
// the mileage (UserProfile +0x50, the units: 0 km x 0.6213, 1 km, else metres) and the profile's
// total style points (+0x28c, UP_S_28C). Left / right as the rank screen; back to the menu.
// Not yet: the main menu's way in (FEDatabase mode 0x80: the help 0xC1703E7A, back to MU_Main.fng).

static int s_stPage;  // +0x3c

static void st_line_int(int row, u32 label, int v) {  // AddStatsLine(int, uint, int)
	char b[32];
	snprintf(b, sizeof b, "STATSTYPE_DATA_%02d", row + 1);
	fe_set_language_at(fe_find_object(cp_hash(b)), label);
	snprintf(b, sizeof b, "STATS_DATA_%02d", row + 1);
	fe_printf(cp_hash(b), "%d", v);
}

static void st_line_float(int row, u32 label, float v) {  // AddStatsLine(int, uint, float)
	char b[32], num[32];
	snprintf(num, sizeof num, "%3.2f", (double)v);  // LocalizeFloat
	snprintf(b, sizeof b, "STATSTYPE_DATA_%02d", row + 1);
	fe_set_language_at(fe_find_object(cp_hash(b)), label);
	snprintf(b, sizeof b, "STATS_DATA_%02d", row + 1);
	fe_printf(cp_hash(b), "%s", num);
}

static void st_clear(void) {  // ClearAllStatsLines
	char b[32];
	for (int n = 1; n <= 10; n++) {
		snprintf(b, sizeof b, "STATSTYPE_DATA_%02d", n);
		fe_printf(cp_hash(b), "%s", "");
		snprintf(b, sizeof b, "STATS_DATA_%02d", n);
		fe_printf(cp_hash(b), "%s", "");
	}
}

// One race type's page: its name, then starts, wins and style points.
static void st_type_page(u32 name, int type, u32 starts, u32 wins, u32 style) {
	fe_set_language_at(fe_find_object(RK_MODE), name);
	st_clear();
	st_line_int(0, starts, hs_stat(HS_TYPE_STARTS + type * 0xc));
	st_line_int(1, wins, hs_stat(HS_TYPE_WINS + type * 0xc));
	st_line_int(2, style, hs_stat(HS_TYPE_STYLE + type * 0xc));
}

// DrawCurrentStats.
static void st_draw(void) {
	switch (s_stPage) {
	case 0:
		st_type_page(0xD14B7FCDu, HS_CIRCUIT, 0x7FB43183u, 0x6480E3C3u, 0xEAAFFD6Fu);
		break;
	case 1:
		st_type_page(0x817E429Au, HS_SPRINT, 0x836A10F0u, 0xB86E03F0u, 0xE39CFA9Cu);
		break;
	case 2:
		st_type_page(0x8D9A96D8u, HS_DRAG, 0x74C345EEu, 0x3F59E16Eu, 0xE855761Au);
		st_line_int(3, 0x49250A46u, hs_stat(HS_TOTALED));  // "Times Totaled:"
		break;
	case 3:
		st_type_page(0x40ED9413u, HS_DRIFT, 0x2CE41D89u, 0x269A1649u, 0xFCFE55F5u);
		break;
	case 4: {
		fe_set_language_at(fe_find_object(RK_MODE), 0xDDA5E29Eu);
		st_clear();
		st_line_int(0, 0x0E67ADA1u, hs_stat(HS_STARTS));
		st_line_int(1, 0x994AC061u, hs_stat(HS_WINS));
		st_line_int(2, 0xFDC2F7D9u, hs_stat(HS_LOSSES));
		st_line_int(3, 0x35D89F9Cu, (int)(hs_win_percentage() * 100.0f));
		// The units (DAT_8031d05c, g_optMetric): 0 the km x 0.6213 (miles), 1 the km.
		const float km = hs_distance() / 1000.0f;
		st_line_float(4, 0x78EFF98Fu, g_optMetric ? km : km * 0.6213f);
		st_line_int(5, 0x32429D3Du, (int)rd32le(g_userProfile.state + UP_S_28C));
		break;
	}
	default:
		break;
	}
	layout_screen();
	ulog("UndergroundStatsScreen: page %d (%d starts, %d wins, %d losses, %.0f m)", s_stPage, hs_stat(HS_STARTS),
	     hs_stat(HS_WINS), hs_stat(HS_LOSSES), (double)hs_distance());
}

// ScrollStats.
static void st_message(u32 msg, int from) {
	(void)from;
	if (msg == QR_MSG_LEFT || msg == QR_MSG_RIGHT) {
		const int was = s_stPage;
		if (msg == QR_MSG_LEFT && s_stPage != 0)
			s_stPage--;
		else if (msg == QR_MSG_RIGHT && s_stPage != 4)
			s_stPage++;
		fe_set_visible(fe_hash_upper("mouse_over_l"), s_stPage != 0);
		fe_set_visible(fe_hash_upper("mouse_over_r"), s_stPage != 4);
		if (s_stPage != was) {
			fesound_event(msg == QR_MSG_LEFT ? FE_SOUND_MENU_LEFT : FE_SOUND_MENU_RIGHT);
			st_draw();
		}
	} else if (msg == QR_MSG_BACK) {
		fesound_event(FE_SOUND_MENU_BACK);
		s_qr.next = "MU_UG_UndergroundMenu.fng";
	}
}

static void st_keys(u32 down) {
	if (down & KEY_LEFT)
		st_message(QR_MSG_LEFT, -1);
	if (down & KEY_RIGHT)
		st_message(QR_MSG_RIGHT, -1);
	if (down & KEY_B)
		st_message(QR_MSG_BACK, -1);
	if (down & KEY_ZL)
		screen_help("MU_UG_StatsScreen.fng");
}

static bool st_enter(void) {
	if (!load_screen("MU_UG_StatsScreen.fng"))
		return false;
	s_stPage = 0;
	fe_set_visible(fe_hash_upper("mouse_over_l"), false);
	st_draw();
	return true;
}

// ---- UndergroundSamanthaGiveth (MU_UG_SamanthaGiveth.fng) ----
// GC Speed.elf: ctor 0x800d5cbc, AddPickable 0x800d6610, ScrollPickables 0x800d6684, RedrawHeading
// 0x800d6798, MakeChoice 0x800d6804, HideSamantha 0x800d690c, NotificationMessage 0x800d6978;
// EventDesc::AreAnyVisualUniquesAReward 0x801b57b0, MapCareerUpgradeToCarPartID 0x801b5b4c,
// FECareerManager::BuyPart 0x801b7b64, CalculatePartIconHash 0x801162b8, IsHoodVinyl. A won
// Samantha event (kind 3) with a visual unique reward ({0, type, 4}): the intro (Samantha's head),
// then a strip of the unique (level 4) parts of the reward's slot for the career car -- Samantha's
// vinyls for a vinyl, the biggest rims of each style that fit for rims -- each previewed on the
// car; accept asks (GenericDialog 0x9DA49222), OK buys the part (and a no-hatchback spoiler's
// "<car>_STYLE03_SPOILER"), fits it (FillWithRide), autosaves and leaves (LeaveUniqueRewardScreen).
// PORT: GetSamanthaRewardSpeech's speech not yet.

#define SG_HEADING 0xD5598378u
#define SG_MAX 64

static struct {
	TScroller ts;                // +0x3c
	const CarPart* pick[SG_MAX]; // +0x7c the pickables
	int count, cur;              // +0x78 the current one
	bool intro;                  // +0x7b0
	bool chosen;                 // +0x84
	TradeRide car;               // +0x90 the ride (BuildRide of the career car)
	bool carOk;
} s_sg;

// MapCareerUpgradeToCarPartID 0x801b5b4c (-1 for 1 and past 0xf).
static int career_upgrade_slot(int up) {
	static const s8 k[16] = { 0x1e, -1, 0xf, 0x11, 0x73, 10, 0xd, 0x1f, 0xb, 1, 0xe, 2, 8, 7, 0x74, 6 };
	return up >= 0 && up < 16 ? k[up] : -1;
}

// The event's visual unique reward (AreAnyVisualUniquesAReward's {0, type, 4}): its upgrade type
// (FERaceEvent +0x58d8), -1 none.
static int event_visual_unique(const u8* d) {
	const int n = d ? (int)rd32le(d + 0x74) : 0;
	for (int k = 0; k < n && k < 4; k++)
		if (rd32le(d + 0x38 + 12 * k) == 0 && rd32le(d + 0x40 + 12 * k) == 4)
			return (int)rd32le(d + 0x3c + 12 * k);
	return -1;
}

// FECareerManager::BuyPart 0x801b7b64: GetUpgradeCost(the slot's upgrade, the level) off the money
// (+0x1374) and onto the spent (+0x137c); FECareerPurchasedParts::BuyPart.
static void career_buy_part(u8* career, const CarPart* p) {
	if (!p)
		return;
	const s32 cost = ri_upgrade_cost(unl_career_upgrade_of_slot(p->slot), p->level);
	wr32le(career + 0x1374, (u32)((s32)rd32le(career + 0x1374) - cost));
	wr32le(career + 0x137c, (u32)((s32)rd32le(career + 0x137c) + cost));
	unl_buy_part(career, p);
}

// IsHoodVinyl: a vinyl (slot 0x1f) of a hood group (8, 10, 6, 3, 1, 13).
static bool is_hood_vinyl(const CarPart* p) {
	return p && p->slot == 0x1f &&
	       (p->group == 8 || p->group == 10 || p->group == 6 || p->group == 3 || p->group == 1 || p->group == 13);
}

// CalculatePartIconHash 0x801162b8: the MapTable icon of the slot's list.
static u32 part_icon_hash(int slot) {
	for (int k = 0; k < 13; k++)
		if (k_partLists[k].slot == slot)
			return k_partLists[k].icon ? k_partLists[k].icon : cp_hash("VISUAL_PART_MUFFLERTIP");
	return 0;
}

// AddPickable: a thumbnail (its texture when given) and the list's entry.
static void sg_add(const CarPart* p, u32 tex) {
	if (s_sg.count >= SG_MAX)
		return;
	const int o = ts_add_node(&s_sg.ts, (u32)s_sg.count, false, true);
	if (o >= 0 && tex)
		g_texSet[o] = tex;
	s_sg.pick[s_sg.count++] = p;
}

// RedrawHeading: the part's name, "" with none.
static void sg_redraw(void) {
	const char* n = s_sg.count ? cp_name(s_sg.pick[s_sg.cur]) : NULL;
	fe_printf(SG_HEADING, "%s", n ? n : "");
}

static void sg_show_ride(void) {
	static CarRide ride;
	ride = s_sg.car.ride;
	carloader_load(&ride);
	gm_set_ride(ride.ride, s_sg.car.cti, s_sg.car.spec);
}

// SetPart + CarViewer::SetRideInfo(ride, 2, 0) + SetLookAtPart(slot, part, 0).
static void sg_preview(void) {
	if (!s_sg.count || !s_sg.carOk)
		return;
	const CarPart* p = s_sg.pick[s_sg.cur];
	ride_set_part(&s_sg.car.ride, p->slot, p);
	sg_show_ride();
	miniworld_set_lookat_part(p->slot);
}

static void sg_hide_samantha(void) {
	s_sg.intro = false;
	fe_set_visible(0x3E3934ADu, false);
	fe_set_visible(0xE65A5489u, false);
	fe_set_visible(0x532BDF3Bu, false);
	ulog("UndergroundSamanthaGiveth: Samantha hidden -- %d parts to pick from", s_sg.count);
}

// MakeChoice.
static void sg_choose(void) {
	u8* career = ug_career();
	const CarPart* p = s_sg.pick[s_sg.cur];
	if (p->slot == 0xb && p->x0c == cp_hash("NOHATCHBACK")) {
		const CarPart* sp =
		        cp_get_part(0, 0xb, cp_hash_seeded("_STYLE03_SPOILER", cp_hash(s_sg.car.ride.car)), NULL, CP_ANY_LEVEL);
		career_buy_part(career, sp);
		ulog("UndergroundSamanthaGiveth: the no-hatchback spoiler's _STYLE03_SPOILER %s", sp ? "bought" : "not found");
	}
	career_buy_part(career, p);
	if (p->slot == 0x1f) {
		teller_set_single_vinyl(p->hash);  // UnlockTeller::SetSingleVinylNewlyStyleUnlocked
		ulog("UndergroundSamanthaGiveth: UnlockTeller vinyl bits +0x10 %08lx +0x14 %08lx +0x18 %08lx",
		     (unsigned long)rd32le(teller_base() + 0x10), (unsigned long)rd32le(teller_base() + 0x14),
		     (unsigned long)rd32le(teller_base() + 0x18));
	}
	trade_fill_config(career, &s_sg.car); // PresetCarSlot::FillWithRide
	s_sg.chosen = true;
	ulog("UndergroundSamanthaGiveth: %s (slot 0x%x) bought and fitted; money %d", cp_name(p), p->slot,
	     (int)rd32le(career + 0x1374));
	ug_autosave("Samantha's part"); // 0x12121212: StartProfileAutoSave(0x14141414, 2)
	s_qr.next = jg_leave();         // 0x14141414: LeaveUniqueRewardScreen
}

static void sg_message(u32 msg, int from) {
	(void)from;
	switch (msg) {
	case QR_MSG_LEFT:
	case QR_MSG_RIGHT: { // ScrollPickables: not while Samantha is up; no wrap
		if (s_sg.intro || !s_sg.count)
			break;
		const int was = s_sg.cur;
		if (msg == QR_MSG_LEFT && s_sg.cur > 0)
			s_sg.cur--;
		else if (msg == QR_MSG_RIGHT && s_sg.cur + 1 < s_sg.count)
			s_sg.cur++;
		if (s_sg.cur == was)
			break;
		ts_set_desired(&s_sg.ts, (u32)s_sg.cur);
		sg_redraw();
		sg_preview();
		fesound_event(msg == QR_MSG_LEFT ? FE_SOUND_BROWSER_LEFT : FE_SOUND_BROWSER_RIGHT);
		ulog("UndergroundSamanthaGiveth: part %s", cp_name(s_sg.pick[s_sg.cur]));
		break;
	}
	case QR_MSG_ACCEPT:
	case QR_MSG_PAD_ACCEPT:
	case 0xC519BFC8u:
		if (s_sg.intro) {
			sg_hide_samantha();
			if (!s_sg.count) { // PORT: retail has no case for an empty list
				ulog("UndergroundSamanthaGiveth: nothing to give -- leaving");
				s_qr.next = jg_leave();
			}
		} else if (!s_sg.chosen && s_sg.count) {
			const DialogConfig cfg = { 0x9DA49222u, 0x639u, JG_MSG_CHOSEN, 0x541389E5u, 0, 0, DLG_BUTTON1 };
			dialog_open("GenericDialog.fng", &cfg, NULL);
		}
		break;
	case JG_MSG_CHOSEN:
		if (!s_sg.chosen && s_sg.count)
			sg_choose();
		break;
	case QR_MSG_TICK: {
		static u64 last;
		const u64 now = osGetTime();
		const float dt = last ? (float)(now - last) / 1000.0f : 0.0f;
		last = now;
		if (s_sg.count)
			ts_update(&s_sg.ts, dt > 0.1f ? 0.1f : dt);
		break;
	}
	default: // back (0x911AB364) does nothing
		break;
	}
}

static void sg_keys(u32 down) {
	if (down & KEY_LEFT)
		sg_message(QR_MSG_LEFT, -1);
	if (down & KEY_RIGHT)
		sg_message(QR_MSG_RIGHT, -1);
	if (down & KEY_A) {
		fesound_event(FE_SOUND_MENU_SELECT);
		sg_message(QR_MSG_ACCEPT, -1);
	}
	if (down & KEY_ZL)
		screen_help("MU_UG_SamanthaGiveth.fng");
}

// Rims: the WHEELS parts at level 4 that fit the car; per style the biggest size; then each part
// of a style at its biggest size, its texture the style.
static void sg_add_rims(s8 fit) {
	static const CarPart* rims[SG_MAX];
	static struct {
		u32 style;
		int size;
	} groups[SG_MAX];
	int nr = 0, ng = 0;
	const u32 wheels = cp_hash("WHEELS");
	for (const CarPart* p = cp_get_part(wheels, CP_ANY_SLOT, 0, NULL, CP_ANY_LEVEL); p && nr < SG_MAX;
	     p = cp_get_part(wheels, CP_ANY_SLOT, 0, p, CP_ANY_LEVEL))
		if (p->level == 4 && rim_attr_i(p, RIM_FIT_ATTR) == fit)
			rims[nr++] = p;
	for (int k = 0; k < nr; k++) {
		const u32 st = cp_attr(rims[k], RIM_STYLE_ATTR, 0);
		const int sz = rim_attr_i(rims[k], RIM_SIZE_ATTR);
		int g = 0;
		while (g < ng && groups[g].style != st)
			g++;
		if (g < ng) {
			if (groups[g].size < sz)
				groups[g].size = sz;
		} else if (ng < SG_MAX) {
			groups[ng].style = st;
			groups[ng++].size = sz;
		}
	}
	for (int k = 0; k < nr; k++)
		for (int g = 0; g < ng; g++)
			if (cp_attr(rims[k], RIM_STYLE_ATTR, 0) == groups[g].style &&
			    rim_attr_i(rims[k], RIM_SIZE_ATTR) == groups[g].size)
				sg_add(rims[k], groups[g].style);
}

// The ctor.
static bool sg_enter(void) {
	if (!load_screen("MU_UG_SamanthaGiveth.fng"))
		return false;
	memset(&s_sg, 0, sizeof s_sg);
	ts_init(&s_sg.ts, "master_thumb", "car_thumb");
	s_sg.intro = true;
	const int up = event_visual_unique(career_event_desc(s_ug.event));
	const int slot = career_upgrade_slot(up);
	s_sg.carOk = trade_build_config_ride(ug_career(), &s_sg.car);
	const int carType = config_car_type(ug_career());
	const s8 fit = s_sg.carOk ? (s8)s_sg.car.cti[0xdc] : 0;
	if (slot == 0x11) {
		sg_add_rims(fit);
	} else if (slot >= 0) {
		// The car's (vinyls: car type 0x23's, any car) parts of the slot: Samantha's vinyls, or the
		// level-4 parts (not a hatchback's no-hatchback spoiler).
		const bool vinyl = slot == 0x1f;
		const u32 from = vinyl || !s_sg.carOk ? 0 : cp_hash(s_sg.car.ride.car);
		for (const CarPart* p = cp_get_part(from, slot, 0, NULL, CP_ANY_LEVEL); p;
		     p = cp_get_part(from, slot, 0, p, CP_ANY_LEVEL)) {
			if (vinyl) {
				if (p->group == 0xf && vinyl_samantha_unique(p))
					sg_add(p, vinyl_icon_hash(p, -1));
			} else if (p->level == 4 && !(slot == 0xb && is_hatchback(carType) && p->x0c == cp_hash("NOHATCHBACK"))) {
				sg_add(p, part_icon_hash(p->slot));
			}
		}
	}
	miniworld_set_car_visible(s_sg.carOk); // ShowAllCars
	miniworld_set_dramatic_mode(4);
	if (s_sg.carOk)
		for (int v = 0x1f; v <= 0x22; v++) // a vinyl clears the vinyl layers; a hood its hood vinyls
			if (slot == 0x1f || (slot == 8 && is_hood_vinyl(s_sg.car.ride.ride[v])))
				ride_set_part(&s_sg.car.ride, v, NULL);
	hbb_push();
	gm_push();
	gm_send(GM_MSG_SHOW_STATS);
	if (s_sg.count) {
		ts_snap(&s_sg.ts, 0);
		sg_preview();
	} else if (s_sg.carOk) {
		sg_show_ride();
	}
	sg_redraw();
	const int sp = ug_samantha_reward_speech(s_ug.event);
	if (sp >= 0)
		ug_speak(g_layer, sp, -1, -1);
	ulog("UndergroundSamanthaGiveth: event %d, upgrade type %d (slot 0x%x), %d parts, first %s; speech %d",
	     s_ug.event, up, slot, s_sg.count, s_sg.count ? cp_name(s_sg.pick[0]) : "none", sp);
	return true;
}

// ---- UndergroundMenuScreen ----

static const struct {
	u32 button, blurb;
} k_ugmButtons[] = {
	{ 0xD6D4315Du, 0x112356F6u },  // MapScreen
	{ 0xA936C3A2u, 0xE385E93Bu },  // Customize
	{ 0x74FD9DE5u, 0xA52DFF64u },  // UGRanking
	{ 0xF9A69DBEu, 0x33F5C357u },  // Magazines
	{ 0xF20E404Au, 0x76421903u },  // STATISTICS
	{ 0x001C8ACEu, 0xA52E8CC7u },  // SAVE
};

// The menu's own buttons: qr_loop zeroes g_optionCount (its screens keep their own lists), so
// with the globals the menu took no Up / Down / A (only B) -- the user's report on hardware,
// 2026-11-24, after the first career race.
static struct {
	int opt[MAX_OPTIONS];
	int count;
	int sel;
} s_ugm;

static bool ugm_disabled(u32 button) {
	return career_event_state(ug_career(), 0x71) == 2 &&
	       (button == 0xD6D4315Du || button == 0xA936C3A2u || button == 0x001C8ACEu);
}

static u32 ugm_button_hash(int obj) {
	const FngWidget* w = obj >= 0 ? &g_screen->widgets[obj] : NULL;
	return w && w->hasObjHash ? w->objHash : 0;
}

// MakeChoice 0x800f85c4.
static void ugm_make_choice(u32 b) {
	const bool open = career_event_state(ug_career(), 0x71) != 2;
	u8* career = ug_career();
	if (b == 0xA936C3A2u && open) {
		if (!career[0x1387]) {  // DAT_80324a43: the first Customize plays 04_GUM_s first
			career[0x1387] = 1;
			s_ug.customizeFmv = true;
			s_qr.next = "MU_UG_NewCareerFMV.fng";
		} else {
			gm_send(GM_MSG_SHOW_STATS);
			launch_parts_browser(1, career, "MU_UG_UndergroundMenu.fng");
			s_qr.next = "MU_Garage.fng";
		}
	} else if (b == 0x001C8ACEu && open) {
		// StartProfileSave(0x12340220): PORT, the autosave without its dialog.
		ug_autosave("the menu's Save");
	} else if (b == 0xD6D4315Du && open) {
		s_qr.next = "MU_UG_MapScreen.fng";
	} else if (b == 0x74FD9DE5u) {
		s_qr.next = "MU_UG_RankScreen.fng";
	} else if (b == 0xF20E404Au) {
		s_qr.next = "MU_UG_StatsScreen.fng";
	} else if (b == 0xF9A69DBEu) {
		s_qr.next = "MU_UG_MagazineScreen.fng";
	}
}

static void ugm_highlight(int obj) {
	const u32 b = ugm_button_hash(obj);
	u32 blurb = 0;
	for (size_t k = 0; k < sizeof k_ugmButtons / sizeof k_ugmButtons[0]; k++)
		if (k_ugmButtons[k].button == b)
			blurb = k_ugmButtons[k].blurb;
	fes_set_script(&g_fes, obj, fe_hash_upper("HighLight"), true);
	const int desc = fe_find_object(fe_hash_upper("Description"));
	if (desc >= 0) {
		g_langSet[desc] = blurb;
		fes_set_script(&g_fes, desc, fe_hash_upper("FadeIn"), true);
	}
	ulog("UndergroundMenuScreen: highlight 0x%08lx (blurb 0x%08lx)", (unsigned long)b, (unsigned long)blurb);
}

static void ugm_select(int k) {
	if (k == s_ugm.sel)
		return;
	s_ugm.sel = k;
	fes_set_current_button(&g_fes, s_ugm.opt[k]);
}

// PORT: the PC mouse, as on MU_Main: a tap on a button's text picks it and accepts it.
static int ugm_touched(const touchPosition* t) {
	for (int k = 0; k < s_ugm.count; k++) {
		float r[4];
		if (text_rect(s_ugm.opt[k], r) && t->px >= r[0] - MAIN_TOUCH_PAD && t->px <= r[2] + MAIN_TOUCH_PAD &&
		    t->py >= r[1] - MAIN_TOUCH_PAD && t->py <= r[3] + MAIN_TOUCH_PAD)
			return k;
	}
	return -1;
}

static void ugm_message(u32 msg, int from) {
	if (msg == 0x12345678u) {  // the back dialog's yes: the main menu
		s_qr.next = "MU_Main.fng";
	} else if (msg == FES_MSG_HIGHLIGHT && from >= 0) {
		// NotificationMessage 0x800f8858: event 0x71 done greys Map, Customize and Save again; only
		// the current button, past its "Init" script, lights (the buttons' Init scripts send this
		// message too: without the test every button lit, the user's report 2026-11-24).
		if (career_event_state(ug_career(), 0x71) == 2)
			for (int k = 0; k < s_ugm.count; k++)
				if (ugm_disabled(ugm_button_hash(s_ugm.opt[k])))
					gm_set_color(s_ugm.opt[k], 0x60606060u);
		if (!fe_script_running(from, fe_hash_upper("Init")) && from == g_fes.button)
			ugm_highlight(from);
	} else if (msg == QR_MSG_ACCEPT) {
		const u32 b = ugm_button_hash(s_ugm.opt[s_ugm.sel]);
		s_ug.menuButton = b;
		ugm_make_choice(b);
	} else if (msg == QR_MSG_BACK) {
		const DialogConfig cfg = { 0x798403A4u, 0x639u, 0x12345678u, 0x541389E5u, 0, 0, 0xB8A7C6CDu };
		fesound_event(FE_SOUND_SUMMON_DIALOG);
		dialog_open("GenericDialog.fng", &cfg, NULL);
	}
}

static void ugm_keys(u32 down) {
	if (s_ugm.count && (down & (KEY_UP | KEY_DOWN))) {
		int k = s_ugm.sel;
		for (int n = 0; n < s_ugm.count; n++) {
			k = (k + ((down & KEY_DOWN) ? 1 : s_ugm.count - 1)) % s_ugm.count;
			if (!ugm_disabled(ugm_button_hash(s_ugm.opt[k])))
				break;
		}
		if (k != s_ugm.sel) {
			ugm_select(k);
			fesound_event((down & KEY_DOWN) ? FE_SOUND_MENU_DOWN : FE_SOUND_MENU_UP);
		}
	}
	bool accept = (down & KEY_A) && s_ugm.count;
	if (down & KEY_TOUCH) {
		touchPosition tp;
		hidTouchRead(&tp);
		const int k = ugm_touched(&tp);
		if (k >= 0 && !ugm_disabled(ugm_button_hash(s_ugm.opt[k]))) {
			ugm_select(k);
			accept = true;
		}
	}
	if (accept) {
		fesound_event(FE_SOUND_MENU_SELECT);
		ugm_message(QR_MSG_ACCEPT, -1);
	}
	if (down & KEY_B) {
		fesound_event(FE_SOUND_MENU_BACK);
		ugm_message(QR_MSG_BACK, -1);
	}
	if (down & KEY_ZL)
		screen_help("MU_UG_UndergroundMenu.fng");
}

// The ctor 0x800f8274.
static bool ugm_enter(void) {
	if (!load_screen("MU_UG_UndergroundMenu.fng"))
		return false;
	layout_screen();
	find_options();
	s_ugm.count = g_optionCount;
	memcpy(s_ugm.opt, g_options, sizeof s_ugm.opt);
	// BuildRide of the career car into the CarViewer.
	TradeRide r;
	if (trade_build_config_ride(ug_career(), &r)) {
		static CarRide ride;
		ride = r.ride;
		carloader_load(&ride);
		gm_set_ride(ride.ride, r.cti, r.spec);
	} else
		ulog("UndergroundMenuScreen: the career car (0x%08lx) has no ride", (unsigned long)rd32le(ug_career() + 8));
	hbb_pop();
	gm_push();
	gm_send(GM_MSG_HIDE_STATS);
	gm_send(GM_MSG_SHOW_PKG);  // ShowAllCars
	miniworld_set_car_visible(true);
	miniworld_set_dramatic_mode(1);
	if (career_event_state(ug_career(), 0x71) == 2) {
		for (int k = 0; k < s_ugm.count; k++)
			if (ugm_disabled(ugm_button_hash(s_ugm.opt[k])))
				gm_set_color(s_ugm.opt[k], 0x60606060u);
		s_ug.menuButton = 0x74FD9DE5u;
		if (!s_ug.okShown) {
			s_ug.okShown = true;
			dialog_open("GenericOKDialogMedium.fng", &(const DialogConfig){ 0xB0E803E8u, 0x639u, 0, 0, 0, 0, DLG_BUTTON1 },
			            NULL);
			g_dlg.ok = true;
		}
	} else
		s_ug.okShown = false;
	// "%s" of 0x0013C45E's text with the money ("%d").
	char money[16];
	snprintf(money, sizeof money, "%d", (int)career_money());
	fe_printf(0xD6E229BAu, lang_text(0x0013C45Eu), money);
	s_ugm.sel = 0;
	for (int k = 0; k < s_ugm.count; k++)
		if (ugm_button_hash(s_ugm.opt[k]) == s_ug.menuButton)
			s_ugm.sel = k;
	if (s_ugm.count)
		fes_set_current_button(&g_fes, s_ugm.opt[s_ugm.sel]);
	ulog("UndergroundMenuScreen: %d buttons, money %ld, events won %d", s_ugm.count, (long)career_money(),
	     career_events_completed(ug_career()));
	return s_ugm.count > 0;
}

// ---- TrackMapScroller (MU_TrackMapScroller.fng) ----
// GC Speed.elf: ctor 0x800c97b0, NotificationMessage 0x800c990c, TexturesLoadedCallback 0x800c9a0c,
// NewData 0x800c9b40, TellTrackScrollerAboutNewTrack 0x800c9cd4, SelectableTrack::
// CalcTrackImageHash 0x800c7924 / CalcEffectImageHash 0x800c7a38. The images are GLOBAL/DYNTEX.BIN's
// (retail streams them in; the port keeps DYNTEX loaded, so they are there at once).
#define TMS_SPRINT_EFFECT 0xA3989AACu
#define TMS_SPRINT_IMAGE  0x3B8ED302u
#define TMS_TRACK_IMAGE   0xF4734A97u
#define TMS_TRACK_EFFECT  0x790C04E1u

static struct {
	bool pushed;
	bool sprint;  // +0x44: TrackInfo +0x74 bit 2
	bool loaded;  // +0x48 / +0x4c: both textures in
} s_tms;

static void tms_set_tex(u32 obj, u32 hash) {
	const int o = fe_find_object(obj);
	if (o >= 0)
		g_texSet[o] = hash;
}

static void tms_push(void) {
	if (s_tms.pushed)
		return;
	const int was = g_layer;
	g_layer = TMS_LAYER;
	if (load_screen("MU_TrackMapScroller.fng")) {
		layout_screen();
		memset(&s_tms, 0, sizeof s_tms);
		s_tms.pushed = true;
		fe_set_visible(TMS_TRACK_IMAGE, false);
		fe_set_visible(TMS_TRACK_EFFECT, false);
		fe_set_visible(TMS_SPRINT_IMAGE, false);
		fe_set_visible(TMS_SPRINT_EFFECT, false);
		fes_set_script(&g_fes, fe_find_object(TMS_TRACK_EFFECT), fe_hash_upper("PULSE"), true);
		fes_set_script(&g_fes, fe_find_object(TMS_SPRINT_EFFECT), fe_hash_upper("PULSE"), true);
		ulog("MU_TrackMapScroller.fng pushed: %d objects", g_screen->widgetCount);
	}
	g_layer = was;
}

static void tms_pop(void) {
	if (!s_tms.pushed)
		return;
	const int was = g_layer;
	g_layer = TMS_LAYER;
	free(g_screen);
	g_screen = NULL;
	g_layer = was;
	s_tms.pushed = false;
}

// TellTrackScrollerAboutNewTrack + NewData + TexturesLoadedCallback.
static void tms_new_track(int track) {
	if (!s_tms.pushed)
		return;
	const u8* ti = ti_get(track);
	if (!ti)
		return;
	char b[32];
	u32 image;
	if (track < 0x44c || (track >= 0x4b0 && track < 0x514)) {
		snprintf(b, sizeof b, "TRACK_%d", track);
		image = cp_hash(b);
	} else if (track < 0x4b0) {
		const bool back2 = track == 0x44d || track == 0x44e || track == 0x452 || track == 0x453 || track == 0x454 ||
		                   track == 0x455;
		image = cp_hash(back2 ? "SPRINT_TRACKS_BACK2" : "SPRINT_TRACKS_BACK");
	} else
		image = cp_hash(track < 0x519 ? "DRIFT_TRACKS_BACK" : "DRIFT_TRACKS_BACK2");
	snprintf(b, sizeof b, "TRACK_%d_SPLINE", track);
	const u32 effect = cp_hash(b);
	const int was = g_layer;
	g_layer = TMS_LAYER;
	s_tms.sprint = ti_point_to_point(ti) != 0;
	tms_set_tex(TMS_TRACK_IMAGE, image);
	tms_set_tex(TMS_SPRINT_IMAGE, image);
	tms_set_tex(TMS_SPRINT_EFFECT, effect);
	tms_set_tex(TMS_TRACK_EFFECT, effect);
	s_tms.loaded = true;
	// NotificationMessage's tick with both textures in: the circuit's or the sprint's pair shown.
	fe_set_visible(TMS_TRACK_IMAGE, !s_tms.sprint);
	fe_set_visible(TMS_TRACK_EFFECT, !s_tms.sprint);
	fe_set_visible(TMS_SPRINT_IMAGE, s_tms.sprint);
	fe_set_visible(TMS_SPRINT_EFFECT, s_tms.sprint);
	g_layer = was;
	ulog("MU_TrackMapScroller.fng: track %d (%s) -- image 0x%08lx, spline 0x%08lx", track,
	     s_tms.sprint ? "sprint" : "circuit", (unsigned long)image, (unsigned long)effect);
}

static void tms_draw(void) {
	if (!s_tms.pushed)
		return;
	const int was = g_layer;
	g_layer = TMS_LAYER;
	fe_tick();
	u32 m;
	int from;
	while (fes_pop_game_message(&g_fes, &m, &from)) {
	}
	draw_screen();
	g_layer = was;
}

// ---- UndergroundMapScreen and UndergroundBriefScreen ----

static struct {
	TScroller ts;
	int ev[CAREER_MAP_SLOTS], count, cur;
	bool brief;              // MU_UG_EventBriefing.fng pushed (layer 1)
	bool briefMag;           // +0x48: IsMagazineEvent
	bool briefSpoke;         // +0x50: the magazine line said (or none to say)
	bool briefPre;           // +0x54: PlayPreRaceSpeech played a line
	int briefDecide;         // +0x40: the event is a kind 2 / 3 (accept or decline first)
	int briefState;          // +0x44: 1 accept / decline, 2 the difficulties
	int briefButton[3], briefCount, briefCur;
	const char* next;
} s_ump;

static const char* ump_type_name(int type) {
	switch (type) {
	case 0: return "CIRCUIT";
	case 1: return "DRAG";
	case 2: return "SPRINT";
	case 3: return "DRIFT";
	case 4: return "TIME_TRIAL";
	case 5: return "LAP_KNOCKOUT";
	default: return "";
	}
}

// CalcEventTypeNameHash 0x800d3228.
static u32 ump_type_name_hash(const u8* d) {
	static const u32 k[6] = { 0xE8E55AF1u, 0x7A19A47Cu, 0x89F7493Eu, 0xBD4E5637u, 0x061CFFE8u, 0x789301B4u };
	if (rd32le(d + 4) == 1)
		return 0xE2C9114Bu;
	const u32 t = rd32le(d + 8);
	return t < 6 ? k[t] : 0;
}

// Redraw 0x800d3520.
static void ump_redraw(void) {
	if (!s_ump.count)
		return;
	const u8* d = career_event_desc(s_ump.ev[s_ump.cur]);
	if (!d)
		return;
	fe_set_language_at(fe_find_object(0x3B1E1762u), ump_type_name_hash(d));
	fe_printf(0x0013C45Eu, "Cash: %d", (int)career_money());
	fe_printf(0xE2EE606Cu, "Entry Fee: %d", (int)ug_rdf(d + 0x10));
	char b[48];
	snprintf(b, sizeof b, "EVENT_%d_TITLE", (int)rd32le(d));
	fe_set_language_at(fe_find_object(0x1E2640FAu), cp_hash(b));
	const u32 t = rd32le(d + 8);
	if (t == 0 || t == 3 || t == 5) {
		fe_printf(0xC73329B8u, lang_text(0x539F2295u), (int)(s8)d[0x7a]);
		fe_set_visible(0xC73329B8u, true);
	} else
		fe_set_visible(0xC73329B8u, false);
	fe_printf(0x480A1021u, lang_text(0x1A40EAEFu), career_events_completed(ug_career()), 0x6f);
	tms_new_track((s16)(d[0x78] | d[0x79] << 8));  // TellTrackScrollerAboutNewTrack
}

// RebuildMap 0x800d32cc: the event map's events, each a node with its mode icon; the current one the
// map's kind-8 event (the safety event), else the first.
static void ump_rebuild(void) {
	ts_init(&s_ump.ts, "master_thumb", "thumb");
	int evs[CAREER_MAP_SLOTS];
	const int n = career_get_event_map(ug_career(), evs);
	s_ump.count = 0;
	s_ump.cur = 0;
	char order[200];
	int len = 0;
	order[0] = 0;
	for (int k = 0; k < n && k < CAREER_MAP_SLOTS; k++) {
		const u8* d = career_event_desc(evs[k]);
		if (!d)
			continue;
		if (rd32le(d + 4) == 8)
			s_ump.cur = s_ump.count;
		s_ump.ev[s_ump.count++] = evs[k];
		const int o = ts_add_node(&s_ump.ts, (u32)evs[k], false, true);
		char b[64];
		snprintf(b, sizeof b, "MODE_ICON_%s%s", ump_type_name((int)rd32le(d + 8)), rd32le(d + 4) == 1 ? "_TOURNAMENT" : "");
		if (o >= 0)
			g_texSet[o] = cp_hash(b);
		if (len < (int)sizeof(order) - 12)
			len += snprintf(order + len, sizeof(order) - (size_t)len, " %d", evs[k]);
	}
	ulog("UndergroundMapScreen: %d events on the map:%s", s_ump.count, order);
	if (s_ump.count)
		ts_snap(&s_ump.ts, (u32)s_ump.ev[s_ump.cur]);
	ump_redraw();
}

// The briefing's objects are looked up on its own layer.
#define UB_EASY    0x0014DD31u
#define UB_MEDIUM  0x6BAA2200u
#define UB_HARD    0x0016821Eu
#define UB_ACCEPT  0x4F876B6Fu
#define UB_DECLINE 0x2C119933u

static const u8* ub_desc(void) {
	return s_ump.count ? career_event_desc(s_ump.ev[s_ump.cur]) : NULL;
}

// RedrawDescription 0x800d4378: EVENT_%d_DESCRIPTION (a time trial's with its time).
static void ub_redraw_description(int skill) {
	const u8* d = ub_desc();
	if (!d)
		return;
	char b[48];
	snprintf(b, sizeof b, "EVENT_%d_DESCRIPTION", (int)rd32le(d));
	if (rd32le(d + 8) == 4) {
		const float t = ug_rdf(d + 0x1c + (skill >= 0 && skill < 3 ? skill : 0) * 4);
		const int hund = (int)(t * 100.0f + 0.5f);
		char ts[24];
		snprintf(ts, sizeof ts, "%d:%02d.%02d", hund / 6000, hund / 100 % 60, hund % 100);
		fe_printf(0x5B517BD7u, lang_text(cp_hash(b)), ts);
	} else
		fe_set_language_at(fe_find_object(0x5B517BD7u), cp_hash(b));
}

static int ub_skill_of(int obj) {
	const u32 h = obj >= 0 && g_screen->widgets[obj].hasObjHash ? g_screen->widgets[obj].objHash : 0;
	return h == UB_HARD ? 2 : h == UB_MEDIUM ? 1 : 0;
}

// Redraw 0x800d3ea4 and SetFirstButton 0x800d42b0.
static void ub_redraw(void) {
	const u8* d = ub_desc();
	if (!d)
		return;
	const bool decide = s_ump.briefDecide && s_ump.briefState == 1;
	fe_set_visible(UB_ACCEPT, decide);
	fe_set_visible(UB_DECLINE, decide);
	fe_set_visible(UB_EASY, !decide);
	fe_set_visible(UB_MEDIUM, !decide);
	fe_set_visible(UB_HARD, !decide);
	fe_set_visible(0x64DDFDFFu, !decide);
	fe_set_visible(0x22AD620Eu, !decide);
	fe_set_visible(0x3434E0ACu, !decide);
	s_ump.briefCount = 0;
	if (decide) {
		s_ump.briefButton[s_ump.briefCount++] = fe_find_object(UB_ACCEPT);
		s_ump.briefButton[s_ump.briefCount++] = fe_find_object(UB_DECLINE);
	} else {
		s_ump.briefButton[s_ump.briefCount++] = fe_find_object(UB_EASY);
		s_ump.briefButton[s_ump.briefCount++] = fe_find_object(UB_MEDIUM);
		s_ump.briefButton[s_ump.briefCount++] = fe_find_object(UB_HARD);
	}
	fe_printf(0x7C6B5E6Au, "Event %d", (int)rd32le(d));
	fe_printf(0x64DDFDFFu, "%d", (int)ug_rdf(d + 0x28));
	fe_printf(0x22AD620Eu, "%d", (int)ug_rdf(d + 0x2c));
	fe_printf(0x3434E0ACu, "%d", (int)ug_rdf(d + 0x30));
	char b[48];
	const int track = (s16)(d[0x78] | d[0x79] << 8);
	snprintf(b, sizeof b, d[0x7b] ? "REVERSE_TRACK_NAME_%d" : "TRACK_NAME_%d", track);
	fe_set_language_at(fe_find_object(0x0F2CD475u), cp_hash(b));
	const u32 head = rd32le(d + 0x130);  // GC +0x124: the headshot's texture
	fe_set_visible(0x02E8AF64u, head != 0);
	fe_set_visible(0x4E31EE9Fu, head != 0);
	if (head) {
		const int img = fe_find_object(0x02E8AF64u);
		if (img >= 0)
			g_texSet[img] = head;
		ulog("UndergroundBriefScreen: MapHeadShotToCharacter (0x%08lx) not yet", (unsigned long)head);
	}
	// DAT_80323a04 is the career's +0x348 (FECareerManager 0x803236bc): saved with the profile.
	s_ug.diff = (int)rd32le(ug_career() + 0x348);
	ub_redraw_description(s_ug.diff);
	snprintf(b, sizeof b, "EVENT_%d_REWARD_BLURB", (int)rd32le(d));
	fe_set_language_at(fe_find_object(0x7C34F6DBu), cp_hash(b));
	s_ump.briefCur = decide ? 0 : (s_ug.diff >= 0 && s_ug.diff < 3 ? s_ug.diff : 1);
	if (s_ump.briefButton[s_ump.briefCur] >= 0)
		fes_set_current_button(&g_fes, s_ump.briefButton[s_ump.briefCur]);
	ulog("UndergroundBriefScreen: SetFirstButton %d (buttons %d %d %d)", s_ump.briefCur, s_ump.briefButton[0],
	     s_ump.briefButton[1], s_ump.briefCount > 2 ? s_ump.briefButton[2] : -1);
}

static void ub_magazine_speech(int ev) {
	if (!s_ump.briefMag)
		return;
	const int ix = ug_magazine_speech_ix(ev);
	if (ix > 0)
		ug_speak(1, 0x59, ix, 0);
}

static void ub_open(void) {
	g_layer = 1;
	if (!load_screen("MU_UG_EventBriefing.fng")) {
		g_layer = 0;
		return;
	}
	const u8* d = ub_desc();
	const int kind = d ? (int)rd32le(d + 4) : 0;
	s_ump.briefDecide = kind == 2 || kind == 3;
	s_ump.briefState = s_ump.briefDecide ? 1 : 2;
	// The ctor 0x800d3be0: StopSpeechStream; the pre-race line, else the magazine event's (0x59,
	// GetMagazineSpeechIx, 0); IsEventWithSpecialCharacterPreSpeech is always 0.
	fespeech_stop();
	const int ev = d ? (int)rd32le(d) : 0;
	s_ump.briefMag = d && ug_is_magazine_event(d);
	s_ump.briefPre = ug_prerace_speech(1, ev);
	s_ump.briefSpoke = false;
	if (!s_ump.briefPre) {
		ub_magazine_speech(ev);
		s_ump.briefSpoke = true;
	}
	ub_redraw();
	layout_screen();
	g_layer = 0;
	s_ump.brief = true;
	ulog("UndergroundBriefScreen: event %d pushed%s", s_ump.ev[s_ump.cur], s_ump.briefDecide ? " (accept / decline)" : "");
}

static void ub_pop(void) {
	speech_layer_closed(1);  // ~UndergroundBriefScreen 0x800d3a18: StopSpeechStream
	g_layer = 1;
	free(g_screen);
	g_screen = NULL;
	g_layer = 0;
	s_ump.brief = false;
}

// LaunchCurrentEvent 0x800d448c.
static void ub_launch(int skill) {
	const u8* d = ub_desc();
	s_ug.diff = skill;
	wr32le(ug_career() + 0x348, (u32)skill);  // DAT_80323a04 = career +0x348
	s_ug.event = (int)rd32le(d);
	career_commit_enter(ug_career(), s_ug.event);
	ulog("UndergroundBriefScreen: event %d entered at difficulty %d (EnableCareerGameTips not yet)", s_ug.event, skill);
	if (!d[0xac] || ug_premovie_in_map(s_ug.event))
		s_ump.next = UG_PKG_RACE;
	else
		s_ump.next = "MU_UG_NewCareerFMV.fng";
}

// NotificationMessage 0x800d472c's accept.
static void ub_accept(void) {
	const u8* d = ub_desc();
	if (!d)
		return;
	const int obj = s_ump.briefButton[s_ump.briefCur];
	if (s_ump.briefDecide && s_ump.briefState == 1) {
		if (s_ump.briefCur == 0) {
			s_ump.briefState = 2;
			g_layer = 1;
			ub_redraw();
			g_layer = 0;
		} else {
			// DeclineCurrentEvent, the map rebuilt, INCOMING_TEXT shown, the briefing popped.
			career_commit_decline(ug_career(), (int)rd32le(d));
			ub_pop();
			ump_rebuild();
			fe_set_visible(fe_hash_upper("INCOMING_TEXT"), true);
		}
		return;
	}
	(void)obj;
	// EnoughStarsForEvent 0x800d45a4: the career car's reputation against +0x18.
	TradeRide r;
	const float stars = trade_build_config_ride(ug_career(), &r) ? ri_reputation((const CarPart* const*)r.ride.ride) : 0.0f;
	const int need = (int)rd32le(d + 0x18);
	if (!((float)need <= stars)) {
		char b[256];
		snprintf(b, sizeof b, lang_text(need == 1 ? 0x710DE2C6u : 0x92CA3BD9u), need);
		dialog_open("GenericOKDialogMedium.fng", &(const DialogConfig){ 0x92CA3BD9u, 0x639u, 0, 0, 0, 0, DLG_BUTTON1 }, b);
		g_dlg.ok = true;
		ulog("UndergroundBriefScreen: %.2f stars, %d needed -- GenericOKDialogMedium.fng", (double)stars, need);
		return;
	}
	if (rd32le(d + 4) == 1)
		ulog("UndergroundBriefScreen: a tournament -- AreAllUnlockedPhysicsUpgradesPurchased not yet checked");
	ub_launch(s_ump.briefCur);
}

static void ub_back(void) {
	if (s_ump.briefDecide && s_ump.briefState == 2) {
		s_ump.briefState = 1;
		g_layer = 1;
		ub_redraw();
		g_layer = 0;
		return;
	}
	ub_pop();
	fe_set_visible(fe_hash_upper("INCOMING_TEXT"), true);
}

// NotificationMessage 0x800d472c's tick: after the pre-race line, a magazine event's line.
static void ub_speech_tick(void) {
	if (s_ump.briefSpoke || !s_ump.briefPre || !s_ump.briefMag || fespeech_playing())
		return;
	const u8* d = ub_desc();
	ub_magazine_speech(d ? (int)rd32le(d) : 0);
	s_ump.briefSpoke = true;
}

static void ub_frame(u32 down) {
	ub_speech_tick();
	g_layer = 1;
	fe_tick();
	u32 m;
	int from;
	while (fes_pop_game_message(&g_fes, &m, &from))
		if (m == FES_MSG_HIGHLIGHT && from >= 0 && !(s_ump.briefDecide && s_ump.briefState == 1))
			ub_redraw_description(ub_skill_of(from));
	if (s_ump.briefCount && (down & (KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT))) {
		const bool next = (down & (KEY_DOWN | KEY_RIGHT)) != 0;
		const int k = next ? s_ump.briefCur + 1 : s_ump.briefCur - 1;  // FEngSetButtonWrapMode(0)
		if (k >= 0 && k < s_ump.briefCount && s_ump.briefButton[k] >= 0) {
			s_ump.briefCur = k;
			fes_set_current_button(&g_fes, s_ump.briefButton[k]);
			ulog("UndergroundBriefScreen: button %d (keys 0x%lx)", k, (unsigned long)down);
			fesound_event(next ? FE_SOUND_MENU_DOWN : FE_SOUND_MENU_UP);
		}
	}
	const bool a = (down & KEY_A) != 0, b = (down & KEY_B) != 0;
	g_layer = 0;
	if (a) {
		fesound_event(FE_SOUND_MENU_SELECT);
		ub_accept();
	} else if (b) {
		fesound_event(FE_SOUND_MENU_BACK);
		ub_back();
	}
}

static void ump_scroll(u32 msg) {
	const int was = s_ump.cur;
	if (msg == CC_MSG_LEFT && s_ump.cur > 0)
		s_ump.cur--;
	else if (msg == CC_MSG_RIGHT && s_ump.cur + 1 < s_ump.count)
		s_ump.cur++;
	if (s_ump.cur == was)
		return;
	ts_set_desired(&s_ump.ts, (u32)s_ump.ev[s_ump.cur]);
	ump_redraw();
	fesound_event(msg == CC_MSG_LEFT ? FE_SOUND_BROWSER_LEFT : FE_SOUND_BROWSER_RIGHT);
}

// The map's accept (0x0C407210 / 0x406415E3): INCOMING_TEXT hidden, then a pre-movie or the briefing.
static void ump_accept(void) {
	if (!s_ump.count)
		return;
	fe_set_visible(fe_hash_upper("INCOMING_TEXT"), false);
	const int ev = s_ump.ev[s_ump.cur];
	if (ug_premovie_in_map(ev)) {
		s_ug.mapPreMovie = ev;  // DoShowPreMovieInMap 0x800d3768
		s_ump.next = "MU_UG_NewCareerFMV.fng";
		return;
	}
	ub_open();
}

// The map's own loop: the briefing over it when pushed, a dialog over both.
static const char* run_map_screen(C3D_RenderTarget* top, C3D_RenderTarget* bot, bool openBrief, bool* alive) {
	*alive = true;
	if (!load_screen("MU_UG_MapScreen.fng"))
		return "MU_UG_UndergroundMenu.fng";
	// The ctor 0x800d2fc4: HideAllCars, GarageMain popped, MU_TrackMapScroller.fng pushed.
	// PORT (the user, 2026-11-23): the car stays on the top screen -- the map is on the bottom one.
	gm_pop();
	{
		TradeRide r;
		if (trade_build_config_ride(ug_career(), &r)) {
			static CarRide ride;
			ride = r.ride;
			carloader_load(&ride);
			miniworld_set_car_visible(true);
		} else
			miniworld_set_car_visible(false);
	}
	tms_push();
	memset(&s_ump, 0, sizeof s_ump);
	ump_rebuild();
	layout_screen();
	g_optionCount = 0;
	for (int k = 0; k < s_ump.count; k++)
		if (openBrief && s_ump.ev[k] == s_ug.event)
			s_ump.cur = k;
	if (openBrief) {
		ts_snap(&s_ump.ts, (u32)s_ump.ev[s_ump.cur]);
		ump_redraw();
		hbb_push();
		ub_open();
	}
	u64 last = osGetTime();
	while ((*alive = aptMainLoop()) && !s_ump.next) {
		hidScanInput();
		const u32 down = fe_keys_down();
		fe_tick();
		u32 m;
		int from;
		while (fes_pop_game_message(&g_fes, &m, &from)) {
		}
		const u64 now = osGetTime();
		const float dt = (float)(now - last) / 1000.0f;
		last = now;
		ts_update(&s_ump.ts, dt > 0.1f ? 0.1f : dt);
		if (g_dlg.open) {
			dialog_frame(down);
		} else if (s_ump.brief) {
			ub_frame(down);
		} else {
			if (down & KEY_LEFT)
				ump_scroll(CC_MSG_LEFT);
			if (down & KEY_RIGHT)
				ump_scroll(CC_MSG_RIGHT);
			if (down & KEY_A) {
				fesound_event(FE_SOUND_MENU_SELECT);
				ump_accept();
			}
			if (down & KEY_B) {
				fesound_event(FE_SOUND_MENU_BACK);
				s_ump.next = "MU_UG_UndergroundMenu.fng";
			}
			if (down & KEY_ZL)
				screen_help("MU_UG_MapScreen.fng");
		}
		frame_begin(top, bot);
		draw_backdrop();
		C2D_SceneBegin(bot);
		draw_menu_bg();
		hbb_draw();
		// The scroller is pushed from the map's ctor: under the map's own objects.
		tms_draw();
		draw_screen();
		if (s_ump.brief) {
			g_layer = 1;
			draw_screen();
			g_layer = 0;
		}
		dialog_draw();
		frame_end();
	}
	if (g_dlg.open)
		dialog_pop();
	if (s_ump.brief)
		ub_pop();
	tms_pop();
	if (s_ump.next && strcmp(s_ump.next, "MU_UG_MapScreen.fng") != 0)
		hbb_pop();
	ulog("UndergroundMapScreen: -> %s", s_ump.next ? s_ump.next : "(closing)");
	return s_ump.next;
}

// MU_Main's Underground: the screens by package until one goes back to the main menu. False when
// the app is closing.
static bool run_underground(C3D_RenderTarget* top, C3D_RenderTarget* bot) {
	g_majorMode = 1;
	const u8* career = ug_career();
	const char* pkg = career_event_state(career, 0) != 2 && career_event_state(career, 0x71) != 2
	                      ? "MU_UG_Explained.fng"
	                      : "MU_UG_UndergroundMenu.fng";
	career_recalculate_map_state(ug_career());
	for (;;) {
		bool alive = true, ok;
		ulog("Underground: %s", pkg);
		const char* next = NULL;
		if (strcmp(pkg, "MU_UG_Explained.fng") == 0) {
			ok = load_screen("MU_UG_Explained.fng");
			alive = ok ? qr_loop(top, bot, ugx_message, ugx_keys) : true;
			next = ok ? s_qr.next : "MU_Main.fng";
		} else if (strcmp(pkg, "MU_UG_NewCareerFMV.fng") == 0) {
			next = ug_new_career_fmv(top, bot, &alive);
		} else if (strcmp(pkg, "MU_UG_NewCareerExtroFMV.fng") == 0) {
			next = ug_extro_fmv(top, bot, &alive);
		} else if (strcmp(pkg, UG_PKG_RACE) == 0) {
			next = ug_run_race();
		} else if (strcmp(pkg, "MU_UG_ChooseCareerCar.fng") == 0) {
			ok = ucc_enter();
			alive = ok ? qr_loop(top, bot, ucc_message, ucc_keys) : true;
			if (ok)
				gm_send(GM_MSG_LOGO_OFF);
			next = ok ? s_qr.next : "MU_UG_MapScreen.fng";
		} else if (strcmp(pkg, "MU_UG_JunkmanGiveth.fng") == 0) {
			ok = jg_enter();
			alive = ok ? qr_loop(top, bot, jg_message, jg_keys) : true;
			next = ok ? s_qr.next : jg_leave();
		} else if (strcmp(pkg, "MU_UG_SamanthaGiveth.fng") == 0) {
			ok = sg_enter();
			alive = ok ? qr_loop(top, bot, sg_message, sg_keys) : true;
			next = ok ? s_qr.next : jg_leave();
		} else if (strcmp(pkg, "MU_UG_MagazineGiveth.fng") == 0) {
			ok = mg_enter();
			alive = ok ? qr_loop(top, bot, mg_message, mg_keys) : true;
			next = ok ? s_qr.next : mg_leave();
		} else if (strcmp(pkg, "DummyMagazine.fng") == 0) {
			next = run_magazine_screen(top, bot, &alive);
		} else if (strcmp(pkg, "MU_UG_MagazineScreen.fng") == 0) {
			ok = mz_enter();
			alive = ok ? qr_loop(top, bot, mz_message, mz_keys) : true;
			next = ok ? s_qr.next : "MU_UG_UndergroundMenu.fng";
			if (ok)
				mz_leave();
		} else if (strcmp(pkg, "MU_UG_RankScreen.fng") == 0) {
			ok = rk_enter();
			alive = ok ? qr_loop(top, bot, rk_message, rk_keys) : true;
			next = ok ? s_qr.next : "MU_UG_UndergroundMenu.fng";
		} else if (strcmp(pkg, "MU_UG_StatsScreen.fng") == 0) {
			ok = st_enter();
			alive = ok ? qr_loop(top, bot, st_message, st_keys) : true;
			next = ok ? s_qr.next : "MU_UG_UndergroundMenu.fng";
		} else if (strcmp(pkg, "MU_UG_UndergroundMenu.fng") == 0) {
			ok = ugm_enter();
			if (ok)  // qr_loop zeroes g_optionCount; the menu keeps its own (s_ugm)
				alive = qr_loop(top, bot, ugm_message, ugm_keys);
			next = ok ? s_qr.next : "MU_Main.fng";
		} else if (strcmp(pkg, "MU_UG_MapScreen.fng") == 0 || strcmp(pkg, "MU_UG_MapScreen.fng:brief") == 0) {
			next = run_map_screen(top, bot, strcmp(pkg, "MU_UG_MapScreen.fng:brief") == 0, &alive);
		} else if (strcmp(pkg, "MU_Garage.fng") == 0) {
			const char* to = NULL;
			alive = run_parts_browser(top, bot, &to);
			next = to ? to : "MU_UG_UndergroundMenu.fng";
		} else {
			return true;  // MU_Main.fng
		}
		if (!alive)
			return false;
		pkg = next ? next : "MU_Main.fng";
	}
}

// ---- HOME and sleep (TASKS.md #82) ---------------------------------------------------------
// PORT: the GameCube has neither. libctru's aptMainLoop runs the HOME menu and sleep itself (ndsp
// holds the voices over both, the race loop clamps the long frame to 0.1 s); the port's part is to
// pause a running race, as the PC game does when its window loses focus, so the player comes back
// to the pause menu instead of a car that drove on.
static aptHookCookie s_aptCookie;
static volatile bool s_aptPauseRace;

static void apt_hook(APT_HookType hook, void* param) {
	(void)param;
	if (hook == APTHOOK_ONSUSPEND || hook == APTHOOK_ONSLEEP)
		s_aptPauseRace = true;
}

// True once after a HOME or sleep since the last call.
static bool apt_take_pause_request(void) {
	const bool r = s_aptPauseRace;
	s_aptPauseRace = false;
	return r;
}

// HOME > Close (or power off) mid-race: leave now. The options are saved as main's quit does; the
// world, the threads and the buffers go with the process (libctru's __appExit tells APT). No
// C3D_Fini: it waits for the GPU, which is not the app's any more.
static void app_quit_now(const char* where) {
	ulog("exit: the app is closing (HOME > Close) in %s -- leaving at once", where);
	opt_write("exit, 0x41c3d0");
	audioExit();
	dbglog_exit();
	exit(0);
}

// ---- main ----------------------------------------------------------------------------------

int main(int argc, char** argv) {
	gfxInitDefault();
	osSetSpeedupEnable(true);
	aptHook(&s_aptCookie, apt_hook, NULL);
	dbglog_init();
	dbglog_start(true);
	ulog("NFSUG-3DS build %s", g_buildStamp);
	ulog("heaps: grant %lu KB (%lu used at launch), linear %lu KB (asked %lu, %lu tries), malloc %lu KB (asked %lu, "
	     "%lu tries)", (unsigned long)(g_heapInfo.commitMax >> 10), (unsigned long)(g_heapInfo.commitUsed >> 10),
	     (unsigned long)(g_heapInfo.linearGot >> 10), (unsigned long)(g_heapInfo.linearAsked >> 10),
	     (unsigned long)g_heapInfo.linearTries, (unsigned long)(g_heapInfo.heapGot >> 10),
	     (unsigned long)(g_heapInfo.heapAsked >> 10), (unsigned long)g_heapInfo.heapTries);
	// InitializeEverything 0x800476e8: SeedRandomNumber.
	b_seed_random_number();

	// PORT: New 3DS only (CONTINUE.MD §0). An Old 3DS gets a message and START to quit
	// instead of a port that cannot hold its frame rate or memory budget.
	bool isNew = false;
	if (R_FAILED(APT_CheckNew3DS(&isNew)) || !isNew) {
		ulog("not a New 3DS -- exiting");
		consoleInit(GFX_TOP, NULL);
		printf("\n  NFSUG-3DS needs a New Nintendo 3DS,\n  New 3DS XL or New 2DS XL.\n\n  Press START to exit.\n");
		while (aptMainLoop()) {
			hidScanInput();
			if (hidKeysDown() & KEY_START)
				break;
			gspWaitForVBlank();
		}
		dbglog_exit();
		gfxExit();
		return 0;
	}

	// The config is read before the GPU comes up: it only reads files, and the wireless soak below
	// takes the top screen as a text console in place of the game.
	load_config(argc, argv);
	// The local wireless link's soak (#96a, wirelesstest.h, from NFSU2-3DS #321a), in place of the
	// game: "WirelessTest=1" hosts, "2" joins.
	if (g_wirelessTest == 1 || g_wirelessTest == 2) {
		consoleInit(GFX_TOP, NULL);
		ulog("wireless: link soak, mode %d, %d s, %d consoles", g_wirelessTest, g_wirelessTestSeconds,
			g_wirelessTestConsoles);
		int rc = wirelesstest_run(g_wirelessTest, g_wirelessTestSeconds, g_wirelessTestConsoles, wireless_log);
		ulog("wireless: soak done, rc=%d", rc);
		printf("\n\nPress START to exit.");
		while (aptMainLoop()) {
			hidScanInput();
			if (hidKeysDown() & KEY_START)
				break;
			gfxFlushBuffers();
			gfxSwapBuffers();
			gspWaitForVBlank();
		}
		dbglog_exit();
		gfxExit();
		return 0;
	}

	// NFSU2-3DS's command buffer: 8 x citro3d's default. The backdrop's frame (the env faces, the
	// car's three passes) does not fit the default's 256 KB.
	C3D_Init(C3D_DEFAULT_CMDBUF_SIZE * 8);
	C2D_Init(C2D_DEFAULT_MAX_OBJECTS * 2);
	C2D_Prepare();
	gpuwatch_start(); // #30: logs a stuck GPU queue (1 s) or no frame (5 s), with the stage
	gpuwatch_stage("boot");
	// The top screen gets a depth buffer for the 3D backdrop (#93); citro2d's screen targets
	// have none. Same output flags as C2D_CreateScreenTarget.
	C3D_RenderTarget* top = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
	s_topTarget = top;
	C3D_RenderTargetSetOutput(top, GFX_TOP, GFX_LEFT,
		GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) |
		GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8) |
		GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO));
	topres_init(top);  // PORT (#100): Auto's 800 x 240 swaps this target's buffers
	s_topRight = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
	if (!s_topRight)
		ulog("Stereo3D: no VRAM for the right eye -- races stay 2-D");
	C3D_RenderTarget* bot = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
	s_botTarget = bot;
	texcache_init(&g_tex);

	// The data mods (modfs.h, #9): GameDir/mods/<name>/... over the stock files, indexed once
	// before the first asset is read; the fopen / stat wraps do the rest.
	modfs_init(g_gameDir, g_modsSet ? g_mods : NULL, mlog);
	testinput_enable_if_present(); // PORT test hook: the Azahar scripts create /nfsug_keys.txt
	// NDSP (audio.c, from NFSU2-3DS). Without sdmc:/3ds/dspfirm.cdc it stays off and every sound
	// call is a no-op, so the game runs silent.
	if (audioInit())
		ulog("audio: NDSP up");
	else
		ulog("audio: no DSP (sdmc:/3ds/dspfirm.cdc missing, or ndspInit failed) -- silent");
	opt_apply_volumes();  // the profile's cAudioSettings (EAXSound::UpdateVolumes)
	{
		// The front-end's common sounds (EAXCommon's bank; fesound.h).
		char abk[300];
		game_path(abk, sizeof(abk), "SOUND/GLOBAL/FE_COMMON_MB.ABK");
		fesound_load(abk);
		// The graphics settings until a profile's "<name>.cfg" is read (display.h, #100).
		display_first_run(&g_display);
		display_boot_res();  // PORT: the last profile's resolution from the first screen on
		// The front-end music (EA Trax; femusic.h).
		char ast[300];
		game_path(abk, sizeof(abk), "SOUND/STRMBANK/STRM_MUSIC_UG0_MB.ABK");
		game_path(ast, sizeof(ast), "SNDSTREAMS/STRM_MUSIC_UG0_MB.AST");
		femusic_init(abk, ast);
		// The front end's speech (fespeech.h; the PC ships only English).
		game_path(abk, sizeof(abk), "SOUND/STRMBANK/STRM_ENGLISH_SPEECH_MB.ABK");
		game_path(ast, sizeof(ast), "SPEECHSTREAMS/STRM_ENGLISH_SPEECH_MB.AST");
		fespeech_init(abk, ast);
		// The race ambience (ambstream.h, #97).
		char abk2[300], ast2[300];
		game_path(abk, sizeof(abk), "SOUND/STRMBANK/STRM_AMB_STEREO_MB.ABK");
		game_path(ast, sizeof(ast), "SNDSTREAMS/STRM_AMB_STEREO_MB.AST");
		game_path(abk2, sizeof(abk2), "SOUND/STRMBANK/STRM_AMB_MONOPOINT_MB.ABK");
		game_path(ast2, sizeof(ast2), "SNDSTREAMS/STRM_AMB_MONOPOINT_MB.AST");
		ambstream_init(abk, ast, abk2, ast2);
		// A drag race's special streams (#98).
		game_path(abk, sizeof(abk), "SOUND/STRMBANK/STRM_SPECIALSTREAM_MB.ABK");
		game_path(ast, sizeof(ast), "SNDSTREAMS/STRM_SPECIALSTREAM_MB.AST");
		ambstream_special_init(abk, ast);
	}
	{
		// The PC save dir is "%APPDATA%\NFS Underground\"; here it is under the GameDir
		// (pcprofile.h), so a PC Profiles.usr copies straight in.
		char dir[300];
		game_path(dir, sizeof(dir), "SAVE/NFS Underground");
		pcprof_set_dir(dir);
	}
	load_retail_order();
	ld_frame();
	if (!model3d_init())
		ulog("model3d: scene shader failed to load -- no 3D backdrop");
	// The front end's backdrop (GarageMainScreen and FrontEndMiniWorld) is up from the profile
	// screen on, whose ctor (0x417700) already puts the car on it.
	// The car's light materials (eLightMaterial, GlobalB) before the car that names them.
	if (!lightmat_load(g_gameDir))
		ulog("lightmat: GLOBAL/LIGHTMATS.nfsl missing (tools/stage.py packs it) -- no car on the backdrop");
	{
		// The backdrop's car: carbuild.c builds it from the ride and the raw CARS files (TASKS.md
		// #93 step B), DUMMY_SKIN1 / DUMMY_WHEEL1 being RideInfo's composite names in the front end.
		CarBuild car;
		memset(&car, 0, sizeof car);
		bool built = false;
		if (s_feRideOk) {
			carbuild_set_log(carbuild_log);
			// The loading screen's frames from inside the build (#95). Off the main thread (the
			// garage's car loader, core 2) and with no load up, loadpump_poll does nothing.
			carbuild_set_pump(loadpump_poll);
			const u64 t0 = osGetTime();
			built = carbuild_build(g_gameDir, s_feCar, s_feRide, cp_hash("DUMMY_SKIN1"), cp_hash("DUMMY_WHEEL1"),
			                       g_globalB, g_globalBLen, 128, &car);
			ulog("carbuild: FE_SKYLINE %s in %lu ms", built ? "built" : "not built",
			     (unsigned long)(osGetTime() - t0));
		}
		ld_frame();
		miniworld_load(g_gameDir, built ? &car : NULL);
		carbuild_free(&car);
		// InitGarageCarLoaders (0x800bcef0): the loader that changes the car later (carloader.c),
		// with the boot's car as its current one.
		carloader_init(g_gameDir, g_globalB, g_globalBLen);
		// EndGameFlowLoadingFrontEnd 0x80049418 (after InitGarageCarLoaders): FEngPopPackage
		// (PC_Loading.fng).
		ld_close();
		const u8* info = NULL;
		for (int t = 0; built && !info && t < 64; t++) {
			const u8* c = cp_car_type_info_at(g_globalB, g_globalBLen, t);
			if (c && !strcmp((const char*)c, s_feCar))
				info = c;
		}
		if (info) {
			carloader_boot_loaded((int)rd32le(info + 0xc50));
			CarRide br;
			memset(&br, 0, sizeof br);
			br.type = (int)rd32le(info + 0xc50);
			snprintf(br.car, sizeof br.car, "%s", s_feCar);
			memcpy(br.ride, s_feRide, sizeof br.ride);
			carloader_set_current_ride(&br, cp_hash("DUMMY_SKIN1"), cp_hash("DUMMY_WHEEL1"));
		}
		// The boot car is GetNewestRideInfo's ride until the first change (a preset: no spec).
		if (built)
			gm_set_ride(s_feRide, info, NULL);
		else if (built)
			ulog("GarageCarLoader: no CarTypeInfo for %s -- the first car change drives on", s_feCar);
	}
	if (!run_boot_flow(top, bot))
		goto quit;
	bool menu = open_main_menu(0);
	int menuFrames = 0;
	while (aptMainLoop()) {
		hidScanInput();
		const u32 down = fe_keys_down();
		// Logged once the package's INIT has run (its slide-ins end by 500 ms, its fades by 1400).
		if (menu && ++menuFrames == 90)
			main_menu_log_targets();
		if (menu && g_dlg.open) {  // HELP_Generic.fng over MU_Main
			dialog_frame(down);
		} else if (menu && g_optionCount) {
			const int was = g_selected;
			if (down & KEY_DOWN)
				g_selected = (g_selected + 1) % g_optionCount;
			if (down & KEY_UP)
				g_selected = (g_selected + g_optionCount - 1) % g_optionCount;
			if (g_selected != was) {
				fes_set_current_button(&g_fes, g_options[g_selected]);
				// GameMainMenuScreen::NotifySoundMessage (0x800c180c) keeps up/down/select
				// (FilterSoundForMenu drops only left/right).
				fesound_event((down & KEY_DOWN) ? FE_SOUND_MENU_DOWN : FE_SOUND_MENU_UP);
			}
			if (down & KEY_ZL) // PORT: the help key ($JOY_EVENT_FENG_HELP$); BaseNotify's help
				screen_help("MU_Main.fng");
			bool accept = (down & KEY_A) != 0;
			if (down & KEY_TOUCH) {
				touchPosition tp;
				hidTouchRead(&tp);
				const int k = main_menu_touched(&tp);
				if (k >= 0) {
					ulog("MU_Main: touch %d,%d -- option %d", tp.px, tp.py, k + 1);
					if (k != g_selected) {
						g_selected = k;
						fes_set_current_button(&g_fes, g_options[g_selected]);
					}
					accept = true;
				}
			}
			if (accept) {
				fesound_event(FE_SOUND_MENU_SELECT);
				const FngWidget* ow = &g_screen->widgets[g_options[g_selected]];
				ulog("MU_Main: accept option %d (0x%08lX)", g_selected + 1,
					(unsigned long)(ow->hasObjHash ? ow->objHash : 0));
				if (ow->hasObjHash && ow->objHash == CC_CUSTOMIZE) {
					// MU_Main's Customize: MainMenuCarCustomize (MU_MainMenuCarCustomize.fng); its A
					// opens the parts browser, whose back (MoveBackPackage) switches to the package it
					// came from, a new MainMenuCarCustomize.
					int cc;
					while ((cc = run_customize_screen(top, bot)) == CC_EXIT_PARTS) {
						const char* to = NULL;
						if (!run_parts_browser(top, bot, &to))
							goto quit;
						if (!to || strcmp(to, "MU_MainMenuCarCustomize.fng") != 0)
							break;
					}
					if (cc == CC_EXIT_QUIT)
						goto quit;
					menu = open_main_menu(CC_CUSTOMIZE);
					menuFrames = 90;
					continue;
				}
				if (ow->hasObjHash && ow->objHash == UG_MAIN_BUTTON) {
					// MU_Main's Underground (GameMainMenuScreen::NotificationMessage 0x800c1198).
					if (!run_underground(top, bot))
						goto quit;
					menu = open_main_menu(UG_MAIN_BUTTON);
					menuFrames = 90;
					continue;
				}
				if (ow->hasObjHash && ow->objHash == QR_MAIN_BUTTON) {
					// MU_Main's Quick Race (GameMainMenuScreen::NotificationMessage 0x800c1774):
					// major mode 2, QRModeSelectScreen; its back switches to MU_Main.fng.
					if (!run_quick_race(top, bot))
						goto quit;
					menu = open_main_menu(QR_MAIN_BUTTON);
					menuFrames = 90;
					continue;
				}
				if (ow->hasObjHash && ow->objHash == fe_hash_upper("Online")) {
					// MU_Main_PC's PLAY ONLINE: the online screens over local wireless (#96b).
					if (!run_online(top, bot))
						goto quit;
					menu = open_main_menu(fe_hash_upper("Online"));
					menuFrames = 90;
					continue;
				}
				if (ow->hasObjHash && ow->objHash == OPT_MAIN_BUTTON) {
					// MU_Main's Options: major mode 0x10, MU_OptionsSelector; its back switches to
					// MU_Main.fng.
					if (!run_options(top, bot))
						goto quit;
					menu = open_main_menu(OPT_MAIN_BUTTON);
					menuFrames = 90;
					continue;
				}
				const char* t = widget_text(ow);
				ulog("MU_Main: \"%s\" -- not yet", t ? t : "?");
			}
		}

		if (menu) {
			fe_tick();
			main_menu_messages();
		}

		sound_tick();
		C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
		C2D_TargetClear(top, C2D_Color32(0, 0, 0, 255));
		C2D_SceneBegin(top);
		draw_backdrop();
		C2D_TargetClear(bot, C2D_Color32(0, 0, 0, 255));
		C2D_SceneBegin(bot);
		if (menu) {
			draw_menu_bg();
			draw_screen();
			dialog_draw();
		}
		frame_end();
	}

quit:
	ulog("exit");
	opt_write("exit, 0x41c3d0");
	miniworld_free();
	audioExit();
	dbglog_exit();
	texcache_free(&g_tex);
	fontatlas_free_all();
	gpuwatch_stop();
	C2D_Fini();
	C3D_Fini();
	gfxExit();
	return 0;
}
