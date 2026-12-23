/* NFSUG-3DS: new for UG1 (2026-11-12, TASKS.md #87). See madplay.h.
 *
 * Retail plays a movie through RCMP (MovieStart 0x801bba38 / MovieUpdate 0x801bbae8): the
 * demuxer hands chunks to the codec whose MAD_CODEC_is_chunk_for_codec (0x802033ac) claims them,
 * and MAD_CODEC_INTERNAL::GetFrame (0x80203084) catches up with the clock before decoding:
 *   - more than 2 frames behind: drop the current chunk and every one after it up to the next
 *     MADk (key frame);
 *   - 1 or 2 frames behind: drop up to that many MADe chunks (the predicted frames nothing
 *     predicts from);
 *   - then decode one chunk.
 * The worker below does the same against the 3DS clock.
 *
 * PORT: the threading. On the main thread, decoding e3_title took 21 ms a frame on average (36 ms
 * at worst) out of a 33.4 ms frame, on top of drawing, and 205 of its 468 frames were dropped
 * (Azahar, 2026-11-12). The worker runs on core 2, the New 3DS core the game itself does not use:
 * it reads, decodes and converts up to three frames ahead of the one on screen and queues each
 * picture with its frame number, so a frame that takes longer than its 33.4 ms (e3_title's
 * slowest take 37) borrows time from the quick ones around it. The main thread shows the newest
 * queued picture whose time has come. Six textures: the one drawn now, the one drawn last frame
 * (the GPU may still be reading it), three queued and the one Y2R is writing.
 *
 * PORT: the reading. The chunks are read through a 512 KB block with no seeks. The first version
 * skipped the audio chunks with fseek, which throws stdio's buffer away, so every skip read a
 * fresh 64 KB: na_boot needs 6 KB a frame and spent 13 ms a frame on the SD.
 *
 * The sound (#31): retail's demuxer gives the SCHl/SCDl chunks to the EA-XA codec beside the
 * video one. Here the worker decodes each SCDl as skip_to_video() reaches it (eaxa.c, checked
 * bit-exact against ffmpeg by tools/eaxa_check.py) into one of MADPLAY_WB PCM16 buffers, and queues
 * it on audio.c's cutscene voice. Buffers decoded before the clock starts are held and queued
 * when it does, so the sound starts with frame 0. Video frames dropped to catch
 * up never drop sound: the drop loops go through skip_to_video() too. PORT: the DSP plays the sound
 * at its own rate and the pictures follow the ARM clock; neither corrects the other (retail
 * neither: its movie clock is the frame timer).
 *
 * PORT: the start (2026-11-13). The clock and the sound start once MADPLAY_PRIME pictures are
 * queued (or the clip has ended), with the first of them due at once -- NFSHP2-3DS's
 * aviplayer_open() does the same with one frame decoded before its clock. The first version
 * started the clock on the first picture with nothing queued behind it, so a slow decode or SD
 * read in the first few frames left the worker more than 2 frames behind, and GetFrame's rule
 * dropped everything up to the next MADk (every 15th frame in the clips): the movie seemed to
 * start up to half a second in. It also cut the sound's first frame: the SCHl comes after the
 * first MADk, so the voice could only start on the second picture.
 *
 * The Y2R part follows NFSU2-3DS vp6/vp6_display.c (#197) -- y2r_configure() / y2r_convert():
 * three YUV420 planes in by DMA, RGB565 in the GPU's 8x8-tile order out, straight into the
 * texture. mad.c's pictures are contiguous Y|U|V at stride = width, so no gaps are needed. The
 * clips are studio-range YUV (black at Y=16, measured on na_boot/PSA/e3_title with
 * tools/mad_check.py), hence COEFFICIENT_ITU_R_BT_601_SCALING, which expands 16-235 to 0-255.
 */
#include "madplay.h"

#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"
#include "dbglog.h"

#define TOP_W 400.0f
#define TOP_H 240.0f
#define SLACK 16 // mad_decode's bit reader reads up to 8 bytes past the bitstream
#define Y2R_TIMEOUT_NS 200000000LL
#define BLOCK (512 * 1024)
#define WORKER_STACK (64 * 1024)
#define MADPLAY_PRIME 3 // pictures queued before the clock starts (see the comment at the top)

