/* NFSUG-3DS: new for UG1 (2026-11-12, TASKS.md #87). Plays one EA MAD movie (.mad) on the top
 * screen: the chunks stream from the SD, mad.c decodes the video (the retail decoder recovered
 * from Speed.elf), and the y2r:u block turns each YUV picture into an RGB565 texture. The colour
 * conversion and drawing are PORT (the 3DS has no GX texture-format path like retail's). The
 * sound (SCHl header, SCDl data: EA-XA v2) is decoded by eaxa.c on the same worker and played on
 * audio.c's cutscene voice from the moment the first picture is due (#31).
 *
 * PORT: reading, decoding and the colour conversion run on a worker thread on the New 3DS's
 * third core (core 2), up to three frames ahead of the clock; the main thread only picks up the newest
 * finished picture and draws it (madplay.c). */
#pragma once

#include <3ds.h>
#include <citro2d.h>
#include <stdio.h>

#include "eaxa.h"
#include "mad.h"

#define MADPLAY_CROP_LOG 8
#define MADPLAY_TEX 6 // shown, shown last frame, up to three decoded ahead, being written
#define MADPLAY_WB 32           // sound buffers: one SCDl chunk each (about 34 ms in the clips)
#define MADPLAY_WB_SAMPLES 4096 // per channel; the clips' chunks hold 1484-1600

typedef struct {
	// The worker's side. The main thread touches none of it while the worker runs.
	FILE* f;
	u8* blk;        // read-ahead block (madplay.c: no seeks, which would throw it away)
	u32 blkLen, blkPos;
	u8* buf;        // the current chunk, 8-byte header included, with zeroed slack after it
	u32 cap;
	u32 nextTag, nextSize; // the header read ahead, 0 once the file ends
	MadDecoder dec;
	bool decOk;
	u32 frameIdx;   // index of the next video chunk
	u32 showFrom;   // madplay_open_at: frames before it are decoded (from the key frame) but not shown
	bool seeking;   // madplay_open_at is passing chunks: the oldest sound goes when the buffers fill
	u64 pcmDropped; // and the samples it let go, which audio_start counts as already played
	bool eof;
	// letterbox bars (find_bars): the crop now and the clip's fixed floor
	int barTop, barBottom, floorTop, floorBottom;
	u32 sceneFrames; // pictures since the last one that was black all over
	u32 cropChanges; // and the first MADPLAY_CROP_LOG of them (frame, top, bottom), logged at close
	int cropLog[MADPLAY_CROP_LOG][3];
	Handle y2rEvent;
	bool y2r;
	// The sound (#31). `audio`: audio.c is up and the buffers exist (off while madplay_open looks
	// for the first video chunk); `audioHdr`: an SCHl was read.
	bool audio, audioHdr, audioStarted;
	EaStreamHeader ah;
	EaxaChannel ach[2];
	s16* pcm;               // MADPLAY_WB buffers of MADPLAY_WB_SAMPLES stereo frames, linear memory
	ndspWaveBuf wb[MADPLAY_WB];
	int wbNext;             // the buffer filled next (the oldest)
	int wbPending;          // filled before the clock started, queued when it does
	u64 audioSamples;
	u32 audioQueued, underruns, audioDropped, audioBad;

	int w, h;
	u32 frameTime;  // 16.16 ms per frame, from the first video chunk
	C3D_Tex tex[MADPLAY_TEX];
	int texBarTop[MADPLAY_TEX], texBarBottom[MADPLAY_TEX];
	bool texOk;
	int texW, texH;

	// Shared, under `lock`.
	LightLock lock;
	int disp, prev; // the texture drawn now and the one drawn last frame (-1: none)
	int qTex[MADPLAY_TEX];   // decoded pictures waiting for their time, oldest first
	u32 qFrame[MADPLAY_TEX];
	int qCount;
	bool done;      // the worker has queued the last picture
	u32 endFrame;   // with done: the frame index the movie ends at
	volatile bool stop;
	u64 startTick;  // set by the worker when it publishes frame 0
	u64 openTick;   // madplay_open's time, for the start log (the first picture shown and when)
	int firstShown; // the first picture madplay_update put up (-1: none yet)
	u64 firstShownTick;
	int curFrame;   // the picture up now (-1: none yet)
	bool started;

	Thread thread;
	int core;

	// stats, logged by madplay_close
	u32 decoded, dropped, y2rFails;
	u64 decTicks, decMax, y2rTicks, y2rMax, ioTicks;
} MadPlayer;

// floorTop/floorBottom: rows at the top and bottom of the frame the clip keeps black throughout
// (its own letterbox), cropped from the first frame on; see madplay.c find_bars().
bool madplay_open(MadPlayer* p, const char* path, int floorTop, int floorBottom);
// PORT: the same, starting at frame `start` (decoded from the key frame at or before it), with
// the sound from that frame's time.
bool madplay_open_at(MadPlayer* p, const char* path, int floorTop, int floorBottom, u32 start);
// Picks up the newest finished picture. Returns false once the movie is over.
bool madplay_update(MadPlayer* p);
// Draws the picture without its letterbox bars, filling the 400x240 top screen. See the comment
// at the function for the fit.
void madplay_draw_fullscreen(const MadPlayer* p);
void madplay_close(MadPlayer* p);

// PORT: the box (centred on the top screen, covering all of it) that a picture of the given
// display aspect is drawn into -- see madplay_draw_fullscreen().
void fit_top_screen(float aspect, float* w, float* h);
