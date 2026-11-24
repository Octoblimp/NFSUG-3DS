/* NFSUG-3DS opponents.h -- new for UG1 (TASKS.md #62): a Quick Race's AI opponents.
 *
 * Retail (GC Speed.elf): RaceStarter::AddAIOpponentCars 0x800c20c4 on the quick race path
 * (FERaceEvent NULL): GetFourRandomCharacterNames 0x800c1980 for the names, then for opponent i
 * PickRandomCarsOfSomeSort 0x800c1cfc (a random car no faster than the player's by more than a
 * margin, its stock parts, DUMMY_SKIN<i+2> / DUMMY_WHEEL<i+2>, a random paint), DecideAISkillLevel
 * 0x800c26f8 for its skill, and DriverInfo(100 + i, AI, ride, name, skill, 1, i + 1); after the
 * loop MatchCarPerformance 0x800c251c (RideInfo::MatchPerformance 0x8018ae9c against the player's
 * ride). SetupCircuit / SetupSprint / SetupLapKO / SetupDragRace call it with
 * TheRaceParameters +0x38, before AddTrafficCars and RandomizePlayerStartPositions.
 */
#pragma once
#include <3ds.h>
#include <stdbool.h>

#include "carparts.h"
#include "rideinfo.h"

#define OPP_MAX 4 // GetFourRandomCharacterNames: names for four

typedef struct {
	// DriverInfo (0x744 bytes; the ctor 0x8018c41c).
	int number;        // +0x01: 100 + i
	int start;         // +0x03: the start position, i + 1 (RandomizePlayerStartPositions may swap it)
	int skill;         // +0x72d: DecideAISkillLevel, 0..9
	const char* name;  // +0x734: a QuickRaceCharacterNames entry (0x802bbd1c)
	// DriverInfo +0x08: the RideInfo.
	int carType;       // RideInfo +0x00 (CarTypeInfo +0xc50)
	const u8* cti;     // GLOBALB's CarTypeInfo record (read in place)
	char car[32];      // its name (CarTypeInfo +0x00)
	const CarPart* parts[CP_NUM_SLOTS];  // the stock parts and the random paint (slot 0x1e)
	u32 skinHash, wheelHash;             // +0x444 / +0x448: DUMMY_SKIN<i+2> / DUMMY_WHEEL<i+2>
	u8 spec[RI_SPEC_SIZE];               // +0x08, after MatchCarPerformance
	float perf;        // +0x428: GetPerformanceMeasure(false)
	s8 carClass;       // +0x424
} QrOpponent;

// AddAIOpponentCars(count, NULL) for a player's ride of car type info `playerCti`, upgrade spec
// `playerSpec` and parts `playerParts` (its paint, slot 0x1e, is the one the opponents' paints
// differ from); `aiSkill` is TheRaceParameters +0x124 (0 easy .. 2 hard). Uses bRandom's default
// seed as retail does. Returns the opponents written to out[] (count, at most OPP_MAX), 0 when
// GLOBALB lacks the car types. cp_init must have run.
// TheDifficultyInfo 0x8030740c: GLOBALB chunk 0x34B00 (LoaderDifficultyInfo 0x80067614), NULL
// when it is missing or shorter than the AI reads (0x824 bytes).
const u8* qr_difficulty_info(const u8* globalB, u32 globalBLen);

int qr_add_ai_opponents(const u8* globalB, u32 globalBLen, int count, int aiSkill, const u8* playerCti,
                        const u8 playerSpec[RI_SPEC_SIZE], const CarPart* const playerParts[CP_NUM_SLOTS],
                        QrOpponent out[OPP_MAX]);

// ---- RaceStarter::AddTrafficCars 0x800c1ad0 ----
// Traffic: TrackInfo +0xc0 [direction + traffic * 2] cars (s8; none when TheRaceParameters +0x10,
// the traffic option, is 0). Each is GenerateRandomCarType(traffic, -1) 0x80188b8c (a pick weighted
// by CarTypeInfo +0xc60 [GetLocationIndex] among the traffic car types, rerolled up to 100 times
// while AreThereAnyCarsOfType 0x800c1a48 finds a driver of it), GetRandomSkin 0x80188d6c, stock
// parts, SetRandomPaint 0x80189fd0, then DriverInfo(50 + i, traffic, ride, "", -1, 0, 0).
#define TRAFFIC_MAX 8 // PORT: the port's array size (TrackInfo +0xc0's counts are small)

typedef struct {
	int number;        // DriverInfo +0x01: 50 + i
	int carType;       // RideInfo +0x00
	int skin;          // RideInfo Init's skin number (CarTypeInfo +0xc80 [bRandom(+0xd9)])
	const u8* cti;
	char car[32];
	const CarPart* parts[CP_NUM_SLOTS];  // stock, slot 0x1e the first paint, 0x1f..0x22 none
} QrTraffic;

// `trackInfo` the TrackInfo record, `direction` 0 / 1, `traffic` 0 none .. 3 heavy; `takenTypes`
// the car types of the drivers already added (the player's and the opponents', in order). Returns
// the traffic cars written to out[]. cp_init must have run.
int qr_add_traffic_cars(const u8* globalB, u32 globalBLen, const u8* trackInfo, int direction, int traffic,
                        const int* takenTypes, int numTaken, QrTraffic out[TRAFFIC_MAX]);

// AddAIOpponentCars(count, event) 0x800c20c4, the career's: the EventDesc's (PC, 0x14c bytes)
// OpponentDescs (+0xd4, 0x1c each; +0x128 of them): its preset (FRONTB) or a random car, its
// name, its skill at difficulty `diff` (0..2), its performance matched to the player's (-1) or to
// its own measure. DUMMY_SKIN<i+2> / DUMMY_WHEEL<i+2>. No MatchCarPerformance after.
int career_add_ai_opponents(const u8* globalB, u32 globalBLen, const u8* frontB, u32 frontBLen, const u8* desc,
                            int diff, const u8* playerCti, const u8 playerSpec[RI_SPEC_SIZE],
                            const CarPart* const playerParts[CP_NUM_SLOTS], QrOpponent out[OPP_MAX]);
