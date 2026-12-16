/* NFSUG-3DS userprofile.c -- new for UG1 (TASKS.md #90): the game state behind a profile.
 * See userprofile.h for the file, the state layout and the retail functions each part follows. */
#include "userprofile.h"
#include <stdarg.h>
#include <stdio.h>
#include <sys/stat.h>
#include <string.h>
#include <time.h>
#include "carparts.h"
#include "dbglog.h"
#include "magazine.h"
#include "pcprofile.h"
#include "rideinfo.h"
#include "trackinfo.h"
#include "unlocks.h"

UserProfile g_userProfile;

static const u8* s_globalB;
static u32 s_globalBLen;

void up_set_car_types(const u8* globalB, u32 len) {
	s_globalB = globalB;
	s_globalBLen = len;
}

// The default car (Speed.elf r13-0x6bcc, Speed.exe 0x6f1da4): 19 until the profile's config file
// changes it (PC: read and written with it, 0x5687b0 / 0x568f70). PORT: the port has no config
// file yet (#90), so it stays 19.
#define DEFAULT_CAR_TYPE 19

static void uplog(const char* fmt, ...) {
	char b[400];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	dbglog_line("UserProfile: ", b);
}

static void wr32(u8* p, u32 v) {
	p[0] = (u8)v;
	p[1] = (u8)(v >> 8);
	p[2] = (u8)(v >> 16);
	p[3] = (u8)(v >> 24);
}