static void mlog(const char* fmt, ...) {
	char b[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	dbglog_line("[movie] ", b);
}

static u32 rd32(const u8* p) {
	return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static void* lin_alloc(size_t n) { return linearMemAlign(n, 128); }
static void lin_free(void* p) { linearFree(p); }

// ---- reading -------------------------------------------------------------------------------

// Moves what is left of the block to its start and reads the rest of it from the file.
static bool rd_fill(MadPlayer* p) {
	const u32 left = p->blkLen - p->blkPos;
	memmove(p->blk, p->blk + p->blkPos, left);
	const u64 t0 = svcGetSystemTick();
	const size_t n = fread(p->blk + left, 1, BLOCK - left, p->f);
	p->ioTicks += svcGetSystemTick() - t0;
	p->blkLen = left + (u32)n;
	p->blkPos = 0;
	return n > 0;
}

static bool rd_bytes(MadPlayer* p, void* dst, u32 n) {
	u8* d = dst;
	while (n) {
		if (p->blkPos == p->blkLen && !rd_fill(p))
			return false;
		u32 c = p->blkLen - p->blkPos;
		if (c > n)
			c = n;
		memcpy(d, p->blk + p->blkPos, c);
		p->blkPos += c;
		d += c;
		n -= c;
	}
	return true;
}

static bool rd_skip(MadPlayer* p, u32 n) {
	while (n) {
		if (p->blkPos == p->blkLen && !rd_fill(p))
			return false;
		u32 c = p->blkLen - p->blkPos;
		if (c > n)
			c = n;
		p->blkPos += c;
		n -= c;
	}
	return true;
}

// Reads the next chunk header into nextTag/nextSize; 0/0 at the end of the file.
static void read_header(MadPlayer* p) {
	u8 h[8];
	p->nextTag = p->nextSize = 0;
	if (!rd_bytes(p, h, 8))
		return;
	const u32 tag = rd32(h), size = rd32(h + 4);
	if (size < 8)
		return;
	p->nextTag = tag;
	p->nextSize = size;
}

// Skips the chunk whose header was read ahead, then reads the next header.
static void skip_chunk(MadPlayer* p) {
	if (!p->nextSize)
		return;
	if (!rd_skip(p, p->nextSize - 8)) {
		p->nextTag = p->nextSize = 0;
		return;
	}
	read_header(p);
}

// Reads the chunk whose header was read ahead into buf (header included), then the next header.
static bool load_chunk(MadPlayer* p, u32* size) {
	const u32 n = p->nextSize;
	if (n + SLACK > p->cap) {
		u8* nb = realloc(p->buf, n + SLACK);
		if (!nb)
			return false;
		p->buf = nb;
		p->cap = n + SLACK;
	}
	memcpy(p->buf, &p->nextTag, 4); // little-endian host: the bytes as they were in the file
	memcpy(p->buf + 4, &p->nextSize, 4);
	const bool ok = rd_bytes(p, p->buf + 8, n - 8);
	memset(p->buf + n, 0, SLACK);
	*size = n;
	read_header(p);
	return ok;
}

// ---- sound ---------------------------------------------------------------------------------

#define TAG(a, b, c, d) ((u32)(a) | (u32)(b) << 8 | (u32)(c) << 16 | (u32)(d) << 24)
#define TAG_SCHL TAG('S', 'C', 'H', 'l')
#define TAG_SCDL TAG('S', 'C', 'D', 'l')

static void audio_queue(MadPlayer* p, ndspWaveBuf* wb) {
	// An underrun: none of the clip's buffers left playing when the next one comes.
	bool live = false;
	for (int i = 0; i < MADPLAY_WB && !live; i++)
		live = &p->wb[i] != wb && (p->wb[i].status == NDSP_WBUF_QUEUED || p->wb[i].status == NDSP_WBUF_PLAYING);
	if (!live && p->audioQueued)
		p->underruns++;
	audioCutsceneQueue(wb);
	p->audioQueued++;
}

// The clock has started with frame k: the voice starts with every buffer decoded so far, less
// the sound of frames 0..k-1 (whose time the clock counts as already gone), so sample 0 stays
// at frame 0's time.
static void audio_start(MadPlayer* p, u32 k) {
	if (!p->audio || !p->audioHdr || p->audioStarted)
		return;
	audioCutsceneStart(p->ah.rate, p->ah.channels);
	p->audioStarted = true;
	u64 skip = (u64)k * p->frameTime * p->ah.rate / (65536ull * 1000ull);
	if (p->pcmDropped > skip)
		mlog("sound: %llu samples early (the seek let go of more than frame %lu's time)",
			(unsigned long long)(p->pcmDropped - skip), (unsigned long)k);
	skip = skip > p->pcmDropped ? skip - p->pcmDropped : 0;
	int i = (p->wbNext - p->wbPending + MADPLAY_WB) % MADPLAY_WB;
	for (; p->wbPending > 0; p->wbPending--, i = (i + 1) % MADPLAY_WB) {
		ndspWaveBuf* wb = &p->wb[i];
		if (skip >= wb->nsamples) {
			skip -= wb->nsamples;
			continue;
		}
		wb->data_pcm16 += skip * p->ah.channels;
		wb->nsamples -= (u32)skip;
		skip = 0;
		audio_queue(p, wb);
	}
}

// Reads an SCHl or SCDl chunk and decodes it.
static void audio_chunk(MadPlayer* p) {
	const u32 tag = p->nextTag;
	u32 size = 0;
	if (!load_chunk(p, &size))
		return;
	if (tag == TAG_SCHL) {
		if (!ea_parse_schl(p->buf + 8, size - 8, &p->ah)) {
			mlog("sound: unreadable SCHl header, the clip plays silent");
			p->audio = false;
			return;
		}
		memset(p->ach, 0, sizeof(p->ach));
		p->audioHdr = true;
		mlog("sound: %lu Hz, %d ch, %lu samples, EA-XA v%d", (unsigned long)p->ah.rate, p->ah.channels,
			(unsigned long)p->ah.samples, p->ah.version);
		return;
	}
	if (!p->audioHdr)
		return;
	ndspWaveBuf* wb = &p->wb[p->wbNext];
	if (p->seeking && p->wbPending == MADPLAY_WB) {
		p->pcmDropped += p->wb[p->wbNext].nsamples; // full: wbNext is the oldest
		p->wbPending--;
	}
	if (!p->audioStarted && p->wbPending == MADPLAY_WB) {
		p->audioDropped++; // more sound ahead of the first picture than the buffers hold
		return;
	}
	while (p->audioStarted && (wb->status == NDSP_WBUF_QUEUED || wb->status == NDSP_WBUF_PLAYING)) {
		if (p->stop)
			return;
		svcSleepThread(1000000); // a second of sound queued: wait for the DSP
	}
	s16* out = p->pcm + (size_t)p->wbNext * MADPLAY_WB_SAMPLES * 2;
	const u32 want = size >= 12 ? rd32(p->buf + 8) : 0;
	const int n = eaxa_decode_scdl(p->ach, p->ah.channels, p->buf + 8, size - 8, out, MADPLAY_WB_SAMPLES);
	if (n < 0 || want > MADPLAY_WB_SAMPLES) {
		if (p->audioBad++ == 0)
			mlog("sound: %s SCDl chunk (%lu samples)", n < 0 ? "malformed" : "over-long", (unsigned long)want);
		if (n <= 0)
			return;
	}
	if (n == 0)
		return;
	DSP_FlushDataCache(out, (u32)n * p->ah.channels * sizeof(s16));
	memset(wb, 0, sizeof(*wb));
	wb->data_pcm16 = out;
	wb->nsamples = (u32)n;
	p->audioSamples += (u32)n;
	p->wbNext = (p->wbNext + 1) % MADPLAY_WB;
	if (p->audioStarted)
		audio_queue(p, wb);
	else
		p->wbPending++;
}

// Moves past non-video chunks, decoding the sound ones on the way.
static void skip_to_video(MadPlayer* p) {
	while (p->nextSize && !mad_is_video_tag(p->nextTag)) {
		if (p->audio && (p->nextTag == TAG_SCHL || p->nextTag == TAG_SCDL))
			audio_chunk(p);
		else
			skip_chunk(p);
	}
	if (!p->nextSize)
		p->eof = true;
}

// ---- Y2R -----------------------------------------------------------------------------------

static bool y2r_setup(MadPlayer* p) {
	// Ask srv first: y2rInit() waits forever for a service that is not registered (#120). The CIA
	// starts its module (camera, app.rsf); a .3dsx has what its host has. Not asked on Azahar,
	// which always has y2r:u and never answers the question.
	s64 emu = 0;
	bool reg = R_SUCCEEDED(svcGetSystemInfo(&emu, 0x20000, 0)) && emu != 0;
	Result rc = reg ? 0 : srvIsServiceRegistered(&reg, "y2r:u");
	if (R_SUCCEEDED(rc))
		rc = reg ? y2rInit() : -1;
	if (R_FAILED(rc)) {
		mlog("y2r:u unavailable (0x%08lX)", (unsigned long)rc);
		return false;
	}
	Y2RU_ConversionParams params = {
		.input_format = INPUT_YUV420_INDIV_8,
		.output_format = OUTPUT_RGB_16_565,
		.rotation = ROTATION_NONE,
		.block_alignment = BLOCK_8_BY_8,
		.input_line_width = (s16)p->w,
		.input_lines = (s16)p->h,
		.standard_coefficient = COEFFICIENT_ITU_R_BT_601_SCALING,
		.alpha = 0xFF,
	};
	rc = Y2RU_SetConversionParams(&params);
	if (R_SUCCEEDED(rc))
		rc = Y2RU_SetTransferEndInterrupt(true);
	if (R_SUCCEEDED(rc))
		rc = Y2RU_GetTransferEndEvent(&p->y2rEvent);
	if (R_FAILED(rc)) {
		mlog("y2r: configuring %dx%d failed (0x%08lX)", p->w, p->h, (unsigned long)rc);
		y2rExit();
		return false;
	}
	return true;
}

// Converts a decoded picture into tex[t] and waits for the DMA to land.
static bool y2r_convert(MadPlayer* p, const MadPicture* pic, int t) {
	const u32 ys = (u32)p->w * p->h;
	const u64 t0 = svcGetSystemTick();
	// The decoder wrote through the data cache; Y2R reads memory by DMA. A syscall rather than
	// GSPGPU_FlushDataCache, so this thread makes no gsp:GPU request beside the main thread's.
	svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)pic->y, ys + ys / 2);
	Result rc = Y2RU_SetSendingY(pic->y, ys, p->w, 0);
	if (R_SUCCEEDED(rc))
		rc = Y2RU_SetSendingU(pic->u, ys / 4, p->w / 2, 0);
	if (R_SUCCEEDED(rc))
		rc = Y2RU_SetSendingV(pic->v, ys / 4, p->w / 2, 0);
	if (R_SUCCEEDED(rc))
		rc = Y2RU_SetReceiving(p->tex[t].data, ys * 2, p->w * 8 * 2, (p->texW - p->w) * 8 * 2);
	if (R_SUCCEEDED(rc))
		rc = Y2RU_StartConversion();
	if (R_SUCCEEDED(rc)) {
		rc = svcWaitSynchronization(p->y2rEvent, Y2R_TIMEOUT_NS);
		if (rc == 0x09401BFE) // timed out
			rc = -1;
	}
	bool busy = R_SUCCEEDED(rc);
	for (int i = 0; i < 20 && busy && R_SUCCEEDED(Y2RU_IsBusyConversion(&busy)) && busy; i++)
		svcSleepThread(500000);
	if (R_FAILED(rc) || busy) {
		Y2RU_StopConversion();
		if (p->y2rFails++ == 0)
			mlog("y2r: conversion failed (0x%08lX), keeping the previous frame", (unsigned long)rc);
		return false;
	}
	const u64 dt = svcGetSystemTick() - t0;
	p->y2rTicks += dt;
	if (dt > p->y2rMax)
		p->y2rMax = dt;
	return true;
}

