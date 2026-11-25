/* NFSUG-3DS magazine.c -- new for UG1 (TASKS.md #66): the career's magazine covers. See
 * magazine.h. */
#include "magazine.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "brandom.h"
#include "carparts.h"
#include "dbglog.h"

#define CHUNK_MAGAZINES 0x00030230u

enum { L_EVENT, L_NAME, L_HEADLINE, L_FEMALE, L_BACKGROUND, L_CAMERA, L_SETUP, L_EVENTSETUP, L_N };
static const u32 kWords[L_N] = { 3, 4, 0x2a, 4, 5, 0xe, 0x5a, 0x14 };
static const char* const kNames[L_N] = { "events", "names", "headlines", "females", "backgrounds",
	                                      "cameras", "setups", "event setups" };

static const u8* s_list[L_N];
static int s_count[L_N];
static const u8* s_globalB;
static u32 s_globalBLen;

static void mlog(const char* fmt, ...) {
	char b[220];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	dbglog_line("magazine: ", b);
}

static u32 rd32(const u8* p) {
	return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}
static void wr32(u8* p, u32 v) {
	p[0] = (u8)v;
	p[1] = (u8)(v >> 8);
	p[2] = (u8)(v >> 16);
	p[3] = (u8)(v >> 24);
}

bool mag_init(const u8* d, u32 len) {
	memset(s_list, 0, sizeof s_list);
	memset(s_count, 0, sizeof s_count);
	s_globalB = d;
	s_globalBLen = len;
	for (u32 o = 0; o + 8 <= len;) {
		const u32 id = rd32(d + o), size = rd32(d + o + 4);
		if (o + 8 + size > len)
			break;
		if (id == CHUNK_MAGAZINES) {
			u32 w = 10, total = (size + 8) / 4;
			for (int l = 0; l < L_N; l++) {
				const int n = (int)rd32(d + o + 4 * (2 + l));
				if (n < 0 || w + (u32)n * kWords[l] > total) {
					mlog("LoaderMagazines: the %s (%d) do not fit chunk 0x30230", kNames[l], n);
					memset(s_count, 0, sizeof s_count);
					return false;
				}
				s_list[l] = d + o + 4 * w;
				s_count[l] = n;
				w += (u32)n * kWords[l];
			}
			mlog("LoaderMagazines: %d events, %d names, %d headlines, %d females, %d backgrounds, "
			     "%d cameras, %d setups, %d event setups",
			     s_count[0], s_count[1], s_count[2], s_count[3], s_count[4], s_count[5], s_count[6],
			     s_count[7]);
			return true;
		}
		o += 8 + size;
	}
	mlog("GLOBALB has no magazine database (chunk 0x30230) -- no magazine is generated");
	return false;
}

// GetByIx 0x80261278: walks from the head; ix <= 0 is the first record. Past the end the GC walks
// onto the list head itself (garbage); the port returns NULL there.
static const u8* by_ix(int l, int ix) {
	if (s_count[l] <= 0)
		return NULL;
	if (ix < 0)
		ix = 0;
	if (ix >= s_count[l]) {
		mlog("GetByIx: %s index %d past %d -- none", kNames[l], ix, s_count[l]);
		return NULL;
	}
	return s_list[l] + (u32)ix * kWords[l] * 4;
}

u32 mag_thumb_hash(int i) {
	char b[32];
	if (i < 0 || i >= MAG_COUNT) // GetEventHashForMagazineThumb's default: 0
		return 0;
	if (i <= 10)
		snprintf(b, sizeof b, "MAGAZINE_RACE_%d", i + 1);
	else
		snprintf(b, sizeof b, "MAGAZINE_TASK_%d", i - 10);
	return cp_hash(b);
}

int mag_career_index(u32 hash) {
	for (int i = 0; i < MAG_COUNT; i++)  // the static table 0x80341d08 (0x8012bae0 builds it)
		if (mag_thumb_hash(i) == hash)
			return i;
	return 0;
}

bool mag_is_online(u32 hash) {
	for (int k = 13; k <= 16; k++) {
		char b[32];
		snprintf(b, sizeof b, "MAGAZINE_TASK_%d", k);
		if (cp_hash(b) == hash)
			return true;
	}
	return false;
}

