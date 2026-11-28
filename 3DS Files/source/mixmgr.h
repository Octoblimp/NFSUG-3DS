/* NFSUG-3DS mixmgr.h -- new for UG1: EAXMixMgr, the sound mix's channel levels and envelopes
 * (docs/retail_mixer.md).
 *
 * Retail (SpeedPS.elf): every sound's volume goes through EAXMixMgr::AdjustVolume with its channel
 * type, which scales it by that channel's level. A mix type (MixTypes 0x80343280, 12 of 0xa4
 * bytes, filled by InitializeEnvelopes 0x80150060) sets every channel's level, fading to it; the
 * types have priorities, and ending one goes back to the highest still active. Envelopes
 * (ReceiveTrigger 0x8014fdb8) swell or duck one channel for a moment (a gear shift, an impact, a
 * new road surface).
 */
#pragma once
#include <stdbool.h>

// SND_MIX_TYPE.
enum {
	MIX_NONE = 0,
	MIX_DRIFT = 1,    // StartingRace 0x80133fac: a drift race (bIsDriftRace)
	MIX_DRAG = 2,     // a drag race (bIsDragRace)
	MIX_RACE = 3,     // any other race
	MIX_TUNNEL = 4,   // InitializeReflection 0x80141830 .. DestroyReflection 0x8014179c
	MIX_NITROUS = 5,  // UpdateNitrous 0x8013c7fc, while the nitrous plays
	MIX_7 = 7,        // MixUpdate 0x801427f4: the player's zone (+0x60) is 6 or 7, the jump camera
	MIX_PAUSE = 8,    // the front end (LoadAemsFrontEnd) and the pause menu (EnterPauseMenu)
	MIX_SPEECH = 9,   // PlaySpeechStream 0x80131168 until the speech ends
	MIX_FLAT_OUT = 10,  // MixUpdate: over 150 mph in fifth or higher, the throttle held 6 s
	MIX_STOPPED = 11,   // MixUpdate: under 6 mph for 3 s
	MIX_TYPES = 12
};

// SND_CHANNEL_TYPE_CAR (each class's AdjustVolume call).
enum {
	MIX_CAR_ENGINE = 1,   // UpdateEngineVol, PostShiftFX_Update
	MIX_CAR_NITROUS = 2,  // EAXNitrous::Play
	MIX_CAR_TURBO = 3,    // EAXTurbo::AdjustVolume
	MIX_CAR_SKIDS = 4,    // EAXSkids::Update
	MIX_CAR_WIND = 6,     // EAXS_WindNoise::UpdateCSISParams
	MIX_CAR_IMPACT = 7,   // stSoundCollision::AdjustVolume, BottomOutUpdate
	MIX_CAR_ROAD = 8,     // EAXRoadNoise::AdjustVolume
	MIX_CAR_WORLD = 9,    // the sound objects, traffic horns and drive-bys, the tunnel woosh
	MIX_CAR_AI = 10,      // EAXAITunerCar::UpdateEngineVol, LandJumpPlay
	MIX_CAR_CHANNELS = 11
};

// SND_CHANNEL_TYPE_GLOBAL.
enum {
	MIX_G_MUSIC = 1,       // EAXS_MusicStream
	MIX_G_AMB_STEREO = 2,  // EAXS_AmbStereoStream
	MIX_G_AMB_MONO = 3,    // EAXS_AmbMonoStream
	MIX_G_TCM = 4,         // EAXS_TCMStream
	MIX_G_FE = 5,          // EAXFrontEnd / EAXCommon::Play
	MIX_G_SPEECH = 6,      // EAXS_SpeechStream
	MIX_GLOBAL_CHANNELS = 8
};

// sEnvelope: type 1 / 2 go to v1 over t[0], hold t[1], to v2 over t[2], hold t[3], to 0 over t[4]
// (ms); 3 / 4 go to v1 over t[0] and stay; 5 goes back to 0 over t[0]. The values are percent
// added to the channel's level.
typedef struct {
	int type;
	int t[5];
	float v1, v2;
} MixEnvelope;

extern const MixEnvelope mix_env_fast_attack;   // Env_FastAttack 0x803431a0
extern const MixEnvelope mix_env_duck;          // Env_Duck 0x803431c0
extern const MixEnvelope mix_env_shift_attack;  // Env_ShiftAttack 0x80343240

// Initialize(SND_MIX_TYPE) 0x8014f7b4: every channel back to 0x3fe6, then the global type.
void mixmgr_init(int type);
// SetMixType 0x8014fa78: `fade` seconds (< 0: the type's own fade-in). Taken when `force` or its
// priority is at least the current type's.
void mixmgr_set(int type, float fade, bool force);
// EndMixType 0x8014fc0c: back to the highest-priority type still active, over this one's fade-out.
void mixmgr_end(int type);
// SetGlobalMixType 0x8014f988 / EndGlobalMixType 0x8014fa14 (one mixer here: the player's).
void mixmgr_set_global(int type, float fade);
void mixmgr_end_global(int type);
// ReceiveTrigger 0x8014fdb8: the envelope on car channel `ch`, `v1` / `v2` replacing its values.
void mixmgr_envelope(int ch, const MixEnvelope* e, float v1, float v2);
// Update 0x8014f8cc: the channels' fades and envelopes.
void mixmgr_update(float dt);
// AdjustVolume: `vol` (Q15) times the channel's level (channel 0: unchanged).
int mixmgr_car(int vol, int ch);
int mixmgr_global(int vol, int ch);
int mixmgr_type(void);
// UpdateMasterVolume 0x8014f67c (ReInitMasterVolumes, on every volume change and bank load): the
// Music Volume setting (0..1) sets the duck and the amp; a drift or drag race (the type mixmgr_init
// was given) counts it as 0. Duck: 0x7fff - pow[0x1ff - music x 512] (0 at full music, 0x7fff
// with none), on the road noise, the wind and the ambience. Amp: music x 0x2a0f + 22000, on the
// impacts, the traffic's drive-bys and the lampposts / pillars.
void mixmgr_master_volume(float music);
int mixmgr_duck(int vol);  // AdjustVolDuckForMusic 0x8014ff5c
int mixmgr_amp(int vol);   // AdjustVolAmpForMusic 0x8014ff74
// g_nArrayQ15PowerTable 0x802c123c[i], i 0..511 (32767 x cos(i / 511 x pi / 2)); 0 past 511.
int mixmgr_q15pow(int i);
