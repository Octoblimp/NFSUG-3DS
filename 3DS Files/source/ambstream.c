/* NFSUG-3DS: new for UG1 (2026-11-25, TASKS.md #97). See ambstream.h.
 *
 * Retail (Speed.elf):
 * - EAXSound::StartingRace 0x80133fac sets the stream manager's game mode from the race: a
 *   circuit / sprint track 1001..1008 -> 1..8, 1102..1109 -> 0xb..0x12 (others 1); a drag
 *   track 1201 / 1202 / 1206 / 1207 / 1210 / 1214 -> 0x13..0x18 (others 0x19); a drift -> 0x1a.
 *   SetGameMode 0x80151d30 points the manager (+0x274 / +0x27c) at the mode's gnT####_AmbS_XMap,
 *   rows of a zone letter and the stereo stream of its sub-zones 1..9 (-1 none); a mode with no
 *   table has no ambience. +0x278 is gnALL_MonoPoint_XMap for every mode.
 * - GetCurrentAmbientZone 0x80151bfc: the drivable section under the player's car (else the
 *   view's camera); its hundreds are the zone letter ('@' + n / 100), the rest its sub-zone. A
 *   change calls ReMapAmbientStereoCodes 0x801520c0: the stereo stream of the zone's row; the
 *   mono point when gnALL_MonoPoint_XMap has 1 there (its gnMonoPointSectionMap entry), with the
 *   3D mix's distances from gfAmbMCMinMaxDist, the pair after the last one's (a count & 3).
 * - A stream ID is a channel of the bank (gnStrmChannelMap_AmbStereo: ID 0 75 streams, 1 4, 2 4,
 *   3 6, 4 75, 5..30 6 each = the bank's 320; the mono bank's 22 channels have 4 each).
 *   InitializeNextStream 0x80153058 plays a stream of the channel not played this round, at
 *   random, as fespeech.c's.
 * - EAXS_AmbStereoStream::UpdateStreams 0x801549ac: when the zone's stream is not the one
 *   playing and that one has played 1 s, the other of its two channels starts the new one and
 *   they crossfade; the times follow the car's speed: f = 1 - speed / 200, the new channel's
 *   +0x70 f * 9000 ms, +0x6c f * 1250 + 250 ms and the old one's +0x68 the same (7000 / 1250 ms
 *   in the drag and drift modes). PlayStream 0x801557a0 starts the channel's next stream on the
 *   other channel when the one playing ends.
 * - EAXS_AmbMonoStream::UpdateStreams 0x80153c24 (modes under 0x13 only): with no stream playing
 *   in a mono-point zone, Random(4) picks one of the entry's four channels and its place in
 *   gbV3AmbientMonoPointPositions (x, y; z 0); its 3D mix (st3DMCTL_MonoPointStreamObj) places
 *   it. A zone change stops it.
 *
 * - The special streams (#98, STRM_SpecialStream_MB: 33 records, 3 per ID, picked as the beds'):
 *   ProcessRace 0x80151594 sets the manager's flags each frame of a drag race (tracks 1201 / 1202
 *   / 1206 / 1207 / 1210 / 1214): +0x208 the player's Car::IsEngineBlown, +0x218 its Car +0x85c
 *   (totalled); +0x228 on track 1201 (EAXSound +0x80, set by LoadInGameSoundBanks 0x8013395c).
 *   ProcessSpecialStreams 0x80151360, in the drag modes while racing (stage 4), plays each once:
 *   ID 0 (st3DMCTL_TCM_BlownEngine) on a blown engine not totalled, ID 1 (the same mix) on a
 *   totalled car, ID 3 (st3DMCTL_DragTrainSndObj) on track 1201. In game mode 4 / 0x12 ID 4
 *   (st3DMCTL_PlaneSndObj) plays when PlaneSoundObject::Update 0x8014ceb4 (track 1004 only) has
 *   the plane inside its minimum distance (EAXSound +0x8c). Levels gnSpecialCaseStreamVolumes.
 *   The split-screen car's IDs (+0x20c / +0x21c, GetPlayerMixMode 1) have no 3DS counterpart.
 * PORT: the plane (ID 4, #106) plays within 150 m of track 1004's plane (worldobj.c's
 * XO_PlaneA_1b_01), placed at it, and takes the point source's slot until it ends.
 * The train (ID 3) plays once its TrainSoundObject (worldobj.c) is within 350 m, panned at it;
 * IDs 0 / 1 play unplaced (the player's car is the listener's). One
 * special stream at a time: a new one replaces the one playing (StopLowerPrioritySpecialStream
 * 0x8015119c isn't traced).
 * - The intro NIS's streams (#104): ProcessRace's state 2 (pre-race) maps the NIS scene's section
 *   s to a slot (s - 2301 below 2320, s - 2311 for 2330..2335, 2338 -> 24; the endings' others
 *   are out of the table), +0x298 = slot, +0x1d8 (the stereo object's +0x3c) = slot x 3 + the
 *   opponents - 1 (0 for one). EnterPreRace 0x80154ef0 plays stream ID 0 at that index, EnterRace-
 *   CountDown 0x80155050 (state 3) ID 4 at the same: if the NIS was cut short (its gfmsNISIntroTimes
 *   0x802c1e3c entry, the cars-done time in ms, at least 100 ms ahead of the time since the
 *   pre-race began) the pre-race channel fades out (+0x68 1000 ms) and ID 4 starts on the other;
 *   else ID 4 follows when the pre-race stream ends (+0x18 3). Racing (state 4) goes on to the zone
 *   beds.
 * PORT: the pre-race stream starts unfaded, the skipped NIS's crossfade is 1 s out / 0.5 s in, and
 * the zone's bed takes over from the countdown's at the GO with the usual speed crossfade (9 s
 * standing).
 * ProcessRaceStage 0x80150d60, RaceCoordinator state 8 (post-race): the stream index (+0x1d8) is
 * (the ending NIS's section - 0x910) & 3 (0 with no scene), +0x1d4 the player's finish rank; each
 * stream object gets +0x7c (leave) then +0x84, EnterPostRace 0x80154d94: the playing channel's fade
 * (+0x78) is 0 (it stops at once), and the other plays ID 1 (rank 1) or ID 2 at that index, faded
 * in over 8 s (+0x70 8000). The point sources go with the leave.
 * PORT: the post-race stream replays (1 s crossfade) when it ends, as the zone beds' PlayStream does.
 * A race with no intro NIS (a restart, a drag race) starts on its zone's bed, faded in over 2 s.
 * gnAmbStereoTransitionMap (E1 / E2 -> 28, K2 -> 29, M3 -> 30): ReMapAmbientStereoCodes stores it at
 * manager +0x1f8, which nothing reads, and the control +0x130 / +0x5c UpdateStreams switches on
 * are never stored (ppc_disp.py): retail never plays streams 28..30, so neither does the port.
 * PORT: +0x70 is taken as the crossfade's time for both channels (the old one fades out over
 * it too, at least 0.5 s); +0x6c / +0x68 aren't used.
 * The stream levels: SetupStartParameters 0x80153540 / UpdateVolume 0x801534e0 set +0x22c from the
 * stream's volume map (+0x298, LoadInGameSoundBanks' AddStream: pnAmbStereoVolumeMaps ->
 * 0x802c0e80, pnAmbMonoVolumeMaps -> 0x802c0efc) at the channel (+0x24c, the stream ID / mono
 * channel); +0x228 stays 0x7fff for these. k_stereoVol / k_monoVol are those maps.
 * EAXMixMgr::AdjustVolume (mixmgr.c) scales them by the mix's global channels 2 (the stereo bed,
 * as the bed slots' pan, each frame) and 3 (the point source), on the SFX bus.
 * The point source's roll-off is the 3D mixer's (st3DMCTL_MonoPointStreamObj, curve 3, its pair
 * gfAmbMCMinMaxDist's; mix3d.c). PORT: the horizontal distance from the camera.
 */
#include "ambstream.h"

#include <3ds.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"
#include "dbglog.h"
#include "drivecam.h"
#include "mix3d.h"
#include "mixmgr.h"
#include "trackinfo.h"

