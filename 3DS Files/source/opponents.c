/* NFSUG-3DS opponents.c -- new for UG1 (TASKS.md #62): a Quick Race's AI opponents; see
 * opponents.h. Everything is cited from GC Speed.elf.
 *
 * RideInfo::SyncPartsToPhysicsForAI 0x801893a8 is ported below (the visual upgrades, vinyls and
 * paints that follow each opponent's upgrade levels); its paint and vinyl lists are the ones
 * LoaderCarInfo 0x80187160 builds, rebuilt here once from the car part pack.
 *
 * RideInfo::ComputeMiscStats 0x8018c0bc (the end of MatchPerformance, RideInfo +0x430..+0x440)
 * is racescene.c's, at the car's load (ri_misc_stats): the results' fallback 0-60 and quarter mile.
 * Left out:
 *  - The debug overrides retail reads first (PickRandomCarsOfSomeSort's car types at r13 - 0x6bb4
 *    .. - 0x6ba8, MatchCarPerformance's target measures at r13 - 0x6ba4 .. - 0x6b98, the Nissan
 *    mode at r13 - 0x6b38 / - 0x6b34): all off (-1 / 0) in a retail build, so their paths are left
 *    out.
 */
#include "opponents.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "brandom.h"
#include "dbglog.h"
#include <stdarg.h>

static void ulog(const char* fmt, ...) {
	char b[200];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	dbglog_line("", b);
}

// QuickRaceCharacterNames 0x802bbd1c (48 pointers).
static const char* const k_names[48] = {
	"Wart",  "Rosie",   "Al",      "Carl",    "Nesto",  "Bopper", "Lazio",   "Ricco",
	"B-dog", "Brett",   "Jarrus",  "Sparks",  "Will",   "Carla",  "Scott",   "Stewart",
	"Lebron", "Deshawn", "Britton", "Brad",   "Vince",  "Amy",    "Matt",    "Bryce",
	"Stefan", "Priss",  "Daryl",   "Stan",    "Mutt",   "Spin",   "Hector",  "Kaz",
	"Ishii", "Fish",    "Terry",   "Jackie",  "Jet",    "Jared",  "Paul",    "Mack-D",
	"Nutz",  "Brian",   "Takashi", "Lola",    "Kirby",  "Wu",     "Slik",    "Vlad",
};

// RandomlyChooseableCarConfigs 0x802bbddc (20 CarTypes).
static const int k_chooseable[20] = {1, 3, 6, 9, 7, 10, 11, 12, 13, 14, 4, 15, 16, 8, 5, 0, 17, 2, 18, 19};

// UpgradePermutations 0x802c4f38, PerformanceUpgrades 0x802c4f18, HandlingUpgrades 0x802c4f28
// (ePhysicsUpgradePath indices into PhysicsUpgradeSpecification's UpgradeLevel[]).
static const int k_permutations[15] = {1, 2, 4, 8, 3, 5, 6, 9, 10, 12, 7, 11, 13, 14, 15};
static const int k_perfUpgrades[4] = {2, 5, 0, 3};
static const int k_handlingUpgrades[4] = {1, 6, 7, 8};

#define CHUNK_DIFFICULTY 0x34B00u // LoaderDifficultyInfo 0x80067614 -> TheDifficultyInfo 0x8030740c

static const u8* find_chunk(const u8* d, u32 a, u32 b, u32 want, u32* size);

const u8* qr_difficulty_info(const u8* globalB, u32 globalBLen) {
	u32 dsz = 0;
	const u8* d = globalB ? find_chunk(globalB, 0, globalBLen, CHUNK_DIFFICULTY, &dsz) : NULL;
	return d && dsz >= 0x824 ? d : NULL;
}

static u32 rd32(const u8* p) {
	u32 v;
	memcpy(&v, p, 4);
	return v;
}

static const u8* find_chunk(const u8* d, u32 a, u32 b, u32 want, u32* size) {
	while (a + 8 <= b) {
		const u32 id = rd32(d + a), sz = rd32(d + a + 4);
		if (a + 8 + sz > b)
			return NULL;
		if (id == want) {
			*size = sz;
			return d + a + 8;
		}
		if (id & 0x80000000u) {
			const u8* p = find_chunk(d, a + 8, a + 8 + sz, want, size);
			if (p)
				return p;
		}
		a += 8 + sz;
	}
	return NULL;
}

// GetFourRandomCharacterNames 0x800c1980: four names, none twice (100 tries each; a slot that
// finds none keeps the table's address, which retail then prints -- the port keeps the first name).
static void four_random_names(const char* out[4]) {
	int used[48];
	memset(used, 0, sizeof used); // the 0xc0-byte array it news
	for (int i = 0; i < 4; i++) {
		out[i] = k_names[0];
		for (int t = 0; t < 100; t++) {
			const int k = b_random(0x30);
			if (!used[k]) {
				used[k] = 1;
				out[i] = k_names[k];
				break;
			}
		}
	}
}