bool mag_task_won_not_viewed(const u8* career) {
	for (int i = MAG_FIRST_TASK; i < MAG_COUNT; i++)
		if (career[MAG_CAREER_BASE + i * MAG_SIZE + 1] && !career[MAG_VIEWED + i])
			return true;
	return false;
}

// GetSetupForEvent 0x8013028c: the event setup whose +8 is hash; its +0xc setups (+0x10..), one
// of them (bRandom unless there is just the one).
static const u8* setup_for_event(u32 hash) {
	const u8* es = NULL;
	for (int k = 0; k < s_count[L_EVENTSETUP] && !es; k++) {
		const u8* r = s_list[L_EVENTSETUP] + (u32)k * kWords[L_EVENTSETUP] * 4;
		if (rd32(r + 8) == hash)
			es = r;
	}
	if (!es)
		return NULL;
	const int n = (int)rd32(es + 0xc);
	int pick = 0;
	if (n != 1)
		pick = b_random(n);
	if (pick < 0 || pick >= 16)
		pick = 0;
	return by_ix(L_SETUP, (int)rd32(es + 0x10 + 4 * pick));
}

// GetNewMagazineForEvent 0x8012831c's picks: setup +0x10.. the counts of names, headlines,
// females, backgrounds and cameras; +0x28 / +0x68 / +0xa8 / +0xe8 / +0x128 their indices (16
// each). bRandom only when the count is nonzero. A female index of -1 is none.
static int pick(const u8* setup, int count_off) {
	const int n = (int)rd32(setup + count_off);
	int r = n == 0 ? 0 : b_random(n);
	return r < 0 || r >= 16 ? 0 : r;
}

// FillValuesFromMemoryImagedMagazine 0x801b6320.
static bool generate(u32 hash, u8* mag) {
	const u8* setup = setup_for_event(hash);
	if (!setup)
		return false;
	const u8* name = by_ix(L_NAME, (int)rd32(setup + 0x28 + 4 * pick(setup, 0x10)));
	const u8* head = by_ix(L_HEADLINE, (int)rd32(setup + 0x68 + 4 * pick(setup, 0x14)));
	const int fi = (int)rd32(setup + 0xa8 + 4 * pick(setup, 0x18));
	const u8* fem = fi == -1 ? NULL : by_ix(L_FEMALE, fi);
	const u8* back = by_ix(L_BACKGROUND, (int)rd32(setup + 0xe8 + 4 * pick(setup, 0x1c)));
	const u8* cam = by_ix(L_CAMERA, (int)rd32(setup + 0x128 + 4 * pick(setup, 0x20)));
	if (!name || !head || !back || !cam)
		return false;
	memcpy(mag + 0x358, name + 8, 8);
	wr32(mag + 0x344, rd32(back + 8));
	wr32(mag + 0x34c, rd32(back + 0x10));
	wr32(mag + 0x348, rd32(back + 0xc));
	memcpy(mag + 0x3b0, head + 8, 0x40);  // bStrCpy
	mag[0x3b0 + 0x3f] = 0;
	memcpy(mag + 0x3f0, head + 0x48, 0x40);
	mag[0x3f0 + 0x3f] = 0;
	memcpy(mag + 0x430, head + 0x88, 7 * 4);
	memcpy(mag + 0x44c, head + 0xa4, 3);
	if (fem)
		memcpy(mag + 0x368, fem + 8, 8);
	else
		memset(mag + 0x368, 0, 8);
	memcpy(mag + 0x378, cam + 8, 12 * 4);
	wr32(mag + 0x450, rd32(setup + 0xc));
	return true;
}

