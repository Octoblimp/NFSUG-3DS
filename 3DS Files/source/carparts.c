/* NFSUG-3DS carparts.c -- new for UG1 (TASKS.md #93): the car part database. See carparts.h. */
#include "carparts.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "dbglog.h"

#define CHUNK_DB      0x80034602u
#define CHUNK_HEADER  0x00034603u
#define CHUNK_PARTS   0x00034604u
#define CHUNK_ATTRS   0x00034605u
#define CHUNK_STRINGS 0x00034606u

static const CarPart* s_parts;
static int s_nParts;
static const CarPartAttribute* s_attrs;
static u32 s_nAttrs;
static const char* s_strings;
static u32 s_stringsLen;

static void dbg_log(const char* fmt, ...) {
	char b[200];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	dbglog_line("", b);
}

static u32 rd32(const u8* p) {
	return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

// bStringHash 0x8016c3c4.
static u32 b_string_hash(const char* s) {
	u32 h = 0xFFFFFFFFu;
	for (; *s; s++)
		h = (u8)*s + h * 33u;
	return h;
}

u32 cp_hash(const char* s) {
	return b_string_hash(s);
}

u32 cp_hash_seeded(const char* s, u32 h) {
	for (; *s; s++)
		h = (u8)*s + h * 33u;
	return h;
}

bool cp_init(const u8* d, u32 len) {
	s_parts = NULL;
	s_nParts = 0;
	for (u32 o = 0; o + 8 <= len;) {
		const u32 id = rd32(d + o), size = rd32(d + o + 4);
		if (o + 8 + size > len)
			break;
		if (id == CHUNK_DB) {
			const u8 *hdr = NULL, *parts = NULL;
			u32 nParts = 0, partsLen = 0;
			for (u32 k = o + 8; k + 8 <= o + 8 + size;) {
				const u32 kid = rd32(d + k), ks = rd32(d + k + 4);
				const u8* p = d + k + 8;
				if (kid == CHUNK_HEADER) hdr = p;
				else if (kid == CHUNK_PARTS) { parts = p; partsLen = ks; }
				else if (kid == CHUNK_ATTRS) { s_attrs = (const CarPartAttribute*)p; s_nAttrs = ks / 8; }
				else if (kid == CHUNK_STRINGS) { s_strings = (const char*)p; s_stringsLen = ks; }
				k += 8 + ks;
			}
			if (!hdr || !parts || !s_attrs || !s_strings || ((uintptr_t)parts & 3) ||
			    ((uintptr_t)s_attrs & 3)) {
				dbg_log("carparts: GLOBALB's part database is incomplete or misaligned");
				return false;
			}
			// The header: +0x10 the number of parts, +0x18 of attributes (LoaderCarInfo).
			nParts = rd32(hdr + 0x10);
			if (nParts * sizeof(CarPart) > partsLen || rd32(hdr + 0x18) > s_nAttrs) {
				dbg_log("carparts: header counts %lu/%lu past the chunks", (unsigned long)nParts,
				        (unsigned long)rd32(hdr + 0x18));
				return false;
			}
			s_nAttrs = rd32(hdr + 0x18);
			s_parts = (const CarPart*)parts;
			s_nParts = (int)nParts;
			dbg_log("carparts: %d parts, %lu attributes", s_nParts, (unsigned long)s_nAttrs);
			return true;
		}
		o += 8 + size;
	}
	dbg_log("carparts: GLOBALB has no part database (0x%08lx)", (unsigned long)CHUNK_DB);
	return false;
}

int cp_count(void) {
	return s_nParts;
}

// ScanHashTableKey32 0x8015aec0: binary search on the sorted car type, then back to the first.
static int scan_car(u32 car) {
	int lo = 0, hi = s_nParts - 1;
	while (lo <= hi) {
		const int mid = (lo + hi) / 2;
		const u32 k = s_parts[mid].carType;
		if (k > car) hi = mid - 1;
		else if (k < car) lo = mid + 1;
		else {
			int n = mid;
			while (n > 0 && s_parts[n - 1].carType == car)
				n--;
			return n;
		}
	}
	return -1;
}

const CarPart* cp_get_part(u32 car, int slot, u32 part, const CarPart* after, u32 level) {
	int i;
	if (!s_parts)
		return NULL;
	if (after) {
		if (after < s_parts || after >= s_parts + s_nParts)
			return NULL;
		i = (int)(after - s_parts) + 1;
	} else if (car) {
		if ((i = scan_car(car)) < 0)
			return NULL;
	} else
		i = 0;
	for (; i < s_nParts; i++) {
		const CarPart* p = &s_parts[i];
		if (car && p->carType != car)
			return NULL; // retail stops at the end of the car type's run
		if ((slot == CP_ANY_SLOT || p->slot == slot) && (!part || p->hash == part) &&
		    (level == CP_ANY_LEVEL || p->level == level))
			return p;
	}
	return NULL;
}

static const char* string_at(u32 off) {
	return off < s_stringsLen ? s_strings + off : "";
}

const char* cp_name(const CarPart* p) {
	return p ? string_at(p->nameOff) : "";
}

// GetAttribute 0x80188550 over the applied list (+0x14, count +0x1c): attr 0 matches any.
static const CarPartAttribute* first_attr(const CarPart* p, u32 attr) {
	if (!p || p->nAttrs <= 0 || p->attrs + (u32)p->nAttrs > s_nAttrs)
		return NULL;
	for (int i = 0; i < p->nAttrs; i++) {
		const CarPartAttribute* a = &s_attrs[p->attrs + i];
		if (!attr || a->hash == attr)
			return a;
	}
	return NULL;
}

u32 cp_attr(const CarPart* p, u32 attr, u32 dflt) {
	const CarPartAttribute* a = first_attr(p, attr);
	return a ? a->value : dflt;
}

bool cp_has_attr(const CarPart* p, u32 attr) {
	return first_attr(p, attr) != NULL;
}

const char* cp_attr_string(const CarPart* p, u32 attr, const char* dflt) {
	const CarPartAttribute* a = first_attr(p, attr);
	return a ? string_at(a->value) : dflt;
}

const CarPart* cp_find_vinyl(u32 h) {
	for (const CarPart* p = cp_get_part(0, 0x1f, 0, NULL, CP_ANY_LEVEL); p;
	     p = cp_get_part(0, 0x1f, 0, p, CP_ANY_LEVEL))
		if (cp_attr(p, CP_ATTR_VINYL_NAME, 0) == h)
			return p;
	return NULL;
}

const CarPart* cp_preset_part(u32 carHash, u32 slot, u32 h, bool* set) {
	*set = slot != 0x13 && slot < 0x79;
	// The paints (BASE_PAINT, PAINT_*, VINYL_COLOURn_m): car type 0x23 (no car), slot 0x1e.
	if (slot == 0x1e || (slot >= 0x26 && slot <= 0x39))
		return h ? cp_get_part(0, 0x1e, h, NULL, CP_ANY_LEVEL) : NULL;
	if (slot >= 0x1f && slot <= 0x22) // VINYL_LAYER0..3
		return cp_find_vinyl(h);
	if (slot >= 0x3b && slot < 0x3b + 0x38) // the DECAL_*_TEXn: slot 0x3a DECAL_TEX
		return h ? cp_get_part(0, 0x3a, h, NULL, CP_ANY_LEVEL) : NULL;
	if (slot == 6 && !h)
		return NULL;
	if (slot == 0x12) // PC only (Speed.exe 0x4b2897): the plates are car type "PLATES"
		return cp_get_part(CP_CAR_PLATES, 0x12, h, NULL, CP_ANY_LEVEL);
	const char* fallback = NULL;
	if (slot == 0x11) { // WHEEL: the shared "WHEELS" first, then the car's own
		const CarPart* p = cp_get_part(b_string_hash("WHEELS"), 0x11, h, NULL, CP_ANY_LEVEL);
		if (p)
			return p;
	} else if (slot == 0xf) fallback = "EXHAUST";
	else if (slot == 0x73) fallback = "WINDOW_TINTS";
	else if (slot == 0x10) fallback = "BRAKES";
	else if (slot == 0x74) fallback = "NEON";
	const CarPart* p = cp_get_part(carHash, (int)slot, h, NULL, CP_ANY_LEVEL);
	if (!p && fallback)
		p = cp_get_part(b_string_hash(fallback), (int)slot, h, NULL, CP_ANY_LEVEL);
	return p;
}

static const char* const k_slotNames[] = {
	"BASE", "FRONT_BUMPER", "REAR_BUMPER", "LEFT_SIDE_MIRROR", "RIGHT_SIDE_MIRROR", "BODY",
	"WIDE_BODY", "ROOF", "HOOD", "TRUNK", "SKIRT", "SPOILER", "ENGINE", "HEADLIGHT", "BRAKELIGHT",
	"EXHAUST", "BRAKE", "WHEEL", "LICENSE_PLATE", "DECAL_HOOD", "DECAL_FRONT_WINDOW",
	"DECAL_REAR_WINDOW", "DECAL_LEFT_DOOR", "DECAL_RIGHT_DOOR", "DECAL_LEFT_QUARTER",
	"DECAL_RIGHT_QUARTER", "WIDEBODY_DECAL_LEFT_DOOR", "WIDEBODY_DECAL_RIGHT_DOOR",
	"WIDEBODY_DECAL_LEFT_QUARTER", "WIDEBODY_DECAL_RIGHT_QUARTER", "BASE_PAINT", "VINYL_LAYER0",
	"VINYL_LAYER1", "VINYL_LAYER2", "VINYL_LAYER3", "VINYL_HOOD", "VINYL_SPOILER", "PAINT_ENGINE",
	"PAINT_SPOILER", "PAINT_BRAKE", "PAINT_EXHAUST", "PAINT_RIM",
};

const char* cp_slot_name(int slot) {
	static char buf[24];
	if (slot >= 0 && slot < (int)(sizeof k_slotNames / sizeof *k_slotNames))
		return k_slotNames[slot];
	if (slot >= 42 && slot < 58)
		snprintf(buf, sizeof buf, "VINYL_COLOUR%d_%d", (slot - 42) / 4, (slot - 42) % 4);
	else if (slot == 58)
		return "DECAL_TEX";
	else if (slot >= 59 && slot < 115) {
		static const char* const z[] = { "HOOD", "FRONT_WINDOW", "REAR_WINDOW", "LEFT_DOOR",
		                                 "RIGHT_DOOR", "LEFT_QUARTER", "RIGHT_QUARTER" };
		snprintf(buf, sizeof buf, "DECAL_%s_TEX%d", z[(slot - 59) / 8], (slot - 59) % 8);
	} else if (slot >= 115 && slot < 120) {
		static const char* const t[] = { "WINDOW_TINT", "NEON", "CV", "WHEEL_MANUFACTURER", "MISC" };
		return t[slot - 115];
	} else
		snprintf(buf, sizeof buf, "%d", slot);
	return buf;
}

void cp_update_parts_enabled(const char* carName, u32 carHash, const CarPart* ride[CP_NUM_SLOTS],
                             const CarPart* preview, u8 en[CP_NUM_SLOTS]) {
	enum { ATTR_DISABLE = 0xE80A3B62u };
	memset(en, 1, CP_NUM_SLOTS);
	for (int s = 0; s < CP_NUM_SLOTS; s++) {
		const CarPart* p = ride[s];
		// Each 0xe80a3b62 attribute names a slot (bStringHash of its CarPartIDNames name) to turn
		// off; the hoods' DECAL_HOOD is the only one in the PC data.
		if (p && p->nAttrs > 0 && p->attrs + (u32)p->nAttrs <= s_nAttrs)
			for (int i = 0; i < p->nAttrs; i++) {
				const CarPartAttribute* a = &s_attrs[p->attrs + i];
				if (a->hash != ATTR_DISABLE)
					continue;
				for (int id = 0; id < CP_NUM_SLOTS; id++)
					if (b_string_hash(cp_slot_name(id)) == a->value) {
						en[id] = 0;
						break;
					}
			}
		if (s == 0x11 && preview &&
		    (preview->slot == 0x10 || (preview->slot == 0x1e && preview->x0c == b_string_hash("CALIPER"))))
			en[0x11] = 0;
		if (s == 8) {
			// The engine shows only without a hood, or while the garage previews an engine part
			// or a HOSE paint (which takes the hood and its decal off).
			if (!p || !en[8]) {
				if (ride[0xc])
					en[0xc] = 1;
			} else if (preview && ((preview->slot == 0xc && preview->level != 0) ||
			                       (preview->slot == 0x1e && preview->x0c == b_string_hash("HOSE")))) {
				en[8] = 0;
				en[0x13] = 0;
				en[0xc] = 1;
			} else if (ride[0xc])
				en[0xc] = 0;
		}
		if (s == 6) {
			static const int kit[] = { 1, 2, 10, 5 };
			if (!p) {
				en[6] = 0;
				for (int k = 0; k < 4; k++) {
					en[kit[k]] = 1;
					en[0x16 + k] = 1;
					en[0x1a + k] = 0;
				}
			} else {
				static const char* const decal[] = { "DECAL_LEFT_DOOR_RECT_MEDIUM",
					"DECAL_RIGHT_DOOR_RECT_MEDIUM", "DECAL_LEFT_QUARTER_RECT_MEDIUM",
					"DECAL_RIGHT_QUARTER_RECT_MEDIUM" };
				char b[128];
				snprintf(b, sizeof b, "%s_WIDE%d_", carName, p->group);
				const u32 seed = b_string_hash(b);
				for (int k = 0; k < 4; k++)
					ride[0x1a + k] = cp_get_part(carHash, 0x1a + k, cp_hash_seeded(decal[k], seed), NULL,
					                             CP_ANY_LEVEL);
				en[6] = 1;
				for (int k = 0; k < 4; k++) {
					en[kit[k]] = 0;
					en[0x16 + k] = 0;
					en[0x1a + k] = 1;
				}
			}
		}
	}
}

bool cp_resolve_preset(const u8* d, u32 len, const char* preset, char car[32],
                       const CarPart* out[CP_NUM_SLOTS]) {
	enum { RECORD = 0x408 };
	for (u32 o = 0; o + 8 <= len;) {
		const u32 id = rd32(d + o), size = rd32(d + o + 4);
		if (o + 8 + size > len)
			break;
		if (id == 0x30220) {
			for (u32 r = o + 8; r + RECORD <= o + 8 + size; r += RECORD) {
				if (strncmp((const char*)d + r + 0x28, preset, 32))
					continue;
				memcpy(car, d + r + 8, 32);
				car[31] = 0;
				const u32 carHash = b_string_hash(car);
				for (int i = 0; i < CP_NUM_SLOTS; i++)
					out[i] = NULL; // RideInfo::Init 0x80188e54 clears the part table
				for (u32 k = 0x48; k < RECORD; k += 8) {
					bool set;
					const u32 slot = rd32(d + r + k), h = rd32(d + r + k + 4);
					const CarPart* p = cp_preset_part(carHash, slot, h, &set);
					if (set && slot < CP_NUM_SLOTS)
						out[slot] = p;
				}
				// SetPart runs UpdatePartsEnabled after each part; once at the end leaves the
				// same parts (it reads only the ride, and its last word on 0x1a..0x1d is slot 6's).
				u8 en[CP_NUM_SLOTS];
				cp_update_parts_enabled(car, carHash, out, NULL, en);
				return true;
			}
		}
		o += 8 + size;
	}
	return false;
}

void cp_signature(const CarPart* const parts[CP_NUM_SLOTS], int* n, u32* sum) {
	*n = 0;
	*sum = 0;
	for (int i = 0; i < CP_NUM_SLOTS; i++)
		if (parts[i]) {
			++*n;
			*sum += (u32)(i + 1) * (u32)(parts[i] - s_parts + 1);
		}
}

// CarPartDatabase's car type hashes, which a car config's +0x88 bytes index (Speed.elf 0x802bb5b0;
// Speed.exe 0x6fb730 holds the same 29). 0x19 "NEON" is the neon lights' car type; it shares its
// hash with the Dodge Neon at 0x01.
static const u32 k_configCarTypes[] = {
	0x02CA04DF, 0x0019DD0F, 0x545AEC60, 0x03B8C48A, 0x7502DA84, 0x03A506B4, 0x0019618C, 0x0000DB7C,
	0xC08C8757, 0x6911F794, 0xC322F889, 0x0290C04D, 0x04FD0522, 0x000AC6D1, 0x0000DC00, 0x72B2E513,
	0x00163087, 0x79AEBFEC, 0x03455D6B, 0x0150FB80, 0xBE48375E, 0x83347C07, 0xA5B28001, 0x7C1A7208,
	0x52EB02F7, 0x0019DD0F, 0x7326CF08, 0x00009287, 0x15269AEF,
};

// GLOBALB's CarTypeInfo records (chunk 0x34600, 0xc90 each, after the chunk's alignment pad of
// size % 0xc90 bytes): the first whose u32 at `field` is `v`, or NULL.
static const u8* car_type_info_where(const u8* d, u32 len, u32 field, u32 v) {
	enum { CHUNK_CAR_TYPE_INFO = 0x34600, CTI_SIZE = 0xc90 };
	for (u32 o = 0; o + 8 <= len;) {
		const u32 id = rd32(d + o), size = rd32(d + o + 4);
		if (o + 8 + size > len)
			break;
		if (id == CHUNK_CAR_TYPE_INFO)
			for (u32 r = o + 8 + size % CTI_SIZE; r + CTI_SIZE <= o + 8 + size; r += CTI_SIZE)
				if (rd32(d + r + field) == v)
					return d + r;
		o += 8 + size;
	}
	return NULL;
}

const u8* cp_car_type_info(const u8* d, u32 len, u32 h) {
	return car_type_info_where(d, len, 0xd0, h);
}

const u8* cp_car_type_info_at(const u8* d, u32 len, int type) {
	return type < 0 ? NULL : car_type_info_where(d, len, 0xc50, (u32)type);
}

bool cp_car_type_name(const u8* d, u32 len, u32 h, char car[32]) {
	const u8* r = cp_car_type_info(d, len, h);
	if (!r)
		return false;
	memcpy(car, r, 32);
	car[31] = 0;
	return true;
}

int cp_config_car_type_index(u32 carHash) {
	// PresetCarSlot::FillWithRide 0x800b9b2c: the first of `hashes`' 0x20 words (29 hashes, then
	// zeros) equal to the part's car type, 0 when none is.
	const int n = (int)(sizeof k_configCarTypes / sizeof k_configCarTypes[0]);
	for (int k = 0; k < 0x20; k++)
		if ((k < n ? k_configCarTypes[k] : 0u) == carHash)
			return k;
	return 0;
}

void cp_fill_config(u8* cfg, const char* carName, const CarPart* const ride[CP_NUM_SLOTS]) {
	// PresetCarSlot::FillWithRide 0x800b9b2c: +0x08 bStringHash(GetCarTypeName), then for each of
	// the 0x78 slots its part's car type index (+0x88), slot (+0x10) and hash (+0x100), all zero
	// for no part; +0x00 = 1.
	const u32 h = cp_hash(carName);
	memcpy(cfg + 8, &h, 4);
	for (int s = 0; s < CP_NUM_SLOTS; s++) {
		const CarPart* q = ride[s];
		cfg[0x88 + s] = q ? (u8)cp_config_car_type_index(q->carType) : 0;
		cfg[0x10 + s] = q ? (u8)q->slot : 0;
		const u32 ph = q ? q->hash : 0;
		memcpy(cfg + 0x100 + 4 * s, &ph, 4);
	}
	const u32 one = 1;
	memcpy(cfg, &one, 4);
}

bool cp_resolve_config(const u8* globalB, u32 globalBLen, const u8* cfg, int player, char car[32],
                       const CarPart* out[CP_NUM_SLOTS], u32* skinHash, u32* wheelHash) {
	// GetCarTypeInfo(+0x08) 0x80188aec. GC: NULL (and a crash) for an unknown car type; PC
	// (inlined in 0x4ac5a0): the first CarTypeInfo. PORT: refuse it instead.
	if (!cp_car_type_name(globalB, globalBLen, rd32(cfg + 8), car))
		return false;
	// RideInfo::Init 0x80188e54 clears the part table; then slot i takes GetCarPart(car type
	// [+0x88 + i], slot +0x10 + i, hash +0x100 + 4i, 0, any level) when its hash is set, else no
	// part (SetPart 0x8018a064 either way).
	for (int i = 0; i < CP_NUM_SLOTS; i++) {
		const u32 h = rd32(cfg + 0x100 + 4 * i);
		const int t = (s8)cfg[0x88 + i];
		out[i] = h && t >= 0 && t < (int)(sizeof k_configCarTypes / sizeof k_configCarTypes[0])
		             ? cp_get_part(k_configCarTypes[t], (s8)cfg[0x10 + i], h, NULL, CP_ANY_LEVEL)
		             : NULL;
	}
	u8 en[CP_NUM_SLOTS];
	cp_update_parts_enabled(car, b_string_hash(car), out, NULL, en);
	// "DUMMY_SKIN%d" / "DUMMY_WHEEL%d" (0x8027400c / 0x8027401c): 2 for player 1, else 1.
	*skinHash = b_string_hash(player == 1 ? "DUMMY_SKIN2" : "DUMMY_SKIN1");
	*wheelHash = b_string_hash(player == 1 ? "DUMMY_WHEEL2" : "DUMMY_WHEEL1");
	return true;
}

// BuildRideInfoFromPreset by the preset name's bStringHash (an EventDesc's +0xd0 and its opponents'
// +0x0c keep the hash, not the name).
bool cp_resolve_preset_hash(const u8* d, u32 len, u32 hash, char car[32], const CarPart* out[CP_NUM_SLOTS]) {
	enum { RECORD = 0x408 };
	for (u32 o = 0; o + 8 <= len;) {
		const u32 id = rd32(d + o), size = rd32(d + o + 4);
		if (o + 8 + size > len)
			break;
		if (id == 0x30220) {
			for (u32 r = o + 8; r + RECORD <= o + 8 + size; r += RECORD) {
				char nm[33];
				memcpy(nm, d + r + 0x28, 32);
				nm[32] = 0;
				if (b_string_hash(nm) == hash)
					return cp_resolve_preset(d, len, nm, car, out);
			}
		}
		o += 8 + size;
	}
	return false;
}
