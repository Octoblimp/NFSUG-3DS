/* NFSUG-3DS: new for UG1 (2026-11-12, TASKS.md #87). See mad.h.
 *
 * A port of the retail EA MAD decoder in the UG1 GameCube build (Speed.elf), function by
 * function. Addresses below are Speed.elf. The retail code keeps its bit reader and block
 * buffers in globals (r13 -0x4f94..-0x4f84, luma 0x803731e8, chroma 0x803735e8, idctinput
 * 0x803739e8, work 0x80373ae8); here they live in a context struct so nothing is shared
 * between decoders. The arithmetic is the retail one, including its 16.16 fixed point, its
 * rounding and its table quirks; differences are marked PORT.
 *
 * Constant tables: mad_tables.h, generated from Speed.elf by tools/mad_tables.py.
 */
#include "mad.h"
#include "mad_tables.h"

#include <stdlib.h>
#include <string.h>

// ---------------------------------------------------------------------------
// Tables built at first use by madinit__Fv (0x802033e4).

static uint32_t s_vlc1[512]; // madvlctbl1 0x80371fe8: indexed by the next 9 bits
static uint32_t s_vlc2[256]; // madvlctbl2 0x803727e8: after nine zero bits, by the next 8
static uint32_t s_vlc3[256]; // madvlctbl3 0x80372be8: after six zero bits, by the next 8
static uint32_t s_vlc4[64];  // madvlctbl4 0x80372fe8: motion/prediction deltas, by 6 bits
static uint8_t s_clip[512];  // clipbiastbl 0x803737e8
static bool s_inited;        // r13 -0x4f88

// PowerPC slw: a shift count of 32..63 gives 0. madinit's fill counts rely on it
// (1 << (9 - length) for a code longer than 9 bits fills nothing).
static uint32_t ppc_slw1(uint32_t count) {
	count &= 0x3f;
	return count >= 32 ? 0u : (1u << count);
}

static uint32_t vlc_entry(uint32_t value, uint32_t discard) {
	// level in bits 22..31 (signed), run in bits 16..21, bits to discard in the low byte
	return value << 22 | (value & 0xfc00u) << 6 | discard;
}

static void madinit(void) {
	// clipbiastbl[v & 0x1ff] = clamp(v, -128, 127) + 128, for v = -256..254. Entry 0xff
	// (v = 255) is never written and stays 0, as in retail.
	for (int v = -256; v < 255; v++) {
		int c = v < -128 ? -128 : (v > 127 ? 127 : v);
		s_clip[v & 0x1ff] = (uint8_t)(c + 128);
	}

	// Escapes in tbl1: 0 -> nine zero bits (tbl2 follows), 1..7 -> six zero bits (tbl3
	// follows), 8..15 -> "000001" (escape: 10-bit level, 6-bit run), 256..383 -> "10" (end).
	s_vlc1[0] = 0x0f;
	for (int i = 1; i < 8; i++)
		s_vlc1[i] = 0x1f;
	for (int i = 0; i < 8; i++)
		s_vlc1[i + 8] = 0x2f;
	for (int i = 0; i < 128; i++)
		s_vlc1[i + 256] = 0x3f;

	// encodetbl1 entries 1..94 (entry 0 is the end code handled above).
	for (int i = 1; i < 0x5f; i++) {
		const uint32_t len = k_mad_encodetbl1[i].length;
		const uint32_t val = k_mad_encodetbl1[i].value;
		const uint32_t code = k_mad_encodetbl1[i].code;
		if ((code & 0xfc00u) == 0) {
			const uint32_t n = ppc_slw1(0xeu - len);
			for (uint32_t k = 0; k < n; k++)
				s_vlc3[(code >> 2) + k] = vlc_entry(val, len - 6);
		} else {
			const uint32_t n = ppc_slw1(9u - len);
			for (uint32_t k = 0; k < n; k++)
				s_vlc1[(code >> 7) + k] = vlc_entry(val, len);
		}
	}

	for (int i = 0; i < 0x80; i++) {
		const uint32_t len = k_mad_encodetbl2[i].length;
		const uint32_t val = k_mad_encodetbl2[i].value;
		const uint32_t code = k_mad_encodetbl2[i].code;
		if ((code & 0x8000u) == 0) {
			const uint32_t n = ppc_slw1(0x11u - (len + 8));
			for (uint32_t k = 0; k < n; k++)
				s_vlc2[(code >> 7) + k] = vlc_entry(val, len - 1);
		} else {
			const uint32_t n = ppc_slw1(0xeu - (len + 8));
			for (uint32_t k = 0; k < n; k++)
				s_vlc3[(code >> 10) + k] = vlc_entry(val, len + 2);
		}
	}

	// Deltas: "0" -> 0 (1 bit); "10xxxx" -> xxxx + 1; "11xxxx" -> xxxx - 16 (6 bits).
	for (int i = 0; i < 32; i++)
		s_vlc4[i] = 1;
	for (int i = 0; i < 16; i++) {
		s_vlc4[i + 0x20] = (uint32_t)(i + 1) << 22 | 6;
		s_vlc4[i + 0x30] = (uint32_t)(i - 16) << 22 | 6;
	}
	s_inited = true;
}

