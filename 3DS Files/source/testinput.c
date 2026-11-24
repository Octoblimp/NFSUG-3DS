// NFSUG-3DS PORT test hook: see testinput.h.
#define TESTINPUT_IMPL
#include "testinput.h"

#include <stdio.h>
#include <stdlib.h>

#include "dbglog.h"

#define KEYS_PATH "/nfsug_keys.txt"
#define POLL_TICKS (SYSCLOCK_ARM11 / 1000ULL * 30ULL) // 30 ms

static bool s_on;
static u32 s_file;       // the file's mask, as last read
static u64 s_nextPoll;
static u32 s_held, s_prev;

void testinput_enable(bool on) {
	if (on && s_on)
		return;
	s_on = on;
	if (on) {
		// A stale mask from an earlier run would hold buttons down from the first frame.
		FILE* f = fopen(KEYS_PATH, "w");
		if (f) {
			fputs("0\n", f);
			fclose(f);
		}
		dbglog_line("", "testinput: on (test hook: buttons from " KEYS_PATH ")");
	}
}

static void poll_file(void) {
	const u64 now = svcGetSystemTick();
	if (now < s_nextPoll)
		return;
	s_nextPoll = now + POLL_TICKS;
	FILE* f = fopen(KEYS_PATH, "r");
	if (!f)
		return;
	char line[32];
	if (fgets(line, sizeof(line), f))
		s_file = (u32)strtoul(line, NULL, 16);
	fclose(f);
}

void testinput_scan(void) {
	hidScanInput();
	if (!s_on)
		return;
	poll_file();
	s_prev = s_held;
	s_held = hidKeysHeld() | s_file;
}

u32 testinput_down(void) {
	return s_on ? s_held & ~s_prev : hidKeysDown();
}

u32 testinput_held(void) {
	return s_on ? s_held : hidKeysHeld();
}

u32 testinput_up(void) {
	return s_on ? s_prev & ~s_held : hidKeysUp();
}

void testinput_enable_if_present(void) {
	if (s_on)
		return;
	FILE* f = fopen(KEYS_PATH, "r");
	if (!f)
		return;
	fclose(f);
	testinput_enable(true);
}
