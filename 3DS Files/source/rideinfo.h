/* NFSUG-3DS rideinfo.h -- new for UG1 (TASKS.md #93 / #70): a car config's stock defaults and the
 * performance measure behind them.
 *
 * Retail (GC Speed.elf): FECarConfig::SetDefaults 0x800b9f50 (PC Speed.exe 0x4acb90) builds a
 * RideInfo (Init 0x80188e54, SetStockParts 0x80189034, SetRandomPaint 0x80189fd0, the base paint
 * from CarTypeInfo +0xc5c), measures it (GetPerformanceMeasure 0x8018a8b8 ->
 * RebuildPhysicsInfo 0x8018a974: CompleatCarPhysicsInfo::BuildCarPhysicsInfo 0x8017d2a8,
 * MakeAccelerationTable 0x8018d1e8) and stores it (PresetCarSlot::FillWithRide 0x800b9b2c).
 * FEPlayerCarDB::DefaultCustomizableCars 0x800b959c and FECareerManager::Reset 0x801b6128 call it
 * for a new profile's twenty cars and its career car. Needs cp_init (carparts.c) first.
 */
#pragma once
#include <3ds.h>
#include <stdbool.h>
#include "carparts.h"

// PhysicsUpgradeSpecification (0x58 bytes: s32 UpgradeLevel[11], s32 JunkmanPart[11]), as a car
// config keeps it at +0x2e0 and RideInfo at +0x08.
#define RI_SPEC_SIZE 0x58

// RideInfo::RebuildPhysicsInfo 0x8018a974 (PC 0x57f2b0) for car type info `cti` (GLOBALB's
// 0xc90-byte CarTypeInfo) and upgrade spec `spec` (rewritten: it sets UpgradeLevel[9] and [10]
// from the body, suspension and tyre levels, as retail does). Returns the performance measure
// (RideInfo +0x428, what GetPerformanceMeasure(false) gives); *perfClass is RideInfo +0x424 (-1
// when the measure falls in no PerformanceClassRange band).
float ri_rebuild_physics(const u8* cti, u8 spec[RI_SPEC_SIZE], s8* perfClass);

// The same rebuild, for the car simulation (carsim.c): the built CarPhysicsInfo (RideInfo +0x60,
// 0x2b0 bytes, host-endian floats) of car type `cti` with upgrade spec `spec` (not changed: the
// rebuild works on a copy) into `out`, and *perfClass (RideInfo +0x424, what GetCarClass
// 0x8018a6c8 returns; may be NULL). No state is kept.
void ri_build_cpi(const u8* cti, const u8 spec[RI_SPEC_SIZE], u8 out[0x2b0], s8* perfClass);

// FECarConfig::SetDefaults 0x800b9f50 (PC 0x4acb90): car config `cfg` (0x348 bytes) becomes car
// type `type`'s stock car (CarTypeInfo +0xc50) with handle `handle` (+0x344). Bytes +0x04 and
// +0x33c are left as they are, as retail leaves them. False (cfg untouched) when GLOBALB has no
// such car type.
bool ri_set_defaults(const u8* globalB, u32 globalBLen, u8* cfg, int type, u32 handle);

// LoaderCarInfo 0x80187160 -> CheckPhysicsExtrema 0x8018d488 for each CarTypeInfo of GLOBALB with
// usage +0xc54 == 0: the ranges GetHandlingRating and the nitrous terms normalise by. Once, after
// GLOBALB is loaded (as retail's LoaderCarInfo runs once).
void ri_check_physics_extrema(const u8* globalB, u32 len);

// RideInfo::GetAccelRating 0x8018bd64, GetTopSpeedRating 0x8018bc20 (GetTheoreticalTopSpeed
// 0x8018bcc0) and GetHandlingRating 0x8018bedc for a ride of car type `cti` with upgrade spec
// `spec` (not changed): each 0.03..1, the garage's three stats bars.
void ri_ratings(const u8* cti, const u8 spec[RI_SPEC_SIZE], float* accel, float* topSpeed,
                float* handling);

