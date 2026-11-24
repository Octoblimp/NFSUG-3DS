/* NFSUG-3DS pcprofile.c -- new for UG1 (TASKS.md #51): the PC build's profile list.
 * See pcprofile.h for the file and the Speed.exe functions each part follows. */
#include "pcprofile.h"
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "dbglog.h"

static void plog(const char* fmt, ...) {
	char b[400];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	dbglog_line("pcprofile: ", b);
}

static char s_dir[256] = "/3ds/NFSUG/SAVE/NFS Underground";

void pcprof_set_dir(const char* dir) {
	snprintf(s_dir, sizeof(s_dir), "%s", dir);
	size_t n = strlen(s_dir);
	while (n > 1 && (s_dir[n - 1] == '/' || s_dir[n - 1] == '\\'))
		s_dir[--n] = '\0';
}

const char* pcprof_dir(void) { return s_dir; }

static void list_path(char* out, size_t cap) {
	snprintf(out, cap, "%s/Profiles.usr", s_dir);
}

// The name compare in 0x418330 and 0x41d2a0: bytes '`' < c < '{' (a-z) are folded with & 0x5f.
static int fold(int c) {
	return (c > '`' && c < '{') ? (c & 0x5f) : c;
}

static bool same_name(const char* a, const char* b) {
	for (;; a++, b++) {
		const int x = fold((unsigned char)*a), y = fold((unsigned char)*b);
		if (x != y)
			return false;
		if (!x)
			return true;
	}
}

bool pcprof_has(const PcProfiles* l, const char* name) {
	for (int i = 0; i < l->count; i++)
		if (same_name(l->names[i], name))
			return true;
	return false;
}

bool pcprof_read(PcProfiles* l) {
	memset(l, 0, sizeof(*l));
	char path[300];
	list_path(path, sizeof(path));
	FILE* f = fopen(path, "rb");
	if (!f)
		return false;
	u32 count = 0;
	bool ok = fread(&count, 4, 1, f) == 1;
	for (u32 i = 0; ok && i < count; i++) {
		char rec[PCPROF_RECORD];
		if (fread(rec, PCPROF_RECORD, 1, f) != 1) {
			ok = false;
			break;
		}
		if (l->count < PCPROF_LIST_MAX) {
			memcpy(l->names[l->count], rec, PCPROF_RECORD);
			l->names[l->count][PCPROF_RECORD - 1] = '\0';
			l->count++;
		}
	}
	fclose(f);
	if (count > PCPROF_LIST_MAX)
		plog("%s holds %lu profiles; the first %d are read", path,
			(unsigned long)count, PCPROF_LIST_MAX);
	if (!ok)
		plog("%s is short (%lu profiles named, %d read)", path, (unsigned long)count, l->count);
	return ok;
}

// The sdmc devoptab has no mkdir -p (NFSU2-3DS profile_save.c mkdirChain); 0x41d2a0 calls
// CreateDirectoryA on the save dir before writing.
static void make_dirs(const char* dir) {
	char tmp[256];
	snprintf(tmp, sizeof(tmp), "%s", dir);
	char* p = strchr(tmp, ':');
	p = p ? p + 1 : tmp;
	if (*p == '/')
		p++;
	for (; *p; p++) {
		if (*p != '/')
			continue;
		*p = '\0';
		mkdir(tmp, 0777);
		*p = '/';
	}
	mkdir(tmp, 0777);
}

bool pcprof_put_front(const char* name) {
	PcProfiles l;
	pcprof_read(&l);
	int at = -1;
	for (int i = 0; i < l.count; i++)
		if (same_name(l.names[i], name)) {
			at = i;
			break;
		}
	char front[PCPROF_RECORD];
	if (at >= 0) {
		// Found: the entries above it move down one and it takes the top, keeping the list's
		// own spelling of the name.
		memcpy(front, l.names[at], PCPROF_RECORD);
	} else {
		memset(front, 0, sizeof(front));
		snprintf(front, sizeof(front), "%s", name);
		at = l.count < PCPROF_LIST_MAX ? l.count++ : PCPROF_LIST_MAX - 1;
	}
	memmove(l.names[1], l.names[0], (size_t)at * PCPROF_RECORD);
	memcpy(l.names[0], front, PCPROF_RECORD);

	make_dirs(s_dir);
	char path[300];
	list_path(path, sizeof(path));
	FILE* f = fopen(path, "wb");
	if (!f) {
		plog("cannot write %s (errno %d)", path, errno);
		return false;
	}
	const u32 count = (u32)l.count;
	bool ok = fwrite(&count, 4, 1, f) == 1;
	// Retail copies each name into a 32-byte stack buffer and writes all 32 bytes, so the bytes
	// after the NUL are whatever the stack held; here they are zero.
	for (int i = 0; ok && i < l.count; i++) {
		char rec[PCPROF_RECORD] = { 0 };
		snprintf(rec, sizeof(rec), "%s", l.names[i]);
		ok = fwrite(rec, PCPROF_RECORD, 1, f) == 1;
	}
	ok = (fclose(f) == 0) && ok;
	if (!ok)
		plog("writing %s failed", path);
	return ok;
}

// Speed.exe 0x41dd60 (profile delete, after GenericDialog's OK: 0x41d0b0). Profiles.usr is
// written back without the name (a-z folded; the count drops by every match, the last match's
// record is the one left out), then the profile's files go, each only if it is there:
// "<name>_autosave.ugd" and "<name>0.ugd" .. "<name>7.ugd" (0x41dc10, slots -1..7),
// "<name>0.pro", "<name>.cfg", "<name>.opt". A file that will not go fails the delete (retail
// returns 0 and the screen shows "An error occured whilst deleting profile!").
bool pcprof_delete(const char* name) {
	PcProfiles l;
	pcprof_read(&l);
	int at = -1, left = l.count;
	for (int i = 0; i < l.count; i++)
		if (same_name(l.names[i], name)) {
			left--;
			at = i;
		}
	char path[320];
	if (at >= 0) {
		make_dirs(s_dir);
		list_path(path, sizeof(path));
		FILE* f = fopen(path, "wb");
		if (!f) {
			plog("cannot write %s (errno %d)", path, errno);
			return false;
		}
		const u32 count = (u32)left;
		bool ok = fwrite(&count, 4, 1, f) == 1;
		for (int i = 0; ok && i < l.count; i++) {
			if (i == at)
				continue;
			char rec[PCPROF_RECORD] = { 0 };
			snprintf(rec, sizeof(rec), "%s", l.names[i]);
			ok = fwrite(rec, PCPROF_RECORD, 1, f) == 1;
		}
		ok = (fclose(f) == 0) && ok;
		if (!ok) {
			plog("writing %s failed", path);
			return false;
		}
	}
	char files[11][PCPROF_RECORD + 16];
	int n = 0;
	snprintf(files[n++], sizeof(files[0]), "%s_autosave.ugd", name);
	for (int k = 0; k < 8; k++)
		snprintf(files[n++], sizeof(files[0]), "%s%d.ugd", name, k);
	snprintf(files[n++], sizeof(files[0]), "%s0.pro", name);
	snprintf(files[n++], sizeof(files[0]), "%s.cfg", name);
	snprintf(files[n++], sizeof(files[0]), "%s.opt", name);
	for (int k = 0; k < n; k++) {
		snprintf(path, sizeof(path), "%s/%s", s_dir, files[k]);
		struct stat st;
		if (stat(path, &st) == 0 && remove(path) != 0) {
			plog("cannot delete %s (errno %d)", path, errno);
			return false;
		}
	}
	return true;
}
