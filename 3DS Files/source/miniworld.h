// miniworld -- the front end's 3D backdrop: retail's MiniWorld road, the sky and the menu
// camera (TASKS.md #93). See miniworld.c.
#pragma once
#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

#include "carbuild.h"

// Loads FRONTEND/FE_ROAD.NFSC and FRONTEND/FE_SKYDOME.NFSC (tools/scene_pack.py) from the
// game dir, and the car from `car` (carbuild.c's outputs, copied: the caller may free them after;
// NULL for no car). False when the road or the sky is missing; then nothing is drawn.
bool miniworld_load(const char* gameDir, const CarBuild* car);
// As miniworld_load, but the car is already parked (no drive-on): the front end back from a race.
bool miniworld_load_parked(const char* gameDir, const CarBuild* car);
void miniworld_free(void);
bool miniworld_ready(void);

// MiniWorld::Update (Speed.elf 0x800bb2d4); `dt` is the frame time in seconds.
void miniworld_update(float dt);

// CarViewer::SetDramaticMode (Speed.elf 0x800bf884) down to SelectCarCameraMover::SetDramaticMode
// (0x800952fc) and CarOrbiter's road speed: 0..3 cut to that dramatic camera (the main menu
// passes 0), 4 the car-select orbit (blends back to it from a dramatic shot, else keeps it).
void miniworld_set_dramatic_mode(int mode);

// The frame's input for the camera, after hidScanInput(): `held` is hidKeysHeld(), (cx, cy)
// the C-stick. L and R are CarOrbiter's ORBIT_LEFT/ORBIT_RIGHT, the C-stick its LEFTRIGHT/UPDOWN
// (the GameCube's C-stick); on the dramatic shots L/R and the C-stick turn the shot around the
// car instead (PORT).
void miniworld_input(u32 held, int cx, int cy);

// Draws the scene on `top`, the target the caller began (the top screen, which needs a depth
// buffer); the car's env map is rendered first, on its own targets, and `top` bound again.
// Leaves citro3d state changed: call C2D_Prepare() before drawing 2D after it.
void miniworld_draw(C3D_RenderTarget* top);

// GarageMainScreen::StopLookingAtParts (Speed.elf 0x800bd918; inlined in Speed.exe's GarageScreen
// ctor 0x504be0): AutoRotateLongDelay 0, the auto-rotate timer from now, AutoRotateCarMode 0, then
// SelectCarCameraMover::StopLookingAtParts (0x800950ac).
void miniworld_stop_looking_at_parts(void);

// CarViewer::SetLookAtPart (Speed.elf 0x800bf63c) -> GarageMainScreen::SetLookatPart 0x800bd8a0:
// the auto-rotate starts over, the orbit stops, and the camera blends to the part slot's shot
// (PartCameraInfoTable 0x802bb65c; a slot with none leaves the camera be).
void miniworld_set_lookat_part(int slot);

// UpdateForAutorotate (Speed.elf 0x800bd070), which the parts screens call on a scroll or accept:
// an auto-rotating car stops turning, and the next auto-rotate waits the long delay (120 s).
void miniworld_update_for_autorotate(void);

// UpdateForAutorotate2 (Speed.elf 0x800bd0b8), the decal slot and brand screens' tick: the same
// without its first step (no OnUpgradeScreenNotification).
void miniworld_update_for_autorotate2(void);

// SetMiniWorldCarSpeedCruising (Speed.elf 0x800bae14): the road's target speed to Cruising (20 km/h,
// 0x80274148), as GarageChooseVisualCategoryScreen's ctor sets it.
void miniworld_set_car_speed_cruising(void);

// SetMiniWorldCarSpeedSlow (Speed.elf 0x800bae28): the road's target speed to Slow (1 km/h,
// 0x8027414c), as GarageRimsBrandBrowser's ctor sets it.
void miniworld_set_car_speed_slow(void);

// CarViewer::SetJustTheCarVisibility (Speed.elf 0x800bf844) -> GarageMainScreen::
// JustSetCarVisibility 0x800bd6c0 (+0x98 = !visible): the car (its shadow and flares too) is not
// drawn while hidden; GaragePresetsScreen hides it over an empty slot.
void miniworld_set_car_visible(bool visible);

// SelectCarCameraMover::SetMagazineOrientation 0x800952b0 (mode 5): the camera renders from this
// SelectCarCameraData -- [0] X, [1] Z, [2] distance, [3] bank, [4] field of view, [5..7]
// translation, [9..11] look-at -- until ResetAfterMagazine 0x80094f70 (mode 3, the orbit).
void miniworld_set_magazine_orientation(const float cd[13]);
void miniworld_reset_after_magazine(void);