typedef struct {
	const u8* cti;
	s32 spec[RI_SPEC_SIZE / 4];
	float perf;
	s8 cls;
} Ride;

// RideInfo::RebuildPhysicsInfo(false) 0x8018a974 then GetPerformanceMeasure(false) 0x8018a8b8.
static void rebuild(Ride* r) {
	r->perf = ri_rebuild_physics(r->cti, (u8*)r->spec, &r->cls);
}

// RideInfo::MatchPerformance(RideInfo* target, int upgradeLevel, int carClass, bool handling,
// float tolerance) 0x8018ae9c.
// `target` NULL is MatchPerformance(float measure, int upgradeLevel, bool handling, float tolerance)
// 0x8018b1c0: the measure `t` and no spec copy (its upgrade levels walk from the ride's own).
static void match_performance_to(Ride* r, const Ride* target, float t, u32 level, u32 carClass, bool handling,
                                 float tol) {
	while (tol < fabsf(t - r->perf)) {
		if (target)
			memcpy(r->spec, target->spec, sizeof r->spec); // the 0x58-byte copy of +0x08
		rebuild(r);
		if (fabsf(t - r->perf) <= tol)
			break;
		for (int i = 0; i < 15 && tol < fabsf(t - r->perf); i++) {
			for (int b = 0; b < 4 && tol < fabsf(t - r->perf); b++) {
				if (!(k_permutations[i] & (1 << b)))
					continue;
				s32* v = &r->spec[k_perfUpgrades[b]];
				if (t <= r->perf)
					*v = *v - 1 > 0 ? *v - 1 : 0;
				else
					*v = *v + 1 < 3 ? *v + 1 : 3;
				rebuild(r);
			}
			if (handling) {
				float sum = 0.0f; // 0x80285e80
				for (int k = 0; k < 4; k++)
					sum = (float)r->spec[k_perfUpgrades[k]] * 0.25f + sum; // 0x80285e90
				int h = (int)(sum + 0.5f); // 0x80285e94
				if (h < 0)
					h = 0;
				if (h > 3)
					h = 3;
				for (int k = 0; k < 4; k++)
					r->spec[k_handlingUpgrades[k]] = h;
				r->spec[4] = level < 4 ? (s32)level : h; // RideInfo +0x18
				rebuild(r);
			}
		}
		if (fabsf(t - r->perf) <= tol)
			break;
		tol += tol;
	}
	// ComputeMiscStats 0x8018c0bc: racescene.c's (see the top).
	if (carClass < 4)
		r->cls = (s8)carClass; // +0x424
}

static void match_performance(Ride* r, const Ride* target, u32 level, u32 carClass, bool handling, float tol) {
	match_performance_to(r, target, target->perf, level, carClass, handling, tol);
}

// PickRandomCarsOfSomeSort 0x800c1cfc (no debug override, no Nissan mode): the car type.
static int pick_car_type(const u8* globalB, u32 len, bool allowSameAsPlayer, int playerType, float playerPerf) {
	const int* slot[20];
	memset(slot, 0, sizeof slot); // bMemSet(local_88, 0, 0x50)
	for (int i = 0; i < 20; i++) {
		int k = b_random(0x14);
		while (slot[k]) {
			k += b_random(100) > 0x32 ? 1 : -1;
			if (k >= 0x14)
				k = 0;
			else if (k < 0)
				k = 0x13;
		}
		slot[k] = &k_chooseable[i];
	}
	float margin = 7.5f; // DAT_80275a3c
	for (int pass = 0; pass < 32; pass++) {
		margin = margin + margin;
		for (int k = 0; k < 20; k++) {
			const int type = *slot[k];
			if (!allowSameAsPlayer && type == playerType)
				continue;
			Ride r;
			memset(&r, 0, sizeof r); // Init(type, 1, 0, 0): the spec zeroed
			r.cti = cp_car_type_info_at(globalB, len, type);
			if (!r.cti)
				continue;
			rebuild(&r);
			if (r.perf <= playerPerf + margin)
				return type;
		}
	}
	return -1; // PORT: retail loops until one fits (it always does: the margin doubles)
}

static int decide_ai_skill(const float* tbl, int strength) {
	// DecideAISkillLevel 0x800c26f8: bRandom(1.0f) (0x80275af4) against TheDifficultyInfo +0x788's
	// cumulative distribution for the strength (ten floats a strength).
	const float r = b_random_float(1.0f);
	if (!tbl)
		return 0;
	const float* p = tbl + strength * 10;
	if (!(p[0] < r))
		return 0;
	for (int i = 1; i <= 9; i++)
		if (!(p[i] < r))
			return i;
	return 0; // -1 -> 0
}

// ---- RideInfo::SyncPartsToPhysicsForAI 0x801893a8 ----------------------------------------------

