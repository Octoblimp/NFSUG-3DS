/* NFSUG-3DS carloader.c -- new for UG1 (TASKS.md #93 step D): GarageCarLoader.
 *
 * Retail (GC Speed.elf): GarageCarLoader::Init 0x800bc984, LoadRideInfo 0x800bca80, Update
 * 0x800bcb78, SwitchToTheNextLoadedRideInfo 0x800bcd20, DoCarTypesDiffer 0x800bcdfc. The loader
 * holds three RideInfos: the one asked for (+0x04, with +0x1c90 set), the one loading (+0x724,
 * +0x1c94) and the one loaded (+0xe44, +0x1c98), besides the current one (+0x1564, +0x1c9c).
 * Update starts a load only when none is running, so of several cars asked for while one loads,
 * only the last is loaded next; a car loaded but not yet switched to is dropped when a newer one
 * starts. GarageMainScreen::HandleTick decides when to switch (miniworld.c).
 *
 * TheCarLoader streams the car's files in the background on the GameCube; here carbuild.c builds
 * the car on a worker thread (PORT), on core 2 where the system gives it (else the game's core)
 * and below the game's priority. carbuild.c keeps its scratch in statics, so one build at a time,
 * which is also how the loader works. The models are made from the build on the main thread
 * (miniworld.c), as the GPU wants.
 */
#include "carloader.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "dbglog.h"

#define WORKER_STACK (128 * 1024)

static struct {
	const char* gameDir;
	const u8* globalB;
	u32 globalBLen;
	int player;          // +0x00, Init's argument: 1 for the front end's car
	CarRide asked;       // +0x04
	CarRide loading;     // +0x724
	int currentType;     // +0x1564's CarType
	int nextType;        // +0xe44's CarType
	bool pending;        // +0x1c90
	bool isLoading;      // +0x1c94
	bool nextLoaded;     // +0x1c98
	bool haveCurrent;    // +0x1c9c
	bool skinToggle;     // +0x1ca0
	bool differ;         // +0x1ca4
	CarBuild next;       // the loaded car's build
	bool nextOk;
	// PORT: the loaded and current cars' rides and composite names, so the current car can be
	// built again after a race freed the backdrop (carloader_build_current).
	CarRide nextRide, curRide;
	u32 nextSkin, nextWheel, curSkin, curWheel;
	bool haveCurRide;
} s_ld;

// The worker: one build per wake.
static Thread s_thread;
static LightEvent s_go;
static volatile bool s_done;
static CarRide s_job;
static u32 s_jobSkin, s_jobWheel;
static CarBuild s_jobOut;
static bool s_jobOk;
static u64 s_jobStart;

static void llog(const char* fmt, ...) {
	char b[300];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	dbglog_line("GarageCarLoader: ", b);
}

static void worker(void* arg) {
	(void)arg;
	for (;;) {
		LightEvent_Wait(&s_go);
		s_jobOk = carbuild_build_preview(s_ld.gameDir, s_job.car, s_job.ride, s_job.preview, s_jobSkin, s_jobWheel, s_ld.globalB,
		                         s_ld.globalBLen, 128, &s_jobOut);
		__dmb();
		s_done = true;
	}
}

void carloader_init(const char* gameDir, const u8* globalB, u32 globalBLen) {
	s_ld.gameDir = gameDir;
	s_ld.globalB = globalB;
	s_ld.globalBLen = globalBLen;
	// Init(1): +0x1ca0 = 1, +0x1c9c/+0x1c90/+0x1c94/+0x1c98 = 0, +0x1ca4 = 1.
	s_ld.player = 1;
	s_ld.skinToggle = true;
	s_ld.haveCurrent = s_ld.pending = s_ld.isLoading = s_ld.nextLoaded = false;
	s_ld.differ = true;
	LightEvent_Init(&s_go, RESET_ONESHOT);
	s32 prio = 0x30;
	svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
	prio = prio + 4 > 0x3F ? 0x3F : prio + 4;
	s_thread = threadCreate(worker, NULL, WORKER_STACK, prio, 2, true);
	if (s_thread)
		llog("car builds on core 2");
	else {
		s_thread = threadCreate(worker, NULL, WORKER_STACK, prio, -1, true);
		llog(s_thread ? "core 2 refused the build thread -- it shares the game's core"
		              : "no build thread -- no car change");
	}
}

int carloader_current_type(void) { return s_ld.currentType; }

void carloader_boot_loaded(int type) {
	s_ld.haveCurrent = true;
	s_ld.currentType = type;
	s_ld.differ = false;
	s_ld.skinToggle = !s_ld.skinToggle;
}

void carloader_load(const CarRide* r) {
	// RideInfo = r; RebuildPhysicsInfo (no physics in the front end here); +0x1c90 = 1; then
	// +0x1ca4 = 1 with no current car, else, when not already set, current type != new type.
	s_ld.asked = *r;
	s_ld.pending = true;
	if (!s_ld.haveCurrent)
		s_ld.differ = true;
	else if (!s_ld.differ)
		s_ld.differ = s_ld.currentType != r->type;
	llog("load %s (car type %d)%s", r->car, r->type, s_ld.isLoading ? ", after the one loading" : "");
}

