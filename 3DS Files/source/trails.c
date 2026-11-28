// The light streaks: the PC's LIGHTSTREAKS (Speed.exe, DAT_00700e9c). See trails.h. The
// GameCube has no such pass; this is the PC's. Ported from NFSU2-3DS's trails.c (SPEED2.EXE's
// Light Trails, FUN_005cbb00), which is the same pass but for its fade's colour and its Over
// Bright, which UG1 has not.
//
// What the PC does (0x409580, the in-game views' passes): with LIGHTGLOW (DAT_00700ea0) on and
// LIGHTSTREAKS off, the flare pass draws on the back buffer with the Z writes off --
// FUN_00544f30(view, 0) (eRenderWorldLightFlares), FUN_004ae7d0, FUN_00570d00 and
// FUN_00570c70(0) (RenderFlares, every car's flares). With both on (and render targets
// supported, DAT_0073645c == 1) 0x409b70 draws that same pass into a buffer of its own instead:
//
//   1. the buffer faded: a quad of WHITE16X16_NOALPHA over it blended ZERO / BLENDFACTOR
//      (0x40d6e0's blend 1, 0xe) with D3DRS_BLENDFACTOR (0xc1) 0x008296B4 -- each frame the
//      buffer keeps 0x82/255 of its red, 0x96/255 of its green and 0xB4/255 of its blue, so a
//      light leaves a trail that fades through blue as the camera moves past it;
//   2. the flare pass into it, Z test on, Z writes off (render states 7 and 0xe);
//   3. the back buffer bound again (0x40abd0) and the buffer added to it ONE / ONE (0x40d6e0's
//      blend 2, 2).
//
// The buffer is never cleared: a light that holds still settles at its flare over (1 - keep),
// up to 3.4 times as bright in blue.
//
// PORT:
// - One buffer per eye (the right eye's only with the 3-D on), the eye's 240 x 400 (or 800,
//   Resolution Auto) RGBA8 with a depth buffer of its own, both in VRAM (NFSU2-3DS: no target in
//   linear memory has been drawn on on hardware); the eye's depth is copied into it before the
//   flares, so they test against the street the eye drew, as they do on the screen.
// - The fade is the PC's per frame at 60 frames a second, so a trail lasts as long at any frame
//   rate: keep^(60 dt).
// - A buffer not drawn into last frame (the streaks off, a new race) is cleared by the same quad
//   at keep 0 instead of carrying stale light.
// - The composite samples a copy: the buffer TextureCopied into the motion blur's capture
//   (smear_capture), which the blur only takes after.
#include "trails.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "shaders.h"
#include "smear.h"

#define PANEL_W    240
#define PANEL_H    400
#define TEX_W      256
#define TEX_H      512
#define TRAIL_EYES 2
#define PC_FPS     60.0f

// D3DRS_BLENDFACTOR 0x008296B4: what the fade keeps of red, green and blue.
static const float kKeep[3] = { 0x82 / 255.0f, 0x96 / 255.0f, 0xB4 / 255.0f };

typedef struct {
	float x, y;   // clip space
	float u, v;   // 0..1 across the screen
} TrailVert;

typedef struct {
	C3D_RenderTarget target;   // not linked: never shown, never transferred
	void* buf;
	void* depth;
	GPU_DEPTHBUF depthFmt;
	u16 rows;                  // the eye target's: 400, or 800 wide
	u16 failedRows;            // the rows no VRAM was found for
	u32 drawn;                 // the frame it was last drawn into
} TrailEye;

static struct {
	bool tried, ready;
	void (*log)(const char*);
	shaderProgram_s prog;
	int uMap0;
	TrailVert* quad;
	TrailEye eye[TRAIL_EYES];
	u32 frame;
	bool on;
	u32 keep;                  // the fade's colour, 0xAABBGGRR
} s;

void trails_set_log(void (*sink)(const char* msg)) { s.log = sink; }

static void say(const char* m) {
	if (s.log)
		s.log(m);
}