/* PORT: the crop. Some clips carry black bars inside the frame, which on a 640x480 PC screen are
 * the clip's own letterbox but would leave the top screen part empty, so they are cropped away.
 *
 * Each clip's fixed letterbox is cropped from its first frame (floorTop/floorBottom, from
 * main.c's table, measured over every frame with tools/mad_check.py --bars). Detecting it instead
 * left the bars up for a second at the start of e3_title, then dropped them with a jump (the
 * user saw it, 2026-11-12): the clip opens on 75 black frames, which say nothing, and a frame
 * fading in does not look like a letterbox yet.
 *
 * On top of the floor, a letterbox that only part of a clip has (na_boot's teaser between the EA
 * and THX cards, 32 rows a side) is detected: the rows at the top and bottom that are black across
 * the whole width (studio black is Y=16; a row is black when no sample in it exceeds 24). They
 * count as a letterbox only when both sides are there, within 8 rows (or 30%) of each other and
 * neither more than 15% of the height; it is cropped evenly, at the smaller side less a 2-row
 * margin.
 *
 * The crop belongs to a scene -- the pictures between two that are black all over -- so it only
 * changes at a cut to black, never in the middle of a shot (the picture's width follows the crop;
 * changing it mid-shot squished na_boot's THX card when its "Experience" line came in, the user
 * saw it, 2026-11-12):
 *   - a scene's first picture sets it: the letterbox when that adds at least 8% of the height on
 *     a side (so the few dark rows a scene adds at the edge of a fixed letterbox -- e3_title: 48
 *     to 63 -- never move it), else the floor;
 *   - in the scene's first 15 pictures (a fade-in) it may still grow to a letterbox that way;
 *   - it shrinks, never below the floor, if picture shows inside it, so no picture is lost to it.
 * Measured on every frame (tools/mad_check.py): na_boot's crop changes at frames 135 (30/30), 187
 * (0/0, THX) and 344 (30/30), each the first picture after black; PSA and e3_title keep their
 * floors throughout. */
