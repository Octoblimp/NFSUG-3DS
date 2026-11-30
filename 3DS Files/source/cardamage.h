#pragma once
// CarDamage / BodyDamage (CarDamage.cpp, BodyDamage.cpp): the car's 32 damage sectors around its
// body and the 15 breakable items on them. Only a drag race's pause menu turns it on (Damage,
// DAT_802f571c; off at boot): while it is off nothing adds damage and every reading is 0.
// New for NFSUG-3DS from the GC build's code; see docs/retail_car_damage.md.
#include <stdbool.h>
#include <stdint.h>

#define CARDMG_SECTORS 32
#define CARDMG_ITEMS 15  // BreakableCarDamageInfoTable 0x802c56e4 (0x24 bytes each)

enum {  // BreakableCarItems
	CARDMG_MIRROR_L, CARDMG_MIRROR_R, CARDMG_PLATE_REAR, CARDMG_PLATE_FRONT, CARDMG_HEADLIGHT_L,
	CARDMG_HEADLIGHT_R, CARDMG_BRAKELIGHT_L, CARDMG_BRAKELIGHT_R, CARDMG_WINDOW_FRONT,
	CARDMG_WINDOW_REAR, CARDMG_WINDOW_LF, CARDMG_WINDOW_LR, CARDMG_WINDOW_RF, CARDMG_WINDOW_RR,
	CARDMG_RADIATOR,
};

// Each item's position marker name hash (the table's +4).
extern const uint32_t cardamage_marker_hash[CARDMG_ITEMS];

typedef struct {
	uint8_t sector[CARDMG_SECTORS];  // BodyDamage +0x08: 0..128 (x 1/128)
	uint16_t total;                  // +0x28: the sectors' sum
	float box[4];                    // +0x4c..+0x58 (SetBBox): min x, min y, max x, max y
	int8_t itemSector[CARDMG_ITEMS]; // CarDamage +0xe8: -1 an item with no marker
	uint32_t items;                  // +0xe0: each item's level 0..3, 2 bits apiece
	uint32_t applied;                // +0xe4: the levels ApplyDamage last acted on
	bool visible;                    // +0x08: SetVisibleDamageEnabled (a drag race's totalled car)
} CarDamage;

// The car's setup (CarDamage's ctor, CarRenderInfo's SetBBox and InitSectorPositions): box as
// above; mark[i] item i's marker x / y, used when bit i of `have` is set.
void cardamage_init(CarDamage* d, const float box[4], const float mark[][2], uint16_t have);

// CarCollisionBody::AddDamage 0x80072828 -> CarDamage::AddDamage 0x8019cf50: `local` the hit in
// the car's frame (relative to its centre of gravity), `impulse` |J| (ApplyImpulse's).
void cardamage_add(CarDamage* d, const float local[3], float impulse);

// CarDamage::ApplyDamage 0x8019d1c8's part: the items whose level changed since the last call,
// as a bit per item; `level` gets each item's new level. Nothing until `visible` (the caller sets
// it on a total, then calls this: SetVisibleDamageEnabled's RethinkDamage). AddDamage ends with it,
// and so does ToggleDamage for every car.
uint32_t cardamage_apply(CarDamage* d, int level[CARDMG_ITEMS]);

// BodyDamage::GetVisibleTotalDamage 0x8019ca54: the sectors' mean 0..1 (0 while off).
float cardamage_visible_total(const CarDamage* d);
// GetDamageAmount 0x8025ea10: item i's level 0..3.
int cardamage_item_level(const CarDamage* d, int item);

// DAT_802f571c: the pause menu's Damage row (ToggleDamage 0x800cceac).
bool cardamage_enabled(void);
void cardamage_set_enabled(bool on);

// SetDamageToFull 0x8019d300 (the crash camera, CheckForWildCollision 0x8006d96c): every sector
// to 1.
void cardamage_full(CarDamage* d);
// SetDamageToZero 0x8019d35c's RepairAllDamage 0x8019c8a0: every sector to 0 (the caller then
// runs ApplyDamage, as its RethinkDamage).
void cardamage_zero(CarDamage* d);