static bool init(void) {
	if (s.tried)
		return s.ready;
	s.tried = true;
	DVLE_s* dvle = shaders_get(SHADER_POST);
	if (!dvle) {
		say("trails: the post shader would not load -- no light streaks");
		return false;
	}
	shaderProgramInit(&s.prog);
	shaderProgramSetVsh(&s.prog, dvle);
	s.uMap0 = shaderInstanceGetUniformLocation(s.prog.vertexShader, "map0");
	s.quad = (TrailVert*)linearAlloc(sizeof(TrailVert) * 4);
	if (!s.quad) {
		say("trails: no linear memory for the quad -- no light streaks");
		return false;
	}
	// The whole screen, as a strip, each corner showing its own corner of the buffer.
	static const float kClip[4][2] = { { 1, 1 }, { 1, -1 }, { -1, 1 }, { -1, -1 } };
	for (int k = 0; k < 4; k++) {
		s.quad[k].x = kClip[k][0];
		s.quad[k].y = kClip[k][1];
		s.quad[k].u = (kClip[k][0] + 1.0f) * 0.5f;
		s.quad[k].v = (kClip[k][1] + 1.0f) * 0.5f;
	}
	GSPGPU_FlushDataCache(s.quad, sizeof(TrailVert) * 4);
	s.ready = true;
	return true;
}

void trails_frame(bool on, float dt) {
	s.frame++;
	s.on = on;
	if (!on)
		return;
	float f = dt * PC_FPS;
	if (f < 1.0f) f = 1.0f;
	if (f > 15.0f) f = 15.0f;
	u32 c = 0xFF000000u;
	for (int i = 0; i < 3; i++) {
		int v = (int)(powf(kKeep[i], f) * 255.0f + 0.5f);
		if (v > 255) v = 255;
		c |= (u32)v << (8 * i);
	}
	s.keep = c;
}

static void freeEye(TrailEye* e) {
	if (e->buf)
		vramFree(e->buf);
	if (e->depth)
		vramFree(e->depth);
	memset(e, 0, sizeof(*e));
}

// The eye's buffers for `rows` (its target's), made again when the rows or the depth format
// change; a size VRAM has no room for is not tried again.
static bool makeEye(int i, u16 rows, GPU_DEPTHBUF depthFmt) {
	TrailEye* e = &s.eye[i];
	if (e->buf && e->rows == rows && e->depthFmt == depthFmt)
		return true;
	if (e->failedRows == rows)
		return false;
	freeEye(e);
	const u32 bytes = (u32)PANEL_W * rows * 4;
	const u32 dbytes = C3D_CalcDepthBufSize(PANEL_W, rows, depthFmt);
	// Every placement of the pair, opposite banks first (citro3d's preference).
	static const vramAllocPos pairs[4][2] = {
		{ VRAM_ALLOC_A, VRAM_ALLOC_B }, { VRAM_ALLOC_B, VRAM_ALLOC_A },
		{ VRAM_ALLOC_A, VRAM_ALLOC_A }, { VRAM_ALLOC_B, VRAM_ALLOC_B },
	};
	for (int k = 0; k < 4 && !e->depth; k++) {
		e->buf = vramAllocAt(bytes, pairs[k][0]);
		if (!e->buf)
			continue;
		e->depth = vramAllocAt(dbytes, pairs[k][1]);
		if (!e->depth) {
			vramFree(e->buf);
			e->buf = NULL;
		}
	}
	char b[160];
	if (!e->buf || !e->depth) {
		freeEye(e);
		e->failedRows = rows;
		snprintf(b, sizeof(b), "trails: no VRAM for eye %d's 240x%u buffer (%lu + %lu KB, %lu KB left) -- "
			"no light streaks there", i, (unsigned)rows, (unsigned long)(bytes >> 10),
			(unsigned long)(dbytes >> 10), (unsigned long)(vramSpaceFree() >> 10));
		say(b);
		return false;
	}
	e->rows = rows;
	e->depthFmt = depthFmt;
	e->drawn = 0;
	memset(&e->target, 0, sizeof(e->target));
	C3D_FrameBufAttrib(&e->target.frameBuf, PANEL_W, rows, false);
	C3D_FrameBufColor(&e->target.frameBuf, e->buf, GPU_RB_RGBA8);
	C3D_FrameBufDepth(&e->target.frameBuf, e->depth, depthFmt);
	snprintf(b, sizeof(b), "trails: eye %d's 240x%u light streak buffer, %lu + %lu KB VRAM (%lu KB left)", i,
		(unsigned)rows, (unsigned long)(bytes >> 10), (unsigned long)(dbytes >> 10),
		(unsigned long)(vramSpaceFree() >> 10));
	say(b);
	return true;
}

