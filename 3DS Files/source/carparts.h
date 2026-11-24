/* NFSUG-3DS carparts.h -- new for UG1 (TASKS.md #93): the car part database and its lookups.
 *
 * Retail: CarPartDatabase / CarPart (GC Speed.elf; LoaderCarInfo 0x80184fcc's 0x80034602 arm
 * fixes the pack up, GetCarPart 0x80188790, GetAttribute 0x80188550, GetAppliedAttributeUParam
 * 0x801886b0, GetAppliedAttributeString 0x80188628, FindVinyl 0x800ca3a4). The pack is GLOBALB's
 * chunk 0x80034602 (docs/formats/car_parts.md); GLOBALB stays resident (LoadGlobalChunks), so the
 * port reads it in place instead of fixing pointers into it. tools/carparts.py is the same code on
 * the host.
 */
#pragma once
#include <3ds.h>
#include <stdbool.h>

// One 0x30-byte part record, as it is in the file (little-endian, so read in place).
typedef struct {
	u32 nameOff;  // +0x00 offset into the string table (the loader makes it a char*)
	u32 carType;  // +0x04 bStringHash of the car type name; the pack is sorted on it
	u32 hash;     // +0x08 the part's hash (the preset and FECarConfig key)
	u32 x0c;      // +0x0c paint: the paint type hash (the loader's paint tables key on it)
	s8 slot;      // +0x10 CAR_PART_ID
	u8 level;     // +0x11 upgrade level
	u8 group;     // +0x12 vinyl group (ConvertVinylGroupNumberToVinylType)
	u8 pad13;
	u32 attrs;    // +0x14 index of the first applied attribute (the loader makes it a pointer)
	u32 attrs2;   // +0x18 a second list, same form
	s16 nAttrs;   // +0x1c
	s16 nAttrs2;  // +0x1e
	u32 tail[4];  // +0x20
} CarPart;

typedef struct {
	u32 hash;
	u32 value;
} CarPartAttribute;

#define CP_ANY_SLOT   (-1)
#define CP_ANY_LEVEL  0xFFFFFFFFu
#define CP_NUM_SLOTS  0x78 // RideInfo's part table; CarPartIDNames (0x802c50b8)

#define CP_CAR_PLATES         0x7326CF08u // bStringHash("PLATES"), Speed.exe 0x4b28c7
#define CP_ATTR_VINYL_NAME    0x10C98090u // FindVinyl's key

// Finds the pack in GLOBALB. False (and every lookup returns NULL) when it is not there.
bool cp_init(const u8* globalB, u32 len);
int cp_count(void);
// CarPartDatabase::GetCarPart 0x80188790: car 0 = any car type, slot CP_ANY_SLOT, part 0 = any,
// after = continue past that part (GetNextCarPart 0x80188aa0), level CP_ANY_LEVEL = any.
const CarPart* cp_get_part(u32 car, int slot, u32 part, const CarPart* after, u32 level);
const char* cp_name(const CarPart* p);
// GetAppliedAttributeUParam 0x801886b0 (attr 0 = the first attribute).
u32 cp_attr(const CarPart* p, u32 attr, u32 dflt);
// HasAppliedAttribute: whether the applied list has `attr` at all (its value may be 0).
bool cp_has_attr(const CarPart* p, u32 attr);
// GetAppliedAttributeString 0x80188628.
const char* cp_attr_string(const CarPart* p, u32 attr, const char* dflt);
// FindVinyl 0x800ca3a4.
const CarPart* cp_find_vinyl(u32 h);
// The part BuildRideInfoFromPreset (GC 0x800c0400, PC Speed.exe 0x4b26f0) sets for one preset
// {slot, hash} pair of car type `carHash`. *set is false for the pairs it skips (slot 0x13 and
// slots >= 0x79), where the return value means nothing.
const CarPart* cp_preset_part(u32 carHash, u32 slot, u32 h, bool* set);
// CarPartIDNames 0x802c50b8.
const char* cp_slot_name(int slot);
// bStringHash 0x8016c3c4, and the seeded form bStringHash(const char*, int) (h starts at `seed`).
u32 cp_hash(const char* s);
u32 cp_hash_seeded(const char* s, u32 seed);
// RideInfo::UpdatePartsEnabled 0x8018a0b0, which SetPart (0x8018a064) runs after every part:
// enabled[] (RideInfo +0x6a4) for the 0x78 slots, and, with a wide body, the four wide door and
// quarter decal slots (0x1a..0x1d) rewritten to the body's own (ride is changed). `carName` is
// GetCarTypeName (CarTypeInfo +0x00), `carHash` the car type GetCarPart searches. `preview` is
// RideInfo +0x71c, the part a customise screen is showing (NULL elsewhere).
void cp_update_parts_enabled(const char* carName, u32 carHash, const CarPart* ride[CP_NUM_SLOTS],
                             const CarPart* preview, u8 enabled[CP_NUM_SLOTS]);