// RandomPartUpgrades 0x802c4d20 (21 records of 0x18 bytes): the slot, +0x04 its level (filled in
// at run time), then for each level 0..3 the percent chances of 0, 1, 2 and 3 upgrades.
static const struct {
	int slot;
	s8 pct[4][4];
} k_randomPartUpgrades[21] = {
	{0x01, {{60, 40, 0, 0}, {20, 70, 10, 0}, {0, 20, 70, 10}, {0, 0, 20, 80}}},
	{0x02, {{60, 40, 0, 0}, {20, 70, 10, 0}, {0, 20, 70, 10}, {0, 0, 20, 80}}},
	{0x0a, {{60, 40, 0, 0}, {20, 70, 10, 0}, {0, 20, 70, 10}, {0, 0, 20, 80}}},
	{0x08, {{60, 40, 0, 0}, {20, 70, 10, 0}, {0, 20, 70, 10}, {0, 0, 20, 80}}},
	{0x07, {{60, 40, 0, 0}, {20, 70, 10, 0}, {0, 20, 70, 10}, {0, 0, 20, 80}}},
	{0x0b, {{60, 40, 0, 0}, {20, 70, 10, 0}, {0, 20, 70, 10}, {0, 0, 20, 80}}},
	{0x06, {{100, 0, 0, 0}, {100, 0, 0, 0}, {100, 0, 0, 0}, {60, 0, 0, 40}}},
	{0x0f, {{60, 40, 0, 0}, {20, 70, 10, 0}, {0, 20, 70, 10}, {0, 0, 20, 80}}},
	{0x11, {{60, 40, 0, 0}, {20, 70, 10, 0}, {0, 20, 70, 10}, {0, 0, 20, 80}}},
	{0x73, {{50, 50, 0, 0}, {20, 70, 10, 0}, {0, 20, 70, 10}, {0, 0, 20, 80}}},
	{0x0e, {{50, 50, 0, 0}, {20, 70, 10, 0}, {0, 20, 70, 10}, {0, 0, 20, 80}}},
	{0x0d, {{50, 50, 0, 0}, {20, 70, 10, 0}, {0, 20, 70, 10}, {0, 0, 20, 80}}},
	{0x74, {{90, 10, 0, 0}, {70, 20, 10, 0}, {40, 30, 20, 10}, {10, 20, 30, 40}}},
	{0x1f, {{80, 20, 0, 0}, {60, 30, 10, 0}, {50, 30, 10, 10}, {40, 20, 20, 20}}},
	{0x20, {{70, 30, 0, 0}, {20, 70, 10, 0}, {20, 30, 40, 10}, {10, 20, 20, 50}}},
	{0x21, {{70, 30, 0, 0}, {20, 70, 10, 0}, {20, 30, 40, 10}, {10, 20, 20, 50}}},
	{0x22, {{90, 10, 0, 0}, {70, 20, 10, 0}, {50, 30, 20, 10}, {40, 10, 20, 30}}},
	{0x43, {{70, 30, 0, 0}, {40, 50, 10, 0}, {20, 40, 30, 10}, {10, 30, 30, 30}}},
	{0x4b, {{70, 30, 0, 0}, {40, 50, 10, 0}, {20, 40, 30, 10}, {10, 30, 30, 30}}},
	{0x1e, {{70, 30, 0, 0}, {50, 50, 0, 0}, {40, 40, 20, 0}, {30, 30, 40, 0}}},
	{0x29, {{70, 30, 0, 0}, {50, 50, 0, 0}, {40, 40, 20, 0}, {30, 30, 40, 0}}},
};

// The part lists LoaderCarInfo 0x80187160 builds as each part loads (CarPartDB +0x14..+0x120):
// {the first part, the count} for each level group (part level - 1, clamped 0..2) of the base
// paints (slot 0x1e) of seven paint types (+0x0c), of each vinyl type (slot 0x1f,
// ConvertVinylGroupNumberToVinylType of +0x12) and of all vinyls.
typedef struct {
	const CarPart* first;
	int count;
} PartList;
enum { PL_DABC, PL_DAD4, PL_DAEC, PL_DB04, PL_DB1C, PL_DB34, PL_DB4C, PL_PAINTS };
static const u32 k_paintTypes[PL_PAINTS] = {
	0x2daab07u, 0x3437a52u, 0x3797533u, 0x3e871f1u, 0xda27u, 0xd6640dffu, 0x66350f0u,
};
static PartList s_paint[PL_PAINTS][3];  // 0x8034dabc, dad4, daec, db04, db1c, db34, db4c
static PartList s_vinylAll[3];          // 0x8034db64
static PartList s_vinyl[4][3];          // type 0 0x8034dbac, 1 0x8034db94, 2 0x8034db7c, 3 0x8034dbc4
static bool s_listsBuilt;

#define CAR_PAINTS     0x9287u // the base paints' car type hash
#define CAR_VINYLS     0x15269aefu
#define CAR_BRAKES     0x52eb02f7u
#define CAR_RIMS       0x83347c07u
#define CAR_RIM_BRANDS 0xa6e1b733u
#define ATTR_VINYL_LIMIT 0x564b8cb6u