#define BANK_MAX      400   // room for a bank's streams (320 in the stereo bank, 92 in the mono)
#define STEREO_IDS    31
#define MONO_CHANNELS 22
#define MONO_PER_CH   4
#define SPECIAL_IDS   9   // AddStream's channel count for the special bank (LoadInGameSoundBanks 0x80133910)
#define SPECIAL_PER_CH 3  // gnSTRMSpecialCase_CHMap 0x802c0b90: 3 streams per ID

// gnSpecialCaseStreamVolumes 0x802c0fd0, per ID.
static const u16 k_specialVol[SPECIAL_IDS] = { 0x7fff, 0x7fff, 0x5a81, 0x7fff, 0x5a81, 0x5a81, 0x5a81, 0x5a81, 0x5a81 };

typedef struct {
	int zone;  // the zone letter ('A' = sections 1xx)
	s8 s[9];   // the stream ID of sub-zones 1..9, -1 none
} AmbRow;
typedef struct {
	const AmbRow* row;
	int rows;
} AmbTable;
typedef struct {
	u16 key;  // the zone letter << 8 | the sub-zone
	u8 ch[4];
} MonoSection;

static const AmbRow k_T1001[] = {  // gnT1001_AmbS_XMap 0x802bf044
	{'A', {11, 11, 18, 18, 18, 20, 20, 20, -1}},
	{'B', {6, 17, 17, 11, -1, 16, -1, -1, -1}},
	{'G', {6, 6, 19, 11, 19, 19, -1, -1, -1}},
	{'H', {-1, -1, 19, -1, -1, -1, -1, -1, -1}},
	{'M', {-1, -1, -1, -1, 14, -1, -1, -1, -1}},
};
static const AmbRow k_T1002[] = {  // gnT1002_AmbS_XMap 0x802bf10c
	{'B', {-1, -1, -1, -1, 16, 16, -1, 16, -1}},
	{'F', {19, 24, 22, 23, 23, 23, -1, 12, 16}},
	{'G', {5, 10, 8, -1, -1, -1, -1, -1, -1}},
	{'M', {-1, -1, 21, -1, 8, -1, -1, -1, -1}},
};
static const AmbRow k_T1003[] = {  // gnT1003_AmbS_XMap 0x802bf1ac
	{'J', {21, 21, 18, -1, -1, -1, -1, -1, -1}},
	{'K', {-1, -1, 11, 18, 18, 18, -1, -1, -1}},
	{'L', {13, 13, 11, 11, 13, 11, -1, -1, -1}},
};
static const AmbRow k_T1004[] = {  // gnT1004_AmbS_XMap 0x802bf224
	{'J', {13, -1, -1, -1, -1, -1, -1, -1, -1}},
	{'G', {-1, -1, -1, 11, 19, -1, 21, 15, -1}},
	{'K', {22, 28, 11, 11, 18, 11, -1, -1, -1}},
	{'M', {-1, -1, 21, 21, -1, -1, -1, -1, -1}},
};
static const AmbRow k_T1005[] = {  // gnT1005_AmbS_XMap 0x802bf2c4
	{'C', {14, 25, 25, 25, 18, 25, -1, -1, 14}},
	{'J', {-1, -1, -1, 11, 15, 13, 13, -1, 14}},
	{'L', {-1, -1, -1, -1, 11, 13, -1, -1, -1}},
	{'M', {-1, -1, -1, -1, -1, 25, 25, 25, -1}},
};
static const AmbRow k_T1006[] = {  // gnT1006_AmbS_XMap 0x802bf364
	{'F', {12, -1, 23, -1, -1, -1, -1, 12, -1}},
	{'G', {-1, -1, 19, 18, -1, -1, -1, -1, -1}},
	{'J', {21, 21, 18, 14, 14, -1, -1, -1, 14}},
	{'L', {-1, -1, -1, -1, -1, 11, -1, -1, -1}},
	{'M', {-1, -1, 21, -1, 14, -1, -1, -1, -1}},
};
static const AmbRow k_T1007[] = {  // gnT1007_AmbS_XMap 0x802bf42c
	{'C', {-1, -1, 25, 25, -1, 25, -1, 10, -1}},
	{'D', {7, 7, 10, 9, 10, 10, -1, 9, 9}},
	{'E', {-1, -1, -1, 9, 10, -1, -1, -1, -1}},
	{'M', {10, -1, -1, -1, -1, -1, 25, -1, -1}},
};
static const AmbRow k_T1008[] = {  // gnT1008_AmbS_XMap 0x802bf4cc
	{'C', {9, 9, -1, -1, -1, -1, -1, -1, 5}},
	{'D', {-1, -1, -1, 24, -1, -1, -1, 24, 24}},
	{'E', {9, 9, 30, -1, 30, -1, -1, -1, -1}},
	{'F', {22, 22, 22, -1, -1, -1, -1, -1, -1}},
	{'H', {24, 24, -1, -1, -1, -1, -1, -1, -1}},
	{'J', {-1, -1, -1, -1, -1, -1, -1, -1, 5}},
};
static const AmbRow k_T1102[] = {  // gnT1102_AmbS_XMap 0x802bf864
	{'G', {6, 6, 19, 21, 19, 19, 8, 15, -1}},
	{'J', {21, 21, 21, 15, 14, 13, 13, -1, 14}},
	{'K', {23, 28, 21, 11, 11, 11, -1, -1, -1}},
	{'L', {13, 13, 13, 11, 18, 18, -1, -1, -1}},
	{'M', {-1, -1, 28, 21, 14, -1, 25, -1, -1}},
};
static const AmbRow k_T1103[] = {  // gnT1103_AmbS_XMap 0x802bf92c
	{'A', {19, 19, 18, 18, 20, 20, 20, 20, -1}},
	{'B', {11, 17, 17, 14, 16, 16, -1, 16, -1}},
	{'F', {24, 23, 23, 28, 11, 11, -1, 12, 14}},
	{'G', {6, 6, 19, 11, 19, 19, 8, 5, -1}},
	{'H', {24, 24, -1, -1, -1, -1, -1, -1, -1}},
	{'J', {18, 21, 18, 11, 14, 13, 13, -1, 14}},
	{'K', {22, 29, 11, 18, 13, 13, -1, -1, -1}},
	{'L', {13, 13, 13, 11, 11, 11, -1, -1, -1}},
	{'M', {-1, -1, 28, 21, 14, -1, 25, -1, -1}},
};
static const AmbRow k_T1104[] = {  // gnT1104_AmbS_XMap 0x802bfa94
	{'A', {11, 11, 18, 11, 20, 20, 20, 20, -1}},
	{'B', {6, 17, 17, 14, 16, 16, -1, 16, -1}},
	{'E', {9, 9, 9, 9, 9, 9, -1, -1, -1}},
	{'F', {23, 24, 23, 28, 11, 11, -1, 12, 14}},
	{'G', {6, 6, 19, 21, 19, 14, 8, 5, -1}},
	{'J', {21, 21, 18, 15, 14, 13, 13, -1, 14}},
	{'L', {13, 13, 11, 11, 13, 11, -1, -1, -1}},
	{'M', {-1, -1, 28, 21, 9, -1, 25, -1, -1}},
};
static const AmbRow k_T1105[] = {  // gnT1105_AmbS_XMap 0x802bfbd4
	{'B', {11, 17, 17, 11, 16, 16, -1, 16, -1}},
	{'C', {14, 8, 25, 25, 6, 6, -1, 15, 14}},
	{'D', {15, 10, 9, 9, 10, -1, -1, 9, 9}},
	{'E', {9, 9, 9, 9, 9, 9, -1, -1, -1}},
	{'F', {9, 22, 22, 24, 24, 24, -1, 12, 16}},
	{'G', {5, 6, 6, 11, 19, 19, 8, 5, -1}},
	{'H', {9, 9, -1, -1, -1, -1, -1, -1, -1}},
	{'J', {21, 21, 18, 23, 14, 14, 14, -1, 14}},
	{'L', {13, 13, 11, 11, 11, 11, -1, -1, -1}},
	{'M', {-1, -1, 21, 21, 14, -1, 25, -1, -1}},
};
static const AmbRow k_T1106[] = {  // gnT1106_AmbS_XMap 0x802bfd64
	{'C', {14, 8, 25, 25, 22, 22, -1, 15, 14}},
	{'D', {15, 10, 5, 24, 5, 5, -1, 9, 9}},
	{'E', {9, 9, 9, 9, 24, 24, -1, -1, -1}},
	{'G', {6, 6, 14, 14, 19, 19, 21, 14, -1}},
	{'H', {24, 24, -1, -1, -1, -1, -1, -1, -1}},
	{'J', {21, 21, 18, 15, 14, 23, 23, -1, 14}},
	{'K', {22, 22, 23, 11, 11, 11, -1, -1, -1}},
	{'L', {13, 13, 11, 18, 11, 11, -1, -1, -1}},
	{'M', {5, -1, 21, 21, 14, -1, 25, -1, -1}},
};
static const AmbRow k_T1107[] = {  // gnT1107_AmbS_XMap 0x802bfecc
	{'C', {14, 8, 25, 25, 14, 14, -1, 5, 14}},
	{'D', {5, 5, 10, 9, 10, 10, -1, 24, 24}},
	{'E', {9, 9, 9, 9, 9, 9, -1, -1, -1}},
	{'G', {6, 6, 19, 11, 11, 19, 8, 15, -1}},
	{'H', {24, 9, -1, -1, -1, -1, -1, -1, -1}},
	{'J', {23, 23, 11, 15, 14, 18, 13, -1, 14}},
	{'K', {22, 29, 22, 23, 13, 13, -1, -1, -1}},
	{'L', {13, 13, 11, 11, 23, 23, -1, -1, -1}},
	{'M', {7, -1, 21, 21, 7, -1, 25, -1, -1}},
	{0, {0, 0, 0, 0, 0, 0, 0, 0, 0}},
};
static const AmbRow k_T1108[] = {  // gnT1108_AmbS_XMap 0x802c005c
	{'C', {14, 8, 25, 25, 13, 24, -1, 15, 14}},
	{'D', {7, 7, 10, 24, 10, 6, -1, 9, 9}},
	{'E', {9, 9, 9, 24, 6, 9, -1, -1, -1}},
	{'G', {6, 6, 19, 23, 19, 19, 21, 5, -1}},
	{'H', {9, 24, -1, -1, -1, -1, -1, -1, -1}},
	{'J', {21, 21, 11, 15, 14, 23, 23, -1, 14}},
	{'L', {13, 13, 11, 11, 11, 11, -1, -1, -1}},
	{'M', {6, -1, 28, 21, 14, -1, 25, -1, -1}},
};
static const AmbRow k_T1109[] = {  // gnT1109_AmbS_XMap 0x802c019c
	{'C', {14, 9, 25, 25, 18, 25, -1, 5, 9}},
	{'D', {5, 10, 9, 9, 10, -1, -1, 9, 9}},
	{'G', {6, 6, 19, 23, 23, 19, 20, 15, -1}},
	{'J', {18, 21, 23, 15, 15, 13, 13, -1, 14}},
	{'K', {23, 29, 13, 18, 18, 13, -1, -1, -1}},
	{'L', {13, 13, 11, 11, 13, 14, -1, -1, -1}},
	{'M', {-1, -1, 21, 20, 14, -1, 25, -1, -1}},
};
static const AmbRow k_T1201[] = {  // gnT1201_AmbS_XMap 0x802c02b4
	{'A', {11, 11, 18, 18, 18, 20, 20, 20, 11}},
	{'B', {6, 17, 17, 11, 16, 16, 11, 16, 11}},
	{'C', {14, 25, 25, 25, 18, 10, 11, 10, 14}},
};
static const AmbRow k_T1202[] = {  // gnT1202_AmbS_XMap 0x802c032c
	{'D', {7, 7, 10, 14, 11, 10, 10, 14, 14}},
	{'E', {9, 9, 30, 11, 30, 11, 11, 11, 11}},
	{'F', {19, 24, 22, 23, 23, 23, 11, 12, 12}},
};
static const AmbRow k_T1206[] = {  // gnT1206_AmbS_XMap 0x802c041c
	{'D', {7, 7, 10, 14, 11, 10, 10, 14, 14}},
	{'E', {9, 9, 30, 11, 30, 11, 11, 11, 11}},
	{'F', {19, 24, 22, 23, 23, 23, 11, 12, 12}},
};
static const AmbRow k_T1207[] = {  // gnT1207_AmbS_XMap 0x802c0494
	{'A', {11, 11, 18, 18, 18, 20, 20, 20, 11}},
	{'B', {6, 17, 17, 11, 16, 16, 11, 16, 11}},
	{'C', {14, 25, 25, 25, 18, 10, 11, 10, 14}},
};
static const AmbRow k_T1210[] = {  // gnT1210_AmbS_XMap 0x802c050c
	{'A', {11, 11, 18, 18, 18, 20, 20, 20, 11}},
	{'B', {6, 17, 17, 11, 16, 16, 11, 16, 11}},
	{'C', {14, 25, 25, 25, 18, 10, 11, 10, 14}},
};
static const AmbRow k_T1214[] = {  // gnT1214_AmbS_XMap 0x802c0584
	{'D', {7, 7, 10, 14, 11, 10, 10, 14, 14}},
	{'E', {9, 9, 30, 11, 30, 11, 11, 11, 11}},
	{'F', {19, 24, 22, 23, 23, 23, 11, 12, 12}},
};
static const AmbRow k_TPointToPoint[] = {  // gnTPointToPoint_AmbS_XMap 0x802bf6ac
	{'A', {11, 11, 18, 18, 18, 20, 20, 20, -1}},
	{'B', {11, 17, 17, 11, 16, 16, -1, 16, -1}},
	{'C', {14, 8, 25, 25, 18, 10, -1, 15, 14}},
	{'D', {15, 10, 9, 9, 10, -1, -1, 9, 9}},
	{'E', {9, 9, 9, 9, 9, 9, -1, -1, -1}},
	{'F', {24, 23, 23, 28, 11, 11, -1, 12, 14}},
	{'G', {6, 6, 19, 11, 19, 19, 8, 5, -1}},
	{'J', {21, 21, 18, 15, 14, 13, 13, -1, 14}},
	{'K', {22, 29, 11, 11, 11, 11, -1, -1, -1}},
	{'L', {13, 13, 11, 11, 13, 11, -1, -1, -1}},
	{'M', {-1, -1, 21, 21, 14, -1, 25, -1, -1}},
};
static const AmbTable k_mode[0x1b] = {
	[0x1] = {k_T1001, 5},
	[0x2] = {k_T1002, 4},
	[0x3] = {k_T1003, 3},
	[0x4] = {k_T1004, 4},
	[0x5] = {k_T1005, 4},
	[0x6] = {k_T1006, 5},
	[0x7] = {k_T1007, 4},
	[0x8] = {k_T1008, 6},
	[0xb] = {k_T1102, 5},
	[0xc] = {k_T1103, 9},
	[0xd] = {k_T1104, 8},
	[0xe] = {k_T1105, 10},
	[0xf] = {k_T1106, 9},
	[0x10] = {k_T1107, 10},
	[0x11] = {k_T1108, 8},
	[0x12] = {k_T1109, 7},
	[0x13] = {k_T1201, 3},
	[0x14] = {k_T1202, 3},
	[0x15] = {k_T1206, 3},
	[0x16] = {k_T1207, 3},
	[0x17] = {k_T1210, 3},
	[0x18] = {k_T1214, 3},
	[0x1a] = {k_TPointToPoint, 11},
};
static const AmbRow k_monoXMap[] = {  // gnALL_MonoPoint_XMap 0x802c0960
	{'A', {-1, -1, -1, -1, -1, 1, 1, -1, -1}},
	{'B', {1, 1, 1, -1, 1, 1, -1, 1, -1}},
	{'C', {1, -1, -1, -1, 1, -1, -1, 1, -1}},
	{'D', {1, 1, 1, 1, 1, 1, -1, -1, 1}},
	{'E', {1, 1, -1, 1, 1, -1, -1, -1, -1}},
	{'F', {1, -1, -1, 1, 1, -1, -1, -1, -1}},
	{'G', {1, 1, -1, -1, -1, -1, -1, 1, -1}},
	{'H', {-1, -1, -1, -1, -1, -1, -1, -1, -1}},
	{'I', {-1, -1, -1, -1, -1, -1, -1, -1, -1}},
	{'J', {1, 1, -1, 1, 1, -1, -1, -1, -1}},
	{'K', {-1, 1, 1, -1, 1, -1, -1, -1, -1}},
	{'L', {-1, -1, -1, -1, -1, -1, -1, -1, -1}},
	{'M', {1, -1, -1, -1, 1, -1, -1, -1, -1}},
	{'N', {-1, -1, -1, -1, -1, -1, -1, -1, -1}},
};
// gnMonoPointSectionMap 0x802c0654: the zone (letter << 8 | sub-zone) and its four channels.
static const MonoSection k_monoSection[39] = {
	{'A' << 8 | 6, {8, 8, 8, 8}},
	{'A' << 8 | 7, {8, 8, 8, 8}},
	{'B' << 8 | 1, {13, 13, 13, 13}},
	{'B' << 8 | 2, {7, 7, 7, 7}},
	{'B' << 8 | 3, {7, 7, 7, 7}},
	{'B' << 8 | 5, {14, 14, 14, 14}},
	{'B' << 8 | 6, {14, 14, 14, 14}},
	{'B' << 8 | 8, {14, 14, 14, 14}},
	{'C' << 8 | 1, {15, 15, 15, 15}},
	{'C' << 8 | 5, {9, 9, 9, 9}},
	{'C' << 8 | 8, {19, 19, 19, 19}},
	{'D' << 8 | 1, {11, 6, 11, 6}},
	{'D' << 8 | 2, {11, 18, 11, 18}},
	{'D' << 8 | 3, {11, 11, 11, 11}},
	{'D' << 8 | 4, {18, 0, 19, 0}},
	{'D' << 8 | 5, {11, 19, 11, 19}},
	{'D' << 8 | 6, {19, 11, 19, 11}},
	{'D' << 8 | 9, {19, 19, 19, 19}},
	{'E' << 8 | 1, {19, 18, 17, 0}},
	{'E' << 8 | 2, {2, 2, 2, 2}},
	{'E' << 8 | 4, {19, 11, 19, 11}},
	{'E' << 8 | 5, {11, 19, 11, 19}},
	{'F' << 8 | 1, {21, 21, 21, 21}},
	{'F' << 8 | 4, {4, 4, 4, 4}},
	{'F' << 8 | 5, {4, 4, 4, 4}},
	{'F' << 8 | 9, {14, 14, 14, 14}},
	{'G' << 8 | 1, {13, 13, 13, 13}},
	{'G' << 8 | 2, {11, 11, 11, 11}},
	{'G' << 8 | 8, {5, 5, 5, 5}},
	{'J' << 8 | 1, {5, 1, 5, 1}},
	{'J' << 8 | 2, {5, 1, 5, 1}},
	{'J' << 8 | 4, {10, 10, 10, 10}},
	{'J' << 8 | 5, {15, 15, 15, 15}},
	{'K' << 8 | 1, {3, 3, 3, 3}},
	{'K' << 8 | 2, {17, 17, 17, 17}},
	{'K' << 8 | 3, {20, 20, 20, 20}},
	{'K' << 8 | 5, {5, 5, 5, 5}},
	{'M' << 8 | 1, {13, 13, 13, 13}},
	{'M' << 8 | 5, {11, 11, 11, 11}},
};
static const float k_minMax[8][2] = {  // gfAmbMCMinMaxDist 0x802c0ffc
	{100, 600}, {100, 700}, {100, 800}, {100, 900}, {100, 500}, {100, 400}, {100, 350}, {100, 450},
};
// pnAmbStereoVolumeMaps 0x802c0e80 / pnAmbMonoVolumeMaps 0x802c0efc: each stream ID's / mono
// channel's level (0x7fff full).
static const u16 k_stereoVol[31] = {
	0x6d60, 0x59d8, 0x59d8, 0x5208, 0x6d60, 0x5a81, 0x5a81, 0x5a81, 0x5a81, 0x5a81, 0x5a81, 0x5a81,
	0x1cbc, 0x5a81, 0x5a81, 0x5a81, 0x2946, 0x5a81, 0x5a81, 0x5a81, 0x0fff, 0x0fff, 0x5a81, 0x43eb,
	0x5a81, 0x6e3c, 0x5a81, 0x5a81, 0x5a81, 0x2a81, 0x5a81};
