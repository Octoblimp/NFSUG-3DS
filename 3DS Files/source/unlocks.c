/* NFSUG-3DS unlocks.c -- new for UG1 (TASKS.md #70): style rewards, purchased parts and the unlock
 * checks. See unlocks.h. */
#include "unlocks.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "dbglog.h"
#include "userprofile.h"

#define CHUNK_STYLE_REWARDS 0x00034A08u
#define STYLE_REWARD_SIZE   0x20
#define STYLE_REWARD_FLAGS  0x80 // the profile's bytes at GC +0x290

// FECareerPurchasedParts at career +0x44c; its vtable word comes first on the PC, so the
// inventory's 0x19 lists of 0x24 words (HasBoughtUpgrade: +type * 0x90) start at +0x450.
#define CAREER_UPGRADES     0x450
#define UPGRADE_TYPES       0x19
#define UPGRADE_WORDS       0x24

static const u8* s_rewards;
static int s_nRewards;

static void ulog(const char* fmt, ...) {
	char b[200];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	dbglog_line("unlocks: ", b);
}

static u32 rd32(const u8* p) {
	return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

bool unl_init(const u8* d, u32 len) {
	s_rewards = NULL;
	s_nRewards = 0;
	for (u32 o = 0; o + 8 <= len;) {
		const u32 id = rd32(d + o), size = rd32(d + o + 4);
		if (o + 8 + size > len)
			break;
		if (id == CHUNK_STYLE_REWARDS) {
			// The loader: records from (chunk + 0x17) & ~0xf, size >> 5 of them (the file pads the
			// chunk so that lands inside it).
			const u32 base = (o + 0x17) & ~0xfu;
			const int n = (int)(size >> 5);
			if (base + (u32)n * STYLE_REWARD_SIZE > o + 8 + size || n > STYLE_REWARD_FLAGS) {
				ulog("GLOBALB's style rewards (%d) do not fit their chunk or the profile's 0x80 bytes", n);
				return false;
			}
			s_rewards = d + base;
			s_nRewards = n;
			ulog("LoaderStyleRewardChunk: %d style rewards", n);
			return true;
		}
		o += 8 + size;
	}
	ulog("GLOBALB has no style rewards (chunk 0x34a08) -- every reward reads locked");
	return false;
}

int unl_style_reward_count(void) {
	return s_nRewards;
}

int unl_style_reward_cost(int i) {
	return i >= 0 && i < s_nRewards ? (int)rd32(s_rewards + i * STYLE_REWARD_SIZE) : 0;
}

u32 unl_style_reward_lang(int i) {
	return i >= 0 && i < s_nRewards ? rd32(s_rewards + i * STYLE_REWARD_SIZE + 0x1c) : 0;
}

bool unl_style_reward_info(int i, int* type, u32* key, int* level) {
	if (i < 0 || i >= s_nRewards)
		return false;
	const u8* r = s_rewards + i * STYLE_REWARD_SIZE;
	*type = (s16)(r[4] | r[5] << 8);
	*key = rd32(r + 8);
	*level = r[7];
	return true;
}

void unl_style_rewards_to_buffer(u8* buf, int points) {
	for (int i = 0; i < s_nRewards; i++)
		if (unl_style_reward_cost(i) <= points)
			buf[i] = 1;
}

void unl_bounding_style_rewards(int points, int* next, int* prev) {
	*next = *prev = -1;
	for (int i = 0; i < s_nRewards; i++) {
		const int c = unl_style_reward_cost(i);
		if (c > points && (*next < 0 || c < unl_style_reward_cost(*next)))
			*next = i;
		if (c < points && (*prev < 0 || c > unl_style_reward_cost(*prev)))
			*prev = i;
	}
}

static bool s_unlockEverything; //UnlockEverythingThatCanBeLocked r13-0x74a8 (PORT: DebugUnlockAll)

bool unl_unlock_everything(void) {
	return s_unlockEverything;
}

void unl_set_unlock_everything(bool on) {
	s_unlockEverything = on;
}

bool unl_style_reward_unlocked(const u8* state, int type, u32 key, const char* name) {
	if (unl_unlock_everything())
		return true;
	for (int i = 0; i < s_nRewards; i++) {
		const u8* r = s_rewards + i * STYLE_REWARD_SIZE;
		if ((s16)(r[4] | r[5] << 8) != type)
			continue;
		bool match;
		if (type == 1)
			match = name && strncasecmp((const char*)r + 0xc, name, 0x10) == 0;
		else if (type == 0 || type == 2 || type == 3)
			match = rd32(r + 8) == key;
		else
			continue;
		if (match)
			return state[UP_S_290 + i] == 1;
	}
	return type > 2;
}

int unl_career_upgrade_of_slot(int slot) {
	// The switch, compiled from its decompile and checked against the arms read off the
	// disassembly (0x0f -> 2, 0x11 -> 3, 0x1f -> 7, 0x3a -> 1, 0x73 -> 4, 0x74 -> 0xe).
	switch (slot) {
	case 0x01: return 9;
	case 0x02: return 11;
	case 0x06: return 15;
	case 0x07: return 13;
	case 0x08: return 12;
	case 0x0a: return 5;
	case 0x0b: return 8;
	case 0x0d: return 6;
	case 0x0e: return 10;
	case 0x0f: return 2;
	case 0x11: return 3;
	case 0x1f: case 0x20: case 0x21: case 0x22: return 7;
	case 0x3a: return 1;
	case 0x73: return 4;
	case 0x74: return 14;
	default:
		if (slot == 0x1e || (slot >= 0x25 && slot <= 0x39))
			return 0;
		return -1;
	}
}

bool unl_has_bought_upgrade(const u8* career, int type, u32 h) {
	if (unl_unlock_everything())
		return true;
	if (type < 0 || type >= UPGRADE_TYPES)
		return false;
	const u8* list = career + CAREER_UPGRADES + type * (UPGRADE_WORDS * 4);
	for (int k = 0; k < UPGRADE_WORDS; k++)
		if (rd32(list + k * 4) == h)
			return true;
	return false;
}

void unl_buy_upgrade(u8* career, int type, u32 h) {
	if (type < 0 || type >= UPGRADE_TYPES)
		return;
	u8* list = career + CAREER_UPGRADES + type * (UPGRADE_WORDS * 4);
	for (int k = 0; k < UPGRADE_WORDS; k++) {
		const u32 v = rd32(list + k * 4);
		if (v == h)
			return;
		if (v == 0) {
			list[k * 4] = (u8)h;
			list[k * 4 + 1] = (u8)(h >> 8);
			list[k * 4 + 2] = (u8)(h >> 16);
			list[k * 4 + 3] = (u8)(h >> 24);
			return;
		}
	}
}

void unl_set_brand_owned(u8* career, int brand) {
	if (brand < 0 || brand >= 0x40)
		return;
	// PORT: after the PC's vtable word, as the upgrade lists (CAREER_UPGRADES).
	career[CAREER_UPGRADES + 0xe10 + 4 * brand] |= 3;
}

// The purchased-parts key of a part (HasBoughtPart / BuyPart 0x801b8d0c): the group, level and
// upgrade type for the grouped types, the rim style for rims (3), else the part's hash.
static u32 part_key(const CarPart* p, int up) {
	if ((up >= 5 && up <= 6) || (up >= 8 && up <= 0xd) || up == 0xf)
		return (u32)p->group << 8 | (u32)p->level << 16 | (u32)up;
	if (up == 3)
		return cp_attr(p, CP_ATTR_VINYL_NAME, 0);
	return p->hash;
}

bool unl_has_bought_part(const u8* career, const CarPart* p) {
	if (unl_unlock_everything())
		return true;
	const int up = p ? unl_career_upgrade_of_slot(p->slot) : -1;
	if (up < 0)
		return false;
	if (p->level == 0)
		return true;
	return unl_has_bought_upgrade(career, up, part_key(p, up));
}

void unl_buy_part(u8* career, const CarPart* p) {
	const int up = p ? unl_career_upgrade_of_slot(p->slot) : -1;
	if (up >= 0)
		unl_buy_upgrade(career, up, part_key(p, up));
}

bool unl_is_owned_part(const u8* career, const CarPart* p) {
	return unl_unlock_everything() || unl_has_bought_part(career, p);
}

bool unl_vinyl_group_unlocked(const u8* state, int group, int level) {
	static const char* const k_groups[15] = { "TEAR", "TEARHOODS", "STRIPES", "STRIPESHOOD", "SPLASH",
		"MODERN", "MODERNHOOD", "FLAMES", "FLAMESHOOD", "LIGHTNING", "LIGHTNINGHOODS", "FLAGS", "TRIBAL",
		"TRIBALHOOD", "WILD" };
	if (level < 1 || level > 3 || group < 0 || group > 14)
		return false;
	char name[24];
	snprintf(name, sizeof name, "%s%d", k_groups[group], level);
	return unl_style_reward_unlocked(state, 0, cp_hash(name), NULL);
}

int unl_compatible_body_vinyl(const CarPart* p, const char* carName) {
	if (!p || !carName)
		return 0;
	const u32 seed = cp_hash(carName);
	static const char* const k_body[5] = { "_BODY_1", "_BODY_2", "_BODY_3", "_BODY_4", "_BODY_5" };
	for (int n = 0; n < 5; n++)
		if (p->hash == cp_hash_seeded(k_body[n], seed))
			return n + 1;
	return 0;
}

bool unl_any_vinyls_unlocked(const u8* state, const char* carName) {
	const u8* career = state + UP_S_CAREER;
	// GetCarPart(CarType 0x23, slot 0x1f (VINYL), ...): GetCarTypeNameHash(0x23) is 0, any car.
	for (const CarPart* p = cp_get_part(0, 0x1f, 0, NULL, CP_ANY_LEVEL); p;
			p = cp_get_part(0, 0x1f, 0, p, CP_ANY_LEVEL)) {
		const int g = p->group;
		if (g < 0xf || g > 0x11) {
			if (unl_vinyl_group_unlocked(state, g, p->level))
				return true;
		} else if (g < 0x11) {
			if (unl_style_reward_unlocked(state, 2, p->hash, NULL) || unl_is_owned_part(career, p))
				return true;
		} else {
			const int n = unl_compatible_body_vinyl(p, carName);
			if (!n)
				continue;
			char reward[16];
			snprintf(reward, sizeof reward, "ALLCARS_BODY_%d", n);
			if (unl_style_reward_unlocked(state, 2, cp_hash(reward), NULL))
				return true;
		}
	}
	return false;
}

bool unl_easter_egg_unlocked(int type, int id) {
	(void)type;
	(void)id;
	return false;
}

bool unl_any_owned_from_category(const u8* career, int slot, bool customize) {
	if (unl_unlock_everything())
		return true;
	// GetCarPart(CarType 0x23, slot, ...): GetCarTypeNameHash(0x23) is 0, any car.
	for (const CarPart* p = cp_get_part(0, slot, 0, NULL, CP_ANY_LEVEL); p;
			p = cp_get_part(0, slot, 0, p, CP_ANY_LEVEL)) {
		if (p->level != 0 && unl_has_bought_part(career, p))
			return true;
		if (customize && unl_easter_egg_unlocked(1, p->level))
			return true;
	}
	return false;
}