// ---------------------------------------------------------------------------
// Decode state: the retail globals.

typedef struct {
	uint32_t win;     // r13 -0x4f90: the next 32 bits, MSB first
	int bits;         // r13 -0x4f8c: valid bits in win
	const uint8_t* p; // r13 -0x4f94: next 16-bit little-endian word
	int inter;        // r13 -0x4f84: MADm/MADe
	int32_t quant[64];   // madquant 0x803730e8
	int32_t coef[64];    // idctinput 0x803739e8
	int32_t work[64];    // work 0x80373ae8
	int32_t luma[256];   // luma 0x803731e8: 16x16, 16.16
	int32_t chroma[128]; // chroma 0x803735e8: U 8x8 then V 8x8
} MadState;

// fixedmult (0x8022ce84): the 16.16 product, rounded.
static inline int32_t fixedmult(int32_t a, int32_t b) {
	return (int32_t)(((int64_t)a * b + 0x8000) >> 16);
}

// discardbits__Fi (0x802036f4).
static inline void discardbits(MadState* s, int n) {
	s->win <<= n;
	s->bits -= n;
	if (s->bits <= 15) {
		const uint32_t w = (uint32_t)s->p[0] | ((uint32_t)s->p[1] << 8);
		s->win |= w << (16 - s->bits);
		s->bits += 16;
		s->p += 2;
	}
}

// getdelta__Fv (0x8020374c).
static inline int getdelta(MadState* s) {
	const uint32_t e = s_vlc4[s->win >> 26];
	discardbits(s, (int)(e & 0xff));
	return (int32_t)e >> 22;
}

// MAD_initdecode__FPCUsii (0x80203af0).
static void initdecode(MadState* s, const uint8_t* bits, int inter, int qscale) {
	if (!s_inited)
		madinit();
	s->bits = 32;
	s->win = (uint32_t)bits[1] << 24 | (uint32_t)bits[0] << 16 | (uint32_t)bits[3] << 8 | bits[2];
	s->p = bits + 4;
	s->inter = inter;
	s->quant[0] = fixedmult(k_mad_quanttbl[0] << 16, k_mad_idctprescale[0]);
	for (int i = 1; i < 64; i++)
		s->quant[i] = fixedmult(qscale * k_mad_quanttbl[i] * 0x2000, k_mad_idctprescale[i]);
}

