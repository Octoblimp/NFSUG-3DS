// NFSUG-3DS: the remappable controls -- see controls.h. From NFSU2-3DS source/controls.c (#447,
// #527): the same rules (one button one job, a taken button leaves its old action "Not Used",
// the per-profile text file), with UG1's twelve actions and two buttons each.
#include "controls.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "dbglog.h"
#include "pcprofile.h"

static void dlogf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void dlogf(const char* fmt, ...) {
	char b[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	dbglog_line(NULL, b);
}

// The bindable buttons, in the order a capture checks them and the file names them.
static const struct {
	u32 key;
	const char* name;
} kButton[CONTROLS_BUTTONS] = {
	{ KEY_A, "A" },
	{ KEY_B, "B" },
	{ KEY_X, "X" },
	{ KEY_Y, "Y" },
	{ KEY_L, "L" },
	{ KEY_R, "R" },
	{ KEY_ZL, "ZL" },
	{ KEY_ZR, "ZR" },
	{ KEY_SELECT, "SELECT" },
	{ KEY_DUP, "D-Pad Up" },
	{ KEY_DDOWN, "D-Pad Down" },
	{ KEY_DLEFT, "D-Pad Left" },
	{ KEY_DRIGHT, "D-Pad Right" },
};
enum { B_A, B_B, B_X, B_Y, B_L, B_R, B_ZL, B_ZR, B_SELECT, B_DUP, B_DDOWN, B_DLEFT, B_DRIGHT };

static const char* const kActionKey[CTL_ACTIONS] = {
	"Throttle", "Brake", "SteerLeft", "SteerRight", "EBrake", "Nitrous", "ShiftUp", "ShiftDown",
	"LookBack", "Camera", "HUD", "Reset",
};

// The port's layout before the remap (README's Controls table; racescene.c's drive_input), with
// SELECT now Change camera (retail's joy event 0x75) and ZL the HUD (event 0xaa).
static const s8 kDefault[CTL_ACTIONS][CONTROLS_COLS] = {
	[CTL_THROTTLE] = { B_A, -1 },
	[CTL_BRAKE] = { B_B, -1 },
	[CTL_STEER_LEFT] = { B_DLEFT, -1 },
	[CTL_STEER_RIGHT] = { B_DRIGHT, -1 },
	[CTL_EBRAKE] = { B_Y, -1 },
	[CTL_NITROUS] = { B_ZR, B_DUP },
	[CTL_SHIFT_UP] = { B_R, -1 },
	[CTL_SHIFT_DOWN] = { B_L, -1 },
	[CTL_LOOK_BACK] = { B_X, -1 },
	[CTL_CAMERA] = { B_SELECT, -1 },
	[CTL_HUD] = { B_ZL, -1 },
	[CTL_RESET] = { B_DDOWN, -1 },
};

static s8 s_bind[CTL_ACTIONS][CONTROLS_COLS];
static bool s_init;

static void ensure(void) {
	if (!s_init)
		controls_default();
}

void controls_default(void) {
	memcpy(s_bind, kDefault, sizeof(s_bind));
	s_init = true;
}

bool controls_is_default(void) {
	ensure();
	return memcmp(s_bind, kDefault, sizeof(s_bind)) == 0;
}

const char* controls_button_name(int b) {
	return (b >= 0 && b < CONTROLS_BUTTONS) ? kButton[b].name : "Not Used";
}

u32 controls_button_key(int b) {
	return (b >= 0 && b < CONTROLS_BUTTONS) ? kButton[b].key : 0;
}

int controls_button_of(u32 keys) {
	for (int b = 0; b < CONTROLS_BUTTONS; b++)
		if (keys & kButton[b].key)
			return b;
	return -1;
}

const char* controls_action_key(ControlAction a) {
	return (a >= 0 && a < CTL_ACTIONS) ? kActionKey[a] : "";
}

u32 controls_keys(ControlAction a) {
	if (a < 0 || a >= CTL_ACTIONS)
		return 0;
	ensure();
	return controls_button_key(s_bind[a][0]) | controls_button_key(s_bind[a][1]);
}

int controls_get(ControlAction a, int col) {
	if (a < 0 || a >= CTL_ACTIONS || col < 0 || col >= CONTROLS_COLS)
		return -1;
	ensure();
	return s_bind[a][col];
}

int controls_bind(ControlAction a, int col, int b) {
	if (a < 0 || a >= CTL_ACTIONS || col < 0 || col >= CONTROLS_COLS)
		return -1;
	ensure();
	if (b < 0 || b >= CONTROLS_BUTTONS)
		b = -1;
	int lost = -1;
	for (int i = 0; b >= 0 && i < CTL_ACTIONS; i++) {
		for (int c = 0; c < CONTROLS_COLS; c++) {
			if ((i != a || c != col) && s_bind[i][c] == b) {
				// #527: no swap -- the other one loses the button.
				s_bind[i][c] = -1;
				lost = i;
				dlogf("controls: %s -> %s, taken off %s", kActionKey[a], kButton[b].name, kActionKey[i]);
			}
		}
	}
	s_bind[a][col] = (s8)b;
	return lost;
}

// A binding with no button on two places.
static bool valid(const s8 bind[CTL_ACTIONS][CONTROLS_COLS]) {
	bool used[CONTROLS_BUTTONS] = { false };
	for (int i = 0; i < CTL_ACTIONS; i++) {
		for (int c = 0; c < CONTROLS_COLS; c++) {
			const int b = bind[i][c];
			if (b == -1)
				continue;
			if (b < 0 || b >= CONTROLS_BUTTONS || used[b])
				return false;
			used[b] = true;
		}
	}
	return true;
}

static void path(char* out, int cap, const char* name, const char* ext) {
	snprintf(out, cap, "%s/%.13s.controls%s", pcprof_dir(), name, ext);
}

// -1 for "None" / "Not Used" / empty, -2 for a name that is no button.
static int buttonByName(const char* name) {
	if (!name[0] || strcasecmp(name, "None") == 0 || strcasecmp(name, "Not Used") == 0)
		return -1;
	for (int b = 0; b < CONTROLS_BUTTONS; b++)
		if (strcasecmp(kButton[b].name, name) == 0)
			return b;
	return -2;
}

static char* trim(char* s) {
	while (*s == ' ' || *s == '\t')
		s++;
	char* e = s + strlen(s);
	while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n'))
		*--e = '\0';
	return s;
}

bool controls_load(const char* profileName) {
	controls_default();
	if (!profileName || !profileName[0])
		return false;
	char p[320];
	path(p, sizeof(p), profileName, "");
	FILE* f = fopen(p, "r");
	if (!f) {
		dlogf("controls: no \"%.13s.controls\" -- the defaults", profileName);
		return false;
	}
	s8 bind[CTL_ACTIONS][CONTROLS_COLS];
	memset(bind, -1, sizeof(bind));
	bool bad = false;
	char line[160];
	while (fgets(line, sizeof(line), f)) {
		char* s = trim(line);
		if (*s == '#' || *s == ';' || !*s)
			continue;
		char* eq = strchr(s, '=');
		if (!eq)
			continue;
		*eq = '\0';
		const char* name = trim(s);
		char* val = trim(eq + 1);
		for (int i = 0; i < CTL_ACTIONS; i++) {
			if (strcasecmp(kActionKey[i], name) != 0)
				continue;
			char* comma = strchr(val, ',');
			if (comma)
				*comma = '\0';
			const int b0 = buttonByName(trim(val));
			const int b1 = comma ? buttonByName(trim(comma + 1)) : -1;
			bad |= b0 == -2 || b1 == -2;
			bind[i][0] = (s8)(b0 < 0 ? -1 : b0);
			bind[i][1] = (s8)(b1 < 0 ? -1 : b1);
		}
	}
	fclose(f);
	if (bad || !valid(bind)) {
		dlogf("controls: \"%.13s.controls\" names a button that is not one, or one button twice -- the defaults",
		      profileName);
		return false;
	}
	memcpy(s_bind, bind, sizeof(s_bind));
	char d[480];
	controls_describe(d, sizeof(d));
	dlogf("controls: \"%.13s.controls\" -- %s", profileName, d);
	return true;
}

bool controls_save(const char* profileName) {
	if (!profileName || !profileName[0])
		return false;
	ensure();
	char p[320], tmp[328];
	path(p, sizeof(p), profileName, "");
	path(tmp, sizeof(tmp), profileName, ".tmp");
	FILE* f = fopen(tmp, "w");
	if (!f) {
		dlogf("controls: cannot write \"%.13s.controls\"", profileName);
		return false;
	}
	fprintf(f, "# Need for Speed Underground (3DS) controls: Action=Button[,Button], one job a button.\n");
	fprintf(f, "# Buttons: A B X Y L R ZL ZR SELECT, D-Pad Up/Down/Left/Right, or None. The Circle\n");
	fprintf(f, "# Pad always steers and START pauses. Delete this file for the defaults.\n");
	for (int i = 0; i < CTL_ACTIONS; i++) {
		if (s_bind[i][1] >= 0)
			fprintf(f, "%s=%s,%s\n", kActionKey[i], controls_button_name(s_bind[i][0]) , kButton[s_bind[i][1]].name);
		else
			fprintf(f, "%s=%s\n", kActionKey[i], s_bind[i][0] >= 0 ? kButton[s_bind[i][0]].name : "None");
	}
	const bool ok = fflush(f) == 0;
	fclose(f);
	if (!ok) {
		remove(tmp);
		dlogf("controls: write of \"%.13s.controls\" failed", profileName);
		return false;
	}
	remove(p);
	if (rename(tmp, p) != 0) {
		dlogf("controls: rename to \"%.13s.controls\" failed", profileName);
		return false;
	}
	char d[480];
	controls_describe(d, sizeof(d));
	dlogf("controls: saved \"%.13s.controls\" -- %s", profileName, d);
	return true;
}

void controls_describe(char* out, int cap) {
	ensure();
	int n = 0;
	out[0] = '\0';
	for (int i = 0; i < CTL_ACTIONS && n < cap; i++) {
		n += snprintf(out + n, cap - n, "%s%s=%s", i ? " " : "", kActionKey[i],
			s_bind[i][0] >= 0 ? kButton[s_bind[i][0]].name : "None");
		if (s_bind[i][1] >= 0 && n < cap)
			n += snprintf(out + n, cap - n, ",%s", kButton[s_bind[i][1]].name);
	}
}
