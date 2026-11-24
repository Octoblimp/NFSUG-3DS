// NFSUG-3DS PORT test hook: buttons from a file, so the Azahar test scripts can drive the game
// without the emulator window having keyboard focus (Azahar must never take the foreground).
//
// With DebugFileInput=1 in nfsug_config.txt, or when the file is there at boot, the game reads
// /nfsug_keys.txt (sdmc root) every ~30 ms: one line, the held 3DS buttons as a hex mask
// (KEY_A = 0x1 ...). That mask is ORed into the pad, and hidKeysDown/Up
// are worked out from the combined held state, so a key both pressed in the window and written
// to the file counts once. Off (the default), these are libctru's own.
//
// The files that read the pad include this after <3ds.h>; the macros route the calls here.
#pragma once
#include <3ds.h>

void testinput_enable(bool on);
// On when /nfsug_keys.txt is there at boot (the test scripts create it; it is never on hardware).
void testinput_enable_if_present(void);
void testinput_scan(void);
u32 testinput_down(void);
u32 testinput_held(void);
u32 testinput_up(void);

#ifndef TESTINPUT_IMPL
#define hidScanInput() testinput_scan()
#define hidKeysDown() testinput_down()
#define hidKeysHeld() testinput_held()
#define hidKeysUp() testinput_up()
#endif
