// UG1's PC graphics settings and "<name>.cfg" (TASKS.md #100). See display.h.
#include "display.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dbglog.h"
#include "pcprofile.h"

DisplaySettings g_display;

// The key table at 0x700ec0, in its order.
static const char* const kKeys[GFX_COUNT] = {
	"BPP", "RES", "PERFORMANCE", "ENVMAP", "WORLDENVMAP", "SHADOW", "HEADLIGHTS", "CARLIGHTING",
	"DAMAGE", "CROWD", "ROADREFLECTION", "FOG", "MOTIONBLUR", "LIGHTSTREAKS", "LIGHTGLOW",
	"ANIMATEDTEXTURE", "PARTICLESYSTEMS", "DEPTHOFFIELD", "WorldLOD", "CarLOD", "SOUNDPERF",
	"SOUNDENABLE",
	// PORT: the stereo keys (NFSU2-3DS display.c's names).
	"Stereo3D", "Stereo3DStyle", "Stereo3DDepth", "Stereo3DFocus", "Stereo3DHud",
};

// 0x700e6c..0x700ebc's initial values; PERFORMANCE (0x736334) is in .bss. PORT: RES 400 x 240
// (the user, 2026-11-27; Auto is the Customize row's other choice).
static const s32 kDefaults[GFX_COUNT] = {
	32, DISPLAY_RES_400, 0, 3, 1, 2, 1, 1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 3, 1, 100, 1,
	// PORT: 3-D on, Into Screen, full depth, focus and HUD halfway (NFSU2-3DS's defaults).
	1, DISPLAY_STEREO_INTO, DISPLAY_STEREO_STEPS, DISPLAY_STEREO_STEPS / 2, DISPLAY_STEREO_STEPS / 2,
};

// PORT: the stereo values into their ranges (a hand-edited file).
static void clamp_stereo(DisplaySettings* d) {
	static const struct { int key; s32 max; } k[] = {
		{ GFX_STEREO, 1 }, { GFX_STEREOSTYLE, DISPLAY_STEREO_POP }, { GFX_STEREODEPTH, DISPLAY_STEREO_STEPS },
		{ GFX_STEREOFOCUS, DISPLAY_STEREO_STEPS }, { GFX_STEREOHUD, DISPLAY_STEREO_STEPS },
	};
	for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
		s32* v = &d->v[k[i].key];
		*v = *v < 0 ? 0 : *v > k[i].max ? k[i].max : *v;
	}
}

// The lines of the file read that are not keys (the controller maps), written back after them.
#define EXTRA_MAX 4096
static char s_extra[EXTRA_MAX];
static int s_extraLen;

