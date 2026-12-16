/* NFSUG-3DS userprofile.h -- new for UG1 (TASKS.md #90): the game state behind a profile.
 *
 * Retail: UserProfile (GC Speed.elf; ctor 0x800b72e8, Default 0x800b756c, SaveToBuffer 0x800b79f0,
 * LoadFromBuffer 0x800b7b9c, GetSaveBufferSize 0x800b8174). The PC build keeps the same object
 * (Speed.exe global 0x7588c4) and saves only part of it, as "<name>_autosave.ugd" in the save
 * folder (path 0x41dc10, write 0x41d8a0, read 0x41da40):
 *   u32 version 0x13
 *   18 bytes   the save's label: 0x41d8a0 copies 18 bytes from its label argument, and the
 *              autosave passes the literal "auto", so the field is "auto" and the .rdata after it
 *              (Speed.exe 0x6b7c58: 61 75 74 6f 00 00 00 00 50 45 52 54 fb 21 09 40 cd cc)
 *   25 bytes   "<time> <date>" (GetTimeFormatA TIME_NOSECONDS, " ", GetDateFormatA DATE_SHORTDATE)
 *   0xF660     the game state (0x4ab120 writes it, 0x4ab200 reads it back), below
 *   u32        Adler-32 of the state (0x41dd10: a = 1, b = 0, mod 0xFFF1, b << 16 | a)
 * Little-endian. The read checks the version and the checksum and copies the state only when both
 * match; the label and date are read and dropped. Checked against a real PC autosave (2026-11-13):
 * same size, label, date format, checksum, preset hashes, online sponsor cars and vtable word.
 *
 * The state, as UP_S_* offsets. PC object offsets are the GC ones minus 0x7c from +0x28c on; the
 * GC UserProfile::SaveToBuffer writes the same fields in the same order after its options:
 *   0x0000  u32 0                         (SaveToBuffer's first word)
 *   0x0004  u32 GC +0x28c / PC +0x210     (Default: 0)
 *   0x0008  FEPlayerCarDB, 0x62d0 bytes   (GC +0x3e0 / PC +0x364; SaveToBuffer 0x800b96ec = memcpy)
 *   0x62d8  FECareerManager, 0x88b4 bytes (GC +0x66b0 / PC +0x6634; SaveStateToBuffer 0x801b6b08)
 *   0xeb8c  u32 GC +0xef64 / PC +0xeee8   (Default: 0)
 *   0xeb90  HighScoresDatabase, 0xa50     (GC +0xef70 / PC +0xeef4; Default 0x800b7210 = memset 0)
 *   0xf5e0  0x80 bytes GC +0x290 / PC +0x214 (Default: memset 0)
 * The options, race options, EA Trax table and controls are not in the .ugd on the PC. 0x41c420
 * builds "<CSIDL_COMMON_APPDATA>\NFS Underground\<name>.cfg" and 0x41c7a0 writes it ("NAME: value"
 * lines from the table at 0x700ec0: BPP, RES, ENVMAP .. SOUNDENABLE, then the controller maps from
 * 0x78daa8), 0x41c680 reads it: the global graphics and controls config. The profile's options
 * are in the "<name>.opt" each of them writes / reads after it (up_write_options below).
 *
 * The car DB and career keep the GC field offsets on the PC (checked: DefaultSponsorCars 0x4ac220
 * writes +0x62cc and +0x61dc like GC 0x800b9474; career Reset 0x5a0a00 writes +0x13a4, +0x348,
 * +0x1384.. like GC 0x801b6128), so the GC code is ported straight onto the PC-layout bytes.
 */
#pragma once
#include <3ds.h>

#define UP_VERSION     0x13u
#define UP_NAME_BYTES  0x12
#define UP_DATE_BYTES  0x19
#define UP_STATE_SIZE  0xF660
#define UP_FILE_SIZE   (4 + UP_NAME_BYTES + UP_DATE_BYTES + UP_STATE_SIZE + 4)

#define UP_S_ZERO      0x0000
#define UP_S_28C       0x0004
#define UP_S_CARDB     0x0008
#define UP_S_CAREER    0x62d8
#define UP_S_EF64      0xeb8c
#define UP_S_HISCORES  0xeb90
#define UP_S_290       0xf5e0

typedef struct {
	char name[13]; // +0x0, SetProfileName 0x800b7498 (PC 0x4aa4d0)
	bool named;    // PC +0xd (GC +0x10)
	bool autoSave; // GC +0xef68 / PC +0xeeec: SetAutoSave 0x800b745c
	u8 state[UP_STATE_SIZE];
} UserProfile;

extern UserProfile g_userProfile;

