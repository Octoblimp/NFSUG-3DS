// The speed smear and its nitrous boost: SpeedPS.elf's eMotionBlurEffect (0x80007fa0), which
// eDisplayFrame runs over the player's view once its frame is drawn (DrawSmear 2, r13 -0x7e74).
// Ported from NFSU2-3DS's smear.c (Speed.elf's eMotionBlurEffect 0x801DC9B4): UG1's function is
// the same code, and its tuning (.sdata / .data) the same but for the speeds. See smear.h.
//
// What it draws: the finished frame, captured, laid back over itself up to six times, each copy
// pulled in from the screen's edges by its distance along the camera's motion and blended in at
// its alpha -- a smear trailing behind everything the camera is moving past. The tuning:
//
//   SmearMinSpeed 0.1, SmearMaxSpeed 25  the camera's speed (m/s) the smear fades in over
//                                        (NFSU2: 3 and 20); under 1/255 (0x8026679c) nothing
//   SmearMaxAlphaScale 1, SmearAlphaScale 0 (no override)
//   SmearDistances {2.3, 6.4, 8.8, 11.4, 22, 40}, SmearAlphas {50, 35, 28, 17, 8, 4} (the last
//   two rewritten under nitrous), SmearSubStageEnable {1, 1, 1, 1, 0, 0} (the last two on under
//   nitrous)
//   SmearDistanceMultiplier 1.2, SmearInvert 1, num_smears 6
//   SmearR/G/B 130, Rsub/Gsub/Bsub -10/-10/-28 (each copy under nitrous 10, 10 and 28 brighter)
//   NOStimer 15, SmearDistModNOS 4, SmearNOSAlphaBonus 1.5
//
// The nitrous look (the view's +0x44) ramps a counter up 2 a frame to NOStimer and, once it
// goes, down 1 a frame; while it is not 0 the distances' scale runs from 2 (0x80266764) to
// SmearDistModNOS along it, the alphas take SmearNOSAlphaBonus, the last two copies fade in to
// 8 and 4 (0x80266780 / 0x80266788) along it, and the copies take the brightening colours.
//
// The capture is the frame's luminance (an I8 EFB copy), which the TEV multiplies by the copy's
// colour, the alpha the copy's own, blended SRC_ALPHA / INV_SRC_ALPHA. The quad (in the view's
// 640 x 480): left X0 + (x + z) D, right X1 + (x - z) D, top Y0 + (y + z) D, bottom
// Y1 + (y - z) D, where (x, y, z) is the camera's velocity in its own frame, unit length, and D
// the copy's distance times the multipliers; the texture covers the whole screen on it.
//
// PORT:
// - The capture is the eye's colour buffer copied raw (TextureCopy) into a buffer of our own in
//   linear memory, 256 x 512 RGBA8 (256 x 1024 for Resolution Auto's 800-row top screen); the
//   luminance is the TEV's, from the copy.
// - The ramp counts the GameCube's frames (30 a second) in seconds.
// - The camera's velocity is its eye's move over the frame; a move of more than SMEAR_CUT_M in
//   a frame is a cut, not motion.
// - The frame here is x right, y down the screen, z ahead (the one SmearInvert 1 keeps
//   trailing); the 640 x 480 is scaled to the 400 x 240 screen per axis.
#include "smear.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "shaders.h"

#define N_SMEARS        6
#define NOS_TIMER       15.0f     // NOStimer
#define GC_FPS          30.0f
#define SMEAR_MIN_SPEED 0.1f      // SmearMinSpeed
#define SMEAR_MAX_SPEED 25.0f     // SmearMaxSpeed
#define SMEAR_MAX_ALPHA 1.0f      // SmearMaxAlphaScale
#define SMEAR_DIST_MUL  1.2f      // SmearDistanceMultiplier
#define SMEAR_DIST_BASE 2.0f      // 0x80266764 / 0x80266778, the distances' scale without nitrous
#define SMEAR_DIST_NOS  4.0f      // SmearDistModNOS
#define SMEAR_NOS_ALPHA 1.5f      // SmearNOSAlphaBonus
#define SMEAR_RGB       130       // SmearR, SmearG, SmearB
#define SMEAR_CUT_M     20.0f