// madvlcdecode (0x80203f58): one intra block's coefficients into coef[], dequantised.
// Returns 1 + the index past the last coefficient, so 1 means DC only.
static int madvlcdecode(MadState* s) {
	s->coef[0] = ((int32_t)s->win >> 24) * s->quant[0];
	discardbits(s, 8);
	memset(s->coef + 1, 0, 63 * sizeof(int32_t));
	int i = 1;
	for (;;) {
		uint32_t e = s_vlc1[s->win >> 23];
		uint32_t n = e & 0xff;
		if (n > 9) {
			if ((e & 0x20) == 0) {
				if ((e & 0x10) == 0) {
					discardbits(s, 9);
					e = s_vlc2[s->win >> 24];
				} else {
					discardbits(s, 6);
					e = s_vlc3[s->win >> 24];
				}
				n = e & 0xff;
			} else {
				if (e & 0x10) {
					discardbits(s, 2); // end of block
					return i;
				}
				discardbits(s, 6); // escape: the next 16 bits are level:10, run:6
				e = s->win;
				n = 16;
			}
		}
		discardbits(s, (int)n);
		const int k = i + (int)((e >> 16) & 0x3f);
		// PORT: retail has no bound here; a corrupt run would write past idctinput.
		if (k > 63)
			return i;
		i = k + 1;
		const int z = k_mad_zigzag[k];
		s->coef[z] = ((int32_t)e >> 22) * s->quant[z];
	}
}

// IdctColumn (0x802040c8): one coefficient row in, one transposed column of work out.
static void idct_column(const int32_t* in, int32_t* out) {
	const int32_t a1 = in[1], a3 = in[3], a5 = in[5], a7 = in[7];
	if (a1 == 0 && in[2] == 0 && a3 == 0 && in[4] == 0 && a5 == 0 && in[6] == 0 && a7 == 0) {
		for (int k = 0; k < 8; k++)
			out[k * 8] = in[0];
		return;
	}
	const int32_t t2 = fixedmult((a5 - a3) + (a1 - a7), 0x61f8);
	const int32_t t3 = fixedmult(a5 - a3, 0x8a8c) + t2;
	const int32_t t4 = fixedmult((a1 + a7) - (a5 + a3), 0xb505);
	const int32_t t5 = fixedmult(a1 - a7, 0x14e7b);
	const int32_t d = in[0] - in[4];
	const int32_t s = in[0] + in[4];
	const int32_t o0 = a5 + a3 + a1 + a7 + (t5 - t2);
	const int32_t o1 = (t5 - t2) + t4;
	const int32_t m = fixedmult(in[2] - in[6], 0xb505);
	const int32_t e = in[2] + in[6] + m;
	const int32_t s0 = s + e, s1 = s - e;
	const int32_t d0 = d + m, d1 = d - m;
	out[0x38] = s0 - o0;
	out[0x00] = s0 + o0;
	out[0x08] = d0 + o1;
	out[0x10] = d1 + t4 + t3;
	out[0x18] = s1 + t3;
	out[0x20] = s1 - t3;
	out[0x28] = d1 - (t4 + t3);
	out[0x30] = d0 - o1;
}

// IdctRow (0x80204268): one row of work in, one row of the block out.
static void idct_row(const int32_t* in, int32_t* out) {
	const int32_t p = in[5] - in[3];
	const int32_t q = in[5] + in[3];
	const int32_t r = in[1] - in[7];
	const int32_t t = in[1] + in[7];
	const int32_t t1 = fixedmult(p + r, 0x61f8);
	const int32_t t3 = fixedmult(p, 0x8a8c) + t1;
	const int32_t t2 = fixedmult(t - q, 0xb505);
	const int32_t t4 = fixedmult(r, 0x14e7b);
	const int32_t d = in[0] - in[4];
	const int32_t s = in[0] + in[4];
	const int32_t o0 = q + t + (t4 - t1);
	const int32_t o1 = (t4 - t1) + t2;
	const int32_t m = fixedmult(in[2] - in[6], 0xb505);
	const int32_t e = in[2] + in[6] + m;
	const int32_t s0 = s + e, s1 = s - e;
	const int32_t d0 = d + m, d1 = d - m;
	out[7] = s0 - o0;
	out[0] = s0 + o0;
	out[1] = d0 + o1;
	out[2] = d1 + t2 + t3;
	out[3] = s1 + t3;
	out[4] = s1 - t3;
	out[5] = d1 - (t2 + t3);
	out[6] = d0 - o1;
}