void carloader_update(void) {
	if (!s_thread)
		return;
	if (s_ld.isLoading) {
		if (!s_done)
			return;
		__dmb();
		// IsLoaded: the car loaded drops a loaded one not yet switched to, and is next.
		if (s_ld.nextLoaded && s_ld.nextOk)
			carbuild_free(&s_ld.next);
		s_ld.next = s_jobOut;
		s_ld.nextOk = s_jobOk;
		memset(&s_jobOut, 0, sizeof s_jobOut);
		s_ld.nextType = s_ld.loading.type;
		s_ld.nextRide = s_ld.loading;
		s_ld.nextSkin = s_jobSkin;
		s_ld.nextWheel = s_jobWheel;
		s_ld.isLoading = false;
		s_ld.nextLoaded = true;
		llog("%s %s in %lu ms", s_ld.loading.car, s_jobOk ? "loaded" : "NOT BUILT (carbuild's lines say why)",
		     (unsigned long)(osGetTime() - s_jobStart));
	}
	if (s_ld.pending) {
		if (s_ld.nextLoaded) {
			if (s_ld.nextOk)
				carbuild_free(&s_ld.next);
			s_ld.nextLoaded = false;
			llog("dropped a loaded car for the newer one");
		}
		s_ld.loading = s_ld.asked;
		s_ld.isLoading = true;
		s_ld.pending = false;
		// "DUMMY_SKIN%d" / "DUMMY_WHEEL%d": 1 while +0x1ca0 is set, else 2; 2 more for player 2.
		int n = s_ld.skinToggle ? 1 : 2;
		if (s_ld.player == 2)
			n += 2;
		char b[24];
		snprintf(b, sizeof b, "DUMMY_SKIN%d", n);
		s_jobSkin = cp_hash(b);
		snprintf(b, sizeof b, "DUMMY_WHEEL%d", n);
		s_jobWheel = cp_hash(b);
		s_job = s_ld.loading;
		s_done = false;
		s_jobStart = osGetTime();
		__dmb();
		LightEvent_Signal(&s_go);
	}
}

bool carloader_loading(void) {
	return s_ld.isLoading;
}

// PORT: a car asked for, loading, or loaded and not yet switched to.
bool carloader_busy(void) {
	return s_ld.pending || s_ld.isLoading || s_ld.nextLoaded;
}

bool carloader_next_loaded(void) {
	return s_ld.nextLoaded;
}

bool carloader_have_current(void) {
	return s_ld.haveCurrent;
}

bool carloader_types_differ(void) {
	return s_ld.differ;
}

bool carloader_switch(CarBuild* out) {
	memset(out, 0, sizeof *out);
	if (!s_ld.nextLoaded)
		return false;
	const bool ok = s_ld.nextOk;
	if (ok)
		*out = s_ld.next;
	memset(&s_ld.next, 0, sizeof s_ld.next);
	s_ld.currentType = s_ld.nextType;
	s_ld.curRide = s_ld.nextRide;
	s_ld.curSkin = s_ld.nextSkin;
	s_ld.curWheel = s_ld.nextWheel;
	s_ld.haveCurRide = true;
	s_ld.differ = false;
	s_ld.nextLoaded = false;
	s_ld.haveCurrent = true;
	if (s_ld.pending && s_ld.asked.type != s_ld.currentType)
		s_ld.differ = true;
	if (s_ld.isLoading && s_ld.loading.type != s_ld.currentType)
		s_ld.differ = true;
	s_ld.skinToggle = !s_ld.skinToggle;
	return ok;
}

void carloader_set_current_ride(const CarRide* r, u32 skin, u32 wheel) {
	s_ld.curRide = *r;
	s_ld.curSkin = skin;
	s_ld.curWheel = wheel;
	s_ld.haveCurRide = true;
}

bool carloader_build_current(CarBuild* out) {
	memset(out, 0, sizeof *out);
	if (!s_ld.gameDir)
		return false;
	// PORT (user, 2026-11-25): retail keeps the garage car's loader across a race, so the front end
	// comes back on the newest car asked for, already there. Here a car change the menu had not
	// finished (a load running, loaded but not switched to, or still pending) settles now: the
	// build running is waited for and taken, else the car asked for is built.
	if (s_ld.isLoading) {
		while (!s_done)
			svcSleepThread(1000000LL);
		carloader_update();  // takes the build into next (a pending one starts after it)
		if (s_ld.isLoading) {
			while (!s_done)
				svcSleepThread(1000000LL);
			carloader_update();
		}
	}
	if (s_ld.nextLoaded && !s_ld.pending) {
		const bool ok = carloader_switch(out);
		llog("%s, loaded before the race, switched to for the backdrop", s_ld.curRide.car);
		return ok;
	}
	if (s_ld.pending) {
		if (s_ld.nextLoaded) {
			if (s_ld.nextOk)
				carbuild_free(&s_ld.next);
			s_ld.nextLoaded = false;
		}
		int n = s_ld.skinToggle ? 1 : 2;
		if (s_ld.player == 2)
			n += 2;
		char b[24];
		snprintf(b, sizeof b, "DUMMY_SKIN%d", n);
		s_ld.curSkin = cp_hash(b);
		snprintf(b, sizeof b, "DUMMY_WHEEL%d", n);
		s_ld.curWheel = cp_hash(b);
		s_ld.curRide = s_ld.asked;
		s_ld.currentType = s_ld.asked.type;
		s_ld.haveCurRide = s_ld.haveCurrent = true;
		s_ld.pending = s_ld.differ = false;
		s_ld.skinToggle = !s_ld.skinToggle;
	}
	if (!s_ld.haveCurRide)
		return false;
	const u64 t0 = osGetTime();
	const bool ok = carbuild_build_preview(s_ld.gameDir, s_ld.curRide.car, s_ld.curRide.ride, s_ld.curRide.preview, s_ld.curSkin, s_ld.curWheel,
	                               s_ld.globalB, s_ld.globalBLen, 128, out);
	llog("%s rebuilt for the backdrop (after a race) in %lu ms%s", s_ld.curRide.car,
	     (unsigned long)(osGetTime() - t0), ok ? "" : " -- NOT BUILT (carbuild's lines say why)");
	return ok;
}