static const u16 k_monoVol[22] = {
	0x7fff, 0x7fff, 0x7fff, 0x7fff, 0x7fff, 0x7fff, 0x7fff, 0x7fff, 0x7fff, 0x7fff, 0x0a73,
	0x7fff, 0x7fff, 0x7fff, 0x7fff, 0x7fff, 0x7fff, 0x7fff, 0x7fff, 0x7fff, 0x7fff, 0x0a73};
static float bed_gain(int id) {
	return (float)k_stereoVol[id] / 32767.0f;
}
static const u8 k_stereoCh[31] = {75, 4, 4, 6, 75, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6};  // gnStrmChannelMap_AmbStereo 0x802befc8
// gbV3AmbientMonoPointPositions 0x803427e0 (x, y of each zone's four; filled by a static
// initializer, 0x80158c6c, read here by emulating it): k_monoSection's order.
static const float k_monoPos[39][4][2] = {
	{{1962, -1440}, {1864, -1420}, {1760, -1300}, {1708, -1300}},  // A6
	{{1865, -1170}, {1951, -1200}, {1983, -1300}, {2020, -1318}},  // A7
	{{1470, -1121}, {1436, -1164}, {1428, -1186}, {1442, -1138}},  // B1
	{{1380, -1254}, {1345, -1260}, {1300, -1265}, {1350, -1244}},  // B2
	{{1133, -1353}, {1093, -1348}, {1050, -1393}, {1041, -1402}},  // B3
	{{746, -1527}, {0, -1507}, {851, -1440}, {907, -1350}},  // B5
	{{922, -1335}, {994, -1360}, {1006, -1262}, {1080, -1280}},  // B6
	{{1124, -1134}, {1172, -1050}, {1169, -1045}, {1212, -1066}},  // B8
	{{457, -536}, {439, -518}, {470, -606}, {425, -591}},  // C1
	{{167, 322}, {182, 352}, {157, 303}, {129, 277}},  // C5
	{{-290, 172}, {-316, 153}, {-333, 124}, {-339, 90}},  // C8
	{{-462, -77}, {0, -2}, {-498, -111}, {-533, 90}},  // D1
	{{-550, -289}, {-572, -351}, {-550, -233}, {-507, -200}},  // D2
	{{-574, -669}, {-495, -632}, {-478, -543}, {-438, -577}},  // D3
	{{-141, -862}, {-195, -914}, {-176, -860}, {-204, -788}},  // D4
	{{-391, -419}, {-425, -461}, {-386, -503}, {-389, -469}},  // D5
	{{-441, -814}, {-431, -872}, {-363, -816}, {-409, -747}},  // D6
	{{-75, -580}, {-40, -568}, {-41, -586}, {-71, -572}},  // D9
	{{-44, -959}, {-95, -986}, {-78, -1057}, {-142, -1089}},  // E1
	{{-110, -1362}, {-160, -1315}, {-177, -1318}, {-205, -1346}},  // E2
	{{-174, -881}, {-176, -935}, {-204, -997}, {-205, -951}},  // E4
	{{-211, -1010}, {-256, -994}, {-295, -991}, {-2415, -1026}},  // E5
	{{724, -602}, {724, -602}, {724, -602}, {724, -602}},  // F1
	{{309, -1635}, {357, -1510}, {314, -1381}, {380, -1305}},  // F4
	{{276, -1690}, {314, -1680}, {250, -1890}, {259, -1705}},  // F5
	{{663, -1705}, {663, -1705}, {663, -1705}, {663, -1705}},  // F9
	{{1220, -941}, {1281, -955}, {1254, -961}, {1303, -839}},  // G1
	{{1413, -804}, {1374, -772}, {1409, -832}, {1374, -812}},  // G2
	{{2351, -109}, {2256, -192}, {2294, -225}, {2346, -220}},  // G8
	{{1248, -265}, {1597, -342}, {1248, -265}, {1248, -265}},  // J1
	{{1074, -272}, {1074, -272}, {1074, -272}, {1074, -272}},  // J2
	{{590, -96}, {620, -150}, {595, -176}, {618, -208}},  // J4
	{{623, -328}, {613, -420}, {695, -377}, {717, -435}},  // J5
	{{2273, 263}, {2230, 267}, {2325, 223}, {2131, 89}},  // K1
	{{2026, 208}, {1986, 272}, {1968, 330}, {1902, 387}},  // K2
	{{1641, 467}, {1641, 467}, {1641, 467}, {1641, 467}},  // K3
	{{1619, 178}, {1594, 186}, {1548, 142}, {1513, 78}},  // K5
	{{-376, -989}, {-391, -963}, {-389, -1024}, {-377, -979}},  // M1
	{{1325, -625}, {1318, -642}, {1318, -642}, {1325, -625}},  // M5
};

