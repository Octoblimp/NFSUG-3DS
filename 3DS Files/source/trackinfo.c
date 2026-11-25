/* NFSUG-3DS trackinfo.c -- new for UG1 (TASKS.md #67): the TrackInfo table. See trackinfo.h. */
#include "trackinfo.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "dbglog.h"

static const u8* s_table; // r13-0x7a18
static int s_count;       // r13-0x7a14
// LoaderSun 0x80165770: chunk 0x34202's SunInfo records (0x110 bytes each, from the chunk's
// header + 0x17 rounded down to 16 -- the PC file keeps that alignment), r13-0x6d28 / -0x6d24.
static const u8* s_sun;
static int s_sunCount;
#define SUN_CHUNK  0x00034202u
#define SUN_RECORD 0x110

static void tlog(const char* fmt, ...) {
	char b[200];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	dbglog_line("trackinfo: ", b);
}

static u32 rd32(const u8* p) {
	return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static const u8* find_chunk(const u8* d, u32 o, u32 end, u32 want, u32* size, int depth) {
	while (o + 8 <= end) {
		const u32 id = rd32(d + o), n = rd32(d + o + 4);
		if (o + 8 + n > end)
			break;
		if (id == want) {
			*size = n;
			return d + o + 8;
		}
		if ((id & 0x80000000u) && depth < 4) {
			const u8* r = find_chunk(d, o + 8, o + 8 + n, want, size, depth + 1);
			if (r)
				return r;
		}
		o += 8 + n;
	}
	return NULL;
}

bool ti_init(const u8* globalB, u32 len) {
	s_table = NULL;
	s_count = 0;
	u32 size = 0;
	const u8* c = globalB ? find_chunk(globalB, 0, len, TI_CHUNK, &size, 0) : NULL;
	if (!c) {
		tlog("GLOBALB has no chunk 0x34201 -- no tracks");
		return false;
	}
	s_table = c;
	s_count = (int)(size / TI_RECORD_SIZE);
	s_sun = NULL;
	s_sunCount = 0;
	u32 sunSize = 0;
	const u8* sc = find_chunk(globalB, 0, len, SUN_CHUNK, &sunSize, 0);
	if (sc) {
		const u32 hdr = (u32)(sc - 8 - globalB);
		const u32 a = (hdr + 0x17) & ~0xfu;
		const u32 skip = a - (hdr + 8);
		if (sunSize >= skip) {
			s_sun = globalB + a;
			s_sunCount = (int)((sunSize - skip) / SUN_RECORD);
		}
	}
	tlog("LoaderSun: %d SunInfo records", s_sunCount);
	char list[400];
	int n = 0;
	list[0] = 0;
	for (int i = 0; i < s_count && n < (int)sizeof(list) - 16; i++)
		n += snprintf(list + n, sizeof(list) - (size_t)n, " %d/%lx", ti_number(ti_nth(i)),
		              (unsigned long)ti_flags(ti_nth(i)));
	tlog("LoaderTrackInfo: %d records (track/usage):%s", s_count, list);
	return true;
}

int ti_count(void) {
	return s_count;
}

const u8* ti_nth(int n) {
	return s_table && n >= 0 && n < s_count ? s_table + n * TI_RECORD_SIZE : NULL;
}

const u8* ti_get(int track) {
	for (int i = 0; i < s_count; i++)
		if (ti_number(s_table + i * TI_RECORD_SIZE) == track)
			return s_table + i * TI_RECORD_SIZE;
	return NULL;
}

int ti_number(const u8* ti) {
	return (s16)(ti[0x6c] | ti[0x6d] << 8);
}

const char* ti_name(const u8* ti) {
	return (const char*)ti;
}

const char* ti_region(const u8* ti) {
	return (const char*)ti + 0x40;
}

int ti_point_to_point(const u8* ti) {
	return (s8)ti[0x69];
}

u32 ti_flags(const u8* ti) {
	return rd32(ti + 0x74);
}

u32 ti_length(const u8* ti) {
	return rd32(ti + 0x78);
}

float ti_record_ms(const u8* ti, int dir) {
	const u32 v = rd32(ti + (dir ? 0x80 : 0x7c));
	float f;
	memcpy(&f, &v, 4);
	return f;
}

u32 ti_drift_score(const u8* ti, int dir) {
	return rd32(ti + (dir ? 0x88 : 0x84));
}

u32 ti_sort_group(const u8* ti) {
	return rd32(ti + 0xa0);
}

u32 ti_available(int track, int raceType) {
	static const u32 mask[QR_RACE_TYPES] = { TI_USE_CIRCUIT, TI_USE_SPRINT, TI_USE_LAPKO, TI_USE_FREERUN,
	                                         TI_USE_TOURNAMENT, TI_USE_DRAG, TI_USE_DRIFT };
	const u8* ti = ti_get(track);
	if (!ti || raceType < 0 || raceType >= QR_RACE_TYPES)
		return 0;
	return ti_flags(ti) & mask[raceType];
}

int ti_num_available(int raceType) {
	int n = 0;
	for (int i = 0; i < s_count; i++)
		if (ti_available(ti_number(ti_nth(i)), raceType))
			n++;
	return n;
}

// NFSUG-3DS (#63): the map fields TrackMap reads (its ctor 0x8019e394, GetCarUVPosition, Render).
float ti_map_float(const u8* ti, int which) {
	const u32 v = rd32(ti + 0x8c + 4 * (which < 0 ? 0 : which > 2 ? 2 : which));
	float f;
	memcpy(&f, &v, 4);
	return f;
}

u16 ti_map_angle(const u8* ti, int which) {
	const u8* p = ti + 0x98 + 2 * (which < 0 ? 0 : which > 2 ? 2 : which);
	return (u16)(p[0] | p[1] << 8);
}

static float rdf(const u8* p) {
	const u32 v = rd32(p);
	float f;
	memcpy(&f, &v, 4);
	return f;
}

bool ti_sun_position(const u8* ti, float pos[3]) {
	if (!ti || !s_sun)
		return false;
	const u32 want = rd32(ti + 0x70);
	if (!want)
		return false;
	const u8* hit = NULL;
	for (int i = 0; i < s_sunCount; i++)
		if (rd32(s_sun + i * SUN_RECORD + 4) == want)
			hit = s_sun + i * SUN_RECORD;  // SetCurrentSunInfo keeps the last match
	if (!hit || rd32(hit) != 2)
		return false;
	for (int k = 0; k < 3; k++)
		pos[k] = rdf(hit + 0x2c + 4 * k);
	return true;
}