// ConvertVinylGroupNumberToVinylType 0x80184f08.
static int vinyl_type(int g) {
	switch (g) {
	case 1: case 3: case 6: case 8: case 10: case 13: return 1;
	case 15: return 4;
	case 16: case 18: return 3;
	case 17: return 2;
	default: return 0;
	}
}

static void list_add(PartList* l, const CarPart* p) {
	if (!l->first)
		l->first = p;
	l->count++;
}

static void build_lists(void) {
	if (s_listsBuilt)
		return;
	s_listsBuilt = true;
	for (const CarPart* p = cp_get_part(0, CP_ANY_SLOT, 0, NULL, CP_ANY_LEVEL); p;
	     p = cp_get_part(0, CP_ANY_SLOT, 0, p, CP_ANY_LEVEL)) {
		int lv = (int)p->level - 1;
		lv = lv < 0 ? 0 : lv > 2 ? 2 : lv;
		if (p->slot == 0x1e) {
			for (int t = 0; t < PL_PAINTS; t++)
				if (p->x0c == k_paintTypes[t])
					list_add(&s_paint[t][lv], p);
		} else if (p->slot == 0x1f) {
			const int vt = vinyl_type(p->group);
			if (vt <= 3)
				list_add(&s_vinyl[vt][lv], p);
			list_add(&s_vinylAll[lv], p);
		}
	}
}

// GetNumCarParts 0x80188944 and GetRandomPart 0x801886f0.
static int num_parts(u32 car, int slot, u32 level) {
	int n = 0;
	for (const CarPart* p = cp_get_part(car, slot, 0, NULL, level); p; p = cp_get_part(car, slot, 0, p, level))
		n++;
	return n;
}

static const CarPart* random_part(u32 car, int slot, u32 level) {
	const int n = num_parts(car, slot, level);
	if (n == 0)
		return NULL;
	int k = b_random(n);
	const CarPart* p = cp_get_part(car, slot, 0, NULL, level);
	for (; k > 0; k--)
		p = cp_get_part(car, slot, 0, p, level);
	return p;
}

// bRandom(count) steps from a list's first part along the base paints (car 0x9287, slot 0x1e).
static const CarPart* random_paint(const PartList* l) {
	const CarPart* p = l->first;
	for (int k = b_random(l->count); p && k != 0; k--)
		p = cp_get_part(CAR_PAINTS, 0x1e, 0, p, CP_ANY_LEVEL);
	return p;
}

static u32 part_level(const CarPart* p) {
	return p ? p->level : 0;
}