typedef struct {
	bool ok;
	int count;
	u32* off;
	u32* off2;  // a record's second part (its type 2; 0 none): played after the first
	char ast[160];
} Bank;

static Bank s_stereo, s_mono, s_special;

// The special streams (#98): one at a time on the point source's slot (drag modes only, where
// the point source never plays).
static bool s_specialOn;
static int s_specialId = -1;  // the ID on the slot while s_specialOn
static u32 s_specialDone;  // the IDs played this race (ProcessSpecialStreams' once flags)
// The plane's flyover (ID 4, #106): PlaneSoundObject::Update 0x8014ceb4 on track 1004 (game mode 4;
// 0x12 is track 1109's, which has no plane). The plane's 3D mix, st3DMCTL_PlaneSndObj_0 0x802c2610:
// IsInsideMinDistance 0x80145b8c is the distance to the listener under its +0x58, 150 m (+0x5c,
// the far distance, 200 m). SoundObject::Update 0x8014be5c follows the WorldObject, so the
// distance is to the plane as it flies. ProcessSpecialStreams' +0x230 (param_1[0x8c]) is set as
// ID 4 starts and cleared once the plane is out of range and the stream has ended.
#define PLANE_MIN  150.0f
#define PLANE_MAX  200.0f
static bool s_planeHave, s_planeLatch;
static float s_planeAt[3];
// The drag train (ID 3, TrainSoundObject::Update 0x8014d04c, track 1201 racing): inside its 3D mix's
// minimum distance, st3DMCTL_DragTrainSndObj 0x802c25a4 +0x58, 350 m, EAXSound +0x80 = 1, which
// ProcessRace 0x80151594 latches into the manager's +0x228; ProcessSpecialStreams then plays ID 3
// once. SetTrainObjectPositions keeps the engine's position (+0x240); the port pans the stream
// at the train at the stream's own level (the mix's +0x5c, 200 m, is under +0x58: no roll-off).
#define TRAIN_MIN  350.0f
static bool s_trainHave, s_trainArmed;
static float s_trainAt[3];
static u64 s_specialPlayed[SPECIAL_IDS];
static u16 s_stereoFirst[STEREO_IDS];