// FEPresetCars (FRONTB chunk 0x30220, LoaderFEPresetCars 0x800BF92C; 0x408-byte records: +0x08
// car name[32], +0x28 preset name[32], +0x48 0x78 pairs {u32 slot, u32 part hash}), resolved the
// way BuildRideInfoFromPreset does: out[slot] for every slot (NULL = no part; later pairs win, as
// SetPart overwrites), then cp_update_parts_enabled as SetPart leaves it. False when FRONTB has no
// such preset.
bool cp_resolve_preset(const u8* frontB, u32 len, const char* preset, char car[32],
                       const CarPart* out[CP_NUM_SLOTS]);
// The same by the preset name's bStringHash (EventDesc +0xd0, OpponentDesc +0x0c).
bool cp_resolve_preset_hash(const u8* frontB, u32 len, u32 hash, char car[32], const CarPart* out[CP_NUM_SLOTS]);
// A check value for the resolved parts (the host's tools/carparts.py --preset prints the same):
// the number set, and sum over slots of (slot + 1) * (part index + 1).
void cp_signature(const CarPart* const parts[CP_NUM_SLOTS], int* n, u32* sum);

// FECarConfig (0x348 bytes: a PresetCarSlot of 0x338, then +0x338 the performance measure, +0x344
// the car's handle), as FEPlayerCarDB and the career keep them and the save stores them
// (little-endian): +0x08 the car type (GetCarTypeInfo's key, CarTypeInfo +0xd0), +0x0c a byte for
// RideInfo +0x425, +0x10 s8[0x78] each slot's part slot, +0x88 s8[0x78] each slot's car type (an
// index into CarPartDatabase's table, 0x802bb5b0), +0x100 u32[0x78] each slot's part hash (0 =
// none), +0x2e0 0x58 bytes for RideInfo +0x08.
#define CP_CONFIG_SIZE 0x348
// The +0x88 byte PresetCarSlot::FillWithRide 0x800b9b2c stores for a part of car type `carHash`:
// its index in CarPartDatabase's car type table (Speed.elf `hashes` 0x802bb5b0), 0 when absent.
int cp_config_car_type_index(u32 carHash);
// PresetCarSlot::FillWithRide 0x800b9b2c, the ride's half: +0x08 (bStringHash of `carName`, the
// CarTypeInfo name), the slots' +0x10 / +0x88 / +0x100, and +0x00 = 1. Retail also copies the
// ride's spec to +0x2e0 and its +0x425 to +0x0c; the callers' rides were built from this config, so
// those are its own (ri_set_defaults writes them itself).
void cp_fill_config(u8* cfg, const char* carName, const CarPart* const ride[CP_NUM_SLOTS]);
// GetCarTypeInfo 0x80188aec: the name (+0x00) of GLOBALB's CarTypeInfo whose +0xd0 is h.
bool cp_car_type_name(const u8* globalB, u32 len, u32 h, char car[32]);
// GetCarTypeInfo 0x80188aec itself: GLOBALB's CarTypeInfo record (0xc90 bytes, read in place) whose
// +0xd0 is h, or NULL. The fields the port reads: +0x00 the name, +0x20 the base name, +0xc0 the
// manufacturer, +0xc50 the car type (CarType, the CarTypeInfoArray index), +0xc54 the usage (0 a
// player's car, 2 traffic), +0xc58 an s16 the unlock and sort use (0: unlocked from the start).
const u8* cp_car_type_info(const u8* globalB, u32 len, u32 h);
// GetCarTypeInfo(CarType): the record whose +0xc50 is `type` (CarTypeInfoArray[type]), or NULL.
const u8* cp_car_type_info_at(const u8* globalB, u32 len, int type);
// FECarConfig::BuildRide 0x800ba15c = PresetCarSlot::FillRideWith 0x800b989c (PC Speed.exe
// 0x4ac5a0, the same): the car config's car and its parts (then cp_update_parts_enabled, as SetPart
// leaves it), and RideInfo's composite names: DUMMY_SKIN2/DUMMY_WHEEL2 for player 1, else
// DUMMY_SKIN1/DUMMY_WHEEL1. False when GLOBALB has no such car type.
bool cp_resolve_config(const u8* globalB, u32 globalBLen, const u8* cfg, int player, char car[32],
                       const CarPart* out[CP_NUM_SLOTS], u32* skinHash, u32* wheelHash);