// idctcompute (0x8020439c): coef -> an 8x8 block at `out`, rows `stride` ints apart.
static void idctcompute(MadState* s, int32_t* out, int stride) {
	for (int r = 0; r < 8; r++)
		idct_column(s->coef + r * 8, s->work + r);
	for (int r = 0; r < 8; r++)
		idct_row(s->work + r * 8, out + r * stride);
}

// dcblock__FPii (0x80203790).
static void dcblock(const MadState* s, int32_t* out, int stride) {
	for (int r = 0; r < 8; r++, out += stride)
		for (int c = 0; c < 8; c++)
			out[c] = s->coef[0];
}

// getluma__FPCUciPii (0x802037f0) / getchroma__FPCUciPii (0x8020388c): a predicted 8x8
// block, the reference pixels plus a flat delta, into 16.16. They differ only in the
// destination stride (16 for luma, 8 for chroma).
static void getblock(const uint8_t* src, int srcStride, int32_t* out, int outStride, int add) {
	for (int r = 0; r < 8; r++, src += srcStride, out += outStride)
		for (int c = 0; c < 8; c++)
			out[c] = (int32_t)(((uint32_t)src[c] + (uint32_t)add) << 16);
}

// setluma__FPCiPUci (0x80203928) / setchroma__FPCiPUci (0x80203a4c): the integer part of
// each 16.16 value (the high halfword the PowerPC code loads), through clipbiastbl.
static void setblock(const int32_t* in, int n, uint8_t* dst, int stride) {
	for (int r = 0; r < n; r++, in += n, dst += stride)
		for (int c = 0; c < n; c++)
			dst[c] = s_clip[(in[c] >> 16) & 0x1ff];
}

// One block of a macroblock: predicted when its bit is set in `mask`, else intra.
static void block(MadState* s, uint32_t mask, uint32_t bit, const uint8_t* ref, int refStride,
                  int32_t* out, int outStride) {
	if (mask & bit) {
		const int add = getdelta(s) * 2 - 0x80;
		getblock(ref, refStride, out, outStride, add);
	} else if (madvlcdecode(s) == 1) {
		dcblock(s, out, outStride);
	} else {
		idctcompute(s, out, outStride);
	}
}

// MAD_decodemacroblock__FPCUcN20PUcN23i (0x80203bc8).
static void decodemacroblock(MadState* s, const uint8_t* refY, const uint8_t* refU, const uint8_t* refV,
                             uint8_t* outY, uint8_t* outU, uint8_t* outV, int stride) {
	const int cstride = stride >> 1;
	uint32_t mask = 0;
	if (s->inter) {
		mask = s->win;
		if ((mask & 0xc0000000u) == 0) {
			mask = 0; // "00": every block intra, no motion vector
			discardbits(s, 2);
		} else {
			if ((int32_t)mask < 0) {
				mask = 0x3ff; // "1": every block predicted
				discardbits(s, 1);
			} else {
				mask >>= 24; // "01xxxxxx": xxxxxx picks the predicted blocks
				discardbits(s, 8);
			}
			const int mx = getdelta(s);
			const int my = getdelta(s);
			refY += my * stride + mx;
			const int c = (my >> 1) * cstride + (mx >> 1);
			refU += c;
			refV += c;
		}
	}
	block(s, mask, 0x01, refY, stride, s->luma, 16);
	block(s, mask, 0x02, refY + 8, stride, s->luma + 8, 16);
	block(s, mask, 0x04, refY + stride * 8, stride, s->luma + 128, 16);
	block(s, mask, 0x08, refY + stride * 8 + 8, stride, s->luma + 136, 16);
	block(s, mask, 0x10, refU, cstride, s->chroma, 8);
	block(s, mask, 0x20, refV, cstride, s->chroma + 64, 8);
	setblock(s->luma, 16, outY, stride);
	setblock(s->chroma, 8, outU, cstride);
	setblock(s->chroma + 64, 8, outV, cstride);
}

// ---------------------------------------------------------------------------
// MAD_CODEC_INTERNAL

static uint32_t rd32(const uint8_t* p) {
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }

bool mad_is_video_tag(uint32_t tag) {
	return tag == MAD_TAG_K || tag == MAD_TAG_M || tag == MAD_TAG_E;
}

// DecodeChunk (0x80202cb0) reads, from the chunk start: +0xc the frame time (16.16 ms;
// it computes the frame rate as 1000 / (t * 2^-16)), +0x10 width, +0x12 height,
// +0x15 the quantiser scale (signed byte), +0x18 the bitstream.
#define MAD_HDR 0x18

bool mad_chunk_info(const uint8_t* chunk, size_t len, int* w, int* h, uint32_t* frameTime) {
	if (len < MAD_HDR || !mad_is_video_tag(rd32(chunk)))
		return false;
	if (frameTime)
		*frameTime = rd32(chunk + 0xc);
	if (w)
		*w = rd16(chunk + 0x10);
	if (h)
		*h = rd16(chunk + 0x12);
	return true;
}

// A guard band around each picture: motion vectors reach 16 pixels past the frame
// (getdelta's range is -16..16), and retail reads whatever memory sits there. The planes
// stay contiguous, so reads across a plane edge see the neighbouring plane as in retail;
// reads past either end see the zeroed band instead of another allocation.
static size_t guard(int width) { return (size_t)17 * (size_t)width + 32; }

bool mad_init(MadDecoder* d, int width, int height, void* (*alloc)(size_t), void (*release)(void*)) {
	memset(d, 0, sizeof(*d));
	if (width <= 0 || height <= 0 || (width & 15) || (height & 15))
		return false;
	if (!alloc)
		alloc = malloc;
	d->width = width;
	d->height = height;
	d->ref = -1;
	d->last = -1;
	const size_t plane = (size_t)width * height;
	const size_t total = guard(width) * 2 + plane * 3 / 2;
	for (int i = 0; i < 3; i++) {
		d->store[i] = (uint8_t*)alloc(total);
		if (!d->store[i]) {
			mad_free(d, release);
			return false;
		}
		memset(d->store[i], 0, total);
		d->pic[i].y = d->store[i] + guard(width);
		d->pic[i].u = d->pic[i].y + plane;
		d->pic[i].v = d->pic[i].y + plane * 5 / 4;
	}
	return true;
}

void mad_free(MadDecoder* d, void (*release)(void*)) {
	if (!release)
		release = free;
	for (int i = 0; i < 3; i++) {
		if (d->store[i])
			release(d->store[i]);
		d->store[i] = NULL;
	}
}

const MadPicture* mad_decode(MadDecoder* d, const uint8_t* chunk, size_t len) {
	int w, h;
	uint32_t ft;
	if (!mad_chunk_info(chunk, len, &w, &h, &ft) || w != d->width || h != d->height)
		return NULL;
	const uint32_t tag = rd32(chunk);
	const bool inter = tag != MAD_TAG_K;
	if (inter && d->ref < 0)
		return NULL; // retail would read through a null reference frame
	d->frameTime = ft;

	// CreateKorM (0x802031b8) / CreateE (0x8020325c) take a free frame; never the
	// reference and never the picture handed out last (the caller may still be showing it).
	int out = 0;
	while (out == d->ref || out == d->last)
		out++;

	static MadState s; // PORT: the retail globals; one decode at a time
	initdecode(&s, chunk + MAD_HDR, inter ? 1 : 0, (int)(int8_t)chunk[0x15]);

	const MadPicture* ref = inter ? &d->pic[d->ref] : &d->pic[out];
	const MadPicture* dst = &d->pic[out];
	const int cw = w / 2;
	for (int y = 0; y < h; y += 16) {
		for (int x = 0; x < w; x += 16) {
			const int lo = y * w + x;
			const int co = (y / 2) * cw + x / 2;
			decodemacroblock(&s, ref->y + lo, ref->u + co, ref->v + co,
			                 dst->y + lo, dst->u + co, dst->v + co, w);
		}
	}
	// A key frame or a MADm becomes the reference; a MADe does not.
	if (tag != MAD_TAG_E)
		d->ref = out;
	d->last = out;
	return dst;
}