static const AmbTable* s_tab;  // the game mode's zone table, NULL none
static int s_mode;
static bool s_racing, s_paused;
static int s_section = -1;

// The beds: AUDIO_MUSIC_AMB_A / _B, s_cur the one playing.
static int s_want = -1;  // the zone's stream ID
static int s_bed = -1;   // the ID on s_cur
static int s_cur;
static bool s_on[2];
static float s_age;      // seconds since s_cur started
static float s_stopIn[2];  // a faded-out channel stops after this, 0 none
static u64 s_bedPlayed[STEREO_IDS];
// The intro NIS's beds (#104): AMB_INTRO_WAIT until the pre-race begins, AMB_INTRO_PRE the pre-race
// stream (ID 0), AMB_INTRO_COUNT the countdown's (ID 4, or queued after ID 0), then the zone's.
// AMB_INTRO_POST: the post-race bed (EnterPostRace), held until the race goes.
enum { AMB_INTRO_NONE, AMB_INTRO_WAIT, AMB_INTRO_PRE, AMB_INTRO_COUNT, AMB_INTRO_POST };
static int s_intro, s_introIdx = -1, s_introSlot;
static float s_introAge;  // seconds since the pre-race began
static bool s_introQueued;  // ID 4 starts when the pre-race stream ends
// gfmsNISIntroTimes 0x802c1e3c: each slot's NIS cars-done time, ms.
static const u16 k_introMs[25] = { 6733, 6500, 6400, 6733, 6067, 6400, 6400, 6733, 6733, 6733, 6733, 6733, 6733,
                                   6733, 6733, 6733, 6733, 6733, 6733, 6733, 6400, 6400, 6400, 6400, 4567 };

// The point source.
static int s_monoIdx = -1;  // the zone's k_monoSection entry, -1 none
static bool s_monoOn;
static float s_monoAt[2], s_monoMin, s_monoMax, s_monoFade, s_monoVol;
static bool s_monoLeaving;
static u32 s_monoNext;  // the playing record's second part, 0 none
static int s_minMaxCnt;
static u64 s_monoPlayed[MONO_CHANNELS];