#define PANEL_W 240
#define PANEL_H 400
#define TEX_W   256
#define TEX_H   512
#define GC_W    640.0f
#define GC_H    480.0f

static const float kDist[N_SMEARS] = { 2.3f, 6.4f, 8.8f, 11.4f, 22.0f, 40.0f };
static const int kSub[3] = { -10, -10, -28 };   // Rsub, Gsub, Bsub

typedef struct {
	float x, y;   // clip space
	float u, v;   // 0..1 across the screen
} SmearVert;

#define RING_FRAMES 3
#define RING_VERTS  (2 * N_SMEARS * 4)

static struct {
	bool tried, ready;
	void (*log)(const char*);
	shaderProgram_s prog;
	int uMap0;
	C3D_Tex tex;
	void* buf;              // the capture, linear memory
	u32 bufRows;            // 512 or 1024
	bool bufFailed;
	SmearVert* ring;
	int ringFrame, ringUsed;

	bool haveEye;
	float lastEye[3];
	float speedK;           // fVar8
	float vel[3];           // the camera frame's unit velocity
	int nosState;           // r13 -0x7e10
	float nosT;             // r13 -0x7e14
	bool look;              // iVar22
	bool en4, en5;          // SmearSubStageEnable[4], [5]
	float alpha45[2];       // SmearAlphas[4], [5]
} s = { .alpha45 = { 8.0f, 4.0f } };

void smear_set_log(void (*sink)(const char* msg)) { s.log = sink; }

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
		say("smear: the post shader would not load -- no motion blur");
		return false;
	}
	shaderProgramInit(&s.prog);
	shaderProgramSetVsh(&s.prog, dvle);
	s.uMap0 = shaderInstanceGetUniformLocation(s.prog.vertexShader, "map0");
	s.ring = (SmearVert*)linearAlloc(sizeof(SmearVert) * RING_VERTS * RING_FRAMES);
	if (!s.ring) {
		say("smear: no linear memory for its quads -- no motion blur");
		return false;
	}
	s.ready = true;
	return true;
}