static u32 rd32(const u8* p) {
	return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

// bStringHash 0x8016c3c4: seed -1, h = c + h * 33, case kept.
static u32 b_string_hash(const char* s) {
	u32 h = 0xFFFFFFFFu;
	for (; *s; s++)
		h = (u8)*s + h * 33u;
	return h;
}

// FEngHashString 0x801014b4: bVSPrintf, then bStringHash.
static u32 feng_hash_string(const char* fmt, ...) {
	char b[0x100];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	return b_string_hash(b);
}

void up_set_name(UserProfile* up, const char* name) {
	// SetProfileName 0x800b7498: clear 13 bytes, copy up to 13 (bStrNCpy), named when non-empty.
	// The unnamed default comes from a localised string (0xD87133BC/BD); the PC screen always
	// passes a name.
	memset(up->name, 0, sizeof(up->name));
	if (name && name[0]) {
		const size_t n = strnlen(name, sizeof(up->name));
		memcpy(up->name, name, n);
		up->named = true;
	} else
		up->named = false;
}

// ---- FEPlayerCarDB (state +0x0008) ---------------------------------------------------------------
// Layout from the ctor 0x800b8ed0: +0 / +4 current car handles, +8 ten PresetCarSlots of 0x338,
// +0x2038 twenty FECarConfigs of 0x348, +0x61d8 customizable count, +0x61dc sponsor cars of 16 bytes
// {u32, u32, u32, u32}, +0x62cc sponsor count.
#define CDB_PRESETS      0x8
#define CDB_PRESET_SIZE  0x338
#define CDB_CONFIGS      0x2038
#define CDB_CONFIG_SIZE  0x348
#define CDB_NUM_CUSTOM   0x61d8
#define CDB_SPONSORS     0x61dc
#define CDB_NUM_SPONSORS 0x62cc
#define CDB_MAX_SPONSORS 15

// FEPlayerCarDB::AddSponsorCar 0x800b9414.
static void cardb_add_sponsor(u8* db, u32 a, u32 b, u32 c, u32 d) {
	const u32 n = rd32(db + CDB_NUM_SPONSORS);
	u8* e = db + CDB_SPONSORS + n * 16;
	wr32(e + 0, a);
	wr32(e + 4, b);
	wr32(e + 8, c);
	wr32(e + 12, d);
	wr32(db + CDB_NUM_SPONSORS, n + 1);
}

// FEPlayerCarDB::DefaultCustomizableCars 0x800b959c (PC 0x4ac460).
static void cardb_default_customizable(u8* db) {
	for (int i = 0; i < 10; i++) {
		// GetPresetByIndex 0x800b925c: db + 8 + i * 0x338.
		u8* slot = db + CDB_PRESETS + i * CDB_PRESET_SIZE;
		const u32 h = feng_hash_string("PRESET_SLOT_%d", i);
		memset(slot, 0, CDB_PRESET_SIZE);
		wr32(slot + 4, h);
	}
	wr32(db + CDB_NUM_CUSTOM, 0);
	if (!s_globalB) {
		uplog("FEPlayerCarDB::DefaultCustomizableCars: 10 preset slots cleared; the customizable "
			  "cars -- skipped (no GLOBALB)");
		return;
	}
	// Each player's car type (CarTypeInfo +0x40 set, usage +0xc54 == 0), at most 20, gets
	// FECarConfig::SetDefaults(type, FEngHashString("CUSTOMIZABLE_%s", its name)).
	int n = 0;
	float lo = 0.0f, hi = 0.0f;
	for (int t = 0; t < 0x23; t++) {
		const u8* cti = cp_car_type_info_at(s_globalB, s_globalBLen, t);
		if (!cti || cti[0x40] == 0 || rd32(cti + 0xc54) != 0 || n >= 20)
			continue;
		char name[33];
		memcpy(name, cti, 32);
		name[32] = 0;
		u8* cfg = db + CDB_CONFIGS + n * CDB_CONFIG_SIZE;
		if (!ri_set_defaults(s_globalB, s_globalBLen, cfg, t, feng_hash_string("CUSTOMIZABLE_%s", name)))
			continue;
		float perf;
		memcpy(&perf, cfg + 0x338, 4);
		lo = n == 0 || perf < lo ? perf : lo;
		hi = n == 0 || perf > hi ? perf : hi;
		n++;
	}
	wr32(db + CDB_NUM_CUSTOM, (u32)n);
	// FindCustomizableCarByType 0x800b9054 (PC 0x4abfc0): the first config of the default car's
	// type; both current handles are its handle, else the first config's (db +0x237c).
	const u8* pick = NULL;
	for (int i = 0; i < 20 && !pick; i++) {
		const u8* cfg = db + CDB_CONFIGS + i * CDB_CONFIG_SIZE;
		const u8* cti = cp_car_type_info(s_globalB, s_globalBLen, rd32(cfg + 8));
		if (cti && (int)rd32(cti + 0xc50) == DEFAULT_CAR_TYPE)
			pick = cfg;
	}
	const u32 h = rd32(pick ? pick + 0x344 : db + CDB_CONFIGS + 0x344);
	wr32(db + 0, h);
	wr32(db + 4, h);
	uplog("FEPlayerCarDB::DefaultCustomizableCars: 10 preset slots cleared, %d cars at their stock "
		  "defaults (performance %.1f..%.1f), current car type %d%s", n, (double)lo, (double)hi,
		  DEFAULT_CAR_TYPE, pick ? "" : " (none: the first car)");
}

// FEPlayerCarDB::DefaultSponsorCars 0x800b9474 (PC 0x4ac220).
static void cardb_default_sponsors(u8* db) {
	wr32(db + CDB_NUM_SPONSORS, 0);
	cardb_add_sponsor(db, b_string_hash("ONLINE_1"), b_string_hash("ONLINE_RX7"), 8, 0xFFFFFFFFu);
	cardb_add_sponsor(db, b_string_hash("ONLINE_2"), b_string_hash("ONLINE_NEON"), 8, 0xFFFFFFFFu);
	cardb_add_sponsor(db, b_string_hash("ONLINE_3"), b_string_hash("ONLINE_CELICA"), 8, 0xFFFFFFFFu);
	// Then each style reward of type 3 (a sponsor car; LoaderStyleRewardChunk 0x801b50e8):
	// AddSponsorCar(FEngHashString("STYLE_SPONSOR_CAR_%d", i), the reward's preset (+8), 0xff, i).
	// PORT: bounded by the 15 entries the DB holds (+0x61dc .. +0x62cc).
	int n = 0;
	for (int i = 0; i < unl_style_reward_count() && rd32(db + CDB_NUM_SPONSORS) < CDB_MAX_SPONSORS; i++) {
		int type, level;
		u32 key;
		if (unl_style_reward_info(i, &type, &key, &level) && type == 3) {
			cardb_add_sponsor(db, feng_hash_string("STYLE_SPONSOR_CAR_%d", i), key, 0xff, (u32)i);
			n++;
		}
	}
	uplog("FEPlayerCarDB::DefaultSponsorCars: 3 online sponsor cars, %d style-reward sponsor cars", n);
}

// PORT: a profile the port saved before the style-reward sponsor cars were added has only the
// three online ones; the list is fixed data (DefaultSponsorCars), so it is made again.
static void cardb_repair_sponsors(u8* db) {
	const u32 n = rd32(db + CDB_NUM_SPONSORS);
	if (n > CDB_MAX_SPONSORS) {
		uplog("FEPlayerCarDB: %lu sponsor cars -- not a DB, left", (unsigned long)n);
		return;
	}
	for (u32 k = 0; k < n; k++)
		if ((s32)rd32(db + CDB_SPONSORS + k * 16 + 12) >= 0)
			return;
	for (int i = 0; i < unl_style_reward_count(); i++) {
		int type, level;
		u32 key;
		if (unl_style_reward_info(i, &type, &key, &level) && type == 3) {
			uplog("FEPlayerCarDB: no style-reward sponsor cars (a save from before them) -- PORT repair");
			cardb_default_sponsors(db);
			return;
		}
	}
}

// ---- FECareerManager (state +0x62d8) -------------------------------------------------------------
// FECareerPurchasedParts sits at +0x44c. Its vtable pointer is its last word on the GC (+0xf24) and
// its first on the PC (PC career ctor 0x5a0978: [+0x44c] = 0x6c6434), so the PC's data runs 4 bytes
// later than the GC's; the inventory offsets below are the PC's.
#define CAR_PP_VTABLE_PC 0x006c6434u

// FECareerManager::Reset 0x801b6128 (PC 0x5a0a00).
static void career_reset(u8* c) {
	wr32(c + 0x13a4, 0);
	// The career car: FECarConfig::SetDefaults(the default car, FEngHashString("CAREER_CAR")) at +0.
	if (s_globalB && ri_set_defaults(s_globalB, s_globalBLen, c, DEFAULT_CAR_TYPE,
	                                 feng_hash_string("CAREER_CAR"))) {
		float perf;
		memcpy(&perf, c + 0x338, 4);
		uplog("FECareerManager::Reset: the career car, car type %d (performance %.1f)",
			  DEFAULT_CAR_TYPE, (double)perf);
	} else
		uplog("FECareerManager::Reset: the career car -- skipped (no GLOBALB or car type %d)",
			  DEFAULT_CAR_TYPE);
	memset(c + 0x34c, 0, 0x100);
	wr32(c + 0x1374, 0);
	wr32(c + 0x1378, 0);
	wr32(c + 0x137c, 0);
	wr32(c + 0x1380, 0);
	wr32(c + 0x88b0, 0); // an owned object, deleted first when set (none in the port)
	c[0x1387] = 0;
	c[0x1386] = 0;
	c[0x1384] = c[0x1385] = 0;
	wr32(c + 0x348, 1);
	for (int k = 0; k < 0x1b; k++)
		c[0x13a8 + k * 0x454] = c[0x13a9 + k * 0x454] = 0;
	memset(c + 0x88a0, 0, 0x10);
	c[0x889f] = 0;
	memset(c + 0x8884, 0, 0x1b);
	// UnlockTeller at +0x1388: SetJustWonEvent(0) 0x801b9a30 (+4 = 0, +0 = -1), then +8..+0x18 = 0.
	wr32(c + 0x138c, 0);
	wr32(c + 0x1388, 0xFFFFFFFFu);
	wr32(c + 0x13a0, 0);
	wr32(c + 0x1390, 0);
	wr32(c + 0x1394, 0);
	wr32(c + 0x1398, 0);
	wr32(c + 0x139c, 0);
	// FECareerPurchasedParts::ResetInventory 0x801b8ba4: two memsets, two flags, SetupBrandTable
	// 0x801b8f48 (0x44 words cleared), at their PC offsets (0x5a0afd..0x5a0b2e).
	memset(c + 0x450, 0, 0xe10);
	memset(c + 0x1260, 0, 0x110);
	c[0x1370] = 0;
	c[0x1371] = 0;
	memset(c + 0x1260, 0, 0x110);
}

void up_default(UserProfile* up) {
	// PORT: the state starts from zero, the constructed state (the ctors 0x800b72e8, 0x800b8ed0,
	// 0x801b60b4 clear what they set), so a field no default sets keeps nothing from the profile
	// held before; retail overwrites them with their defaults instead.
	memset(up->state, 0, sizeof(up->state));
	wr32(up->state + UP_S_CAREER + 0x44c, CAR_PP_VTABLE_PC);
	// UserProfile::Default 0x800b756c, in its order; SetProfileName, SetAutoSave(false) (+0xef68),
	// +0xef6c = 1, the race options and the audio mode are the caller's or not in the .ugd.
	up->autoSave = false;
	wr32(up->state + UP_S_28C, 0);
	memset(up->state + UP_S_290, 0, 0x80);
	cardb_default_customizable(up->state + UP_S_CARDB);
	cardb_default_sponsors(up->state + UP_S_CARDB);
	career_reset(up->state + UP_S_CAREER);
	memset(up->state + UP_S_HISCORES, 0, 0xa50); // HighScoresDatabase::Default 0x800b7210
	wr32(up->state + UP_S_EF64, 0);
	uplog("Default: done (car DB presets, customizable cars and online sponsors, career reset, high "
		  "scores cleared)");
}

u32 up_checksum(const u8* p, int n) {
	u32 a = 1, b = 0;
	for (int i = 0; i < n; i++) {
		a = (p[i] + a) % 0xFFF1u;
		b = (b + a) % 0xFFF1u;
	}
	return b * 0x10000u + a;
}

// 0x41dc10: "<save dir>\<name>_autosave.ugd" for slot -1, "<save dir>\<name><slot>.ugd" for 0..7.
static void slot_path(const char* name, int slot, char* out, size_t cap) {
	if (slot < 0)
		snprintf(out, cap, "%s/%.13s_autosave.ugd", pcprof_dir(), name);
	else
		snprintf(out, cap, "%s/%.13s%d.ugd", pcprof_dir(), name, slot);
}

// 0x41d8a0's date field: GetTimeFormatA(LOCALE_SYSTEM_DEFAULT, TIME_NOSECONDS), " ",
// GetDateFormatA(LOCALE_SYSTEM_DEFAULT, DATE_SHORTDATE). PORT: the English (US) formats, "h:mm tt"
// and "M/d/yyyy"; the PC takes the Windows locale's, and "HH':'mm" when the game language is 2 or 4.
static void date_field(char out[UP_DATE_BYTES]) {
	memset(out, 0, UP_DATE_BYTES);
	const time_t now = time(NULL);
	const struct tm* t = gmtime(&now); // the 3DS clock is local time
	if (!t)
		return;
	const int h12 = t->tm_hour % 12 ? t->tm_hour % 12 : 12;
	char tmp[64];
	snprintf(tmp, sizeof(tmp), "%d:%02d %s %d/%d/%04d", h12, t->tm_min, t->tm_hour < 12 ? "AM" : "PM",
		t->tm_mon + 1, t->tm_mday, t->tm_year + 1900);
	memcpy(out, tmp, strnlen(tmp, UP_DATE_BYTES - 1));
}

// 0x41d8a0 (label "auto") for the autosave, PCLoadSaveScreen's save (0x417060) with the entered
// label for slots 0..7.
static bool write_slot(const UserProfile* up, int slot, const char* label);
bool up_write_autosave(const UserProfile* up) {
	return write_slot(up, -1, NULL);
}
bool up_write_slot(const UserProfile* up, int slot, const char* label) {
	return slot >= 0 && slot < UP_SLOTS && write_slot(up, slot, label ? label : "");
}
static bool write_slot(const UserProfile* up, int slot, const char* label) {
	char path[320];
	slot_path(up->name, slot, path, sizeof(path));
	FILE* f = fopen(path, "wb");
	if (!f) {
		uplog("writing \"%s\" (0x41d8a0): cannot open it", path);
		return false;
	}
	u8 v[4];
	wr32(v, UP_VERSION);
	// 0x41d8a0 writes 18 bytes from its label argument: the autosave passes the literal "auto"
	// (0x41cf40, 0x41d030), so the field is that string and the .rdata after it (Speed.exe
	// 0x6b7c58), the same in every PC autosave (checked against a real one, 2026-11-13).
	static const u8 autoField[UP_NAME_BYTES] = {'a', 'u', 't', 'o', 0, 0, 0, 0, 'P', 'E', 'R', 'T',
		0xfb, 0x21, 0x09, 0x40, 0xcd, 0xcc};
	// A slot's label: the PC copies 18 bytes from the entry's buffer; PORT: zero padded.
	u8 nameField[UP_NAME_BYTES] = { 0 };
	if (label)
		memcpy(nameField, label, strnlen(label, UP_NAME_BYTES - 1));
	else
		memcpy(nameField, autoField, sizeof(nameField));
	char date[UP_DATE_BYTES];
	date_field(date);
	u8 sum[4];
	const u32 ck = up_checksum(up->state, UP_STATE_SIZE);
	wr32(sum, ck);
	bool ok = fwrite(v, 4, 1, f) == 1 && fwrite(nameField, sizeof(nameField), 1, f) == 1 &&
			  fwrite(date, UP_DATE_BYTES, 1, f) == 1 && fwrite(up->state, UP_STATE_SIZE, 1, f) == 1 &&
			  fwrite(sum, 4, 1, f) == 1;
	if (fclose(f) != 0)
		ok = false;
	uplog("wrote \"%s\" (0x41d8a0): version 0x%02lX, \"%s\", %u bytes, checksum %08lX -- %s", path,
		(unsigned long)UP_VERSION, date, (unsigned)UP_FILE_SIZE, (unsigned long)ck, ok ? "ok" : "FAILED");
	return ok;
}

static bool read_slot(UserProfile* up, int slot);
bool up_read_autosave(UserProfile* up) {
	return read_slot(up, -1);
}
bool up_read_slot(UserProfile* up, int slot) {
	return slot >= 0 && slot < UP_SLOTS && read_slot(up, slot);
}
// 0x41d0d0: FindFirstFileA on the slot's path, and not a folder.
bool up_slot_exists(const char* name, int slot) {
	char path[320];
	slot_path(name, slot, path, sizeof(path));
	struct stat st;
	return stat(path, &st) == 0 && !S_ISDIR(st.st_mode);
}
// 0x41db70: the version (0x13), then the 0x12-byte label and the 0x19-byte date; both empty when
// the file is missing or another version.
bool up_slot_header(const char* name, int slot, char label[UP_NAME_BYTES + 1], char date[UP_DATE_BYTES + 1]) {
	label[0] = date[0] = 0;
	char path[320];
	slot_path(name, slot, path, sizeof(path));
	FILE* f = fopen(path, "rb");
	if (!f)
		return false;
	u8 v[4];
	bool ok = fread(v, 4, 1, f) == 1 && rd32(v) == UP_VERSION && fread(label, UP_NAME_BYTES, 1, f) == 1 &&
			  fread(date, UP_DATE_BYTES, 1, f) == 1;
	fclose(f);
	label[UP_NAME_BYTES] = 0;
	date[UP_DATE_BYTES] = 0;
	if (!ok)
		label[0] = date[0] = 0;
	return ok;
}
static bool read_slot(UserProfile* up, int slot) {
	char path[320];
	slot_path(up->name, slot, path, sizeof(path));
	FILE* f = fopen(path, "rb");
	if (!f) {
		uplog("reading \"%s\" (0x41da40): no file -- the state stays as it was", path);
		return false;
	}
	u8 v[4];
	if (fread(v, 4, 1, f) != 1 || rd32(v) != UP_VERSION) {
		uplog("reading \"%s\" (0x41da40): version 0x%lX, not 0x13 -- refused", path, (unsigned long)rd32(v));
		fclose(f);
		return false;
	}
	static u8 buf[UP_STATE_SIZE];
	u8 nameField[UP_NAME_BYTES + 1];
	char date[UP_DATE_BYTES + 1];
	u8 sum[4];
	const bool whole = fread(nameField, UP_NAME_BYTES, 1, f) == 1 && fread(date, UP_DATE_BYTES, 1, f) == 1 &&
					   fread(buf, UP_STATE_SIZE, 1, f) == 1 && fread(sum, 4, 1, f) == 1;
	fclose(f);
	// PORT: a short file is refused; retail's fread leaves the rest of its buffer as malloc gave it
	// and the checksum then refuses it all the same.
	if (!whole) {
		uplog("reading \"%s\" (0x41da40): short file -- refused", path);
		return false;
	}
	nameField[UP_NAME_BYTES] = 0;
	date[UP_DATE_BYTES] = 0;
	const u32 want = rd32(sum), got = up_checksum(buf, UP_STATE_SIZE);
	if (want != got) {
		uplog("reading \"%s\" (0x41da40): checksum %08lX, file says %08lX -- refused", path,
			(unsigned long)got, (unsigned long)want);
		return false;
	}
	memcpy(up->state, buf, UP_STATE_SIZE); // 0x4ab200
	cardb_repair_sponsors(up->state + UP_S_CARDB);
	const u8* db = up->state + UP_S_CARDB;
	uplog("read \"%s\" (0x41da40): label \"%.13s\", saved \"%s\", checksum %08lX ok -- %lu customizable cars, "
		  "%lu sponsor cars, career +0x348 = %lu",
		path, (const char*)nameField, date, (unsigned long)got, (unsigned long)rd32(db + CDB_NUM_CUSTOM),
		(unsigned long)rd32(db + CDB_NUM_SPONSORS), (unsigned long)rd32(up->state + UP_S_CAREER + 0x348));
	return true;
}

// ---- The options file (Speed.exe 0x41e200 / 0x41e330) -----------------------------------------

// 0x4aaad0's copies, in file order (0x4aac70 reads them back the same way).
u32 up_opt_offset(u32 pc) {
	if (pc < 0xd)
		return 4 + pc;
	if (pc >= 0x10 && pc < 0xbc)
		return pc + 1;
	if (pc >= 0x294 && pc < 0x364)
		return 0xbd + (pc - 0x294);
	if (pc >= 0xbc && pc < 0x210)
		return 0x18d + (pc - 0xbc);
	if (pc >= 0xeeec && pc < 0xeef0)
		return 0x2e1 + (pc - 0xeeec);
	return 0;
}

static void options_path(const char* name, char* out, size_t cap) {
	snprintf(out, cap, "%s/%.13s.opt", pcprof_dir(), name);
}

bool up_write_options(const char* name, const u8 img[UP_OPT_SIZE]) {
	char path[320];
	options_path(name, path, sizeof(path));
	FILE* f = fopen(path, "wb");
	if (!f) {
		uplog("writing \"%s\" (0x41e200): cannot open it", path);
		return false;
	}
	u8 v[4], sum[4];
	wr32(v, UP_OPT_VERSION);
	const u32 ck = up_checksum(img, UP_OPT_SIZE);
	wr32(sum, ck);
	bool ok = fwrite(v, 4, 1, f) == 1 && fwrite(img, UP_OPT_SIZE, 1, f) == 1 && fwrite(sum, 4, 1, f) == 1;
	if (fclose(f) != 0)
		ok = false;
	uplog("wrote \"%s\" (0x41e200): %u bytes, checksum %08lX -- %s", path, (unsigned)UP_OPT_SIZE,
		(unsigned long)ck, ok ? "ok" : "FAILED");
	return ok;
}

bool up_read_options(const char* name, u8 img[UP_OPT_SIZE]) {
	char path[320];
	options_path(name, path, sizeof(path));
	FILE* f = fopen(path, "rb");
	if (!f) {
		uplog("reading \"%s\" (0x41e330): no file -- the options stay as they are", path);
		return false;
	}
	u8 v[4], sum[4];
	static u8 buf[UP_OPT_SIZE];
	if (fread(v, 4, 1, f) != 1 || rd32(v) != UP_OPT_VERSION) {
		uplog("reading \"%s\" (0x41e330): version 0x%lX, not 0x13 -- refused", path, (unsigned long)rd32(v));
		fclose(f);
		return false;
	}
	const bool whole = fread(buf, UP_OPT_SIZE, 1, f) == 1 && fread(sum, 4, 1, f) == 1;
	fclose(f);
	if (!whole) {  // PORT: refused, as up_read_autosave
		uplog("reading \"%s\" (0x41e330): short file -- refused", path);
		return false;
	}
	const u32 want = rd32(sum), got = up_checksum(buf, UP_OPT_SIZE);
	if (want != got) {
		uplog("reading \"%s\" (0x41e330): checksum %08lX, file says %08lX -- refused", path,
			(unsigned long)got, (unsigned long)want);
		return false;
	}
	memcpy(img, buf, UP_OPT_SIZE);
	uplog("read \"%s\" (0x41e330): checksum %08lX ok", path, (unsigned long)got);
	return true;
}

// ---- FECareerManager's event table -------------------------------------------------------------


#define EVENT_DESC_SIZE 0x14c  // PC Speed.exe 0x5a0060 (GC 0x140)
static const u8* s_eventDesc[CAREER_EVENTS];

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

int career_events_init(const u8* frontB, u32 len) {
	memset(s_eventDesc, 0, sizeof s_eventDesc);
	u32 size = 0;
	const u8* c = frontB ? find_chunk(frontB, 0, len, 0x34A02u, &size, 0) : NULL;
	if (!c) {
		uplog("career events: FRONTB has no chunk 0x34A02 -- every car counts as unlocked");
		return 0;
	}
	const int n = (int)(size / EVENT_DESC_SIZE);
	for (int i = 0; i < n; i++) {
		const u8* r = c + i * EVENT_DESC_SIZE;
		if (rd32(r) < CAREER_EVENTS)
			s_eventDesc[rd32(r)] = r;
	}
	uplog("career events: %d records (CareerChunk 0x34A02)", n);
	return n;
}

bool career_is_upgrade_unlocked(const u8* career, int type, int level) {
	// FECareerManager::IsUpgradeUnlocked 0x801b6cd0 past IsUnlockEverythingEnabled (the caller's):
	// the first event with EventDesc::IsUpgradeAReward 0x801b5664 (a reward {0, type, level}) decides,
	// by its state; no such event, unlocked.
	for (int i = 0; i < CAREER_EVENTS; i++) {
		const u8* e = s_eventDesc[i];
		if (!e)
			continue;
		const int n = (int)rd32(e + 0x74);
		for (int k = 0; k < n && k < 5; k++)
			if (rd32(e + 0x38 + 12 * k) == 0 && rd32(e + 0x3c + 12 * k) == (u32)type &&
			    rd32(e + 0x40 + 12 * k) == (u32)level)
				return career[0x34c + i] == 2;
	}
	return true;
}

bool career_is_car_unlocked(const u8* career, u32 carHash) {
	for (int i = 0; i < CAREER_EVENTS; i++) {
		const u8* e = s_eventDesc[i];
		if (!e)
			continue;
		const int n = (int)rd32(e + 0x74);
		for (int k = 0; k < n && k < 5; k++)
			if (rd32(e + 0x38 + 12 * k) == 2 && rd32(e + 0x3c + 12 * k) == carHash)
				return career[0x34c + i] == 2;
	}
	return true;
}

bool career_is_track_unlocked(const u8* career, int track, int dir) {
	for (int i = 0; i < CAREER_EVENTS; i++) {
		const u8* e = s_eventDesc[i];
		if (!e)
			continue;
		const int n = (int)rd32(e + 0x74);
		for (int k = 0; k < n && k < 5; k++)
			if (rd32(e + 0x38 + 12 * k) == 3 && rd32(e + 0x3c + 12 * k) == (u32)track &&
			    rd32(e + 0x40 + 12 * k) == (u32)dir)
				return career[0x34c + i] == 2;
	}
	return true;
}

// ---- FECareerManager's event flow (TASKS.md #66, the career) ----------------------------------
// GC Speed.elf; the career is the profile's state + UP_S_CAREER (DAT_803236bc on the GC). The
// event records are the PC's (0x14c bytes): GC offsets up to +0xd0, then the opponents 0x1c each
// (GC 0x18), so the tail is GC + 12 (career_ev_* below name the PC offsets).

static s16 rd16s(const u8* p) {
	return (s16)(p[0] | p[1] << 8);
}

static float rdf(const u8* p) {
	const u32 v = rd32(p);
	float f;
	memcpy(&f, &v, 4);
	return f;
}

const u8* career_event_desc(int i) {
	return i >= 0 && i < CAREER_EVENTS ? s_eventDesc[i] : NULL;
}

int career_event_state(const u8* career, int i) {
	return career_event_desc(i) ? career[0x34c + i] : 0;
}

// UnlockTeller::SetJustWonEvent 0x801b9a30 (UnlockTeller at +0x1388): +0 the event, +4 its
// EventDesc. PORT: the event number at +0x1388 and 0 at +0x138c (the save keeps no pointer; nothing
// in the port reads it yet).
static void career_set_just_won(u8* c, int ev) {
	wr32(c + 0x1388, ev >= 0 ? (u32)ev : 0xFFFFFFFFu);
	wr32(c + 0x138c, 0);
}

void career_commit_enter(u8* c, int i) {
	// CommitEnterEvent 0x801b64a4: the entry fee (desc +0x10, a float) off the money, onto the spent
	// total; the event entered (event 0 goes 1 then 3); ConstructFERaceEvent (the port's race event
	// is main.c's); SetJustWonEvent(NULL); +0x13a0 and +0x1390..+0x139c cleared.
	const u8* d = career_event_desc(i);
	if (!d)
		return;
	const int fee = (int)rdf(d + 0x10);
	wr32(c + 0x1374, rd32(c + 0x1374) - (u32)fee);
	wr32(c + 0x137c, rd32(c + 0x137c) + (u32)fee);
	c[0x34c + i] = 3;
	career_set_just_won(c, -1);
	wr32(c + 0x13a0, 0);
	wr32(c + 0x1390, 0);
	wr32(c + 0x1394, 0);
	wr32(c + 0x1398, 0);
	wr32(c + 0x139c, 0);
	uplog("FECareerManager::CommitEnterEvent(%d): entry fee %d, money %d", i, fee, (int)rd32(c + 0x1374));
}

int career_commit_win(u8* c, int i) {
	// CommitWinEvent 0x801b65d8: SetJustWonEvent; the purse of the difficulty (+0x348) from desc
	// +0x28.. onto the money and the earned total; the event won.
	const u8* d = career_event_desc(i);
	if (!d)
		return 0;
	career_set_just_won(c, i);
	u32 diff = rd32(c + 0x348);
	if (diff > 2)
		diff = 1;
	const int purse = (int)rdf(d + 0x28 + diff * 4);
	wr32(c + 0x1374, rd32(c + 0x1374) + (u32)purse);
	wr32(c + 0x1378, rd32(c + 0x1378) + (u32)purse);
	c[0x34c + i] = 2;
	// Its type-1 rewards' magazines, then the task magazines won but not filled or viewed.
	const int mags = mag_commit_win(c, d);
	uplog("FECareerManager::CommitWinEvent(%d): purse %d (difficulty %lu), money %d, %d magazine(s) "
	      "filled%s", i, purse, (unsigned long)diff, (int)rd32(c + 0x1374), mags,
	      i == 0x71 ? "; the last event: the game is complete (DAT_8032bf70)" : "");
	return purse;
}

void career_commit_lose(u8* c, int i) {
	if (career_event_desc(i))  // CommitLoseEvent 0x801b67a4
		c[0x34c + i] = 5;
	uplog("FECareerManager::CommitLoseEvent(%d)", i);
}

void career_commit_decline(u8* c, int i) {
	if (career_event_desc(i))  // CommitDeclineEvent 0x801b6820
		c[0x34c + i] = 4;
	uplog("FECareerManager::CommitDeclineEvent(%d)", i);
}

// ShouldShowOnMapScreen 0x801b6880: not event 0, not won or declined, not the safety event (kind
// 8); then its prerequisites (shorts at +0x9c, their count +0xaa): mode (+0xa8) 0 all of them, 1
// any. A prerequisite counts when won, or lost / declined when it is kind 2 or 3.
static bool career_should_show(const u8* c, const u8* d) {
	const int ev = (int)rd32(d);
	if (ev == 0)
		return false;
	const int st = career_event_state(c, ev);
	if (st == 2 || st == 4 || rd32(d + 4) == 8)
		return false;
	const int mode = rd16s(d + 0xa8), n = rd16s(d + 0xaa);
	if (mode != 0 && mode != 1)
		return false;
	bool all = true, any = false;
	for (int k = 0; k < n && k < 6; k++) {
		const int p = rd16s(d + 0x9c + 2 * k);
		const u8* pd = career_event_desc(p);
		const int ps = career_event_state(c, p);
		const bool ok = ps == 2 || ((ps == 4 || ps == 5) && pd && rd32(pd + 4) - 2u < 2u);
		all = all && ok;
		any = any || ok;
	}
	return mode == 0 ? (n < 1 || all) : any;
}

void career_recalculate_map_state(u8* c) {
	// RecalculateMapState 0x801b6a38.
	for (int i = 0; i < CAREER_EVENTS; i++)
		if (s_eventDesc[i] && c[0x34c + i] == 1)
			c[0x34c + i] = 0;
	for (int i = 0; i < CAREER_EVENTS; i++)
		if (s_eventDesc[i] && career_should_show(c, s_eventDesc[i]))
			c[0x34c + (int)rd32(s_eventDesc[i])] = 1;
}

static void (*s_safetyHook)(u8*);

void career_set_safety_hook(void (*fn)(u8* career)) {
	s_safetyHook = fn;
}

int career_get_event_map(u8* c, int out[CAREER_MAP_SLOTS]) {
	// GetEventMap 0x801b7840: RecalculateMapState, the safety event (CalculateIfSafetyEventRequired
	// 0x801b75e8, AddSafetyEvent 0x801b70b8, TouchupSafetyEvent 0x801b71dc: main.c's hook), then the
	// events on the map (state 1) in number order into FEEventMap's 12 slots.
	career_recalculate_map_state(c);
	if (s_safetyHook)
		s_safetyHook(c);
	int n = 0;
	for (int i = 0; i < CAREER_EVENTS && n < CAREER_MAP_SLOTS; i++)
		if (s_eventDesc[i] && c[0x34c + i] == 1)
			out[n++] = i;
	return n;
}

int career_events_completed(const u8* c) {
	// GetNumberOfEventsCompleted 0x801b7404: kind != 8, won or declined.
	int n = 0;
	for (int i = 0; i < CAREER_EVENTS; i++)
		if (s_eventDesc[i] && rd32(s_eventDesc[i] + 4) != 8 && (c[0x34c + i] == 2 || c[0x34c + i] == 4))
			n++;
	return n;
}

int career_get_rank(const u8* c, int cat) {
	// GetRank 0x801b6bc8: the best (lowest) rank +0x36 of the won kind-6 events of category +0x34.
	int best = 100;
	const u8* bd = NULL;
	for (int i = 0; i < CAREER_EVENTS; i++) {
		const u8* d = s_eventDesc[i];
		if (d && rd32(d + 4) == 6 && rd16s(d + 0x34) == cat && c[0x34c + i] == 2 && rd16s(d + 0x36) < best) {
			best = rd16s(d + 0x36);
			bd = d;
		}
	}
	return bd ? best : -1;
}

bool career_commit_choose_car(u8* c, int type) {
	// CommitChooseCareerCar 0x801b7a78: the car's cost (CarTypeInfo +0xc7c) off the money, onto the
	// spent total; SetDefaults(type, "CAREER_CAR"); +0x1384 (u16) = 1.
	const u8* cti = NULL;
	for (int t = 0; s_globalB && t < 0x23 && !cti; t++) {
		const u8* x = cp_car_type_info_at(s_globalB, s_globalBLen, t);
		if (x && (int)rd32(x + 0xc50) == type)
			cti = x;
	}
	if (cti) {
		const u32 cost = rd32(cti + 0xc7c);
		wr32(c + 0x1374, rd32(c + 0x1374) - cost);
		wr32(c + 0x137c, rd32(c + 0x137c) + cost);
	}
	const bool ok = s_globalB && ri_set_defaults(s_globalB, s_globalBLen, c, type, feng_hash_string("CAREER_CAR"));
	c[0x1384] = 1;
	c[0x1385] = 0;
	uplog("FECareerManager::CommitChooseCareerCar(%d): %s, cost %d, money %d", type, cti ? (const char*)cti : "?",
	      cti ? (int)rd32(cti + 0xc7c) : 0, (int)rd32(c + 0x1374));
	return ok;
}

void career_reset_public(u8* c) {
	career_reset(c);
}

// ---- The ranking ladders (FRONTB chunk 0x34A03) ----
// LoaderRankingLadders 0x801b8f68: 0x40 names of 0xc bytes (u32 id, char[8]) at RankLadderNameTable
// (r13-0x6634), then 0x80 ladder states of 0x2c bytes (u32 id, then four ladders of 10 character
// ids: +4 circuit, +0xe drag, +0x18 drift, +0x22 sprint as GetTheRightRankLadder picks them) at
// RankLadderTable (r13-0x6630). The GC swaps each record's first word; FRONTB's are little-endian.
#define LADDER_NAMES 0x40
#define LADDER_STATES 0x80
static const u8* s_ladderNames;
static const u8* s_ladderStates;

void career_ladders_init(const u8* frontB, u32 len) {
	u32 size = 0;
	const u8* c = frontB ? find_chunk(frontB, 0, len, 0x34A03u, &size, 0) : NULL;
	if (!c || size < LADDER_NAMES * 0xc + LADDER_STATES * 0x2c) {
		s_ladderNames = s_ladderStates = NULL;
		uplog("ranking ladders: FRONTB has no chunk 0x34A03");
		return;
	}
	s_ladderNames = c;
	s_ladderStates = c + LADDER_NAMES * 0xc;
	uplog("ranking ladders: %d names, %d states (chunk 0x34A03)", LADDER_NAMES, LADDER_STATES);
}

const u8* career_rank_ladder(const u8* c, int cat) {
	// GetTheRightRankLadder 0x801b7bcc: the highest event won (kind != 8); 0x71 counts as 0x70.
	int last = -1;
	for (int i = 0; i < CAREER_EVENTS; i++)
		if (s_eventDesc[i] && rd32(s_eventDesc[i] + 4) != 8 && c[0x34c + i] == 2 && i > last)
			last = i;
	if (last == 0x71)
		last = 0x70;
	if (last < 0 || !s_ladderStates || last >= LADDER_STATES)
		return NULL;
	const u8* st = s_ladderStates + last * 0x2c;  // GetRankStateDescription 0x801b9068
	switch (cat) {
	case 0: return st + 4;
	case 1: return st + 0x22;
	case 2: return st + 0xe;
	case 3: return st + 0x18;
	default: return NULL;
	}
}

const char* career_ladder_name(int id) {
	// GetRankLadderCharacterName 0x801b9078: the record's id must be `id`, else "" (0x8028a214).
	static char name[9];
	if (!s_ladderNames || id < 0 || id >= LADDER_NAMES || (int)rd32(s_ladderNames + id * 0xc) != id)
		return "";
	memcpy(name, s_ladderNames + id * 0xc + 4, 8);
	name[8] = '\0';
	return name;
}

// ---- HighScoresDatabase (UserProfile GC +0xef70, the state's UP_S_HISCORES) ----
// GC Speed.elf: CommitHighScoresPreRace 0x800b6b60, CommitHighScoresPauseQuit 0x800b6ba0,
// FindHighScore 0x800b6bb0, GetEmptyHighScore 0x800b6bf4, DidPlayerBreakRecord 0x800b6c24,
// MaybeAddTrackHighScore 0x800b6cbc, CommitHighScoresPostRace 0x800b6e6c, GetWinPercentage
// 0x800b71ac. 0x140 track records of 8 bytes (s16 track, u8 laps, u8 direction, u32 the best lap
// in ticks or a drift race's points), then the counters (HS_* below).
static u8* hs(void) {
	return g_userProfile.state + UP_S_HISCORES;
}

static void wrf(u8* p, float f) {
	u32 v;
	memcpy(&v, &f, 4);
	wr32(p, v);
}

static void inc32(u8* p, int n) {
	wr32(p, rd32(p) + (u32)n);
}

int hs_race_type(u32 tiFlags) {
	// CalcRaceTypeForHighScores 0x800b8778 (TrackInfo +0x74).
	if (tiFlags & 1) return HS_CIRCUIT;
	if (tiFlags & 2) return HS_DRAG;
	if (tiFlags & 4) return HS_SPRINT;
	if (tiFlags & 8) return HS_DRIFT;
	return -1;
}

void hs_commit_pre_race(int type, bool twoPlayer) {
	u8* h = hs();
	inc32(h + HS_STARTS, 1);
	if (type != -1)
		inc32(h + HS_TYPE_STARTS + type * 0xc, 1);
	if (twoPlayer)
		inc32(h + HS_TWO_PLAYER, 1);
	uplog("HighScoresDatabase::CommitHighScoresPreRace(type %d): %d starts", type, (int)rd32(h + HS_STARTS));
}

void hs_commit_pause_quit(void) {
	inc32(hs() + HS_LOSSES, 1);
	uplog("HighScoresDatabase::CommitHighScoresPauseQuit: %d losses", (int)rd32(hs() + HS_LOSSES));
}

static u8* hs_find(int track, int dir, int laps) {
	u8* r = hs();
	for (int k = 0; k < 0x140; k++, r += 8)
		if ((s16)(r[0] | r[1] << 8) == track && r[3] == (u8)dir && r[2] == (u8)laps)
			return r;
	return NULL;
}

static bool hs_lap_valid(int t) {
	return t != 0 && t != 0x7fffffff;
}

// MaybeAddTrackHighScore: a new record when there is none (a drift score of 0 or more, else a best
// lap), or a better one (DidPlayerBreakRecord: more points, or a shorter lap).
static bool hs_maybe_add_track(int type, int track, int dir, int laps, const HsRaceResult* r) {
	u8* rec = hs_find(track, dir, laps);
	bool better = false;
	if (!rec) {
		u8* e = hs();
		for (int k = 0; k < 0x140 && !rec; k++, e += 8)
			if (e[0] == 0 && e[1] == 0)
				rec = e;
		if (rec) {
			const bool ok = type == HS_DRIFT ? !(r->stylePoints < 0.0f)
			                                 : hs_lap_valid(r->bestLap) && (float)r->bestLap * 0.00025f != 0.0f;
			if (ok) {
				rec[0] = (u8)track;
				rec[1] = (u8)(track >> 8);
				rec[3] = (u8)dir;
				rec[2] = (u8)laps;
				better = true;
			}
		}
	} else if (type == HS_DRIFT) {
		better = (float)(int)rd32(rec + 4) < r->stylePoints;
	} else {
		better = hs_lap_valid(r->bestLap) && r->bestLap < (int)rd32(rec + 4);
	}
	if (better && rec) {
		if (type == HS_DRIFT)
			wr32(rec + 4, (u32)(int)(r->stylePoints + 0.5f));
		else if (hs_lap_valid(r->bestLap))
			wr32(rec + 4, (u32)r->bestLap);
	}
	return better;
}

bool hs_commit_post_race(int type, int track, int dir, int laps, const HsRaceResult* r) {
	u8* h = hs();
	const bool won = r->rank == 1;
	if (type != -1) {
		// floor(+0xc0) times (int)+0xbc: the race's style points at the driver's multiplier.
		float mult = (float)(int)r->styleMult;
		if (r->styleMult < mult)
			mult -= 1.0f;
		inc32(h + HS_TYPE_STYLE + type * 0xc, (int)((float)(int)r->stylePoints * mult));
		inc32(h + HS_TYPE_WINS + type * 0xc, won);
		if (type == HS_DRAG && r->status == 7)
			inc32(h + HS_TOTALED, 1);
	}
	wrf(h + HS_DISTANCE, rdf(h + HS_DISTANCE) + r->distance);
	inc32(h + HS_LOSSES, !won);
	inc32(h + HS_WINS, won);
	const bool rec = hs_maybe_add_track(type, track, dir, laps, r);
	// The magazine tasks (hard only, DAT_80323a04 = career +0x348). Retail takes the preset of
	// direction 0 from +0x80 / +0x88 and of direction 1 from +0x7c / +0x84 (read as-is here). A
	// race with no lap done has best lap 0, which beats any preset time -- as retail.
	u8* career = g_userProfile.state + UP_S_CAREER;
	const u8* ti = ti_get(track);
	if (ti && rd32(career + 0x348) == 2) {
		if ((unsigned)(track - 0x514) < 100)
			mag_check_drift(career, track, r->bestLapScore, (int)rd32(ti + (dir == 0 ? 0x88 : 0x84)),
			                r->lapsDone);
		else
			mag_check_best_time(career, (float)r->bestLap * 0.00025f * 1000.0f,
			                    rdf(ti + (dir == 0 ? 0x80 : 0x7c)), track);
	}
	uplog("HighScoresDatabase::CommitHighScoresPostRace(type %d, track %d, dir %d, laps %d): rank %d, "
	      "best lap %d, %.0f style points; %d wins, %d losses, %.0f m; record %s",
	      type, track, dir, laps, r->rank, r->bestLap, (double)r->stylePoints, (int)rd32(h + HS_WINS),
	      (int)rd32(h + HS_LOSSES), (double)rdf(h + HS_DISTANCE), rec ? "set" : "kept");
	return rec;
}

int hs_stat(int off) {
	return (int)rd32(hs() + off);
}

float hs_distance(void) {
	return rdf(hs() + HS_DISTANCE);
}

float hs_win_percentage(void) {
	const int starts = hs_stat(HS_STARTS);
	return starts == 0 ? 0.0f : (float)hs_stat(HS_WINS) / (float)starts;
}