// UserProfile::SetProfileName 0x800b7498 with a name (PC 0x4aa4d0(1)).
void up_set_name(UserProfile* up, const char* name);
// UserProfile::Default 0x800b756c, the parts kept in the .ugd (PC new game 0x41cf40).
void up_default(UserProfile* up);
// GLOBALB (resident, as LoadGlobalChunks leaves it) for the defaults' car configs
// (FECarConfig::SetDefaults, rideinfo.c); cp_init must have run on it. Until it is set the defaults
// log the cars as skipped.
void up_set_car_types(const u8* globalB, u32 len);
// Speed.exe 0x41d8a0: "<dir>/<name>_autosave.ugd". False when it cannot be written.
bool up_write_autosave(const UserProfile* up);
// Speed.exe 0x41da40: reads it back into up->state. False (state untouched) when the file is
// missing, short, another version or its checksum does not match.
bool up_read_autosave(UserProfile* up);
// PCLoadSaveScreen's slots (PC_LoadSave.fng, TASKS.md #52): "<dir>/<name><slot>.ugd", slot 0..7,
// the autosave's format with the entered label (0x417060 -> 0x41d8a0; 0x417160 -> 0x41da40).
#define UP_SLOTS 8
bool up_write_slot(const UserProfile* up, int slot, const char* label);
bool up_read_slot(UserProfile* up, int slot);
// Speed.exe 0x41d0d0: the slot's file is there.
bool up_slot_exists(const char* name, int slot);
// Speed.exe 0x41db70: the slot's label and date (empty, false, when missing or another version).
bool up_slot_header(const char* name, int slot, char label[UP_NAME_BYTES + 1], char date[UP_DATE_BYTES + 1]);
// Speed.exe 0x41dd10.
u32 up_checksum(const u8* p, int n);

// The profile's options file (TASKS.md #52), Speed.exe 0x41e200 (write, from the config write
// 0x41c7a0) and 0x41e330 (read, from the config read 0x41c680): "<dir>\<name>.opt" holds
//   u32 version 0x13, UP_OPT_SIZE bytes, u32 up_checksum of them.
// The bytes are what 0x4aaad0 copies out of the PC UserProfile (0x7588c4) and 0x4aac70 back in:
//   0x000 u32 0; 0x004 the name (+0x0, 13 bytes); 0x011 +0x10..+0xbb (Display, cAudioSettings,
//   the cameras, the Car options); 0x0bd +0x294..+0x363 (52 words); 0x18d +0xbc..+0x20f (the
//   seven cRaceOptions); 0x2e1 +0xeeec (autosave).
// The PC keeps it in CSIDL_COMMON_APPDATA's "NFS Underground"; the 3DS in pcprof_dir(), beside
// the .ugd (PORT), where pcprof_delete already looks for it.
#define UP_OPT_VERSION 0x13
#define UP_OPT_SIZE    0x2e5
// PC UserProfile offset -> offset in the .opt bytes (0 for an offset the file leaves out).
u32 up_opt_offset(u32 pcOffset);
// Speed.exe 0x41e200. False when it cannot be written.
bool up_write_options(const char* name, const u8 img[UP_OPT_SIZE]);
// Speed.exe 0x41e330. False (img untouched) when the file is missing, short, another version or
// its checksum does not match.
bool up_read_options(const char* name, u8 img[UP_OPT_SIZE]);

// FECareerManager's event descriptions (GC CreateEventDescTable 0x801b4778, PC Speed.exe
// 0x5a0060): FRONTB's CareerChunk 0x80034A00 holds them as chunk 0x34A02, records of 0x14c bytes
// on the PC (0x140 on the GC), each put in EventDescTable[256] at its own +0x00 (the PC skips one
// of 256 or more). Pointers into `frontB`, which stays loaded. Returns the number of records.
int career_events_init(const u8* frontB, u32 len);
// LoaderRankingLadders 0x801b8f68 over FRONTB's chunk 0x34A03 (read in place).
void career_ladders_init(const u8* frontB, u32 len);
// GetTheRightRankLadder 0x801b7bcc: category `cat`'s 10 character ids for the career's progress
// (rank n is [10 - n]); NULL before any event is won or without the chunk.
const u8* career_rank_ladder(const u8* career, int cat);
// GetRankLadderCharacterName 0x801b9078 ("" for an unknown id). The text lives until the next call.
const char* career_ladder_name(int id);