// The part 0x74 swap: a level-3 part there is replaced by the first part of car type 0x23 for that
// slot below level 3 in the same group (+0x12), and the slot refilled from the ride.
static void swap_level3_part(u8* slot) {
	char car[32];
	const CarPart* ride[CP_NUM_SLOTS];
	u32 skin, wheel;
	if (!s_globalB || !cp_resolve_config(s_globalB, s_globalBLen, slot, 0, car, ride, &skin, &wheel))
		return;
	const CarPart* p = ride[0x74];
	if (!p || p->level != 3)
		return;
	const u8* ti = cp_car_type_info_at(s_globalB, s_globalBLen, 0x23);
	if (!ti)
		return;
	const u32 ct = rd32(ti + 0xd0);
	for (const CarPart* q = cp_get_part(ct, 0x74, 0, NULL, CP_ANY_LEVEL); q;
	     q = cp_get_part(ct, 0x74, 0, q, CP_ANY_LEVEL))
		if (q->level < 3 && q->group == p->group) {
			ride[0x74] = q;
			cp_fill_config(slot, car, ride);
			mlog("FillACareerMag: %s level 3 -> %s", cp_name(p), cp_name(q));
			return;
		}
}

void mag_fill_from_generated(u8* career, u32 hash, u8* mag) {
	mag[0] = 1;
	if (!mag_is_online(hash)) {
		memcpy(mag + 4, career, 0x338);  // the career car's PresetCarSlot
		swap_level3_part(mag + 4);
	}
	const bool ok = generate(hash, mag);
	mlog("FillACareerMagFromGeneratedMagazine(0x%08lx) -> magazine %d: %s%s%s", (unsigned long)hash,
	     mag_career_index(hash), ok ? "\"" : "no magazine for the event", ok ? (char*)mag + 0x3b0 : "",
	     ok ? "\"" : "");
}

int mag_commit_win(u8* career, const u8* d) {
	int filled = 0;
	const int n = (int)rd32(d + 0x74);
	for (int k = 0; k < n && k < 5; k++)
		if (rd32(d + 0x38 + 12 * k) == 1) {
			const u32 h = rd32(d + 0x3c + 12 * k);
			mag_fill_from_generated(career, h, mag_career_mag(career, mag_career_index(h)));
			filled++;
		}
	if (mag_task_won_not_viewed(career))
		for (int i = MAG_FIRST_TASK; i < MAG_COUNT; i++) {
			u8* m = mag_career_mag(career, i);
			if (!m[0] && m[1] && !career[MAG_VIEWED + i]) {
				mag_fill_from_generated(career, mag_thumb_hash(i), m);
				filled++;
			}
		}
	return filled;
}

// ---- Magazine tasks ------------------------------------------------------------------------------

#define MAG_TASK_DONE 0x88a0  // HasCompletedMagazineTask's array (never set by retail; see the .h)

bool mag_task_done(const u8* career, int task) {
	return career[MAG_TASK_DONE + task] != 0;
}

void mag_trigger_task(u8* career, int task) {
	const int ix = mag_career_index(cp_hash("MAGAZINE_TASK_1")) + task;
	u8* m = mag_career_mag(career, ix);
	const bool was = m[1] != 0;
	m[1] = 1;
	if (task >= 12 && task <= 15)  // FEngHashString("MAGAZINE_TASK_%d", task + 1)
		mag_fill_from_generated(career, mag_thumb_hash(ix), m);
	if (!was)
		mlog("TriggerMagazineTaskEventCompletion(%d): magazine %d won", task, ix);
}

void mag_check_physics(u8* career) {
	// GetUpgradeLevel(career +0x2e0, path) for paths 0..10, 9 and 10 skipped (iVar - 9 <= 1).
	int low = 99;
	for (int p = 0; p < 9; p++)
		if ((int)rd32(career + 0x2e0 + 4 * p) < low)
			low = (int)rd32(career + 0x2e0 + 4 * p);
	mlog("CheckForMagazineTaskCompletion_PhysicsUpgrades: the career car's lowest level %d", low);
	for (int task = 0; task < 3; task++) {
		if (mag_task_done(career, task))
			continue;
		bool all = true;
		for (int p = 0; p < 11 && all; p++)
			if ((unsigned)(p - 9) > 1 && (int)rd32(career + 0x2e0 + 4 * p) < task + 1)
				all = false;
		if (!all)
			return;  // retail stops at the first level not reached (the higher ones need it too)
		mag_trigger_task(career, task);
	}
}

static u8 part_level(const CarPart* const ride[CP_NUM_SLOTS], int slot) {
	return ride[slot] ? ride[slot]->level : 0;
}