// RideInfo::GetTheoreticalTopSpeed 0x8018bcc0 for that ride: the first 3 mph step (m/s) where the
// drag passes the acceleration (DriftManager::CalcBonusZoneMult's speed gate).
float ri_theoretical_top_speed(const u8* cti, const u8 spec[RI_SPEC_SIZE]);

// RideInfo::ComputeMiscStats 0x8018c0bc (RideInfo +0x430..+0x440) for that ride: the peak power and
// its RPM, 0-60 (s), the quarter mile's time (s) and speed (m/s). PerfStatsScreen shows them.
typedef struct {
	float hp, hpRpm, zeroToSixty, quarterTime, quarterSpeed;
} RiMiscStats;
void ri_misc_stats(const u8* cti, const u8 spec[RI_SPEC_SIZE], RiMiscStats* out);

// LoaderCareerChunk 0x801b4f14 -> CreateUpgradeInfoTable 0x801b4634: the UpgradeInfo records
// (FRONTB chunk 0x80034A00's 0x34A01). False when FRONTB has none.
bool ri_upgrade_info_init(const u8* frontB, u32 len);

// FindUpgradeInfo 0x801b44e8 + UpgradeInfo::GetCost 0x801b457c: upgrade `type`'s cost at `level`
// (1..3; 0 for other levels, or a type with no record).
s32 ri_upgrade_cost(int type, int level);

// CalculateRideReputationPoints 0x801b5c9c for a ride's parts (RideInfo::GetPart): 0..5 stars.
float ri_reputation(const CarPart* const parts[CP_NUM_SLOTS]);

// RideInfo::Init(type, 1, 0, 0) 0x80188e54 then SetStockParts 0x80189034: car type `type`'s
// stock parts (no paint: slot 0x1e stays as SetStockParts leaves it). False when GLOBALB has no
// such car type. The spec of such a ride is all zero.
bool ri_stock_parts(const u8* globalB, u32 globalBLen, int type, const CarPart* parts[CP_NUM_SLOTS]);

// RideInfo::SetUpgradePart 0x80188fb4 on a ride of car type hash `carHash` (bStringHash of
// CarTypeInfo +0x20): the car's first part in `slot` at `level` (slot 0x12: the PLATES pack's
// first plate when the car has none); the slot is left as it is when there is no such part.
void ri_set_upgrade_part(u32 carHash, const CarPart* parts[CP_NUM_SLOTS], int slot, u32 level);

// RideInfo::GetPerformanceMeasure(true) 0x8018a8b8: a measure (ri_rebuild_physics') scaled to 0..10
// by the physics extrema's performance pair (140, 771).
float ri_perf_scaled(float perf);
// Its inverse: a 0..10 measure back to the physics' (MatchPerformance(float) 0x8018b1c0's target,
// AddAIOpponentCars' OpponentDesc performance; the divisor 10 at 0x80285ec0).
float ri_perf_unscaled(float scaled);

// TradeableCar::MakeRideToMatchPlayer 0x800d133c, the career's trade-in car: car type `type`'s stock
// parts, its base paint, the player's upgrade spec (rebuilt into outSpec) and RideInfo::
// MatchVisualParts 0x8018b484 of the player's ride (car type info `playerCti`, its parts and spec).
// *stockPerf is the stock car's measure (+0x72c), *tradeDiff CalcTradeCashDifferential 0x800d1328
// of the two rides' scaled measures (+0xe58: below 0 the player pays the difference). False when
// GLOBALB has no such car type.
bool ri_make_trade_ride(const u8* globalB, u32 globalBLen, int type, const u8* playerCti,
                        const CarPart* const playerParts[CP_NUM_SLOTS], const u8 playerSpec[RI_SPEC_SIZE],
                        const CarPart* out[CP_NUM_SLOTS], u8 outSpec[RI_SPEC_SIZE], float* stockPerf,
                        float* tradeDiff);