static void sync_parts_to_physics_for_ai(const u8* cti, const s32 spec[RI_SPEC_SIZE / 4],
                                         const CarPart* parts[CP_NUM_SLOTS]) {
	build_lists();
	char base[0x21];
	memcpy(base, cti + 0x20, 0x20);
	base[0x20] = 0;
	const u32 carHash = cp_hash(base);
	ri_set_upgrade_part(carHash, parts, 0xc, (u32)spec[2]);
	ri_set_upgrade_part(carHash, parts, 0x10, (u32)spec[8]);
	int sum = 0;
	for (int i = 0; i < 11; i++)
		sum += spec[i];
	const int lvl = (int)((float)sum / 11.0f + 0.5f); // 0x80285d38 / 0x80285d3c
	int grp = lvl - 1 > 0 ? lvl - 1 : 0;
	if (grp > 2)
		grp = 2;
	// RandomPartUpgrades +0x04: each record's level -- the upgrade path's for the performance
	// parts (slots 1, 2, 7, 8, 0xa: path 10; 0xb: 9; 0xf: 2; 0x11: 7), else the average.
	int rowLevel[21];
	for (int i = 0; i < 21; i++) {
		const int slot = k_randomPartUpgrades[i].slot;
		int src = -1;
		if (slot == 1 || slot == 2 || slot == 7 || slot == 8 || slot == 10)
			src = 10;
		else if (slot == 0xb)
			src = 9;
		else if (slot == 0xf)
			src = 2;
		else if (slot == 0x11)
			src = 7;
		rowLevel[i] = src >= 0 ? spec[src] : lvl;
	}
	int vinylSlot[4] = {0, 0, 0, 0};
	bool rims = false;
	int paintType = 0, spinnerLevel = 0; // iVar19, local_68
	for (int i = 0; i < 21; i++) {
		const s8* pct = k_randomPartUpgrades[i].pct[rowLevel[i] & 3];
		const int r = b_random(100);
		int n = 0, cum = pct[0];
		if (cum < r) {
			for (int t = 0; t < 3; t++) {
				n++;
				cum += pct[n];
				if (r <= cum)
					break;
			}
		}
		if (n <= 0)
			continue;
		const int slot = k_randomPartUpgrades[i].slot;
		bool set = true;
		u32 car = carHash;
		int fromSlot = slot;
		int level = n;
		if (slot == 6) { // the body kit: level 4, only on a 3
			set = n > 2;
			level = 4;
		} else if (slot == 0xd || slot == 0xe) {
			level = 3;
		} else if (slot == 0x11) { // the rims: chosen below
			rims = true;
			set = false;
		} else if (slot == 0xf) {
			car = 0xa5b28001u;
		} else if (slot == 0x1e) { // the paint type
			paintType = n;
			set = false;
		} else if (slot >= 0x1f && slot <= 0x22) { // the vinyl layers: chosen below
			vinylSlot[slot - 0x1f] = 1;
			set = false;
		} else if (slot == 0x29) {
			spinnerLevel = n;
			set = false;
		} else if (slot == 0x43 || slot == 0x4b) { // a base paint of slot 0x3a, any level
			level = -1;
			car = CAR_PAINTS;
			fromSlot = 0x3a;
		} else if (slot == 0x73) {
			car = 0x7c1a7208u;
		} else if (slot == 0x74) {
			car = 0x19dd0fu;
		}
		if (set) {
			const CarPart* p = random_part(car, fromSlot, (u32)level);
			if (p)
				parts[slot] = p; // SetPart
		}
	}
	parts[0x12] = cp_get_part(CP_CAR_PLATES, CP_ANY_SLOT, 0, NULL, CP_ANY_LEVEL);
	for (const CarPart* p = cp_get_part(CAR_BRAKES, 0x10, 0, NULL, CP_ANY_LEVEL); p;
	     p = cp_get_part(CAR_BRAKES, 0x10, 0, p, CP_ANY_LEVEL))
		if (p->level == (u32)spec[8]) {
			parts[0x10] = p;
			break;
		}
	if (rims) {
		const CarPart* brand = random_part(CAR_RIM_BRANDS, 0x76, CP_ANY_LEVEL);
		if (brand) {
			// CarTypeInfo +0xdc the rim width, +0xdd..+0xde the rim sizes it takes.
			const s8 w = (s8)cti[0xdc], lo = (s8)cti[0xdd], hi = (s8)cti[0xde];
			const int k = b_random((int)hi - (int)lo);
			const CarPart* style[9];
			for (int j = 1; j <= 9; j++) {
				char b[64];
				snprintf(b, sizeof b, "_STYLE%02d_%2d_%2d", j, lo + k, (int)w);
				style[j - 1] = cp_get_part(CAR_RIMS, 0x11, cp_hash_seeded(b, brand->hash), NULL, CP_ANY_LEVEL);
			}
			int m = b_random(8) + 1, idx = 0;
			while (m != 0) {
				m--;
				int t = 9;
				do {
					idx = (idx + 1) % 9;
					if (--t == 0)
						break;
				} while (!style[idx]);
			}
			if (style[idx])
				parts[0x11] = style[idx];
		}
	}
	for (int v = 0; v < 4; v++) {
		if (!vinylSlot[v])
			continue;
		const CarPart* p = NULL;
		int count = 0, type = 0;
		if (v == 0) { // the car's own body vinyl, _BODY_1.._5
			const int k = b_random(5);
			char b[24];
			snprintf(b, sizeof b, "_BODY_%d", k + 1);
			p = cp_get_part(CAR_VINYLS, 0x1f, cp_hash_seeded(b, carHash), NULL, CP_ANY_LEVEL);
			type = 2;
		} else if (v == 1) {
			p = s_vinyl[0][grp].first;
			count = s_vinyl[0][grp].count;
		} else if (v == 2) {
			if (parts[8] && parts[8]->level == 0) {
				p = s_vinyl[1][grp].first;
				count = s_vinyl[1][grp].count;
				type = 1;
			}
		} else {
			p = s_vinyl[3][0].first;
			count = s_vinyl[3][0].count;
			type = 3;
		}
		int k = count ? b_random(count) : 0;
		if (!p)
			continue;
		const u32 lv = p->level;
		while (k != 0 && p) {
			p = cp_get_part(CAR_VINYLS, 0x1f, 0, p, lv);
			if (p && vinyl_type(p->group) == type)
				k--;
		}
		if (p && (s32)cp_attr(p, ATTR_VINYL_LIMIT, 0) < 0x11) // GetAppliedAttributeIParam
			parts[0x1f + v] = p;
	}
	// The base paint, of the paint type the 0x1e record drew (SetPart even when the list is
	// empty, as retail).
	const PartList* pl;
	if (paintType == 1)
		pl = &s_paint[PL_DAD4][grp < 1 ? 1 : grp];
	else if (paintType == 2)
		pl = &s_paint[PL_DAEC][2];
	else
		pl = &s_paint[PL_DABC][grp];
	parts[0x1e] = random_paint(pl);
	// The vinyl colours (0x2a..0x39, paint type 0x3e871f1: VINYL_L*_COLOR*), a draw each.
	if (s_paint[PL_DB04][grp].first && s_paint[PL_DB04][grp].count)
		for (int slot = 0x2a; slot < 0x3a; slot++)
			parts[slot] = random_paint(&s_paint[PL_DB04][grp]);
	if (part_level(parts[0xb]))
		parts[0x26] = random_paint(&s_paint[PL_DABC][grp]);
	if (part_level(parts[0xf]))
		parts[0x28] = random_paint(&s_paint[PL_DB4C][grp]);
	if (part_level(parts[0x10]))
		parts[0x27] = random_paint(&s_paint[PL_DB34][grp]);
	if (spinnerLevel && part_level(parts[0x11])) {
		int g = spinnerLevel - 1 > 0 ? spinnerLevel - 1 : 0;
		if (g > 2)
			g = 2;
		parts[0x29] = random_paint(&s_paint[PL_DB1C][g]);
	}
}