void mag_check_visual(u8* career, const CarPart* const ride[CP_NUM_SLOTS], float reputation) {
	u8 b1 = part_level(ride, 1), b2 = part_level(ride, 2), b3 = part_level(ride, 10);
	const u8 b9 = part_level(ride, 0xb), b10 = part_level(ride, 8), b7 = part_level(ride, 0xd);
	const u8 b8 = part_level(ride, 0xe), b11 = part_level(ride, 0x11);
	// The decal size: any of 0x3b..0x42 3, else any of 0x53..0x72 2, else any of 0x43..0x52 1.
	int decal = 0;
	for (int s = 0x3b; s < 0x43; s++)
		if (ride[s])
			decal = 3;
	if (!decal)
		for (int s = 0x53; s < 0x73; s++)
			if (ride[s])
				decal = 2;
	if (!decal)
		for (int s = 0x43; s < 0x53; s++)
			if (ride[s])
				decal = 1;
	u8 b16 = 0;  // the highest level of 0x1f..0x22
	for (int s = 0x1f; s < 0x23; s++)
		if (ride[s] && ride[s]->level > b16)
			b16 = ride[s]->level;
	const u8 b12 = part_level(ride, 7), b14 = part_level(ride, 0x73), b17 = part_level(ride, 0x74);
	const u8 b13 = part_level(ride, 0xf), b15 = part_level(ride, 0x1e);
	if (part_level(ride, 6) == 4)  // a level-4 body kit counts for its bumpers and skirts
		b1 = b2 = b3 = 4;
	mlog("CheckForMagazineTaskCompletion_VisualUpgrades: reputation %.2f; levels %d %d %d %d %d %d, decal "
	     "%d, %d %d %d %d %d %d", (double)reputation, b1, b2, b3, b9, b10, b11, decal, b16, b12, b14, b17,
	     b13, b15);
	if (!mag_task_done(career, 3) && reputation >= 1.0f)
		mag_trigger_task(career, 3);
	if (!mag_task_done(career, 4) && b1 && b2 && b3 && b9 && b10 && b11 && decal && b16 && b14 && b17)
		mag_trigger_task(career, 4);
	if (!mag_task_done(career, 5) && b1 > 1 && b2 > 1 && b3 > 1 && b9 > 1 && b10 > 1 && b11 > 1 &&
	    decal > 1 && b16 > 1 && b12 > 1 && b14 > 1 && b17 > 1 && b13 > 1 && b15 > 1)
		mag_trigger_task(career, 5);
	if (!mag_task_done(career, 6) && b1 > 2 && b2 > 2 && b3 > 2 && b9 > 2 && b7 > 2 && b8 > 2 &&
	    b11 > 2 && (decal > 2 || b10 > 2) && b16 > 2 && b12 > 2 && b14 > 2 && b17 > 2 && b13 > 2 &&
	    b15 > 2)
		mag_trigger_task(career, 6);
	if (!mag_task_done(career, 7) && b10 > 3 && b11 > 3 && b9 > 3 && b16 > 3 && b1 > 2 && b2 > 2 &&
	    b3 > 2 && b7 == 3 && b8 == 3 && b12 == 3 && b14 == 3 && b17 == 3 && b13 == 3 && b15 == 3)
		mag_trigger_task(career, 7);
}

void mag_check_best_time(u8* career, float lapMs, float presetMs, int track) {
	mlog("CheckForMagazineTaskCompletion_BeatingPresetBestTimes: track %d, best lap %.0f ms, preset %.0f ms",
	     track, (double)lapMs, (double)presetMs);
	if (!(lapMs < presetMs))
		return;
	if (track >= 0x4b1)
		mag_trigger_task(career, 8);
	else if (track >= 0x44d)
		mag_trigger_task(career, 0xb);
	else if (track > 1000)
		mag_trigger_task(career, 9);
}

void mag_check_drift(u8* career, int track, int bestLapScore, int preset, int laps) {
	mlog("CheckForMagazineTaskCompletion_BeatingPresetDriftScore: track %d, best lap %d points, %d laps, "
	     "preset %d", track, bestLapScore, laps, preset);
	if (laps > 0 && preset / 4 < bestLapScore / laps && track > 0x514)
		mag_trigger_task(career, 10);
}