#define BAR_BLACK 24
#define BAR_MARGIN 2
#define BAR_EARLY 15

static bool row_black(const u8* row, int w) {
	for (int x = 0; x < w; x++)
		if (row[x] > BAR_BLACK)
			return false;
	return true;
}

static int max_int(int a, int b) {
	return a > b ? a : b;
}

static void find_bars(MadPlayer* p, const MadPicture* pic) {
	const int w = p->w, h = p->h, lim = h * 15 / 100, grow = h * 8 / 100;
	int top = 0, bottom = 0;
	while (top < h && row_black(pic->y + (size_t)top * w, w))
		top++;
	if (top >= h) {
		p->sceneFrames = 0; // black all over: the next picture starts a scene
		return;
	}
	while (bottom < h - top && row_black(pic->y + (size_t)(h - 1 - bottom) * w, w))
		bottom++;
	p->sceneFrames++;
	const int hi = top > bottom ? top : bottom, lo = top < bottom ? top : bottom;
	const bool letterbox = lo > 0 && hi <= lim && (hi - lo <= 8 || (hi - lo) * 10 <= hi * 3);
	const int wantTop = letterbox ? max_int(p->floorTop, lo - BAR_MARGIN) : p->floorTop;
	const int wantBottom = letterbox ? max_int(p->floorBottom, lo - BAR_MARGIN) : p->floorBottom;
	if (p->sceneFrames == 1) {
		const bool use = letterbox && (wantTop >= p->floorTop + grow || wantBottom >= p->floorBottom + grow);
		p->barTop = use ? wantTop : p->floorTop;
		p->barBottom = use ? wantBottom : p->floorBottom;
	} else if (top < p->barTop || bottom < p->barBottom) {
		if (top < p->barTop)
			p->barTop = max_int(p->floorTop, top - BAR_MARGIN);
		if (bottom < p->barBottom)
			p->barBottom = max_int(p->floorBottom, bottom - BAR_MARGIN);
	} else if (p->sceneFrames <= BAR_EARLY && letterbox &&
			(wantTop >= p->barTop + grow || wantBottom >= p->barBottom + grow)) {
		p->barTop = wantTop;
		p->barBottom = wantBottom;
	}
}

