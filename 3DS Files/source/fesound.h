/* NFSUG-3DS: new for UG1 (2026-11-12, TASKS.md #31). The front-end's common sounds: the menu
 * moves, select and back, played from the PC bank Sound/GLOBAL/FE_COMMON_MB.abk.
 *
 * Retail (Speed.elf): a screen's sound goes MakeFrontendSound(package, event) 0x80106038 ->
 * HandleSoundEvent 0x800dbb24 -> (a common screen: GetScreenType 0x800db9f0 answers 1 for any
 * package not on its special lists) GetCommonSound 0x800db404, event -> trigger ->
 * EAXSound::PlayUISoundFX 0x80130fb0 -> EAXCommon (triggers up to 0x11) -> the bank's
 * PlayCommonSample table -> the sound. FEng picks the event for a pad message it handles and
 * hands it to the screen's NotifySoundMessage (MenuScreen's passes it on; GameMainMenuScreen and
 * ChooseUserProfile drop MENU_LEFT/RIGHT through FilterSoundForMenu 0x801060b8; SplashScreen
 * drops all and calls MakeFrontendSound(pkg, FE_SOUND_MENU_START) itself).
 *
 * PORT: retail ships the bank as EA-XA v2 and the EAX driver plays it; here the 3DS decodes it
 * at load (eaxa.c) into PCM16 for audio.c's bank voices, so no PC-side conversion is needed
 * (NFSU2-3DS converted its banks on the PC: tools/fesfx_build.py). */
#pragma once

#include <stdbool.h>

// FrontendSoundEvent, numbered and named as Speed.elf's SoundEventTable (0x8027baa8...) has them.
enum {
	FE_SOUND_NONE = 0,
	FE_SOUND_MENU_LEFT = 1,
	FE_SOUND_MENU_RIGHT = 2,
	FE_SOUND_MENU_UP = 3,
	FE_SOUND_MENU_DOWN = 4,
	FE_SOUND_MENU_SELECT = 5,
	FE_SOUND_MENU_BACK = 6,
	FE_SOUND_MENU_START = 7,
	FE_SOUND_BROWSER_LEFT = 8,
	FE_SOUND_BROWSER_RIGHT = 9,
	FE_SOUND_SLIDER_LEFT = 10,
	FE_SOUND_SLIDER_RIGHT = 11,
	FE_SOUND_SUMMON_DIALOG = 12,
	FE_SOUND_SUMMON_HELP = 13,
};

// Loads and decodes the bank into audio.c's AUDIO_FEBANK_COMMON. False (and silent menus) when
// the file or the DSP is missing.
bool fesound_load(const char* path);
// MakeFrontendSound for a common screen.
void fesound_event(int event);
// PORT: up / down / left / right menu sounds off while the touch screen walks to a tapped item.
void fesound_mute_nav(bool on);
// EAXSound::PlayUISoundFX (UG1 Speed.elf 0x80130fb0), for the screens that call it themselves:
// eMenuSoundTriggers 0..0x11 go to EAXCommon (this bank); 0x12..0x52 go to EAXFrontEnd as
// trigger - 0x12, the garage's own sounds (Sound/FE/FE_MB.abk), which the port does not load yet:
// those log once and stay silent.
void fesound_trigger(int trigger);
// Triggers 0x12..0x52 (EAXFrontEnd's FE_MB): handed to this (main.c: ugengine_fe_ui).
void fesound_set_frontend(void (*play)(int trigger));