int qr_add_ai_opponents(const u8* globalB, u32 globalBLen, int count, int aiSkill, const u8* playerCti,
                        const u8 playerSpec[RI_SPEC_SIZE], const CarPart* const playerParts[CP_NUM_SLOTS],
                        QrOpponent out[OPP_MAX]) {
	if (count > OPP_MAX)
		count = OPP_MAX; // PORT: retail's names array holds four
	if (count <= 0 || !playerCti)
		return 0;
	u32 dsz = 0;
	const u8* diff = find_chunk(globalB, 0, globalBLen, CHUNK_DIFFICULTY, &dsz);
	static float s_skill[30];
	const float* skillTbl = NULL;
	if (diff && dsz >= 0x788 + sizeof s_skill) {
		memcpy(s_skill, diff + 0x788, sizeof s_skill);
		skillTbl = s_skill;
	}
	if (aiSkill < 0 || aiSkill > 2)
		aiSkill = 0;

	// The player's RideInfo (DriverInfo 0 +0x08), measured.
	Ride player;
	memset(&player, 0, sizeof player);
	player.cti = playerCti;
	memcpy(player.spec, playerSpec, sizeof player.spec);
	rebuild(&player);
	int playerType;
	memcpy(&playerType, playerCti + 0xc50, 4);
	const CarPart* playerPaint = playerParts ? playerParts[0x1e] : NULL;

	const char* names[4];
	four_random_names(names);
	Ride rides[OPP_MAX];
	int n = 0;
	bool matched = false; // uVar11: an earlier pick was the player's car type
	for (int i = 0; i < count; i++) {
		QrOpponent* o = &out[n];
		memset(o, 0, sizeof *o);
		// PickRandomCarsOfSomeSort(ride, 100 + i, i + 2, !matched, player).
		const int type = pick_car_type(globalB, globalBLen, !matched, playerType, player.perf);
		const u8* cti = type >= 0 ? cp_car_type_info_at(globalB, globalBLen, type) : NULL;
		if (!cti || !ri_stock_parts(globalB, globalBLen, type, o->parts))
			return n;
		char b[32];
		snprintf(b, sizeof b, "DUMMY_SKIN%d", i + 2);
		o->skinHash = cp_hash(b);
		snprintf(b, sizeof b, "DUMMY_WHEEL%d", i + 2);
		o->wheelHash = cp_hash(b);
		// A random paint of any car (GetNumCarParts(0x23, 0x1e, 0, -1)) other than the player's.
		int nPaints = 0;
		for (const CarPart* p = cp_get_part(0, 0x1e, 0, NULL, CP_ANY_LEVEL); p;
		     p = cp_get_part(0, 0x1e, 0, p, CP_ANY_LEVEL))
			nPaints++;
		const CarPart* paint = NULL;
		while (nPaints > 0 && !paint) {
			int k = b_random(nPaints);
			const CarPart* p = cp_get_part(0, 0x1e, 0, NULL, CP_ANY_LEVEL);
			for (; k > 0 && p; k--)
				p = cp_get_part(0, 0x1e, 0, p, CP_ANY_LEVEL);
			if (p != playerPaint)
				paint = p;
		}
		if (paint)
			o->parts[0x1e] = paint; // SetPart(0x1e)
		matched = matched || type == playerType;
		o->skill = decide_ai_skill(skillTbl, aiSkill);
		o->number = 100 + i;
		o->start = i + 1;
		o->name = names[i];
		o->carType = type;
		o->cti = cti;
		memcpy(o->car, cti, 31);
		o->car[31] = 0;
		memset(&rides[n], 0, sizeof rides[n]);
		rides[n].cti = cti;
		rebuild(&rides[n]);
		n++;
	}
	// MatchCarPerformance 0x800c251c: one human, so the player's ride is the one matched; each
	// opponent against it, tolerance 5 (0x80275af0), its UpgradeLevel[4] and car class.
	for (int i = 0; i < n; i++) {
		match_performance(&rides[i], &player, (u32)player.spec[4], (u32)(s32)player.cls, true, 5.0f);
		sync_parts_to_physics_for_ai(rides[i].cti, rides[i].spec, out[i].parts);
		memcpy(out[i].spec, rides[i].spec, RI_SPEC_SIZE);
		out[i].perf = rides[i].perf;
		out[i].carClass = rides[i].cls;
	}
	return n;
}

