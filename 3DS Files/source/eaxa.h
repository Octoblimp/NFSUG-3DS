/* NFSUG-3DS: new for UG1 (2026-11-12, TASKS.md #31). EA-XA v2 ("EA ADPCM R2"), the sound in
 * UG1's PC movies (.mad SCDl chunks), its SNDSTREAMS .ast streams and its .abk banks.
 *
 * Neither sister port decodes it on the 3DS (NFSU2-3DS converts its sound on the PC); the format
 * is the public one (ffmpeg adpcm.c AV_CODEC_ID_ADPCM_EA_R2, vgmstream ea_xa_decoder.c
 * decode_ea_xa_v2). One channel is a run of 28-sample frames:
 *   - byte 0xEE, then two big-endian s16 (the history: last sample, the one before), then 28
 *     big-endian s16 samples (61 bytes);
 *   - else byte (coefficient index << 4 | shift), then 14 bytes of 4-bit samples, high nibble
 *     first (15 bytes): s = clamp16(((nibble << 28) >> (shift + 8)) + c1*h1 + c2*h2) >> 8.
 * The history carries on from one chunk to the next. Checked against ffmpeg by
 * tools/eaxa_check.py. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define EAXA_FRAME_SAMPLES 28

typedef struct {
	int32_t h1, h2; // the last sample and the one before
} EaxaChannel;

// Decodes `samples` samples of one channel from `src` (`len` bytes) into out[0], out[stride], ...
// Returns the bytes used (whole frames), or -1 when `src` runs out first.
int eaxa_decode(EaxaChannel* c, const uint8_t* src, size_t len, int16_t* out, int stride, int samples);

// An EA SCHl stream header ("PT" + platform, then tag/length/big-endian value records): the
// tags this port reads. EA's defaults stand for a tag that is not there.
typedef struct {
	uint32_t rate;     // 0x84, default 22050
	int channels;      // 0x82, default 1
	uint32_t samples;  // 0x85, 0 when not given
	int version;       // 0x80
	int codec;         // 0xA0 (the newer codec tag), -1 when not given
	uint32_t dataOffset; // 0x88, a bank (BNKl) sound's data, from the BNKl start; 0 when not given
} EaStreamHeader;

// `p` points just past the 8-byte SCHl chunk header (or at a BNKl entry's "PT" header); `len` is
// what follows it.
bool ea_parse_schl(const uint8_t* p, size_t len, EaStreamHeader* h);

// One SCDl chunk of EA-XA v2 (`p` just past its 8-byte header): u32 sample count, a u32 offset
// per channel (counted from the end of that table), then each channel's frames. Decodes up to
// `maxSamples` samples per channel into `out`, channels interleaved. Returns the samples per
// channel, or -1 when the chunk is malformed.
int eaxa_decode_scdl(EaxaChannel* ch, int channels, const uint8_t* p, size_t len, int16_t* out,
	int maxSamples);

// An EA BNK sound bank ("BNKl", found inside the PC's .abk files): u8 version at +4, u16 entry
// count at +6, then one u32 per entry (at +0x14 from version 4 on, +0x0C before), each counted
// from its own slot to the entry's "PT" header, 0 for an empty entry. Each sound is one unchunked
// run of EA-XA v2 frames at the BNKl start + header tag 0x88 (vgmstream: "flat" layout).
// `p` points at "BNKl". Returns the entry count, or -1.
int ea_bnk_count(const uint8_t* p, size_t len);
// Entry i's header; false when it is empty or unreadable.
bool ea_bnk_entry(const uint8_t* p, size_t len, int i, EaStreamHeader* h);