static void alog(const char* fmt, ...) {
	char b[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	dbglog_line("ambstream: ", b);
}

static u32 rd32(const u8* p) {
	return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static bool is_schl(FILE* a, u32 off) {
	u8 m[4];
	return fseek(a, (long)off, SEEK_SET) == 0 && fread(m, 1, 4, a) == 4 && memcmp(m, "SCHl", 4) == 0;
}

// The bank's table, as fespeech_init: a count, then {u32, offset, u32} records from offset 0, rising.
static bool bank_read(Bank* bk, const char* abkPath, const char* astPath) {
	bk->ok = false;
	FILE* f = fopen(abkPath, "rb");
	static u8 b[0x1800];
	const size_t n = f ? fread(b, 1, sizeof b, f) : 0;
	if (f)
		fclose(f);
	if (n < 0x200 || memcmp(b, "ABKC", 4) != 0) {
		alog("%s: %s", abkPath, f ? "not an ABKC stream bank" : "not found");
		return false;
	}
	FILE* a = fopen(astPath, "rb");
	if (!a) {
		alog("%s: not found", astPath);
		return false;
	}
	int at = -1;
	u32 count = 0;
	for (u32 o = 0x100; o + 4 + 24 <= n && at < 0; o += 4) {
		const u32 c = rd32(b + o);
		if (c < 2 || c > BANK_MAX || o + 4 + c * 12 > n)
			continue;
		if (rd32(b + o + 4 + 4) != 0 || rd32(b + o + 4 + 12 + 4) == 0)
			continue;
		bool rising = true;
		for (u32 i = 1; i < c && rising; i++)
			rising = rd32(b + o + 4 + i * 12 + 4) > rd32(b + o + 4 + (i - 1) * 12 + 4);
		if (rising && is_schl(a, 0) && is_schl(a, rd32(b + o + 4 + 12 + 4)) &&
		    is_schl(a, rd32(b + o + 4 + (c - 1) * 12 + 4))) {
			at = (int)o;
			count = c;
		}
	}
	fclose(a);
	if (at < 0) {
		alog("%s: no stream table found", abkPath);
		return false;
	}
	free(bk->off);
	free(bk->off2);
	bk->off = malloc(count * sizeof(u32));
	bk->off2 = malloc(count * sizeof(u32));
	if (!bk->off || !bk->off2)
		return false;
	// A record is {parts, offset, offset}. The mono bank's two-part ones (12, 13, 80..83, 88..91)
	// begin with a stub of a sample or a few in some (80, 82, 90).
	for (u32 i = 0; i < count; i++) {
		bk->off[i] = rd32(b + at + 4 + i * 12 + 4);
		bk->off2[i] = rd32(b + at + 4 + i * 12) == 2 ? rd32(b + at + 4 + i * 12 + 8) : 0;
	}
	bk->count = (int)count;
	snprintf(bk->ast, sizeof bk->ast, "%s", astPath);
	bk->ok = true;
	return true;
}

bool ambstream_init(const char* stereoAbk, const char* stereoAst, const char* monoAbk, const char* monoAst) {
	if (!audioAvailable()) {
		alog("no DSP, no ambience");
		return false;
	}
	int first = 0;
	for (int i = 0; i < STEREO_IDS; i++) {
		s_stereoFirst[i] = (u16)first;
		first += k_stereoCh[i];
	}
	const bool st = bank_read(&s_stereo, stereoAbk, stereoAst);
	const bool mo = bank_read(&s_mono, monoAbk, monoAst);
	if (st && s_stereo.count < first) {
		alog("the stereo bank's %d streams are fewer than its channels' %d: no beds", s_stereo.count, first);
		s_stereo.ok = false;
	}
	if (mo && s_mono.count < MONO_CHANNELS * MONO_PER_CH) {
		alog("the mono bank's %d streams are fewer than its channels' %d: no point sources", s_mono.count,
		     MONO_CHANNELS * MONO_PER_CH);
		s_mono.ok = false;
	}
	alog("beds: %s (%d streams); point sources: %s (%d streams)", s_stereo.ok ? "ok" : "none", s_stereo.count,
	     s_mono.ok ? "ok" : "none", s_mono.count);
	return s_stereo.ok || s_mono.ok;
}

bool ambstream_special_init(const char* abk, const char* ast) {
	if (!audioAvailable())
		return false;
	if (bank_read(&s_special, abk, ast) && s_special.count < SPECIAL_IDS * SPECIAL_PER_CH) {
		alog("the special bank's %d streams are fewer than its channels' %d: no special streams", s_special.count,
		     SPECIAL_IDS * SPECIAL_PER_CH);
		s_special.ok = false;
	}
	alog("special streams: %s (%d streams)", s_special.ok ? "ok" : "none", s_special.count);
	return s_special.ok;
}

// InitializeNextStream's pick: a stream of the channel not played this round, at random.
static int pick(u64* played, int n) {
	const u64 all = n >= 64 ? ~0ull : (1ull << n) - 1;
	if ((*played & all) == all)
		*played = 0;
	int left = 0;
	for (int k = 0; k < n; k++)
		left += !(*played & (1ull << k));
	int r = left > 1 ? rand() % left : 0;
	for (int k = 0; k < n; k++)
		if (!(*played & (1ull << k)) && r-- == 0) {
			*played |= 1ull << k;
			return k;
		}
	return 0;
}

static int game_mode(int track, int raceType) {
	if (raceType == QR_DRIFT)
		return 0x1a;
	if (raceType == QR_DRAG) {
		switch (track) {
		case 1201: return 0x13;
		case 1202: return 0x14;
		case 1206: return 0x15;
		case 1207: return 0x16;
		case 1210: return 0x17;
		case 1214: return 0x18;
		default: return 0x19;
		}
	}
	if (track >= 1001 && track <= 1008)
		return track - 1000;
	if (track >= 1102 && track <= 1109)
		return track - 1102 + 0xb;
	return 1;
}

void ambstream_race_start(int track, int raceType) {
	ambstream_stop();
	s_mode = game_mode(track, raceType);
	s_tab = s_mode < (int)(sizeof k_mode / sizeof k_mode[0]) && k_mode[s_mode].row ? &k_mode[s_mode] : NULL;
	s_racing = s_stereo.ok || s_mono.ok || s_special.ok;
	s_specialDone = 0;
	s_planeHave = s_planeLatch = false;
	s_trainHave = s_trainArmed = false;
	alog("track %d -> game mode 0x%x: %s%s", track, s_mode, s_tab ? "its zone table" : "no zone table, no beds",
	     s_mode < 0x13 ? "" : "; no point sources (drag / drift)");
}

static AudioMusicSlot bed_slot(int i) {
	return i ? AUDIO_MUSIC_AMB_B : AUDIO_MUSIC_AMB_A;
}

// Starts stream ID `id`'s next stream on the channel that isn't playing and crossfades to it.
static void bed_start(int id, float tIn, float tOut) {
	const int n = k_stereoCh[id];
	const int k = pick(&s_bedPlayed[id], n);
	const int stream = s_stereoFirst[id] + k;
	const int nx = s_cur ^ 1;
	if (!audioMusicPlayEa(bed_slot(nx), s_stereo.ast, s_stereo.off[stream], AUDIO_BUS_SFX, false)) {
		alog("bed %d: stream %d did not start", id, stream);
		return;
	}
	audioMusicSetGain(bed_slot(nx), 0.0f);
	audioMusicFadeTo(bed_slot(nx), bed_gain(id), tIn);
	if (s_on[s_cur]) {
		audioMusicFadeTo(bed_slot(s_cur), 0.0f, tOut);
		s_stopIn[s_cur] = tOut + 0.1f;
	}
	s_on[nx] = true;
	s_stopIn[nx] = 0.0f;
	s_cur = nx;
	if (s_bed != id)
		alog("bed: stream ID %d (stream %d, %d of %d), fading in over %.1f s to %.2f", id, stream, k + 1, n, tIn,
		     (double)bed_gain(id));
	s_bed = id;
	s_age = 0.0f;
}

// The stereo channel `id`'s stream `k` (not picked): unfaded or faded in over tIn, the one playing out
// over tOut.
static bool bed_play_fixed(int id, int k, float tIn, float tOut) {
	const int stream = s_stereoFirst[id] + k;
	const int nx = s_cur ^ 1;
	if (!s_stereo.ok || k < 0 || k >= k_stereoCh[id] ||
	    !audioMusicPlayEa(bed_slot(nx), s_stereo.ast, s_stereo.off[stream], AUDIO_BUS_SFX, false)) {
		alog("fixed bed %d: stream %d did not start", id, stream);
		return false;
	}
	audioMusicSetGain(bed_slot(nx), tIn > 0.0f ? 0.0f : bed_gain(id));
	if (tIn > 0.0f)
		audioMusicFadeTo(bed_slot(nx), bed_gain(id), tIn);
	if (s_on[s_cur]) {
		audioMusicFadeTo(bed_slot(s_cur), 0.0f, tOut);
		s_stopIn[s_cur] = tOut + 0.1f;
	}
	s_on[nx] = true;
	s_stopIn[nx] = 0.0f;
	s_cur = nx;
	s_bed = id;
	s_age = 0.0f;
	alog("fixed bed: stream ID %d, stream %d (%d of %d)", id, stream, k + 1, k_stereoCh[id]);
	return true;
}

void ambstream_set_intro(int nisSection, int racers) {  // racers: the opponents
	s_intro = AMB_INTRO_NONE;
	s_introIdx = -1;
	if (!s_racing || nisSection <= 0)
		return;
	// ProcessRace 0x80151594's state 2: the section's slot, then slot x 3 + opponents - 1.
	int slot = nisSection - 0x8fc;
	if (slot < 0x14)
		slot = nisSection - 0x8fd;
	else if ((unsigned)(nisSection - 0x91a) < 6)
		slot = nisSection - 0x907;
	else if (slot == 0x26)
		slot = nisSection - 0x90a;
	if (slot < 0 || slot >= 25) {
		alog("intro NIS %d: slot %d is out of gfmsNISIntroTimes -- no intro beds", nisSection, slot);
		return;
	}
	s_introSlot = slot;
	s_introIdx = slot * 3 + (racers < 2 ? 0 : racers > 3 ? 2 : racers - 1);  // the count (r13-0x7120 +0xe0) is the opponents'
	s_intro = AMB_INTRO_WAIT;
	alog("intro NIS %d: slot %d, stream index %d (pre-race ID 0, countdown ID 4)", nisSection, slot, s_introIdx);
}

void ambstream_pre_race(void) {
	if (s_intro != AMB_INTRO_WAIT)
		return;
	s_introAge = 0.0f;
	s_introQueued = false;
	s_intro = AMB_INTRO_PRE;
	bed_play_fixed(0, s_introIdx, 0.0f, 0.5f);  // EnterPreRace: unfaded
}

void ambstream_countdown(void) {
	if (s_intro != AMB_INTRO_PRE)
		return;
	s_intro = AMB_INTRO_COUNT;
	if ((float)k_introMs[s_introSlot] / 1000.0f - s_introAge >= 0.1f) {
		alog("countdown: the NIS was cut short %.2f s in -- crossfading to the countdown's bed", (double)s_introAge);
		bed_play_fixed(4, s_introIdx, 0.5f, 1.0f);
	} else
		s_introQueued = true;
}

void ambstream_go(void) {
	if (s_intro == AMB_INTRO_NONE)
		return;
	s_intro = AMB_INTRO_NONE;
	s_introQueued = false;
	s_age = 1.0f;  // the zone's bed may take over at once
}

void ambstream_post_race(int nisSection, int rank) {
	if (!s_racing)
		return;
	const int idx = nisSection > 0 ? (nisSection - 0x910) & 3 : 0;
	const int id = rank == 1 ? 1 : 2;
	s_intro = AMB_INTRO_POST;
	s_introQueued = false;
	s_introIdx = idx;
	// +0x7c: the point source leaves; a special stream plays out.
	if (s_monoOn)
		s_monoLeaving = true;
	s_monoIdx = -1;
	alog("post-race: ending NIS %d, P%d -> stream ID %d, index %d", nisSection, rank, id, idx);
	bed_play_fixed(id, idx, 8.0f, 0.0f);  // the old channel cut (+0x78 0), the new faded in over 8 s
}

static void zone_changed(int section) {
	if (s_intro == AMB_INTRO_POST)
		return;  // the post-race bed stays; no point sources
	const int letter = '@' + section / 100, sub = section % 100;
	// The stereo bed: the zone row's stream (-1 keeps the one playing).
	if (s_tab && sub >= 1 && sub <= 9)
		for (int r = 0; r < s_tab->rows; r++)
			if (s_tab->row[r].zone == letter) {
				const int id = s_tab->row[r].s[sub - 1];
				if (id >= 5 && id < STEREO_IDS)
					s_want = id;
				break;
			}
	// The mono point.
	int idx = -1;
	if (s_mode < 0x13 && sub >= 1 && sub <= 9)
		for (int r = 0; r < (int)(sizeof k_monoXMap / sizeof k_monoXMap[0]); r++)
			if (k_monoXMap[r].zone == letter) {
				if (k_monoXMap[r].s[sub - 1] == 1)
					for (int i = 0; i < 39; i++)
						if (k_monoSection[i].key == (letter << 8 | sub))
							idx = i;
				break;
			}
	if (idx != s_monoIdx) {
		if (s_monoOn)
			s_monoLeaving = true;
		s_monoIdx = idx;
		if (idx >= 0) {
			s_monoMin = k_minMax[s_minMaxCnt][0];
			s_monoMax = k_minMax[s_minMaxCnt][1];
			s_minMaxCnt = (s_minMaxCnt + 1) & 3;
		}
	}
	alog("section %d (zone %c%d): bed %d%s", section, letter, sub, s_want,
	     idx >= 0 ? ", a point source" : "");
}

static void bed_update(float dt, float speed) {
	for (int i = 0; i < 2; i++)
		if (s_stopIn[i] > 0.0f && (s_stopIn[i] -= dt) <= 0.0f) {
			audioMusicStop(bed_slot(i));
			s_on[i] = false;
			s_stopIn[i] = 0.0f;
		}
	if (s_intro == AMB_INTRO_WAIT)
		return;  // no bed until the intro NIS's pre-race stream
	if (s_intro == AMB_INTRO_PRE || s_intro == AMB_INTRO_COUNT) {
		s_introAge += dt;
		s_age += dt;
		const AudioMusicSlot cur = bed_slot(s_cur);
		if (s_introQueued && s_age > 2.0f && !audioMusicStarting(cur)) {
			const float dur = audioMusicDuration(cur);
			if (audioMusicFinished(cur) || audioMusicFailed(cur) || (dur > 0.0f && audioMusicPosition(cur) >= dur - 1.5f)) {
				s_introQueued = false;
				bed_play_fixed(4, s_introIdx, 1.0f, 1.0f);  // +0x18 3: ID 4 after the pre-race stream
			}
		}
		return;
	}
	if (s_intro == AMB_INTRO_POST) {
		s_age += dt;
		const AudioMusicSlot cur = bed_slot(s_cur);
		if (s_bed >= 0 && s_age > 2.0f && !audioMusicStarting(cur)) {
			const float dur = audioMusicDuration(cur);
			if (audioMusicFinished(cur) || audioMusicFailed(cur) || (dur > 0.0f && audioMusicPosition(cur) >= dur - 1.5f))
				bed_play_fixed(s_bed, s_introIdx, 1.0f, 1.0f);
		}
		return;
	}
	if (!s_stereo.ok || s_want < 0)
		return;
	s_age += dt;
	if (s_bed < 0) {  // the race's first bed
		bed_start(s_want, 2.0f, 0.5f);
		return;
	}
	if (s_want != s_bed && s_age > 1.0f) {
		float t = 7.0f;
		if (s_mode < 0x13) {
			float f = 1.0f - speed / 200.0f;
			t = f * 9.0f;
		}
		if (t < 0.5f)
			t = 0.5f;
		bed_start(s_want, t, t);
		return;
	}
	// PlayStream: the channel's next stream when this one ends (1.5 s early: the position lags
	// by the queued buffers).
	const AudioMusicSlot cur = bed_slot(s_cur);
	if (s_age > 2.0f && !audioMusicStarting(cur)) {
		const float dur = audioMusicDuration(cur);
		if (audioMusicFinished(cur) || audioMusicFailed(cur) || (dur > 0.0f && audioMusicPosition(cur) >= dur - 1.5f))
			bed_start(s_bed, 1.0f, 1.0f);  // (s_bed is a zone's: the intro's 0 / 4 are left by s_want)
	}
}

static void mix_point(const float eye[3], const float car[3], float dx, float dy, float d, const Mix3dCtl* mc,
                      float mn, float mx, float vol);

static void mono_update(float dt, const float eye[3], const float car[3]) {
	if (!s_mono.ok)
		return;
	if (s_monoOn && !s_monoLeaving && s_monoNext && audioMusicFinished(AUDIO_MUSIC_AMB_MONO)) {
		if (!audioMusicPlayEa(AUDIO_MUSIC_AMB_MONO, s_mono.ast, s_monoNext, AUDIO_BUS_SFX, false))
			s_monoOn = false;
		s_monoNext = 0;
	}
	if (s_monoOn && (s_monoLeaving || audioMusicFinished(AUDIO_MUSIC_AMB_MONO) || audioMusicFailed(AUDIO_MUSIC_AMB_MONO))) {
		if (s_monoLeaving && !audioMusicFinished(AUDIO_MUSIC_AMB_MONO) && (s_monoFade -= dt * 2.0f) > 0.0f)
			goto mix;  // fading out over 0.5 s
		audioMusicStop(AUDIO_MUSIC_AMB_MONO);
		s_monoOn = s_monoLeaving = false;
	}
	if (!s_monoOn && s_monoIdx >= 0) {
		const int r = rand() & 3;
		const int ch = k_monoSection[s_monoIdx].ch[r];
		if (ch >= MONO_CHANNELS)
			return;
		const int k = pick(&s_monoPlayed[ch], MONO_PER_CH);
		const int stream = ch * MONO_PER_CH + k;
		if (!audioMusicPlayEa(AUDIO_MUSIC_AMB_MONO, s_mono.ast, s_mono.off[stream], AUDIO_BUS_SFX, false)) {
			alog("point source: stream %d did not start", stream);
			s_monoIdx = -1;
			return;
		}
		audioMusicSetGain(AUDIO_MUSIC_AMB_MONO, 0.0f);
		s_monoAt[0] = k_monoPos[s_monoIdx][r][0];
		s_monoAt[1] = k_monoPos[s_monoIdx][r][1];
		s_monoOn = true;
		s_monoNext = s_mono.off2[stream];
		s_monoFade = 0.0f;
		s_monoVol = (float)k_monoVol[ch] / 32767.0f;
		alog("point source: channel %d stream %d at (%.0f, %.0f), %.0f..%.0f m", ch, stream, s_monoAt[0], s_monoAt[1],
		     s_monoMin, s_monoMax);
	}
	if (!s_monoOn)
		return;
	if (!s_monoLeaving && (s_monoFade += dt * 2.0f) > 1.0f)
		s_monoFade = 1.0f;
mix:;
	// The 3D mix: the distance's roll-off and the azimuth from the listener facing the car.
	const float dx = s_monoAt[0] - eye[0], dy = s_monoAt[1] - eye[1];
	mix_point(eye, car, dx, dy, sqrtf(dx * dx + dy * dy), &k_mc_MonoPointStreamObj, s_monoMin, s_monoMax,
	          s_monoVol * (s_monoFade < 0.0f ? 0.0f : s_monoFade) *
	              (mixmgr_duck(mixmgr_global(0x7fff, MIX_G_AMB_MONO)) / 32767.0f));  // and AdjustVolDuckForMusic
}

// PlaySpecialStream 0x801512d4: the special bank's stream for `id` on the point source's slot
// (the port has one slot for both: a special stream takes it from a point source, which comes
// back when it ends).
static void special_start(int id) {
	const int k = pick(&s_specialPlayed[id], SPECIAL_PER_CH);
	const int stream = id * SPECIAL_PER_CH + k;
	if (s_specialOn || s_monoOn)
		audioMusicStop(AUDIO_MUSIC_AMB_MONO);
	s_monoOn = s_monoLeaving = false;
	s_monoNext = 0;
	s_specialOn = audioMusicPlayEa(AUDIO_MUSIC_AMB_MONO, s_special.ast, s_special.off[stream], AUDIO_BUS_SFX, false);
	s_specialId = s_specialOn ? id : -1;
	if (!s_specialOn) {
		alog("special %d: stream %d did not start", id, stream);
		return;
	}
	audioMusicSetPan(AUDIO_MUSIC_AMB_MONO, 1.0f, 1.0f);
	audioMusicSetGain(AUDIO_MUSIC_AMB_MONO, id == 4 ? 0.0f : k_specialVol[id] / 32767.0f);
	alog("special %d: stream %d", id, stream);
}

// ProcessSpecialStreams 0x80151360's drag branch (game modes 0x13..0x19, race stage 4): each ID
// once a race.
void ambstream_special(int id) {
	if (!s_racing || s_paused || !s_special.ok || id < 0 || id >= SPECIAL_IDS || (s_specialDone & (1u << id)))
		return;
	if (s_mode < 0x13 || s_mode > 0x19)
		return;  // the circuit branch's ID 4 is the plane's (ambstream_set_plane)
	if (id == 3) {  // the drag train: TheRaceParameters' track 1201 only, once it is in range
		s_trainArmed = s_mode == 0x13;
		return;
	}
	s_specialDone |= 1u << id;
	special_start(id);
}

void ambstream_set_plane(const float pos[3]) {
	s_planeHave = pos != NULL;
	if (pos)
		memcpy(s_planeAt, pos, sizeof s_planeAt);
}

void ambstream_set_train(const float pos[3]) {
	s_trainHave = pos != NULL;
	if (pos)
		memcpy(s_trainAt, pos, sizeof s_trainAt);
}

// The listener's mix of a point at `at` (the azimuth from the view towards the car, as the point
// source's): the pan and the 3D mixer's roll-off (GenerateDistanceRolloff with `mc`, mix3d.c;
// with `mn` < `mx` every quadrant's pair is mn..mx; NULL: none), times `vol`.
static void mix_point(const float eye[3], const float car[3], float dx, float dy, float d, const Mix3dCtl* mc,
                      float mn, float mx, float vol) {
	const u16 yaw = drivecam_batan(car[0] - eye[0], car[1] - eye[1]);
	const u16 az = (u16)(yaw - drivecam_batan(dx, dy));  // 0 ahead, clockwise
	const int ro = !mc ? 0x7fff : mn < mx ? mix3d_rolloff_mm(mc, d, az, mn, mx) : mix3d_rolloff(mc, d, az);
	const float g = (float)ro / 32767.0f * vol;
	const float s = sinf((float)az * (6.2831853f / 65536.0f));  // +1 right
	const float th = (s + 1.0f) * 0.785398f;
	float l = cosf(th) * 1.41421f, rr = sinf(th) * 1.41421f;
	audioMusicSetPan(AUDIO_MUSIC_AMB_MONO, l > 1.0f ? 1.0f : l, rr > 1.0f ? 1.0f : rr);
	audioMusicSetGain(AUDIO_MUSIC_AMB_MONO, g);
}

// TrainSoundObject::Update with ProcessSpecialStreams' ID 3: once the train is within 350 m.
static void train_update(const float eye[3], const float car[3]) {
	if (!s_special.ok || !s_trainHave)
		return;
	const float dx = s_trainAt[0] - eye[0], dy = s_trainAt[1] - eye[1], dz = s_trainAt[2] - eye[2];
	const float d = sqrtf(dx * dx + dy * dy + dz * dz);
	static bool s_told;
	if (s_trainArmed != s_told) {
		s_told = s_trainArmed;
		if (s_trainArmed)
			alog("the train is %.0f m away at the GO", (double)d);
	}
	if (s_trainArmed && !(s_specialDone & (1u << 3)) && d < TRAIN_MIN) {
		s_specialDone |= 1u << 3;
		alog("the train is %.0f m away: its stream", (double)d);
		special_start(3);
	}
	if (s_specialOn && s_specialId == 3)
		mix_point(eye, car, dx, dy, 0.0f, NULL, 0.0f, 0.0f, k_specialVol[3] / 32767.0f);
}

// ProcessSpecialStreams' circuit branch (game mode 4 / 0x12) with PlaneSoundObject::Update.
static void plane_update(const float eye[3], const float car[3]) {
	if (!s_special.ok || (s_mode != 4 && s_mode != 0x12))
		return;
	float d = -1.0f, dx = 0.0f, dy = 0.0f;
	if (s_planeHave) {
		dx = s_planeAt[0] - eye[0];
		dy = s_planeAt[1] - eye[1];
		const float dz = s_planeAt[2] - eye[2];
		d = sqrtf(dx * dx + dy * dy + dz * dz);
	}
	const bool inside = d >= 0.0f && d < PLANE_MIN;
	const bool playing = s_specialOn && s_specialId == 4;
	if (inside && !s_planeLatch) {
		s_planeLatch = true;
		alog("the plane is %.0f m away: its flyover", (double)d);
		special_start(4);
	} else if (!inside && !playing)
		s_planeLatch = false;
	if (s_specialOn && s_specialId == 4)
		mix_point(eye, car, dx, dy, d < 0.0f ? PLANE_MAX : d, &k_mc_PlaneSndObj_0, 0.0f, 0.0f, k_specialVol[4] / 32767.0f);
}

void ambstream_update(float dt, int section, const float eye[3], const float car[3], float speed) {
	if (!s_racing || s_paused)
		return;
	// EAXS_AmbStereoStream's AdjustVolume: the mix's channel 2 on both bed slots (their pan, which a
	// start resets), then AdjustVolDuckForMusic.
	const float bed = mixmgr_duck(mixmgr_global(0x7fff, MIX_G_AMB_STEREO)) / 32767.0f;
	audioMusicSetPan(AUDIO_MUSIC_AMB_A, bed, bed);
	audioMusicSetPan(AUDIO_MUSIC_AMB_B, bed, bed);
	if (s_specialOn && (audioMusicFinished(AUDIO_MUSIC_AMB_MONO) || audioMusicFailed(AUDIO_MUSIC_AMB_MONO))) {
		audioMusicStop(AUDIO_MUSIC_AMB_MONO);
		s_specialOn = false;
		s_specialId = -1;
	}
	if (section >= 0 && section != s_section) {
		s_section = section;
		zone_changed(section);
	}
	bed_update(dt, speed);
	plane_update(eye, car);
	train_update(eye, car);
	if (!s_specialOn)
		mono_update(dt, eye, car);
}

void ambstream_pause(bool paused) {
	if (!s_racing || paused == s_paused)
		return;
	s_paused = paused;
	for (int i = 0; i < 2; i++)
		if (s_on[i])
			audioMusicPause(bed_slot(i), paused);
	if (s_monoOn || s_specialOn)
		audioMusicPause(AUDIO_MUSIC_AMB_MONO, paused);
}

void ambstream_stop(void) {
	if (s_on[0] || s_on[1] || s_monoOn)
		alog("stopped");
	for (int i = 0; i < 2; i++) {
		if (s_on[i])
			audioMusicStop(bed_slot(i));
		s_on[i] = false;
		s_stopIn[i] = 0.0f;
	}
	if (s_monoOn || s_specialOn)
		audioMusicStop(AUDIO_MUSIC_AMB_MONO);
	s_monoOn = s_monoLeaving = s_specialOn = false;
	s_specialId = -1;
	s_planeHave = s_planeLatch = false;
	s_monoNext = 0;
	s_racing = s_paused = false;
	s_section = s_want = s_bed = s_monoIdx = -1;
	s_age = 0.0f;
	s_intro = AMB_INTRO_NONE;
	s_introIdx = -1;
	s_introQueued = false;
}