// ---- RaceStarter::AddTrafficCars 0x800c1ad0 ---------------------------------------------------

#define CTI_COUNT 0x23 // CarTypeInfoIterator: the 35 CarTypeInfos (r13 - 0x6910)

static bool traffic_candidate(const u8* cti, int usage) {
	// GenerateRandomCarType's filter: +0xc54 the usage, +0x40 set, GetNumAvailableSkins 0x80188dd4
	// (1 for a usage-1 car, else +0xd9) at least 1.
	if (!cti || (int)rd32(cti + 0xc54) != usage || cti[0x40] == 0)
		return false;
	const int skins = rd32(cti + 0xc54) == 1 ? 1 : (s8)cti[0xd9];
	return skins >= 1;
}

static float traffic_weight(const u8* cti) {
	// +0xc60 [GetLocationIndex 0x80033ad8]: 0 for every UG1 track (TheRaceParameters +0x00 > 999).
	float w;
	memcpy(&w, cti + 0xc60, 4);
	return w;
}

// GenerateRandomCarType(usage, -1) 0x80188b8c.
static int generate_random_car_type(const u8* globalB, u32 len, int usage) {
	float total = 0.0f; // 0x80285cd4
	for (int t = 0; t < CTI_COUNT; t++) {
		const u8* cti = cp_car_type_info_at(globalB, len, t);
		if (traffic_candidate(cti, usage))
			total += traffic_weight(cti);
	}
	if (fabsf(total - 0.0f) <= 0.001f) // 0x80285cd8
		return -1;
	float r = b_random_float(total);
	for (int t = 0; t < CTI_COUNT; t++) {
		const u8* cti = cp_car_type_info_at(globalB, len, t);
		if (!traffic_candidate(cti, usage))
			continue;
		r -= traffic_weight(cti);
		if (!(0.0f < r))
			return (int)rd32(cti + 0xc50);
	}
	return -1;
}

int qr_add_traffic_cars(const u8* globalB, u32 globalBLen, const u8* trackInfo, int direction, int traffic,
                        const int* takenTypes, int numTaken, QrTraffic out[TRAFFIC_MAX]) {
	if (traffic == 0 || !trackInfo)
		return 0;
	// TheRaceParameters +0x6c set skips it all; Setup* leave it 0 for a quick race.
	int count = (s8)trackInfo[0xc0 + direction + traffic * 2];
	if (count > TRAFFIC_MAX)
		count = TRAFFIC_MAX; // PORT
	int taken[16];
	int nTaken = 0;
	for (int i = 0; i < numTaken && nTaken < 16; i++)
		taken[nTaken++] = takenTypes[i];
	int n = 0;
	for (int i = 0; i < count; i++) {
		int type = -1;
		for (int tries = 0; tries < 100; tries++) {
			type = generate_random_car_type(globalB, globalBLen, 2);
			if (type == -1)
				break;
			bool any = false; // AreThereAnyCarsOfType
			for (int k = 0; k < nTaken; k++)
				any = any || taken[k] == type;
			if (!any)
				break;
		}
		const u8* cti = cp_car_type_info_at(globalB, globalBLen, type);
		if (!cti)
			break; // PORT: retail would Init a RideInfo of car type -1
		QrTraffic* t = &out[n];
		memset(t, 0, sizeof *t);
		// GetRandomSkin 0x80188d6c: a usage-1 car's first skin (not traffic), else +0xc80 [bRandom(+0xd9)].
		const int nSkins = (s8)cti[0xd9];
		t->skin = nSkins ? (s8)cti[0xc80 + b_random(nSkins)] : 0;
		if (!ri_stock_parts(globalB, globalBLen, type, t->parts))
			break;
		// SetRandomPaint 0x80189fd0: car type 0x23's (hash 0: any car) first slot-0x1e part; no vinyls.
		t->parts[0x1e] = cp_get_part(0, 0x1e, 0, NULL, CP_ANY_LEVEL);
		for (int s = 0x1f; s < 0x23; s++)
			t->parts[s] = NULL;
		t->number = 50 + i;
		t->carType = type;
		t->cti = cti;
		memcpy(t->car, cti, 31);
		t->car[31] = 0;
		if (nTaken < 16)
			taken[nTaken++] = type;
		n++;
	}
	return n;
}

// ---- AddAIOpponentCars 0x800c20c4, the career branch (FERaceEvent set, DAT_802f5728) -----------

static s16 rd16s(const u8* p) {
	return (s16)(p[0] | p[1] << 8);
}

