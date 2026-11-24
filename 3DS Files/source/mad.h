/* NFSUG-3DS: new for UG1 (2026-11-12, TASKS.md #87). The software EA MAD video decoder,
 * recovered from the retail one in the UG1 GameCube build (Speed.elf, rcmp_mad_codec.cpp).
 * Host-buildable: no 3DS headers. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// One decoded picture: planar YUV 4:2:0, Y then U then V, contiguous, the way
// MAD_FRAME (Speed.elf __9MAD_FRAMEUiUi 0x80202950) lays it out after its
// 16-byte shape header.
typedef struct {
	uint8_t* y;
	uint8_t* u;
	uint8_t* v;
} MadPicture;

typedef struct {
	int width, height;
	uint8_t* store[3];  // allocation per frame (planes plus a guard border)
	MadPicture pic[3];
	int ref;            // picture MADm/MADe predict from, -1 before the first MADk
	int last;           // picture the last decode wrote
	uint32_t frameTime; // 16.16 milliseconds, from the last video chunk
} MadDecoder;

// Chunk tags as read little-endian from the file (MAD_CODEC_is_chunk_for_codec
// 0x802033ac compares against "MADmMADeMADk").
#define MAD_TAG_K 0x6B44414Du /* "MADk" key frame */
#define MAD_TAG_M 0x6D44414Du /* "MADm" predicted frame, becomes the reference */
#define MAD_TAG_E 0x6544414Du /* "MADe" predicted frame, droppable */

bool mad_is_video_tag(uint32_t tag);

// Reads width/height/frame time from a video chunk (8-byte header included).
bool mad_chunk_info(const uint8_t* chunk, size_t len, int* w, int* h, uint32_t* frameTime);

// Allocates three pictures of the given size (multiples of 16). The
// allocator is malloc unless the caller passes one (the 3DS player asks for
// linear memory, which y2r:u reads by DMA).
bool mad_init(MadDecoder* d, int width, int height, void* (*alloc)(size_t), void (*release)(void*));
void mad_free(MadDecoder* d, void (*release)(void*));

// Decodes one MADk/MADm/MADe chunk (8-byte header included; `len` must leave
// at least 8 readable bytes past the bitstream's end -- the bit reader
// prefetches like the retail one). Returns the decoded picture, or NULL for a
// chunk it cannot decode (wrong size, a predicted frame with no reference).
const MadPicture* mad_decode(MadDecoder* d, const uint8_t* chunk, size_t len);