// The capture's texture for a target of `rows` (400, or 800 wide): 256 x 512, or 256 x 1024
// (800 of 1024 is 400 of 512, so the one map holds for both).
static bool bindBuffer(u32 rows) {
	const u32 texH = rows > TEX_H ? 2 * TEX_H : TEX_H;
	if (!s.buf || s.bufRows < texH) {
		if (s.bufFailed && s.bufRows >= texH)
			return false;
		if (s.buf)
			linearFree(s.buf);
		s.buf = linearAlloc(TEX_W * texH * 4);
		s.bufRows = texH;
		s.bufFailed = !s.buf;
		memset(&s.tex, 0, sizeof(s.tex));
		char b[96];
		snprintf(b, sizeof(b), s.buf ? "smear: the capture, 256x%lu in %lu KB of linear memory"
			: "smear: no linear memory for the 256x%lu capture (%lu KB) -- no motion blur",
			(unsigned long)texH, (unsigned long)(TEX_W * texH * 4 >> 10));
		say(b);
		if (!s.buf)
			return false;
	}
	if (s.tex.data != s.buf || s.tex.height != texH) {
		memset(&s.tex, 0, sizeof(s.tex));
		s.tex.data = s.buf;
		s.tex.fmt = GPU_RGBA8;
		s.tex.size = (u32)TEX_W * texH * 4;
		s.tex.width = TEX_W;
		s.tex.height = texH;
		s.tex.param = GPU_TEXTURE_MODE(GPU_TEX_2D);
		C3D_TexSetFilter(&s.tex, GPU_LINEAR, GPU_LINEAR);
		C3D_TexSetWrap(&s.tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
	}
	return true;
}

void smear_update(bool on, float dt, const float eye[3], const float right[3], const float up[3],
	const float fwd[3], bool nos) {
	s.ringFrame = (s.ringFrame + 1) % RING_FRAMES;
	s.ringUsed = 0;
	if (!on) {
		s.haveEye = false;
		s.speedK = 0.0f;
		s.nosState = 0;
		s.nosT = 0.0f;
		s.look = s.en4 = s.en5 = false;
		return;
	}

	// The camera's velocity and its speed factor (the SmearStage2 branch, r13 -0x7e60).
	float v[3] = { 0.0f, 0.0f, 0.0f };
	if (s.haveEye && dt > 0.0f) {
		const float d[3] = { eye[0] - s.lastEye[0], eye[1] - s.lastEye[1], eye[2] - s.lastEye[2] };
		const float dl = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
		if (dl <= SMEAR_CUT_M)
			for (int i = 0; i < 3; i++)
				v[i] = d[i] / dt;
	}
	memcpy(s.lastEye, eye, sizeof(s.lastEye));
	s.haveEye = true;
	const float speed = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
	float k = 0.0f;
	if (speed > SMEAR_MIN_SPEED) {
		k = 1.0f;
		if (speed < SMEAR_MAX_SPEED)
			k = (speed - SMEAR_MIN_SPEED) / (SMEAR_MAX_SPEED - SMEAR_MIN_SPEED);
	}
	if (k > SMEAR_MAX_ALPHA)
		k = SMEAR_MAX_ALPHA;
	s.speedK = k;
	if (speed > 0.0f) {
		s.vel[0] = (v[0] * right[0] + v[1] * right[1] + v[2] * right[2]) / speed;
		s.vel[1] = -(v[0] * up[0] + v[1] * up[1] + v[2] * up[2]) / speed;
		s.vel[2] = (v[0] * fwd[0] + v[1] * fwd[1] + v[2] * fwd[2]) / speed;
	}

	// The nitrous ramp, eMotionBlurEffect's head, in the GameCube's frames.
	const float frames = dt * GC_FPS;
	if (!nos) {
		s.look = false;
		if (s.nosState != 0) {
			s.nosState = 2;
			s.look = true;
		} else {
			s.en4 = s.en5 = false;
		}
	} else {
		if (s.nosState == 0) {
			s.nosT = 0.0f;
			s.nosState = 1;
		}
		s.look = true;
		s.en4 = s.en5 = true;
	}
	if (s.nosState == 1) {
		s.nosT += 2.0f * frames;
		if (s.nosT >= NOS_TIMER) {
			s.nosT = NOS_TIMER;
			s.nosState = 3;
		}
	} else if (s.nosState == 2) {
		s.nosT -= frames;
		if (s.nosT < 1.0f) {
			s.nosState = 0;
			s.nosT = 0.0f;
		}
	}
	if (s.look) {
		s.alpha45[0] = s.nosT * 8.0f / NOS_TIMER;
		s.alpha45[1] = s.nosT * 4.0f / NOS_TIMER;
	}
}

// Screen (400 x 240, y down) to the top target's clip space: Mtx_OrthoTilt's map, as citro2d
// projects the top screen.
static void toClip(float sx, float sy, float* cx, float* cy) {
	*cx = 1.0f - sy / 120.0f;
	*cy = 1.0f - sx / 200.0f;
}

// TEV stage `id` with constant `rgba` (0xAABBGGRR); the alpha passes through from `asrc`.
static C3D_TexEnv* stage(int id, GPU_COMBINEFUNC func, GPU_TEVSRC a, GPU_TEVSRC b, GPU_TEVSRC c,
	GPU_TEVSRC asrc, u32 rgba) {
	C3D_TexEnv* env = C3D_GetTexEnv(id);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_RGB, a, b, c);
	C3D_TexEnvFunc(env, C3D_RGB, func);
	C3D_TexEnvSrc(env, C3D_Alpha, asrc, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
	C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
	C3D_TexEnvColor(env, rgba);
	return env;
}

// The capture: the eye's 240 x 400 colour buffer (240 x 800 wide), a tile row (8 lines of 240
// RGBA8 pixels, 7680 bytes) at a time, into the texture's rows of 256 (8192), queued after the
// commands so far; `target` bound again after it.
static void capture(C3D_RenderTarget* target) {
	const u32 rows = target->frameBuf.height;
	const u32 line = PANEL_W * 8 * 4;
	const u32 gap = (TEX_W - PANEL_W) * 8 * 4;
	// NFSU2-3DS #481: the copy submits the draws so far itself, unflushed; on the 3DS a running
	// queue then reads the list before the cache has written it.
	C3D_FrameSplit(GX_CMDLIST_FLUSH);
	C3D_SyncTextureCopy((u32*)target->frameBuf.colorBuf, GX_BUFFER_DIM(line >> 4, 0), (u32*)s.tex.data,
		GX_BUFFER_DIM(line >> 4, gap >> 4), line * (rows / 8), GX_TRANSFER_RAW_COPY(1));
	C3D_FrameDrawOn(target);
}

const C3D_Tex* smear_capture(C3D_RenderTarget* target, bool copied) {
	if (!target || !bindBuffer(target->frameBuf.height))
		return NULL;
	if (!copied)
		capture(target);
	return &s.tex;
}

bool smear_draw(C3D_RenderTarget* target) {
	if (s.speedK < 1.0f / 255.0f || !target || !init() || !bindBuffer(target->frameBuf.height))
		return false;
	if (s.ringUsed + N_SMEARS * 4 > RING_VERTS)
		return false;

	// The copy's colours and alphas, packed as the GameCube packs them (an OR, so the sixth
	// copy's blue of 270 spills into its green).
	const float bonus = s.look ? SMEAR_NOS_ALPHA : 1.0f;
	const float distK = s.look ? s.nosT * (SMEAR_DIST_NOS - SMEAR_DIST_BASE) / NOS_TIMER + SMEAR_DIST_BASE
		: SMEAR_DIST_BASE;
	static const float kAlpha[4] = { 50.0f, 35.0f, 28.0f, 17.0f };
	SmearVert* q = s.ring + s.ringFrame * RING_VERTS + s.ringUsed;
	u32 rgba[N_SMEARS];
	int n = 0;
	const int first = s.ringUsed;
	for (int i = 0; i < N_SMEARS; i++) {
		if (i == 4 && !s.en4) continue;
		if (i == 5 && !s.en5) continue;
		const float a = i < 4 ? kAlpha[i] : s.alpha45[i - 4];
		const u32 alpha = (u32)(int)(a * s.speedK * bonus);
		if (!alpha)
			continue;
		u32 c[3];
		for (int j = 0; j < 3; j++)
			c[j] = (u32)(SMEAR_RGB - (s.look ? i * kSub[j] : 0));
		const u32 gx = alpha | c[2] << 8 | c[1] << 16 | c[0] << 24;   // RGBA, as GX
		rgba[n] = (gx >> 24) | ((gx >> 8) & 0xFF00u) | ((gx << 8) & 0xFF0000u) | (gx << 24);

		// The quad in the GameCube's 640 x 480, then the screen's 400 x 240.
		const float D = kDist[i] * distK * SMEAR_DIST_MUL;
		const float x = s.vel[0], y = s.vel[1], z = s.vel[2];
		float l = (x + z) * D, t = (y + z) * D;
		float r = GC_W + (x - z) * D, b = GC_H + (y - z) * D;
		r = l + fabsf(r - l);
		b = t + fabsf(b - t);
		const float sx[2] = { l * (400.0f / GC_W), r * (400.0f / GC_W) };
		const float sy[2] = { t * (240.0f / GC_H), b * (240.0f / GC_H) };
		// Strip order: (l,t) (r,t) (l,b) (r,b); each corner shows the screen corner it stands for.
		for (int k = 0; k < 4; k++) {
			const int ix = k & 1, iy = k >> 1;
			SmearVert* p = &q[n * 4 + k];
			toClip(sx[ix], sy[iy], &p->x, &p->y);
			float ux, uy;
			toClip(ix ? 400.0f : 0.0f, iy ? 240.0f : 0.0f, &ux, &uy);
			p->u = (ux + 1.0f) * 0.5f;
			p->v = (uy + 1.0f) * 0.5f;
		}
		n++;
	}
	if (!n)
		return false;
	s.ringUsed += n * 4;
	GSPGPU_FlushDataCache(q, sizeof(SmearVert) * 4 * n);

	capture(target);

	C3D_BindProgram(&s.prog);
	C3D_AttrInfo* ai = C3D_GetAttrInfo();
	AttrInfo_Init(ai);
	AttrInfo_AddLoader(ai, 0, GPU_FLOAT, 2);
	AttrInfo_AddLoader(ai, 1, GPU_FLOAT, 2);
	C3D_BufInfo* bi = C3D_GetBufInfo();
	BufInfo_Init(bi);
	BufInfo_Add(bi, s.ring + s.ringFrame * RING_VERTS, sizeof(SmearVert), 2, 0x10);
	// The screen's place in the texture: its 240 columns of 256 and its 400 rows of 512 at the
	// top (t = 1 is the buffer's first row); wide, its 800 of 1024, the same share.
	C3D_FVUnifSet(GPU_VERTEX_SHADER, s.uMap0, (float)PANEL_W / TEX_W, (float)PANEL_H / TEX_H, 0.0f,
		1.0f - (float)PANEL_H / TEX_H);
	C3D_CullFace(GPU_CULL_NONE);
	C3D_AlphaTest(false, GPU_ALWAYS, 0);
	C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
	C3D_FogGasMode(GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_ZERO, GPU_ONE);
	C3D_ProcTexBind(0, NULL);
	C3D_TexBind(0, &s.tex);
	// The luminance: stage 0 t/2 + 1/2 (0x80 both), stage 1 the dot product with 1/2 + w/2
	// (DOT3 takes 4 (a - 1/2).(b - 1/2), which is t.w), stage 2 + 16/255, stage 3 times the
	// copy's colour, its alpha the copy's.
	stage(0, GPU_MULTIPLY_ADD, GPU_TEXTURE0, GPU_CONSTANT, GPU_CONSTANT, GPU_CONSTANT, 0xFF808080u);
	stage(1, GPU_DOT3_RGB, GPU_PREVIOUS, GPU_CONSTANT, GPU_CONSTANT, GPU_PREVIOUS,
		0xFF000000u | (u32)(0.5f * 255 + 0.098f * 127.5f + 0.5f) << 16 |
		(u32)(0.5f * 255 + 0.504f * 127.5f + 0.5f) << 8 | (u32)(0.5f * 255 + 0.257f * 127.5f + 0.5f));
	stage(2, GPU_ADD, GPU_PREVIOUS, GPU_CONSTANT, GPU_CONSTANT, GPU_PREVIOUS, 0xFF101010u);
	for (int i = 4; i < 6; i++)
		C3D_TexEnvInit(C3D_GetTexEnv(i));
	for (int i = 0; i < n; i++) {
		// Stage 0 carries the copy's alpha down; stage 3 its colour.
		C3D_TexEnvColor(C3D_GetTexEnv(0), 0x00808080u | (rgba[i] & 0xFF000000u));
		stage(3, GPU_MODULATE, GPU_PREVIOUS, GPU_CONSTANT, GPU_CONSTANT, GPU_PREVIOUS, rgba[i]);
		C3D_DrawArrays(GPU_TRIANGLE_STRIP, first + i * 4, 4);
	}

	for (int i = 0; i < 6; i++)
		C3D_TexEnvInit(C3D_GetTexEnv(i));
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA,
		GPU_ONE_MINUS_SRC_ALPHA);
	C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
	return true;
}

void smear_debug(float* speedK, float* nosT, int* nosState) {
	if (speedK) *speedK = s.speedK;
	if (nosT) *nosT = s.nosT;
	if (nosState) *nosState = s.nosState;
}

void smear_free(void) {
	if (s.buf)
		linearFree(s.buf);
	s.buf = NULL;
	s.bufRows = 0;
	s.bufFailed = false;
	memset(&s.tex, 0, sizeof(s.tex));
	s.haveEye = false;
}