static void dlogf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void dlogf(const char* fmt, ...) {
	char b[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	dbglog_line(NULL, b);
}

void display_default(DisplaySettings* d) {
	memcpy(d->v, kDefaults, sizeof(d->v));
}

void display_apply_level(DisplaySettings* d, int level) {
	s32* v = d->v;
	if (level < 0)
		level = 0;
	v[GFX_ANIMATEDTEXTURE] = 1;
	v[GFX_LIGHTGLOW] = 1;
	v[GFX_PERFORMANCE] = level;
	if (level == 0) {
		v[GFX_ENVMAP] = 0;
		v[GFX_WORLDENVMAP] = 0;
		v[GFX_SHADOW] = 1;
		v[GFX_HEADLIGHTS] = 0;
		v[GFX_CARLIGHTING] = 1;
		v[GFX_DAMAGE] = 0;
		v[GFX_CROWD] = 0;
		v[GFX_ROADREFLECTION] = 0;
		v[GFX_FOG] = 0;
		v[GFX_MOTIONBLUR] = 0;
		v[GFX_LIGHTSTREAKS] = 0;
		v[GFX_PARTICLESYSTEMS] = 0;
		v[GFX_DEPTHOFFIELD] = 0;
		// v[GFX_RES] = 0: PORT, RES is the port's own (display.h).
		v[GFX_WORLDLOD] = 1;
		v[GFX_CARLOD] = 0;
		return;
	}
	v[GFX_CARLOD] = 1;
	// v[GFX_RES] = 1: PORT, RES is the port's own (display.h).
	v[GFX_PARTICLESYSTEMS] = 1;
	if (level == 1) {
		v[GFX_ENVMAP] = 1;
		v[GFX_WORLDENVMAP] = 0;
		v[GFX_SHADOW] = 1;
		v[GFX_HEADLIGHTS] = 0;
		v[GFX_CARLIGHTING] = 0;
		v[GFX_DAMAGE] = 0;
		v[GFX_CROWD] = 0;
		v[GFX_ROADREFLECTION] = 1;
		v[GFX_FOG] = 0;
		v[GFX_MOTIONBLUR] = 0;
		v[GFX_LIGHTSTREAKS] = 0;
		v[GFX_DEPTHOFFIELD] = 0;
		v[GFX_WORLDLOD] = 1;
		return;
	}
	v[GFX_DEPTHOFFIELD] = 1;
	v[GFX_FOG] = 1;
	v[GFX_ROADREFLECTION] = 2;
	v[GFX_CROWD] = 1;
	v[GFX_DAMAGE] = 1;
	v[GFX_CARLIGHTING] = 1;
	v[GFX_HEADLIGHTS] = 1;
	v[GFX_SHADOW] = 2;
	v[GFX_WORLDENVMAP] = 1;
	v[GFX_WORLDLOD] = 3;
	if (level == 2) {
		v[GFX_ENVMAP] = 2;
		v[GFX_MOTIONBLUR] = 0;
		v[GFX_LIGHTSTREAKS] = 0;
	} else {
		v[GFX_ENVMAP] = 3;
		v[GFX_MOTIONBLUR] = 1;
		v[GFX_LIGHTSTREAKS] = 1;
	}
}

void display_first_run(DisplaySettings* d) {
	display_default(d);
	display_apply_level(d, DISPLAY_FIRST_RUN_LEVEL);
}

static void cfg_path(const char* name, char* out, size_t cap) {
	snprintf(out, cap, "%s/%.13s.cfg", pcprof_dir(), name);
}

static int key_index(const char* s, int n) {
	for (int k = 0; k < GFX_COUNT; k++)
		if ((int)strlen(kKeys[k]) == n && strncmp(kKeys[k], s, n) == 0)
			return k;
	return -1;
}

bool display_set_key(const char* key, s32 value) {
	const int k = key_index(key, (int)strlen(key));
	if (k < 0)
		return false;
	g_display.v[k] = value;
	return true;
}

// PORT: the last profile's RES, kept in "<save dir>/BOOTRES.TXT" so the boot screens (before a
// profile and its .cfg are read) already have the top screen's resolution (the user, 2026-11-28:
// Auto's 800 x 240 through the whole game, not only from the profile on).
static void boot_res_path(char* out, size_t cap) {
	snprintf(out, cap, "%s/BOOTRES.TXT", pcprof_dir());
}

static void boot_res_write(void) {
	char p[320];
	boot_res_path(p, sizeof(p));
	FILE* f = fopen(p, "wb");
	if (!f)
		return;
	fprintf(f, "RES: %ld\r\n", (long)g_display.v[GFX_RES]);
	fclose(f);
}

void display_boot_res(void) {
	char p[320];
	boot_res_path(p, sizeof(p));
	FILE* f = fopen(p, "rb");
	if (!f) {
		dlogf("display: no \"%s\" -- RES %ld until a profile is read", p, (long)g_display.v[GFX_RES]);
		return;
	}
	char line[64];
	if (fgets(line, sizeof(line), f) && strncmp(line, "RES:", 4) == 0)
		g_display.v[GFX_RES] = strtol(line + 4, NULL, 10) == DISPLAY_RES_400 ? DISPLAY_RES_400 : DISPLAY_RES_AUTO;
	fclose(f);
	dlogf("display: \"%s\" -- RES %ld from the boot", p, (long)g_display.v[GFX_RES]);
}

bool display_load(const char* name) {
	char p[320];
	cfg_path(name, p, sizeof(p));
	s_extraLen = 0;
	FILE* f = name && name[0] ? fopen(p, "rb") : NULL;
	if (!f) {
		display_first_run(&g_display);
		dlogf("display: no \"%s\" -- the first-run pick, level %d", p, DISPLAY_FIRST_RUN_LEVEL);
		boot_res_write();
		return false;
	}
	display_default(&g_display);
	char line[256];
	int read = 0, kept = 0;
	while (fgets(line, sizeof(line), f)) {
		const char* s = line;
		while (*s == ' ' || *s == '\t')
			s++;
		const char* sep = strpbrk(s, ":=");
		int n = sep ? (int)(sep - s) : 0;
		while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t'))
			n--;
		const int k = sep ? key_index(s, n) : -1;
		if (k >= 0) {
			g_display.v[k] = (s32)strtol(sep + 1, NULL, 10);
			read++;
			continue;
		}
		// Not a key: kept, without its line end, for the write.
		int len = (int)strcspn(line, "\r\n");
		if (len == 0)
			continue;
		if (s_extraLen + len + 2 < EXTRA_MAX) {
			memcpy(s_extra + s_extraLen, line, len);
			s_extraLen += len;
			s_extra[s_extraLen++] = '\r';
			s_extra[s_extraLen++] = '\n';
			kept++;
		}
	}
	fclose(f);
	if (g_display.v[GFX_RES] != DISPLAY_RES_400)
		g_display.v[GFX_RES] = DISPLAY_RES_AUTO;  // PORT: a PC mode reads as Auto
	clamp_stereo(&g_display);
	char d[480];
	display_describe(&g_display, d, sizeof(d));
	dlogf("display: \"%s\" (0x41c680) -- %d key(s), %d other line(s) kept; %s", p, read, kept, d);
	boot_res_write();
	return true;
}

bool display_save(const char* name) {
	if (!name || !name[0])
		return false;
	char p[320];
	cfg_path(name, p, sizeof(p));
	FILE* f = fopen(p, "wb");
	if (!f) {
		dlogf("display: cannot write \"%s\"", p);
		return false;
	}
	bool ok = true;
	for (int k = 0; k < GFX_COUNT && ok; k++)
		ok = fprintf(f, "%s: %ld\r\n", kKeys[k], (long)g_display.v[k]) > 0;
	if (ok && s_extraLen)
		ok = fwrite(s_extra, s_extraLen, 1, f) == 1;
	if (fclose(f) != 0)
		ok = false;
	dlogf("display: wrote \"%s\" (0x41c7a0) -- %s", p, ok ? "ok" : "FAILED");
	boot_res_write();
	return ok;
}

void display_describe(const DisplaySettings* d, char* out, int outSize) {
	int n = 0;
	out[0] = '\0';
	for (int k = 0; k < GFX_COUNT && n >= 0 && n < outSize; k++)
		n += snprintf(out + n, outSize - n, "%s%s %ld", k ? ", " : "", kKeys[k], (long)d->v[k]);
}
