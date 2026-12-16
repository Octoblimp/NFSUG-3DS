// carloader -- GarageCarLoader, the front end's car loader (TASKS.md #93 step D). See carloader.c.
#pragma once
#include <3ds.h>
#include <stdbool.h>

#include "carbuild.h"
#include "carparts.h"

// What the loader is given: the RideInfo fields the port builds a car from. `type` is RideInfo
// +0x00, the CarType (CarTypeInfo +0xc50) DoCarTypesDiffer compares.
typedef struct {
	int type;
	char car[32];
	const CarPart* ride[CP_NUM_SLOTS];
	const CarPart* preview;  // +0x71c: the part the garage previews (UpdatePartsEnabled), NULL none
} CarRide;

// InitGarageCarLoaders 0x800bcef0 -> Init(1) 0x800bc984, plus what the worker needs to build.
void carloader_init(const char* gameDir, const u8* globalB, u32 globalBLen);
// PORT: the boot builds the main menu's car itself (main.c, before the backdrop is up), so this
// records it as the loader's first load, already switched to: a current car of type `type`, and
// the DUMMY_SKIN toggle flipped as SwitchToTheNextLoadedRideInfo flips it.
void carloader_boot_loaded(int type);
// LoadRideInfo 0x800bca80.
void carloader_load(const CarRide* r);
// Update 0x800bcb78 (UpdateGarageCarLoaders, from FEngUpdate 0x80103a6c: once a frame).
void carloader_update(void);
bool carloader_loading(void);
// PORT: a car asked for, loading, or loaded and not yet switched to (the magazine's wait).
bool carloader_busy(void);      // +0x1c94
bool carloader_next_loaded(void);  // +0x1c98
bool carloader_have_current(void); // +0x1c9c
bool carloader_types_differ(void); // DoCarTypesDiffer 0x800bcdfc (+0x1ca4)
int carloader_current_type(void);  // +0x1564's CarType (the car on show)
// SwitchToTheNextLoadedRideInfo 0x800bcd20: the loaded car becomes the current one. Hands its
// build to the caller (who frees it with carbuild_free); false, and *out empty, when nothing was
// loaded or the build failed.
bool carloader_switch(CarBuild* out);
// PORT: the boot's car (built by main.c, not the loader) as the current ride.
void carloader_set_current_ride(const CarRide* r, u32 skin, u32 wheel);
// PORT: builds the current car again, on this thread (the race freed the backdrop's car; retail
// keeps the front end resident). False when there is no current ride or the build failed.
bool carloader_build_current(CarBuild* out);