// ---- the worker ----------------------------------------------------------------------------

// System ticks from frame 0's start to frame k's.
static u64 frame_ticks(const MadPlayer* p, u32 k) {
	return (u64)k * p->frameTime * (u64)SYSCLOCK_ARM11 / (65536ull * 1000ull);
}

// The frame due now: elapsed ms / (frameTime / 65536).
static u32 due_frame(const MadPlayer* p, u64 now) {
	const u64 ms16 = (now - p->startTick) * 65536ull * 1000ull / (u64)SYSCLOCK_ARM11;
	return (u32)(ms16 / p->frameTime);
}

// The clock starts with the first queued picture, as frame k, due now; the sound with it.
static bool start_clock(MadPlayer* p) {
	LightLock_Lock(&p->lock);
	if (!p->qCount) {
		LightLock_Unlock(&p->lock);
		return false;
	}
	const u32 k = p->qFrame[0];
	p->startTick = svcGetSystemTick() - frame_ticks(p, k);
	p->started = true;
	LightLock_Unlock(&p->lock);
	if (k)
		mlog("sound: the first picture is frame %lu; the sound starts %lu ms in", (unsigned long)k,
			(unsigned long)((u64)k * p->frameTime / 65536));
	audio_start(p, k);
	return true;
}

static void worker(void* arg) {
	MadPlayer* p = arg;
	bool started = false;
	while (!p->stop) {
		skip_to_video(p);
		if (p->eof)
			break;
		// GetFrame (0x80203084), once the clock runs.
		if (started) {
			const s32 lag = (s32)(due_frame(p, svcGetSystemTick()) - p->frameIdx);
			if (lag > 2) {
				do {
					skip_chunk(p);
					p->frameIdx++;
					p->dropped++;
					skip_to_video(p);
				} while (!p->eof && p->nextTag != MAD_TAG_K);
			} else {
				for (s32 i = 0; i < lag && !p->eof; i++) {
					if (p->nextTag != MAD_TAG_E)
						continue;
					skip_chunk(p);
					p->frameIdx++;
					p->dropped++;
					skip_to_video(p);
				}
			}
			if (p->eof)
				break;
		}
		u32 size = 0;
		if (!load_chunk(p, &size))
			break;
		const u32 k = p->frameIdx++;
		const u64 t0 = svcGetSystemTick();
		const MadPicture* pic = mad_decode(&p->dec, p->buf, size);
		const u64 dt = svcGetSystemTick() - t0;
		p->decTicks += dt;
		if (dt > p->decMax)
			p->decMax = dt;
		if (!pic || k < p->showFrom)
			continue; // a predicted frame before any key frame, or one before madplay_open_at's start
		p->decoded++;
		const int wasTop = p->barTop, wasBottom = p->barBottom;
		find_bars(p, pic);
		if ((p->barTop != wasTop || p->barBottom != wasBottom) && p->cropChanges < MADPLAY_CROP_LOG) {
			p->cropLog[p->cropChanges][0] = (int)k;
			p->cropLog[p->cropChanges][1] = p->barTop;
			p->cropLog[p->cropChanges][2] = p->barBottom;
		}
		if (p->barTop != wasTop || p->barBottom != wasBottom)
			p->cropChanges++;

		// A texture that is not drawn now, not drawn last frame and not queued. With all of them
		// taken the worker is three frames ahead: it waits for the main thread to use one up.
		int t = -1;
		while (!p->stop) {
			LightLock_Lock(&p->lock);
			for (int c = 0; c < MADPLAY_TEX && t < 0; c++) {
				bool used = c == p->disp || c == p->prev;
				for (int q = 0; q < p->qCount && !used; q++)
					used = p->qTex[q] == c;
				if (!used)
					t = c;
			}
			LightLock_Unlock(&p->lock);
			if (t >= 0)
				break;
			svcSleepThread(2000000);
		}
		if (t < 0 || !y2r_convert(p, pic, t))
			continue;
		p->texBarTop[t] = p->barTop;
		p->texBarBottom[t] = p->barBottom;

		LightLock_Lock(&p->lock);
		p->qTex[p->qCount] = t;
		p->qFrame[p->qCount] = k;
		p->qCount++;
		const bool prime = !started && p->qCount >= MADPLAY_PRIME;
		LightLock_Unlock(&p->lock);
		if (prime)
			started = start_clock(p);
	}
	if (!started && !p->stop)
		start_clock(p); // a clip shorter than MADPLAY_PRIME pictures
	// The last picture stays up for its own frame time (madplay_update).
	LightLock_Lock(&p->lock);
	p->endFrame = p->frameIdx;
	p->done = true;
	LightLock_Unlock(&p->lock);
}

