/* NFSUG-3DS carbuild.h -- new for UG1 (TASKS.md #93 step B): a ride -> the car's models, at
 * run time.
 *
 * What CarRenderInfo's ctor (Speed.elf 0x8016e830) and Render (0x80171cdc) put on the screen
 * for a RideInfo, built from the PC car files the way tools/car_pack.py builds them on the host
 * (the two give the same bytes; tools/carbuild_check.py compares them). The outputs are the
 * files car_pack.py writes, in memory:
 *   body    the .nfsc of the enabled part models, the exhausts, the plate and the brakes
 *   wheel   the wheel model (_WHEEL.NFSC), its width scale baked in
 *   shadow  the %s_SHADOWFE grid (_SHADOW.NFSC); len 0 when retail draws none
 *   neon    the same grid under %s_NEON (_NEON.NFSC); len 0 without a neon part
 *   flares  the light flares (.FLR, NFSF v1)
 *   wheels  the wheel table (.WHL, NFSW v1)
 * model3d_load_mem, flares and miniworld read them as they read the staged files.
 *
 * Data (tools/stage.py copies them raw): <gameDir>/CARS/<car>/{GEOMETRY,TEXTURES,VINYLS}.BIN,
 * CARS/TEXTURES.BIN and CARS/{WHEELS,BRAKES,EXHAUST,PLATES}/{GEOMETRY,TEXTURES}.BIN; GLOBALB
 * (decompressed, resident) for the CarTypeInfo records and its own textures.
 */
#pragma once
#include <3ds.h>
#include <stdbool.h>

#include "carparts.h"

typedef struct {
	u8* data;
	u32 len;
} CarBlob;

typedef struct {
	CarBlob body, wheel, shadow, neon, flares, wheels;
	// NFSUG-3DS: the race's lower LODs B..D (index 0..2), as Render (0x80171cdc) picks them by the
	// car's size on screen: the body's slot models at that LOD, mirrors and exhausts at B only,
	// the plate at B and C, the brakes (their LOD B model in game) at B only; the wheel at
	// LOD min(lod, 2), none at D (lodWheel[2] empty). Their textures that the LOD A model has
	// are not repeated: model3d_load_mem_shared takes them from it. Empty unless
	// carbuild_set_lods asked for them.
	CarBlob lodBody[3], lodWheel[3];
	// NFSUG-3DS: the car GEOMETRY.BIN's collision volumes chunk (0x80034020, header included,
	// at the buffer's start) for collision.c's coll_load; the caller keeps it while the volumes are loaded.
	CarBlob cv;
	// CarRenderInfo +0x4c0..0x4ce (the ctor, 0x8016f398): the neon part's RED, GREEN, BLUE, ALPHA,
	// then RED2 - RED .. ALPHA2 - ALPHA; all 0 without a neon part.
	s16 neonAttr[8];
	// RenderFrontEndCar (0x80174c98) puts the car at z = wheel 0's radius - its z +
	// CarShadowElevationFE 0.02, and Render adds 0.01.
	float rideHeight;
	// NFSUG-3DS: CarDamage's setup (carbuild.c damage_setup): the sector box (min x, min y, max x,
	// max y) and each breakable's marker x / y (bit i of dmgHave: item i has one).
	float dmgBox[4];
	float dmgMark[15][2];
	u16 dmgHave;
	// NFSUG-3DS: each body batch's window (1..6 the WINDOW_ textures' windows, 7..12 the WINDOW2_
	// ones', in BreakableCarItems' order from WINDOW_FRONT; 0 none), a byte per batch in the
	// .nfsc's order, for model3d_load_mem_tagged; data NULL when the model has no window.
	CarBlob bodyTags, lodBodyTags[3];
} CarBuild;

// `car` is the CarTypeInfo name (the preset's +0x08). `skinHash` / `wheelHash` are RideInfo's
// composite skin and wheel names (+0x444 / +0x448; the front end's are DUMMY_SKIN1 and
// DUMMY_WHEEL1), 0 for none. `maxTex` caps each texture's side, as car_pack.py --max-texture.
// The ride is copied: RideInfo::UpdatePartsEnabled may rewrite its wide-body decal slots.
// False (and *out empty) when the car's files or its CarTypeInfo are missing; the reason is
// logged.
bool carbuild_build(const char* gameDir, const char* car, const CarPart* const ride[CP_NUM_SLOTS],
                    u32 skinHash, u32 wheelHash, const u8* globalB, u32 globalBLen, int maxTex,
                    CarBuild* out);
// carbuild_build with RideInfo +0x71c, the part the garage previews (NULL none): UpdatePartsEnabled
// takes the wheel off for a BRAKE part or a CALIPER paint, the hood for an ENGINE part or a HOSE
// paint.
bool carbuild_build_preview(const char* gameDir, const char* car, const CarPart* const ride[CP_NUM_SLOTS],
                            const CarPart* preview, u32 skinHash, u32 wheelHash, const u8* globalB,
                            u32 globalBLen, int maxTex, CarBuild* out);
void carbuild_free(CarBuild* b);
// NFSUG-3DS: a textures-only .nfsc of the damaged windows (UpdateCarReplacementTextures):
// WINDOW_DAMAGE0..2 then WINDOW2_DAMAGE0..2, for damage levels 1..3. Free with free(out->data).
#define CARBUILD_WINDOW_TEX 6
bool carbuild_window_textures(const u8* globalB, u32 globalBLen, int maxTex, CarBlob* out);
// NFSUG-3DS: how many LODs carbuild_build makes, 1 (A only: the front end, which shows the car
// whole, and the default) to 4 (A..D, the race). PORT: a setting rather than a parameter so the
// front end's callers stay as they are. In the race the brakes are their LOD B model at every
// LOD (Render: GameFlowManager state != 3), as retail draws them.
void carbuild_set_lods(int n);
// Where the builder's lines go (one line per call, no newline). NULL: nowhere.
void carbuild_set_log(void (*fn)(const char* line));
// NFSUG-3DS (#95): called now and then inside the build's long CPU loops (the skin composite,
// the texture encoding, the mesh) so the loading screen keeps moving (main.c: loadpump_poll).
// NULL: nothing.
void carbuild_set_pump(void (*fn)(void));