// The eye's depth so far into the buffer's own, a tile row at a time (smear.c's capture()),
// queued after the commands so far.
static void copyDepth(const C3D_RenderTarget* eyeTarget, TrailEye* e) {
	const u32 dbytes = C3D_CalcDepthBufSize(PANEL_W, e->rows, e->depthFmt);
	const u32 line = dbytes / (e->rows / 8u);
	// NFSU2-3DS #481: the copy submits the draws so far itself, unflushed; on the 3DS a running
	// queue then reads the list before the cache has written it.
	C3D_FrameSplit(GX_CMDLIST_FLUSH);
	C3D_SyncTextureCopy((u32*)eyeTarget->frameBuf.depthBuf, GX_BUFFER_DIM(line >> 4, 0), (u32*)e->depth,
		GX_BUFFER_DIM(line >> 4, 0), dbytes, GX_TRANSFER_RAW_COPY(1));
}

// The quad's program, vertices and screen-to-texture map bound; culling, the alpha test, the
// depth test and the fog off.
static void bindQuad(void) {
	C3D_BindProgram(&s.prog);
	C3D_AttrInfo* ai = C3D_GetAttrInfo();
	AttrInfo_Init(ai);
	AttrInfo_AddLoader(ai, 0, GPU_FLOAT, 2);
	AttrInfo_AddLoader(ai, 1, GPU_FLOAT, 2);
	C3D_BufInfo* bi = C3D_GetBufInfo();
	BufInfo_Init(bi);
	BufInfo_Add(bi, s.quad, sizeof(TrailVert), 2, 0x10);
	// The screen's place in the capture: its 240 columns of 256 and its 400 rows of 512 at the
	// top (smear.c's map; wide, 800 of 1024, the same).
	C3D_FVUnifSet(GPU_VERTEX_SHADER, s.uMap0, (float)PANEL_W / TEX_W, (float)PANEL_H / TEX_H, 0.0f,
		1.0f - (float)PANEL_H / TEX_H);
	C3D_CullFace(GPU_CULL_NONE);
	C3D_AlphaTest(false, GPU_ALWAYS, 0);
	C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
	C3D_FogGasMode(GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
}

// The world's passes' state again.
static void restore(void) {
	for (int i = 0; i < 6; i++)
		C3D_TexEnvInit(C3D_GetTexEnv(i));
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA,
		GPU_ONE_MINUS_SRC_ALPHA);
	C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
}

bool trails_begin(C3D_RenderTarget* eyeTarget, int eye) {
	if (!s.on || eye < 0 || eye >= TRAIL_EYES || !eyeTarget || !eyeTarget->frameBuf.depthBuf ||
			eyeTarget->frameBuf.width != PANEL_W)
		return false;
	if (!init() || !makeEye(eye, eyeTarget->frameBuf.height, eyeTarget->frameBuf.depthFmt))
		return false;
	TrailEye* e = &s.eye[eye];
	copyDepth(eyeTarget, e);
	const bool fresh = e->drawn + 1 != s.frame;
	e->drawn = s.frame;
	C3D_FrameDrawOn(&e->target);

	// The fade: dst *= keep (ZERO / BLENDFACTOR; here the quad's colour as SRC_COLOR), alpha
	// left. Fresh, keep 0: cleared.
	bindQuad();
	C3D_TexEnv* env = C3D_GetTexEnv(0);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_Both, GPU_CONSTANT, GPU_CONSTANT, GPU_CONSTANT);
	C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
	C3D_TexEnvColor(env, fresh ? 0xFF000000u : s.keep);
	for (int i = 1; i < 6; i++)
		C3D_TexEnvInit(C3D_GetTexEnv(i));
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ZERO, GPU_SRC_COLOR, GPU_ZERO, GPU_ONE);
	C3D_DrawArrays(GPU_TRIANGLE_STRIP, 0, 4);
	restore();
	return true;
}

void trails_end(C3D_RenderTarget* eyeTarget, int eye) {
	if (eye < 0 || eye >= TRAIL_EYES || !eyeTarget)
		return;
	TrailEye* e = &s.eye[eye];
	const C3D_Tex* tex = e->buf ? smear_capture(&e->target, false) : NULL;
	C3D_FrameDrawOn(eyeTarget);
	if (!tex)
		return;
	// The buffer added over the eye, ONE / ONE, its alpha left.
	bindQuad();
	C3D_ProcTexBind(0, NULL);
	C3D_TexBind(0, (C3D_Tex*)tex);
	C3D_TexEnv* env = C3D_GetTexEnv(0);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
	C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
	for (int i = 1; i < 6; i++)
		C3D_TexEnvInit(C3D_GetTexEnv(i));
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ONE, GPU_ZERO, GPU_ONE);
	C3D_DrawArrays(GPU_TRIANGLE_STRIP, 0, 4);
	restore();
}

void trails_free(void) {
	for (int i = 0; i < TRAIL_EYES; i++)
		freeEye(&s.eye[i]);
	s.on = false;
}