// ---- the main thread's side ----------------------------------------------------------------

static int pow2_at_least(int v) {
	int n = 8;
	while (n < v)
		n <<= 1;
	return n;
}

bool madplay_open(MadPlayer* p, const char* path, int floorTop, int floorBottom) {
	return madplay_open_at(p, path, floorTop, floorBottom, 0);
}

bool madplay_open_at(MadPlayer* p, const char* path, int floorTop, int floorBottom, u32 start) {
	memset(p, 0, sizeof(*p));
	p->disp = p->prev = -1;
	p->firstShown = p->curFrame = -1;
	p->openTick = svcGetSystemTick();
	LightLock_Init(&p->lock);
	p->f = fopen(path, "rb");
	if (!p->f) {
		mlog("%s: not found", path);
		return false;
	}
	setvbuf(p->f, NULL, _IONBF, 0); // reads go straight into the block
	p->blk = malloc(BLOCK);
	if (!p->blk) {
		mlog("%s: no memory for the read block", path);
		madplay_close(p);
		return false;
	}
	read_header(p);
	skip_to_video(p);
	u32 size = 0;
	if (p->eof || !load_chunk(p, &size) || !mad_chunk_info(p->buf, size, &p->w, &p->h, &p->frameTime) ||
			!p->frameTime || p->w > 1024 || p->h > 1024 || (p->w & 15) || (p->h & 15)) {
		mlog("%s: no readable video chunk", path);
		madplay_close(p);
		return false;
	}
	// The first video chunk gave the size and frame time; start again from the top.
	fseek(p->f, 0, SEEK_SET);
	p->blkLen = p->blkPos = 0;
	p->eof = false;
	read_header(p);
	if (floorTop < 0 || floorBottom < 0 || floorTop + floorBottom >= p->h)
		floorTop = floorBottom = 0;
	p->barTop = p->floorTop = floorTop;
	p->barBottom = p->floorBottom = floorBottom;
	if (audioAvailable()) {
		p->pcm = linearAlloc((size_t)MADPLAY_WB * MADPLAY_WB_SAMPLES * 2 * sizeof(s16));
		p->audio = p->pcm != NULL;
		if (!p->audio)
			mlog("%s: no linear memory for the sound, the clip plays silent", path);
	} else {
		mlog("%s: no DSP (audio.c is off), the clip plays silent", path);
	}

	p->decOk = mad_init(&p->dec, p->w, p->h, lin_alloc, lin_free);
	p->texW = pow2_at_least(p->w);
	p->texH = pow2_at_least(p->h);
	p->texOk = p->decOk;
	for (int i = 0; i < MADPLAY_TEX && p->texOk; i++) {
		if (!C3D_TexInit(&p->tex[i], (u16)p->texW, (u16)p->texH, GPU_RGB565)) {
			p->texOk = false;
			break;
		}
		// Black, then flushed: no dirty line from this clear may later land over Y2R's DMA.
		memset(p->tex[i].data, 0, p->tex[i].size);
		GSPGPU_FlushDataCache(p->tex[i].data, p->tex[i].size);
		C3D_TexSetFilter(&p->tex[i], GPU_LINEAR, GPU_LINEAR);
		C3D_TexSetWrap(&p->tex[i], GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
	}
	p->y2r = p->texOk && y2r_setup(p);
	if (!p->y2r) {
		mlog("%s: %s", path, p->decOk ? (p->texOk ? "no y2r" : "no texture memory") : "no picture memory");
		madplay_close(p);
		return false;
	}

	// madplay_open_at: on to the last key frame at or before `start` (the key frames come every 15).
	// The sound chunks on the way are decoded, as the worker would, keeping the newest second.
	if (start) {
		u32 key = 0;
		p->seeking = true;
		for (;;) {
			skip_to_video(p);
			if (p->eof || p->frameIdx >= start)
				break; // at `start` with no key frame passed: the pictures wait for the next one
			if (p->nextTag == MAD_TAG_K) {
				key = p->frameIdx;
				if (start - p->frameIdx < 15)
					break;
			}
			skip_chunk(p);
			p->frameIdx++;
		}
		p->seeking = false;
		p->showFrom = start;
		mlog("%s: from frame %lu (decoding from key frame %lu, %llu samples of sound passed)", path,
			(unsigned long)start, (unsigned long)key, (unsigned long long)p->pcmDropped);
		if (p->eof) {
			madplay_close(p);
			return false;
		}
	}

	// Core 2, as NFSU2-3DS's movie decoder (vp6_display.c, mvd_player.c start_thread()), one step
	// below the main thread for when core 2 is refused and it shares the main thread's core.
	s32 prio = 0x30;
	svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
	if (++prio > 0x3F)
		prio = 0x3F;
	p->core = 2;
	p->thread = threadCreate(worker, p, WORKER_STACK, prio, 2, false);
	if (!p->thread) {
		p->core = -1;
		p->thread = threadCreate(worker, p, WORKER_STACK, prio, -1, false);
	}
	if (!p->thread) {
		mlog("%s: no decode thread", path);
		madplay_close(p);
		return false;
	}
	mlog("%s: %dx%d, %.3f ms/frame, y2r into %dx%d RGB565 textures, crop %d/%d, decoding on core %d",
		path, p->w, p->h, p->frameTime / 65536.0, p->texW, p->texH, floorTop, floorBottom,
		p->core == 2 ? 2 : 0);
	return true;
}

bool madplay_update(MadPlayer* p) {
	const u64 now = svcGetSystemTick();
	LightLock_Lock(&p->lock);
	// The newest queued picture whose time has come; older ones it passes over are never shown
	// (the main thread missed their time) and go back to the worker.
	int pick = -1, n = 0;
	while (n < p->qCount && p->started && now >= p->startTick + frame_ticks(p, p->qFrame[n]))
		pick = p->qTex[n++];
	if (n)
		p->curFrame = (int)p->qFrame[n - 1];
	if (n && p->firstShown < 0) {
		p->firstShown = (int)p->qFrame[n - 1];
		p->firstShownTick = now;
	}
	if (n) {
		memmove(p->qTex, p->qTex + n, (p->qCount - n) * sizeof(p->qTex[0]));
		memmove(p->qFrame, p->qFrame + n, (p->qCount - n) * sizeof(p->qFrame[0]));
		p->qCount -= n;
		p->prev = p->disp;
		p->disp = pick;
	}
	const bool over = p->done && p->qCount == 0 &&
		(!p->started || now >= p->startTick + frame_ticks(p, p->endFrame));
	LightLock_Unlock(&p->lock);
	return !over;
}

/* PORT: the fit. Retail stretches every clip over its 640x480 FEng movie object (LS_EAlogo,
 * LS_PSAMovie: the object's size is 640x480), so a clip's picture is 4:3 including the black
 * bars it carries inside the frame. Without those bars (find_bars) the picture is about 4:3
 * (na_boot's EA and THX cards), 16:9 (PSA, na_boot's teaser) or 1.71:1 (e3_title); the top
 * screen is 5:3. To fill the screen edge to edge without a
 * visible stretch or losing the text near the bottom of the EA and THX cards, the aspect
 * difference is split evenly between a stretch and a crop (the geometric mean of the two
 * aspects): na_boot is widened 12% and loses 5% top and bottom, the others change by 1-3%. */
void fit_top_screen(float aspect, float* w, float* h) {
	const float screen = TOP_W / TOP_H;
	const float fit = sqrtf(aspect * screen);
	if (fit >= screen) {
		*h = TOP_H;
		*w = TOP_H * fit;
	} else {
		*w = TOP_W;
		*h = TOP_W / fit;
	}
}

void madplay_draw_fullscreen(const MadPlayer* p) {
	const int t = p->disp;
	if (t < 0)
		return;
	const int cropTop = p->texBarTop[t], cropBottom = p->texBarBottom[t];
	const int rows = p->h - cropTop - cropBottom;
	if (rows <= 0)
		return;
	float w, h;
	fit_top_screen((640.0f / 480.0f) * ((float)p->h / (float)rows), &w, &h); // as retail shows it
	// Texture memory row r is t = 1 - r/texH (NFSU2-3DS vp6_display.c ensure_texture()).
	const Tex3DS_SubTexture st = {
		(u16)p->w, (u16)rows,
		0.0f, 1.0f - (float)cropTop / p->texH,
		(float)p->w / p->texW, 1.0f - (float)(cropTop + rows) / p->texH,
	};
	const C2D_Image img = { (C3D_Tex*)&p->tex[t], &st };
	C2D_DrawImageAt(img, (TOP_W - w) * 0.5f, (TOP_H - h) * 0.5f, 0.5f, NULL, w / p->w, h / rows);
}

void madplay_close(MadPlayer* p) {
	if (p->thread) {
		p->stop = true;
		threadJoin(p->thread, U64_MAX);
		threadFree(p->thread);
		p->thread = NULL;
	}
	// The voice lets go of the buffers before they are freed (audio.h).
	if (p->audioStarted)
		audioCutsceneStop();
	if (p->audioHdr)
		mlog("sound: %llu samples a channel decoded (header %lu), %lu buffers queued, %lu underruns, "
			"%lu dropped, %lu bad", (unsigned long long)p->audioSamples, (unsigned long)p->ah.samples,
			(unsigned long)p->audioQueued, (unsigned long)p->underruns, (unsigned long)p->audioDropped,
			(unsigned long)p->audioBad);
	if (p->pcm)
		linearFree(p->pcm);
	if (p->started) {
		const double tms = SYSCLOCK_ARM11 / 1000.0;
		// The start (the user, 2026-11-23: the PSA, skipped to, "starts in the middle").
		mlog("start: clock (frame %lu) %.0f ms after open, first picture shown frame %d at %.0f ms",
			(unsigned long)p->showFrom, (double)(p->startTick + frame_ticks(p, p->showFrom) - p->openTick) / tms, p->firstShown,
			p->firstShown >= 0 ? (double)(p->firstShownTick - p->openTick) / tms : -1.0);
		mlog("%u frames decoded, %u dropped, decode %.2f ms avg / %.2f max, y2r %.2f ms avg / %.2f max, "
			"sd %.2f ms/frame, %u y2r failures",
			p->decoded, p->dropped, p->decoded ? p->decTicks / tms / p->decoded : 0.0, p->decMax / tms,
			p->decoded ? p->y2rTicks / tms / p->decoded : 0.0, p->y2rMax / tms,
			p->frameIdx ? p->ioTicks / tms / p->frameIdx : 0.0, p->y2rFails);
		char b[160];
		int n = snprintf(b, sizeof(b), "crop changes: %lu", (unsigned long)p->cropChanges);
		for (u32 c = 0; c < p->cropChanges && c < MADPLAY_CROP_LOG && n > 0 && n < (int)sizeof(b); c++)
			n += snprintf(b + n, sizeof(b) - n, "%s frame %d -> %d/%d", c ? "," : "", p->cropLog[c][0],
				p->cropLog[c][1], p->cropLog[c][2]);
		mlog("%s", b);
	}
	if (p->y2r)
		y2rExit();
	for (int i = 0; i < MADPLAY_TEX; i++)
		if (p->tex[i].data)
			C3D_TexDelete(&p->tex[i]);
	if (p->decOk)
		mad_free(&p->dec, lin_free);
	free(p->buf);
	free(p->blk);
	if (p->f)
		fclose(p->f);
	memset(p, 0, sizeof(*p));
}
