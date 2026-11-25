/* NFSUG-3DS trackinfo.h -- new for UG1 (TASKS.md #67): the TrackInfo table the Quick Race screens
 * list tracks from.
 *
 * Retail (GC Speed.elf): LoaderTrackInfo 0x8003e034 takes GLOBALB chunk 0x00034201 as an array of
 * 0xfc-byte records, count = size / 0xfc (r13-0x7a14; the table r13-0x7a18). The GC swaps the
 * fields it uses from the PC data's little-endian; the port reads the PC bytes in place.
 * GetTrackInfo 0x8003dfc0 (a linear search on +0x6c), GetNthTrackInfo 0x8003e000,
 * cFrontendDatabase::IsTrackAvailableForRaceType 0x800b826c, GetNumTracksAvailableForRaceType
 * 0x800b84a8.
 *
 * The record (the fields LoaderTrackInfo swaps, and what reads them):
 *   +0x00 char[0x40]  the track's display name ("DT1 - Olympic Square"; PC GLOBALB has 31 records)
 *   +0x40 char[0x29]  its region: the world stream the race loads ("L1RA" .. "L1RE", "L1RX" the
 *                     test track; checked against the PC GLOBALB)
 *   +0x69 s8          point-to-point: 1 on the sprints and drags (RaceParameters +0x2c; Race::
 *                     FigureOutBoundaries 0x80035ed4 gives those a finish line apart from the start)
 *   +0x6c s16         the track number (1001.. circuits, 1102.. sprints, 1201.. drags, 1301..
 *                     drifts, 1099 the test track); +0x6e the same number again
 *   +0x70 u32         a hash
 *   +0x74 u32         the race types it serves (IsTrackAvailableForRaceType's masks, TI_USE_*)
 *   +0x78 u32         its length in metres (RedrawHeader's TrackLength)
 *   +0x7c / +0x80     float: the record time forward / reverse, in milliseconds
 *   +0x84 / +0x88     u32: the drift record score forward / reverse
 *   +0x8c bVector2, +0x94 u32, +0x98..+0x9c s16 x3, +0xa0 u32 the sort group (SortTrackList),
 *   +0xa4 u32, +0xa8 s16, +0xb8..+0xbc s16, +0xcc / +0xd4 u32 pairs (not used by the front end).
 */
#pragma once
#include <3ds.h>
#include <stdbool.h>

#define TI_RECORD_SIZE 0xfc
#define TI_CHUNK       0x00034201u

// eRaceType (GC DAT_8033c508).
enum {
	QR_CIRCUIT = 0,
	QR_SPRINT = 1,
	QR_LAPKO = 2,
	QR_FREERUN = 3,
	QR_TOURNAMENT = 4,
	QR_DRAG = 5,
	QR_DRIFT = 6,
	QR_RACE_TYPES = 7
};

// The usage flags (+0x74) IsTrackAvailableForRaceType tests per race type.
#define TI_USE_CIRCUIT    0x01u
#define TI_USE_DRAG       0x02u
#define TI_USE_SPRINT     0x04u
#define TI_USE_DRIFT      0x08u
#define TI_USE_FREERUN    0x10u
#define TI_USE_TOURNAMENT 0x20u
#define TI_USE_LAPKO      0x40u

// LoaderTrackInfo on GLOBALB (resident): finds chunk 0x34201 inside the nested chunks. False (no
// tracks) when it is missing.
bool ti_init(const u8* globalB, u32 len);
int ti_count(void);
// GetNthTrackInfo: NULL out of range.
const u8* ti_nth(int n);
// GetTrackInfo: the record whose +0x6c is `track`, or NULL.
const u8* ti_get(int track);

int ti_number(const u8* ti);              // +0x6c
const char* ti_name(const u8* ti);        // +0x00
const char* ti_region(const u8* ti);      // +0x40, the stream ("L1RA")
int ti_point_to_point(const u8* ti);      // (s8) +0x69
u32 ti_flags(const u8* ti);               // +0x74
u32 ti_length(const u8* ti);              // +0x78, metres
float ti_record_ms(const u8* ti, int dir);  // +0x7c forward, +0x80 reverse
u32 ti_drift_score(const u8* ti, int dir);  // +0x84 forward, +0x88 reverse
u32 ti_sort_group(const u8* ti);          // +0xa0
// NFSUG-3DS (#63): the track map. Float 0 the x offset (+0x8c), 1 the y offset (+0x90), 2 the
// scale (+0x94), in GetCarUVPosition; angle 0 the map rotation (+0x98), 1 the start marker
// (+0x9a), 2 the finish marker (+0x9c), in TrackMap::Render 0x8019e6d4.
float ti_map_float(const u8* ti, int which);
u16 ti_map_angle(const u8* ti, int which);

// NFSUG-3DS (Cars): SetCurrentSunInfo 0x801659d0 (SunTrackLoader passes TrackInfo +0x70): the
// SunInfo record (GLOBALB chunk 0x34202) named by the track's +0x70 hash, if it is type 2; the
// position sh_Setup 0x80171598 lights the car shadow from (+0x2c..+0x34). False: no sun (sh_Setup
// then uses (-16384, 0, 7000)).
bool ti_sun_position(const u8* ti, float pos[3]);

// IsTrackAvailableForRaceType 0x800b826c: the track's flags & the race type's mask (0 when no such
// track or race type).
u32 ti_available(int track, int raceType);
// GetNumTracksAvailableForRaceType 0x800b84a8.
int ti_num_available(int raceType);
