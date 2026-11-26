/* NFSUG-3DS unlocks.h -- new for UG1 (TASKS.md #70): style rewards, the career's purchased parts
 * and the unlock checks the parts browser asks.
 *
 * Retail (GC Speed.elf): LoaderStyleRewardChunk 0x801b50e8 (GLOBALB chunk 0x34a08: 0x20-byte
 * records from the chunk's first 16-byte boundary; +0x00 the cost, +0x04 an s16 type, +0x08 a hash,
 * +0x0c a name for type 1, +0x1c a second hash), GetStyleReward 0x801b5028,
 * UserProfile::IsStyleRewardUnlocked 0x800b77d8 (the profile's byte per reward at GC +0x290, the
 * port's UP_S_290), cFrontendDatabase::IsUnlockEverythingEnabled 0x800b8e2c,
 * FECareerPurchasedParts::HasBoughtPart 0x801b8d80 / HasBoughtUpgrade 0x801b8e70,
 * MapCarPartIDToCareerUpgrade 0x801b592c, IsOwnedPart 0x800f1264, IsVinylGroupUnlocked 0x800f158c,
 * IsCompatibleBodyVinyl 0x800f0308, AreAnyVinylsUnlocked 0x800f18ac, AreAnyOwnedFromCategory
 * 0x8011632c, EasterEggs::IsPartUnlocked 0x801b29b8 / IsEasterEggUnlocked 0x801b2a08.
 */
#pragma once
#include <3ds.h>
#include <stdbool.h>

#include "carparts.h"

// LoaderStyleRewardChunk: finds the table in GLOBALB (resident). False (no rewards) when absent.
bool unl_init(const u8* globalB, u32 len);
int unl_style_reward_count(void);
// StyleRewardDesc i (GetStyleReward 0x801b5040): +0x00 its cost in style points, +0x1c its
// language hash ("the Tear Level 1 Vinyls."). 0 for no such reward.
int unl_style_reward_cost(int i);
u32 unl_style_reward_lang(int i);
// Style reward i's +0x04 (s16 type: 0 a vinyl group, 2 a single vinyl), +0x08 (the key hash) and
// +0x07 (the level byte), as AddStyleRewards 0x800ac5c8 hands them to the UnlockTeller. False
// past the table.
bool unl_style_reward_info(int i, int* type, u32* key, int* level);
// UserProfile::UnlockStyleRewardsToBuffer 0x800b771c: buf[i] = 1 for every reward costing at most
// `points` (TweakStylePoints is 0 in retail); the others are left as they are.
void unl_style_rewards_to_buffer(u8* buf, int points);
// GetBoundingStyleRewards 0x801b5054: the cheapest reward costing more than `points` (*next) and
// the dearest costing less (*prev), -1 for none.
void unl_bounding_style_rewards(int points, int* next, int* prev);

// IsUnlockEverythingEnabled: VersionHotImportNights (r13-0x6b38) or UnlockEverythingThatCanBeLocked
// (r13-0x74a8), both 0 in retail and never set by the game.
bool unl_unlock_everything(void);
// PORT, a test hook (DebugUnlockAll=1 in the config): sets UnlockEverythingThatCanBeLocked.
void unl_set_unlock_everything(bool on);

// IsStyleRewardUnlocked(type, key) on the profile state `state` (UserProfile.state): type 0, 2 and 3
// match the reward's hash to `key`, type 1 its name to `name` (case-blind). A key no reward has is
// unlocked only for types above 2.
bool unl_style_reward_unlocked(const u8* state, int type, u32 key, const char* name);

// MapCarPartIDToCareerUpgrade: the eUpgradeTypes a CAR_PART_ID is bought as, -1 for none.
int unl_career_upgrade_of_slot(int slot);
// HasBoughtUpgrade / HasBoughtPart on the career state `career` (state + UP_S_CAREER).
bool unl_has_bought_upgrade(const u8* career, int type, u32 h);
bool unl_has_bought_part(const u8* career, const CarPart* p);
// FECareerPurchasedParts::BuyUpgrade 0x801b8c14: `h` into type's list (its first empty word, or
// nothing when it is there already or the list is full).
void unl_buy_upgrade(u8* career, int type, u32 h);
// FECareerPurchasedParts::BuyPart: the part's key (as HasBoughtPart's) into its upgrade type's list.
void unl_buy_part(u8* career, const CarPart* p);
// FECareerPurchasedParts::SetBrandOwned 0x801b8bfc: brand's word (+0xe10 + 4 x brand) |= 3.
void unl_set_brand_owned(u8* career, int brand);
// IsOwnedPart.
bool unl_is_owned_part(const u8* career, const CarPart* p);

// IsVinylGroupUnlocked(group, level, false): the style reward "<GROUP><level>" (levels 1..3).
// The owned form (IsAnySingleVinylFromGroupUnlocked 0x800f12c0) is not ported.
bool unl_vinyl_group_unlocked(const u8* state, int group, int level);
// IsCompatibleBodyVinyl: 1..5 when p is the editing car's "<car>_BODY_n" vinyl, else 0. `carName`
// is the editing car's CarTypeInfo name (+0x00).
int unl_compatible_body_vinyl(const CarPart* p, const char* carName);
// AreAnyVinylsUnlocked(false), for the editing car `carName`.
bool unl_any_vinyls_unlocked(const u8* state, const char* carName);

// EasterEggs::IsEasterEggUnlocked(type, id) on gEasterEggs (0x803513c4): an entered cheat code's
// flag (+0x30 of its 0x38-byte entry). PORT: cheat-code entry is not ported, so no code has been
// entered and every egg reads locked -- what retail answers before one is typed.
bool unl_easter_egg_unlocked(int type, int id);
// AreAnyOwnedFromCategory(slot) (GarageCategoryVisual's list): any car's part in CAR_PART_ID `slot`
// with an upgrade level that the career bought, or (Customize, mode 2) whose level's easter egg is
// unlocked.
bool unl_any_owned_from_category(const u8* career, int slot, bool customize);
