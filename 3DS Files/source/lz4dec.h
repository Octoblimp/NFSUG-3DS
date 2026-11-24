/* NFSUG-3DS: copied from NFSU2-3DS `3DS Files/source/lz4dec.h` (2026-11-12, TASKS.md #30-#36).
 * Addresses and file names in the comments below refer to the NFSU2 binaries/data unless
 * they are marked UG1; UG1-specific changes are marked "UG1". */
#pragma once

#include <3ds.h>

// One LZ4 block (no frame), `n` bytes at `ip`, into exactly `cap` bytes at
// `op`. Every length is checked against both buffers; false on anything
// short, long or malformed.
bool lz4_decode(const u8* ip, u32 n, u8* op, u32 cap);