// ---- HighScoresDatabase (UP_S_HISCORES; GC Speed.elf 0x800b6b60..0x800b7210) ----
// eHighScoresRaceTypes (CalcRaceTypeForHighScores 0x800b8778), and the counters after the 0x140
// track records: +0xa00 float metres driven, +0xa04 starts, +0xa08 wins, +0xa0c losses (and pause
// quits), per type t at +0xa10 + t * 0xc starts / wins / style points, +0xa40 two-player races,
// +0xa44 / +0xa48 the last two-player result, +0xa4c drag races totalled.
enum { HS_SPRINT = 0, HS_DRAG = 1, HS_DRIFT = 2, HS_CIRCUIT = 3 };
#define HS_DISTANCE    0xa00
#define HS_STARTS      0xa04
#define HS_WINS        0xa08
#define HS_LOSSES      0xa0c
#define HS_TYPE_STARTS 0xa10
#define HS_TYPE_WINS   0xa14
#define HS_TYPE_STYLE  0xa18
#define HS_TWO_PLAYER  0xa40
#define HS_TOTALED     0xa4c
// The player's FinishedRaceStatsEntry fields CommitHighScoresPostRace reads.
typedef struct {
	int rank;           // +0x00 (1 a win)
	int status;         // +0x08 (7 totalled)
	int bestLap;        // +0x10, ticks
	float distance;     // +0xac, metres
	float stylePoints;  // +0xbc (a drift race's score)
	float styleMult;    // +0xc0: DriverInfo +0x730 at least 1
	int bestLapScore;   // +0xc4: (int)GetBestLapScore 0x800358c4, the best lap's drift points
	int lapsDone;       // +0x78: RacingCar +0x09
} HsRaceResult;
int hs_race_type(u32 tiFlags);
// CommitHighScoresPreRace (NotifyStartNewRace 0x800b89cc).
void hs_commit_pre_race(int type, bool twoPlayer);
// CommitHighScoresPostRace (NotifyTheRaceIsOver 0x800b87ec) with MaybeAddTrackHighScore; true when
// the track record was set. On hard (career +0x348 == 2) it then checks the best-time / drift-score
// magazine tasks against the track's presets (magazine.c).
bool hs_commit_post_race(int type, int track, int dir, int laps, const HsRaceResult* r);
// CommitHighScoresPauseQuit (NotifyExitRaceToFrontend 0x800b8ad4, quit from the pause menu).
void hs_commit_pause_quit(void);
int hs_stat(int off);          // a counter above
float hs_distance(void);       // +0xa00
float hs_win_percentage(void); // GetWinPercentage 0x800b71ac: wins / starts, 0 with no starts
// FECareerManager::IsCarUnlocked 0x801b6e44 (PC 0x5a1630) on the career state `career`
// (up->state + UP_S_CAREER): unlocked when no event rewards car `carHash` (EventDesc::IsCarAReward:
// the reward triples at +0x38, {u32 kind, u32 value, u32}, kind 2 a car, their count at +0x74),
// else when the first event that does is won (GetEventState, career +0x34c + i, == 2).
// cFrontendDatabase::IsUnlockEverythingEnabled and the PC's custom event (career +0x88b0) are
// not in the port: off and none, as in a game without the cheat.
bool career_is_car_unlocked(const u8* career, u32 carHash);
// FECareerManager::IsUpgradeUnlocked 0x801b6cd0 (without its IsUnlockEverythingEnabled check, which
// the caller makes): the first event rewarding upgrade `type` at `level` (reward {0, type, level})
// unlocks it once won (state 2); unlocked when no event rewards it.
bool career_is_upgrade_unlocked(const u8* career, int type, int level);
// FECareerManager::IsTrackUnlocked 0x801b6ee8 (without its IsUnlockEverythingEnabled check, which
// the caller makes): the first event with EventDesc::IsTrackAReward 0x801b5754 (a reward
// {3, track, direction}) unlocks the track that way once won (state 2); unlocked when no event
// rewards it.
bool career_is_track_unlocked(const u8* career, int track, int dir);

// ---- The career's event flow (FECareerManager, GC Speed.elf; TASKS.md #66) ----
#define CAREER_MAP_SLOTS 12  // FEEventMap 0x801b6060: 12 event numbers
#define CAREER_EVENTS 256    // GetMaxNumberOfEvents
// FindEventDescription 0x801b450c: event i's record (PC layout, 0x14c bytes), NULL for none.
const u8* career_event_desc(int i);
// GetEventState 0x801b6f94: career +0x34c + i (0 hidden, 1 on the map, 2 won, 3 entered, 4
// declined, 5 lost); 0 for an event with no record.
int career_event_state(const u8* career, int i);
// CommitEnterEvent 0x801b64a4 / CommitWinEvent 0x801b65d8 (returns the purse) / CommitLoseEvent
// 0x801b67a4 / CommitDeclineEvent 0x801b6820.
void career_commit_enter(u8* career, int i);
int career_commit_win(u8* career, int i);
void career_commit_lose(u8* career, int i);
void career_commit_decline(u8* career, int i);
// RecalculateMapState 0x801b6a38, and GetEventMap 0x801b7840 without the safety event: the events
// on the map, in number order, into out[]; returns their count.
void career_recalculate_map_state(u8* career);
int career_get_event_map(u8* career, int out[CAREER_MAP_SLOTS]);
// The safety event's step of GetEventMap (main.c: CalculateIfSafetyEventRequired, AddSafetyEvent,
// TouchupSafetyEvent), run between RecalculateMapState and the map's collection.
void career_set_safety_hook(void (*fn)(u8* career));
// GetNumberOfEventsCompleted 0x801b7404 (out of 0x6f on the map screen).
int career_events_completed(const u8* career);
// GetRank 0x801b6bc8: -1 when no ranking event of category `cat` is won.
int career_get_rank(const u8* career, int cat);
// CommitChooseCareerCar 0x801b7a78: pays for car type `type` and makes it the career car.
bool career_commit_choose_car(u8* career, int type);
// FECareerManager::Reset 0x801b6128 (MU_UG_Explained's accept).
void career_reset_public(u8* career);