int career_add_ai_opponents(const u8* globalB, u32 globalBLen, const u8* frontB, u32 frontBLen, const u8* desc,
                            int diff, const u8* playerCti, const u8 playerSpec[RI_SPEC_SIZE],
                            const CarPart* const playerParts[CP_NUM_SLOTS], QrOpponent out[OPP_MAX]) {
	static char s_names[OPP_MAX][9];
	if (!desc || !playerCti)
		return 0;
	int count = (int)rd32(desc + 0x128);  // GC +0x11c (FERaceEvent +0x59b8)
	if (count > 3)
		count = 3;  // the desc holds three OpponentDescs
	if (diff < 0 || diff > 2)
		diff = 0;
	Ride player;
	memset(&player, 0, sizeof player);
	player.cti = playerCti;
	memcpy(player.spec, playerSpec, sizeof player.spec);
	rebuild(&player);
	int playerType;
	memcpy(&playerType, playerCti + 0xc50, 4);
	const CarPart* playerPaint = playerParts ? playerParts[0x1e] : NULL;
	int n = 0;
	bool matched = false;
	for (int i = 0; i < count; i++) {
		const u8* od = desc + 0xd4 + i * 0x1c;  // OpponentDesc (PC 0x1c bytes, GC 0x18)
		QrOpponent* o = &out[n];
		memset(o, 0, sizeof *o);
		// BuildRideFromOpponentDesc 0x800c1f9c: the preset (+0x0c) when set, else
		// PickRandomCarsOfSomeSort.
		const u32 preset = rd32(od + 0xc);
		const u8* cti = NULL;
		int type = -1;
		if (preset && cp_resolve_preset_hash(frontB, frontBLen, preset, o->car, o->parts)) {
			cti = cp_car_type_info(globalB, globalBLen, cp_hash(o->car));
			if (cti)
				memcpy(&type, cti + 0xc50, 4);
		} else if (preset)
			ulog("AddAIOpponentCars: opponent %d's preset 0x%08lx is not in FRONTB -- a random car", i,
			     (unsigned long)preset);
		if (!cti) {
			type = pick_car_type(globalB, globalBLen, !matched, playerType, player.perf);
			cti = type >= 0 ? cp_car_type_info_at(globalB, globalBLen, type) : NULL;
			if (!cti || !ri_stock_parts(globalB, globalBLen, type, o->parts))
				return n;
			int nPaints = 0;
			for (const CarPart* p = cp_get_part(0, 0x1e, 0, NULL, CP_ANY_LEVEL); p;
			     p = cp_get_part(0, 0x1e, 0, p, CP_ANY_LEVEL))
				nPaints++;
			const CarPart* paint = NULL;
			while (nPaints > 0 && !paint) {
				int k = b_random(nPaints);
				const CarPart* p = cp_get_part(0, 0x1e, 0, NULL, CP_ANY_LEVEL);
				for (; k > 0 && p; k--)
					p = cp_get_part(0, 0x1e, 0, p, CP_ANY_LEVEL);
				if (p != playerPaint)
					paint = p;
			}
			if (paint)
				o->parts[0x1e] = paint;
			memcpy(o->car, cti, 31);
			o->car[31] = 0;
		}
		matched = matched || type == playerType;
		char b[32];
		snprintf(b, sizeof b, "DUMMY_SKIN%d", i + 2);
		o->skinHash = cp_hash(b);
		snprintf(b, sizeof b, "DUMMY_WHEEL%d", i + 2);
		o->wheelHash = cp_hash(b);
		// The skill: +0x10 [difficulty] (GC +0x0c), above 9 (unsigned) none.
		const s16 sk = rd16s(od + 0x10 + diff * 2);
		o->skill = (u16)sk > 9 ? -1 : sk;
		Ride ride;
		memset(&ride, 0, sizeof ride);
		ride.cti = cti;
		rebuild(&ride);
		const s16 perf = rd16s(od + 0x16);  // GC +0x12
		if (perf == -1)
			match_performance(&ride, &player, (u32)player.spec[4], (u32)(s32)player.cls, true, 5.0f);
		else
			match_performance_to(&ride, NULL, ri_perf_unscaled((float)perf), (u32)player.spec[4], 99, true, 5.0f);
		sync_parts_to_physics_for_ai(ride.cti, ride.spec, o->parts);
		memcpy(o->spec, ride.spec, RI_SPEC_SIZE);
		o->perf = ride.perf;
		o->carClass = ride.cls;
		memcpy(s_names[i], od, 8);
		s_names[i][8] = 0;
		o->name = s_names[i];
		o->number = 100 + i;
		o->start = i + 1;
		o->carType = type;
		o->cti = cti;
		ulog("AddAIOpponentCars: career opponent %d %s -- %s, skill %d, perf %d (measure %.1f)", i, o->name, o->car,
		     o->skill, perf, (double)ride.perf);
		n++;
	}
	return n;
}
